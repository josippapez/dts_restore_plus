/* dtsdec51 and truehddec51 for LG webOS 22-24 / GStreamer 1.18 (OLED C2, G2, CS): DTS and
 * Dolby TrueHD decoded with FFmpeg and sent to an eARC receiver as 5.1 PCM, or mixed to
 * stereo while there is no such receiver.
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

/* LG sends decoded sound that isn't Dolby to a receiver as stereo. Two things together make
 * that 5.1 (../../../docs/PASSTHROUGH.md, "Multichannel PCM"): the property pcm-multi-ch on
 * LG's sink, and LG's own description of the pipeline reading codec "pcm" with 6 channels.
 * File48's webos-lghd found the second one on an OLED55C24LA with firmware 23.25.55, and
 * nobody has measured it on another C2, G2 or CS.
 *
 * Such a TV copies the slots to eARC as they are, and HDMI has the LFE before the centre.
 * Its stereo mix reads them in WAV order and drops the LFE. Both are read from the code of
 * 04.40.93, 13.30.56 and 23.25.55, not heard. The LFE goes first only while LG says it sends
 * 5.1, or the dialogue would be gone. webOS 25 swaps the two itself and always wants WAV order.
 *
 * 5.1 goes out only while eARC is on, and when LG does not follow within a few tries the rest
 * of the stream is mixed to stereo here.
 *
 * truehddec51 can also leave the track as it is and hand it to the receiver (truehd-send.h), on
 * webOS 23 with its own switch.
 *
 * One source for two plugins, because the app stages each behind its own switch. */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include <stdio.h>
#include <string.h>

#include <gst/gst.h>
#include <gst/audio/audio.h>

#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>

#ifdef PCM51_TRUEHD
#include <unistd.h>
#include <libavformat/avformat.h>
#include <libavutil/opt.h>
#include "lgroute.h"
#endif
#include "lgroute-control.h"
#include "luna-call.h"
#include "pcm51-label.h"

#if defined PCM51_DTS
/* Two plugins in one process cannot register the same GType name. */
#define GstPcm51Dec GstDtsDec51
#define GstPcm51DecClass GstDtsDec51Class
#define PCM51_NAME "dtsdec51"
#define PCM51_PLUGIN dtsdec51
#define PCM51_CODEC "DTS"
#define PCM51_CAPS "audio/x-dts; audio/x-private1-dts; audio/x-unknown, codec-id=(string)A_DTS"
#elif defined PCM51_TRUEHD
#define GstPcm51Dec GstTrueHdDec51
#define GstPcm51DecClass GstTrueHdDec51Class
#define PCM51_NAME "truehddec51"
#define PCM51_PLUGIN truehddec51
#define PCM51_CODEC "Dolby TrueHD"
#define PCM51_CAPS "audio/x-true-hd; audio/x-mlp"
#else
#error "define PCM51_DTS or PCM51_TRUEHD"
#endif

#ifndef PCM51_LOG
#define PCM51_LOG "/run/dtsc2/51.log"
#endif
#ifndef PCM51_OWNER
#define PCM51_OWNER "dts-restore-pcm51-owner"
#endif

GST_DEBUG_CATEGORY_STATIC (pcm51_debug);
#define GST_CAT_DEFAULT (pcm51_debug)

/* TrueHD is 1200 frames a second: see TRUEHDDEC_MIN_LATENCY in gsttruehddec116.c. Gathered
 * here and not by the base class, which would send what is left of the old format after the
 * caps of the new one. */
#define PCM51_GATHER (40 * GST_MSECOND)

/* How often LG's eARC output is read, how long it gets to follow a request, and how many
 * requests in a row it may ignore. */
#ifndef PCM51_POLL_US
#define PCM51_POLL_US (250 * G_TIME_SPAN_MILLISECOND)
#endif
#ifndef PCM51_SETTLE_US
#define PCM51_SETTLE_US (2 * G_TIME_SPAN_SECOND)
#endif
#define PCM51_TRIES 3
/* LG describes the pipeline itself when it starts: ours has to be the last word. */
#define PCM51_FIRST_US (4 * PCM51_POLL_US)
/* A film where nothing played this long after the start says in the log how far it got. */
#ifndef PCM51_STALL_US
#define PCM51_STALL_US (5 * G_TIME_SPAN_SECOND)
#endif
/* Frames in a row without sound before that is worth a line. More than the 128 there can be
 * between two places where a TrueHD track can be entered. */
#define PCM51_DEAF 200

#define PCM51_SLOTS 8

enum { MODE_NONE, MODE_STEREO, MODE_MULTI, MODE_SEND };

/* How far a film got, and what the log says when it got no further. */
enum { STEP_START, STEP_STARTED, STEP_CAPS, STEP_DATA, STEP_OUTPUT, STEP_PLAYED };
static const gchar *const pcm51_steps[] = {
  "the player has not finished starting the decoder",
  "the decoder runs, the player has not told it the format",
  "the player told the decoder the format, but sent no data",
  "data comes in, no sound came out of it",
  "the player has not taken the first sound"
};

typedef struct { guint8 in, out; gint32 weight; } Pcm51Route;    /* weight in Q16 */
#define PCM51_ROUTES 32

typedef struct _GstPcm51Dec
{
  GstAudioDecoder element;

  enum AVCodecID codec_id;
  AVCodecContext *avctx;
  AVFrame *frame;
  AVPacket *pkt;
  guint8 *pktbuf;
  gsize pktbuf_size;
  gboolean synced;              /* TrueHD: a major sync was seen since start or flush */
#ifdef PCM51_TRUEHD
  gint send;                    /* SEND_...: the track goes out as it is */
  LgRoute route;
  AVFormatContext *mux;
  guint lead;
  gchar *stream_id;
#endif

  /* output, streaming thread */
  gint rate, channels;
  guint64 layout;
  Pcm51Route routes[PCM51_ROUTES];
  guint n_routes;
  GByteArray *out;
  guint pending;                /* input frames that `out` holds */

  gint mode;                    /* atomic, MODE_... */
  gint pushed;                  /* atomic: buffers sent */
  gint want;                    /* atomic: the receiver can have 5.1 */
  gint live;                    /* atomic: LG sends it 5.1 */
  gint step;                    /* atomic, STEP_... */
  guint deaf;                   /* frames in a row without sound */
  gboolean stereo_only;         /* 5.1 when the TV decodes is off */
  gboolean lfe_first;           /* what `routes` was built for */

  GMutex lock;
  GCond wake;
  GThread *monitor;             /* the rest under `lock` */
  gboolean running;
  GstElement *sink;             /* LG's audio sink */
  gboolean sink_stereo;         /* it has no pcm-multi-ch */
  GstBin *top;
  gulong added_id;
} GstPcm51Dec;

typedef struct _GstPcm51DecClass
{
  GstAudioDecoderClass parent_class;
} GstPcm51DecClass;

#define GST_PCM51DEC(obj) ((GstPcm51Dec *) (obj))

static GstStaticPadTemplate sink_factory = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS (PCM51_CAPS));

static GstStaticPadTemplate src_factory = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-raw, format=(string)S32LE, layout=(string)interleaved, "
        "rate=(int)[ 8000, 192000 ], channels=(int)8, channel-mask=(bitmask)0xc3f; "
        "audio/x-raw, format=(string)S16LE, layout=(string)interleaved, "
        "rate=(int)[ 8000, 192000 ], channels=(int)2, channel-mask=(bitmask)0x3"
#ifdef PCM51_TRUEHD
        "; audio/x-raw, format=(string)S16LE, layout=(string)interleaved, "
        "rate=(int)192000, channels=(int)8, channel-mask=(bitmask)0xc3f"
#endif
    ));

GType gst_pcm51dec_get_type (void);
G_DEFINE_TYPE (GstPcm51Dec, gst_pcm51dec, GST_TYPE_AUDIO_DECODER);

/* One line in the log Report a problem sends. The boot script makes the folder. */
static void G_GNUC_PRINTF (1, 2)
pcm51_note (const gchar * format, ...)
{
  FILE *log = fopen (PCM51_LOG, "a");
  GDateTime *now;
  gchar *when;
  va_list args;

  if (log == NULL)
    return;
  now = g_date_time_new_now_local ();
  when = g_date_time_format (now, "%F %T");
  fprintf (log, "%s " PCM51_NAME ": ", when);
  va_start (args, format);
  vfprintf (log, format, args);
  va_end (args);
  fputc ('\n', log);
  g_free (when);
  g_date_time_unref (now);
  fclose (log);
}

static void
pcm51_step (GstPcm51Dec * self, gint step)
{
  if (g_atomic_int_get (&self->step) < step)
    g_atomic_int_set (&self->step, step);
}

/* ---------------------------------------------------------------------------
 * The receiver
 * ------------------------------------------------------------------------- */

/* How many PCM channels LG sends over eARC, 0 while it sends a bitstream, -1 without eARC.
 * @word gets LG's own description of it: type, codec, channels, rate, mixed. */
static gint
pcm51_receiver (gchar word[64])
{
#ifdef PCM51_TEST
  gint channels = -1;
  FILE *f = fopen (PCM51_TEST, "r");

  if (f != NULL) {
    if (fscanf (f, "%d", &channels) != 1)
      channels = -1;
    fclose (f);
  }
  g_snprintf (word, 64, "test %d", channels);
  return channels;
#else
  long out[5];

  g_strlcpy (word, "no eARC", 64);
  if (lgroute_control_unmixed () < 0 || lgroute_control_get_output (out) < 0)
    return -1;
  g_snprintf (word, 64, "%ld,%ld,%ld,%ld,%ld", out[0], out[1], out[2], out[3], out[4]);
  return out[1] != 1 ? 0 : out[2] >= 6 ? (gint) out[2] : 2;
#endif
}

/* Describes this pipeline to LG's audiooutputd as PCM. LG's own report names the source codec,
 * for which it picks stereo. TRUE when LG accepts it. */
static gboolean
pcm51_describe (GstPcm51Dec * self, guint channels)
{
  gchar pipeline[64], resource[16];
  GstElement *sink = NULL;
  guint index = 0;

  g_mutex_lock (&self->lock);
  if (self->sink != NULL)
    sink = gst_object_ref (self->sink);
  g_mutex_unlock (&self->lock);
  if (sink == NULL || !pcm51_pipeline_id (pipeline)) {
    gst_clear_object (&sink);
    return FALSE;
  }
  g_object_get (sink, "index", &index, NULL);
  gst_object_unref (sink);

  g_snprintf (resource, sizeof resource, "ADEC%u", index);
  return pcm51_label (pipeline, resource, "pcm", channels);
}

/* Sets `want` from what LG does with eARC, and asks for 5.1 PCM while it doesn't send it. */
static gpointer
pcm51_monitor (gpointer data)
{
  GstPcm51Dec *self = data;
  gint tries = 0, last_pushed = 0, step;
  gint64 multi_since = 0, next = 0, stall = g_get_monotonic_time () + PCM51_STALL_US;
  gboolean gave_up = FALSE;
  gchar word[64], last_word[64] = "";

  g_mutex_lock (&self->lock);
  while (self->running) {
    gint64 now;
    gint receiver, pushed;
    gboolean sink_stereo = self->sink_stereo;

    g_cond_wait_until (&self->wake, &self->lock, g_get_monotonic_time () + PCM51_POLL_US);
    if (!self->running)
      break;
    g_mutex_unlock (&self->lock);

    now = g_get_monotonic_time ();
    if (stall != 0 && now >= stall) {
      stall = 0;
      if ((step = g_atomic_int_get (&self->step)) < STEP_PLAYED)
        pcm51_note ("nothing played yet: %s", pcm51_steps[step]);
    }
    receiver = pcm51_receiver (word);
    if (strcmp (word, last_word)) {
      pcm51_note ("LG's eARC output: %s", word);
      g_strlcpy (last_word, word, sizeof last_word);
    }
    g_atomic_int_set (&self->live, receiver >= 6);
    if (receiver < 0)
      gave_up = FALSE;          /* another output, or the receiver went off: start over */
    if (receiver < 0 || gave_up || sink_stereo || self->stereo_only) {
      g_atomic_int_set (&self->want, FALSE);
      tries = 0;
      multi_since = 0;
      goto next;
    }
    g_atomic_int_set (&self->want, TRUE);

    /* Paused says nothing about what LG does with the sound. */
    pushed = g_atomic_int_get (&self->pushed);
    if (g_atomic_int_get (&self->mode) != MODE_MULTI || pushed == last_pushed)
      goto next;
    last_pushed = pushed;
    if (multi_since == 0)
      multi_since = now;
    if (receiver >= 6) {
      tries = 0;
      goto next;
    }
    if (now - multi_since < PCM51_FIRST_US || now < next)
      goto next;
    if (tries == PCM51_TRIES) {
      pcm51_note ("LG keeps the receiver on stereo, mixing to stereo");
      gave_up = TRUE;
      g_atomic_int_set (&self->want, FALSE);
      pcm51_describe (self, 2);
      goto next;
    }
    tries++;
    next = now + PCM51_SETTLE_US;
    pcm51_note ("asked LG for 6-channel PCM: %s",
        pcm51_describe (self, 6) ? "accepted" : "refused");
  next:
    g_mutex_lock (&self->lock);
  }
  g_mutex_unlock (&self->lock);
  return NULL;
}

/* ---------------------------------------------------------------------------
 * LG's sink
 * ------------------------------------------------------------------------- */

/* The decoder that turned pcm-multi-ch on. LG keeps the sink across a track switch, and may
 * start the next decoder before it stops this one: only the last one turns it off again. */
static GMutex owner_lock;
static GQuark owner_quark;

static void
pcm51_sink_multi (GstPcm51Dec * self, GstElement * sink, gboolean on)
{
  g_mutex_lock (&owner_lock);
  if (on) {
    g_object_set_qdata (G_OBJECT (sink), owner_quark, self);
    g_object_set (sink, "pcm-multi-ch", TRUE, NULL);
  } else if (g_object_get_qdata (G_OBJECT (sink), owner_quark) == self) {
    g_object_set_qdata (G_OBJECT (sink), owner_quark, NULL);
    g_object_set (sink, "pcm-multi-ch", FALSE, NULL);
  }
  g_mutex_unlock (&owner_lock);
}

static void
pcm51_look_at (GstPcm51Dec * self, GstElement * element)
{
  GstElementFactory *factory = gst_element_get_factory (element);
  GObjectClass *klass = G_OBJECT_GET_CLASS (element);

  if (factory == NULL || strcmp (GST_OBJECT_NAME (factory), "audiosink")
      || !g_object_class_find_property (klass, "index"))
    return;
  if (!g_object_class_find_property (klass, "pcm-multi-ch")) {
    g_mutex_lock (&self->lock);
    self->sink_stereo = TRUE;
    g_mutex_unlock (&self->lock);
    pcm51_note ("LG's sink has no 5.1 PCM, stereo");
    g_atomic_int_set (&self->want, FALSE);
    return;
  }
  g_mutex_lock (&self->lock);
  gst_object_replace ((GstObject **) & self->sink, GST_OBJECT (element));
  g_mutex_unlock (&self->lock);
  /* LG's sink opens with it, and may be made only after our first caps. */
  if (g_atomic_int_get (&self->want) && (g_atomic_int_get (&self->mode) == MODE_NONE
          || g_atomic_int_get (&self->mode) == MODE_MULTI))
    pcm51_sink_multi (self, element, TRUE);
}

static void
pcm51_element_added (GstBin * bin, GstBin * sub, GstElement * element, gpointer user_data)
{
  pcm51_look_at (GST_PCM51DEC (user_data), element);
}

static void
pcm51_find_sink (GstPcm51Dec * self)
{
  GstObject *top = gst_object_ref (GST_OBJECT_CAST (self)), *parent;
  GstIterator *iterator;
  GValue value = G_VALUE_INIT;
  GstIteratorResult result;

  while ((parent = gst_object_get_parent (top)) != NULL) {
    gst_object_unref (top);
    top = parent;
  }
  if (!GST_IS_BIN (top)) {
    gst_object_unref (top);
    return;
  }
  self->top = GST_BIN (top);
  self->added_id = g_signal_connect (top, "deep-element-added", G_CALLBACK (pcm51_element_added),
      self);
  iterator = gst_bin_iterate_recurse (GST_BIN (top));
  while ((result = gst_iterator_next (iterator, &value)) != GST_ITERATOR_DONE) {
    if (result == GST_ITERATOR_ERROR)
      break;
    if (result == GST_ITERATOR_RESYNC) {
      gst_iterator_resync (iterator);
      continue;
    }
    pcm51_look_at (self, GST_ELEMENT (g_value_get_object (&value)));
    g_value_reset (&value);
  }
  g_value_unset (&value);
  gst_iterator_free (iterator);
}

static void
pcm51_drop_sink (GstPcm51Dec * self)
{
  if (self->top != NULL) {
    g_signal_handler_disconnect (self->top, self->added_id);
    gst_object_unref (self->top);
    self->top = NULL;
  }
  if (self->sink != NULL)
    pcm51_sink_multi (self, self->sink, FALSE);
  gst_clear_object (&self->sink);
  self->sink_stereo = FALSE;
}

/* ---------------------------------------------------------------------------
 * Mixing
 * ------------------------------------------------------------------------- */

#define ONE 65536
#define HALF_POWER 46341        /* -3 dB */

/* Left/right weights per FFmpeg channel bit, the ones gsttruehddec116.c uses. */
static void
pcm51_stereo_weights (guint64 bit, gint * wl, gint * wr)
{
  *wl = *wr = 0;
  switch (bit) {
    case AV_CH_FRONT_LEFT:
    case AV_CH_FRONT_LEFT_OF_CENTER:
    case AV_CH_WIDE_LEFT:
      *wl = ONE;
      break;
    case AV_CH_FRONT_RIGHT:
    case AV_CH_FRONT_RIGHT_OF_CENTER:
    case AV_CH_WIDE_RIGHT:
      *wr = ONE;
      break;
    case AV_CH_FRONT_CENTER:
    case AV_CH_TOP_CENTER:
    case AV_CH_TOP_FRONT_CENTER:
      *wl = *wr = HALF_POWER;
      break;
    case AV_CH_BACK_LEFT:
    case AV_CH_SIDE_LEFT:
    case AV_CH_TOP_FRONT_LEFT:
    case AV_CH_TOP_BACK_LEFT:
    case AV_CH_SURROUND_DIRECT_LEFT:
      *wl = HALF_POWER;
      break;
    case AV_CH_BACK_RIGHT:
    case AV_CH_SIDE_RIGHT:
    case AV_CH_TOP_FRONT_RIGHT:
    case AV_CH_TOP_BACK_RIGHT:
    case AV_CH_SURROUND_DIRECT_RIGHT:
      *wr = HALF_POWER;
      break;
    case AV_CH_BACK_CENTER:
    case AV_CH_TOP_BACK_CENTER:
      *wl = *wr = ONE / 2;
      break;
    default:                   /* LFE, LFE2 */
      break;
  }
}

enum { SLOT_FL, SLOT_FR, SLOT_FC, SLOT_LFE, SLOT_RL, SLOT_RR };

/* Where a channel goes in 5.1. LG plays 8 channels as 5.1, so the sides and rears of a 7.1
 * track share the surrounds, both at -3 dB. */
static guint
pcm51_multi_slots (guint64 bit, guint64 layout, gint slot[2], gint * weight)
{
  gboolean both = (layout & (AV_CH_BACK_LEFT | AV_CH_BACK_RIGHT))
      && (layout & (AV_CH_SIDE_LEFT | AV_CH_SIDE_RIGHT));

  *weight = ONE;
  switch (bit) {
    case AV_CH_FRONT_LEFT:
      slot[0] = SLOT_FL;
      return 1;
    case AV_CH_FRONT_RIGHT:
      slot[0] = SLOT_FR;
      return 1;
    case AV_CH_FRONT_CENTER:
      slot[0] = SLOT_FC;
      return 1;
    case AV_CH_LOW_FREQUENCY:
      slot[0] = SLOT_LFE;
      return 1;
    case AV_CH_BACK_LEFT:
    case AV_CH_SIDE_LEFT:
      slot[0] = SLOT_RL;
      *weight = both ? HALF_POWER : ONE;
      return 1;
    case AV_CH_BACK_RIGHT:
    case AV_CH_SIDE_RIGHT:
      slot[0] = SLOT_RR;
      *weight = both ? HALF_POWER : ONE;
      return 1;
    case AV_CH_BACK_CENTER:
    case AV_CH_TOP_BACK_CENTER:
      slot[0] = SLOT_RL;
      slot[1] = SLOT_RR;
      *weight = HALF_POWER;
      return 2;
    case AV_CH_FRONT_LEFT_OF_CENTER:
    case AV_CH_WIDE_LEFT:
    case AV_CH_TOP_FRONT_LEFT:
      slot[0] = SLOT_FL;
      *weight = HALF_POWER;
      return 1;
    case AV_CH_FRONT_RIGHT_OF_CENTER:
    case AV_CH_WIDE_RIGHT:
    case AV_CH_TOP_FRONT_RIGHT:
      slot[0] = SLOT_FR;
      *weight = HALF_POWER;
      return 1;
    case AV_CH_TOP_CENTER:
    case AV_CH_TOP_FRONT_CENTER:
      slot[0] = SLOT_FC;
      *weight = HALF_POWER;
      return 1;
    case AV_CH_TOP_BACK_LEFT:
    case AV_CH_SURROUND_DIRECT_LEFT:
      slot[0] = SLOT_RL;
      *weight = HALF_POWER;
      return 1;
    case AV_CH_TOP_BACK_RIGHT:
    case AV_CH_SURROUND_DIRECT_RIGHT:
      slot[0] = SLOT_RR;
      *weight = HALF_POWER;
      return 1;
    default:                   /* LFE2 */
      return 0;
  }
}

/* FFmpeg's channels are in ascending channel-bit order. */
static guint
pcm51_build_routes (guint64 layout, gint channels, gboolean multi, gboolean lfe_first,
    Pcm51Route * routes)
{
  gint wl[64] = { 0 }, wr[64] = { 0 }, c = 0;
  gint64 suml = 0, sumr = 0, norm;
  guint n = 0;

  for (guint64 bit = 1; c < channels && bit != 0; bit <<= 1) {
    if (!(layout & bit))
      continue;
    if (multi) {
      gint slot[2], weight;
      guint count = pcm51_multi_slots (bit, layout, slot, &weight);

      for (guint i = 0; i < count && n < PCM51_ROUTES; i++) {
        if (lfe_first && (slot[i] == SLOT_FC || slot[i] == SLOT_LFE))
          slot[i] = SLOT_FC + SLOT_LFE - slot[i];
        routes[n++] = (Pcm51Route) { c, slot[i], weight };
      }
    } else {
      pcm51_stereo_weights (bit, &wl[c], &wr[c]);
      suml += wl[c];
      sumr += wr[c];
    }
    c++;
  }
  if (multi)
    return n;

  if (channels == 1)
    wl[0] = wr[0] = suml = sumr = ONE;
  /* Each side adds up to 1 at most: full scale in cannot clip. */
  norm = MAX (MAX (suml, sumr), ONE);
  for (c = 0; c < channels && n + 2 <= PCM51_ROUTES; c++) {
    if (wl[c])
      routes[n++] = (Pcm51Route) { c, 0, (gint32) (((gint64) wl[c] << 16) / norm) };
    if (wr[c])
      routes[n++] = (Pcm51Route) { c, 1, (gint32) (((gint64) wr[c] << 16) / norm) };
  }
  return n;
}

/* Channel @c of sample @n, at S32's scale. */
static inline gint32
pcm51_sample (const AVFrame * f, gint c, gint n)
{
  switch (f->format) {
    case AV_SAMPLE_FMT_S32:
      return ((const gint32 *) f->data[0])[n * f->channels + c];
    case AV_SAMPLE_FMT_S16:
      return ((const gint16 *) f->data[0])[n * f->channels + c] * 65536;
    case AV_SAMPLE_FMT_S32P:
      return ((const gint32 *) f->extended_data[c])[n];
    case AV_SAMPLE_FMT_S16P:
      return ((const gint16 *) f->extended_data[c])[n] * 65536;
    default:{                  /* FLTP, checked by the caller */
      gdouble x = ((const gfloat *) f->extended_data[c])[n] * 2147483648.0;

      return x >= 2147483647.0 ? G_MAXINT32 : x <= -2147483648.0 ? G_MININT32 : (gint32) x;
    }
  }
}

static void
pcm51_mix (GstPcm51Dec * self, const AVFrame * f, gboolean multi)
{
  guint slots = multi ? PCM51_SLOTS : 2, old = self->out->len;
  guint8 *out;

  g_byte_array_set_size (self->out, old + f->nb_samples * slots * (multi ? 4 : 2));
  out = self->out->data + old;
  for (gint n = 0; n < f->nb_samples; n++) {
    gint64 sum[PCM51_SLOTS] = { 0 };

    for (guint r = 0; r < self->n_routes; r++)
      sum[self->routes[r].out] += (gint64) pcm51_sample (f, self->routes[r].in, n)
          * self->routes[r].weight;
    for (guint s = 0; s < slots; s++) {
      if (multi) {
        gint64 v = sum[s] >> 16;

        GST_WRITE_UINT32_LE (out, (guint32) (gint32) CLAMP (v, G_MININT32, G_MAXINT32));
        out += 4;
      } else {
        GST_WRITE_UINT16_LE (out, (guint16) (gint16) (sum[s] >> 32));
        out += 2;
      }
    }
  }
}

/* ---------------------------------------------------------------------------
 * Output
 * ------------------------------------------------------------------------- */

/* What the player said to a buffer. */
static GstFlowReturn
pcm51_pushed (GstPcm51Dec * self, GstFlowReturn ret)
{
  if (ret < GST_FLOW_EOS)
    pcm51_note ("the player did not take the sound: %s", gst_flow_get_name (ret));
  else if (ret == GST_FLOW_OK && g_atomic_int_get (&self->step) == STEP_OUTPUT)
    pcm51_step (self, STEP_PLAYED);
  return ret;
}

static GstFlowReturn
pcm51_push (GstPcm51Dec * self)
{
  guint frames = self->pending;
  GstBuffer *buffer = NULL;

  if (frames == 0)
    return GST_FLOW_OK;
  if (self->out->len > 0) {
    buffer = gst_buffer_new_allocate (NULL, self->out->len, NULL);
    gst_buffer_fill (buffer, 0, self->out->data, self->out->len);
    g_byte_array_set_size (self->out, 0);
    g_atomic_int_inc (&self->pushed);
    pcm51_step (self, STEP_OUTPUT);
  }
  self->pending = 0;
  return pcm51_pushed (self,
      gst_audio_decoder_finish_frame (GST_AUDIO_DECODER (self), buffer, frames));
}

static void
pcm51_tag (GstPcm51Dec * self)
{
  GstTagList *tags = gst_tag_list_new (GST_TAG_AUDIO_CODEC,
      self->codec_id == AV_CODEC_ID_MLP ? "MLP" : PCM51_CODEC, NULL);

  gst_audio_decoder_merge_tags (GST_AUDIO_DECODER (self), tags, GST_TAG_MERGE_REPLACE);
  gst_tag_list_unref (tags);
}

static GstFlowReturn
pcm51_negotiate (GstPcm51Dec * self, const AVFrame * f, guint64 layout, gint mode)
{
  static const GstAudioChannelPosition slots[PCM51_SLOTS] = {
    GST_AUDIO_CHANNEL_POSITION_FRONT_LEFT, GST_AUDIO_CHANNEL_POSITION_FRONT_RIGHT,
    GST_AUDIO_CHANNEL_POSITION_FRONT_CENTER, GST_AUDIO_CHANNEL_POSITION_LFE1,
    GST_AUDIO_CHANNEL_POSITION_REAR_LEFT, GST_AUDIO_CHANNEL_POSITION_REAR_RIGHT,
    GST_AUDIO_CHANNEL_POSITION_SIDE_LEFT, GST_AUDIO_CHANNEL_POSITION_SIDE_RIGHT
  };
  GstAudioDecoder *bdec = GST_AUDIO_DECODER (self);
  gboolean multi = mode == MODE_MULTI;
  GstElement *sink = NULL;
  GstAudioInfo info;
  GstFlowReturn ret = pcm51_push (self);        /* what is left of the old format goes first */

  if (ret != GST_FLOW_OK)
    return ret;
  self->lfe_first = g_atomic_int_get (&self->live);
  self->n_routes = pcm51_build_routes (layout, f->channels, multi, self->lfe_first, self->routes);

  /* LG's sink builds its renderer from the caps, so it has to know before them. */
  g_atomic_int_set (&self->mode, mode);
  g_mutex_lock (&self->lock);
  if (self->sink != NULL)
    sink = gst_object_ref (self->sink);
  g_mutex_unlock (&self->lock);
  if (sink != NULL) {
    pcm51_sink_multi (self, sink, multi);
    gst_object_unref (sink);
  }

  gst_audio_info_init (&info);
  gst_audio_info_set_format (&info, multi ? GST_AUDIO_FORMAT_S32LE : GST_AUDIO_FORMAT_S16LE,
      f->sample_rate, multi ? PCM51_SLOTS : 2, multi ? slots : NULL);
  if (!gst_audio_decoder_set_output_format (bdec, &info)) {
    pcm51_note ("no output of %d channels at %d Hz", f->channels, f->sample_rate);
    GST_ELEMENT_ERROR (self, CORE, NEGOTIATION, (NULL), (NULL));
    return GST_FLOW_NOT_NEGOTIATED;
  }
  self->rate = f->sample_rate;
  self->channels = f->channels;
  self->layout = layout;
  pcm51_tag (self);
  pcm51_note ("%d channels at %d Hz, %s", f->channels, f->sample_rate,
      multi ? "5.1 to the receiver" : "stereo");
  return GST_FLOW_OK;
}

static GstFlowReturn
pcm51_output (GstPcm51Dec * self, const AVFrame * f)
{
  guint64 layout = f->channel_layout;
  gint mode;

  switch (f->format) {
    case AV_SAMPLE_FMT_S16:
    case AV_SAMPLE_FMT_S32:
    case AV_SAMPLE_FMT_S16P:
    case AV_SAMPLE_FMT_S32P:
    case AV_SAMPLE_FMT_FLTP:
      break;
    default:
      pcm51_note ("unexpected sample format %d", f->format);
      GST_ELEMENT_ERROR (self, STREAM, DECODE, (NULL),
          ("unexpected FFmpeg sample format %d", f->format));
      return GST_FLOW_ERROR;
  }
  if (f->channels <= 0 || f->channels > 32 || f->sample_rate <= 0) {
    self->pending++;
    return GST_FLOW_OK;
  }
  if (layout == 0)
    layout = av_get_default_channel_layout (f->channels);
  mode = f->channels > 2 && g_atomic_int_get (&self->want) ? MODE_MULTI : MODE_STEREO;
  if (mode != g_atomic_int_get (&self->mode) || self->rate != f->sample_rate
      || self->channels != f->channels || self->layout != layout) {
    GstFlowReturn ret = pcm51_negotiate (self, f, layout, mode);

    if (ret != GST_FLOW_OK)
      return ret;
  } else if (mode == MODE_MULTI && self->lfe_first != g_atomic_int_get (&self->live)) {
    self->lfe_first = !self->lfe_first;
    self->n_routes = pcm51_build_routes (layout, f->channels, TRUE, self->lfe_first, self->routes);
  }
  pcm51_mix (self, f, mode == MODE_MULTI);
  self->pending++;
  if (self->out->len < gst_util_uint64_scale (PCM51_GATHER, self->rate, GST_SECOND)
      * (mode == MODE_MULTI ? 4 * PCM51_SLOTS : 4))
    return GST_FLOW_OK;
  return pcm51_push (self);
}

#ifdef PCM51_TRUEHD
#define MLP_SYNC_TRUEHD 0xf8726fbau
#define MLP_SYNC_MLP    0xf8726fbbu
#include "truehd-send.h"
#endif

/* ---------------------------------------------------------------------------
 * Decoding
 * ------------------------------------------------------------------------- */

static void
pcm51_close (GstPcm51Dec * self)
{
  avcodec_free_context (&self->avctx);
  av_frame_free (&self->frame);
  av_packet_free (&self->pkt);
}

static gboolean
gst_pcm51dec_set_format (GstAudioDecoder * bdec, GstCaps * caps)
{
  GstPcm51Dec *self = GST_PCM51DEC (bdec);
  const AVCodec *codec;

#ifdef PCM51_DTS
  self->codec_id = AV_CODEC_ID_DTS;
#else
  self->codec_id = gst_structure_has_name (gst_caps_get_structure (caps, 0), "audio/x-mlp")
      ? AV_CODEC_ID_MLP : AV_CODEC_ID_TRUEHD;
#endif
  pcm51_step (self, STEP_CAPS);
  pcm51_close (self);
  codec = avcodec_find_decoder (self->codec_id);
  if (codec) {
    self->avctx = avcodec_alloc_context3 (codec);
    self->frame = av_frame_alloc ();
    self->pkt = av_packet_alloc ();
  }
  if (!self->avctx || !self->frame || !self->pkt) {
    pcm51_note ("FFmpeg has no decoder for it");
    GST_ELEMENT_ERROR (self, LIBRARY, INIT, (NULL),
        ("FFmpeg has no decoder for %" GST_PTR_FORMAT, caps));
    return FALSE;
  }
#ifdef PCM51_TRUEHD
  /* A 7.1 or Atmos track carries its own 5.1 mix: the studio's, and less to decode. FFmpeg
   * decodes every channel where there is none. */
  self->avctx->request_channel_layout = AV_CH_LAYOUT_5POINT1;
#endif
  if (avcodec_open2 (self->avctx, codec, NULL) < 0) {
    pcm51_note ("FFmpeg's decoder does not open");
    GST_ELEMENT_ERROR (self, LIBRARY, INIT, (NULL), ("could not open FFmpeg's decoder"));
    return FALSE;
  }
  self->synced = FALSE;
  self->rate = 0;
  return TRUE;
}

static gboolean
gst_pcm51dec_start (GstAudioDecoder * bdec)
{
  GstPcm51Dec *self = GST_PCM51DEC (bdec);

  /* An elementary stream arrives in a byte segment, which the base class only takes when it
   * may estimate the bitrate. */
  gst_audio_decoder_set_estimate_rate (bdec, TRUE);
  /* No gst_audio_decoder_set_latency: it posts a message, and LG's decodebin3 starts its decoders
   * under the lock it takes for that message. On webOS 23 the film then never opened (#61). */
  self->out = g_byte_array_new ();
  self->pending = 0;
  self->deaf = 0;
  self->rate = 0;
#ifdef PCM51_TRUEHD
  self->send = SEND_ASK;
  lgroute_init (&self->route, GST_ELEMENT (self));
#endif
  return TRUE;
}

static gboolean
gst_pcm51dec_stop (GstAudioDecoder * bdec)
{
  GstPcm51Dec *self = GST_PCM51DEC (bdec);

#ifdef PCM51_TRUEHD
  pcm51_send_stop (self, SEND_ASK);
  g_clear_pointer (&self->stream_id, g_free);
#endif
  pcm51_close (self);
  av_freep (&self->pktbuf);
  self->pktbuf_size = 0;
  if (self->out != NULL)
    g_byte_array_unref (self->out);
  self->out = NULL;
  return TRUE;
}

/* The base class drops the frames it was given. TrueHD waits for the next major sync, whose
 * restart headers set the decoder's state again. */
static void
gst_pcm51dec_flush (GstAudioDecoder * bdec, gboolean hard)
{
  GstPcm51Dec *self = GST_PCM51DEC (bdec);

  if (self->avctx)
    avcodec_flush_buffers (self->avctx);
  if (self->out != NULL)
    g_byte_array_set_size (self->out, 0);
  self->pending = 0;
  self->synced = FALSE;
#ifdef PCM51_TRUEHD
  pcm51_mux_close (self);       /* a new burst after a seek; LG's side stays as it is */
#endif
}

#ifdef PCM51_DTS
/* DTS frame sizing, from gstdtsdec116.c: core and DTS-HD extension substream. */
#define DTS_SYNC_CORE_BE      0x7FFE8001u
#define DTS_SYNC_CORE_LE      0xFE7F0180u
#define DTS_SYNC_CORE_14B_BE  0x1FFFE800u
#define DTS_SYNC_CORE_14B_LE  0xFF1F00E8u
#define DTS_SYNC_EXSS         0x64582025u
#define DTS_MIN_CORE_SIZE     96

static guint
dts_read_be16 (const guint8 * d, gboolean le)
{
  return le ? (guint) (d[1] << 8 | d[0]) : (guint) (d[0] << 8 | d[1]);
}

static gint
dts_core_size (const guint8 * d, gint avail)
{
  guint32 sync;
  gint fsize;

  if (avail < 16)
    return -1;
  sync = GST_READ_UINT32_BE (d);

  if (sync == DTS_SYNC_CORE_BE || sync == DTS_SYNC_CORE_LE) {
    gboolean le = (sync == DTS_SYNC_CORE_LE);
    guint w2 = dts_read_be16 (d + 4, le), w3 = dts_read_be16 (d + 6, le);

    if ((w2 & 0xFC00) != 0xFC00)
      return 0;
    fsize = (gint) (((w2 & 0x3) << 12) | (w3 >> 4)) + 1;
    return fsize < DTS_MIN_CORE_SIZE ? 0 : fsize;
  }

  if (sync == DTS_SYNC_CORE_14B_BE || sync == DTS_SYNC_CORE_14B_LE) {
    gboolean le = (sync == DTS_SYNC_CORE_14B_LE);
    guint64 bits = 0;
    gint i;

    for (i = 2; i < 6; i++)
      bits = (bits << 14) | (dts_read_be16 (d + 2 * i, le) & 0x3FFF);
    if (((bits >> 46) & 0x3FF) != 0x7F)
      return 0;
    fsize = (gint) ((bits >> 24) & 0x3FFF) + 1;
    if (fsize < DTS_MIN_CORE_SIZE)
      return 0;
    return fsize * 8 / 14 * 2;
  }

  return 0;
}

static gint
dts_exss_size (const guint8 * d, gint avail)
{
  guint64 v;
  gint i;

  if (avail < 4)
    return -1;
  if (GST_READ_UINT32_BE (d) != DTS_SYNC_EXSS)
    return 0;
  if (avail < 10)
    return -1;

  for (v = 0, i = 4; i < 10; i++)
    v = (v << 8) | d[i];
  if (v & ((guint64) 1 << 37))
    return (gint) ((v >> 5) & 0xFFFFF) + 1;
  return (gint) ((v >> 13) & 0xFFFF) + 1;
}

static gint
dts_frame_size (const guint8 * d, gint avail)
{
  gint core = dts_core_size (d, avail), ext;

  if (core == -1 && avail >= 4 && GST_READ_UINT32_BE (d) == DTS_SYNC_EXSS)
    core = 0;
  if (core < 0)
    return -1;
  if (core == 0)
    return dts_exss_size (d, avail);
  if (avail < core + 4)
    return -1;
  ext = dts_exss_size (d + core, avail - core);
  if (ext < 0)
    return -1;
  return core + ext;
}

static GstFlowReturn
gst_pcm51dec_parse (GstAudioDecoder * bdec, GstAdapter * adapter, gint * _offset, gint * len)
{
  const guint8 *data;
  gint av, size, length = 0;
  gboolean eos;
  GstFlowReturn result = GST_FLOW_EOS;

  gst_audio_decoder_get_parse_state (bdec, NULL, &eos);
  size = av = gst_adapter_available (adapter);
  data = gst_adapter_map (adapter, av);
  while (size >= 4) {
    length = dts_frame_size (data, size);
    if (length == 0) {
      data++;
      size--;
      continue;
    }
    /* At the end nothing can follow a core to tell it has no extension. */
    if (length < 0 && eos)
      length = MAX (dts_core_size (data, size), 0);
    if (length > 0 && length <= size)
      result = GST_FLOW_OK;
    break;
  }
  gst_adapter_unmap (adapter);
  *_offset = av - size;
  *len = length;
  return result;
}
#else
/* 4 bytes of length and timing, then the 4-byte sync of a major sync unit. */
#define MLP_AU_MIN 8

/* From gsttruehddec116.c. Access units follow each other by their own length (12 bits, in
 * 16-bit words). Only a major sync unit can be recognised, so the stream is entered at one. */
static GstFlowReturn
gst_pcm51dec_parse (GstAudioDecoder * bdec, GstAdapter * adapter, gint * _offset, gint * len)
{
  GstPcm51Dec *self = GST_PCM51DEC (bdec);
  const guint8 *data;
  gint av, size, length = 0;
  GstFlowReturn result = GST_FLOW_EOS;

  size = av = gst_adapter_available (adapter);
  data = gst_adapter_map (adapter, av);
  while (size >= MLP_AU_MIN) {
    guint32 sync = GST_READ_UINT32_BE (data + 4);

    length = (GST_READ_UINT16_BE (data) & 0xfff) * 2;
    if (sync == MLP_SYNC_TRUEHD || sync == MLP_SYNC_MLP)
      self->synced = TRUE;
    if (!self->synced || length < MLP_AU_MIN) {
      self->synced = FALSE;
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
#endif

static GstFlowReturn
gst_pcm51dec_handle_frame (GstAudioDecoder * bdec, GstBuffer * buffer)
{
  GstPcm51Dec *self = GST_PCM51DEC (bdec);
  GstFlowReturn result = GST_FLOW_OK;
  GstMapInfo map;
  gsize need;
  gint ret;

  if (!buffer)                  /* the end, or a gap */
    return pcm51_push (self);
  if (!self->avctx)
    return GST_FLOW_NOT_NEGOTIATED;
  pcm51_step (self, STEP_DATA);
#ifdef PCM51_TRUEHD
  if (self->send != SEND_OFF && pcm51_send (self, buffer, &result))
    return result;
#endif

  /* FFmpeg reads up to AV_INPUT_BUFFER_PADDING_SIZE past the end. */
  gst_buffer_map (buffer, &map, GST_MAP_READ);
  need = map.size + AV_INPUT_BUFFER_PADDING_SIZE;
  if (self->pktbuf_size < need) {
    av_freep (&self->pktbuf);
    self->pktbuf = av_malloc (need);
    self->pktbuf_size = self->pktbuf ? need : 0;
  }
  if (self->pktbuf == NULL) {
    gst_buffer_unmap (buffer, &map);
    pcm51_note ("no memory for %" G_GSIZE_FORMAT " bytes", need);
    return GST_FLOW_ERROR;
  }
  memcpy (self->pktbuf, map.data, map.size);
  memset (self->pktbuf + map.size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
  self->pkt->data = self->pktbuf;
  self->pkt->size = (int) map.size;
  gst_buffer_unmap (buffer, &map);

  ret = avcodec_send_packet (self->avctx, self->pkt);
  av_packet_unref (self->pkt);
  if (ret >= 0)
    ret = avcodec_receive_frame (self->avctx, self->frame);
  if (ret < 0) {
    self->pending++;            /* no sound from this one: its time goes to the next */
    if (++self->deaf == PCM51_DEAF)
      pcm51_note ("no sound from %d frames in a row, FFmpeg says %d", PCM51_DEAF, ret);
    if (ret != AVERROR (EAGAIN))
      GST_AUDIO_DECODER_ERROR (self, 1, STREAM, DECODE, (NULL), ("frame error %d", ret), result);
    return result;
  }
  self->deaf = 0;
  result = pcm51_output (self, self->frame);
  av_frame_unref (self->frame);
  return result;
}

/* As in gstdtsdec116.c: the default sink getcaps copies the output's channels onto the sink
 * caps and would refuse every other track. */
static GstCaps *
gst_pcm51dec_getcaps (GstAudioDecoder * bdec, GstCaps * filter)
{
  GstCaps *tmpl = gst_pad_get_pad_template_caps (GST_AUDIO_DECODER_SINK_PAD (bdec)), *res;

  if (!filter)
    return tmpl;
  res = gst_caps_intersect_full (filter, tmpl, GST_CAPS_INTERSECT_FIRST);
  gst_caps_unref (tmpl);
  return res;
}

/* truehddec51 is also there for Send TrueHD to the receiver alone, and then decodes to stereo. */
static gboolean
pcm51_stereo_only (void)
{
#ifdef PCM51_TRUEHD
  gchar *text = NULL;
  gboolean stereo = g_file_get_contents (LGROUTE_HD, &text, NULL, NULL)
      && g_str_has_prefix (text, "stereo");

  g_free (text);
  return stereo;
#else
  return FALSE;
#endif
}

static GstStateChangeReturn
gst_pcm51dec_change_state (GstElement * element, GstStateChange transition)
{
  GstPcm51Dec *self = GST_PCM51DEC (element);
  GstStateChangeReturn ret;

  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED) {
    gchar pipeline[64], word[64];

    g_atomic_int_set (&self->mode, MODE_NONE);
    g_atomic_int_set (&self->live, FALSE);
    g_atomic_int_set (&self->want, FALSE);
    g_atomic_int_set (&self->step, STEP_START);
    self->stereo_only = pcm51_stereo_only ();
    /* Only LG's player has a pipeline LG can be asked about. */
    if (pcm51_pipeline_id (pipeline)) {
      g_atomic_int_set (&self->want, !self->stereo_only && pcm51_receiver (word) >= 0);
      pcm51_find_sink (self);
      self->running = TRUE;
      self->monitor = g_thread_new (PCM51_NAME, pcm51_monitor, self);
    } else {
      pcm51_note ("not in LG's player, stereo");
    }
  }
  ret = GST_ELEMENT_CLASS (gst_pcm51dec_parent_class)->change_state (element, transition);
  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED) {
    pcm51_step (self, STEP_STARTED);
    if (ret == GST_STATE_CHANGE_FAILURE)
      pcm51_note ("the decoder did not start");
  }
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY
      || (transition == GST_STATE_CHANGE_READY_TO_PAUSED && ret == GST_STATE_CHANGE_FAILURE)) {
    g_mutex_lock (&self->lock);
    self->running = FALSE;
    g_cond_signal (&self->wake);
    g_mutex_unlock (&self->lock);
    if (self->monitor != NULL)
      g_thread_join (self->monitor);
    self->monitor = NULL;
    pcm51_drop_sink (self);
  }
  return ret;
}

static void
gst_pcm51dec_finalize (GObject * object)
{
  g_mutex_clear (&GST_PCM51DEC (object)->lock);
  g_cond_clear (&GST_PCM51DEC (object)->wake);
  G_OBJECT_CLASS (gst_pcm51dec_parent_class)->finalize (object);
}

static void
gst_pcm51dec_class_init (GstPcm51DecClass * klass)
{
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);
  GstAudioDecoderClass *bdec_class = GST_AUDIO_DECODER_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = gst_pcm51dec_finalize;
  element_class->change_state = GST_DEBUG_FUNCPTR (gst_pcm51dec_change_state);
  gst_element_class_add_static_pad_template (element_class, &sink_factory);
  gst_element_class_add_static_pad_template (element_class, &src_factory);
  gst_element_class_set_static_metadata (element_class, PCM51_CODEC " audio decoder (5.1)",
      "Codec/Decoder/Audio", "Decodes " PCM51_CODEC " to 5.1 PCM for an eARC receiver, or to stereo",
      "dts_restore_plus contributors");

  bdec_class->start = GST_DEBUG_FUNCPTR (gst_pcm51dec_start);
  bdec_class->stop = GST_DEBUG_FUNCPTR (gst_pcm51dec_stop);
  bdec_class->set_format = GST_DEBUG_FUNCPTR (gst_pcm51dec_set_format);
  bdec_class->parse = GST_DEBUG_FUNCPTR (gst_pcm51dec_parse);
  bdec_class->handle_frame = GST_DEBUG_FUNCPTR (gst_pcm51dec_handle_frame);
  bdec_class->flush = GST_DEBUG_FUNCPTR (gst_pcm51dec_flush);
  bdec_class->getcaps = GST_DEBUG_FUNCPTR (gst_pcm51dec_getcaps);
#ifdef PCM51_TRUEHD
  bdec_class->sink_event = GST_DEBUG_FUNCPTR (gst_pcm51dec_sink_event);
#endif
  owner_quark = g_quark_from_static_string (PCM51_OWNER);
}

static void
gst_pcm51dec_init (GstPcm51Dec * self)
{
  g_mutex_init (&self->lock);
  g_cond_init (&self->wake);
  gst_audio_decoder_set_use_default_pad_acceptcaps (GST_AUDIO_DECODER (self), TRUE);
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (pcm51_debug, PCM51_NAME, 0, PCM51_CODEC " to 5.1 PCM");
  av_log_set_level (AV_LOG_ERROR);
  luna_call_start ();
  /* Above truehddec and avdec_dca, which gstcool.conf ranks 290: both stay in place for
   * while this plugin is not staged. */
  return gst_element_register (plugin, PCM51_NAME, GST_RANK_PRIMARY + 100,
      gst_pcm51dec_get_type ());
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, PCM51_PLUGIN,
    PCM51_CODEC " decoder with 5.1 PCM output for webOS 22-24",
    plugin_init, VERSION, "LGPL", GST_PACKAGE_NAME, GST_PACKAGE_ORIGIN);
