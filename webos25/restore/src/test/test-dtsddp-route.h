/* dtsddp route tests: gates, swap and timeline.
 * Part of test-dtsddp.c: included after test-dtsddp-harness.h, so it shares that
 * translation unit and its fakes. Not compiled on its own. */

static void test_gates (void)
{
  guint8 other[8192];
  gsize size = frame_at[1];
  GstBuffer *buffer;

  /* Every other gate open, the marker is what decides. */
  start (NULL); assert_dtsdec ("no test marker");
  buffer = nth (0, FALSE);
  g_assert_cmpint (gst_buffer_get_size (buffer), ==, 2048);
  g_assert_cmpint (gst_buffer_memcmp (buffer, 0, core_head, 4), ==, 0);
  /* The old PCM route is withdrawn: one line, no lease, no carrier. */
  g_assert_cmpint (logged ("not armed: PCM route withdrawn\n"), ==, 1);
  g_assert_cmpint (fake_writes, ==, 0);
  stop ();
  start ("3"); assert_dtsdec ("no test marker"); stop ();
  fake_receiver = 0;
  start ("2"); assert_dtsdec ("sound output is not an eARC receiver in Pass Through"); stop ();
  fake_receiver = 1;
  g_unlink (DDP_OK);
  start ("2"); assert_dtsdec ("LG's audio libraries are not the analysed builds"); stop ();
  g_assert_true (g_file_set_contents (DDP_OK, "", 0, NULL));
  fake_decode = 1;
  start ("2"); assert_dtsdec ("DTS is set to decode"); stop ();
  fake_decode = 0;
  fake_earc = 0;
  start ("2"); assert_dtsdec ("Sndout EARC OnOff is 0, not on"); stop ();
  fake_earc = 1;

  /* LG's sink: absent, another build, an AMIXER, another index, PCM bypass on. */
  g_unlink (LGROUTE_SINK_OK);
  start ("2"); assert_dtsdec ("no LG sink");
  g_assert_cmpint (logged ("ddp: not armed: 0 verified LG sinks in the pipeline (1 audiosink elements;"), ==, 1);
  stop ();
  g_assert_true (g_file_set_contents (LGROUTE_SINK_OK, "", 0, NULL));
  start ("2"); g_object_set (sink, "mixer", TRUE, NULL); assert_dtsdec ("LG's sink is AMIXER0"); stop ();
  start ("2"); g_object_set (sink, "index", 2, NULL); assert_dtsdec ("LG's sink is ADEC2"); stop ();
  start ("2"); g_object_set (sink, "pcm-multi-ch", TRUE, NULL); assert_dtsdec ("LG's sink is ADEC0 with PCM bypass"); stop ();

  /* The first frame: no extension, 1024 samples, 44.1 kHz, cut short. */
#define NOT_HD "not a 48 kHz DTS-HD frame with a 512-sample core"
  start ("2"); push_data (dts, 2012, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  memcpy (other, dts, size); memset (other + 2012, 0, size - 2012);
  start ("2"); push_data (other, size, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  memcpy (other, dts, size); other[5] = (other[5] & 3) | 31 << 2;
  start ("2"); push_data (other, size, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  memcpy (other, dts, size); other[8] = (other[8] & 0xc3) | 8 << 2;
  start ("2"); push_data (other, size, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  start ("2"); push_data (dts, size - 1, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  /* A stray extension before the first core is waited out, at most 8 of them. */
  start ("2");
  push_data (dts + 2012, size - 2012, 0, TRUE);
  g_assert_false (bin->decided);
  push_group (0);
  g_assert_nonnull (bin->conv);
  stop ();
  start ("2");
  for (int i = 0; i < 9; i++) push_data (dts + 2012, size - 2012, 0, FALSE);
  assert_dtsdec (NOT_HD);
  stop ();

  /* LG's decoder does not start: its error stays in the bin, the eARC word goes back. */
  set_output (2, 1, 6, 0, 0);
  dec_fails = TRUE;
  start ("2");
  push_group (0);
  g_assert_cmpint (decs_made, ==, 1);
  g_assert_null (bin->conv);
  g_assert_cmpint (logged ("ddp: not used: LG's E-AC-3 decoder did not start\n"), ==, 1);
  g_assert_cmpint (gst_buffer_memcmp (nth (0, FALSE), 0, core_head, 4), ==, 0);
  g_assert_true (output_is (2, 1, 6, 0, 0));
  stop ();
  dec_fails = FALSE;
  g_print ("ok   dtsddp: every closed gate leaves dtsdec, the PCM route never arms\n");
}

static void test_swap (void)
{
  static const guint8 zeros[2 * DDP_BURST];
  guint8 *big = g_malloc0 (9000);
  GstBuffer *es;

  /* Three frames make one E-AC-3 frame and, byte for byte, ffmpeg's three bursts. */
  set_output (2, 5, 0, 0, 0);
  start ("2");
  g_object_set (sink, "index", 1, NULL);
  push (0, 0); push (1, FRAME_TIME);
  g_assert_cmpint (fed->len, ==, 0);
  push (2, 2 * FRAME_TIME);
  g_assert_cmpint (fed->len, ==, 1);
  g_assert_cmpint (last_dec->index_at_ready, ==, 1);
  g_assert_cmpstr (fed_caps, ==, "audio/x-eac3, framed=(boolean)true, parsed=(boolean)true, rate=(int)48000, channels=(int)2");
  g_assert_cmpint (sunk->len, ==, 2);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  g_assert_true (all (nth (0, FALSE), 0x11));
  g_assert_cmpint (gst_buffer_get_size (nth (0, FALSE)), ==, PCM_SIZE);
  /* From here the sink only sees LG's own word and no bypass. */
  g_assert_cmpint (fake_writes, ==, 0);
  gboolean pcm;
  g_object_get (sink, "pcm-multi-ch", &pcm, NULL);
  g_assert_false (pcm);

  /* A frame that is not 512 samples at 48 kHz leaves its slot silent. */
  push (0, 64 * GST_MSECOND);
  memcpy (big, dts, frame_at[1]);
  big[5] = (big[5] & 3) | 31 << 2;
  push_data (big, frame_at[1], 64 * GST_MSECOND + FRAME_TIME, FALSE);
  push (2, 64 * GST_MSECOND + 2 * FRAME_TIME);
  es = nth (1, TRUE);
  g_assert_cmpint (gst_buffer_memcmp (es, 0, ref, DDP_BURST), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_BURST, zeros, DDP_BURST), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, 2 * DDP_BURST, ref + 2 * DDP_BURST, DDP_BURST), ==, 0);
  g_assert_cmpint (bin->bad, ==, 1);
  /* So does a core longer than any at 48 kHz, which the muxer would pack. */
  push (0, 96 * GST_MSECOND);
  memcpy (big, dts, frame_at[1]);
  big[5] = (big[5] & 0xfc) | (2999 >> 12);
  big[6] = 2999 >> 4;
  big[7] = (big[7] & 0x0f) | (2999 & 15) << 4;
  memset (big + frame_at[1], 0, 9000 - frame_at[1]);
  g_assert_cmpint (dts_core_size (big, 9000), ==, 3000);
  push_data (big, 3000, GST_CLOCK_TIME_NONE, FALSE);
  push (2, GST_CLOCK_TIME_NONE);
  g_assert_cmpint (gst_buffer_memcmp (nth (2, TRUE), DDP_BURST, zeros, DDP_BURST), ==, 0);
  g_assert_cmpint (bin->bad, ==, 2);

  /* EOS: the partial group is padded, its frame sent, then EOS. */
  push (0, 128 * GST_MSECOND);
  g_assert_cmpint (fed->len, ==, 3);
  push_event (gst_event_new_eos ());
  g_assert_cmpint (fed->len, ==, 4);
  es = nth (3, TRUE);
  g_assert_cmpint (gst_buffer_memcmp (es, 0, ref, DDP_BURST), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_BURST, zeros, 2 * DDP_BURST), ==, 0);
  g_assert_true (g_str_has_suffix (seen->str, "buffer eos "));
  stop ();

  /* A frame too large for its burst goes as its core, and so does the rest of the track,
   * seeks included. A new stream is DTS-HD again. */
  make_big (big);
  start ("2");
  push (0, 0);
  push_data (big, 9000, FRAME_TIME, FALSE);
  push (2, 2 * FRAME_TIME);
  push_group (32 * GST_MSECOND);
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  push_event (gst_event_new_segment (&segment));
  push_group (10 * GST_SECOND);
  es = nth (0, TRUE);
  g_assert_cmpint (gst_buffer_memcmp (es, 0, ref, DDP_BURST), ==, 0);
  assert_core (es, DDP_BURST, big, 9000, ref, DDP_BURST);
  assert_core (es, 2 * DDP_BURST, dts + frame_at[2], frame_at[3] - frame_at[2], ref, DDP_BURST);
  for (int k = 1; k < 3; k++)
    for (int i = 0; i < 3; i++)
      assert_core (nth (k, TRUE), i * DDP_BURST, dts + frame_at[i], frame_at[i + 1] - frame_at[i], ref, DDP_BURST);
  g_assert_cmpint (bin->core_only, ==, 8);
  g_assert_cmpint (logged ("ddp: a DTS-HD frame does not fit its burst, the rest of this track goes as its core\n"), ==, 1);
  begin ("b");
  push_group (11 * GST_SECOND);
  g_assert_true (holds (nth (3, TRUE), ref, DDP_CHUNK));
  g_assert_cmpint (bin->core_only, ==, 8);
  stop ();

  /* Mode 1 runs the same chain and changes nothing. */
  start ("1");
  for (int i = 0; i < 4; i++) push_group (i * 32 * GST_MSECOND);
  g_assert_cmpint (count (TRUE), ==, 4);
  for (int i = 0; i < 4; i++) {
    g_assert_true (all (nth (i, TRUE), 0xe5));
    g_assert_true (all (nth (i, FALSE), 0x11));
  }
  g_assert_cmpint (logged ("ddp: ES buffer, 24576 bytes, e5e5e5e5e5e5e5e5, pts 0:00:00."), ==, 3);
  stop ();
  es_size = 6144;
  start ("1");
  push_group (0); push_group (32 * GST_MSECOND);
  g_assert_cmpint (count (TRUE), ==, 2);
  g_assert_true (all (nth (1, TRUE), 0xe5));
  g_assert_true (bin->armed);
  stop ();
  es_size = DDP_CHUNK;
  g_free (big);
  g_print ("ok   dtsddp: bursts as ffmpeg's, silent slot, EOS padding, core for the rest of the track, mode 1 untouched\n");
}

static void test_timeline (void)
{
#define AT(i) g_array_index (fed, GstClockTime, i)
  set_output (2, 5, 0, 0, 0);
  /* Millisecond PTS (Matroska) do not bend the 32 ms steps. */
  start ("2");
  for (int i = 0; i < 12; i++) push (i % 3, 5 * GST_SECOND + (i * FRAME_TIME + GST_MSECOND / 2) / GST_MSECOND * GST_MSECOND);
  g_assert_cmpint (fed->len, ==, 4);
  for (int i = 0; i < 4; i++) g_assert_cmpint (AT (i), ==, 5 * GST_SECOND + i * 32 * GST_MSECOND);
  for (int i = 0; i < 4; i++) g_assert_true (holds (nth (i, TRUE), ref, DDP_CHUNK));
  /* No PTS: the line goes on. 90 ms off: it does not bend. 110 ms off: padded, new line. */
  push (0, GST_CLOCK_TIME_NONE); push (1, GST_CLOCK_TIME_NONE); push (2, GST_CLOCK_TIME_NONE);
  g_assert_cmpint (AT (4), ==, 5128 * GST_MSECOND);
  push_group (5160 * GST_MSECOND + 90 * GST_MSECOND);
  g_assert_cmpint (AT (5), ==, 5160 * GST_MSECOND);
  push (0, 5192 * GST_MSECOND);
  push_group (5192 * GST_MSECOND + FRAME_TIME + 110 * GST_MSECOND);
  g_assert_cmpint (fed->len, ==, 8);
  g_assert_cmpint (AT (6), ==, 5192 * GST_MSECOND);
  g_assert_cmpint (AT (7), ==, 5192 * GST_MSECOND + FRAME_TIME + 110 * GST_MSECOND);
  g_assert_cmpint (gst_buffer_memcmp (nth (6, TRUE), 0, ref, DDP_BURST), ==, 0);
  g_assert_true (holds (nth (7, TRUE), ref, DDP_CHUNK));
  /* A discontinuity takes the source's PTS however near. */
  push_data (dts, frame_at[1], 5350 * GST_MSECOND, TRUE);
  push (1, 5350 * GST_MSECOND + FRAME_TIME); push (2, 5350 * GST_MSECOND + 2 * FRAME_TIME);
  g_assert_cmpint (AT (8), ==, 5350 * GST_MSECOND);
  g_assert_true (g_str_has_suffix (dec_seen->str, "frame! frame frame frame frame frame frame frame! frame! "));
  stop ();

  /* Frames in pieces, with junk before them. */
  start ("2");
  push_group (0);
  guint8 junk[100] = { 0 };
  push_data (junk, sizeof junk, 32 * GST_MSECOND, FALSE);
  for (gsize at = 0; at < frame_at[3]; at += 1000)
    push_data (dts + at, MIN (1000, frame_at[3] - at), GST_CLOCK_TIME_NONE, FALSE);
  g_assert_cmpint (fed->len, ==, 2);
  g_assert_true (holds (nth (1, TRUE), ref, DDP_CHUNK));
  stop ();

  /* LG's ES buffers take the bursts in order. LG can repeat a PTS: a tester's C1 gave the
   * third buffer the second one's (41.749 s twice). Each still gets its own group. */
#define G(k) (41717 * GST_MSECOND + (k) * DDP_GROUP)
  start ("2");
  es_hold = TRUE;
  for (int k = 0; k < 14; k++) push_marked (k, G (k));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 14);
  static const int lg[] = { 0, 1, 1, 3, 3, 5 };
  for (int k = 0; k < 6; k++) {
    g_mutex_lock (&bin->lock);
    bin->stats_at -= k == 5 ? 10 * G_TIME_SPAN_SECOND : 0;
    g_mutex_unlock (&bin->lock);
    release (G (lg[k]));
  }
  for (int k = 0; k < 6; k++) g_assert_true (is_marked (nth (k, TRUE), k));
  g_assert_cmpint (logged ("6 ES buffers (6 swapped, 0 zeroed, 0 dropped, 2 with a repeated PTS), 14 PCM; "
      "8 queued, 0 skipped by LG, 0 lost\n"), ==, 1);
  /* LG skipped frame 7: its bursts go, and frame 8's buffer takes frame 8's. */
  gst_buffer_unref (g_queue_pop_nth (&held, 1));
  release (G (6)); release (G (8)); release (G (9));
  g_assert_true (is_marked (nth (6, TRUE), 6));
  g_assert_true (is_marked (nth (7, TRUE), 8));
  g_assert_true (is_marked (nth (8, TRUE), 9));
  g_assert_cmpint (bin->skipped, ==, 1);
  /* Three groups behind (three misses in a row) still takes the head. Four is silence, which
   * leaves the queue and is logged once. 10 ms late is still the same group. */
  release (G (10) - 3 * DDP_GROUP);
  g_assert_true (is_marked (nth (9, TRUE), 10));
  release (G (11) - 4 * DDP_GROUP);
  g_assert_true (all (nth (10, TRUE), 0));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 3);
  g_assert_cmpint (logged ("ddp: no bursts for the ES buffer at 0:00:41.941000000 (3 queued, the first at 0:00:42.069000000)\n"), ==, 1);
  release (G (11) + 10 * GST_MSECOND);
  g_assert_true (is_marked (nth (11, TRUE), 11));
  /* Far after every queued group: LG skipped them all. */
  release (G (13) + GST_SECOND);
  g_assert_true (all (nth (12, TRUE), 0));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 0);
  g_assert_cmpint (bin->skipped, ==, 3);
  g_assert_cmpint (bin->zeroed, ==, 2);
  g_assert_cmpint (logged ("no bursts for the ES buffer"), ==, 1);
  g_assert_true (g_queue_is_empty (&held));
  es_hold = FALSE;
  /* The decoder gives no ES at all: the queue stays bounded. */
  es_off = TRUE;
  for (int i = 0; i < 200; i++) push_group (G (14 + i));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, DDP_MAX_QUEUE);
  g_assert_cmpint (bin->overflow, ==, 200 - DDP_MAX_QUEUE);
  es_off = FALSE;
  stop ();

  /* A seek clears the queue, the partial group and the line, and the flush goes through. */
  start ("2");
  push_group (0);
  es_off = TRUE;
  push_group (32 * GST_MSECOND);
  es_off = FALSE;
  push (0, 64 * GST_MSECOND); push (1, 64 * GST_MSECOND + FRAME_TIME);
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 1);
  push_event (gst_event_new_flush_start ());
  g_assert_true (GST_PAD_IS_FLUSHING (last_dec->sinkpad));
  push_event (gst_event_new_flush_stop (TRUE));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 0);
  g_assert_false (GST_CLOCK_TIME_IS_VALID (((GstDts2Eac3 *) bin->conv)->next_pts));
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  segment.start = segment.time = segment.position = 40 * GST_SECOND;
  push_event (gst_event_new_segment (&segment));
  push_event (gst_event_new_tag (gst_tag_list_new (GST_TAG_LANGUAGE_CODE, "en", NULL)));
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  push_group (40 * GST_SECOND);
  g_assert_cmpint (fed->len, ==, 1);
  g_assert_cmpint (AT (0), ==, 40 * GST_SECOND);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  g_assert_true (g_str_has_suffix (dec_seen->str, "flush-stop segment tag frame! "));
  g_assert_true (g_str_has_suffix (seen->str, "flush-stop segment tag buffer "));
  /* A short seek too, though it lands less than 100 ms off the old line. */
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  push_event (gst_event_new_segment (&segment));
  push_group (40 * GST_SECOND + 100 * GST_MSECOND);
  g_assert_cmpint (AT (1), ==, 40 * GST_SECOND + 100 * GST_MSECOND);
  g_assert_true (holds (nth (1, TRUE), ref, DDP_CHUNK));
  stop ();
  g_print ("ok   dtsddp: 32 ms steps, resync, pairing in order, bounded queue, seek\n");
}
