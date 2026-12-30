/* dtsddp fall-back, control and async tests.
 * Part of test-dtsddp.c: included after test-dtsddp-harness.h, so it shares that
 * translation unit and its fakes. Not compiled on its own. */

static void assert_segment (GstPad *pad, GstClockTime start)
{
  GstEvent *event = gst_pad_get_sticky_event (pad, GST_EVENT_SEGMENT, 0);
  const GstSegment *segment;
  g_assert_nonnull (event);
  gst_event_parse_segment (event, &segment);
  g_assert_cmpint (segment->start, ==, start);
  gst_event_unref (event);
}

static void test_fall_back (void)
{
  GstBuffer *buffer;
  GstSegment segment;

  /* LG's decoder sees one clean start, and so does the sink behind it. */
  set_output (2, 1, 6, 0, 0);
  start ("2");
  push_event (gst_event_new_tag (gst_tag_list_new (GST_TAG_LANGUAGE_CODE, "en", NULL)));
  push_group (0);
  g_assert_cmpstr (dec_seen->str, ==, "stream-start caps segment tag frame! ");
  g_assert_cmpstr (seen->str, ==, "stream-start caps:S16LE/lg segment tag buffer ");
  stop ();

  /* A wrong ES size after a seek: the buffers are dropped, and the next DTS buffer is
   * dtsdec's, which gets caps and the segment of that seek and sends the core with caps of
   * its own. The sink already holds that very segment event and is not sent it again. */
  set_output (2, 1, 6, 0, 0);
  start ("2");
  push_group (0);
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  gst_segment_init (&segment, GST_FORMAT_TIME);
  segment.start = segment.time = segment.position = 40 * GST_SECOND;
  push_event (gst_event_new_segment (&segment));
  es_size = 20160;
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  push_group (40 * GST_SECOND);
  g_assert_true (bin->armed);
  g_assert_cmpint (count (TRUE), ==, 0);
  g_assert_cmpint (count (FALSE), ==, 1);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  GstElement *adec = bin->adec;
  g_string_set_size (seen, 0);
  g_ptr_array_set_size (sunk, 0);
  push_group (40 * GST_SECOND + 32 * GST_MSECOND);
  g_assert_false (bin->armed);
  g_assert_cmpint (fed->len, ==, 1);
  g_assert_cmpint (logged ("ddp: failed: LG's ES buffer is 20160 bytes, not 24576\n"), ==, 1);
  g_assert_cmpint (logged ("ddp: dtsdec takes over: LG's ES buffer is not 24576 bytes\n"), ==, 1);
  g_assert_true (output_is (2, 1, 6, 0, 0));
  g_assert_cmpstr (seen->str, ==, "caps:S16LE buffer ");
  assert_segment (GST_AUDIO_DECODER_SINK_PAD (bin->dtsdec), 40 * GST_SECOND);
  assert_segment (GST_BASE_SINK_PAD (sink), 40 * GST_SECOND);
  GstCaps *caps = gst_pad_get_current_caps (GST_AUDIO_DECODER_SINK_PAD (bin->dtsdec));
  g_assert_cmpstr (gst_structure_get_name (gst_caps_get_structure (caps, 0)), ==, "audio/x-dts");
  gst_caps_unref (caps);
  g_assert_cmpint (count (TRUE), ==, 0);
  g_assert_cmpint (count (FALSE), ==, 3);
  for (int i = 0; i < 3; i++) {
    buffer = nth (i, FALSE);
    g_assert_cmpint (gst_buffer_get_size (buffer), ==, 2048);
    g_assert_cmpint (gst_buffer_memcmp (buffer, 0, core_head, 4), ==, 0);
    g_assert_cmpint (GST_BUFFER_PTS (buffer), >=, 40 * GST_SECOND + 32 * GST_MSECOND + i * FRAME_TIME - GST_MSECOND);
  }
  /* Parked: kept alive for its hardware, locked, and off the stream. Its late buffers stay
   * in the bin, are no flow error to it, and it can neither write the eARC word nor end
   * playback with an error (stop() checks the bus). */
  g_assert_true (bin->adec == adec);
  g_assert_cmpint (GST_STATE (adec), ==, GST_STATE_PLAYING);
  g_assert_true (gst_element_is_locked_state (adec));
  fake_writes = 0;
  bin->wrote_at -= G_TIME_SPAN_SECOND;
  fake_dec_output ((FakeDec *) adec, 32 * GST_MSECOND);
  g_assert_cmpint (pcm_flow, ==, GST_FLOW_OK);
  g_assert_cmpint (es_flow, ==, GST_FLOW_OK);
  g_assert_cmpint (count (FALSE), ==, 3);
  g_assert_cmpint (count (TRUE), ==, 0);
  g_assert_cmpint (fake_writes, ==, 0);
  GST_ELEMENT_ERROR (adec, STREAM, DECODE, (NULL), ("late"));
  /* A child of LG's decoder would be caught the same way. */
  GstElement *inner = gst_element_factory_make ("dts2eac3", NULL);
  gst_object_set_parent (GST_OBJECT (inner), GST_OBJECT (adec));
  gst_element_set_bus (inner, GST_ELEMENT_BUS (adec));
  GST_ELEMENT_ERROR (inner, STREAM, DECODE, (NULL), ("inner"));
  gst_element_set_bus (inner, NULL);
  gst_object_unparent (GST_OBJECT (inner));
  /* A pause and a seek reach dtsdec, not the parked decoder. */
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PAUSED), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint (GST_STATE (adec), ==, GST_STATE_PLAYING);
  g_string_set_size (dec_seen, 0);
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  g_assert_cmpstr (dec_seen->str, ==, "");
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  push_event (gst_event_new_segment (&segment));
  g_ptr_array_set_size (sunk, 0);
  push_group (0);
  g_assert_cmpint (count (FALSE), ==, 3);
  g_assert_cmpint (decs_made, ==, 1);
  stop ();
  es_size = DDP_CHUNK;

  /* LG's decoder refuses a frame, or reports an error. */
  dec_refuses = TRUE;
  start ("2");
  push_group (0);
  push_group (32 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: dtsdec takes over: LG's decoder refused an E-AC-3 frame\n"), ==, 1);
  g_assert_cmpint (count (FALSE), ==, 3);
  stop ();
  dec_refuses = FALSE;
  start ("2");
  push_group (0);
  GST_ELEMENT_ERROR (bin->adec, STREAM, DECODE, (NULL), ("now"));
  push_group (32 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: dtsdec takes over: LG's decoder reported an error\n"), ==, 1);
  stop ();

  /* More than a few frames that are not 512 samples at 48 kHz. */
  guint8 *other = g_memdup (dts, frame_at[1]);
  other[5] = (other[5] & 3) | 31 << 2;
  start ("2");
  push_group (0);
  for (int i = 0; i < DDP_MAX_BAD; i++) push_data (other, frame_at[1], GST_CLOCK_TIME_NONE, FALSE);
  g_assert_null (bin->failed);
  g_assert_true (all (nth (2, TRUE), 0));
  push_data (other, frame_at[1], GST_CLOCK_TIME_NONE, FALSE);
  g_assert_true (bin->armed);
  push_data (other, frame_at[1], GST_CLOCK_TIME_NONE, FALSE);
  g_assert_false (bin->armed);
  stop ();
  g_free (other);

  /* The sound output leaves the receiver: silence at once, dtsdec at the next stream. */
  start ("2");
  push_group (0);
  g_atomic_int_set (&fake_receiver, 0);
  push_group (32 * GST_MSECOND);
  g_assert_true (all (nth (1, TRUE), 0));
  g_assert_true (all (nth (1, FALSE), 0));
  g_atomic_int_set (&fake_receiver, 1);
  push_group (64 * GST_MSECOND);
  g_assert_true (all (nth (2, TRUE), 0));
  g_assert_true (bin->armed);
  begin ("b");
  push_group (0);
  g_assert_false (bin->armed);
  g_assert_cmpint (fed->len, ==, 3);
  stop ();

  /* LG's sink turns out to be another one when new caps come. */
  start ("2");
  push_group (0);
  g_object_set (sink, "index", 1, NULL);
  lg_caps (2);
  push_group (32 * GST_MSECOND);
  g_assert_cmpint (count (TRUE), ==, 1);
  g_assert_cmpint (logged ("ddp: failed: LG's sink is not the one the stream started on\n"), ==, 1);
  stop ();

  /* Stopped and started again, the same bin decides again. */
  start ("2");
  push_group (0);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_READY), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_null (bin->conv);
  gst_pad_set_active (input, FALSE);
  gst_pad_set_active (input, TRUE);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  begin ("c");
  g_ptr_array_set_size (sunk, 0);
  push_group (0);
  g_assert_cmpint (decs_made, ==, 2);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  stop ();
  g_print ("ok   dtsddp: sticky events both ways, fall back to the core, parked decoder, lost output\n");
}

static void test_control (void)
{
  /* LG set its PCM word for our DTS: ours goes in before LG's decoder starts, and back out. */
  set_output (2, 1, 6, 0, 0);
  start ("2");
  push (0, 0);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_cmpint (fake_writes, ==, 1);
  g_assert_cmpint (logged ("ddp: eARC output 2,1,6,0,0 (arm)\n"), ==, 1);
  /* LG writes its own back before its renderer opens: the caps step does not wait. */
  set_output (2, 1, 6, 0, 0);
  lg_caps (2);
  push (1, FRAME_TIME); push (2, 2 * FRAME_TIME);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_cmpint (logged ("ddp: eARC output 2,1,6,0,0 (caps)\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  /* While buffers flow: at most once a second, three times a stream. */
  for (int i = 1; i <= 5; i++) {
    set_output (2, 1, 6, 0, 0);
    push_group (i * 64 * GST_MSECOND);
    g_assert_cmpint (fake_writes, ==, 0);
    g_mutex_lock (&bin->lock);
    bin->wrote_at -= G_TIME_SPAN_SECOND;
    g_mutex_unlock (&bin->lock);
    push_group (i * 64 * GST_MSECOND + 32 * GST_MSECOND);
    g_assert_cmpint (fake_writes, ==, i <= 3 ? 1 : 0);
  }
  set_output (2, 5, 0, 0, 0);
  stop ();
  g_assert_true (output_is (2, 1, 6, 0, 0));

  /* Still written by LG at the end: left alone. */
  start ("2");
  push_group (0);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  set_output (2, 7, 0, 0, 0);
  stop ();
  g_assert_true (output_is (2, 7, 0, 0, 0));
  g_assert_cmpint (fake_writes, ==, 0);

  /* Words LG's renderer already connects with are not touched: st 1, and st 2 with 5..7. */
  static const long fine[][2] = { {1, 1}, {1, 9}, {2, 5}, {2, 6}, {2, 7} };
  for (guint i = 0; i < G_N_ELEMENTS (fine); i++) {
    set_output (fine[i][0], fine[i][1], 8, 192000, 0);
    start ("2");
    push_group (0);
    stop ();
    g_assert_true (output_is (fine[i][0], fine[i][1], 8, 192000, 0));
    g_assert_cmpint (fake_writes, ==, 0);
  }

  /* Mixed: silence, nothing is written; unmixed, the bursts go out. */
  set_output (2, 1, 6, 0, 1);
  start ("2");
  push_group (0);
  g_assert_true (all (nth (0, TRUE), 0));
  g_assert_true (all (nth (0, FALSE), 0x11));
  g_assert_cmpint (fake_writes, ==, 0);
  set_output (2, 5, 0, 0, 0);
  push_group (32 * GST_MSECOND);
  g_assert_true (holds (nth (1, TRUE), ref, DDP_CHUNK));
  /* Each change is logged, not twice a second. */
  g_assert_cmpint (logged ("(changed)"), ==, 0);
  g_mutex_lock (&bin->lock);
  bin->logged_at -= G_TIME_SPAN_SECOND;
  g_mutex_unlock (&bin->lock);
  push_group (64 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: eARC output 2,5,0,0,0 (changed)\n"), ==, 1);
  g_mutex_lock (&bin->lock);
  bin->lines = 20;
  bin->logged_at -= G_TIME_SPAN_SECOND;
  g_mutex_unlock (&bin->lock);
  set_output (2, 6, 0, 0, 0);
  push_group (96 * GST_MSECOND);
  g_assert_cmpint (logged ("(changed)"), ==, 1);
  stop ();

  /* A switch to the file's AC-3 track (a CX, issue #86): LG writes the next track's word
   * while our buffers still flow. It stays, before and after the stop, and nothing more of
   * this track goes out. */
  set_output (2, 1, 0, 0, 1);
  start ("2");
  push (0, 0);
  g_assert_cmpint (fake_writes, ==, 0);
  set_output (2, 1, 0, 0, 0);
  lg_caps (2);
  push (1, FRAME_TIME); push (2, 2 * FRAME_TIME);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  set_output (2, 2, 0, 0, 0);
  g_mutex_lock (&bin->lock);
  bin->wrote_at -= G_TIME_SPAN_SECOND;
  g_mutex_unlock (&bin->lock);
  guint sent = count (TRUE) + count (FALSE);
  push_group (32 * GST_MSECOND);
  push_group (64 * GST_MSECOND);
  g_assert_cmpint (count (TRUE) + count (FALSE), ==, sent);
  g_assert_true (output_is (2, 2, 0, 0, 0));
  g_assert_cmpint (logged ("ddp: LG set eARC up for the next track, this one ends\n"), ==, 1);
  stop ();
  g_assert_true (output_is (2, 2, 0, 0, 0));
  g_assert_cmpint (fake_writes, ==, 0);
  g_assert_cmpint (logged ("ddp: eARC output back to"), ==, 0);

  /* A switch to the file's E-AC-3 track (a C1, issue #146): LG's word for that track is the one
   * this stream wrote, so nothing shows that LG wrote it. It stays. */
  set_output (2, 1, 6, 0, 0);
  start ("2");
  push_group (0);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  set_output (2, 5, 0, 0, 0);
  end_track ();
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_cmpint (fake_writes, ==, 0);
  g_assert_cmpint (logged ("ddp: eARC output back to"), ==, 0);
  g_assert_cmpint (logged ("ddp: another track follows, eARC output stays\n"), ==, 1);
  stop ();

  /* To a track that LG calls PCM: its word came while our buffers flowed and was written over. */
  set_output (2, 1, 6, 0, 0);
  start ("2");
  push_group (0);
  set_output (2, 1, 6, 0, 0);
  g_mutex_lock (&bin->lock);
  bin->wrote_at -= G_TIME_SPAN_SECOND;
  g_mutex_unlock (&bin->lock);
  push_group (32 * GST_MSECOND);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  end_track ();
  g_assert_true (output_is (2, 1, 6, 0, 0));
  stop ();

  /* LG's PCM word for our own stream while buffers flow (a C1, issue #72) is written over
   * but not kept: the stop puts back the word from before the DTS-HD track. */
  set_output (2, 1, 0, 0, 1);
  start ("2");
  push (0, 0);
  set_output (2, 1, 0, 0, 0);
  lg_caps (2);
  push (1, FRAME_TIME); push (2, 2 * FRAME_TIME);
  set_output (2, 1, 6, 0, 0);
  g_mutex_lock (&bin->lock);
  bin->wrote_at -= G_TIME_SPAN_SECOND;
  g_mutex_unlock (&bin->lock);
  push_group (32 * GST_MSECOND);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  stop ();
  g_assert_true (output_is (2, 1, 0, 0, 1));

  /* Dropped without a clean stop, the bin still puts the word back. */
  set_output (2, 5, 0, 0, 0);
  bin = (GstDtsDdp *) gst_object_ref_sink (gst_element_factory_make ("dtsddp", NULL));
  bin->wrote = TRUE;
  bin->start[0] = 2;
  bin->start[1] = 1;
  gst_object_unref (bin);
  g_assert_true (output_is (2, 1, 0, 0, 0));
  g_print ("ok   dtsddp: eARC output word written, paced, logged and put back\n");
}

static gpointer push_second (gpointer data)
{
  (void) data;
  for (int i = 0; i < 30; i++)
    for (int j = 0; j < 3; j++)
      if (push (j, i * 32 * GST_MSECOND + j * FRAME_TIME) != GST_FLOW_OK)
        return NULL;
  return NULL;
}

/* LG's decoder answers later, from its own thread, as on the TV: the bin must not hold up
 * preroll (the sink prerolls on LG's PCM), a pause, or a stop with buffers in flight. */
static void test_async (void)
{
  GstState state;
  GThread *thread;

  set_output (2, 1, 6, 0, 0);
  async_dec = TRUE;
  marker ("2");
  start_state (GST_STATE_PAUSED);
  begin ("a");
  thread = g_thread_new ("streaming", push_second, NULL);
  g_assert_cmpint (gst_element_get_state (player, &state, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  g_assert_cmpint (state, ==, GST_STATE_PAUSED);
  g_assert_true (bin->armed);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint (gst_element_get_state (player, &state, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  g_assert_cmpint (state, ==, GST_STATE_PLAYING);
  g_assert_cmpint (logged ("(PLAYING)\n"), ==, 1);
  g_usleep (200 * G_TIME_SPAN_MILLISECOND);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PAUSED), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint (gst_element_get_state (player, &state, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  g_usleep (100 * G_TIME_SPAN_MILLISECOND);
  g_mutex_lock (&sink_lock);
  g_assert_cmpint (count (TRUE), >=, 5);
  for (guint i = 0; i < count (TRUE); i++) g_assert_true (holds (nth (i, TRUE), ref, DDP_CHUNK));
  g_mutex_unlock (&sink_lock);
  stop ();
  g_thread_join (thread);
  g_assert_true (output_is (2, 1, 6, 0, 0));

  /* The same with a fall back while LG's decoder still works off its queue. */
  es_size = 100;
  marker ("2");
  start_state (GST_STATE_PLAYING);
  begin ("a");
  thread = g_thread_new ("streaming", push_second, NULL);
  g_thread_join (thread);
  g_usleep (100 * G_TIME_SPAN_MILLISECOND);
  push_group (30 * 32 * GST_MSECOND);
  g_assert_false (bin->armed);
  g_assert_cmpint (count (TRUE), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (g_ptr_array_index (sunk, sunk->len - 1), 0, core_head, 4), ==, 0);
  g_assert_true (output_is (2, 1, 6, 0, 0));
  stop ();
  es_size = DDP_CHUNK;
  async_dec = FALSE;
  g_print ("ok   dtsddp: preroll, pause, stop and fall back with an asynchronous decoder\n");
}
