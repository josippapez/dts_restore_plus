/* truehd-mat.h: packs TrueHD access units into MAT frames, the form LG's own
 * hardware decoder takes them in (the one it gets over HDMI).
 *
 * The same frames as FFmpeg's IEC 61937 muxer makes, without the IEC 61937
 * header around them and in big-endian byte order, with one difference. A unit
 * that is late moves the ones after it only until there is padding to take it
 * from, and no unit starts right before a MAT code: LG's decoder loses its place
 * when the code splits a unit after its first 4 bytes, and 70 to 80 ms of sound
 * with it (C5, 33.31.68). FFmpeg's can start there once a joined stream has moved
 * them off their 64 byte grid. Ported from FFmpeg's
 * libavformat/spdifenc.c (truehd_parse_access_unit, spdif_header_truehd):
 *   Copyright (c) 2009 Bartlomiej Wolowiec
 *   Copyright (c) 2010, 2020 Anssi Hannula
 *   Copyright (c) 2010 Carl Eugen Hoyos
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#ifndef TRUEHD_MAT_H
#define TRUEHD_MAT_H

#include <stdint.h>
#include <string.h>

#define TRUEHD_MAT_SIZE 61424   /* one frame, 20 ms of the 48 kHz family */
#define TRUEHD_MAT_PERIOD 61440 /* its share of the HDMI link, header included */
#define TRUEHD_MAT_UNIT 2560    /* the share of one access unit */
#define TRUEHD_MAT_ROOM 32      /* the least that may lie between a unit's start and a code */
#define TRUEHD_MAT_NO_PTS UINT64_MAX

typedef struct
{
  uint8_t frame[TRUEHD_MAT_SIZE];
  uint32_t filled;
  uint64_t pts;                 /* of the first unit that starts in this frame */
  int synced;                   /* a major sync was seen */
  int samples;                  /* per unit: 40, 80 or 160 */
  uint16_t in_time, out_time;
  int prev_size;                /* the last unit, with the MAT codes inside it */
  int out_time_ok, lead;        /* output timing minus input timing */
  int owed;                     /* bytes the units are behind, to take from the padding */
} TruehdMat;

/* Takes a finished frame; what it returns below 0 stops the packing. */
typedef int (*TruehdMatOut) (void *user, const uint8_t * frame, uint64_t pts);

static const uint8_t truehd_mat_start[20] = {
  0x07, 0x9e, 0x00, 0x03, 0x84, 0x01, 0x01, 0x01, 0x80, 0x00, 0x56, 0xa5, 0x3b,
  0xf4, 0x81, 0x83, 0x49, 0x80, 0x77, 0xe0
};
static const uint8_t truehd_mat_middle[12] = {
  0xc3, 0xc1, 0x42, 0x49, 0x3b, 0xfa, 0x82, 0x83, 0x49, 0x80, 0x77, 0xe0
};
static const uint8_t truehd_mat_end[16] = {
  0xc3, 0xc2, 0xc0, 0xc4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x97, 0x11
};
static const struct { uint32_t pos, len; const uint8_t *code; } truehd_mat_codes[3] = {
  { 0, sizeof truehd_mat_start, truehd_mat_start },
  { 30708, sizeof truehd_mat_middle, truehd_mat_middle },
  { TRUEHD_MAT_SIZE - sizeof truehd_mat_end, sizeof truehd_mat_end, truehd_mat_end }
};

static inline void
truehd_mat_reset (TruehdMat * m)
{
  memset (m, 0, sizeof *m);
  m->pts = TRUEHD_MAT_NO_PTS;
}

/* The size of the access unit at @data, or 0 when it isn't all there. */
static inline uint32_t
truehd_mat_unit_size (const uint8_t * data, size_t size)
{
  uint32_t n = size >= 4 ? ((data[0] & 0x0fu) << 8 | data[1]) * 2 : 0;
  return n >= 10 && n <= size ? n : 0;
}

/* Samples per unit when @data starts with a TrueHD major sync, 0 when it has
 * none, -1 for one of the 44.1 kHz family. */
static inline int
truehd_mat_major_sync (const uint8_t * data, uint32_t size)
{
  if (size < 10 || data[4] != 0xf8 || data[5] != 0x72 || data[6] != 0x6f || data[7] != 0xba)
    return 0;
  return data[8] & 0x80 ? -1 : 40 << (data[8] >> 4 & 3);
}

static inline uint32_t
truehd_mat_bits (const uint8_t * data, uint32_t size, uint32_t * bit, int count, int *ok)
{
  uint32_t value = 0;
  if (*bit + count > size * 8)
    *ok = 0;
  for (; *ok && count > 0; count--, ++*bit)
    value = value << 1 | (data[*bit >> 3] >> (7 - (*bit & 7)) & 1);
  return value;
}

/* The output timing in the first substream's restart header, or -1. */
static inline int
truehd_mat_output_timing (const uint8_t * data, uint32_t size)
{
  const uint8_t *h = data + 4;
  uint32_t header = 28, bit, i, substreams;
  int ok = 1;

  if (size < 4 + 27)
    return -1;
  if (h[25] & 1)
    header += 2 + (h[26] >> 4) * 2;
  if (4 + header > size)
    return -1;
  substreams = h[16] >> 4;
  bit = (4 + header) * 8;
  for (i = 0; i < substreams; i++) {
    int extra = truehd_mat_bits (data, size, &bit, 16, &ok) >> 15;
    if (extra)
      truehd_mat_bits (data, size, &bit, 16, &ok);
  }
  /* block header, restart header, sync word (its last bit is the noise type) */
  if (!substreams || truehd_mat_bits (data, size, &bit, 1, &ok) != 1
      || truehd_mat_bits (data, size, &bit, 1, &ok) != 1
      || truehd_mat_bits (data, size, &bit, 13, &ok) != 0x31ea >> 1)
    return -1;
  truehd_mat_bits (data, size, &bit, 1, &ok);
  i = truehd_mat_bits (data, size, &bit, 16, &ok);
  return ok ? (int) i : -1;
}

/* Adds one access unit. Units before the first major sync are skipped: no
 * decoder can start on them. Returns what @out returned last, or 0. */
static inline int
truehd_mat_add (TruehdMat * m, const uint8_t * unit, uint32_t size, uint64_t pts,
    TruehdMatOut out, void *user)
{
  int samples = truehd_mat_major_sync (unit, size), total = size, left = size;
  int padding = 0, jump = 0, timing, code, ret = 0;
  uint16_t in_time = unit[2] << 8 | unit[3];

  if (samples > 0) {
    m->samples = samples;
    m->synced = 1;
  }
  if (!m->synced)
    return 0;

  m->out_time += m->samples;
  timing = samples > 0 ? truehd_mat_output_timing (unit, size) : -1;
  if (timing >= 0) {
    if (m->out_time_ok && timing != m->out_time) {
      /* The stream was joined here (seamless branching): FFmpeg pads by how
       * much the lead of the output over the input shrank. */
      int lead = (int16_t) (timing - m->samples - in_time);

      jump = 1;
      padding = (m->lead - lead) * (TRUEHD_MAT_UNIT / m->samples);
      if (m->prev_size)
        padding += TRUEHD_MAT_UNIT - m->prev_size;
    }
    m->out_time = timing;
    m->out_time_ok = 1;
  }
  if (m->prev_size && !jump)
    padding = (uint16_t) (in_time - m->in_time) * TRUEHD_MAT_UNIT / m->samples - m->prev_size;
  padding -= m->owed;
  m->owed = 0;
  if (padding > TRUEHD_MAT_SIZE * 2)
    padding %= 64;
  if (padding < 0) {
    m->owed = -padding <= 2 * TRUEHD_MAT_UNIT ? -padding : -padding % 64;
    padding = 0;
  }
  if (m->out_time_ok)
    m->lead = (int16_t) (m->out_time - m->samples - in_time);

  for (code = 0; m->filled > truehd_mat_codes[code].pos; code++)
    ;
  while (padding || left || m->filled == truehd_mat_codes[code].pos) {
    uint32_t n;

    if (m->filled == truehd_mat_codes[code].pos) {
      int rest = truehd_mat_codes[code].len;

      memcpy (m->frame + m->filled, truehd_mat_codes[code].code, rest);
      m->filled += rest;
      if (++code == 3) {
        code = 0;
        ret = out (user, m->frame, m->pts);
        m->filled = 0;
        m->pts = TRUEHD_MAT_NO_PTS;
        if (ret < 0)
          return ret;
        rest += TRUEHD_MAT_PERIOD - TRUEHD_MAT_SIZE;
      }
      /* A code is padding when some is due, otherwise part of the unit. */
      n = padding < rest ? padding : rest;
      padding -= n;
      total += rest - n;
    }
    if (padding) {
      n = truehd_mat_codes[code].pos - m->filled;
      if ((int) n > padding)
        n = padding;
      memset (m->frame + m->filled, 0, n);
      m->filled += n;
      padding -= n;
      if (padding)
        continue;
    }
    if (left) {
      n = truehd_mat_codes[code].pos - m->filled;
      if (left == (int) size && n < TRUEHD_MAT_ROOM) {
        memset (m->frame + m->filled, 0, n);
        m->filled += n;
        m->owed += n;
        continue;
      }
      if ((int) n > left)
        n = left;
      if (left == (int) size && m->pts == TRUEHD_MAT_NO_PTS && n)
        m->pts = pts;
      memcpy (m->frame + m->filled, unit + size - left, n);
      m->filled += n;
      left -= n;
    }
  }
  m->prev_size = total;
  m->in_time = in_time;
  return ret;
}
#endif
