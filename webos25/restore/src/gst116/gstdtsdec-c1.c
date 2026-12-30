/* dtsdec for the C1 and G1 (webOS 6, GStreamer 1.16.2): gstdtsdec116.c with the noise guard's
 * gate in front of passthrough. See renderer-gate.h.
 *
 * LGPL, like gstdtsdec116.c, which is included unchanged: gstdtsdec114.c includes it too, and
 * that plugin has to stay what Realtek testers ran.
 *
 * The decision in last-decision ends in the stream's name: "<epoch> passthrough <why> #<name>".
 * The boot script's watcher answers with that name in renderer-ok. Without an answer the stream
 * is decoded to stereo. */

#include <gst/gst.h>

GType gst_dtsdec_c1_get_type (void);
#define gst_element_register(plugin, name, rank, type) \
  gst_element_register (plugin, name, rank, gst_dtsdec_c1_get_type ())
#include "gstdtsdec116.c"
#include "renderer-gate.h"

#define DTSC1_RENDERER_OK DTSC1_RUN_DIR "/renderer-ok"

typedef struct
{
  GstDtsDec dts;
} GstDtsDecC1;

typedef struct
{
  GstDtsDecClass parent_class;
} GstDtsDecC1Class;

G_DEFINE_TYPE (GstDtsDecC1, gst_dtsdec_c1, gst_dtsdec_get_type ());

static void
c1_gate (GstDtsDec * dts)
{
  gchar name[RENDERER_GATE_NAME], why[160], named[224];

  if (!dtsc1_receiver_live (why, sizeof why)) {
    dts->passthrough = FALSE;
    dtsc1_record (dts, "decode", why);
    return;
  }
  renderer_gate_name (name);
  g_snprintf (named, sizeof named, "%s #%s", why, name);
  dtsc1_record (dts, "passthrough", named);
  if (renderer_gate_wait (DTSC1_RENDERER_OK, name, GST_AUDIO_DECODER_SINK_PAD (dts)))
    return;
  dts->passthrough = FALSE;
  dtsc1_record (dts, "decode", RENDERER_GATE_REFUSED);
}

static GstFlowReturn
gst_dtsdec_c1_handle_frame (GstAudioDecoder * bdec, GstBuffer * buffer)
{
  GstDtsDec *dts = GST_DTSDEC (bdec);
  GstMapInfo map;

  if (buffer && !dts->decided) {
    if (!gst_buffer_map (buffer, &map, GST_MAP_READ))
      return GST_FLOW_ERROR;
    gst_dtsdec_decide (dts, map.data, map.size);
    gst_buffer_unmap (buffer, &map);
    if (dts->passthrough && dts->pt_auto) {
      c1_gate (dts);
      /* A seek cut the wait short: ask again after it, or the whole film would be decoded. */
      if (!dts->passthrough && GST_PAD_IS_FLUSHING (GST_AUDIO_DECODER_SINK_PAD (bdec))) {
        dts->decided = FALSE;
        return GST_FLOW_FLUSHING;
      }
    }
  }
  return GST_AUDIO_DECODER_CLASS (gst_dtsdec_c1_parent_class)->handle_frame (bdec, buffer);
}

static void
gst_dtsdec_c1_class_init (GstDtsDecC1Class * klass)
{
  GST_AUDIO_DECODER_CLASS (klass)->handle_frame =
      GST_DEBUG_FUNCPTR (gst_dtsdec_c1_handle_frame);
}

static void
gst_dtsdec_c1_init (GstDtsDecC1 * self)
{
}
