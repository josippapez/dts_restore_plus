/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef EDIDAUDIO_H
#define EDIDAUDIO_H
#include <stdint.h>

/* eim runs as root, so the verdict goes under root-only /run, not /tmp. */
#define EDIDAUDIO_DIR "/run/dts25"
#define EDIDAUDIO_STATE EDIDAUDIO_DIR "/edidaudio"
/* The boot script creates this empty file while a receiver on optical or
 * normal ARC takes DTS. The hook writes "listed" into it once an HDMI input's
 * list has DTS. */
#define EDIDAUDIO_CORE EDIDAUDIO_DIR "/hdmi-dts-core"

/* CTA-861: one tag byte and up to 31 bytes. */
#define EDIDAUDIO_BLOCK_MAX 32

struct edidaudio_range { uintptr_t lo, hi; };

/* edidType numbers in libhdmi-conn-protocol's property table. */
struct edidaudio_map { int truehd_dts, truehd, ac3_dts, ac3; };

/* Finds {"audio_edid_type", value, number} entries in the readable ranges.
 * Returns 1 and fills *m only when all four values are there and the "+dts"
 * forms differ from the plain ones. */
int edidaudio_scan (const struct edidaudio_range *r, int n, struct edidaudio_map *m);

/* Copies an audio data block to out with DTS 5.1 at 48 kHz added. Returns 0,
 * and out is not valid, when in is not an audio block, has no AC-3 (LG's
 * PCM-only lists), already has DTS, or has no room. */
int edidaudio_add_core (const unsigned char *in, unsigned char out[EDIDAUDIO_BLOCK_MAX]);
#endif
