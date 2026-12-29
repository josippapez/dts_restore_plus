/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef LGROUTE_CONTROL_H
#define LGROUTE_CONTROL_H

#ifndef LGROUTE_RUN
#define LGROUTE_RUN "/run/dts25"
#endif
#ifndef LGROUTE_HD
#define LGROUTE_HD "/run/dts25/home/dts25/passthrough-hd"
#endif
#ifndef LGROUTE_PT
#define LGROUTE_PT "/run/dts25/home/dts25/passthrough"
#endif
#define LGROUTE_OUTPUT LGROUTE_RUN "/sound-output"
#ifndef LGROUTE_SINK_OK
#define LGROUTE_SINK_OK LGROUTE_RUN "/sink-ok"
#endif

int lgroute_control_unmixed (void);
int lgroute_control_unmix (void);
#ifdef LGROUTE_CONTROL_DOLBY
/* 1 = LG sends eARC as Dolby, 0 = as PCM, -1 = unavailable. */
int lgroute_control_dolby (void);
#endif
/* The same; on -1 why names the control and what was read from it. */
#define LGROUTE_WHY 128
int lgroute_control_unmixed_why (char why[LGROUTE_WHY]);
int lgroute_control_receiver (void);
int lgroute_sound_output (char mode[64]);
int lgroute_core_output (char mode[64]);
#ifdef LGROUTE_CONTROL_OUTPUT
/* LG's eARC output word: st, ct, channel, rate, mix. 0 on success. */
int lgroute_control_get_output (long output[5]);
int lgroute_control_set_output (const long output[5]);
#endif
#endif
