/* SPDX-License-Identifier: LGPL-2.1-or-later
 * dovi-rpu-own.h: which conversion a stream gets, and what it does to a picture's buffer.
 * Usage: test-dovi-rpu-own p7-rpu/rpus.bin */
#include <gst/gst.h>
#include <glib/gstdio.h>
GST_DEBUG_CATEGORY_STATIC (test_debug);
#define GST_CAT_DEFAULT test_debug
#define DOVI_LIBRPU_PATH "/nonexistent/librpu_m.so"
#define DOVI_OWN_RPU
#include "../dovi-rpu-own.h"

static const guint8 picture[] = { 0x26, 1, 0x80, 0x11 };
static const guint8 layer[] = { 0x7e, 1, 0x26, 1, 0x22, 0x33 };
static const guint8 tail[] = { 0x48, 1 };

static guint8 *
copy (gconstpointer data, gsize size)
{
  return memcpy (g_malloc (size), data, size);
}

/* length_size 0: Annex B, with start codes of three and four bytes. */
static void
add (GByteArray * au, gint length_size, const guint8 * nal, gsize size)
{
  static const guint8 start[] = { 0, 0, 0, 1 };
  guint8 length[4];

  if (length_size == 0) {
    g_byte_array_append (au, start + au->len % 2, 4 - au->len % 2);
  } else {
    GST_WRITE_UINT32_BE (length, size);
    g_byte_array_append (au, length + 4 - length_size, length_size);
  }
  g_byte_array_append (au, nal, size);
}

/* The parser's output can come in several memories. */
static GstBuffer *
split_buffer (GByteArray * au)
{
  GstBuffer *buffer = gst_buffer_new ();
  gsize at, n;

  for (at = 0; at < au->len; at += n) {
    n = MIN (7 + at, au->len - at);
    gst_buffer_append_memory (buffer, gst_memory_new_wrapped (0,
            copy (au->data + at, n), n, 0, n, NULL, NULL));
  }
  GST_BUFFER_PTS (buffer) = 123;
  GST_BUFFER_FLAG_SET (buffer, GST_BUFFER_FLAG_DISCONT);
  return buffer;
}

/* One picture with its enhancement layer and RPU. converted NULL: the RPU stays. */
static void
picture_through (GstElement * element, gint length_size, const guint8 * rpu,
    gsize rpu_size, DoviP81 * converted, gboolean keep_layer)
{
  GByteArray *au = g_byte_array_new (), *expected = g_byte_array_new ();
  GstBuffer *input, *output;
  GstMapInfo map;

  add (au, length_size, picture, sizeof picture);
  add (expected, length_size, picture, sizeof picture);
  add (au, length_size, layer, sizeof layer);
  if (keep_layer)
    add (expected, length_size, layer, sizeof layer);
  /* The start code of a NAL unit is copied with it: give both sides the same one. */
  if (length_size == 0 && (au->len ^ expected->len) % 2) {
    g_byte_array_append (au, (const guint8 *) "\0", 1);
    if (keep_layer)
      g_byte_array_append (expected, (const guint8 *) "\0", 1);
  }
  add (au, length_size, rpu, rpu_size);
  if (converted) {
    g_assert_true (dovi_p81_convert (converted, rpu, rpu_size));
    add (expected, length_size, converted->output, converted->output_size);
  } else {
    add (expected, length_size, rpu, rpu_size);
  }
  if (length_size) {
    add (au, length_size, tail, sizeof tail);
    add (expected, length_size, tail, sizeof tail);
  }
  input = split_buffer (au);
  output = dovi_convert_buffer (element, input, length_size == 0, length_size);
  gst_buffer_map (output, &map, GST_MAP_READ);
  g_assert_cmpmem (map.data, map.size, expected->data, expected->len);
  gst_buffer_unmap (output, &map);
  g_assert_cmpuint (GST_BUFFER_PTS (output), ==, 123);
  g_assert_true (GST_BUFFER_FLAG_IS_SET (output, GST_BUFFER_FLAG_DISCONT));
  gst_buffer_unref (output);
  gst_buffer_unref (input);
  g_byte_array_unref (au);
  g_byte_array_unref (expected);
}

static void
new_stream (GstElement * element, const gchar * word)
{
  g_object_set_qdata_full (G_OBJECT (element), dovi_state_key (), NULL, NULL);
  if (word)
    g_assert_true (g_file_set_contents (DOVI_OWN_RPU_MARKER, word, -1, NULL));
  else
    g_unlink (DOVI_OWN_RPU_MARKER);
}

int
main (int argc, char **argv)
{
  static const gint formats[] = { 0, 2, 4 };
  GstElement *element;
  GstBuffer *input, *output;
  guint8 *data, *rpu, *damaged;
  gchar *log;
  gsize size;
  guint i;
  DoviP81 p;

  gst_init (&argc, &argv);
  GST_DEBUG_CATEGORY_INIT (test_debug, "own-rpu-test", 0, "");
  g_assert_cmpint (argc, ==, 2);
  g_assert_true (g_file_get_contents (argv[1], (gchar **) &data, &size, NULL));
  size = GST_READ_UINT16_BE (data + 2);
  rpu = data + 4;
  damaged = copy (rpu, size);
  damaged[40] ^= 1;
  element = gst_bin_new ("parser");
  g_unlink (DOVI_OWN_RPU_LOG);

  /* No marker: LG's library, as before. Without one the picture stays as it is. */
  new_stream (element, NULL);
  picture_through (element, 4, rpu, size, NULL, TRUE);
  g_assert_true (g_object_get_qdata (G_OBJECT (element), dovi_state_key ()) ==
      &dovi_disabled_state);
  g_assert_false (g_file_test (DOVI_OWN_RPU_LOG, G_FILE_TEST_EXISTS));

  for (i = 0; i < G_N_ELEMENTS (formats); i++) {
    dovi_p81_init (&p);
    new_stream (element, "rpu\n");
    picture_through (element, formats[i], rpu, size, &p, TRUE);
    /* Read once per stream: a change of the switch waits for the next film. */
    g_unlink (DOVI_OWN_RPU_MARKER);
    picture_through (element, formats[i], rpu, size, &p, TRUE);
    /* A bad RPU goes on as it is, and the next one is converted again. */
    picture_through (element, formats[i], damaged, size, NULL, TRUE);
    picture_through (element, formats[i], rpu, size, &p, TRUE);
    dovi_p81_clear (&p);

    p.clear_el_flag = true;
    new_stream (element, "base\n");
    picture_through (element, formats[i], rpu, size, &p, FALSE);
    picture_through (element, formats[i], damaged, size, NULL, FALSE);
    picture_through (element, formats[i], rpu, size, &p, FALSE);
    dovi_p81_clear (&p);
  }

  /* The full-frame switch reaches this conversion too. */
  p.full_area = true;
  g_object_set_data (G_OBJECT (element), DOVI_L5_FULL_KEY, GINT_TO_POINTER (TRUE));
  new_stream (element, "rpu\n");
  picture_through (element, 4, rpu, size, &p, TRUE);
  dovi_p81_clear (&p);

  /* A buffer that isn't what the caps say stays as it is. */
  input = gst_buffer_new_wrapped (copy ("\0\0\0\77\46\1\0", 7), 7);
  output = dovi_convert_buffer (element, input, FALSE, 4);
  g_assert_true (output == input);
  gst_buffer_unref (output);
  output = dovi_convert_buffer (element, input, TRUE, 4);
  g_assert_true (output == input);
  gst_buffer_unref (output);
  gst_buffer_unref (input);

  new_stream (element, NULL);
  g_assert_true (g_file_get_contents (DOVI_OWN_RPU_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "Dolby Vision without LG's RPU library: 3 RPUs converted, 1 not\n"));
  g_assert_nonnull (strstr (log, "Dolby Vision without LG's RPU library: 2 RPUs converted, 1 not\n"));
  g_assert_nonnull (strstr (log, "Dolby Vision without LG's RPU library: 1 RPUs converted, 0 not\n"));
  g_assert_nonnull (strstr (log, "P7: an RPU can't be converted: RPU checksum\n"));
  g_free (log);
  g_free (damaged);
  g_free (data);
  gst_object_unref (element);
  puts ("ok    P7 without LG's RPU library: which conversion, both layers or one, Annex B and "
      "length prefixes, damaged RPUs, the log");
  return 0;
}
