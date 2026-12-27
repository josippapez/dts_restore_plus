/* Full-frame Dolby Vision with FEL, in ../felshvc.c: the display metadata is copied bit for
 * bit, and only the four numbers of its level 5, the active area, become 0. */

#include "../felshvc.c"

#include <stdio.h>

static void
put_block (Buffer * b, int level, int size, uint32_t value)
{
  put_ue (b, size);
  put (b, level, 8);
  while (size-- > 0)
    put (b, value, 8);
}

static void
put_area (Buffer * b, const uint32_t area[4])
{
  int i;

  put_ue (b, 7);
  put (b, 5, 8);
  for (i = 0; i < 4; i++)
    put (b, area[i], 13);
  put (b, 0, 4);
}

/* As in a film with content mapping 4.0, behind start bits of something else. */
static void
put_metadata (Buffer * b, int start, const uint32_t area[4], bool second_group)
{
  int i;

  b->bits = 0;
  put (b, 0x5b, start);
  put_ue (b, 1);
  put_ue (b, 1);
  put_ue (b, 0);
  for (i = 0; i < 509; i++)
    put (b, i % 3 == 0, 1);
  put_ue (b, 4);
  align (b);
  put_block (b, 1, 5, 0x5a);
  put_area (b, area);
  put_block (b, 6, 8, 0xa5);
  put_block (b, 4, 3, 0x05);
  if (second_group) {
    put_ue (b, 2);
    align (b);
    put_block (b, 9, 1, 0x02);
    put_block (b, 254, 2, 0x05);
  }
  align (b);
}

int
main (void)
{
  static const uint32_t film[4] = { 1, 240, 276, 8191 }, full[4] = { 0 };
  Buffer in = { 0 }, want = { 0 }, out = { 0 };
  int i, failed = 0;

  for (i = 0; i < 32; i++) {
    int start = i % 8;
    bool second_group = i & 8, full_area = i & 16;
    Reader r;

    put_metadata (&in, start, film, second_group);
    put_metadata (&want, start, full_area ? full : film, second_group);
    r = (Reader) { in.data, in.bits, start, false };
    out.bits = 0;
    put (&out, 0x5b, start);
    put_display_metadata (&out, &r, full_area);
    align (&out);
    if (r.failed || out.failed || out.bits != want.bits
        || memcmp (out.data, want.data, want.bits / 8)) {
      printf ("FAIL  metadata from bit %d%s%s\n", start, second_group ? ", 4.0" : "",
          full_area ? ", full frame" : "");
      failed = 1;
    }
    /* Cut off in the middle, it has to say so. */
    r = (Reader) { in.data, start + 600, start, false };
    out.bits = 0;
    put_display_metadata (&out, &r, full_area);
    if (!r.failed) {
      printf ("FAIL  damaged metadata from bit %d\n", start);
      failed = 1;
    }
  }
  if (!failed)
    puts ("ok    display metadata: copied as it is, and the full frame as the active area on request");
  free (in.data);
  free (want.data);
  free (out.data);
  return failed;
}
