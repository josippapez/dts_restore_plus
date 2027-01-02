/* SPDX-License-Identifier: LGPL-2.1-or-later
 * dovi-rpu-p81.h against what LG's librpu_m.so and dovi_tool made of the same RPUs, and
 * against damaged ones. Usage: test-dovi-rpu-p81 p7-rpu/
 * With DOVI_FUZZ it is a libFuzzer target instead, see p7-rpu/README.md. */
#include <stdio.h>
#include "../dovi-rpu-p81.h"

static void
check (bool ok, const char *what, unsigned number)
{
  if (!ok) {
    printf ("FAIL  %s (RPU %u)\n", what, number);
    exit (1);
  }
}

/* Any RPU, also a broken one: no memory error, and what comes out must go through again
 * without a change. */
static bool
try_rpu (const uint8_t * nal, size_t size, bool full_area, bool clear_el_flag)
{
  DoviP81 s, again;
  bool ok;

  dovi_p81_init (&s);
  s.full_area = full_area;
  s.clear_el_flag = clear_el_flag;
  ok = dovi_p81_convert (&s, nal, size);
  check (ok == !s.reason, "refused without a reason, or the other way round", 0);
  if (ok) {
    dovi_p81_init (&again);
    again.full_area = full_area;
    again.clear_el_flag = clear_el_flag;
    check (dovi_p81_convert (&again, s.output, s.output_size)
        && again.output_size == s.output_size
        && !memcmp (again.output, s.output, s.output_size), "a converted RPU changes again", 0);
    dovi_p81_clear (&again);
  }
  dovi_p81_clear (&s);
  return ok;
}

/* The checksum of a changed RPU, so that the change gets past it. The input has no
 * emulation prevention bytes, the output gets them. */
static size_t
seal (uint8_t * rbsp, size_t size, uint8_t * nal)
{
  uint32_t crc = dovi_crc32 (rbsp + 1, size - 6);
  size_t i, n = 2;
  int zeros = 0;

  for (i = 0; i < 4; i++)
    rbsp[size - 5 + i] = (uint8_t) (crc >> (24 - 8 * i));
  nal[0] = 0x7c;
  nal[1] = 1;
  for (i = 0; i < size; i++) {
    if (zeros >= 2 && rbsp[i] <= 3) {
      nal[n++] = 3;
      zeros = 0;
    }
    nal[n++] = rbsp[i];
    zeros = rbsp[i] ? 0 : zeros + 1;
  }
  return n;
}

#ifdef DOVI_FUZZ
int
LLVMFuzzerTestOneInput (const uint8_t * data, size_t size)
{
  /* First byte: options. Then RPUs of one stream with a length byte pair each. */
  DoviP81 s;
  uint8_t *rbsp, *nal;

  if (size < 1)
    return 0;
  dovi_p81_init (&s);
  s.full_area = data[0] & 1;
  s.clear_el_flag = data[0] & 2;
  for (data++, size--; size > 2;) {
    size_t n = (size_t) data[0] << 8 | data[1];

    data += 2;
    size -= 2;
    n = n < size ? n : size;
    if (n > 8) {
      rbsp = malloc (n);
      nal = malloc (2 * n + 2);
      memcpy (rbsp, data, n);
      rbsp[0] = 0x19;
      rbsp[n - 1] = 0x80;
      n = seal (rbsp, n, nal);
      dovi_p81_convert (&s, nal, n);
      try_rpu (nal, n, s.full_area, s.clear_el_flag);
      free (rbsp);
      free (nal);
      n = (size_t) data[-2] << 8 | data[-1];
      n = n < size ? n : size;
    }
    data += n;
    size -= n;
  }
  dovi_p81_clear (&s);
  return 0;
}
#else

typedef struct {
  uint8_t data[20000];
  size_t size, at;
} File;

static void
load (File * f, const char *folder, const char *name)
{
  char path[4096];
  FILE *in;

  snprintf (path, sizeof path, "%s/%s", folder, name);
  in = fopen (path, "rb");
  check (in != NULL, path, 0);
  f->size = fread (f->data, 1, sizeof f->data, in);
  f->at = 0;
  fclose (in);
}

/* Two bytes of length, then the NAL unit. */
static const uint8_t *
next (File * f, size_t *size)
{
  const uint8_t *p = f->data + f->at;

  if (f->at >= f->size)
    return NULL;
  *size = (size_t) p[0] << 8 | p[1];
  f->at += 2 + *size;
  return p + 2;
}

static uint32_t
rnd (void)
{
  static uint32_t x = 2463534242u;

  x ^= x << 13;
  x ^= x >> 17;
  return x ^= x << 5;
}

int
main (int argc, char **argv)
{
  static File in, lg, tool;
  DoviP81 a, b;
  const uint8_t *nal, *want;
  size_t size, expected, i;
  unsigned count = 0, with_tool = 0, accepted = 0, tried = 0;

  check (argc == 2, "usage", 0);
  load (&in, argv[1], "rpus.bin");
  load (&lg, argv[1], "lg.bin");
  load (&tool, argv[1], "dovi_tool.bin");
  dovi_p81_init (&a);
  dovi_p81_init (&b);
  while ((nal = next (&in, &size))) {
    if (!size) {                /* another film */
      dovi_p81_clear (&a);
      dovi_p81_clear (&b);
      b.clear_el_flag = true;
      continue;
    }
    want = next (&lg, &expected);
    check (want && dovi_p81_convert (&a, nal, size), "refused", count);
    check (a.output_size == expected && !memcmp (a.output, want, expected),
        "differs from LG's library", count);
    want = next (&tool, &expected);
    check (want && dovi_p81_convert (&b, nal, size), "refused", count);
    if (expected) {             /* dovi_tool adds no active area and has no state */
      check (b.output_size == expected && !memcmp (b.output, want, expected),
          "differs from dovi_tool -m 2", count);
      with_tool++;
    }
    count++;
  }
  check (count > 0 && lg.at == lg.size && tool.at == tool.size, "test data", count);
  printf ("ok    %u RPUs as LG's library writes them, %u as dovi_tool -m 2 does\n", count, with_tool);

  /* The full-frame switch: the same as an RPU that says so itself. */
  for (in.at = 0; (nal = next (&in, &size));)
    for (i = 0; size && i < 4; i++)
      try_rpu (nal, size, i & 1, i & 2);

  /* Cut off anywhere, and every bit wrong: refused, and the next one works. */
  in.at = 2;
  nal = next (&in, &size);
  dovi_p81_clear (&a);
  for (i = 0; i < size; i++) {
    uint8_t *part = malloc (i ? i : 1);

    memcpy (part, nal, i);
    check (!dovi_p81_convert (&a, part, i), "a cut RPU was taken", (unsigned) i);
    free (part);
  }
  for (i = 24; i < 8 * (size - 1); i++) {
    uint8_t *wrong = malloc (size);

    memcpy (wrong, nal, size);
    wrong[i / 8] ^= (uint8_t) (1 << i % 8);
    check (!dovi_p81_convert (&a, wrong, size), "a damaged RPU was taken", (unsigned) i);
    free (wrong);
  }
  check (dovi_p81_convert (&a, nal, size), "a good RPU after damaged ones was refused", 0);
  puts ("ok    a cut or damaged RPU is refused, and the next one works");

  /* Changes that get past the checksum: sizes, counts and codes of any value. */
  for (in.at = 0; (nal = next (&in, &size));) {
    uint8_t rbsp[1000], changed[1000], *out;
    size_t n = 0, length;
    int zeros = 0, round;

    if (!size)
      continue;
    for (i = 2; i < size; i++) {
      if (zeros >= 2 && nal[i] == 3) {
        zeros = 0;
        continue;
      }
      rbsp[n++] = nal[i];
      zeros = nal[i] ? 0 : zeros + 1;
    }
    while (!rbsp[n - 1])
      n--;
    for (round = 0; round < 3000; round++) {
      memcpy (changed, rbsp, n);
      length = n;
      for (i = rnd () % 4 + 1; i; i--) {
        uint32_t at = 8 + rnd () % (8 * (uint32_t) (n - 7));

        if (rnd () % 4)
          changed[at / 8] ^= (uint8_t) (1 << at % 8);
        else
          changed[at / 8] = rnd () % 2 ? 0 : 0xff;
      }
      if (rnd () % 4 == 0) {
        length = 8 + rnd () % (uint32_t) (n - 7);
        changed[length - 1] = 0x80;
      }
      out = malloc (2 * length + 2);
      i = seal (changed, length, out);
      accepted += try_rpu (out, i, round & 1, round & 2);
      tried++;
      free (out);
    }
  }
  printf ("ok    %u changed RPUs with a right checksum: %u taken, and no memory error\n", tried, accepted);
  dovi_p81_clear (&a);
  dovi_p81_clear (&b);
  return 0;
}
#endif
