/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef LGSINK_ACMOD_H
#define LGSINK_ACMOD_H

/* LG's audio sink describes every stream of more than 2 channels to its DSP as
 * acmod 7 (3/2, 5.1), so an eARC receiver is told 6 channels and never plays
 * channels 7 and 8, though all 8 are on the link (docs/PASSTHROUGH.md,
 * "Multichannel PCM"). After this call both of the sink's start events say acmod
 * 21, LG's own number for 7.1, whenever wanted() is TRUE.
 *
 * wanted() runs on the sink's streaming thread, once per start event. TRUE when
 * the sink's import was replaced, now or by an earlier call. */
int lgsink_acmod_hook (int (*wanted) (void));

#endif
