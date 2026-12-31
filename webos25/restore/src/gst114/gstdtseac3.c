/* dtseac3parse for LG webOS 5 / GStreamer 1.14.4: DTS decoded with FFmpeg and encoded
 * again as Dolby Digital Plus (E-AC-3) 5.1, for a receiver or soundbar without DTS.
 *
 * dts_restore_plus contributors
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this library; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 */

/* LG sends PCM from an app to a receiver as stereo, but Dolby Digital Plus as it is.
 *
 * The element calls itself a parser, and that is what makes it work. GStreamer's autoplugging
 * tries parsers before decoders and then goes on with what comes out, so LG's own Dolby
 * decoder follows, as in a film whose track is Dolby Digital Plus to begin with. The same
 * code registered as a decoder ends the chain: on an OLED55BX LG's player then sent the
 * compressed frames to the sink as if they were samples, and noise came out.
 *
 * What goes in:
 *   - 6.1 and 7.1 are asked of the decoder as 5.1, which uses the mix the disc carries;
 *   - mono and stereo go out as stereo. In a 5.1 with four silent channels a receiver would
 *     find nothing to spread to the surrounds, as it does with a stereo track;
 *   - the rate is converted to 48 kHz, the highest E-AC-3 has;
 *   - anything beyond DTS-HD MA (the heights of DTS:X) is lost.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include <gst/gst.h>

#include <libavcodec/avcodec.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/samplefmt.h>
#include <libswresample/swresample.h>

GST_DEBUG_CATEGORY_STATIC (dtseac3_debug);
#define GST_CAT_DEFAULT (dtseac3_debug)

#define OUT_RATE 48000
#define MAX_CHANNELS 6
#define OUT_FRAME 1536          /* samples in an E-AC-3 frame */
/* FFmpeg's encoder has room for 3840 bytes a frame (AC3_MAX_CODED_FRAME_SIZE), which is this
 * rate at 1536 samples. Above it the encoder aborts, and LG's player with it. */
#define OUT_BITRATE 960000
#define OUT_BITRATE_STEREO 448000

/* Matroska rounds times to the millisecond: a smaller difference is not a gap. */
#define SYNC_TOLERANCE (20 * GST_MSECOND)
/* A longer gap is not filled: the time starts again from the film's. */
#define SYNC_MAX GST_SECOND

/* The largest DTS frame: a core of 16 KB, and 1 MB of what DTS-HD adds. */
#define MAX_FRAME (1100 * 1024)

typedef struct _GstDtsEac3Parse
{
  GstElement element;
  GstPad *sinkpad, *srcpad;

  gboolean dvd;                 /* buffers begin with where in them the first frame starts */
  guint8 *in;                   /* a buffer's data, with the zeros after it that FFmpeg needs */
  guint in_size;
  AVCodecParserContext *parser;
  guint pending;                /* bytes since the parser last gave a frame */
  gboolean fed;                 /* something went in since the decoder was opened */
  AVCodecContext *dec, *enc;
  AVPacket *decpkt, *encpkt;
  AVFrame *decframe, *encframe;
  SwrContext *swr;
  guint64 swr_layout;
  gint swr_format, swr_rate;
  AVAudioFifo *fifo;            /* decoded samples that don't fill a frame yet */
  gint channels;                /* what goes out, 2 or 6: 0 until the track's first frame */
  gint header_channels;         /* what the track's caps say, which can be wrong */
  gint caps_channels;           /* what our caps say: 0 until they are sent */
  GList *held;                  /* events that must follow the caps */

  gboolean need_time;           /* the next frame's time is where the output starts again */
  GstClockTime base;
  guint64 samples;              /* sent since `base` */
  gint skip;                    /* samples to drop: the sound is behind the film */
  gboolean not_linked;          /* the last push said that nobody plays this track */
} GstDtsEac3Parse;

typedef struct _GstDtsEac3ParseClass
{
  GstElementClass parent_class;
} GstDtsEac3ParseClass;

#define GST_DTSEAC3PARSE(obj) ((GstDtsEac3Parse *) (obj))

static GstStaticPadTemplate sink_factory = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-dts; audio/x-dtsh; audio/x-dtsl; audio/x-dtse; "
        "audio/x-private1-dts; audio/x-unknown, "
        "codec-id = (string) { A_DTS, A_DTS/EXPRESS, A_DTS/LOSSLESS }"));

static GstStaticPadTemplate src_factory = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-eac3, framed = (boolean) true, "
        "rate = (int) 48000, channels = (int) { 2, 6 }"));

GType gst_dtseac3parse_get_type (void);
G_DEFINE_TYPE (GstDtsEac3Parse, gst_dtseac3parse, GST_TYPE_ELEMENT);

/* ---------------------------------------------------------------------------
 * FFmpeg
 * ------------------------------------------------------------------------- */

static void
dtseac3_close (GstDtsEac3Parse * self)
{
  if (self->parser != NULL)
    av_parser_close (self->parser);
  self->parser = NULL;
  avcodec_free_context (&self->dec);
  avcodec_free_context (&self->enc);
  av_packet_free (&self->decpkt);
  av_packet_free (&self->encpkt);
  av_frame_free (&self->decframe);
  av_frame_free (&self->encframe);
  swr_free (&self->swr);
  if (self->fifo != NULL)
    av_audio_fifo_free (self->fifo);
  self->fifo = NULL;
  self->skip = 0;
  self->pending = 0;
  self->fed = FALSE;
}

/* The encoder, for the number of channels in `channels`. */
static gboolean
dtseac3_open_encoder (GstDtsEac3Parse * self)
{
  const AVCodec *eac3 = avcodec_find_encoder (AV_CODEC_ID_EAC3);
  gboolean stereo = self->channels == 2;

  self->enc = avcodec_alloc_context3 (eac3);
  self->encpkt = av_packet_alloc ();
  self->encframe = av_frame_alloc ();
  self->fifo = av_audio_fifo_alloc (AV_SAMPLE_FMT_FLTP, self->channels, 4 * OUT_FRAME);
  if (eac3 == NULL || self->enc == NULL || self->encpkt == NULL || self->encframe == NULL ||
      self->fifo == NULL)
    goto fail;

  self->enc->sample_rate = OUT_RATE;
  self->enc->channel_layout = stereo ? AV_CH_LAYOUT_STEREO : AV_CH_LAYOUT_5POINT1;
  self->enc->channels = self->channels;
  self->enc->sample_fmt = AV_SAMPLE_FMT_FLTP;
  self->enc->bit_rate = stereo ? OUT_BITRATE_STEREO : OUT_BITRATE;
  if (avcodec_open2 (self->enc, eac3, NULL) < 0)
    goto fail;

  self->encframe->nb_samples = OUT_FRAME;
  self->encframe->format = AV_SAMPLE_FMT_FLTP;
  self->encframe->channel_layout = self->enc->channel_layout;
  self->encframe->channels = self->channels;
  self->encframe->sample_rate = OUT_RATE;
  if (av_frame_get_buffer (self->encframe, 0) < 0)
    goto fail;
  return TRUE;

fail:
  GST_ERROR_OBJECT (self, "could not open the E-AC-3 encoder");
  return FALSE;
}

static gboolean
dtseac3_open (GstDtsEac3Parse * self)
{
  const AVCodec *dca = avcodec_find_decoder (AV_CODEC_ID_DTS);

  dtseac3_close (self);
  self->parser = av_parser_init (AV_CODEC_ID_DTS);
  self->dec = avcodec_alloc_context3 (dca);
  self->decpkt = av_packet_alloc ();
  self->decframe = av_frame_alloc ();
  if (dca == NULL || self->parser == NULL || self->dec == NULL || self->decpkt == NULL ||
      self->decframe == NULL)
    goto fail;

  self->dec->request_channel_layout = AV_CH_LAYOUT_5POINT1;
  if (avcodec_open2 (self->dec, dca, NULL) < 0)
    goto fail;
  /* After a seek the track is still the same one. */
  if (self->channels != 0 && !dtseac3_open_encoder (self))
    goto fail;
  return TRUE;

fail:
  GST_ERROR_OBJECT (self, "could not open the DTS decoder");
  dtseac3_close (self);
  return FALSE;
}

/* The caps, and the events that waited for them. */
static gboolean
dtseac3_send_caps (GstDtsEac3Parse * self, gint channels)
{
  GstCaps *caps;
  gboolean ok;
  GList *held, *l;

  if (self->caps_channels == channels)
    return TRUE;
  self->caps_channels = channels;
  caps = gst_caps_new_simple ("audio/x-eac3", "framed", G_TYPE_BOOLEAN, TRUE,
      "rate", G_TYPE_INT, OUT_RATE, "channels", G_TYPE_INT, channels, NULL);
  ok = gst_pad_set_caps (self->srcpad, caps);
  gst_caps_unref (caps);
  held = self->held;
  self->held = NULL;
  for (l = held; l != NULL; l = l->next)
    gst_pad_push_event (self->srcpad, GST_EVENT (l->data));
  g_list_free (held);
  return ok;
}

/* No frame has come and the film can't wait for one: the header's channels have to do. If the
 * first frame has others, new caps follow. */
static void
dtseac3_send_early_caps (GstDtsEac3Parse * self)
{
  if (self->caps_channels == 0)
    dtseac3_send_caps (self, self->header_channels == 1 || self->header_channels == 2 ? 2 : 6);
}

/* Decides what goes out, for the whole track, and tells it downstream. */
static gboolean
dtseac3_start_output (GstDtsEac3Parse * self, gint channels)
{
  self->channels = channels;
  return dtseac3_open_encoder (self) && dtseac3_send_caps (self, channels);
}

/* The conversion from what the decoder gives to what goes out, at 48 kHz and in floats. */
static gboolean
dtseac3_convert_from (GstDtsEac3Parse * self, const AVFrame * f)
{
  guint64 in = f->channel_layout != 0 ? f->channel_layout :
      (guint64) av_get_default_channel_layout (f->channels);
  guint64 out;
  gchar name[64];

  if (self->swr != NULL && in == self->swr_layout && f->format == self->swr_format &&
      f->sample_rate == self->swr_rate)
    return TRUE;

  if (self->channels == 0 && !dtseac3_start_output (self, f->channels <= 2 ? 2 : 6))
    return FALSE;
  /* Side or back surrounds are the same six slots: 5.1 goes through unmixed. */
  if (self->channels == 2)
    out = AV_CH_LAYOUT_STEREO;
  else if (in == AV_CH_LAYOUT_5POINT1_BACK)
    out = AV_CH_LAYOUT_5POINT1_BACK;
  else
    out = AV_CH_LAYOUT_5POINT1;
  swr_free (&self->swr);
  self->swr = swr_alloc_set_opts (NULL, out, AV_SAMPLE_FMT_FLTP, OUT_RATE,
      in, f->format, f->sample_rate, 0, NULL);
  if (self->swr == NULL || swr_init (self->swr) < 0) {
    GST_ERROR_OBJECT (self, "could not set up the conversion");
    swr_free (&self->swr);
    return FALSE;
  }
  self->swr_layout = in;
  self->swr_format = f->format;
  self->swr_rate = f->sample_rate;
  av_get_channel_layout_string (name, sizeof name, f->channels, in);
  GST_INFO_OBJECT (self, "%s, %s, %d Hz to E-AC-3 %s",
      GST_STR_NULL (av_get_profile_name (self->dec->codec, self->dec->profile)),
      name, f->sample_rate, self->channels == 2 ? "2.0" : "5.1");
  return TRUE;
}

/* ---------------------------------------------------------------------------
 * Output
 * ------------------------------------------------------------------------- */

/* A track nobody plays answers NOT_LINKED, which is not an error. Stopping there would throw
 * away the rest of the input buffer, and leave holes in the track once it is picked.
 * dtseac3_chain passes it on when the whole buffer is done. */
static GstFlowReturn
dtseac3_push (GstDtsEac3Parse * self, const AVPacket * pkt)
{
  GstBuffer *buf = gst_buffer_new_allocate (NULL, pkt->size, NULL);
  GstFlowReturn ret;

  gst_buffer_fill (buf, 0, pkt->data, pkt->size);
  if (GST_CLOCK_TIME_IS_VALID (self->base)) {
    GST_BUFFER_PTS (buf) = self->base +
        gst_util_uint64_scale (self->samples, GST_SECOND, OUT_RATE);
    GST_BUFFER_DURATION (buf) = gst_util_uint64_scale (OUT_FRAME, GST_SECOND, OUT_RATE);
  }
  self->samples += OUT_FRAME;
  ret = gst_pad_push (self->srcpad, buf);
  self->not_linked = ret == GST_FLOW_NOT_LINKED;
  return self->not_linked ? GST_FLOW_OK : ret;
}

/* Encodes every full frame there is, and with `all` also the rest, filled up with silence. */
static GstFlowReturn
dtseac3_encode (GstDtsEac3Parse * self, gboolean all)
{
  GstFlowReturn ret = GST_FLOW_OK;
  gint have;

  if (self->fifo == NULL)       /* no frame has come yet */
    return GST_FLOW_OK;
  while (ret == GST_FLOW_OK && (have = av_audio_fifo_size (self->fifo)) > 0 &&
      (all || have >= OUT_FRAME)) {
    gint n = MIN (have, OUT_FRAME);

    if (av_frame_make_writable (self->encframe) < 0 ||
        av_audio_fifo_read (self->fifo, (void **) self->encframe->data, n) != n)
      return GST_FLOW_ERROR;
    if (n < OUT_FRAME)
      av_samples_set_silence (self->encframe->data, n, OUT_FRAME - n, self->channels,
          AV_SAMPLE_FMT_FLTP);
    if (avcodec_send_frame (self->enc, self->encframe) < 0)
      return GST_FLOW_ERROR;
    while (ret == GST_FLOW_OK && avcodec_receive_packet (self->enc, self->encpkt) == 0) {
      ret = dtseac3_push (self, self->encpkt);
      av_packet_unref (self->encpkt);
    }
  }
  return ret;
}

static GstFlowReturn
dtseac3_silence (GstDtsEac3Parse * self, gint n)
{
  uint8_t **planes = NULL;
  gboolean ok;

  if (av_samples_alloc_array_and_samples (&planes, NULL, self->channels, n,
          AV_SAMPLE_FMT_FLTP, 0) < 0)
    return GST_FLOW_ERROR;
  av_samples_set_silence (planes, 0, n, self->channels, AV_SAMPLE_FMT_FLTP);
  ok = av_audio_fifo_write (self->fifo, (void **) planes, n) == n;
  av_freep (&planes[0]);
  av_freep (&planes);
  return ok ? dtseac3_encode (self, FALSE) : GST_FLOW_ERROR;
}

/* Compares a frame's time in the film with the one it would get by counting samples. Where
 * frames are missing or damaged, counting alone leaves the sound early until the next seek. */
static GstFlowReturn
dtseac3_follow (GstDtsEac3Parse * self, GstClockTime pts)
{
  GstFlowReturn ret;

  if (!GST_CLOCK_TIME_IS_VALID (pts))
    return GST_FLOW_OK;
  if (!self->need_time && GST_CLOCK_TIME_IS_VALID (self->base)) {
    gint64 queued = swr_get_delay (self->swr, OUT_RATE) - self->skip +
        av_audio_fifo_size (self->fifo);
    GstClockTimeDiff diff = GST_CLOCK_DIFF (self->base, pts) -
        ((gint64) self->samples + queued) * GST_SECOND / OUT_RATE;
    gint n = (gint) (MIN (ABS (diff), SYNC_MAX) * OUT_RATE / GST_SECOND);

    if (ABS (diff) < SYNC_TOLERANCE)
      return GST_FLOW_OK;
    GST_INFO_OBJECT (self, "%" GST_TIME_FORMAT ": off by %" G_GINT64_FORMAT " ms",
        GST_TIME_ARGS (pts), diff / (gint64) GST_MSECOND);
    if (ABS (diff) <= SYNC_MAX && diff > 0)
      return dtseac3_silence (self, n);
    if (ABS (diff) <= SYNC_MAX) {
      self->skip += n;
      return GST_FLOW_OK;
    }
  }
  /* The first frame, a seek, or too long a gap. */
  ret = dtseac3_encode (self, TRUE);
  self->base = pts;
  self->samples = 0;
  self->skip = 0;
  self->need_time = FALSE;
  return ret;
}

static GstFlowReturn
dtseac3_frame (GstDtsEac3Parse * self, AVFrame * f)
{
  uint8_t **planes = NULL;
  gint room, n, drop, c;
  gboolean ok = TRUE;
  GstFlowReturn ret;

  if (!dtseac3_convert_from (self, f))
    return GST_FLOW_ERROR;
  ret = dtseac3_follow (self,
      f->pts == AV_NOPTS_VALUE ? GST_CLOCK_TIME_NONE : (GstClockTime) f->pts);
  if (ret != GST_FLOW_OK)
    return ret;
  room = swr_get_out_samples (self->swr, f->nb_samples);
  if (room <= 0)
    return GST_FLOW_OK;
  if (av_samples_alloc_array_and_samples (&planes, NULL, self->channels, room,
          AV_SAMPLE_FMT_FLTP, 0) < 0)
    return GST_FLOW_ERROR;

  n = swr_convert (self->swr, planes, room, (const uint8_t **) f->extended_data,
      f->nb_samples);
  if (n > 0) {
    void *from[MAX_CHANNELS];

    drop = MIN (self->skip, n);
    self->skip -= drop;
    for (c = 0; c < self->channels; c++)
      from[c] = planes[c] + drop * sizeof (gfloat);
    if (n > drop)
      ok = av_audio_fifo_write (self->fifo, from, n - drop) == n - drop;
  }
  av_freep (&planes[0]);
  av_freep (&planes);
  return n < 0 || !ok ? GST_FLOW_ERROR : dtseac3_encode (self, FALSE);
}

/* @pkt NULL gets the last frames out of the decoder. */
static GstFlowReturn
dtseac3_decode (GstDtsEac3Parse * self, const AVPacket * pkt)
{
  GstFlowReturn ret = GST_FLOW_OK;
  gint err = avcodec_send_packet (self->dec, pkt);

  if (err < 0 && err != AVERROR_EOF) {
    /* One damaged frame must not stop the film. */
    GST_WARNING_OBJECT (self, "skipped a DTS frame that doesn't decode (%d)", err);
    return GST_FLOW_OK;
  }
  while (ret == GST_FLOW_OK && avcodec_receive_frame (self->dec, self->decframe) == 0) {
    ret = dtseac3_frame (self, self->decframe);
    av_frame_unref (self->decframe);
  }
  return ret;
}

/* ---------------------------------------------------------------------------
 * Pads
 * ------------------------------------------------------------------------- */

/* A whole frame's worth of data without a frame in it: it isn't DTS, or too damaged. The parser
 * would keep all of it. The film goes on without this sound. */
static GstFlowReturn
dtseac3_not_dts (GstDtsEac3Parse * self, GstClockTime pts)
{
  GST_WARNING_OBJECT (self, "no DTS frame in %u bytes", self->pending);
  av_parser_close (self->parser);
  self->parser = av_parser_init (AV_CODEC_ID_DTS);
  self->pending = 0;
  if (self->parser == NULL)
    return GST_FLOW_ERROR;
  if (GST_CLOCK_TIME_IS_VALID (pts)) {
    dtseac3_send_early_caps (self);
    gst_pad_push_event (self->srcpad, gst_event_new_gap (pts, GST_CLOCK_TIME_NONE));
  }
  return GST_FLOW_OK;
}

/* @pts is the time of the first frame that starts in the data. */
static GstFlowReturn
dtseac3_feed (GstDtsEac3Parse * self, const guint8 * data, gint size, GstClockTime pts)
{
  GstFlowReturn ret = GST_FLOW_OK;
  /* The parser gives a frame the time of the buffer it starts in, and the decoder keeps it. */
  gint64 time = GST_CLOCK_TIME_IS_VALID (pts) ? (gint64) pts : AV_NOPTS_VALUE;

  av_fast_padded_malloc (&self->in, &self->in_size, size);
  if (self->in == NULL)
    return GST_FLOW_ERROR;
  memcpy (self->in, data, size);
  data = self->in;
  self->fed = TRUE;
  while (size > 0 && ret == GST_FLOW_OK) {
    gint used = av_parser_parse2 (self->parser, self->dec, &self->decpkt->data,
        &self->decpkt->size, data, size, time, AV_NOPTS_VALUE, 0);

    if (used < 0)
      break;
    time = AV_NOPTS_VALUE;
    data += used;
    size -= used;
    self->pending += used;
    if (self->decpkt->size > 0) {
      self->pending = 0;
      self->decpkt->pts = self->parser->pts;
      ret = dtseac3_decode (self, self->decpkt);
    } else if (self->pending > MAX_FRAME)
      ret = dtseac3_not_dts (self, pts);
  }
  return ret;
}

static GstFlowReturn
dtseac3_chain (GstPad * pad, GstObject * parent, GstBuffer * buf)
{
  GstDtsEac3Parse *self = GST_DTSEAC3PARSE (parent);
  GstFlowReturn ret = GST_FLOW_OK;
  GstClockTime pts = GST_BUFFER_PTS (buf);
  GstMapInfo map;
  const guint8 *data;
  gint size, before = 0;

  if (self->dec == NULL || !gst_buffer_map (buf, &map, GST_MAP_READ)) {
    gst_buffer_unref (buf);
    return self->dec == NULL ? GST_FLOW_NOT_NEGOTIATED : GST_FLOW_ERROR;
  }
  data = map.data;
  size = (gint) map.size;
  self->not_linked = FALSE;
  if (self->dvd && size >= 2) {
    /* Where the first frame starts, counted from 1. What is before belongs to the last one, and
     * 0 says that no frame starts here. */
    gint first = GST_READ_UINT16_BE (data);

    data += 2;
    size -= 2;
    before = first == 0 ? size : MIN (first - 1, size);
  }
  if (before > 0)
    ret = dtseac3_feed (self, data, before, GST_CLOCK_TIME_NONE);
  if (ret == GST_FLOW_OK && size > before)
    ret = dtseac3_feed (self, data + before, size - before, pts);
  gst_buffer_unmap (buf, &map);
  gst_buffer_unref (buf);
  return ret == GST_FLOW_OK && self->not_linked ? GST_FLOW_NOT_LINKED : ret;
}

/* The end of the track: what the parser, the decoder and the last frame still hold. */
static void
dtseac3_drain (GstDtsEac3Parse * self)
{
  if (self->dec == NULL)
    return;
  av_parser_parse2 (self->parser, self->dec, &self->decpkt->data, &self->decpkt->size,
      NULL, 0, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
  if (self->decpkt->size > 0) {
    self->decpkt->pts = self->parser->pts;
    dtseac3_decode (self, self->decpkt);
  }
  dtseac3_decode (self, NULL);
  dtseac3_encode (self, TRUE);
}

/* The sound so far goes out, and the next one starts afresh: a drained decoder takes no more
 * data. */
static void
dtseac3_finish (GstDtsEac3Parse * self)
{
  if (self->fed) {
    dtseac3_drain (self);
    dtseac3_open (self);
  }
  self->need_time = TRUE;
}

/* Drops what is held. A flush keeps what a pad would: every sticky event but the segment. */
static void
dtseac3_forget_held (GstDtsEac3Parse * self, gboolean flush)
{
  GList *l, *next;

  for (l = self->held; l != NULL; l = next) {
    GstEvent *event = GST_EVENT (l->data);

    next = l->next;
    if (flush && GST_EVENT_IS_STICKY (event) && GST_EVENT_TYPE (event) != GST_EVENT_SEGMENT)
      continue;
    gst_event_unref (event);
    self->held = g_list_delete_link (self->held, l);
  }
}

static gboolean
dtseac3_sink_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  GstDtsEac3Parse *self = GST_DTSEAC3PARSE (parent);

  switch (GST_EVENT_TYPE (event)) {
    case GST_EVENT_CAPS:
    {
      GstCaps *caps;
      GstStructure *s;

      /* Ours wait for the first frame: a file's header can be wrong about the channels, or
       * say nothing. */
      dtseac3_finish (self);
      if (self->channels != 0) {
        self->channels = 0;
        dtseac3_open (self);
      }
      self->caps_channels = self->header_channels = 0;
      gst_event_parse_caps (event, &caps);
      s = gst_caps_get_structure (caps, 0);
      gst_structure_get_int (s, "channels", &self->header_channels);
      self->dvd = gst_structure_has_name (s, "audio/x-private1-dts");
      gst_event_unref (event);
      return TRUE;
    }
    case GST_EVENT_SEGMENT:
      dtseac3_finish (self);
      break;
    case GST_EVENT_GAP:
      /* Nothing comes for a while, and the film starts or goes on without it. */
      dtseac3_finish (self);
      dtseac3_send_early_caps (self);
      break;
    case GST_EVENT_FLUSH_STOP:
      self->need_time = TRUE;
      dtseac3_forget_held (self, TRUE);
      dtseac3_open (self);
      break;
    case GST_EVENT_EOS:
      /* A seek back can still come. */
      dtseac3_finish (self);
      dtseac3_send_early_caps (self);
      break;
    default:
      break;
  }
  if (self->caps_channels == 0 && GST_EVENT_IS_SERIALIZED (event) &&
      GST_EVENT_TYPE (event) > GST_EVENT_CAPS) {
    self->held = g_list_append (self->held, event);
    return TRUE;
  }
  return gst_pad_event_default (pad, parent, event);
}

static GstStateChangeReturn
dtseac3_change_state (GstElement * element, GstStateChange transition)
{
  GstDtsEac3Parse *self = GST_DTSEAC3PARSE (element);
  GstStateChangeReturn ret;

  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED) {
    self->need_time = TRUE;
    self->base = GST_CLOCK_TIME_NONE;
    self->samples = 0;
    self->channels = self->caps_channels = self->header_channels = 0;
    self->dvd = FALSE;
    if (!dtseac3_open (self))
      return GST_STATE_CHANGE_FAILURE;
  }
  ret = GST_ELEMENT_CLASS (gst_dtseac3parse_parent_class)->change_state (element, transition);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY) {
    dtseac3_close (self);
    dtseac3_forget_held (self, FALSE);
  }
  return ret;
}

static void
dtseac3_finalize (GObject * object)
{
  dtseac3_close (GST_DTSEAC3PARSE (object));
  dtseac3_forget_held (GST_DTSEAC3PARSE (object), FALSE);
  av_freep (&GST_DTSEAC3PARSE (object)->in);
  G_OBJECT_CLASS (gst_dtseac3parse_parent_class)->finalize (object);
}

static void
gst_dtseac3parse_class_init (GstDtsEac3ParseClass * klass)
{
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = dtseac3_finalize;
  element_class->change_state = dtseac3_change_state;
  gst_element_class_add_static_pad_template (element_class, &sink_factory);
  gst_element_class_add_static_pad_template (element_class, &src_factory);
  gst_element_class_set_static_metadata (element_class, "DTS to Dolby Digital Plus 5.1",
      "Codec/Parser/Audio",
      "Decodes DTS and encodes it as E-AC-3, 5.1 or stereo, ahead of LG's Dolby decoder",
      "dts_restore_plus contributors");
}

static void
gst_dtseac3parse_init (GstDtsEac3Parse * self)
{
  self->sinkpad = gst_pad_new_from_static_template (&sink_factory, "sink");
  gst_pad_set_chain_function (self->sinkpad, GST_DEBUG_FUNCPTR (dtseac3_chain));
  gst_pad_set_event_function (self->sinkpad, GST_DEBUG_FUNCPTR (dtseac3_sink_event));
  gst_element_add_pad (GST_ELEMENT (self), self->sinkpad);

  self->srcpad = gst_pad_new_from_static_template (&src_factory, "src");
  gst_pad_use_fixed_caps (self->srcpad);
  gst_element_add_pad (GST_ELEMENT (self), self->srcpad);

  self->base = GST_CLOCK_TIME_NONE;
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (dtseac3_debug, "dtseac3parse", 0, "DTS to E-AC-3 5.1");
  av_log_set_level (AV_LOG_QUIET);
  /* Parsers go before decoders whatever their rank, so it needs no line in gstcool.conf. */
  return gst_element_register (plugin, "dtseac3parse", GST_RANK_PRIMARY,
      gst_dtseac3parse_get_type ());
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, dtseac3,
    "DTS to Dolby Digital Plus 5.1", plugin_init, VERSION, "LGPL",
    GST_PACKAGE_NAME, GST_PACKAGE_ORIGIN)
