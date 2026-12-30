/* lmfakesink: a stand-in for LG's omxaudiopassthroughsink on an LM21U TV, for
 * the tests of gst116/gstdtsdeclm21u.c. Test code only, never shipped.
 *
 * It takes what that sink takes and reads a buffer the way that sink does
 * before it hands the bytes to the audio DSP:
 *   - caps "audio/x-raw" with or without the mode:passthrough feature. The
 *     string field codec_type names the DSP decoder; without it the stream is
 *     PCM. A new codec_type on a running sink is a track change.
 *   - a buffer that starts with "PASSTHROUGH" has a 24-byte header: the
 *     payload size at 12 and an end-of-stream mark at 16, both 32-bit little
 *     endian. The payload follows. Any other buffer is payload as a whole.
 * Stricter than the TV where the TV would play garbage: a size that does not
 * match the buffer, a bitstream without the header and PCM with one are errors.
 *
 * Output: <location>.<n>.<codec> holds the payload of the n-th track, and
 * <location>.log one line per caps, segment and buffer.
 *
 * Properties: location, and refuse=<codec> to fail the caps of that codec the
 * way a sink does whose DSP will not open the decoder.
 */

#include <stdio.h>
#include <string.h>

#include <gst/gst.h>
#include <gst/base/gstbasesink.h>

#ifndef PACKAGE
#define PACKAGE "lmfakesink"
#endif

#define LM_HEADER 24

typedef struct
{
  GstBaseSink sink;
  gchar *location, *refuse, *codec;
  gint track;
  FILE *es, *log;
} LmFakeSink;

typedef struct
{
  GstBaseSinkClass parent_class;
} LmFakeSinkClass;

enum
{
  PROP_0,
  PROP_LOCATION,
  PROP_REFUSE
};

static GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-raw, layout=(string)interleaved; "
        "audio/x-raw(mode:passthrough), format=(string){ S8, U8, S16LE }, "
        "layout=(string)interleaved, rate=(int)[ 1, MAX ], "
        "channels=(int)[ 0, MAX ]"));

GType lm_fake_sink_get_type (void);
G_DEFINE_TYPE (LmFakeSink, lm_fake_sink, GST_TYPE_BASE_SINK);

static gboolean
lm_fake_sink_start (GstBaseSink * bsink)
{
  LmFakeSink *self = (LmFakeSink *) bsink;
  gchar *name;

  if (!self->location)
    return FALSE;
  name = g_strdup_printf ("%s.log", self->location);
  self->log = fopen (name, "w");
  g_free (name);
  self->track = 0;
  return self->log != NULL;
}

static gboolean
lm_fake_sink_stop (GstBaseSink * bsink)
{
  LmFakeSink *self = (LmFakeSink *) bsink;

  if (self->es)
    fclose (self->es);
  if (self->log)
    fclose (self->log);
  self->es = self->log = NULL;
  g_free (self->codec);
  self->codec = NULL;
  return TRUE;
}

static gboolean
lm_fake_sink_set_caps (GstBaseSink * bsink, GstCaps * caps)
{
  LmFakeSink *self = (LmFakeSink *) bsink;
  GstStructure *s = gst_caps_get_structure (caps, 0);
  const gchar *codec = gst_structure_get_string (s, "codec_type");
  const gchar *format = gst_structure_get_string (s, "format");
  gboolean bitstream = gst_caps_features_contains (gst_caps_get_features (caps,
          0), "mode:passthrough");
  gint rate = 0, channels = 0;
  gchar *name;

  if (!codec)
    codec = "PCM";
  if (!g_strcmp0 (codec, self->codec))
    return TRUE;
  gst_structure_get_int (s, "rate", &rate);
  gst_structure_get_int (s, "channels", &channels);
  if (!g_strcmp0 (codec, self->refuse)) {
    fprintf (self->log, "refused %s\n", codec);
    fflush (self->log);
    return FALSE;
  }
  g_free (self->codec);
  self->codec = g_strdup (codec);
  if (self->es)
    fclose (self->es);
  name = g_strdup_printf ("%s.%d.%s", self->location, self->track, codec);
  self->es = fopen (name, "wb");
  g_free (name);
  fprintf (self->log, "caps %d %s rate=%d channels=%d format=%s bitstream=%d\n",
      self->track++, codec, rate, channels, format ? format : "none",
      bitstream);
  fflush (self->log);
  return self->es != NULL;
}

static gboolean
lm_fake_sink_event (GstBaseSink * bsink, GstEvent * event)
{
  LmFakeSink *self = (LmFakeSink *) bsink;

  if (self->log && GST_EVENT_TYPE (event) == GST_EVENT_SEGMENT) {
    const GstSegment *segment;

    gst_event_parse_segment (event, &segment);
    fprintf (self->log, "segment start=%" G_GUINT64_FORMAT "\n",
        segment->start);
  } else if (self->log && GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP) {
    fprintf (self->log, "flush\n");
  }
  return GST_BASE_SINK_CLASS (lm_fake_sink_parent_class)->event (bsink, event);
}

static GstFlowReturn
lm_fake_sink_render (GstBaseSink * bsink, GstBuffer * buffer)
{
  LmFakeSink *self = (LmFakeSink *) bsink;
  gboolean pcm = !g_strcmp0 (self->codec, "PCM"), header;
  const guint8 *payload;
  GstMapInfo map;
  gsize size;

  if (!self->es || !gst_buffer_map (buffer, &map, GST_MAP_READ))
    return GST_FLOW_ERROR;
  payload = map.data;
  size = map.size;
  header = size >= LM_HEADER && !memcmp (map.data, "PASSTHROUGH", 11);
  if (header != !pcm) {
    GST_ELEMENT_ERROR (self, STREAM, FORMAT, (NULL),
        ("%s buffer %s the PASSTHROUGH header", self->codec,
            header ? "with" : "without"));
    gst_buffer_unmap (buffer, &map);
    return GST_FLOW_ERROR;
  }
  if (header) {
    if (GST_READ_UINT32_LE (map.data + 16) != 0) {
      fprintf (self->log, "eos-mark\n");
      gst_buffer_unmap (buffer, &map);
      return GST_FLOW_OK;
    }
    payload = map.data + LM_HEADER;
    size = GST_READ_UINT32_LE (map.data + 12);
    if (size != map.size - LM_HEADER) {
      GST_ELEMENT_ERROR (self, STREAM, FORMAT, (NULL),
          ("header says %u bytes, the buffer holds %u", (guint) size,
              (guint) (map.size - LM_HEADER)));
      gst_buffer_unmap (buffer, &map);
      return GST_FLOW_ERROR;
    }
  }
  fwrite (payload, 1, size, self->es);
  fflush (self->es);
  fprintf (self->log, "buf %d pts=%" G_GINT64_FORMAT " dur=%" G_GINT64_FORMAT
      " size=%u head=%02x%02x%02x%02x\n", self->track - 1,
      (gint64) GST_BUFFER_PTS (buffer), (gint64) GST_BUFFER_DURATION (buffer),
      (guint) size, size > 0 ? payload[0] : 0, size > 1 ? payload[1] : 0,
      size > 2 ? payload[2] : 0, size > 3 ? payload[3] : 0);
  fflush (self->log);
  gst_buffer_unmap (buffer, &map);
  return GST_FLOW_OK;
}

static void
lm_fake_sink_set_property (GObject * object, guint id, const GValue * value,
    GParamSpec * pspec)
{
  LmFakeSink *self = (LmFakeSink *) object;

  if (id == PROP_LOCATION) {
    g_free (self->location);
    self->location = g_value_dup_string (value);
  } else if (id == PROP_REFUSE) {
    g_free (self->refuse);
    self->refuse = g_value_dup_string (value);
  }
}

static void
lm_fake_sink_finalize (GObject * object)
{
  LmFakeSink *self = (LmFakeSink *) object;

  g_free (self->location);
  g_free (self->refuse);
  G_OBJECT_CLASS (lm_fake_sink_parent_class)->finalize (object);
}

static void
lm_fake_sink_class_init (LmFakeSinkClass * klass)
{
  GObjectClass *object_class = G_OBJECT_CLASS (klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstBaseSinkClass *sink_class = GST_BASE_SINK_CLASS (klass);

  object_class->set_property = lm_fake_sink_set_property;
  object_class->finalize = lm_fake_sink_finalize;
  g_object_class_install_property (object_class, PROP_LOCATION,
      g_param_spec_string ("location", "Location", "Prefix of the files written",
          NULL, G_PARAM_WRITABLE | G_PARAM_STATIC_STRINGS));
  g_object_class_install_property (object_class, PROP_REFUSE,
      g_param_spec_string ("refuse", "Refuse", "Codec whose caps fail", NULL,
          G_PARAM_WRITABLE | G_PARAM_STATIC_STRINGS));
  gst_element_class_add_static_pad_template (element_class, &sink_template);
  gst_element_class_set_static_metadata (element_class, "LM21U sink stand-in",
      "Sink/Audio", "Reads buffers as LG's omxaudiopassthroughsink does",
      "dts_restore_plus tests");
  sink_class->start = lm_fake_sink_start;
  sink_class->stop = lm_fake_sink_stop;
  sink_class->set_caps = lm_fake_sink_set_caps;
  sink_class->event = lm_fake_sink_event;
  sink_class->render = lm_fake_sink_render;
}

static void
lm_fake_sink_init (LmFakeSink * self)
{
  gst_base_sink_set_sync (GST_BASE_SINK (self), FALSE);
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  return gst_element_register (plugin, "lmfakesink", GST_RANK_NONE,
      lm_fake_sink_get_type ());
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, lmfakesink,
    "Stand-in for LG's LM21U audio sink (tests)", plugin_init, "1.0", "LGPL",
    "dts_restore_plus tests", "https://github.com/josippapez/dts_restore_plus");
