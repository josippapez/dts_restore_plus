/* Host test of ../gst114/gstdtseac3.c. run-dtseac3.sh makes the files and runs it:
 *   test-dtseac3 NOISE.dts STEREO.dts MONO.dts HDMA.dts [OTHER.dts...]
 * NOISE.dts has 5.1 with a different noise on every channel, STEREO.dts a tone on the left and
 * a higher one on the right, HDMA.dts is DTS-HD MA 5.1. What the element sends is decoded
 * again, put at its time in the film and compared with FFmpeg's own decode of the DTS. Of any
 * other file with 5.1 or more (6.1, 7.1, 96 kHz) only the length and the channels are checked. */
#include "../gst114/gstdtseac3.c"

#include <math.h>
#include <stdio.h>

#define RATE 48000
#define SECONDS 60
#define LENGTH (SECONDS * RATE)
#define WINDOW 4096
#define MAX_LAG 1200            /* 25 ms */
/* FFmpeg's own E-AC-3 encoder at 960 kbit/s keeps 0.95 of six unrelated noises. */
#define ALIKE 0.93
#define OK_LAG (960 + 256)      /* SYNC_TOLERANCE, and what every E-AC-3 decoder adds */

typedef struct { guint8 *data; int size; } Frame;
typedef struct
{
  guint8 *file;
  Frame *frames;
  int n, samples, rate;         /* samples in a frame */
} Track;

static float *want[6], *got[6];
static GstPad *src, *sink;
static GstElement *element;
static AVCodecContext *eac3;
static GstFlowReturn answer = GST_FLOW_OK;
static int buffers, frame_size, wrong_size, failures, channels, frame_samples;
static GString *told;           /* what came out, in order: "caps segment sound ..." */
static GstClockTime first, end;
static GstClockTime since;      /* the first sound after the last segment, */
static GstClockTime ended;      /* and the end of what came before it */

static void
check (gboolean ok, const char *what)
{
  printf ("%s  %s\n", ok ? "ok  " : "FAIL", what);
  failures += !ok;
}

static void
place (float *const *to, const AVFrame * f, gint64 at)
{
  frame_samples = f->nb_samples;
  for (int c = 0; c < 6; c++)
    for (int i = 0; i < f->nb_samples; i++) {
      const guint8 *data = c < f->channels ? f->extended_data[c] : NULL;

      if (at + i < 0 || at + i >= LENGTH)
        continue;
      to[c][at + i] = data == NULL ? 0 :
          f->format == AV_SAMPLE_FMT_FLTP ? ((const float *) data)[i] :
          f->format == AV_SAMPLE_FMT_S32P ? ((const gint32 *) data)[i] / 2147483648.0f :
          ((const gint16 *) data)[i] / 32768.0f;
    }
}

static AVCodecContext *
decoder (enum AVCodecID id)
{
  const AVCodec *codec = avcodec_find_decoder (id);
  AVCodecContext *ctx = avcodec_alloc_context3 (codec);

  g_assert (codec != NULL && avcodec_open2 (ctx, codec, NULL) == 0);
  return ctx;
}

static void
decode_to (AVCodecContext * ctx, guint8 * data, int size, float *const *to, gint64 at)
{
  AVPacket *pkt = av_packet_alloc ();
  AVFrame *f = av_frame_alloc ();

  g_assert (av_new_packet (pkt, size) == 0);
  memcpy (pkt->data, data, size);
  g_assert (avcodec_send_packet (ctx, pkt) == 0);
  while (avcodec_receive_frame (ctx, f) == 0) {
    g_assert (f->format == AV_SAMPLE_FMT_FLTP || f->format == AV_SAMPLE_FMT_S32P ||
        f->format == AV_SAMPLE_FMT_S16P);
    place (to, f, at);
  }
  av_frame_free (&f);
  av_packet_free (&pkt);
}

/* Splits the file in frames, with FFmpeg's decode of each in `want`. */
static Track
load (const char *path)
{
  Track t = { 0 };
  gsize length;
  AVCodecContext *dca = decoder (AV_CODEC_ID_DTS);
  AVCodecParserContext *parser = av_parser_init (AV_CODEC_ID_DTS);
  GArray *frames = g_array_new (FALSE, FALSE, sizeof (Frame));

  g_assert (g_file_get_contents (path, (gchar **) & t.file, &length, NULL));
  for (gsize at = 0; at <= length;) {
    Frame f;
    uint8_t *data;
    int used = av_parser_parse2 (parser, dca, &data, &f.size, t.file + at, length - at,
        AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);

    if (f.size > 0) {
      f.data = g_malloc (f.size);
      memcpy (f.data, data, f.size);
      g_array_append_val (frames, f);
    } else if (at == length)
      break;
    at += used;
  }
  t.n = frames->len;
  t.frames = (Frame *) g_array_free (frames, FALSE);
  g_assert (t.n > 0);
  for (int c = 0; c < 6; c++)
    memset (want[c], 0, LENGTH * sizeof (float));
  decode_to (dca, t.frames[0].data, t.frames[0].size, want, 0);
  t.rate = dca->sample_rate;
  t.samples = frame_samples;
  for (int i = 1; i < t.n; i++)
    decode_to (dca, t.frames[i].data, t.frames[i].size, want, (gint64) i * t.samples);
  avcodec_free_context (&dca);
  av_parser_close (parser);
  return t;
}

static GstFlowReturn
receive (GstPad * pad, GstObject * parent, GstBuffer * buf)
{
  GstMapInfo map;

  buffers++;
  if (!g_str_has_suffix (told->str, "sound "))
    g_string_append (told, "sound ");
  if (!GST_CLOCK_TIME_IS_VALID (first))
    first = GST_BUFFER_PTS (buf);
  if (!GST_CLOCK_TIME_IS_VALID (since))
    since = GST_BUFFER_PTS (buf);
  end = GST_BUFFER_PTS (buf) + GST_BUFFER_DURATION (buf);
  gst_buffer_map (buf, &map, GST_MAP_READ);
  wrong_size += (int) map.size != frame_size;
  decode_to (eac3, map.data, map.size, got,
      gst_util_uint64_scale_round (GST_BUFFER_PTS (buf), RATE, GST_SECOND));
  gst_buffer_unmap (buf, &map);
  gst_buffer_unref (buf);
  return answer;
}

/* What the pads downstream are told. */
static gboolean
listen (GstPad * pad, GstObject * parent, GstEvent * event)
{
  GstCaps *caps;

  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    gst_event_parse_caps (event, &caps);
    gst_structure_get_int (gst_caps_get_structure (caps, 0), "channels", &channels);
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_SEGMENT) {
    ended = end;
    since = GST_CLOCK_TIME_NONE;
  }
  g_string_append_printf (told, "%s ", GST_EVENT_TYPE_NAME (event));
  gst_event_unref (event);
  return TRUE;
}

static void
segment (void)
{
  GstSegment seg;

  gst_segment_init (&seg, GST_FORMAT_TIME);
  gst_pad_push_event (src, gst_event_new_segment (&seg));
}

static gboolean
told_first (const char *events)
{
  return g_str_has_prefix (told->str, events);
}

static void
gap (double from, double length)
{
  gst_pad_push_event (src, gst_event_new_gap (from * GST_SECOND, length * GST_SECOND));
}

static void
flush (void)
{
  gst_pad_push_event (src, gst_event_new_flush_start ());
  gst_pad_push_event (src, gst_event_new_flush_stop (TRUE));
}

static void
forget (void)
{
  for (int c = 0; c < 6; c++)
    memset (got[c], 0, LENGTH * sizeof (float));
  buffers = wrong_size = 0;
  first = end = since = ended = GST_CLOCK_TIME_NONE;
  avcodec_free_context (&eac3);
  eac3 = decoder (AV_CODEC_ID_EAC3);
}

/* A pad without a template takes only the first caps it was given. */
static GstStaticPadTemplate anything = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK,
    GST_PAD_ALWAYS, GST_STATIC_CAPS_ANY);

static void
start (const char *caps)
{
  GstCaps *c = gst_caps_from_string (caps);

  element = gst_element_factory_make ("dtseac3parse", NULL);
  g_assert (element != NULL);
  src = gst_pad_new ("src", GST_PAD_SRC);
  sink = gst_pad_new_from_static_template (&anything, "sink");
  gst_pad_set_chain_function (sink, receive);
  gst_pad_set_event_function (sink, listen);
  channels = 0;
  g_string_truncate (told, 0);
  frame_size = 3840;            /* 960 kbit/s */
  GstPad *in = gst_element_get_static_pad (element, "sink");
  GstPad *out = gst_element_get_static_pad (element, "src");
  g_assert (gst_pad_link (src, in) == GST_PAD_LINK_OK && gst_pad_link (out, sink) == GST_PAD_LINK_OK);
  gst_object_unref (in);
  gst_object_unref (out);
  gst_pad_set_active (src, TRUE);
  gst_pad_set_active (sink, TRUE);
  g_assert (gst_element_set_state (element, GST_STATE_PLAYING) == GST_STATE_CHANGE_SUCCESS);
  forget ();
  gst_pad_push_event (src, gst_event_new_stream_start ("test"));
  gst_pad_push_event (src, gst_event_new_caps (c));
  gst_caps_unref (c);
  segment ();
}

static void
stop (void)
{
  gst_element_set_state (element, GST_STATE_NULL);
  gst_pad_set_active (src, FALSE);
  gst_pad_set_active (sink, FALSE);
  gst_object_unref (element);
  gst_object_unref (src);
  gst_object_unref (sink);
}

/* Matroska's times: rounded to the millisecond. */
static GstClockTime
film_time (const Track * t, int i)
{
  return gst_util_uint64_scale_round ((guint64) i * t->samples, 1000, t->rate) * GST_MSECOND;
}

static GstFlowReturn
feed_one (const Track * t, int i, gboolean damaged)
{
  GstBuffer *buf = gst_buffer_new_allocate (NULL, t->frames[i].size, NULL);

  gst_buffer_fill (buf, 0, t->frames[i].data, t->frames[i].size);
  if (damaged)
    gst_buffer_memset (buf, 4, 0xff, t->frames[i].size - 4);
  GST_BUFFER_PTS (buf) = film_time (t, i);
  return gst_pad_push (src, buf);
}

static void
feed (const Track * t, int from, int to)
{
  for (int i = from; i < to; i++)
    if (feed_one (t, i, FALSE) != GST_FLOW_OK)
      failures++;
}

static double
likeness (const float *a, const float *b)
{
  double ab = 0, aa = 1e-12, bb = 1e-12;

  for (int i = 0; i < WINDOW; i++) {
    ab += a[i] * b[i];
    aa += a[i] * a[i];
    bb += b[i] * b[i];
  }
  return ab / sqrt (aa * bb);
}

/* Under -70 dB: a silent channel has nothing to compare. */
static gboolean
quiet (const float *a)
{
  double aa = 0;

  for (int i = 0; i < WINDOW; i++)
    aa += a[i] * a[i];
  return aa < WINDOW * 1e-7;
}

/* Between the two times, every half second: each channel is the film's own, and on time. */
static void
compare (const char *what, double from, double to)
{
  int worst = 0, windows = 0;
  double least = 1;
  char line[160];

  for (double s = from; s + 0.2 < to; s += 0.5, windows++) {
    int at = (int) (s * RATE) + MAX_LAG, lag = 0;
    double best = -1;

    for (int l = -MAX_LAG; l <= MAX_LAG; l++) {
      double v = likeness (want[0] + at, got[0] + at + l);
      if (v > best) {
        best = v;
        lag = l;
      }
    }
    for (int c = 0; c < 6; c++)
      if (!quiet (want[c] + at) || !quiet (got[c] + at + lag))
        least = MIN (least, likeness (want[c] + at, got[c] + at + lag));
    if (abs (lag) > abs (worst))
      worst = lag;
  }
  snprintf (line, sizeof line, "%s: %d places, off by %d samples at most, likeness %.3f",
      what, windows, worst, least);
  check (windows > 0 && abs (worst) <= OK_LAG && least > ALIKE, line);
}

/* A DTS decoder of a higher rank, as avdec_dca is once gstcool.conf raises it. */
typedef GstElement Rival;
typedef GstElementClass RivalClass;
GType rival_get_type (void);
G_DEFINE_TYPE (Rival, rival, GST_TYPE_ELEMENT);
static GstStaticPadTemplate rival_sink = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK,
    GST_PAD_ALWAYS, GST_STATIC_CAPS ("audio/x-dts"));
static GstStaticPadTemplate rival_src = GST_STATIC_PAD_TEMPLATE ("src", GST_PAD_SRC,
    GST_PAD_ALWAYS, GST_STATIC_CAPS ("audio/x-raw"));

static void
rival_class_init (RivalClass * klass)
{
  gst_element_class_add_static_pad_template (klass, &rival_sink);
  gst_element_class_add_static_pad_template (klass, &rival_src);
  gst_element_class_set_static_metadata (klass, "Rival", "Codec/Decoder/Audio", "Rival", "test");
}

static void
rival_init (Rival * self)
{
  gst_element_add_pad (self, gst_pad_new_from_static_template (&rival_sink, "sink"));
  gst_element_add_pad (self, gst_pad_new_from_static_template (&rival_src, "src"));
}

static void
pad_added (GstElement * bin, GstPad * pad, gpointer data)
{
  GstCaps *caps = gst_pad_get_current_caps (pad);
  GstElement *fake = gst_element_factory_make ("fakesink", NULL);
  GstPad *in = gst_element_get_static_pad (fake, "sink");

  if (caps != NULL)
    *(gboolean *) data = gst_structure_has_name (gst_caps_get_structure (caps, 0), "audio/x-eac3");
  if (caps != NULL)
    gst_caps_unref (caps);
  gst_bin_add (GST_BIN (GST_OBJECT_PARENT (bin)), fake);
  gst_element_sync_state_with_parent (fake);
  gst_pad_link (pad, in);
  gst_object_unref (in);
}

static void
autoplug (const char *path)
{
  gboolean dolby = FALSE;
  GstElement *pipe, *bin;
  gchar *line;
  GstBus *bus;
  GstMessage *msg;

  gst_element_register (NULL, "rivaldts", 1000, rival_get_type ());
  /* LG's TVs have no dcaparse, which would come before it here and change nothing. */
  line = g_strdup_printf ("filesrc location=%s ! audio/x-dts ! decodebin name=d caps=audio/x-eac3", path);
  pipe = gst_parse_launch (line, NULL);
  g_free (line);
  bin = gst_bin_get_by_name (GST_BIN (pipe), "d");
  g_signal_connect (bin, "pad-added", G_CALLBACK (pad_added), &dolby);
  gst_element_set_state (pipe, GST_STATE_PLAYING);
  bus = gst_element_get_bus (pipe);
  msg = gst_bus_timed_pop_filtered (bus, 60 * GST_SECOND, GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  check (dolby && msg != NULL && GST_MESSAGE_TYPE (msg) == GST_MESSAGE_EOS,
      "decodebin picks it before a DTS decoder of a higher rank, and gets Dolby Digital Plus");
  if (msg != NULL)
    gst_message_unref (msg);
  gst_element_set_state (pipe, GST_STATE_NULL);
  gst_object_unref (bus);
  gst_object_unref (bin);
  gst_object_unref (pipe);
}

/* How much of a tone there is in a second of what came out, 0 to 1. */
static double
tone (int channel, double hz)
{
  double re = 0, im = 0, all = 1e-12;

  for (int i = RATE; i < 2 * RATE; i++) {
    double v = got[channel][i];
    re += v * cos (2 * G_PI * hz * i / RATE);
    im += v * sin (2 * G_PI * hz * i / RATE);
    all += v * v;
  }
  return 2 * (re * re + im * im) / RATE / all;
}

/* A mono or a stereo track, from start to end and after a seek. */
static void
two_channels (const char *what, const Track * t, double left, double right)
{
  double length = (double) t->n * t->samples / t->rate;
  char line[160];

  start ("audio/x-dts, channels=(int)6");       /* a header that is wrong */
  frame_size = 1792;            /* 448 kbit/s */
  feed (t, 0, t->n);
  gst_pad_push_event (src, gst_event_new_eos ());
  snprintf (line, sizeof line, "%s goes out as stereo, and the caps say so first", what);
  check (channels == 2 && told_first ("stream-start caps segment sound ") && wrong_size == 0 &&
      eac3->channels == 2, line);
  snprintf (line, sizeof line, "%s keeps its length at 48 kHz", what);
  check (fabs (end / 1e9 - length) < 0.040, line);
  snprintf (line, sizeof line, "%s has the right sound on each side (%.3f, %.3f)", what,
      tone (0, left), tone (1, right));
  check (tone (0, left) > 0.99 && tone (1, right) > 0.99, line);
  flush ();
  forget ();
  segment ();
  feed (t, 0, t->n);
  snprintf (line, sizeof line, "%s stays so after a seek", what);
  check (buffers > 50 && wrong_size == 0 && channels == 2 && tone (1, right) > 0.99, line);
  stop ();
}

/* The whole track is there, and at most the silence that fills up the last frame follows. */
static gboolean
ends_at (double length)
{
  return end / 1e9 > length - 0.001 && end / 1e9 < length + 0.001 + (double) OUT_FRAME / OUT_RATE;
}

/* One buffer of its own size, so that a read past its end is seen. */
static GstFlowReturn
feed_bytes (const guint8 * data, gsize size, GstClockTime pts)
{
  guint8 *copy = g_malloc (size);
  GstBuffer *buf;

  memcpy (copy, data, size);
  buf = gst_buffer_new_wrapped (copy, size);
  GST_BUFFER_PTS (buf) = pts;
  return gst_pad_push (src, buf);
}

/* A file or a stream that isn't cut where the frames are. */
static void
blocks (const Track * t, gsize size)
{
  gsize length = 0;
  char line[80];

  for (int i = 0; i < t->n; i++)
    length += t->frames[i].size;
  start ("audio/x-dts");
  for (gsize at = 0; at < length; at += size)
    failures += feed_bytes (t->file + at, MIN (size, length - at), at == 0 ? 0 :
        GST_CLOCK_TIME_NONE) != GST_FLOW_OK;
  gst_pad_push_event (src, gst_event_new_eos ());
  snprintf (line, sizeof line, "in blocks of %d bytes", (int) size);
  compare (line, 0.5, (double) t->n * t->samples / t->rate);
  stop ();
}

/* A DVD's packs: two bytes say where in the pack its first frame starts, counted from 1, and
 * the time is that frame's. */
static void
packs (const Track * t)
{
  guint8 pack[2015];
  gsize at = 0, begins = 0, length = 0;
  int frame = 0;

  for (int i = 0; i < t->n; i++)
    length += t->frames[i].size;
  start ("audio/x-private1-dts");
  for (; at < length; at += 2013) {
    gsize size = MIN (2013, length - at);

    while (frame < t->n && begins < at)
      begins += t->frames[frame++].size;
    gboolean starts = frame < t->n && begins < at + size;
    GST_WRITE_UINT16_BE (pack, starts ? begins - at + 1 : 0);
    memcpy (pack + 2, t->file + at, size);
    failures += feed_bytes (pack, size + 2, starts ? film_time (t, frame) :
        GST_CLOCK_TIME_NONE) != GST_FLOW_OK;
  }
  gst_pad_push_event (src, gst_event_new_eos ());
  compare ("a DVD's packs", 0.5, (double) t->n * t->samples / t->rate);
  stop ();
}

/* Something that says it is DTS and isn't, then the real thing. */
static void
not_dts (const Track * t, int second)
{
  guint8 junk[2000];
  guint most = 0;

  start ("audio/x-dts");
  for (gsize i = 0; i < sizeof junk; i++)
    junk[i] = i * 7 % 101;
  for (int i = 0; i < 2000; i++) {      /* 4 MB */
    failures += feed_bytes (junk, sizeof junk, i * 10 * GST_MSECOND) != GST_FLOW_OK;
    most = MAX (most, GST_DTSEAC3PARSE (element)->pending);
  }
  check (most <= MAX_FRAME + sizeof junk, "what isn't DTS doesn't pile up");
  check (told_first ("stream-start caps segment gap ") && buffers == 0, "and the film can go on");
  feed (t, 25 * second, 28 * second);
  compare ("then the DTS after it", 25.5, 27.5);
  stop ();
}

static void
other (const char *path)
{
  Track t = load (path);
  double length = (double) t.n * t.samples / t.rate;
  char line[200];

  start ("audio/x-dts");
  feed (&t, 0, t.n);
  gst_pad_push_event (src, gst_event_new_eos ());
  snprintf (line, sizeof line, "%s: 5.1, %.3f of %.3f s", strrchr (path, '/') + 1, end / 1e9, length);
  check (channels == 6 && eac3->channels == 6 && wrong_size == 0 && ends_at (length), line);
  stop ();
}

int
main (int argc, char **argv)
{
  Track noise, stereo, mono, hdma;
  GstCaps *hd;
  double length;
  int second, not_linked = 0;

  gst_init (NULL, NULL);
  g_assert (argc >= 5);
  told = g_string_new (NULL);
  g_assert (gst_plugin_register_static (GST_VERSION_MAJOR, GST_VERSION_MINOR, "dtseac3", "test",
          plugin_init, "1", "LGPL", "test", "test", "test"));
  for (int c = 0; c < 6; c++) {
    want[c] = g_new0 (float, LENGTH);
    got[c] = g_new0 (float, LENGTH);
  }

  noise = load (argv[1]);
  length = (double) noise.n * noise.samples / noise.rate;
  second = noise.rate / noise.samples;
  g_assert (length > 25 && length < SECONDS - 1);

  start ("audio/x-dts");
  feed (&noise, 0, noise.n);
  gst_pad_push_event (src, gst_event_new_eos ());
  compare ("a whole track", 0.5, length);
  check (first == 0 && ends_at (length), "it starts and ends with the track");
  check (wrong_size == 0, "every frame is 960 kbit/s");
  check (channels == 6 && g_str_equal (told->str, "stream-start caps segment sound eos "),
      "5.1 goes out as 5.1, and the caps say so first");
  /* A seek back after the end. */
  flush ();
  forget ();
  segment ();
  feed (&noise, 5 * second, 9 * second);
  check (first == film_time (&noise, 5 * second), "after a seek the time is the film's");
  compare ("a seek back after the end", 5.5, 8.5);
  /* And one while it plays. */
  flush ();
  forget ();
  segment ();
  feed (&noise, 14 * second, 17 * second);
  check (first == film_time (&noise, 14 * second), "a seek while it plays leaves nothing behind");
  compare ("a seek while it plays", 14.5, 16.5);
  /* The film's times go back by 300 ms: what comes twice is heard once. */
  feed (&noise, 17 * second - 28, 21 * second);
  compare ("after times that go back", 17.5, 20.5);
  /* A new segment without a seek. The old one's sound comes before it. */
  segment ();
  check (ended >= film_time (&noise, 21 * second), "a new segment waits for the sound before it");
  feed (&noise, 21 * second - 28, 24 * second);
  check (since == film_time (&noise, 21 * second - 28), "and has its own times");
  compare ("in a new segment", 21.5, 23.5);
  stop ();

  /* The demuxer sends a gap when a track has nothing for a while: the film waits for no sound. */
  start ("audio/x-dts");
  gap (0, 5);
  check (g_str_equal (told->str, "stream-start caps segment gap ") && channels == 6,
      "a gap before the first frame goes on, after the caps");
  feed (&noise, 5 * second, 8 * second);
  gap (8, 2);
  check (ended == GST_CLOCK_TIME_NONE && end >= film_time (&noise, 8 * second) &&
      g_str_has_suffix (told->str, "sound gap "), "a gap comes after the sound before it");
  feed (&noise, 10 * second, 13 * second);
  compare ("before a gap", 5.5, 7.5);
  compare ("after a gap", 10.5, 12.5);
  stop ();
  start ("audio/x-dts, channels=(int)2");
  gap (0, 5);
  check (channels == 2, "until then the caps have the header's channels");
  stop ();

  start ("audio/x-unknown, codec-id=(string)A_DTS");
  feed (&noise, 0, 5 * second);
  feed (&noise, 5 * second + 30, 12 * second);  /* 320 ms missing */
  for (int i = 12 * second; i < 12 * second + 30; i++)
    failures += feed_one (&noise, i, TRUE) != GST_FLOW_OK;
  feed (&noise, 12 * second + 30, 16 * second);
  feed (&noise, 19 * second, 24 * second);      /* 3 s missing */
  compare ("before the first gap", 0.5, 4.5);
  compare ("after a short gap", 6, 11);
  compare ("after damaged frames", 13, 15);
  compare ("after a long gap", 20, 23);
  stop ();

  start ("audio/x-dts");
  answer = GST_FLOW_NOT_LINKED;
  for (int i = 0; i < 6 * second; i++)
    not_linked += feed_one (&noise, i, FALSE) == GST_FLOW_NOT_LINKED;
  check (not_linked > 0, "it says so when nobody plays the track");
  compare ("and loses nothing of it", 0.5, 5.5);
  answer = GST_FLOW_OK;
  forget ();
  feed (&noise, 6 * second, 12 * second);
  compare ("a track picked half way", 6.5, 11);
  stop ();

  autoplug (argv[1]);
  blocks (&noise, 1000);
  blocks (&noise, 2013);
  blocks (&noise, 4096);
  packs (&noise);
  not_dts (&noise, second);

  stereo = load (argv[2]);
  g_assert (stereo.rate == 44100);
  two_channels ("44.1 kHz stereo", &stereo, 300, 700);
  mono = load (argv[3]);
  two_channels ("mono", &mono, 300, 300);

  /* A track changed for one with other channels, and one with nothing in it. */
  start ("audio/x-dts");
  frame_size = 1792;
  feed (&mono, 0, mono.n);
  check (channels == 2 && buffers > 50 && wrong_size == 0, "a mono track, then");
  hd = gst_caps_new_empty_simple ("audio/x-dtsh");
  gst_pad_push_event (src, gst_event_new_caps (hd));
  gst_caps_unref (hd);
  forget ();
  frame_size = 3840;
  feed (&noise, 0, second);
  check (channels == 6 && wrong_size == 0 && buffers > 20, "a 5.1 one on the same pad");
  stop ();
  start ("audio/x-dts");
  gst_pad_push_event (src, gst_event_new_eos ());
  check (channels == 6 && g_str_equal (told->str, "stream-start caps segment eos "),
      "an empty track still says what it is");
  stop ();

  hdma = load (argv[4]);
  length = (double) hdma.n * hdma.samples / hdma.rate;
  start ("audio/x-dtsh");
  feed (&hdma, 0, hdma.n);
  gst_pad_push_event (src, gst_event_new_eos ());
  compare ("DTS-HD MA 5.1", 0.5, length);
  check (channels == 6 && wrong_size == 0 && ends_at (length), "it goes out as 5.1, all of it");
  stop ();
  blocks (&hdma, 4096);
  for (int i = 5; i < argc; i++)
    other (argv[i]);

  printf (failures ? "%d FAILED\n" : "all passed\n", failures);
  return failures != 0;
}
