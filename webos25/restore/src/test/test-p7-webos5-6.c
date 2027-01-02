/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Profile 7 on webOS 5 and 6: dovi-rpu-webos5-6.h (C1, G1, CX, GX) converts every RPU itself, and
 * compat-p7-cx.h (CX, GX) hands LG's player its buffers the way dvsplitter and h265parse need them.
 * Usage: test-p7-webos5-6 p7-rpu */
#include <gst/gst.h>
#include <glib/gstdio.h>
GST_DEBUG_CATEGORY_STATIC (test_debug);
#define GST_CAT_DEFAULT test_debug
#define DOVI_LIBRPU_PATH "/nonexistent/librpu_m.so"
#include "../dovi-rpu-webos5-6.h"
#include "../compat-p7-cx.h"

static GPtrArray *pushed;
static GstFlowReturn answer = GST_FLOW_OK;

static GstFlowReturn
take (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  g_ptr_array_add (pushed, buffer);
  return answer;
}

static const guint8 *
next_rpu (const guint8 ** at, const guint8 * end, gsize * size)
{
  const guint8 *nal = *at + 2;

  if (*at >= end)
    return NULL;
  *size = GST_READ_UINT16_BE (*at);
  *at = nal + *size;
  return nal;
}

/* Every RPU, each film as a stream: a picture, its enhancement layer and the RPU go in, and the
 * picture with LG's 8.1 RPU comes out. A full enhancement layer's mapping becomes identity. */
static guint
conversion (const gchar * folder, guint length_size)
{
  GstElement *element = gst_bin_new ("parser");
  gchar *in, *want, *path;
  const guint8 *a, *b, *a_end, *b_end, *rpu, *expected;
  gsize size;
  guint count = 0;

  path = g_build_filename (folder, "rpus.bin", NULL);
  g_assert_true (g_file_get_contents (path, &in, &size, NULL));
  g_free (path);
  a = (guint8 *) in, a_end = a + size;
  path = g_build_filename (folder, "lg.bin", NULL);
  g_assert_true (g_file_get_contents (path, &want, &size, NULL));
  g_free (path);
  b = (guint8 *) want, b_end = b + size;

  while ((rpu = next_rpu (&a, a_end, &size))) {
    static const guint8 picture[] = { 0x26, 1, 0x80, 0x11 }, layer[] = { 0x7e, 1, 0x26, 1, 0x22 };
    const struct { const guint8 *data; gsize size; } nal[] = {
      { picture, sizeof picture }, { layer, sizeof layer }, { rpu, size } };
    GByteArray *au = g_byte_array_new (), *out = g_byte_array_new ();
    GstBuffer *input, *output;
    GstMapInfo map;
    gsize expected_size;
    guint8 prefix[4];
    guint i;

    if (!size) {                /* another film */
      g_object_set_qdata (G_OBJECT (element), dovi_state_key (), NULL);
      g_byte_array_unref (au);
      g_byte_array_unref (out);
      continue;
    }
    expected = next_rpu (&b, b_end, &expected_size);
    g_assert_nonnull (expected);
    for (i = 0; i < 3; i++) {
      GST_WRITE_UINT32_BE (prefix, length_size ? nal[i].size : 1);
      g_byte_array_append (au, prefix, 4);
      g_byte_array_append (au, nal[i].data, nal[i].size);
    }
    GST_WRITE_UINT32_BE (prefix, length_size ? sizeof picture : 1);
    g_byte_array_append (out, prefix, 4);
    g_byte_array_append (out, picture, sizeof picture);
    GST_WRITE_UINT32_BE (prefix, length_size ? expected_size : 1);
    g_byte_array_append (out, prefix, 4);
    g_byte_array_append (out, expected, expected_size);

    input = gst_buffer_new_wrapped (g_memdup (au->data, au->len), au->len);
    GST_BUFFER_PTS (input) = 123;
    output = dovi_normalize_buffer (element, input, length_size == 0, length_size);
    gst_buffer_map (output, &map, GST_MAP_READ);
    if (map.size != out->len || memcmp (map.data, out->data, out->len))
      g_error ("RPU %u isn't LG's 8.1 one without the enhancement layer", count);
    gst_buffer_unmap (output, &map);
    g_assert_cmpuint (GST_BUFFER_PTS (output), ==, 123);
    gst_buffer_unref (output);
    gst_buffer_unref (input);
    g_byte_array_unref (au);
    g_byte_array_unref (out);
    count++;
  }
  g_assert_true (b == b_end);
  gst_object_unref (element);
  g_free (in);
  g_free (want);
  return count;
}

static GstCaps *
after_caps_event (const gchar * text)
{
  GstCaps *caps = gst_caps_from_string (text);
  GstEvent *event = p7_cx_caps_event (gst_event_new_caps (caps));

  gst_caps_unref (caps);
  gst_event_parse_caps (event, &caps);
  gst_caps_ref (caps);
  gst_event_unref (event);
  return caps;
}

static void
caps (void)
{
  static const gchar *const kept[] = {
    "video/x-h265, dolby-vision=(boolean)true, dolby-vision-profile=(int)8",
    "video/x-h265, dolby-vision=(boolean)true, dolby-vision-profile=(int)5",
    "video/x-h265, width=(int)3840", "video/x-h264"
  };
  GstCaps *got = after_caps_event ("video/x-h265, dolby-vision=(boolean)true, dolby-vision-profile=(int)7, width=(int)3840");
  GstCaps *want = gst_caps_from_string ("video/x-h265, dolby-vision=(boolean)true, dolby-vision-profile=(int)8, width=(int)3840");
  guint i;

  g_assert_true (gst_caps_is_strictly_equal (got, want));
  gst_caps_unref (got);
  gst_caps_unref (want);
  for (i = 0; i < G_N_ELEMENTS (kept); i++) {
    got = after_caps_event (kept[i]);
    want = gst_caps_from_string (kept[i]);
    g_assert_true (gst_caps_is_strictly_equal (got, want));
    gst_caps_unref (got);
    gst_caps_unref (want);
  }
}

/* AUD and a slice of layer 0, a slice of layer 1 (nuh_layer_id 1), the RPU. */
#define FIRST 0, 0, 0, 1, 0x46, 1, 0x50, 0, 0, 1, 0x02, 1, 0xd0, 0x22
#define SECOND 0, 0, 0, 1, 0x02, 9, 0xd0, 0x33
#define RPU 0, 0, 0, 1, 0x7c, 1, 0x19, 0x44
#define END 0, 0, 0, 1, 0x7e, 1, 0x46, 1, 0x50

static void
expect (guint n, const guint8 * data, gsize size, GstClockTime pts)
{
  GstBuffer *buffer = g_ptr_array_index (pushed, n);

  g_assert_cmpuint (gst_buffer_get_size (buffer), ==, size);
  g_assert_cmpint (gst_buffer_memcmp (buffer, 0, data, size), ==, 0);
  g_assert_cmpuint (GST_BUFFER_PTS (buffer), ==, pts);
}

static GstFlowReturn
push (GstPad * pad, const guint8 * data, gsize size, GstClockTime pts)
{
  GstBuffer *buffer = gst_buffer_new_wrapped (g_memdup (data, size), size);

  GST_BUFFER_PTS (buffer) = pts;
  GST_BUFFER_DURATION (buffer) = 40;
  g_ptr_array_set_size (pushed, 0);
  return p7_cx_push (pad, buffer);
}
#define PUSH(pts, ...) G_STMT_START { static const guint8 unit_[] = { __VA_ARGS__ }; \
    g_assert_cmpint (push (src, unit_, sizeof unit_, pts), ==, answer); } G_STMT_END
#define EXPECT(n, pts, ...) G_STMT_START { static const guint8 unit_[] = { __VA_ARGS__ }; \
    expect (n, unit_, sizeof unit_, pts); } G_STMT_END

static void
stream_format (GstPad * pad, const gchar * format)
{
  GstCaps *c = gst_caps_new_simple ("video/x-h265", "stream-format", G_TYPE_STRING, format, NULL);

  g_assert_true (gst_pad_push_event (pad, gst_event_new_caps (c)));
  gst_caps_unref (c);
}

static void
buffers (void)
{
  static GstStaticPadTemplate any = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);
  GstPad *src = gst_object_ref_sink (gst_pad_new ("src", GST_PAD_SRC));
  GstPad *sink = gst_object_ref_sink (gst_pad_new_from_static_template (&any, "sink"));
  GstSegment segment;

  pushed = g_ptr_array_new_with_free_func ((GDestroyNotify) gst_buffer_unref);
  gst_pad_set_chain_function (sink, take);
  gst_pad_set_active (sink, TRUE);
  gst_pad_set_active (src, TRUE);
  g_assert_cmpint (gst_pad_link (src, sink), ==, GST_PAD_LINK_OK);
  gst_pad_push_event (src, gst_event_new_stream_start ("test"));
  stream_format (src, "byte-stream");
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (src, gst_event_new_segment (&segment));

  /* One layer, as of a profile 8.1 film: nothing changes. */
  PUSH (1000, FIRST, RPU);
  g_assert_cmpuint (pushed->len, ==, 1);
  EXPECT (0, 1000, FIRST, RPU);

  /* Two layers: two buffers, and the one with the RPU has the time. */
  PUSH (1000, FIRST, SECOND, RPU);
  g_assert_cmpuint (pushed->len, ==, 2);
  EXPECT (0, GST_CLOCK_TIME_NONE, FIRST);
  EXPECT (1, 1000, SECOND, RPU);
  g_assert_cmpuint (GST_BUFFER_DURATION (g_ptr_array_index (pushed, 1)), ==, 40);

  /* A hidden picture: dvsplitter hands it on at the unit behind it, and h265parse takes the time
   * of the shown one after it. */
  PUSH (1000, FIRST, SECOND);
  g_assert_cmpuint (pushed->len, ==, 2);
  EXPECT (0, GST_CLOCK_TIME_NONE, FIRST);
  EXPECT (1, 999, SECOND, END);
  PUSH (1000, SECOND);
  g_assert_cmpuint (pushed->len, ==, 1);
  EXPECT (0, 999, SECOND, END);
  PUSH (0, SECOND);
  EXPECT (0, GST_CLOCK_TIME_NONE, SECOND, END);

  /* A skip in between: the second half isn't pushed any more. */
  answer = GST_FLOW_FLUSHING;
  PUSH (1000, FIRST, SECOND, RPU);
  g_assert_cmpuint (pushed->len, ==, 1);
  answer = GST_FLOW_OK;

  /* With length prefixes nothing is touched. */
  stream_format (src, "hvc1");
  PUSH (1000, SECOND);
  g_assert_cmpuint (pushed->len, ==, 1);
  EXPECT (0, 1000, SECOND);

  g_ptr_array_unref (pushed);
  gst_pad_set_active (src, FALSE);
  gst_pad_set_active (sink, FALSE);
  gst_object_unref (src);
  gst_object_unref (sink);
}

int
main (int argc, char **argv)
{
  guint n;

  gst_init (NULL, NULL);
  GST_DEBUG_CATEGORY_INIT (test_debug, "p7-webos5-6-test", 0, "");
  g_assert_cmpint (argc, ==, 2);
  n = conversion (argv[1], 0);
  g_assert_cmpuint (conversion (argv[1], 4), ==, n);
  g_print ("ok    webOS 5 and 6: %u RPUs become profile 8.1 without LG's library, and the enhancement layer goes\n", n);
  caps ();
  buffers ();
  g_print ("ok    CX: the caps say profile 8, two layers are two buffers, and a hidden picture ends its own unit\n");
  return 0;
}
