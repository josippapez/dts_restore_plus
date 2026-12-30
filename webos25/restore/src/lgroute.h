/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef LGROUTE_H
#define LGROUTE_H
#include <gst/gst.h>
#include "lgroute-control.h"

/* What differs on another webOS, with webOS 25 and 26 as the default: gst118/lgroute-webos23.h
 * has webOS 23's. lgroute.c names its lines in its debug output, so a line more there
 * is another out/libgstdtsdec.so for every TV. */
#ifndef LGROUTE_ES_FLAG
#define LGROUTE_ES_FLAG (1u << 21)   /* LG's sink: this buffer is a bitstream */
#endif
#ifndef LGROUTE_NO_MODULE
#define LGROUTE_NO_MODULE LGROUTE_RUN "/no-module"
#endif
#ifndef LGROUTE_LABEL                /* how LG is told about the carrier */
#define LGROUTE_LABEL "8-channel PCM"
#define LGROUTE_INPUT_QUERY input_query
#define LGROUTE_INPUT_SET input_set
#endif
#ifndef LGROUTE_WHEN                 /* the time of a log line */
#define LGROUTE_WHEN(now) g_date_time_format (now, "%T.%f")
#endif
#ifndef LGROUTE_MULTI_TAKEN          /* another decoder has the sink's pcm-multi-ch now */
#define LGROUTE_MULTI_TAKEN(sink) FALSE
#endif

typedef struct LgSession LgSession;

typedef struct {
  GstElement *element;
  GstElement *sink;
  GstPad *sinkpad;
  gulong events, buffers;
  gboolean first, feeding, configured, failed, unmixed, restart_pending, waiting, draining, own;
  gboolean native_es;
  gboolean in_mixer;   /* the kernel feeds eARC from LG's mixer, whatever the mixer word says */
  gboolean rerouted;   /* LG was asked once to route this stream again */
  gboolean replay;     /* set by the decoder at EOS: the next arm replays this stream */
  guint restarts;
  /* These fill the padding before next_check, so the C1's build of
   * gstdtsdec.c (4.4-out, which has its own route) keeps the same code. */
  gint16 queue_low;        /* the fewest buffers waiting for LG's sink in this pace window, -1 without a queue */
  guint8 pace_restarted;   /* a slow carrier restarted LG's renderer once */
  guint8 switched : 1;     /* LG's sink had another track's caps when the route armed */
  guint8 played : 1;       /* LG's sink has played since the last setup */
  guint8 no_module : 1;    /* a TV that refuses earc_route: LG's PCM bypass alone, or decoding */
  gint64 next_check, mixed_since, configured_at;
  gint64 restart_after;   /* a track-switch restart waits until LG has settled */
  gint64 restart_since, pending_push;   /* a pending restart: since when buffers have waited, the last one */
  gint64 window_start, last_push;   /* carrier pace check */
  guint64 window_media;
  guint slow_windows;
  const gchar *reason;
  gchar unavailable[LGROUTE_WHY + 32];   /* reason, when eARC became unavailable */
  gchar resource[16], stream_id[128], converter[9];
  LgSession *session;   /* LG's own report of this pipeline, for the PCM carrier's label */
  gint lease;     /* the renderer index + 1 written to /dev/earc_route */
  int lease_fd;    /* the open /dev/earc_route holding it, or -1 */
} LgRoute;

void lgroute_init (LgRoute *route, GstElement *element);
gboolean lgroute_arm (LgRoute *route);
void lgroute_disarm (LgRoute *route);
GstCaps *lgroute_carrier_caps (void);
/* One line in the tester-visible route log. */
void lgroute_log (const gchar *format, ...) G_GNUC_PRINTF (1, 2);
#endif
