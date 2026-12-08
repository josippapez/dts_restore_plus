/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef MLP_BITSTREAM_H
#define MLP_BITSTREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <libavutil/crc.h>
#include <libavutil/intreadwrite.h>

/* Major sync layout: FFmpeg n7.1, libavcodec/mlp_parse.c.
 * Offsets are relative to the major sync, not the access unit. */
#define TRUEHD_FORMAT_SYNC UINT32_C(0xf8726fba)
#define MLP_CRC16_POLYNOMIAL UINT16_C(0x002d)
#define MLP_CRC16_BITS 16
#define MLP_CRC_TABLE_SIZE 257 /* av_crc_init supports 257 or 1024 entries */

enum {
    MLP_AU_PREFIX_SIZE = 4,
    MLP_FORMAT_SYNC_SIZE = 4,
    MLP_MAJOR_SYNC_MIN_SIZE = 28,
    MLP_WORD_SIZE = 2,
    MLP_NIBBLE_SHIFT = 4,
    TRUEHD_EXTENSION_FLAG_OFFSET = 25,
    TRUEHD_EXTENSION_FLAG_MASK = 0x01,
    TRUEHD_EXTENSION_COUNT_OFFSET = 26,
    TRUEHD_EXTENSION_BASE_SIZE = MLP_WORD_SIZE,
    TRUEHD_EXTENSION_WORD_SIZE = MLP_WORD_SIZE,
    MLP_SUBSTREAM_COUNT_OFFSET = 16,
    MLP_SUBSTREAM_INFO_OFFSET = 17,
    TRUEHD_MAX_SUPPORTED_SUBSTREAMS = 4, /* FFmpeg n7.1 MAX_SUBSTREAMS */
    TRUEHD_ATMOS_SUBSTREAM_COUNT = 4,
    TRUEHD_16CH_PRESENTATION_MASK = 0x80
};

/* Check just the sync word. Callers may need to distinguish a truncated
 * major sync from a minor sync before validating the full header. */
static inline bool
truehd_has_major_sync(const uint8_t *data, size_t size)
{
    return size >= MLP_AU_PREFIX_SIZE + MLP_FORMAT_SYNC_SIZE
        && AV_RB32(data + MLP_AU_PREFIX_SIZE) == TRUEHD_FORMAT_SYNC;
}

/* Return the complete major-sync header size, excluding the AU prefix,
 * or zero if it is missing or truncated. */
static inline size_t
truehd_major_sync_size(const uint8_t *data, size_t size)
{
    if (!truehd_has_major_sync(data, size)
        || size - MLP_AU_PREFIX_SIZE < MLP_MAJOR_SYNC_MIN_SIZE)
        return 0;

    const uint8_t *h = data + MLP_AU_PREFIX_SIZE;
    size_t n = MLP_MAJOR_SYNC_MIN_SIZE;
    if (h[TRUEHD_EXTENSION_FLAG_OFFSET] & TRUEHD_EXTENSION_FLAG_MASK)
        n += TRUEHD_EXTENSION_BASE_SIZE + TRUEHD_EXTENSION_WORD_SIZE
            * (h[TRUEHD_EXTENSION_COUNT_OFFSET] >> MLP_NIBBLE_SHIFT);

    return size - MLP_AU_PREFIX_SIZE >= n ? n : 0;
}

/* MLP checksum16 uses libavutil's non-reflected CRC with polynomial
 * 0x002d and XORs the final word of the supplied span. Match FFmpeg
 * libavcodec/mlp.c's little-endian checksum representation.
 * A local table avoids shared mutable state across decoder threads. */
static inline bool
mlp_checksum16(const uint8_t *data, size_t size, uint16_t *checksum)
{
    AVCRC table[MLP_CRC_TABLE_SIZE];

    if (size < MLP_WORD_SIZE
        || av_crc_init(table, 0, MLP_CRC16_BITS, MLP_CRC16_POLYNOMIAL,
                       sizeof(table)) < 0)
        return false;

    size_t crc_size = size - MLP_WORD_SIZE;
    *checksum = (uint16_t)(av_crc(table, 0, data, crc_size)
        ^ AV_RL16(data + crc_size));
    return true;
}

/* Validate the major-sync bounds and checksum, not the entire access unit. */
static inline bool
truehd_major_sync_is_valid(const uint8_t *data, size_t size)
{
    size_t n = truehd_major_sync_size(data, size);
    if (n == 0)
        return false;

    const uint8_t *h = data + MLP_AU_PREFIX_SIZE;
    size_t checksum_offset = n - MLP_WORD_SIZE;
    uint16_t checksum;
    return mlp_checksum16(h, checksum_offset, &checksum)
        && checksum == AV_RL16(h + checksum_offset);
}
#endif
