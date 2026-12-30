/* A Blu-ray style Dolby Digital Plus track plays as Dolby Digital Plus. Webos 6 (C1/G1).
 *
 * Each block of such an A_EAC3 track is an AC-3 frame with the 5.1 core, and an E-AC-3
 * dependent frame with the other channels and the Atmos objects. LG's ac3parse names a track
 * by its first frame, so LG's player reports "ac3", and the receiver gets Dolby Digital 5.1.
 * LG's decoder gets every frame either way.
 *
 * LG chooses the output before the sound starts, so the name has to be right in the parser's
 * first caps. ac3parse isn't ours to replace, so its handle_frame is wrapped in this process:
 * a stream that starts with such a pair is ours, every other one goes to LG's code.
 *
 * Included by matroska-demux.c (patch-mkv-ddp-core.py).
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#include <gst/base/gstbaseparse.h>

static GstFlowReturn (*dts_restore_ac3_frame) (GstBaseParse *, GstBaseParseFrame *, gint *);

/* The size of the frame at data, or 0. Blu-ray sound is 48 kHz, so nothing else is taken. */
static gsize
dts_restore_ddp_core_size (const guint8 * data, gsize size, gboolean * dependent, gint * channels)
{
  static const guint8 kbps_8[19] = { 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32, 40, 48, 56,
    64, 72, 80 };
  static const guint8 acmod_channels[8] = { 2, 1, 2, 3, 3, 4, 4, 5 };
  guint bsid, acmod, lfe_bit;

  if (size < 8 || data[0] != 0x0b || data[1] != 0x77)
    return 0;
  bsid = data[5] >> 3;
  if (bsid > 10 && bsid <= 16) {
    /* strmtyp 1 is a dependent frame, fscod 0 is 48 kHz */
    *dependent = data[2] >> 6 == 1;
    return *dependent && data[4] >> 6 == 0 ? (((data[2] & 7) << 8 | data[3]) + 1) * 2 : 0;
  }
  if (bsid > 8 || data[4] >> 6 != 0 || (data[4] & 63) >= 38)
    return 0;
  *dependent = FALSE;
  acmod = data[6] >> 5;
  /* cmixlev, surmixlev and dsurmod come before the LFE bit, when there are any */
  lfe_bit = 4 - 2 * ((acmod & 1) && acmod != 1) - 2 * !!(acmod & 4) - 2 * (acmod == 2);
  *channels = acmod_channels[acmod] + (data[6] >> lfe_bit & 1);
  return kbps_8[(data[4] & 63) >> 1] * 32;
}

static GstFlowReturn
dts_restore_ddp_core_frame (GstBaseParse * parse, GstBaseParseFrame * frame, gint * skip)
{
  static const gchar mine[] = "dts-restore-ddp-core";
  GstPad *srcpad = GST_BASE_PARSE_SRC_PAD (parse);
  gboolean started = gst_pad_has_current_caps (srcpad);
  gboolean ours = started && g_object_get_data (G_OBJECT (parse), mine) != NULL;
  gboolean dependent = FALSE, next_dependent = FALSE;
  gint channels = 0, unused;
  gsize size, total;
  GstMapInfo map;

  if (!gst_buffer_map (frame->buffer, &map, GST_MAP_READ))
    return GST_FLOW_ERROR;
  total = map.size;
  size = dts_restore_ddp_core_size (map.data, total, &dependent, &channels);
  if (!started && size > 0 && !dependent && size < total
      && dts_restore_ddp_core_size (map.data + size, total - size, &next_dependent, &unused) > 0
      && next_dependent) {
    GstCaps *caps = gst_caps_new_simple ("audio/x-eac3", "framed", G_TYPE_BOOLEAN, TRUE,
        "rate", G_TYPE_INT, 48000, "channels", G_TYPE_INT, channels,
        "alignment", G_TYPE_STRING, "frame", NULL);

    GST_INFO_OBJECT (parse, "AC-3 core with a dependent frame: this is Dolby Digital Plus");
    gst_pad_set_caps (srcpad, caps);
    gst_caps_unref (caps);
    gst_base_parse_set_frame_rate (parse, 48000, 1536, 2, 2);
    gst_base_parse_set_min_frame_size (parse, 8);
    g_object_set_data (G_OBJECT (parse), mine, (gpointer) mine);
    ours = TRUE;
  }
  gst_buffer_unmap (frame->buffer, &map);

  if (!ours)
    return dts_restore_ac3_frame (parse, frame, skip);
  if (size == 0) {
    /* not at a frame: look for one from the next byte on */
    *skip = 1;
    return GST_FLOW_OK;
  }
  if (size > total)
    return GST_FLOW_OK;         /* the rest is still to come */
  if (dependent)
    frame->flags |= GST_BASE_PARSE_FRAME_FLAG_NO_FRAME; /* as LG's: it adds no time */
  return gst_base_parse_finish_frame (parse, frame, size);
}

/* Once per process, when a film has an A_EAC3 track. */
static void
dts_restore_ddp_core_init (void)
{
  static gsize done = 0;

  if (g_once_init_enter (&done)) {
    GstElement *element = gst_element_factory_make ("ac3parse", NULL);

    if (element && GST_IS_BASE_PARSE (element)) {
      /* The reference is kept, so the class stays. */
      GstBaseParseClass *klass = g_type_class_ref (G_OBJECT_TYPE (element));

      dts_restore_ac3_frame = klass->handle_frame;
      klass->handle_frame = dts_restore_ddp_core_frame;
    }
    if (element)
      gst_object_unref (gst_object_ref_sink (element));
    g_once_init_leave (&done, 1);
  }
}
