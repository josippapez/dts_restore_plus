#include <dlfcn.h>
#include <glib/gstdio.h>
#include <unistd.h>
#include <gst/gst.h>

/* LG's eARC mix state, the pipeline id and luna-send, faked for the
 * multichannel PCM test; LGROUTE_RUN and MULTICH_MARKER come from run-tests.sh. */
static gint mixed_state = -1;
static gchar luna_path[128];
static int fake_unmixed (void) { return g_atomic_int_get (&mixed_state); }
static gint dolby_state = -1;
static int fake_dolby (void) { return g_atomic_int_get (&dolby_state); }
static int fake_receiver (void) { return fake_unmixed () >= 0; }
static gboolean
fake_contents (const gchar *name, gchar **contents, gsize *length, GError **error)
{
  static const gchar args[] = "starfish-media-pipeline\0-scom.webos.pipeline._t";
  (void) error;
  g_assert_cmpstr (name, ==, "/proc/self/cmdline");
  *contents = g_malloc (sizeof args);
  memcpy (*contents, args, sizeof args);
  *length = sizeof args;
  return TRUE;
}
/* Realtek's audio library: loaded in a Realtek TV's media pipeline, absent on LG's
 * own chips. The setter notes what it was given, and the Dolby decoder's state. */
static gboolean realtek;
static GstElement *dolby;
static gpointer tunnel_info;
static gint tunnel_mode = -1;
static GstState tunnel_dolby_state;
static void
fake_set_tunnel_mode (gpointer info, gint mode)
{
  tunnel_info = info;
  tunnel_mode = mode;
  tunnel_dolby_state = GST_STATE (dolby);
}
static void *
fake_dlopen (const char *name, int flags)
{
  g_assert_cmpstr (name, ==, "libgstrtkaudio-1.0.so.0");
  g_assert_true (flags & RTLD_NOLOAD);
  return realtek ? &realtek : NULL;
}
static void *
fake_dlsym (void *library, const char *name)
{
  g_assert_true (library == &realtek);
  g_assert_cmpstr (name, ==, "gst_rtk_audio_info_set_audio_tunnel_mode");
  return (void *) fake_set_tunnel_mode;
}
static int fake_dlclose (void *library) { return library != &realtek; }
/* A pool thread that starts late, as on a busy TV. */
static guint pool_delay_ms;
typedef struct { GstElementCallAsyncFunc func; gpointer data; GDestroyNotify destroy; } LateCall;
static void
late_call (GstElement *element, gpointer data)
{
  LateCall *call = data;
  g_usleep (pool_delay_ms * G_TIME_SPAN_MILLISECOND);
  call->func (element, call->data);
  call->destroy (call->data);
}
static void
fake_call_async (GstElement *element, GstElementCallAsyncFunc func, gpointer data, GDestroyNotify destroy)
{
  LateCall *call = g_new (LateCall, 1);
  *call = (LateCall) { func, data, destroy };
  gst_element_call_async (element, late_call, call, g_free);
}
#define LUNA_SEND luna_path
#define gst_element_call_async fake_call_async
#define dlopen fake_dlopen
#define dlsym fake_dlsym
#define dlclose fake_dlclose
#define MULTICH_SETTLE_US 0
#define lgroute_control_unmixed fake_unmixed
#define LGROUTE_CONTROL_DOLBY
#define lgroute_control_dolby fake_dolby
#define lgroute_control_receiver fake_receiver
#define g_file_get_contents fake_contents
#include "../gstadecswitch.c"
#undef g_file_get_contents

static guint hd_frames, pcm_frames;
static _Thread_local gboolean in_chain;

typedef struct { GstElement parent; GstPad *sink, *src; } TestDecoder;
typedef struct { GstElementClass parent; } TestDecoderClass;
G_DEFINE_TYPE (TestDecoder, test_decoder, GST_TYPE_ELEMENT)

static GstFlowReturn
frame (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  GstElement *element = GST_ELEMENT (parent);
  GstObject *owner = gst_object_get_parent (parent);
  GstAdecSwitch *self = GST_ADECSWITCH (owner);
  (void) pad;
  g_assert_true (self->decoder == element);
  in_chain = TRUE;
  if (!strcmp (self->decoder_factory, "truehdmat")) {
    hd_frames++;
    gst_element_post_message (element, gst_message_new_element (GST_OBJECT (element),
        gst_structure_new_empty ("truehdmat-fallback")));
    g_assert_true (self->decoder == element);
  } else {
    pcm_frames++;
  }
  in_chain = FALSE;
  gst_object_unref (owner);
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}

static GstStateChangeReturn
state (GstElement *element, GstStateChange transition)
{
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    g_assert_false (in_chain);
  return GST_ELEMENT_CLASS (test_decoder_parent_class)->change_state (element, transition);
}

static void
test_decoder_class_init (TestDecoderClass *klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);
  GstCaps *caps = gst_caps_from_string ("audio/x-true-hd");
  gst_element_class_add_pad_template (element, gst_pad_template_new ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, caps));
  gst_caps_unref (caps);
  caps = gst_caps_from_string ("audio/x-raw");
  gst_element_class_add_pad_template (element, gst_pad_template_new ("src", GST_PAD_SRC, GST_PAD_ALWAYS, caps));
  gst_caps_unref (caps);
  gst_element_class_set_static_metadata (element, "Test decoder", "Codec/Decoder/Audio", "Fallback test", "test");
  element->change_state = state;
}

static void
test_decoder_init (TestDecoder *self)
{
  GstElementClass *klass = GST_ELEMENT_GET_CLASS (self);
  self->sink = gst_pad_new_from_template (gst_element_class_get_pad_template (klass, "sink"), "sink");
  self->src = gst_pad_new_from_template (gst_element_class_get_pad_template (klass, "src"), "src");
  gst_pad_set_chain_function (self->sink, frame);
  gst_element_add_pad (GST_ELEMENT (self), self->sink);
  gst_element_add_pad (GST_ELEMENT (self), self->src);
}

/* LG's decproxy, as far as adecswitch sees it: it posts configured-decoder
 * once it has caps and takes the resource grant on its src pad. */
static guint proxy_grants;
typedef struct { GstElement parent; } TestProxy;
typedef struct { GstElementClass parent; } TestProxyClass;
G_DEFINE_TYPE (TestProxy, test_proxy, GST_TYPE_ELEMENT)

static gboolean
proxy_sink_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START || GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP)
    return gst_pad_event_default (pad, parent, event);
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS)
    gst_element_post_message (GST_ELEMENT (parent), gst_message_new_application (parent,
        gst_structure_new_empty ("configured-decoder")));
  gst_event_unref (event);
  return TRUE;
}

static GstFlowReturn
proxy_chain (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  (void) pad; (void) parent;
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}

static gboolean
proxy_src_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  (void) pad; (void) parent;
  if (GST_EVENT_TYPE (event) == GST_EVENT_CUSTOM_UPSTREAM
      && gst_event_has_name (event, "acquired-resource"))
    proxy_grants++;
  gst_event_unref (event);
  return TRUE;
}

static void
test_proxy_class_init (TestProxyClass *klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);
  GstCaps *caps = gst_caps_new_any ();
  gst_element_class_add_pad_template (element, gst_pad_template_new ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, caps));
  gst_caps_unref (caps);
  caps = gst_caps_from_string ("audio/x-media");
  gst_element_class_add_pad_template (element, gst_pad_template_new ("src", GST_PAD_SRC, GST_PAD_ALWAYS, caps));
  gst_caps_unref (caps);
  gst_element_class_set_static_metadata (element, "Test decproxy", "Codec/Decoder/Audio", "Grant test", "test");
}

static void
test_proxy_init (TestProxy *self)
{
  GstElementClass *klass = GST_ELEMENT_GET_CLASS (self);
  GstPad *sink = gst_pad_new_from_template (gst_element_class_get_pad_template (klass, "sink"), "sink");
  GstPad *src = gst_pad_new_from_template (gst_element_class_get_pad_template (klass, "src"), "src");
  gst_pad_set_event_function (sink, proxy_sink_event);
  gst_pad_set_chain_function (sink, proxy_chain);
  gst_pad_set_event_function (src, proxy_src_event);
  gst_element_add_pad (GST_ELEMENT (self), sink);
  gst_element_add_pad (GST_ELEMENT (self), src);
}

typedef struct { GstElement parent; gboolean multi; } TestSink;
typedef struct { GstElementClass parent; } TestSinkClass;
G_DEFINE_TYPE (TestSink, test_sink, GST_TYPE_ELEMENT)
static void test_sink_init (TestSink *self) { (void) self; }
static void
test_sink_set (GObject *object, guint id, const GValue *value, GParamSpec *spec)
{
  (void) spec;
  if (id == 3) ((TestSink *) object)->multi = g_value_get_boolean (value);
}
static void
test_sink_get (GObject *object, guint id, GValue *value, GParamSpec *spec)
{
  (void) object; (void) spec;
  if (id == 1) g_value_set_uint (value, 1);
}
static void
test_sink_class_init (TestSinkClass *klass)
{
  GObjectClass *object = G_OBJECT_CLASS (klass);
  object->set_property = test_sink_set;
  object->get_property = test_sink_get;
  g_object_class_install_property (object, 1, g_param_spec_uint ("index", "", "", 0, 9, 0, G_PARAM_READWRITE));
  g_object_class_install_property (object, 2, g_param_spec_boolean ("mixer", "", "", FALSE, G_PARAM_READWRITE));
  g_object_class_install_property (object, 3, g_param_spec_boolean ("pcm-multi-ch", "", "", FALSE, G_PARAM_READWRITE));
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "Test sink", "Sink/Audio", "Test", "test");
}

static GstBuffer *out_buffer;
static GstFlowReturn
out_chain (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  (void) pad; (void) parent;
  gst_buffer_replace (&out_buffer, buffer);
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}

static guint64 out_mask;
static gint out_channels;
static gboolean out_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  (void) pad; (void) parent;
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps;
    gst_event_parse_caps (event, &caps);
    gst_structure_get (gst_caps_get_structure (caps, 0), "channel-mask", GST_TYPE_BITMASK, &out_mask,
        "channels", G_TYPE_INT, &out_channels, NULL);
  }
  gst_event_unref (event);
  return TRUE;
}

static int
luna_count (const gchar *log, const gchar *needle)
{
  gchar *text = NULL;
  int n = 0;
  if (g_file_get_contents (log, &text, NULL, NULL))
    for (const gchar *p = text; (p = strstr (p, needle)); p++) n++;
  g_free (text);
  return n;
}

static gboolean
luna_waits (const gchar *log, const gchar *needle, int count)
{
  for (int i = 0; i < 100 && luna_count (log, needle) < count; i++)
    g_usleep (100 * G_TIME_SPAN_MILLISECOND);
  return luna_count (log, needle) >= count;
}

static void
multichannel (void)
{
  guint fold = 9;
  GstCaps *caps = gst_caps_from_string ("audio/x-raw,format=S32LE,channels=6,channel-mask=(bitmask)0x60f");
  g_assert_cmpuint (gst_adecswitch_multich_wanted (caps, &fold), ==, 6);
  g_assert_cmpuint (fold, ==, 0);
  gst_caps_unref (caps);
  /* Stereo (the DTS core too), the HD carrier, 6.1 and an unknown 7.1 layout stay as they are. */
  const gchar *left[] = { "audio/x-raw,format=S16LE,channels=2,channel-mask=(bitmask)0x3",
    "audio/x-raw,format=S16LE,channels=8,channel-mask=(bitmask)0xc3f,es=true,rate=192000",
    "audio/x-raw,format=S32LE,channels=7,channel-mask=(bitmask)0x70f",
    "audio/x-raw,format=S32LE,channels=8,channel-mask=(bitmask)0xff",
    "audio/x-raw,format=F32LE,channels=8,channel-mask=(bitmask)0xc3f", "audio/x-media" };
  for (guint i = 0; i < G_N_ELEMENTS (left); i++) {
    caps = gst_caps_from_string (left[i]);
    g_assert_cmpuint (gst_adecswitch_multich_wanted (caps, &fold), ==, 0);
    g_assert_cmpuint (fold, ==, 0);
    gst_caps_unref (caps);
  }
  /* 7.1: the sides go into the rears at -3 dB and fall silent themselves. */
  gint32 wide[16] = { 1, 2, 3, 4, 1000000, -2000000, 3000000, 0,
    1, 2, 3, 4, G_MAXINT32, G_MININT32, G_MAXINT32, G_MININT32 };
  gst_adecswitch_fold_sides ((guint8 *) wide, sizeof wide, 4);
  g_assert_cmpint (wide[0], ==, 1); g_assert_cmpint (wide[3], ==, 4);
  g_assert_cmpint (ABS (wide[4] - 2828427), <, 100);
  g_assert_cmpint (ABS (wide[5] + 1414213), <, 100);
  g_assert_cmpint (wide[6], ==, 0); g_assert_cmpint (wide[7], ==, 0);
  g_assert_cmpint (wide[12], ==, G_MAXINT32); g_assert_cmpint (wide[13], ==, G_MININT32);
  gint16 narrow[8] = { 1, 2, 3, 4, 10000, -32768, 10000, -32768 };
  gst_adecswitch_fold_sides ((guint8 *) narrow, sizeof narrow, 2);
  g_assert_cmpint (ABS (narrow[4] - 14142), <=, 1);
  g_assert_cmpint (narrow[5], ==, -32768);
  g_assert_cmpint (narrow[6], ==, 0);
  gchar codec[32];
  g_assert_true (gst_adecswitch_label_codec ("{\"a\":[{\"codec\":\"ac3\",\"pipelineId\":\"_b\"},"
      "{\"codec\":\"dts\",\"pipelineId\":\"_t\"}]}", "_t", codec));
  g_assert_cmpstr (codec, ==, "dts");
  g_assert_false (gst_adecswitch_label_codec ("{\"a\":[]}", "_t", codec));

  /* LG's side: luna-send answers with the last label and logs every write. */
  gchar *log = g_build_filename (LGROUTE_RUN, "luna.log", NULL);
  gchar *reply = g_build_filename (LGROUTE_RUN, "label", NULL), *script, *output;
  g_mkdir_with_parents (LGROUTE_RUN, 0755);
  g_snprintf (luna_path, sizeof luna_path, "%s/luna-send", LGROUTE_RUN);
  script = g_strdup_printf ("#!/bin/sh\ncase $5 in\n*getAudioInputProperty) cat %s ;;\n"
      "*) echo \"$6\" >> %s; echo \"$6\" | sed 's/.*\"codec\":\"\\([^\"]*\\)\".*/{\"returnValue\":true,\"p\":"
      "[{\"codec\":\"\\1\",\"pipelineId\":\"_t\"}]}/' > %s; echo '{\"returnValue\":true}' ;;\nesac\n",
      reply, log, reply);
  g_assert_true (g_file_set_contents (luna_path, script, -1, NULL));
  g_assert_cmpint (g_chmod (luna_path, 0755), ==, 0);
  g_assert_true (g_file_set_contents (reply,
      "{\"returnValue\":true,\"p\":[{\"codec\":\"true-hd\",\"pipelineId\":\"_t\"}]}", -1, NULL));
  output = g_strdup_printf ("%d external_arc passThrough\n", (int) getpid ());
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, output, -1, NULL));

  g_assert_true (gst_element_register (NULL, "audiosink", GST_RANK_NONE, test_sink_get_type ()));
  GstElement *pipeline = gst_pipeline_new (NULL), *sink = gst_element_factory_make ("audiosink", NULL);
  GstAdecSwitch *self = g_object_new (GST_TYPE_ADECSWITCH, NULL);
  gst_bin_add_many (GST_BIN (pipeline), GST_ELEMENT (self), sink, NULL);
  gst_element_set_state (pipeline, GST_STATE_PAUSED);
  GstCaps *input = gst_caps_from_string ("audio/x-true-hd,rate=44100");
  g_assert_cmpint (gst_adecswitch_plug (self, "avdec_truehd", input), ==, GST_PAD_PROBE_OK);
  static GstStaticPadTemplate out = GST_STATIC_PAD_TEMPLATE ("out", GST_PAD_SINK, GST_PAD_ALWAYS,
      GST_STATIC_CAPS ("audio/x-raw"));
  GstPad *peer = gst_pad_new_from_static_template (&out, "out");
  GstPad *src = gst_element_get_static_pad (self->decoder, "src");
  gst_pad_set_chain_function (peer, out_chain);
  gst_pad_set_event_function (peer, out_event);
  gst_pad_set_active (peer, TRUE);
  g_assert_cmpint (gst_pad_link (self->srcpad, peer), ==, GST_PAD_LINK_OK);
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (src, gst_event_new_stream_start ("t"));
  GstCaps *six = gst_caps_from_string ("audio/x-raw,format=S32LE,rate=48000,channels=6,channel-mask=(bitmask)0x60f");
  GstCaps *eight = gst_caps_from_string ("audio/x-raw,format=S32LE,rate=48000,channels=8,channel-mask=(bitmask)0xc3f");
  GstCaps *seven = gst_caps_from_string ("audio/x-raw,format=S32LE,rate=48000,channels=7,channel-mask=(bitmask)0xd0f");
  GstCaps *two = gst_caps_from_string ("audio/x-raw,format=S16LE,rate=48000,channels=2,channel-mask=(bitmask)0x3");

  /* Without the opt-in nothing changes. */
  g_unlink (MULTICH_MARKER);
  gst_pad_push_event (src, gst_event_new_caps (six));
  gst_pad_push_event (src, gst_event_new_segment (&segment));
  g_assert_false (((TestSink *) sink)->multi);
  g_assert_null (self->multich_sink);

  /* With it, 5.1 sets LG's property, and the label follows while eARC is mixed. */
  g_assert_true (g_file_set_contents (MULTICH_MARKER, "", 0, NULL));
  gst_pad_push_event (src, gst_event_new_caps (two));
  g_atomic_int_set (&mixed_state, 0);
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_true (((TestSink *) sink)->multi);
  g_assert_true (luna_waits (log, "\"resource\":\"ADEC1\"", 1));
  g_assert_true (luna_waits (log, "\"codec\":\"pcm\",\"channel\":\"6\"", 1));
  g_atomic_int_set (&mixed_state, 1);
  g_usleep (900 * G_TIME_SPAN_MILLISECOND);
  int before = luna_count (log, "\"codec\":\"pcm\"");
  g_usleep (900 * G_TIME_SPAN_MILLISECOND);
  g_assert_cmpint (luna_count (log, "\"codec\":\"pcm\""), ==, before);
  /* LG mixes again after a seek: described again. */
  g_atomic_int_set (&mixed_state, 0);
  g_assert_true (luna_waits (log, "\"codec\":\"pcm\"", before + 1));
  g_atomic_int_set (&mixed_state, 1);

  /* Stereo takes it back, the label included. */
  gst_pad_push_event (src, gst_event_new_caps (two));
  g_assert_false (((TestSink *) sink)->multi);
  g_assert_true (luna_waits (log, "\"codec\":\"true-hd\"", 1));

  /* 7.1: described as 8 channels, and its buffers are folded. */
  g_atomic_int_set (&mixed_state, 0);
  gst_pad_push_event (src, gst_event_new_caps (eight));
  g_assert_true (((TestSink *) sink)->multi);
  g_assert_true (luna_waits (log, "\"channel\":\"8\"", 1));
  gint32 *frame = g_new0 (gint32, 8), side = -1;
  frame[6] = 1000000;
  g_assert_cmpint (gst_pad_push (src, gst_buffer_new_wrapped (frame, 32)), ==, GST_FLOW_OK);
  gst_buffer_extract (out_buffer, 16, &side, 4);
  g_assert_cmpint (ABS (side - 707106), <, 100);
  gst_buffer_extract (out_buffer, 24, &side, 4);
  g_assert_cmpint (side, ==, 0);
  /* 6.1 is left to LG's sink: only Realtek's needs another layout. */
  gst_pad_push_event (src, gst_event_new_caps (seven));
  g_assert_false (((TestSink *) sink)->multi);
  g_assert_cmphex (out_mask, ==, 0xd0f);
  g_assert_cmpint (gst_pad_push (src, gst_buffer_new_allocate (NULL, 28, NULL)), ==, GST_FLOW_OK);
  g_assert_cmpuint (gst_buffer_get_size (out_buffer), ==, 28);

  /* The TV's speakers, or PCM as the output mode: LG's normal path. */
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, "1 tv_speaker auto\n", -1, NULL));
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_false (((TestSink *) sink)->multi);
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, output, -1, NULL));
  gst_pad_push_event (src, gst_event_new_caps (two));
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_true (((TestSink *) sink)->multi);
  /* Stereo again, so the next part starts from nothing. */
  gst_pad_push_event (src, gst_event_new_caps (two));

  /* TV speakers and soundbar together: LG encodes, so the label is Dolby's and the
   * property stays off. Written only while eARC carries PCM. */
  g_atomic_int_set (&dolby_state, 0);
  g_assert_true (g_file_set_contents (reply,
      "{\"returnValue\":true,\"p\":[{\"codec\":\"dts\",\"pipelineId\":\"_t\"}]}", -1, NULL));
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, "1 tv_speaker_external_arc pcm\n", -1, NULL));
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_null (self->multich_sink);
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, "1 tv_speaker_external_arc passThrough\n", -1, NULL));
  gst_pad_push_event (src, gst_event_new_caps (two));
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_nonnull (self->multich_sink);
  g_assert_false (((TestSink *) sink)->multi);
  g_assert_true (luna_waits (log, "\"codec\":\"eac3\",\"immersive\":\"none\"", 1));
  g_atomic_int_set (&dolby_state, 1);
  g_usleep (900 * G_TIME_SPAN_MILLISECOND);
  before = luna_count (log, "\"codec\":\"eac3\"");
  g_usleep (900 * G_TIME_SPAN_MILLISECOND);
  g_assert_cmpint (luna_count (log, "\"codec\":\"eac3\""), ==, before);
  g_atomic_int_set (&dolby_state, 0);
  g_assert_true (luna_waits (log, "\"codec\":\"eac3\"", before + 1));
  /* The next track may be Dolby with that label, so it isn't taken back. */
  gst_pad_push_event (src, gst_event_new_caps (two));
  g_usleep (900 * G_TIME_SPAN_MILLISECOND);
  g_assert_cmpint (luna_count (log, "\"codec\":\"dts\""), ==, 0);
  /* The user moves the sound to the soundbar alone: the label is LG's again. */
  g_assert_true (g_file_set_contents (reply,
      "{\"returnValue\":true,\"p\":[{\"codec\":\"dts\",\"pipelineId\":\"_t\"}]}", -1, NULL));
  before = luna_count (log, "\"codec\":\"eac3\"");
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_true (luna_waits (log, "\"codec\":\"eac3\"", before + 1));
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, output, -1, NULL));
  g_assert_true (luna_waits (log, "\"codec\":\"dts\"", 1));
  gst_pad_push_event (src, gst_event_new_caps (two));
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_true (((TestSink *) sink)->multi);
  /* Stopping turns it off on LG's sink. */
  gst_element_set_state (pipeline, GST_STATE_NULL);
  g_assert_false (((TestSink *) sink)->multi);
  g_atomic_int_set (&mixed_state, -1);
  gst_pad_unlink (self->srcpad, peer);
  gst_pad_set_active (peer, FALSE);
  gst_object_unref (peer);
  gst_object_unref (src);
  gst_object_unref (pipeline);
  gst_buffer_replace (&out_buffer, NULL);
  gst_caps_unref (input); gst_caps_unref (six); gst_caps_unref (eight); gst_caps_unref (seven); gst_caps_unref (two);
  g_free (script); g_free (output); g_free (log); g_free (reply);
  g_print ("Multichannel PCM: caps, 7.1 fold, LG's property and label, opt-in, speakers and stop pass\n");
}

static gboolean
configured_from (GstBus *bus, GstElement *element)
{
  GstMessage *message;
  gboolean found = FALSE;
  while ((message = gst_bus_pop_filtered (bus, GST_MESSAGE_APPLICATION))) {
    if (gst_message_has_name (message, "configured-decoder")
        && GST_MESSAGE_SRC (message) == GST_OBJECT (element))
      found = TRUE;
    gst_message_unref (message);
  }
  return found;
}

/* An AC-3 track picked while an AAC one plays (redwaldo's report): LG's
 * decodebin3 creates the decoder and hands it its stored resource grant only if
 * the decoder's name starts with "decproxy" (gstdecodebin3.c:5413-5420), and it
 * treats such a decoder as ready only once that decoder itself posts
 * configured-decoder (:3780-3803). */
static void
lg_grant (void)
{
  g_assert_true (gst_element_register (NULL, "decproxy", GST_RANK_NONE, test_proxy_get_type ()));
  g_assert_true (gst_element_register (NULL, "adecswitch", ADECSWITCH_RANK, GST_TYPE_ADECSWITCH));
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstBus *bus = gst_element_get_bus (pipeline);
  g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);

  GstElement *decoder = gst_element_factory_make ("adecswitch", NULL);
  gchar *name = gst_element_get_name (decoder);
  gst_bin_add (GST_BIN (pipeline), decoder);
  GstPad *upstream = gst_pad_new ("ac3-source", GST_PAD_SRC);
  g_assert_true (gst_pad_set_active (upstream, TRUE));
  g_assert_cmpint (gst_pad_link (upstream, GST_ADECSWITCH (decoder)->sinkpad), ==, GST_PAD_LINK_OK);
  g_assert_true (gst_element_sync_state_with_parent (decoder));
  if (g_str_has_prefix (name, "decproxy"))
    gst_element_send_event (decoder, gst_event_new_custom (GST_EVENT_CUSTOM_UPSTREAM,
        gst_structure_new ("acquired-resource", "audio-port", G_TYPE_INT, 0,
            "active", G_TYPE_BOOLEAN, TRUE, NULL)));
  g_assert_true (gst_pad_push_event (upstream, gst_event_new_stream_start ("ac3")));
  GstCaps *caps = gst_caps_from_string ("audio/x-ac3,rate=48000,channels=6");
  g_assert_true (gst_pad_push_event (upstream, gst_event_new_caps (caps)));
  g_assert_cmpstr (GST_ADECSWITCH (decoder)->decoder_factory, ==, "decproxy");
  g_assert_cmpuint (proxy_grants, ==, 1);
  g_assert_true (configured_from (bus, decoder));

  /* A software decoder is ready as soon as it is plugged. */
  GstElement *software = gst_element_factory_make ("adecswitch", NULL);
  gst_bin_add (GST_BIN (pipeline), software);
  g_assert_true (gst_element_sync_state_with_parent (software));
  GstCaps *hd = gst_caps_from_string ("audio/x-true-hd,rate=44100");
  g_assert_cmpint (gst_adecswitch_plug (GST_ADECSWITCH (software), "avdec_truehd", hd), ==, GST_PAD_PROBE_OK);
  g_assert_true (configured_from (bus, software));

  /* A name the caller picked stays. */
  GstElement *named = gst_element_factory_make ("adecswitch", "mine");
  g_assert_cmpstr (GST_OBJECT_NAME (named), ==, "mine");
  gst_object_unref (named);

  g_atomic_int_inc (&GST_ADECSWITCH (decoder)->label_serial);
  gst_pad_unlink (upstream, GST_ADECSWITCH (decoder)->sinkpad);
  gst_pad_set_active (upstream, FALSE);
  gst_object_unref (upstream);
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_object_unref (bus);
  gst_object_unref (pipeline);
  gst_caps_unref (caps);
  gst_caps_unref (hd);
  g_free (name);
  g_print ("LG resource grant: a decoder plugged mid-play gets it and reports ready\n");
}

/* LG's Realtek sink, as far as adecswitch sees it: it answers for the audio info
 * that LG's elements share. */
static gboolean
rtk_sink_query (GstPad *pad, GstObject *parent, GstQuery *query)
{
  const gchar *type = NULL;
  if (GST_QUERY_TYPE (query) != GST_QUERY_CONTEXT)
    return gst_pad_query_default (pad, parent, query);
  g_assert_true (gst_query_parse_context_type (query, &type));
  g_assert_cmpstr (type, ==, "gst.rtk.audio.info");
  GstContext *context = gst_context_new (type, FALSE);
  gst_structure_set (gst_context_writable_structure (context), type, GST_TYPE_PAD, pad, NULL);
  gst_query_set_context (query, context);
  gst_context_unref (context);
  return TRUE;
}

/* A film that starts on AC-3 and is switched to TrueHD or DTS. On a Realtek TV
 * (Mr.Ghost's UT81) LG's sink mutes our PCM for as long as LG's Dolby decoder
 * exists or its tunnel mode is set, so both have to go before our PCM arrives.
 * On LG's own chips the decoder is still parked: destroying it crashes the DSP. */
static void
dolby_start (gboolean on_realtek)
{
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstAdecSwitch *self = GST_ADECSWITCH (gst_element_factory_make ("adecswitch", NULL));
  static GstStaticPadTemplate out = GST_STATIC_PAD_TEMPLATE ("out", GST_PAD_SINK, GST_PAD_ALWAYS,
      GST_STATIC_CAPS ("audio/x-raw; audio/x-media"));
  GstPad *sink = gst_pad_new_from_static_template (&out, "out");
  GstCaps *ac3 = gst_caps_from_string ("audio/x-ac3"), *hd = gst_caps_from_string ("audio/x-true-hd");

  realtek = on_realtek;
  tunnel_info = NULL;
  tunnel_mode = -1;
  gst_bin_add (GST_BIN (pipeline), GST_ELEMENT (self));
  gst_pad_set_query_function (sink, rtk_sink_query);
  gst_pad_set_active (sink, TRUE);
  g_assert_cmpint (gst_pad_link (self->srcpad, sink), ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  gst_element_send_event (GST_ELEMENT (self), gst_event_new_custom (GST_EVENT_CUSTOM_UPSTREAM,
      gst_structure_new ("acquired-resource", "audio-port", G_TYPE_INT, 0, NULL)));

  g_assert_cmpint (gst_adecswitch_plug (self, "decproxy", ac3), ==, GST_PAD_PROBE_OK);
  dolby = gst_object_ref (self->decoder);
  g_assert_cmpint (gst_adecswitch_plug (self, "avdec_truehd", hd), ==, GST_PAD_PROBE_OK);
  if (on_realtek) {
    g_assert_null (self->parked_hw);
    g_assert_cmpint (GST_STATE (dolby), ==, GST_STATE_NULL);
    g_assert_null (GST_OBJECT_PARENT (dolby));
    g_assert_cmpint (tunnel_mode, ==, 0);
    g_assert_true (tunnel_info == sink);
    g_assert_cmpint (tunnel_dolby_state, ==, GST_STATE_NULL);
    g_assert_cmpuint (self->hw_teardown_pending, ==, 0);
  } else {
    g_assert_true (self->parked_hw == dolby);
    g_assert_cmpint (tunnel_mode, ==, -1);
  }

  /* Back to AC-3: a new decoder on Realtek, which needs the grant again. */
  guint grants = proxy_grants;
  g_assert_cmpint (gst_adecswitch_plug (self, "decproxy", ac3), ==, GST_PAD_PROBE_OK);
  g_assert_true ((self->decoder == dolby) == !on_realtek);
  g_assert_cmpuint (proxy_grants, ==, grants + (on_realtek ? 1 : 0));

  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_pad_unlink (self->srcpad, sink);
  gst_pad_set_active (sink, FALSE);
  gst_object_unref (sink);
  gst_clear_object (&dolby);
  gst_object_unref (pipeline);
  gst_caps_unref (ac3);
  gst_caps_unref (hd);
  realtek = FALSE;
}

/* A film closed right after a switch from TrueHD to AC-3. The old decoder goes to
 * NULL on another thread and posts that to the player's bins, which its bus does not
 * hold a reference on: this crashed about 1 test run in 240. A seek must not wait. */
static void
close_after_switch (void)
{
  GstElement *pipeline = gst_pipeline_new (NULL), *old;
  GstAdecSwitch *self = GST_ADECSWITCH (gst_element_factory_make ("adecswitch", NULL));
  GstCaps *ac3 = gst_caps_from_string ("audio/x-ac3"), *hd = gst_caps_from_string ("audio/x-true-hd");

  gst_bin_add (GST_BIN (pipeline), GST_ELEMENT (self));
  g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint (gst_adecswitch_plug (self, "avdec_truehd", hd), ==, GST_PAD_PROBE_OK);
  old = gst_object_ref (self->decoder);
  pool_delay_ms = 300;
  g_assert_cmpint (gst_adecswitch_plug (self, "decproxy", ac3), ==, GST_PAD_PROBE_OK);

  GstPadProbeInfo probe = { 0 };
  probe.type = GST_PAD_PROBE_TYPE_EVENT_UPSTREAM;
  probe.data = gst_event_new_seek (1, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH,
      GST_SEEK_TYPE_SET, 0, GST_SEEK_TYPE_NONE, 0);
  g_assert_cmpint (gst_adecswitch_src_event_probe (self->srcpad, &probe, self), ==, GST_PAD_PROBE_OK);
  gst_event_unref (GST_PAD_PROBE_INFO_EVENT (&probe));
  g_assert_cmpint (GST_STATE (old), !=, GST_STATE_NULL);

  gst_element_set_state (pipeline, GST_STATE_NULL);
  g_assert_cmpint (GST_STATE (old), ==, GST_STATE_NULL);
  g_assert_null (GST_OBJECT_PARENT (old));
  pool_delay_ms = 0;
  gst_object_unref (old);
  gst_object_unref (pipeline);
  gst_caps_unref (ac3);
  gst_caps_unref (hd);
  g_print ("Closing right after a switch waits for the old decoder, a seek does not\n");
}

/* A jump while decodebin3 replaces its decoder, as between AAC, which adecswitch doesn't
 * take, and Dolby. The flush starts in the old decoder and ends in the new one, and on a
 * C5 its end never got to LG's sink: the film hung. */
static gint flush_starts, flush_stops;
static gboolean
sink_flush_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  flush_starts += GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START;
  flush_stops += GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP;
  return gst_pad_event_default (pad, parent, event);
}

/* LG's decproxy until its first buffer. */
static gboolean
eat_flush_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START || GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP) {
    gst_event_unref (event);
    return TRUE;
  }
  return proxy_sink_event (pad, parent, event);
}

static void
jump_in_plug (GstBin *bin, GstElement *element, gpointer upstream)
{
  GstPad *pad;
  (void) bin;
  if (strcmp (G_OBJECT_TYPE_NAME (element), "TestProxy"))
    return;
  pad = gst_element_get_static_pad (element, "sink");
  gst_pad_set_event_function (pad, eat_flush_event);
  gst_object_unref (pad);
  gst_pad_push_event (upstream, gst_event_new_flush_start ());
}

static void
jump_while_replaced (void)
{
  static GstStaticPadTemplate any = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstPad *upstream = gst_pad_new ("demuxer", GST_PAD_SRC);
  GstPad *sink = gst_pad_new_from_static_template (&any, "sink");
  GstCaps *ac3 = gst_caps_from_string ("audio/x-ac3,rate=48000,channels=6");

  gst_pad_set_event_function (sink, sink_flush_event);
  gst_pad_set_active (upstream, TRUE);
  gst_pad_set_active (sink, TRUE);
  g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  /* 0: the new decoder gets the flush-stop. 1: it came while nothing was linked, the
   * new decoder gets the track first. 2: no jump. */
  for (gint round = 0; round < 3; round++) {
    GstAdecSwitch *self = GST_ADECSWITCH (gst_element_factory_make ("adecswitch", NULL));

    flush_starts = flush_stops = 0;
    if (round < 2)
      gst_pad_send_event (sink, gst_event_new_flush_start ());
    gst_bin_add (GST_BIN (pipeline), GST_ELEMENT (self));
    g_assert_cmpint (gst_pad_link (self->srcpad, sink), ==, GST_PAD_LINK_OK);
    g_assert_cmpint (gst_pad_link (upstream, self->sinkpad), ==, GST_PAD_LINK_OK);
    g_assert_true (gst_element_sync_state_with_parent (GST_ELEMENT (self)));
    if (round == 0)
      gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
    g_assert_null (self->decoder);
    g_assert_true (gst_pad_push_event (upstream, gst_event_new_stream_start ("ac3")));
    g_assert_false (GST_PAD_IS_FLUSHING (sink));
    g_assert_cmpint (flush_stops, ==, round < 2);
    g_assert_true (gst_pad_push_event (upstream, gst_event_new_caps (ac3)));

    /* A jump of its own goes through once. */
    flush_starts = flush_stops = 0;
    gst_pad_push_event (upstream, gst_event_new_flush_start ());
    if (round == 1) {
      /* The next track is AAC: decodebin3 removes us before the flush is over. */
      g_assert_true (GST_PAD_IS_FLUSHING (sink));
      gst_pad_unlink (upstream, self->sinkpad);
      gst_pad_unlink (self->srcpad, sink);
      gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
    } else {
      gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
      gst_pad_push_event (upstream, gst_event_new_stream_start ("ac3"));
      gst_pad_unlink (upstream, self->sinkpad);
      gst_pad_unlink (self->srcpad, sink);
    }
    g_assert_false (GST_PAD_IS_FLUSHING (sink));
    g_assert_cmpint (flush_starts, ==, 1);
    g_assert_cmpint (flush_stops, ==, 1);
    gst_element_set_state (GST_ELEMENT (self), GST_STATE_NULL);
    gst_bin_remove (GST_BIN (pipeline), GST_ELEMENT (self));
  }

  /* TrueHD to Dolby inside us, and the jump starts while the decproxy is set up: our
   * own src pad has to come out of the flush too, or it takes no sound. */
  GstAdecSwitch *self = GST_ADECSWITCH (gst_element_factory_make ("adecswitch", NULL));
  GstCaps *hd = gst_caps_from_string ("audio/x-true-hd,rate=44100");
  GstSegment segment;
  GstPad *src;

  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_bin_add (GST_BIN (pipeline), GST_ELEMENT (self));
  gst_pad_link (self->srcpad, sink);
  gst_pad_link (upstream, self->sinkpad);
  g_assert_true (gst_element_sync_state_with_parent (GST_ELEMENT (self)));
  gst_pad_push_event (upstream, gst_event_new_stream_start ("hd"));
  gst_pad_push_event (upstream, gst_event_new_caps (hd));
  g_signal_connect (self, "element-added", G_CALLBACK (jump_in_plug), upstream);
  flush_stops = 0;
  gst_pad_push_event (upstream, gst_event_new_stream_start ("ac3"));
  gst_pad_push_event (upstream, gst_event_new_caps (ac3));
  gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
  gst_pad_push_event (upstream, gst_event_new_segment (&segment));
  g_assert_cmpstr (self->decoder_factory, ==, "decproxy");
  g_assert_cmpint (flush_stops, ==, 1);
  src = gst_element_get_static_pad (self->decoder, "src");
  gst_pad_set_chain_function (sink, out_chain);
  gst_pad_push_event (src, gst_event_new_stream_start ("ac3"));
  gst_pad_push_event (src, gst_event_new_segment (&segment));
  g_assert_cmpint (gst_pad_push (src, gst_buffer_new_allocate (NULL, 8, NULL)), ==, GST_FLOW_OK);
  gst_object_unref (src);
  gst_caps_unref (hd);
  gst_pad_unlink (upstream, self->sinkpad);
  gst_pad_unlink (self->srcpad, sink);
  gst_element_set_state (GST_ELEMENT (self), GST_STATE_NULL);
  gst_bin_remove (GST_BIN (pipeline), GST_ELEMENT (self));

  /* Playback is over: a pad that is shut down isn't waiting for anything. */
  self = GST_ADECSWITCH (gst_object_ref_sink (gst_element_factory_make ("adecswitch", NULL)));
  gst_pad_link (self->srcpad, sink);
  gst_pad_set_active (sink, FALSE);
  g_atomic_int_set (&self->flushing, TRUE);
  flush_stops = 0;
  gst_pad_unlink (self->srcpad, sink);
  g_assert_cmpint (flush_stops, ==, 0);
  gst_object_unref (self);

  gst_pad_set_active (upstream, FALSE);
  gst_object_unref (upstream);
  gst_object_unref (sink);
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_object_unref (pipeline);
  gst_caps_unref (ac3);
  g_print ("A jump while the decoder is replaced: LG's sink gets the end of the flush, once\n");
}

/* An AC-3 frame of 448 kbps at @rate (0 is 48 kHz, 1 is 44.1, 2 is 32), with the DD+
 * frame of a Blu-ray style track after it or without. */
static GstBuffer *
dolby_frames (guint rate, gboolean ac3, gboolean ddp)
{
  const gsize core = !ac3 ? 0 : rate == 0 ? 1792 : rate == 1 ? 1950 : 2688, size = core + (ddp ? 700 : 0);
  guint8 *data = g_malloc0 (size);
  if (ac3) {
    memcpy (data, (guint8[]) { 0x0b, 0x77, 0, 0, rate << 6 | 30, 8 << 3 }, 6);
    /* The sound can look like the start of a DD+ frame. */
    memcpy (data + 900, (guint8[]) { 0x0b, 0x77, 0, 0, 0, 16 << 3 }, 6);
  }
  if (ddp)
    memcpy (data + core, (guint8[]) { 0x0b, 0x77, 0x40, 0, 0x30, 16 << 3 }, 6);
  return gst_buffer_new_wrapped (data, size);
}

/* A Blu-ray style DD+ track without Atmos: LG calls it ac3 + none, like plain AC-3,
 * and a receiver got stereo PCM (GitHub #122). Runs after multichannel (), whose
 * luna-send it uses. */
static void
ddp_label (void)
{
  for (guint rate = 0; rate < 3; rate++)
    for (guint kind = 1; kind < 4; kind++) {
      GstBuffer *buffer = dolby_frames (rate, kind & 1, kind & 2);
      g_assert_cmpint (gst_adecswitch_has_ddp_frame (buffer), ==, (kind & 2) != 0);
      gst_buffer_unref (buffer);
    }

  static GstStaticPadTemplate out = GST_STATIC_PAD_TEMPLATE ("out", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  gchar *log = g_build_filename (LGROUTE_RUN, "luna.log", NULL), *reply = g_build_filename (LGROUTE_RUN, "label", NULL);
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstElement *self = gst_element_factory_make ("adecswitch", NULL);
  GstPad *upstream = gst_pad_new ("demuxer", GST_PAD_SRC), *sink = gst_pad_new_from_static_template (&out, "out");
  GstCaps *caps = gst_caps_from_string ("audio/x-ac3,rate=48000,channels=6");
  GstSegment segment;
  /* One track after the other in one film, LG's label for it, and what we write. */
  const struct { gboolean ddp, split; const gchar *label, *written; } tracks[] = {
    { TRUE, FALSE, "\"immersive\":\"none\",", "\"codec\":\"eac3\",\"immersive\":\"none\"" },
    { FALSE, FALSE, "\"immersive\":\"none\",", NULL },
    { TRUE, TRUE, "", "\"codec\":\"eac3\",\"immersive\":\"none\"" },
    { FALSE, FALSE, "\"immersive\":\"atmos\",", "\"codec\":\"eac3\",\"immersive\":\"atmos\"" },
  };

  gst_pad_set_event_function (sink, out_event);
  gst_pad_set_active (upstream, TRUE);
  gst_pad_set_active (sink, TRUE);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_bin_add_many (GST_BIN (pipeline), self, gst_element_factory_make ("audiosink", NULL), NULL);
  g_assert_cmpint (gst_pad_link (GST_ADECSWITCH (self)->srcpad, sink), ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_pad_link (upstream, GST_ADECSWITCH (self)->sinkpad), ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  for (guint i = 0; i < G_N_ELEMENTS (tracks); i++) {
    gchar *label = g_strdup_printf ("{\"returnValue\":true,\"p\":[{\"codec\":\"ac3\",%s\"pipelineId\":\"_t\"}]}", tracks[i].label);
    gchar *name = g_strdup_printf ("track%u", i);

    gst_pad_push_event (upstream, gst_event_new_stream_start (name));
    g_unlink (log);
    g_assert_true (g_file_set_contents (reply, label, -1, NULL));
    g_assert_true (gst_pad_push_event (upstream, gst_event_new_caps (caps)));
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    for (guint n = 0; n < 4; n++) {
      if (tracks[i].split)
        gst_pad_push (upstream, dolby_frames (0, n % 2 == 0, n % 2 == 1));
      else
        gst_pad_push (upstream, dolby_frames (0, TRUE, tracks[i].ddp));
    }
    if (tracks[i].written != NULL)
      g_assert_true (luna_waits (log, tracks[i].written, 1));
    /* Once: the label is right now, and plain AC-3 is left alone. */
    g_usleep (900 * G_TIME_SPAN_MILLISECOND);
    g_assert_cmpint (luna_count (log, "setAudioInputInfo"), ==, tracks[i].written != NULL);
    g_free (label);
    g_free (name);
  }
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_pad_unlink (upstream, GST_ADECSWITCH (self)->sinkpad);
  gst_pad_unlink (GST_ADECSWITCH (self)->srcpad, sink);
  gst_pad_set_active (upstream, FALSE);
  gst_pad_set_active (sink, FALSE);
  gst_object_unref (upstream);
  gst_object_unref (sink);
  gst_object_unref (pipeline);
  gst_caps_unref (caps);
  g_free (log);
  g_free (reply);
  g_print ("Blu-ray style DD+ without Atmos: relabelled by its frames, plain AC-3 left alone\n");
}

/* Realtek's sink: none of LG's properties. It takes 8 channels on webOS 26 only. */
static void
rtk_sink_class (gpointer klass, const gchar *text)
{
  GstCaps *caps = gst_caps_from_string (text);
  gst_element_class_add_pad_template (klass, gst_pad_template_new ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, caps));
  gst_element_class_set_static_metadata (klass, "Realtek sink", "Sink/Audio", "Test", "test");
  gst_caps_unref (caps);
}
typedef struct { GstElement parent; } RtkSink, RtkSink25;
typedef struct { GstElementClass parent; } RtkSinkClass, RtkSink25Class;
G_DEFINE_TYPE (RtkSink, rtk_sink, GST_TYPE_ELEMENT)
static void rtk_sink_init (RtkSink *self) { (void) self; }
static void
rtk_sink_class_init (RtkSinkClass *klass)
{
  rtk_sink_class (klass, "audio/x-raw,format=S16LE,rate=48000,channels={2,6,8}");
}
G_DEFINE_TYPE (RtkSink25, rtk_sink25, GST_TYPE_ELEMENT)
static void rtk_sink25_init (RtkSink25 *self) { (void) self; }
static void
rtk_sink25_class_init (RtkSink25Class *klass)
{
  rtk_sink_class (klass, "audio/x-raw,format=S16LE,rate=48000,channels={2,6}");
}

/* What a sink that takes 8 channels, or 6, gets of a track whose channels are 1000, 2000
 * and so on. */
static const struct { const gchar *format; gint channels; guint64 mask; gint eight[8], six[8]; } rtk_tracks[] = {
  /* 7.1: the sides (7 and 8) go before the rears, or both pairs become one. */
  { "S32LE", 8, 0xc3f, { 1000, 2000, 3000, 4000, 7000, 8000, 5000, 6000 }, { 1000, 2000, 3000, 4000, 8485, 9899 } },
  { "S16LE", 8, 0xc3f, { 1000, 2000, 3000, 4000, 7000, 8000, 5000, 6000 }, { 1000, 2000, 3000, 4000, 8485, 9899 } },
  /* DTS-HD MA 6.1: the back channel (5) plays from both rears, or joins the surrounds. */
  { "S32LE", 7, 0xd0f, { 1000, 2000, 3000, 4000, 6000, 7000, 3535, 3535 }, { 1000, 2000, 3000, 4000, 9535, 10535 } },
  /* 5.0 and 4.0 have no LFE, and are 5.1 for either sink. */
  { "S16LE", 5, 0xc07, { 1000, 2000, 3000, 0, 4000, 5000 }, { 1000, 2000, 3000, 0, 4000, 5000 } },
  { "S16LE", 4, 0x107, { 1000, 2000, 3000, 0, 2828, 2828 }, { 1000, 2000, 3000, 0, 2828, 2828 } },
};

static void
realtek_layouts (GstAdecSwitch *self, GstPad *src, gboolean eight)
{
  for (guint i = 0; i < G_N_ELEMENTS (rtk_tracks); i++) {
    const gint *sent = eight ? rtk_tracks[i].eight : rtk_tracks[i].six;
    const guint in = rtk_tracks[i].channels, out = sent[6] != 0 ? 8 : 6;
    const guint width = !strcmp (rtk_tracks[i].format, "S32LE") ? 4 : 2;
    guint8 *frames = g_malloc (2 * in * width), got[64];
    GstCaps *caps = gst_caps_new_simple ("audio/x-raw", "format", G_TYPE_STRING, rtk_tracks[i].format,
        "rate", G_TYPE_INT, 48000, "channels", G_TYPE_INT, (gint) in, "channel-mask", GST_TYPE_BITMASK,
        rtk_tracks[i].mask, NULL);
    GstBuffer *buffer;

    /* The second frame is as loud as it gets. */
    for (guint c = 0; c < 2 * in; c++) {
      if (width == 4)
        ((gint32 *) frames)[c] = c < in ? (gint32) (c + 1) * 1000 : G_MAXINT32;
      else
        ((gint16 *) frames)[c] = c < in ? (gint16) ((c + 1) * 1000) : G_MAXINT16;
    }
    gst_pad_push_event (src, gst_event_new_caps (caps));
    g_assert_cmphex (out_mask, ==, out == 8 ? 0xc3f : 0x3f);
    g_assert_cmpint (out_channels, ==, out);
    g_assert_cmpuint (self->multich_channels, ==, out);
    buffer = gst_buffer_new_wrapped (frames, 2 * in * width);
    GST_BUFFER_PTS (buffer) = 5 * GST_SECOND;
    g_assert_cmpint (gst_pad_push (src, buffer), ==, GST_FLOW_OK);
    g_assert_cmpuint (GST_BUFFER_PTS (out_buffer), ==, 5 * GST_SECOND);
    g_assert_cmpuint (gst_buffer_extract (out_buffer, 0, got, sizeof got), ==, 2 * out * width);
    for (guint c = 0; c < 2 * out; c++) {
      gint value = width == 4 ? ((gint32 *) got)[c] : ((gint16 *) got)[c];

      if (c < out)
        g_assert_cmpint (value, ==, sent[c]);
      else
        g_assert_cmpint (value, >=, 0);
    }
    gst_caps_unref (caps);
  }
}

/* Decoded sound on a Realtek TV with a receiver (GitHub #148): only LG's label is
 * missing, and its service has no resource there. Runs after multichannel (), whose
 * luna-send it uses. */
static void
realtek_multichannel (void)
{
  static GstStaticPadTemplate out = GST_STATIC_PAD_TEMPLATE ("out", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS ("audio/x-raw"));
  gchar *log = g_build_filename (LGROUTE_RUN, "luna.log", NULL), *reply = g_build_filename (LGROUTE_RUN, "label", NULL);
  gchar *pass = g_strdup_printf ("%d external_arc passThrough\n", (int) getpid ());
  gchar *automatic = g_strdup_printf ("%d external_arc auto\n", (int) getpid ()), resource[16];
  GstElement *pipeline = gst_pipeline_new (NULL), *sink;
  GstAdecSwitch *self = g_object_new (GST_TYPE_ADECSWITCH, NULL);
  GstCaps *input = gst_caps_from_string ("audio/x-true-hd,rate=44100");
  GstCaps *six = gst_caps_from_string ("audio/x-raw,format=S32LE,rate=48000,channels=6,channel-mask=(bitmask)0xc0f");
  GstCaps *eight = gst_caps_from_string ("audio/x-raw,format=S32LE,rate=48000,channels=8,channel-mask=(bitmask)0xc3f");
  GstCaps *two = gst_caps_from_string ("audio/x-raw,format=S16LE,rate=48000,channels=2,channel-mask=(bitmask)0x3");
  GstPad *peer = gst_pad_new_from_static_template (&out, "out"), *src;
  GstSegment segment;
  static const gchar named[] = "{\"returnValue\":true,\"p\":[{\"codec\":\"true-hd\",\"pipelineId\":\"_t\"}]}";

  g_assert_true (gst_element_register (NULL, "rtkalsasink", GST_RANK_NONE, rtk_sink_get_type ()));
  g_unlink (log);
  g_assert_true (g_file_set_contents (reply, named, -1, NULL));
  g_assert_true (g_file_set_contents (MULTICH_MARKER, "", 0, NULL));
  sink = gst_element_factory_make ("rtkalsasink", NULL);
  gst_bin_add_many (GST_BIN (pipeline), GST_ELEMENT (self), sink, NULL);
  gst_element_set_state (pipeline, GST_STATE_PAUSED);
  g_assert_cmpint (gst_adecswitch_plug (self, "avdec_truehd", input), ==, GST_PAD_PROBE_OK);
  src = gst_element_get_static_pad (self->decoder, "src");
  gst_pad_set_chain_function (peer, out_chain);
  gst_pad_set_event_function (peer, out_event);
  gst_pad_set_active (peer, TRUE);
  g_assert_cmpint (gst_pad_link (self->srcpad, peer), ==, GST_PAD_LINK_OK);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (src, gst_event_new_stream_start ("t"));
  /* LG's own correction for DD+ stays off, as before. */
  g_assert_false (gst_adecswitch_resource (self, resource));

  /* On Auto LG encodes the receiver's sound itself: nothing changes. */
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, automatic, -1, NULL));
  g_atomic_int_set (&mixed_state, 0);
  gst_pad_push_event (src, gst_event_new_caps (six));
  gst_pad_push_event (src, gst_event_new_segment (&segment));
  g_assert_null (self->multich_sink);
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, "1 tv_speaker_external_arc passThrough\n", -1, NULL));
  gst_pad_push_event (src, gst_event_new_caps (two));
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_null (self->multich_sink);
  g_assert_cmphex (out_mask, ==, 0xc0f);
  g_assert_cmpint (luna_count (log, "setAudioInputInfo"), ==, 0);

  /* On Pass Through 5.1 is described as PCM, without a resource, and its side surrounds
   * are called rear, the only 5.1 this sink takes. */
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, pass, -1, NULL));
  gst_pad_push_event (src, gst_event_new_caps (two));
  gst_pad_push_event (src, gst_event_new_caps (six));
  g_assert_nonnull (self->multich_sink);
  g_assert_cmphex (out_mask, ==, 0x3f);
  g_assert_true (luna_waits (log, "\"pipelineInfo\":{\"pipelineId\":\"_t\",\"sourceType\":\"MEDIA\"},"
          "\"categoryInfo\":{\"codec\":\"pcm\",\"channel\":\"6\"", 1));
  g_assert_cmpint (luna_count (log, "resource"), ==, 0);
  g_atomic_int_set (&dolby_state, 0);
  g_atomic_int_set (&mixed_state, 1);
  g_usleep (900 * G_TIME_SPAN_MILLISECOND);
  int before = luna_count (log, "\"codec\":\"pcm\"");
  /* LG passes the track through after a seek: unmixed, but not PCM, so described again. */
  g_atomic_int_set (&dolby_state, 1);
  g_assert_true (luna_waits (log, "\"codec\":\"pcm\"", before + 1));
  g_atomic_int_set (&dolby_state, 0);
  gst_pad_push_event (src, gst_event_new_caps (two));
  g_assert_true (luna_waits (log, "\"codec\":\"true-hd\"", 1));

  /* Every other layout as 7.1 or 5.1, and as 5.1 only with webOS 25's sink. */
  g_atomic_int_set (&mixed_state, 0);
  gst_pad_push_event (src, gst_event_new_caps (eight));
  g_assert_true (luna_waits (log, "\"channel\":\"8\"", 1));
  realtek_layouts (self, src, TRUE);
  GstPluginFeature *feature = gst_registry_lookup_feature (gst_registry_get (), "rtkalsasink");
  gst_registry_remove_feature (gst_registry_get (), feature);
  g_assert_true (gst_element_register (NULL, "rtkalsasink", GST_RANK_NONE, rtk_sink25_get_type ()));
  gst_element_set_state (sink, GST_STATE_NULL);
  gst_bin_remove (GST_BIN (pipeline), sink);
  gst_bin_add (GST_BIN (pipeline), gst_element_factory_make ("rtkalsasink", NULL));
  realtek_layouts (self, src, FALSE);

  gst_element_set_state (pipeline, GST_STATE_NULL);
  g_atomic_int_set (&mixed_state, -1);
  gst_pad_unlink (self->srcpad, peer);
  gst_pad_set_active (peer, FALSE);
  gst_object_unref (peer);
  gst_object_unref (src);
  gst_object_unref (pipeline);
  gst_buffer_replace (&out_buffer, NULL);
  gst_caps_unref (input); gst_caps_unref (six); gst_caps_unref (eight); gst_caps_unref (two);
  g_free (log); g_free (reply); g_free (pass); g_free (automatic);
  g_print ("Multichannel PCM on a Realtek TV: label without a resource, every layout, Pass Through only\n");
}

/* DTS goes to LG's own decoder only where a TV has one, somebody asked for it, and the
 * receiver gets what the pipeline sends. */
static void
realtek_dts (void)
{
  gchar *pass = g_strdup_printf ("%d external_arc passThrough\n", (int) getpid ());
  gchar *automatic = g_strdup_printf ("%d external_arc auto\n", (int) getpid ());
  GstCaps *dts = gst_caps_from_string ("audio/x-dts"), *ts = gst_caps_from_string ("audio/x-private1-dts");
  GstCaps *raw = gst_caps_from_string ("audio/x-unknown,codec-id=(string)A_DTS");

  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, pass, -1, NULL));
  g_assert_true (g_file_set_contents (DTS_LG_MARKER, "", 0, NULL));
  g_assert_cmpstr (gst_adecswitch_factory_for_caps (dts), ==, "dtsdec");
  g_assert_true (gst_element_register (NULL, "omxdtsdec", GST_RANK_NONE, test_decoder_get_type ()));
  g_assert_cmpstr (gst_adecswitch_factory_for_caps (dts), ==, "decproxy");
  g_assert_cmpstr (gst_adecswitch_factory_for_caps (ts), ==, "decproxy");
  /* LG's demuxer hides DTS behind these caps, and LG's decoder doesn't take them. */
  g_assert_cmpstr (gst_adecswitch_factory_for_caps (raw), ==, "dtsdec");

  /* LG's decoders for Dolby and DTS take only their own tracks: a new decproxy for each. */
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstAdecSwitch *self = GST_ADECSWITCH (gst_element_factory_make ("adecswitch", NULL));
  GstPad *upstream = gst_pad_new ("source", GST_PAD_SRC);
  const gchar *tracks[] = { "audio/x-ac3", "audio/x-dts,channels=6", "audio/x-dts,channels=8", "audio/x-ac3", "audio/x-eac3" };
  GstElement *last = NULL;
  realtek = TRUE;
  gst_bin_add (GST_BIN (pipeline), GST_ELEMENT (self));
  gst_pad_set_active (upstream, TRUE);
  g_assert_cmpint (gst_pad_link (upstream, self->sinkpad), ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  gst_pad_push_event (upstream, gst_event_new_stream_start ("t"));
  for (guint i = 0; i < G_N_ELEMENTS (tracks); i++) {
    GstCaps *caps = gst_caps_from_string (tracks[i]);
    g_assert_true (gst_pad_push_event (upstream, gst_event_new_caps (caps)));
    g_assert_cmpstr (self->decoder_factory, ==, "decproxy");
    g_assert_true ((self->decoder != last) == (i == 0 || i == 1 || i == 3));
    g_assert_null (self->parked_hw);
    g_assert_cmpuint (self->hw_teardown_pending, ==, 0);
    gst_object_replace ((GstObject **) &dolby, GST_OBJECT (self->decoder));
    last = self->decoder;
    gst_caps_unref (caps);
  }
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_pad_unlink (upstream, self->sinkpad);
  gst_pad_set_active (upstream, FALSE);
  gst_object_unref (upstream);
  gst_clear_object (&dolby);
  gst_object_unref (pipeline);
  realtek = FALSE;

  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, automatic, -1, NULL));
  g_assert_cmpstr (gst_adecswitch_factory_for_caps (dts), ==, "dtsdec");
  g_assert_true (g_file_set_contents (LGROUTE_OUTPUT, pass, -1, NULL));
  g_unlink (DTS_LG_MARKER);
  g_assert_cmpstr (gst_adecswitch_factory_for_caps (dts), ==, "dtsdec");
  gst_caps_unref (dts); gst_caps_unref (ts); gst_caps_unref (raw);
  g_free (pass); g_free (automatic);
  g_print ("DTS on LG's own decoder: Realtek, Pass Through and the marker only, apart from Dolby's\n");
}

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  /* LG's label for a Blu-ray style DD+ track. A tester's TV had the 2016 Dolby
   * Atmos demo disc's E-AC-3 JOC track as ac3 + atmos (reply copied from its
   * report) and sent stereo PCM. */
  const AudioLabel ac3_atmos = { AUDIO_CODEC_AC3, ATMOS_PRESENT };
  g_assert_true (gst_adecswitch_label_matches ("{\"returnValue\":true,\"audioInputProperty\":"
      "[{\"codec\":\"ac3\",\"pipelineId\":\"_f36Fb2UGWeQAS0\",\"immersive\":\"atmos\"}]}",
      "_f36Fb2UGWeQAS0", ac3_atmos));
  /* A real AC-3 track, a DD+ track LG has right, our own PCM label, TrueHD Atmos. */
  g_assert_false (gst_adecswitch_label_matches ("{\"audioInputProperty\":[{\"codec\":\"ac3\","
      "\"pipelineId\":\"_a\",\"immersive\":\"none\"}]}", "_a", ac3_atmos));
  g_assert_false (gst_adecswitch_label_matches ("{\"audioInputProperty\":[{\"codec\":\"ac3\","
      "\"pipelineId\":\"_a\"}]}", "_a", ac3_atmos));
  g_assert_false (gst_adecswitch_label_matches ("{\"audioInputProperty\":[{\"codec\":\"eac3\","
      "\"pipelineId\":\"_a\",\"immersive\":\"atmos\"}]}", "_a", ac3_atmos));
  g_assert_false (gst_adecswitch_label_matches ("{\"audioInputProperty\":[{\"codec\":\"pcm\","
      "\"pipelineId\":\"_a\",\"immersive\":\"none\"}]}", "_a", ac3_atmos));
  g_assert_false (gst_adecswitch_label_matches ("{\"audioInputProperty\":[{\"codec\":\"true-hd\","
      "\"pipelineId\":\"_a\",\"immersive\":\"atmos\"}]}", "_a", ac3_atmos));
  /* Another player's track, or nothing listed. */
  g_assert_false (gst_adecswitch_label_matches ("{\"audioInputProperty\":[{\"codec\":\"ac3\","
      "\"pipelineId\":\"_b\",\"immersive\":\"atmos\"}]}", "_a", ac3_atmos));
  g_assert_false (gst_adecswitch_label_matches ("{\"returnValue\":true,\"audioInputProperty\":[]}", "_a", ac3_atmos));
  /* Two players: only ours counts, and fields are not borrowed from the other. */
  g_assert_true (gst_adecswitch_label_matches ("{\"audioInputProperty\":[{\"codec\":\"eac3\","
      "\"pipelineId\":\"_b\",\"immersive\":\"none\"},{\"codec\":\"ac3\",\"pipelineId\":\"_a\","
      "\"immersive\":\"atmos\"}]}", "_a", ac3_atmos));
  g_assert_false (gst_adecswitch_label_matches ("{\"audioInputProperty\":[{\"codec\":\"ac3\","
      "\"pipelineId\":\"_b\",\"immersive\":\"atmos\"},{\"codec\":\"ac3\",\"pipelineId\":\"_a\","
      "\"immersive\":\"none\"}]}", "_a", ac3_atmos));
  const AudioLabel truehd_plain = { AUDIO_CODEC_TRUEHD, ATMOS_ABSENT };
  const AudioLabel truehd_atmos = { AUDIO_CODEC_TRUEHD, ATMOS_PRESENT };
  const gchar *plain_reply = "{\"audioInputProperty\":[{\"codec\":\"true-hd\","
      "\"pipelineId\":\"_a\",\"immersive\":\"none\"}]}";
  const gchar *atmos_reply = "{\"audioInputProperty\":[{\"codec\":\"true-hd\","
      "\"pipelineId\":\"_a\",\"immersive\":\"atmos\"}]}";
  g_assert_true (gst_adecswitch_label_matches (plain_reply, "_a", truehd_plain));
  g_assert_false (gst_adecswitch_label_matches (plain_reply, "_a", truehd_atmos));
  g_assert_true (gst_adecswitch_label_matches (atmos_reply, "_a", truehd_atmos));
  g_assert_false (gst_adecswitch_label_matches (atmos_reply, "_a", truehd_plain));
  g_assert_false (gst_adecswitch_label_matches (atmos_reply, "_b", truehd_atmos));
  g_assert_false (gst_adecswitch_label_matches (plain_reply, "_a",
      (AudioLabel) { AUDIO_CODEC_UNKNOWN, ATMOS_ABSENT }));
  g_assert_false (gst_adecswitch_label_matches (plain_reply, "_a",
      (AudioLabel) { AUDIO_CODEC_TRUEHD, ATMOS_UNKNOWN }));
  g_assert_true (gst_element_register (NULL, "truehdmat", GST_RANK_NONE, test_decoder_get_type ()));
  g_assert_true (gst_element_register (NULL, "avdec_truehd", GST_RANK_NONE, test_decoder_get_type ()));
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstAdecSwitch *self = g_object_new (GST_TYPE_ADECSWITCH, NULL);
  gst_bin_add (GST_BIN (pipeline), GST_ELEMENT (self));
  g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  GstPad *upstream = gst_pad_new ("test-source", GST_PAD_SRC);
  g_assert_true (gst_pad_set_active (upstream, TRUE));
  g_assert_cmpint (gst_pad_link (upstream, self->sinkpad), ==, GST_PAD_LINK_OK);
  g_assert_true (gst_pad_push_event (upstream, gst_event_new_stream_start ("test")));
  GstCaps *caps = gst_caps_from_string ("audio/x-true-hd,rate=48000,channels=6");
  g_assert_true (gst_pad_push_event (upstream, gst_event_new_caps (caps)));
  g_assert_cmpint (gst_adecswitch_plug (self, "truehdmat", caps), ==, GST_PAD_PROBE_OK);
  /* Every CAPS event invalidates the previous Dolby label check, even when
   * GStreamer would normally suppress identical sticky CAPS. */
  gint serial = g_atomic_int_get (&self->label_serial);
  GstPadProbeInfo probe = { 0 };
  probe.type = GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM;
  probe.data = gst_event_new_caps (caps);
  g_atomic_int_set (&mixed_state, 1);
  g_assert_cmpint (gst_adecswitch_sink_event_probe (self->sinkpad, &probe, self),
      ==, GST_PAD_PROBE_OK);
  gst_event_unref (GST_PAD_PROBE_INFO_EVENT (&probe));
  g_atomic_int_set (&mixed_state, -1);
  g_assert_cmpint (g_atomic_int_get (&self->label_serial), ==, serial + 1);
  serial = g_atomic_int_get (&self->label_serial);

  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  g_assert_true (gst_pad_push_event (upstream, gst_event_new_segment (&segment)));
  g_assert_cmpint (gst_pad_push (upstream, gst_buffer_new_allocate (NULL, 10, NULL)), ==, GST_FLOW_OK);
  g_assert_cmpuint (hd_frames, ==, 1);
  g_assert_true (self->truehd_fallback);
  g_assert_cmpint (g_atomic_int_get (&self->label_serial), ==, serial + 1);
  g_assert_cmpint (gst_pad_push (upstream, gst_buffer_new_allocate (NULL, 10, NULL)), ==, GST_FLOW_OK);
  g_assert_cmpuint (pcm_frames, ==, 1);
  g_assert_false (self->truehd_fallback);
  g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
  gst_pad_unlink (upstream, self->sinkpad);
  gst_pad_set_active (upstream, FALSE);
  gst_object_unref (upstream);
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_object_unref (pipeline);
  gst_caps_unref (caps);
  g_print ("TrueHD fallback switches on the next input, without in-chain teardown\n");
  multichannel ();
  lg_grant ();
  dolby_start (FALSE);
  dolby_start (TRUE);
  g_print ("Film starting on AC-3: parked on LG's chips, taken down and unmuted on Realtek\n");
  close_after_switch ();
  jump_while_replaced ();
  ddp_label ();
  realtek_multichannel ();
  realtek_dts ();
  return 0;
}
