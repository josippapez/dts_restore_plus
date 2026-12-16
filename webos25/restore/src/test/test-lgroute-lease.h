/* earc_route lease and disarm race tests for lgroute.c.
 * Part of test-lgroute.c: included after test-lgroute-harness.h, so it shares that
 * translation unit (lgroute.c is #included there with its I/O replaced) and its state.
 * Not compiled on its own. */

typedef struct { LgRoute *route; gint *go; } Disarmer;

static gpointer disarm_thread (gpointer data)
{
  Disarmer *d = data;
  while (!g_atomic_int_get (d->go)) g_thread_yield ();
  lgroute_disarm (d->route);
  return NULL;
}

/* The PCM carrier is described to LG as 8-channel PCM, as in webos25-2.79, and
 * earc_route's lease is taken only once LG keeps the carrier mixed for the second
 * after which 2.79 decoded: a G5 played every DTS:X track silent while the
 * lease was held from the start (#39). */
static void lease_tests (void)
{
  static const char pcm[] = "\"categoryInfo\":{\"codec\":\"pcm\",\"channel\":\"8\",\"immersive\":\"none\"}";
  static const char restore[] = "\"categoryInfo\":{\"codec\":\"dts\",\"immersive\":\"none\"}}";
  gchar *log_path = g_build_filename (luna_dir, "log", NULL), *text = NULL;
  LgRoute route;

  /* LG unmixes on its own: no lease, the carrier passes, LG's label comes back on stop. */
  reset (&route); lease_writes = 0; g_unlink (log_path); g_unlink (ROUTE_LOG);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  for (int i = 0; i < 3; i++) {
    route.next_check = 0;
    g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  }
  g_assert_false (last_silent);
  g_assert_cmpint (route.lease_fd, ==, -1);
  g_assert_false (lease_open); g_assert_cmpint (lease_writes, ==, 0);
  drain ();
  g_assert_cmpint (luna_count (pcm), ==, 1);
  g_assert_true (g_file_get_contents (ROUTE_LOG, &text, NULL, NULL));
  g_assert_nonnull (strstr (text, "described ADEC1 to LG as 8-channel PCM: accepted"));
  g_free (text);
  lgroute_disarm (&route);
  drain ();
  g_assert_cmpint (luna_count (restore), ==, 1);
  g_assert_null (route.session);

  /* LG already described the next stream: the late restore leaves it alone. */
  reset (&route); g_unlink (log_path);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  drain ();
  set_lg_codec ("ac3");
  lgroute_disarm (&route);
  drain ();
  g_assert_cmpint (luna_count (restore), ==, 0);

  /* A brief mix (LG's policy rewrites) is described again but takes no lease. */
  reset (&route); g_unlink (log_path);
  caps_event (&route); graph = after;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  drain ();
  unmixed_result = 0; route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  route.mixed_since -= 400 * G_TIME_SPAN_MILLISECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  unmixed_result = 1;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  g_assert_false (lease_open);
  drain ();
  g_assert_cmpint (luna_count (pcm), ==, 2);
  lgroute_disarm (&route);

  /* LG keeps it mixed (eARC's mix word on after a reboot): after a second
   * the lease is taken, clears the mix word, and the carrier passes. */
  reset (&route); caps_event (&route); graph = after; lease_writes = 0;
  unmixed_result = 0; unmix_takes = TRUE; unmixes = 0;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  g_assert_false (lease_open); g_assert_cmpint (unmixes, ==, 0);
  route.mixed_since -= G_TIME_SPAN_SECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (lease_open); g_assert_cmpint (last_lease, ==, 2); g_assert_cmpint (lease_writes, ==, 1);
  g_assert_false (route.failed);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (unmixes, ==, 1);
  g_assert_true (route.unmixed);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  g_assert_cmpint (lease_writes, ==, 1);
  lgroute_disarm (&route);
  g_assert_false (lease_open);
  g_assert_cmpint (route.lease_fd, ==, -1);
  unmix_takes = FALSE; unmixed_result = 1;

  /* Another pipeline holds it (EBUSY), or the module is gone: decode. */
  for (int busy = 1; busy >= 0; busy--) {
    lease_open = busy; module_loaded = busy;
    reset (&route); caps_event (&route); graph = after; unmixed_result = 0;
    g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
    route.mixed_since -= G_TIME_SPAN_SECOND;
    g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
    g_assert_cmpstr (route.reason, ==, "earc_route did not take the lease");
    lgroute_disarm (&route);
    g_assert_cmpint (lease_open, ==, busy);
  }
  lease_open = 0; module_loaded = TRUE; unmixed_result = 1;
  /* Values reach a JSON payload; quotes are refused. */
  g_assert_false (token ("_p1\",\"x")); g_assert_false (token ("")); g_assert_true (token ("ADEC1"));
  g_free (log_path);
}

/* Two threads disarming one route clean up once, LG's label restored once. */
static void race_tests (void)
{
  static const char restore[] = "\"categoryInfo\":{\"codec\":\"dts\",\"immersive\":\"none\"}}";
  LgRoute route;
  for (int round = 0; round < 20; round++) {
    reset (&route);
    TestSink *sink = (TestSink *) g_object_ref (route.sink);
    route.sinkpad = gst_pad_new ("racer", GST_PAD_SINK);
    report_pcm (&route);
    drain ();
    int restores = luna_count (restore);
    gint go = 0;
    Disarmer d = { &route, &go };
    GThread *a = g_thread_new ("disarm-a", disarm_thread, &d), *b = g_thread_new ("disarm-b", disarm_thread, &d);
    g_atomic_int_set (&go, 1);
    g_thread_join (a); g_thread_join (b);
    drain ();
    g_assert_cmpint (luna_count (restore), ==, restores + 1);
    g_assert_null (route.sink); g_assert_null (route.sinkpad);
    g_assert_false (sink->pcm);
    gst_object_unref (sink);
  }
}
