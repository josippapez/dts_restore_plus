/* LG's decoder has 8 or 9 buffers for the 4K pictures and the screen holds two of them, so a
 * picture has to go with its last use. A disc names its pictures for longer than that, and a
 * G4 stuttered with such a film (#163).
 *
 * usage: test-felshvc-kept film.hevc    (single-track profile 7, Annex B, with AUDs) */

#include "../felshvc.c"

#include <stdio.h>

typedef struct { int poc, n, kept[16]; bool used[16]; } Sent;

static Sent sent[1000];
static int n_sent;

/* The 4K pictures of a unit, with the ones the decoder still has for each. */
static unsigned
read_unit (const uint8_t * nal, size_t size)
{
  const uint8_t *end = nal + size;
  unsigned demand = 0;

  for (; nal + 8 < end; nal++) {
    Sent *pic = &sent[n_sent];
    Buffer header = { 0 };
    Reader r;
    int i, earlier, poc;

    if (memcmp (nal, "\0\0\0\1", 4) || nal[4] >> 1 > 31 || nal[4] & 1 || nal[5] >> 3 != BL
        || !(nal[6] & 0x80))
      continue;
    unescape (&header, nal + 6, end - nal - 6, 100);
    r = (Reader) { header.data, header.bits, 1, false };
    if (nal[4] >> 1 >= NAL_BLA_W_LP)
      skip (&r, 1);
    i = get_ue (&r);
    get_ue (&r);
    bool made = i == MADE_PPS + BL;
    if (!made)
      skip (&r, 1);
    pic->poc = poc = (int16_t) get (&r, POC_BITS);
    skip (&r, 1);
    earlier = get_ue (&r);
    pic->n = earlier + get_ue (&r);
    for (i = 0; i < pic->n && i < 16; i++) {
      if (i == earlier)
        poc = pic->poc;
      poc += (i < earlier ? -1 : 1) * (int) (get_ue (&r) + 1);
      pic->kept[i] = poc;
      pic->used[i] = get (&r, 1);
    }
    if (r.failed || pic->n > 16 || n_sent == 999) {
      puts ("FAIL  can't read the new stream");
      exit (1);
    }
    if (made)
      demand = pic->n + 3;
    clear (&header);
    n_sent++;
  }
  return demand;
}

/* From picture i on, does one use it before the decoder lets go of it? */
static bool
of_use (int i, int poc)
{
  for (; i < n_sent; i++) {
    int k = 0;

    while (k < sent[i].n && sent[i].kept[k] != poc)
      k++;
    if (k == sent[i].n)
      return false;
    if (sent[i].used[k])
      return true;
  }
  return false;
}

int
main (int argc, char **argv)
{
  static const uint8_t aud[] = { 0, 0, 0, 1, NAL_AUD << 1, 1 };
  static uint8_t film[1 << 20];
  FILE *file = argc > 1 ? fopen (argv[1], "rb") : NULL;
  size_t size = file ? fread (film, 1, sizeof film, file) : 0;
  int form, failed = 0;

  for (form = 0; form < 2; form++) {
    FelShvc *s = felshvc_new (0);
    FelShvcUnit unit;
    size_t at = 0, next;
    int n = 0, i, k, idle = 0, marked = 0, wrong = 0;

    felshvc_set_buffers (s, 10);
    felshvc_set_webos26 (s, form);
    for (n_sent = 0; at < size; at = next, n++) {
      for (next = at + 6; next < size && memcmp (film + next, aud, 6); next++);
      felshvc_push (s, FELSHVC_BL, film + at, next - at, n * INT64_C (41708333));
      if (next == size)
        felshvc_drain (s);
      while (felshvc_pull (s, &unit)) {
        unsigned expected_demand = read_unit (unit.data, unit.size);

        marked += unit.picture_buffer_demand != 0;
        wrong += unit.picture_buffer_demand != (form ? expected_demand : 0);
        free (unit.data);
      }
    }
    felshvc_free (s);
    failed |= wrong != 0 || marked != (form ? n : 0);
    printf ("%s  %s decoder: %d made pictures carry correct buffer pressure metadata\n",
        wrong == 0 && marked == (form ? n : 0) ? "ok  " : "FAIL",
        form ? "newer" : "older", marked);
    /* the parked picture of the older form has a number below 0 */
    for (i = 0; i < n_sent; i++)
      for (k = 0; k < sent[i].n; k++)
        idle += sent[i].kept[k] >= 0 && !of_use (i, sent[i].kept[k]);
    failed |= n_sent < 2 * n || n == 0 || idle > 0;
    printf ("%s  %s decoder: %d film frames, %d 4K pictures, %d times one is kept that nothing uses any more\n",
        n_sent < 2 * n || n == 0 || idle > 0 ? "FAIL" : "ok  ", form ? "newer" : "older", n, n_sent, idle);
  }
  if (file)
    fclose (file);
  return failed;
}
