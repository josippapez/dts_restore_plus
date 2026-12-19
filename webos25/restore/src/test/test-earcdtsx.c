/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Host test for earcdtsx_patch(): sets the DTS:X bit on a DTS-HD SAD in the
 * receiver's eARC capability data, the MAT bit on its TrueHD SAD when asked,
 * and touches nothing else. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define EARCDTSX_NO_HOOK
#include "../earcdtsx.c"

/* The SN8Y's list from issue #51 (DTS-HD 5f 54 01), in a version 1 CDS:
 * block 1 with an audio data block and a speaker allocation block whose
 * payload starts with a byte that looks like a DTS-HD SAD, then block 2. */
static const unsigned char SN8Y[] = {
  0x01,
  0x01, 17,
  0x2c, 0x09, 0x7f, 0x07, 0x15, 0x07, 0x50, 0x3d, 0x1e, 0xc0, 0x5f, 0x54, 0x01,
  0x83, 0x5f, 0x00, 0x00,
  0x02, 0x02, 0x5f, 0x54,
};

static int failures;

static void
check (const char *name, const unsigned char *in, size_t n, int want, size_t at, const char *sad)
{
  unsigned char cds[EARCDTSX_CDS_SIZE] = {0}, expect[EARCDTSX_CDS_SIZE] = {0}, got[3] = {0};
  memcpy (cds, in, n);
  memcpy (expect, in, n);
  if (at)
    expect[at] |= 0x02;
  int found = earcdtsx_patch (cds, sizeof cds, got, NULL);
  char hex[7];
  snprintf (hex, sizeof hex, "%02x%02x%02x", got[0], got[1], got[2]);
  int ok = found == want && memcmp (cds, expect, sizeof cds) == 0 && (!sad || strcmp (hex, sad) == 0);
  printf ("%s  %s\n", ok ? "ok  " : "FAIL", name);
  if (!ok) {
    printf ("      found %d (want %d), first SAD %s\n", found, want, hex);
    failures++;
  }
}

int
main (void)
{
  unsigned char c[sizeof SN8Y];

  check ("the SN8Y's DTS-HD SAD gets the DTS:X bit, nothing else changes",
      SN8Y, sizeof SN8Y, 1, 15, "5f5401");

  memcpy (c, SN8Y, sizeof c);
  c[15] = 0x03;
  check ("a DTS-HD SAD that already lists DTS:X stays as it is", c, sizeof c, 1, 0, "5f5403");

  memcpy (c, SN8Y, sizeof c);
  c[13] = 0x57;   /* DTS-HD becomes format 10, E-AC-3 */
  check ("a list without DTS-HD is left alone, even with a 5f byte elsewhere", c, sizeof c, 0, 0, NULL);

  memcpy (c, SN8Y, sizeof c);
  c[0] = 0x02;
  check ("data that is not a version 1 CDS is left alone", c, sizeof c, -1, 0, NULL);

  /* Block 3 first: LG steps over it by 1 + length, to block 1 at offset 3. */
  static const unsigned char after[] = {
    0x01,
    0x03, 0x01,
    0x01, 0x04, 0x23, 0x5f, 0x54, 0x01,
  };
  check ("block 1 after another block, at the offset LG reads it from", after, sizeof after, 1, 8, "5f5401");

  /* The audio block says 6 bytes but block 1 ends after 4. */
  static const unsigned char cut[] = {
    0x01,
    0x01, 0x04, 0x26, 0x5f, 0x54, 0x01, 0x5f, 0x54, 0x01,
  };
  check ("an audio block running past block 1 is not read", cut, sizeof cut, 0, 0, NULL);

  /* The Q700A's list from issue #104: DTS, DD, DD+, TrueHD 67 7f 00 (TrueHD
   * only), PCM 8ch, PCM 2ch. */
  static const unsigned char q700a[] = {
    0x01,
    0x01, 19,
    0x32, 0x3f, 0x1e, 0xc0, 0x17, 0x07, 0x50, 0x57, 0x07, 0x03, 0x67, 0x7f, 0x00,
    0x0f, 0x7f, 0x07, 0x09, 0x7f, 0x07,
  };
  {
    unsigned char cds[EARCDTSX_CDS_SIZE] = {0}, expect[EARCDTSX_CDS_SIZE] = {0}, mat[3] = {0};
    memcpy (cds, q700a, sizeof q700a);
    memcpy (expect, q700a, sizeof q700a);
    expect[15] = 0x01;
    int found = earcdtsx_patch (cds, sizeof cds, NULL, mat);
    int ok = found == 0 && memcmp (cds, expect, sizeof cds) == 0 && memcmp (mat, "\x67\x7f\x00", 3) == 0;
    printf ("%s  %s\n", ok ? "ok  " : "FAIL", "with the flag, the Q700A's TrueHD SAD gets the MAT bit, nothing else changes");
    failures += !ok;

    memcpy (cds, q700a, sizeof q700a);
    found = earcdtsx_patch (cds, sizeof cds, NULL, NULL);
    ok = found == 0 && memcmp (cds, q700a, sizeof q700a) == 0;
    printf ("%s  %s\n", ok ? "ok  " : "FAIL", "without the flag, the TrueHD SAD stays TrueHD only");
    failures += !ok;

    unsigned char none[3] = {0};
    memcpy (cds, SN8Y, sizeof SN8Y);
    memset (cds + sizeof SN8Y, 0, sizeof cds - sizeof SN8Y);
    found = earcdtsx_patch (cds, sizeof cds, NULL, none);
    ok = found == 1 && none[0] == 0;
    printf ("%s  %s\n", ok ? "ok  " : "FAIL", "a list without TrueHD reports none, and DTS:X still gets set");
    failures += !ok;
  }

  printf ("\n=== %s ===\n", failures ? "FAILED" : "all passed");
  return failures != 0;
}
