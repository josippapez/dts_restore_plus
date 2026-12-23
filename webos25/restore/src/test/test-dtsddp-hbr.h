/* dtsddp HBR, TrueHD MAT and CX-sink tests.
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

  /* LG's word for the AC-3 track the user switches to: the lease goes at once, before LG
   * connects that track (a CX, #86). */
  start ("2");
  push_group (0);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  set_output (2, 2, 0, 0, 0);
  push_group (32 * GST_MSECOND);
  g_assert_cmpint (bin->lease_fd, ==, -1);
  g_assert_true (output_is (2, 2, 0, 0, 0));
  stop ();
  set_output (2, 5, 0, 0, 0);

  /* earc_route that can start eARC once: asked for with the lease, and it gets half a second
   * once it has stopped eARC. */
  gint64 before = g_get_monotonic_time ();
  param ("es_connects", "3\n"); param ("skips", "4\n"); param ("quiet", "0\n");
  start ("2");
  push_group (0);
  g_assert_true (g_file_get_contents (DDP_LEASE, &lease, NULL, NULL));
  g_assert_cmpstr (lease, ==, "1q");
  g_free (lease);
  g_assert_cmpint (logged ("at the stop\n"), ==, 0);
  g_assert_cmpint (g_get_monotonic_time () - before, <, G_TIME_SPAN_SECOND / 2);
  stop ();
  param ("quiet", "1\n");
  before = g_get_monotonic_time ();
  start ("2");
  push_group (0);
  g_assert_cmpint (g_get_monotonic_time () - before, >=, G_TIME_SPAN_SECOND / 2);
  g_assert_cmpint (logged ("ddp: eARC connects 3, left out 4, quiet 1, at the stop\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), hbr_ref, 3 * DDP_HBR_BURST));
  param ("es_connects", "4\n"); param ("quiet", "2\n");
  g_usleep (G_TIME_SPAN_SECOND / 4);
  push_group (32 * GST_MSECOND);
  push_group (64 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: eARC connects 4, left out 4, quiet 2, at a buffer\n"), ==, 1);
  stop ();
  param ("es_connects", NULL); param ("skips", NULL); param ("quiet", NULL);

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

static GByteArray *build_truehd_mat_ref (const guint8 *buf, gsize size, GArray *aus)
{
  AVFormatContext *mux = ddp_muxer (DDP_HBR_RATE, TRUE);
  AVPacket *pkt = av_packet_alloc ();
  GByteArray *out = g_byte_array_new ();
  gsize off = 0;

  g_assert_nonnull (mux);
  while (off + 4 <= size) {
    gsize len = (GST_READ_UINT16_BE (buf + off) & 0xfff) * 2;
    guint8 *data = NULL;
    gint n;
    g_assert_cmpuint (len, >=, 8);
    g_assert_cmpuint (off + len, <=, size);
    if (aus) {
      g_array_append_val (aus, off);
      g_array_append_val (aus, len);
    }
    g_assert_cmpint (avio_open_dyn_buf (&mux->pb), >=, 0);
    pkt->data = (guint8 *) (buf + off);
    pkt->size = (int) len;
    pkt->pts = pkt->dts = AV_NOPTS_VALUE;
    g_assert_cmpint (av_write_frame (mux, pkt), >=, 0);
    pkt->data = NULL;
    pkt->size = 0;
    n = avio_close_dyn_buf (mux->pb, &data);
    mux->pb = NULL;
    if (n > 0)
      g_byte_array_append (out, data, (guint) n);
    av_free (data);
    off += len;
  }
  av_packet_free (&pkt);
  avformat_free_context (mux);
  return out;
}

static void test_truehd (const gchar *dir)
{
  gchar *path = g_build_filename (dir, "hdmv-ac3", "fixtures", "expected.truehd", NULL);
  guint8 *thd = NULL;
  gsize thd_size = 0;
  GArray *aus = g_array_new (FALSE, FALSE, sizeof (gsize));
  GByteArray *mat_ref;
  guint n_aus, expected_chunks;
  gchar *lease = NULL;

  g_assert_true (g_file_get_contents (path, (gchar **) &thd, &thd_size, NULL));
  g_free (path);
  mat_ref = build_truehd_mat_ref (thd, thd_size, aus);
  n_aus = aus->len / 2;
  g_assert_cmpuint (n_aus, >=, 192);
  g_assert_cmpuint (mat_ref->len, >=, 5 * DDP_HBR_CHUNK);
  expected_chunks = mat_ref->len / DDP_HBR_CHUNK;

  g_mkdir_with_parents (DDP_PARAMS, 0700);
  param ("es_ch", "8\n");
  param ("es_rate", "192000\n");
  param ("es_out", "1\n");

  /* No-fallback case (truehddec not staged): on refusal (ddp-test=0 or TV speakers),
   * truehdsilence outputs silent PCM so the sink prerolls and leaves ASYNC cleanly. */
  {
    GstState state = GST_STATE_NULL;
    start_truehd ("0");
    g_assert_cmpint (push_data (thd + g_array_index (aus, gsize, 0), g_array_index (aus, gsize, 1), 0, FALSE),
        ==, GST_FLOW_OK);
    g_assert_cmpint (decs_made, ==, 0);
    g_assert_null (bin->conv);
    g_assert_cmpuint (count (FALSE), ==, 1);
    g_assert_true (all (nth (0, FALSE), 0x00));
    g_assert_cmpuint (gst_buffer_get_size (nth (0, FALSE)), ==, 160);
    g_assert_cmpuint (GST_BUFFER_DURATION (nth (0, FALSE)), ==, gst_util_uint64_scale_round (1, GST_SECOND, 1200));
    g_assert_cmpint (gst_element_get_state (player, &state, NULL, GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
    g_assert_cmpint (state, ==, GST_STATE_PLAYING);
    /* Multi-AU buffer (4 AUs packed together, no duration) produces 4 * 160 = 640 bytes of silence. */
    {
      gsize off0 = g_array_index (aus, gsize, 0);
      gsize end4 = g_array_index (aus, gsize, 6) + g_array_index (aus, gsize, 7);
      g_assert_cmpint (push_data (thd + off0, end4 - off0, GST_SECOND / 1200, FALSE), ==, GST_FLOW_OK);
      g_assert_cmpuint (count (FALSE), ==, 2);
      g_assert_cmpuint (gst_buffer_get_size (nth (1, FALSE)), ==, 4 * 160);
      g_assert_cmpuint (GST_BUFFER_DURATION (nth (1, FALSE)), ==, gst_util_uint64_scale_round (4, GST_SECOND, 1200));
      g_assert_true (all (nth (1, FALSE), 0x00));
    }
    /* Valid GST_BUFFER_DURATION sets silent PCM length directly (10 ms -> 480 * 4 = 1920 B). */
    {
      gsize au0_len = g_array_index (aus, gsize, 1);
      GstBuffer *dur_buf = gst_buffer_new_wrapped (g_memdup (thd, au0_len), au0_len);
      GST_BUFFER_PTS (dur_buf) = 5 * GST_SECOND / 1200;
      GST_BUFFER_DURATION (dur_buf) = 10 * GST_MSECOND;
      g_assert_cmpint (gst_pad_push (input, dur_buf), ==, GST_FLOW_OK);
      g_assert_cmpuint (count (FALSE), ==, 3);
      g_assert_cmpuint (gst_buffer_get_size (nth (2, FALSE)), ==, 480 * 4);
      g_assert_cmpuint (GST_BUFFER_DURATION (nth (2, FALSE)), ==, 10 * GST_MSECOND);
      g_assert_true (all (nth (2, FALSE), 0x00));
    }
    stop ();

    g_atomic_int_set (&fake_receiver, 0);
    start_truehd ("2");
    g_assert_cmpint (push_data (thd + g_array_index (aus, gsize, 0), g_array_index (aus, gsize, 1), 0, FALSE),
        ==, GST_FLOW_OK);
    g_assert_cmpint (decs_made, ==, 0);
    g_assert_cmpuint (count (FALSE), ==, 1);
    g_assert_true (all (nth (0, FALSE), 0x00));
    g_assert_cmpint (gst_element_get_state (player, &state, NULL, GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
    g_assert_cmpint (state, ==, GST_STATE_PLAYING);
    stop ();
    g_atomic_int_set (&fake_receiver, 1);
  }

  g_assert_true (gst_element_register (NULL, "truehddec", GST_RANK_NONE, fake_thd_dec_get_type ()));

  /* Gate 1: TrueHD requires HBR; without the marker it stays on truehddec. */
  g_unlink (DDP_HBR_MARKER);
  start_truehd ("2");
  g_assert_cmpint (push_data (thd + g_array_index (aus, gsize, 0), g_array_index (aus, gsize, 1), 0, FALSE),
      ==, GST_FLOW_OK);
  g_assert_cmpint (decs_made, ==, 0);
  g_assert_null (bin->conv);
  g_assert_cmpint (thd_fallback_bufs, ==, 1);
  g_assert_cmpint (logged ("ddp: not used: TrueHD requires high bitrate\n"), ==, 1);
  stop ();

  /* Enable HBR + lease. */
  g_assert_true (g_file_set_contents (DDP_HBR_MARKER, "", 0, NULL));
  g_assert_true (g_file_set_contents (DDP_LEASE, "0", -1, NULL));

  /* Gate 2: 44.1 kHz family TrueHD is refused and falls back to truehddec. */
  {
    gsize au0_len = g_array_index (aus, gsize, 1);
    guint8 *au44 = g_memdup (thd, au0_len);
    au44[8] = (au44[8] & 0x0f) | (8 << 4);
    start_truehd ("2");
    g_assert_cmpint (push_data (au44, au0_len, 0, FALSE), ==, GST_FLOW_OK);
    g_assert_cmpint (decs_made, ==, 0);
    g_assert_null (bin->conv);
    g_assert_cmpint (bin->lease_fd, ==, -1);
    g_assert_cmpint (thd_fallback_bufs, ==, 1);
    g_assert_cmpint (logged ("ddp: not used: TrueHD rate outside the 48 kHz family\n"), ==, 1);
    stop ();
    g_free (au44);
  }

  /* Full-rate MAT 2.0 over HBR: 8 MAT bursts (61440 B) == 5 carrier chunks (98304 B). */
  set_output (2, 1, 8, 0, 0);
  start_truehd ("2");
  g_object_set (sink, "index", 1, NULL);
  for (guint i = 0; i < n_aus; i++) {
    gsize off = g_array_index (aus, gsize, i * 2);
    gsize len = g_array_index (aus, gsize, i * 2 + 1);
    GstClockTime pts = (GstClockTime) i * GST_SECOND / 1200;
    g_assert_cmpint (push_data (thd + off, len, pts, FALSE), ==, GST_FLOW_OK);
  }
  g_assert_cmpint (logged ("ddp: high bitrate on\n"), ==, 1);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  g_assert_true (g_file_get_contents (DDP_LEASE, &lease, NULL, NULL));
  g_assert_cmpstr (lease, ==, "2");
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_cmpuint (count (TRUE), ==, expected_chunks);
  g_assert_cmpuint (fed->len, ==, expected_chunks);
  for (guint i = 0; i < expected_chunks; i++) {
    g_assert_cmpuint (g_array_index (fed, GstClockTime, i), ==, (GstClockTime) i * DDP_GROUP);
    g_assert_true (holds (nth (i, TRUE), mat_ref->data + (gsize) i * DDP_HBR_CHUNK, DDP_HBR_CHUNK));
  }
  /* Independent framing check: IEC 61937 TrueHD MAT 2.0 header every 61440 bytes. */
  {
    static const guint8 mat_hdr[8] = { 0xf8, 0x72, 0x4e, 0x1f, 0x00, 0x16, 0xef, 0xf0 };
    GByteArray *es_stream = g_byte_array_sized_new (expected_chunks * DDP_HBR_CHUNK);
    guint bursts_checked = 0;
    for (guint i = 0; i < expected_chunks; i++) {
      GstMapInfo m;
      gst_buffer_map (nth (i, TRUE), &m, GST_MAP_READ);
      g_byte_array_append (es_stream, m.data, (guint) m.size);
      gst_buffer_unmap (nth (i, TRUE), &m);
    }
    for (gsize off = 0; off + 8 <= es_stream->len; off += DDP_MAT_BURST) {
      g_assert_cmpmem (es_stream->data + off, 8, mat_hdr, 8);
      bursts_checked++;
    }
    g_assert_cmpuint (bursts_checked, >=, 8);
    g_byte_array_unref (es_stream);
  }
  g_assert_true (all (nth (0, FALSE), 0x11));

  /* New stream without a flush: start from a clean stream, send 2 MAT bursts (1 full chunk
   * + 24576 B tail), then STREAM_START must drain and pad that tail before the new stream. */
  stop ();
  g_assert_true (output_is (2, 1, 8, 0, 0));
  start_truehd ("2");
  g_object_set (sink, "index", 1, NULL);
  for (guint i = 0; i < n_aus && bin->groups == 0; i++) {
    gsize off = g_array_index (aus, gsize, i * 2);
    gsize len = g_array_index (aus, gsize, i * 2 + 1);
    GstClockTime pts = 5 * GST_SECOND + (GstClockTime) i * GST_SECOND / 1200;
    g_assert_cmpint (push_data (thd + off, len, pts, FALSE), ==, GST_FLOW_OK);
  }
  g_assert_cmpuint (bin->groups, ==, 1);
  {
    guint before = count (TRUE);
    guint8 *tail_ref = g_malloc0 (DDP_HBR_CHUNK);
    gsize tail_len = 2 * DDP_MAT_BURST - DDP_HBR_CHUNK;
    GstSegment seg;
    GstCaps *caps = gst_caps_from_string ("audio/x-true-hd,framed=true,rate=48000,channels=6");
    memcpy (tail_ref, mat_ref->data + DDP_HBR_CHUNK, tail_len);
    push_event (gst_event_new_stream_start ("t2"));
    g_assert_cmpuint (count (TRUE), ==, before + 1);
    g_assert_true (holds (nth (before, TRUE), tail_ref, DDP_HBR_CHUNK));
    g_free (tail_ref);
    push_event (gst_event_new_caps (caps));
    gst_caps_unref (caps);
    gst_segment_init (&seg, GST_FORMAT_TIME);
    push_event (gst_event_new_segment (&seg));
  }
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  for (guint i = 0; i < n_aus; i++) {
    gsize off = g_array_index (aus, gsize, i * 2);
    gsize len = g_array_index (aus, gsize, i * 2 + 1);
    GstClockTime pts = 20 * GST_SECOND + (GstClockTime) i * GST_SECOND / 1200;
    g_assert_cmpint (push_data (thd + off, len, pts, FALSE), ==, GST_FLOW_OK);
  }
  g_assert_cmpuint (count (TRUE), ==, expected_chunks);
  g_assert_cmpuint (g_array_index (fed, GstClockTime, 0), ==, 20 * GST_SECOND);
  g_assert_true (holds (nth (0, TRUE), mat_ref->data, DDP_HBR_CHUNK));

  /* Seek: FLUSH_STOP resets MAT accumulator and queue, new timeline starts cleanly. */
  settle ();
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  {
    GstSegment seg;
    gst_segment_init (&seg, GST_FORMAT_TIME);
    push_event (gst_event_new_segment (&seg));
  }
  for (guint i = 0; i < n_aus; i++) {
    gsize off = g_array_index (aus, gsize, i * 2);
    gsize len = g_array_index (aus, gsize, i * 2 + 1);
    GstClockTime pts = 10 * GST_SECOND + (GstClockTime) i * GST_SECOND / 1200;
    g_assert_cmpint (push_data (thd + off, len, pts, FALSE), ==, GST_FLOW_OK);
  }
  g_assert_cmpuint (count (TRUE), ==, expected_chunks);
  g_assert_cmpuint (g_array_index (fed, GstClockTime, 0), ==, 10 * GST_SECOND);
  g_assert_true (holds (nth (0, TRUE), mat_ref->data, DDP_HBR_CHUNK));
  stop ();
  /* eARC output word restored on stop. */
  g_assert_true (output_is (2, 1, 8, 0, 0));
  set_output (2, 5, 0, 0, 0);

  /* EOS pads a partial tail (2 MAT bursts = 122880 B -> 1 full chunk + 24576 B tail). */
  start_truehd ("2");
  g_object_set (sink, "index", 1, NULL);
  for (guint i = 0; i < n_aus && bin->groups == 0; i++) {
    gsize off = g_array_index (aus, gsize, i * 2);
    gsize len = g_array_index (aus, gsize, i * 2 + 1);
    GstClockTime pts = (GstClockTime) i * GST_SECOND / 1200;
    g_assert_cmpint (push_data (thd + off, len, pts, FALSE), ==, GST_FLOW_OK);
  }
  g_assert_cmpuint (bin->groups, ==, 1);
  {
    guint before = count (TRUE);
    guint8 *tail_ref = g_malloc0 (DDP_HBR_CHUNK);
    gsize tail_len = 2 * DDP_MAT_BURST - DDP_HBR_CHUNK;
    memcpy (tail_ref, mat_ref->data + DDP_HBR_CHUNK, tail_len);
    push_event (gst_event_new_eos ());
    g_assert_cmpuint (count (TRUE), ==, before + 1);
    g_assert_true (holds (nth (before, TRUE), tail_ref, DDP_HBR_CHUNK));
    g_free (tail_ref);
  }
  stop ();

  g_free (lease);
  g_unlink (DDP_HBR_MARKER);
  g_unlink (DDP_LEASE);
  param ("es_ch", NULL); param ("es_rate", NULL); param ("es_out", NULL);
  g_rmdir (DDP_PARAMS);
  g_byte_array_unref (mat_ref);
  g_array_unref (aus);
  g_free (thd);
  g_print ("ok   truehdddp: HBR gate, 44.1 kHz gate, MAT 2.0 byte-exact over 98304 B carrier, seek, EOS\n");
}

/* Another track plays with caps when the user picks the DTS-HD one: the sink stays in PLAYING, and
 * is busy with that track's sound while dtsddp starts. quiet is earc_route's after the lease. */
static void start_after (const gchar *text, const gchar *quiet)
{
  GstPad *track = gst_pad_new ("track", GST_PAD_SRC), *pad;
  GstCaps *caps = gst_caps_from_string (text);
  GstElement *queue = gst_element_factory_make ("queue", NULL);
  GstSegment segment;

  marker ("2");
  param ("quiet", NULL);
  g_unlink (ROUTE_LOG);
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  player = gst_pipeline_new ("player");
  g_object_set (player, "auto-flush-bus", FALSE, NULL);
  sink = gst_element_factory_make ("audiosink", NULL);
  gst_bin_add_many (GST_BIN (player), queue, sink, NULL);
  g_assert_true (gst_element_link (queue, sink));
  pad = gst_element_get_static_pad (queue, "sink");
  gst_pad_set_active (track, TRUE);
  g_assert_cmpint (gst_pad_link (track, pad), ==, GST_PAD_LINK_OK);
  gst_element_set_state (player, GST_STATE_PLAYING);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (track, gst_event_new_stream_start ("last"));
  gst_pad_push_event (track, gst_event_new_caps (caps));
  gst_caps_unref (caps);
  gst_pad_push_event (track, gst_event_new_segment (&segment));
  g_assert_cmpint (gst_pad_push (track, gst_buffer_new_allocate (NULL, 4, NULL)), ==, GST_FLOW_OK);
  g_assert_cmpint (gst_element_get_state (player, NULL, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  g_atomic_int_set (&render_time, G_TIME_SPAN_SECOND);
  g_assert_cmpint (gst_pad_push (track, gst_buffer_new_allocate (NULL, 4, NULL)), ==, GST_FLOW_OK);
  gst_pad_unlink (track, pad);
  gst_pad_set_active (track, FALSE);
  gst_object_unref (pad);
  gst_object_unref (track);
  g_atomic_int_set (&connects, 0);
  seamless_sets = 0;
  param ("quiet", quiet);

  bin = (GstDtsDdp *) gst_element_factory_make ("dtsddp", NULL);
  gst_bin_add (GST_BIN (player), GST_ELEMENT (bin));
  g_assert_true (gst_element_link (GST_ELEMENT (bin), queue));
  input = gst_pad_new ("src", GST_PAD_SRC);
  gst_pad_set_active (input, TRUE);
  g_assert_cmpint (gst_pad_link (input, bin->sinkpad), ==, GST_PAD_LINK_OK);
  g_assert_true (gst_element_sync_state_with_parent (GST_ELEMENT (bin)));
  begin ("a");
  push_group (0);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  for (int i = 0; i < 300; i++) {
    g_mutex_lock (&sink_lock);
    gboolean done = sunk->len >= 4;
    g_mutex_unlock (&sink_lock);
    if (done) break;
    g_usleep (10 * G_TIME_SPAN_MILLISECOND);
  }
  g_assert_true (holds (nth (0, TRUE), hbr_ref, 3 * DDP_HBR_BURST));
}

/* earc_route has stopped eARC, and LG's sink is to start it with one connect (#86). */
static void test_one_start (void)
{
  gboolean seamless;

  g_mkdir_with_parents (DDP_PARAMS, 0700);
  param ("es_ch", "8\n"); param ("es_rate", "192000\n"); param ("es_out", "1\n");
  g_assert_true (g_file_set_contents (DDP_HBR_MARKER, "", 0, NULL));
  g_assert_true (g_file_set_contents (DDP_LEASE, "0", -1, NULL));
  set_output (2, 5, 0, 0, 0);
  sink_connects = TRUE;

  /* The first track: the sink connects at PLAYING. */
  connects = seamless_sets = 0;
  param ("quiet", "1\n");
  start ("2");
  push_group (0);
  g_assert_cmpint (gst_element_get_state (player, NULL, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  g_assert_cmpint (connects, ==, 1);
  g_assert_cmpint (seamless_sets, ==, 0);
  stop ();

  /* From a track with other caps, AC-3 5.1 and PCM: only the new caps connect. */
  for (int i = 0; i < 2; i++) {
    start_after (i ? "audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=2" : CX_CAPS "7", "1\n");
    g_assert_cmpint (connects, ==, 1);
    g_object_get (sink, "seamless", &seamless, NULL);
    g_assert_false (seamless);
    g_assert_cmpint (logged ("ddp: LG's sink does not restart the last track's renderer"), ==, 1);
    stop ();
  }

  /* From DTS-HD or AC-3 2.0: the sink ignores the same caps, so its restart is the one connect. */
  start_after (CX_CAPS "2", "1\n");
  g_assert_cmpint (connects, ==, 1);
  g_assert_cmpint (seamless_sets, ==, 0);
  stop ();

  /* An earc_route without the parameter, the C1's: LG's sink is left alone. */
  start_after (CX_CAPS "7", NULL);
  g_assert_cmpint (connects, ==, 2);
  g_assert_cmpint (seamless_sets, ==, 0);
  stop ();

  sink_connects = FALSE;
  g_unlink (DDP_HBR_MARKER);
  g_unlink (DDP_LEASE);
  param ("es_ch", NULL); param ("es_rate", NULL); param ("es_out", NULL); param ("quiet", NULL);
  g_rmdir (DDP_PARAMS);
  g_print ("ok   dtsddp: LG's sink starts eARC once, for a first track and after a track switch\n");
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
  /* truehdddp also checks the CX sink through lgroute_sink_state without warning, and refuses HBR. */
  {
    static const guint8 thd_au[10] = { 0x00, 0x05, 0x00, 0x00, 0xf8, 0x72, 0x6f, 0xba, 0x00, 0x00 };
    start_truehd ("2");
    g_object_set (sink, "index", 1, NULL);
    g_assert_cmpint (push_data (thd_au, sizeof thd_au, 0, FALSE), ==, GST_FLOW_OK);
    g_assert_null (bin->conv);
    g_assert_cmpint (logged ("ddp: not used: TrueHD requires high bitrate\n"), ==, 1);
    stop ();
  }
  g_print ("ok   dtsddp: a sink without pcm-multi-ch (CX) takes the E-AC-3 route\n");
}
