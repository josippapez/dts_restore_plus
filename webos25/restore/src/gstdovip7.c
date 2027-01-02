/* SPDX-License-Identifier: LGPL-2.1-or-later
 * gstdovip7.c -- Dolby Vision Profile 7 BL+RPU normalizer and EL stripper.
 *
 * Thin GstBin wrapper around LG's stock h265parse, for webOS 6 (C1, G1) and, built with
 * compat-p7-cx.h, webOS 5 (CX, GX). Uses only core GStreamer 1.14+ / GLib 2.40+ API and no
 * gst-plugins-bad or FFmpeg dependencies.
 *
 * Non-P7 streams (plain HEVC, DV Profile 5/8) pass untouched with zero copies.
 * For Profile 7 streams, strips Enhancement Layer NAL units (UNSPEC63) and
 * converts RPU NAL units (UNSPEC62) to profile 8.1 (dovi-rpu-p81.h), without LG's librpu_m.so.
 *
 * Activation checks the inner h265parse src caps for dolby-vision and
 * dolby-vision-profile, relying on LG's h265parse patch that forwards those
 * fields (upstream GStreamer 1.18+ strips them from src caps).
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>
#include <gst/gst.h>

GST_DEBUG_CATEGORY_STATIC (dovip7_debug);
#define GST_CAT_DEFAULT (dovip7_debug)

#if !GST_CHECK_VERSION (1, 16, 0)
#define gst_clear_buffer(buf_ptr) \
  do { if (*(buf_ptr)) { gst_buffer_unref (*(buf_ptr)); *(buf_ptr) = NULL; } } while (0)
#endif

#include "dovi-rpu-webos5-6.h"

#define GST_TYPE_DOVIP7 (gst_dovip7_get_type ())
#define GST_DOVIP7(obj) (G_TYPE_CHECK_INSTANCE_CAST ((obj), GST_TYPE_DOVIP7, GstDoviP7))

typedef struct {
  GstBin parent;
  GstElement *parser;
  gboolean active;
  gboolean byte_stream;
  guint nal_length_size;
} GstDoviP7;

typedef struct {
  GstBinClass parent;
} GstDoviP7Class;

GType gst_dovip7_get_type (void);
G_DEFINE_TYPE (GstDoviP7, gst_dovip7, GST_TYPE_BIN)

static GstStaticPadTemplate sink_tmpl = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-h265"));

static GstStaticPadTemplate src_tmpl = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-h265, parsed = (boolean) true"));

static GstPadProbeReturn
dovip7_src_event (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstDoviP7 *self = GST_DOVIP7 (user_data);
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
  (void) pad;

  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    self->active = FALSE;
    g_object_set_qdata (G_OBJECT (self), dovi_state_key (), NULL);
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps = NULL;
    const GstStructure *st;

    gst_event_parse_caps (event, &caps);
    st = caps ? gst_caps_get_structure (caps, 0) : NULL;
    self->active = st && dovi_bl_rpu_required (st);
    self->byte_stream = TRUE;
    self->nal_length_size = 4;

    if (self->active) {
      const gchar *fmt = gst_structure_get_string (st, "stream-format");
      if (fmt && (!strcmp (fmt, "hvc1") || !strcmp (fmt, "hev1"))) {
        const GValue *cdv = gst_structure_get_value (st, "codec_data");
        GstBuffer *cd = cdv ? gst_value_get_buffer (cdv) : NULL;
        guint8 b = 0;

        self->byte_stream = FALSE;
        if (cd && gst_buffer_get_size (cd) >= 22
            && gst_buffer_extract (cd, 21, &b, 1) == 1)
          self->nal_length_size = (b & 3u) + 1u;
      }
      GST_INFO_OBJECT (self, "P7 active: format=%s nal_len=%u",
          fmt ? fmt : "unknown", self->nal_length_size);
    }
  }
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn
dovip7_src_buffer (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstDoviP7 *self = GST_DOVIP7 (user_data);
  GstBuffer *input, *output;
  (void) pad;

  if (!self->active)
    return GST_PAD_PROBE_OK;
  input = GST_PAD_PROBE_INFO_BUFFER (info);
  if (!input)
    return GST_PAD_PROBE_OK;

  output = dovi_normalize_buffer (GST_ELEMENT (self), input,
      self->byte_stream, self->nal_length_size);
  if (output == input) {
    gst_buffer_unref (output);
    return GST_PAD_PROBE_OK;
  }
  gst_buffer_unref (input);
  GST_PAD_PROBE_INFO_DATA (info) = output;
  return GST_PAD_PROBE_OK;
}

static void
gst_dovip7_init (GstDoviP7 * self)
{
  GstPad *sinkpad, *srcpad;

  self->nal_length_size = 4;
  self->byte_stream = TRUE;
  self->parser = gst_element_factory_make ("h265parse", NULL);
  if (!self->parser) {
    GST_ERROR_OBJECT (self, "failed to create inner h265parse");
    return;
  }
  gst_bin_add (GST_BIN (self), self->parser);

  sinkpad = gst_element_get_static_pad (self->parser, "sink");
  srcpad = gst_element_get_static_pad (self->parser, "src");
  gst_pad_add_probe (srcpad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
      dovip7_src_event, self, NULL);
  gst_pad_add_probe (srcpad, GST_PAD_PROBE_TYPE_BUFFER,
      dovip7_src_buffer, self, NULL);
#ifdef COMPAT_P7_CX_H           /* after the last line whose number is in the plugin */
  gst_pad_add_probe (srcpad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, p7_cx_src_event, NULL, NULL);
#endif

  gst_element_add_pad (GST_ELEMENT (self), gst_ghost_pad_new ("sink", sinkpad));
  gst_element_add_pad (GST_ELEMENT (self), gst_ghost_pad_new ("src", srcpad));
  gst_object_unref (sinkpad);
  gst_object_unref (srcpad);
}

static void
gst_dovip7_class_init (GstDoviP7Class * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  gst_element_class_add_static_pad_template (element, &sink_tmpl);
  gst_element_class_add_static_pad_template (element, &src_tmpl);
  gst_element_class_set_static_metadata (element,
      "Dolby Vision Profile 7 BL+RPU parser wrapper",
      "Codec/Parser/Video",
      "Wraps stock h265parse to strip EL and normalize Profile 7 RPU",
      "dts_restore_plus contributors");
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (dovip7_debug, "dovip7", 0,
      "Dolby Vision Profile 7 BL+RPU normalizer");
  /* Registered at GST_RANK_NONE so the wrapper never autoplugs on its own; the boot
   * script ranks dovip7parse=130 in gstcool.conf once it is in the registry. */
  return gst_element_register (plugin, "dovip7parse", GST_RANK_NONE,
      GST_TYPE_DOVIP7);
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR,
    dovip7,
    "Dolby Vision Profile 7 BL+RPU normalizer",
    plugin_init,
    VERSION,
    "LGPL",
    GST_PACKAGE_NAME,
    GST_PACKAGE_ORIGIN)
