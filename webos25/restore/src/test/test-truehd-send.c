/* Send TrueHD to the receiver, ../gst118/truehd-send.h, in a real pipeline: gstpcm51dec.c and
 * lgroute-webos23.c against a stand-in for the sink, the kernel lists and the sound service of
 * a CS (13.30.50). What the sink plays is compared with FFmpeg's own IEC 61937 bursts, and with
 * its decode after a fall back.
 *
 * usage: test-truehd-send <work dir> <5.1 TrueHD, 6 s> [1-5, one part] -scom.webos.pipeline._test */

#include <glib.h>
#include <libavformat/avformat.h>

/* FFmpeg's packer, which fails for good after this many access units. */
static gint packs = G_MAXINT, opens = G_MAXINT;
static int
test_write_frame (AVFormatContext * mux, AVPacket * packet)
{
  return packs-- > 0 ? av_write_frame (mux, packet) : AVERROR_INVALIDDATA;
}

static int
test_open_dyn_buf (AVIOContext ** io)
{
  return opens-- > 0 ? avio_open_dyn_buf (io) : AVERROR (ENOMEM);
}

#define av_write_frame test_write_frame
#define avio_open_dyn_buf test_open_dyn_buf
#include "../gst118/gstpcm51dec.c"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <glib/gstdio.h>
#include <gst/base/gstbasesink.h>
#include "../lgroute-delay.h"
#include "test-pcm51-clip.h"

#define ES (1u << 17)
#define BURST 61440
#define QUEUE 4
#define CONVERTER "0x50020020 192000 8 16 0 0 192000 8 16\n"

/* --- the TV ------------------------------------------------------------------------------ */

static gboolean passes = TRUE;          /* LG's bypass takes the carrier */
static gboolean builds_bypass = TRUE;
static gint unmixed = 1;                /* LG's output word; -1 without eARC */
static gint lg_delay;
static guint next_uid = 0x40, tail;
static gint renderers;

static void
module (const gchar * kind, guint uid)
{
  gchar *folder = g_strdup_printf (LGROUTE_RUN "/processors/dsp2/%s/%08x", kind, uid);
  gchar *target = g_strdup_printf ("../processors/dsp2/%s/%08x/", kind, uid);
  gchar *link = g_strdup_printf (LGROUTE_INSTANCES "/%08x", uid);
  gchar *cmd = g_build_filename (folder, "cmd", NULL);

  g_mkdir_with_parents (folder, 0700);
  g_file_set_contents (cmd, "", 0, NULL);
  g_unlink (link);
  if (symlink (target, link) != 0)
    g_error ("symlink %s: %s", link, strerror (errno));
  g_free (folder); g_free (target); g_free (link); g_free (cmd);
}

static guint converter, built;

/* LG removes the modules of a renderer it closes. */
static void
close_renderer (void)
{
  for (guint kind = 0x0423; built != 0 && kind <= 0x0426; kind++)
    for (guint i = 0; i < 2; i++) {
      gchar *link = g_strdup_printf (LGROUTE_INSTANCES "/%08x", kind << 16 | (built + i));

      g_unlink (link);
      g_free (link);
    }
  built = 0;
}

/* LG's own chain, then its PCM bypass (renderer_create_bypass_pipeline). */
static void
build_renderer (void)
{
  guint n = next_uid;

  next_uid += 0x10;
  built = n;
  renderers++;
  module ("srcbin", 0x04260000 + n);
  module ("lipsync", 0x04230000 + n);
  tail = 0x04230000 + n;
  if (!builds_bypass)
    return;
  module ("rts", 0x04250000 + n);
  module ("srcbin", converter = 0x04260001 + n);
  module ("lipsync", tail = 0x04230001 + n);
}

static gchar *
converter_command (void)
{
  gchar *path = g_strdup_printf (LGROUTE_RUN "/processors/dsp2/srcbin/%08x/cmd", converter), *text = NULL;

  g_file_get_contents (path, &text, NULL, NULL);
  g_free (path);
  return text;
}

static void
sndout (const gchar * codec)
{
  gchar *text = g_strdup_printf ("[ARC]\nArcOnOff=1\nArcMode=NONE\nOutputCodec=%s\n"
      "OutputChannel=0\n\n[EARC]\nEArcOnOff=On\n", codec);

  g_file_set_contents (LGROUTE_SNDOUT, text, -1, NULL);
  g_free (text);
}

int
test_ioctl (int fd, unsigned long request, ...)
{
  va_list args;

  (void) fd;
  g_assert_cmphex (request, ==, 0x80045223u);
  va_start (args, request);
  *va_arg (args, guint32 *) = tail;
  va_end (args);
  return 0;
}

static GstPlugin *lg_plugin;
GstPlugin *test_feature_plugin (GstPluginFeature * feature) { (void) feature; return gst_object_ref (lg_plugin); }
const gchar *test_plugin_filename (GstPlugin * plugin)
{ (void) plugin; return "/usr/lib/gstreamer-1.0/libgstlgaudiosink.so"; }

int lgroute_control_receiver (void) { return !access (LGROUTE_HD, F_OK); }
int lgroute_control_unmixed_why (char why[LGROUTE_WHY])
{ g_strlcpy (why, "Sndout EARC OnOff is 0, not on", LGROUTE_WHY); return g_atomic_int_get (&unmixed); }
int lgroute_control_unmix (void) { g_error ("the output word is LG's"); return -1; }
int lgroute_sound_output (char mode[64]) { mode[0] = 0; return 1; }
int lgroute_delay_get (int port) { (void) port; return g_atomic_int_get (&lg_delay); }
int lgroute_delay_set (int port, int ms) { g_assert_cmpint (port, ==, 1); g_atomic_int_set (&lg_delay, ms); return 0; }

/* --- LG's sink --------------------------------------------------------------------------- */

typedef struct
{
  GstBaseSink parent;
  guint index;
  gboolean multi, mixer, carrier;
  int device;
  gchar *stream;
  GArray *pieces;               /* decoded sound */
  GByteArray *sent;             /* the carrier, all of it */
  guint bursts, starts, wrong_starts, flagged, unlabelled, multi_off_caps, since_start;
} LgSink;
typedef struct { GstBaseSinkClass parent; } LgSinkClass;

static GstStaticPadTemplate lg_template = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK,
    GST_PAD_ALWAYS, GST_STATIC_CAPS ("audio/x-raw, format=(string){ S16LE, S32LE }"));

GType lg_sink_get_type (void);
G_DEFINE_TYPE (LgSink, lg_sink, GST_TYPE_BASE_SINK);

static void
lg_sink_set (GObject * object, guint id, const GValue * value, GParamSpec * spec)
{
  LgSink *self = (LgSink *) object;

  if (id == 1)
    self->index = g_value_get_uint (value);
  else if (id == 2)
    self->multi = g_value_get_boolean (value);
}

static void
lg_sink_get (GObject * object, guint id, GValue * value, GParamSpec * spec)
{
  LgSink *self = (LgSink *) object;

  if (id == 1)
    g_value_set_uint (value, self->index);
  else
    g_value_set_boolean (value, id == 2 && self->multi);
}

static void
open_renderer (LgSink * self)
{
  if (self->device >= 0) {
    close (self->device);
    close_renderer ();
  }
  self->device = open (LGROUTE_AREN, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  build_renderer ();
  self->multi_off_caps += !self->multi;
  self->since_start = 0;
  sndout ("PCM");
}

static gboolean
lg_sink_caps (GstBaseSink * sink, GstCaps * caps)
{
  LgSink *self = (LgSink *) sink;
  GstStructure *s = gst_caps_get_structure (caps, 0);
  gboolean es = FALSE;

  gst_structure_get_boolean (s, "es", &es);
  if (es && self->carrier)
    return TRUE;                /* the same caps keep the renderer */
  self->carrier = es;
  if (es) {
    g_assert_cmpstr (gst_structure_get_string (s, "codec-str"), ==, "mat");
    open_renderer (self);
  } else {
    Piece piece = { 0, self->multi, GST_CLOCK_TIME_NONE, 0, g_byte_array_new () };

    gst_structure_get_int (s, "channels", &piece.channels);
    g_array_append_val (self->pieces, piece);
  }
  return TRUE;
}

/* A new stream id closes and opens the renderer. */
static gboolean
lg_sink_event (GstBaseSink * sink, GstEvent * event)
{
  LgSink *self = (LgSink *) sink;

  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    const gchar *id = NULL;

    gst_event_parse_stream_start (event, &id);
    if (g_strcmp0 (id, self->stream) && self->stream != NULL && self->carrier)
      open_renderer (self);
    g_free (self->stream);
    self->stream = g_strdup (id);
  }
  return GST_BASE_SINK_CLASS (lg_sink_parent_class)->event (sink, event);
}

static GstFlowReturn
lg_sink_render (GstBaseSink * sink, GstBuffer * buffer)
{
  LgSink *self = (LgSink *) sink;
  GstMapInfo map;

  gst_buffer_map (buffer, &map, GST_MAP_READ);
  if (self->carrier) {
    gboolean es = GST_BUFFER_FLAG_IS_SET (buffer, ES);

    /* lgao_push_first_event: a bitstream start only while pcm-multi-ch is off. Everything
     * after it is PCM for the bypass: the flag off, pcm-multi-ch on. */
    if (self->since_start == 0) {
      self->starts++;
      self->wrong_starts += self->multi || !es;
    } else {
      self->flagged += es;
      self->unlabelled += !self->multi;
    }
    if (++self->since_start == 5 && passes)
      sndout ("Pass-Through");
    self->bursts++;
    g_byte_array_append (self->sent, map.data, map.size);
  } else {
    Piece *piece = &g_array_index (self->pieces, Piece, self->pieces->len - 1);

    g_byte_array_append (piece->data, map.data, map.size);
    if (!GST_CLOCK_TIME_IS_VALID (piece->pts))
      piece->pts = GST_BUFFER_PTS (buffer);
  }
  gst_buffer_unmap (buffer, &map);
  return GST_FLOW_OK;
}

static gboolean
lg_sink_stop (GstBaseSink * sink)
{
  LgSink *self = (LgSink *) sink;

  if (self->device >= 0) {
    close (self->device);
    close_renderer ();
  }
  self->device = -1;
  return TRUE;
}

static void
lg_sink_init (LgSink * self)
{
  self->pieces = g_array_new (FALSE, FALSE, sizeof (Piece));
  self->sent = g_byte_array_new ();
  self->device = -1;
}

static void
lg_sink_class_init (LgSinkClass * klass)
{
  GObjectClass *object = G_OBJECT_CLASS (klass);

  object->set_property = lg_sink_set;
  object->get_property = lg_sink_get;
  g_object_class_install_property (object, 1, g_param_spec_uint ("index", "", "", 0, 9, 0,
          G_PARAM_READWRITE));
  g_object_class_install_property (object, 2, g_param_spec_boolean ("pcm-multi-ch", "", "",
          FALSE, G_PARAM_READWRITE));
  g_object_class_install_property (object, 3, g_param_spec_boolean ("mixer", "", "",
          FALSE, G_PARAM_READWRITE));
  GST_BASE_SINK_CLASS (klass)->set_caps = lg_sink_caps;
  GST_BASE_SINK_CLASS (klass)->event = lg_sink_event;
  GST_BASE_SINK_CLASS (klass)->stop = lg_sink_stop;
  GST_BASE_SINK_CLASS (klass)->render = lg_sink_render;
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &lg_template);
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "LG", "Sink", "LG", "LG");
}

/* --- playing ----------------------------------------------------------------------------- */

/* FFmpeg's own bursts of the whole clip. */
static GByteArray *
bursts_of (const Clip * clip)
{
  GByteArray *all = g_byte_array_new ();
  AVFormatContext *mux = NULL;
  AVPacket packet = { 0 };
  guint8 *data;
  gint size;

  avformat_alloc_output_context2 (&mux, NULL, "spdif", NULL);
  AVStream *stream = avformat_new_stream (mux, NULL);
  stream->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
  stream->codecpar->codec_id = AV_CODEC_ID_TRUEHD;
  stream->codecpar->sample_rate = 48000;
  av_opt_set (mux->priv_data, "spdif_flags", "be", 0);
  avio_open_dyn_buf (&mux->pb);
  if (avformat_write_header (mux, NULL) < 0)
    g_error ("no spdif muxer");
  for (guint i = 0; i < clip->buffers->len; i++) {
    GstMapInfo map;

    gst_buffer_map (g_ptr_array_index (clip->buffers, i), &map, GST_MAP_READ);
    packet.data = map.data;
    packet.size = map.size;
    packet.pts = packet.dts = AV_NOPTS_VALUE;
    av_write_frame (mux, &packet);
    gst_buffer_unmap (g_ptr_array_index (clip->buffers, i), &map);
  }
  size = avio_close_dyn_buf (mux->pb, &data);
  mux->pb = NULL;
  g_byte_array_append (all, data, size);
  av_free (data);
  avformat_free_context (mux);
  return all;
}

typedef struct
{
  guint bursts, heard, first_heard, wrong;      /* wrong: neither silence nor FFmpeg's burst */
  gint labels;
  gboolean multi_after;
  LgSink *sink;                 /* its counters and pieces */
  gchar *log, *route;
} Played;

static gchar *calls;

static void
push_clip (GstPad * pad, const Clip * clip)
{
  GstSegment segment;

  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (pad, gst_event_new_segment (&segment));
  for (guint i = 0; i < clip->buffers->len; i++) {
    GstBuffer *copy = gst_buffer_copy (g_ptr_array_index (clip->buffers, i));

    GST_BUFFER_PTS (copy) = gst_util_uint64_scale (i, GST_SECOND, 1200);
    GST_BUFFER_DURATION (copy) = GST_SECOND / 1200;
    if (gst_pad_push (pad, copy) != GST_FLOW_OK)
      break;
  }
  gst_pad_push_event (pad, gst_event_new_eos ());
}

static void
wait_for_end (GstElement * pipeline)
{
  GstBus *bus = gst_element_get_bus (pipeline);
  GstMessage *message = gst_bus_timed_pop_filtered (bus, 30 * GST_SECOND,
      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);

  if (message == NULL || GST_MESSAGE_TYPE (message) != GST_MESSAGE_EOS) {
    g_print ("FAIL the pipeline did not get to the end\n");
    failed++;
  }
  g_clear_pointer (&message, gst_message_unref);
  gst_object_unref (bus);
}

static gint
count (const gchar * text, const gchar * what)
{
  gint n = 0;

  for (const gchar * at = text; at != NULL && (at = strstr (at, what)) != NULL; at++)
    n++;
  return n;
}

/* @fallback: what the marker holds, NULL for the switch off. */
static Played
play (const Clip * clip, const GByteArray * want, const gchar * fallback, gint times)
{
  Played played = { 0 };
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstElement *decoder = gst_element_factory_make (PCM51_NAME, NULL);
  GstElement *queue = gst_element_factory_make ("queue", NULL);
  GstElement *sink = gst_element_factory_make ("audiosink", NULL);
  GstPad *source = gst_pad_new ("src", GST_PAD_SRC), *input;
  GstCaps *caps = gst_caps_from_string ("audio/x-true-hd");
  gchar *text = NULL;

  g_unlink (calls);
  g_unlink (PCM51_LOG);
  g_unlink (LGROUTE_RUN "/lgroute.log");
  g_unlink (LGROUTE_HD);
  if (fallback != NULL)
    g_file_set_contents (LGROUTE_HD, fallback, -1, NULL);
  g_file_set_contents (PCM51_TEST, g_atomic_int_get (&unmixed) < 0 ? "-1" : "2", -1, NULL);
  sndout ("PCM");

  g_object_set (sink, "sync", TRUE, "index", 1, NULL);
  g_object_set (queue, "max-size-buffers", QUEUE, NULL);
  gst_bin_add_many (GST_BIN (pipeline), decoder, queue, sink, NULL);
  gst_element_link_many (decoder, queue, sink, NULL);
  input = gst_element_get_static_pad (decoder, "sink");
  gst_pad_set_active (source, TRUE);
  gst_pad_link (source, input);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  gst_pad_push_event (source, gst_event_new_stream_start ("movie"));
  gst_pad_push_event (source, gst_event_new_caps (caps));
  gst_caps_unref (caps);
  push_clip (source, clip);
  wait_for_end (pipeline);
  while (--times > 0) {
    /* A replay: the player seeks the pipeline that has ended. */
    gst_pad_push_event (source, gst_event_new_flush_start ());
    gst_pad_push_event (source, gst_event_new_flush_stop (TRUE));
    push_clip (source, clip);
    wait_for_end (pipeline);
  }
  played.sink = gst_object_ref (sink);
  gst_element_set_state (pipeline, GST_STATE_NULL);
  played.multi_after = played.sink->multi;
  for (guint at = 0; at + BURST <= played.sink->sent->len; at += BURST) {
    static const guint8 silence[BURST];
    const guint8 *burst = played.sink->sent->data + at;
    guint n = played.bursts++;

    if (!memcmp (burst, silence, BURST))
      continue;
    if (played.heard++ == 0)
      played.first_heard = n;
    played.wrong += (n % (want->len / BURST) + 1) * BURST > want->len
        || memcmp (burst, want->data + (gsize) (n % (want->len / BURST)) * BURST, BURST) != 0;
  }
  g_file_get_contents (calls, &text, NULL, NULL);
  played.labels = count (text, "\"codec\":\"truehd\",\"channel\":8,\"immersive\":\"none\"");
  if (count (text, "\"categoryType\"") != count (text, "\"resource\":\"ADEC1\"") && failed++ >= 0)
    g_print ("FAIL the decoder index: %s\n", text);
  g_free (text);
  g_file_get_contents (PCM51_LOG, &played.log, NULL, NULL);
  g_file_get_contents (LGROUTE_RUN "/lgroute.log", &played.route, NULL, NULL);
  gst_object_unref (input);
  gst_pad_set_active (source, FALSE);
  gst_object_unref (source);
  gst_object_unref (pipeline);
  return played;
}

/* The decoded piece @i holds the film's sound for its own time. */
static gboolean
right_place (const Clip * clip, const Played * played, guint i)
{
  const Piece *piece = &g_array_index (played->sink->pieces, Piece, i);
  guint from = gst_util_uint64_scale_round (piece->pts, clip->rate, GST_SECOND);

  g_print ("     %d channels from sample %u, %u bytes\n", piece->channels, from, piece->data->len);
  return piece->data->len > 48000 && (piece->channels == 8 ? same_multi (clip, piece, from)
      : same_stereo (clip, piece, from));
}

static void
logs (const Played * played)
{
  g_print ("%s%s", played->log ? played->log : "(no log)\n", played->route ? played->route : "");
}

int
main (int argc, char **argv)
{
  gchar *script, *command;
  gint only;
  GByteArray *want;
  Clip clip;
  Played p;

  if (argc < 3)
    return 2;
  gst_init (NULL, NULL);
  lg_plugin = gst_registry_find_plugin (gst_registry_get (), "coreelements");
  gst_element_register (NULL, "audiosink", GST_RANK_NONE, lg_sink_get_type ());
  plugin_init (NULL);
  g_mkdir_with_parents (LGROUTE_INSTANCES, 0700);
  calls = g_build_filename (argv[1], "calls", NULL);
  script = g_strdup_printf ("#!/bin/sh\necho \"$6\" >> %s\necho '{\"returnValue\":true}'\n", calls);
  g_file_set_contents (LUNA_SEND, script, -1, NULL);
  g_chmod (LUNA_SEND, 0755);
  clip = clip_load (argv[2]);
  want = bursts_of (&clip);
  g_print ("     FFmpeg: %u bursts\n", want->len / BURST);
  /* Another app's modules, which stay. */
  build_renderer ();
  built = 0;
  only = argc > 4 ? atoi (argv[3]) : 0;

  if (only == 0 || only == 1) {
    p = play (&clip, want, "stereo\n", 1);
    logs (&p);
    CHECK (p.sink->pieces->len == 0 && p.bursts >= want->len / BURST - 1,
        "it goes out as it is: %u bursts, nothing decoded", p.bursts);
    CHECK (p.wrong == 0 && p.first_heard >= 25 && p.first_heard < 50
        && p.heard == p.bursts - p.first_heard,
        "silence first, then every burst is FFmpeg's, byte for byte (from burst %u)", p.first_heard);
    CHECK (p.sink->starts == 1 && p.sink->wrong_starts == 0 && p.sink->multi_off_caps == 0,
        "LG's sink opens with pcm-multi-ch on and gets one bitstream start");
    /* The route lets go at the decoder's end, while the queue still holds the last ones. */
    CHECK (p.sink->flagged <= QUEUE + 2 && p.sink->unlabelled <= QUEUE + 2,
        "what follows has the bitstream flag off and pcm-multi-ch on (%u, %u not)", p.sink->flagged,
        p.sink->unlabelled);
    command = converter_command ();
    CHECK (!g_strcmp0 (command, CONVERTER), "the converter of its own bypass is set up");
    CHECK (p.labels >= 1 && !p.multi_after, "LG hears it is TrueHD, and its sink is put back");
  }
  if (only == 0 || only == 2) {
    lg_delay = 95;
    p = play (&clip, want, "stereo\n", 2);
    logs (&p);
    CHECK (p.sink->pieces->len == 0 && p.wrong == 0 && p.sink->wrong_starts == 0
        && p.heard > want->len / BURST, "a replay goes out again, %u of %u bursts heard", p.heard, p.bursts);
    CHECK (count (p.route, "LG delays the sound by 95 ms, held at 0") > 0, "LG's sound delay is held at 0");
    lg_delay = 0;
  }
  if (only == 0 || only == 3) {
    passes = FALSE;
    p = play (&clip, want, "stereo\n", 1);
    logs (&p);
    /* 1 s, and 1 s after each of the two times the route has LG's renderer set up again. */
    CHECK (p.heard == 0 && p.bursts < 200 && p.sink->pieces->len == 1 && right_place (&clip, &p, 0)
        && !p.multi_after && count (p.log, "LG keeps the carrier in its mixer") > 0,
        "LG keeps it in its mixer: no noise, then our own stereo");
    p = play (&clip, want, "5.1\n", 1);
    CHECK (p.heard == 0 && p.sink->pieces->len >= 1 && right_place (&clip, &p, 0)
        && g_array_index (p.sink->pieces, Piece, 0).channels == 8
        && g_array_index (p.sink->pieces, Piece, 0).multi && !p.multi_after,
        "the same with 5.1 when the TV decodes on: our own 5.1");
    passes = TRUE;
  }
  if (only == 0 || only == 4) {
    builds_bypass = FALSE;
    p = play (&clip, want, "stereo\n", 1);
    CHECK (p.heard == 0 && p.sink->pieces->len == 1 && right_place (&clip, &p, 0)
        && count (p.route, "cannot tell this renderer's PCM bypass") > 0, "LG builds no bypass: stereo");
    builds_bypass = TRUE;

    unmixed = -1;
    p = play (&clip, want, "stereo\n", 1);
    logs (&p);
    CHECK (p.bursts == 0 && p.sink->pieces->len == 1 && right_place (&clip, &p, 0),
        "no eARC: decoded from the first sample");
    unmixed = 1;
    p = play (&clip, want, NULL, 1);
    CHECK (p.bursts == 0 && p.sink->pieces->len >= 1 && p.route == NULL && right_place (&clip, &p, 0)
        && g_array_index (p.sink->pieces, Piece, 0).channels == 8
        && count (p.log, "not sent to the receiver: the switch is off") == 1,
        "the switch off: 5.1 PCM as before, and the log says why");
  }

  if (only == 0 || only == 5) {
    packs = 2400;               /* 2 s */
    p = play (&clip, want, "stereo\n", 1);
    logs (&p);
    CHECK (p.wrong == 0 && p.heard > 0 && p.sink->pieces->len == 1 && right_place (&clip, &p, 0)
        && !p.multi_after && count (p.log, "decoding instead: FFmpeg cannot pack this track") == 1,
        "the packer fails while it plays: our own stereo from there");
    packs = G_MAXINT;
    opens = 2400;
    p = play (&clip, want, "stereo\n", 1);
    logs (&p);
    CHECK (p.wrong == 0 && p.heard > 0 && p.sink->pieces->len == 1 && right_place (&clip, &p, 0)
        && !p.multi_after && count (p.log, "decoding instead: FFmpeg cannot pack it any more") == 1,
        "the packer cannot be opened again: the same");
  }

  g_print ("%s\n", failed ? "FAILED" : "all good");
  return failed != 0;
}
