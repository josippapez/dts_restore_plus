/*
 * 10-bit H.264 pixel functions in NEON intrinsics, for 32-bit and 64-bit ARM.
 *
 * FFmpeg has none for 32-bit ARM and only some for 64-bit. Each one gives the
 * same pictures as the C code in h264dsp_template.c, h264idct_template.c,
 * h264qpel_template.c and h264chroma_template.c (tests/checkasm).
 *
 * This file is part of FFmpeg.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */
#include <arm_neon.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "libavutil/attributes.h"
#include "h264_parse.h"
#include "h264hi10_neon.h"

#define PIXEL_MAX 1023
#define INLINE static av_always_inline

INLINE uint16x8_t clip_pixel(int16x8_t v)
{
    return vreinterpretq_u16_s16(vminq_s16(vmaxq_s16(v, vdupq_n_s16(0)), vdupq_n_s16(PIXEL_MAX)));
}

/* ------------------------------------------------------------ transforms */

INLINE void transpose4(int32x4_t r[4])
{
    int32x4x2_t a = vtrnq_s32(r[0], r[1]), b = vtrnq_s32(r[2], r[3]);

    r[0] = vcombine_s32(vget_low_s32(a.val[0]), vget_low_s32(b.val[0]));
    r[1] = vcombine_s32(vget_low_s32(a.val[1]), vget_low_s32(b.val[1]));
    r[2] = vcombine_s32(vget_high_s32(a.val[0]), vget_high_s32(b.val[0]));
    r[3] = vcombine_s32(vget_high_s32(a.val[1]), vget_high_s32(b.val[1]));
}

INLINE void idct4_1d(int32x4_t r[4])
{
    int32x4_t z0 = vaddq_s32(r[0], r[2]);
    int32x4_t z1 = vsubq_s32(r[0], r[2]);
    int32x4_t z2 = vsubq_s32(vshrq_n_s32(r[1], 1), r[3]);
    int32x4_t z3 = vsraq_n_s32(r[1], r[3], 1);

    r[0] = vaddq_s32(z0, z3);
    r[1] = vaddq_s32(z1, z2);
    r[2] = vsubq_s32(z1, z2);
    r[3] = vsubq_s32(z0, z3);
}

static void idct_add(uint8_t *dst, int16_t *_block, int stride)
{
    int32_t *block = (int32_t *)_block;
    int32x4_t r[4];
    int i;

    block[0] += 32;
    for (i = 0; i < 4; i++) {
        r[i] = vld1q_s32(block + 4 * i);
        vst1q_s32(block + 4 * i, vdupq_n_s32(0));
    }
    idct4_1d(r);
    transpose4(r);
    idct4_1d(r);
    for (i = 0; i < 4; i += 2) {
        uint16_t *d0 = (uint16_t *)(dst + i * stride);
        uint16_t *d1 = (uint16_t *)(dst + (i + 1) * stride);
        int16x8_t res = vcombine_s16(vqmovn_s32(vshrq_n_s32(r[i], 6)),
                                     vqmovn_s32(vshrq_n_s32(r[i + 1], 6)));
        uint16x8_t p = vcombine_u16(vld1_u16(d0), vld1_u16(d1));

        p = clip_pixel(vqaddq_s16(vreinterpretq_s16_u16(p), res));
        vst1_u16(d0, vget_low_u16(p));
        vst1_u16(d1, vget_high_u16(p));
    }
}

INLINE void idct8_1d(int32x4_t r[8])
{
    int32x4_t a0 = vaddq_s32(r[0], r[4]);
    int32x4_t a2 = vsubq_s32(r[0], r[4]);
    int32x4_t a4 = vsubq_s32(vshrq_n_s32(r[2], 1), r[6]);
    int32x4_t a6 = vsraq_n_s32(r[2], r[6], 1);
    int32x4_t b0 = vaddq_s32(a0, a6);
    int32x4_t b2 = vaddq_s32(a2, a4);
    int32x4_t b4 = vsubq_s32(a2, a4);
    int32x4_t b6 = vsubq_s32(a0, a6);
    int32x4_t a1 = vsubq_s32(vsubq_s32(r[5], r[3]), vsraq_n_s32(r[7], r[7], 1));
    int32x4_t a3 = vsubq_s32(vaddq_s32(r[1], r[7]), vsraq_n_s32(r[3], r[3], 1));
    int32x4_t a5 = vaddq_s32(vsubq_s32(r[7], r[1]), vsraq_n_s32(r[5], r[5], 1));
    int32x4_t a7 = vaddq_s32(vaddq_s32(r[3], r[5]), vsraq_n_s32(r[1], r[1], 1));
    int32x4_t b1 = vsraq_n_s32(a1, a7, 2);
    int32x4_t b3 = vsraq_n_s32(a3, a5, 2);
    int32x4_t b5 = vsubq_s32(vshrq_n_s32(a3, 2), a5);
    int32x4_t b7 = vsubq_s32(a7, vshrq_n_s32(a1, 2));

    r[0] = vaddq_s32(b0, b7);
    r[7] = vsubq_s32(b0, b7);
    r[1] = vaddq_s32(b2, b5);
    r[6] = vsubq_s32(b2, b5);
    r[2] = vaddq_s32(b4, b3);
    r[5] = vsubq_s32(b4, b3);
    r[3] = vaddq_s32(b6, b1);
    r[4] = vsubq_s32(b6, b1);
}

static void idct8_add(uint8_t *dst, int16_t *_block, int stride)
{
    int32_t *block = (int32_t *)_block;
    int32x4_t l[8], h[8], t;
    int i;

    block[0] += 32;
    for (i = 0; i < 8; i++) {           /* l: columns 0 to 3, h: 4 to 7 */
        l[i] = vld1q_s32(block + 8 * i);
        h[i] = vld1q_s32(block + 8 * i + 4);
        vst1q_s32(block + 8 * i, vdupq_n_s32(0));
        vst1q_s32(block + 8 * i + 4, vdupq_n_s32(0));
    }
    idct8_1d(l);
    idct8_1d(h);
    transpose4(l);
    transpose4(l + 4);
    transpose4(h);
    transpose4(h + 4);
    for (i = 0; i < 4; i++) {
        t = l[4 + i];
        l[4 + i] = h[i];
        h[i] = t;
    }
    idct8_1d(l);
    idct8_1d(h);
    for (i = 0; i < 8; i++) {
        uint16_t *d = (uint16_t *)(dst + i * stride);
        int16x8_t res = vcombine_s16(vqmovn_s32(vshrq_n_s32(l[i], 6)),
                                     vqmovn_s32(vshrq_n_s32(h[i], 6)));

        vst1q_u16(d, clip_pixel(vqaddq_s16(vreinterpretq_s16_u16(vld1q_u16(d)), res)));
    }
}

static void idct_dc_add(uint8_t *dst, int16_t *_block, int stride)
{
    int32_t *block = (int32_t *)_block;
    int16x4_t dc = vqmovn_s32(vdupq_n_s32((block[0] + 32) >> 6));
    int i;

    block[0] = 0;
    for (i = 0; i < 4; i++) {
        uint16_t *d = (uint16_t *)(dst + i * stride);
        int16x4_t v = vqadd_s16(vreinterpret_s16_u16(vld1_u16(d)), dc);

        v = vmin_s16(vmax_s16(v, vdup_n_s16(0)), vdup_n_s16(PIXEL_MAX));
        vst1_u16(d, vreinterpret_u16_s16(v));
    }
}

static void idct8_dc_add(uint8_t *dst, int16_t *_block, int stride)
{
    int32_t *block = (int32_t *)_block;
    int16x4_t dc4 = vqmovn_s32(vdupq_n_s32((block[0] + 32) >> 6));
    int16x8_t dc = vcombine_s16(dc4, dc4);
    int i;

    block[0] = 0;
    for (i = 0; i < 8; i++) {
        uint16_t *d = (uint16_t *)(dst + i * stride);

        vst1q_u16(d, clip_pixel(vqaddq_s16(vreinterpretq_s16_u16(vld1q_u16(d)), dc)));
    }
}

/* Coefficients of block i: 16 int32_t each, seen through the int16_t pointer. */
#define BLOCK(i) (block + (i) * 32)
#define DC(i) (*(int32_t *)BLOCK(i))

static void idct_add16(uint8_t *dst, const int *block_offset, int16_t *block, int stride,
                       const uint8_t nnzc[5 * 8])
{
    int i;

    for (i = 0; i < 16; i++) {
        int nnz = nnzc[scan8[i]];

        if (nnz == 1 && DC(i))
            idct_dc_add(dst + block_offset[i], BLOCK(i), stride);
        else if (nnz)
            idct_add(dst + block_offset[i], BLOCK(i), stride);
    }
}

static void idct_add16intra(uint8_t *dst, const int *block_offset, int16_t *block, int stride,
                            const uint8_t nnzc[5 * 8])
{
    int i;

    for (i = 0; i < 16; i++) {
        if (nnzc[scan8[i]])
            idct_add(dst + block_offset[i], BLOCK(i), stride);
        else if (DC(i))
            idct_dc_add(dst + block_offset[i], BLOCK(i), stride);
    }
}

static void idct8_add4(uint8_t *dst, const int *block_offset, int16_t *block, int stride,
                       const uint8_t nnzc[5 * 8])
{
    int i;

    for (i = 0; i < 16; i += 4) {
        int nnz = nnzc[scan8[i]];

        if (nnz == 1 && DC(i))
            idct8_dc_add(dst + block_offset[i], BLOCK(i), stride);
        else if (nnz)
            idct8_add(dst + block_offset[i], BLOCK(i), stride);
    }
}

static void idct_add8(uint8_t **dest, const int *block_offset, int16_t *block, int stride,
                      const uint8_t nnzc[15 * 8])
{
    int i, j;

    for (j = 1; j < 3; j++) {
        for (i = j * 16; i < j * 16 + 4; i++) {
            if (nnzc[scan8[i]])
                idct_add(dest[j - 1] + block_offset[i], BLOCK(i), stride);
            else if (DC(i))
                idct_dc_add(dest[j - 1] + block_offset[i], BLOCK(i), stride);
        }
    }
}

/* ------------------------------------------------------ weighted prediction */

INLINE void weight_pixels(uint8_t *_block, ptrdiff_t stride, int height, int log2_denom,
                          int weight, int offset, int w)
{
    int32x4_t shift = vdupq_n_s32(-log2_denom), off;
    int16x4_t wv = vdup_n_s16(weight);
    int x, y;

    offset = (unsigned)offset << (log2_denom + 2);
    if (log2_denom)
        offset += 1 << (log2_denom - 1);
    off = vdupq_n_s32(offset);
    for (y = 0; y < height; y++, _block += stride) {
        uint16_t *block = (uint16_t *)_block;

        for (x = 0; x < w; x += 4) {
            int32x4_t v = vmlal_s16(off, vreinterpret_s16_u16(vld1_u16(block + x)), wv);

            vst1_u16(block + x, vmin_u16(vqmovun_s32(vshlq_s32(v, shift)), vdup_n_u16(PIXEL_MAX)));
        }
    }
}

INLINE void biweight_pixels(uint8_t *_dst, uint8_t *_src, ptrdiff_t stride, int height,
                            int log2_denom, int weightd, int weights, int offset, int w)
{
    int32x4_t shift = vdupq_n_s32(-(log2_denom + 1)), off;
    int16x4_t wd = vdup_n_s16(weightd), ws = vdup_n_s16(weights);
    int x, y;

    offset = (unsigned)offset << 2;
    offset = (unsigned)((offset + 1) | 1) << log2_denom;
    off = vdupq_n_s32(offset);
    for (y = 0; y < height; y++, _dst += stride, _src += stride) {
        uint16_t *dst = (uint16_t *)_dst, *src = (uint16_t *)_src;

        for (x = 0; x < w; x += 4) {
            int32x4_t v = vmlal_s16(off, vreinterpret_s16_u16(vld1_u16(src + x)), ws);

            v = vmlal_s16(v, vreinterpret_s16_u16(vld1_u16(dst + x)), wd);
            vst1_u16(dst + x, vmin_u16(vqmovun_s32(vshlq_s32(v, shift)), vdup_n_u16(PIXEL_MAX)));
        }
    }
}

#define WEIGHT(W)                                                                              \
static void weight_ ## W(uint8_t *block, ptrdiff_t stride, int height, int log2_denom,         \
                         int weight, int offset)                                               \
{                                                                                              \
    weight_pixels(block, stride, height, log2_denom, weight, offset, W);                       \
}                                                                                              \
static void biweight_ ## W(uint8_t *dst, uint8_t *src, ptrdiff_t stride, int height,           \
                           int log2_denom, int weightd, int weights, int offset)               \
{                                                                                              \
    biweight_pixels(dst, src, stride, height, log2_denom, weightd, weights, offset, W);        \
}
WEIGHT(16)
WEIGHT(8)
WEIGHT(4)

/* ------------------------------------------------------------- deblocking */

INLINE int any_set(uint16x8_t m)
{
    uint32x2_t t = vreinterpret_u32_u16(vorr_u16(vget_low_u16(m), vget_high_u16(m)));

    return (vget_lane_u32(t, 0) | vget_lane_u32(t, 1)) != 0;
}

INLINE uint16x8_t edge_mask(uint16x8_t p1, uint16x8_t p0, uint16x8_t q0, uint16x8_t q1,
                            uint16x8_t alpha, uint16x8_t beta)
{
    return vandq_u16(vcltq_u16(vabdq_u16(p0, q0), alpha),
                     vandq_u16(vcltq_u16(vabdq_u16(p1, p0), beta),
                               vcltq_u16(vabdq_u16(q1, q0), beta)));
}

/* p0 and q0 with their step limited to tc. */
INLINE void edge_step(uint16x8_t p1, uint16x8_t *p0, uint16x8_t *q0, uint16x8_t q1,
                      int16x8_t tc, uint16x8_t mask)
{
    int16x8_t sp0 = vreinterpretq_s16_u16(*p0), sq0 = vreinterpretq_s16_u16(*q0);
    int16x8_t d = vaddq_s16(vshlq_n_s16(vsubq_s16(sq0, sp0), 2),
                            vreinterpretq_s16_u16(vsubq_u16(p1, q1)));

    d = vminq_s16(vmaxq_s16(vrshrq_n_s16(d, 3), vnegq_s16(tc)), tc);
    *p0 = vbslq_u16(mask, clip_pixel(vaddq_s16(sp0, d)), *p0);
    *q0 = vbslq_u16(mask, clip_pixel(vsubq_s16(sq0, d)), *q0);
}

/* v[0] to v[5] are p2, p1, p0, q0, q1, q2. tc0 has the edge's own limit, negative for none. */
INLINE int luma_edge(uint16x8_t v[6], uint16x8_t alpha, uint16x8_t beta, int16x8_t tc0)
{
    uint16x8_t p2 = v[0], p1 = v[1], p0 = v[2], q0 = v[3], q1 = v[4], q2 = v[5];
    uint16x8_t mask = vandq_u16(edge_mask(p1, p0, q0, q1, alpha, beta),
                                vcgeq_s16(tc0, vdupq_n_s16(0)));
    uint16x8_t ap, aq, avg;
    int16x8_t sp1, sq1, tc;

    if (!any_set(mask))
        return 0;
    ap = vandq_u16(vcltq_u16(vabdq_u16(p2, p0), beta), mask);
    aq = vandq_u16(vcltq_u16(vabdq_u16(q2, q0), beta), mask);
    avg = vrhaddq_u16(p0, q0);
    sp1 = vreinterpretq_s16_u16(p1);
    sq1 = vreinterpretq_s16_u16(q1);
    v[1] = vbslq_u16(ap, vreinterpretq_u16_s16(
                     vminq_s16(vmaxq_s16(vreinterpretq_s16_u16(vhaddq_u16(p2, avg)),
                                         vsubq_s16(sp1, tc0)), vaddq_s16(sp1, tc0))), p1);
    v[4] = vbslq_u16(aq, vreinterpretq_u16_s16(
                     vminq_s16(vmaxq_s16(vreinterpretq_s16_u16(vhaddq_u16(q2, avg)),
                                         vsubq_s16(sq1, tc0)), vaddq_s16(sq1, tc0))), q1);
    tc = vsubq_s16(tc0, vreinterpretq_s16_u16(ap));         /* a set mask is -1 */
    tc = vsubq_s16(tc, vreinterpretq_s16_u16(aq));
    edge_step(p1, &v[2], &v[3], q1, tc, mask);
    return 1;
}

/* v[0] to v[7] are p3 to p0 and q0 to q3. */
INLINE int luma_edge_intra(uint16x8_t v[8], uint16x8_t alpha, uint16x8_t beta)
{
    uint16x8_t p3 = v[0], p2 = v[1], p1 = v[2], p0 = v[3];
    uint16x8_t q0 = v[4], q1 = v[5], q2 = v[6], q3 = v[7];
    uint16x8_t mask = edge_mask(p1, p0, q0, q1, alpha, beta);
    uint16x8_t near, ap, aq, sum, t;

    if (!any_set(mask))
        return 0;
    near = vcltq_u16(vabdq_u16(p0, q0), vaddq_u16(vshrq_n_u16(alpha, 2), vdupq_n_u16(2)));
    near = vandq_u16(near, mask);
    ap = vandq_u16(near, vcltq_u16(vabdq_u16(p2, p0), beta));
    aq = vandq_u16(near, vcltq_u16(vabdq_u16(q2, q0), beta));

    t = vrshrq_n_u16(vaddq_u16(vaddq_u16(p1, p1), vaddq_u16(p0, q1)), 2);
    sum = vaddq_u16(vaddq_u16(p1, p0), q0);                 /* p1 + p0 + q0 */
    v[3] = vbslq_u16(ap, vrshrq_n_u16(vaddq_u16(vaddq_u16(p2, q1), vaddq_u16(sum, sum)), 3),
                     vbslq_u16(mask, t, p0));
    v[2] = vbslq_u16(ap, vrshrq_n_u16(vaddq_u16(p2, sum), 2), p1);
    v[1] = vbslq_u16(ap, vrshrq_n_u16(vaddq_u16(vshlq_n_u16(vaddq_u16(p3, p2), 1),
                                                vaddq_u16(p2, sum)), 3), p2);

    t = vrshrq_n_u16(vaddq_u16(vaddq_u16(q1, q1), vaddq_u16(q0, p1)), 2);
    sum = vaddq_u16(vaddq_u16(q1, q0), p0);
    v[4] = vbslq_u16(aq, vrshrq_n_u16(vaddq_u16(vaddq_u16(q2, p1), vaddq_u16(sum, sum)), 3),
                     vbslq_u16(mask, t, q0));
    v[5] = vbslq_u16(aq, vrshrq_n_u16(vaddq_u16(q2, sum), 2), q1);
    v[6] = vbslq_u16(aq, vrshrq_n_u16(vaddq_u16(vshlq_n_u16(vaddq_u16(q3, q2), 1),
                                                vaddq_u16(q2, sum)), 3), q2);
    return 1;
}

INLINE void transpose8(uint16x8_t r[8])
{
    uint16x8x2_t a = vtrnq_u16(r[0], r[1]), b = vtrnq_u16(r[2], r[3]);
    uint16x8x2_t c = vtrnq_u16(r[4], r[5]), d = vtrnq_u16(r[6], r[7]);
    uint32x4x2_t e = vtrnq_u32(vreinterpretq_u32_u16(a.val[0]), vreinterpretq_u32_u16(b.val[0]));
    uint32x4x2_t f = vtrnq_u32(vreinterpretq_u32_u16(a.val[1]), vreinterpretq_u32_u16(b.val[1]));
    uint32x4x2_t g = vtrnq_u32(vreinterpretq_u32_u16(c.val[0]), vreinterpretq_u32_u16(d.val[0]));
    uint32x4x2_t h = vtrnq_u32(vreinterpretq_u32_u16(c.val[1]), vreinterpretq_u32_u16(d.val[1]));

#define LOW(x, y)  vreinterpretq_u16_u32(vcombine_u32(vget_low_u32(x), vget_low_u32(y)))
#define HIGH(x, y) vreinterpretq_u16_u32(vcombine_u32(vget_high_u32(x), vget_high_u32(y)))
    r[0] = LOW(e.val[0], g.val[0]);
    r[1] = LOW(f.val[0], h.val[0]);
    r[2] = LOW(e.val[1], g.val[1]);
    r[3] = LOW(f.val[1], h.val[1]);
    r[4] = HIGH(e.val[0], g.val[0]);
    r[5] = HIGH(f.val[0], h.val[0]);
    r[6] = HIGH(e.val[1], g.val[1]);
    r[7] = HIGH(f.val[1], h.val[1]);
#undef LOW
#undef HIGH
}

#define ROW(p, n) ((uint16_t *)((p) + (n) * stride))

/* The limits of two neighbouring groups of four pixels. */
INLINE int16x8_t luma_tc(const int8_t *tc0)
{
    return vcombine_s16(vdup_n_s16(tc0[0] * 4), vdup_n_s16(tc0[1] * 4));
}

static void v_loop_filter_luma(uint8_t *pix, ptrdiff_t stride, int alpha, int beta, int8_t *tc0)
{
    uint16x8_t a = vdupq_n_u16(alpha << 2), b = vdupq_n_u16(beta << 2), v[6];
    int x, i;

    for (x = 0; x < 2; x++, pix += 16, tc0 += 2) {
        if ((tc0[0] & tc0[1]) < 0)
            continue;
        for (i = 0; i < 6; i++)
            v[i] = vld1q_u16(ROW(pix, i - 3));
        if (luma_edge(v, a, b, luma_tc(tc0)))
            for (i = 1; i < 5; i++)
                vst1q_u16(ROW(pix, i - 3), v[i]);
    }
}

#define STORE4(n, l, half) vst4_lane_u16(ROW(pix, n) - 2, half, l)
static void h_loop_filter_luma(uint8_t *pix, ptrdiff_t stride, int alpha, int beta, int8_t *tc0)
{
    uint16x8_t a = vdupq_n_u16(alpha << 2), b = vdupq_n_u16(beta << 2), v[8];
    int y, i;

    for (y = 0; y < 2; y++, pix += 8 * stride, tc0 += 2) {
        if ((tc0[0] & tc0[1]) < 0)
            continue;
        for (i = 0; i < 8; i++)
            v[i] = vld1q_u16(ROW(pix, i) - 4);
        transpose8(v);
        if (luma_edge(v + 1, a, b, luma_tc(tc0))) {
            uint16x4x4_t l, h;

            for (i = 0; i < 4; i++) {
                l.val[i] = vget_low_u16(v[2 + i]);
                h.val[i] = vget_high_u16(v[2 + i]);
            }
            STORE4(0, 0, l); STORE4(1, 1, l); STORE4(2, 2, l); STORE4(3, 3, l);
            STORE4(4, 0, h); STORE4(5, 1, h); STORE4(6, 2, h); STORE4(7, 3, h);
        }
    }
}

static void v_loop_filter_luma_intra(uint8_t *pix, ptrdiff_t stride, int alpha, int beta)
{
    uint16x8_t a = vdupq_n_u16(alpha << 2), b = vdupq_n_u16(beta << 2), v[8];
    int x, i;

    for (x = 0; x < 2; x++, pix += 16) {
        for (i = 0; i < 8; i++)
            v[i] = vld1q_u16(ROW(pix, i - 4));
        if (luma_edge_intra(v, a, b))
            for (i = 1; i < 7; i++)
                vst1q_u16(ROW(pix, i - 4), v[i]);
    }
}

static void h_loop_filter_luma_intra(uint8_t *pix, ptrdiff_t stride, int alpha, int beta)
{
    uint16x8_t a = vdupq_n_u16(alpha << 2), b = vdupq_n_u16(beta << 2), v[8];
    int y, i;

    for (y = 0; y < 2; y++, pix += 8 * stride) {
        for (i = 0; i < 8; i++)
            v[i] = vld1q_u16(ROW(pix, i) - 4);
        transpose8(v);
        if (luma_edge_intra(v, a, b)) {
            transpose8(v);
            for (i = 0; i < 8; i++)
                vst1q_u16(ROW(pix, i) - 4, v[i]);
        }
    }
}

/* v[0] to v[3] are p1, p0, q0, q1. Without tc0 it is the strong filter. */
INLINE int chroma_edge(uint16x8_t v[4], int alpha, int beta, const int8_t *tc0)
{
    uint16x8_t mask = edge_mask(v[0], v[1], v[2], v[3],
                                vdupq_n_u16(alpha << 2), vdupq_n_u16(beta << 2));

    if (tc0) {
        int16x4x2_t two;
        int16x4_t one;
        int16x8_t tc;
        int32_t four;

        memcpy(&four, tc0, 4);
        one = vget_low_s16(vmovl_s8(vreinterpret_s8_s32(vdup_n_s32(four))));
        two = vzip_s16(one, one);
        tc = vcombine_s16(two.val[0], two.val[1]);
        tc = vsubq_s16(vshlq_n_s16(tc, 2), vdupq_n_s16(3));         /* (tc0 - 1) * 4 + 1 */
        mask = vandq_u16(mask, vcgtq_s16(tc, vdupq_n_s16(0)));
        if (!any_set(mask))
            return 0;
        edge_step(v[0], &v[1], &v[2], v[3], tc, mask);
    } else {
        uint16x8_t p, q;

        if (!any_set(mask))
            return 0;
        p = vrshrq_n_u16(vaddq_u16(vaddq_u16(v[0], v[0]), vaddq_u16(v[1], v[3])), 2);
        q = vrshrq_n_u16(vaddq_u16(vaddq_u16(v[3], v[3]), vaddq_u16(v[2], v[0])), 2);
        v[1] = vbslq_u16(mask, p, v[1]);
        v[2] = vbslq_u16(mask, q, v[2]);
    }
    return 1;
}

INLINE void v_chroma(uint8_t *pix, ptrdiff_t stride, int alpha, int beta, const int8_t *tc0)
{
    uint16x8_t v[4];
    int i;

    for (i = 0; i < 4; i++)
        v[i] = vld1q_u16(ROW(pix, i - 2));
    if (chroma_edge(v, alpha, beta, tc0)) {
        vst1q_u16(ROW(pix, -1), v[1]);
        vst1q_u16(ROW(pix, 0), v[2]);
    }
}

#define LOAD4(n, lane, half) half = vld4_lane_u16(ROW(pix, n) - 2, half, lane)
#define STORE2(n, l, half) vst2_lane_u16(ROW(pix, n) - 1, half, l)
INLINE void h_chroma(uint8_t *pix, ptrdiff_t stride, int alpha, int beta, const int8_t *tc0)
{
    uint16x4x4_t l = { { vdup_n_u16(0), vdup_n_u16(0), vdup_n_u16(0), vdup_n_u16(0) } }, h = l;
    uint16x8_t v[4];
    int i;

    LOAD4(0, 0, l); LOAD4(1, 1, l); LOAD4(2, 2, l); LOAD4(3, 3, l);
    LOAD4(4, 0, h); LOAD4(5, 1, h); LOAD4(6, 2, h); LOAD4(7, 3, h);
    for (i = 0; i < 4; i++)
        v[i] = vcombine_u16(l.val[i], h.val[i]);
    if (chroma_edge(v, alpha, beta, tc0)) {
        uint16x4x2_t a = { { vget_low_u16(v[1]), vget_low_u16(v[2]) } };
        uint16x4x2_t b = { { vget_high_u16(v[1]), vget_high_u16(v[2]) } };

        STORE2(0, 0, a); STORE2(1, 1, a); STORE2(2, 2, a); STORE2(3, 3, a);
        STORE2(4, 0, b); STORE2(5, 1, b); STORE2(6, 2, b); STORE2(7, 3, b);
    }
}

static void v_loop_filter_chroma(uint8_t *pix, ptrdiff_t stride, int alpha, int beta, int8_t *tc0)
{
    v_chroma(pix, stride, alpha, beta, tc0);
}

static void h_loop_filter_chroma(uint8_t *pix, ptrdiff_t stride, int alpha, int beta, int8_t *tc0)
{
    h_chroma(pix, stride, alpha, beta, tc0);
}

static void v_loop_filter_chroma_intra(uint8_t *pix, ptrdiff_t stride, int alpha, int beta)
{
    v_chroma(pix, stride, alpha, beta, NULL);
}

static void h_loop_filter_chroma_intra(uint8_t *pix, ptrdiff_t stride, int alpha, int beta)
{
    h_chroma(pix, stride, alpha, beta, NULL);
}

/* ------------------------------------------------- motion compensation, luma */

/* a - 5b + 20c, rounded and clipped. a + 20c fits in 16 bits without a sign, and what would be
 * below 0 is clipped to 0 afterwards anyway. */
INLINE uint16x8_t lowpass(uint16x8_t s0, uint16x8_t s1, uint16x8_t s2, uint16x8_t s3,
                          uint16x8_t s4, uint16x8_t s5)
{
    uint16x8_t v = vmlaq_n_u16(vaddq_u16(s0, s5), vaddq_u16(s2, s3), 20);

    v = vqsubq_u16(v, vmulq_n_u16(vaddq_u16(s1, s4), 5));
    return vminq_u16(vrshrq_n_u16(v, 5), vdupq_n_u16(PIXEL_MAX));
}

/* The same without rounding, moved down so that it fits in 16 bits with a sign. */
#define HV_BIAS (10 * PIXEL_MAX)
INLINE int16x8_t lowpass_raw(uint16x8_t s0, uint16x8_t s1, uint16x8_t s2, uint16x8_t s3,
                             uint16x8_t s4, uint16x8_t s5)
{
    uint16x8_t v = vmlaq_n_u16(vaddq_u16(s0, s5), vaddq_u16(s2, s3), 20);

    v = vmlsq_n_u16(v, vaddq_u16(s1, s4), 5);
    return vreinterpretq_s16_u16(vsubq_u16(v, vdupq_n_u16(HV_BIAS)));
}

INLINE uint16x4_t lowpass_hv(int16x4_t s0, int16x4_t s1, int16x4_t s2, int16x4_t s3,
                             int16x4_t s4, int16x4_t s5)
{
    int32x4_t v = vaddq_s32(vdupq_n_s32(32 * HV_BIAS + 512), vaddl_s16(s0, s5));

    v = vmlaq_n_s32(v, vaddl_s16(s2, s3), 20);
    v = vmlsq_n_s32(v, vaddl_s16(s1, s4), 5);
    return vmin_u16(vqshrun_n_s32(v, 10), vdup_n_u16(PIXEL_MAX));
}

/* The six pixels around each of eight, out of s and the eight behind it. */
#define TAPS(s, n) (s), vextq_u16(s, n, 1), vextq_u16(s, n, 2), vextq_u16(s, n, 3), \
                   vextq_u16(s, n, 4), vextq_u16(s, n, 5)
#define P(p, n) ((const uint16_t *)((p) + (n) * stride))

enum { PUT, AVG };
INLINE void store8(uint16_t *d, uint16x8_t v, int op)
{
    vst1q_u16(d, op == AVG ? vrhaddq_u16(vld1q_u16(d), v) : v);
}

/* Horizontal half pel, in tmp[w * w]. */
INLINE void half_h(uint16_t *tmp, const uint8_t *src, ptrdiff_t stride, int w)
{
    int x, y;

    for (y = 0; y < w; y++, src += stride) {
        for (x = 0; x < w; x += 8) {
            uint16x8_t s = vld1q_u16(P(src, 0) + x - 2), n = vld1q_u16(P(src, 0) + x + 6);

            vst1q_u16(tmp + y * w + x, lowpass(TAPS(s, n)));
        }
    }
}

INLINE void half_v(uint16_t *tmp, const uint8_t *src, ptrdiff_t stride, int w)
{
    int x, y;

    for (x = 0; x < w; x += 8) {
        uint16x8_t s0 = vld1q_u16(P(src, -2) + x), s1 = vld1q_u16(P(src, -1) + x);
        uint16x8_t s2 = vld1q_u16(P(src, 0) + x), s3 = vld1q_u16(P(src, 1) + x);
        uint16x8_t s4 = vld1q_u16(P(src, 2) + x), s5;

        for (y = 0; y < w; y++) {
            s5 = vld1q_u16(P(src, y + 3) + x);
            vst1q_u16(tmp + y * w + x, lowpass(s0, s1, s2, s3, s4, s5));
            s0 = s1; s1 = s2; s2 = s3; s3 = s4; s4 = s5;
        }
    }
}

#define HALF(h) lowpass_hv(vget_ ## h ## _s16(s0), vget_ ## h ## _s16(s1), vget_ ## h ## _s16(s2), \
                           vget_ ## h ## _s16(s3), vget_ ## h ## _s16(s4), vget_ ## h ## _s16(s5))
INLINE void half_hv(uint16_t *tmp, const uint8_t *src, ptrdiff_t stride, int w)
{
    int16_t raw[21 * 8];
    int x, y;

    for (x = 0; x < w; x += 8) {
        int16x8_t s0, s1, s2, s3, s4, s5;

        for (y = 0; y < w + 5; y++) {
            const uint16_t *p = P(src, y - 2) + x;
            uint16x8_t s = vld1q_u16(p - 2), n = vld1q_u16(p + 6);

            vst1q_s16(raw + y * 8, lowpass_raw(TAPS(s, n)));
        }
        s0 = vld1q_s16(raw);
        s1 = vld1q_s16(raw + 8);
        s2 = vld1q_s16(raw + 16);
        s3 = vld1q_s16(raw + 24);
        s4 = vld1q_s16(raw + 32);
        for (y = 0; y < w; y++) {
            s5 = vld1q_s16(raw + (y + 5) * 8);
            vst1q_u16(tmp + y * w + x, vcombine_u16(HALF(low), HALF(high)));
            s0 = s1; s1 = s2; s2 = s3; s3 = s4; s4 = s5;
        }
    }
}

INLINE void out1(uint8_t *dst, ptrdiff_t stride, const uint16_t *a, int w, int op)
{
    int x, y;

    for (y = 0; y < w; y++, dst += stride)
        for (x = 0; x < w; x += 8)
            store8((uint16_t *)dst + x, vld1q_u16(a + y * w + x), op);
}

/* The mean of two half pel blocks. */
INLINE void out2(uint8_t *dst, ptrdiff_t stride, const uint16_t *a, const uint16_t *b, int w, int op)
{
    int x, y;

    for (y = 0; y < w; y++, dst += stride)
        for (x = 0; x < w; x += 8)
            store8((uint16_t *)dst + x,
                   vrhaddq_u16(vld1q_u16(a + y * w + x), vld1q_u16(b + y * w + x)), op);
}

/* The mean of a half pel block and whole pixels. */
INLINE void out_src(uint8_t *dst, ptrdiff_t stride, const uint16_t *a, const uint8_t *src, int w, int op)
{
    int x, y;

    for (y = 0; y < w; y++, dst += stride, src += stride)
        for (x = 0; x < w; x += 8)
            store8((uint16_t *)dst + x,
                   vrhaddq_u16(vld1q_u16(a + y * w + x), vld1q_u16(P(src, 0) + x)), op);
}

INLINE void qpel(uint8_t *dst, const uint8_t *src, ptrdiff_t stride, int w, int op, int mx, int my)
{
    uint16_t a[16 * 16], b[16 * 16];
    const uint8_t *right = src + (mx == 3) * 2, *below = src + (my == 3) * stride;
    int x, y;

    if (!mx && !my) {
        for (y = 0; y < w; y++, dst += stride, src += stride)
            for (x = 0; x < w; x += 8)
                store8((uint16_t *)dst + x, vld1q_u16(P(src, 0) + x), op);
    } else if (!my) {
        half_h(a, src, stride, w);
        if (mx == 2)
            out1(dst, stride, a, w, op);
        else
            out_src(dst, stride, a, right, w, op);
    } else if (!mx) {
        half_v(a, src, stride, w);
        if (my == 2)
            out1(dst, stride, a, w, op);
        else
            out_src(dst, stride, a, below, w, op);
    } else if (mx == 2 && my == 2) {
        half_hv(a, src, stride, w);
        out1(dst, stride, a, w, op);
    } else {
        if (mx == 2 || my == 2)
            half_hv(a, src, stride, w);
        else
            half_h(a, below, stride, w);
        if (mx == 2)
            half_h(b, below, stride, w);
        else
            half_v(b, right, stride, w);
        out2(dst, stride, a, b, w, op);
    }
}

#define QPEL(name, op, w, mx, my)                                                              \
static void name ## _qpel ## w ## _mc ## mx ## my(uint8_t *dst, const uint8_t *src,            \
                                                  ptrdiff_t stride)                            \
{                                                                                              \
    qpel(dst, src, stride, w, op, mx, my);                                                     \
}
#define ALL_MC(M, ...)                                                                         \
    M(__VA_ARGS__, 0, 0) M(__VA_ARGS__, 1, 0) M(__VA_ARGS__, 2, 0) M(__VA_ARGS__, 3, 0)         \
    M(__VA_ARGS__, 0, 1) M(__VA_ARGS__, 1, 1) M(__VA_ARGS__, 2, 1) M(__VA_ARGS__, 3, 1)         \
    M(__VA_ARGS__, 0, 2) M(__VA_ARGS__, 1, 2) M(__VA_ARGS__, 2, 2) M(__VA_ARGS__, 3, 2)         \
    M(__VA_ARGS__, 0, 3) M(__VA_ARGS__, 1, 3) M(__VA_ARGS__, 2, 3) M(__VA_ARGS__, 3, 3)
ALL_MC(QPEL, put, PUT, 16)
ALL_MC(QPEL, put, PUT, 8)
ALL_MC(QPEL, avg, AVG, 16)
ALL_MC(QPEL, avg, AVG, 8)

/* ----------------------------------------------- motion compensation, chroma */

INLINE void store4(uint16_t *d, uint16x4_t v, int op)
{
    vst1_u16(d, op == AVG ? vrhadd_u16(vld1_u16(d), v) : v);
}

/* 64 * 1023 and the rounding fit in 16 bits. */
#define CHROMA(name, op, w, vec, q)                                                            \
static void name ## _chroma_mc ## w(uint8_t *dst, const uint8_t *src, ptrdiff_t stride,        \
                                    int h, int x, int y)                                       \
{                                                                                              \
    int a = (8 - x) * (8 - y), b = x * (8 - y), c = (8 - x) * y, d = x * y, i;                  \
                                                                                               \
    if (d) {                                                                                   \
        vec s0 = vld1 ## q ## _u16(P(src, 0)), s1 = vld1 ## q ## _u16(P(src, 0) + 1);           \
                                                                                               \
        for (i = 0; i < h; i++, dst += stride) {                                               \
            vec t0, t1, v;                                                                     \
                                                                                               \
            src += stride;                                                                     \
            t0 = vld1 ## q ## _u16(P(src, 0));                                                  \
            t1 = vld1 ## q ## _u16(P(src, 0) + 1);                                              \
            v = vmla ## q ## _n_u16(vmul ## q ## _n_u16(s0, a), s1, b);                          \
            v = vmla ## q ## _n_u16(vmla ## q ## _n_u16(v, t0, c), t1, d);                       \
            store ## w((uint16_t *)dst, vrshr ## q ## _n_u16(v, 6), op);                         \
            s0 = t0;                                                                           \
            s1 = t1;                                                                           \
        }                                                                                      \
    } else if (b + c) {                                                                        \
        const ptrdiff_t next = c ? stride : 2;                                                 \
                                                                                               \
        for (i = 0; i < h; i++, dst += stride, src += stride) {                                \
            vec v = vmul ## q ## _n_u16(vld1 ## q ## _u16(P(src, 0)), a);                        \
                                                                                               \
            v = vmla ## q ## _n_u16(v, vld1 ## q ## _u16(P(src + next, 0)), b + c);              \
            store ## w((uint16_t *)dst, vrshr ## q ## _n_u16(v, 6), op);                         \
        }                                                                                      \
    } else {                                                                                   \
        for (i = 0; i < h; i++, dst += stride, src += stride)                                  \
            store ## w((uint16_t *)dst, vld1 ## q ## _u16(P(src, 0)), op);                       \
    }                                                                                          \
}
CHROMA(put, PUT, 8, uint16x8_t, q)
CHROMA(put, PUT, 4, uint16x4_t, )
CHROMA(avg, AVG, 8, uint16x8_t, q)
CHROMA(avg, AVG, 4, uint16x4_t, )

/* ------------------------------------------------------------------- tables */

av_cold void ff_h264dsp_init_hi10_neon(H264DSPContext *c, int chroma_format_idc)
{
    c->v_loop_filter_luma         = v_loop_filter_luma;
    c->h_loop_filter_luma         = h_loop_filter_luma;
    c->v_loop_filter_luma_intra   = v_loop_filter_luma_intra;
    c->h_loop_filter_luma_intra   = h_loop_filter_luma_intra;
    c->v_loop_filter_chroma       = v_loop_filter_chroma;
    c->v_loop_filter_chroma_intra = v_loop_filter_chroma_intra;
    c->weight_pixels_tab[0]       = weight_16;
    c->weight_pixels_tab[1]       = weight_8;
    c->weight_pixels_tab[2]       = weight_4;
    c->biweight_pixels_tab[0]     = biweight_16;
    c->biweight_pixels_tab[1]     = biweight_8;
    c->biweight_pixels_tab[2]     = biweight_4;
    c->idct_add                   = idct_add;
    c->idct_dc_add                = idct_dc_add;
    c->idct_add16                 = idct_add16;
    c->idct_add16intra            = idct_add16intra;
    c->idct8_add                  = idct8_add;
    c->idct8_dc_add               = idct8_dc_add;
    c->idct8_add4                 = idct8_add4;
    if (chroma_format_idc <= 1) {
        c->h_loop_filter_chroma       = h_loop_filter_chroma;
        c->h_loop_filter_chroma_intra = h_loop_filter_chroma_intra;
        c->idct_add8                  = idct_add8;
    }
}

av_cold void ff_h264qpel_init_hi10_neon(H264QpelContext *c)
{
#define SET(tab, i, name, w, mx, my) c->tab[i][mx + 4 * my] = name ## _qpel ## w ## _mc ## mx ## my;
    ALL_MC(SET, put_h264_qpel_pixels_tab, 0, put, 16)
    ALL_MC(SET, put_h264_qpel_pixels_tab, 1, put, 8)
    ALL_MC(SET, avg_h264_qpel_pixels_tab, 0, avg, 16)
    ALL_MC(SET, avg_h264_qpel_pixels_tab, 1, avg, 8)
}

av_cold void ff_h264chroma_init_hi10_neon(H264ChromaContext *c)
{
    c->put_h264_chroma_pixels_tab[0] = put_chroma_mc8;
    c->put_h264_chroma_pixels_tab[1] = put_chroma_mc4;
    c->avg_h264_chroma_pixels_tab[0] = avg_chroma_mc8;
    c->avg_h264_chroma_pixels_tab[1] = avg_chroma_mc4;
}
