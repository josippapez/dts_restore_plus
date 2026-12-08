/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef TRUEHD_ATMOS_H
#define TRUEHD_ATMOS_H

#include "atmos-state.h"
#include "mlp-bitstream.h"

/* FFmpeg n7.1 libavcodec/mlpdec.c identifies the 16-channel spatial
 * presentation by four substreams and the MSB of substream_info.
 * Minor syncs and invalid major syncs cannot establish a profile. */
static inline AtmosState
truehd_atmos_profile(const uint8_t *data, size_t size)
{
    if (!truehd_major_sync_is_valid(data, size))
        return ATMOS_UNKNOWN;

    const uint8_t *h = data + MLP_AU_PREFIX_SIZE;
    unsigned substreams = h[MLP_SUBSTREAM_COUNT_OFFSET] >> MLP_NIBBLE_SHIFT;
    if (substreams == 0 || substreams > TRUEHD_MAX_SUPPORTED_SUBSTREAMS)
        return ATMOS_UNKNOWN;

    return substreams == TRUEHD_ATMOS_SUBSTREAM_COUNT
        && (h[MLP_SUBSTREAM_INFO_OFFSET] & TRUEHD_16CH_PRESENTATION_MASK)
        ? ATMOS_PRESENT : ATMOS_ABSENT;
}
#endif
