/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../truehd-atmos.h"

/* First major sync of a 48 kHz 5.1 TrueHD stream encoded by FFmpeg.
 * The Atmos case changes the two profile fields and checksum only;
 * it is a synthetic header, NOT an actual Atmos audio sample. */
static const uint8_t plain[] = {
    0xd0,0x4c,0xff,0xd8,0xf8,0x72,0x6f,0xba,
    0x00,0x07,0x80,0x0f,0xb7,0x52,0x00,0x00,
    0x00,0x00,0x8c,0x7f,0x20,0x3c,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0xe4,0xd1
};
static const uint8_t atmos[] = {
    0xd0,0x4c,0xff,0xd8,0xf8,0x72,0x6f,0xba,
    0x00,0x07,0x80,0x0f,0xb7,0x52,0x00,0x00,
    0x00,0x00,0x8c,0x7f,0x40,0xbc,0x00,0x00,
    0x00,0x00,0x00,0x00,0x00,0x00,0x94,0x12
};

int main(void)
{
    uint8_t bad[sizeof(atmos)];
    size_t i;
    assert(truehd_has_major_sync(plain, sizeof(plain)));
    assert(!truehd_has_major_sync(plain, MLP_AU_PREFIX_SIZE + MLP_FORMAT_SYNC_SIZE - 1));
    assert(truehd_major_sync_size(plain, sizeof(plain)) == MLP_MAJOR_SYNC_MIN_SIZE);
    assert(truehd_major_sync_is_valid(plain, sizeof(plain)));
    assert(truehd_atmos_profile(plain, sizeof(plain)) == ATMOS_ABSENT);
    assert(truehd_atmos_profile(atmos, sizeof(atmos)) == ATMOS_PRESENT);
    for (i = 0; i < sizeof(atmos); i++)
        assert(truehd_atmos_profile(atmos, i) == ATMOS_UNKNOWN);
    memcpy(bad, atmos, sizeof(bad));
    bad[7] = 0xbb; /* MLP */
    assert(truehd_atmos_profile(bad, sizeof(bad)) == ATMOS_UNKNOWN);
    memcpy(bad, atmos, sizeof(bad));
    bad[4] = 0; /* minor sync */
    assert(truehd_atmos_profile(bad, sizeof(bad)) == ATMOS_UNKNOWN);
    memcpy(bad, atmos, sizeof(bad));
    bad[MLP_AU_PREFIX_SIZE + MLP_SUBSTREAM_INFO_OFFSET] ^= TRUEHD_16CH_PRESENTATION_MASK;
    assert(truehd_atmos_profile(bad, sizeof(bad)) == ATMOS_UNKNOWN);
    memcpy(bad, atmos, sizeof(bad));
    bad[MLP_AU_PREFIX_SIZE + TRUEHD_EXTENSION_FLAG_OFFSET] |= TRUEHD_EXTENSION_FLAG_MASK;
    assert(truehd_atmos_profile(bad, sizeof(bad)) == ATMOS_UNKNOWN);
    /* One extension word: the checksum moves to the end of the header. */
    uint8_t extended[sizeof(atmos) + TRUEHD_EXTENSION_BASE_SIZE + TRUEHD_EXTENSION_WORD_SIZE] = {0};
    memcpy(extended, atmos, sizeof(atmos) - MLP_WORD_SIZE);
    extended[MLP_AU_PREFIX_SIZE + TRUEHD_EXTENSION_FLAG_OFFSET] |= TRUEHD_EXTENSION_FLAG_MASK;
    extended[MLP_AU_PREFIX_SIZE + TRUEHD_EXTENSION_COUNT_OFFSET] = 1u << MLP_NIBBLE_SHIFT;
    size_t checksum_offset = sizeof(extended) - MLP_WORD_SIZE;
    uint16_t checksum;
    assert(mlp_checksum16(extended + MLP_AU_PREFIX_SIZE,
        checksum_offset - MLP_AU_PREFIX_SIZE, &checksum));
    AV_WL16(extended + checksum_offset, checksum);
    assert(truehd_major_sync_size(extended, sizeof(extended)) == sizeof(extended) - MLP_AU_PREFIX_SIZE);
    assert(truehd_atmos_profile(extended, sizeof(extended)) == ATMOS_PRESENT);
    assert(truehd_atmos_profile(extended, sizeof(extended) - 1) == ATMOS_UNKNOWN);
    /* Check every possible count with a fresh, valid checksum. */
    for (i = 0; i < (1u << MLP_NIBBLE_SHIFT); i++) {
        memcpy(bad, atmos, sizeof(bad));
        bad[MLP_AU_PREFIX_SIZE + MLP_SUBSTREAM_COUNT_OFFSET] =
            (uint8_t)(i << MLP_NIBBLE_SHIFT);
        checksum_offset = sizeof(bad) - MLP_WORD_SIZE;
        assert(mlp_checksum16(bad + MLP_AU_PREFIX_SIZE,
            checksum_offset - MLP_AU_PREFIX_SIZE, &checksum));
        AV_WL16(bad + checksum_offset, checksum);
        assert(truehd_major_sync_is_valid(bad, sizeof(bad)));
        AtmosState expected = i == 0 || i > TRUEHD_MAX_SUPPORTED_SUBSTREAMS
            ? ATMOS_UNKNOWN : i == TRUEHD_ATMOS_SUBSTREAM_COUNT
            ? ATMOS_PRESENT : ATMOS_ABSENT;
        assert(truehd_atmos_profile(bad, sizeof(bad)) == expected);
    }
    puts("ok   TrueHD Atmos major sync profile and bounds/checksum");
    return 0;
}
