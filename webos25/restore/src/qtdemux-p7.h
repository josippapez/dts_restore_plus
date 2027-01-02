/* SPDX-License-Identifier: LGPL-2.1-or-later
 * In a dual-track profile 7 MP4, LG's parsebin combines the two video tracks
 * after parsing. The FEL parser needs both to decide how to play the first
 * picture. Give it one track, as in MKV. Keep both tracks on the MP4 clock.
 * The same on a TV that gets one layer only ("base", dovi-rpu-own.h): the base
 * layer needs the metadata, which is in the other track.
 *
 * Included in qtdemux.c by patch-mp4-p7.py. Both the pull loop and the push
 * chain serialize samples on the sink pad. */

#define QT_P7_BL 1
#define QT_P7_EL 2
#define QT_P7_LIMIT 48
#define QT_P7_BYTES (24 * 1024 * 1024)

static QtDemuxStream *
qt_p7_find (GstQTDemux * demux, guint role)
{
  guint i;

  for (i = 0; i < QTDEMUX_N_STREAMS (demux); i++) {
    QtDemuxStream *s = QTDEMUX_NTH_STREAM (demux, i);

    if (s->p7_role == role)
      return s;
  }
  return NULL;
}

static gboolean
qt_p7_base_only (void)
{
  gchar *word = NULL;
  gboolean base = g_file_get_contents ("/run/dts25/p7-own-rpu", &word, NULL, NULL)
      && g_str_has_prefix (word, "base");

  g_free (word);
  return base;
}

static gboolean
qt_p7_fel (void)
{
  GstElementFactory *fel = gst_element_factory_find ("dovifelparse");
  gboolean on = fel && gst_plugin_feature_get_rank (GST_PLUGIN_FEATURE (fel)) >= GST_RANK_MARGINAL;

  if (fel)
    gst_object_unref (fel);
  return on;
}

static void
qt_p7_select (GstQTDemux * demux)
{
  QtDemuxStream *base = NULL, *extra = NULL;
  guint i;

  if (demux->fragmented || !demux->dolby_vision_support || !demux->is_dolby_hdr ||
      !demux->has_dolby_bl_cand || !demux->has_dolby_el_cand ||
      demux->dv_profile != 7 || demux->dv_box_conf != DVCC ||
      !dts_restore_p7_dv ())
    return;

  for (i = 0; i < QTDEMUX_N_STREAMS (demux); i++) {
    QtDemuxStream *s = QTDEMUX_NTH_STREAM (demux, i);
    const GstStructure *st;
    const GValue *value;
    guint8 len;

    if (s->subtype != FOURCC_vide)
      continue;
    if (s->protected || s->stsd_entries_length != 1 || !CUR_STREAM (s)->caps)
      return;
    st = gst_caps_get_structure (CUR_STREAM (s)->caps, 0);
    if (!gst_structure_has_name (st, "video/x-h265"))
      return;
    value = gst_structure_get_value (st, "codec_data");
    if (!value || !GST_VALUE_HOLDS_BUFFER (value) ||
        gst_buffer_extract (gst_value_get_buffer (value), 21, &len, 1) != 1 ||
        (len & 3) != 3)
      return;
    switch (CUR_STREAM (s)->fourcc) {
      case FOURCC_hev1:
      case FOURCC_hvc1:
        if (base)
          return;
        base = s;
        break;
      case FOURCC_dvhe:
      case FOURCC_dvh1:
        if (extra)
          return;
        extra = s;
        break;
      default:
        return;
    }
  }
  if (!base || !extra)
    return;
  /* With the opt-in off, leave the two tracks to LG's compositor. */
  if (!qt_p7_fel () && !qt_p7_base_only ())
    return;
  base->p7_role = QT_P7_BL;
  extra->p7_role = QT_P7_EL;
  GST_INFO_OBJECT (demux, "P7 MP4: joining tracks %u and %u before parsing",
      base->track_id, extra->track_id);
}

static GstBuffer *
qt_p7_take (QtDemuxStream * s)
{
  GstBuffer *buf = g_queue_pop_head (&s->p7_wait);

  s->p7_bytes -= gst_buffer_get_size (buf);
  return buf;
}

static void
qt_p7_clear (QtDemuxStream * s)
{
  s->p7_sent_headers = FALSE;
  while (!g_queue_is_empty (&s->p7_wait))
    gst_buffer_unref (qt_p7_take (s));
}

/* If the enhancement layer ends first, play the remaining base pictures. */
static GstFlowReturn
qt_p7_drain (QtDemuxStream * s)
{
  GstFlowReturn flow = GST_FLOW_OK;

  if (s->p7_role == QT_P7_BL && s->pad) {
    while (flow == GST_FLOW_OK && !g_queue_is_empty (&s->p7_wait))
      flow = gst_pad_push (s->pad, qt_p7_take (s));
  }
  qt_p7_clear (s);
  return flow;
}

/* A dvh1 track can carry its VPS, SPS and PPS only in hvcC. Insert them
 * inside NAL 63 before the first paired picture, also after a seek. */
static GstBuffer *
qt_p7_headers (QtDemuxStream * el)
{
  const GstStructure *st = gst_caps_get_structure (CUR_STREAM (el)->caps, 0);
  const GValue *value = gst_structure_get_value (st, "codec_data");
  GstBuffer *config, *result = NULL;
  GstMapInfo in;
  GByteArray *data;
  gsize at = 23;
  guint i, j;

  if (!value || !GST_VALUE_HOLDS_BUFFER (value))
    return NULL;
  config = gst_value_get_buffer (value);
  if (!config || !gst_buffer_map (config, &in, GST_MAP_READ))
    return NULL;
  data = g_byte_array_new ();
  if (in.size < 23 || in.data[0] != 1)
    goto done;
  for (i = 0; i < in.data[22]; i++) {
    guint type, count;

    if (in.size - at < 3)
      goto done;
    type = in.data[at] & 63;
    count = GST_READ_UINT16_BE (in.data + at + 1);
    at += 3;
    for (j = 0; j < count; j++) {
      guint n;

      if (in.size - at < 2)
        goto done;
      n = GST_READ_UINT16_BE (in.data + at);
      at += 2;
      if (n < 2 || n > in.size - at)
        goto done;
      if (type >= 32 && type <= 34) {
        guint8 prefix[6] = { 0, 0, 0, 0, 0x7e, 1 };

        if (((in.data[at] >> 1) & 63) != type || data->len + n + 6 > QT_P7_BYTES)
          goto done;
        GST_WRITE_UINT32_BE (prefix, n + 2);
        g_byte_array_append (data, prefix, sizeof (prefix));
        g_byte_array_append (data, in.data + at, n);
      }
      at += n;
    }
  }
  if (data->len) {
    gsize size = data->len;

    result = gst_buffer_new_wrapped (g_byte_array_free (data, FALSE), size);
    data = NULL;
  }
done:
  if (data)
    g_byte_array_unref (data);
  gst_buffer_unmap (config, &in);
  return result;
}

/* HEVC-in-MP4 uses length prefixes. Keep RPU NAL 62 as-is. Wrap the other
 * EL NALs inside NAL 63, retaining their original headers and payload. */
static GstBuffer *
qt_p7_append (QtDemuxStream * el, GstBuffer * base, GstBuffer * extra)
{
  GstMapInfo in, out;
  GstBuffer *tail;
  gsize at = 0, bytes = 0;

  if (!gst_buffer_map (extra, &in, GST_MAP_READ))
    return base;
  if (!in.size || in.size > QT_P7_BYTES)
    goto done;
  while (in.size - at >= 6) {
    guint32 n = GST_READ_UINT32_BE (in.data + at);
    guint type;

    if (n < 2 || n > in.size - at - 4)
      goto done;
    type = (in.data[at + 4] >> 1) & 63;
    bytes += n + (type == 62 ? 4 : 6);
    at += n + 4;
  }
  if (at != in.size)
    goto done;
  tail = gst_buffer_new_allocate (NULL, bytes, NULL);
  if (!tail)
    goto done;
  if (!gst_buffer_map (tail, &out, GST_MAP_WRITE)) {
    gst_buffer_unref (tail);
    goto done;
  }
  bytes = 0;
  for (at = 0; at < in.size;) {
    guint32 n = GST_READ_UINT32_BE (in.data + at);
    gboolean wrap = ((in.data[at + 4] >> 1) & 63) != 62;

    GST_WRITE_UINT32_BE (out.data + bytes, n + (wrap ? 2 : 0));
    bytes += 4;
    if (wrap) {
      out.data[bytes++] = 0x7e;
      out.data[bytes++] = 0x01;
    }
    memcpy (out.data + bytes, in.data + at + 4, n);
    bytes += n;
    at += n + 4;
  }
  gst_buffer_unmap (tail, &out);
  if (!el->p7_sent_headers && CUR_STREAM (el)->fourcc == FOURCC_dvh1) {
    GstBuffer *headers = qt_p7_headers (el);

    if (headers)
      base = gst_buffer_append (base, headers);
    el->p7_sent_headers = TRUE;
  }
  base = gst_buffer_append (base, tail);
done:
  gst_buffer_unmap (extra, &in);
  return base;
}

static GstFlowReturn
qt_p7_push (GstQTDemux * demux, QtDemuxStream * s, GstBuffer * buf)
{
  QtDemuxStream *bl = qt_p7_find (demux, QT_P7_BL);
  QtDemuxStream *el = qt_p7_find (demux, QT_P7_EL);
  GstFlowReturn flow = GST_FLOW_OK;
  gsize size = gst_buffer_get_size (buf);

  if (!bl || !el || !bl->pad || demux->segment.rate != 1.0 ||
      (demux->segment.flags & GST_SEGMENT_FLAG_TRICKMODE_KEY_UNITS) ||
      !GST_BUFFER_DTS_IS_VALID (buf) || size > QT_P7_BYTES) {
    if (s == bl && bl->pad) {
      flow = qt_p7_drain (bl);
      if (flow == GST_FLOW_OK)
        return gst_pad_push (bl->pad, buf);
    }
    gst_buffer_unref (buf);
    return flow;
  }
  s->p7_bytes += size;
  g_queue_push_tail (&s->p7_wait, buf);
  while (flow == GST_FLOW_OK && !g_queue_is_empty (&bl->p7_wait) &&
      !g_queue_is_empty (&el->p7_wait)) {
    GstBuffer *b = g_queue_peek_head (&bl->p7_wait);
    GstBuffer *e = g_queue_peek_head (&el->p7_wait);
    GstClockTime bd = GST_BUFFER_DTS (b), ed = GST_BUFFER_DTS (e);

    /* Decode order, not presentation order. The layers can have different
     * B-picture structures and MP4 timescales. */
    if (ed < bd && bd - ed > GST_MSECOND) {
      gst_buffer_unref (qt_p7_take (el));
      continue;
    }
    b = qt_p7_take (bl);
    if (ed <= bd || ed - bd <= GST_MSECOND) {
      e = qt_p7_take (el);
      b = qt_p7_append (el, b, e);
      gst_buffer_unref (e);
    }
    flow = gst_pad_push (bl->pad, b);
  }
  while (flow == GST_FLOW_OK &&
      (s->p7_wait.length > QT_P7_LIMIT || s->p7_bytes > QT_P7_BYTES)) {
    GstBuffer *old = qt_p7_take (s);

    if (s == bl)
      flow = gst_pad_push (bl->pad, old);
    else
      gst_buffer_unref (old);
  }
  return flow;
}
