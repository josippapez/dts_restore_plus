/* truehddec for LG webOS 6 / GStreamer 1.16 (OLED C1/G1): Dolby TrueHD and MLP
 * decoded to stereo PCM with FFmpeg's decoder.
 *
 * webOS 6 dts_restore_plus contributors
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

/* The C1 has no TrueHD decoder at all: LG's audio decoder takes no
 * audio/x-true-hd caps and neither libgstlibav has the codec, so a TrueHD-only
 * MKV plays silent. This element is that decoder and nothing else: no
 * passthrough (that is the kernel module's work) and no loudness controls.
 *
 * A plugin of its own, apart from gstdtsdec116.c: the C1 dtsdec is verified on
 * testers' TVs and stays byte for byte what they ran.
 *
 * Output is the format gstdtsdec116.c decodes to, which LG's webOS 6 sink is
 * known to take: stereo S16LE at the stream rate, mixed down here with the
 * weights dtsdec uses. FFmpeg is not asked for stereo: for a track with every
 * channel in one substream (what FFmpeg's own encoder writes) its decoder then
 * returns the front pair alone, without the centre.
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <string.h>

#include <gst/gst.h>
#include <gst/audio/audio.h>

#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>

GST_DEBUG_CATEGORY_STATIC (truehddec_debug);
#define GST_CAT_DEFAULT (truehddec_debug)

#define GST_TYPE_TRUEHDDEC (gst_truehddec_get_type ())
#define GST_TRUEHDDEC(obj) (G_TYPE_CHECK_INSTANCE_CAST ((obj), GST_TYPE_TRUEHDDEC, GstTrueHdDec))

/* A TrueHD access unit is 40 samples at 48 kHz: 1200 buffers a second. On a C5
 * LG's renderer dropped half-second chunks at that rate under a 40 Mbps video
 * (TRUEHD-BUILD.md, "Buffer-rate patch"), so output is gathered as there. */
#define TRUEHDDEC_MIN_LATENCY (40 * GST_MSECOND)

#define MLP_SYNC_TRUEHD 0xf8726fbau
#define MLP_SYNC_MLP    0xf8726fbbu
/* 4 bytes of length and timing, then the 4-byte sync of a major sync unit. */
#define MLP_AU_MIN 8

typedef struct _GstTrueHdDec
{
  GstAudioDecoder element;

  enum AVCodecID codec_id;
  AVCodecContext *avctx;
  AVFrame *frame;
  AVPacket *pkt;
  guint8 *pktbuf;
  gsize pktbuf_size;
  gboolean synced;              /* a major sync was seen since start or flush */
  gint rate;                    /* negotiated rate, 0 = none */
} GstTrueHdDec;

typedef struct _GstTrueHdDecClass
{
  GstAudioDecoderClass parent_class;
} GstTrueHdDecClass;

static GstStaticPadTemplate sink_factory = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-true-hd; audio/x-mlp"));

static GstStaticPadTemplate src_factory = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-raw, format=(string)S16LE, "
        "layout=(string)interleaved, rate=(int)[ 8000, 192000 ], "
        "channels=(int)2, channel-mask=(bitmask)0x3"));

GType gst_truehddec_get_type (void);
G_DEFINE_TYPE (GstTrueHdDec, gst_truehddec, GST_TYPE_AUDIO_DECODER);

/* Left/right weights per FFmpeg channel bit in Q16, the ones gstdtsdec116.c
 * uses: -3 dB centre and surrounds, LFE dropped. */
static void
truehddec_weights (guint64 bit, gint * wl, gint * wr)
{
  const gint one = 65536, h = 46341;

  *wl = *wr = 0;
  switch (bit) {
    case AV_CH_FRONT_LEFT:
    case AV_CH_FRONT_LEFT_OF_CENTER:
    case AV_CH_WIDE_LEFT:
      *wl = one;
      break;
    case AV_CH_FRONT_RIGHT:
    case AV_CH_FRONT_RIGHT_OF_CENTER:
    case AV_CH_WIDE_RIGHT:
      *wr = one;
      break;
    case AV_CH_FRONT_CENTER:
    case AV_CH_TOP_CENTER:
    case AV_CH_TOP_FRONT_CENTER:
      *wl = *wr = h;
      break;
    case AV_CH_BACK_LEFT:
    case AV_CH_SIDE_LEFT:
    case AV_CH_TOP_FRONT_LEFT:
    case AV_CH_TOP_BACK_LEFT:
    case AV_CH_SURROUND_DIRECT_LEFT:
      *wl = h;
      break;
    case AV_CH_BACK_RIGHT:
    case AV_CH_SIDE_RIGHT:
    case AV_CH_TOP_FRONT_RIGHT:
    case AV_CH_TOP_BACK_RIGHT:
    case AV_CH_SURROUND_DIRECT_RIGHT:
      *wr = h;
      break;
    case AV_CH_BACK_CENTER:
    case AV_CH_TOP_BACK_CENTER:
      *wl = *wr = one / 2;
      break;
    default:                   /* LFE, LFE2 */
      break;
  }
}

/* FFmpeg's interleaved S16 or S32 frame -> stereo S16LE. Each side's weights
 * are scaled so that they add up to 1 at most: full scale in cannot clip. */
static GstFlowReturn
gst_truehddec_output (GstTrueHdDec * thd, const AVFrame * f)
{
  GstAudioDecoder *bdec = GST_AUDIO_DECODER (thd);
  gint wl[64], wr[64];
  gint64 suml = 0, sumr = 0, norm;
  guint64 layout = f->channel_layout, bit;
  gint chans = f->channels, nb = f->nb_samples, c, n;
  gboolean is32 = f->format == AV_SAMPLE_FMT_S32;
  GstBuffer *outbuf;
  GstMapInfo map;
  gint16 *out;

  if (!is32 && f->format != AV_SAMPLE_FMT_S16) {
    GST_ELEMENT_ERROR (thd, STREAM, DECODE, (NULL),
        ("unexpected FFmpeg sample format %d", f->format));
    return GST_FLOW_ERROR;
  }
  if (chans <= 0 || chans > 64 || f->sample_rate <= 0)
    return gst_audio_decoder_finish_frame (bdec, NULL, 1);
  if (layout == 0)
    layout = av_get_default_channel_layout (chans);

  /* samples are interleaved in ascending channel-bit order */
  for (c = 0, bit = 1; c < chans && bit; bit <<= 1) {
    if (!(layout & bit))
      continue;
    truehddec_weights (bit, &wl[c], &wr[c]);
    suml += wl[c];
    sumr += wr[c];
    c++;
  }
  for (; c < chans; c++)
    wl[c] = wr[c] = 0;
  if (chans == 1) {
    wl[0] = wr[0] = 65536;
    suml = sumr = 65536;
  }
  norm = MAX (suml, sumr);
  if (norm > 65536) {
    for (c = 0; c < chans; c++) {
      wl[c] = (gint) (((gint64) wl[c] << 16) / norm);
      wr[c] = (gint) (((gint64) wr[c] << 16) / norm);
    }
  }

  if (thd->rate != f->sample_rate) {
    GstAudioInfo info;
    GstTagList *tags;

    gst_audio_info_init (&info);
    gst_audio_info_set_format (&info, GST_AUDIO_FORMAT_S16LE, f->sample_rate,
        2, NULL);
    if (!gst_audio_decoder_set_output_format (bdec, &info)) {
      GST_ELEMENT_ERROR (thd, CORE, NEGOTIATION, (NULL), (NULL));
      return GST_FLOW_NOT_NEGOTIATED;
    }
    thd->rate = f->sample_rate;
    tags = gst_tag_list_new (GST_TAG_AUDIO_CODEC,
        thd->codec_id == AV_CODEC_ID_MLP ? "MLP" : "Dolby TrueHD", NULL);
    gst_audio_decoder_merge_tags (bdec, tags, GST_TAG_MERGE_REPLACE);
    gst_tag_list_unref (tags);
  }

  outbuf = gst_audio_decoder_allocate_output_buffer (bdec, (gsize) nb * 4);
  if (!outbuf || !gst_buffer_map (outbuf, &map, GST_MAP_WRITE)) {
    if (outbuf)
      gst_buffer_unref (outbuf);
    return GST_FLOW_ERROR;
  }
  out = (gint16 *) map.data;
  for (n = 0; n < nb; n++) {
    gint64 l = 0, r = 0;

    for (c = 0; c < chans; c++) {
      /* S16 is raised to S32's scale, so both leave through one shift. */
      gint32 s = is32 ? ((const gint32 *) f->data[0])[n * chans + c]
          : ((const gint16 *) f->data[0])[n * chans + c] * 65536;

      l += (gint64) s *wl[c];
      r += (gint64) s *wr[c];
    }
    GST_WRITE_UINT16_LE (&out[2 * n], (guint16) (gint16) (l >> 32));
    GST_WRITE_UINT16_LE (&out[2 * n + 1], (guint16) (gint16) (r >> 32));
  }
  gst_buffer_unmap (outbuf, &map);
  return gst_audio_decoder_finish_frame (bdec, outbuf, 1);
}

static void
gst_truehddec_close (GstTrueHdDec * thd)
{
  avcodec_free_context (&thd->avctx);
  av_frame_free (&thd->frame);
  av_packet_free (&thd->pkt);
}

static gboolean
gst_truehddec_set_format (GstAudioDecoder * bdec, GstCaps * caps)
{
  GstTrueHdDec *thd = GST_TRUEHDDEC (bdec);
  GstStructure *s = gst_caps_get_structure (caps, 0);
  const AVCodec *codec;

  thd->codec_id = gst_structure_has_name (s, "audio/x-mlp")
      ? AV_CODEC_ID_MLP : AV_CODEC_ID_TRUEHD;
  gst_truehddec_close (thd);
  codec = avcodec_find_decoder (thd->codec_id);
  if (codec) {
    thd->avctx = avcodec_alloc_context3 (codec);
    thd->frame = av_frame_alloc ();
    thd->pkt = av_packet_alloc ();
  }
  if (!thd->avctx || !thd->frame || !thd->pkt) {
    GST_ELEMENT_ERROR (thd, LIBRARY, INIT, (NULL),
        ("FFmpeg has no decoder for %" GST_PTR_FORMAT, caps));
    return FALSE;
  }
  if (avcodec_open2 (thd->avctx, codec, NULL) < 0) {
    GST_ELEMENT_ERROR (thd, LIBRARY, INIT, (NULL),
        ("could not open FFmpeg's TrueHD/MLP decoder"));
    return FALSE;
  }
  thd->synced = FALSE;
  thd->rate = 0;
  return TRUE;
}

/* The base class clears these each time it starts, so they are set here and
 * not in init. */
static gboolean
gst_truehddec_start (GstAudioDecoder * bdec)
{
  /* An elementary stream arrives in a byte segment, which the base class only
   * takes when it may estimate the bitrate. */
  gst_audio_decoder_set_estimate_rate (bdec, TRUE);
  gst_audio_decoder_set_min_latency (bdec, TRUEHDDEC_MIN_LATENCY);
  return TRUE;
}

static gboolean
gst_truehddec_stop (GstAudioDecoder * bdec)
{
  GstTrueHdDec *thd = GST_TRUEHDDEC (bdec);

  gst_truehddec_close (thd);
  av_freep (&thd->pktbuf);
  thd->pktbuf_size = 0;
  return TRUE;
}

/* After a seek the decoder's state is from somewhere else in the stream: wait
 * for the next major sync, whose restart headers set it all again. */
static void
gst_truehddec_flush (GstAudioDecoder * bdec, gboolean hard)
{
  GstTrueHdDec *thd = GST_TRUEHDDEC (bdec);

  if (thd->avctx)
    avcodec_flush_buffers (thd->avctx);
  thd->synced = FALSE;
}

/* Access units follow each other by their own length (12 bits, in 16-bit
 * words). Only a major sync unit can be recognised, so the stream is entered
 * at one and followed from there. */
static GstFlowReturn
gst_truehddec_parse (GstAudioDecoder * bdec, GstAdapter * adapter,
    gint * _offset, gint * len)
{
  GstTrueHdDec *thd = GST_TRUEHDDEC (bdec);
  const guint8 *data;
  gint av, size, length = 0;
  GstFlowReturn result = GST_FLOW_EOS;

  size = av = gst_adapter_available (adapter);
  data = gst_adapter_map (adapter, av);
  while (size >= MLP_AU_MIN) {
    guint32 sync = GST_READ_UINT32_BE (data + 4);

    length = (GST_READ_UINT16_BE (data) & 0xfff) * 2;
    if (sync == MLP_SYNC_TRUEHD || sync == MLP_SYNC_MLP)
      thd->synced = TRUE;
    if (!thd->synced || length < MLP_AU_MIN) {
      thd->synced = FALSE;
      data++;
      size--;
      continue;
    }
    if (length <= size)
      result = GST_FLOW_OK;
    break;
  }
  gst_adapter_unmap (adapter);
  *_offset = av - size;
  *len = length;
  return result;
}

static GstFlowReturn
gst_truehddec_handle_frame (GstAudioDecoder * bdec, GstBuffer * buffer)
{
  GstTrueHdDec *thd = GST_TRUEHDDEC (bdec);
  GstFlowReturn result = GST_FLOW_OK;
  GstMapInfo map;
  gsize need;
  gint ret;

  if (G_UNLIKELY (!buffer))
    return GST_FLOW_OK;
  if (!thd->avctx)
    return GST_FLOW_NOT_NEGOTIATED;

  /* FFmpeg reads up to AV_INPUT_BUFFER_PADDING_SIZE past the end. */
  gst_buffer_map (buffer, &map, GST_MAP_READ);
  need = map.size + AV_INPUT_BUFFER_PADDING_SIZE;
  if (thd->pktbuf_size < need) {
    av_freep (&thd->pktbuf);
    thd->pktbuf = av_malloc (need);
    thd->pktbuf_size = thd->pktbuf ? need : 0;
  }
  if (thd->pktbuf == NULL) {
    gst_buffer_unmap (buffer, &map);
    return GST_FLOW_ERROR;
  }
  memcpy (thd->pktbuf, map.data, map.size);
  memset (thd->pktbuf + map.size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
  thd->pkt->data = thd->pktbuf;
  thd->pkt->size = (int) map.size;
  gst_buffer_unmap (buffer, &map);

  ret = avcodec_send_packet (thd->avctx, thd->pkt);
  av_packet_unref (thd->pkt);
  if (ret < 0) {
    GST_AUDIO_DECODER_ERROR (thd, 1, STREAM, DECODE, (NULL),
        ("access unit error %d", ret), result);
    return result;
  }
  ret = avcodec_receive_frame (thd->avctx, thd->frame);
  if (ret == AVERROR (EAGAIN))
    return gst_audio_decoder_finish_frame (bdec, NULL, 1);
  if (ret < 0) {
    GST_AUDIO_DECODER_ERROR (thd, 1, STREAM, DECODE, (NULL),
        ("error decoding access unit %d", ret), result);
    return result;
  }
  result = gst_truehddec_output (thd, thd->frame);
  av_frame_unref (thd->frame);
  return result;
}

/* As in gstdtsdec116.c: the default sink getcaps copies the output's
 * channels=2 onto the sink caps and would refuse every multichannel track. */
static GstCaps *
gst_truehddec_getcaps (GstAudioDecoder * bdec, GstCaps * filter)
{
  GstCaps *tmpl =
      gst_pad_get_pad_template_caps (GST_AUDIO_DECODER_SINK_PAD (bdec));
  GstCaps *res;

  if (!filter)
    return tmpl;
  res = gst_caps_intersect_full (filter, tmpl, GST_CAPS_INTERSECT_FIRST);
  gst_caps_unref (tmpl);
  return res;
}

static void
gst_truehddec_class_init (GstTrueHdDecClass * klass)
{
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstAudioDecoderClass *bdec_class = GST_AUDIO_DECODER_CLASS (klass);

  gst_element_class_add_static_pad_template (element_class, &sink_factory);
  gst_element_class_add_static_pad_template (element_class, &src_factory);
  gst_element_class_set_static_metadata (element_class,
      "Dolby TrueHD and MLP audio decoder", "Codec/Decoder/Audio",
      "Decodes Dolby TrueHD and MLP to stereo PCM",
      "dts_restore_plus contributors");

  bdec_class->stop = GST_DEBUG_FUNCPTR (gst_truehddec_stop);
  bdec_class->start = GST_DEBUG_FUNCPTR (gst_truehddec_start);
  bdec_class->set_format = GST_DEBUG_FUNCPTR (gst_truehddec_set_format);
  bdec_class->parse = GST_DEBUG_FUNCPTR (gst_truehddec_parse);
  bdec_class->handle_frame = GST_DEBUG_FUNCPTR (gst_truehddec_handle_frame);
  bdec_class->flush = GST_DEBUG_FUNCPTR (gst_truehddec_flush);
  bdec_class->getcaps = GST_DEBUG_FUNCPTR (gst_truehddec_getcaps);
}

static void
gst_truehddec_init (GstTrueHdDec * thd)
{
  GstAudioDecoder *bdec = GST_AUDIO_DECODER (thd);

  gst_audio_decoder_set_use_default_pad_acceptcaps (bdec, TRUE);
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (truehddec_debug, "truehddec", 0,
      "Dolby TrueHD and MLP decoder (webOS 6)");
  av_log_set_level (AV_LOG_ERROR);
  return gst_element_register (plugin, "truehddec", GST_RANK_PRIMARY,
      GST_TYPE_TRUEHDDEC);
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    truehddec,
    "Dolby TrueHD and MLP decoder for webOS 6",
    plugin_init, VERSION, "LGPL", GST_PACKAGE_NAME, GST_PACKAGE_ORIGIN);
