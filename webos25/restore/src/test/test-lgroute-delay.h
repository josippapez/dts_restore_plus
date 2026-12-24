/* LG's sound delay under the PCM carrier: held at 0, and put back only once the
 * carrier is gone. Included by test-lgroute.c only. */

/* A sink that plays the carrier, as carrier_gone() sees LG's. */
static void play_carrier (LgRoute *route)
{
  GstPad *pad = gst_pad_new ("sink", GST_PAD_SINK);
  GstCaps *caps = lgroute_carrier_caps ();
  gst_pad_set_event_function (pad, accept_event);
  gst_element_add_pad (route->sink, pad);
  g_assert_true (gst_pad_set_active (pad, TRUE));
  gst_pad_send_event (pad, gst_event_new_stream_start ("movie"));
  gst_pad_send_event (pad, gst_event_new_caps (caps));
  gst_caps_unref (caps);
  GST_STATE (route->sink) = GST_STATE_PLAYING;
}

static gboolean delay_settles (gint ms)
{
  for (int i = 0; i < 200 && g_atomic_int_get (&lg_delay) != ms; i++) g_usleep (5000);
  return g_atomic_int_get (&lg_delay) == ms;
}

/* Long enough for a restore that should not come. */
static void delay_wait (void) { g_usleep (12 * DELAY_POLL); }

static void delay_start (LgRoute *route)
{
  reset (route);
  play_carrier (route);
  g_assert_cmpint (caps_event (route), ==, GST_PAD_PROBE_OK);
  graph = after;
}

static void delay_tests (void)
{
  LgRoute route, next;
  /* What a tester's C5 did: 64 ms on the first buffer, 95 ms before the second. */
  lg_delay = 64; delay_writes = 0;
  delay_start (&route);
  GstElement *sink = gst_object_ref (route.sink);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (lg_delay, ==, 0);
  g_assert_cmpint (delay_write_port, ==, 1);
  lg_delay = 95;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (lg_delay, ==, 0);
  g_assert_cmpint (delay_writes, ==, 2);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (delay_writes, ==, 2);
  /* The end of the stream: the sink still plays the carrier, so nothing goes back yet. */
  lgroute_disarm (&route);
  delay_wait ();
  g_assert_cmpint (lg_delay, ==, 0);
  GST_STATE (sink) = GST_STATE_READY;
  g_assert_true (delay_settles (95));
  g_assert_cmpint (delay_writes, ==, 3);
  GST_STATE (sink) = GST_STATE_NULL;
  gst_object_unref (sink);

  /* The next film starts before the delay is back, reads 0, and keeps it there. */
  delay_start (&route);
  sink = gst_object_ref (route.sink);
  carrier (&route, TRUE);
  lgroute_disarm (&route);
  delay_start (&next);
  GstElement *second = gst_object_ref (next.sink);
  carrier (&next, TRUE);
  GST_STATE (sink) = GST_STATE_NULL;
  gst_object_unref (sink);
  delay_wait ();
  g_assert_cmpint (lg_delay, ==, 0);
  carrier (&next, FALSE);
  lgroute_disarm (&next);
  delay_wait ();
  g_assert_cmpint (lg_delay, ==, 0);
  GST_STATE (second) = GST_STATE_NULL;
  gst_object_unref (second);              /* the sink is destroyed */
  g_assert_true (delay_settles (95));

  /* What LG set itself in between stays. */
  delay_start (&route);
  sink = gst_object_ref (route.sink);
  carrier (&route, TRUE);
  lgroute_disarm (&route);
  lg_delay = 40;
  GST_STATE (sink) = GST_STATE_NULL;
  delay_writes = 0;
  delay_wait ();
  g_assert_cmpint (lg_delay, ==, 40);
  g_assert_cmpint (delay_writes, ==, 0);
  gst_object_unref (sink);

  /* AV sync on Bypass, or no such control: nothing is written. */
  for (int ms = 0; ms >= -1; ms--) {
    lg_delay = ms;
    delay_start (&route);
    carrier (&route, TRUE);
    carrier (&route, FALSE);
    GST_STATE (route.sink) = GST_STATE_NULL;
    lgroute_disarm (&route);
    delay_wait ();
    g_assert_cmpint (lg_delay, ==, ms);
    g_assert_cmpint (delay_writes, ==, 0);
  }

  /* An earlier track's buffers and a disarmed route's last ones keep LG's delay. */
  lg_delay = 95;
  delay_start (&route);
  route.waiting = TRUE; route.first = FALSE;
  carrier (&route, TRUE);
  g_assert_cmpint (lg_delay, ==, 95);
  GST_STATE (route.sink) = GST_STATE_NULL;
  lgroute_disarm (&route);
  carrier (&route, TRUE);
  g_assert_cmpint (lg_delay, ==, 95);

  /* A write LG refuses does not stop the carrier. */
  delay_write_fails = TRUE;
  delay_start (&route);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  delay_write_fails = FALSE;
  GST_STATE (route.sink) = GST_STATE_NULL;
  lgroute_disarm (&route);
  delay_wait ();
  lg_delay = 0;
  g_print ("LG route: sound delay held at 0 under the carrier, back once it is gone\n");
}
