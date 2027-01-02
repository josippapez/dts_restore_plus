/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Put in front of gstdovip7.c, and of gstdovifel.c and felshvc.c, by build-p7-cx.sh (webOS 5,
 * LG OLED CX and GX). The sources themselves stay as they are: the plugins of the other TVs
 * have their line numbers in them.
 *
 * On webOS 6 LG's decoder takes the Dolby Vision metadata out of the video itself. On webOS 5
 * LG's player does that in front of the decoder (dvsplitter and dvmdparse) and puts both
 * together again behind it, by their time. That asks for three things more.
 *
 * 1. Caps with profile 8. With profile 7 the player takes another way, made for two video
 *    tracks. After our rewrite the main video and its RPU are profile 8.1.
 *
 * 2. Of a picture in two layers the player's h265parse makes two buffers, and only the first
 *    keeps the time. The RPU is in the second one, and dvsplitter drops metadata without a
 *    time. So the second half goes out as a buffer of its own, and has the time.
 *
 * 3. dvsplitter hands a unit on when it finds metadata in it. The ones we hide have none, and
 *    would reach the decoder glued to the next. It also hands a unit on at a NAL unit of type
 *    63, which is the enhancement layer of a profile 7 film, and throws that one away. */
#ifndef COMPAT_P7_CX_H
#define COMPAT_P7_CX_H
#include <string.h>
#include <gst/gst.h>

static inline GstEvent *
p7_cx_caps_event (GstEvent * event)
{
  GstCaps *caps;
  gint profile;

  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return event;
  gst_event_parse_caps (event, &caps);
  if (!gst_structure_get_int (gst_caps_get_structure (caps, 0), "dolby-vision-profile", &profile)
      || profile != 7)
    return event;
  caps = gst_caps_copy (caps);
  gst_caps_set_simple (caps, "dolby-vision-profile", G_TYPE_INT, 8, NULL);
  gst_event_unref (event);
  event = gst_event_new_caps (caps);
  gst_caps_unref (caps);
  return event;
}

static inline GstPadProbeReturn
p7_cx_src_event (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GST_PAD_PROBE_INFO_DATA (info) = p7_cx_caps_event (GST_PAD_PROBE_INFO_EVENT (info));
  return GST_PAD_PROBE_OK;
}

/* Where the second layer's picture starts in a unit of both, else 0. */
static inline gsize
p7_cx_second_half (const guint8 * data, gsize size, gboolean * has_rpu)
{
  gboolean first = FALSE;
  gsize at, second = 0;

  *has_rpu = FALSE;
  for (at = 0; at + 4 < size; at++) {
    guint type, layer;

    if (data[at] || data[at + 1] || data[at + 2] != 1)
      continue;
    type = data[at + 3] >> 1 & 63;
    layer = (data[at + 3] & 1) << 5 | data[at + 4] >> 3;
    if (type < 32 && !layer)
      first = TRUE;
    else if (type < 32 && first && !second)
      second = at && !data[at - 1] ? at - 1 : at;
    *has_rpu |= type == 62;
    at += 3;
  }
  return second;
}

static inline GstFlowReturn
p7_cx_push (GstPad * pad, GstBuffer * buffer)
{
  static const guint8 end_of_unit[] = { 0, 0, 0, 1, 63 << 1, 1, 35 << 1, 1, 0x50 };
  GstCaps *caps = gst_pad_get_current_caps (pad);
  const gchar *format = caps ?
      gst_structure_get_string (gst_caps_get_structure (caps, 0), "stream-format") : NULL;
  gboolean has_rpu = TRUE, annexb = format != NULL && !strcmp (format, "byte-stream");
  GstBuffer *second;
  GstFlowReturn ret;
  GstMapInfo map;
  gsize at = 0;

  if (caps)
    gst_caps_unref (caps);
  if (annexb && gst_buffer_map (buffer, &map, GST_MAP_READ)) {
    at = p7_cx_second_half (map.data, map.size, &has_rpu);
    gst_buffer_unmap (buffer, &map);
  }
  if (!has_rpu) {
    /* h265parse only takes a time that differs from the last one, and the shown picture of
     * this time can come right after. */
    if (GST_BUFFER_PTS_IS_VALID (buffer) && GST_BUFFER_PTS (buffer) > 0)
      GST_BUFFER_PTS (buffer) -= 1;
    else
      GST_BUFFER_PTS (buffer) = GST_CLOCK_TIME_NONE;
    gst_buffer_append_memory (buffer, gst_memory_new_wrapped
        (GST_MEMORY_FLAG_READONLY, (gpointer) end_of_unit, sizeof end_of_unit,
            0, sizeof end_of_unit, NULL, NULL));
  }
  if (!at)
    return gst_pad_push (pad, buffer);
  second = gst_buffer_copy_region (buffer, GST_BUFFER_COPY_MEMORY, at, -1);
  GST_BUFFER_PTS (second) = GST_BUFFER_PTS (buffer);
  GST_BUFFER_DURATION (second) = GST_BUFFER_DURATION (buffer);
  buffer = gst_buffer_make_writable (buffer);
  gst_buffer_resize (buffer, 0, at);
  GST_BUFFER_PTS (buffer) = GST_CLOCK_TIME_NONE;
  GST_BUFFER_FLAG_SET (second, GST_BUFFER_FLAG_DELTA_UNIT);
  ret = gst_pad_push (pad, buffer);
  if (ret == GST_FLOW_OK)
    return gst_pad_push (pad, second);
  gst_buffer_unref (second);
  return ret;
}

#ifdef P7_CX_FEL
#define gst_pad_push(pad, buffer) p7_cx_push (pad, buffer)
#define gst_pad_push_event(pad, event) gst_pad_push_event (pad, p7_cx_caps_event (event))
#endif
#endif
