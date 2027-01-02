/* SPDX-License-Identifier: LGPL-2.1-or-later
 * hi10pic.h -- a 9 or 10-bit 4:2:0 picture to the 8-bit NV12 that LG's screen side takes.
 *
 * Dropping the low bits would bring back the banding that these films are 10 bit for, so they
 * are dithered: each square of two by two pixels gets the four (two at 9 bit) possible steps.
 */
#ifndef HI10PIC_H
#define HI10PIC_H

#include <arm_neon.h>
#include <stddef.h>
#include <stdint.h>

/* What is added before the low bits go, for an even and an odd row. */
static inline uint16x8_t
hi10_dither (unsigned row, unsigned extra_bits)
{
  static const uint16_t steps[2][2][8] = {
    { { 0, 1, 0, 1, 0, 1, 0, 1 }, { 1, 0, 1, 0, 1, 0, 1, 0 } },
    { { 0, 2, 0, 2, 0, 2, 0, 2 }, { 3, 1, 3, 1, 3, 1, 3, 1 } },
  };

  return vld1q_u16 (steps[extra_bits - 1][row & 1]);
}

static inline uint8x8_t
hi10_narrow (const uint16_t * src, uint16x8_t dither, int16x8_t shift)
{
  return vqmovn_u16 (vshlq_u16 (vaddq_u16 (vld1q_u16 (src), dither), shift));
}

/* Strides are in bytes. Rows are written in whole blocks of 16 pixels: the picture's stride has
 * to be a multiple of 16, and the decoder's rows are padded. */
static inline void
hi10_to_nv12 (uint8_t * dst_y, uint8_t * dst_c, size_t dst_stride,
    const uint8_t * const src[3], const int src_stride[3], int width, int height, unsigned bits)
{
  int16x8_t shift = vdupq_n_s16 (-(int) (bits - 8));

  for (int y = 0; y < height; y++) {
    const uint16_t *s = (const uint16_t *) (src[0] + (ptrdiff_t) y * src_stride[0]);
    uint16x8_t d = hi10_dither (y, bits - 8);

    for (int x = 0; x < width; x += 16)
      vst1q_u8 (dst_y + y * dst_stride + x,
          vcombine_u8 (hi10_narrow (s + x, d, shift), hi10_narrow (s + x + 8, d, shift)));
  }
  for (int y = 0; y < (height + 1) / 2; y++) {
    const uint16_t *u = (const uint16_t *) (src[1] + (ptrdiff_t) y * src_stride[1]);
    const uint16_t *v = (const uint16_t *) (src[2] + (ptrdiff_t) y * src_stride[2]);
    uint16x8_t d = hi10_dither (y, bits - 8);

    for (int x = 0; x < (width + 1) / 2; x += 8) {
      uint8x8x2_t c = { { hi10_narrow (u + x, d, shift), hi10_narrow (v + x, d, shift) } };

      vst2_u8 (dst_c + y * dst_stride + 2 * x, c);
    }
  }
}

#endif
