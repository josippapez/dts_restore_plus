/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Host test for edidhdmi.c: edidhdmi_add() adds DTS, or DTS and DTS-HD, to the
 * list LG gives an HDMI input for a receiver, and leaves other lists alone. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#define EDIDHDMI_NO_HOOK
#include "../edidhdmi.c"

#define ADD(in, formats, want) \
  do { \
    unsigned char out[EDIDHDMI_BLOCK_MAX]; \
    memset (out, 0xee, sizeof out); \
    assert (edidhdmi_add ((const unsigned char *) (in), formats, out) == 1); \
    assert (memcmp (out, want, sizeof (want) - 1) == 0); \
    for (size_t i = sizeof (want) - 1; i < sizeof out; i++) \
      assert (out[i] == 0xee); \
  } while (0)
#define KEEP(in) \
  do { \
    unsigned char out[EDIDHDMI_BLOCK_MAX]; \
    assert (edidhdmi_add ((const unsigned char *) (in), 1, out) == 0); \
    assert (edidhdmi_add ((const unsigned char *) (in), 2, out) == 0); \
  } while (0)

int
main (void)
{
  /* PCM, AC-3 and E-AC-3. */
  ADD ("\x29\x09\x57\x07\x15\x07\x50\x57\x07\x01", 2,
       "\x2f\x09\x57\x07\x15\x07\x50\x57\x07\x01\x3d\x04\xc0\x5f\x54\x03");
  ADD ("\x29\x09\x57\x07\x15\x07\x50\x57\x07\x01", 1,
       "\x2c\x09\x57\x07\x15\x07\x50\x57\x07\x01\x3d\x04\xc0");
  /* With MAT, DTS goes before it, where LG puts it. */
  ADD ("\x2c\x09\x7f\x07\x15\x07\x50\x57\x07\x03\x67\x7e\x03", 2,
       "\x32\x09\x7f\x07\x15\x07\x50\x57\x07\x03\x3d\x04\xc0\x5f\x54\x03\x67\x7e\x03");
  /* Six formats, the most LG keeps of a receiver's list. */
  ADD ("\x32\x0f\x7f\x07\x09\x7f\x07\x15\x07\x50\x35\x06\x3c\x57\x07\x03\x67\x7e\x03", 2,
       "\x38\x0f\x7f\x07\x09\x7f\x07\x15\x07\x50\x35\x06\x3c\x57\x07\x03\x3d\x04\xc0\x5f\x54\x03\x67\x7e\x03");

  /* PCM only: the input was not to get Dolby either. */
  KEEP ("\x23\x09\x57\x07");
  /* DTS, or DTS-HD alone, is there already. */
  KEEP ("\x2c\x09\x57\x07\x15\x07\x50\x3d\x1e\xc0\x57\x07\x03");
  KEEP ("\x2c\x09\x57\x07\x15\x07\x50\x5f\x7e\x03\x57\x07\x03");
  /* The list before a receiver filled it in, a video block, and a length that is
   * not whole descriptors. */
  KEEP ("\x00");
  KEEP ("\x43\x15\x07\x50");
  KEEP ("\x24\x15\x07\x50\x55");
  /* 27 bytes has room for one more, 30 for none. */
  unsigned char full[EDIDHDMI_BLOCK_MAX] = { 0x3b }, out[EDIDHDMI_BLOCK_MAX];
  for (int i = 0; i < 30; i += 3)
    memcpy (full + 1 + i, "\x15\x07\x50", 3);
  assert (edidhdmi_add (full, 2, out) == 0);
  assert (edidhdmi_add (full, 1, out) == 1 && out[0] == 0x3e);
  full[0] = 0x3e;
  KEEP (full);

  puts ("test-edidhdmi: ok");
  return 0;
}
