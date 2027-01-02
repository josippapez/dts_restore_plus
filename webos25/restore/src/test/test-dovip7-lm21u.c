/* SPDX-License-Identifier: LGPL-2.1-or-later
 * gst116/gstdovip7lm21u.c: what LG's decoder gets on an LM21U TV, with one layer, both or
 * neither, across skips. LG's h265parse is stood in for by identity.
 * Usage: test-dovip7-lm21u p7-rpu/rpus.bin */
#include <glib/gstdio.h>
#include "../gst116/gstdovip7lm21u.c"

static const guint8 picture[] = { 0x26, 1, 0x80, 0x11 };
static const guint8 layer[] = { 0x7e, 1, 0x26, 1, 0x22, 0x33 };

static GstStaticPadTemplate any = GST_STATIC_PAD_TEMPLATE ("out", GST_PAD_SINK,
    GST_PAD_ALWAYS, GST_STATIC_CAPS ("video/x-h265"));
static GstBuffer *got;
static gint got_profile, flushes;

static GstFlowReturn
chain (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  (void) pad;
  (void) parent;
  gst_buffer_replace (&got, buffer);
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}

static gboolean
event (GstPad * pad, GstObject * parent, GstEvent * ev)
{
  GstCaps *caps;

  (void) pad;
  (void) parent;
  if (GST_EVENT_TYPE (ev) == GST_EVENT_CAPS) {
    gst_event_parse_caps (ev, &caps);
    got_profile = 0;
    gst_structure_get_int (gst_caps_get_structure (caps, 0), "dolby-vision-profile", &got_profile);
  } else if (GST_EVENT_TYPE (ev) == GST_EVENT_FLUSH_STOP) {
    flushes++;
  }
  gst_event_unref (ev);
  return TRUE;
}

typedef struct { GstPad *in, *out; GstElement *element; gint profile, length_size; } Film;

static void
send_caps (Film * f)
{
  GstCaps *caps = gst_caps_new_simple ("video/x-h265", "parsed", G_TYPE_BOOLEAN, TRUE,
      "stream-format", G_TYPE_STRING, f->length_size ? "hvc1" : "byte-stream", NULL);

  if (f->length_size) {
    guint8 *hvcc = g_malloc0 (23);
    GstBuffer *b = gst_buffer_new_wrapped (hvcc, 23);

    hvcc[21] = 0xfc | (f->length_size - 1);
    gst_caps_set_simple (caps, "codec_data", GST_TYPE_BUFFER, b, NULL);
    gst_buffer_unref (b);
  }
  if (f->profile)
    gst_caps_set_simple (caps, "dolby-vision", G_TYPE_BOOLEAN, TRUE,
        "dolby-vision-profile", G_TYPE_INT, f->profile, NULL);
  g_assert_true (gst_pad_push_event (f->in, gst_event_new_caps (caps)));
  gst_caps_unref (caps);
}

static void
send_segment (Film * f)
{
  GstSegment segment;

  gst_segment_init (&segment, GST_FORMAT_TIME);
  g_assert_true (gst_pad_push_event (f->in, gst_event_new_segment (&segment)));
}

static void
open_film (Film * f, const gchar * word, gint profile, gint length_size)
{
  GstPad *pad;

  if (word)
    g_assert_true (g_file_set_contents (DOVI_OWN_RPU_MARKER, word, -1, NULL));
  else
    g_unlink (DOVI_OWN_RPU_MARKER);
  f->profile = profile;
  f->length_size = length_size;
  f->element = gst_element_factory_make ("dovip7parse", NULL);
  g_assert_nonnull (f->element);
  f->in = gst_pad_new ("in", GST_PAD_SRC);
  /* A template, as on a decoder: a pad without one takes only the caps it has. */
  f->out = gst_pad_new_from_static_template (&any, "out");
  gst_pad_set_chain_function (f->out, chain);
  gst_pad_set_event_function (f->out, event);
  pad = gst_element_get_static_pad (f->element, "sink");
  g_assert_cmpint (gst_pad_link (f->in, pad), ==, GST_PAD_LINK_OK);
  gst_object_unref (pad);
  pad = gst_element_get_static_pad (f->element, "src");
  g_assert_cmpint (gst_pad_link (pad, f->out), ==, GST_PAD_LINK_OK);
  gst_object_unref (pad);
  gst_pad_set_active (f->out, TRUE);
  gst_element_set_state (f->element, GST_STATE_PLAYING);
  gst_pad_set_active (f->in, TRUE);
  got_profile = -1;
  g_assert_true (gst_pad_push_event (f->in, gst_event_new_stream_start ("film")));
  send_caps (f);
  send_segment (f);
}

static void
close_film (Film * f)
{
  gst_pad_push_event (f->in, gst_event_new_eos ());
  gst_pad_set_active (f->in, FALSE);
  gst_element_set_state (f->element, GST_STATE_NULL);
  gst_pad_set_active (f->out, FALSE);
  gst_object_unref (f->element);
  gst_object_unref (f->in);
  gst_object_unref (f->out);
  gst_buffer_replace (&got, NULL);
}

/* A skip, as the player sends it. */
static void
skip (Film * f)
{
  gint before = flushes;

  g_assert_true (gst_pad_push_event (f->in, gst_event_new_flush_start ()));
  g_assert_true (gst_pad_push_event (f->in, gst_event_new_flush_stop (TRUE)));
  g_assert_cmpint (flushes, ==, before + 1);
  send_segment (f);
}

static void
add (GByteArray * au, gint length_size, const guint8 * nal, gsize size)
{
  guint8 length[4] = { 0, 0, 0, 1 };

  if (length_size)
    GST_WRITE_UINT32_BE (length, size);
  g_byte_array_append (au, length_size ? length + 4 - length_size : length, length_size ? length_size : 4);
  g_byte_array_append (au, nal, size);
}

/* One picture. converted: as profile 8.1 and without its second layer; NULL: untouched. */
static void
show (Film * f, gboolean with_layer, const guint8 * rpu, gsize rpu_size, DoviP81 * converted)
{
  GByteArray *au = g_byte_array_new (), *expected = g_byte_array_new ();
  GstBuffer *input;
  gsize size;

  add (au, f->length_size, picture, sizeof picture);
  add (expected, f->length_size, picture, sizeof picture);
  if (with_layer)
    add (au, f->length_size, layer, sizeof layer);
  if (rpu)
    add (au, f->length_size, rpu, rpu_size);
  if (converted && dovi_p81_convert (converted, rpu, rpu_size))
    add (expected, f->length_size, converted->output, converted->output_size);
  else if (rpu)
    add (expected, f->length_size, rpu, rpu_size);
  size = au->len;
  input = gst_buffer_new_wrapped (g_byte_array_free (au, FALSE), size);
  GST_BUFFER_PTS (input) = 123;
  g_assert_cmpint (gst_pad_push (f->in, gst_buffer_ref (input)), ==, GST_FLOW_OK);
  g_assert_nonnull (got);
  g_assert_cmpuint (GST_BUFFER_PTS (got), ==, 123);
  if (converted) {
    GstMapInfo map;

    gst_buffer_map (got, &map, GST_MAP_READ);
    g_assert_cmpmem (map.data, map.size, expected->data, expected->len);
    gst_buffer_unmap (got, &map);
  } else {
    /* identity may wrap it again, but the bytes are the same memory. */
    g_assert_cmpuint (gst_buffer_n_memory (got), ==, 1);
    g_assert_cmpuint (gst_buffer_get_size (got), ==, size);
    g_assert_true (gst_buffer_peek_memory (got, 0) == gst_buffer_peek_memory (input, 0));
  }
  gst_buffer_unref (input);
  gst_buffer_replace (&got, NULL);
  g_byte_array_unref (expected);
}

static guint
log_lines (const gchar * text)
{
  gchar *log = NULL;
  const gchar *at;
  guint n = 0;

  if (g_file_get_contents (DOVI_OWN_RPU_LOG, &log, NULL, NULL))
    for (at = log; (at = strstr (at, text)); at++)
      n++;
  g_free (log);
  return n;
}

int
main (int argc, char **argv)
{
  static const gint formats[] = { 0, 2, 4 };
  static const gint others[] = { 0, 5, 8 };
  static const gchar *words[] = { NULL, "base\n", "full\n", "rpu\n" };
  GstElement *identity;
  guint8 *data, *rpu;
  gsize size, at, rpu_size;
  guint i, w, films = 0;
  Film f;

  gst_init (&argc, &argv);
  g_assert_cmpint (argc, ==, 2);
  g_assert_true (g_file_get_contents (argv[1], (gchar **) &data, &size, NULL));
  rpu_size = GST_READ_UINT16_BE (data + 2);
  rpu = data + 4;
  identity = gst_element_factory_make ("identity", NULL);
  g_assert_true (gst_element_register (NULL, "h265parse", GST_RANK_PRIMARY, G_OBJECT_TYPE (identity)));
  gst_object_unref (identity);
  g_assert_true (plugin_init (NULL));
  g_unlink (DOVI_OWN_RPU_LOG);

  for (i = 0; i < G_N_ELEMENTS (formats); i++) {
    DoviP81 p;

    /* One layer, and the same after a skip and after caps in the middle of the film. */
    dovi_p81_init (&p);
    p.clear_el_flag = true;
    open_film (&f, "base\n", 7, formats[i]);
    g_assert_cmpint (got_profile, ==, 8);
    show (&f, TRUE, rpu, rpu_size, &p);
    skip (&f);
    show (&f, TRUE, rpu, rpu_size, &p);
    g_unlink (DOVI_OWN_RPU_MARKER);
    got_profile = -1;
    f.length_size = formats[i];
    send_caps (&f);
    show (&f, TRUE, rpu, rpu_size, &p);
    show (&f, FALSE, rpu, rpu_size, &p);
    close_film (&f);
    dovi_p81_clear (&p);

    /* Both layers: the same buffers, before and after a skip. */
    open_film (&f, "full\n", 7, formats[i]);
    g_assert_cmpint (got_profile, ==, 7);
    show (&f, TRUE, rpu, rpu_size, NULL);
    skip (&f);
    show (&f, TRUE, rpu, rpu_size, NULL);
    close_film (&f);

    /* No word, or one for another TV: nothing changes. */
    for (w = 0; w < G_N_ELEMENTS (words); w += 3) {
      open_film (&f, words[w], 7, formats[i]);
      g_assert_cmpint (got_profile, ==, 7);
      show (&f, TRUE, rpu, rpu_size, NULL);
      close_film (&f);
    }
  }
  g_assert_cmpuint (log_lines ("P7: both layers go to the TV's decoder\n"), ==, 3);
  g_assert_cmpuint (log_lines ("without LG's RPU library: 4 RPUs converted, 0 not\n"), ==, 3);

  /* Plain HEVC, HDR10 and profiles 5 and 8 stay as they are in every mode, also with a NAL
   * unit of type 63 that isn't a Dolby Vision layer. */
  for (w = 0; w < G_N_ELEMENTS (words); w++)
    for (i = 0; i < G_N_ELEMENTS (others); i++) {
      open_film (&f, words[w], others[i], 0);
      g_assert_cmpint (got_profile, ==, others[i]);
      show (&f, TRUE, others[i] ? rpu : NULL, rpu_size, NULL);
      show (&f, FALSE, others[i] ? rpu : NULL, rpu_size, NULL);
      close_film (&f);
    }

  /* Names profile 7 and has one layer: said once. */
  open_film (&f, "full\n", 7, 4);
  for (i = 0; i < 2 * FULL_LOOK; i++)
    show (&f, FALSE, rpu, rpu_size, NULL);
  close_film (&f);
  g_assert_cmpuint (log_lines ("P7: no enhancement layer in the first 8 pictures\n"), ==, 1);

  /* Every RPU of the set, full and minimal enhancement layers among them. */
  for (at = 0; at + 2 <= size; films++) {
    DoviP81 p;

    dovi_p81_init (&p);
    p.clear_el_flag = true;
    open_film (&f, "base\n", 7, 4);
    at += 2;
    while (at + 2 <= size && (rpu_size = GST_READ_UINT16_BE (data + at))) {
      show (&f, TRUE, data + at + 2, rpu_size, &p);
      at += 2 + rpu_size;
    }
    close_film (&f);
    dovi_p81_clear (&p);
  }
  g_assert_cmpuint (films, >, 5);
  g_free (data);
  puts ("ok    P7 on LM21U TVs: one layer as 8.1, both untouched, every other stream untouched, "
      "skips, Annex B and length prefixes, the log");
  return 0;
}
