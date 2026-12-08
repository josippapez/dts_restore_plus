/* SPDX-License-Identifier: LGPL-2.1-or-later */
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "../truehd-atmos.h"

/* First major sync of a 48 kHz 5.1 TrueHD stream encoded by FFmpeg.
 * The Atmos case changes the two profile fields and checksum only;
 * it is a synthetic header, NOT an actual Atmos audio sample. */
static const uint8_t plain[] = {
    0xd0, 0x4c, 0xff, 0xd8, 0xf8, 0x72, 0x6f, 0xba,
    0x00, 0x07, 0x80, 0x0f, 0xb7, 0x52, 0x00, 0x00,
    0x00, 0x00, 0x8c, 0x7f, 0x20, 0x3c, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xe4, 0xd1
};
static const uint8_t atmos[] = {
    0xd0, 0x4c, 0xff, 0xd8, 0xf8, 0x72, 0x6f, 0xba,
    0x00, 0x07, 0x80, 0x0f, 0xb7, 0x52, 0x00, 0x00,
    0x00, 0x00, 0x8c, 0x7f, 0x40, 0xbc, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x94, 0x12
};

/* Keep checks active even in builds with NDEBUG. */
#define CHECK(expr) do { \
    if (!(expr)) { \
      fprintf (stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, __func__, #expr); \
      exit (EXIT_FAILURE); \
    } \
  } while (0)

static void
update_checksum (uint8_t *data, size_t size)
{
  size_t offset = size - MLP_WORD_SIZE;
  uint16_t checksum;

  CHECK (mlp_checksum16 (data + MLP_AU_PREFIX_SIZE,
      offset - MLP_AU_PREFIX_SIZE, &checksum));
  AV_WL16 (data + offset, checksum);
}

static void
check_profile (const uint8_t *data, size_t size, AtmosState expected)
{
  AtmosState actual = truehd_atmos_profile (data, size);

  if (actual != expected) {
    fprintf (stderr, "profile: size=%zu, expected=%d, actual=%d\n",
        size, (int) expected, (int) actual);
    exit (EXIT_FAILURE);
  }
}

static void
test_major_sync (void)
{
  CHECK (truehd_has_major_sync (plain, sizeof (plain)));
  CHECK (!truehd_has_major_sync (plain,
      MLP_AU_PREFIX_SIZE + MLP_FORMAT_SYNC_SIZE - 1));
  CHECK (truehd_major_sync_size (plain, sizeof (plain)) == MLP_MAJOR_SYNC_MIN_SIZE);
  CHECK (truehd_major_sync_is_valid (plain, sizeof (plain)));
}

static void
test_profiles (void)
{
  check_profile (plain, sizeof (plain), ATMOS_ABSENT);
  check_profile (atmos, sizeof (atmos), ATMOS_PRESENT);
}

static void
test_truncated_headers (void)
{
  for (size_t i = 0; i < sizeof (atmos); i++)
    check_profile (atmos, i, ATMOS_UNKNOWN);
}

static void
test_invalid_sync (void)
{
  uint8_t bad[sizeof (atmos)];

  memcpy (bad, atmos, sizeof (bad));
  bad[7] = 0xbb; /* MLP */
  CHECK (!truehd_has_major_sync (bad, sizeof (bad)));
  check_profile (bad, sizeof (bad), ATMOS_UNKNOWN);

  memcpy (bad, atmos, sizeof (bad));
  bad[4] = 0; /* minor sync */
  CHECK (!truehd_has_major_sync (bad, sizeof (bad)));
  check_profile (bad, sizeof (bad), ATMOS_UNKNOWN);
}

static void
test_invalid_checksum (void)
{
  uint8_t bad[sizeof (atmos)];

  memcpy (bad, atmos, sizeof (bad));
  bad[MLP_AU_PREFIX_SIZE + MLP_SUBSTREAM_INFO_OFFSET] ^=
      TRUEHD_16CH_PRESENTATION_MASK;
  CHECK (truehd_has_major_sync (bad, sizeof (bad)));
  CHECK (!truehd_major_sync_is_valid (bad, sizeof (bad)));
  check_profile (bad, sizeof (bad), ATMOS_UNKNOWN);
}

static void
test_presentation_bit (void)
{
  uint8_t data[sizeof (atmos)];

  memcpy (data, atmos, sizeof (data));
  data[MLP_AU_PREFIX_SIZE + MLP_SUBSTREAM_INFO_OFFSET] &=
      (uint8_t) ~TRUEHD_16CH_PRESENTATION_MASK;
  update_checksum (data, sizeof (data));

  CHECK (truehd_major_sync_is_valid (data, sizeof (data)));
  check_profile (data, sizeof (data), ATMOS_ABSENT);
}

static void
test_extended_major_sync (void)
{
  uint8_t bad[sizeof (atmos)];
  uint8_t extended[sizeof (atmos) + TRUEHD_EXTENSION_BASE_SIZE +
      TRUEHD_EXTENSION_WORD_SIZE] = {0};

  memcpy (bad, atmos, sizeof (bad));
  bad[MLP_AU_PREFIX_SIZE + TRUEHD_EXTENSION_FLAG_OFFSET] |=
      TRUEHD_EXTENSION_FLAG_MASK;
  CHECK (truehd_major_sync_size (bad, sizeof (bad)) == 0);
  check_profile (bad, sizeof (bad), ATMOS_UNKNOWN);

  /* One extension word: the checksum moves to the end of the header. */
  memcpy (extended, atmos, sizeof (atmos) - MLP_WORD_SIZE);
  extended[MLP_AU_PREFIX_SIZE + TRUEHD_EXTENSION_FLAG_OFFSET] |=
      TRUEHD_EXTENSION_FLAG_MASK;
  extended[MLP_AU_PREFIX_SIZE + TRUEHD_EXTENSION_COUNT_OFFSET] =
      1u << MLP_NIBBLE_SHIFT;
  update_checksum (extended, sizeof (extended));

  CHECK (truehd_major_sync_size (extended, sizeof (extended)) ==
      sizeof (extended) - MLP_AU_PREFIX_SIZE);
  CHECK (truehd_major_sync_is_valid (extended, sizeof (extended)));
  check_profile (extended, sizeof (extended), ATMOS_PRESENT);
  check_profile (extended, sizeof (extended) - 1, ATMOS_UNKNOWN);
}

static void
test_substream_counts (void)
{
  /* Expected results for all 16 encoded counts, independent of parser limits. */
  static const AtmosState expected[] = {
    ATMOS_UNKNOWN, ATMOS_ABSENT,  ATMOS_ABSENT,  ATMOS_ABSENT,
    ATMOS_PRESENT, ATMOS_UNKNOWN, ATMOS_UNKNOWN, ATMOS_UNKNOWN,
    ATMOS_UNKNOWN, ATMOS_UNKNOWN, ATMOS_UNKNOWN, ATMOS_UNKNOWN,
    ATMOS_UNKNOWN, ATMOS_UNKNOWN, ATMOS_UNKNOWN, ATMOS_UNKNOWN
  };
  uint8_t data[sizeof (atmos)];

  for (size_t i = 0; i < sizeof (expected) / sizeof (expected[0]); i++) {
    memcpy (data, atmos, sizeof (data));
    data[MLP_AU_PREFIX_SIZE + MLP_SUBSTREAM_COUNT_OFFSET] =
        (uint8_t) (i << MLP_NIBBLE_SHIFT);
    update_checksum (data, sizeof (data));
    CHECK (truehd_major_sync_is_valid (data, sizeof (data)));

    AtmosState actual = truehd_atmos_profile (data, sizeof (data));
    if (actual != expected[i]) {
      fprintf (stderr, "substream count %zu: expected=%d, actual=%d\n",
          i, (int) expected[i], (int) actual);
      exit (EXIT_FAILURE);
    }
  }
}

int
main (void)
{
  test_major_sync ();
  test_profiles ();
  test_truncated_headers ();
  test_invalid_sync ();
  test_invalid_checksum ();
  test_presentation_bit ();
  test_extended_major_sync ();
  test_substream_counts ();

  puts ("ok   TrueHD Atmos major sync profile and bounds/checksum");
  return EXIT_SUCCESS;
}
