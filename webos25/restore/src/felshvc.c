/* SPDX-License-Identifier: LGPL-2.1-or-later
 * See felshvc.h. Written from ITU-T H.265 (with annexes F to H), ETSI GS CCM 001
 * and tests on an LG C5; clause and table numbers are those of H.265.
 *
 * The input comes from media files: every read is bounds-checked, counts have
 * limits, and what isn't known to work ends in FELSHVC_UNSUPPORTED.
 */
#include "felshvc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define EL FELSHVC_EL
#define BL FELSHVC_BL

/* A made picture's number is that of its film frame + MADE. The film's own
 * numbers stay as they are, or the scaling of motion vectors (TMVP) drifts. */
#define MADE 1024
#define POC_BITS 16

#define MAX_PPS 20              /* different ones per layer */
#define MADE_PPS 40             /* + layer */
#define GREY_PPS 42             /* of the grey pictures in layer 1 */
#define MAX_REFS 16
#define MAX_HELD 7              /* pictures per layer, without the made one */
#define DISPLAY_BUFFERS 2       /* the picture on the screen and the next one */

/* Picture buffers LG's decoder adds in each layer to the number in the SPS. */
#ifndef SPARE_BUFFERS
#define SPARE_BUFFERS 3         /* webOS 25 */
#endif
#ifndef FELSHVC_WEBOS6
#define FELSHVC_WEBOS6 0
#endif
#define MAX_SUB_LAYERS 5        /* as the VPS says, with that of the made pictures */
#define MAX_SLICES 600
#define MAX_QUEUE 48            /* pictures one layer may be ahead: 2 s */
#define MAX_QUEUE_SIZE (64u << 20)
#define MAX_SEARCH 250          /* pictures skipped while looking for a shared keyframe: 5 s */
#define MAX_PARAM_SET 4096
#define MAX_SLICE_HEADER 2048
#define MAX_RPU 65536
#define MAX_LEADING 32
#define LOOKAHEAD 8             /* pictures: a group between two P pictures on a disc */
#define SAME_TIME 10000000      /* ns, less than half a picture at 50 Hz */
/* More pictures than LG's decoder works on at once. Not more than 4: it shows layer 0
 * after 5 of its pictures in a row (firmware 33.31), and the film's first one follows. */
#define SPACERS 4
#ifndef PARK_AGAIN              /* the tests have shorter films */
#define PARK_AGAIN 4000         /* film frames; a reference can be 32768 away */
#endif

enum
{
  NAL_TRAIL_R = 1,
  NAL_RADL_N = 6, NAL_RADL_R, NAL_RASL_N, NAL_RASL_R,
  NAL_BLA_W_LP = 16, NAL_BLA_N_LP = 18, NAL_IDR_W_RADL, NAL_IDR_N_LP, NAL_CRA,
  NAL_VPS = 32, NAL_SPS, NAL_PPS, NAL_AUD, NAL_EOS, NAL_EOB,
  NAL_RPU = 62, NAL_WRAPPED_EL,
};

/* Growing bit string. After a failed allocation it takes nothing more. */
typedef struct {
  uint8_t *data;
  size_t bits, capacity;        /* capacity in bytes */
  bool failed;
} Buffer;

typedef struct {
  const uint8_t *data;
  size_t size, pos;             /* bits */
  bool failed;                  /* read past the end or an impossible code */
} Reader;

/* Reference picture set: first the earlier pictures, nearest first, then the later ones. */
typedef struct {
  int n;
  struct { int64_t delta; bool used; } ref[MAX_REFS];
} Rps;

typedef struct {
  uint8_t *data;                /* RBSP */
  size_t size;
  int index;                    /* PPS: entry in the layer's table, -1 = not looked up */
} ParamSet;

typedef struct {
  ParamSet raw;
  int sub_layers, width, height, poc_bits, min_cb, ctb, n_order, n_sets;
  int min_tb, max_tb, intra_depth, pcm[2];      /* pcm: smallest and largest block */
  bool order_info, scaling, sao, tmvp, vui;
  uint32_t order[7][2];         /* sps_max_dec_pic_buffering_minus1, sps_max_num_reorder_pics */
  /* bit positions in raw */
  size_t ptl_end, id_end, poc_at, blocks, lists, sets_at, long_term, vui_at, vui_timing;
  Rps sets[64];
} Sps;

typedef struct {
  ParamSet raw;
  uint32_t sps;
  size_t rest;                  /* bit position after num_extra_slice_header_bits */
  int extra, n_refs[2];
  bool dependent, output, cabac_init, chroma_qp, weighted[2], wpp;
  bool deblock_override, deblock_off, filter_across, lists_modified;
  bool sent;
  int last_use;
} Pps;

typedef struct {
  bool first, dependent;
  int pps, type;
  uint32_t address;
  size_t header, from, to;      /* unescaped header and the bits of it that are copied */
  size_t data, data_size;
} Slice;

/* What a Dolby Vision RPU gives: weights of the sum, if there can be one, and the
 * RPU as profile 8.1, for the main picture alone and, where different, for the sum. */
typedef struct {
  struct { int main, el, offset[2]; bool identity; } weight[3];
  bool sum;
  Buffer rpu, sum_rpu;
} Meta;

/* Without slices it stands for one that is missing or can't be used. */
typedef struct {
  int type, tid;
  bool irap, no_output, output, tmvp;
  int64_t poc, pts;
  Rps rps;
  Buffer bytes;
  Slice *slices;
  int n_slices, max_slices;
  Meta *meta;
} Picture;

/* A picture the decoder must still have. waiting: its film frame isn't made yet,
 * because the other layer or an earlier film frame is still to come. */
typedef struct {
  int64_t poc, pts;
  int type;
  bool waiting;
  Meta *meta;                   /* layer 0 */
  Buffer rpu;                   /* layer 1: the one for a main picture alone */
} Held;

typedef struct {
  ParamSet sps_raw[16], pps_raw[64];
  Sps *sps;
  bool new_sps;                 /* since a flush: another one may take its place */
  Pps pps[MAX_PPS];
  int n_pps, order[MAX_PPS], n_numbers, pps_uses;       /* order: PPS by their new numbers */
  bool numbered, restarted, after_idr;   /* after_idr: only leading pictures since an IDR picture */
  int64_t base, top, prev;
  Picture *open, *queue[MAX_QUEUE];
  int n_queue;
  bool sent;                    /* the first one of the queue is in the new stream */
  Held held[MAX_HELD];
  int n_held;
  Buffer skip, grey;            /* slice data of a made and of a grey picture */
} Layer;

typedef struct Unit {
  FelShvcUnit unit;
  struct Unit *next;
} Unit;

struct FelShvc {
  int length_size;
  FelShvcResult result;
  const char *reason;
  Layer layer[2];
  bool wrapped, started, draining;
  bool opened;                  /* units have come out, so the decoder is in two-layer mode */
  bool fel;                     /* the enhancement layer is in use, for film frames from el_from on */
  int64_t el_from;
  int64_t next;                 /* the film frame to be shown next, if none is left out */
  int64_t parked, parked_at;    /* number of the parked picture, see park (), and since when */
  int64_t main_key, main_top;   /* last keyframe of the main video, latest film frame, and how */
  int main_after;               /* many came after that keyframe */
  int searched, made_tid;
  size_t queue_size;
  int64_t first_pts, last_pts;
  int buffers;                  /* for layer 1, 0 = the decoder's own choice */
  bool webos26;                 /* the decoder of webOS 26, and of a G4 or G5 */
  bool realtek;                 /* Realtek's, see felshvc_set_realtek () */
  int realtek_buffers;          /* its limit */
  int has[2], demand;           /* pictures it has per layer, and the most they needed since the last made one */
  char too_many[128];           /* the film needs more than that: no enhancement layer any more */
  int64_t number;               /* of the first film frame: 0, or after a seek on Realtek the next one */
  bool full_area;
  uint32_t rate[2];             /* num and denom of the frame rate, num 0 = not set */
  Meta *meta;                   /* of the access unit being read */
  Buffer sets, made_sets, scratch, key, rpu;    /* rpu: the last one for a main picture alone */
  Unit *units, **units_end;
};

#define TRY(call) \
  do { FelShvcResult r_ = (call); if (r_ != FELSHVC_OK) return r_; } while (0)

static FelShvcResult
stop (FelShvc * s, FelShvcResult result, const char *reason)
{
  s->result = result;
  s->reason = reason;
  return result;
}

static FelShvcResult
unsupported (FelShvc * s, const char *reason)
{
  return stop (s, FELSHVC_UNSUPPORTED, reason);
}

static FelShvcResult
bad_data (FelShvc * s, const char *reason)
{
  return stop (s, FELSHVC_BAD_DATA, reason);
}

static FelShvcResult
no_memory (FelShvc * s)
{
  return stop (s, FELSHVC_NO_MEMORY, "out of memory");
}

/* The enhancement layer may fail once the film runs: it goes on without it. */
static bool
can_lose_el (const FelShvc * s)
{
  return s->wrapped && s->opened && s->result != FELSHVC_NO_MEMORY;
}

/* ---- bits ---- */

static bool
reserve (Buffer * b, size_t bytes)
{
  if (!b->failed && bytes > b->capacity) {
    size_t capacity = bytes < 128 ? 256 : bytes + bytes / 2;
    uint8_t *data = realloc (b->data, capacity);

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
clear (Buffer * b)
{
  free (b->data);
  *b = (Buffer) { 0 };
}

static void
put (Buffer * b, uint32_t value, int n)
{
  if (!reserve (b, (b->bits + n + 7) / 8))
    return;
  while (n-- > 0) {
    uint8_t *byte = b->data + b->bits / 8;

    if (b->bits % 8 == 0)
      *byte = 0;
    *byte |= (value >> n & 1) << (7 - b->bits % 8);
    b->bits++;
  }
}

static int
bit_length (uint32_t v)
{
  int n = 0;

  for (; v; v >>= 1)
    n++;
  return n;
}

static void
put_ue (Buffer * b, uint32_t v)
{
  int n = bit_length (v + 1);

  put (b, 0, n - 1);
  put (b, v + 1, n);
}

static void
put_se (Buffer * b, int v)
{
  put_ue (b, v > 0 ? 2 * v - 1 : -2 * v);
}

static void
align (Buffer * b)
{
  put (b, 0, -b->bits % 8);
}

/* rbsp_trailing_bits () */
static void
put_end (Buffer * b)
{
  put (b, 1, 1);
  align (b);
}

static void
put_bytes (Buffer * b, const void *data, size_t size)
{
  if (size && reserve (b, b->bits / 8 + size)) {
    memcpy (b->data + b->bits / 8, data, size);
    b->bits += 8 * size;
  }
}

static uint32_t
get (Reader * r, int n)
{
  uint32_t v = 0;

  if ((size_t) n > r->size - r->pos) {
    r->failed = true;
    r->pos = r->size;
    return 0;
  }
  for (; n; n--, r->pos++)
    v = v << 1 | (r->data[r->pos / 8] >> (7 - r->pos % 8) & 1);
  return v;
}

static void
skip (Reader * r, uint64_t n)
{
  if (n > r->size - r->pos) {
    r->failed = true;
    n = r->size - r->pos;
  }
  r->pos += n;
}

static uint32_t
get_ue (Reader * r)
{
  int zeros = 0;

  while (!get (r, 1)) {
    if (r->failed || ++zeros > 31) {
      r->failed = true;
      return 0;
    }
  }
  return (1u << zeros) - 1 + get (r, zeros);
}

static int32_t
get_se (Reader * r)
{
  uint32_t k = get_ue (r);

  return k & 1 ? (int32_t) (k / 2 + 1) : -(int32_t) (k / 2);
}

static void
put_copy (Buffer * b, const uint8_t * data, size_t from, size_t to)
{
  Reader r = { data, to, from, false };

  while (r.pos < to) {
    int n = to - r.pos < 32 ? (int) (to - r.pos) : 32;

    put (b, get (&r, n), n);
  }
}

/* Take out the emulation prevention bytes, up to max bytes. */
static void
unescape (Buffer * b, const uint8_t * data, size_t size, size_t max)
{
  size_t i, n = 0;
  int zeros = 0;

  b->bits = 0;
  if (!reserve (b, size < max ? size : max))
    return;
  for (i = 0; i < size && n < max; i++) {
    if (zeros >= 2 && data[i] == 3) {
      zeros = 0;
      continue;
    }
    b->data[n++] = data[i];
    zeros = data[i] ? 0 : zeros + 1;
  }
  b->bits = 8 * n;
}

static void
put_escaped (Buffer * b, const Buffer * rbsp)
{
  size_t i, size = rbsp->bits / 8, n = b->bits / 8;
  int zeros = 0;

  if (rbsp->failed)
    b->failed = true;
  if (!reserve (b, n + size + size / 2 + 1))
    return;
  for (i = 0; i < size; i++) {
    uint8_t v = rbsp->data[i];

    if (zeros >= 2 && v <= 3) {
      b->data[n++] = 3;
      zeros = 0;
    }
    b->data[n++] = v;
    zeros = v ? 0 : zeros + 1;
  }
  b->bits = 8 * n;
}

static void
put_nal_header (Buffer * b, int type, int layer, int tid)
{
  put (b, 1, 32);               /* start code */
  put (b, type << 9 | layer << 3 | (tid + 1), 16);
}

static void
put_nal (Buffer * b, int type, int layer, int tid, const Buffer * rbsp)
{
  put_nal_header (b, type, layer, tid);
  put_escaped (b, rbsp);
}

static void
put_aud (Buffer * b)
{
  put_nal_header (b, NAL_AUD, 0, 0);
  put (b, 0x50, 8);             /* any slice type */
}

/* ---- CABAC, only what a picture of skipped blocks and a grey one need (9.3) ---- */

static const uint8_t range_lps[64][4] = {
  {128, 176, 208, 240}, {128, 167, 197, 227}, {128, 158, 187, 216},
  {123, 150, 178, 205}, {116, 142, 169, 195}, {111, 135, 160, 185},
  {105, 128, 152, 175}, {100, 122, 144, 166}, {95, 116, 137, 158},
  {90, 110, 130, 150}, {85, 104, 123, 142}, {81, 99, 117, 135},
  {77, 94, 111, 128}, {73, 89, 105, 122}, {69, 85, 100, 116},
  {66, 80, 95, 110}, {62, 76, 90, 104}, {59, 72, 86, 99},
  {56, 69, 81, 94}, {53, 65, 77, 89}, {51, 62, 73, 85},
  {48, 59, 69, 80}, {46, 56, 66, 76}, {43, 53, 63, 72},
  {41, 50, 59, 69}, {39, 48, 56, 65}, {37, 45, 54, 62},
  {35, 43, 51, 59}, {33, 41, 48, 56}, {32, 39, 46, 53},
  {30, 37, 43, 50}, {29, 35, 41, 48}, {27, 33, 39, 45},
  {26, 31, 37, 43}, {24, 30, 35, 41}, {23, 28, 33, 39},
  {22, 27, 32, 37}, {21, 26, 30, 35}, {20, 24, 29, 33},
  {19, 23, 27, 31}, {18, 22, 26, 30}, {17, 21, 25, 28},
  {16, 20, 23, 27}, {15, 19, 22, 25}, {14, 18, 21, 24},
  {14, 17, 20, 23}, {13, 16, 19, 22}, {12, 15, 18, 21},
  {12, 14, 17, 20}, {11, 14, 16, 19}, {11, 13, 15, 18},
  {10, 12, 15, 17}, {10, 12, 14, 16}, {9, 11, 13, 15},
  {9, 11, 12, 14}, {8, 10, 12, 14}, {8, 9, 11, 13},
  {7, 9, 11, 12}, {7, 9, 10, 12}, {7, 8, 10, 11},
  {6, 8, 9, 11}, {6, 7, 9, 10}, {6, 7, 8, 9}, {2, 2, 2, 2},
};

static const uint8_t next_lps[64] = {
  0, 0, 1, 2, 2, 4, 4, 5, 6, 7, 8, 9, 9, 11, 11, 12,
  13, 13, 15, 15, 16, 16, 18, 18, 19, 19, 21, 21, 22, 22, 23, 24,
  24, 25, 26, 26, 27, 27, 28, 29, 29, 30, 30, 30, 31, 32, 32, 33,
  33, 33, 34, 34, 35, 35, 35, 36, 36, 36, 37, 37, 37, 38, 38, 63,
};

typedef struct {
  int state, mps;
} Context;

typedef struct {
  Buffer *out;
  uint32_t low, range;
  int pending;
  bool started;
  Context split[3], skip[3];
  Context part, luma_mode, chroma_mode, split_tb[3], cbf_luma[2], cbf_chroma;   /* grey */
  uint8_t *depth;               /* per smallest coding block */
  int stride;
  const Sps *sps;
} Cabac;

static Context
context (int init, int qp)
{
  int slope = (init >> 4) * 5 - 45, offset = ((init & 15) << 3) - 16;
  int state = slope * qp / 16 - (slope * qp % 16 < 0) + offset;

  state = state < 1 ? 1 : state > 126 ? 126 : state;
  return state >= 64 ? (Context) { state - 64, 1 } : (Context) { 63 - state, 0 };
}

static void
cabac_put (Cabac * c, int bit)
{
  if (c->started)
    put (c->out, bit, 1);
  c->started = true;
  for (; c->pending; c->pending--)
    put (c->out, !bit, 1);
}

static void
cabac_renorm (Cabac * c)
{
  for (; c->range < 256; c->range <<= 1, c->low <<= 1) {
    if (c->low < 256) {
      cabac_put (c, 0);
    } else if (c->low >= 512) {
      c->low -= 512;
      cabac_put (c, 1);
    } else {
      c->low -= 256;
      c->pending++;
    }
  }
}

static void
cabac_bit (Cabac * c, Context * ctx, int bit)
{
  uint32_t lps = range_lps[ctx->state][c->range >> 6 & 3];

  c->range -= lps;
  if (bit != ctx->mps) {
    c->low += c->range;
    c->range = lps;
    if (ctx->state == 0)
      ctx->mps = !ctx->mps;
    ctx->state = next_lps[ctx->state];
  } else if (ctx->state < 62) {
    ctx->state++;
  }
  cabac_renorm (c);
}

static void
cabac_terminate (Cabac * c, bool end)
{
  c->range -= 2;
  if (end) {
    c->low += c->range;
    c->range = 2;
  }
  cabac_renorm (c);
  if (end) {
    cabac_put (c, c->low >> 9 & 1);
    put (c->out, (c->low >> 7 & 3) | 1, 2);     /* the last 1 is rbsp_stop_one_bit */
  }
}

static void
cabac_bypass (Cabac * c, int bit)
{
  c->low = 2 * c->low + (bit ? c->range : 0);
  if (c->low >= 1024) {
    c->low -= 1024;
    cabac_put (c, 1);
  } else if (c->low < 512) {
    cabac_put (c, 0);
  } else {
    c->low -= 512;
    c->pending++;
  }
}

/* transform_tree () without any residual */
static void
empty_transform (Cabac * c, int log2, int depth)
{
  const Sps *sps = c->sps;
  int i;

  if (log2 <= sps->max_tb && log2 > sps->min_tb && depth < sps->intra_depth)
    cabac_bit (c, &c->split_tb[5 - log2], 0);
  if (!depth) {
    cabac_bit (c, &c->cbf_chroma, 0);
    cabac_bit (c, &c->cbf_chroma, 0);
  }
  if (log2 > sps->max_tb)
    for (i = 0; i < 4; i++)
      empty_transform (c, log2 - 1, depth + 1);
  else
    cabac_bit (c, &c->cbf_luma[!depth], 0);
}

static void
code_block (Cabac * c, bool grey, int x, int y, int log2, int depth)
{
  const Sps *sps = c->sps;
  int size = 1 << log2, i, at = (y >> sps->min_cb) * c->stride + (x >> sps->min_cb);

  if (x >= sps->width || y >= sps->height)
    return;
  if (x + size > sps->width || y + size > sps->height) {
    for (i = 0; i < 4; i++)
      code_block (c, grey, x + (i & 1) * size / 2, y + (i >> 1) * size / 2, log2 - 1, depth + 1);
    return;
  }
  if (log2 > sps->min_cb)
    cabac_bit (c, &c->split[(x > 0 && c->depth[at - 1] > depth) +
            (y > 0 && c->depth[at - c->stride] > depth)], 0);
  if (grey) {
    if (log2 == sps->min_cb)
      cabac_bit (c, &c->part, 1);
    if (log2 >= sps->pcm[0] && log2 <= sps->pcm[1])
      cabac_terminate (c, false);
    cabac_bit (c, &c->luma_mode, 1);    /* DC, always the second of the likely modes */
    cabac_bypass (c, 1);
    cabac_bypass (c, 0);
    cabac_bit (c, &c->chroma_mode, 0);
    empty_transform (c, log2, 0);
  } else {
    cabac_bit (c, &c->skip[(x > 0) + (y > 0)], 1);
  }
  for (i = 0; i < size >> sps->min_cb; i++)
    memset (c->depth + at + i * c->stride, depth, size >> sps->min_cb);
}

/* slice_segment_data () of a whole picture with as few splits as possible. Every
 * block is skipped, with one merge candidate; or, for grey, intra without residual,
 * which gives the middle value everywhere. The picture is a whole number of
 * smallest blocks. */
static void
put_slice_data (Buffer * b, const Sps * sps, bool grey)
{
  Cabac c = {
    .out = b, .range = 510, .stride = sps->width >> sps->min_cb, .sps = sps,
    .split = {context (grey ? 139 : 107, 26), context (grey ? 141 : 139, 26),
        context (grey ? 157 : 126, 26)},
    .skip = {context (197, 26), context (185, 26), context (201, 26)},
    .part = context (184, 26), .luma_mode = context (184, 26), .chroma_mode = context (63, 26),
    .split_tb = {context (153, 26), context (138, 26), context (138, 26)},
    .cbf_luma = {context (111, 26), context (141, 26)}, .cbf_chroma = context (94, 26),
  };
  int x, y, ctb = 1 << sps->ctb;

  c.depth = malloc ((size_t) c.stride * (sps->height >> sps->min_cb));
  if (!c.depth) {
    b->failed = true;
    return;
  }
  for (y = 0; y < sps->height; y += ctb) {
    for (x = 0; x < sps->width; x += ctb) {
      code_block (&c, grey, x, y, sps->ctb, 0);
      cabac_terminate (&c, x + ctb >= sps->width && y + ctb >= sps->height);
    }
  }
  align (b);
  free (c.depth);
}

/* ---- parameter sets ---- */

static bool
rps_add (Rps * rps, int64_t delta, bool used)
{
  int i = rps->n;

  if (rps->n == MAX_REFS)
    return false;
  for (; i > 0; i--) {
    int64_t before = rps->ref[i - 1].delta;

    if (delta < 0 ? before < 0 && before > delta : before < delta)
      break;
    rps->ref[i] = rps->ref[i - 1];
  }
  rps->ref[i].delta = delta;
  rps->ref[i].used = used;
  rps->n++;
  return true;
}

/* st_ref_pic_set (index), 7.3.7 */
static bool
get_rps (Reader * r, int index, int n_sets, const Rps * sets, Rps * rps)
{
  int i, side;

  rps->n = 0;
  if (index && get (r, 1)) {
    uint32_t back = index == n_sets ? get_ue (r) + 1 : 1;
    bool negative = get (r, 1);
    int64_t distance = (int64_t) get_ue (r) + 1;
    const Rps *from;

    if (r->failed || back > (uint32_t) index || distance > 32768)
      return false;
    from = &sets[index - back];
    if (negative)
      distance = -distance;
    for (i = 0; i <= from->n; i++) {
      int64_t delta = distance + (i < from->n ? from->ref[i].delta : 0);
      bool used = get (r, 1);

      if ((used || get (r, 1)) && delta && !rps_add (rps, delta, used))
        return false;
    }
  } else {
    uint32_t n[2] = { get_ue (r) };

    n[1] = get_ue (r);
    if (n[0] > MAX_REFS || n[1] > MAX_REFS - n[0])
      return false;
    for (side = 0; side < 2; side++) {
      int64_t delta = 0;

      for (; n[side]; n[side]--) {
        uint32_t step = get_ue (r);
        bool used = get (r, 1);

        if (step > 32767)
          return false;
        delta += side ? (int64_t) step + 1 : -(int64_t) step - 1;
        if (!rps_add (rps, delta, used))
          return false;
      }
    }
  }
  return !r->failed;
}

static void
put_rps (Buffer * b, const Rps * rps)
{
  int i, negative = 0;
  int64_t last = 0;

  while (negative < rps->n && rps->ref[negative].delta < 0)
    negative++;
  put_ue (b, negative);
  put_ue (b, rps->n - negative);
  for (i = 0; i < rps->n; i++) {
    int64_t delta = rps->ref[i].delta;

    if (i == negative)
      last = 0;
    put_ue (b, (uint32_t) (delta < 0 ? last - delta : delta - last) - 1);
    put (b, rps->ref[i].used, 1);
    last = delta;
  }
}

static void
skip_profile_tier_level (Reader * r, int sub_layers)
{
  uint32_t present;

  skip (r, 96);
  if (!sub_layers)
    return;
  for (present = get (r, 16); sub_layers--; present <<= 2)
    skip (r, (present >> 15 & 1) * 88 + (present >> 14 & 1) * 8);
}

static void
skip_scaling_lists (Reader * r)
{
  int size, i, k;

  for (size = 0; size < 4; size++) {
    for (i = 0; i < (size == 3 ? 2 : 6); i++) {
      if (!get (r, 1)) {
        get_ue (r);
        continue;
      }
      for (k = (size ? 64 : 16) + (size > 1); k; k--)
        get_se (r);
    }
  }
}

static bool
copy_param_set (ParamSet * to, const uint8_t * data, size_t size)
{
  uint8_t *copy = malloc (size);

  if (!copy)
    return false;
  memcpy (copy, data, size);
  free (to->data);
  *to = (ParamSet) { copy, size, -1 };
  return true;
}

static bool
same_param_set (const ParamSet * a, const uint8_t * data, size_t size)
{
  return a->data && a->size == size && !memcmp (a->data, data, size);
}

static FelShvcResult
parse_sps (FelShvc * s, int layer, const ParamSet * raw)
{
  Reader r = { raw->data, 8 * raw->size, 0, false };
  Sps *sps = calloc (1, sizeof *sps);
  uint32_t v[4], i, profile;

  s->layer[layer].sps = sps;
  if (!sps || !copy_param_set (&sps->raw, raw->data, raw->size))
    return no_memory (s);
  skip (&r, 4);
  sps->sub_layers = get (&r, 3);
  skip (&r, 1);
  profile = get (&r, 8) & 31;
  r.pos = 8;
  if (sps->sub_layers + 2 > MAX_SUB_LAYERS)
    return unsupported (s, "too many temporal layers");
  skip_profile_tier_level (&r, sps->sub_layers);
  sps->ptl_end = r.pos;
  get_ue (&r);
  sps->id_end = r.pos;
  if (get_ue (&r) != 1)
    return unsupported (s, "not 4:2:0");
  v[0] = get_ue (&r);
  v[1] = get_ue (&r);
  if (layer == BL ? v[0] != FELSHVC_WIDTH || v[1] != FELSHVC_HEIGHT :
      v[0] - FELSHVC_WIDTH / 2 > 63 || v[1] - FELSHVC_HEIGHT / 2 > 63)
    return unsupported (s, layer == BL ? "the main video isn't 3840x2160" :
        "the enhancement layer isn't half the size of the main video");
  sps->width = v[0];
  sps->height = v[1];
  /* The window isn't in the new stream. Padding of the enhancement layer to the
   * right and below is known from its size. */
  if (get (&r, 1)) {
    for (i = 0; i < 4; i++)
      v[i] = get_ue (&r);
    if (v[0] || v[2] || (layer == BL && (v[1] || v[3])))
      return unsupported (s, "cropped picture");
  }
  v[0] = get_ue (&r);
  v[1] = get_ue (&r);
  if (v[0] != 2 || v[1] != 2)
    return unsupported (s, "not 10 bit");
  if (profile != 2)
    return unsupported (s, "not the Main 10 profile");
  sps->poc_at = r.pos;
  v[0] = get_ue (&r);
  sps->poc_bits = v[0] + 4;
  sps->order_info = get (&r, 1);
  sps->n_order = sps->order_info ? sps->sub_layers + 1 : 1;
  for (i = 0; i < (uint32_t) sps->n_order; i++) {
    sps->order[i][0] = get_ue (&r);
    sps->order[i][1] = get_ue (&r);
    get_ue (&r);
  }
  sps->blocks = r.pos;
  v[1] = get_ue (&r);
  v[2] = get_ue (&r);
  if (v[0] > 12 || v[1] > 3 || v[2] > 3 || v[1] + v[2] < 1 || v[1] + v[2] > 3)
    return bad_data (s, "damaged SPS");
  sps->min_cb = v[1] + 3;
  sps->ctb = sps->min_cb + v[2];
  for (i = 0; i < 4; i++)
    v[i] = get_ue (&r);
  if (v[0] > 3 || v[1] > 3 - v[0] || v[3] > 4)
    return bad_data (s, "damaged SPS");
  sps->min_tb = v[0] + 2;
  sps->max_tb = sps->min_tb + v[1];
  sps->intra_depth = v[3];
  sps->scaling = get (&r, 1);
  sps->lists = r.pos;
  if (sps->scaling && get (&r, 1))
    skip_scaling_lists (&r);
  skip (&r, 1);
  sps->sao = get (&r, 1);
  if (get (&r, 1)) {            /* pcm_enabled_flag */
    skip (&r, 8);
    v[0] = get_ue (&r);
    v[1] = get_ue (&r);
    if (v[0] > 2 || v[1] > 2 - v[0])
      return bad_data (s, "damaged SPS");
    sps->pcm[0] = v[0] + 3;
    sps->pcm[1] = sps->pcm[0] + v[1];
    skip (&r, 1);
  }
  sps->sets_at = r.pos;
  v[0] = get_ue (&r);
  if (v[0] > 64)
    return bad_data (s, "damaged SPS");
  for (i = 0; i < v[0]; i++)
    if (!get_rps (&r, i, v[0], sps->sets, &sps->sets[i]))
      return bad_data (s, "damaged SPS");
  sps->n_sets = v[0];
  sps->long_term = r.pos;
  if (get (&r, 1))
    return unsupported (s, "long-term references");
  sps->tmvp = get (&r, 1);
  skip (&r, 1);
  sps->vui = get (&r, 1);
  sps->vui_at = r.pos;
  if (sps->vui) {
    if (get (&r, 1) && get (&r, 8) == 255)      /* sample aspect ratio */
      skip (&r, 32);
    if (get (&r, 1))            /* overscan */
      skip (&r, 1);
    if (get (&r, 1)) {          /* video signal type */
      skip (&r, 4);
      if (get (&r, 1))
        skip (&r, 24);
    }
    if (get (&r, 1)) {          /* chroma location */
      get_ue (&r);
      get_ue (&r);
    }
    skip (&r, 1);
    if (get (&r, 1))
      return unsupported (s, "interlaced");
    skip (&r, 1);
    if (get (&r, 1))            /* default display window */
      for (i = 0; i < 4; i++)
        get_ue (&r);
  }
  sps->vui_timing = r.pos;
  if (r.failed || (sps->width | sps->height) & ((1 << sps->min_cb) - 1))
    return bad_data (s, "damaged SPS");
  return FELSHVC_OK;
}

/* The decoder of webOS 26 allows as many pictures as the level does, which are 6 of 4K at
 * level 5.1, or at level 6 as many as the VPS says. It refuses a picture with more
 * references than that, or than the SPS has: the film's and the enhancement picture.
 * It never has more than 8 buffers of 4K, whatever we write. */
#define LEVEL_AT 96
#define WEBOS26_LEVEL 180       /* 6.0, in thirtieths */
#define WEBOS26_PICTURES (MAX_HELD + 2)

/* The numbers of the SPS: one per layer, and one more for layer 1, see put_sps (). */
#define LONG_SPS 2

static int
sps_number (const FelShvc * s, int layer)
{
  return layer == BL && s->buffers ? LONG_SPS : layer;
}

/* number: that of the layer, or LONG_SPS for the main video in the form of layer 0.
 * LG's decoder takes the number of picture buffers from that one, the short form
 * doesn't have it. */
static void
put_sps (FelShvc * s, Buffer * out, int number)
{
  int layer = number == EL ? EL : BL;
  const Sps *sps = s->layer[layer].sps;
  const uint8_t *raw = sps->raw.data;
  Buffer *b = &s->scratch;
  int i;

  b->bits = 0;
  put (b, 0, 4);                /* the number of our VPS */
  if (number != BL) {
    /* One temporal layer more: the made pictures are up there, so that they don't
     * disturb the motion data of the others (TMVP). */
    put (b, s->made_tid, 3);
    put (b, 0, 1);
    if (s->webos26) {
      put_copy (b, raw, 8, LEVEL_AT);
      put (b, WEBOS26_LEVEL, 8);
      put_copy (b, raw, LEVEL_AT + 8, sps->ptl_end);
    } else {
      put_copy (b, raw, 8, sps->ptl_end);
    }
    if (!sps->sub_layers)
      put (b, 0, 16);
    put_ue (b, number);
    put_copy (b, raw, sps->id_end, sps->poc_at);
    put_ue (b, POC_BITS - 4);
    put (b, sps->order_info, 1);
    for (i = 0; i < (sps->order_info ? s->made_tid + 1 : 1); i++) {
      const uint32_t *order = sps->order[i < sps->n_order ? i : sps->n_order - 1];

      if (number == LONG_SPS) {
        /* the decoder of webOS 25 and 6 adds its spare ones */
        put_ue (b, s->webos26 ? WEBOS26_PICTURES - 1 : s->buffers - SPARE_BUFFERS - 1);
        put_ue (b, 0);
      } else {
        /* One more, for the made pictures. The decoder adds 3 and has 9 at least, and
         * no room for more than that, see felshvc_set_buffers (). */
        put_ue (b, s->webos26 ? MAX_HELD : order[0] < 5 ? order[0] + 1 : 5);
        /* Nothing to reorder, our made copies come in display order. Realtek's decoder
         * would keep as many of them as this says. */
        put_ue (b, s->realtek ? 0 : order[1]);
      }
      put_ue (b, 0);
    }
    put_copy (b, raw, sps->blocks, sps->sets_at);
  } else {
    /* The short form of annex F, which LG's decoder insists on; size and bit
     * depth are in the VPS. */
    put (b, 7, 3);
    put_ue (b, layer);
    put (b, 0, 1);              /* update_rep_format_flag */
    put_ue (b, POC_BITS - 4);
    put_copy (b, raw, sps->blocks, sps->lists);
    if (sps->scaling)
      put (b, 0, 1);            /* sps_infer_scaling_list_flag */
    put_copy (b, raw, sps->lists, sps->sets_at);
  }
  put_ue (b, 0);                /* the slices carry the reference picture sets */
  put_copy (b, raw, sps->long_term, sps->vui_at - 1);
  put (b, sps->vui || s->rate[0], 1);
  if (sps->vui)
    put_copy (b, raw, sps->vui_at, sps->vui_timing);
  else if (s->rate[0])
    put (b, 0, 8);
  /* LG's player reads the rate in layer 1, layer 0 alone has no effect. */
  if (s->rate[0]) {
    put (b, 1, 1);
    put (b, s->rate[1], 32);
    put (b, s->rate[0], 32);
    put (b, 0, 3);              /* no HRD, no restrictions */
  } else if (sps->vui) {
    put (b, 0, 2);
  }
  put (b, 0, 1);                /* sps_extension_present_flag */
  put_end (b);
  put_nal (out, NAL_SPS, number == BL ? BL : EL, 0, b);
}

/* Two layers of 5 temporal layers, layer 1 predicted from layer 0; 3840x2160 and, at
 * VPS_LAYER0_SIZE, the size of layer 0, both 10 bit; at VPS_DPB_SIZE dpb_size (). */
static const uint8_t vps[] = {
  0x0c, 0x18, 0xff, 0xff, 0x02, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x00, 0x99, 0x00, 0x00, 0x88, 0x24, 0x41, 0x22, 0x09, 0x10,
  0x48, 0x82, 0x41, 0x5b, 0x7b, 0x00, 0x00, 0x10, 0x00, 0x04, 0x39, 0x3c,
  0xe0, 0xf0, 0x00, 0x00, 0x00, 0x01, 0xb1, 0x00, 0x00, 0x00, 0x00, 0x13,
  0x20, 0x00, 0x15, 0x88, 0x1e, 0x00, 0x10, 0xe2, 0x91, 0x7c, 0x3c, 0x00,
  0x21, 0xc2, 0x91, 0x7f, 0xad, 0xf2, 0x11, 0x65, 0x2b, 0xcc, 0x62, 0x66,
  0x31, 0x7d, 0xff, 0xc8, 0x50, 0x10, 0x10, 0x16, 0x08,
};
#define VPS_LAYER0_SIZE 414     /* bits, 16 each for width and height */
#define VPS_DPB_SIZE 515        /* to VPS_DPB_END */
#define VPS_DPB_END 587
#define VPS_VUI_FLAG_END 593    /* then ones up to a whole byte */
#define VPS_VUI 600
#define VPS_END 644             /* without rbsp_trailing_bits () */
#define VPS_SUB_LAYERS 5

static void
put_vps (FelShvc * s, Buffer * out)
{
  const Sps *sps = s->layer[EL].sps;
  Buffer *b = &s->scratch;
  int i;

  b->bits = 0;
  put_copy (b, vps, 0, VPS_LAYER0_SIZE);
  put (b, sps->width, 16);
  put (b, sps->height, 16);
  put_copy (b, vps, VPS_LAYER0_SIZE + 32, VPS_DPB_SIZE);
  /* No reordering: LG's decoder keeps as many finished pictures back as it says here
   * for the highest temporal layer, and has no buffers for that, see make_pictures ().
   * webOS 26 takes the other number for the size of layer 1, webOS 25 neither. */
  for (i = 0; i < VPS_SUB_LAYERS; i++) {
    if (i)
      put (b, 1, 1);
    put_ue (b, 5);              /* max_vps_dec_pic_buffering_minus1, layer 0 */
    put_ue (b, s->webos26 ? WEBOS26_PICTURES - 1 : 15); /* layer 1 */
    put_ue (b, 0);
    put_ue (b, 0);
  }
  put_copy (b, vps, VPS_DPB_END, VPS_VUI_FLAG_END);
  while (b->bits % 8)
    put (b, 1, 1);
  put_copy (b, vps, VPS_VUI, VPS_END);
  put_end (b);
  put_nal (out, NAL_VPS, 0, 0, b);
}

static FelShvcResult
parse_pps (FelShvc * s, Pps * pps, const ParamSet * raw)
{
  Reader r = { raw->data, 8 * raw->size, 0, false };
  int i;

  *pps = (Pps) { .last_use = pps->last_use };
  if (!copy_param_set (&pps->raw, raw->data, raw->size))
    return no_memory (s);
  get_ue (&r);
  pps->sps = get_ue (&r);
  pps->dependent = get (&r, 1);
  pps->output = get (&r, 1);
  pps->extra = get (&r, 3);
  pps->rest = r.pos;
  skip (&r, 1);
  pps->cabac_init = get (&r, 1);
  for (i = 0; i < 2; i++) {
    uint32_t n = get_ue (&r);

    if (n > 14)
      return bad_data (s, "damaged PPS");
    pps->n_refs[i] = n + 1;
  }
  get_se (&r);
  skip (&r, 2);
  if (get (&r, 1))              /* cu_qp_delta_enabled_flag */
    get_ue (&r);
  get_se (&r);
  get_se (&r);
  pps->chroma_qp = get (&r, 1);
  pps->weighted[0] = get (&r, 1);
  pps->weighted[1] = get (&r, 1);
  skip (&r, 1);
  if (get (&r, 1))
    return unsupported (s, "tiles");
  pps->wpp = get (&r, 1);
  pps->filter_across = get (&r, 1);
  if (get (&r, 1)) {            /* deblocking_filter_control_present_flag */
    pps->deblock_override = get (&r, 1);
    pps->deblock_off = get (&r, 1);
    if (!pps->deblock_off) {
      get_se (&r);
      get_se (&r);
    }
  }
  if (get (&r, 1))
    return unsupported (s, "scaling lists in the PPS");
  pps->lists_modified = get (&r, 1);
  get_ue (&r);
  if (get (&r, 1))
    return unsupported (s, "slice header extension");
  if (get (&r, 1))
    return unsupported (s, "PPS extension");
  if (r.failed || pps->sps > 15)
    return bad_data (s, "damaged PPS");
  return FELSHVC_OK;
}

/* At the end of an access unit whose 4K picture isn't shown, the decoder of webOS 26
 * shows the small one. So none of those is to be shown there. Nor on webOS 6, whose two
 * layers would need more than the 19 buffers the hardware knows: this way the small
 * picture's is free again at once. */
static bool
can_hide (const FelShvc * s, int layer)
{
  return layer == BL || s->webos26 || FELSHVC_WEBOS6;
}

static void
put_pps (FelShvc * s, Buffer * out, int layer, int number)
{
  const Layer *l = &s->layer[layer];
  const Pps *pps = &l->pps[l->order[number]];
  Buffer *b = &s->scratch;

  b->bits = 0;
  put_ue (b, MAX_PPS * layer + number);
  put_ue (b, sps_number (s, layer));
  put (b, pps->dependent, 1);
  put (b, can_hide (s, layer) || pps->output, 1);
  put (b, 0, 3);
  put_copy (b, pps->raw.data, pps->rest, 8 * pps->raw.size);
  align (b);
  put_nal (out, NAL_PPS, layer, 0, b);
}

/* PPS of the made pictures. That of layer 1 tells how layer 0 is scaled: without
 * its padding, and with the sample positions of ETSI GS CCM 001 annex B.3, a
 * quarter of a line up, which are phases 0, 8, 8 and 16 of annex H. */
static void
put_made_pps (FelShvc * s, Buffer * out, int layer)
{
  const Sps *sps = s->layer[EL].sps;
  int right = (sps->width - FELSHVC_WIDTH / 2) / 2, bottom = (sps->height - FELSHVC_HEIGHT / 2) / 2;
  Buffer *b = &s->scratch;

  b->bits = 0;
  put_ue (b, MADE_PPS + layer);
  put_ue (b, sps_number (s, layer));
  put (b, 0, 1);
  put (b, layer == EL && can_hide (s, layer), 1);       /* output_flag_present_flag */
  put (b, 0, 5);
  put_ue (b, 0);
  put_ue (b, 0);
  put_se (b, 0);
  put (b, 0, 3);
  put_se (b, 0);
  put_se (b, 0);
  put (b, 0, 2);
  put (b, layer == BL, 1);      /* weighted_bipred_flag */
  put (b, 0, 4);
  put (b, 5, 3);                /* no deblocking */
  put (b, 0, 1);
  put (b, layer == BL, 1);      /* lists_modification_present_flag */
  put_ue (b, 0);
  put (b, 0, 1);
  put (b, layer == BL, 1);      /* pps_extension_present_flag */
  if (layer == BL) {
    put (b, 0x40, 8);           /* pps_multilayer_extension (), annex F */
    put (b, 0, 2);
    put_ue (b, 1);              /* num_ref_loc_offsets */
    put (b, 0, 6);
    put (b, 0, 1);
    put (b, right || bottom, 1);        /* ref_region_offset_present_flag */
    if (right || bottom) {
      put_se (b, 0);
      put_se (b, 0);
      put_se (b, right);
      put_se (b, bottom);
    }
    put (b, 1, 1);              /* resample_phase_set_present_flag */
    put_ue (b, 0);
    put_ue (b, 8);
    put_ue (b, 8);
    put_ue (b, 16);
    put (b, 0, 1);
  }
  put_end (b);
  put_nal (out, NAL_PPS, layer, 0, b);
}

/* PPS of the grey pictures in layer 1: as above, but its pictures can be hidden. */
static void
put_grey_pps (FelShvc * s, Buffer * out)
{
  Buffer *b = &s->scratch;

  b->bits = 0;
  put_ue (b, GREY_PPS);
  put_ue (b, sps_number (s, BL));
  put (b, 1, 2);                /* output_flag_present_flag */
  put (b, 0, 5);
  put_ue (b, 0);
  put_ue (b, 0);
  put_se (b, 0);
  put (b, 0, 3);
  put_se (b, 0);
  put_se (b, 0);
  put (b, 0, 7);
  put (b, 5, 3);                /* no deblocking */
  put (b, 0, 2);
  put_ue (b, 0);
  put (b, 0, 2);
  put_end (b);
  put_nal (out, NAL_PPS, BL, 0, b);
}

/* ---- Dolby Vision RPU; the mapping and the residual are those of ETSI GS CCM 001 ---- */

/* One piece of a mapping curve: constant + the sum of k[i][j] * term[j] ^ (i + 1).
 * A polynomial has only the first term, MMR has all seven. */
typedef struct {
  int order, terms;
  double constant, k[3][7];
} Piece;

typedef struct {
  int n, pivot[9];
  Piece piece[8];
  size_t pivots_from, pivots_to, from, to;      /* bits */
} Curve;

/* Component c of the mapped picture, everything 0 to 1. */
static double
map (const Curve * curve, int c, double y, double u, double v)
{
  double term[7] = { y, u, v, y * u, y * v, u * v, y * u * v }, out;
  double x = term[c], low = curve->pivot[0] / 1024.0, high = curve->pivot[curve->n] / 1024.0;
  const Piece *p = curve->piece;
  int i, j;

  for (i = 1; i < curve->n && x * 1024 >= curve->pivot[i]; i++)
    p++;
  if (p->terms == 1)
    term[0] = x < low ? low : x > high ? high : x;
  out = p->constant;
  for (j = 0; j < p->terms; j++) {
    double power = 1;

    for (i = 0; i < p->order; i++) {
      power *= term[j];
      out += p->k[i][j] * power;
    }
  }
  return out < 0 ? 0 : out > 1 ? 1 : out;
}

static double
chroma_slope (const Curve * curve, int c, double y)
{
  double d = 1 / 32.0, du = c == 1 ? d : 0, dv = c == 2 ? d : 0;

  return (map (curve, c, y, .5 + du, .5 + dv) - map (curve, c, y, .5 - du, .5 - dv)) / (2 * d);
}

static double
limit (double v, double low, double high)
{
  return v < low ? low : v > high ? high : v;
}

/* Halves go to the even number, as in the prototype. */
static int
to_int (double v)
{
  int i = (int) v;

  v -= i;
  if (v < 0) {
    v += 1;
    i--;
  }
  return i + (v > .5 || (v == .5 && i & 1));
}

/* The residual is (EL - 512) * slope and is added after the mapping, but the
 * decoder's sum comes before it: divide by the slope of the mapping. */
static void
plan_weights (const Curve * curves, const double *slope, Meta * meta)
{
  int c, i;

  for (c = 0; c < 3; c++) {
    const Curve *curve = &curves[c];
    double gain = slope[c] * 1024, main = 128, el, middle = 512;
    int w0, w1, offset;

    meta->weight[c].identity = false;
    if (c == 0) {
      double s = (map (curve, 0, .85, 0, 0) - map (curve, 0, .0625, 0, 0)) / .7875;

      el = 128 * gain / (s > .2 ? s : 1);
    } else {
      double grey[23], far = 0;
      int near = 0;

      for (i = 0; i < 23; i++) {
        double off;

        grey[i] = map (curve, c, (i + 2) / 32.0, .5, .5);
        off = (grey[i] < .5 ? .5 - grey[i] : grey[i] - .5) * 1024;
        far = off > far ? off : far;
        near += off <= 6;
      }
      if (far <= 24) {
        el = 128 * gain / limit (chroma_slope (curve, c, .3), .5, 2);
      } else if (gain <= .5) {
        /* The film's own strong colours: the EL can only correct them a little. */
        el = 128 * gain;
      } else {
        /* The curve doesn't fit the luma that the EL raises, or needs the EL to
         * undo it: use a straight line instead, and identity in the RPU. */
        double sum = 0, slopes = 0;
        int n = 0;

        for (i = 0; i < (near ? 23 : 12); i++) {
          double off = (grey[i] < .5 ? .5 - grey[i] : grey[i] - .5) * 1024;

          if (near && off > 6)
            continue;
          sum += grey[i];
          slopes += chroma_slope (curve, c, (i + 2) / 32.0);
          n++;
        }
        meta->weight[c].identity = true;
        el = 128 * gain;
        main = 128 * limit (slopes / n, 0, 1);
        middle = 1024 * sum / n;
      }
    }
    w0 = to_int (main);
    w1 = to_int (el);
    /* the offsets end at -256, more EL couldn't be centred */
    if (w1 > 128 + (int) (middle / 4) - w0)
      w1 = 128 + (int) (middle / 4) - w0;
    offset = to_int ((middle - 4 * w0 - 4 * w1) / 2);
    meta->weight[c].main = w0;
    meta->weight[c].el = w1;
    i = (offset - (offset & 1)) / 2;
    if (i < -128)
      i = -128;
    meta->weight[c].offset[0] = i;
    meta->weight[c].offset[1] = offset - i;
  }
}

static uint32_t
rpu_crc (const uint8_t * data, size_t size)
{
  uint32_t crc = 0xffffffff;
  int i;

  while (size--) {
    crc ^= (uint32_t) * data++ << 24;
    for (i = 0; i < 8; i++)
      crc = crc << 1 ^ (crc >> 31 ? 0x04c11db7 : 0);
  }
  return crc;
}

/* A coefficient: integer part, then bits of fraction. */
static double
get_coef (Reader * r, bool is_signed, int bits)
{
  double whole = is_signed ? (double) get_se (r) : (double) get_ue (r);

  return whole + get (r, bits) / (double) ((uint64_t) 1 << bits);
}

static FelShvcResult
parse_curve (FelShvc * s, Reader * r, Curve * curve, int bits)
{
  int i, j, k;

  curve->from = r->pos;
  for (i = 0; i < curve->n; i++) {
    Piece *p = &curve->piece[i];
    uint32_t mmr = get_ue (r);

    p->order = mmr ? get (r, 2) + 1 : get_ue (r) + 1;
    p->terms = mmr ? 7 : 1;
    if (r->failed || mmr > 1 || p->order < 1 || p->order > (mmr ? 3 : 2))
      return bad_data (s, "damaged RPU");
    if (!mmr && p->order == 1 && get (r, 1))
      return unsupported (s, "interpolated mapping curve");
    p->constant = get_coef (r, true, bits);
    for (j = 0; j < p->order; j++)
      for (k = 0; k < p->terms; k++)
        p->k[j][k] = get_coef (r, true, bits);
  }
  curve->to = r->pos;
  return FELSHVC_OK;
}

/* Copy the display metadata: its blocks start on whole bytes. Level 5 is the active area,
 * four distances from the edges: all 0 is the full frame. */
static void
put_display_metadata (Buffer * b, Reader * r, bool full_area)
{
  size_t from = r->pos;

  get_ue (r);
  get_ue (r);
  get_ue (r);
  skip (r, 509);
  do {
    uint32_t blocks = get_ue (r);

    put_copy (b, r->data, from, r->pos);
    align (b);
    skip (r, -r->pos % 8);
    from = r->pos;
    for (; blocks && !r->failed; blocks--) {
      uint64_t size = 8 * (uint64_t) get_ue (r);

      if (get (r, 8) == 5 && full_area) {
        put_copy (b, r->data, from, r->pos);
        skip (r, size);
        for (; size && !r->failed; size -= 8)
          put (b, 0, 8);
        from = r->pos;
      } else {
        skip (r, size);
      }
    }
    put_copy (b, r->data, from, r->pos);
    from = r->pos;
  } while (!r->failed && r->size - r->pos >= 16);       /* a second group: content mapping 4.0 */
}

/* What is copied from an RPU: data is without the prefix, positions are in bits. */
typedef struct {
  Curve curve[3];
  size_t flags, map_at, rest;
  uint32_t coef_bits;
  bool display_metadata, full_area;
} Rpu;

/* Profile 8.1: without residual, and with identity in place of the curves that the
 * weights replace, if there are weights. */
static bool
put_rpu (Buffer * b, const uint8_t * data, size_t bits, const Rpu * rpu, const Meta * weights)
{
  Reader r = { data, bits, rpu->rest, false };
  int c;

  b->bits = 0;
  put (b, 0x19, 8);
  put_copy (b, data, 0, rpu->flags);
  put (b, 1, 2);                /* no spatial filter, disable_residual_flag */
  put_copy (b, data, rpu->flags + 2, rpu->map_at);
  for (c = 0; c < 3; c++) {
    if (weights && weights->weight[c].identity) {
      put_ue (b, 0);
      put (b, 0, 10);
      put (b, 1023, 10);
    } else {
      put_copy (b, data, rpu->curve[c].pivots_from, rpu->curve[c].pivots_to);
    }
  }
  put_ue (b, 0);
  put_ue (b, 0);
  for (c = 0; c < 3; c++) {
    if (weights && weights->weight[c].identity) {
      put_ue (b, 0);            /* polynomial of order 1: 0 + 1 * x */
      put_ue (b, 0);
      put (b, 0, 1);
      put_se (b, 0);
      put (b, 0, rpu->coef_bits);
      put_se (b, 1);
      put (b, 0, rpu->coef_bits);
    } else {
      put_copy (b, data, rpu->curve[c].from, rpu->curve[c].to);
    }
  }
  if (rpu->display_metadata)
    put_display_metadata (b, &r, rpu->full_area);
  align (b);
  if (r.failed || b->failed)
    return false;
  put (b, rpu_crc (b->data + 1, b->bits / 8 - 1), 32);
  put (b, 0x80, 8);
  return !b->failed;
}

/* Read a profile 7 RPU (RBSP), find the weights and write it again as profile 8.1. */
static FelShvcResult
parse_rpu (FelShvc * s, const Buffer * in, Meta * meta)
{
  const uint8_t *data = in->data;
  size_t size = in->bits / 8;
  Reader r = { 0 };
  Rpu rpu = { .full_area = s->full_area };
  double slope[3] = { 0 };
  const char *no_sum = NULL;
  uint32_t i, k, el_bits;
  bool identity = false;
  int c;

  while (size && !data[size - 1])
    size--;
  if (size < 7 || data[0] != 0x19 || data[size - 1] != 0x80)
    return bad_data (s, "damaged RPU");
  if (rpu_crc (data + 1, size - 6) != ((uint32_t) data[size - 5] << 24 |
          data[size - 4] << 16 | data[size - 3] << 8 | data[size - 2]))
    return bad_data (s, "RPU checksum");
  r.data = data + 1;
  r.size = 8 * (size - 6);
  if (get (&r, 6) != 2)
    return unsupported (s, "unknown RPU type");
  skip (&r, 19);                /* format, profile, level */
  if (!get (&r, 1))
    return unsupported (s, "RPU without sequence information");
  skip (&r, 1);
  if (get (&r, 2))
    return unsupported (s, "RPU with floating point coefficients");
  rpu.coef_bits = get_ue (&r);
  if (rpu.coef_bits < 13 || rpu.coef_bits > 32)
    return bad_data (s, "damaged RPU");
  skip (&r, 3);
  i = get_ue (&r);
  el_bits = get_ue (&r) & 255;
  if (i != 2 || el_bits != 2)
    return unsupported (s, "RPU for another bit depth");
  get_ue (&r);
  skip (&r, 1);
  if (get (&r, 3))
    return unsupported (s, "RPU with compressed metadata");
  rpu.flags = r.pos;
  skip (&r, 1);
  if (get (&r, 1))
    no_sum = "RPU without residual";
  rpu.display_metadata = get (&r, 1);
  if (get (&r, 1))
    return unsupported (s, "RPU that refers to an earlier one");
  for (i = 0; i < 3; i++)
    get_ue (&r);
  rpu.map_at = r.pos;
  for (c = 0; c < 3; c++) {
    Curve *curve = &rpu.curve[c];

    curve->pivots_from = r.pos;
    k = get_ue (&r) + 1;
    if (k > 8)
      return bad_data (s, "damaged RPU");
    curve->n = k;
    for (i = 0; i <= k; i++)
      curve->pivot[i] = get (&r, 10) + (i ? curve->pivot[i - 1] : 0);
    curve->pivots_to = r.pos;
  }
  if (!no_sum)
    skip (&r, 23);              /* residual: method and its two pivots */
  if (get_ue (&r) || get_ue (&r))
    return unsupported (s, "RPU with partitions");
  for (c = 0; c < 3; c++)
    TRY (parse_curve (s, &r, &rpu.curve[c], rpu.coef_bits));
  if (!no_sum) {
    for (c = 0; c < 3; c++) {
      uint32_t middle = get (&r, 10);
      double largest = get_coef (&r, false, rpu.coef_bits), threshold;

      slope[c] = get_coef (&r, false, rpu.coef_bits);
      threshold = get_coef (&r, false, rpu.coef_bits);
      if (middle == 0 && slope[c] == 0 && threshold == 0)
        no_sum = "minimal enhancement layer (MEL)";
      else if (!no_sum && (middle != 512 || threshold != 0 || slope[c] > 1 / 1024.0 ||
              largest < 511.5 * slope[c]))
        no_sum = "residual scaling that the decoder can't do";
    }
  }
  rpu.rest = r.pos;
  if (r.failed)
    return bad_data (s, "damaged RPU");
  if (no_sum) {
    if (!can_lose_el (s))
      return unsupported (s, no_sum);
    s->reason = no_sum;
  } else {
    plan_weights (rpu.curve, slope, meta);
    meta->sum = true;
    for (c = 0; c < 3; c++)
      identity |= meta->weight[c].identity;
  }
  if (!put_rpu (&meta->rpu, r.data, r.size, &rpu, NULL) ||
      (identity && !put_rpu (&meta->sum_rpu, r.data, r.size, &rpu, meta)))
    return meta->rpu.failed || meta->sum_rpu.failed ? no_memory (s) : bad_data (s, "damaged RPU");
  return FELSHVC_OK;
}

/* ---- reading a layer ---- */

static void
free_meta (Meta * meta)
{
  if (meta) {
    free (meta->rpu.data);
    free (meta->sum_rpu.data);
  }
  free (meta);
}

static void
free_picture (Picture * pic)
{
  if (!pic)
    return;
  free (pic->bytes.data);
  free (pic->slices);
  free_meta (pic->meta);
  free (pic);
}

static void
drop_picture (FelShvc * s, int layer)
{
  Layer *l = &s->layer[layer];

  s->queue_size -= l->queue[0]->bytes.capacity;
  free_picture (l->queue[0]);
  memmove (l->queue, l->queue + 1, --l->n_queue * sizeof *l->queue);
  l->sent = false;
}

static FelShvcResult
store_param_set (FelShvc * s, int layer, int type, const uint8_t * nal, size_t size)
{
  Layer *l = &s->layer[layer];
  Buffer *b = &s->scratch;
  Reader r;
  ParamSet *set;
  uint32_t id;
  int i;

  unescape (b, nal + 2, size - 2, MAX_PARAM_SET + 1);
  if (b->failed)
    return no_memory (s);
  if (b->bits > 8 * MAX_PARAM_SET)
    return unsupported (s, "parameter set too long");
  r = (Reader) { b->data, b->bits, 0, false };
  if (type == NAL_SPS) {
    skip (&r, 4);
    i = get (&r, 3);
    skip (&r, 1);
    skip_profile_tier_level (&r, i);
  }
  id = get_ue (&r);
  if (r.failed || id > (type == NAL_SPS ? 15 : 63))
    return bad_data (s, "damaged parameter set");
  set = type == NAL_SPS ? &l->sps_raw[id] : &l->pps_raw[id];
  if (same_param_set (set, b->data, b->bits / 8))
    return FELSHVC_OK;
  if (!copy_param_set (set, b->data, b->bits / 8))
    return no_memory (s);
  if (type == NAL_SPS)
    for (i = 0; i < 64; i++)
      l->pps_raw[i].index = -1;
  return FELSHVC_OK;
}

static void
free_sps (Sps * sps)
{
  if (sps)
    free (sps->raw.data);
  free (sps);
}

static bool
uses_pps (const Picture * pic, int pps)
{
  int i;

  for (i = 0; pic && i < pic->n_slices; i++)
    if (pic->slices[i].pps == pps)
      return true;
  return false;
}

/* An entry of the layer's table for a new PPS: a free one, or else the one that
 * wasn't used for the longest time; its number goes to the new one. */
static Pps *
new_pps (Layer * l)
{
  Pps *oldest = NULL;
  int i, k;

  if (l->n_pps < MAX_PPS)
    return &l->pps[l->n_pps++];
  for (i = 0; i < MAX_PPS; i++) {
    bool used = uses_pps (l->open, i);

    for (k = 0; k < l->n_queue && !used; k++)
      used = uses_pps (l->queue[k], i);
    if (!used && (!oldest || l->pps[i].last_use < oldest->last_use))
      oldest = &l->pps[i];
  }
  if (oldest) {
    free (oldest->raw.data);
    oldest->raw.data = NULL;
    for (i = 0; i < 64; i++)
      if (l->pps_raw[i].index == oldest - l->pps)
        l->pps_raw[i].index = -1;
  }
  return oldest;
}

/* Discs send different PPS under the same number, so they are kept by content. */
static FelShvcResult
find_pps (FelShvc * s, int layer, uint32_t id, int *index)
{
  Layer *l = &s->layer[layer];
  ParamSet *raw, *sps;
  int i;

  if (id > 63 || !l->pps_raw[id].data)
    return bad_data (s, "a picture without its parameter sets");
  raw = &l->pps_raw[id];
  if (raw->index < 0) {
    for (i = 0; i < l->n_pps && !same_param_set (&l->pps[i].raw, raw->data, raw->size); i++);
    if (i == l->n_pps) {
      Pps *pps = new_pps (l);

      if (!pps)
        return unsupported (s, "too many different PPS");
      i = pps - l->pps;
      if (parse_pps (s, pps, raw) != FELSHVC_OK) {
        free (pps->raw.data);
        pps->raw.data = NULL;
        return s->result;
      }
    }
    sps = &l->sps_raw[l->pps[i].sps];
    if (!sps->data)
      return bad_data (s, "a picture without its parameter sets");
    if (!l->sps || !same_param_set (&l->sps->raw, sps->data, sps->size)) {
      Sps *old = l->sps;

      if (old && !l->new_sps)
        return unsupported (s, "the SPS changes");
      if (parse_sps (s, layer, sps) != FELSHVC_OK) {
        free_sps (l->sps);
        l->sps = old;
        return s->result;
      }
      free_sps (old);
    }
    l->new_sps = false;
    raw->index = i;
  }
  *index = raw->index;
  l->pps[*index].last_use = ++l->pps_uses;
  return FELSHVC_OK;
}

/* pred_weight_table () */
static void
skip_weights (Reader * r, const int *n_refs)
{
  int list, i;

  get_ue (r);
  get_se (r);
  for (list = 0; list < 2; list++) {
    uint32_t luma = get (r, n_refs[list]), chroma = get (r, n_refs[list]);

    for (i = n_refs[list] - 1; i >= 0; i--) {
      int n = (luma >> i & 1) * 2 + (chroma >> i & 1) * 4;

      while (n--)
        get_se (r);
    }
  }
}

/* The finished picture goes to the queue. */
static FelShvcResult
close_picture (FelShvc * s, int layer)
{
  Layer *l = &s->layer[layer];
  Picture *pic = l->open;

  if (!pic)
    return FELSHVC_OK;
  if (pic->bytes.failed)
    return no_memory (s);
  if (layer == EL && !s->wrapped) {
    if (pic->n_slices && !s->meta)
      return s->started ? bad_data (s, "an enhancement picture without RPU") :
          unsupported (s, "an enhancement layer without RPU");
    pic->meta = s->meta;
    s->meta = NULL;
  }
  s->queue_size += pic->bytes.capacity;
  if (l->n_queue == MAX_QUEUE || s->queue_size > MAX_QUEUE_SIZE) {
    s->queue_size -= pic->bytes.capacity;
    return unsupported (s, "one layer is too far ahead of the other");
  }
  l->queue[l->n_queue++] = pic;
  l->open = NULL;
  return FELSHVC_OK;
}

/* In a single track the layers go in step: an access unit has a picture of each. If
 * that of the enhancement layer is missing, an empty one takes its place. */
static FelShvcResult
keep_step (FelShvc * s)
{
  Layer *el = &s->layer[EL], *bl = &s->layer[BL];
  Picture *pic;

  while (el->n_queue > bl->n_queue) {
    s->queue_size -= el->queue[--el->n_queue]->bytes.capacity;
    free_picture (el->queue[el->n_queue]);
  }
  while (el->n_queue < bl->n_queue) {
    el->open = pic = calloc (1, sizeof *pic);
    if (!pic)
      return no_memory (s);
    pic->pts = bl->queue[el->n_queue]->pts;
    TRY (close_picture (s, EL));
  }
  if (!el->n_queue)
    return FELSHVC_OK;
  pic = el->queue[el->n_queue - 1];
  if (!pic->meta) {
    pic->meta = s->meta;
    s->meta = NULL;
  }
  if (pic->n_slices && !pic->meta && !can_lose_el (s))
    return unsupported (s, "an enhancement layer without RPU");
  return FELSHVC_OK;
}

/* The picture's number, counted on through IDR pictures (8.3.1). */
static void
set_poc (Layer * l, Picture * pic, uint32_t lsb)
{
  bool idr = pic->type == NAL_IDR_W_RADL || pic->type == NAL_IDR_N_LP;
  int64_t full = 0, max = (int64_t) 1 << l->sps->poc_bits;

  if (idr) {
    l->base = l->top + 1;
    l->prev = 0;
  } else {
    full = (l->prev & -max) + lsb;
    if (full - l->prev >= max / 2)
      full -= max;
    else if (l->prev - full > max / 2)
      full += max;
    if (!pic->tid && !(pic->type >= NAL_RADL_N && pic->type <= NAL_RASL_R) &&
        (pic->irap || pic->type % 2))
      l->prev = full;
  }
  if (pic->type == NAL_IDR_W_RADL) {
    l->after_idr = l->numbered;
  } else if (pic->type != NAL_RADL_N && pic->type != NAL_RADL_R) {
    l->after_idr = false;
  } else if (l->after_idr) {
    /* This one is shown before the IDR picture, so that moves up by one. It is
     * still in the queue, see advance (). */
    int i;

    l->base++;
    l->top++;
    for (i = l->n_queue - 1; i >= 0; i--) {
      l->queue[i]->poc++;
      if (l->queue[i]->irap)
        break;
    }
  }
  if (!l->numbered)
    l->base = -full;
  pic->poc = l->base + full;
  if (!l->numbered || pic->poc > l->top)
    l->top = pic->poc;
  l->numbered = true;
}

/* It names pictures by their place among those the slice may use. That stays the same
 * in the new stream, so the bits are copied. */
static void
skip_list_modification (Reader * r, const Rps * rps, int lists, const int *n_refs)
{
  int i, used = 0;

  for (i = 0; i < rps->n; i++)
    used += rps->ref[i].used;
  for (i = 0; used > 1 && i < lists; i++)
    if (get (r, 1))
      skip (r, n_refs[i] * bit_length (used - 1));
}

static FelShvcResult
parse_slice (FelShvc * s, int layer, const uint8_t * nal, size_t size, int64_t pts)
{
  Layer *l = &s->layer[layer];
  Picture *pic = NULL;
  Slice slice = { 0 };
  const Pps *pps;
  const Sps *sps;
  Reader r;
  Rps rps = { 0 };
  int type = nal[0] >> 1 & 63, i;
  bool irap = type >= NAL_BLA_W_LP, idr = type == NAL_IDR_W_RADL || type == NAL_IDR_N_LP;
  bool no_output, output = true, tmvp = false;
  uint32_t lsb = 0, n;
  size_t at, header_size;

  unescape (&s->scratch, nal + 2, size - 2, MAX_SLICE_HEADER);
  if (s->scratch.failed)
    return no_memory (s);
  r = (Reader) { s->scratch.data, s->scratch.bits, 0, false };
  slice.first = get (&r, 1);
  if (slice.first) {
    TRY (close_picture (s, layer));
    l->open = pic = calloc (1, sizeof *pic);
    if (!pic)
      return no_memory (s);
    pic->type = type;
    pic->tid = (nal[1] & 7) - 1;
    pic->irap = irap;
    pic->pts = pts;
    if (!l->numbered && !irap)
      return FELSHVC_OK;        /* no keyframe yet: only its time counts, see advance () */
    if (type >= NAL_BLA_W_LP && type <= NAL_BLA_N_LP)
      return unsupported (s, "broken link");
    if (l->restarted && l->numbered && !idr)
      return unsupported (s, "end of sequence without a new start");
    l->restarted = false;
  } else if (!l->numbered) {
    return FELSHVC_OK;
  } else if (!l->open) {
    return bad_data (s, "a picture without its first slice");
  }

  no_output = irap && get (&r, 1);
  TRY (find_pps (s, layer, get_ue (&r), &slice.pps));
  pps = &l->pps[slice.pps];
  sps = l->sps;
  if (!slice.first) {
    int ctb = (1 << sps->ctb) - 1;

    if (pps->dependent)
      slice.dependent = get (&r, 1);
    slice.address = get (&r, bit_length (((sps->width + ctb) >> sps->ctb) *
            ((sps->height + ctb) >> sps->ctb) - 1));
  }
  slice.from = r.pos;
  if (!slice.dependent) {
    int n_refs[2] = { pps->n_refs[0], pps->n_refs[1] };
    bool sao = false, deblock_off = pps->deblock_off;

    skip (&r, pps->extra);
    n = get_ue (&r);
    if (n > 2)
      return bad_data (s, "damaged slice header");
    slice.type = n;             /* 0 = B, 1 = P, 2 = I */
    if (pps->output)
      output = get (&r, 1);
    if (!idr) {
      lsb = get (&r, sps->poc_bits);
      if (!get (&r, 1)) {
        if (!get_rps (&r, sps->n_sets, sps->n_sets, sps->sets, &rps))
          return bad_data (s, "damaged slice header");
      } else {
        n = sps->n_sets ? get (&r, bit_length (sps->n_sets - 1)) : 64;
        if (n >= (uint32_t) sps->n_sets)
          return bad_data (s, "damaged slice header");
        rps = sps->sets[n];
      }
      if (sps->tmvp)
        tmvp = get (&r, 1);
    }
    slice.from = r.pos;
    if (sps->sao)
      sao = get (&r, 2);
    if (slice.type != 2) {
      if (get (&r, 1)) {        /* num_ref_idx_active_override_flag */
        for (i = 0; i < 2 - slice.type; i++) {
          n = get_ue (&r);
          if (n > 14)
            return bad_data (s, "damaged slice header");
          n_refs[i] = n + 1;
        }
      }
      if (slice.type == 1)
        n_refs[1] = 0;
      if (pps->lists_modified)
        skip_list_modification (&r, &rps, 2 - slice.type, n_refs);
      if (slice.type == 0)
        skip (&r, 1);           /* mvd_l1_zero_flag */
      if (pps->cabac_init)
        skip (&r, 1);
      if (tmvp && n_refs[slice.type == 0 && !get (&r, 1)] > 1)
        get_ue (&r);            /* collocated_ref_idx */
      if (pps->weighted[slice.type == 0])
        skip_weights (&r, n_refs);
      get_ue (&r);
    }
    get_se (&r);
    if (pps->chroma_qp) {
      get_se (&r);
      get_se (&r);
    }
    if (pps->deblock_override && get (&r, 1)) {
      deblock_off = get (&r, 1);
      if (!deblock_off) {
        get_se (&r);
        get_se (&r);
      }
    }
    if (pps->filter_across && (sao || !deblock_off))
      skip (&r, 1);
  }
  if (pps->wpp && (n = get_ue (&r))) {
    uint32_t bits = get_ue (&r);

    if (bits > 31)
      return bad_data (s, "damaged slice header");
    skip (&r, (uint64_t) n * (bits + 1));       /* entry points */
  }
  slice.to = r.pos;
  if (!get (&r, 1) || get (&r, -r.pos % 8) || r.failed)
    return bad_data (s, "damaged slice header");

  if (slice.first) {
    pic->no_output = no_output;
    pic->output = output;
    pic->tmvp = tmvp;
    pic->rps = rps;
    set_poc (l, pic, lsb);
  }
  pic = l->open;
  if (pic->n_slices == pic->max_slices) {
    Slice *slices;

    if (pic->n_slices == MAX_SLICES)
      return unsupported (s, "too many slices");
    n = pic->max_slices ? 4 * pic->max_slices : 8;
    slices = realloc (pic->slices, n * sizeof *slices);
    if (!slices)
      return no_memory (s);
    pic->slices = slices;
    pic->max_slices = n;
  }
  /* where the coded data starts in the escaped NAL unit; the header ends with a
   * byte other than 0, so nothing is escaped right there */
  header_size = r.pos / 8;
  for (at = 2, i = 0, n = 0; n < header_size; at++) {
    if (i >= 2 && nal[at] == 3) {
      i = 0;
      continue;
    }
    i = nal[at] ? 0 : i + 1;
    n++;
  }
  slice.header = pic->bytes.bits / 8;
  put_bytes (&pic->bytes, s->scratch.data, header_size);
  slice.data = pic->bytes.bits / 8;
  slice.data_size = size - at;
  put_bytes (&pic->bytes, nal + at, slice.data_size);
  pic->slices[pic->n_slices++] = slice;
  return FELSHVC_OK;
}

static FelShvcResult
parse_nal (FelShvc * s, int layer, const uint8_t * nal, size_t size, int64_t pts)
{
  Layer *l = &s->layer[layer];
  int type;

  while (size && !nal[size - 1])
    size--;
  if (size < 2)
    return FELSHVC_OK;
  type = nal[0] >> 1 & 63;
  if (type == NAL_WRAPPED_EL && layer == BL) {
    while (!s->wrapped && l->n_queue)
      drop_picture (s, BL);     /* these came without */
    s->wrapped = true;
    if (parse_nal (s, EL, nal + 2, size - 2, pts) != FELSHVC_OK && can_lose_el (s)) {
      /* nothing of it until its next keyframe */
      s->result = FELSHVC_OK;
      free_picture (s->layer[EL].open);
      s->layer[EL].open = NULL;
      s->layer[EL].numbered = false;
    }
    return s->result;
  }
  if (nal[0] & 1 || nal[1] >> 3)
    return FELSHVC_OK;          /* layers of another extension */
  if (type <= NAL_RASL_R || (type >= NAL_BLA_W_LP && type <= NAL_CRA)) {
    if (!(nal[1] & 7))
      return bad_data (s, "damaged NAL unit header");
    return parse_slice (s, layer, nal, size, pts);
  }
  switch (type) {
    case NAL_SPS:
    case NAL_PPS:
      return store_param_set (s, layer, type, nal, size);
    case NAL_EOS:
    case NAL_EOB:
      l->restarted = true;
      break;
    case NAL_RPU:
      if (layer == BL && !s->wrapped)
        break;
      free_meta (s->meta);
      s->meta = calloc (1, sizeof *s->meta);
      if (!s->meta)
        return no_memory (s);
      unescape (&s->scratch, nal + 2, size - 2, MAX_RPU + 1);
      if (s->scratch.failed)
        return no_memory (s);
      if (s->scratch.bits > 8 * MAX_RPU)
        bad_data (s, "damaged RPU");
      else
        parse_rpu (s, &s->scratch, s->meta);
      if (s->result != FELSHVC_OK) {
        free_meta (s->meta);
        s->meta = NULL;
        if (can_lose_el (s))
          s->result = FELSHVC_OK;
      }
      return s->result;
  }
  return FELSHVC_OK;
}

/* ---- writing the new stream ---- */

static FelShvcResult
queue_unit (FelShvc * s, Buffer * b, int64_t pts, bool key, bool fel, unsigned picture_buffer_demand)
{
  Unit *unit = b->failed ? NULL : malloc (sizeof *unit);

  if (!unit) {
    clear (b);
    return no_memory (s);
  }
  *unit = (Unit) { { b->data, b->bits / 8, pts, key, fel, picture_buffer_demand }, NULL };
  *s->units_end = unit;
  s->units_end = &unit->next;
  *b = (Buffer) { 0 };
  s->opened = true;
  return FELSHVC_OK;
}

static void
put_picture (FelShvc * s, Buffer * out, int layer, const Picture * pic)
{
  const Layer *l = &s->layer[layer];
  Buffer *b = &s->scratch;
  int type = pic->type, i, ctb = (1 << l->sps->ctb) - 1;
  int address_bits = bit_length (((l->sps->width + ctb) >> l->sps->ctb) *
      ((l->sps->height + ctb) >> l->sps->ctb) - 1);

  /* nothing restarts the numbers, see park () */
  if (type == NAL_IDR_W_RADL || type == NAL_IDR_N_LP)
    type = NAL_CRA;
  for (i = 0; i < pic->n_slices; i++) {
    const Slice *slice = &pic->slices[i];
    const Pps *pps = &l->pps[slice->pps];
    int number = 0;

    while (l->order[number] != slice->pps)
      number++;
    b->bits = 0;
    put (b, slice->first, 1);
    if (pic->irap)
      put (b, pic->no_output, 1);
    put_ue (b, MAX_PPS * layer + number);
    if (!slice->first) {
      if (pps->dependent)
        put (b, slice->dependent, 1);
      put (b, slice->address, address_bits);
    }
    if (!slice->dependent) {
      put_ue (b, slice->type);
      if (can_hide (s, layer))
        put (b, 0, 1);          /* pic_output_flag: a made picture is shown for it */
      else if (pps->output)
        put (b, pic->output, 1);
      put (b, pic->poc & ((1 << POC_BITS) - 1), POC_BITS);
      put (b, 0, 1);
      put_rps (b, &pic->rps);
      if (l->sps->tmvp)
        put (b, pic->tmvp, 1);
      if (layer == BL)
        put (b, 0, 1);          /* inter_layer_pred_enabled_flag */
    }
    put_copy (b, pic->bytes.data + slice->header, slice->from, slice->to);
    put_end (b);
    put_nal (out, type, layer, pic->tid, b);
    put_bytes (out, pic->bytes.data + slice->data, slice->data_size);
  }
}

/* A grey picture that isn't shown. rps: what the decoder must still have. */
static void
put_grey_picture (FelShvc * s, Buffer * out, int layer, int type, int64_t poc, const Rps * rps)
{
  const Layer *l = &s->layer[layer];
  Buffer *b = &s->scratch;

  b->bits = 0;
  put (b, 1, 1);
  if (type >= NAL_BLA_W_LP)
    put (b, 0, 1);
  put_ue (b, layer == BL ? GREY_PPS : MADE_PPS + EL);
  put_ue (b, 2);                /* I */
  if (can_hide (s, layer))
    put (b, 0, 1);              /* pic_output_flag */
  put (b, poc & ((1 << POC_BITS) - 1), POC_BITS);
  put (b, 0, 1);
  put_rps (b, rps);
  if (l->sps->tmvp)
    put (b, 0, 1);
  if (layer == BL)
    put (b, 0, 1);              /* inter_layer_pred_enabled_flag */
  if (l->sps->sao)
    put (b, 0, 2);
  put_se (b, 0);
  put_end (b);
  put_bytes (b, l->grey.data, l->grey.bits / 8);
  put_nal (out, type, layer, 0, b);
}

/* An access unit with one grey picture. The decoder keeps what the layer holds. */
static FelShvcResult
queue_grey (FelShvc * s, int layer, int64_t poc, int64_t pts)
{
  const Layer *l = &s->layer[layer];
  Buffer unit = { 0 };
  Rps rps = { 0 };
  int i;

  for (i = 0; i < l->n_held; i++) {
    if (l->held[i].poc == poc)
      return bad_data (s, "damaged picture numbers");
    rps_add (&rps, l->held[i].poc - poc, false);
  }
  put_aud (&unit);
  put_grey_picture (s, &unit, layer, NAL_TRAIL_R, poc, &rps);
  return queue_unit (s, &unit, pts, false, s->fel, 0);
}

/* Once these are done, so is every picture before them. */
static FelShvcResult
queue_spacers (FelShvc * s, int64_t poc, int64_t pts)
{
  int i;

  for (i = 0; i < SPACERS; i++)
    TRY (queue_grey (s, EL, poc + i, pts));
  return FELSHVC_OK;
}

/* When LG's decoder is flushed (firmware 33.31, seen in its log) while a picture that
 * isn't shown waits for a buffer, it frees picture buffer 0 for it later on, whoever
 * has it. If that is the picture on the screen, the next ones are written over it, and
 * from then on two pictures share the buffer: green and white lines until the end of
 * the film. Its own streams have no such pictures, ours have one per film frame.
 * So a grey picture that nothing uses holds that buffer for the whole film. A picture
 * gets the lowest free buffer; one that isn't shown gives it back when the next picture
 * of its layer is done after it isn't needed any more, but then only every second one
 * of those in a row of their numbers does. These eight make sure of buffer 0 whatever
 * the flush has left, the last one stays.
 * webOS 26 has a new decoder and no buffer to spare: it gets only the keyframe.
 * Realtek's gets nothing, it would show the grey picture. */
static FelShvcResult
park (FelShvc * s, int64_t pts)
{
  static const struct { int8_t poc, keep; } step[] = {
    {-100, 0}, {-50, 0}, {-49, 0}, {-44, 0}, {-45, 0}, {-47, -45}, {-46, 0}, {-48, 0},
  };
  const int n = s->webos26 ? 1 : sizeof step / sizeof *step;
  Buffer unit = { 0 };
  int i;

  for (i = 0; i < n; i++) {
    int64_t poc = step[i].poc;
    Rps rps = { 0 };

    put_aud (&unit);
    if (!i) {
      put_bytes (&unit, s->sets.data, s->sets.bits / 8);
      put_bytes (&unit, s->made_sets.data, s->made_sets.bits / 8);
      put_grey_picture (s, &unit, EL, NAL_CRA, poc, &rps);
    }
    if (step[i].keep)
      rps_add (&rps, step[i].keep - poc, false);
    put_grey_picture (s, &unit, BL, i ? NAL_TRAIL_R : NAL_CRA, poc, &rps);
    if (!i) {
      s->key.bits = 0;
      put_bytes (&s->key, unit.data, unit.bits / 8);
    }
    TRY (queue_unit (s, &unit, pts, !i, s->fel, 0));
    if (!s->webos26)
      TRY (queue_spacers (s, step[0].poc + 1 + i * SPACERS, pts));
  }
  s->parked = step[n - 1].poc;
  s->parked_at = 0;
  return FELSHVC_OK;
}

/* Another one takes over, before the first is too far away for a reference: the picture
 * in between doesn't keep it, so the buffer is free for the next. Their numbers are
 * those of film frames long gone. */
static FelShvcResult
park_again (FelShvc * s, int64_t poc, int64_t pts)
{
  int64_t old = poc - PARK_AGAIN / 2;

  TRY (queue_spacers (s, old - SPACERS, pts));
  TRY (queue_grey (s, BL, old + 1, pts));
  TRY (queue_spacers (s, old - 2 * SPACERS, pts));
  TRY (queue_grey (s, BL, old, pts));
  s->parked = old;
  s->parked_at = poc;
  return FELSHVC_OK;
}

#define UNKNOWN -1
#define BROKEN -2

/* Does a picture of the queue, from that one on, still use picture poc? UNKNOWN if only one
 * behind them can tell. A film keeps pictures longer than it uses them: on a disc the first of
 * a group of 8 is there to the end of the group, although only the first four use it. That is
 * a buffer less for finished pictures, and LG's decoder has none to spare. */
static int
used_again (const FelShvc * s, int layer, int from, int64_t poc)
{
  const Layer *l = &s->layer[layer];
  int i, k;

  for (i = from; i < l->n_queue; i++) {
    const Picture *pic = l->queue[i];

    if (!pic->n_slices)
      return UNKNOWN;
    for (k = 0; k < pic->rps.n && pic->poc + pic->rps.ref[k].delta != poc; k++);
    if (k == pic->rps.n)
      return false;
    if (pic->rps.ref[k].used)
      return true;
  }
  return s->draining ? false : UNKNOWN;
}

/* The next picture of the main video has to wait for those behind it: only they can tell
 * which ones the decoder can give back. */
static bool
must_look_ahead (const FelShvc * s)
{
  const Layer *l = &s->layer[BL];
  const Picture *pic = l->queue[0];
  int i;

  if (s->draining || l->n_queue > LOOKAHEAD)
    return false;
  for (i = 0; i < pic->rps.n; i++)
    if (used_again (s, BL, 1, pic->poc + pic->rps.ref[i].delta) == UNKNOWN)
      return true;
  for (i = 0; i < l->n_held; i++)
    if (l->held[i].waiting && used_again (s, BL, 0, l->held[i].poc) == UNKNOWN)
      return true;
  return used_again (s, BL, 1, pic->poc) == UNKNOWN;
}

/* Pictures that nothing uses any more. */
static void
forget_pictures (FelShvc * s, int layer)
{
  Layer *l = &s->layer[layer];
  int i, n = 0;

  for (i = 0; i < l->n_held; i++)
    if (l->held[i].waiting || used_again (s, layer, l->sent, l->held[i].poc))
      l->held[n++] = l->held[i];
  l->n_held = n;
}

/* Update what the decoder must hold in this layer once it has pic, and add the
 * pictures whose film frame isn't made yet to pic's reference picture set. Changes
 * nothing if it can't. */
static FelShvcResult
hold_pictures (FelShvc * s, int layer, Picture * pic)
{
  Layer *l = &s->layer[layer];
  Held held[MAX_HELD];
  Rps rps = pic->rps;
  int n = 0, i, k, refs = 0;

  for (i = 0; i < rps.n; i++)
    if (rps.ref[i].used || used_again (s, layer, 1, pic->poc + rps.ref[i].delta))
      rps.ref[refs++] = rps.ref[i];
  rps.n = refs;
  if (refs >= MAX_HELD)
    return unsupported (s, "too many reference pictures");
  for (i = 0; i < refs; i++) {
    held[n++] = (Held) { .poc = pic->poc + rps.ref[i].delta };
    if (layer == BL && held[i].poc == s->parked)
      return bad_data (s, "damaged picture numbers");
  }
  for (k = 0; k < l->n_held; k++) {
    int64_t delta = l->held[k].poc - pic->poc;

    if (!l->held[k].waiting)
      continue;
    if (!delta || delta > 32767 || delta < -32767)
      return bad_data (s, "damaged picture numbers");
    for (i = 0; i < refs && held[i].poc != l->held[k].poc; i++);
    if (i == refs) {
      if (n == MAX_HELD - 1)
        return unsupported (s, "too many reference pictures");
      i = n++;
      rps_add (&rps, delta, false);
    }
    held[i] = l->held[k];
  }
  held[n++] = (Held) { pic->poc, pic->pts, pic->type, true, pic->meta, { 0 } };
  pic->meta = NULL;
  if (layer == BL && !s->webos26)
    rps_add (&rps, s->parked - pic->poc, false);
  pic->rps = rps;
  memcpy (l->held, held, sizeof held);
  l->n_held = n;
  l->sent = true;
  return FELSHVC_OK;
}

/* The film frame of these two pictures is shown by a picture made of skipped
 * blocks only: in layer 0 a copy of the enhancement picture, in layer 1 the
 * weighted sum of the main picture and the scaled enhancement picture. Without meta
 * that of layer 1 is a copy too. */
static FelShvcResult
put_made_picture (FelShvc * s, Buffer * out, int layer, const Held * src, const Meta * meta)
{
  Layer *l = &s->layer[layer];
  Buffer *b = &s->scratch;
  int64_t poc = src->poc + MADE;
  Rps rps = { 0 };
  bool sum = layer == BL && meta;
  int i, c, type = 0;

  for (i = 0; i < l->n_held; i++) {
    int64_t delta = l->held[i].poc - poc;

    if (delta >= 0 || delta < -32767)
      return bad_data (s, "damaged picture numbers");
    rps_add (&rps, delta, &l->held[i] == src);
  }
  if (layer == BL && !s->webos26)
    rps_add (&rps, s->parked - poc, false);
  if (src->type >= NAL_RADL_N && src->type <= NAL_RASL_R)
    type = src->type & ~1;
  b->bits = 0;
  put (b, 1, 1);
  put_ue (b, MADE_PPS + layer);
  put_ue (b, !sum);             /* P or B */
  if (layer == EL && can_hide (s, layer))
    put (b, 0, 1);              /* pic_output_flag */
  put (b, poc & ((1 << POC_BITS) - 1), POC_BITS);
  put (b, 0, 1);
  put_rps (b, &rps);
  if (l->sps->tmvp)
    put (b, 0, 1);
  if (layer == BL)
    put (b, sum, 1);            /* inter_layer_pred_enabled_flag */
  if (l->sps->sao)
    put (b, 0, 2);
  put (b, 0, 1);
  if (sum) {
    put (b, 6, 4);              /* list 1 starts with its second entry, the enhancement picture */
    put_ue (b, 6);              /* pred_weight_table (): weights are 1/64 */
    put_se (b, 0);
    for (i = 0; i < 2; i++) {
      put (b, 3, 2);
      for (c = 0; c < 3; c++) {
        int weight = i ? meta->weight[c].el : meta->weight[c].main;
        int offset = meta->weight[c].offset[i];

        put_se (b, weight - 64);
        put_se (b, c ? offset - 128 + (128 * weight >> 6) : offset);
      }
    }
  }
  put_ue (b, 4);                /* one merge candidate */
  put_se (b, 0);
  put_end (b);
  put_bytes (b, l->skip.data, l->skip.bits / 8);
  put_nal (out, type, layer, s->made_tid, b);
  return FELSHVC_OK;
}

/* Realtek's decoder takes the pictures of both layers from the same 4K buffers, and at least
 * two small ones fit in one. */
static int
realtek_demand (const int has[2])
{
  return has[BL] + (has[EL] + 1) / 2 + DISPLAY_BUFFERS;
}

static void
count_in (FelShvc * s, int layer, int pictures)
{
  int demand;

  s->has[layer] = pictures;
  demand = realtek_demand (s->has);
  s->demand = demand > s->demand ? demand : s->demand;
}

/* The most pictures the layer has with pic and with the picture made after it: now[0] and
 * now[1]. The same choice as hold_pictures () and then forget_pictures () make. */
static void
count_pictures (const FelShvc * s, int layer, const Picture * pic, int now[2])
{
  const Layer *l = &s->layer[layer];
  bool kept[MAX_HELD] = { false };
  int i, k;

  now[0] = 1;
  now[1] = 2;
  for (i = 0; i < pic->rps.n; i++) {
    int64_t poc = pic->poc + pic->rps.ref[i].delta;
    bool again = used_again (s, layer, 1, poc);

    for (k = 0; k < l->n_held && l->held[k].poc != poc; k++);
    if (!again && !pic->rps.ref[i].used)
      continue;
    if (k < l->n_held)
      kept[k] = true;
    now[0]++;
    now[1] += again || (k < l->n_held && l->held[k].waiting);
  }
  for (k = 0; k < l->n_held; k++) {
    now[0] += l->held[k].waiting && !kept[k];
    now[1] += l->held[k].waiting && !kept[k];
  }
}

/* Would Realtek's decoder run out of picture buffers with these two? It would wait for one
 * forever, and the picture stands still. */
static bool
too_many_pictures (FelShvc * s, Picture * const *pic)
{
  int now[2][2], has[2] = { s->has[EL], s->has[BL] }, i, demand;

  count_pictures (s, EL, pic[EL], now[EL]);
  count_pictures (s, BL, pic[BL], now[BL]);
  for (i = 0; i < 4; i++) {     /* in the order in which it gets them */
    has[i % 2 ? BL : EL] = now[i % 2 ? BL : EL][i / 2];
    demand = realtek_demand (has);
    if (demand <= s->realtek_buffers)
      continue;
    snprintf (s->too_many, sizeof s->too_many,
        "it needs %d picture buffers, %d at most: %d pictures in 4K, %d in 1080p, %d on the screen",
        demand, s->realtek_buffers, has[BL], has[EL], DISPLAY_BUFFERS);
    return true;
  }
  return false;
}

static unsigned
picture_buffer_demand (FelShvc * s)
{
  if (!s->webos26)
    return 0;
  if (s->realtek) {
    int demand = s->demand;

    s->demand = 0;
    return demand;
  }

  /* Held base-layer pictures plus the made picture and
   * the buffers used for display. */
  return s->layer[BL].n_held + 1 + DISPLAY_BUFFERS;
}

/* Realtek's decoder takes an RPU only right after a picture of the same layer. */
static int
rpu_layer (const FelShvc * s)
{
  return s->realtek ? BL : EL;
}

/* The unit that shows film frame b: with e the sum, without a copy of the main picture. */
static FelShvcResult
make_picture (FelShvc * s, Held * e, Held * b)
{
  Buffer unit = { 0 }, *rpu = &b->rpu;
  bool sum = e;

  put_aud (&unit);
  if ((e && put_made_picture (s, &unit, EL, e, e->meta) != FELSHVC_OK) ||
      put_made_picture (s, &unit, BL, b, e ? e->meta : NULL) != FELSHVC_OK) {
    clear (&unit);
    return s->result;
  }
  if (e) {
    rpu = e->meta->sum_rpu.bits ? &e->meta->sum_rpu : &e->meta->rpu;
    count_in (s, EL, s->layer[EL].n_held + 1);
  }
  count_in (s, BL, s->layer[BL].n_held + 1);
  if (rpu->failed)
    unit.failed = true;
  if (rpu->bits)
    put_nal (&unit, NAL_RPU, rpu_layer (s), 0, rpu);
  if (e) {
    e->waiting = false;
    free_meta (e->meta);
    e->meta = NULL;
  }
  b->waiting = false;
  clear (&b->rpu);
  if (b->pts > s->last_pts)
    s->last_pts = b->pts;
  return queue_unit (s, &unit, b->pts, false, sum,
      picture_buffer_demand (s));
}

/* Film frames are made in the order in which they are shown. In coding order the
 * finished ones would have to wait in the decoder for the earlier ones, on top of the
 * main pictures that wait for the same reason: with a reorder number of 3 that is more
 * than its 10 buffers, and it stands still. This way it never holds more main pictures
 * than the film allows, and one made picture. all: no more pictures come. */
static FelShvcResult
make_pictures (FelShvc * s, bool all)
{
  Layer *el = &s->layer[EL], *bl = &s->layer[BL];
  uint32_t reorder = bl->sps->order[bl->sps->n_order - 1][1];

  for (;;) {
    Held *e = NULL, *b = NULL;
    uint32_t waiting = 0;
    int i;

    forget_pictures (s, EL);
    forget_pictures (s, BL);
    for (i = 0; i < bl->n_held; i++) {
      if (!bl->held[i].waiting)
        continue;
      waiting++;
      if (!b || bl->held[i].poc < b->poc)
        b = &bl->held[i];
    }
    if (!b || (!all && b->poc > s->next && waiting <= reorder))
      break;
    for (i = 0; i < el->n_held; i++)
      if (el->held[i].waiting && el->held[i].poc == b->poc)
        e = &el->held[i];
    if (!e && s->fel && b->poc >= s->el_from) {
      if (!all)
        break;                  /* the layers are coded in different orders */
      b->waiting = false;
      clear (&b->rpu);
      continue;
    }
    if (b->poc >= s->next)
      s->next = b->poc + 1;
    TRY (make_picture (s, e, b));
  }
  if (!s->fel) {                /* what is left of the enhancement layer */
    int i, n = 0;

    for (i = 0; i < el->n_held; i++)
      if (el->held[i].waiting)
        el->held[n++] = el->held[i];
    el->n_held = n;
  }
  return FELSHVC_OK;
}

/* Go on without the enhancement layer. Film frames that have all of theirs still get it. */
static FelShvcResult
leave_el (FelShvc * s)
{
  s->fel = false;
  if (!*s->reason)
    s->reason = "an access unit without enhancement layer";
  return make_pictures (s, false);
}

/* The same for good, and without what is left of it. */
static FelShvcResult
give_el_up (FelShvc * s)
{
  Layer *el = &s->layer[EL];
  int i;

  s->reason = s->too_many;
  if (!can_lose_el (s))
    return unsupported (s, s->too_many);
  for (i = 0; i < el->n_held; i++) {
    free_meta (el->held[i].meta);
    el->held[i].meta = NULL;
    el->held[i].waiting = false;
  }
  return leave_el (s);
}

/* PPS get their new numbers in the order in which pictures use them. */
static void
use_pps (Layer * l, int pps)
{
  int i;

  for (i = 0; i < l->n_numbers; i++)
    if (l->order[i] == pps)
      return;
  l->order[l->n_numbers++] = pps;
}

/* The parameter sets for these pictures: all of them at a keyframe of the main
 * video, or else the PPS that the decoder doesn't have yet. */
static void
put_sets (FelShvc * s, Buffer * b, Picture * const *pic)
{
  bool all = pic[BL]->irap;
  int layer, i;

  if (all)
    put_bytes (b, s->sets.data, s->sets.bits / 8);
  for (layer = EL; layer <= BL; layer++) {
    Layer *l = &s->layer[layer];

    for (i = 0; pic[layer] && i < pic[layer]->n_slices; i++)
      use_pps (l, pic[layer]->slices[i].pps);
    for (i = 0; i < l->n_numbers; i++) {
      Pps *pps = &l->pps[l->order[i]];

      if (pps->raw.data && (all || (!pps->sent && uses_pps (pic[layer], l->order[i])))) {
        put_pps (s, b, layer, i);
        pps->sent = true;
      }
    }
  }
  if (all)
    put_bytes (b, s->made_sets.data, s->made_sets.bits / 8);
}

/* The time of film frame poc, which may be still to come. */
static int64_t
frame_time (const FelShvc * s, const Picture * known, int64_t poc)
{
  if (known->pts < 0 || s->first_pts < 0)
    return -1;
  if (known->poc == s->number)
    return known->pts;
  return (uint64_t) known->pts +
      (poc - known->poc) * (uint64_t) ((known->pts - s->first_pts) / (known->poc - s->number));
}

/* The next picture of both layers in coding order; pic[EL] can be NULL. */
static FelShvcResult
convert (FelShvc * s, Picture ** pic)
{
  Layer *el = &s->layer[EL], *bl = &s->layer[BL];
  Picture *b = pic[BL], *e;
  Buffer unit = { 0 }, *rpu;

  if (!s->webos26 && b->poc - s->parked_at >= PARK_AGAIN)
    TRY (park_again (s, b->poc, b->pts));
  if (s->realtek && pic[EL] && too_many_pictures (s, pic)) {
    TRY (give_el_up (s));
    pic[EL] = NULL;
  }
  if (pic[EL] && hold_pictures (s, EL, pic[EL]) != FELSHVC_OK) {
    if (!can_lose_el (s))
      return s->result;
    s->result = FELSHVC_OK;
    TRY (leave_el (s));
    pic[EL] = NULL;
  }
  if (hold_pictures (s, BL, b) != FELSHVC_OK) {
    if (!s->fel || !can_lose_el (s))
      return s->result;
    /* maybe there are too many only because they wait for the enhancement layer */
    s->result = FELSHVC_OK;
    if (pic[EL])
      free_meta (el->held[--el->n_held].meta);
    pic[EL] = NULL;
    TRY (leave_el (s));
    TRY (hold_pictures (s, BL, b));
  }
  e = pic[EL];
  rpu = &bl->held[bl->n_held - 1].rpu;
  put_bytes (rpu, s->rpu.data, s->rpu.bits / 8);
  rpu->failed |= s->rpu.failed;

  reserve (&unit, (e ? e->bytes.bits / 8 : 0) + b->bytes.bits / 8 + 4096);
  put_aud (&unit);
  put_sets (s, &unit, pic);
  if (e) {
    put_picture (s, &unit, EL, e);
    count_in (s, EL, el->n_held);
    if (e->poc != b->poc) {     /* the layers are coded in different orders */
      TRY (queue_unit (s, &unit, frame_time (s, b, e->poc), false, true, 0));
      put_aud (&unit);
    }
  } else if (s->realtek && !s->fel && !el->n_held && s->has[EL] > 1) {
    /* Without another picture in layer 0 the decoder would keep the last ones forever. */
    Rps none = { 0 };

    put_grey_picture (s, &unit, EL, b->irap ? NAL_CRA : NAL_TRAIL_R, b->poc, &none);
    count_in (s, EL, 1);
  }
  put_picture (s, &unit, BL, b);
  count_in (s, BL, bl->n_held);
  if (s->realtek && b->irap && rpu->bits)       /* it may be shown, see felshvc_set_realtek () */
    put_nal (&unit, NAL_RPU, rpu_layer (s), 0, rpu);
  TRY (queue_unit (s, &unit, b->pts, s->realtek && b->irap, s->fel && b->poc >= s->el_from, 0));

  if (b->irap) {
    s->main_key = s->main_top = b->poc;
    s->main_after = 0;
  } else if (b->poc > s->main_key) {
    s->main_top = b->poc > s->main_top ? b->poc : s->main_top;
    s->main_after++;
  }
  return make_pictures (s, false);
}

/* Count the film frames from the first pictures of the queues on: from there comes
 * the sum of both layers, or for now only the main video. */
static FelShvcResult
start (FelShvc * s, bool fel)
{
  int layer, i;

  s->made_tid = 1 + (s->layer[EL].sps->sub_layers > s->layer[BL].sps->sub_layers ?
      s->layer[EL].sps->sub_layers : s->layer[BL].sps->sub_layers);
  s->sets.bits = s->made_sets.bits = 0;
  put_vps (s, &s->sets);
  if (s->buffers)
    put_sps (s, &s->sets, LONG_SPS);
  for (layer = EL; layer <= BL; layer++) {
    Layer *l = &s->layer[layer];

    if (fel || layer == BL) {
      int64_t first = l->queue[0]->poc - s->number;

      for (i = 0; i < l->n_queue; i++)
        l->queue[i]->poc -= first;
      l->base -= first;
      l->top -= first;
    }
    l->new_sps = false;
    put_sps (s, &s->sets, layer);
    put_made_pps (s, &s->made_sets, layer);
    l->skip.bits = l->grey.bits = 0;
    put_slice_data (&l->skip, l->sps, false);
    put_slice_data (&l->grey, l->sps, true);
    if (l->skip.failed || l->grey.failed)
      return no_memory (s);
  }
  put_grey_pps (s, &s->made_sets);
  if (s->sets.failed || s->made_sets.failed)
    return no_memory (s);
  s->first_pts = s->last_pts = s->layer[BL].queue[0]->pts;
  s->started = true;
  s->fel = fel;
  s->el_from = s->next = s->number;
  s->reason = fel ? "" : *s->too_many ? s->too_many : "no keyframe of the enhancement layer yet";
  s->parked = INT64_MIN;
  return s->realtek ? FELSHVC_OK : park (s, s->first_pts);
}

/* The enhancement layer comes in while the film runs, at a keyframe of its own
 * that shows film frame first. Its pictures before that one are gone. */
static void
enter_el (FelShvc * s, int64_t first)
{
  Layer *l = &s->layer[EL];
  int64_t shift = first - l->queue[0]->poc;
  int i;

  for (i = 0; i < l->n_queue; i++)
    l->queue[i]->poc += shift;
  l->base += shift;
  l->top += shift;
  l->queue[0]->rps.n = 0;
  s->fel = true;
  s->el_from = first;
  s->reason = "";
}

/* Without a time they count as simultaneous, which they are in a single track. */
static bool
earlier (const Picture * a, const Picture * b)
{
  return a->pts >= 0 && b->pts > a->pts && b->pts - a->pts > SAME_TIME;
}

/* Leading pictures: shown before the keyframe at the head of the queue but sent
 * after it. UNKNOWN while there may be more, BROKEN if one is missing. */
static int
count_leading (const FelShvc * s, const Layer * l)
{
  int i;

  for (i = 1; i < l->n_queue; i++) {
    if (!l->queue[i]->n_slices)
      return BROKEN;
    if (l->queue[i]->poc > l->queue[0]->poc)
      return i - 1;
  }
  return s->draining || i > MAX_LEADING ? i - 1 : UNKNOWN;
}

/* Single track: use the enhancement layer from this keyframe of its own on, if its
 * film frame is certain. Both layers have sent the same number of pictures so far,
 * so it is the next one in the main video too, after its own leading pictures. */
static void
try_el (FelShvc * s, int el_leading, int main_leading)
{
  const Picture *b = s->layer[BL].queue[0];

  if (el_leading < 0)
    return;
  if (b->irap)
    enter_el (s, b->poc - main_leading + el_leading);
  else if (s->main_after && s->main_after == s->main_top - s->main_key)
    enter_el (s, s->main_top + 1 + el_leading);
}

static FelShvcResult
advance (FelShvc * s)
{
  Layer *el = &s->layer[EL], *bl = &s->layer[BL];

  while (el->n_queue && bl->n_queue) {
    Picture *pic[2] = { el->queue[0], bl->queue[0] };
    Picture *e = pic[EL], *b = pic[BL];
    bool drop[2] = { true, true }, resume = s->wrapped && s->opened;
    /* the enhancement layer may come in here */
    bool enter = s->wrapped && !*s->too_many && e->irap && e->meta && e->meta->sum &&
        (s->started ? !s->fel && b->poc > s->number : b->irap);
    int el_leading = count_leading (s, el), leading = count_leading (s, bl);

    /* For that, and for the number of an IDR picture, one must know the pictures
     * behind it. */
    if (leading == UNKNOWN && b->irap && (enter || b->type == NAL_IDR_W_RADL))
      return FELSHVC_OK;
    if (el_leading == UNKNOWN && (enter ||
            (e->type == NAL_IDR_W_RADL && (s->fel || !s->started))))
      return FELSHVC_OK;
    if (s->started && must_look_ahead (s))
      return FELSHVC_OK;

    if (!s->started && resume) {
      if (b->irap) {
        TRY (start (s, enter && el_leading == leading));
        continue;
      }
    } else if (!s->started) {
      /* A keyframe is later than all that was sent before it, so whichever of
       * these two isn't later than the other can't have its match still to come. */
      drop[EL] = !earlier (b, e);
      drop[BL] = !earlier (e, b);
      if (e->irap && b->irap && drop[EL] && drop[BL])
        drop[EL] = drop[BL] = false;
      drop[EL] |= !e->irap;
      drop[BL] |= !b->irap;
      if (!drop[EL] && !drop[BL] && s->wrapped) {
        if (el_leading == BROKEN)
          return unsupported (s, "an access unit without enhancement layer");
        /* One track has one time for both layers. If they are coded in different
         * orders, keyframes that come together can be of different film frames. */
        drop[EL] = drop[BL] = el_leading != leading;
      }
      if (!drop[EL] && !drop[BL]) {
        TRY (start (s, true));
        continue;
      }
      s->searched += drop[EL] + drop[BL];
    } else if (!s->wrapped) {
      /* what was shown before the first keyframe can't be decoded */
      drop[EL] = e->poc < s->number;
      drop[BL] = b->poc < s->number;
      if (!drop[EL] && !drop[BL]) {
        TRY (convert (s, pic));
        drop[EL] = drop[BL] = true;
      }
    } else if (b->poc >= s->number) {
      if (e->meta) {
        s->rpu.bits = 0;
        put_bytes (&s->rpu, e->meta->rpu.data, e->meta->rpu.bits / 8);
      }
      if (enter)
        try_el (s, el_leading, leading);
      if (s->fel && (!e->n_slices || (e->type == NAL_IDR_W_RADL && el_leading == BROKEN) ||
              (e->poc >= s->el_from && !(e->meta && e->meta->sum))))
        TRY (leave_el (s));
      if (!s->fel || e->poc < s->el_from)
        pic[EL] = NULL;
      TRY (convert (s, pic));
    }
    if (drop[EL])
      drop_picture (s, EL);
    if (drop[BL])
      drop_picture (s, BL);
  }
  if (!s->started && !(s->wrapped && s->opened) && s->searched > MAX_SEARCH)
    return unsupported (s, "the layers have no keyframe in common");
  return FELSHVC_OK;
}

/* ---- interface ---- */

/* The next NAL unit from *pos on. */
static bool
next_nal (FelShvc * s, const uint8_t * data, size_t size, size_t *pos,
    const uint8_t ** nal, size_t *nal_size)
{
  size_t at = *pos, end;

  if (s->length_size) {
    uint32_t length = 0;
    int i;

    if (at == size)
      return false;
    if (size - at < (size_t) s->length_size) {
      bad_data (s, "damaged NAL unit length");
      return false;
    }
    for (i = 0; i < s->length_size; i++)
      length = length << 8 | data[at++];
    if (length > size - at) {
      bad_data (s, "damaged NAL unit length");
      return false;
    }
    end = at + length;
    *pos = end;
  } else {
    for (; at + 2 < size && (data[at] || data[at + 1] || data[at + 2] != 1); at++);
    if (at + 2 >= size)
      return false;
    at += 3;
    for (end = at; end + 2 < size; end += data[end + 2] > 1 ? 3 : 1)
      if (!data[end] && !data[end + 1] && data[end + 2] == 1)
        break;
    if (end + 2 >= size)
      end = size;
    *pos = end;
  }
  *nal = data + at;
  *nal_size = end - at;
  return true;
}

FelShvc *
felshvc_new (int length_size)
{
  FelShvc *s = calloc (1, sizeof *s);

  if (s) {
    s->length_size = length_size;
    s->reason = "";
    s->units_end = &s->units;
  }
  return s;
}

void
felshvc_free (FelShvc * s)
{
  int layer, i;

  if (!s)
    return;
  felshvc_flush (s);
  for (layer = EL; layer <= BL; layer++) {
    Layer *l = &s->layer[layer];

    for (i = 0; i < 16; i++)
      free (l->sps_raw[i].data);
    for (i = 0; i < 64; i++)
      free (l->pps_raw[i].data);
    free_sps (l->sps);
    clear (&l->skip);
    clear (&l->grey);
  }
  clear (&s->sets);
  clear (&s->made_sets);
  clear (&s->scratch);
  clear (&s->key);
  clear (&s->rpu);
  free (s);
}

void
felshvc_set_rate (FelShvc * s, uint32_t num, uint32_t denom)
{
  s->rate[0] = denom ? num : 0;
  s->rate[1] = denom;
}

void
felshvc_set_buffers (FelShvc * s, int buffers)
{
  s->buffers = buffers;
}

void
felshvc_set_webos26 (FelShvc * s, bool webos26)
{
  s->webos26 = webos26;
}

void
felshvc_set_realtek (FelShvc * s, int buffers)
{
  s->webos26 = s->realtek = true;
  s->realtek_buffers = buffers;
}

bool
felshvc_fits (const FelShvc * s)
{
  return !*s->too_many;
}

void
felshvc_set_full_area (FelShvc * s, bool full_area)
{
  s->full_area = full_area;
}

FelShvcResult
felshvc_push (FelShvc * s, FelShvcLayer track, const uint8_t * data, size_t size, int64_t pts)
{
  const uint8_t *nal;
  size_t pos = 0, nal_size;

  if (s->result != FELSHVC_OK)
    return s->result;
  while (next_nal (s, data, size, &pos, &nal, &nal_size))
    TRY (parse_nal (s, track, nal, nal_size, pts));
  TRY (s->result);
  TRY (close_picture (s, EL));
  TRY (close_picture (s, BL));
  if (s->wrapped)
    TRY (keep_step (s));
  free_meta (s->meta);
  s->meta = NULL;
  return advance (s);
}

bool
felshvc_pull (FelShvc * s, FelShvcUnit * unit)
{
  Unit *first = s->units;

  if (!first)
    return false;
  *unit = first->unit;
  s->units = first->next;
  if (!s->units)
    s->units_end = &s->units;
  free (first);
  return true;
}

void
felshvc_flush (FelShvc * s)
{
  FelShvcUnit unit;
  int layer, i;

  while (felshvc_pull (s, &unit))
    free (unit.data);
  for (layer = EL; layer <= BL; layer++) {
    Layer *l = &s->layer[layer];

    free_picture (l->open);
    l->open = NULL;
    while (l->n_queue)
      drop_picture (s, layer);
    for (i = 0; i < l->n_held; i++) {
      free_meta (l->held[i].meta);
      clear (&l->held[i].rpu);
    }
    for (i = 0; i < l->n_pps; i++)
      free (l->pps[i].raw.data);
    memset (l->pps, 0, sizeof l->pps);
    for (i = 0; i < 64; i++)
      l->pps_raw[i].index = -1;
    l->new_sps = true;
    l->n_held = l->n_pps = l->n_numbers = 0;
    l->numbered = l->restarted = false;
    l->prev = 0;
  }
  free_meta (s->meta);
  s->meta = NULL;
  s->key.bits = 0;
  if (s->realtek && s->started)
    s->number = s->main_top + 1;
  s->started = s->draining = false;
  s->searched = s->demand = s->has[EL] = s->has[BL] = 0;
  if (s->result == FELSHVC_BAD_DATA) {
    s->result = FELSHVC_OK;
    s->reason = "";
  }
}

FelShvcResult
felshvc_drain (FelShvc * s)
{
  if (s->result == FELSHVC_OK) {
    s->draining = true;
    if (advance (s) == FELSHVC_OK && s->started) {
      s->fel &= !s->wrapped;
      make_pictures (s, true);
    }
  }
  if (s->key.bits)
    TRY (queue_unit (s, &s->key, s->last_pts, true, false, 0));
  return s->result;
}

const char *
felshvc_reason (const FelShvc * s)
{
  return s->reason;
}
