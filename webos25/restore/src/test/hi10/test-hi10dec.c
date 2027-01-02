/* SPDX-License-Identifier: LGPL-2.1-or-later
 * test-hi10dec.c -- hi10dec with stand-ins for LG's libraries, decoder and video sink.
 *
 * test-hi10dec CASE FILE [REFERENCE COUNT WIDTH HEIGHT [COUNT WIDTH HEIGHT]]
 * REFERENCE has the pictures of another FFmpeg as yuv420p10le, in order of display. The sink
 * compares each picture it gets with the one that belongs to its time.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <gst/gst.h>
#include <gst/base/gstbasesink.h>

#define WORD(p, at) (*(guint32 *) ((guint8 *) (p) + (at)))
#define CHECK(ok, ...) do { if (!(ok)) { printf ("FAILED, line %d: ", __LINE__); \
    printf (__VA_ARGS__); printf ("\n"); exit (1); } } while (0)

extern int standin_hma_live, standin_hma_fail;

static struct { int count, width, height; const guint8 *data; } refs[2];
static int ref_sets;
static gint shown, wrong, in_lg_decoder;
static GstClockTime first_pts = GST_CLOCK_TIME_NONE, last_pts;
static GMutex sink_lock;

/* ----------------------------------------------------- LG's sink, as far as it matters */

typedef struct { GstBaseSink parent; GstBuffer *on_screen, *before; } StandinSink;
typedef struct { GstBaseSinkClass parent; } StandinSinkClass;
G_DEFINE_TYPE (StandinSink, standin_sink, GST_TYPE_BASE_SINK);

static guint8
expected (guint16 v, int x, int y)
{
  static const int step[2][2] = { { 0, 2 }, { 3, 1 } };
  int out = (v + step[y & 1][x & 1]) >> 2;

  return out > 255 ? 255 : out;
}

static int
differs (const guint8 * y8, const guint8 * c8, int stride, int set, int number)
{
  int w = refs[set].width, h = refs[set].height;
  const guint16 *r = (const guint16 *) (refs[set].data + (gsize) number * w * h * 3);
  const guint16 *u = r + w * h, *v = u + w * h / 4;

  for (int y = 0; y < h; y++)
    for (int x = 0; x < w; x++)
      if (y8[y * stride + x] != expected (r[y * w + x], x, y))
        return 1;
  for (int y = 0; y < h / 2; y++)
    for (int x = 0; x < w / 2; x++)
      if (c8[y * stride + 2 * x] != expected (u[y * w / 2 + x], x, y)
          || c8[y * stride + 2 * x + 1] != expected (v[y * w / 2 + x], x, y))
        return 1;
  return 0;
}

static void
check_picture (const guint8 * de, gsize size, GstClockTime pts)
{
  int number = (int) ((pts * 24 + GST_SECOND / 2) / GST_SECOND), set = 0;

  CHECK (size == 0xb8, "a buffer of %u bytes", (guint) size);
  CHECK (WORD (de, 0x44) == 0 && WORD (de, 0xb4) == 0, "decoder_priv or write_flag");
  CHECK (WORD (de, 0x18) == 2 && WORD (de, 0x1c) == 2, "subsampling");
  CHECK (WORD (de, 0x38) % 16 == 0 && WORD (de, 0x38) == WORD (de, 0x40), "strides");
  CHECK (WORD (de, 0x28) == 24 && WORD (de, 0x2c) == 1, "rate %u/%u", WORD (de, 0x28), WORD (de, 0x2c));
  CHECK (WORD (de, 0x6c) == 0xff010101 && WORD (de, 0x70) == 0,
      "colours %08x, range %d", WORD (de, 0x6c), WORD (de, 0x70));
  for (; number >= refs[set].count && set + 1 < ref_sets; set++)
    number -= refs[set].count;
  CHECK (number < refs[set].count, "time %" GST_TIME_FORMAT, GST_TIME_ARGS (pts));
  CHECK (WORD (de, 0x08) == (guint) refs[set].width && WORD (de, 0x0c) == (guint) refs[set].height,
      "picture %d is %ux%u", number, WORD (de, 0x08), WORD (de, 0x0c));
  if (differs ((guint8 *) WORD (de, 0x34), (guint8 *) WORD (de, 0x3c), WORD (de, 0x38), set, number)) {
    if (g_atomic_int_add (&wrong, 1) < 5)
      printf ("picture %d of film %d is wrong\n", number, set);
  }
}

static GstFlowReturn
standin_sink_render (GstBaseSink * sink, GstBuffer * buffer)
{
  StandinSink *self = (StandinSink *) sink;
  GstClockTime pts = GST_BUFFER_PTS (buffer);
  GstMapInfo map;

  gst_buffer_map (buffer, &map, GST_MAP_READ);
  if (!in_lg_decoder && ref_sets > 0)
    check_picture (map.data, map.size, pts);
  gst_buffer_unmap (buffer, &map);
  g_mutex_lock (&sink_lock);
  if (!GST_CLOCK_TIME_IS_VALID (first_pts))
    first_pts = pts;
  else if (!in_lg_decoder)
    CHECK (pts > last_pts, "pictures out of order");
  last_pts = pts;
  g_mutex_unlock (&sink_lock);
  g_atomic_int_inc (&shown);
  /* The screen gives a picture back when the one after it is up. */
  gst_buffer_replace (&self->before, self->on_screen);
  gst_buffer_replace (&self->on_screen, buffer);
  return GST_FLOW_OK;
}

static gboolean
standin_sink_event (GstBaseSink * sink, GstEvent * event)
{
  StandinSink *self = (StandinSink *) sink;

  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP) {
    gst_buffer_replace (&self->before, NULL);
    g_mutex_lock (&sink_lock);
    first_pts = GST_CLOCK_TIME_NONE;
    g_mutex_unlock (&sink_lock);
  }
  return GST_BASE_SINK_CLASS (standin_sink_parent_class)->event (sink, event);
}

static gboolean
standin_sink_set_caps (GstBaseSink * sink, GstCaps * caps)
{
  const gchar *mime = gst_structure_get_string (gst_caps_get_structure (caps, 0), "video-mime-type");

  CHECK (in_lg_decoder || g_strcmp0 (mime, "video/x-h264") == 0, "no video-mime-type");
  return TRUE;
}

static gboolean
standin_sink_stop (GstBaseSink * sink)
{
  StandinSink *self = (StandinSink *) sink;

  gst_buffer_replace (&self->before, NULL);
  gst_buffer_replace (&self->on_screen, NULL);
  return TRUE;
}

static void standin_sink_init (StandinSink * self) { }

static GstStaticPadTemplate raw_sink = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-raw, format = (string) I420, width = (int) [ 16, 8192 ], "
        "height = (int) [ 16, 8192 ], framerate = (fraction) [ 0/1, 2147483647/1 ]"));

static void
standin_sink_class_init (StandinSinkClass * klass)
{
  GstBaseSinkClass *base = GST_BASE_SINK_CLASS (klass);

  base->render = standin_sink_render;
  base->event = standin_sink_event;
  base->set_caps = standin_sink_set_caps;
  base->stop = standin_sink_stop;
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &raw_sink);
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "stand-in", "Sink/Video", "-", "-");
}

/* ------------------------------------------------------- LG's decoder, which only counts */

typedef struct { GstElement parent; GstPad *sink, *src; } StandinDec;
typedef struct { GstElementClass parent; } StandinDecClass;
G_DEFINE_TYPE (StandinDec, standin_dec, GST_TYPE_ELEMENT);
static GstStaticPadTemplate dec_sink = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-h264"));
static GstStaticPadTemplate dec_src = GST_STATIC_PAD_TEMPLATE ("src", GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-raw, format = (string) I420, framerate = (fraction) [ 0/1, 2147483647/1 ]"));

static gboolean
dec_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps = gst_caps_from_string ("video/x-raw, format = I420, width = 64, height = 64, framerate = 24/1");

    gst_event_unref (event);
    in_lg_decoder = 1;
    event = gst_event_new_caps (caps);
    gst_caps_unref (caps);
  }
  return gst_pad_push_event (((StandinDec *) parent)->src, event);
}

static GstFlowReturn
dec_chain (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  return gst_pad_push (((StandinDec *) parent)->src, buffer);
}

static void
standin_dec_init (StandinDec * self)
{
  self->sink = gst_pad_new_from_static_template (&dec_sink, "sink");
  self->src = gst_pad_new_from_static_template (&dec_src, "src");
  gst_pad_set_event_function (self->sink, dec_event);
  gst_pad_set_chain_function (self->sink, dec_chain);
  gst_element_add_pad (GST_ELEMENT (self), self->sink);
  gst_element_add_pad (GST_ELEMENT (self), self->src);
}

static void
standin_dec_class_init (StandinDecClass * klass)
{
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &dec_sink);
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &dec_src);
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "stand-in",
      "Codec/Decoder/Video/Hardware", "-", "-");
}

/* -------------------------------------------------------------------------- the cases */

static GstElement *
start (const char *text, const char *file)
{
  gchar *all = g_strdup_printf ("filesrc location=%s ! %s", file, text);
  GError *error = NULL;
  GstElement *pipeline = gst_parse_launch (all, &error);

  CHECK (pipeline && !error, "%s: %s", all, error ? error->message : "");
  g_free (all);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  return pipeline;
}

static gboolean
ends_well (GstElement * pipeline, int seconds)
{
  GstBus *bus = gst_element_get_bus (pipeline);
  GstMessage *message = gst_bus_timed_pop_filtered (bus, seconds * GST_SECOND,
      GST_MESSAGE_ERROR | GST_MESSAGE_EOS);
  gboolean eos = message && GST_MESSAGE_TYPE (message) == GST_MESSAGE_EOS;

  if (message && !eos) {
    GError *error;
    gchar *debug;

    gst_message_parse_error (message, &error, &debug);
    printf ("error: %s (%s)\n", error->message, debug);
    g_error_free (error);
    g_free (debug);
  } else if (!message)
    printf ("no end after %d s, %d pictures\n", seconds, shown);
  if (message)
    gst_message_unref (message);
  gst_object_unref (bus);
  return eos;
}

static void
stop (GstElement * pipeline)
{
  CHECK (gst_element_set_state (pipeline, GST_STATE_NULL) != GST_STATE_CHANGE_FAILURE, "can't stop");
  gst_object_unref (pipeline);
  CHECK (standin_hma_live == 0, "%d of the screen's pictures not given back", standin_hma_live);
  CHECK (wrong == 0, "%d wrong pictures", wrong);
}

static void
wait_shown (int count)
{
  for (int i = 0; i < 3000 && g_atomic_int_get (&shown) < count; i++)
    g_usleep (10000);
  CHECK (shown >= count, "only %d pictures", shown);
}

static void
seek_with (GstElement * pipeline, GstSeekFlags how, GstClockTime to)
{
  CHECK (gst_element_seek_simple (pipeline, GST_FORMAT_TIME,
          GST_SEEK_FLAG_FLUSH | how, to), "seek refused");
}

static void
seek (GstElement * pipeline, GstClockTime to)
{
  seek_with (pipeline, GST_SEEK_FLAG_KEY_UNIT, to);
}

int
main (int argc, char **argv)
{
  static const char *direct = "matroskademux ! h264parse ! hi10dec ! standinsink sync=false";
  static const char *timed = "matroskademux ! h264parse ! hi10dec ! standinsink sync=true";
  const char *name = argv[1], *file = argv[2];
  GstElement *p;
  int all = 0;

  gst_init (NULL, NULL);
  setvbuf (stdout, NULL, _IONBF, 0);
  gst_element_register (NULL, "standinsink", 0, standin_sink_get_type ());
  gst_element_register (NULL, "standindec", 256, standin_dec_get_type ());
  if (argc > 3) {
    gsize size, used = 0;
    gchar *data;

    CHECK (g_file_get_contents (argv[3], &data, &size, NULL), "no %s", argv[3]);
    for (int a = 4; a + 2 < argc; a += 3, ref_sets++) {
      refs[ref_sets].count = atoi (argv[a]);
      refs[ref_sets].width = atoi (argv[a + 1]);
      refs[ref_sets].height = atoi (argv[a + 2]);
      refs[ref_sets].data = (guint8 *) data + used;
      used += (gsize) refs[ref_sets].count * refs[ref_sets].width * refs[ref_sets].height * 3;
      all += refs[ref_sets].count;
    }
    /* Three bytes a pixel: 1.5 samples of 2 bytes. */
    CHECK (used == size, "the reference has %u bytes, not %u", (guint) size, (guint) used);
  }

  if (strcmp (name, "all") == 0) {
    p = start (direct, file);
    CHECK (ends_well (p, 120), "no end");
    CHECK (shown == all && first_pts == 0, "%d of %d pictures", shown, all);
    stop (p);
  } else if (strcmp (name, "sizes") == 0) {     /* two films of different size in one stream */
    p = start ("h264parse ! hi10dec ! standinsink sync=false", file);
    CHECK (ends_well (p, 120), "no end");
    CHECK (shown == all, "%d of %d pictures", shown, all);
    stop (p);
  } else if (strcmp (name, "seek") == 0) {      /* back and forth while it decodes */
    static const int to[] = { 3, 1, 4, 0, 2, 4, 1 };

    p = start (direct, file);
    wait_shown (10);
    for (guint i = 0; i < G_N_ELEMENTS (to); i++) {
      seek (p, to[i] * GST_SECOND);
      g_usleep (150000 * (i % 3));
    }
    CHECK (ends_well (p, 120), "no end");
    CHECK (last_pts + GST_MSECOND >= GST_SECOND * (all - 1) / 24,
        "ended at %" GST_TIME_FORMAT, GST_TIME_ARGS (last_pts));
    stop (p);
  } else if (strcmp (name, "pause") == 0) {     /* all pictures are taken and the decoder waits */
    int held;

    p = start (timed, file);
    wait_shown (12);
    gst_element_set_state (p, GST_STATE_PAUSED);
    gst_element_get_state (p, NULL, NULL, 10 * GST_SECOND);
    held = shown;
    g_usleep (700000);
    CHECK (shown == held, "it goes on while paused");
    seek (p, 2 * GST_SECOND);
    gst_element_get_state (p, NULL, NULL, 10 * GST_SECOND);
    gst_element_set_state (p, GST_STATE_PLAYING);
    CHECK (ends_well (p, 120), "no end");
    /* From the last keyframe at or before 2 s to the end, none twice and none missing. */
    CHECK (first_pts <= 2 * GST_SECOND && shown - held == all - (int) ((first_pts * 24 + GST_SECOND / 2) / GST_SECOND),
        "%d pictures from %" GST_TIME_FORMAT, shown - held, GST_TIME_ARGS (first_pts));
    stop (p);
  } else if (strcmp (name, "exact") == 0) {     /* decoded from the keyframe, shown from the target */
    int held;

    p = start (timed, file);
    wait_shown (3);
    gst_element_set_state (p, GST_STATE_PAUSED);
    gst_element_get_state (p, NULL, NULL, 10 * GST_SECOND);
    held = shown;
    seek_with (p, GST_SEEK_FLAG_ACCURATE, 2500 * GST_MSECOND);
    gst_element_get_state (p, NULL, NULL, 10 * GST_SECOND);
    gst_element_set_state (p, GST_STATE_PLAYING);
    wait_shown (held + 1);
    CHECK (first_pts + GST_SECOND / 24 > 2500 * GST_MSECOND && first_pts < 2600 * GST_MSECOND,
        "starts at %" GST_TIME_FORMAT, GST_TIME_ARGS (first_pts));
    stop (p);
  } else if (strcmp (name, "stop") == 0) {      /* in the middle, playing and paused */
    for (int i = 0; i < 6; i++) {
      first_pts = GST_CLOCK_TIME_NONE;
      shown = 0;
      p = start (i & 1 ? direct : timed, file);
      wait_shown (3 * i + 1);
      if (i > 3)
        gst_element_set_state (p, GST_STATE_PAUSED);
      stop (p);
    }
  } else if (strcmp (name, "memory") == 0) {    /* none left for the screen: an error, no hang */
    standin_hma_fail = 1;
    p = start (direct, file);
    CHECK (!ends_well (p, 30) && shown == 0, "it went on");
    stop (p);
  } else if (strcmp (name, "ours") == 0 || strcmp (name, "lg") == 0) {  /* who gets this film? */
    p = start ("decodebin3 ! standinsink sync=false", file);
    CHECK (ends_well (p, 120), "no end");
    CHECK (shown > 0 && in_lg_decoder == (name[0] == 'l'), "the film went to %s",
        in_lg_decoder ? "LG's decoder" : "ours");
    stop (p);
  } else if (strcmp (name, "absent") == 0) {    /* another webOS: no element at all */
    CHECK (gst_element_factory_find ("hi10dec") == NULL, "hi10dec is there");
  } else if (strcmp (name, "damaged") == 0) {   /* gets to the end whatever is in it */
    p = start (direct, file);
    CHECK (ends_well (p, 120), "no end");
    stop (p);
  } else
    CHECK (0, "no such case");
  printf ("ok: %s %s, %d pictures\n", name, file, shown);
  return 0;
}
