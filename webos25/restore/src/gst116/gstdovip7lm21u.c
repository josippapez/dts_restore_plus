/* SPDX-License-Identifier: LGPL-2.1-or-later
 * gstdovip7lm21u.c -- Dolby Vision profile 7 on webOS 6 TVs with the LM21U chip
 * (MediaTek MT5889: B1, QNED91 and their kin of 2021).
 *
 * A thin bin around LG's h265parse, like the C1's gstdovip7.c and under the same name, so
 * the boot script, the rank and our MKV reader's marker work as they do there. What it does
 * is different: these TVs have no librpu_m.so, and no lxvideodec that takes one layer. LG's
 * omxhevcdec gives the whole stream to the chip, and LG's driver has the code for both layers
 * of a film (kdrv_msd93xbg.ko pairs their pictures, mlp_common_data.ko asks for FEL).
 *
 * The boot script leaves one word in /run/dts25/p7-own-rpu, read at the start of each film:
 *   base  one layer: each RPU becomes profile 8.1 (dovi-rpu-p81.h), the enhancement layer
 *         goes, and the caps say profile 8. What the chip gets from a real 8.1 film.
 *   full  both layers, untouched. Whether the decoder's own firmware joins them is only
 *         known on a TV.
 * Without it, and for every stream that isn't profile 7, nothing is touched.
 */
#include <string.h>
#include <gst/gst.h>

GST_DEBUG_CATEGORY_STATIC (dovip7_debug);
#define GST_CAT_DEFAULT (dovip7_debug)

#if !GST_CHECK_VERSION (1, 16, 0)
#define gst_clear_buffer(buf_ptr) \
  do { if (*(buf_ptr)) { gst_buffer_unref (*(buf_ptr)); *(buf_ptr) = NULL; } } while (0)
#endif

#define DOVI_OWN_RPU
#include "../dovi-rpu-own.h"

/* Pictures of a film in which "full" looks for the second layer, for the log. */
#define FULL_LOOK 8

typedef enum { MODE_OFF, MODE_BASE, MODE_FULL } Mode;

typedef struct {
  GstBin parent;
  Mode mode;
  gboolean byte_stream;
  guint nal_length_size;
  guint looked;
} GstDoviP7Lm21u;

typedef struct {
  GstBinClass parent;
} GstDoviP7Lm21uClass;

GType gst_dovip7_lm21u_get_type (void);
G_DEFINE_TYPE (GstDoviP7Lm21u, gst_dovip7_lm21u, GST_TYPE_BIN)

static GstStaticPadTemplate sink_tmpl = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS ("video/x-h265"));
static GstStaticPadTemplate src_tmpl = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-h265, parsed = (boolean) true"));

static Mode
wanted_mode (void)
{
  Mode mode = MODE_OFF;
  gchar *word = NULL;

  if (g_file_get_contents (DOVI_OWN_RPU_MARKER, &word, NULL, NULL))
    mode = g_str_has_prefix (word, "base") ? MODE_BASE :
        g_str_has_prefix (word, "full") ? MODE_FULL : MODE_OFF;
  g_free (word);
  return mode;
}

static void
read_format (GstDoviP7Lm21u * self, const GstStructure * st)
{
  const gchar *format = gst_structure_get_string (st, "stream-format");
  const GValue *value = gst_structure_get_value (st, "codec_data");
  GstBuffer *hvcc = value ? gst_value_get_buffer (value) : NULL;
  guint8 b = 0;

  self->byte_stream = !format || (strcmp (format, "hvc1") && strcmp (format, "hev1"));
  self->nal_length_size = 4;
  if (!self->byte_stream && hvcc && gst_buffer_extract (hvcc, 21, &b, 1) == 1)
    self->nal_length_size = (b & 3u) + 1u;
}

static GstPadProbeReturn
src_event (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstDoviP7Lm21u *self = user_data;
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
  GstCaps *caps;

  (void) pad;
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    self->mode = MODE_OFF;
    g_object_set_qdata (G_OBJECT (self), dovi_state_key (), NULL);
    return GST_PAD_PROBE_OK;
  }
  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;

  gst_event_parse_caps (event, &caps);
  if (!dovi_bl_rpu_required (gst_caps_get_structure (caps, 0))) {
    self->mode = MODE_OFF;
    return GST_PAD_PROBE_OK;
  }
  /* Caps can come again within a film: it keeps what it started with. */
  if (self->mode == MODE_OFF) {
    self->mode = wanted_mode ();
    self->looked = 0;
  }
  read_format (self, gst_caps_get_structure (caps, 0));
  GST_INFO_OBJECT (self, "profile 7: mode %d, byte stream %d", self->mode, self->byte_stream);
  if (self->mode == MODE_BASE) {
    GstEvent *changed;

    caps = gst_caps_copy (caps);
    gst_caps_set_simple (caps, "dolby-vision-profile", G_TYPE_INT, 8, NULL);
    changed = gst_event_new_caps (caps);
    gst_caps_unref (caps);
    gst_event_set_seqnum (changed, gst_event_get_seqnum (event));
    GST_PAD_PROBE_INFO_DATA (info) = changed;
    gst_event_unref (event);
  }
  return GST_PAD_PROBE_OK;
}

/* TRUE when the picture has an enhancement layer: a NAL unit of type 63. */
static gboolean
has_layer (GstDoviP7Lm21u * self, GstBuffer * buffer)
{
  guint length_size = self->byte_stream ? 0 : self->nal_length_size;
  gboolean found = FALSE;
  GstMapInfo map;
  gsize at, size, i;

  if (!gst_buffer_map (buffer, &map, GST_MAP_READ))
    return FALSE;
  if (length_size == 0) {
    for (at = 0; !found && at + 5 <= map.size; at++)
      found = !memcmp (map.data + at, "\0\0\1\x7e\1", 5);
  } else {
    for (at = 0; !found && map.size - at > length_size; at += size) {
      for (size = i = 0; i < length_size; i++)
        size = size << 8 | map.data[at++];
      found = map.data[at] == 0x7e;
      if (size > map.size - at)
        break;
    }
  }
  gst_buffer_unmap (buffer, &map);
  return found;
}

static GstPadProbeReturn
src_buffer (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstDoviP7Lm21u *self = user_data;
  GstBuffer *input = GST_PAD_PROBE_INFO_BUFFER (info), *output;

  (void) pad;
  if (self->mode == MODE_FULL && self->looked < FULL_LOOK) {
    self->looked++;
    if (has_layer (self, input)) {
      self->looked = FULL_LOOK;
      dovi_own_note ("P7: both layers go to the TV's decoder");
    } else if (self->looked == FULL_LOOK) {
      dovi_own_note ("P7: no enhancement layer in the first %d pictures", FULL_LOOK);
    }
  }
  if (self->mode != MODE_BASE)
    return GST_PAD_PROBE_OK;
  output = dovi_convert_buffer (GST_ELEMENT (self), input, self->byte_stream,
      self->nal_length_size);
  gst_buffer_unref (input);
  GST_PAD_PROBE_INFO_DATA (info) = output;
  return GST_PAD_PROBE_OK;
}

static void
gst_dovip7_lm21u_init (GstDoviP7Lm21u * self)
{
  GstElement *parser = gst_element_factory_make ("h265parse", NULL);
  GstPad *sinkpad, *srcpad;

  if (!parser) {
    GST_ERROR_OBJECT (self, "failed to create inner h265parse");
    return;
  }
  gst_bin_add (GST_BIN (self), parser);
  sinkpad = gst_element_get_static_pad (parser, "sink");
  srcpad = gst_element_get_static_pad (parser, "src");
  gst_pad_add_probe (srcpad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, src_event, self, NULL);
  gst_pad_add_probe (srcpad, GST_PAD_PROBE_TYPE_BUFFER, src_buffer, self, NULL);
  gst_element_add_pad (GST_ELEMENT (self), gst_ghost_pad_new ("sink", sinkpad));
  gst_element_add_pad (GST_ELEMENT (self), gst_ghost_pad_new ("src", srcpad));
  gst_object_unref (sinkpad);
  gst_object_unref (srcpad);
}

static void
gst_dovip7_lm21u_class_init (GstDoviP7Lm21uClass * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  gst_element_class_add_static_pad_template (element, &sink_tmpl);
  gst_element_class_add_static_pad_template (element, &src_tmpl);
  gst_element_class_set_static_metadata (element,
      "Dolby Vision profile 7 parser for LM21U TVs", "Codec/Parser/Video",
      "Wraps LG's h265parse: one layer as profile 8.1, or both layers untouched",
      "dts_restore_plus contributors");
}

/* Rank none, as on the C1: only the boot script's gstcool.conf makes the player use it. */
static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (dovip7_debug, "dovip7", 0, "Dolby Vision profile 7 on LM21U TVs");
  return gst_element_register (plugin, "dovip7parse", GST_RANK_NONE,
      gst_dovip7_lm21u_get_type ());
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, dovip7,
    "Dolby Vision profile 7 on LM21U TVs", plugin_init, VERSION, "LGPL",
    GST_PACKAGE_NAME, GST_PACKAGE_ORIGIN)
