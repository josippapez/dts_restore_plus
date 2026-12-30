/* Host test for the webOS 6 DTS-HD bin (gstdtsddp.c): a real pipeline with the real dtsdec,
 * a stand-in for LG's E-AC-3 decoder (PCM and flagged ES buffers on one pad) and one for
 * LG's sink. ddp-dts.in is three DTS-HD MA frames of testfiles/DTS-HD-MA-5.1.m2ts, and
 * ddp-dts.ref and ddp-dts-hbr.ref are
 *   ffmpeg -f dts -i ddp-dts.in -c copy -f spdif -spdif_flags be -dtshd_rate 192000 ddp-dts.ref
 *   ffmpeg -f dts -i ddp-dts.in -c copy -f spdif -spdif_flags be -dtshd_rate 768000 ddp-dts-hbr.ref
 * Run it against Debian buster's GStreamer 1.14, which the plugin is built against.
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#define LGROUTE_RUN "/tmp/dtsddp-test-run"
#define LGROUTE_CONTROL_OUTPUT
#define LGROUTE_SINK_WAIT (200 * G_TIME_SPAN_MILLISECOND)
#define DDP_MARKER LGROUTE_RUN "/ddp-test"
#define DDP_HBR_MARKER LGROUTE_RUN "/hbr"
#define DDP_LEASE LGROUTE_RUN "/lease"
#define DDP_PARAMS LGROUTE_RUN "/params"
#define RENDERER_GATE_WAIT (G_USEC_PER_SEC)
/* dtsdec-track.h, with the decode opt-in settable. */
#define DTSDEC_TRACK_H
#include <unistd.h>
static int fake_decode;
static inline int dtsdec_redecide_on_track (const char *a, const char *b, int c, int d, int e)
{
  (void) a; (void) b; (void) c; (void) d; (void) e;
  return 0;
}
static inline int dtsdec_decode_dts (const char *a, const char *b) { (void) a; (void) b; return fake_decode; }
static inline int dtsdec_decode_dts_rx (const char *a, const char *b, const char *c) { (void) c; return dtsdec_decode_dts (a, b); }
/* The passthrough opt-in, which is not below LGROUTE_RUN, is on. */
#include <glib.h>
#include <string.h>
static inline gboolean fake_file_test (const gchar *file, GFileTest test)
{
  return !strcmp (file, "/run/dts25/home/dts25/passthrough") || g_file_test (file, test);
}
#define g_file_test fake_file_test
#include "../gstdtsddp.c"
#include <gst/base/gstbasesink.h>
#include <glib/gstdio.h>

static gboolean fake_plugin = TRUE;
#define gst_plugin_feature_get_plugin(f) ((void) (f), fake_plugin ? (GstPlugin *) gst_object_ref (gst_registry_get ()) : NULL)
#define gst_plugin_get_filename(p) ((void) (p), SINK_PLUGIN)
#include "../lgroute-4.4.c"

/* ---- LG's controls ---- */
static int fake_receiver = 1, fake_earc = 1, fake_writes;
static long fake_output[5] = { 2, 1, 6, 0, 0 };
static GMutex fake_lock;
int lgroute_control_receiver (void) { return g_atomic_int_get (&fake_receiver); }
int lgroute_sound_output (char mode[64]) { (void) mode; return 0; }
int lgroute_core_output (char mode[64]) { strcpy (mode, "passThrough"); return 1; }
int lgroute_control_unmixed_why (char why[LGROUTE_WHY])
{
  g_snprintf (why, LGROUTE_WHY, "Sndout EARC OnOff is %d, not on", fake_earc);
  return fake_earc == 1 ? fake_output[4] == 0 : -1;
}
int lgroute_control_get_output (long output[5])
{
  g_mutex_lock (&fake_lock);
  memcpy (output, fake_output, sizeof fake_output);
  g_mutex_unlock (&fake_lock);
  return 0;
}
int lgroute_control_set_output (const long output[5])
{
  g_mutex_lock (&fake_lock);
  memcpy (fake_output, output, sizeof fake_output);
  fake_writes++;
  g_mutex_unlock (&fake_lock);
  return 0;
}
static void set_output (long st, long ct, long channel, long rate, long mix)
{
  long output[5] = { st, ct, channel, rate, mix };
  lgroute_control_set_output (output);
  fake_writes = 0;
}
static gboolean output_is (long st, long ct, long channel, long rate, long mix)
{
  long output[5], want[5] = { st, ct, channel, rate, mix };
  lgroute_control_get_output (output);
  return !memcmp (output, want, sizeof want);
}

/* ---- LG's sink ---- */
typedef struct { GstBaseSink parent; gboolean pcm, mixer, seamless, playing; guint index; gchar *stream; GstCaps *caps; } FakeSink;
/* TRUE: it connects eARC when LG's sink of a CX does (04.64.00, read in libgstlxaudiosink.so). */
static gboolean sink_connects;
/* eARC connects, and sets of "seamless". */
static gint connects, seamless_sets;
/* How long the next buffer keeps it busy. */
static guint render_time;
static void param (const gchar *name, const gchar *value);
static void fake_connect (void)
{
  g_atomic_int_inc (&connects);
  if (g_file_test (DDP_PARAMS "/quiet", G_FILE_TEST_EXISTS))
    param ("quiet", "2\n");
}
/* FALSE: a CX's sink, which has no pcm-multi-ch. */
static gboolean sink_has_pcm = TRUE;
typedef struct { GstBaseSinkClass parent; } FakeSinkClass;
G_DEFINE_TYPE (FakeSink, fake_sink, GST_TYPE_BASE_SINK)
/* What reached it since the last start: buffers, and events and buffers as text. */
static GPtrArray *sunk;
static GString *seen;
static GMutex sink_lock;
static GstFlowReturn fake_sink_render (GstBaseSink *base, GstBuffer *buffer)
{
  (void) base;
  g_usleep (g_atomic_int_and (&render_time, 0));
  g_mutex_lock (&sink_lock);
  g_ptr_array_add (sunk, gst_buffer_ref (buffer));
  if (!g_str_has_suffix (seen->str, "buffer "))
    g_string_append (seen, "buffer ");
  g_mutex_unlock (&sink_lock);
  return GST_FLOW_OK;
}
/* A stream start with a new ID restarts the open renderer, unless "seamless" is set. Dummy caps are
 * dropped, equal caps ignored, and new ones open another renderer, which a playing sink connects. */
static gboolean fake_sink_model (FakeSink *sink, GstEvent *event)
{
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    const gchar *id;
    gst_event_parse_stream_start (event, &id);
    if (sink->stream && strcmp (sink->stream, id) && !sink->seamless) fake_connect ();
    g_free (sink->stream);
    sink->stream = g_strdup (id);
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps;
    gst_event_parse_caps (event, &caps);
    if (gst_structure_has_field (gst_caps_get_structure (caps, 0), "DUMMY")) return FALSE;
    if (!sink->caps || !gst_caps_is_equal (sink->caps, caps)) {
      gst_caps_replace (&sink->caps, caps);
      if (sink->playing) fake_connect ();
    }
  }
  return TRUE;
}
static GstStateChangeReturn fake_sink_change_state (GstElement *element, GstStateChange change)
{
  FakeSink *sink = (FakeSink *) element;
  if (sink_connects && change == GST_STATE_CHANGE_PAUSED_TO_PLAYING) {
    sink->playing = TRUE;
    fake_connect ();
  } else if (change == GST_STATE_CHANGE_PLAYING_TO_PAUSED) {
    sink->playing = FALSE;
  } else if (change == GST_STATE_CHANGE_READY_TO_NULL) {
    g_clear_pointer (&sink->stream, g_free);
    gst_caps_replace (&sink->caps, NULL);
  }
  return GST_ELEMENT_CLASS (fake_sink_parent_class)->change_state (element, change);
}
static gboolean fake_sink_event (GstBaseSink *base, GstEvent *event)
{
  if (sink_connects && !fake_sink_model ((FakeSink *) base, event)) {
    gst_event_unref (event);
    return TRUE;
  }
  g_mutex_lock (&sink_lock);
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps;
    gst_event_parse_caps (event, &caps);
    g_string_append_printf (seen, "caps:%s%s ", gst_structure_get_string (gst_caps_get_structure (caps, 0), "format"),
        gst_structure_has_field (gst_caps_get_structure (caps, 0), "acmod") ? "/lg" : "");
  } else if (GST_EVENT_TYPE (event) != GST_EVENT_FLUSH_START) {
    g_string_append_printf (seen, "%s ", GST_EVENT_TYPE_NAME (event));
  }
  g_mutex_unlock (&sink_lock);
  return GST_BASE_SINK_CLASS (fake_sink_parent_class)->event (base, event);
}
static void fake_sink_set (GObject *object, guint id, const GValue *value, GParamSpec *spec)
{
  FakeSink *sink = (FakeSink *) object;
  (void) spec;
  if (id == 1) sink->pcm = g_value_get_boolean (value);
  else if (id == 2) sink->index = g_value_get_uint (value);
  else if (id == 4) { sink->seamless = g_value_get_boolean (value); seamless_sets++; }
  else sink->mixer = g_value_get_boolean (value);
}
static void fake_sink_get (GObject *object, guint id, GValue *value, GParamSpec *spec)
{
  FakeSink *sink = (FakeSink *) object;
  (void) spec;
  if (id == 1) g_value_set_boolean (value, sink->pcm);
  else if (id == 2) g_value_set_uint (value, sink->index);
  else if (id == 4) g_value_set_boolean (value, sink->seamless);
  else g_value_set_boolean (value, sink->mixer);
}
static void fake_sink_class_init (FakeSinkClass *klass)
{
  static GstStaticPadTemplate tmpl = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  GObjectClass *object = G_OBJECT_CLASS (klass);
  object->set_property = fake_sink_set;
  object->get_property = fake_sink_get;
  if (sink_has_pcm)
    g_object_class_install_property (object, 1, g_param_spec_boolean ("pcm-multi-ch", "pcm", "pcm", FALSE, G_PARAM_READWRITE));
  g_object_class_install_property (object, 2, g_param_spec_uint ("index", "index", "index", 0, 8, 0, G_PARAM_READWRITE));
  g_object_class_install_property (object, 3, g_param_spec_boolean ("mixer", "mixer", "mixer", FALSE, G_PARAM_READWRITE));
  g_object_class_install_property (object, 4, g_param_spec_boolean ("seamless", "seamless", "seamless", FALSE, G_PARAM_READWRITE));
  GST_ELEMENT_CLASS (klass)->change_state = fake_sink_change_state;
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &tmpl);
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "fake sink", "Sink/Audio", "stands in for LG's", "test");
  GST_BASE_SINK_CLASS (klass)->render = fake_sink_render;
  GST_BASE_SINK_CLASS (klass)->event = fake_sink_event;
}
static void fake_sink_init (FakeSink *self) { gst_base_sink_set_sync (GST_BASE_SINK (self), FALSE); }

/* ---- LG's decoder: every E-AC-3 frame gives a PCM and an ES buffer ---- */
typedef struct {
  GstElement parent;
  GstPad *sinkpad, *srcpad;
  guint index, index_at_ready;
  GAsyncQueue *work;
  GThread *thread;
} FakeDec;
typedef struct { GstElementClass parent; } FakeDecClass;
G_DEFINE_TYPE (FakeDec, fake_dec, GST_TYPE_ELEMENT)
static gsize es_size = DDP_CHUNK;
static gboolean es_off, es_hold, async_dec, dec_fails, dec_refuses;
static GQueue held = G_QUEUE_INIT;  /* ES buffers held back, for release () */
static gint decs_made;
static GstFlowReturn pcm_flow, es_flow;
static FakeDec *last_dec;
static GArray *fed;               /* PTS of the E-AC-3 frames */
static gchar *fed_caps;
static GString *dec_seen;
#define PCM_SIZE 6144
static void fake_dec_output (FakeDec *self, GstClockTime pts)
{
  GstBuffer *pcm = gst_buffer_new_allocate (NULL, PCM_SIZE, NULL), *es = gst_buffer_new_allocate (NULL, es_size, NULL);
  gst_buffer_memset (pcm, 0, 0x11, PCM_SIZE);
  gst_buffer_memset (es, 0, 0xe5, es_size);
  GST_BUFFER_PTS (pcm) = pts;
  GST_BUFFER_PTS (es) = pts;
  GST_MINI_OBJECT_FLAGS (es) |= 0x20000;
  pcm_flow = gst_pad_push (self->srcpad, pcm);
  if (es_off) gst_buffer_unref (es);
  else if (es_hold) g_queue_push_tail (&held, es);
  else es_flow = gst_pad_push (self->srcpad, es);
}
/* The oldest ES buffer held back, out with the PTS LG gave it. */
static void release (GstClockTime pts)
{
  GstBuffer *es = g_queue_pop_head (&held);
  g_assert_nonnull (es);
  GST_BUFFER_PTS (es) = pts;
  g_assert_cmpint (gst_pad_push (last_dec->srcpad, es), ==, GST_FLOW_OK);
}
static gpointer fake_dec_run (gpointer data)
{
  FakeDec *self = data;
  GstBuffer *buffer;
  while ((buffer = g_async_queue_pop (self->work)) != data) {
    g_usleep (20 * G_TIME_SPAN_MILLISECOND);
    fake_dec_output (self, GST_BUFFER_PTS (buffer));
    gst_buffer_unref (buffer);
  }
  return NULL;
}
static GstFlowReturn fake_dec_chain (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  FakeDec *self = (FakeDec *) parent;
  GstClockTime pts = GST_BUFFER_PTS (buffer);
  (void) pad;
  g_assert_cmpint (gst_buffer_get_size (buffer), ==, sizeof eac3_silence);
  g_assert_cmpint (gst_buffer_memcmp (buffer, 0, eac3_silence, sizeof eac3_silence), ==, 0);
  g_assert_cmpint (GST_BUFFER_DURATION (buffer), ==, 32 * GST_MSECOND);
  g_array_append_val (fed, pts);
  g_string_append (dec_seen, GST_BUFFER_IS_DISCONT (buffer) ? "frame! " : "frame ");
  if (dec_refuses) {
    gst_buffer_unref (buffer);
    return GST_FLOW_ERROR;
  }
  if (async_dec) {
    g_async_queue_push (self->work, buffer);
    return GST_FLOW_OK;
  }
  fake_dec_output (self, pts);
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}
/* What a CX's decoder sends, as in a tester's log. */
#define CX_CAPS "audio/x-raw,format=S32LE,layout=interleaved,rate=48000,channels=8,channel-mask=(bitmask)0,acmod=(uint)"
static void lg_caps (int acmod)
{
  GstCaps *caps = gst_caps_from_string ("audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=2");
  gst_caps_set_simple (caps, "acmod", G_TYPE_INT, acmod, NULL);
  gst_pad_push_event (last_dec->srcpad, gst_event_new_caps (caps));
  gst_caps_unref (caps);
}
static gboolean fake_dec_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  if (GST_EVENT_TYPE (event) != GST_EVENT_FLUSH_START)
    g_string_append_printf (dec_seen, "%s ", GST_EVENT_TYPE_NAME (event));
  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return gst_pad_event_default (pad, parent, event);
  GstCaps *caps;
  gst_event_parse_caps (event, &caps);
  g_free (fed_caps);
  fed_caps = gst_caps_to_string (caps);
  gst_event_unref (event);
  if (sink_connects) {
    caps = gst_caps_from_string ("audio/x-raw,format=S8,layout=interleaved,rate=8000,channels=1,DUMMY=1");
    gst_pad_push_event (last_dec->srcpad, gst_event_new_caps (caps));
    gst_caps_unref (caps);
    caps = gst_caps_from_string (CX_CAPS "2");
    gst_pad_push_event (last_dec->srcpad, gst_event_new_caps (caps));
    gst_caps_unref (caps);
    return TRUE;
  }
  lg_caps (1);
  return TRUE;
}
static GstStateChangeReturn fake_dec_change_state (GstElement *element, GstStateChange change)
{
  FakeDec *self = (FakeDec *) element;
  GstStateChangeReturn ret;
  if (change == GST_STATE_CHANGE_NULL_TO_READY) self->index_at_ready = self->index;
  if (change == GST_STATE_CHANGE_READY_TO_PAUSED) {
    if (dec_fails) {
      GST_ELEMENT_ERROR (self, RESOURCE, FAILED, (NULL), ("no ADEC"));
      return GST_STATE_CHANGE_FAILURE;
    }
    self->work = g_async_queue_new ();
    self->thread = g_thread_new ("lxadec", fake_dec_run, self);
  }
  ret = GST_ELEMENT_CLASS (fake_dec_parent_class)->change_state (element, change);
  if (change == GST_STATE_CHANGE_PAUSED_TO_READY && self->thread) {
    g_async_queue_push (self->work, self);
    g_thread_join (self->thread);
    self->thread = NULL;
    g_async_queue_unref (self->work);
  }
  return ret;
}
static void fake_dec_set (GObject *object, guint id, const GValue *value, GParamSpec *spec)
{
  (void) id; (void) spec;
  ((FakeDec *) object)->index = g_value_get_uint (value);
}
static void fake_dec_class_init (FakeDecClass *klass)
{
  static GstStaticPadTemplate sink = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
      GST_STATIC_CAPS ("audio/x-ac3; audio/x-eac3; audio/x-private1-ac3"));
  static GstStaticPadTemplate src = GST_STATIC_PAD_TEMPLATE ("src", GST_PAD_SRC, GST_PAD_ALWAYS,
      GST_STATIC_CAPS ("audio/x-raw, rate = (int) [ 1, 384000 ], channels = (int) [ 1, 8 ]"));
  G_OBJECT_CLASS (klass)->set_property = fake_dec_set;
  g_object_class_install_property (G_OBJECT_CLASS (klass), 1, g_param_spec_uint ("index", "index", "index", 0, 8, 0, G_PARAM_WRITABLE));
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &sink);
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &src);
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "fake decoder", "Codec/Decoder/Audio", "stands in for LG's", "test");
  GST_ELEMENT_CLASS (klass)->change_state = fake_dec_change_state;
}
static void fake_dec_init (FakeDec *self)
{
  self->sinkpad = gst_pad_new_from_template (gst_element_class_get_pad_template (GST_ELEMENT_GET_CLASS (self), "sink"), "sink");
  gst_pad_set_chain_function (self->sinkpad, fake_dec_chain);
  gst_pad_set_event_function (self->sinkpad, fake_dec_event);
  gst_element_add_pad (GST_ELEMENT (self), self->sinkpad);
  self->srcpad = gst_pad_new_from_template (gst_element_class_get_pad_template (GST_ELEMENT_GET_CLASS (self), "src"), "src");
  gst_element_add_pad (GST_ELEMENT (self), self->srcpad);
  decs_made++;
  last_dec = self;
}

/* ---- TrueHD stand-in fallback decoder ---- */
typedef struct { GstElement parent; GstPad *sinkpad, *srcpad; } FakeThdDec;
typedef struct { GstElementClass parent; } FakeThdDecClass;
G_DEFINE_TYPE (FakeThdDec, fake_thd_dec, GST_TYPE_ELEMENT)
static guint thd_fallback_bufs;

static GstFlowReturn fake_thd_dec_chain (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  (void) pad; (void) parent;
  thd_fallback_bufs++;
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}
static gboolean fake_thd_dec_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  FakeThdDec *self = (FakeThdDec *) parent;
  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return gst_pad_event_default (pad, parent, event);
  GstCaps *caps = gst_caps_from_string ("audio/x-raw,format=S16LE,layout=interleaved,rate=48000,channels=2");
  gst_event_unref (event);
  gboolean ret = gst_pad_push_event (self->srcpad, gst_event_new_caps (caps));
  gst_caps_unref (caps);
  return ret;
}
static void fake_thd_dec_class_init (FakeThdDecClass *klass)
{
  static GstStaticPadTemplate sink_t = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
      GST_STATIC_CAPS ("audio/x-true-hd"));
  static GstStaticPadTemplate src_t = GST_STATIC_PAD_TEMPLATE ("src", GST_PAD_SRC, GST_PAD_ALWAYS,
      GST_STATIC_CAPS ("audio/x-raw"));
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &sink_t);
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &src_t);
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "fake truehddec",
      "Codec/Decoder/Audio", "stands in for C1 truehddec", "test");
}
static void fake_thd_dec_init (FakeThdDec *self)
{
  self->sinkpad = gst_pad_new_from_template (
      gst_element_class_get_pad_template (GST_ELEMENT_GET_CLASS (self), "sink"), "sink");
  gst_pad_set_chain_function (self->sinkpad, fake_thd_dec_chain);
  gst_pad_set_event_function (self->sinkpad, fake_thd_dec_event);
  gst_element_add_pad (GST_ELEMENT (self), self->sinkpad);
  self->srcpad = gst_pad_new_from_template (
      gst_element_class_get_pad_template (GST_ELEMENT_GET_CLASS (self), "src"), "src");
  gst_element_add_pad (GST_ELEMENT (self), self->srcpad);
}

/* ---- the player ---- */
static guint8 *dts, *ref, *hbr_ref;
static gsize frame_at[4];          /* the three frames of dts */
static GstElement *player, *sink;
static GstDtsDdp *bin;
static GstPad *input;

static void marker (const gchar *text)
{
  if (text) g_assert_true (g_file_set_contents (DDP_MARKER, text, -1, NULL));
  else g_unlink (DDP_MARKER);
}
static void push_event (GstEvent *event) { gst_pad_push_event (input, event); }
static void begin (const gchar *stream)
{
  GstSegment segment;
  GstCaps *caps = gst_caps_from_string ("audio/x-dts,framed=true,rate=48000,channels=6");
  push_event (gst_event_new_stream_start (stream));
  push_event (gst_event_new_caps (caps));
  gst_caps_unref (caps);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  push_event (gst_event_new_segment (&segment));
}
static void start_state (GstState state)
{
  g_unlink (ROUTE_LOG);
  g_string_set_size (seen, 0);
  g_string_set_size (dec_seen, 0);
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  decs_made = 0;
  player = gst_pipeline_new ("player");
  g_object_set (player, "auto-flush-bus", FALSE, NULL);
  bin = (GstDtsDdp *) gst_element_factory_make ("dtsddp", NULL);
  /* Core bursts instead of PCM when dtsdec plays, as on a TV with Pass Through. */
  g_object_set (bin->dtsdec, "passthrough", 2, NULL);
  sink = gst_element_factory_make ("audiosink", NULL);
  gst_bin_add_many (GST_BIN (player), GST_ELEMENT (bin), sink, NULL);
  g_assert_true (gst_element_link (GST_ELEMENT (bin), sink));
  input = gst_pad_new ("src", GST_PAD_SRC);
  gst_pad_set_active (input, TRUE);
  g_assert_cmpint (gst_pad_link (input, bin->sinkpad), ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_element_set_state (player, state), ==, GST_STATE_CHANGE_ASYNC);
}
static void start (const gchar *mode)
{
  marker (mode);
  start_state (GST_STATE_PLAYING);
  begin ("a");
}
static void start_truehd (const gchar *mode)
{
  GstSegment segment;
  GstCaps *caps = gst_caps_from_string ("audio/x-true-hd,framed=true,rate=48000,channels=6");
  marker (mode);
  g_unlink (ROUTE_LOG);
  g_string_set_size (seen, 0);
  g_string_set_size (dec_seen, 0);
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  decs_made = 0;
  thd_fallback_bufs = 0;
  player = gst_pipeline_new ("player");
  g_object_set (player, "auto-flush-bus", FALSE, NULL);
  bin = (GstDtsDdp *) gst_element_factory_make ("truehdddp", NULL);
  g_assert_nonnull (bin);
  sink = gst_element_factory_make ("audiosink", NULL);
  gst_bin_add_many (GST_BIN (player), GST_ELEMENT (bin), sink, NULL);
  g_assert_true (gst_element_link (GST_ELEMENT (bin), sink));
  input = gst_pad_new ("src", GST_PAD_SRC);
  gst_pad_set_active (input, TRUE);
  g_assert_cmpint (gst_pad_link (input, bin->sinkpad), ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), ==, GST_STATE_CHANGE_ASYNC);
  push_event (gst_event_new_stream_start ("t"));
  push_event (gst_event_new_caps (caps));
  gst_caps_unref (caps);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  push_event (gst_event_new_segment (&segment));
}
/* Nothing may have reached the application as an error. */
static void stop (void)
{
  GstBus *bus = gst_element_get_bus (player);
  GstMessage *message;
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_NULL), ==, GST_STATE_CHANGE_SUCCESS);
  g_assert_null (bin->conv);
  g_assert_null (bin->adec);
  g_assert_cmpint (bin->lease_fd, ==, -1);
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 0);
  while ((message = gst_bus_pop (bus))) {
    g_assert_cmpint (GST_MESSAGE_TYPE (message), !=, GST_MESSAGE_ERROR);
    gst_message_unref (message);
  }
  gst_object_unref (bus);
  gst_pad_set_active (input, FALSE);
  gst_object_unref (input);
  gst_object_unref (player);
}
/* A track switch: the decoder goes, LG's sink plays on. */
static void end_track (void)
{
  gst_element_set_locked_state (GST_ELEMENT (bin), TRUE);
  g_assert_cmpint (gst_element_set_state (GST_ELEMENT (bin), GST_STATE_NULL), ==, GST_STATE_CHANGE_SUCCESS);
  g_assert_cmpint (GST_STATE (sink), ==, GST_STATE_PLAYING);
  g_assert_null (bin->conv);
}
static GstFlowReturn push_data (const guint8 *data, gsize size, GstClockTime pts, gboolean discont)
{
  GstBuffer *buffer = gst_buffer_new_wrapped (g_memdup (data, size), size);
  GST_BUFFER_PTS (buffer) = pts;
  if (discont) GST_MINI_OBJECT_FLAGS (buffer) |= GST_BUFFER_FLAG_DISCONT;
  return gst_pad_push (input, buffer);
}
static GstFlowReturn push (int frame, GstClockTime pts)
{
  return push_data (dts + frame_at[frame], frame_at[frame + 1] - frame_at[frame], pts, FALSE);
}
#define FRAME_TIME (32 * GST_MSECOND / 3)
/* The first buffer that reaches the sink prerolls it, and another thread then takes the player
 * to PLAYING. A flush before that is done leaves the sink in PAUSED for good, so wait for it. */
static void settle (void)
{
  if (GST_STATE (sink) == GST_STATE_PLAYING)
    g_assert_cmpint (gst_element_get_state (player, NULL, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
}
/* One group of the three sample frames. */
static void push_group (GstClockTime pts)
{
  for (int i = 0; i < 3; i++)
    g_assert_cmpint (push (i, pts + i * FRAME_TIME), ==, GST_FLOW_OK);
  settle ();
}
static GstBuffer *nth (guint n, gboolean es)
{
  for (guint i = 0; i < sunk->len; i++) {
    GstBuffer *buffer = g_ptr_array_index (sunk, i);
    if (!!(GST_MINI_OBJECT_FLAGS (buffer) & 0x20000) == es && !n--)
      return buffer;
  }
  return NULL;
}
static guint count (gboolean es)
{
  guint n = 0;
  while (nth (n, es)) n++;
  return n;
}
static gboolean holds (GstBuffer *buffer, const guint8 *data, gsize size)
{
  g_assert_nonnull (buffer);
  return gst_buffer_get_size (buffer) == size && !gst_buffer_memcmp (buffer, 0, data, size);
}
static gboolean all (GstBuffer *buffer, guint8 byte)
{
  GstMapInfo map;
  gboolean same = TRUE;
  g_assert_nonnull (buffer);
  gst_buffer_map (buffer, &map, GST_MAP_READ);
  for (gsize i = 0; i < map.size; i++) same = same && map.data[i] == byte;
  gst_buffer_unmap (buffer, &map);
  return same;
}
static gchar *route_log (void)
{
  gchar *text = NULL;
  return g_file_get_contents (ROUTE_LOG, &text, NULL, NULL) ? text : g_strdup ("");
}
static guint logged (const gchar *line)
{
  gchar *text = route_log (), *at = text;
  guint n = 0;
  while ((at = strstr (at, line))) { n++; at++; }
  g_free (text);
  return n;
}
/* The stream plays through dtsdec: no DDP chain was made, and core bursts come out. */
static void assert_dtsdec (const gchar *why)
{
  for (int i = 0; i < 3; i++) push (i, i * FRAME_TIME);
  g_assert_cmpint (decs_made, ==, 0);
  g_assert_null (bin->conv);
  g_assert_cmpint (count (TRUE), ==, 0);
  GstPad *target = gst_ghost_pad_get_target (GST_GHOST_PAD (bin->sinkpad));
  g_assert_true (GST_PAD_PARENT (target) == bin->dtsdec);
  gst_object_unref (target);
  gchar *line = g_strdup_printf ("ddp: not used: %s\n", why);
  if (logged (line) != 1) {
    gchar *text = route_log ();
    g_error ("no '%s' in:\n%s", line, text);
  }
  g_free (line);
}
static const guint8 core_head[4] = { 0x72, 0xf8, 0x1f, 0x4e };
static const guint8 zero_burst[DDP_BURST];
/* Group k of a run whose bursts tell the groups apart: slot k % 4 - 1 holds a 1024-sample
 * frame, so it is a zero burst. */
static void push_marked (int k, GstClockTime pts)
{
  for (int i = 0; i < 3; i++) {
    if (i != k % 4 - 1) {
      push (i, pts + i * FRAME_TIME);
      continue;
    }
    guint8 *odd = g_memdup (dts + frame_at[i], frame_at[i + 1] - frame_at[i]);
    odd[5] = (odd[5] & 3) | 31 << 2;
    push_data (odd, frame_at[i + 1] - frame_at[i], pts + i * FRAME_TIME, FALSE);
    g_free (odd);
  }
}
static gboolean is_marked (GstBuffer *es, int k)
{
  for (int i = 0; i < 3; i++)
    if (gst_buffer_memcmp (es, i * DDP_BURST, i == k % 4 - 1 ? zero_burst : ref + i * DDP_BURST, DDP_BURST))
      return FALSE;
  return gst_buffer_get_size (es) == DDP_CHUNK;
}
/* dts's first frame grown to 9000 bytes by its extension. */
static void make_big (guint8 *big)
{
  guint ext = 9000 - 2012;
  memcpy (big, dts, frame_at[1]);
  guint64 v = 0;
  for (int i = 4; i < 10; i++) v = v << 8 | big[2012 + i];
  g_assert_false (v & (guint64) 1 << 37);
  v = (v & ~((guint64) 0xffff << 13)) | (guint64) (ext - 1) << 13;
  for (int i = 9; i >= 4; i--, v >>= 8) big[2012 + i] = v;
  memset (big + frame_at[1], 0x55, 9000 - frame_at[1]);
  g_assert_cmpint (dts_frame_size (big, 9000), ==, 9000);
}
/* The burst at offset at holds frame's core alone, headed as head's. */
static void assert_core (GstBuffer *es, gsize at, const guint8 *frame, gsize size, const guint8 *head, gsize burst)
{
  static const guint8 core_length[2] = { 2012 >> 8, 2012 & 0xff };
  guint8 *zeros = g_malloc0 (burst);
  g_assert_nonnull (es);
  g_assert_cmpint (dts_core_size (frame, (gint) size), ==, 2012);
  g_assert_cmpint (gst_buffer_memcmp (es, at, head, 6), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, at + DTS_HD_LEN_OFFSET, core_length, 2), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, at + 20, frame, 2012), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, at + 20 + 2012, zeros, burst - 20 - 2012), ==, 0);
  g_free (zeros);
}

