/* SPDX-License-Identifier: LGPL-2.1-or-later
 * dovi-rpu-p81.h -- a Dolby Vision RPU as profile 8.1, without LG's librpu_m.so.
 *
 * For TVs where that library is a build we haven't checked, or isn't there at all. Only
 * libc, no global state, one instance per stream. The syntax is that of ETSI GS CCM 001
 * and of dovi_tool's libdovi; nothing here decodes a value it doesn't need, the bits are
 * copied as they are.
 *
 * What changes in an RPU:
 *   - no residual: the enhancement layer isn't decoded;
 *   - a full enhancement layer's (FEL) mapping is meant for both layers together, so it
 *     becomes identity, as dovi_tool -m 2 does. A minimal one (MEL) keeps its mapping;
 *   - a mapping or sequence information that an earlier RPU has sent is written out;
 *   - without an active area (level 5) it gets the last one of this stream, at first the
 *     full frame: LG's picture processing otherwise keeps that of the film before.
 *
 * With clear_el_flag the output is that of dovi_tool -m 2 (and the active area). Without it
 * el_spatial_resampling_filter_flag of a MEL stays as it is, as LG's library leaves it.
 * Both were compared byte for byte, see src/test/p7-rpu/README.md.
 *
 * The input is a file from anywhere: every length is checked against the data, and what
 * isn't understood is refused, never guessed.
 */
#ifndef DOVI_RPU_P81_H
#define DOVI_RPU_P81_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define DOVI_P81_MAX_NAL 65536

/* Growing bit string. After a failed allocation it takes nothing more. */
typedef struct {
  uint8_t *data;
  size_t bits, capacity;        /* capacity in bytes */
  bool failed;
} DoviBits;

typedef struct {
  const uint8_t *data;
  size_t size, pos;             /* bits */
  bool failed;                  /* read past the end or an impossible code */
} DoviReader;

typedef struct {
  DoviBits bits;                /* from mapping_color_space to the last curve, without residual */
  unsigned coef_bits;           /* 0: none yet */
  bool fel;
} DoviMapping;

typedef struct {
  /* Before the first RPU. */
  bool full_area;               /* every active area becomes the full frame */
  bool clear_el_flag;

  /* The last RPU as a NAL unit (7c 01 ...) without start code or length. */
  const uint8_t *output;
  size_t output_size;
  const char *reason;           /* why the last one was refused, else NULL */

  /* State of the stream. */
  DoviBits sequence;            /* vdr_seq_info () up to el_spatial_resampling_filter_flag */
  unsigned coef_bits;
  bool residual_off;
  DoviMapping mapping;
  uint16_t area[4];

  DoviBits rbsp, rpu, escaped;
} DoviP81;

/* ---- bits ---- */

static bool
dovi_bits_reserve (DoviBits * b, size_t bytes)
{
  if (!b->failed && bytes > b->capacity) {
    size_t capacity = bytes < 512 ? 1024 : bytes + bytes / 2;
    uint8_t *data = (uint8_t *) realloc (b->data, capacity);

    if (data) {
      b->data = data;
      b->capacity = capacity;
    } else {
      b->failed = true;
    }
  }
  return !b->failed;
}

static void
dovi_bits_start (DoviBits * b)
{
  b->bits = 0;
  b->failed = false;
}

static void
dovi_bits_free (DoviBits * b)
{
  free (b->data);
  memset (b, 0, sizeof *b);
}

/* n: up to 32 */
static void
dovi_put (DoviBits * b, uint32_t value, unsigned n)
{
  if (!dovi_bits_reserve (b, (b->bits + n + 7) / 8))
    return;
  while (n-- > 0) {
    uint8_t *byte = b->data + b->bits / 8;

    if (b->bits % 8 == 0)
      *byte = 0;
    *byte |= (uint8_t) ((value >> n & 1) << (7 - b->bits % 8));
    b->bits++;
  }
}

static void
dovi_put_ue (DoviBits * b, uint32_t v)
{
  unsigned n = 0;

  while ((v + 1) >> n)
    n++;
  dovi_put (b, 0, n - 1);
  dovi_put (b, v + 1, n);
}

static void
dovi_put_align (DoviBits * b)
{
  dovi_put (b, 0, (unsigned) (-b->bits % 8));
}

static uint32_t
dovi_get (DoviReader * r, unsigned n)
{
  uint32_t v = 0;

  if (n > r->size - r->pos) {
    r->failed = true;
    r->pos = r->size;
    return 0;
  }
  for (; n; n--, r->pos++)
    v = v << 1 | (r->data[r->pos / 8] >> (7 - r->pos % 8) & 1);
  return v;
}

static void
dovi_skip (DoviReader * r, size_t n)
{
  if (n > r->size - r->pos) {
    r->failed = true;
    n = r->size - r->pos;
  }
  r->pos += n;
}

static uint32_t
dovi_get_ue (DoviReader * r)
{
  unsigned zeros = 0;

  while (!dovi_get (r, 1)) {
    if (r->failed || ++zeros > 31) {
      r->failed = true;
      return 0;
    }
  }
  return ((uint32_t) 1 << zeros) - 1 + dovi_get (r, zeros);
}

static void
dovi_copy (DoviBits * b, const uint8_t * data, size_t from, size_t to)
{
  DoviReader r = { data, to, from, false };

  while (r.pos < to) {
    unsigned n = to - r.pos < 32 ? (unsigned) (to - r.pos) : 32;

    dovi_put (b, dovi_get (&r, n), n);
  }
}

static uint32_t
dovi_crc32 (const uint8_t * data, size_t size)
{
  uint32_t crc = 0xffffffff;
  int i;

  while (size--) {
    crc ^= (uint32_t) *data++ << 24;
    for (i = 0; i < 8; i++)
      crc = crc << 1 ^ (crc >> 31 ? 0x04c11db7 : 0);
  }
  return crc;
}

/* ---- the parts of an RPU ---- */

static bool
dovi_refuse (DoviP81 * s, const char *reason)
{
  s->reason = reason;
  return false;
}

/* A coefficient of the residual: integer part, then bits of fraction. */
static bool
dovi_coef_is (DoviReader * r, unsigned bits, uint32_t whole)
{
  bool same = dovi_get_ue (r) == whole;

  return dovi_get (r, bits) == 0 && same;
}

static bool
dovi_skip_curve (DoviP81 * s, DoviReader * r, uint32_t pieces, unsigned coef_bits)
{
  uint32_t coefs;

  for (; pieces; pieces--) {
    uint32_t mmr = dovi_get_ue (r);

    if (mmr) {
      uint32_t order = dovi_get (r, 2) + 1;

      if (mmr > 1 || order > 3)
        return dovi_refuse (s, "damaged RPU");
      coefs = 1 + 7 * order;
    } else {
      uint32_t order = dovi_get_ue (r);

      if (order > 1)
        return dovi_refuse (s, "damaged RPU");
      if (order == 0 && dovi_get (r, 1))
        return dovi_refuse (s, "interpolated mapping curve");
      coefs = order + 2;
    }
    for (; coefs; coefs--) {
      dovi_get_ue (r);          /* signed, but only its length matters */
      dovi_skip (r, coef_bits);
    }
    if (r->failed)
      return dovi_refuse (s, "damaged RPU");
  }
  return true;
}

/* rpu_data_mapping () from behind vdr_rpu_id on, and rpu_data_nlq (). */
static bool
dovi_read_mapping (DoviP81 * s, DoviReader * r, DoviMapping * m)
{
  size_t from = r->pos, pivots_end, curves;
  uint32_t pieces[3];
  int c;

  m->coef_bits = 0;
  m->fel = false;
  dovi_bits_start (&m->bits);
  dovi_get_ue (r);              /* mapping_color_space, mapping_chroma_format_idc */
  dovi_get_ue (r);
  for (c = 0; c < 3; c++) {
    pieces[c] = dovi_get_ue (r) + 1;
    if (r->failed || pieces[c] > 8)
      return dovi_refuse (s, "damaged RPU");
    dovi_skip (r, 10 * (pieces[c] + 1));
  }
  pivots_end = r->pos;
  if (!s->residual_off)
    dovi_skip (r, 23);          /* nlq_method_idc and the two pivots */
  curves = r->pos;
  if (dovi_get_ue (r) || dovi_get_ue (r))
    return dovi_refuse (s, r->failed ? "damaged RPU" : "RPU with partitions");
  for (c = 0; c < 3; c++)
    if (!dovi_skip_curve (s, r, pieces[c], s->coef_bits))
      return false;
  dovi_copy (&m->bits, r->data, from, pivots_end);
  dovi_copy (&m->bits, r->data, curves, r->pos);
  if (!s->residual_off)
    for (c = 0; c < 3; c++) {
      bool mel = dovi_get (r, 10) == 0;

      mel &= dovi_coef_is (r, s->coef_bits, 1);
      mel &= dovi_coef_is (r, s->coef_bits, 0);
      mel &= dovi_coef_is (r, s->coef_bits, 0);
      m->fel |= !mel;
    }
  if (r->failed)
    return dovi_refuse (s, "damaged RPU");
  m->coef_bits = s->coef_bits;
  return true;
}

/* dovi_tool's set_empty_p81_mapping: one piece from 0 to 1023 with 0 + 1 * x. */
static void
dovi_put_identity (DoviBits * b, unsigned coef_bits)
{
  int c;

  dovi_put_ue (b, 0);           /* colour space, chroma format */
  dovi_put_ue (b, 0);
  for (c = 0; c < 3; c++) {
    dovi_put_ue (b, 0);
    dovi_put (b, 0, 10);
    dovi_put (b, 1023, 10);
  }
  dovi_put_ue (b, 0);           /* partitions */
  dovi_put_ue (b, 0);
  for (c = 0; c < 3; c++) {
    dovi_put_ue (b, 0);         /* polynomial of order 1, not interpolated */
    dovi_put_ue (b, 0);
    dovi_put (b, 0, 1);
    dovi_put_ue (b, 0);         /* 0 and +1 as signed numbers */
    dovi_put (b, 0, coef_bits);
    dovi_put_ue (b, 1);
    dovi_put (b, 0, coef_bits);
  }
}

/* vdr_dm_data_payload (): copied, but its blocks start on whole bytes, and level 5 is ours.
 * A level 5 block has the four distances from the edges with 13 bits each. */
static bool
dovi_put_display_metadata (DoviP81 * s, DoviBits * b, DoviReader * r)
{
  size_t from = r->pos;
  bool first = true;
  int i;

  dovi_get_ue (r);
  dovi_get_ue (r);
  dovi_get_ue (r);
  dovi_skip (r, 509);
  do {
    size_t count_at = r->pos, blocks_at, at;
    uint32_t blocks = dovi_get_ue (r), n;
    bool has_area = !first;

    dovi_skip (r, -r->pos % 8);
    if (r->failed || blocks > 255)
      return dovi_refuse (s, "damaged RPU");
    if (!first && !blocks)
      break;                    /* says nothing, and is too short to be read as one again */
    blocks_at = r->pos;
    for (n = blocks; n; n--) {
      uint32_t size = dovi_get_ue (r), level = dovi_get (r, 8);

      if (r->failed || size > r->size / 8)
        return dovi_refuse (s, "damaged RPU");
      at = r->pos;
      dovi_skip (r, 8 * (size_t) size);
      if (level == 5 && first) {
        DoviReader area = { r->data, r->pos, at, false };

        if (size != 7)
          return dovi_refuse (s, "unknown active area");
        for (i = 0; i < 4; i++)
          s->area[i] = s->full_area ? 0 : (uint16_t) dovi_get (&area, 13);
        has_area = true;
      }
    }
    if (r->failed || (!has_area && blocks == 255))
      return dovi_refuse (s, "damaged RPU");
    dovi_copy (b, r->data, from, count_at);
    dovi_put_ue (b, blocks + !has_area);
    dovi_put_align (b);
    if (first && s->full_area && has_area) {
      DoviReader q = { r->data, r->pos, blocks_at, false };

      for (n = blocks; n; n--) {
        size_t start = q.pos;
        uint32_t size = dovi_get_ue (&q), level = dovi_get (&q, 8);

        at = q.pos;
        dovi_skip (&q, 8 * (size_t) size);
        dovi_copy (b, r->data, start, level == 5 ? at : q.pos);
        for (; level == 5 && size; size--)
          dovi_put (b, 0, 8);
      }
    } else {
      dovi_copy (b, r->data, blocks_at, r->pos);
    }
    if (!has_area) {
      dovi_put_ue (b, 7);
      dovi_put (b, 5, 8);
      for (i = 0; i < 4; i++)
        dovi_put (b, s->area[i], 13);
      dovi_put (b, 0, 4);
    }
    from = r->pos;
    if (!first)
      break;
    first = false;
  } while (r->size - r->pos >= 16);     /* a second group: content mapping 4.0 */
  return true;
}

/* ---- interface ---- */

static void
dovi_p81_init (DoviP81 * s)
{
  memset (s, 0, sizeof *s);
}

static void
dovi_p81_clear (DoviP81 * s)
{
  dovi_bits_free (&s->mapping.bits);
  dovi_bits_free (&s->sequence);
  dovi_bits_free (&s->rbsp);
  dovi_bits_free (&s->rpu);
  dovi_bits_free (&s->escaped);
  dovi_p81_init (s);
}

/* One RPU as a NAL unit: 7c 01 19 ..., zeros behind it are allowed. On success output has
 * the new one until the next call. Otherwise reason says why, and the next RPU can work
 * again. */
static bool
dovi_p81_convert (DoviP81 * s, const uint8_t * nal, size_t size)
{
  DoviReader r = { NULL, 0, 0, false };
  DoviBits *b = &s->rpu;
  const DoviMapping *mapping = &s->mapping;
  const uint8_t *data;
  bool display_metadata, earlier;
  size_t i, n = 0, from;
  int zeros = 0;

  s->output = NULL;
  s->output_size = 0;
  s->reason = NULL;
  if (size < 10 || size > DOVI_P81_MAX_NAL || nal[0] != 0x7c || nal[1] != 1)
    return dovi_refuse (s, "no RPU");

  /* Take out the emulation prevention bytes. */
  dovi_bits_start (&s->rbsp);
  if (!dovi_bits_reserve (&s->rbsp, size))
    return dovi_refuse (s, "out of memory");
  for (i = 2; i < size; i++) {
    if (zeros >= 2 && nal[i] == 3) {
      zeros = 0;
      continue;
    }
    s->rbsp.data[n++] = nal[i];
    zeros = nal[i] ? 0 : zeros + 1;
  }
  data = s->rbsp.data;
  while (n && !data[n - 1])
    n--;
  if (n < 8 || data[0] != 0x19 || data[n - 1] != 0x80)
    return dovi_refuse (s, "damaged RPU");
  if (dovi_crc32 (data + 1, n - 6) != ((uint32_t) data[n - 5] << 24 |
          (uint32_t) data[n - 4] << 16 | (uint32_t) data[n - 3] << 8 | data[n - 2]))
    return dovi_refuse (s, "RPU checksum");

  /* rpu_data_header () */
  r.data = data + 1;
  r.size = 8 * (n - 6);
  if (dovi_get (&r, 6) != 2)
    return dovi_refuse (s, "unknown RPU type");
  if (dovi_get (&r, 11) & 0x700)
    return dovi_refuse (s, "unknown RPU format");
  dovi_skip (&r, 8);            /* profile and level */
  if (dovi_get (&r, 1)) {
    unsigned coef_bits;
    uint32_t bl_bits, el_bits;
    size_t spatial;
    bool el_spatial, residual_off;

    from = r.pos;
    dovi_skip (&r, 1);
    if (dovi_get (&r, 2))
      return dovi_refuse (s, "RPU with floating point coefficients");
    coef_bits = dovi_get_ue (&r);
    if (r.failed || coef_bits < 13 || coef_bits > 32)
      return dovi_refuse (s, "damaged RPU");
    dovi_skip (&r, 3);
    bl_bits = dovi_get_ue (&r);
    el_bits = dovi_get_ue (&r) & 255;
    if (bl_bits != 2 || el_bits != 2)
      return dovi_refuse (s, "RPU for another bit depth");
    dovi_get_ue (&r);
    dovi_skip (&r, 1);
    if (dovi_get (&r, 3))
      return dovi_refuse (s, "RPU with compressed metadata");
    spatial = r.pos;
    el_spatial = dovi_get (&r, 1);
    residual_off = dovi_get (&r, 1);
    if (r.failed)
      return dovi_refuse (s, "damaged RPU");
    dovi_bits_start (&s->sequence);
    dovi_copy (&s->sequence, r.data, from, spatial);
    dovi_put (&s->sequence, el_spatial, 1);     /* the last bit */
    s->coef_bits = coef_bits;
    s->residual_off = residual_off;
  } else if (!s->sequence.bits) {
    return dovi_refuse (s, "RPU without sequence information");
  }
  display_metadata = dovi_get (&r, 1);
  earlier = dovi_get (&r, 1);
  if (dovi_get_ue (&r) || r.failed)     /* LG's library takes no other number either */
    return dovi_refuse (s, "RPU with a mapping number");
  if (!earlier && !dovi_read_mapping (s, &r, &s->mapping))
    return false;
  if (!mapping->coef_bits || mapping->coef_bits != s->coef_bits)
    return dovi_refuse (s, "RPU that refers to one we don't have");

  /* Write it. */
  dovi_bits_start (b);
  dovi_put (b, 0x19, 8);
  dovi_copy (b, r.data, 0, 25);
  dovi_put (b, 1, 1);           /* vdr_seq_info_present_flag */
  dovi_copy (b, s->sequence.data, 0, s->sequence.bits - 1);
  if (mapping->fel || s->clear_el_flag)
    dovi_put (b, 0, 1);
  else
    dovi_copy (b, s->sequence.data, s->sequence.bits - 1, s->sequence.bits);
  dovi_put (b, 1, 1);           /* disable_residual_flag */
  dovi_put (b, display_metadata, 1);
  dovi_put (b, 0, 1);           /* use_prev_vdr_rpu_flag */
  dovi_put_ue (b, 0);           /* vdr_rpu_id */
  if (mapping->fel)
    dovi_put_identity (b, s->coef_bits);
  else
    dovi_copy (b, mapping->bits.data, 0, mapping->bits.bits);
  if (display_metadata && !dovi_put_display_metadata (s, b, &r))
    return false;
  dovi_put_align (b);
  if (!b->failed)
    dovi_put (b, dovi_crc32 (b->data + 1, b->bits / 8 - 1), 32);
  dovi_put (b, 0x80, 8);

  n = b->bits / 8;
  if (b->failed || s->sequence.failed || mapping->bits.failed
      || !dovi_bits_reserve (&s->escaped, 2 + n + n / 2 + 1))
    return dovi_refuse (s, "out of memory");
  s->escaped.data[0] = 0x7c;
  s->escaped.data[1] = 1;
  size = 2;
  for (i = 0, zeros = 0; i < n; i++) {
    uint8_t v = b->data[i];

    if (zeros >= 2 && v <= 3) {
      s->escaped.data[size++] = 3;
      zeros = 0;
    }
    s->escaped.data[size++] = v;
    zeros = v ? 0 : zeros + 1;
  }
  s->output = s->escaped.data;
  s->output_size = size;
  return true;
}

#endif
