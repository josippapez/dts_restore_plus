/* The noise guard's gate in front of a DTS core (renderer-gate.h).
 * Part of test-dtsddp.c: included after test-dtsddp-harness.h, so it shares that
 * translation unit and its fakes. Not compiled on its own. */

/* The name dtsdec waits for, once it asked. */
static gchar *asked (void)
{
  for (int i = 0; i < 100; i++) {
    gchar *text = route_log (), *at = strrchr (text, '#'), *name = NULL;
    if (at) name = g_strndup (at + 1, strcspn (at + 1, "\n"));
    g_free (text);
    if (name) return name;
    g_usleep (10 * G_TIME_SPAN_MILLISECOND);
  }
  g_error ("dtsdec did not ask");
}
static guint early;
static gpointer guard (gpointer data)
{
  gchar *name = asked ();
  (void) data;
  g_usleep (300 * G_TIME_SPAN_MILLISECOND);
  g_mutex_lock (&sink_lock);
  early = sunk->len;
  g_mutex_unlock (&sink_lock);
  g_assert_true (g_file_set_contents (DTS_RENDERER_OK, name, -1, NULL));
  g_free (name);
  return NULL;
}
static void start_auto (void)
{
  start (NULL);
  g_object_set (bin->dtsdec, "passthrough", GST_DTSDEC_PASSTHROUGH_AUTO, NULL);
}
static gboolean is_burst (guint n)
{
  g_assert_nonnull (nth (n, FALSE));
  return !gst_buffer_memcmp (nth (n, FALSE), 0, core_head, 4);
}
static gpointer push_first (gpointer data)
{
  (void) data;
  return GINT_TO_POINTER (push (0, 0));
}

static void test_renderer_gate (void)
{
  GstSegment segment;
  GThread *thread;

  /* Nothing goes out before the answer, the core does after it. */
  g_unlink (DTS_RENDERER_OK);
  start_auto ();
  early = 99;
  thread = g_thread_new ("guard", guard, NULL);
  push_group (0);
  g_thread_join (thread);
  g_assert_cmpint (early, ==, 0);
  g_assert_cmpint (count (FALSE), ==, 3);
  for (guint i = 0; i < 3; i++) g_assert_true (is_burst (i));
  g_assert_cmpint (logged (" dts: waiting for LG's sound renderer #"), ==, 1);
  stop ();

  /* No answer but the last stream's, which is still there: decoded, not one burst. */
  start_auto ();
  push_group (0);
  g_assert_cmpint (count (FALSE), ==, 3);
  for (guint i = 0; i < 3; i++) g_assert_false (is_burst (i));
  g_assert_cmpint (logged (" dts: LG's sound renderer was not confirmed ready, decoding\n"), ==, 1);
  stop ();

  /* A seek ends the wait, and the stream asks again after it. */
  start_auto ();
  thread = g_thread_new ("streaming", push_first, NULL);
  g_free (asked ());
  push_event (gst_event_new_flush_start ());
  g_assert_cmpint (GPOINTER_TO_INT (g_thread_join (thread)), ==, GST_FLOW_FLUSHING);
  push_event (gst_event_new_flush_stop (TRUE));
  gst_segment_init (&segment, GST_FORMAT_TIME);
  push_event (gst_event_new_segment (&segment));
  g_unlink (ROUTE_LOG);
  thread = g_thread_new ("guard", guard, NULL);
  push_group (0);
  g_thread_join (thread);
  g_assert_true (is_burst (0));
  g_assert_cmpint (logged ("decoding"), ==, 0);
  stop ();
  g_print ("ok   dtsdec: a DTS core waits for the noise guard, and is decoded without it\n");
}
