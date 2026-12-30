/* gstadecswitch.h — audio decoder-switching bin for webOS 25 (LG C5)
 *
 * A GstBin that decodebin3 plugs ONCE for every Dolby/TrueHD/DTS audio stream
 * and then keeps across audio-track switches, hosting LG's `decproxy` (so
 * AC-3/E-AC-3 stay on the hardware DSP) or one of our software decoders
 * (`avdec_truehd`, `avdec_mlp`, `dtsdec`) depending on the current caps.
 *
 * See the file header of gstadecswitch.c for the failure it exists to fix.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef __GST_ADECSWITCH_H__
#define __GST_ADECSWITCH_H__

#include <gst/gst.h>
#include "truehd-mat.h"

G_BEGIN_DECLS

#define GST_TYPE_ADECSWITCH (gst_adecswitch_get_type ())
G_DECLARE_FINAL_TYPE (GstAdecSwitch, gst_adecswitch, GST, ADECSWITCH, GstBin)

/* How a decoded track's channels go to Realtek's sink: each one sent is made of up to
 * two of the track's (gain 65536: as it is, 0: none). */
typedef struct
{
  guint8 from;
  gint32 gain;
} RtkMix;

typedef struct
{
  guint channels, out;          /* in the track, and sent: 6, 8, or 0 to change nothing */
  guint width;                  /* bytes per sample, or 0 when only the CAPS change */
  RtkMix mix[8][2];
} RtkLayout;

struct _GstAdecSwitch
{
  GstBin bin;
  GstCaps *caps;
  gboolean truehd_fallback;

  GstPad *sinkpad;              /* ghost -> current inner decoder sink */
  GstPad *srcpad;               /* ghost -> current inner decoder src  */

  /* Current inner decoder. Owned by the bin; only ever touched from the
   * streaming thread (the sink ghost pad's CAPS probe) plus the async
   * teardown, which is handed its own ref. */
  GstElement *decoder;
  const gchar *decoder_factory; /* static string, or NULL when none yet */

  /* The decproxy we switched away from, kept alive and unlinked instead of
   * being taken to NULL. Taking one to NULL takes over a second on the C5 and
   * kills the audio DSP if a flush lands inside that window, so it only
   * happens when the bin itself leaves PAUSED. Reused when Dolby comes back.
   * Never used on Realtek TVs: see gst_adecswitch_rtk_leave_tunnel(). */
  GstElement *parked_hw;

  /* Hardware (decproxy) teardown bookkeeping, read by the seek-deferral path
   * on the event thread and written by the async teardown thread. */
  GMutex lock;
  GCond cond;
  guint hw_teardown_pending;    /* decproxy teardowns not yet at NULL */
  gint64 hw_teardown_done_at;   /* g_get_monotonic_time() of the last one */
  guint sw_teardown_pending;    /* our own decoders not yet at NULL; seeks ignore these */

  /* The most recent `acquired-resource` event seen travelling upstream through
   * the src ghost pad, kept so it can be replayed into an inner decproxy
   * created after it passed. uMS sends it once per pipeline, so a decproxy
   * plugged later never sees it and stays a puppet that outputs nothing.
   * Written and read on the event/streaming threads under `lock`. */
  GstEvent *resource_event;

  /* A flush has started on our sink pad and isn't over. Atomic. */
  gint flushing;

  /* Set once this bin has told decodebin3 it is ready ("configured-decoder").
   * Atomic. */
  gint configured;

  /* Bumped on every CAPS event and when playback stops, so a label check
   * started for an earlier track gives up. Atomic. */
  gint label_serial;
  /* The current track has Dolby Digital Plus frames, and LG's label should say so.
   * Atomic. `ddp_look` is how many more of its buffers are looked at for one;
   * streaming thread only. */
  gint ddp_frames;
  guint ddp_look;

  /* Multichannel PCM to a receiver (opt-in): LG's audio sink while its
   * pcm-multi-ch is on, and for how many channels (both under `lock`). The
   * serial stops the label thread of an earlier track. */
  GstElement *multich_sink;
  guint multich_channels;
  gint multich_serial;          /* atomic */
  gint multich_fold;            /* atomic: bytes per sample of a 7.1 stream, or 0 */
  RtkLayout rtk_layout;         /* for the buffers after the last CAPS; streaming thread only */

  /* TrueHD on LG's own decoder (opt-in). `lg_truehd` is on while the current
   * track goes that way; `lg_failed` asks the streaming thread to go back to
   * avdec_truehd. Both atomic. The rest belongs to the streaming thread. */
  gint lg_truehd;
  gint lg_failed;
  gint lg_unit;                 /* counts tracks, so LG restarts its decoder for each */
  TruehdMat *mat;
  GByteArray *mat_rest;         /* the start of a unit whose end hasn't come yet */
  GstClockTime mat_rest_pts, mat_next;
  gboolean mat_discont;
  /* LG's decoder returns no time stamps for MAT, so the samples are counted:
   * `lg_marks` says which one has which time. All of it under `lock`. */
  GArray *lg_marks;
  guint64 lg_in, lg_sent;       /* samples packed, and in frames already sent */
  guint64 lg_out;               /* samples decoded */
  guint lg_frame;               /* bytes of one sample in all channels; LG's thread only */
  GstPad *mat_pad;              /* our ghost pad's inner side, during a push */
  /* For a flush of LG's decoder (gst_adecswitch_lg_event), all under `lock`: LG's
   * element is restarting it, when it got its first sound after that (0: none yet),
   * and LG's element is in a flush. */
  gboolean lg_restarting;
  gint64 lg_fed_at;
  gboolean lg_flushing;
  /* LG's decoder was started for Dolby and had no sound yet. Under `lock`. */
  gboolean lg_silent;
  /* What LG's Dolby decoder was started on (LG_FRESH and the others), and which frame of
   * a track is looked at for that (LG_LOOK_NO and the others). Both atomic. `lg_core` is
   * the first AC-3 frame, held until the next one; streaming thread only. */
  gint lg_started;
  gint lg_look;
  GstBuffer *lg_core;
  /* For a segment that LG's element keeps (gst_adecswitch_lg_segment), under `lock`:
   * the thread that brings one, until it is out; a flush since the last one, or that
   * the decoder was parked; the last one kept, and whether it is of no use any more. */
  GThread *lg_segment_thread;
  gboolean lg_flushed;
  GstEvent *lg_segment_kept;
  gboolean lg_segment_late;

  /* Properties */
  guint grace_ms;               /* hw-teardown-grace-ms */
  gboolean post_changing_decoder;
};

G_END_DECLS

#endif /* __GST_ADECSWITCH_H__ */
