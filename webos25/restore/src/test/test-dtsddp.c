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
int lgroute_core_output (char mode[64]) { (void) mode; return 0; }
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
typedef struct { GstBaseSink parent; gboolean pcm, mixer; guint index; } FakeSink;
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
  g_mutex_lock (&sink_lock);
  g_ptr_array_add (sunk, gst_buffer_ref (buffer));
  if (!g_str_has_suffix (seen->str, "buffer "))
    g_string_append (seen, "buffer ");
  g_mutex_unlock (&sink_lock);
  return GST_FLOW_OK;
}
static gboolean fake_sink_event (GstBaseSink *base, GstEvent *event)
{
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
  else sink->mixer = g_value_get_boolean (value);
}
static void fake_sink_get (GObject *object, guint id, GValue *value, GParamSpec *spec)
{
  FakeSink *sink = (FakeSink *) object;
  (void) spec;
  if (id == 1) g_value_set_boolean (value, sink->pcm);
  else if (id == 2) g_value_set_uint (value, sink->index);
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
/* One group of the three sample frames. */
static void push_group (GstClockTime pts)
{
  for (int i = 0; i < 3; i++)
    g_assert_cmpint (push (i, pts + i * FRAME_TIME), ==, GST_FLOW_OK);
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

static void test_gates (void)
{
  guint8 other[8192];
  gsize size = frame_at[1];
  GstBuffer *buffer;

  /* Every other gate open, the marker is what decides. */
  start (NULL); assert_dtsdec ("no test marker");
  buffer = nth (0, FALSE);
  g_assert_cmpint (gst_buffer_get_size (buffer), ==, 2048);
  g_assert_cmpint (gst_buffer_memcmp (buffer, 0, core_head, 4), ==, 0);
  /* The old PCM route is withdrawn: one line, no lease, no carrier. */
  g_assert_cmpint (logged ("not armed: PCM route withdrawn\n"), ==, 1);
  g_assert_cmpint (fake_writes, ==, 0);
  stop ();
  start ("3"); assert_dtsdec ("no test marker"); stop ();
  fake_receiver = 0;
  start ("2"); assert_dtsdec ("sound output is not an eARC receiver in Pass Through"); stop ();
  fake_receiver = 1;
  g_unlink (DDP_OK);
  start ("2"); assert_dtsdec ("LG's audio libraries are not the analysed builds"); stop ();
  g_assert_true (g_file_set_contents (DDP_OK, "", 0, NULL));
  fake_decode = 1;
  start ("2"); assert_dtsdec ("DTS is set to decode"); stop ();
  fake_decode = 0;
  fake_earc = 0;
  start ("2"); assert_dtsdec ("Sndout EARC OnOff is 0, not on"); stop ();
  fake_earc = 1;

  /* LG's sink: absent, another build, an AMIXER, another index, PCM bypass on. */
  g_unlink (LGROUTE_SINK_OK);
  start ("2"); assert_dtsdec ("no LG sink");
  g_assert_cmpint (logged ("ddp: not armed: 0 verified LG sinks in the pipeline (1 audiosink elements;"), ==, 1);
  stop ();
  g_assert_true (g_file_set_contents (LGROUTE_SINK_OK, "", 0, NULL));
  start ("2"); g_object_set (sink, "mixer", TRUE, NULL); assert_dtsdec ("LG's sink is AMIXER0"); stop ();
  start ("2"); g_object_set (sink, "index", 2, NULL); assert_dtsdec ("LG's sink is ADEC2"); stop ();
  start ("2"); g_object_set (sink, "pcm-multi-ch", TRUE, NULL); assert_dtsdec ("LG's sink is ADEC0 with PCM bypass"); stop ();

  /* The first frame: no extension, 1024 samples, 44.1 kHz, cut short. */
#define NOT_HD "not a 48 kHz DTS-HD frame with a 512-sample core"
  start ("2"); push_data (dts, 2012, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  memcpy (other, dts, size); memset (other + 2012, 0, size - 2012);
  start ("2"); push_data (other, size, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  memcpy (other, dts, size); other[5] = (other[5] & 3) | 31 << 2;
  start ("2"); push_data (other, size, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  memcpy (other, dts, size); other[8] = (other[8] & 0xc3) | 8 << 2;
  start ("2"); push_data (other, size, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  start ("2"); push_data (dts, size - 1, 0, TRUE); assert_dtsdec (NOT_HD); stop ();
  /* A stray extension before the first core is waited out, at most 8 of them. */
  start ("2");
  push_data (dts + 2012, size - 2012, 0, TRUE);
  g_assert_false (bin->decided);
  push_group (0);
  g_assert_nonnull (bin->conv);
  stop ();
  start ("2");
  for (int i = 0; i < 9; i++) push_data (dts + 2012, size - 2012, 0, FALSE);
  assert_dtsdec (NOT_HD);
  stop ();

  /* LG's decoder does not start: its error stays in the bin, the eARC word goes back. */
  set_output (2, 1, 6, 0, 0);
  dec_fails = TRUE;
  start ("2");
  push_group (0);
  g_assert_cmpint (decs_made, ==, 1);
  g_assert_null (bin->conv);
  g_assert_cmpint (logged ("ddp: not used: LG's E-AC-3 decoder did not start\n"), ==, 1);
  g_assert_cmpint (gst_buffer_memcmp (nth (0, FALSE), 0, core_head, 4), ==, 0);
  g_assert_true (output_is (2, 1, 6, 0, 0));
  stop ();
  dec_fails = FALSE;
  g_print ("ok   dtsddp: every closed gate leaves dtsdec, the PCM route never arms\n");
}

static void test_swap (void)
{
  static const guint8 zeros[2 * DDP_BURST];
  guint8 *big = g_malloc0 (9000);
  GstBuffer *es;

  /* Three frames make one E-AC-3 frame and, byte for byte, ffmpeg's three bursts. */
  set_output (2, 5, 0, 0, 0);
  start ("2");
  g_object_set (sink, "index", 1, NULL);
  push (0, 0); push (1, FRAME_TIME);
  g_assert_cmpint (fed->len, ==, 0);
  push (2, 2 * FRAME_TIME);
  g_assert_cmpint (fed->len, ==, 1);
  g_assert_cmpint (last_dec->index_at_ready, ==, 1);
  g_assert_cmpstr (fed_caps, ==, "audio/x-eac3, framed=(boolean)true, parsed=(boolean)true, rate=(int)48000, channels=(int)2");
  g_assert_cmpint (sunk->len, ==, 2);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  g_assert_true (all (nth (0, FALSE), 0x11));
  g_assert_cmpint (gst_buffer_get_size (nth (0, FALSE)), ==, PCM_SIZE);
  /* From here the sink only sees LG's own word and no bypass. */
  g_assert_cmpint (fake_writes, ==, 0);
  gboolean pcm;
  g_object_get (sink, "pcm-multi-ch", &pcm, NULL);
  g_assert_false (pcm);

  /* A frame that is not 512 samples at 48 kHz leaves its slot silent. */
  push (0, 64 * GST_MSECOND);
  memcpy (big, dts, frame_at[1]);
  big[5] = (big[5] & 3) | 31 << 2;
  push_data (big, frame_at[1], 64 * GST_MSECOND + FRAME_TIME, FALSE);
  push (2, 64 * GST_MSECOND + 2 * FRAME_TIME);
  es = nth (1, TRUE);
  g_assert_cmpint (gst_buffer_memcmp (es, 0, ref, DDP_BURST), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_BURST, zeros, DDP_BURST), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, 2 * DDP_BURST, ref + 2 * DDP_BURST, DDP_BURST), ==, 0);
  g_assert_cmpint (bin->bad, ==, 1);
  /* So does a core longer than any at 48 kHz, which the muxer would pack. */
  push (0, 96 * GST_MSECOND);
  memcpy (big, dts, frame_at[1]);
  big[5] = (big[5] & 0xfc) | (2999 >> 12);
  big[6] = 2999 >> 4;
  big[7] = (big[7] & 0x0f) | (2999 & 15) << 4;
  memset (big + frame_at[1], 0, 9000 - frame_at[1]);
  g_assert_cmpint (dts_core_size (big, 9000), ==, 3000);
  push_data (big, 3000, GST_CLOCK_TIME_NONE, FALSE);
  push (2, GST_CLOCK_TIME_NONE);
  g_assert_cmpint (gst_buffer_memcmp (nth (2, TRUE), DDP_BURST, zeros, DDP_BURST), ==, 0);
  g_assert_cmpint (bin->bad, ==, 2);

  /* EOS: the partial group is padded, its frame sent, then EOS. */
  push (0, 128 * GST_MSECOND);
  g_assert_cmpint (fed->len, ==, 3);
  push_event (gst_event_new_eos ());
  g_assert_cmpint (fed->len, ==, 4);
  es = nth (3, TRUE);
  g_assert_cmpint (gst_buffer_memcmp (es, 0, ref, DDP_BURST), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_BURST, zeros, 2 * DDP_BURST), ==, 0);
  g_assert_true (g_str_has_suffix (seen->str, "buffer eos "));
  stop ();

  /* A frame too large for its burst goes as its core, and so does the rest of the track,
   * seeks included. A new stream is DTS-HD again. */
  make_big (big);
  start ("2");
  push (0, 0);
  push_data (big, 9000, FRAME_TIME, FALSE);
  push (2, 2 * FRAME_TIME);
  push_group (32 * GST_MSECOND);
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  push_event (gst_event_new_segment (&segment));
  push_group (10 * GST_SECOND);
  es = nth (0, TRUE);
  g_assert_cmpint (gst_buffer_memcmp (es, 0, ref, DDP_BURST), ==, 0);
  assert_core (es, DDP_BURST, big, 9000, ref, DDP_BURST);
  assert_core (es, 2 * DDP_BURST, dts + frame_at[2], frame_at[3] - frame_at[2], ref, DDP_BURST);
  for (int k = 1; k < 3; k++)
    for (int i = 0; i < 3; i++)
      assert_core (nth (k, TRUE), i * DDP_BURST, dts + frame_at[i], frame_at[i + 1] - frame_at[i], ref, DDP_BURST);
  g_assert_cmpint (bin->core_only, ==, 8);
  g_assert_cmpint (logged ("ddp: a DTS-HD frame does not fit its burst, the rest of this track goes as its core\n"), ==, 1);
  begin ("b");
  push_group (11 * GST_SECOND);
  g_assert_true (holds (nth (3, TRUE), ref, DDP_CHUNK));
  g_assert_cmpint (bin->core_only, ==, 8);
  stop ();

  /* Mode 1 runs the same chain and changes nothing. */
  start ("1");
  for (int i = 0; i < 4; i++) push_group (i * 32 * GST_MSECOND);
  g_assert_cmpint (count (TRUE), ==, 4);
  for (int i = 0; i < 4; i++) {
    g_assert_true (all (nth (i, TRUE), 0xe5));
    g_assert_true (all (nth (i, FALSE), 0x11));
  }
  g_assert_cmpint (logged ("ddp: ES buffer, 24576 bytes, e5e5e5e5e5e5e5e5, pts 0:00:00."), ==, 3);
  stop ();
  es_size = 6144;
  start ("1");
  push_group (0); push_group (32 * GST_MSECOND);
  g_assert_cmpint (count (TRUE), ==, 2);
  g_assert_true (all (nth (1, TRUE), 0xe5));
  g_assert_true (bin->armed);
  stop ();
  es_size = DDP_CHUNK;
  g_free (big);
  g_print ("ok   dtsddp: bursts as ffmpeg's, silent slot, EOS padding, core for the rest of the track, mode 1 untouched\n");
}

static void test_timeline (void)
{
#define AT(i) g_array_index (fed, GstClockTime, i)
  set_output (2, 5, 0, 0, 0);
  /* Millisecond PTS (Matroska) do not bend the 32 ms steps. */
  start ("2");
  for (int i = 0; i < 12; i++) push (i % 3, 5 * GST_SECOND + (i * FRAME_TIME + GST_MSECOND / 2) / GST_MSECOND * GST_MSECOND);
  g_assert_cmpint (fed->len, ==, 4);
  for (int i = 0; i < 4; i++) g_assert_cmpint (AT (i), ==, 5 * GST_SECOND + i * 32 * GST_MSECOND);
  for (int i = 0; i < 4; i++) g_assert_true (holds (nth (i, TRUE), ref, DDP_CHUNK));
  /* No PTS: the line goes on. 90 ms off: it does not bend. 110 ms off: padded, new line. */
  push (0, GST_CLOCK_TIME_NONE); push (1, GST_CLOCK_TIME_NONE); push (2, GST_CLOCK_TIME_NONE);
  g_assert_cmpint (AT (4), ==, 5128 * GST_MSECOND);
  push_group (5160 * GST_MSECOND + 90 * GST_MSECOND);
  g_assert_cmpint (AT (5), ==, 5160 * GST_MSECOND);
  push (0, 5192 * GST_MSECOND);
  push_group (5192 * GST_MSECOND + FRAME_TIME + 110 * GST_MSECOND);
  g_assert_cmpint (fed->len, ==, 8);
  g_assert_cmpint (AT (6), ==, 5192 * GST_MSECOND);
  g_assert_cmpint (AT (7), ==, 5192 * GST_MSECOND + FRAME_TIME + 110 * GST_MSECOND);
  g_assert_cmpint (gst_buffer_memcmp (nth (6, TRUE), 0, ref, DDP_BURST), ==, 0);
  g_assert_true (holds (nth (7, TRUE), ref, DDP_CHUNK));
  /* A discontinuity takes the source's PTS however near. */
  push_data (dts, frame_at[1], 5350 * GST_MSECOND, TRUE);
  push (1, 5350 * GST_MSECOND + FRAME_TIME); push (2, 5350 * GST_MSECOND + 2 * FRAME_TIME);
  g_assert_cmpint (AT (8), ==, 5350 * GST_MSECOND);
  g_assert_true (g_str_has_suffix (dec_seen->str, "frame! frame frame frame frame frame frame frame! frame! "));
  stop ();

  /* Frames in pieces, with junk before them. */
  start ("2");
  push_group (0);
  guint8 junk[100] = { 0 };
  push_data (junk, sizeof junk, 32 * GST_MSECOND, FALSE);
  for (gsize at = 0; at < frame_at[3]; at += 1000)
    push_data (dts + at, MIN (1000, frame_at[3] - at), GST_CLOCK_TIME_NONE, FALSE);
  g_assert_cmpint (fed->len, ==, 2);
  g_assert_true (holds (nth (1, TRUE), ref, DDP_CHUNK));
  stop ();

  /* LG's ES buffers take the bursts in order. LG can repeat a PTS: a tester's C1 gave the
   * third buffer the second one's (41.749 s twice). Each still gets its own group. */
#define G(k) (41717 * GST_MSECOND + (k) * DDP_GROUP)
  start ("2");
  es_hold = TRUE;
  for (int k = 0; k < 14; k++) push_marked (k, G (k));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 14);
  static const int lg[] = { 0, 1, 1, 3, 3, 5 };
  for (int k = 0; k < 6; k++) {
    g_mutex_lock (&bin->lock);
    bin->stats_at -= k == 5 ? 10 * G_TIME_SPAN_SECOND : 0;
    g_mutex_unlock (&bin->lock);
    release (G (lg[k]));
  }
  for (int k = 0; k < 6; k++) g_assert_true (is_marked (nth (k, TRUE), k));
  g_assert_cmpint (logged ("6 ES buffers (6 swapped, 0 zeroed, 0 dropped, 2 with a repeated PTS), 14 PCM; "
      "8 queued, 0 skipped by LG, 0 lost\n"), ==, 1);
  /* LG skipped frame 7: its bursts go, and frame 8's buffer takes frame 8's. */
  gst_buffer_unref (g_queue_pop_nth (&held, 1));
  release (G (6)); release (G (8)); release (G (9));
  g_assert_true (is_marked (nth (6, TRUE), 6));
  g_assert_true (is_marked (nth (7, TRUE), 8));
  g_assert_true (is_marked (nth (8, TRUE), 9));
  g_assert_cmpint (bin->skipped, ==, 1);
  /* Three groups behind (three misses in a row) still takes the head. Four is silence, which
   * leaves the queue and is logged once. 10 ms late is still the same group. */
  release (G (10) - 3 * DDP_GROUP);
  g_assert_true (is_marked (nth (9, TRUE), 10));
  release (G (11) - 4 * DDP_GROUP);
  g_assert_true (all (nth (10, TRUE), 0));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 3);
  g_assert_cmpint (logged ("ddp: no bursts for the ES buffer at 0:00:41.941000000 (3 queued, the first at 0:00:42.069000000)\n"), ==, 1);
  release (G (11) + 10 * GST_MSECOND);
  g_assert_true (is_marked (nth (11, TRUE), 11));
  /* Far after every queued group: LG skipped them all. */
  release (G (13) + GST_SECOND);
  g_assert_true (all (nth (12, TRUE), 0));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 0);
  g_assert_cmpint (bin->skipped, ==, 3);
  g_assert_cmpint (bin->zeroed, ==, 2);
  g_assert_cmpint (logged ("no bursts for the ES buffer"), ==, 1);
  g_assert_true (g_queue_is_empty (&held));
  es_hold = FALSE;
  /* The decoder gives no ES at all: the queue stays bounded. */
  es_off = TRUE;
  for (int i = 0; i < 200; i++) push_group (G (14 + i));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, DDP_MAX_QUEUE);
  g_assert_cmpint (bin->overflow, ==, 200 - DDP_MAX_QUEUE);
  es_off = FALSE;
  stop ();

  /* A seek clears the queue, the partial group and the line, and the flush goes through. */
  start ("2");
  push_group (0);
  es_off = TRUE;
  push_group (32 * GST_MSECOND);
  es_off = FALSE;
  push (0, 64 * GST_MSECOND); push (1, 64 * GST_MSECOND + FRAME_TIME);
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 1);
  push_event (gst_event_new_flush_start ());
  g_assert_true (GST_PAD_IS_FLUSHING (last_dec->sinkpad));
  push_event (gst_event_new_flush_stop (TRUE));
  g_assert_cmpint (g_queue_get_length (&bin->chunks), ==, 0);
  g_assert_false (GST_CLOCK_TIME_IS_VALID (((GstDts2Eac3 *) bin->conv)->next_pts));
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  segment.start = segment.time = segment.position = 40 * GST_SECOND;
  push_event (gst_event_new_segment (&segment));
  push_event (gst_event_new_tag (gst_tag_list_new (GST_TAG_LANGUAGE_CODE, "en", NULL)));
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  push_group (40 * GST_SECOND);
  g_assert_cmpint (fed->len, ==, 1);
  g_assert_cmpint (AT (0), ==, 40 * GST_SECOND);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  g_assert_true (g_str_has_suffix (dec_seen->str, "flush-stop segment tag frame! "));
  g_assert_true (g_str_has_suffix (seen->str, "flush-stop segment tag buffer "));
  /* A short seek too, though it lands less than 100 ms off the old line. */
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  push_event (gst_event_new_segment (&segment));
  push_group (40 * GST_SECOND + 100 * GST_MSECOND);
  g_assert_cmpint (AT (1), ==, 40 * GST_SECOND + 100 * GST_MSECOND);
  g_assert_true (holds (nth (1, TRUE), ref, DDP_CHUNK));
  stop ();
  g_print ("ok   dtsddp: 32 ms steps, resync, pairing in order, bounded queue, seek\n");
}

static void assert_segment (GstPad *pad, GstClockTime start)
{
  GstEvent *event = gst_pad_get_sticky_event (pad, GST_EVENT_SEGMENT, 0);
  const GstSegment *segment;
  g_assert_nonnull (event);
  gst_event_parse_segment (event, &segment);
  g_assert_cmpint (segment->start, ==, start);
  gst_event_unref (event);
}

static void test_fall_back (void)
{
  GstBuffer *buffer;
  GstSegment segment;

  /* LG's decoder sees one clean start, and so does the sink behind it. */
  set_output (2, 1, 6, 0, 0);
  start ("2");
  push_event (gst_event_new_tag (gst_tag_list_new (GST_TAG_LANGUAGE_CODE, "en", NULL)));
  push_group (0);
  g_assert_cmpstr (dec_seen->str, ==, "stream-start caps segment tag frame! ");
  g_assert_cmpstr (seen->str, ==, "stream-start caps:S16LE/lg segment tag buffer ");
  stop ();

  /* A wrong ES size after a seek: the buffers are dropped, and the next DTS buffer is
   * dtsdec's, which gets caps and the segment of that seek and sends the core with caps of
   * its own. The sink already holds that very segment event and is not sent it again. */
  set_output (2, 1, 6, 0, 0);
  start ("2");
  push_group (0);
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  gst_segment_init (&segment, GST_FORMAT_TIME);
  segment.start = segment.time = segment.position = 40 * GST_SECOND;
  push_event (gst_event_new_segment (&segment));
  es_size = 20160;
  g_ptr_array_set_size (sunk, 0);
  g_array_set_size (fed, 0);
  push_group (40 * GST_SECOND);
  g_assert_true (bin->armed);
  g_assert_cmpint (count (TRUE), ==, 0);
  g_assert_cmpint (count (FALSE), ==, 1);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  GstElement *adec = bin->adec;
  g_string_set_size (seen, 0);
  g_ptr_array_set_size (sunk, 0);
  push_group (40 * GST_SECOND + 32 * GST_MSECOND);
  g_assert_false (bin->armed);
  g_assert_cmpint (fed->len, ==, 1);
  g_assert_cmpint (logged ("ddp: failed: LG's ES buffer is 20160 bytes, not 24576\n"), ==, 1);
  g_assert_cmpint (logged ("ddp: dtsdec takes over: LG's ES buffer is not 24576 bytes\n"), ==, 1);
  g_assert_true (output_is (2, 1, 6, 0, 0));
  g_assert_cmpstr (seen->str, ==, "caps:S16LE buffer ");
  assert_segment (GST_AUDIO_DECODER_SINK_PAD (bin->dtsdec), 40 * GST_SECOND);
  assert_segment (GST_BASE_SINK_PAD (sink), 40 * GST_SECOND);
  GstCaps *caps = gst_pad_get_current_caps (GST_AUDIO_DECODER_SINK_PAD (bin->dtsdec));
  g_assert_cmpstr (gst_structure_get_name (gst_caps_get_structure (caps, 0)), ==, "audio/x-dts");
  gst_caps_unref (caps);
  g_assert_cmpint (count (TRUE), ==, 0);
  g_assert_cmpint (count (FALSE), ==, 3);
  for (int i = 0; i < 3; i++) {
    buffer = nth (i, FALSE);
    g_assert_cmpint (gst_buffer_get_size (buffer), ==, 2048);
    g_assert_cmpint (gst_buffer_memcmp (buffer, 0, core_head, 4), ==, 0);
    g_assert_cmpint (GST_BUFFER_PTS (buffer), >=, 40 * GST_SECOND + 32 * GST_MSECOND + i * FRAME_TIME - GST_MSECOND);
  }
  /* Parked: kept alive for its hardware, locked, and off the stream. Its late buffers stay
   * in the bin, are no flow error to it, and it can neither write the eARC word nor end
   * playback with an error (stop() checks the bus). */
  g_assert_true (bin->adec == adec);
  g_assert_cmpint (GST_STATE (adec), ==, GST_STATE_PLAYING);
  g_assert_true (gst_element_is_locked_state (adec));
  fake_writes = 0;
  bin->wrote_at -= G_TIME_SPAN_SECOND;
  fake_dec_output ((FakeDec *) adec, 32 * GST_MSECOND);
  g_assert_cmpint (pcm_flow, ==, GST_FLOW_OK);
  g_assert_cmpint (es_flow, ==, GST_FLOW_OK);
  g_assert_cmpint (count (FALSE), ==, 3);
  g_assert_cmpint (count (TRUE), ==, 0);
  g_assert_cmpint (fake_writes, ==, 0);
  GST_ELEMENT_ERROR (adec, STREAM, DECODE, (NULL), ("late"));
  /* A child of LG's decoder would be caught the same way. */
  GstElement *inner = gst_element_factory_make ("dts2eac3", NULL);
  gst_object_set_parent (GST_OBJECT (inner), GST_OBJECT (adec));
  gst_element_set_bus (inner, GST_ELEMENT_BUS (adec));
  GST_ELEMENT_ERROR (inner, STREAM, DECODE, (NULL), ("inner"));
  gst_element_set_bus (inner, NULL);
  gst_object_unparent (GST_OBJECT (inner));
  /* A pause and a seek reach dtsdec, not the parked decoder. */
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PAUSED), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint (GST_STATE (adec), ==, GST_STATE_PLAYING);
  g_string_set_size (dec_seen, 0);
  push_event (gst_event_new_flush_start ());
  push_event (gst_event_new_flush_stop (TRUE));
  g_assert_cmpstr (dec_seen->str, ==, "");
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  push_event (gst_event_new_segment (&segment));
  g_ptr_array_set_size (sunk, 0);
  push_group (0);
  g_assert_cmpint (count (FALSE), ==, 3);
  g_assert_cmpint (decs_made, ==, 1);
  stop ();
  es_size = DDP_CHUNK;

  /* LG's decoder refuses a frame, or reports an error. */
  dec_refuses = TRUE;
  start ("2");
  push_group (0);
  push_group (32 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: dtsdec takes over: LG's decoder refused an E-AC-3 frame\n"), ==, 1);
  g_assert_cmpint (count (FALSE), ==, 3);
  stop ();
  dec_refuses = FALSE;
  start ("2");
  push_group (0);
  GST_ELEMENT_ERROR (bin->adec, STREAM, DECODE, (NULL), ("now"));
  push_group (32 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: dtsdec takes over: LG's decoder reported an error\n"), ==, 1);
  stop ();

  /* More than a few frames that are not 512 samples at 48 kHz. */
  guint8 *other = g_memdup (dts, frame_at[1]);
  other[5] = (other[5] & 3) | 31 << 2;
  start ("2");
  push_group (0);
  for (int i = 0; i < DDP_MAX_BAD; i++) push_data (other, frame_at[1], GST_CLOCK_TIME_NONE, FALSE);
  g_assert_null (bin->failed);
  g_assert_true (all (nth (2, TRUE), 0));
  push_data (other, frame_at[1], GST_CLOCK_TIME_NONE, FALSE);
  g_assert_true (bin->armed);
  push_data (other, frame_at[1], GST_CLOCK_TIME_NONE, FALSE);
  g_assert_false (bin->armed);
  stop ();
  g_free (other);

  /* The sound output leaves the receiver: silence at once, dtsdec at the next stream. */
  start ("2");
  push_group (0);
  g_atomic_int_set (&fake_receiver, 0);
  push_group (32 * GST_MSECOND);
  g_assert_true (all (nth (1, TRUE), 0));
  g_assert_true (all (nth (1, FALSE), 0));
  g_atomic_int_set (&fake_receiver, 1);
  push_group (64 * GST_MSECOND);
  g_assert_true (all (nth (2, TRUE), 0));
  g_assert_true (bin->armed);
  begin ("b");
  push_group (0);
  g_assert_false (bin->armed);
  g_assert_cmpint (fed->len, ==, 3);
  stop ();

  /* LG's sink turns out to be another one when new caps come. */
  start ("2");
  push_group (0);
  g_object_set (sink, "index", 1, NULL);
  lg_caps (2);
  push_group (32 * GST_MSECOND);
  g_assert_cmpint (count (TRUE), ==, 1);
  g_assert_cmpint (logged ("ddp: failed: LG's sink is not the one the stream started on\n"), ==, 1);
  stop ();

  /* Stopped and started again, the same bin decides again. */
  start ("2");
  push_group (0);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_READY), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_null (bin->conv);
  gst_pad_set_active (input, FALSE);
  gst_pad_set_active (input, TRUE);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  begin ("c");
  g_ptr_array_set_size (sunk, 0);
  push_group (0);
  g_assert_cmpint (decs_made, ==, 2);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  stop ();
  g_print ("ok   dtsddp: sticky events both ways, fall back to the core, parked decoder, lost output\n");
}

static void test_control (void)
{
  /* LG set its PCM word for our DTS: ours goes in before LG's decoder starts, and back out. */
  set_output (2, 1, 6, 0, 0);
  start ("2");
  push (0, 0);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_cmpint (fake_writes, ==, 1);
  g_assert_cmpint (logged ("ddp: eARC output 2,1,6,0,0 (arm)\n"), ==, 1);
  /* LG writes its own back before its renderer opens: the caps step does not wait. */
  set_output (2, 1, 6, 0, 0);
  lg_caps (2);
  push (1, FRAME_TIME); push (2, 2 * FRAME_TIME);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_cmpint (logged ("ddp: eARC output 2,1,6,0,0 (caps)\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  /* While buffers flow: at most once a second, three times a stream. */
  for (int i = 1; i <= 5; i++) {
    set_output (2, 1, 6, 0, 0);
    push_group (i * 64 * GST_MSECOND);
    g_assert_cmpint (fake_writes, ==, 0);
    g_mutex_lock (&bin->lock);
    bin->wrote_at -= G_TIME_SPAN_SECOND;
    g_mutex_unlock (&bin->lock);
    push_group (i * 64 * GST_MSECOND + 32 * GST_MSECOND);
    g_assert_cmpint (fake_writes, ==, i <= 3 ? 1 : 0);
  }
  set_output (2, 5, 0, 0, 0);
  stop ();
  g_assert_true (output_is (2, 1, 6, 0, 0));

  /* Still written by LG at the end: left alone. */
  start ("2");
  push_group (0);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  set_output (2, 7, 0, 0, 0);
  stop ();
  g_assert_true (output_is (2, 7, 0, 0, 0));
  g_assert_cmpint (fake_writes, ==, 0);

  /* Words LG's renderer already connects with are not touched: st 1, and st 2 with 5..7. */
  static const long fine[][2] = { {1, 1}, {1, 9}, {2, 5}, {2, 6}, {2, 7} };
  for (guint i = 0; i < G_N_ELEMENTS (fine); i++) {
    set_output (fine[i][0], fine[i][1], 8, 192000, 0);
    start ("2");
    push_group (0);
    stop ();
    g_assert_true (output_is (fine[i][0], fine[i][1], 8, 192000, 0));
    g_assert_cmpint (fake_writes, ==, 0);
  }

  /* Mixed: silence, nothing is written; unmixed, the bursts go out. */
  set_output (2, 1, 6, 0, 1);
  start ("2");
  push_group (0);
  g_assert_true (all (nth (0, TRUE), 0));
  g_assert_true (all (nth (0, FALSE), 0x11));
  g_assert_cmpint (fake_writes, ==, 0);
  set_output (2, 5, 0, 0, 0);
  push_group (32 * GST_MSECOND);
  g_assert_true (holds (nth (1, TRUE), ref, DDP_CHUNK));
  /* Each change is logged, not twice a second. */
  g_assert_cmpint (logged ("(changed)"), ==, 0);
  g_mutex_lock (&bin->lock);
  bin->logged_at -= G_TIME_SPAN_SECOND;
  g_mutex_unlock (&bin->lock);
  push_group (64 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: eARC output 2,5,0,0,0 (changed)\n"), ==, 1);
  g_mutex_lock (&bin->lock);
  bin->lines = 20;
  bin->logged_at -= G_TIME_SPAN_SECOND;
  g_mutex_unlock (&bin->lock);
  set_output (2, 6, 0, 0, 0);
  push_group (96 * GST_MSECOND);
  g_assert_cmpint (logged ("(changed)"), ==, 1);
  stop ();

  /* Dropped without a clean stop, the bin still puts the word back. */
  set_output (2, 5, 0, 0, 0);
  bin = (GstDtsDdp *) gst_object_ref_sink (gst_element_factory_make ("dtsddp", NULL));
  bin->wrote = TRUE;
  bin->start[0] = 2;
  bin->start[1] = 1;
  gst_object_unref (bin);
  g_assert_true (output_is (2, 1, 0, 0, 0));
  g_print ("ok   dtsddp: eARC output word written, paced, logged and put back\n");
}

static gpointer push_second (gpointer data)
{
  (void) data;
  for (int i = 0; i < 30; i++)
    for (int j = 0; j < 3; j++)
      if (push (j, i * 32 * GST_MSECOND + j * FRAME_TIME) != GST_FLOW_OK)
        return NULL;
  return NULL;
}

/* LG's decoder answers later, from its own thread, as on the TV: the bin must not hold up
 * preroll (the sink prerolls on LG's PCM), a pause, or a stop with buffers in flight. */
static void test_async (void)
{
  GstState state;
  GThread *thread;

  set_output (2, 1, 6, 0, 0);
  async_dec = TRUE;
  marker ("2");
  start_state (GST_STATE_PAUSED);
  begin ("a");
  thread = g_thread_new ("streaming", push_second, NULL);
  g_assert_cmpint (gst_element_get_state (player, &state, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  g_assert_cmpint (state, ==, GST_STATE_PAUSED);
  g_assert_true (bin->armed);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint (gst_element_get_state (player, &state, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  g_assert_cmpint (state, ==, GST_STATE_PLAYING);
  g_assert_cmpint (logged ("(PLAYING)\n"), ==, 1);
  g_usleep (200 * G_TIME_SPAN_MILLISECOND);
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PAUSED), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  g_assert_cmpint (gst_element_get_state (player, &state, NULL, 5 * GST_SECOND), ==, GST_STATE_CHANGE_SUCCESS);
  g_usleep (100 * G_TIME_SPAN_MILLISECOND);
  g_mutex_lock (&sink_lock);
  g_assert_cmpint (count (TRUE), >=, 5);
  for (guint i = 0; i < count (TRUE); i++) g_assert_true (holds (nth (i, TRUE), ref, DDP_CHUNK));
  g_mutex_unlock (&sink_lock);
  stop ();
  g_thread_join (thread);
  g_assert_true (output_is (2, 1, 6, 0, 0));

  /* The same with a fall back while LG's decoder still works off its queue. */
  es_size = 100;
  marker ("2");
  start_state (GST_STATE_PLAYING);
  begin ("a");
  thread = g_thread_new ("streaming", push_second, NULL);
  g_thread_join (thread);
  g_usleep (100 * G_TIME_SPAN_MILLISECOND);
  push_group (30 * 32 * GST_MSECOND);
  g_assert_false (bin->armed);
  g_assert_cmpint (count (TRUE), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (g_ptr_array_index (sunk, sunk->len - 1), 0, core_head, 4), ==, 0);
  g_assert_true (output_is (2, 1, 6, 0, 0));
  stop ();
  es_size = DDP_CHUNK;
  async_dec = FALSE;
  g_print ("ok   dtsddp: preroll, pause, stop and fall back with an asynchronous decoder\n");
}

static void param (const gchar *name, const gchar *value)
{
  gchar *path = g_build_filename (DDP_PARAMS, name, NULL);
  if (value) g_assert_true (g_file_set_contents (path, value, -1, NULL));
  else g_unlink (path);
  g_free (path);
}

static void test_hbr (void)
{
  guint8 *big = g_malloc (9000), *zeros = g_malloc0 (3 * DDP_HBR_BURST);
  gchar *lease = NULL;
  GstBuffer *es;

  set_output (2, 5, 0, 0, 0);
  g_mkdir_with_parents (DDP_PARAMS, 0700);
  param ("es_ch", "8\n"); param ("es_rate", "192000\n"); param ("es_out", "1\n");
  g_assert_true (g_file_set_contents (DDP_LEASE, "0", -1, NULL));

  /* Not asked for, earc_route not set up, no lease: 192 kHz bursts. */
  start ("2"); push_group (0);
  g_assert_cmpint (logged ("ddp: high bitrate off: no marker\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  stop ();
  g_assert_true (g_file_set_contents (DDP_HBR_MARKER, "", 0, NULL));
  param ("es_out", "0\n");
  start ("2"); push_group (0);
  g_assert_cmpint (logged ("ddp: high bitrate off: earc_route is not set to es_ch 8, es_rate 192000, es_out 1\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  stop ();
  param ("es_out", "1\n");
  g_unlink (DDP_LEASE);
  start ("2"); push_group (0);
  g_assert_cmpint (logged ("ddp: high bitrate off: earc_route's lease did not open\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  stop ();

  /* Set up: renderer 1's lease is held while the stream plays, and LG's ES buffer makes way
   * for ffmpeg's bursts at 768 kHz. A frame too large for 192 kHz goes whole. */
  g_assert_true (g_file_set_contents (DDP_LEASE, "0", -1, NULL));
  start ("2");
  g_object_set (sink, "index", 1, NULL);
  push_group (0);
  g_assert_cmpint (logged ("ddp: high bitrate on\n"), ==, 1);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  g_assert_true (g_file_get_contents (DDP_LEASE, &lease, NULL, NULL));
  g_assert_cmpstr (lease, ==, "2");
  g_assert_true (holds (nth (0, TRUE), hbr_ref, 3 * DDP_HBR_BURST));
  g_assert_true (all (nth (0, FALSE), 0x11));
  make_big (big);
  push (0, 32 * GST_MSECOND);
  push_data (big, 9000, 32 * GST_MSECOND + FRAME_TIME, FALSE);
  push (2, 32 * GST_MSECOND + 2 * FRAME_TIME);
  es = nth (1, TRUE);
  static const guint8 big_length[2] = { 9000 >> 8, 9000 & 0xff };
  g_assert_cmpint (gst_buffer_get_size (es), ==, 3 * DDP_HBR_BURST);
  g_assert_cmpint (gst_buffer_memcmp (es, 0, hbr_ref, DDP_HBR_BURST), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_HBR_BURST, hbr_ref, 6), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_HBR_BURST + DTS_HD_LEN_OFFSET, big_length, 2), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, DDP_HBR_BURST + 20, big, 9000), ==, 0);
  g_assert_cmpint (gst_buffer_memcmp (es, 2 * DDP_HBR_BURST, hbr_ref + 2 * DDP_HBR_BURST, DDP_HBR_BURST), ==, 0);
  g_assert_cmpint (bin->core_only, ==, 0);
  /* An ES buffer without bursts goes out as as many zeros. */
  es_hold = TRUE;
  push_group (64 * GST_MSECOND);
  release (10 * GST_SECOND);
  es_hold = FALSE;
  g_assert_true (holds (nth (2, TRUE), zeros, 3 * DDP_HBR_BURST));
  stop ();
  g_free (lease);

  /* LG left its word mixed after an AC-3 track: with the lease held, ours still goes in. */
  set_output (2, 1, 0, 0, 1);
  start ("2");
  g_object_set (sink, "index", 1, NULL);
  push_group (0);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  g_assert_true (output_is (2, 5, 0, 0, 0));
  g_assert_true (holds (nth (0, TRUE), hbr_ref, 3 * DDP_HBR_BURST));
  stop ();
  set_output (2, 5, 0, 0, 0);

  /* Back to dtsdec: the lease goes with the DDP chain. */
  start ("2");
  push_group (0);
  g_assert_cmpint (bin->lease_fd, >=, 0);
  es_size = 20160;
  push_group (32 * GST_MSECOND);
  push_group (64 * GST_MSECOND);
  g_assert_cmpint (logged ("ddp: dtsdec takes over: LG's ES buffer is not 24576 bytes\n"), ==, 1);
  g_assert_cmpint (bin->lease_fd, ==, -1);
  es_size = DDP_CHUNK;
  stop ();

  g_unlink (DDP_HBR_MARKER);
  g_unlink (DDP_LEASE);
  param ("es_ch", NULL); param ("es_rate", NULL); param ("es_out", NULL);
  g_rmdir (DDP_PARAMS);
  g_free (big);
  g_free (zeros);
  g_print ("ok   dtsddp: high bitrate only when asked, set up and leased; 768 kHz bursts, lease released\n");
}

/* A CX's sink has no PCM bypass setting: the stream still goes over E-AC-3. */
static void test_cx_sink (void)
{
  set_output (2, 5, 0, 0, 0);
  start ("2");
  g_object_set (sink, "index", 1, NULL);
  push_group (0);
  g_assert_cmpint (logged ("ddp: armed on ADEC1, mode 2\n"), ==, 1);
  g_assert_true (holds (nth (0, TRUE), ref, DDP_CHUNK));
  g_assert_cmpint (fake_writes, ==, 0);
  stop ();
  start ("2"); g_object_set (sink, "mixer", TRUE, NULL); assert_dtsdec ("LG's sink is AMIXER0"); stop ();
  g_print ("ok   dtsddp: a sink without pcm-multi-ch (CX) takes the E-AC-3 route\n");
}

int main (int argc, char **argv)
{
  gsize in_size, ref_size;
  gchar *path;

  gst_init (&argc, &argv);
  g_assert_true (argc == 2 || (argc == 3 && !strcmp (argv[2], "cx")));
  sink_has_pcm = argc == 2;
  path = g_build_filename (argv[1], "ddp-dts.in", NULL);
  g_assert_true (g_file_get_contents (path, (gchar **) &dts, &in_size, NULL));
  g_free (path);
  path = g_build_filename (argv[1], "ddp-dts.ref", NULL);
  g_assert_true (g_file_get_contents (path, (gchar **) &ref, &ref_size, NULL));
  g_free (path);
  g_assert_cmpint (ref_size, ==, DDP_CHUNK);
  path = g_build_filename (argv[1], "ddp-dts-hbr.ref", NULL);
  g_assert_true (g_file_get_contents (path, (gchar **) &hbr_ref, &ref_size, NULL));
  g_free (path);
  g_assert_cmpint (ref_size, ==, 3 * DDP_HBR_BURST);
  for (int i = 0; i < 3; i++)
    frame_at[i + 1] = frame_at[i] + dts_frame_size (dts + frame_at[i], (gint) (in_size - frame_at[i]));
  g_assert_cmpint (frame_at[3], ==, in_size);

  g_mkdir_with_parents (LGROUTE_RUN, 0700);
  g_file_set_contents (DDP_OK, "", 0, NULL);
  g_file_set_contents (LGROUTE_SINK_OK, "", 0, NULL);
  sunk = g_ptr_array_new_with_free_func ((GDestroyNotify) gst_buffer_unref);
  seen = g_string_new (NULL);
  dec_seen = g_string_new (NULL);
  fed = g_array_new (FALSE, FALSE, sizeof (GstClockTime));
  g_assert_true (GST_ELEMENT_REGISTER (dtsdec, NULL));
  g_assert_true (gst_element_register (NULL, "audiosink", GST_RANK_NONE, fake_sink_get_type ()));

  /* Before the stand-in exists: a TV without LG's decoder. */
  start ("2");
  push_group (0);
  g_assert_null (bin->conv);
  g_assert_cmpint (logged ("ddp: not used: LG's E-AC-3 decoder did not start\n"), ==, 1);
  stop ();
  g_assert_true (gst_element_register (NULL, "ac3_audiodec", GST_RANK_NONE, fake_dec_get_type ()));

  if (sink_has_pcm) {
    test_gates ();
    test_swap ();
    test_timeline ();
    test_fall_back ();
    test_control ();
    test_async ();
    test_hbr ();
  } else {
    test_cx_sink ();
  }

  g_ptr_array_unref (sunk);
  g_string_free (seen, TRUE);
  g_string_free (dec_seen, TRUE);
  g_array_unref (fed);
  g_free (fed_caps);
  g_free (dts);
  g_free (ref);
  g_free (hbr_ref);
  g_unlink (DDP_MARKER);
  g_unlink (DDP_OK);
  g_unlink (LGROUTE_SINK_OK);
  g_unlink (ROUTE_LOG);
  g_rmdir (LGROUTE_RUN);
  return 0;
}
