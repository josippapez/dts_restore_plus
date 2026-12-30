/* ../lgroute.h and ../lgroute-control.h on webOS 23, C2, G2 and CS (kernel 5.4.96, read from the
 * firmware of a CS, 13.30.50; no TV has run it). Given to the compiler with -include, for every
 * file of truehddec51.
 *
 * It is the route of a C6: LG's own PCM bypass, without earc_route, which that kernel cannot
 * load. LG builds the bypass from the same parts there, and the converter in it takes the same
 * command. Different are LG's sink, whose bitstream flag is another bit, and LG's sound service.
 * The boot script checks LG's sink and makes the one marker while the switch is on.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef LGROUTE_WEBOS23_H
#define LGROUTE_WEBOS23_H

#ifndef LGROUTE_RUN
#define LGROUTE_RUN "/run/dtsc2"
#endif
/* Send TrueHD to the receiver is on, and LG's sink is the one this was read from. It holds
 * "stereo" when 5.1 when the TV decodes is off. */
#define LGROUTE_HD LGROUTE_RUN "/truehd-send"
#define LGROUTE_PT LGROUTE_HD
#define LGROUTE_SINK_OK LGROUTE_HD
#define LGROUTE_NO_MODULE LGROUTE_HD
#ifndef LGROUTE_LEASE
#define LGROUTE_LEASE LGROUTE_RUN "/no-earc-route"      /* never there */
#endif
#define LGROUTE_NO_WATCHER
#define LGROUTE_ES_FLAG (1u << 17)
/* With Send DTS to the receiver on, LG's output word can still name the last film's DTS-HD MA
 * (10) or DTS:X (11) when a TrueHD film opens. */
#define LGROUTE_LAST_CODEC 11

/* LG lists TrueHD as TrueHD here, so its own name for the track is the one that gets the
 * bitstream output. That also leaves nothing to put back afterwards. */
#define LGROUTE_LABEL "TrueHD"
#define LGROUTE_INPUT_QUERY(session) webos23_query ((session)->pipeline, (session)->codec)
#define LGROUTE_INPUT_SET(pipeline, resource, codec, channel, immersive) \
    webos23_label (pipeline, resource)
/* GLib is 2.62 there, and %f needs 2.66. */
#define LGROUTE_WHEN(now) g_strdup_printf ("%02d:%02d:%06.3f", g_date_time_get_hour (now), \
    g_date_time_get_minute (now), g_date_time_get_seconds (now))
/* gstpcm51dec.c took the sink for 5.1 PCM. */
#define PCM51_OWNER "dts-restore-pcm51-owner"
#define LGROUTE_MULTI_TAKEN(sink) (g_object_get_data (G_OBJECT (sink), PCM51_OWNER) != NULL)

#endif
