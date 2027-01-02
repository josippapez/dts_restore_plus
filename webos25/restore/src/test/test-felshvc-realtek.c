/* The stream for Realtek's decoder. Its firmware takes an RPU only behind a picture of the same
 * layer, and shows every 4K picture whose number is above that of the last one shown, whatever
 * pic_output_flag says. A seek doesn't make it forget that number.
 *
 * usage: test-felshvc-realtek film.hevc    (single-track profile 7, Annex B, with AUDs) */

#define _GNU_SOURCE            /* memmem () */
#include "../felshvc.c"

#include <stdio.h>

typedef struct {
  Buffer pictures;              /* every NAL unit but the RPUs and AUDs */
  int units, shown, extra, missing, rpus, misplaced, silent;
  int64_t last;                 /* number of the last picture shown */
  bool started, bad_start;
} Seen;

static void
read_unit (Seen * seen, const FelShvcUnit * unit)
{
  const uint8_t *data = unit->data, *nal;
  size_t pos = 0, size;
  FelShvc annex_b = { 0 };
  int after = -1, rpus = 0;
  bool shows = false;

  seen->bad_start |= !seen->started && !unit->key;
  while (next_nal (&annex_b, data, unit->size, &pos, &nal, &size)) {
    int type = nal[0] >> 1, layer = nal[1] >> 3;
    Buffer header = { 0 };
    Reader r;
    int pps, poc;

    while (size && !nal[size - 1])
      size--;
    if (type == NAL_RPU) {
      rpus++;
      seen->misplaced += layer != after;
      continue;
    }
    if (type == NAL_AUD)
      continue;
    if (type < 32)
      after = layer;
    put_bytes (&seen->pictures, nal, size);
    if (type > 31 || layer != BL || !(nal[2] & 0x80))
      continue;
    unescape (&header, nal + 2, size - 2, 40);
    r = (Reader) { header.data, header.bits, 1, false };
    if (type >= NAL_BLA_W_LP)
      skip (&r, 1);
    pps = get_ue (&r);
    get_ue (&r);
    if (pps != MADE_PPS + BL)
      skip (&r, 1);
    poc = (int16_t) get (&r, POC_BITS);
    clear (&header);
    if (!seen->started || poc > seen->last) {
      seen->last = poc;
      seen->shown++;
      seen->extra += pps != MADE_PPS + BL;
      shows = true;
    } else {
      seen->missing += pps == MADE_PPS + BL;
    }
    seen->started = true;
  }
  seen->units++;
  seen->rpus += rpus;
  seen->silent += shows && !rpus;
}

static int
play (FelShvc * s, const uint8_t * film, size_t size, int frames, Seen * seen)
{
  static const uint8_t aud[] = { 0, 0, 0, 1, NAL_AUD << 1, 1 };
  FelShvcUnit unit;
  size_t at, next;
  int n = 0;

  for (at = 0; at < size && n < frames; at = next, n++) {
    for (next = at + 6; next < size && memcmp (film + next, aud, 6); next++);
    felshvc_push (s, FELSHVC_BL, film + at, next - at, n * INT64_C (41708333));
    if (next == size)
      felshvc_drain (s);
    while (felshvc_pull (s, &unit)) {
      read_unit (seen, &unit);
      free (unit.data);
    }
  }
  return n;
}

static int
check (bool good, const char *what)
{
  printf ("%s  Realtek decoder: %s\n", good ? "ok  " : "FAIL", what);
  return !good;
}

int
main (int argc, char **argv)
{
  static uint8_t film[1 << 20];
  FILE *file = argc > 1 ? fopen (argv[1], "rb") : NULL;
  size_t size = file ? fread (film, 1, sizeof film, file) : 0;
  Seen one = { 0 }, other = { 0 };
  FelShvc *s = felshvc_new (0), *lg = felshvc_new (0);
  const int part = 30;
  int n, failed = 0, before;

  felshvc_set_buffers (s, 10);
  felshvc_set_realtek (s);
  n = play (s, film, size, INT32_MAX, &one);
  failed |= check (n > part && one.rpus > n && !one.misplaced && !one.silent,
      "every picture shown has its RPU, behind a picture of its own layer");
  failed |= check (!one.bad_start && one.shown == n + 1 && one.extra == 1 && !one.missing,
      "every film frame is shown once, only the first one twice, and nothing else is");

  /* Apart from the grey picture at both ends it is the stream of webOS 26. */
  felshvc_set_buffers (lg, 10);
  felshvc_set_webos26 (lg, true);
  play (lg, film, size, INT32_MAX, &other);
  failed |= check (other.units == one.units + 2 && other.misplaced == other.rpus
      && other.pictures.bits > one.pictures.bits && memmem (other.pictures.data,
          other.pictures.bits / 8, one.pictures.data, one.pictures.bits / 8),
      "the pictures are those for webOS 26");
  felshvc_free (lg);
  felshvc_free (s);

  /* The same decoder goes on after each seek. */
  clear (&one.pictures);
  one = (Seen) { 0 };
  s = felshvc_new (0);
  felshvc_set_buffers (s, 10);
  felshvc_set_realtek (s);
  before = play (s, film, size, part, &one);
  felshvc_flush (s);
  felshvc_flush (s);
  before = one.shown;
  n = play (s, film, size, INT32_MAX, &one);
  failed |= check (before > 2 && one.shown == before + n && one.extra == 1 && !one.missing && !one.silent,
      "after a seek no film frame is missing");
  felshvc_free (s);
  clear (&one.pictures);
  clear (&other.pictures);
  if (file)
    fclose (file);
  return failed;
}
