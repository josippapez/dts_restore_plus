/* DTS-HD MA to an eARC receiver through LG's own E-AC-3 passthrough. Kernel 4.4 (webOS 6)
 * only, EXPERIMENTAL: off without the test marker below, and no TV has run it.
 *
 * dtsddp is a bin around dtsdec. When ddp_decide() allows it, the first DTS frame switches
 * the bin from dtsdec to
 *     dts2eac3 ! ac3_audiodec
 * dts2eac3 turns three DTS frames (3 x 512 samples) into one silent E-AC-3 frame (1536
 * samples) and queues them as three 8192-byte IEC 61937 type IV bursts. For every E-AC-3
 * frame LG's decoder pushes, on its one src pad, PCM and a bitstream (ES) buffer carrying
 * buffer flag 1 << 17, which LG's sink hands whole to its ES renderer. The payload of that
 * buffer is swapped for the queued bursts: 24576 bytes, a 192 kHz stereo carrier, for both.
 * With high bitrate (DDP_HBR_MARKER) the bursts are 32768 bytes and the buffer 98304.
 *
 * What cannot be paired goes out as zeros, and any surprise hands the stream back to
 * dtsdec, so a fault is silence or the DTS core, never noise.
 *
 * gstdtsdec.c is included, not linked: the framing and packing below are its static
 * functions, and sharing them through a header would change webOS 25's verified binary.
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#include <fcntl.h>
#include <unistd.h>
#include <gst/gst.h>
#include <gst/base/gstadapter.h>

static gboolean ddp_register (GstPlugin *plugin);
#undef GST_ELEMENT_REGISTER
#define GST_ELEMENT_REGISTER(e, p) (gst_element_register_##e (p) && ddp_register (p))
/* "dtsdec" is the gated subclass below: on this kernel the core needs the noise guard. */
GType gst_dtsdec_gated_get_type (void);
#define gst_element_register(plugin, name, rank, type) \
  gst_element_register (plugin, name, rank, \
      strcmp (name, "dtsdec") ? (type) : gst_dtsdec_gated_get_type ())
#include "gstdtsdec.c"
#undef gst_element_register

#include "eac3-silence.h"
#include "lgroute-4.4.h"
#include "gst116/renderer-gate.h"

/* '1': LG's decoder runs on the silent frames and its ES buffers pass untouched, which
 * measures them. '2': they are swapped. Anything else, or no file: plain dtsdec. */
#ifndef DDP_MARKER
#define DDP_MARKER "/run/dts25/home/dts25/4.4/ddp-test"
#endif
/* Written by init_4.4.sh when LG's sink, decoder and liblxa are the analysed builds. */
#define DDP_OK LGROUTE_RUN "/ddp-ok"

/* High bitrate, opt-in: earc_route-4.4 set up as tested (es_ch 8, es_rate 192000, es_out 1)
 * and its lease held, eARC runs at four times the rate, and so do the bursts. */
#ifndef DDP_HBR_MARKER
#define DDP_HBR_MARKER "/run/dts25/home/dts25/4.4/hbr"
#endif
#ifndef DDP_LEASE
#define DDP_LEASE "/dev/earc_route"
#endif
#ifndef DDP_PARAMS
#define DDP_PARAMS "/sys/module/earc_route/parameters"
#endif

/* The noise guard's answer (init_4.4.sh). */
#define DTS_RENDERER_OK LGROUTE_RUN "/renderer-ok"

#define DDP_RATE 192000
#define DDP_HBR_RATE 768000
#define DDP_FRAMES 3
#define DDP_CORE_PERIOD 2048    /* dts_iec61937_pack()'s period for 512 samples */
#define DDP_BURST 8192
#define DDP_HBR_BURST 32768
#define DDP_CHUNK (DDP_FRAMES * DDP_BURST)
#define DDP_HBR_CHUNK (DDP_FRAMES * DDP_HBR_BURST)
#define DDP_MAT_BURST 61440     /* 20 ms TrueHD MAT 2.0 burst; 8 bursts == 5 HBR chunks */
#define DDP_FIFO_CAP (DDP_HBR_CHUNK + DDP_MAT_BURST)
/* Pa Pb Pc Pd, then the DTS-HD start code and length. */
#define DDP_MAX_FRAME(burst) ((burst) - 8 - 12)
#define DDP_GROUP (32 * GST_MSECOND)
#define DDP_RESYNC (100 * GST_MSECOND)
/* How far LG's ES PTS may trail its frame. liblxa gives each ES buffer the PTS it last found
 * for a decoded frame (lxadec_decoder_get_capture_data keeps the old one on "find timestamp
 * Err"), so every miss adds a group; a tester's C1 missed once. Two frames never share a
 * buffer: LG cuts a backlog over 40320 bytes into 20160-byte pieces, which fail the size
 * check. So the lag is a run of misses, and up to three are allowed. */
#define DDP_LAG (3 * DDP_GROUP)
/* What LG's DSP gets to fade out and stop eARC before LG's sink can start it again. */
#define DDP_QUIET_WAIT (G_TIME_SPAN_SECOND / 2)
/* What LG's decoder writes into its caps for the silent frames, which are stereo. */
#define DDP_ACMOD 2
#define DDP_MAX_BAD 6
/* 4 s. liblxa takes at most 0.5 s of E-AC-3 ahead (1 s when sped up). */
#define DDP_MAX_QUEUE 128
/* LG's decoder marks a bitstream buffer with this. */
#define DDP_FLAG_ES (1u << 17)

/* LG's own word for E-AC-3 in Pass Through: st, ct, channel, rate, mix. */
static const long ddp_output[5] = { 2, 5, 0, 0, 0 };

/* ---- dtsdec, with the noise guard's gate in front of the core ---- */

typedef struct { GstDtsDec parent; } GstDtsDecGated;
typedef struct { GstDtsDecClass parent; } GstDtsDecGatedClass;
G_DEFINE_TYPE (GstDtsDecGated, gst_dtsdec_gated, GST_TYPE_DTSDEC)

/* The watcher reads the last "dts:" line: a name asks, "decoding" takes that back. */
static GstFlowReturn
gst_dtsdec_gated_handle_frame (GstAudioDecoder * bdec, GstBuffer * buffer)
{
  GstDtsDec *dts = GST_DTSDEC (bdec);
  GstPad *pad = GST_AUDIO_DECODER_SINK_PAD (bdec);
  gchar name[RENDERER_GATE_NAME];
  GstMapInfo map;
  gboolean drop;

  if (buffer && !dts->pt_decided) {
    if (!gst_buffer_map (buffer, &map, GST_MAP_READ))
      return GST_FLOW_ERROR;
    drop = gst_dtsdec_passthrough_decide (dts, map.data, map.size);
    gst_buffer_unmap (buffer, &map);
    if (drop)
      return gst_audio_decoder_finish_frame (bdec, NULL, 1);
    if (dts->pt_active && !dts->pt_hd && dts->passthrough == GST_DTSDEC_PASSTHROUGH_AUTO) {
      renderer_gate_name (name);
      lgroute_log ("dts: waiting for LG's sound renderer #%s", name);
      if (!renderer_gate_wait (DTS_RENDERER_OK, name, pad)) {
        /* A seek cut the wait short: ask again after it, or the whole film would be decoded. */
        gboolean flushing = GST_PAD_IS_FLUSHING (pad);
        gst_dtsdec_hd_stop (dts, flushing);
        if (flushing)
          return GST_FLOW_FLUSHING;
        lgroute_log ("dts: " RENDERER_GATE_REFUSED ", decoding");
      }
    }
  }
  return GST_AUDIO_DECODER_CLASS (gst_dtsdec_gated_parent_class)->handle_frame (bdec, buffer);
}

static void
gst_dtsdec_gated_class_init (GstDtsDecGatedClass * klass)
{
  GST_AUDIO_DECODER_CLASS (klass)->handle_frame = gst_dtsdec_gated_handle_frame;
}

static void
gst_dtsdec_gated_init (GstDtsDecGated * self)
{
  (void) self;
}

typedef struct
{
  GstClockTime pts;
  guint8 data[];                /* DDP_FRAMES bursts */
} DdpChunk;

typedef struct
{
  GstBin parent;
  GstPad *sinkpad, *srcpad;
  GstElement *dtsdec;
  GstElement *conv, *adec;      /* NULL until the bin switches to DDP */
  GstElement *lgsink;
  GstPad *lgpad;
  gulong lgprobe;
  guint index;
  gint mode;
  gsize burst;                  /* DDP_BURST, or DDP_HBR_BURST under the lease */
  gint lease_fd;
  gboolean decided;
  gboolean truehd;              /* TRUE for truehdddp (MAT 2.0 over HBR), FALSE for dtsddp */
  gint waited;                  /* buffers without a sync before the decision */

  /* LG's decoder pushes from its own thread. */
  GMutex lock;
  gboolean armed;               /* the DDP chain is the one linked, not parked */
  const gchar *failed;          /* why dtsdec takes over at the next DTS buffer */
  gboolean lost;                /* the sound output stopped being the receiver */
  gboolean unpaired_logged;
  GQueue chunks;
  GstClockTime es_pts;          /* the last ES buffer's, to count repeats */
  long start[5], seen[5];
  gboolean wrote;
  guint rewrites, lines;
  gint64 wrote_at, pcm_at, logged_at, stats_at, armed_at, polled_at;
  glong connects[3];            /* earc_route's es_connects, skips and quiet, as last logged */
  gboolean held;                /* "seamless" on LG's sink is ours */
  guint groups, core_only, bad, es, pcm, swapped, zeroed, dropped, overflow, repeated, skipped;
} GstDtsDdp;
typedef struct { GstBinClass parent; gboolean is_truehd; } GstDtsDdpClass;
typedef struct { GstDtsDdp parent; } GstTruehdDdp;
typedef struct { GstDtsDdpClass parent; } GstTruehdDdpClass;

typedef struct
{
  GstElement parent;
  GstPad *sinkpad, *srcpad;
  GstDtsDdp *ddp;               /* the bin, which outlives its child */
  GstAdapter *adapter;
  AVFormatContext *mux;
  AVPacket *pkt;
  DdpChunk *chunk;              /* the group being filled; unfilled slots are zero */
  gint frames;
  gint bad;                     /* consecutive slots left silent */
  gboolean core_stuck;          /* a frame did not fit: the track goes on as its core */
  GstClockTime next_pts;        /* the next group's, NONE to take the source's */
  gboolean discont;
} GstDts2Eac3;
typedef struct { GstElementClass parent; } GstDts2Eac3Class;

typedef struct
{
  GstElement parent;
  GstPad *sinkpad, *srcpad;
  GstDtsDdp *ddp;               /* the bin, which outlives its child */
  GstAdapter *adapter;
  AVFormatContext *mux;
  AVPacket *pkt;
  gboolean synced;              /* a TrueHD major sync has been seen */
  guint8 *fifo;                 /* DDP_FIFO_CAP bytes, heap-allocated (GObject <= 64 KB) */
  gsize fifo_len;
  GstClockTime next_pts;        /* the next E-AC-3 frame's, NONE to take the source's */
  gboolean discont;
} GstTruehd2Eac3;
typedef struct { GstElementClass parent; } GstTruehd2Eac3Class;

typedef struct
{
  GstElement parent;
  GstPad *sinkpad, *srcpad;
} GstTruehdSilence;
typedef struct { GstElementClass parent; } GstTruehdSilenceClass;

GType gst_dtsddp_get_type (void);
GType gst_truehdddp_get_type (void);
GType gst_dts2eac3_get_type (void);
GType gst_truehd2eac3_get_type (void);
GType gst_truehdsilence_get_type (void);
G_DEFINE_TYPE (GstDtsDdp, gst_dtsddp, GST_TYPE_BIN)
G_DEFINE_TYPE (GstTruehdDdp, gst_truehdddp, GST_TYPE_BIN)
G_DEFINE_TYPE (GstDts2Eac3, gst_dts2eac3, GST_TYPE_ELEMENT)
G_DEFINE_TYPE (GstTruehd2Eac3, gst_truehd2eac3, GST_TYPE_ELEMENT)
G_DEFINE_TYPE (GstTruehdSilence, gst_truehdsilence, GST_TYPE_ELEMENT)

/* ---- shared between the two elements ---- */

static void
ddp_fail (GstDtsDdp * self, const gchar * reason)
{
  g_mutex_lock (&self->lock);
  if (!self->failed) {
    self->failed = reason;
    lgroute_log ("ddp: failed: %s", reason);
  }
  g_mutex_unlock (&self->lock);
}

static void
ddp_queue (GstDtsDdp * self, DdpChunk * chunk)
{
  g_mutex_lock (&self->lock);
  self->groups++;
  g_queue_push_tail (&self->chunks, chunk);
  if (g_queue_get_length (&self->chunks) > DDP_MAX_QUEUE) {
    g_free (g_queue_pop_head (&self->chunks));
    self->overflow++;
  }
  g_mutex_unlock (&self->lock);
}

static DdpChunk *
ddp_chunk_new (GstDtsDdp * self)
{
  return g_malloc0 (sizeof (DdpChunk) + DDP_FRAMES * self->burst);
}

static void
ddp_clear (GstDtsDdp * self)
{
  g_mutex_lock (&self->lock);
  while (!g_queue_is_empty (&self->chunks))
    g_free (g_queue_pop_head (&self->chunks));
  g_mutex_unlock (&self->lock);
}

/* LG's ES buffers come in the order of its E-AC-3 frames, so they take the queue in order.
 * Their PTS is only a lower bound (DDP_LAG): chunks more than half a group before it were
 * skipped by LG and go, and the head is taken unless it is more than DDP_LAG after it. NULL,
 * with the queue kept, otherwise. Called with the lock held. */
static DdpChunk *
ddp_take (GstDtsDdp * self, GstClockTime pts)
{
  DdpChunk *head = NULL;

  if (GST_CLOCK_TIME_IS_VALID (pts)) {
    self->repeated += pts == self->es_pts;
    self->es_pts = pts;
    while ((head = g_queue_peek_head (&self->chunks)) && head->pts + DDP_GROUP / 2 < pts) {
      g_free (g_queue_pop_head (&self->chunks));
      self->skipped++;
    }
  }
  if (!head || head->pts > pts + DDP_LAG) {
    if (!self->unpaired_logged)
      lgroute_log ("ddp: no bursts for the ES buffer at %" GST_TIME_FORMAT " (%u queued, the first at %"
          GST_TIME_FORMAT ")", GST_TIME_ARGS (pts), g_queue_get_length (&self->chunks),
          GST_TIME_ARGS (self->chunks.head ? ((DdpChunk *) self->chunks.head->data)->pts
              : GST_CLOCK_TIME_NONE));
    self->unpaired_logged = TRUE;
    return NULL;
  }
  return g_queue_pop_head (&self->chunks);
}

/* Reads LG's eARC output word, logs what changed, and writes LG's own E-AC-3 value over one
 * with which liblxa does not connect its ES renderer (it decides in lxao_play). point names
 * a set-up step for the log; set_up writes whatever the pace, and a rewrite while buffers
 * flow happens at most 3 times, 1 s apart. TRUE while LG does not mix eARC. A parked
 * decoder must not write: ddp_fall_back() clears armed, then puts LG's word back. */
static gboolean
ddp_control (GstDtsDdp * self, const gchar * point, gboolean set_up)
{
  gint64 now = g_get_monotonic_time ();
  gint lease_fd = -1;
  long out[5];
  gboolean ok;

  g_mutex_lock (&self->lock);
  ok = self->armed && lgroute_control_get_output (out) == 0;
  if (ok && (point || (memcmp (out, self->seen, sizeof out)
              && now - self->logged_at >= G_TIME_SPAN_SECOND && self->lines < 20))) {
    lgroute_log ("ddp: eARC output %ld,%ld,%ld,%ld,%ld (%s)", out[0], out[1], out[2], out[3],
        out[4], point ? point : "changed");
    memcpy (self->seen, out, sizeof out);
    self->logged_at = now;
    self->lines++;
  }
  /* A non-PCM word LG writes while buffers flow is for the next track, when the user switches:
   * in every log the stream stopped within .31 s of one. Written over, with eARC still forced
   * to our shape by the lease, the AC-3 track was silent on a CX (#86). So this stream ends
   * here: its last buffers are dropped, LG's word stays and the lease goes. */
  if (ok && !point && !set_up && out[0] == 2 && out[1] > 1 && !(out[1] >= 5 && out[1] <= 7)
      && now - self->wrote_at >= G_TIME_SPAN_SECOND) {
    lgroute_log ("ddp: LG set eARC up for the next track, this one ends");
    self->armed = ok = FALSE;
    lease_fd = self->lease_fd;
    self->lease_fd = -1;
  }
  /* With our lease held, a mixed (out[4] == 1) output is ours to overwrite: LG writes
   * PCM-mixed when it switches from AC-3 to DTS-HD before the lease opens, and
   * waiting for it to clear left the track silent on a C1. */
  if (ok && (out[4] == 0 || self->lease_fd >= 0) && out[0] != 1
      && !(out[0] == 2 && out[1] >= 5 && out[1] <= 7 && out[4] == 0)
      && (set_up || (!point && self->rewrites < 3
              && now - self->wrote_at >= G_TIME_SPAN_SECOND))) {
    gboolean accepted;
    if (!set_up)
      self->rewrites++;
    self->wrote = TRUE;
    self->wrote_at = now;
    if (!set_up && out[1] == 1)
      self->pcm_at = now;
    accepted = lgroute_control_set_output (ddp_output) == 0;
    if (accepted)
      out[4] = 0;
    lgroute_log ("ddp: eARC output set to LG's E-AC-3 value: %s",
        accepted ? "accepted" : "refused");
  }
  g_mutex_unlock (&self->lock);
  if (lease_fd >= 0)
    close (lease_fd);
  return ok && out[4] == 0;
}

/* Puts back the word LG had at the start, unless LG has changed it since. When another track
 * follows, LG has written that track's word by now, and for E-AC-3 it is the same as ours: the
 * start's PCM word over it played that track as PCM on a C1 (#146). For a track LG calls PCM,
 * ddp_control() has just written over its word, so the start's goes back. */
static void
ddp_restore (GstDtsDdp * self, gboolean next_track)
{
  long out[5];

  g_mutex_lock (&self->lock);
  if (!self->wrote || lgroute_control_get_output (out) || memcmp (out, ddp_output, sizeof out))
    ;
  else if (next_track && g_get_monotonic_time () - self->pcm_at >= G_TIME_SPAN_SECOND)
    lgroute_log ("ddp: another track follows, eARC output stays");
  else
    lgroute_log ("ddp: eARC output back to %ld,%ld,%ld,%ld,%ld: %s", self->start[0],
        self->start[1], self->start[2], self->start[3], self->start[4],
        lgroute_control_set_output (self->start) == 0 ? "accepted" : "refused");
  self->wrote = FALSE;
  g_mutex_unlock (&self->lock);
}

/* ---- dts2eac3 ---- */

static AVFormatContext *
ddp_muxer (gint rate, gboolean truehd)
{
  AVFormatContext *mux = NULL;
  AVStream *st;
  guint8 *hdr = NULL;
  gboolean ok = avformat_alloc_output_context2 (&mux, NULL, "spdif", NULL) >= 0
      && (st = avformat_new_stream (mux, NULL)) && avio_open_dyn_buf (&mux->pb) >= 0;

  if (ok) {
    st->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
    st->codecpar->codec_id = truehd ? AV_CODEC_ID_TRUEHD : AV_CODEC_ID_DTS;
    st->codecpar->sample_rate = 48000;
    ok = (truehd || (av_opt_set_int (mux->priv_data, "dtshd_rate", rate, 0) >= 0
            && av_opt_set_int (mux->priv_data, "dtshd_fallback_time", 0, 0) >= 0))
        && av_opt_set (mux->priv_data, "spdif_flags", "be", 0) >= 0
        && avformat_write_header (mux, NULL) >= 0;
    avio_close_dyn_buf (mux->pb, &hdr);
    av_free (hdr);
    mux->pb = NULL;
  }
  if (!ok) {
    avformat_free_context (mux);
    mux = NULL;
  }
  return mux;
}

/* One burst into out. spdif_header_dts4() sends a frame too large for the period as its
 * core alone; the core is asked for here, so that a burst holds exactly what was asked or
 * is not used. From the first such frame on, the track goes as its core: a receiver that
 * switched between DTS-HD and DTS per frame did not stay on either. FALSE leaves the slot
 * silent. */
static gboolean
dts2eac3_burst (GstDts2Eac3 * self, const guint8 * d, gsize size, guint8 * out)
{
  gsize burst = self->ddp->burst;
  gboolean ok;
  guint8 *data = NULL;
  gint len;

  if (!self->core_stuck && size > DDP_MAX_FRAME (burst)) {
    self->core_stuck = TRUE;
    lgroute_log ("ddp: a DTS-HD frame does not fit its burst, the rest of this track goes as its core");
  }
  if (self->core_stuck)
    size = dts_core_size (d, (gint) size);
  if (avio_open_dyn_buf (&self->mux->pb) < 0)
    return FALSE;
  self->pkt->data = (guint8 *) d;
  self->pkt->size = (int) size;
  ok = av_write_frame (self->mux, self->pkt) >= 0;
  self->pkt->data = NULL;
  self->pkt->size = 0;
  len = avio_close_dyn_buf (self->mux->pb, &data);
  self->mux->pb = NULL;
  ok = ok && len == (gint) burst && GST_READ_UINT16_BE (data + DTS_HD_LEN_OFFSET) == size;
  if (ok)
    memcpy (out, data, burst);
  av_free (data);
  if (ok && self->core_stuck) {
    g_mutex_lock (&self->ddp->lock);
    self->ddp->core_only++;
    g_mutex_unlock (&self->ddp->lock);
  }
  return ok;
}

/* Queues the group, the slots still empty as zero bursts, and sends its E-AC-3 frame. The
 * chunk is queued first: LG's decoder may answer before the push returns. */
static GstFlowReturn
dts2eac3_push_group (GstDts2Eac3 * self)
{
  GstBuffer *out;
  GstFlowReturn ret;

  if (self->frames == 0)
    return GST_FLOW_OK;
  out = gst_buffer_new_allocate (NULL, sizeof eac3_silence, NULL);
  gst_buffer_fill (out, 0, eac3_silence, sizeof eac3_silence);
  GST_BUFFER_PTS (out) = self->chunk->pts = self->next_pts;
  GST_BUFFER_DURATION (out) = DDP_GROUP;
  if (self->discont)
    GST_BUFFER_FLAG_SET (out, GST_BUFFER_FLAG_DISCONT);
  ddp_queue (self->ddp, self->chunk);
  self->chunk = ddp_chunk_new (self->ddp);
  self->frames = 0;
  self->discont = FALSE;
  self->next_pts += DDP_GROUP;

  ret = gst_pad_push (self->srcpad, out);
  if (ret == GST_FLOW_ERROR || ret == GST_FLOW_NOT_NEGOTIATED) {
    ddp_fail (self->ddp, "LG's decoder refused an E-AC-3 frame");
    ret = GST_FLOW_OK;
  }
  return ret;
}

/* One frame into the next slot. Groups run in 32 ms steps from the first frame's PTS; only
 * a source PTS more than 100 ms off that line starts a new one, in a new group. */
static GstFlowReturn
dts2eac3_frame (GstDts2Eac3 * self, const guint8 * d, gsize size, GstClockTime pts)
{
  GstFlowReturn ret = GST_FLOW_OK;
  GstClockTime expected = self->next_pts + self->frames * (DDP_GROUP / DDP_FRAMES);

  if (!GST_CLOCK_TIME_IS_VALID (self->next_pts) || (GST_CLOCK_TIME_IS_VALID (pts)
          && ABS (GST_CLOCK_DIFF (expected, pts)) > (GstClockTimeDiff) DDP_RESYNC)) {
    ret = dts2eac3_push_group (self);
    self->next_pts = GST_CLOCK_TIME_IS_VALID (pts) ? pts : 0;
    self->discont = TRUE;
  }

  if (dts_iec61937_pack (d, size, NULL, 0) == DDP_CORE_PERIOD
      && dts2eac3_burst (self, d, size, self->chunk->data + self->frames * self->ddp->burst)) {
    self->bad = 0;
  } else {
    g_mutex_lock (&self->ddp->lock);
    self->ddp->bad++;
    g_mutex_unlock (&self->ddp->lock);
    if (++self->bad > DDP_MAX_BAD)
      ddp_fail (self->ddp, "the DTS frames are no longer 512 samples at 48 kHz");
  }
  if (++self->frames == DDP_FRAMES && ret == GST_FLOW_OK)
    ret = dts2eac3_push_group (self);
  return ret;
}

/* Ends the current timeline: the group is padded and sent, half a frame is dropped. */
static GstFlowReturn
dts2eac3_break (GstDts2Eac3 * self)
{
  GstFlowReturn ret = dts2eac3_push_group (self);

  gst_adapter_clear (self->adapter);
  self->next_pts = GST_CLOCK_TIME_NONE;
  return ret;
}

static GstFlowReturn
dts2eac3_chain (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  GstDts2Eac3 *self = (GstDts2Eac3 *) parent;
  GstFlowReturn ret = GST_FLOW_OK;
  gsize avail;

  if (GST_BUFFER_IS_DISCONT (buffer))
    ret = dts2eac3_break (self);
  gst_adapter_push (self->adapter, buffer);
  while (ret == GST_FLOW_OK && (avail = gst_adapter_available (self->adapter)) >= 4) {
    const guint8 *d = gst_adapter_map (self->adapter, avail);
    gsize junk = 0;
    gint len = 0;

    while (avail - junk >= 4 && !(len = dts_frame_size (d + junk, (gint) (avail - junk))))
      junk++;
    gst_adapter_unmap (self->adapter);
    gst_adapter_flush (self->adapter, junk);
    avail -= junk;
    if (len <= 0 || (gsize) len > avail)
      break;
    guint64 distance;
    GstClockTime pts = gst_adapter_prev_pts (self->adapter, &distance);
    d = gst_adapter_map (self->adapter, len);
    ret = dts2eac3_frame (self, d, len, distance == 0 ? pts : GST_CLOCK_TIME_NONE);
    gst_adapter_unmap (self->adapter);
    gst_adapter_flush (self->adapter, len);
  }
  return ret;
}

static gboolean
dts2eac3_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  GstDts2Eac3 *self = (GstDts2Eac3 *) parent;
  gboolean ret;

  switch (GST_EVENT_TYPE (event)) {
    case GST_EVENT_CAPS:
    {
      GstCaps *caps = gst_caps_new_simple ("audio/x-eac3", "framed", G_TYPE_BOOLEAN, TRUE,
          "parsed", G_TYPE_BOOLEAN, TRUE, "rate", G_TYPE_INT, 48000,
          "channels", G_TYPE_INT, 2, NULL);
      gst_event_unref (event);
      ret = gst_pad_push_event (self->srcpad, gst_event_new_caps (caps));
      gst_caps_unref (caps);
      return ret;
    }
    case GST_EVENT_STREAM_START:
      self->core_stuck = FALSE;
      break;
    case GST_EVENT_SEGMENT:
    case GST_EVENT_EOS:
      dts2eac3_break (self);
      break;
    case GST_EVENT_FLUSH_STOP:
      ret = gst_pad_event_default (pad, parent, event);
      gst_adapter_clear (self->adapter);
      memset (self->chunk, 0, sizeof (DdpChunk) + DDP_FRAMES * self->ddp->burst);
      self->frames = 0;
      self->bad = 0;
      self->next_pts = GST_CLOCK_TIME_NONE;
      /* After LG's decoder was flushed: what it still had must not take the new bursts. */
      ddp_clear (self->ddp);
      return ret;
    default:
      break;
  }
  return gst_pad_event_default (pad, parent, event);
}

static GstStaticPadTemplate dts2eac3_src = GST_STATIC_PAD_TEMPLATE ("src", GST_PAD_SRC,
    GST_PAD_ALWAYS, GST_STATIC_CAPS ("audio/x-eac3"));

static void
gst_dts2eac3_init (GstDts2Eac3 * self)
{
  self->sinkpad = gst_pad_new_from_static_template (&sink_factory, "sink");
  gst_pad_set_chain_function (self->sinkpad, dts2eac3_chain);
  gst_pad_set_event_function (self->sinkpad, dts2eac3_event);
  gst_element_add_pad (GST_ELEMENT (self), self->sinkpad);
  self->srcpad = gst_pad_new_from_static_template (&dts2eac3_src, "src");
  gst_element_add_pad (GST_ELEMENT (self), self->srcpad);
  self->adapter = gst_adapter_new ();
  self->pkt = av_packet_alloc ();
  self->next_pts = GST_CLOCK_TIME_NONE;
}

static void
gst_dts2eac3_finalize (GObject * object)
{
  GstDts2Eac3 *self = (GstDts2Eac3 *) object;

  g_object_unref (self->adapter);
  avformat_free_context (self->mux);
  av_packet_free (&self->pkt);
  g_free (self->chunk);
  G_OBJECT_CLASS (gst_dts2eac3_parent_class)->finalize (object);
}

static void
gst_dts2eac3_class_init (GstDts2Eac3Class * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = gst_dts2eac3_finalize;
  gst_element_class_add_static_pad_template (element, &sink_factory);
  gst_element_class_add_static_pad_template (element, &dts2eac3_src);
  gst_element_class_set_static_metadata (element, "DTS to silent E-AC-3", "Codec/Parser/Audio",
      "Drives LG's E-AC-3 decoder while DTS-HD bursts wait for its bitstream output",
      "DTS restore");
}

/* ---- truehd2eac3 ---- */

static gboolean
truehd2eac3_reset_mux (GstTruehd2Eac3 * self)
{
  avformat_free_context (self->mux);
  self->mux = ddp_muxer (DDP_HBR_RATE, TRUE);
  self->synced = FALSE;
  if (!self->mux) {
    ddp_fail (self->ddp, "FFmpeg spdif muxer unavailable");
    return FALSE;
  }
  return TRUE;
}

static GstFlowReturn
truehd2eac3_push_chunk (GstTruehd2Eac3 * self, DdpChunk * chunk)
{
  GstBuffer *out;
  GstFlowReturn ret;

  out = gst_buffer_new_allocate (NULL, sizeof eac3_silence, NULL);
  gst_buffer_fill (out, 0, eac3_silence, sizeof eac3_silence);
  GST_BUFFER_PTS (out) = chunk->pts = self->next_pts;
  GST_BUFFER_DURATION (out) = DDP_GROUP;
  if (self->discont)
    GST_BUFFER_FLAG_SET (out, GST_BUFFER_FLAG_DISCONT);
  ddp_queue (self->ddp, chunk);
  self->discont = FALSE;
  self->next_pts += DDP_GROUP;

  ret = gst_pad_push (self->srcpad, out);
  if (ret == GST_FLOW_ERROR || ret == GST_FLOW_NOT_NEGOTIATED) {
    ddp_fail (self->ddp, "LG's decoder refused an E-AC-3 frame");
    ret = GST_FLOW_OK;
  }
  return ret;
}

/* Emits every full 98304-byte HBR chunk queued in fifo; on pad_tail (EOS/break), zero-pads
 * any partial tail into one last carrier frame so the last MAT burst reaches the receiver. */
static GstFlowReturn
truehd2eac3_drain (GstTruehd2Eac3 * self, gboolean pad_tail)
{
  GstFlowReturn ret = GST_FLOW_OK;

  while (self->fifo_len >= DDP_HBR_CHUNK && ret == GST_FLOW_OK) {
    DdpChunk *chunk = ddp_chunk_new (self->ddp);

    memcpy (chunk->data, self->fifo, DDP_HBR_CHUNK);
    self->fifo_len -= DDP_HBR_CHUNK;
    if (self->fifo_len)
      memmove (self->fifo, self->fifo + DDP_HBR_CHUNK, self->fifo_len);
    ret = truehd2eac3_push_chunk (self, chunk);
  }
  if (pad_tail && self->fifo_len && ret == GST_FLOW_OK) {
    DdpChunk *chunk = ddp_chunk_new (self->ddp);

    memcpy (chunk->data, self->fifo, self->fifo_len);
    self->fifo_len = 0;
    ret = truehd2eac3_push_chunk (self, chunk);
  }
  return ret;
}

static GstFlowReturn
truehd2eac3_break (GstTruehd2Eac3 * self)
{
  GstFlowReturn ret = truehd2eac3_drain (self, TRUE);

  gst_adapter_clear (self->adapter);
  if (self->synced)
    truehd2eac3_reset_mux (self);
  self->next_pts = GST_CLOCK_TIME_NONE;
  self->discont = TRUE;
  return ret;
}

static gboolean
truehd_is_major_sync (const guint8 * d, gsize size)
{
  return size >= 10 && GST_READ_UINT32_BE (d + 4) == 0xf8726fba;
}

static gboolean
truehd_rate_outside_48k (const guint8 * d, gsize size)
{
  return size >= 8 && GST_READ_UINT32_BE (d + 4) == 0xf8726fba
      && (size < 10 || (d[8] >> 4) > 2);
}

static GstFlowReturn
truehd2eac3_au (GstTruehd2Eac3 * self, const guint8 * d, gsize size, GstClockTime pts)
{
  GstFlowReturn ret = GST_FLOW_OK;
  guint8 *data = NULL;
  gint len;
  gboolean ok;

  if (truehd_rate_outside_48k (d, size)) {
    ddp_fail (self->ddp, "TrueHD rate outside the 48 kHz family");
    return GST_FLOW_OK;
  }
  if (!self->synced) {
    if (!truehd_is_major_sync (d, size))
      return GST_FLOW_OK;
    self->synced = TRUE;
  }
  if (!GST_CLOCK_TIME_IS_VALID (self->next_pts)) {
    self->next_pts = GST_CLOCK_TIME_IS_VALID (pts) ? pts : 0;
    self->discont = TRUE;
  } else if (GST_CLOCK_TIME_IS_VALID (pts)) {
    GstClockTime buffered = (self->fifo_len * DDP_GROUP) / DDP_HBR_CHUNK;
    GstClockTime expected = self->next_pts + buffered;

    if (ABS (GST_CLOCK_DIFF (expected, pts)) > (GstClockTimeDiff) DDP_RESYNC) {
      ret = truehd2eac3_drain (self, TRUE);
      if (!truehd2eac3_reset_mux (self) || !truehd_is_major_sync (d, size))
        return ret;
      self->synced = TRUE;
      self->next_pts = pts;
      self->discont = TRUE;
    }
  }

  if (!self->mux || avio_open_dyn_buf (&self->mux->pb) < 0)
    return ret;
  self->pkt->data = (guint8 *) d;
  self->pkt->size = (int) size;
  self->pkt->pts = self->pkt->dts = AV_NOPTS_VALUE;
  ok = av_write_frame (self->mux, self->pkt) >= 0;
  self->pkt->data = NULL;
  self->pkt->size = 0;
  len = avio_close_dyn_buf (self->mux->pb, &data);
  self->mux->pb = NULL;
  if (!ok || len < 0) {
    av_free (data);
    g_mutex_lock (&self->ddp->lock);
    self->ddp->bad++;
    g_mutex_unlock (&self->ddp->lock);
    return ret;
  }
  if (len > 0) {
    gsize off = 0;

    while (off < (gsize) len && ret == GST_FLOW_OK) {
      gsize space = DDP_FIFO_CAP - self->fifo_len;
      gsize take = MIN ((gsize) len - off, space);

      memcpy (self->fifo + self->fifo_len, data + off, take);
      self->fifo_len += take;
      off += take;
      ret = truehd2eac3_drain (self, FALSE);
    }
  }
  av_free (data);
  return ret;
}

static GstFlowReturn
truehd2eac3_chain (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  GstTruehd2Eac3 *self = (GstTruehd2Eac3 *) parent;
  GstFlowReturn ret = GST_FLOW_OK;
  gsize avail;
  (void) pad;

  if (GST_BUFFER_IS_DISCONT (buffer))
    ret = truehd2eac3_break (self);
  gst_adapter_push (self->adapter, buffer);
  while (ret == GST_FLOW_OK && (avail = gst_adapter_available (self->adapter)) >= 4) {
    const guint8 *d = gst_adapter_map (self->adapter, 4);
    gint len = (GST_READ_UINT16_BE (d) & 0xfff) * 2;
    guint64 distance;
    GstClockTime pts;

    gst_adapter_unmap (self->adapter);
    if (len < 8) {
      gst_adapter_flush (self->adapter, 2);
      continue;
    }
    if ((gsize) len > avail)
      break;
    pts = gst_adapter_prev_pts (self->adapter, &distance);
    d = gst_adapter_map (self->adapter, len);
    ret = truehd2eac3_au (self, d, len, distance == 0 ? pts : GST_CLOCK_TIME_NONE);
    gst_adapter_unmap (self->adapter);
    gst_adapter_flush (self->adapter, len);
  }
  return ret;
}

static gboolean
truehd2eac3_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  GstTruehd2Eac3 *self = (GstTruehd2Eac3 *) parent;
  gboolean ret;

  switch (GST_EVENT_TYPE (event)) {
    case GST_EVENT_CAPS:
    {
      GstCaps *caps = gst_caps_new_simple ("audio/x-eac3", "framed", G_TYPE_BOOLEAN, TRUE,
          "parsed", G_TYPE_BOOLEAN, TRUE, "rate", G_TYPE_INT, 48000,
          "channels", G_TYPE_INT, 2, NULL);
      gst_event_unref (event);
      ret = gst_pad_push_event (self->srcpad, gst_event_new_caps (caps));
      gst_caps_unref (caps);
      return ret;
    }
    case GST_EVENT_STREAM_START:
      truehd2eac3_drain (self, TRUE);
      gst_adapter_clear (self->adapter);
      self->fifo_len = 0;
      truehd2eac3_reset_mux (self);
      self->next_pts = GST_CLOCK_TIME_NONE;
      self->discont = TRUE;
      break;
    case GST_EVENT_SEGMENT:
    case GST_EVENT_EOS:
      truehd2eac3_break (self);
      break;
    case GST_EVENT_FLUSH_STOP:
      ret = gst_pad_event_default (pad, parent, event);
      gst_adapter_clear (self->adapter);
      self->fifo_len = 0;
      truehd2eac3_reset_mux (self);
      self->next_pts = GST_CLOCK_TIME_NONE;
      self->discont = TRUE;
      ddp_clear (self->ddp);
      return ret;
    default:
      break;
  }
  return gst_pad_event_default (pad, parent, event);
}

static GstStaticPadTemplate truehd_sink_factory = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK,
    GST_PAD_ALWAYS, GST_STATIC_CAPS ("audio/x-true-hd"));

static void
gst_truehd2eac3_init (GstTruehd2Eac3 * self)
{
  self->sinkpad = gst_pad_new_from_static_template (&truehd_sink_factory, "sink");
  gst_pad_set_chain_function (self->sinkpad, truehd2eac3_chain);
  gst_pad_set_event_function (self->sinkpad, truehd2eac3_event);
  gst_element_add_pad (GST_ELEMENT (self), self->sinkpad);
  self->srcpad = gst_pad_new_from_static_template (&dts2eac3_src, "src");
  gst_element_add_pad (GST_ELEMENT (self), self->srcpad);
  self->adapter = gst_adapter_new ();
  self->pkt = av_packet_alloc ();
  self->fifo = g_malloc (DDP_FIFO_CAP);
  self->next_pts = GST_CLOCK_TIME_NONE;
  self->discont = TRUE;
}

static void
gst_truehd2eac3_finalize (GObject * object)
{
  GstTruehd2Eac3 *self = (GstTruehd2Eac3 *) object;

  g_object_unref (self->adapter);
  avformat_free_context (self->mux);
  av_packet_free (&self->pkt);
  g_free (self->fifo);
  G_OBJECT_CLASS (gst_truehd2eac3_parent_class)->finalize (object);
}

static void
gst_truehd2eac3_class_init (GstTruehd2Eac3Class * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = gst_truehd2eac3_finalize;
  gst_element_class_add_static_pad_template (element, &truehd_sink_factory);
  gst_element_class_add_static_pad_template (element, &dts2eac3_src);
  gst_element_class_set_static_metadata (element, "TrueHD to silent E-AC-3", "Codec/Parser/Audio",
      "Drives LG's E-AC-3 decoder while TrueHD MAT bursts wait for its bitstream output",
      "DTS restore");
}

/* ---- truehdsilence: fallback when truehddec is not staged ---- */

static GstStaticPadTemplate ddp_src = GST_STATIC_PAD_TEMPLATE ("src", GST_PAD_SRC,
    GST_PAD_ALWAYS, GST_STATIC_CAPS ("audio/x-raw"));

static GstFlowReturn
truehdsilence_chain (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  GstTruehdSilence *self = (GstTruehdSilence *) parent;
  GstClockTime dur;
  gsize bytes;
  GstBuffer *out;
  (void) pad;

  /* 48 kHz S16LE stereo (4 bytes/sample): size from buffer duration when valid
   * so duration and PCM length always agree; otherwise count TrueHD AUs (40 samples/AU). */
  if (GST_BUFFER_DURATION_IS_VALID (buffer) && GST_BUFFER_DURATION (buffer) > 0) {
    guint64 samples;
    dur = GST_BUFFER_DURATION (buffer);
    samples = gst_util_uint64_scale_round (dur, 48000, GST_SECOND);
    if (!samples)
      samples = 40;
    bytes = (gsize) samples * 4;
  } else {
    GstMapInfo map;
    guint aus = 0;
    if (gst_buffer_map (buffer, &map, GST_MAP_READ)) {
      gsize off = 0;
      while (off + 4 <= map.size) {
        gsize len = (GST_READ_UINT16_BE (map.data + off) & 0xfff) * 2;
        if (len < 8 || off + len > map.size)
          break;
        aus++;
        off += len;
      }
      gst_buffer_unmap (buffer, &map);
    }
    if (!aus)
      aus = 1;
    bytes = (gsize) aus * 160;
    dur = gst_util_uint64_scale_round (aus, GST_SECOND, 1200);
  }
  out = gst_buffer_new_allocate (NULL, bytes, NULL);
  gst_buffer_memset (out, 0, 0, bytes);
  GST_BUFFER_PTS (out) = GST_BUFFER_PTS (buffer);
  GST_BUFFER_DURATION (out) = dur;
  gst_buffer_unref (buffer);
  return gst_pad_push (self->srcpad, out);
}

static gboolean
truehdsilence_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  GstTruehdSilence *self = (GstTruehdSilence *) parent;

  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps = gst_caps_new_simple ("audio/x-raw", "format", G_TYPE_STRING, "S16LE",
        "layout", G_TYPE_STRING, "interleaved", "rate", G_TYPE_INT, 48000,
        "channels", G_TYPE_INT, 2, NULL);
    gboolean ret;
    gst_event_unref (event);
    ret = gst_pad_push_event (self->srcpad, gst_event_new_caps (caps));
    gst_caps_unref (caps);
    return ret;
  }
  return gst_pad_event_default (pad, parent, event);
}

static void
gst_truehdsilence_init (GstTruehdSilence * self)
{
  self->sinkpad = gst_pad_new_from_static_template (&truehd_sink_factory, "sink");
  gst_pad_set_chain_function (self->sinkpad, truehdsilence_chain);
  gst_pad_set_event_function (self->sinkpad, truehdsilence_event);
  gst_element_add_pad (GST_ELEMENT (self), self->sinkpad);
  self->srcpad = gst_pad_new_from_static_template (&ddp_src, "src");
  gst_element_add_pad (GST_ELEMENT (self), self->srcpad);
}

static void
gst_truehdsilence_class_init (GstTruehdSilenceClass * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  gst_element_class_add_static_pad_template (element, &truehd_sink_factory);
  gst_element_class_add_static_pad_template (element, &ddp_src);
  gst_element_class_set_static_metadata (element, "TrueHD silent fallback", "Codec/Decoder/Audio",
      "Outputs silent stereo PCM when truehddec is not installed", "DTS restore");
}

/* ---- dtsddp ---- */

static void
ddp_release (GstDtsDdp * self)
{
  if (self->lease_fd >= 0)
    close (self->lease_fd);
  self->lease_fd = -1;
}

static glong
ddp_param (const gchar * name)
{
  gchar *path = g_build_filename (DDP_PARAMS, name, NULL), *text = NULL;
  glong value = g_file_get_contents (path, &text, NULL, NULL) ? strtol (text, NULL, 10) : -1;

  g_free (path);
  g_free (text);
  return value;
}

/* Logs earc_route's count of eARC connects when it moved: a receiver changes mode at each. */
static void
ddp_connects (GstDtsDdp * self, const gchar * point)
{
  glong now[3] = { ddp_param ("es_connects"), ddp_param ("skips"), ddp_param ("quiet") };

  g_mutex_lock (&self->lock);
  if (self->lease_fd >= 0 && now[2] >= 0 && memcmp (now, self->connects, sizeof now)) {
    memcpy (self->connects, now, sizeof now);
    lgroute_log ("ddp: eARC connects %ld, left out %ld, quiet %ld, at %s", now[0], now[1], now[2], point);
  }
  g_mutex_unlock (&self->lock);
}

/* NULL with the lease held and self->burst at four times the rate, else why not. The kernel
 * drops the lease when the descriptor closes, a crash included. With a quiet parameter,
 * earc_route takes the option q: it stops eARC here and LG's ES renderer starts it, once. LG's
 * sink connects that renderer only after this streaming thread's caps, so the wait is enough. */
static const gchar *
ddp_hbr (GstDtsDdp * self)
{
  gchar value[2] = { '1' + self->index, 'q' };
  gsize length = ddp_param ("quiet") >= 0 ? 2 : 1;

  if (access (DDP_HBR_MARKER, F_OK))
    return "no marker";
  if (ddp_param ("es_ch") != 8 || ddp_param ("es_rate") != DDP_RATE || ddp_param ("es_out") != 1)
    return "earc_route is not set to es_ch 8, es_rate 192000, es_out 1";
  self->lease_fd = open (DDP_LEASE, O_WRONLY | O_CLOEXEC);
  if (self->lease_fd < 0)
    return "earc_route's lease did not open";
  if (write (self->lease_fd, value, length) != (gssize) length) {
    ddp_release (self);
    return "earc_route refused the lease";
  }
  if (length == 2 && ddp_param ("quiet") == 1) {
    ddp_connects (self, "the stop");
    g_usleep (DDP_QUIET_WAIT);
  }
  self->burst = DDP_HBR_BURST;
  return NULL;
}

static void
ddp_target (GstDtsDdp * self, GstElement * first, GstElement * last)
{
  GstPad *pad = first ? gst_element_get_static_pad (first, "sink") : NULL;

  gst_ghost_pad_set_target (GST_GHOST_PAD (self->sinkpad), pad);
  if (pad)
    gst_object_unref (pad);
  pad = last ? gst_element_get_static_pad (last, "src") : NULL;
  gst_ghost_pad_set_target (GST_GHOST_PAD (self->srcpad), pad);
  if (pad)
    gst_object_unref (pad);
}

/* What LG's decoder pushes, on its own thread; once parked, nothing of it goes on. */
static GstPadProbeReturn
ddp_decoded (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  GstDtsDdp *self = data;
  GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER (info);
  gboolean es = GST_BUFFER_FLAG_IS_SET (buffer, DDP_FLAG_ES);
  gsize size = gst_buffer_get_size (buffer), chunk_size = DDP_FRAMES * self->burst;
  gboolean receiver = lgroute_control_receiver ();
  gboolean unmixed = ddp_control (self, NULL, FALSE);
  gint64 now = g_get_monotonic_time ();
  GstPadProbeReturn ret = GST_PAD_PROBE_OK;
  DdpChunk *chunk = NULL;
  gboolean swap = FALSE, zero = FALSE;

  if (now - self->armed_at < 10 * G_TIME_SPAN_SECOND && now - self->polled_at >= G_TIME_SPAN_SECOND / 5) {
    self->polled_at = now;
    ddp_connects (self, "a buffer");
  }
  g_mutex_lock (&self->lock);
  if (!self->armed) {
    g_mutex_unlock (&self->lock);
    return GST_PAD_PROBE_DROP;
  }
  if (!receiver && !self->lost) {
    self->lost = TRUE;
    lgroute_log ("ddp: sound output is no longer the receiver, silence until the next stream");
  }
  if (es) {
    if (self->es++ < 3) {
      guint8 head[8] = { 0 };
      GstMemory *mem = gst_buffer_n_memory (buffer) ? gst_buffer_peek_memory (buffer, 0) : NULL;
      gst_buffer_extract (buffer, 0, head, sizeof head);
      lgroute_log ("ddp: ES buffer, %" G_GSIZE_FORMAT " bytes, %02x%02x%02x%02x%02x%02x%02x%02x, pts %"
          GST_TIME_FORMAT ", memory %s", size, head[0], head[1], head[2], head[3], head[4], head[5],
          head[6], head[7], GST_TIME_ARGS (GST_BUFFER_PTS (buffer)),
          mem && mem->allocator ? mem->allocator->mem_type : "unknown");
    }
    chunk = ddp_take (self, GST_BUFFER_PTS (buffer));
    if (self->mode == 2) {
      if (size != DDP_CHUNK && !self->failed) {
        self->failed = "LG's ES buffer is not 24576 bytes";
        lgroute_log ("ddp: failed: LG's ES buffer is %" G_GSIZE_FORMAT " bytes, not %d", size, DDP_CHUNK);
      }
      if (self->failed)
        ret = GST_PAD_PROBE_DROP;
      else
        zero = !(swap = chunk && unmixed && !self->lost);
    }
  } else {
    self->pcm++;
    zero = self->lost;
  }

  if (swap || zero) {
    GST_PAD_PROBE_INFO_DATA (info) = buffer = gst_buffer_make_writable (buffer);
    /* LG's decoder sizes them for 192 kHz; under the lease eARC takes four times that. */
    if (es && size != chunk_size) {
      gst_buffer_replace_all_memory (buffer, gst_allocator_alloc (NULL, chunk_size, NULL));
      size = chunk_size;
    }
    if ((swap ? gst_buffer_fill (buffer, 0, chunk->data, size)
            : gst_buffer_memset (buffer, 0, 0, size)) != size)
      ret = GST_PAD_PROBE_DROP;
  }
  self->swapped += swap;
  self->zeroed += es && zero;
  self->dropped += ret == GST_PAD_PROBE_DROP;
  if (now - self->stats_at >= 10 * G_TIME_SPAN_SECOND) {
    if (self->stats_at)
      lgroute_log ("ddp: %u groups, %u core-only and %u bad frames; %u ES buffers (%u swapped, %u zeroed, "
          "%u dropped, %u with a repeated PTS), %u PCM; %u queued, %u skipped by LG, %u lost", self->groups,
          self->core_only, self->bad, self->es, self->swapped, self->zeroed, self->dropped, self->repeated,
          self->pcm, g_queue_get_length (&self->chunks), self->skipped, self->overflow);
    self->stats_at = now;
  }
  g_mutex_unlock (&self->lock);
  g_free (chunk);
  return ret;
}

/* After a track switch LG's sink connects eARC twice in a row, and the receiver can then miss the
 * DTS-HD (#86): a stream start with a new ID restarts the last track's renderer, and the caps open
 * this track's. "seamless" makes the sink leave the restart out, so it is on while a stream start
 * passes with eARC stopped. About a second of the last track is still queued in front of the sink,
 * so this track's stream start gets there after the probe.
 * The sink ignores caps equal to the last track's, and those can only be equal with the same acmod.
 * The restart is then the only connect, and stays. */
static void
ddp_hold_restart (GstDtsDdp * self, GstPad * pad, GstEvent * event)
{
  GObject *sink = G_OBJECT (GST_PAD_PARENT (pad));
  gboolean start = event && GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START, seamless = TRUE;
  GstCaps *last;
  GstStructure *s;
  guint acmod = 0;

  if (self->held && !start) {
    g_object_set (sink, "seamless", FALSE, NULL);
    self->held = FALSE;
  }
  if (self->held || !start || ddp_param ("quiet") != 1
      || !g_object_class_find_property (G_OBJECT_GET_CLASS (sink), "seamless")
      || !(last = gst_pad_get_current_caps (pad)))
    return;
  s = gst_caps_get_structure (last, 0);
  gst_structure_get_uint (s, "acmod", &acmod);
  if (acmod != DDP_ACMOD && !gst_structure_has_field (s, "DUMMY"))
    g_object_get (sink, "seamless", &seamless, NULL);
  gst_caps_unref (last);
  if (seamless)
    return;
  g_object_set (sink, "seamless", TRUE, NULL);
  self->held = TRUE;
  lgroute_log ("ddp: LG's sink does not restart the last track's renderer (acmod %u)", acmod);
}

/* LG's sink opens its renderer for new caps, so the output word is checked here too. */
static GstPadProbeReturn
ddp_sink_event (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  GstDtsDdp *self = data;
  GstElement *sink = GST_PAD_PARENT (pad);
  GstCaps *caps = NULL;
  gchar *text;
  guint index = 0;
  gboolean mixer = FALSE, pcm = FALSE, armed;

  g_mutex_lock (&self->lock);
  armed = self->armed;
  g_mutex_unlock (&self->lock);
  ddp_hold_restart (self, pad, armed ? GST_PAD_PROBE_INFO_EVENT (info) : NULL);
  if (!armed)
    return GST_PAD_PROBE_OK;
  if (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  gst_event_parse_caps (GST_PAD_PROBE_INFO_EVENT (info), &caps);
  text = gst_caps_to_string (caps);
  lgroute_sink_state (sink, &index, &mixer, &pcm);
  lgroute_log ("ddp: caps reach %s%u, PCM bypass %s: %s", mixer ? "AMIXER" : "ADEC", index,
      pcm ? "on" : "off", text);
  g_free (text);
  if (mixer || pcm || index != self->index)
    ddp_fail (self, "LG's sink is not the one the stream started on");
  ddp_control (self, "caps", TRUE);
  ddp_connects (self, "caps");
  return GST_PAD_PROBE_OK;
}

/* Back to dtsdec, on the streaming thread. LG's decoder is only parked, unlinked and
 * locked in its state: as gstadecswitch.c measured on a C5, taking one to NULL while a
 * flush can reach it kills the audio DSP. ddp_stop() does that once the bin left PAUSED. */
static void
ddp_fall_back (GstDtsDdp * self)
{
  const gchar *fb = "dtsdec";
  if (self->truehd)
    fb = (self->dtsdec && G_TYPE_CHECK_INSTANCE_TYPE (self->dtsdec, gst_truehdsilence_get_type ()))
        ? "truehdsilence" : (self->dtsdec ? "truehddec" : "silence");
  lgroute_log ("ddp: %s takes over: %s", fb, self->failed);
  g_mutex_lock (&self->lock);
  self->armed = FALSE;
  g_mutex_unlock (&self->lock);
  ddp_restore (self, FALSE);
  ddp_release (self);
  gst_element_set_locked_state (self->conv, TRUE);
  gst_element_set_locked_state (self->adec, TRUE);
  if (self->dtsdec) {
    gst_element_set_locked_state (self->dtsdec, FALSE);
    gst_element_sync_state_with_parent (self->dtsdec);
  }
  ddp_target (self, self->dtsdec, self->dtsdec);
}

/* Nothing streams through the DDP chain any more: it never started, or the bin left PAUSED. */
static void
ddp_stop (GstDtsDdp * self, gboolean next_track)
{
  if (!self->conv)
    return;
  g_mutex_lock (&self->lock);
  self->armed = FALSE;
  g_mutex_unlock (&self->lock);
  ddp_restore (self, next_track);
  ddp_release (self);
  if (self->lgpad && self->lgprobe)
    gst_pad_remove_probe (self->lgpad, self->lgprobe);
  self->lgprobe = 0;
  if (self->lgpad)
    ddp_hold_restart (self, self->lgpad, NULL);
  g_clear_object (&self->lgpad);
  g_clear_object (&self->lgsink);
  ddp_target (self, self->dtsdec, self->dtsdec);
  gst_element_set_state (self->adec, GST_STATE_NULL);
  gst_element_set_state (self->conv, GST_STATE_NULL);
  gst_bin_remove_many (GST_BIN (self), self->conv, self->adec, NULL);
  if (self->dtsdec)
    gst_element_set_locked_state (self->dtsdec, FALSE);
  self->conv = self->adec = NULL;
  ddp_clear (self);
  lgroute_log ("ddp: stopped after %u groups (%u core-only, %u bad frames), %u ES buffers "
      "(%u swapped, %u zeroed, %u dropped, %u with a repeated PTS), %u PCM, %u skipped by LG, %u lost",
      self->groups, self->core_only, self->bad, self->es, self->swapped, self->zeroed, self->dropped,
      self->repeated, self->pcm, self->skipped, self->overflow);
}

/* The bin is at PAUSED or above, or on its way. FALSE leaves the fallback decoder in place. */
static gboolean
ddp_start (GstDtsDdp * self)
{
  GstElement *conv, *adec;
  const gchar *hbr;
  gboolean mux_ok = FALSE;
  GstPad *pad;

  self->burst = DDP_BURST;
  hbr = ddp_hbr (self);
  lgroute_log ("ddp: high bitrate %s%s", hbr ? "off: " : "on", hbr ? hbr : "");
  if (self->truehd && hbr) {
    ddp_release (self);
    return FALSE;
  }
  conv = gst_element_factory_make (self->truehd ? "truehd2eac3" : "dts2eac3", NULL);
  adec = gst_element_factory_make ("ac3_audiodec", NULL);
  if (conv) {
    if (self->truehd) {
      ((GstTruehd2Eac3 *) conv)->ddp = self;
      ((GstTruehd2Eac3 *) conv)->mux = ddp_muxer (DDP_HBR_RATE, TRUE);
      mux_ok = ((GstTruehd2Eac3 *) conv)->mux != NULL;
    } else {
      ((GstDts2Eac3 *) conv)->ddp = self;
      ((GstDts2Eac3 *) conv)->mux = ddp_muxer (
          self->burst == DDP_HBR_BURST ? DDP_HBR_RATE : DDP_RATE, FALSE);
      ((GstDts2Eac3 *) conv)->chunk = ddp_chunk_new (self);
      mux_ok = ((GstDts2Eac3 *) conv)->mux != NULL;
    }
  }
  if (!conv || !mux_ok || !adec
      || !g_object_class_find_property (G_OBJECT_GET_CLASS (adec), "index")) {
    g_clear_object (&conv);
    g_clear_object (&adec);
    ddp_release (self);
    return FALSE;
  }
  g_object_set (adec, "index", self->index, NULL);
  self->conv = conv;
  self->adec = adec;
  gst_bin_add_many (GST_BIN (self), conv, adec, NULL);

  pad = gst_element_get_static_pad (adec, "src");
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, ddp_decoded, self, NULL);
  gst_object_unref (pad);
  self->lgpad = gst_element_get_static_pad (self->lgsink, "sink");
  self->lgprobe = gst_pad_add_probe (self->lgpad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
      ddp_sink_event, gst_object_ref (self), gst_object_unref);
  g_mutex_lock (&self->lock);
  self->armed = TRUE;
  self->armed_at = g_get_monotonic_time ();
  g_mutex_unlock (&self->lock);
  lgroute_control_get_output (self->start);
  ddp_control (self, "arm", TRUE);

  if (!gst_element_link (conv, adec) || !gst_element_sync_state_with_parent (adec)
      || !gst_element_sync_state_with_parent (conv)) {
    ddp_stop (self, FALSE);
    return FALSE;
  }
  ddp_target (self, conv, adec);
  /* Fallback still holds this stream's first segment; ddp_fall_back() needs it without. */
  if (self->dtsdec) {
    gst_element_set_locked_state (self->dtsdec, TRUE);
    gst_element_set_state (self->dtsdec, GST_STATE_READY);
  }
  return TRUE;
}

static gint
ddp_mode (void)
{
  FILE *file = fopen (DDP_MARKER, "r");
  gint c = file ? fgetc (file) : 0;

  if (file)
    fclose (file);
  return c == '1' ? 1 : c == '2' ? 2 : 0;
}

/* NULL when the stream may go out over E-AC-3, with the sink held, else why not. */
static const gchar *
ddp_refusal (GstDtsDdp * self, const guint8 * d, gsize size, gchar why[LGROUTE_WHY])
{
  gboolean mixer = TRUE, pcm = TRUE;

  if (!(self->mode = ddp_mode ()))
    return "no test marker";
  if (!lgroute_control_receiver ())
    return "sound output is not an eARC receiver in Pass Through";
  if (access (DDP_OK, F_OK))
    return "LG's audio libraries are not the analysed builds";
  if (self->truehd) {
    if (d && truehd_rate_outside_48k (d, size))
      return "TrueHD rate outside the 48 kHz family";
  } else {
    gint core, frame;
    if (dtsdec_decode_dts (LGROUTE_HD, DTS_DECODE_MARKER))
      return "DTS is set to decode";
    core = dts_core_size (d, (gint) size);
    frame = dts_frame_size (d, (gint) size);
    if (dts_iec61937_pack (d, size, NULL, 0) != DDP_CORE_PERIOD || frame <= core
        || (gsize) frame > size)
      return "not a 48 kHz DTS-HD frame with a 512-sample core";
  }
  if (lgroute_control_unmixed_why (why) < 0)
    return why;
  if (!(self->lgsink = lgroute_sink (GST_ELEMENT (self))))
    return "no LG sink";
  lgroute_sink_state (self->lgsink, &self->index, &mixer, &pcm);
  if (mixer || self->index > 1 || pcm) {
    g_snprintf (why, LGROUTE_WHY, "LG's sink is %s%u%s", mixer ? "AMIXER" : "ADEC", self->index,
        pcm ? " with PCM bypass" : "");
    return why;
  }
  return NULL;
}

/* Once per stream, on its first buffer that starts with a sync: at most 8 stray ones before
 * it are let through. When truehdddp has no fallback decoder, buffer may be NULL (on CAPS). */
static void
ddp_decide (GstDtsDdp * self, GstBuffer * buffer)
{
  gchar why[LGROUTE_WHY] = "";
  const gchar *refusal;
  GstMapInfo map;
  gboolean mapped = FALSE;

  if (buffer) {
    if (!gst_buffer_map (buffer, &map, GST_MAP_READ))
      return;
    mapped = TRUE;
    if (ddp_mode ()
        && (self->truehd ? !truehd_is_major_sync (map.data, map.size)
            : dts_core_size (map.data, (gint) map.size) <= 0)
        && self->waited++ < 8) {
      gst_buffer_unmap (buffer, &map);
      return;
    }
  }
  self->decided = TRUE;
  refusal = ddp_refusal (self, mapped ? map.data : NULL, mapped ? map.size : 0, why);
  if (mapped)
    gst_buffer_unmap (buffer, &map);
  if (!refusal && !ddp_start (self))
    refusal = self->truehd && self->burst != DDP_HBR_BURST
        ? "TrueHD requires high bitrate" : "LG's E-AC-3 decoder did not start";
  if (!refusal) {
    lgroute_log ("ddp: armed on ADEC%u, mode %d", self->index, self->mode);
    return;
  }
  g_clear_object (&self->lgsink);
  lgroute_log ("ddp: not used: %s", refusal);
}

/* The bin's input, on the streaming thread: the one place the inner decoder is switched. */
static GstPadProbeReturn
ddp_input (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  GstDtsDdp *self = data;
  gboolean lost, fall_back;

  g_mutex_lock (&self->lock);
  lost = self->armed && self->lost;
  fall_back = self->armed && self->failed;
  g_mutex_unlock (&self->lock);
  if (GST_PAD_PROBE_INFO_TYPE (info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM) {
    GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
    if (lost && GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START)
      ddp_fail (self, "the sound output is not the receiver");
    return GST_PAD_PROBE_OK;
  }
  if (fall_back)
    ddp_fall_back (self);
  else if (!self->decided)
    ddp_decide (self, GST_PAD_PROBE_INFO_BUFFER (info));
  return GST_PAD_PROBE_OK;
}

static GstStateChangeReturn
gst_dtsddp_change_state (GstElement * element, GstStateChange transition)
{
  GstDtsDdp *self = (GstDtsDdp *) element;
  GstStateChangeReturn ret;
  gboolean armed;

  g_mutex_lock (&self->lock);
  armed = self->armed;
  g_mutex_unlock (&self->lock);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_PLAYING && armed) {
    ddp_connects (self, "PLAYING");
    ddp_control (self, "PLAYING", FALSE);
  }
  ret = GST_ELEMENT_CLASS (g_type_class_peek_parent (G_OBJECT_GET_CLASS (element)))
      ->change_state (element, transition);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY) {
    /* At the end of playback LG's sink stops before this. */
    ddp_stop (self, self->lgsink && GST_STATE (self->lgsink) >= GST_STATE_PAUSED);
    self->decided = self->lost = self->unpaired_logged = FALSE;
    self->failed = NULL;
    self->waited = 0;
    self->rewrites = self->lines = 0;
    self->wrote_at = self->pcm_at = self->logged_at = self->stats_at = 0;
    self->groups = self->core_only = self->bad = self->es = self->pcm = 0;
    self->swapped = self->zeroed = self->dropped = self->overflow = self->repeated = self->skipped = 0;
  }
  return ret;
}

/* An error of LG's decoder, armed or parked, would end playback; dtsdec can go on. */
static void
gst_dtsddp_handle_message (GstBin * bin, GstMessage * message)
{
  GstDtsDdp *self = (GstDtsDdp *) bin;

  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ERROR && self->adec
      && gst_object_has_as_ancestor (GST_MESSAGE_SRC (message), GST_OBJECT (self->adec))) {
    ddp_fail (self, "LG's decoder reported an error");
    gst_message_unref (message);
    return;
  }
  GST_BIN_CLASS (g_type_class_peek_parent (G_OBJECT_GET_CLASS (bin)))->handle_message (bin, message);
}

static void
gst_dtsddp_init (GstDtsDdp * self)
{
  GstDtsDdpClass *klass = (GstDtsDdpClass *) G_OBJECT_GET_CLASS (self);
  GstPadTemplate *tmpl = gst_element_class_get_pad_template (GST_ELEMENT_CLASS (klass), "sink");

  self->truehd = klass->is_truehd;
  g_mutex_init (&self->lock);
  g_queue_init (&self->chunks);
  self->es_pts = GST_CLOCK_TIME_NONE;
  self->burst = DDP_BURST;
  self->lease_fd = -1;
  self->sinkpad = gst_ghost_pad_new_no_target_from_template ("sink", tmpl);
  gst_pad_add_probe (self->sinkpad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_BUFFER,
      ddp_input, self, NULL);
  gst_element_add_pad (GST_ELEMENT (self), self->sinkpad);
  tmpl = gst_static_pad_template_get (&ddp_src);
  self->srcpad = gst_ghost_pad_new_no_target_from_template ("src", tmpl);
  gst_object_unref (tmpl);
  gst_element_add_pad (GST_ELEMENT (self), self->srcpad);

  self->dtsdec = gst_element_factory_make (self->truehd ? "truehddec" : "dtsdec", NULL);
  if (!self->dtsdec && self->truehd)
    self->dtsdec = gst_element_factory_make ("truehdsilence", NULL);
  if (self->dtsdec) {
    gst_bin_add (GST_BIN (self), self->dtsdec);
    ddp_target (self, self->dtsdec, self->dtsdec);
  }
}

static void
gst_dtsddp_finalize (GObject * object)
{
  GstDtsDdp *self = (GstDtsDdp *) object;

  ddp_restore (self, FALSE);
  ddp_release (self);
  ddp_clear (self);
  g_mutex_clear (&self->lock);
  G_OBJECT_CLASS (g_type_class_peek_parent (G_OBJECT_GET_CLASS (object)))->finalize (object);
}

static void
gst_dtsddp_class_init (GstDtsDdpClass * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  klass->is_truehd = FALSE;
  G_OBJECT_CLASS (klass)->finalize = gst_dtsddp_finalize;
  element->change_state = gst_dtsddp_change_state;
  GST_BIN_CLASS (klass)->handle_message = gst_dtsddp_handle_message;
  gst_element_class_add_static_pad_template (element, &sink_factory);
  gst_element_class_add_static_pad_template (element, &ddp_src);
  gst_element_class_set_static_metadata (element, "DTS over LG's E-AC-3 passthrough",
      "Codec/Decoder/Audio", "dtsdec, or DTS-HD MA to an eARC receiver (test)", "DTS restore");
}

static void
gst_truehdddp_init (GstTruehdDdp * self)
{
  gst_dtsddp_init (&self->parent);
}

static void
gst_truehdddp_class_init (GstTruehdDdpClass * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  ((GstDtsDdpClass *) klass)->is_truehd = TRUE;
  G_OBJECT_CLASS (klass)->finalize = gst_dtsddp_finalize;
  element->change_state = gst_dtsddp_change_state;
  GST_BIN_CLASS (klass)->handle_message = gst_dtsddp_handle_message;
  gst_element_class_add_static_pad_template (element, &truehd_sink_factory);
  gst_element_class_add_static_pad_template (element, &ddp_src);
  gst_element_class_set_static_metadata (element, "TrueHD over LG's E-AC-3 passthrough",
      "Codec/Decoder/Audio", "truehddec, or TrueHD MAT to an eARC receiver over HBR (test)",
      "DTS restore");
}

/* init_4.4.sh ranks dtsddp above dtsdec; nothing picks these without gstcool.conf. */
static gboolean
ddp_register (GstPlugin * plugin)
{
  return gst_element_register (plugin, "dts2eac3", GST_RANK_NONE, gst_dts2eac3_get_type ())
      && gst_element_register (plugin, "dtsddp", GST_RANK_NONE, gst_dtsddp_get_type ())
      && gst_element_register (plugin, "truehd2eac3", GST_RANK_NONE, gst_truehd2eac3_get_type ())
      && gst_element_register (plugin, "truehdsilence", GST_RANK_NONE, gst_truehdsilence_get_type ())
      && gst_element_register (plugin, "truehdddp", GST_RANK_NONE, gst_truehdddp_get_type ());
}
