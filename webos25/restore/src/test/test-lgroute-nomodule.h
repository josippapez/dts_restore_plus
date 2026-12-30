/* The PCM carrier on a TV that refuses earc_route (C6, G6), for lgroute.c.
 * Part of test-lgroute.c: included after test-lgroute-harness.h, so it shares that
 * translation unit (lgroute.c is #included there with its I/O replaced) and its state.
 * Not compiled on its own. */

/* One module as the kernel lists it: instances/<uid> -> ../processors/dsp2/<kind>/<uid>/. */
static void module (const gchar *kind, const gchar *uid, gboolean there)
{
  gchar *link = g_strdup_printf (LGROUTE_INSTANCES "/%s", uid);
  gchar *target = g_strdup_printf ("../processors/dsp2/%s/%s/", kind, uid);
  gchar *folder = g_strdup_printf (LGROUTE_RUN "/processors/dsp2/%s/%s", kind, uid);
  g_unlink (link);
  if (there) {
    g_assert_cmpint (g_mkdir_with_parents (folder, 0700), ==, 0);
    g_assert_cmpint (symlink (target, link), ==, 0);
  }
  g_free (link); g_free (target); g_free (folder);
}

/* What LG makes for one renderer: its own chain, then the PCM bypass. The numbers
 * are the ones in the harness's graph. */
static void renderer (gboolean own, gboolean bypass)
{
  module ("srcbin", "04260025", own); module ("lipsync", "04230034", own);
  module ("rts", "0425000a", bypass); module ("srcbin", "04260026", bypass);
  module ("lipsync", "04230035", bypass);
}

/* The first carrier buffer of a start where LG built what is there now. */
static void start_without_module (LgRoute *route)
{
  renderer (FALSE, FALSE);
  reset (route);
  route->no_module = TRUE;
  found_tail = found_converter = 0;
  memset (&modules_before, 0, sizeof modules_before);
  g_assert_cmpint (caps_event (route), ==, GST_PAD_PROBE_OK);
  graph_ok = FALSE;   /* reading the graph is what locked up a G6 */
  aren_tail = 0x04230035;
}

static void status (const gchar *codec)
{
  gchar *text = g_strdup_printf ("[ARC]\nOpen=1\nArcMode=NONE\nOutputCodec=%s\nMute=0\n\n[EARC]\n", codec);
  g_assert_true (g_file_set_contents (LGROUTE_SNDOUT, text, -1, NULL));
  g_free (text);
}

#ifdef __linux__
/* LG's sink opens its renderer again at our restart's STREAM_START, now with the bypass. */
static gboolean bypass_at_restart (GstPad *pad, GstObject *parent, GstEvent *event)
{
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    renderer (FALSE, FALSE); renderer (TRUE, TRUE);
    aren_tail = 0x04230035;
  }
  return accept_event (pad, parent, event);
}
#endif

static void no_module_tests (void)
{
#ifdef __linux__
  LgRoute route;
  gchar *log = NULL;
  int device = open (LGROUTE_AREN, O_RDWR | O_CREAT, 0600);
  g_assert_cmpint (device, >=, 0);
  g_assert_cmpint (g_rmdir (LGROUTE_INSTANCES "/04260026"), ==, 0);
  /* Another app's modules, there before the start: never ours. */
  module ("srcbin", "04260024", TRUE); module ("rts", "04250009", TRUE); module ("lipsync", "04230033", TRUE);
  module ("mixerbin", "04270001", TRUE);
  g_unlink (BYPASS_SEEN); g_unlink (ROUTE_LOG);

  /* The converter comes from the list of modules (write_property checks its path),
   * and the carrier is silence until the kernel says Pass-Through, on the first play
   * after boot too. No reading at all counts as not passing. */
  g_unlink (LGROUTE_SNDOUT);
  start_without_module (&route); renderer (TRUE, TRUE);
  int formats_before = formats, leases_before = lease_writes, unmixes_before = unmixes;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  g_assert_cmpstr (route.converter, ==, "04260026");
  g_assert_cmpint (formats, ==, formats_before + 1); g_assert_cmpint (graph_reads, ==, 0);
  status ("PCM");
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent);
  /* The converter is set again as the carrier starts to pass: LG's switch can reset it. */
  g_assert_cmpint (formats, ==, formats_before + 1);
  status ("Pass-Through");
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent); g_assert_cmpint (formats, ==, formats_before + 2);
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpint (formats, ==, formats_before + 2);

  /* LG takes it into its mixer again: silence, and once both renderer restarts are used
   * up, the decoder after a second. The lease is never asked for, nor is LG's output
   * type written. */
  status ("PCM"); route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent); g_assert_false (route.failed);
  g_assert_cmpint (formats, ==, formats_before + 2);
  route.restarts = 2;
  route.mixed_since -= G_TIME_SPAN_SECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
  g_assert_cmpstr (route.reason, ==, "LG keeps the carrier in its mixer");
  g_assert_cmpint (lease_writes, ==, leases_before); g_assert_cmpint (unmixes, ==, unmixes_before);
  lgroute_disarm (&route);

  /* The same with LG's mix word on. LG gets four seconds: two TVs passed the carrier on
   * only after the first one, and with no lease to take, that would have been core DTS. */
  status ("Pass-Through");
  for (int late = 0; late < 2; late++) {
    start_without_module (&route); renderer (TRUE, TRUE);
    unmixed_result = 0;
    g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
    g_assert_true (last_silent);
    route.mixed_since -= 2 * G_TIME_SPAN_SECOND;
    g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
    g_assert_true (last_silent); g_assert_false (route.failed);
    if (late) {
      unmixed_result = 1;
      g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
      g_assert_false (last_silent);
    } else {
      route.mixed_since -= 2 * G_TIME_SPAN_SECOND;
      g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
      g_assert_cmpstr (route.reason, ==, "LG keeps eARC mixing on");
    }
    g_assert_cmpint (lease_writes, ==, leases_before); g_assert_cmpint (unmixes, ==, unmixes_before);
    lgroute_disarm (&route);
  }

  /* A TV that says Digital Sound Out is on Auto. If that's true the word never clears, so
   * the decoder gets the film a second after LG took our label, but not before it did. */
  gchar *no_report = g_build_filename (luna_dir, "no-report", NULL);
  g_assert_true (g_file_set_contents (no_report, "", 0, NULL));
  start_without_module (&route); renderer (TRUE, TRUE);
  receiver = LGROUTE_READS_AUTO; unmixed_result = 0;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  drain ();
  route.mixed_since -= 2 * G_TIME_SPAN_SECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_true (last_silent); g_assert_false (route.failed);
  drain ();
  g_unlink (no_report); g_free (no_report);
  route.next_check = 0;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  drain ();
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_OK);
  g_assert_false (route.failed);
  route.session->grace -= G_TIME_SPAN_SECOND;
  g_assert_cmpint (carrier (&route, FALSE), ==, GST_PAD_PROBE_DROP);
  g_assert_cmpstr (route.reason, ==, "LG keeps eARC mixing on");
  lgroute_disarm (&route);
  /* If it isn't, the word clears and the carrier passes. */
  start_without_module (&route); renderer (TRUE, TRUE);
  receiver = LGROUTE_READS_AUTO;
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_false (last_silent);
  lgroute_disarm (&route);

  /* A start where LG's sink opened its renderer without the PCM bypass, one in fifty on a
   * G6: silence, and half a second later the renderer restarts and has it. After a track
   * switch that is the restart the switch needs too. */
  {
    GstPad *pad, *source;
    status ("Pass-Through");
    renderer (FALSE, FALSE);
    reset (&route);
    route.no_module = route.switched = TRUE; graph_ok = FALSE; aren_tail = 0x04230034;
    wire (&route, &pad, &source);
    gst_pad_set_event_function (pad, bypass_at_restart);
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
    gst_element_set_state (route.sink, GST_STATE_PLAYING);
    renderer (TRUE, FALSE);
    gint64 start = g_get_monotonic_time ();
    pushed_byte = 1;
    push_carrier (source);
    g_assert_false (route.failed); g_assert_cmpint (pushed_byte, ==, 0);
    g_assert_cmpint (route.restart_after - start, >=, 500 * G_TIME_SPAN_MILLISECOND);
    push_carrier (source);
    g_assert_cmpuint (route.restarts, ==, 0); g_assert_cmpint (pushed_byte, ==, 0);
    route.restart_after = 0;
    push_carrier (source);
    g_assert_cmpuint (route.restarts, ==, 1); g_assert_false (route.restart_pending);
    g_assert_cmpstr (route.converter, ==, "04260026"); g_assert_cmpint (pushed_byte, ==, 0x5a);
    unwire (&route, pad, source);
  }

  /* LG's kernel keeps the carrier in its mixer while its word reads unmixed: the renderer
   * restarts, as a new stream, and then it passes. Our label turns the mix word on for a
   * moment each time, so it isn't sent again while only the kernel has to follow. */
  {
    GstPad *pad, *source;
    status ("PCM");
    renderer (FALSE, FALSE);
    reset (&route);
    route.no_module = TRUE; graph_ok = FALSE; aren_tail = 0x04230035;
    wire (&route, &pad, &source);
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, after_route, NULL, NULL);
    gst_element_set_state (route.sink, GST_STATE_PLAYING);
    renderer (TRUE, TRUE);
    push_carrier (source);
    drain ();
    int labels = luna_count ("setAudioInputInfo");
    route.next_check = 0;
    push_carrier (source);
    drain ();
    g_assert_cmpint (luna_count ("setAudioInputInfo"), ==, labels);
    g_assert_true (route.configured); g_assert_cmpint (pushed_byte, ==, 0);
    formats_before = formats;
    route.mixed_since -= G_TIME_SPAN_SECOND;
    push_carrier (source);
    g_assert_false (route.failed); g_assert_cmpint (pushed_byte, ==, 0);
    push_carrier (source);
    g_assert_cmpuint (route.restarts, ==, 1); g_assert_cmpint (formats, ==, formats_before + 1);
    g_assert_cmpint (pushed_byte, ==, 0);
    gchar *id = pad_stream_id (pad);
    g_assert_cmpstr (id, ==, "movie/lgroute-restart1");
    g_free (id);
    status ("Pass-Through");
    push_carrier (source);
    g_assert_false (route.failed); g_assert_cmpint (pushed_byte, ==, 0x5a);
    unwire (&route, pad, source);
  }

  /* A replay on the renderer LG kept: nothing is new, the converter is the last one. */
  start_without_module (&route); renderer (TRUE, TRUE);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  lgroute_disarm (&route);
  reset (&route); route.no_module = TRUE; graph_ok = FALSE; aren_tail = 0x04230035;
  caps_event (&route);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpstr (route.converter, ==, "04260026");
  lgroute_disarm (&route);

  /* A switch between two such tracks: LG's sink built the new renderer at the
   * STREAM_START, before the route came to see the caps. */
  start_without_module (&route); renderer (TRUE, TRUE);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  lgroute_disarm (&route);
  found_tail = 0x04230032;   /* as if the last renderer had other numbers */
  reset (&route); route.no_module = TRUE; graph_ok = FALSE; aren_tail = 0x04230035;
  caps_event (&route);
  g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_OK);
  g_assert_cmpstr (route.converter, ==, "04260026");
  lgroute_disarm (&route);

  /* Whatever leaves the converter in doubt, after both restarts too, decodes and sets none up. */
  for (int doubt = 0; doubt < 5; doubt++) {
    start_without_module (&route);
    route.restarts = 2;
    renderer (TRUE, doubt != 0);
    if (doubt == 0) aren_tail = 0x04230034;   /* LG built no PCM bypass for it */
    if (doubt == 1) aren_tail = 0;            /* the kernel doesn't name our lipsync */
    if (doubt == 2) module ("lipsync", "04230036", TRUE);   /* someone's chain is newer than ours */
    if (doubt == 3) module ("rts", "0425000b", TRUE);       /* two PCM bypasses are new */
    if (doubt == 4) module ("srcbin", "0426efff", TRUE);    /* the numbers started over */
    formats_before = formats;
    g_assert_cmpint (carrier (&route, TRUE), ==, GST_PAD_PROBE_DROP);
    g_assert_true (route.failed); g_assert_cmpint (formats, ==, formats_before);
    lgroute_disarm (&route);
    module ("lipsync", "04230036", FALSE); module ("rts", "0425000b", FALSE); module ("srcbin", "0426efff", FALSE);
  }

  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "configured converter 04260026 of this renderer\n"));
  g_assert_nonnull (strstr (log, "cannot tell this renderer's PCM bypass: lipsync 04230034, new since the start: "
      "0 rts, 1 lipsync up to 04230034, 1 srcbin 04260025-04260025\n"));
  g_free (log);

  /* Arming: without earc_route only the boot script's word goes on to LG's sink. */
  {
    GstElement *pipeline = gst_pipeline_new ("player"), *decoder = gst_bin_new ("decoder");
    gst_bin_add (GST_BIN (pipeline), decoder);
    LgRoute fresh;
    lgroute_init (&fresh, decoder);
    unmixed_result = 1; receiver = TRUE;
    g_assert_cmpint (g_unlink (LGROUTE_LEASE), ==, 0);
    for (int allowed = 0; allowed < 2; allowed++) {
      g_unlink (ROUTE_LOG);
      if (allowed) g_assert_true (g_file_set_contents (LGROUTE_NO_MODULE, "", 0, NULL));
      g_assert_false (lgroute_arm (&fresh));
      g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
      g_assert_nonnull (strstr (log, allowed ? "not armed: 0 verified LG sinks" : "not armed: earc_route is not loaded"));
      g_free (log);
    }
    g_unlink (LGROUTE_NO_MODULE);
    g_assert_true (g_file_set_contents (LGROUTE_LEASE, "", -1, NULL));
    gst_object_unref (pipeline);
  }

  renderer (FALSE, FALSE);
  module ("srcbin", "04260024", FALSE); module ("rts", "04250009", FALSE); module ("lipsync", "04230033", FALSE);
  module ("mixerbin", "04270001", FALSE);
  g_assert_cmpint (g_mkdir (LGROUTE_INSTANCES "/04260026", 0700), ==, 0);
  g_unlink (LGROUTE_SNDOUT); g_unlink (BYPASS_SEEN);
  close (device);
#endif
}
