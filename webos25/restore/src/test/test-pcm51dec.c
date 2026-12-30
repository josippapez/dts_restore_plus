/* Runs ../gst118/gstpcm51dec.c in a real pipeline against a stand-in for LG's sink, and
 * compares what the sink gets with FFmpeg's own decode of the same file.
 *
 * Built twice, with PCM51_DTS or PCM51_TRUEHD. The receiver is a file (PCM51_TEST) that holds
 * the number of PCM channels LG sends over eARC, luna-send a script that can change it.
 *
 * usage: test-pcm51dec <work dir> <5.1 clip> <stereo clip> -scom.webos.pipeline._test */

#include "../gst118/gstpcm51dec.c"

#include <math.h>
#include <stdlib.h>
#include <unistd.h>
#include <glib/gstdio.h>
#include <gst/base/gstbasesink.h>
#include <libavformat/avformat.h>

static gint failed;

#define CHECK(ok, ...) G_STMT_START { gboolean good_ = (ok); \
    g_print ("%s ", good_ ? "ok  " : "FAIL"); g_print (__VA_ARGS__); g_print ("\n"); \
    failed += !good_; } G_STMT_END

/* --- the stand-in for LG's sink --------------------------------------------------------- */

typedef struct { gint channels; gboolean multi; GstClockTime pts, end; GByteArray *data; } Piece;

typedef struct { GstBaseSink parent; guint index; gboolean multi; GArray *pieces; } LgSink;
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
  else
    self->multi = g_value_get_boolean (value);
}

static void
lg_sink_get (GObject * object, guint id, GValue * value, GParamSpec * spec)
{
  LgSink *self = (LgSink *) object;

  if (id == 1)
    g_value_set_uint (value, self->index);
  else
    g_value_set_boolean (value, self->multi);
}

static gboolean
lg_sink_caps (GstBaseSink * sink, GstCaps * caps)
{
  LgSink *self = (LgSink *) sink;
  Piece piece = { 0, self->multi, GST_CLOCK_TIME_NONE, 0, g_byte_array_new () };

  gst_structure_get_int (gst_caps_get_structure (caps, 0), "channels", &piece.channels);
  g_array_append_val (self->pieces, piece);
  return TRUE;
}

static GstFlowReturn
lg_sink_render (GstBaseSink * sink, GstBuffer * buffer)
{
  LgSink *self = (LgSink *) sink;
  Piece *piece = &g_array_index (self->pieces, Piece, self->pieces->len - 1);
  GstMapInfo map;

  gst_buffer_map (buffer, &map, GST_MAP_READ);
  g_byte_array_append (piece->data, map.data, map.size);
  gst_buffer_unmap (buffer, &map);
  if (!GST_CLOCK_TIME_IS_VALID (piece->pts))
    piece->pts = GST_BUFFER_PTS (buffer);
  piece->end = GST_BUFFER_PTS (buffer) + GST_BUFFER_DURATION (buffer);
  return GST_FLOW_OK;
}

static void
lg_sink_init (LgSink * self)
{
  self->pieces = g_array_new (FALSE, FALSE, sizeof (Piece));
}

static void
lg_sink_base (LgSinkClass * klass, gboolean multi)
{
  GObjectClass *object = G_OBJECT_CLASS (klass);

  object->set_property = lg_sink_set;
  object->get_property = lg_sink_get;
  g_object_class_install_property (object, 1, g_param_spec_uint ("index", "", "", 0, 9, 0,
          G_PARAM_READWRITE));
  if (multi)
    g_object_class_install_property (object, 2, g_param_spec_boolean ("pcm-multi-ch", "", "",
            FALSE, G_PARAM_READWRITE));
  GST_BASE_SINK_CLASS (klass)->set_caps = lg_sink_caps;
  GST_BASE_SINK_CLASS (klass)->render = lg_sink_render;
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &lg_template);
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "LG", "Sink", "LG", "LG");
}

static gboolean sink_has_multi = TRUE;

static void
lg_sink_class_init (LgSinkClass * klass)
{
  lg_sink_base (klass, sink_has_multi);
}

/* --- clips ------------------------------------------------------------------------------ */

typedef struct
{
  GPtrArray *buffers;           /* the packets */
  GByteArray *pcm;              /* FFmpeg's decode: S32, interleaved, its channel order */
  gint channels, rate;
  guint frames;
} Clip;

static Clip
clip_load (const gchar * path)
{
  Clip clip = { g_ptr_array_new (), g_byte_array_new (), 0, 0, 0 };
  AVFormatContext *format = NULL;
  AVPacket *packet = av_packet_alloc ();
  AVFrame *frame = av_frame_alloc ();
  AVCodecContext *codec;
  const AVCodec *decoder;
  gint stream;
  guint8 *tail = NULL;

  if (avformat_open_input (&format, path, NULL, NULL) < 0
      || avformat_find_stream_info (format, NULL) < 0
      || (stream = av_find_best_stream (format, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0)) < 0)
    g_error ("cannot read %s", path);
  decoder = avcodec_find_decoder (format->streams[stream]->codecpar->codec_id);
  codec = avcodec_alloc_context3 (decoder);
  avcodec_parameters_to_context (codec, format->streams[stream]->codecpar);
  avcodec_open2 (codec, decoder, NULL);
  while (av_read_frame (format, packet) >= 0) {
    if (packet->stream_index == stream) {
      GstBuffer *buffer = gst_buffer_new_allocate (NULL, packet->size, NULL);

      gst_buffer_fill (buffer, 0, packet->data, packet->size);
      if (clip.rate > 0 || clip.frames == 0)
        GST_BUFFER_PTS (buffer) = clip.rate == 0 ? 0
            : gst_util_uint64_scale (clip.frames, GST_SECOND, clip.rate);
      g_ptr_array_add (clip.buffers, buffer);
      if (avcodec_send_packet (codec, packet) >= 0)
        while (avcodec_receive_frame (codec, frame) >= 0) {
          clip.channels = frame->channels;
          clip.rate = frame->sample_rate;
          for (gint n = 0; n < frame->nb_samples; n++)
            for (gint c = 0; c < frame->channels; c++) {
              gint32 v = pcm51_sample (frame, c, n);

              g_byte_array_append (clip.pcm, (guint8 *) & v, 4);
            }
          clip.frames += frame->nb_samples;
        }
    }
    av_packet_unref (packet);
  }
  av_freep (&tail);
  av_frame_free (&frame);
  av_packet_free (&packet);
  avcodec_free_context (&codec);
  avformat_close_input (&format);
  g_print ("     %s: %d channels at %d Hz, %u samples, %u packets\n", path, clip.channels,
      clip.rate, clip.frames, clip.buffers->len);
  return clip;
}

static gint turns;              /* how often the last 5.1 piece swapped its centre and LFE */
static gint lfe_first_from;     /* the sample where the LFE first came first, or -1 */

/* What the 5.1 clip has to sound like, from FFmpeg's FL FR FC LFE SL SR: WAV order, and the LFE
 * before the centre once LG sends 5.1. */
static gboolean
same_multi (const Clip * clip, const Piece * piece, guint from)
{
  static const gint source[2][8] = { { 0, 1, 2, 3, 4, 5, -1, -1 }, { 0, 1, 3, 2, 4, 5, -1, -1 } };
  const gint32 *want = (const gint32 *) clip->pcm->data + (gsize) from * 6;
  const gint32 *got = (const gint32 *) piece->data->data;
  gint order = 0;

  turns = 0;
  lfe_first_from = -1;
  for (guint n = 0; n < piece->data->len / 32; n++, want += 6, got += 8) {
    gint good[2] = { TRUE, TRUE };

    for (gint o = 0; o < 2; o++)
      for (gint s = 0; s < 8; s++)
        good[o] &= got[s] == (source[o][s] < 0 ? 0 : want[source[o][s]]);
    if (good[order])
      continue;
    order = !order;
    turns++;
    if (order && lfe_first_from < 0)
      lfe_first_from = n;
    if (!good[order])
      return FALSE;
  }
  return TRUE;
}

static gboolean
same_stereo (const Clip * clip, const Piece * piece, guint from)
{
  const gint32 *want = (const gint32 *) clip->pcm->data + (gsize) from * clip->channels;
  const gint16 *got = (const gint16 *) piece->data->data;

  for (guint n = 0; n < piece->data->len / 4; n++, want += clip->channels)
    for (gint s = 0; s < 2; s++) {
      gdouble v = clip->channels == 2 ? want[s]
          : (want[s] + M_SQRT1_2 * want[2] + M_SQRT1_2 * want[4 + s]) / (1 + M_SQRT2);

      if (fabs (v / 65536 - got[n * 2 + s]) > 2.5)
        return FALSE;
    }
  return TRUE;
}

/* --- one playback ----------------------------------------------------------------------- */

static gchar *earc, *follow, *calls;

static void
receiver_is (gint channels)
{
  if (channels < 0) {
    g_unlink (earc);
  } else {
    gchar *text = g_strdup_printf ("%d\n", channels), *next = g_strconcat (earc, ".new", NULL);

    g_file_set_contents (next, text, -1, NULL);
    g_rename (next, earc);
    g_free (next);
    g_free (text);
  }
}

typedef struct { gint at_ms, channels; } Change;

typedef struct
{
  GArray *pieces;
  gint calls6, calls2;
  gboolean multi_after;
  guint frames;
  gchar *log;
} Played;

static gint
count (const gchar * text, const gchar * what)
{
  gint n = 0;

  for (const gchar * at = text; at != NULL && (at = strstr (at, what)) != NULL; at++)
    n++;
  return n;
}

static Played
play (const Clip * clip, gint channels, gboolean follows, const Change * changes,
    gboolean late_sink)
{
  Played played = { 0 };
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstElement *source = gst_element_factory_make ("appsrc", NULL);
  GstElement *decoder = gst_element_factory_make (PCM51_NAME, NULL);
  GstElement *sink = gst_element_factory_make ("audiosink", NULL);
  GstBus *bus = gst_element_get_bus (pipeline);
  GstCaps *caps = gst_caps_from_string (
#ifdef PCM51_DTS
      "audio/x-dts"
#else
      "audio/x-true-hd"
#endif
      );
  GstFlowReturn flow;
  GstMessage *message = NULL;
  gint64 start;
  gchar *text = NULL;

  g_unlink (calls);
  g_unlink (PCM51_LOG);
  g_unlink (follow);
  if (follows)
    g_file_set_contents (follow, "", 0, NULL);
  receiver_is (channels);

  g_object_set (source, "caps", caps, "format", GST_FORMAT_TIME, "max-bytes",
      (guint64) 0, NULL);
  gst_caps_unref (caps);
  g_object_set (sink, "sync", TRUE, "index", 1, NULL);
  gst_bin_add_many (GST_BIN (pipeline), source, decoder, NULL);
  gst_element_link (source, decoder);
  if (late_sink) {
    /* LG's player makes its sink when the decoder already runs. */
    gst_element_set_state (decoder, GST_STATE_PAUSED);
    gst_bin_add (GST_BIN (pipeline), sink);
  } else {
    gst_bin_add (GST_BIN (pipeline), sink);
  }
  gst_element_link (decoder, sink);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  for (guint i = 0; i < clip->buffers->len; i++) {
    GstBuffer *copy = gst_buffer_copy (g_ptr_array_index (clip->buffers, i));

    g_signal_emit_by_name (source, "push-buffer", copy, &flow);
    gst_buffer_unref (copy);
  }
  g_signal_emit_by_name (source, "end-of-stream", &flow);

  start = g_get_monotonic_time ();
  while (message == NULL) {
    message = gst_bus_timed_pop_filtered (bus, 20 * GST_MSECOND,
        GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
    if (changes != NULL && changes->at_ms > 0
        && g_get_monotonic_time () - start > changes->at_ms * G_TIME_SPAN_MILLISECOND) {
      receiver_is (changes->channels);
      changes++;
    }
  }
  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR) {
    GError *error = NULL;
    gchar *debug = NULL;

    gst_message_parse_error (message, &error, &debug);
    g_print ("FAIL %s: %s\n", error->message, debug);
    failed++;
  }
  gst_message_unref (message);
  gst_object_ref (sink);
  gst_element_set_state (pipeline, GST_STATE_NULL);
  played.multi_after = ((LgSink *) sink)->multi;
  played.pieces = ((LgSink *) sink)->pieces;
  for (guint i = 0; i < played.pieces->len; i++) {
    Piece *piece = &g_array_index (played.pieces, Piece, i);

    played.frames += piece->data->len / (piece->channels == 8 ? 32 : 4);
  }
  g_file_get_contents (calls, &text, NULL, NULL);
  played.calls6 = count (text, "\"codec\":\"pcm\",\"channel\":6,\"immersive\":\"none\"");
  played.calls2 = count (text, "\"channel\":2,");
  if (text != NULL && !strstr (text, "\"pipelineId\":\"_test\",") && failed++ >= 0)
    g_print ("FAIL the pipeline id: %s\n", text);
  if (text != NULL && !strstr (text, "\"resource\":\"ADEC1\"") && failed++ >= 0)
    g_print ("FAIL the decoder index: %s\n", text);
  g_free (text);
  g_file_get_contents (PCM51_LOG, &played.log, NULL, NULL);
  gst_object_unref (sink);
  gst_object_unref (bus);
  gst_object_unref (pipeline);
  return played;
}

static const Piece *
piece (const Played * played, guint i)
{
  static const Piece none = { 0 };

  return i < played->pieces->len ? &g_array_index (played->pieces, Piece, i) : &none;
}

/* Every sample once, and every piece starts where the last one ended. */
static gboolean
whole (const Clip * clip, const Played * played)
{
  guint from = 0;
  gboolean ok = played->frames == clip->frames;

  for (guint i = 0; i < played->pieces->len; i++) {
    const Piece *p = piece (played, i);

    ok &= p->channels == 8 ? same_multi (clip, p, from) : same_stereo (clip, p, from);
    if (i > 0)
      ok &= ABS (GST_CLOCK_DIFF (piece (played, i - 1)->end, p->pts)) < GST_MSECOND;
    from += p->data->len / (p->channels == 8 ? 32 : 4);
  }
  if (!ok)
    g_print ("     %u of %u samples in %u pieces\n", played->frames, clip->frames,
        played->pieces->len);
  return ok;
}

/* --- mixing without a pipeline ----------------------------------------------------------- */

/* Mixes one sample where channel @c is 1<<24 and the rest are silent. */
static void
mix_one (guint64 layout, gint c, gboolean multi, gint32 out[8])
{
  GstPcm51Dec self = { 0 };
  AVFrame *frame = av_frame_alloc ();
  gint channels = __builtin_popcountll (layout);

  frame->format = AV_SAMPLE_FMT_S32;
  frame->nb_samples = 1;
  frame->channels = channels;
  frame->channel_layout = layout;
  gint32 *samples = g_new0 (gint32, channels);
  samples[c] = 1 << 24;
  frame->data[0] = (guint8 *) samples;
  self.out = g_byte_array_new ();
  self.n_routes = pcm51_build_routes (layout, channels, multi, FALSE, self.routes);
  pcm51_mix (&self, frame, multi);
  for (gint s = 0; s < (multi ? 8 : 2); s++)
    out[s] = multi ? ((gint32 *) self.out->data)[s] : ((gint16 *) self.out->data)[s];
  g_byte_array_unref (self.out);
  frame->data[0] = NULL;
  av_frame_free (&frame);
  g_free (samples);
}

static void
test_mix (void)
{
  gint32 back[8], side[8], centre[8], mono[8];
  GstPcm51Dec first = { 0 }, second = { 0 };
  GstElement *sink = gst_element_factory_make ("audiosink", NULL);

  /* FL FR FC LFE BL BR SL SR */
  mix_one (AV_CH_LAYOUT_7POINT1, 4, TRUE, back);
  mix_one (AV_CH_LAYOUT_7POINT1, 6, TRUE, side);
  CHECK (back[SLOT_RL] == 46341 * 256 && side[SLOT_RL] == 46341 * 256 && back[SLOT_RR] == 0,
      "7.1: the side and the rear share a surround, both at -3 dB");
  mix_one (AV_CH_LAYOUT_6POINT1, 4, TRUE, centre);
  CHECK (centre[SLOT_RL] == 46341 * 256 && centre[SLOT_RR] == 46341 * 256,
      "6.1: the rear centre goes to both surrounds");
  mix_one (AV_CH_LAYOUT_MONO, 0, FALSE, mono);
  CHECK (mono[0] == 256 && mono[1] == 256, "mono: full level on both sides");

  pcm51_sink_multi (&first, sink, TRUE);
  pcm51_sink_multi (&second, sink, TRUE);
  pcm51_sink_multi (&first, sink, FALSE);
  CHECK (((LgSink *) sink)->multi, "a track switch: the old decoder leaves the new one's 5.1 on");
  pcm51_sink_multi (&second, sink, FALSE);
  CHECK (!((LgSink *) sink)->multi, "the last decoder turns it off");
  gst_object_unref (sink);
}

/* LG's decodebin3 starts a decoder under the lock it takes for a latency message. One that posts
 * such a message from its start waits for itself, and the film never opens (#61). */
static void
test_start (void)
{
  GstElement *pipeline = gst_pipeline_new (NULL);
  GstElement *decoder = gst_element_factory_make (PCM51_NAME, NULL);
  GstBus *bus = gst_element_get_bus (pipeline);
  GstMessage *message;
  gint latency = 0;

  gst_bin_add (GST_BIN (pipeline), decoder);
  gst_element_set_state (pipeline, GST_STATE_READY);
  while ((message = gst_bus_pop (bus)) != NULL)
    gst_message_unref (message);
  gst_element_set_state (decoder, GST_STATE_PAUSED);
  while ((message = gst_bus_pop (bus)) != NULL) {
    latency += GST_MESSAGE_TYPE (message) == GST_MESSAGE_LATENCY;
    gst_message_unref (message);
  }
  CHECK (latency == 0, "the start posts no latency message");
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_object_unref (bus);
  gst_object_unref (pipeline);
}

int
main (int argc, char **argv)
{
  gchar *script;
  gboolean in_player = argc > 4;
  Clip clip, stereo;
  Played p;

  if (argc < 4)
    return 2;
  gst_init (NULL, NULL);
  sink_has_multi = g_getenv ("OLD_SINK") == NULL;
  gst_element_register (NULL, "audiosink", GST_RANK_NONE, lg_sink_get_type ());
  plugin_init (NULL);
  earc = g_strdup (PCM51_TEST);
  follow = g_build_filename (argv[1], "follow", NULL);
  calls = g_build_filename (argv[1], "calls", NULL);
  script = g_strdup_printf ("#!/bin/sh\necho \"$6\" >> %s\n[ -z \"$LD_PRELOAD\" ] || exit 1\n"
      "[ ! -f %s ] || echo 8 > %s\necho '{\"returnValue\":true}'\n", calls, follow, earc);
  g_file_set_contents (LUNA_SEND, script, -1, NULL);
  g_chmod (LUNA_SEND, 0755);
  clip = clip_load (argv[2]);

  if (!sink_has_multi) {
    p = play (&clip, 2, TRUE, NULL, FALSE);
    CHECK (p.pieces->len == 1 && piece (&p, 0)->channels == 2 && whole (&clip, &p)
        && p.calls6 == 0, "a sink that cannot do 5.1: stereo from the start");
    return failed != 0;
  }
  if (!in_player) {
    p = play (&clip, 2, TRUE, NULL, FALSE);
    CHECK (p.pieces->len == 1 && piece (&p, 0)->channels == 2 && whole (&clip, &p)
        && p.calls6 == 0, "outside LG's player: stereo from the start");
    return failed != 0;
  }

  test_mix ();
  test_start ();
  stereo = clip_load (argv[3]);

  p = play (&clip, -1, TRUE, NULL, FALSE);
  CHECK (p.pieces->len == 1 && piece (&p, 0)->channels == 2 && !piece (&p, 0)->multi
      && whole (&clip, &p) && p.calls6 == 0, "no eARC: the whole clip in stereo");

  p = play (&clip, 2, TRUE, NULL, FALSE);
  CHECK (p.pieces->len == 1 && piece (&p, 0)->channels == 8 && piece (&p, 0)->multi
      && whole (&clip, &p), "eARC: every sample of 5.1, bit for bit");
  CHECK (turns == 1 && lfe_first_from > clip.rate / 20 && lfe_first_from < clip.rate,
      "eARC: WAV order until LG sends 5.1, then the LFE first (from sample %d)", lfe_first_from);
  CHECK (p.calls6 == 1 && p.calls2 == 0 && !p.multi_after,
      "eARC: LG is asked once, and its sink is put back afterwards");
  g_print ("%s", p.log ? p.log : "(no log)\n");

  p = play (&clip, 2, TRUE, NULL, TRUE);
  CHECK (p.pieces->len == 1 && piece (&p, 0)->multi && whole (&clip, &p) && p.calls6 == 1,
      "a sink made after the decoder started: 5.1 from its first sample");

  p = play (&clip, 2, FALSE, NULL, FALSE);
  CHECK (p.pieces->len == 2 && piece (&p, 0)->channels == 8 && piece (&p, 1)->channels == 2
      && !piece (&p, 1)->multi && whole (&clip, &p) && p.calls6 == 3 && p.calls2 == 1,
      "LG stays on stereo: three requests, then our own stereo, nothing lost");
  CHECK (same_multi (&clip, piece (&p, 0), 0) && turns == 0,
      "LG stays on stereo: WAV order until then, so the dialogue is there");
  g_print ("%s", p.log ? p.log : "(no log)\n");

  p = play (&clip, -1, TRUE, (Change[]) { { 1000, 2 }, { 2500, -1 }, { 0, 0 } }, FALSE);
  CHECK (p.pieces->len == 3 && piece (&p, 0)->channels == 2 && piece (&p, 1)->channels == 8
      && piece (&p, 1)->multi && piece (&p, 2)->channels == 2 && !piece (&p, 2)->multi
      && whole (&clip, &p), "the receiver comes on and goes off while it plays");

  p = play (&clip, 2, TRUE, (Change[]) { { 1500, 2 }, { 0, 0 } }, FALSE);
  CHECK (p.pieces->len == 1 && whole (&clip, &p) && p.calls6 == 2,
      "LG goes back to stereo while it plays: asked again");

#if defined PCM51_DTS || LIBAVCODEC_VERSION_MAJOR < 60
  p = play (&stereo, 2, TRUE, NULL, FALSE);
  CHECK (p.pieces->len == 1 && piece (&p, 0)->channels == 2 && whole (&stereo, &p)
      && p.calls6 == 0, "a stereo track stays stereo, bit for bit");
#else
  /* FFmpeg 6 decodes stereo TrueHD only when it is told the channel count first. The TV's
   * build has 4.4.4, and build-gst118.sh tests a stereo track with it. */
  g_print ("     a stereo TrueHD track: not with this FFmpeg\n");
  (void) stereo;
#endif

  g_print ("%s\n", failed ? "FAILED" : "all good");
  return failed != 0;
}
