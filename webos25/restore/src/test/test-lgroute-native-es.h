/* Native ES transport tests for lgroute.c.
 * Part of test-lgroute.c: included after test-lgroute-harness.h, so it shares that
 * translation unit (lgroute.c is #included there with its I/O replaced) and its state.
 * Not compiled on its own. */

#ifdef __linux__
static const char native_graph[] =
    "digraph {\nqueue_04180027_0000000000000001_out0 -> lipsync_04230029_0000000000000002_in0;\n}\n";

/* A resume onto a saved track: the default track configures, the seek flushes
 * twice and the saved track's stream follows within half a second. */
static void native_es_resume (LgRoute *route, GstPad **pad, GstPad **source)
{
  reset (route);
  route->native_es = TRUE;
  g_unlink (ROUTE_LOG);
  wire (route, pad, source);
  graph = native_graph;
  aren_tail = 0x04230029;
  push_carrier (*source);
  g_assert_true (route->configured);
  g_assert_true (lease_open);
  g_assert_cmpint (gst_element_set_state (route->sink, GST_STATE_PLAYING), ==, GST_STATE_CHANGE_SUCCESS);
  for (int flush = 0; flush < 2; flush++) {
    gst_pad_push_event (*source, gst_event_new_flush_start ());
    gst_pad_push_event (*source, gst_event_new_flush_stop (TRUE));
  }
  g_assert_true (route->native_es);
  g_assert_false (route->restart_pending);
  gst_pad_push_event (*source, gst_event_new_stream_start ("saved-track"));
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (*source, gst_event_new_segment (&segment));
}

static void native_es_resume_tests (void)
{
  LgRoute route;
  GstPad *pad, *source;
  /* A tester's C2 went silent there on native ES and played on the PCM carrier:
   * the saved track runs on that, with the lease gone and LG's renderer restarted. */
  g_assert_true (g_file_set_contents (LGROUTE_HD_PROBES, "2\n", -1, NULL));
  native_es_resume (&route, &pad, &source);
  g_assert_false (route.native_es);
  g_assert_false (lease_open);
  g_assert_true (route.restart_pending);
  g_assert_true (((TestSink *) route.sink)->pcm);   /* set before LG's sink reopens */
  graph = after;
  aren_tail = 0;
  int formats_before = formats;
  push_carrier (source);
  g_assert_false (route.failed);
  g_assert_true (route.configured);
  g_assert_false (route.restart_pending);
  g_assert_cmpint (route.restarts, ==, 1);
  g_assert_cmpint (formats, ==, formats_before + 1);
  g_assert_false (lease_open);
  g_assert_false (carrier_native);
  gchar *id = pad_stream_id (pad);
  g_assert_cmpstr (id, ==, "saved-track" RESTART_TAG "1");
  g_free (id);
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
  push_carrier (source);
  g_assert_cmpint (pushed_byte, ==, 0x5a);
  g_assert_true (((TestSink *) route.sink)->pcm);
  unwire (&route, pad, source);
  /* LG's own kernel takes DTS-HD: the saved track stays on native ES. */
  g_assert_true (g_file_set_contents (LGROUTE_HD_PROBES, "0\n", -1, NULL));
  native_es_resume (&route, &pad, &source);
  g_assert_true (route.native_es);
  g_assert_true (lease_open);
  g_assert_false (route.restart_pending);
  unwire (&route, pad, source);
  g_unlink (LGROUTE_HD_PROBES);
}

/* The app's looped TrueHD test ran seven times too slowly from its second play
 * on, on a C2 and a C3: LG kept its renderer over the end (#147, #150). Every
 * replay restarts it and stays on native ES. */
static void native_es_replay_tests (void)
{
  LgRoute route;
  GstPad *pad, *source;
  reset (&route);
  route.native_es = TRUE;
  graph = native_graph;
  aren_tail = 0x04230029;
  wire (&route, &pad, &source);
  gst_element_set_state (route.sink, GST_STATE_PLAYING);
  push_carrier (source);
  push_carrier (source);
  g_assert_true (route.configured);
  g_assert_cmpint (route.restarts, ==, 0);
  for (int play = 2; play <= 4; play++) {
    GstElement *sink = gst_object_ref (route.sink);
    lgroute_disarm (&route);                        /* the decoder's EOS */
    g_assert_false (lease_open);
    route.replay = TRUE;
    route.sink = sink; route.sinkpad = gst_object_ref (pad); route.lease = 2;
    g_strlcpy (route.resource, "ADEC1", sizeof route.resource);
    route.events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, &route, NULL);
    route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, &route, NULL);
    gulong listener = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
    arm_on_carrier (&route, pad);
    route.replay = FALSE;                           /* as lgroute_arm leaves it */
    g_assert_true (route.restart_pending);
    gst_element_set_state (route.sink, GST_STATE_PAUSED);
    push_carrier (source);
    g_assert_cmpint (pushed_byte, ==, 0);           /* quiet until it plays, and still ES */
    g_assert_true (pushed_es);
    g_assert_true (route.restart_pending);
    gst_element_set_state (route.sink, GST_STATE_PLAYING);
    push_carrier (source);
    g_assert_false (route.failed); g_assert_false (route.restart_pending);
    g_assert_true (route.configured); g_assert_true (route.native_es);
    g_assert_true (lease_open);
    g_assert_false (((TestSink *) route.sink)->pcm);
    gchar *id = pad_stream_id (pad), *expected = g_strdup_printf ("movie" RESTART_TAG "%d", play - 1);
    g_assert_cmpstr (id, ==, expected);
    g_free (id); g_free (expected);
    push_carrier (source);
    g_assert_cmpint (pushed_byte, ==, 0x5a);
    g_assert_true (pushed_es);
    /* Nothing else restarts native ES, a seek included. */
    gst_pad_push_event (source, gst_event_new_flush_start ());
    gst_pad_push_event (source, gst_event_new_flush_stop (TRUE));
    GstSegment segment;
    gst_segment_init (&segment, GST_FORMAT_TIME);
    gst_pad_push_event (source, gst_event_new_segment (&segment));
    g_assert_false (restart_wanted (&route, "track switch"));
    push_carrier (source);
    g_assert_false (route.failed);
    g_assert_cmpint (route.restarts, ==, 1);
    gst_pad_remove_probe (pad, listener);
  }
  unwire (&route, pad, source);
}
#endif

static void native_es_tests (void)
{
  LgRoute selected;
  g_assert_true (g_file_set_contents (LGROUTE_RUN "/native-es", "", -1, NULL));
  lgroute_init (&selected, NULL);
  g_assert_true (selected.native_es);
  g_unlink (LGROUTE_RUN "/native-es");
  lgroute_init (&selected, NULL);
  g_assert_false (selected.native_es);
  /* A track switch (the sink holds another codec's caps) takes native ES only
   * where LG's kernel takes DTS-HD itself (earc_route placed no status probes):
   * a G5, where it places them, played a native ES DTS:X switch silent. */
  static GstStaticPadTemplate any_sink =
      GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  GstPad *sinkpad = gst_pad_new_from_static_template (&any_sink, "switch"), *src = gst_pad_new ("src", GST_PAD_SRC);
  gst_pad_set_event_function (sinkpad, accept_event);
  g_assert_true (gst_pad_set_active (sinkpad, TRUE));
  g_assert_true (gst_pad_set_active (src, TRUE));
  g_assert_cmpint (gst_pad_link (src, sinkpad), ==, GST_PAD_LINK_OK);
  g_assert_true (g_file_set_contents (LGROUTE_HD_PROBES, "0\n", -1, NULL));
  g_assert_false (switch_native_es (sinkpad));   /* a fresh play */
  GstCaps *ac3 = gst_caps_from_string ("audio/x-raw,format=S16LE,rate=48000,channels=10,layout=interleaved,codec=(uint)2,acmod=(uint)7");
  gst_pad_push_event (src, gst_event_new_stream_start ("ac3"));
  g_assert_true (gst_pad_push_event (src, gst_event_new_caps (ac3)));
  gst_caps_unref (ac3);
  g_assert_true (switch_native_es (sinkpad));
  g_assert_true (g_file_set_contents (LGROUTE_HD_PROBES, "2\n", -1, NULL));
  g_assert_false (switch_native_es (sinkpad));
  g_unlink (LGROUTE_HD_PROBES);   /* module not loaded */
  g_assert_false (switch_native_es (sinkpad));
  g_assert_true (g_file_set_contents (LGROUTE_HD_PROBES, "0\n", -1, NULL));
  /* A sink still holding the carrier keeps the last carrier's transport. */
  GstCaps *carrier_caps = lgroute_carrier_caps ();
  g_assert_true (gst_pad_push_event (src, gst_event_new_caps (carrier_caps)));
  gst_caps_unref (carrier_caps);
  carrier_native = FALSE;
  g_assert_false (switch_native_es (sinkpad));
  g_unlink (LGROUTE_HD_PROBES);
  carrier_native = TRUE;
  g_assert_true (switch_native_es (sinkpad));
  carrier_native = FALSE;
  gst_pad_unlink (src, sinkpad);
  gst_object_unref (src); gst_object_unref (sinkpad);
#ifdef __linux__
  int device = open (LGROUTE_AREN, O_RDWR | O_CREAT, 0600);
  g_assert_cmpint (device, >=, 0);
  LgRoute route;
  g_assert_cmpint (g_mkdir_with_parents (LGROUTE_INSTANCES "/04230029", 0700), ==, 0);
  reset (&route);
  route.native_es = TRUE;
  caps_event (&route);
  g_assert_false (((TestSink *) route.sink)->pcm);
  graph = "digraph {\nqueue_04180027_0000000000000001_out0 -> lipsync_04230029_0000000000000002_in0;\n}\n";
  aren_tail = 0x04230029;
  int formats_before = formats;
  carrier_native = FALSE;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_true (carrier_native);   /* a replay on this carrier stays native */
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_false (((TestSink *) route.sink)->pcm);
  g_assert_cmpint (formats, ==, formats_before);
  g_assert_true (lease_open);
  send_event (&route, gst_event_new_flush_stop (TRUE));
  g_assert_false (route.failed);
  g_assert_false (route.restart_pending);
  g_assert_false (restart_wanted (&route, "track switch"));
  g_assert_cmpint (route.restarts, ==, 0);
  route.configured_at -= 2 * G_TIME_SPAN_SECOND;   /* a track switch well into playback */
  send_event (&route, gst_event_new_stream_start ("native-next-track"));
  caps_event (&route);
  route.draining = TRUE;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_false (route.restart_pending);
  g_assert_cmpint (route.restarts, ==, 0);
  g_assert_cmpint (formats, ==, formats_before);
  send_event (&route, gst_event_new_eos ());
  g_assert_true (lease_open);
  lgroute_disarm (&route);
  g_assert_false (lease_open);
  /* The first play after boot: LG's renderer opened while Digital Sound Out
   * read "auto" and left eARC on PCM, and this TV has not shown its bypass yet.
   * The lease is held and the status says mixed: LG is asked once to route it
   * again, the carrier is not silenced, and nothing is failed. */
  g_unlink (BYPASS_SEEN);
  g_assert_true (g_file_set_contents (LGROUTE_SNDOUT, ARC_STATUS ("PCM"), -1, NULL));
  reset (&route);
  route.native_es = TRUE;
  caps_event (&route);
  graph = "digraph {\nqueue_04180027_0000000000000001_out0 -> lipsync_04230029_0000000000000002_in0;\n}\n";
  aren_tail = 0x04230029;
  g_unlink (ROUTE_LOG);
  int first_unmixes = unmixes;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_true (lease_open);
  g_assert_cmpint (unmixes, ==, first_unmixes + 1);
  g_assert_false (last_silent);
  route.next_check = 0;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (unmixes, ==, first_unmixes + 1);
  g_assert_false (last_silent);
  g_assert_false (route.failed);
  g_assert_false (g_file_test (BYPASS_SEEN, G_FILE_TEST_EXISTS));
  gchar *first_log = NULL;
  g_assert_true (g_file_get_contents (ROUTE_LOG, &first_log, NULL, NULL));
  g_assert_nonnull (strstr (first_log, "LG has eARC mixed, asking LG to route it again; LG output: "
      "ArcMode=BYPASS OutputCodec=PCM"));
  g_free (first_log);
  lgroute_disarm (&route);
  g_unlink (LGROUTE_SNDOUT);
  reset (&route);
  route.native_es = TRUE;
  caps_event (&route);
  graph = "digraph {\nqueue_04180027_0000000000000001_out0 -> lipsync_04230029_0000000000000002_in0;\n}\n";
  aren_tail = 0;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_false (lease_open);
  lgroute_disarm (&route);
  reset (&route);
  route.native_es = TRUE;
  caps_event (&route);
  aren_tail = 0x04230030;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_false (lease_open);
  lgroute_disarm (&route);
  reset (&route);
  route.native_es = TRUE;
  caps_event (&route);
  graph = after;
  aren_tail = 0x04230035;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_cmpint (formats, ==, formats_before);
  lgroute_disarm (&route);
  native_es_resume_tests ();
  native_es_replay_tests ();
  g_rmdir (LGROUTE_INSTANCES "/04230029");
  close (device);
#endif
}
