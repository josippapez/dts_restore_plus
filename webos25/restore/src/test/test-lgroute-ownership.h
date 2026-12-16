/* Graph, sink hand-off and renderer ownership tests for lgroute.c.
 * Part of test-lgroute.c: included after test-lgroute-harness.h, so it shares that
 * translation unit (lgroute.c is #included there with its I/O replaced) and its state.
 * Not compiled on its own. */

static void handoff_tests (void)
{
  for (unsigned sequence = 0; sequence < 3; sequence++) {
    LgRoute route;
    reset (&route);
    TestSink *sink = (TestSink *) g_object_ref (route.sink);
    g_assert_cmpint (caps_event (&route), ==, GST_PAD_PROBE_OK);
    graph = after;
    g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
    GstPad *pad = gst_pad_new ("handoff", GST_PAD_SINK);
    gst_pad_set_active (pad, TRUE);
    route.sinkpad = gst_object_ref (pad);
    route.events = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
        event_probe, &route, NULL);
    route.buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER,
        buffer_probe, &route, NULL);
    gst_pad_send_event (pad, gst_event_new_stream_start ("replacement"));
    GstCaps *caps = gst_caps_from_string (sequence == 0 ? "audio/x-ac3" :
        sequence == 1 ? "audio/x-raw,format=S16LE,rate=48000,channels=2,layout=interleaved" :
        "audio/x-eac3");
    gst_pad_send_event (pad, gst_event_new_caps (caps));
    gst_caps_unref (caps);
    GstEvent *sticky = gst_pad_get_sticky_event (pad, GST_EVENT_CAPS, 0);
    g_assert_nonnull (sticky);
    gst_event_unref (sticky);
    g_assert_null (route.sink);
    g_assert_cmpuint (route.events + route.buffers, ==, 0);
    g_assert_false (sink->pcm);
    lgroute_disarm (&route);
    gst_pad_set_active (pad, FALSE);
    gst_object_unref (pad);
    gst_object_unref (sink);
  }
  LgRoute route;
  reset (&route);
  TestSink *sink = (TestSink *) g_object_ref (route.sink);
  caps_event (&route);
  g_assert_true (sink->pcm);
  lgroute_disarm (&route);
  g_assert_false (sink->pcm);
  gst_object_unref (sink);
}

static void graph_tests (void)
{
  gchar uid[9] = "";
  g_assert_true (lgroute_bypass_converter (after, NULL, uid));
  g_assert_cmpstr (uid, ==, "04260026");
  g_assert_false (lgroute_bypass_converter (before, NULL, uid));
  /* the main head is srcbin -> lipsync without an rts; it is never chosen */
  gchar *changed = replace_text (after, "rts_0425000a_000000001891f88e_out0 ->", "queue_0418000a_000000001891f88e_out0 ->");
  g_assert_false (lgroute_bypass_converter (changed, NULL, uid));
  g_free (changed);
  changed = replace_text (after, "}\n",
      "rts_042500ff_0000000000000001_out0 -> srcbin_042600ff_0000000000000002_in0;\n"
      "srcbin_042600ff_0000000000000001_out0 -> lipsync_042300ff_0000000000000002_in0;\n}\n");
  g_assert_false (lgroute_bypass_converter (changed, NULL, uid));
  g_assert_true (lgroute_bypass_converter (changed, "04230035", uid));
  g_assert_cmpstr (uid, ==, "04260026");
  g_assert_true (lgroute_bypass_converter (changed, "042300ff", uid));
  g_assert_cmpstr (uid, ==, "042600ff");
  g_assert_false (lgroute_bypass_converter (changed, "04230034", uid));
  g_free (changed);
  changed = replace_text (after, "rts_0425000a_000000001891f88e_out0 ->", "gluepw_08130001_out ->");
  g_assert_false (lgroute_bypass_converter (changed, NULL, uid));
  g_free (changed);
}

/* Another loaded pipeline's bypass chain in LG's graph. A tester's movie found
 * two after the app's sample player had left one, and decoded ("bypass
 * converter missing, ambiguous, or not configurable"). The renderer's own
 * descriptor says which chain is ours. /proc/self/fd is Linux's. */
static void ownership_tests (void)
{
#ifdef __linux__
  LgRoute route;
  gchar *two = replace_text (after, "}\n",
      "rts_042500ff_0000000000000001_out0 -> srcbin_042600ff_0000000000000002_in0;\n"
      "srcbin_042600ff_0000000000000001_out0 -> lipsync_042300ff_0000000000000002_in0;\n}\n");
  int device = open (LGROUTE_AREN, O_RDWR | O_CREAT, 0600);
  g_assert_cmpint (device, >=, 0);

  /* The kernel cannot say: two chains still refuse. */
  reset (&route); caps_event (&route); graph = two;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);

  /* It names our lipsync: the converter feeding it is the one configured
   * (write_property checks the path). */
  reset (&route); caps_event (&route); graph = two; aren_tail = 0x04230035;
  int formats_before = formats;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_true (route.configured); g_assert_cmpstr (route.converter, ==, "04260026");
  g_assert_cmpint (formats, ==, formats_before + 1);
  lgroute_disarm (&route);

  /* Ours is LG's ES bypass (queue -> lipsync), so LG built no PCM bypass for
   * this renderer: the one chain in the graph is the other pipeline's. */
  gchar *theirs = replace_text (after, "}\n",
      "queue_04180027_0000000000000001_out0 -> lipsync_04230029_0000000000000002_in0;\n}\n");
  reset (&route); caps_event (&route); graph = theirs; aren_tail = 0x04230029;
  formats_before = formats;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); g_assert_cmpint (formats, ==, formats_before);
  lgroute_disarm (&route);

  /* A number that is no lipsync in the graph says nothing: the one chain, as before. */
  reset (&route); caps_event (&route); graph = after; aren_tail = 0x12345678;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpstr (route.converter, ==, "04260026");
  lgroute_disarm (&route);

  /* Two descriptors on the device: which is the sink's is not ours to guess. */
  int second = open (LGROUTE_AREN, O_RDWR);
  g_assert_cmpint (second, >=, 0);
  reset (&route); caps_event (&route); graph = two; aren_tail = 0x04230035;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
  lgroute_disarm (&route);
  close (second); close (device);

  gchar *log = NULL;
  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "configured converter 04260026 of this renderer"));
  g_assert_nonnull (strstr (log, "this renderer's bypass (lipsync 04230029) has no PCM converter"));
  g_free (log); g_free (two); g_free (theirs);
#endif
}
