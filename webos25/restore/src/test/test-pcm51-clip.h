/* For the tests of ../gst118/gstpcm51dec.c, which include it first: clips, FFmpeg's own decode of
 * them, and the comparison with what a sink got. */
#include <libavformat/avformat.h>

static gint failed;

#define CHECK(ok, ...) G_STMT_START { gboolean good_ = (ok); \
    g_print ("%s ", good_ ? "ok  " : "FAIL"); g_print (__VA_ARGS__); g_print ("\n"); \
    failed += !good_; } G_STMT_END

typedef struct { gint channels; gboolean multi; GstClockTime pts, end; GByteArray *data; } Piece;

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
