/* GStreamer DTS decoder for LG webOS 6 TVs with the LM21U chip (MediaTek MT5889)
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
 */

/* ==========================================================================
 * The C1/G1 dtsdec (gstdtsdec116.c) sends DTS to a receiver as IEC 61937
 * bursts inside stereo PCM. On an LM21U TV (B1, QNED91 of 2021) that is loud
 * noise at the receiver: PCM goes through the TV's own PCM renderer there, and
 * the receiver is told it is PCM.
 *
 * These TVs take a bitstream another way. LG's own decoders for them
 * (omxac3dec and the others, all on GstOMXAudioPassthroughDec in libgstomx.so)
 * decode nothing: they hand each frame to omxaudiopassthroughsink, and the
 * audio DSP decodes it or passes it to the receiver. This element does the
 * same for DTS, which LG left without a decoder element although the sink and
 * the DSP driver still know the codec.
 *
 * What LG's sink expects, from firmware 03.60.96 of an OLED55B16LA:
 *   caps    audio/x-raw(mode:passthrough), format=S8, layout=interleaved,
 *           rate=<stream rate>, channels=1, codec_type=<name>
 *           (the base class builds S8 from a width of 8; omxac3dec sets
 *           channels to 1 and codec_type to "AC3"; the sink maps "DTS" and
 *           "AC3" to its DSP decoders, and no codec_type to PCM)
 *   buffer  a 24-byte header, then one frame as it is in the file:
 *             0  "PASSTHROUGH", 11 bytes, then a zero
 *            12  frame size, 32-bit little endian
 *            16  1 on the empty buffer LG's decoders send at EOS, else 0
 *            20  0
 *           with the frame's own timestamp and duration.
 *
 * Three ways out, chosen per stream:
 *   dts-native     the DTS frame as above, codec_type=DTS. Needs the flag file
 *                  DTSC1_STATE_DIR/passthrough and a receiver on Pass Through.
 *   dolby-digital  the DTS core decoded and encoded again as Dolby Digital
 *                  (640 kb/s for 5.1), codec_type=AC3, for a TV whose DSP
 *                  will not take DTS. Needs passthrough-dd next to that flag.
 *   decode         stereo PCM, as the C1 element does. Anything unexpected
 *                  ends here: caps refused, a frame that does not fit, a
 *                  receiver that went away.
 * The IEC 61937 bursts of the C1 element never leave this one.
 *
 * GstAudioDecoder stamps and clips its output as PCM: a buffer of N bytes is
 * N samples to it. So each frame goes to finish_frame() as a silent buffer of
 * the size the frame's samples have in these caps (one byte a sample), and
 * pre_push() puts the real buffer in its place once the base class has done
 * its timestamps, its pending events and its clipping.
 *
 * The decision is written to DTSC1_RUN_DIR/last-decision like the C1 one:
 * "<time> dts-native|dolby-digital|decode <reason>". Once LG's sink has taken
 * the first buffer of a bitstream the line ends in "accepted by the sink".
 * ========================================================================== */

#include <gst/gst.h>

GType gst_dtsdec_lm_get_type (void);

/* Register this type under the C1 element's name. */
#define gst_element_register(plugin, name, rank, type) \
  gst_element_register (plugin, name, rank, gst_dtsdec_lm_get_type ())

#include "gstdtsdec116.c"

#include <libavutil/dict.h>

#define LM_DD_FLAG     DTSC1_STATE_DIR "/passthrough-dd"
/* Test switch: only the DTS core of a DTS-HD frame goes to the DSP. */
#define LM_CORE_FLAG   DTSC1_STATE_DIR "/passthrough-core"
#define LM_HEADER      24
#define LM_AC3_SAMPLES 1536
#define LM_MAX_CH      6

typedef enum
{
  LM_DECODE,
  LM_NATIVE,
  LM_DD
} LmMode;

typedef struct
{
  GstDtsDec dts;

  LmMode mode;
  gboolean automatic;           /* chosen by the live watcher, checked again */
  gint64 checked;               /* monotonic time of the last watcher check */
  gchar why[160];
  gboolean confirmed;           /* downstream took a buffer in this mode */
  gint rate;                    /* rate in the caps on the pad */
  gboolean core_only;

  GstBuffer *pending;           /* what pre_push() sends in place of its buffer */
  GstClockTime pending_pts, pending_duration;

  /* Dolby Digital */
  AVCodecContext *dca, *ac3;
  AVFrame *pcm, *in;
  AVPacket *out;
  gint32 *fifo[LM_MAX_CH];
  gint fifo_size, fill, channels;
  guint64 layout;
  GstClockTime fifo_pts;        /* of the first sample in the fifo */
  GByteArray *es;
} GstDtsDecLm;

typedef struct
{
  GstDtsDecClass parent_class;
} GstDtsDecLmClass;

static GstStaticPadTemplate lm_src_factory = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-raw, format=(string)S16LE, "
        "layout=(string)interleaved, rate=(int)[ 8000, 192000 ], "
        "channels=(int)2, channel-mask=(bitmask)0x3; "
        "audio/x-raw(mode:passthrough), format=(string)S8, "
        "layout=(string)interleaved, rate=(int)[ 8000, 48000 ], "
        "channels=(int)1"));

G_DEFINE_TYPE (GstDtsDecLm, gst_dtsdec_lm, gst_dtsdec_get_type ());

static void
lm_record (GstDtsDecLm * self, const gchar * extra)
{
  gchar text[320];

  g_snprintf (text, sizeof text, "%s%s%s", self->why, extra ? ", " : "",
      extra ? extra : "");
  dtsc1_record (&self->dts, self->mode == LM_NATIVE ? "dts-native" :
      "dolby-digital", text);
}

/* From here on this stream is decoded to stereo by the C1 code. */
static void
lm_decode (GstDtsDecLm * self, const gchar * why)
{
  self->mode = LM_DECODE;
  self->dts.dec_rate = 0;       /* it sets its PCM caps again */
  self->fill = 0;
  gst_buffer_replace (&self->pending, NULL);
  dtsc1_record (&self->dts, "decode", why);
}

static void
lm_dd_close (GstDtsDecLm * self)
{
  gint i;

  avcodec_free_context (&self->ac3);
  av_frame_free (&self->in);
  for (i = 0; i < LM_MAX_CH; i++) {
    g_free (self->fifo[i]);
    self->fifo[i] = NULL;
  }
  self->fifo_size = self->fill = self->channels = 0;
  self->fifo_pts = GST_CLOCK_TIME_NONE;
}

/* The caps LG's own bitstream decoders put on their source pad. */
static gboolean
lm_set_caps (GstDtsDecLm * self, const gchar * codec, gint rate)
{
  GstAudioDecoder *bdec = GST_AUDIO_DECODER (self);
  GstCaps *caps = gst_caps_new_simple ("audio/x-raw",
      "format", G_TYPE_STRING, "S8",
      "layout", G_TYPE_STRING, "interleaved",
      "rate", G_TYPE_INT, rate,
      "channels", G_TYPE_INT, 1,
      "channel-mask", GST_TYPE_BITMASK, (guint64) 0,
      "codec_type", G_TYPE_STRING, codec, NULL);
  gboolean ok;

  gst_caps_set_features (caps, 0, gst_caps_features_new ("mode:passthrough",
          NULL));
  ok = gst_pad_peer_query_accept_caps (GST_AUDIO_DECODER_SRC_PAD (bdec), caps)
      && gst_audio_decoder_set_output_caps (bdec, caps)
      && gst_audio_decoder_negotiate (bdec);
  gst_caps_unref (caps);
  if (ok)
    self->rate = rate;
  return ok;
}

/* Rate, samples and size of a DTS core frame in the 16-bit big-endian form. */
static gboolean
lm_core_info (const guint8 * d, gsize size, gint * rate, gint * samples,
    gint * core)
{
  static const gint rates[16] = { 0, 0, 0, 32000, 0, 0, 0, 0, 44100, 0, 0, 0,
    0, 48000, 0, 0
  };

  if (size < 10 || GST_READ_UINT32_BE (d) != DTS_SYNC_CORE_BE)
    return FALSE;
  *samples = (gint) (((GST_READ_UINT16_BE (d + 4) >> 2) & 0x7f) + 1) * 32;
  *core = (gint) ((GST_READ_UINT24_BE (d + 5) >> 4) & 0x3fff) + 1;
  *rate = rates[(d[8] >> 2) & 0x0f];
  return *rate != 0 && *core >= DTS_MIN_CORE_SIZE && (gsize) * core <= size;
}

/* One or more frames behind the header LG's sink looks for. */
static GstBuffer *
lm_wrap (const guint8 * payload, gsize size)
{
  GstBuffer *out = gst_buffer_new_allocate (NULL, LM_HEADER + size, NULL);
  GstMapInfo map;

  if (!out)
    return NULL;
  if (!gst_buffer_map (out, &map, GST_MAP_WRITE)) {
    gst_buffer_unref (out);
    return NULL;
  }
  memset (map.data, 0, LM_HEADER);
  memcpy (map.data, "PASSTHROUGH", 11);
  GST_WRITE_UINT32_LE (map.data + 12, (guint32) size);
  memcpy (map.data + LM_HEADER, payload, size);
  gst_buffer_unmap (out, &map);
  return out;
}

/* Send OUT as SAMPLES samples of the current input frame. It keeps its own
 * time and length, as a buffer of LG's decoders does: the base class may have
 * clipped the silent buffer at an edge of the segment, the frames are whole. */
static GstFlowReturn
lm_finish (GstDtsDecLm * self, GstBuffer * out, gint samples, GstClockTime pts)
{
  GstAudioDecoder *bdec = GST_AUDIO_DECODER (self);
  GstBuffer *nominal = gst_audio_decoder_allocate_output_buffer (bdec, samples);
  GstFlowReturn ret;

  if (!nominal) {
    gst_buffer_unref (out);
    return GST_FLOW_ERROR;
  }
  gst_buffer_memset (nominal, 0, 0, samples);
  self->pending = out;
  self->pending_pts = pts;
  self->pending_duration = gst_util_uint64_scale (samples, GST_SECOND,
      self->rate);
  ret = gst_audio_decoder_finish_frame (bdec, nominal, 1);
  if (self->pending) {
    /* outside the segment, or the base class did not get to pushing it */
    gst_buffer_unref (self->pending);
    self->pending = NULL;
  } else if (ret == GST_FLOW_OK && !self->confirmed) {
    self->confirmed = TRUE;
    lm_record (self, "accepted by the sink");
  }
  return ret;
}

static GstFlowReturn
gst_dtsdec_lm_pre_push (GstAudioDecoder * bdec, GstBuffer ** buf)
{
  GstDtsDecLm *self = (GstDtsDecLm *) bdec;
  GstBuffer *out = self->pending;

  if (!out)
    return GST_FLOW_OK;
  self->pending = NULL;
  GST_BUFFER_PTS (out) = GST_CLOCK_TIME_IS_VALID (self->pending_pts) ?
      self->pending_pts : GST_BUFFER_PTS (*buf);
  GST_BUFFER_DURATION (out) = self->pending_duration;
  if (GST_BUFFER_FLAG_IS_SET (*buf, GST_BUFFER_FLAG_DISCONT))
    GST_BUFFER_FLAG_SET (out, GST_BUFFER_FLAG_DISCONT);
  gst_buffer_unref (*buf);
  *buf = out;
  return GST_FLOW_OK;
}

/* ---------------------------------------------------------------------------
 * dts-native
 * ------------------------------------------------------------------------- */

static GstFlowReturn
lm_native (GstDtsDecLm * self, GstBuffer * buffer, const gchar ** fail)
{
  GstMapInfo map;
  GstBuffer *out = NULL;
  gint rate, samples = 0, core;

  if (!gst_buffer_map (buffer, &map, GST_MAP_READ)) {
    *fail = "unreadable frame";
    return GST_FLOW_OK;
  }
  if (!lm_core_info (map.data, map.size, &rate, &samples, &core)
      || rate != self->rate)
    *fail = "stream changed mid-play, decoding instead";
  else if (!(out = lm_wrap (map.data, self->core_only ? (gsize) core :
              map.size)))
    *fail = "no memory for the frame";
  gst_buffer_unmap (buffer, &map);
  if (!out)
    return GST_FLOW_OK;
  return lm_finish (self, out, samples, GST_CLOCK_TIME_NONE);
}

/* ---------------------------------------------------------------------------
 * dolby-digital: FFmpeg's fixed-point DTS core and its fixed-point AC-3
 * encoder, 32-bit planes straight from one to the other. No floating point:
 * the TV's ABI is soft-float.
 * ------------------------------------------------------------------------- */

static gboolean
lm_dd_open (GstDtsDecLm * self)
{
  const AVCodec *codec = avcodec_find_decoder (AV_CODEC_ID_DTS);
  AVDictionary *opts = NULL;
  gint ret;

  if (self->dca)
    return TRUE;
  if (!codec || !avcodec_find_encoder_by_name ("ac3_fixed"))
    return FALSE;
  self->dca = avcodec_alloc_context3 (codec);
  if (!self->pcm)
    self->pcm = av_frame_alloc ();
  if (!self->out)
    self->out = av_packet_alloc ();
  if (!self->es)
    self->es = g_byte_array_new ();
  if (!self->dca || !self->pcm || !self->out) {
    avcodec_free_context (&self->dca);
    return FALSE;
  }
  /* Dolby Digital has no room for more than the core holds. */
  av_dict_set (&opts, "core_only", "1", 0);
  self->dca->flags |= AV_CODEC_FLAG_BITEXACT;   /* its fixed-point filters */
  ret = avcodec_open2 (self->dca, codec, &opts);
  av_dict_free (&opts);
  if (ret < 0)
    avcodec_free_context (&self->dca);
  return ret >= 0;
}

/* The encoder for the layout and rate of the first decoded frame. FFmpeg
 * refuses what Dolby Digital cannot carry (a rate under 32 kHz). */
static gboolean
lm_dd_encoder (GstDtsDecLm * self, const AVFrame * f)
{
  const AVCodec *codec = avcodec_find_encoder_by_name ("ac3_fixed");
  gint ch = f->channels, i;

  if (!codec || f->format != AV_SAMPLE_FMT_S32P || ch < 1 || ch > LM_MAX_CH)
    return FALSE;
  self->ac3 = avcodec_alloc_context3 (codec);
  self->in = av_frame_alloc ();
  if (!self->ac3 || !self->in)
    return FALSE;
  self->layout = f->channel_layout ? f->channel_layout :
      (guint64) av_get_default_channel_layout (ch);
  self->ac3->sample_fmt = AV_SAMPLE_FMT_S32P;
  self->ac3->sample_rate = f->sample_rate;
  self->ac3->channel_layout = self->layout;
  self->ac3->channels = ch;
  self->ac3->bit_rate = ch >= 5 ? 640000 : ch >= 3 ? 448000 :
      ch == 2 ? 320000 : 192000;
  if (avcodec_open2 (self->ac3, codec, NULL) < 0
      || self->ac3->frame_size != LM_AC3_SAMPLES)
    return FALSE;
  self->in->format = AV_SAMPLE_FMT_S32P;
  self->in->nb_samples = LM_AC3_SAMPLES;
  self->in->channel_layout = self->layout;
  self->in->channels = ch;
  self->in->sample_rate = f->sample_rate;
  if (av_frame_get_buffer (self->in, 0) < 0)
    return FALSE;
  self->channels = ch;
  self->fifo_size = LM_AC3_SAMPLES + 4096;
  for (i = 0; i < ch; i++)
    self->fifo[i] = g_new (gint32, self->fifo_size);
  self->fill = 0;
  return TRUE;
}

static GstFlowReturn
lm_dd (GstDtsDecLm * self, GstBuffer * buffer, const gchar ** fail)
{
  GstAudioDecoder *bdec = GST_AUDIO_DECODER (self);
  GstDtsDec *dts = &self->dts;
  AVFrame *f = self->pcm;
  GstClockTime pts;
  GstBuffer *out;
  GstMapInfo map;
  gboolean staged;
  gint ret, i, frames = 0;

  if (!gst_buffer_map (buffer, &map, GST_MAP_READ)) {
    *fail = "unreadable frame";
    return GST_FLOW_OK;
  }
  staged = gst_dtsdec_stage_packet (dts, map.data, map.size);
  gst_buffer_unmap (buffer, &map);
  if (!staged) {
    *fail = "no memory for the frame";
    return GST_FLOW_OK;
  }
  ret = avcodec_send_packet (self->dca, dts->pkt);
  av_packet_unref (dts->pkt);
  if (ret >= 0)
    ret = avcodec_receive_frame (self->dca, f);
  if (ret == AVERROR (EAGAIN))
    return gst_audio_decoder_finish_frame (bdec, NULL, 1);
  if (ret < 0) {
    *fail = "the DTS core did not decode";
    return GST_FLOW_OK;
  }

  if (!self->ac3) {
    gchar layout[64], text[128];

    if (!lm_dd_encoder (self, f)) {
      lm_dd_close (self);
      *fail = "Dolby Digital cannot carry this track";
    } else if (!lm_set_caps (self, "AC3", f->sample_rate)) {
      *fail = "Dolby Digital caps refused";
    } else {
      av_get_channel_layout_string (layout, sizeof layout, f->channels,
          self->layout);
      g_snprintf (text, sizeof text, ", %s %d Hz at %d kb/s", layout,
          f->sample_rate, (gint) (self->ac3->bit_rate / 1000));
      g_strlcat (self->why, text, sizeof self->why);
      lm_record (self, NULL);
    }
  } else if (f->format != AV_SAMPLE_FMT_S32P || f->channels != self->channels
      || f->sample_rate != self->rate
      || (f->channel_layout && f->channel_layout != self->layout)) {
    *fail = "stream changed mid-play, decoding instead";
  }
  if (*fail) {
    av_frame_unref (f);
    return GST_FLOW_OK;
  }

  if (self->fill == 0 || !GST_CLOCK_TIME_IS_VALID (self->fifo_pts))
    self->fifo_pts = GST_BUFFER_PTS (buffer);
  if (self->fill + f->nb_samples > self->fifo_size) {
    self->fifo_size = self->fill + f->nb_samples;
    for (i = 0; i < self->channels; i++)
      self->fifo[i] = g_renew (gint32, self->fifo[i], self->fifo_size);
  }
  for (i = 0; i < self->channels; i++)
    memcpy (self->fifo[i] + self->fill, f->extended_data[i],
        f->nb_samples * sizeof (gint32));
  self->fill += f->nb_samples;
  av_frame_unref (f);

  pts = self->fifo_pts;
  g_byte_array_set_size (self->es, 0);
  while (self->fill >= LM_AC3_SAMPLES && !*fail) {
    if (av_frame_make_writable (self->in) < 0) {
      *fail = "no memory for the frame";
      break;
    }
    for (i = 0; i < self->channels; i++) {
      memcpy (self->in->extended_data[i], self->fifo[i],
          LM_AC3_SAMPLES * sizeof (gint32));
      memmove (self->fifo[i], self->fifo[i] + LM_AC3_SAMPLES,
          (self->fill - LM_AC3_SAMPLES) * sizeof (gint32));
    }
    self->fill -= LM_AC3_SAMPLES;
    if (GST_CLOCK_TIME_IS_VALID (self->fifo_pts))
      self->fifo_pts += gst_util_uint64_scale (LM_AC3_SAMPLES, GST_SECOND,
          self->rate);
    if (avcodec_send_frame (self->ac3, self->in) < 0
        || avcodec_receive_packet (self->ac3, self->out) < 0) {
      *fail = "the Dolby Digital encoder failed";
      break;
    }
    g_byte_array_append (self->es, self->out->data, self->out->size);
    av_packet_unref (self->out);
    frames++;
  }
  if (*fail)
    return GST_FLOW_OK;
  if (frames == 0)
    return gst_audio_decoder_finish_frame (bdec, NULL, 1);
  if (!(out = lm_wrap (self->es->data, self->es->len))) {
    *fail = "no memory for the frame";
    return GST_FLOW_OK;
  }
  return lm_finish (self, out, frames * LM_AC3_SAMPLES, pts);
}

/* ---------------------------------------------------------------------------
 * Output decision, per stream
 * ------------------------------------------------------------------------- */

static void
lm_decide (GstDtsDecLm * self, GstBuffer * buffer)
{
  GstDtsDec *dts = &self->dts;
  DtsDecOutput mode = dtsc1_effective_mode (dts);
  gint rate = 0, samples, core;
  GstMapInfo map;

  dts->decided = TRUE;
  dts->passthrough = FALSE;     /* the C1 bursts never leave this element */
  dts->pt_period = 0;
  if (self->mode != LM_DECODE)
    dts->dec_rate = 0;
  self->mode = LM_DECODE;
  self->confirmed = FALSE;
  lm_dd_close (self);

  if (mode == DTSDEC_OUTPUT_DECODE) {
    dtsc1_record (dts, "decode", "decode forced");
    return;
  }
  if (mode == DTSDEC_OUTPUT_AUTO) {
    if (access (DTSC1_PT_FLAG, F_OK) != 0) {
      dtsc1_record (dts, "decode", "passthrough not enabled");
      return;
    }
    if (!dtsc1_receiver_live (self->why, sizeof self->why)) {
      dtsc1_record (dts, "decode", self->why);
      return;
    }
  } else {
    g_strlcpy (self->why, "forced", sizeof self->why);
  }
  self->automatic = (mode == DTSDEC_OUTPUT_AUTO);
  self->checked = g_get_monotonic_time ();

  if (access (LM_DD_FLAG, F_OK) == 0) {
    if (!lm_dd_open (self))
      dtsc1_record (dts, "decode", "no Dolby Digital encoder");
    else
      self->mode = LM_DD;       /* recorded when the first frame is decoded */
    return;
  }

  if (gst_buffer_map (buffer, &map, GST_MAP_READ)) {
    if (!lm_core_info (map.data, map.size, &rate, &samples, &core))
      rate = 0;
    gst_buffer_unmap (buffer, &map);
  }
  self->core_only = access (LM_CORE_FLAG, F_OK) == 0;
  if (rate == 0) {
    dtsc1_record (dts, "decode", "not a DTS core at 32, 44.1 or 48 kHz");
  } else if (!lm_set_caps (self, "DTS", rate)) {
    dtsc1_record (dts, "decode", "DTS caps refused");
  } else {
    self->mode = LM_NATIVE;
    if (self->core_only)
      g_strlcat (self->why, ", core only", sizeof self->why);
    lm_record (self, NULL);
  }
}

static GstFlowReturn
gst_dtsdec_lm_handle_frame (GstAudioDecoder * bdec, GstBuffer * buffer)
{
  GstDtsDecLm *self = (GstDtsDecLm *) bdec;
  GstDtsDec *dts = &self->dts;

  if (G_UNLIKELY (!buffer))
    return GST_FLOW_OK;

  if (!dts->decided) {
    lm_decide (self, buffer);
  } else if (self->mode != LM_DECODE && self->automatic
      && g_get_monotonic_time () - self->checked >= G_USEC_PER_SEC) {
    gchar why[160];

    /* Once a second: a switch to the TV speakers must not leave them silent. */
    self->checked = g_get_monotonic_time ();
    if (access (DTSC1_PT_FLAG, F_OK) != 0)
      lm_decode (self, "passthrough disabled mid-play");
    else if (!dtsc1_receiver_live (why, sizeof why))
      lm_decode (self, why);
  }
  dts->passthrough = FALSE;

  if (self->mode != LM_DECODE) {
    const gchar *fail = NULL;
    GstFlowReturn ret = self->mode == LM_NATIVE ?
        lm_native (self, buffer, &fail) : lm_dd (self, buffer, &fail);

    if (!fail) {
      if (ret != GST_FLOW_NOT_NEGOTIATED)
        return ret;
      /* The sink took the caps event badly. This frame is gone. */
      lm_decode (self, "the sink refused the bitstream caps");
      return GST_FLOW_OK;
    }
    lm_decode (self, fail);
  }
  return GST_AUDIO_DECODER_CLASS (gst_dtsdec_lm_parent_class)->handle_frame
      (bdec, buffer);
}

static void
gst_dtsdec_lm_flush (GstAudioDecoder * bdec, gboolean hard)
{
  GstDtsDecLm *self = (GstDtsDecLm *) bdec;

  self->fill = 0;
  self->fifo_pts = GST_CLOCK_TIME_NONE;
  if (self->dca)
    avcodec_flush_buffers (self->dca);
}

static gboolean
gst_dtsdec_lm_stop (GstAudioDecoder * bdec)
{
  GstDtsDecLm *self = (GstDtsDecLm *) bdec;

  lm_dd_close (self);
  avcodec_free_context (&self->dca);
  av_frame_free (&self->pcm);
  av_packet_free (&self->out);
  if (self->es)
    g_byte_array_free (self->es, TRUE);
  self->es = NULL;
  gst_buffer_replace (&self->pending, NULL);
  self->mode = LM_DECODE;
  return GST_AUDIO_DECODER_CLASS (gst_dtsdec_lm_parent_class)->stop (bdec);
}

static void
gst_dtsdec_lm_class_init (GstDtsDecLmClass * klass)
{
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstAudioDecoderClass *bdec_class = GST_AUDIO_DECODER_CLASS (klass);

  /* Replaces the C1 template of the same name. */
  gst_element_class_add_static_pad_template (element_class, &lm_src_factory);
  gst_element_class_set_static_metadata (element_class, "DTS audio decoder",
      "Codec/Decoder/Audio",
      "DTS or Dolby Digital for the DSP of an LM21U TV, or stereo decode",
      "Jan Schmidt <thaytan@noraisin.net>, "
      "Ronald Bultje <rbultje@ronald.bitfreak.net>");

  bdec_class->handle_frame = GST_DEBUG_FUNCPTR (gst_dtsdec_lm_handle_frame);
  bdec_class->pre_push = GST_DEBUG_FUNCPTR (gst_dtsdec_lm_pre_push);
  bdec_class->flush = GST_DEBUG_FUNCPTR (gst_dtsdec_lm_flush);
  bdec_class->stop = GST_DEBUG_FUNCPTR (gst_dtsdec_lm_stop);
}

static void
gst_dtsdec_lm_init (GstDtsDecLm * self)
{
  self->mode = LM_DECODE;
  self->fifo_pts = GST_CLOCK_TIME_NONE;
}
