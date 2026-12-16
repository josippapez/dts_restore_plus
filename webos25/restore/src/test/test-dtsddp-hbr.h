/* dtsddp HBR and CX-sink tests.
 * Part of test-dtsddp.c: included after test-dtsddp-harness.h, so it shares that
 * translation unit and its fakes. Not compiled on its own. */

static void param (const gchar *name, const gchar *value)
{
  gchar *path = g_build_filename (DDP_PARAMS, name, NULL);
  if (value) g_assert_true (g_file_set_contents (path, value, -1, NULL));
  else g_unlink (path);
  g_free (path);
}

static void test_hbr (void)
{
  guint8 *big = g_malloc (9000), *zeros = g_malloc0 (3 * DDP_HBR_BURST);
  gchar *lease = NULL;
  GstBuffer *es;

  set_output (2, 5, 0, 0, 0);
  g_mkdir_with_parents (DDP_PARAMS, 0700);
  param ("es_ch", "8\n"); param ("es_rate", "192000\n"); param ("es_out", "1\n");
  g_assert_true (g_file_set_contents (DDP_LEASE, "0", -1, NULL));

  /* Not asked for, earc_route not set up, no lease: 192 kHz bursts. */
  start ("2"); push_group (0);
  g_assert_cmpint (logged ("ddp: high bitrate off: no marker\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  stop ();
  g_assert_true (g_file_set_contents (DDP_HBR_MARKER, "", 0, NULL));
  param ("es_out", "0\n");
  start ("2"); push_group (0);
  g_assert_cmpint (logged ("ddp: high bitrate off: earc_route is not set to es_ch 8, es_rate 192000, es_out 1\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  stop ();
  param ("es_out", "1\n");
  g_unlink (DDP_LEASE);
  start ("2"); push_group (0);
  g_assert_cmpint (logged ("ddp: high bitrate off: earc_route's lease did not open\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  stop ();

  /* Set up: renderer 1's lease is held while the stream plays, and LG's ES buffer makes way
   * for ffmpeg's bursts at 768 kHz. A frame too large for 192 kHz goes whole. */
  g_assert_true (g_file_set_contents (DDP_LEASE, "0", -1, NULL));
  start ("2");
  g_object_set (sink, "index", 1, NULL);
  push_group (0);
  g_assert_cmpint (logged ("ddp: high bitrate on\n"), ==, 1);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  g_assert_true (g_file_get_contents (DDP_LEASE, &lease, NULL, NULL));
  g_assert_cmpstr (lease, ==, "2");
  g_assert_true (holds (nth (0, TRUE), hbr_ref, 3 * DDP_HBR_BURST));
  g_assert_true (all (nth (0, FALSE), 0x11));
  make_big (big);
  push (0, 32 * GST_MSECOND);
  push_data (big, 9000, 32 * GST_MSECOND + FRAME_TIME, FALSE);
  push (2, 32 * GST_MSECOND + 2 * FRAME_TIME);
  es = nth (1, TRUE);
  static const guint8 big_length[2] = { 9000 >> 8, 9000 & 0xff };
  g_assert_cmpint (gst_buffer_get_size (es), ==, 3 * DDP_HBR_BURST);
  g_assert_cmpint (gst_buffer_memcmp (es, 0, hbr_ref, DDP_HBR_BURST), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_HBR_BURST, hbr_ref, 6), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_HBR_BURST + DTS_HD_LEN_OFFSET, big_length, 2), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_HBR_BURST + 20, big, 9000), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, 2 * DDP_HBR_BURST, hbr_ref + 2 * DDP_HBR_BURST, DDP_HBR_BURST), ==, 0);
  g_assert_cmpint (bin->core_only, ==, 0);
  /* An ES buffer without bursts goes out as as many zeros. */
  es_hold = TRUE;
  push_group (64 * GST_MSECOND);
  release (10 * GST_SECOND);
  es_hold = FALSE;
  g_assert_true (holds (nth (2, TRUE), zeros, 3 * DDP_HBR_BURST));
  stop ();
  g_free (lease);

  /* LG left its word mixed after an AC-3 track: with the lease held, ours still goes in. */
  set_output (2, 1, 0, 0, 1);
  start ("2");
  g_object_set (sink, "index", 1, NULL);
  push_group (0);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_true (holds (nth (0, TRUE), hbr_ref, 3 * DDP_HBR_BURST));
  stop ();
  set_output (2, 5, 0, 0, 0);

  /* Back to dtsdec: the lease goes with the DDP chain. */
  start ("2");
  push_group (0);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  es_size = 20160;
  push_group (32 * GST_MSECOND);
  push_group (64 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: dtsdec takes over: LG's ES buffer is not 24576 bytes\n"), ==, 1);
  g_assert_cmpint (bin->lease_fd, ==, -1);
  es_size = DDP_CHUNK;
  stop ();

  g_unlink (DDP_HBR_MARKER);
  g_unlink (DDP_LEASE);
  param ("es_ch", NULL); param ("es_rate", NULL); param ("es_out", NULL);
  g_rmdir (DDP_PARAMS);
  g_free (big);
  g_free (zeros);
  g_print ("ok   dtsddp: high bitrate only when asked, set up and leased; 768 kHz bursts, lease released\n");
}

/* A CX's sink has no PCM bypass setting: the stream still goes over E-AC-3. */
static void test_cx_sink (void)
{
  set_output (2, 5, 0, 0, 0);
  start ("2");
  g_object_set (sink, "index", 1, NULL);
  push_group (0);
  g_assert_cmpint (logged ("ddp: armed on ADEC1, mode 2\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  g_assert_cmpint (fake_writes, ==, 0);
  stop ();
  start ("2"); g_object_set (sink, "mixer", TRUE, NULL); assert_dtsdec ("LG's sink is AMIXER0"); stop ();
  g_print ("ok   dtsddp: a sink without pcm-multi-ch (CX) takes the E-AC-3 route\n");
}
