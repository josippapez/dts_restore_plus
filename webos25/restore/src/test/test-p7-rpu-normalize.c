/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Run on the TV with one supplied P7 HEVC RPU NAL (7c 01 19 ...): FEL must
 * read back with the identity mapping, MEL with its own.
 * Exercises the production implementation against LG's native CRC parser.
 * Use --buffer-only for profile selection, buffer sharing and fallback tests
 * that do not need the native library or a Dolby Vision fixture.
 */
#include <gst/gst.h>
#include <stdio.h>
GST_DEBUG_CATEGORY_STATIC (test_debug);
#define GST_CAT_DEFAULT test_debug
#include "../dovi-rpu-normalize.h"

typedef struct {
  guint8 header[316], dm[67396];
  gpointer payload;
  gint payload_size;
  gint calls;
} Parsed;

static void
read_callback (gpointer ctx, gint event, gpointer sequence, guint8 *header,
    gpointer payload, gint size, guint8 *dm, gint dm_size, gint error)
{
  Parsed *p = ctx;
  g_assert_cmpint (event, ==, 0);
  g_assert_cmpint (size, >=, 0);
  g_assert_cmpint (dm_size, ==, sizeof p->dm);
  memcpy (p->header, header, sizeof p->header);
  memcpy (p->dm, dm, sizeof p->dm);
  p->payload = payload;
  p->payload_size = size;
  p->calls++;
}

static gpointer
reader (DoviNormalize *api, Parsed *parsed)
{
  gint (*query) (gpointer) = dlsym (api->library, "dv_md_parser_mem_query");
  gint (*init) (gpointer, gpointer) = dlsym (api->library, "dv_md_parser_init");
  DoviNativeConf conf = { 0 };
  gint size;
  gpointer handle;
  conf.callback = read_callback;
  conf.context = parsed;
  conf.flags[0] = 1;
  conf.flags[1] = 2;
  conf.flags[5] = 1;
  conf.flags[6] = 1;
  size = query (&conf);
  g_assert_true (size == 17354416 || size == 17082016);
  handle = g_malloc0 (size);
  g_assert_cmpint (init (handle, &conf), ==, 0);
  return handle;
}

static void
read_nal (DoviNormalize *api, gpointer handle, const guint8 *nal, gsize size)
{
  GByteArray *native;

  g_assert_cmpuint (size, >=, 3);
  g_assert_cmpuint (size, <=, 65536);
  g_assert_cmpmem (nal, 2, "\x7c\x01", 2);
  native = g_byte_array_new ();
  g_byte_array_append (native, (const guint8 *) "\0\0\0\1", 4);
  g_byte_array_append (native, nal + 2, size - 2);
  g_assert_cmpint (api->process (handle, 0, NULL, native->data, native->len, 1), ==, 0);
  g_byte_array_unref (native);
}

static GBytes *
fixture (DoviNormalize *api, Parsed *original, gint area)
{
  Parsed p = *original;
  gpointer sample[3], bytes = NULL;
  gint size, i, count = 0;
  GByteArray *nal;
  /* Generate absent, nonzero and explicit-zero L5 using the stock writer. */
  for (i = 0; i < p.dm[74]; i++) {
    guint8 *block = p.dm + 76 + 264 * i;
    if (block[4] != 5) {
      memmove (p.dm + 76 + 264 * count, block, 264);
      count++;
    }
  }
  if (area >= 0) {
    guint8 *block;
    g_assert_cmpint (count, <, G_MAXUINT8);
    block = p.dm + 76 + 264 * count++;
    memset (block, 0, 264);
    GST_WRITE_UINT32_LE (block, 7);
    block[4] = 5;
    GST_WRITE_UINT16_LE (block + api->l5_off + 4, area);
    GST_WRITE_UINT16_LE (block + api->l5_off + 6, area);
  }
  p.dm[74] = count;
  p.header[6] = 1;
  p.header[26] = 0;
  sample[0] = p.header; sample[1] = p.payload; sample[2] = p.dm;
  g_assert_cmpint (api->write (api->writer, sample, &bytes, &size), >=, 0);
  g_assert_cmpint (size, >, 5);
  nal = g_byte_array_new ();
  g_byte_array_append (nal, (const guint8 *) "\x7c\x01", 2);
  g_byte_array_append (nal, (guint8 *) bytes + 4, size - 4);
  return g_byte_array_free_to_bytes (nal);
}

/* What the reader sees in the normalized RPU: FEL pivots and pieces are the
 * identity mapping, MEL ones are the stream's own. */
static void
check_mapping (const Parsed *original, const Parsed *p)
{
  guint8 header[316], *payload;
  const guint8 *read = p->payload;

  if (original->payload_size != DOVI_PAYLOAD_SIZE)
    return;
  g_assert_cmpint (p->payload_size, ==, DOVI_PAYLOAD_SIZE);
  payload = g_malloc (DOVI_PAYLOAD_SIZE);
  memcpy (header, original->header, sizeof header);
  memcpy (payload, original->payload, DOVI_PAYLOAD_SIZE);
  if (dovi_payload_fel (header, payload))
    dovi_identity_mapping (header, payload);
  g_assert_cmpint (p->header[21], ==, header[21]);
  g_assert_cmpmem (p->header + 38, 234 - 38, header + 38, 234 - 38);
  g_assert_cmpmem (read, 3 * 15, payload, 3 * 15);
  g_assert_cmpmem (read + DOVI_PIECES, 3 * 15 * 180, payload + DOVI_PIECES,
      3 * 15 * 180);
  g_assert_cmpmem (read + DOVI_PIECE_OFFSETS, 3 * 15 * 4,
      payload + DOVI_PIECE_OFFSETS, 3 * 15 * 4);
  g_free (payload);
}

static void
check (DoviNormalize *api, Parsed *original, GstElement *element,
    GBytes *nal, gboolean annex_b, gint area)
{
  gsize size;
  const guint8 *data = g_bytes_get_data (nal, &size);
  GstBuffer *input = gst_buffer_new_allocate (NULL, size + 4, NULL), *output;
  GstMapInfo map;
  Parsed p = { 0 };
  gpointer handle = reader (api, &p);
  guint8 prefix[4] = { 0, 0, 0, 1 };
  gboolean found = FALSE;
  guint i;
  if (!annex_b) GST_WRITE_UINT32_BE (prefix, size);
  gst_buffer_fill (input, 0, prefix, 4);
  gst_buffer_fill (input, 4, data, size);
  GST_BUFFER_PTS (input) = 123456;
  GST_BUFFER_DURATION (input) = 41708333;
  GST_BUFFER_FLAG_SET (input, GST_BUFFER_FLAG_DISCONT);
  output = dovi_normalize_buffer (element, input, annex_b, 4);
  g_assert_nonnull (output);
  g_assert_cmpuint (GST_BUFFER_PTS (output), ==, GST_BUFFER_PTS (input));
  g_assert_cmpuint (GST_BUFFER_DURATION (output), ==, GST_BUFFER_DURATION (input));
  g_assert_true (GST_BUFFER_FLAG_IS_SET (output, GST_BUFFER_FLAG_DISCONT));
  gst_buffer_map (output, &map, GST_MAP_READ);
  if (!annex_b) g_assert_cmpuint (GST_READ_UINT32_BE (map.data), ==, map.size - 4);
  read_nal (api, handle, map.data + 4, map.size - 4);
  g_assert_cmpint (p.calls, ==, 1);
  g_assert_cmpint (p.header[22], ==, 1);
  check_mapping (original, &p);
  /* Color matrices, signal range, mastering luminance and scene metadata. */
  g_assert_cmpmem (p.dm, 74, original->dm, 74);
  for (i = 0; i < p.dm[74]; i++) {
    guint8 *block = p.dm + 76 + 264 * i;
    if (block[4] == 5) {
      if (api->l5_off == 8)
        g_assert_cmpint (block[5], ==, 0);
      g_assert_cmpuint (GST_READ_UINT16_LE (block + api->l5_off), ==, 0);
      g_assert_cmpuint (GST_READ_UINT16_LE (block + api->l5_off + 2), ==, 0);
      g_assert_cmpuint (GST_READ_UINT16_LE (block + api->l5_off + 4), ==, area);
      g_assert_cmpuint (GST_READ_UINT16_LE (block + api->l5_off + 6), ==, area);
      found = TRUE;
    }
  }
  g_assert_true (found);
  api->destroy (handle); g_free (handle);
  gst_buffer_unmap (output, &map);
  gst_buffer_unref (output); gst_buffer_unref (input);
}

/* The first RPU of the AVS Forum FEL test clip as librpu_m hands it to the
 * callback (nonzero header bytes and payload s32), and what the reader makes
 * of the RPU dovi_tool -m 2 writes for it. */
static const guint32 fel_header[][2] = {
  { 0, 2 }, { 2, 18 }, { 4, 1 }, { 6, 1 }, { 10, 23 }, { 13, 1 }, { 15, 10 },
  { 16, 10 }, { 17, 12 }, { 21, 1 }, { 25, 1 }, { 38, 9 }, { 39, 2 },
  { 40, 2 }, { 44, 128 }, { 46, 128 }, { 48, 128 }, { 50, 128 }, { 52, 128 },
  { 54, 128 }, { 56, 128 }, { 58, 127 }, { 76, 255 }, { 77, 3 },
  { 108, 255 }, { 109, 3 }, { 140, 128 }, { 143, 1 }, { 144, 128 },
  { 145, 1 }, { 147, 2 }, { 148, 128 }, { 149, 2 }, { 151, 3 }, { 152, 128 },
  { 153, 3 }, { 154, 255 }, { 155, 3 }, { 172, 255 }, { 173, 3 },
  { 204, 255 }, { 205, 3 }, { 243, 2 }, { 246, 255 }, { 247, 3 },
  { 278, 255 }, { 279, 3 }, { 309, 1 }, { 310, 1 }
};
static const guint32 fel_payload[][2] = {
  { 12, 16777216 }, { 28, 65536 }, { 92, 1 }, { 108, 1 }, { 144, 1 },
  { 160, 1 }, { 196, 1 }, { 212, 1 }, { 248, 1 }, { 264, 1 }, { 300, 1 },
  { 316, 1 }, { 352, 1 }, { 368, 1 }, { 404, 1 }, { 420, 1 }, { 456, 1 },
  { 472, 1 }, { 2792, 3 }, { 2892, 6391320 }, { 2920, 3195660 },
  { 2948, 1597830 }, { 5492, 3 }, { 5596, 6391320 }, { 5624, 3195660 },
  { 5652, 1597830 }, { 26740, 512 }, { 26748, 1048576 }, { 26756, 2048 },
  { 26768, 512 }, { 26776, 1048576 }, { 26784, 2048 }, { 26796, 512 },
  { 26804, 1048576 }, { 26812, 2048 }, { 28320, 92 }, { 28324, 144 },
  { 28328, 196 }, { 28332, 248 }, { 28336, 300 }, { 28340, 352 },
  { 28344, 404 }, { 28348, 456 }, { 28380, 2792 }, { 28440, 5492 },
  { 28532, 26740 }, { 28536, 26768 }, { 28540, 26796 }
};
static const guint32 p81_header[][2] = {
  { 0, 2 }, { 2, 18 }, { 4, 1 }, { 6, 1 }, { 10, 23 }, { 13, 1 }, { 15, 10 },
  { 16, 10 }, { 17, 12 }, { 22, 1 }, { 25, 1 }, { 38, 2 }, { 39, 2 },
  { 40, 2 }, { 44, 255 }, { 45, 3 }, { 76, 255 }, { 77, 3 }, { 108, 255 },
  { 109, 3 }, { 140, 255 }, { 141, 3 }, { 172, 255 }, { 173, 3 },
  { 204, 255 }, { 205, 3 }, { 309, 1 }, { 310, 1 }
};
static const guint32 p81_payload[][2] = {
  { 92, 1 }, { 108, 1 }, { 872, 1 }, { 888, 1 }, { 1652, 1 }, { 1668, 1 },
  { 28320, 92 }, { 28380, 872 }, { 28440, 1652 }
};

static void
load_pairs (guint8 *data, gsize size, const guint32 (*pairs)[2], guint count,
    gboolean bytes)
{
  guint i;

  memset (data, 0, size);
  for (i = 0; i < count; i++) {
    if (bytes)
      data[pairs[i][0]] = pairs[i][1];
    else
      GST_WRITE_UINT32_LE (data + pairs[i][0], pairs[i][1]);
  }
}

static void
load_fel (guint8 *header, guint8 *payload)
{
  load_pairs (header, 316, fel_header, G_N_ELEMENTS (fel_header), TRUE);
  load_pairs (payload, DOVI_PAYLOAD_SIZE, fel_payload,
      G_N_ELEMENTS (fel_payload), FALSE);
}

/* That FEL RPU with one header byte or one payload s32 changed. */
static gboolean
fel_changed (gboolean in_header, guint at, guint32 value)
{
  guint8 header[316], *payload = g_malloc (DOVI_PAYLOAD_SIZE);
  gboolean fel;

  load_fel (header, payload);
  if (in_header)
    header[at] = value;
  else
    GST_WRITE_UINT32_LE (payload + at, value);
  fel = dovi_payload_fel (header, payload);
  g_free (payload);
  return fel;
}

static void
check_fel_mapping (void)
{
  static const guint32 mel[7] = { 0, 1, 0, 0, 0, 0, 0 };
  guint8 header[316], p81[316];
  guint8 *payload = g_malloc (DOVI_PAYLOAD_SIZE);
  guint8 *expected = g_malloc (DOVI_PAYLOAD_SIZE);
  guint c, i;

  /* The identity mapping gives what the reader makes of dovi_tool's RPU,
   * which has the same layout but is no longer FEL. */
  load_fel (header, payload);
  load_pairs (p81, sizeof p81, p81_header, G_N_ELEMENTS (p81_header), TRUE);
  load_pairs (expected, DOVI_PAYLOAD_SIZE, p81_payload,
      G_N_ELEMENTS (p81_payload), FALSE);
  g_assert_true (dovi_payload_fel (header, payload));
  header[22] = 1; /* the callback's disable_residual_flag */
  dovi_identity_mapping (header, payload);
  g_assert_cmpmem (header, sizeof header, p81, sizeof p81);
  g_assert_cmpmem (payload, DOVI_PAYLOAD_SIZE, expected, DOVI_PAYLOAD_SIZE);
  g_assert_false (dovi_payload_fel (header, payload));

  /* MEL keeps its mapping; one FEL component is enough. */
  load_fel (header, payload);
  for (c = 0; c < 3; c++)
    for (i = 0; i < G_N_ELEMENTS (mel); i++)
      GST_WRITE_UINT32_LE (payload + DOVI_NLQ + 7 * 4 * c + 4 * i, mel[i]);
  g_assert_false (dovi_payload_fel (header, payload));
  GST_WRITE_UINT32_LE (payload + DOVI_NLQ + 7 * 4 * 2, 512);
  g_assert_true (dovi_payload_fel (header, payload));

  /* Not this layout: a piece past the count, a counted piece missing or
   * elsewhere, an unknown method, the NLQ elsewhere or absent. */
  g_assert_true (fel_changed (FALSE, 0, 0));
  g_assert_false (fel_changed (TRUE, 38, 8));
  g_assert_false (fel_changed (TRUE, 38, 10));
  g_assert_false (fel_changed (FALSE, DOVI_PIECE_OFFSETS + 12, 249));
  g_assert_false (fel_changed (FALSE, 12, 0x02000000)); /* mapping_idc[1][0] */
  g_assert_false (fel_changed (FALSE, DOVI_NLQ_OFFSETS + 8,
          DOVI_NLQ + 7 * 4 * 2 + 4));
  g_assert_false (fel_changed (FALSE, DOVI_NLQ_OFFSETS + 8, 0));
  g_free (payload);
  g_free (expected);
}

typedef struct {
  DoviNormalize *state;
  guint *calls;
} MockRpu;

static gint
mock_process (gpointer opaque, gint type, gpointer context, gpointer data,
    gint size, gint flush)
{
  MockRpu *mock = opaque;
  const guint8 *native = data;
  const guint8 rewritten[] = { 0x7c, 0x01, 0x19, 0x44, 0x55 };

  (*mock->calls)++;
  g_assert_cmpint (size, ==, 6);
  g_assert_cmpmem (native, 5, "\0\0\0\1\x19", 5);
  if (native[5] == 0xff)
    return -1;
  g_byte_array_append (mock->state->output, rewritten, sizeof rewritten);
  return 0;
}

static void
install_mock (GstElement *element, guint *calls)
{
  DoviNormalize *state = g_new0 (DoviNormalize, 1);
  MockRpu *mock = g_new (MockRpu, 1);

  mock->state = state;
  mock->calls = calls;
  state->parser = mock;
  state->process = mock_process;
  state->output = g_byte_array_new ();
  g_object_set_qdata_full (G_OBJECT (element), dovi_state_key (), state,
      dovi_normalize_free);
}

static void
add_bytes (GstBuffer *buffer, const guint8 *data, gsize size)
{
  gst_buffer_append_memory (buffer, gst_memory_new_wrapped (
          GST_MEMORY_FLAG_READONLY, (gpointer) data, size, 0, size, NULL, NULL));
}

static void
assert_bytes (GstBuffer *buffer, const guint8 *expected, gsize size)
{
  guint8 *actual = g_malloc (size);

  g_assert_cmpuint (gst_buffer_get_size (buffer), ==, size);
  g_assert_cmpuint (gst_buffer_extract (buffer, 0, actual, size), ==, size);
  g_assert_cmpmem (actual, size, expected, size);
  g_free (actual);
}

static void
check_splice (gboolean annex_b)
{
  const guint8 annex_head[] = { 0, 0, 0, 1, 0x26, 1, 0x80 };
  const guint8 packet_head[] = { 0, 3, 0x26, 1, 0x80 };
  const guint8 annex_rpu[] = { 0, 0, 1, 0x7c, 1, 0x19, 0x10, 0, 0 };
  const guint8 packet_rpu[] = { 0, 4, 0x7c, 1, 0x19, 0x10 };
  const guint8 annex_tail[] = { 0, 0, 0, 1, 0x48, 1 };
  const guint8 packet_tail[] = { 0, 2, 0x48, 1 };
  const guint8 annex_expected[] = {
    0, 0, 0, 1, 0x26, 1, 0x80, 0, 0, 1, 0x7c, 1, 0x19, 0x44, 0x55,
    0, 0, 0, 0, 0, 1, 0x48, 1
  };
  const guint8 packet_expected[] = {
    0, 3, 0x26, 1, 0x80, 0, 5, 0x7c, 1, 0x19, 0x44, 0x55,
    0, 2, 0x48, 1
  };
  const guint8 *head = annex_b ? annex_head : packet_head;
  const guint8 *rpu = annex_b ? annex_rpu : packet_rpu;
  const guint8 *tail = annex_b ? annex_tail : packet_tail;
  gsize head_size = annex_b ? sizeof annex_head : sizeof packet_head;
  gsize rpu_size = annex_b ? sizeof annex_rpu : sizeof packet_rpu;
  gsize tail_size = annex_b ? sizeof annex_tail : sizeof packet_tail;
  GstElement *element = gst_bin_new (NULL);
  GstCaps *reference = gst_caps_new_empty_simple ("timestamp/x-test");
  GstBuffer *input = gst_buffer_new (), *output;
  GstReferenceTimestampMeta *meta;
  guint calls = 0;

  add_bytes (input, head, head_size);
  output = dovi_normalize_buffer (element, input, annex_b, 2);
  g_assert_true (output == input);
  g_assert_null (g_object_get_qdata (G_OBJECT (element), dovi_state_key ()));
  gst_buffer_unref (output);

  install_mock (element, &calls);
  /* Split both prefixes across memory boundaries and preserve Annex B padding. */
  add_bytes (input, rpu, 1);
  add_bytes (input, rpu + 1, rpu_size - 1);
  add_bytes (input, tail, 1);
  add_bytes (input, tail + 1, tail_size - 1);
  GST_BUFFER_PTS (input) = 123;
  GST_BUFFER_DTS (input) = 45;
  GST_BUFFER_DURATION (input) = 67;
  GST_BUFFER_OFFSET (input) = 89;
  GST_BUFFER_OFFSET_END (input) = 99;
  GST_BUFFER_FLAG_SET (input, GST_BUFFER_FLAG_DISCONT);
  gst_buffer_add_reference_timestamp_meta (input, reference, 456, 789);

  output = dovi_normalize_buffer (element, input, annex_b, 2);
  g_assert_true (output != input);
  g_assert_cmpuint (calls, ==, 1);
  g_assert_true (gst_buffer_peek_memory (output, 0) ==
      gst_buffer_peek_memory (input, 0));
  assert_bytes (output, annex_b ? annex_expected : packet_expected,
      annex_b ? sizeof annex_expected : sizeof packet_expected);
  g_assert_cmpuint (GST_BUFFER_PTS (output), ==, 123);
  g_assert_cmpuint (GST_BUFFER_DTS (output), ==, 45);
  g_assert_cmpuint (GST_BUFFER_DURATION (output), ==, 67);
  g_assert_cmpuint (GST_BUFFER_OFFSET (output), ==, 89);
  g_assert_cmpuint (GST_BUFFER_OFFSET_END (output), ==, 99);
  g_assert_true (GST_BUFFER_FLAG_IS_SET (output, GST_BUFFER_FLAG_DISCONT));
  meta = gst_buffer_get_reference_timestamp_meta (output, reference);
  g_assert_nonnull (meta);
  g_assert_cmpuint (meta->timestamp, ==, 456);
  g_assert_cmpuint (meta->duration, ==, 789);

  gst_buffer_unref (output);
  gst_buffer_unref (input);
  gst_caps_unref (reference);
  gst_object_unref (element);
}

static void
check_fail_open (void)
{
  const guint8 good[] = { 4, 0x7c, 1, 0x19, 0x10 };
  const guint8 bad[] = { 4, 0x7c, 1, 0x19, 0xff };
  GstElement *element = gst_bin_new (NULL);
  GstBuffer *input = gst_buffer_new (), *next = gst_buffer_new (), *output;
  guint calls = 0;

  install_mock (element, &calls);
  add_bytes (input, good, sizeof good);
  add_bytes (input, bad, sizeof bad);
  add_bytes (next, good, sizeof good);

  /* A successful rewrite preceding a failure must be discarded as well. */
  output = dovi_normalize_buffer (element, input, FALSE, 1);
  g_assert_true (output == input);
  g_assert_cmpuint (calls, ==, 2);
  gst_buffer_unref (output);
  output = dovi_normalize_buffer (element, next, FALSE, 1);
  g_assert_true (output == next);
  g_assert_cmpuint (calls, ==, 2);
  gst_buffer_unref (output);
  g_assert_true (g_object_get_qdata (G_OBJECT (element), dovi_state_key ()) ==
      &dovi_disabled_state);

  /* A new stream resets the failure latch and attempts normalization again. */
  g_object_set_qdata_full (G_OBJECT (element), dovi_state_key (), NULL, NULL);
  install_mock (element, &calls);
  output = dovi_normalize_buffer (element, next, FALSE, 1);
  g_assert_true (output != next);
  g_assert_cmpuint (calls, ==, 3);
  gst_buffer_unref (output);
  gst_buffer_unref (next);
  gst_buffer_unref (input);
  gst_object_unref (element);
}

/* Stands in for LG's rpu_write: records the L5 blocks it is handed. */
static guint16 written_area[4];
static gint written_l5;
static gint mock_write_l5_off = 8;

static gint
mock_write (gpointer writer, gpointer sample, gpointer *bytes, gint *length)
{
  static guint8 rpu[] = { 0, 0, 0, 1, 0x19, 0x10 };
  guint8 *dm = ((gpointer *) sample)[2];
  guint i;

  written_l5 = 0;
  for (i = 0; i < dm[74]; i++) {
    guint8 *block = dm + 76 + 264 * i;
    if (block[4] == 5) {
      memcpy (written_area, block + mock_write_l5_off, sizeof written_area);
      written_l5++;
    }
  }
  *bytes = rpu;
  *length = sizeof rpu;
  return 0;
}

/* The full-frame opt-in zeroes present L5 areas and keeps added ones at 0;
 * without it the area passes through and a missing L5 repeats the last one. */
static void
check_l5_full (gboolean l5_full, gint l5_off)
{
  DoviNormalize s = { 0 };
  guint8 header[316] = { 0 }, *dm = g_malloc0 (67396), *block = dm + 76;
  guint8 payload[4] = { 0 };

  mock_write_l5_off = l5_off;
  s.write = mock_write;
  s.dm = g_malloc0 (67396);
  s.output = g_byte_array_new ();
  s.l5_full = l5_full;
  s.l5_off = l5_off;
  dm[74] = 1;
  GST_WRITE_UINT32_LE (block, 7);
  block[4] = 5;
  GST_WRITE_UINT16_LE (block + l5_off + 4, 72);
  GST_WRITE_UINT16_LE (block + l5_off + 6, 72);
  dovi_native_callback (&s, 0, NULL, header, payload, sizeof payload, dm, 67396, 0);
  g_assert_false (s.failed);
  g_assert_cmpint (written_l5, ==, 1);
  g_assert_cmpuint (written_area[2], ==, l5_full ? 0 : 72);
  g_assert_cmpuint (written_area[3], ==, l5_full ? 0 : 72);
  /* The next RPU carries no L5: the stream's last area is written for it. */
  dm[74] = 0;
  dovi_native_callback (&s, 0, NULL, header, payload, sizeof payload, dm, 67396, 0);
  g_assert_false (s.failed);
  g_assert_cmpint (written_l5, ==, 1);
  g_assert_cmpuint (written_area[2], ==, l5_full ? 0 : 72);
  g_assert_cmpuint (written_area[3], ==, l5_full ? 0 : 72);
  g_assert_cmpuint (s.frames, ==, 2);
  g_free (s.dm);
  g_byte_array_unref (s.output);
  g_free (dm);
}

#ifdef DOVI_STRIP_EL
static void
check_el_strip (void)
{
  /* Annex B: BL + EL (NAL 63: 0x7e 0x01) + RPU (NAL 62: 0x7c 0x01) + tail. */
  const guint8 ab_bl[]   = { 0, 0, 0, 1, 0x26, 1, 0x80 };
  const guint8 ab_el[]   = { 0, 0, 0, 1, 0x7e, 1, 0xaa, 0xbb };
  const guint8 ab_rpu[]  = { 0, 0, 1, 0x7c, 1, 0x19, 0x10 };
  const guint8 ab_bad[]  = { 0, 0, 1, 0x7c, 1, 0x19, 0xff };
  const guint8 ab_tail[] = { 0, 0, 0, 1, 0x48, 1 };
  const guint8 ab_exp[]  = {
    0, 0, 0, 1, 0x26, 1, 0x80,
    0, 0, 1, 0x7c, 1, 0x19, 0x44, 0x55,
    0, 0, 0, 1, 0x48, 1
  };
  /* hvc1 (2-byte length prefix): BL + EL + RPU + tail. */
  const guint8 hv_bl[]   = { 0, 3, 0x26, 1, 0x80 };
  const guint8 hv_el[]   = { 0, 4, 0x7e, 1, 0xaa, 0xbb };
  const guint8 hv_rpu[]  = { 0, 4, 0x7c, 1, 0x19, 0x10 };
  const guint8 hv_bad[]  = { 0, 4, 0x7c, 1, 0x19, 0xff };
  const guint8 hv_tail[] = { 0, 2, 0x48, 1 };
  const guint8 hv_exp[]  = {
    0, 3, 0x26, 1, 0x80,
    0, 5, 0x7c, 1, 0x19, 0x44, 0x55,
    0, 2, 0x48, 1
  };
  GstElement *element = gst_bin_new (NULL);
  GstBuffer *input, *output;
  guint calls = 0;

  install_mock (element, &calls);

  /* 1. Annex B: EL stripped, RPU rewritten. */
  input = gst_buffer_new ();
  add_bytes (input, ab_bl, sizeof ab_bl);
  add_bytes (input, ab_el, sizeof ab_el);
  add_bytes (input, ab_rpu, sizeof ab_rpu);
  add_bytes (input, ab_tail, sizeof ab_tail);
  output = dovi_normalize_buffer (element, input, TRUE, 2);
  g_assert_true (output != input);
  g_assert_cmpuint (calls, ==, 1);
  assert_bytes (output, ab_exp, sizeof ab_exp);
  gst_buffer_unref (output);
  gst_buffer_unref (input);

  /* 2. Annex B: EL-only AU (no RPU) still strips EL. */
  input = gst_buffer_new ();
  add_bytes (input, ab_bl, sizeof ab_bl);
  add_bytes (input, ab_el, sizeof ab_el);
  output = dovi_normalize_buffer (element, input, TRUE, 2);
  g_assert_true (output != input);
  g_assert_cmpuint (calls, ==, 1);
  assert_bytes (output, ab_bl, sizeof ab_bl);
  gst_buffer_unref (output);
  gst_buffer_unref (input);

  /* 3. hvc1: EL stripped, RPU rewritten. */
  input = gst_buffer_new ();
  add_bytes (input, hv_bl, sizeof hv_bl);
  add_bytes (input, hv_el, sizeof hv_el);
  add_bytes (input, hv_rpu, sizeof hv_rpu);
  add_bytes (input, hv_tail, sizeof hv_tail);
  output = dovi_normalize_buffer (element, input, FALSE, 2);
  g_assert_true (output != input);
  g_assert_cmpuint (calls, ==, 2);
  assert_bytes (output, hv_exp, sizeof hv_exp);
  gst_buffer_unref (output);
  gst_buffer_unref (input);

  /* 4. Fail-open (Annex B): failing RPU after EL keeps the original AU intact. */
  input = gst_buffer_new ();
  add_bytes (input, ab_bl, sizeof ab_bl);
  add_bytes (input, ab_el, sizeof ab_el);
  add_bytes (input, ab_bad, sizeof ab_bad);
  output = dovi_normalize_buffer (element, input, TRUE, 2);
  g_assert_true (output == input);
  g_assert_cmpuint (calls, ==, 3);
  g_assert_true (g_object_get_qdata (G_OBJECT (element), dovi_state_key ()) ==
      &dovi_disabled_state);
  gst_buffer_unref (output);
  gst_buffer_unref (input);

  /* 5. Fail-open (hvc1): reset latch, failing RPU after EL keeps original AU. */
  g_object_set_qdata_full (G_OBJECT (element), dovi_state_key (), NULL, NULL);
  install_mock (element, &calls);
  input = gst_buffer_new ();
  add_bytes (input, hv_bl, sizeof hv_bl);
  add_bytes (input, hv_el, sizeof hv_el);
  add_bytes (input, hv_bad, sizeof hv_bad);
  output = dovi_normalize_buffer (element, input, FALSE, 2);
  g_assert_true (output == input);
  g_assert_cmpuint (calls, ==, 4);
  g_assert_true (g_object_get_qdata (G_OBJECT (element), dovi_state_key ()) ==
      &dovi_disabled_state);
  gst_buffer_unref (output);
  gst_buffer_unref (input);

  gst_object_unref (element);
}
#endif

int main (int argc, char **argv)
{
  DoviNormalize *api;
  Parsed original = { 0 };
  gpointer handle;
  gchar *data;
  gsize size;
  GBytes *absent, *bars, *zero;
  GstElement *element;
  gboolean fel;
  gst_init (&argc, &argv);
  GST_DEBUG_CATEGORY_INIT (test_debug, "p7-rpu-test", 0, "P7 RPU test");
  check_splice (TRUE);
  check_splice (FALSE);
  check_fail_open ();
  check_fel_mapping ();
  check_l5_full (FALSE, 8);
  check_l5_full (TRUE, 8);
  check_l5_full (FALSE, 6);
  check_l5_full (TRUE, 6);
#ifdef DOVI_STRIP_EL
  check_el_strip ();
#endif
  /* The assembly marker does not change which profile needs normalization. */
  {
    gint profile, compositor;
    for (profile = 4; profile <= 8; profile++) {
      for (compositor = 0; compositor <= 1; compositor++) {
        GstStructure *caps = gst_structure_new ("video/x-h265",
            "dolby-vision", G_TYPE_BOOLEAN, TRUE,
            "dolby-vision-profile", G_TYPE_INT, profile,
            "need-compositor", G_TYPE_BOOLEAN, compositor, NULL);
        g_assert_cmpint (dovi_bl_rpu_required (caps), ==, profile == 7);
        /* The full-frame opt-in adds profile 8 and only profile 8. */
        g_assert_cmpint (dovi_l5_full_required (caps, TRUE), ==, profile == 8);
        g_assert_false (dovi_l5_full_required (caps, FALSE));
        gst_structure_set (caps, "dolby-vision", G_TYPE_BOOLEAN, FALSE, NULL);
        g_assert_false (dovi_bl_rpu_required (caps));
        g_assert_false (dovi_l5_full_required (caps, TRUE));
        gst_structure_free (caps);
      }
    }
  }
  if (argc == 2 && g_str_equal (argv[1], "--buffer-only")) {
    puts ("PASS: P7 Annex B and packetized splicing, memory sharing, metadata, "
        "stream fallback, FEL mapping layout and full-frame L5");
    return 0;
  }
  if (argc == 3 && g_str_equal (argv[1], "--mock-size")) {
    gint expect_off = atoi (argv[2]);
    api = dovi_normalize_create ();
    if (expect_off <= 0) {
      g_assert_null (api);
    } else {
      g_assert_nonnull (api);
      g_assert_cmpint (api->l5_off, ==, expect_off);
      dovi_normalize_free (api);
    }
    puts ("PASS: P7 native parser size and L5 offset selection");
    return 0;
  }
  if (argc != 2) {
    g_printerr ("Usage: %s P7_HEVC_RPU_NAL | --buffer-only\n", argv[0]);
    return 2;
  }
  g_assert_true (g_file_get_contents (argv[1], &data, &size, NULL));
  api = dovi_normalize_create ();
  g_assert_nonnull (api);
  handle = reader (api, &original);
  read_nal (api, handle, (guint8 *) data, size);
  g_assert_cmpint (original.calls, ==, 1);
  g_assert_cmpint (original.header[22], ==, 0); /* actually dual layer */
  if (api->l5_off == 8)
    g_assert_cmpint (original.payload_size, ==, DOVI_PAYLOAD_SIZE);
  fel = original.payload_size == DOVI_PAYLOAD_SIZE &&
      dovi_payload_fel (original.header, original.payload);
  absent = fixture (api, &original, -1);
  bars = fixture (api, &original, 140);
  zero = fixture (api, &original, 0);
  element = gst_bin_new ("stream-one");
  check (api, &original, element, absent, TRUE, 0);
  check (api, &original, element, bars, TRUE, 140);
  check (api, &original, element, absent, TRUE, 140);
  check (api, &original, element, zero, TRUE, 0);
  check (api, &original, element, absent, FALSE, 0);
  gst_object_unref (element);
  element = gst_bin_new ("stream-two");
  check (api, &original, element, bars, FALSE, 140);
  /* Same parser object, new STREAM_START: per-stream state must be destroyed. */
  g_object_set_qdata_full (G_OBJECT (element), dovi_state_key (), NULL, NULL);
  check (api, &original, element, absent, FALSE, 0);
  gst_object_unref (element);
  /* Full-frame opt-in read when the stream started: every area becomes 0. */
  element = gst_bin_new ("stream-three");
  g_object_set_data (G_OBJECT (element), DOVI_L5_FULL_KEY, GINT_TO_POINTER (TRUE));
  check (api, &original, element, bars, TRUE, 0);
  check (api, &original, element, absent, TRUE, 0);
  check (api, &original, element, bars, FALSE, 0);
  gst_object_unref (element);
  api->destroy (handle); g_free (handle);
  dovi_normalize_free (api);
  g_bytes_unref (absent); g_bytes_unref (bars); g_bytes_unref (zero); g_free (data);
  printf ("PASS: P7 profile selection, residual flag, %s, native CRC, "
      "active area, full-frame L5 and buffer metadata\n",
      fel ? "FEL identity mapping" : "MEL mapping kept");
  return 0;
}
