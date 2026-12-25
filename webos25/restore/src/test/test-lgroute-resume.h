/* Resume, seek, restart and stale-buffer tests for lgroute.c.
 * Part of test-lgroute.c: included after test-lgroute-harness.h, so it shares that
 * translation unit (lgroute.c is #included there with its I/O replaced) and its state.
 * Not compiled on its own. */

/* Resume and seek: a pad probe built as lgroute_arm builds it must see flushes. */
static void resume_tests (void)
{
  LgRoute route;

  /* 1. lgroute_arm's probe mask delivers FLUSH_STOP to the handler. */
  reset (&route);
  GstPad *pad = gst_pad_new ("flush", GST_PAD_SINK), *source = gst_pad_new ("src", GST_PAD_SRC);
  g_assert_true (gst_pad_set_active (pad, TRUE));
  g_assert_true (gst_pad_set_active (source, TRUE));
  g_assert_cmpint (gst_pad_link (source, pad), ==, GST_PAD_LINK_OK);
  route.sinkpad = gst_object_ref (pad);
  route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
  route.next_check = g_get_monotonic_time () + 60 * G_TIME_SPAN_SECOND;
  route.unmixed = TRUE;
  gst_pad_push_event (source, gst_event_new_flush_start ());
  gst_pad_push_event (source, gst_event_new_flush_stop (TRUE));
  g_assert_cmpint (route.next_check, ==, 0);
  g_assert_false (route.unmixed);
  lgroute_disarm (&route);
  gst_pad_unlink (source, pad);
  gst_object_unref (source); gst_object_unref (pad);

  /* 2. Configured route: a repeated STREAM_START with the same id keeps it. */
  reset (&route);
  send_event (&route, gst_event_new_stream_start ("a"));
  g_assert_cmpint (caps_event (&route), ==, GST_PAD_PROBE_OK);
  graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  send_event (&route, gst_event_new_stream_start ("a"));
  g_assert_cmpint (caps_event (&route), ==, GST_PAD_PROBE_OK);
  g_assert_false (route.failed); g_assert_true (route.configured);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);


  /* 3. A new id: the renderer restarts, so setup is redone with the new caps. */
  int formats_before = formats;
  send_event (&route, gst_event_new_stream_start ("b"));
  g_assert_false (route.failed); g_assert_false (route.configured);
  g_assert_cmpint (caps_event (&route), ==, GST_PAD_PROBE_OK);
  g_assert_true (((TestSink *) route.sink)->pcm);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);   /* first ES event flagged again */
  g_assert_true (route.configured); g_assert_cmpint (formats, ==, formats_before + 1);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  lgroute_disarm (&route);
  g_assert_cmpint (route.lease, ==, 0);

  /* 4. A new id whose caps never arrive fails cleanly instead of passing carrier. */
  reset (&route);
  send_event (&route, gst_event_new_stream_start ("a"));
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  send_event (&route, gst_event_new_stream_start ("b"));
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed);
  lgroute_disarm (&route);

  /* 5. LG switches eARC back to mixed between two buffers well inside the old
   * 250 ms cache: the second buffer must be silence, not carrier. */
  reset (&route);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  route.next_check = g_get_monotonic_time () + 60 * G_TIME_SPAN_SECOND;
  unmixed_result = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  unmixed_result = 1;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  lgroute_disarm (&route);

  /* 6. After a flush the first carrier buffer re-reads the mixer: mixed means silence. */
  reset (&route);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  route.configured_at -= 2 * G_TIME_SPAN_SECOND;   /* a seek well into playback */
  send_event (&route, gst_event_new_flush_stop (TRUE));
  g_assert_false (route.failed);
  unmixed_result = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  lgroute_disarm (&route);

  /* 7. A track switch on a real pad: the new id comes without caps, because the
   * carrier caps stay sticky. LG's sink restarts its renderer, so setup is redone.
   * Exercise both plain and Atmos carrier caps on first play and track switch. */
  for (int atmos = 0; atmos <= 1; atmos++) {
    reset (&route);
    pad = gst_pad_new ("switch", GST_PAD_SINK); source = gst_pad_new ("src", GST_PAD_SRC);
    gst_pad_set_event_function (pad, accept_event);
    gst_pad_set_chain_function (pad, accept_buffer);
    g_assert_true (gst_pad_set_active (pad, TRUE));
    g_assert_true (gst_pad_set_active (source, TRUE));
    g_assert_cmpint (gst_pad_link (source, pad), ==, GST_PAD_LINK_OK);
    route.sinkpad = gst_object_ref (pad);
    route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
    route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, &route, NULL);
    GstCaps *carrier_caps = lgroute_carrier_caps ();
    if (atmos) gst_caps_set_simple (carrier_caps, "atmos", G_TYPE_BOOLEAN, TRUE, NULL);
    GstSegment segment;
    gst_segment_init (&segment, GST_FORMAT_TIME);
    gst_pad_push_event (source, gst_event_new_stream_start ("track1"));
    g_assert_true (gst_pad_push_event (source, gst_event_new_caps (carrier_caps)));
    g_assert_false (route.failed);
    g_assert_true (route.first);
    gst_pad_push_event (source, gst_event_new_segment (&segment));
    graph = after;
    formats_before = formats;
    gst_pad_push (source, gst_buffer_new_allocate (NULL, 32768, NULL));
    gst_pad_push (source, gst_buffer_new_allocate (NULL, 32768, NULL));
    g_assert_false (route.failed);
    g_assert_true (route.configured); g_assert_cmpint (formats, ==, formats_before + 1);
    gst_pad_push_event (source, gst_event_new_stream_start ("track2"));
    g_assert_true (((TestSink *) route.sink)->pcm);   /* set before LG's sink reopens */
    gst_pad_push (source, gst_buffer_new_allocate (NULL, 32768, NULL));
    g_assert_false (route.failed); g_assert_true (route.configured);
    g_assert_cmpint (formats, ==, formats_before + 2);
    g_assert_false (((TestSink *) route.sink)->pcm);  /* the new FIRST leaves as ES */
    gst_caps_unref (carrier_caps);
    lgroute_disarm (&route);
    gst_pad_unlink (source, pad);
    gst_object_unref (source); gst_object_unref (pad);
  }

  /* 8. LG playing the carrier at a quarter of its rate (a CS after resume) fails
   * over to decoding after three slow windows. */
  reset (&route);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  GstPadProbeReturn last = GST_PAD_PROBE_OK;
  for (int window = 0; window < 3; window++) {
    g_assert_false (route.failed);
    route.window_start -= 2 * G_TIME_SPAN_SECOND;
    for (int i = 0; i < 24; i++) last = carrier (&route, FALSE);
  }
  g_assert_cmpint (last, ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed);
  g_assert_cmpstr (route.reason, ==, "LG plays the carrier too slowly");
  gchar *log = NULL;
  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "failed, decoding instead: LG plays the carrier too slowly"));
  g_free (log);
  gst_element_set_state (route.sink, GST_STATE_NULL);
  lgroute_disarm (&route);

  /* 9. Normal pace, two slow windows, and a pause gap never fail the route. */
  reset (&route);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  caps_event (&route); graph = after;
  carrier (&route, TRUE);
  for (int i = 0; i < 24 * 3; i++) g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  for (int window = 0; window < 4; window++) {
    route.window_start -= 2 * G_TIME_SPAN_SECOND;
    if (window == 2) route.last_push -= G_TIME_SPAN_SECOND;   /* a pause between windows */
    for (int i = 0; i < 24; i++) g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  }
  g_assert_false (route.failed);
  /* Not playing (paused, prerolling): never measured. */
  gst_element_set_state (route.sink, GST_STATE_PAUSED);
  for (int window = 0; window < 4; window++) {
    route.window_start -= 2 * G_TIME_SPAN_SECOND;
    for (int i = 0; i < 24; i++) g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  }
  g_assert_false (route.failed);
  gst_element_set_state (route.sink, GST_STATE_NULL);
  lgroute_disarm (&route);

  /* 9b. While the last window was slow the receiver gets silence, not a carrier
   * LG plays at the wrong speed: a tester heard white noise through slow
   * windows that never came three in a row. Normal pace brings the carrier back. */
  reset (&route);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  caps_event (&route); graph = after;
  carrier (&route, TRUE);
  route.window_start -= 2 * G_TIME_SPAN_SECOND;
  for (int i = 0; i < 24; i++) g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpuint (route.slow_windows, ==, 1);
  g_assert_true (last_silent);
  for (int i = 0; i < 24; i++) g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpuint (route.slow_windows, ==, 0);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  g_assert_false (route.failed);
  gst_element_set_state (route.sink, GST_STATE_NULL);
  lgroute_disarm (&route);

  /* 9c. The route log carries LG's own account of its ARC output, from the
   * [ARC] section only. The file has a C5's layout; the values are made up. */
  g_assert_true (g_file_set_contents (LGROUTE_SNDOUT,
      "[SPK]\nOpen=1\nMute=1\nUnderflow=8\n\n[OPTIC]\nOutputCodec=PCM\nUnderflow=1\n\n"
      "[ARC]\nOpen=1\nArcOnOff=1\nArcMode=EARC\nOutputCodec=MAT\nOutputChannel=8\nGain=0x800000\n"
      "Mute=0\nDelay=0\nUnderflow=3\n\n[EARC]\nEArcOnOff=On\nUnderflow=0\n", -1, NULL));
  reset (&route);
  g_unlink (ROUTE_LOG);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  log = NULL;
  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "eARC unmixed, carrier passes; LG output: ArcMode=EARC OutputCodec=MAT "
      "OutputChannel=8 Mute=0 Underflow=3\n"));
  g_free (log);
  g_unlink (LGROUTE_SNDOUT);
  lgroute_disarm (&route);

  /* 9d. LG's mixer word is its request; the kernel's status says which route
   * it took. A tester's TV log had LG's mixer taking the carrier as 8-channel
   * PCM, its queue full, while the word read unmixed: white noise. */
#define ARC_STATUS(codec) "[SPK]\nOpen=1\n\n[ARC]\nOpen=1\nArcMode=BYPASS\nOutputCodec=" codec \
    "\nOutputChannel=0\nMute=0\nUnderflow=0\n\n[EARC]\nEArcOnOff=On\n"
  g_unlink (BYPASS_SEEN);
  /* Until this TV has shown its bypass in that status, a mixed reading silences
   * and fails nothing (the first play after boot only asks LG to route again). */
  g_assert_true (g_file_set_contents (LGROUTE_SNDOUT, ARC_STATUS ("PCM"), -1, NULL));
  reset (&route);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  g_assert_false (g_file_test (BYPASS_SEEN, G_FILE_TEST_EXISTS));
  lgroute_disarm (&route);
  /* A play on LG's bypass route is remembered. */
  g_assert_true (g_file_set_contents (LGROUTE_SNDOUT, ARC_STATUS ("Pass-Through"), -1, NULL));
  reset (&route);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  g_assert_true (g_file_test (BYPASS_SEEN, G_FILE_TEST_EXISTS));
  /* From then on, a carrier LG keeps in its mixer goes out as silence, and LG
   * is asked once to route it again (its route after a track switch)... */
  g_assert_true (g_file_set_contents (LGROUTE_SNDOUT, ARC_STATUS ("PCM"), -1, NULL));
  g_unlink (ROUTE_LOG);
  route.next_check = 0;
  int before_unmixes = unmixes;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  g_assert_false (route.failed);
  g_assert_cmpint (unmixes, ==, before_unmixes + (route.lease_fd >= 0));
  route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (unmixes, ==, before_unmixes + (route.lease_fd >= 0));
  /* ...comes back when LG takes the bypass route again... */
  g_assert_true (g_file_set_contents (LGROUTE_SNDOUT, ARC_STATUS ("Pass-Through"), -1, NULL));
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  /* ...and after a second of it the decoder takes over. */
  g_assert_true (g_file_set_contents (LGROUTE_SNDOUT, ARC_STATUS ("PCM"), -1, NULL));
  route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  /* Kept there, earc_route's lease is taken and LG asked once to route it again... */
  route.mixed_since -= 2 * G_TIME_SPAN_SECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (lease_open); g_assert_false (route.failed);
  before_unmixes = unmixes;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (unmixes, ==, before_unmixes + 1);
  /* ...and if LG still keeps it, the decoder takes over. */
  route.mixed_since -= 2 * G_TIME_SPAN_SECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed);
  g_assert_cmpstr (route.reason, ==, "LG keeps the carrier in its mixer");
  log = NULL;
  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "eARC unmixed but LG's mixer has the carrier, sending silence; LG output: "
      "ArcMode=BYPASS OutputCodec=PCM"));
  g_free (log);
  g_unlink (LGROUTE_SNDOUT);
  g_unlink (BYPASS_SEEN);
  lgroute_disarm (&route);

  /* 10. A resume seeks right after setup (every logged resume: 17-26 ms): the
   * renderer restart waits for playback, and a restart that cannot happen decodes. */
  reset (&route);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  send_event (&route, gst_event_new_flush_stop (TRUE));
  g_assert_false (route.failed); g_assert_true (route.restart_pending);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);   /* no pad to restart on */
  g_assert_true (route.failed);
  g_assert_cmpstr (route.reason, ==, "LG's renderer did not restart");
  gst_element_set_state (route.sink, GST_STATE_NULL);
  lgroute_disarm (&route);

  /* 10b. A C2's resume flushed 1.17 s after the setup: still a resume. Once we
   * have restarted, a flush that late is a viewer's skip: no restart, no decoding. */
  for (guint restarts = 0; restarts <= 2; restarts++) {
    reset (&route);
    caps_event (&route); graph = after;
    g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
    route.restarts = restarts;
    route.configured_at -= 1170 * G_TIME_SPAN_MILLISECOND;
    send_event (&route, gst_event_new_flush_stop (TRUE));
    g_assert_false (route.failed);
    g_assert_cmpint (route.restart_pending, ==, restarts == 0);
    lgroute_disarm (&route);
  }

  /* 10c. A C5's resumes flushed 2.7 s after the setup, before LG's sink had played,
   * and were noise. Once it has played, a flush that late is a skip. */
  for (guint played = 0; played <= 1; played++) {
    reset (&route);
    caps_event (&route); graph = after;
    if (played)
      gst_element_set_state (route.sink, GST_STATE_PLAYING);
    g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
    route.configured_at -= 2785 * G_TIME_SPAN_MILLISECOND;
    send_event (&route, gst_event_new_flush_stop (TRUE));
    g_assert_false (route.failed);
    g_assert_cmpint (route.restart_pending, ==, !played);
    gst_element_set_state (route.sink, GST_STATE_NULL);
    lgroute_disarm (&route);
  }
}

/* A resume or a rebuild restarts LG's renderer instead of decoding. */
static void restart_tests (void)
{
  LgRoute route;
  GstPad *pad, *source;

  /* 12. Resume: silence while paused, then a new stream id makes LG restart its
   * renderer and the setup is redone with a fresh start event. */
  reset (&route);
  graph = after;
  wire (&route, &pad, &source);
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
  int formats_before = formats;
  push_carrier (source);
  push_carrier (source);
  g_assert_true (route.configured); g_assert_cmpint (formats, ==, formats_before + 1);
  gst_pad_push_event (source, gst_event_new_flush_start ());
  gst_pad_push_event (source, gst_event_new_flush_stop (TRUE));
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (source, gst_event_new_segment (&segment));
  g_assert_false (route.failed); g_assert_true (route.restart_pending);
  gst_element_set_state (route.sink, GST_STATE_PAUSED);
  push_carrier (source);
  g_assert_cmpint (pushed_byte, ==, 0);                 /* quiet until it plays */
  g_assert_true (route.restart_pending);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  push_carrier (source);
  g_assert_false (route.failed); g_assert_false (route.restart_pending);
  g_assert_true (route.configured); g_assert_cmpint (formats, ==, formats_before + 2);
  g_assert_false (((TestSink *) route.sink)->pcm);    /* the new start leaves as ES */
  gchar *id = pad_stream_id (pad);
  g_assert_cmpstr (id, ==, "movie/lgroute-restart1");
  g_free (id);
  unwire (&route, pad, source);

  /* 12b. LG's sink never plays after the resume (a tester's C5 in Stremio: 100 s
   * of silence): after 3 s the decoder takes over, and the log names the state. */
  reset (&route);
  graph = after;
  wire (&route, &pad, &source);
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
  push_carrier (source);
  push_carrier (source);
  gst_pad_push_event (source, gst_event_new_flush_start ());
  gst_pad_push_event (source, gst_event_new_flush_stop (TRUE));
  gst_pad_push_event (source, gst_event_new_segment (&segment));
  g_assert_true (route.restart_pending);
  gst_element_set_state (route.sink, GST_STATE_PAUSED);
  push_carrier (source);
  g_assert_cmpint (pushed_byte, ==, 0);
  g_assert_false (route.failed);
  /* A pause (no buffers for over 500 ms) starts the count again. */
  route.restart_since -= 3 * G_TIME_SPAN_SECOND; route.pending_push -= G_TIME_SPAN_SECOND;
  push_carrier (source);
  g_assert_false (route.failed); g_assert_cmpint (pushed_byte, ==, 0);
  route.restart_since -= 3 * G_TIME_SPAN_SECOND;
  g_unlink (ROUTE_LOG);
  push_carrier (source);
  g_assert_true (route.failed);
  g_assert_cmpstr (route.reason, ==, "LG's sink never played for the renderer restart");
  gchar *log = NULL;
  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "LG's sink did not play within 3 s of the restart request (PAUSED, pending VOID_PENDING)"));
  g_free (log);
  unwire (&route, pad, source);

  /* 12c. A replay after the end re-arms on a pad that still holds the carrier.
   * LG's renderer restarts first, so its start event leaves as the carrier's
   * (flag clear), not as plain 8-channel PCM. A re-arm that is no replay (HD to
   * HD) leaves LG's own restart alone. */
  for (int replay = 0; replay <= 1; replay++) {
    reset (&route);
    graph = after;
    wire (&route, &pad, &source);
    gst_element_set_state (route.sink, GST_STATE_PLAYING);
    push_carrier (source);
    push_carrier (source);
    g_assert_true (route.configured);
    GstElement *sink = gst_object_ref (route.sink);
    lgroute_disarm (&route);                        /* the decoder's EOS */
    route.replay = replay;
    route.sink = sink; route.sinkpad = gst_object_ref (pad); route.lease = 2;
    g_strlcpy (route.resource, "ADEC1", sizeof route.resource);
    route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
    route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, &route, NULL);
    arm_on_carrier (&route, pad);
    g_assert_cmpint (route.restart_pending, ==, replay);
    push_carrier (source);
    g_assert_false (route.failed); g_assert_false (route.restart_pending);
    g_assert_true (route.configured);
    g_assert_false (((TestSink *) route.sink)->pcm);  /* the start event leaves as ES */
    id = pad_stream_id (pad);
    g_assert_cmpstr (id, ==, replay ? "movie/lgroute-restart1" : "movie");
    g_free (id);
    unwire (&route, pad, source);
  }

  /* 12d. A looped clip replays over and over, and each replay arms with our
   * last restart's id still on the pad. Every restart must send an id LG's sink
   * has not just seen, of a size the route keeps whole. Built on the pad's id,
   * LG's 75-byte ids nested until the 100-byte cut repeated one on the fifth
   * play, and a C2 played that carrier three times too slowly. */
  const gchar *lg_id = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef:1/00001100";
  reset (&route);
  graph = after;
  wire (&route, &pad, &source);
  gst_pad_push_event (source, gst_event_new_stream_start (lg_id));
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  push_carrier (source);
  push_carrier (source);
  g_assert_true (route.configured);
  gchar *last = pad_stream_id (pad);
  g_assert_cmpstr (last, ==, lg_id);
  for (int play = 2; play <= 8; play++) {
    GstElement *sink = gst_object_ref (route.sink);
    lgroute_disarm (&route);                        /* the decoder's EOS */
    route.replay = TRUE;
    route.sink = sink; route.sinkpad = gst_object_ref (pad); route.lease = 2;
    g_strlcpy (route.resource, "ADEC1", sizeof route.resource);
    route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
    route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, &route, NULL);
    arm_on_carrier (&route, pad);
    g_assert_true (route.restart_pending);
    push_carrier (source);
    g_assert_false (route.failed); g_assert_false (route.restart_pending);
    g_assert_true (route.configured);
    id = pad_stream_id (pad);
    g_assert_cmpstr (id, !=, last);
    g_assert_true (g_str_has_prefix (id, lg_id));
    g_assert_cmpuint (strlen (id), <, sizeof route.stream_id);
    g_free (last);
    last = id;
  }
  g_assert_cmpstr (last, ==, "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef:1/00001100/lgroute-restart7");
  g_free (last);
  unwire (&route, pad, source);

  /* 12e. The decoder's EOS disarms the route while LG's playsink queue still
   * feeds the sink, and a buffer can reach the probe before it is removed. It
   * passes and fails nothing, so the next replay arms again. */
  reset (&route);
  graph = after;
  wire (&route, &pad, &source);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  push_carrier (source);
  push_carrier (source);
  g_assert_true (route.configured);
  GstElement *ended = gst_object_ref (route.sink);
  lgroute_disarm (&route);                          /* the decoder's EOS */
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_false (route.failed);
  route.sink = ended;
  unwire (&route, pad, source);

  /* 13. A rebuild mid-play restarts too, and only twice: the third gives up. */
  reset (&route);
  graph = after;
  wire (&route, &pad, &source);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  push_carrier (source);
  for (int rebuild = 1; rebuild <= 3; rebuild++) {
    g_assert_cmpint (g_rmdir (LGROUTE_INSTANCES "/04260026"), ==, 0);
    push_carrier (source);
    g_assert_cmpint (g_mkdir (LGROUTE_INSTANCES "/04260026", 0700), ==, 0);
    if (rebuild < 3) {
      g_assert_false (route.failed); g_assert_true (route.configured);
      g_assert_cmpuint (route.restarts, ==, rebuild);
    } else {
      g_assert_true (route.failed);
      g_assert_cmpstr (route.reason, ==, "LG rebuilt its audio path without our setup");
    }
  }
  unwire (&route, pad, source);

  /* 14. A failed route leaves LG's sink alone until its disarm: a tester's TV
   * logged one turning LG's bypass on for the next track as its audio locked up. */
  reset (&route);
  graph = after;
  wire (&route, &pad, &source);
  push_carrier (source);
  push_carrier (source);
  g_assert_true (((TestSink *) route.sink)->pcm);
  route_fail (&route, "eARC Pass Through unavailable");
  g_object_set (route.sink, "pcm-multi-ch", FALSE, NULL);
  gst_pad_push_event (source, gst_event_new_stream_start ("next"));
  g_assert_false (((TestSink *) route.sink)->pcm);
  unwire (&route, pad, source);
}

/* LG's renderer at a quarter of the carrier's rate: each 10.7 ms buffer takes 43. */
static gboolean lg_slow, restart_cures;
static int slow_restarts;
static GstFlowReturn slow_buffer (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  (void) pad; (void) parent;
  gst_buffer_unref (buffer);
  g_usleep (g_atomic_int_get (&lg_slow) ? 43000 : 1000);
  return GST_FLOW_OK;
}
static gboolean slow_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  const gchar *id = NULL;
  (void) pad; (void) parent;
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    gst_event_parse_stream_start (event, &id);
    if (strstr (id, "/lgroute-restart")) {
      slow_restarts++;
      if (restart_cures) g_atomic_int_set (&lg_slow, FALSE);
    }
  }
  gst_event_unref (event);
  return TRUE;
}

/* 15. A carrier that LG plays four times too slowly from its start (a C2 with a
 * soundbar: "255 ms of audio took 1024 ms", static and Multichannel PCM) gets one
 * renderer restart. If that does not cure it, the decoder takes over as before.
 * A stream that arrives as slowly, with nothing waiting for LG, restarts nothing.
 * As in playsink: a queue inside one bin feeds LG's sink inside another. */
static void slow_start_tests (void)
{
  enum { CURED, NOT_CURED, LATE_STREAM };
  for (int kind = CURED; kind <= LATE_STREAM; kind++) {
    LgRoute route;
    reset (&route);
    graph = after;
    g_unlink (ROUTE_LOG);
    lg_slow = kind != LATE_STREAM; restart_cures = kind == CURED;
    slow_restarts = 0;
    GstElement *front = gst_bin_new (NULL), *back = gst_bin_new (NULL);
    gst_object_ref_sink (front); gst_object_ref_sink (back);
    GstElement *queue = gst_element_factory_make ("queue", NULL), *next = gst_element_factory_make ("identity", NULL);
    gst_bin_add_many (GST_BIN (front), queue, next, NULL);
    g_assert_true (gst_element_link (queue, next));
    GstPad *inner = gst_element_get_static_pad (next, "src");
    GstPad *out = gst_ghost_pad_new ("src", inner);
    gst_object_unref (inner);
    gst_element_add_pad (front, out);
    GstPad *pad = gst_pad_new ("sink", GST_PAD_SINK), *source = gst_pad_new ("src", GST_PAD_SRC);
    gst_pad_set_event_function (pad, slow_event);
    gst_pad_set_chain_function (pad, slow_buffer);
    gst_element_add_pad (route.sink, pad);
    gst_bin_add (GST_BIN (back), gst_object_ref (route.sink));
    GstPad *in = gst_ghost_pad_new ("sink", pad);
    gst_element_add_pad (back, in);
    g_assert_cmpint (gst_pad_link (out, in), ==, GST_PAD_LINK_OK);
    GstPad *entry = gst_element_get_static_pad (queue, "sink");
    g_assert_cmpint (gst_pad_link_full (source, entry, GST_PAD_LINK_CHECK_NOTHING), ==, GST_PAD_LINK_OK);
    route.sinkpad = gst_object_ref (pad);
    route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
    route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, &route, NULL);
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
    gst_element_set_state (back, GST_STATE_PLAYING);
    gst_element_set_state (front, GST_STATE_PLAYING);
    g_assert_true (gst_pad_set_active (source, TRUE));
    GstCaps *caps = lgroute_carrier_caps ();
    GstSegment segment;
    gst_segment_init (&segment, GST_FORMAT_TIME);
    gst_pad_push_event (source, gst_event_new_stream_start ("movie"));
    gst_pad_push_event (source, gst_event_new_caps (caps));
    gst_pad_push_event (source, gst_event_new_segment (&segment));
    gst_caps_unref (caps);
    for (int i = 0; i < (kind == NOT_CURED ? 130 : 60); i++) {
      push_carrier (source);
      if (kind == LATE_STREAM) g_usleep (43000);
    }
    for (guint left = 1; left; g_usleep (20000))
      g_object_get (queue, "current-level-buffers", &left, NULL);
    gst_element_set_state (front, GST_STATE_NULL);    /* waits for the last buffer */

    gchar *log = NULL;
    g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
    g_assert_cmpint (slow_restarts, ==, kind != LATE_STREAM);
    g_assert_cmpint (route.failed, ==, kind == NOT_CURED);
    if (kind == LATE_STREAM) {
      g_assert_nonnull (strstr (log, "sending silence (the stream came late)"));
    } else {
      g_assert_nonnull (strstr (log, "sending silence (LG is slow)"));
      g_assert_nonnull (strstr (log, "LG plays the carrier too slowly: restarting LG's renderer once the sink plays"));
    }
    if (kind == CURED)
      g_assert_cmpuint (pushed_byte, ==, 0x5a);       /* the carrier is back */
    if (kind == NOT_CURED)
      g_assert_cmpstr (route.reason, ==, "LG plays the carrier too slowly");
    g_free (log);
    lgroute_disarm (&route);
    g_assert_false (route.pace_restarted);
    gst_element_set_state (back, GST_STATE_NULL);
    gst_pad_unlink (source, entry);
    gst_object_unref (entry); gst_object_unref (source);
    gst_object_unref (front); gst_object_unref (back);
  }
}

/* A switch before playback: Nuvio on a C5 opened each film on its Dolby track and
 * changed to TrueHD half a second later. LG's sink had the Dolby track's caps but
 * none of its buffers came after the route armed, so nothing drained, and LG
 * played 8 of 8 such carriers four times too slowly. A first start, whose sink
 * has no caps yet, needs no restart. */
static void early_switch_tests (void)
{
  static GstStaticPadTemplate any_sink =
      GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  for (int switched = 0; switched <= 1; switched++) {
    LgRoute route;
    reset (&route); graph = after;
    GstPad *pad = gst_pad_new_from_static_template (&any_sink, "early"), *source = gst_pad_new ("src", GST_PAD_SRC);
    gst_pad_set_event_function (pad, accept_event);
    gst_pad_set_chain_function (pad, accept_buffer);
    g_assert_true (gst_pad_set_active (pad, TRUE));
    g_assert_true (gst_pad_set_active (source, TRUE));
    g_assert_cmpint (gst_pad_link (source, pad), ==, GST_PAD_LINK_OK);
    if (switched) {
      GstCaps *dolby = gst_caps_from_string ("audio/x-raw,format=S32LE,rate=48000,channels=10,layout=interleaved");
      gst_pad_push_event (source, gst_event_new_stream_start ("dolby"));
      gst_pad_push_event (source, gst_event_new_caps (dolby));
      gst_caps_unref (dolby);
    }
    wait_for_carrier (&route, pad);
    route.sinkpad = gst_object_ref (pad);
    route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
    route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, &route, NULL);
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
    GstCaps *carrier_caps = lgroute_carrier_caps ();
    GstSegment segment;
    gst_segment_init (&segment, GST_FORMAT_TIME);
    gst_pad_push_event (source, gst_event_new_stream_start ("truehd"));
    gst_pad_push_event (source, gst_event_new_caps (carrier_caps));
    gst_pad_push_event (source, gst_event_new_segment (&segment));
    gst_caps_unref (carrier_caps);
    gst_element_set_state (route.sink, GST_STATE_PLAYING);
    push_carrier (source);
    g_assert_false (route.failed); g_assert_true (route.configured);
    g_assert_cmpint (route.restart_pending, ==, switched);
    /* As after any track switch, not before LG has settled, and once. */
    push_carrier (source);
    g_assert_cmpuint (route.restarts, ==, 0);
    g_assert_cmpuint (pushed_byte, ==, switched ? 0 : 0x5a);
    route.restart_after = 0;
    push_carrier (source);
    push_carrier (source);
    g_assert_cmpuint (route.restarts, ==, switched);
    g_assert_false (route.failed); g_assert_true (route.configured);
    g_assert_false (route.restart_pending);
    g_assert_cmpuint (pushed_byte, ==, 0x5a);
    unwire (&route, pad, source);
  }
}

/* A track switch: the route arms on the new track's first frame while the
 * previous track's buffers are still queued in LG's playsink ahead of our caps
 * (a tester's G5: "armed on ADEC0", then "carrier arrived before renderer
 * caps" 8-22 ms later). Those buffers are not ours and pass untouched. */
static void stale_buffer_tests (void)
{
  LgRoute route;
  /* LG's sink pad has a template that takes PCM and the carrier; a templateless
   * pad would refuse the second caps (gst_pad_query_caps_default uses the current ones). */
  static GstStaticPadTemplate any_sink =
      GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  reset (&route); graph = after;
  GstPad *pad = gst_pad_new_from_static_template (&any_sink, "stale"), *source = gst_pad_new ("src", GST_PAD_SRC);
  gst_pad_set_event_function (pad, accept_event);
  gst_pad_set_chain_function (pad, accept_buffer);
  g_assert_true (gst_pad_set_active (pad, TRUE));
  g_assert_true (gst_pad_set_active (source, TRUE));
  g_assert_cmpint (gst_pad_link (source, pad), ==, GST_PAD_LINK_OK);
  /* The old track: decoded stereo PCM, flowing before the route exists. */
  GstCaps *pcm = gst_caps_from_string ("audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved");
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (source, gst_event_new_stream_start ("old"));
  gst_pad_push_event (source, gst_event_new_caps (pcm));
  gst_pad_push_event (source, gst_event_new_segment (&segment));
  gst_caps_unref (pcm);
  gst_pad_push (source, gst_buffer_new_allocate (NULL, 4096, NULL));
  /* The new track's decoder arms, as lgroute_arm does: the pad's caps are not the carrier. */
  route.waiting = TRUE;
  route.sinkpad = gst_object_ref (pad);
  route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
  route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, &route, NULL);
  g_assert_false (pad_has_carrier (pad));
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
  int formats_before = formats, checks_before = checks;
  /* Two more old buffers drain from LG's queue: untouched, and the route still waits. */
  for (int i = 0; i < 2; i++) {
    GstBuffer *old = gst_buffer_new_allocate (NULL, 4096, NULL);
    gst_buffer_memset (old, 0, 0x5a, 4096);
    g_assert_cmpint (gst_pad_push (source, old), ==, GST_FLOW_OK);
    g_assert_cmpuint (pushed_byte, ==, 0x5a);
  }
  g_assert_false (route.failed); g_assert_false (route.configured);
  g_assert_cmpint (checks, ==, checks_before);
  g_assert_false (((TestSink *) route.sink)->pcm);
  /* The new track reaches the sink: stream id, carrier caps, then carrier. */
  GstCaps *carrier_caps = lgroute_carrier_caps ();
  gst_pad_push_event (source, gst_event_new_stream_start ("new"));
  gst_pad_push_event (source, gst_event_new_caps (carrier_caps));
  gst_pad_push_event (source, gst_event_new_segment (&segment));
  gst_caps_unref (carrier_caps);
  g_assert_true (((TestSink *) route.sink)->pcm);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  push_carrier (source);
  g_assert_false (route.failed); g_assert_true (route.configured);
  g_assert_cmpint (formats, ==, formats_before + 1);
  g_assert_false (((TestSink *) route.sink)->pcm);   /* the first ES event left with the flag clear */
  /* LG's renderer still runs at the old track's pace (two testers' TVs, one a G3,
   * played every such carrier four times too slowly): it is restarted, once. */
  g_assert_true (route.restart_pending);
  /* Not at once: LG has just restarted the renderer itself for the new track.
   * A tester's TV froze twice, and once found no converter, when ours followed
   * 10-20 ms later. Until LG has settled the receiver gets silence. */
  push_carrier (source);
  g_assert_cmpuint (route.restarts, ==, 0);
  g_assert_true (route.restart_pending);
  g_assert_cmpuint (pushed_byte, ==, 0);
  route.restart_after = 0;
  push_carrier (source);
  g_assert_cmpuint (route.restarts, ==, 1);
  g_assert_false (route.failed); g_assert_true (route.configured);
  g_assert_cmpint (formats, ==, formats_before + 2);
  g_assert_false (((TestSink *) route.sink)->pcm);
  push_carrier (source);
  g_assert_true (((TestSink *) route.sink)->pcm);
  g_assert_false (route.restart_pending);
  g_assert_cmpuint (route.restarts, ==, 1);
  gchar *log = NULL;
  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "earlier stream still draining, passed through"));
  g_assert_nonnull (strstr (log, "track switch: restarting LG's renderer once the sink plays"));
  g_free (log);
  unwire (&route, pad, source);

  /* A second switch inside LG's queue (Dolby for under a second, then back):
   * the Dolby track's own caps are still queued behind the first track's
   * buffers when the route arms. They are not a replacement of our carrier. */
  reset (&route); graph = after;
  pad = gst_pad_new_from_static_template (&any_sink, "stale2"); source = gst_pad_new ("src", GST_PAD_SRC);
  gst_pad_set_event_function (pad, accept_event);
  gst_pad_set_chain_function (pad, accept_buffer);
  g_assert_true (gst_pad_set_active (pad, TRUE));
  g_assert_true (gst_pad_set_active (source, TRUE));
  g_assert_cmpint (gst_pad_link (source, pad), ==, GST_PAD_LINK_OK);
  pcm = gst_caps_from_string ("audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved");
  gst_pad_push_event (source, gst_event_new_stream_start ("first"));
  gst_pad_push_event (source, gst_event_new_caps (pcm));
  gst_pad_push_event (source, gst_event_new_segment (&segment));
  gst_caps_unref (pcm);
  gst_pad_push (source, gst_buffer_new_allocate (NULL, 4096, NULL));
  route.waiting = TRUE;
  route.sinkpad = gst_object_ref (pad);
  route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
  route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, &route, NULL);
  gst_pad_push (source, gst_buffer_new_allocate (NULL, 4096, NULL));
  GstCaps *dolby = gst_caps_from_string ("audio/x-raw,format=S32LE,rate=48000,channels=10,layout=interleaved");
  gst_pad_push_event (source, gst_event_new_stream_start ("dolby"));
  gst_pad_push_event (source, gst_event_new_caps (dolby));
  gst_caps_unref (dolby);
  g_assert_cmpint (gst_pad_push (source, gst_buffer_new_allocate (NULL, 4096, NULL)), ==, GST_FLOW_OK);
  g_assert_false (route.failed); g_assert_nonnull (route.sink);
  carrier_caps = lgroute_carrier_caps ();
  gst_pad_push_event (source, gst_event_new_stream_start ("back"));
  gst_pad_push_event (source, gst_event_new_caps (carrier_caps));
  gst_caps_unref (carrier_caps);
  push_carrier (source);
  g_assert_false (route.failed); g_assert_true (route.configured);
  /* Once our caps are there, another format does replace the carrier. */
  pcm = gst_caps_from_string ("audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved");
  gst_pad_push_event (source, gst_event_new_caps (pcm));
  gst_caps_unref (pcm);
  g_assert_true (route.failed); g_assert_null (route.sink);
  gst_pad_unlink (source, pad);
  gst_object_unref (source); gst_object_unref (pad);
}
