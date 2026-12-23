/* Dolby Vision profile 7 with the enhancement layer on a PID of its own, as on UHD
 * Blu-ray discs and in the .m2ts files made from them. LG gives that track a video pad
 * of its own that nothing plays, and the main track plays as HDR10. Here it gets no pad:
 * its access units go into those of the main track, as in MKV files and as dovi_tool
 * joins them. Its NAL units are wrapped in type 63, the RPU stays as it is. From there on
 * both kinds of files are the same.
 *
 * Included in tsdemux.c by patch-m2ts-p7.py. */

/* so many main pictures wait for the enhancement layer, about two seconds */
#define P7_MAX_WAIT 48

typedef struct
{
  GstBuffer *buffer;
  guint64 ts;                   /* DTS as in the file, 90 kHz */
} P7Unit;

/* The PID with the enhancement layer of this video track, 0 if there is none. */
static guint16
gst_ts_demux_p7_el_pid (GstTSDemux * demux, MpegTSBaseProgram * program,
    guint16 pid)
{
  guint i;

  if (!program->pmt || !demux->dolby_vision_support || !dts_restore_p7_dv ())
    return 0;

  for (i = 0; i < program->pmt->streams->len; i++) {
    const GstMpegtsPMTStream *es = g_ptr_array_index (program->pmt->streams, i);
    const GstMpegtsDescriptor *desc;

    if (es->pid == pid)
      continue;
    desc = gst_mpegts_find_descriptor (es->descriptors,
        GST_MTS_DESC_DOVI_VIDEO_STREAM);
    if (desc) {
      if (desc->length >= 6
          && DESC_DOVI_VIDEO_STREAM_dv_profile (desc->data) == 7
          && !DESC_DOVI_VIDEO_STREAM_bl_present_flag (desc->data)
          && DESC_DOVI_VIDEO_STREAM_dependency_pid (desc->data) == pid)
        return es->pid;
    } else if (program->registration_id == DRF_ID_HDMV && pid == 0x1011
        && es->pid == 0x1015
        && es->stream_type == GST_MPEGTS_STREAM_TYPE_VIDEO_HEVC) {
      return es->pid;           /* discs have fixed PIDs and no descriptor */
    }
  }
  return 0;
}

/* The video track that this enhancement layer belongs to, 0 if it isn't one. */
static guint16
gst_ts_demux_p7_main_pid (GstTSDemux * demux, MpegTSBaseProgram * program,
    guint16 pid)
{
  guint i;

  for (i = 0; program->pmt && i < program->pmt->streams->len; i++) {
    const GstMpegtsPMTStream *es = g_ptr_array_index (program->pmt->streams, i);

    if (es->stream_type == GST_MPEGTS_STREAM_TYPE_VIDEO_HEVC
        && gst_ts_demux_p7_el_pid (demux, program, es->pid) == pid)
      return es->pid;
  }
  return 0;
}

static void
gst_ts_demux_p7_free_unit (P7Unit * unit)
{
  gst_clear_buffer (&unit->buffer);
  g_free (unit);
}

static void
gst_ts_demux_p7_clear (TSDemuxStream * stream)
{
  P7Unit *unit;

  while ((unit = g_queue_pop_head (&stream->p7_waiting)))
    gst_ts_demux_p7_free_unit (unit);
  while ((unit = g_queue_pop_head (&stream->p7_el)))
    gst_ts_demux_p7_free_unit (unit);
  if (stream->p7_pes)
    g_byte_array_free (stream->p7_pes, TRUE);
  stream->p7_pes = NULL;
  stream->p7_alone = FALSE;
}

/* The next start code, or size. */
static gsize
gst_ts_demux_p7_start_code (const guint8 * data, gsize pos, gsize size)
{
  for (; pos + 3 <= size; pos++) {
    if (data[pos + 2] > 1)
      pos += 2;
    else if (data[pos + 2] == 1 && !data[pos + 1] && !data[pos])
      return pos;
  }
  return size;
}

static GstBuffer *
gst_ts_demux_p7_wrap (const guint8 * data, gsize size)
{
  static const guint8 start[] = { 0, 0, 0, 1, 0x7e, 1 };
  GByteArray *out = g_byte_array_sized_new (size + 256);
  gsize pos = gst_ts_demux_p7_start_code (data, 0, size), next, end;

  for (; pos < size; pos = next) {
    pos += 3;
    next = end = gst_ts_demux_p7_start_code (data, pos, size);
    while (end > pos && !data[end - 1])
      end--;
    if (end - pos < 2)
      continue;
    g_byte_array_append (out, start, (data[pos] >> 1 & 0x3f) == 62 ? 4 : 6);
    g_byte_array_append (out, data + pos, end - pos);
  }
  size = out->len;
  return gst_buffer_new_wrapped (g_byte_array_free (out, FALSE), size);
}

/* Push the main pictures that have their enhancement layer, or that get none: it is
 * already further on, or it hasn't come for a long time. all: nothing more comes. */
static GstFlowReturn
gst_ts_demux_p7_release (TSDemuxStream * stream, gboolean all)
{
  GstFlowReturn res = GST_FLOW_OK;
  P7Unit *unit, *el;

  while (res == GST_FLOW_OK && (unit = g_queue_peek_head (&stream->p7_waiting))) {
    /* of pictures that are gone */
    while ((el = g_queue_peek_head (&stream->p7_el))
        && ((el->ts - unit->ts) & (PTS_DTS_MAX_VALUE - 1)) >
        PTS_DTS_MAX_VALUE / 2)
      gst_ts_demux_p7_free_unit (g_queue_pop_head (&stream->p7_el));

    if (!el && !all && !stream->p7_alone) {
      if (g_queue_get_length (&stream->p7_waiting) < P7_MAX_WAIT)
        break;
      GST_WARNING_OBJECT (stream->pad, "no enhancement layer for %d pictures",
          P7_MAX_WAIT);
      stream->p7_alone = TRUE;
    }
    if (el && el->ts == unit->ts) {
      unit->buffer = gst_buffer_append (unit->buffer,
          g_steal_pointer (&el->buffer));
      gst_ts_demux_p7_free_unit (g_queue_pop_head (&stream->p7_el));
    }
    g_queue_pop_head (&stream->p7_waiting);
    res = gst_pad_push (stream->pad, g_steal_pointer (&unit->buffer));
    gst_ts_demux_p7_free_unit (unit);
  }
  return res;
}

/* In place of gst_pad_push () for a finished access unit of any track. */
static GstFlowReturn
gst_ts_demux_p7_push (GstTSDemux * demux, TSDemuxStream * stream,
    GstBuffer * buffer, guint64 pts, guint64 dts)
{
  P7Unit *unit;

  if (!stream->p7_el_pid)
    return gst_pad_push (stream->pad, buffer);
  if (GST_MPEGTS_BASE (demux)->high_speed_trick) {
    /* single keyframes, from places far apart */
    gst_ts_demux_p7_clear (stream);
    return gst_pad_push (stream->pad, buffer);
  }
  unit = g_new0 (P7Unit, 1);
  unit->buffer = buffer;
  unit->ts = dts != -1 ? dts : pts;
  g_queue_push_tail (&stream->p7_waiting, unit);
  return gst_ts_demux_p7_release (stream, FALSE);
}

/* The PES packet of the enhancement layer is complete. */
static void
gst_ts_demux_p7_end_pes (TSDemuxStream * el, TSDemuxStream * stream)
{
  GByteArray *pes = g_steal_pointer (&el->p7_pes);
  PESHeader header;

  if (!pes)
    return;
  if (mpegts_parse_pes_header (pes->data, pes->len, &header) == PES_PARSING_OK
      && header.header_size <= pes->len && header.PTS != -1) {
    P7Unit *unit = g_new0 (P7Unit, 1);

    unit->ts = header.DTS != -1 ? header.DTS : header.PTS;
    unit->buffer = gst_ts_demux_p7_wrap (pes->data + header.header_size,
        pes->len - header.header_size);
    g_queue_push_tail (&stream->p7_el, unit);
    if (g_queue_get_length (&stream->p7_el) > P7_MAX_WAIT)
      gst_ts_demux_p7_free_unit (g_queue_pop_head (&stream->p7_el));
    stream->p7_alone = FALSE;
  }
  g_byte_array_free (pes, TRUE);
}

/* A TS packet of an enhancement layer. */
static GstFlowReturn
gst_ts_demux_p7_el_packet (GstTSDemux * demux, TSDemuxStream * el,
    MpegTSPacketizerPacket * packet)
{
  TSDemuxStream *stream =
      (TSDemuxStream *) demux->program->streams[el->p7_main_pid];
  GstFlowReturn res = GST_FLOW_OK;

  if (!stream || !stream->pad || stream->p7_el_pid != el->stream.pid
      || !packet->payload)
    return GST_FLOW_OK;
  if (GST_MPEGTS_BASE (demux)->high_speed_trick) {
    gst_ts_demux_p7_clear (el);
    return GST_FLOW_OK;
  }
  if (packet->payload_unit_start_indicator) {
    gst_ts_demux_p7_end_pes (el, stream);
    res = gst_flow_combiner_update_pad_flow (demux->flowcombiner, stream->pad,
        gst_ts_demux_p7_release (stream, FALSE));
    el->p7_pes = g_byte_array_sized_new (8192);
  }
  if (el->p7_pes)
    g_byte_array_append (el->p7_pes, packet->payload,
        packet->data_end - packet->payload);
  if (el->p7_pes && el->p7_pes->len > MAX_PES_PAYLOAD) {
    g_byte_array_free (el->p7_pes, TRUE);
    el->p7_pes = NULL;
  }
  return res;
}

/* Nothing more comes for this track. program: NULL if it isn't there any more. */
static GstFlowReturn
gst_ts_demux_p7_drain (TSDemuxStream * stream, MpegTSBaseProgram * program)
{
  if (!stream->p7_el_pid)
    return GST_FLOW_OK;
  if (program && program->streams[stream->p7_el_pid])
    gst_ts_demux_p7_end_pes ((TSDemuxStream *)
        program->streams[stream->p7_el_pid], stream);
  return gst_ts_demux_p7_release (stream, TRUE);
}
