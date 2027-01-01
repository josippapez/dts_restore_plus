/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef EDIDHDMI_H
#define EDIDHDMI_H

/* earc_route's parameter: the HDMI input it plays DTS from, 0 for none. */
#define EDIDHDMI_INPUT "/sys/module/earc_route/parameters/hdmi"
/* Another one: 1 while its DTS goes to a receiver on optical. */
#define EDIDHDMI_OPTICAL "/sys/module/earc_route/parameters/hdmi_optical"
/* eim runs as root, so the verdict goes under root-only /run, not /tmp. */
#define EDIDHDMI_DIR "/run/dts25"
#define EDIDHDMI_STATE EDIDHDMI_DIR "/edidhdmi"

/* CTA-861: one tag byte and up to 31 bytes. */
#define EDIDHDMI_BLOCK_MAX 32

/* Copies an audio data block to out with DTS (formats 1) or DTS and DTS-HD (2)
 * added. Returns 0, and out is not valid, when in is not an audio block, has no
 * AC-3, already has DTS or DTS-HD, or has no room. */
int edidhdmi_add (const unsigned char *in, int formats, unsigned char out[EDIDHDMI_BLOCK_MAX]);
#endif
