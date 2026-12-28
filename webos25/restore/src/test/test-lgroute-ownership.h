/* Sink hand-off and renderer ownership tests for lgroute.c.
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

/* Another loaded pipeline's PCM bypass, there before ours. */
#define THEIRS "rts_042500ff_0000000000000001_out0 -> srcbin_042600ff_0000000000000002_in0;\n" \
    "srcbin_042600ff_0000000000000001_out0 -> lipsync_042300ff_0000000000000002_in0;\n}\n"

/* The first carrier buffer of a start where LG built what built_now says, with
 * other pipelines' modules in there_before. */
static GstPadProbeReturn start (LgRoute *route, const char *there_before, const char *built_now, guint32 tail)
{
  reset (route);
  graph = there_before;
  g_assert_cmpint (caps_event (route), ==, GST_PAD_PROBE_OK);
  graph = built_now; aren_tail = tail;
  return carrier (route, TRUE);
}

static void assert_converter (LgRoute *route, guint32 uid)
{
  gchar *text = g_strdup_printf ("%08x", built (uid));
  g_assert_true (route->configured);
  g_assert_cmpstr (route->converter, ==, text);
  g_free (text);
}

static void assert_logged (const gchar *format, guint32 uid)
{
  gchar *log = NULL, *line = g_strdup_printf (format, built (uid));
  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, line));
  g_free (log); g_free (line);
}

/* Another loaded pipeline's bypass chain. A tester's movie found two after the
 * app's sample player had left one, and decoded ("bypass converter missing,
 * ambiguous, or not configurable"). The renderer's own descriptor says which chain
 * is ours. /proc/self/fd is Linux's. */
static void ownership_tests (void)
{
#ifdef __linux__
  LgRoute route;
  static const char theirs[] = "digraph {\n" THEIRS;
  gchar *two = replace_text (after, "}\n", THEIRS);
  int device = open (LGROUTE_AREN, O_RDWR | O_CREAT, 0600);
  g_assert_cmpint (device, >=, 0);

  /* The kernel cannot say: two chains still refuse, whichever was there first. */
  g_assert_cmpint (start (&route, theirs, two, 0), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);
  g_assert_cmpint (start (&route, before, two, 0), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);

  /* It names our lipsync: the converter LG made with it is the one configured
   * (write_property checks the path). */
  int formats_before = formats;
  g_unlink (ROUTE_LOG);
  g_assert_cmpint (start (&route, theirs, two, 0x04230035), ==, GST_PAD_PROBE_OK);
  assert_converter (&route, 0x04260026);
  assert_logged ("configured converter %08x of this renderer\n", 0x04260026);
  g_assert_cmpint (formats, ==, formats_before + 1);
  g_assert_cmpint (graph_reads, ==, 0);

  /* LG kept the renderer (nothing is new): its converter is still the one. */
  lgroute_disarm (&route);
  reset (&route); graph = two; aren_tail = 0x04230035;
  before_renderer (); route.first = TRUE;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  assert_converter (&route, 0x04260026);
  lgroute_disarm (&route);

  /* LG's sink built the next renderer at the new track's stream id, before the route
   * was back on its pad, and keeps it at the same caps. */
  reset (&route); graph = two; aren_tail = 0x04230035;
  build_renderer (); before_renderer (); route.first = TRUE;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  assert_converter (&route, 0x04260026);
  lgroute_disarm (&route);

  /* Theirs came while ours played. Our next track still finds its own. */
  g_assert_cmpint (start (&route, before, after, 0x04230035), ==, GST_PAD_PROBE_OK);
  graph = two;
  send_event (&route, gst_event_new_stream_start ("next"));
  caps_event (&route);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  assert_converter (&route, 0x04260026);
  lgroute_disarm (&route);

  /* Their chain came together with ours: two are new, and none is set up. */
  formats_before = formats;
  g_assert_cmpint (start (&route, before, two, 0x04230035), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);
  /* The same if theirs is newer and has no bypass: the newest srcbin is not ours. */
  gchar *newer = replace_text (after, "}\n",
      "srcbin_04260fff_0000000000000001_out0 -> lipsync_04230fff_0000000000000002_in0;\n}\n");
  g_assert_cmpint (start (&route, before, newer, 0x04230035), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);

  /* Ours is LG's ES bypass (queue -> lipsync), so LG built no PCM bypass for
   * this renderer: the other pipeline's converter is not ours. */
  gchar *es = replace_text (native_graph, "}\n", THEIRS);
  g_unlink (ROUTE_LOG);
  g_assert_cmpint (start (&route, theirs, es, 0x04230029), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed);
  assert_logged ("cannot tell this renderer's PCM bypass: lipsync %08x, new since the start: 0 rts, 1 lipsync ", 0x04230029);
  lgroute_disarm (&route);

  /* The numbers started over between our two converters: the newest is not the highest. */
  gchar *wrapped = replace_text (after, "srcbin_04260025", "srcbin_0426efff");
  g_assert_cmpint (start (&route, before, wrapped, 0x04230035), ==, GST_PAD_PROBE_DROP);
  g_assert_true (route.failed); lgroute_disarm (&route);
  g_assert_cmpint (formats, ==, formats_before);

  /* A number that is no lipsync on this TV says nothing: the one chain, as before. */
  g_unlink (ROUTE_LOG);
  g_assert_cmpint (start (&route, before, after, 0x12345678), ==, GST_PAD_PROBE_OK);
  assert_converter (&route, 0x04260026);
  assert_logged ("configured converter %08x\n", 0x04260026);
  lgroute_disarm (&route);

  /* Two descriptors on the device: which is the sink's is not ours to guess. */
  int second = open (LGROUTE_AREN, O_RDWR);
  g_assert_cmpint (second, >=, 0);
  g_assert_cmpint (start (&route, theirs, two, 0x04230035), ==, GST_PAD_PROBE_DROP);
  lgroute_disarm (&route);
  close (second); close (device);
  g_free (two); g_free (newer); g_free (es); g_free (wrapped);
#endif
}
