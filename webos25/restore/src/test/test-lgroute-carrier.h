/* Carrier, mixer-state and arming tests for lgroute.c (the cases that were inline in main).
 * Part of test-lgroute.c: included after test-lgroute-harness.h, so it shares that
 * translation unit (lgroute.c is #included there with its I/O replaced) and its state.
 * Not compiled on its own. */

static void carrier_tests (void)
{
  LgRoute route;
  reset (&route);
  g_assert_false (verified_sink (route.sink));
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); g_assert_cmpint (formats, ==, 0);
  lgroute_disarm (&route);

  reset (&route);
  g_assert_cmpint (caps_event (&route), ==, GST_PAD_PROBE_OK);
  g_assert_true (((TestSink *) route.sink)->pcm);
  graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_true (route.configured); g_assert_false (((TestSink *) route.sink)->pcm);
  g_assert_cmpint (graph_reads, ==, 0);
  g_assert_cmpint (formats, ==, 1);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (((TestSink *) route.sink)->pcm);
  /* The mixer state is read on every carrier buffer, not once per 250 ms. */
  g_assert_cmpint (checks, ==, 2);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (checks, ==, 3);
  /* The same carrier caps again (a resume resends them) keep the route. */
  g_assert_cmpint (caps_event (&route), ==, GST_PAD_PROBE_OK);
  g_assert_false (route.failed);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  lgroute_disarm (&route);

  reset (&route); caps_event (&route); graph = before;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);

  reset (&route); caps_event (&route);
    gchar *ambiguous = replace_text (after, "}\n",
      "rts_0425000b_000000001891f88e_out0 -> srcbin_04260027_00000000ad31c67e_in0;\n"
      "srcbin_04260027_00000000ad31c67e_out0 -> lipsync_04230036_00000000b582ed71_in0;\n}\n");
  graph = ambiguous;
  int old_formats = formats;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_cmpint (formats, ==, old_formats);
  lgroute_disarm (&route); g_free (ambiguous);

  reset (&route); caps_event (&route); graph = after; writes_ok = FALSE;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);
}

static void mix_state_tests (void)
{
  LgRoute route;

  reset (&route); caps_event (&route); graph = after; short_write = TRUE;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);

  /* eARC unavailable gets the second a mix gets: a tester's TrueHD route failed
   * on one such reading as LG switched tracks. The log names what was read. */
  reset (&route); caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_unlink (ROUTE_LOG);
  unmixed_result = -1;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent); g_assert_false (route.failed);
  unmixed_result = 1;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent); g_assert_cmpint (route.mixed_since, ==, 0);
  unmixed_result = -1;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  route.mixed_since -= G_TIME_SPAN_SECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed);
  g_assert_cmpstr (route.reason, ==, "eARC Pass Through unavailable (Sndout EARC OnOff is 0, not on)");
  {
    gchar *text = NULL;
    g_assert_true (g_file_get_contents (ROUTE_LOG, &text, NULL, NULL));
    g_assert_nonnull (strstr (text, "eARC Pass Through unavailable (Sndout EARC OnOff is 0, not on), sending silence"));
    g_assert_nonnull (strstr (text, "failed, decoding instead: eARC Pass Through unavailable (Sndout EARC OnOff is 0, not on)\n"));
    g_free (text);
  }
  lgroute_disarm (&route);

  /* A brief LG policy rewrite is tolerated; a lasting mix falls back. */
  reset (&route); caps_event (&route); graph = after; unmixed_result = 0;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (route.mixed_since, !=, 0);
  unmixed_result = 1; route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (route.mixed_since, ==, 0);
  unmixed_result = 0; route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  route.mixed_since -= G_TIME_SPAN_SECOND; route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);   /* the lease's second */
  g_assert_true (lease_open);
  route.mixed_since -= G_TIME_SPAN_SECOND; route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); g_assert_cmpstr (route.reason, ==, "LG keeps eARC mixing on");
  lgroute_disarm (&route);

  /* The preroll wait is not LG mixing for a second: a G2 configured its DTS-HD
   * route at 00:11:51.245, got its next buffer at 00:11:52.975 and gave up on
   * it. That buffer starts the second. */
  reset (&route); caps_event (&route); graph = after; unmixed_result = 0;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  route.mixed_since -= 1730 * G_TIME_SPAN_MILLISECOND; route.last_push -= 1730 * G_TIME_SPAN_MILLISECOND;
  route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (route.failed); g_assert_true (last_silent);
  route.mixed_since -= G_TIME_SPAN_SECOND; route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);   /* the lease's second */
  route.mixed_since -= G_TIME_SPAN_SECOND; route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
  g_assert_cmpstr (route.reason, ==, "LG keeps eARC mixing on");
  lgroute_disarm (&route);

  /* Carrier is silence until LG unmixes. */
  reset (&route);
  caps_event (&route); graph = after;
  unmixed_result = 0;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  unmixed_result = 1;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  lgroute_disarm (&route);

  reset (&route); caps_event (&route); graph = after; receiver = FALSE;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent); g_assert_false (route.failed);
  route.mixed_since -= G_TIME_SPAN_SECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
  g_assert_cmpstr (route.reason, ==, "eARC Pass Through unavailable (sound output is not a receiver)");
  lgroute_disarm (&route);

  /* No list of modules at all: decode. */
  reset (&route); graph = after; graph_ok = FALSE;
  g_assert_cmpint (g_rename (LGROUTE_INSTANCES, LGROUTE_INSTANCES "-gone"), ==, 0);
  g_assert_cmpint (caps_event (&route), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);
  g_assert_cmpint (g_rename (LGROUTE_INSTANCES "-gone", LGROUTE_INSTANCES), ==, 0);
}

static void arm_tests (void)
{
  /* A track that gave up refuses to arm and the route log says why; a route
   * reset for the next track (dtsdec does this on a switch) checks again. */
  {
    LgRoute fresh;
    lgroute_init (&fresh, NULL);
    fresh.failed = TRUE;
    fresh.reason = "LG plays the carrier too slowly";
    g_assert_false (lgroute_arm (&fresh));
    lgroute_init (&fresh, NULL);
    g_assert_false (fresh.failed);
    receiver = FALSE;
    g_assert_false (lgroute_arm (&fresh));
    g_assert_true (g_file_set_contents (LGROUTE_PT, "", 0, NULL));
    g_assert_false (lgroute_arm (&fresh));
    g_assert_true (g_file_set_contents (LGROUTE_HD, "", 0, NULL));
    g_assert_false (lgroute_arm (&fresh));
    arc_output = TRUE;
    g_assert_false (lgroute_arm (&fresh));
    arc_output = FALSE;
    g_unlink (LGROUTE_PT); g_unlink (LGROUTE_HD);
    receiver = TRUE;
    gchar *refusals = NULL;
    g_assert_true (g_file_get_contents (ROUTE_LOG, &refusals, NULL, NULL));
    g_assert_nonnull (strstr (refusals, "not armed: gave up earlier on this track (LG plays the carrier too slowly)"));
    g_assert_nonnull (strstr (refusals, "not armed: Send DTS to a receiver is off\n"));
    g_assert_nonnull (strstr (refusals, "not armed: Full DTS-HD / TrueHD is off\n"));
    g_assert_nonnull (strstr (refusals, "not armed: sound output is not ARC/eARC\n"));
    g_assert_nonnull (strstr (refusals, "not armed: Digital Sound Out is not on Pass Through\n"));
    g_free (refusals);
  }
  /* No LG sink: the route log says what the pipeline holds and what state it is in. */
  {
    GstElement *pipeline = gst_pipeline_new ("player"), *decoder = gst_bin_new ("decoder");
    GstElement *other = gst_element_factory_make ("fakesink", NULL);
    g_assert_nonnull (other);
    gst_bin_add_many (GST_BIN (pipeline), decoder, other, NULL);
    LgRoute fresh;
    lgroute_init (&fresh, decoder);
    g_assert_false (lgroute_arm (&fresh));
    gchar *refusal = NULL;
    g_assert_true (g_file_get_contents (ROUTE_LOG, &refusal, NULL, NULL));
    g_assert_nonnull (strstr (refusal, "not armed: 0 verified LG sinks in the pipeline "
        "(0 audiosink elements; player is NULL, going VOID_PENDING; sinks: fakesink)"));
    g_free (refusal);
    gst_object_unref (pipeline);
  }
  /* The first frame can come before playsink has built its audio chain (a
   * tester's DTS:X opened as core DTS; a G5's sink came 100-300 ms later):
   * arming waits for an audiosink instead of refusing at once. */
  {
    GstElement *pipeline = gst_pipeline_new ("player"), *decoder = gst_bin_new ("decoder");
    gst_bin_add (GST_BIN (pipeline), decoder);
    g_assert_true (gst_element_register (NULL, "audiosink", GST_RANK_NONE, test_sink_get_type ()));
    LgRoute fresh;
    lgroute_init (&fresh, decoder);
    /* Not while the pipeline is closing: a tester's log had the wait run for
     * 1.75 s after a file was closed ("playbin3-0 is READY, going NULL"). */
    gint64 start = g_get_monotonic_time ();
    g_assert_false (lgroute_arm (&fresh));
    g_assert_cmpint (g_get_monotonic_time () - start, <, 100 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PAUSED), !=, GST_STATE_CHANGE_FAILURE);
    GThread *late = g_thread_new ("late-sink", add_sink_late, pipeline);
    start = g_get_monotonic_time ();
    g_assert_false (lgroute_arm (&fresh));   /* found, but not LG's verified build */
    gint64 waited = g_get_monotonic_time () - start;
    g_thread_join (late);
    g_assert_cmpint (waited, >=, 100 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint (waited, <, 500 * G_TIME_SPAN_MILLISECOND);
    gchar *refusal = NULL;
    g_assert_true (g_file_get_contents (ROUTE_LOG, &refusal, NULL, NULL));
    g_assert_nonnull (strstr (refusal, "(1 audiosink elements; player is"));
    g_free (refusal);
    gst_element_set_state (pipeline, GST_STATE_NULL);
    gst_object_unref (pipeline);
  }
  /* A tester's TrueHD to DTS switch read eARC unavailable once and the DTS track
   * stayed core only and silent. At a track switch (LG's sink already has caps)
   * eARC is read again for up to 500 ms; a first play does not wait. */
  {
    static GstStaticPadTemplate any =
        GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
    GstElement *pipeline = gst_pipeline_new ("player"), *decoder = gst_bin_new ("decoder");
    GstElement *sink = gst_element_factory_make ("audiosink", NULL);
    GstPad *input = gst_pad_new_from_static_template (&any, "sink"), *feed = gst_pad_new ("feed", GST_PAD_SRC);
    gst_pad_set_event_function (input, accept_event);
    gst_element_add_pad (sink, input);
    gst_bin_add_many (GST_BIN (pipeline), decoder, sink, NULL);
    g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PAUSED), !=, GST_STATE_CHANGE_FAILURE);
    g_assert_true (gst_pad_set_active (feed, TRUE));
    g_assert_cmpint (gst_pad_link (feed, input), ==, GST_PAD_LINK_OK);
    LgRoute fresh;
    lgroute_init (&fresh, decoder);
    gchar *text = NULL;

    /* First play: no caps on LG's sink, refused at once, with the reason. */
    g_unlink (ROUTE_LOG);
    unmixed_result = -1;
    gint64 start = g_get_monotonic_time ();
    g_assert_false (lgroute_arm (&fresh));
    g_assert_cmpint (g_get_monotonic_time () - start, <, 100 * G_TIME_SPAN_MILLISECOND);
    g_assert_true (g_file_get_contents (ROUTE_LOG, &text, NULL, NULL));
    g_assert_nonnull (strstr (text, "not armed: eARC Pass Through unavailable (Sndout EARC OnOff is 0, not on)\n"));
    g_assert_null (strstr (text, "track switch"));
    g_free (text);

    /* The earlier track played: a passing reading is waited out. */
    GstCaps *pcm = gst_caps_from_string ("audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved");
    gst_pad_push_event (feed, gst_event_new_stream_start ("old"));
    gst_pad_push_event (feed, gst_event_new_caps (pcm));
    gst_caps_unref (pcm);
    g_unlink (ROUTE_LOG);
    unmixed_result = 1; unavailable_reads = 3;
    start = g_get_monotonic_time ();
    lgroute_arm (&fresh);   /* goes on to the sink, which is not LG's verified build */
    gint64 waited = g_get_monotonic_time () - start;
    g_assert_cmpint (waited, >=, 100 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint (waited, <, 400 * G_TIME_SPAN_MILLISECOND);
    g_assert_true (g_file_get_contents (ROUTE_LOG, &text, NULL, NULL));
    g_assert_nonnull (strstr (text, "track switch: eARC Pass Through unavailable (Sndout EARC OnOff is 0, not on), "
        "read again for "));
    g_assert_nonnull (strstr (text, " ms: unmixed\n"));
    g_assert_null (strstr (text, "not armed: eARC"));
    g_assert_nonnull (strstr (text, "not armed: 0 verified LG sinks"));
    g_free (text);

    /* One that lasts gives up after 500 ms. */
    g_unlink (ROUTE_LOG);
    unmixed_result = -1;
    start = g_get_monotonic_time ();
    g_assert_false (lgroute_arm (&fresh));
    waited = g_get_monotonic_time () - start;
    g_assert_cmpint (waited, >=, 500 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint (waited, <, 700 * G_TIME_SPAN_MILLISECOND);
    g_assert_true (g_file_get_contents (ROUTE_LOG, &text, NULL, NULL));
    g_assert_nonnull (strstr (text, " ms: unavailable (Sndout EARC OnOff is 0, not on)\n"));
    g_assert_nonnull (strstr (text, "not armed: eARC Pass Through unavailable (Sndout EARC OnOff is 0, not on)\n"));
    g_free (text);

    /* Not while the pipeline closes. */
    GST_STATE_TARGET (pipeline) = GST_STATE_READY;
    start = g_get_monotonic_time ();
    g_assert_false (lgroute_arm (&fresh));
    g_assert_cmpint (g_get_monotonic_time () - start, <, 100 * G_TIME_SPAN_MILLISECOND);
    GST_STATE_TARGET (pipeline) = GST_STATE_PAUSED;

    unmixed_result = 1;
    gst_pad_unlink (feed, input);
    gst_object_unref (feed);
    gst_element_set_state (pipeline, GST_STATE_NULL);
    gst_object_unref (pipeline);
  }
}
