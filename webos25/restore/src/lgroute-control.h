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
/* The boot script's word that this TV only loads LG's own kernel modules and
 * that its LG sink is one lgroute.c is written for (the C6 and G6). LG's PCM
 * bypass carries the bitstream there without earc_route. The method is from Kodi's
 * pull request 30556 (Redgrave961, on a C5) and
 * https://github.com/samuelncui/webos-earc-passthrough (on a G6). */
#ifndef LGROUTE_NO_MODULE
#define LGROUTE_NO_MODULE LGROUTE_RUN "/no-module"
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
/* Whether the HD carrier has a receiver to go to. LGROUTE_READS_AUTO: the TV says Digital Sound
 * Out is on Auto, which may be wrong, and it can be tried. */
#define LGROUTE_NO_RECEIVER 0
#define LGROUTE_PASS_THROUGH 1
#define LGROUTE_READS_AUTO 2
int lgroute_control_receiver (void);
int lgroute_sound_output (char mode[64]);
int lgroute_core_output (char mode[64]);
#ifdef LGROUTE_CONTROL_OUTPUT
/* LG's eARC output word: st, ct, channel, rate, mix. 0 on success. */
int lgroute_control_get_output (long output[5]);
int lgroute_control_set_output (const long output[5]);
#endif
#endif
