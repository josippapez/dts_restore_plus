/* test-adecswitch-truehd-lg.c: TrueHD handed to LG's own decoder (opt-in).
 *
 * LG's side is faked as far as gstadecswitch.c sees it: a decproxy that creates
 * GstLgAudioDecAc3 when caps come, which announces itself with DUMMY caps and
 * then starts the decoder with the codec found in its decoder object.
 *
 * Usage: test-adecswitch-truehd-lg 48k.thd 96k.thd [48k.spdif]
 *        test-adecswitch-truehd-lg unknown      (a library that isn't in the table)
 *        test-adecswitch-truehd-lg tv 48k.thd <build id> <its codec number of MAT>
 * run-tests.sh sets LGROUTE_RUN, TRUEHD_LG_MARKER and LG_AUDIODEC. */
#include <dlfcn.h>
#include <glib/gstdio.h>
#include <gst/gst.h>

static gint receiver, unmixed = -1;
static int fake_unmixed (void) { return unmixed; }
static int fake_receiver (void) { return receiver; }
static gint library;
static int fake_get_codec_type (gpointer decoder, guint *codec);
static guint mat = 21;          /* MAT in this library */
static const gchar *fake_get_codec_name (guint codec) { return codec == mat ? "MAT" : "AAC"; }
static void *
fake_dlopen (const char *name, int flags)
{
  g_assert_true (flags & RTLD_NOLOAD);
  return strstr (name, "libgstlgaudiodec") ? &library : NULL;
}
static void *
fake_dlsym (void *handle, const char *name)
{
  g_assert_true (handle == &library);
  if (!strcmp (name, "lgadec_get_codec_name"))
    return (void *) fake_get_codec_name;
  g_assert_cmpstr (name, ==, "lgadec_get_codec_type");
  return (void *) fake_get_codec_type;
}
static int fake_dlclose (void *handle) { return handle != &library; }
#define dlopen fake_dlopen
#define dlsym fake_dlsym
#define dlclose fake_dlclose
#define lgroute_control_unmixed fake_unmixed
#define LGROUTE_CONTROL_DOLBY
#define lgroute_control_dolby fake_unmixed
#define lgroute_control_receiver fake_receiver
#include "../gstadecswitch.c"

/* A pad that takes new caps, as every real one with a template does. */
static GstPad *
any_pad (const gchar *name, GstPadDirection direction)
{
  GstCaps *caps = gst_caps_new_any ();
  GstPadTemplate *any = gst_pad_template_new (name, direction, GST_PAD_ALWAYS, caps);
  GstPad *pad = gst_pad_new_from_template (any, name);
  gst_object_unref (any);
  gst_caps_unref (caps);
  return pad;
}

/* The decoder object: the codec at its measured place. */
static guint8 object[64];
static guint forced_codec;
static guint started;           /* times the decoder was started */
static guint started_codec;
static gint restarting;         /* 1 while the decoder starts over, and it takes its time when `slow` */
static gboolean slow;
static gint64 restart_over;
static gint early;              /* flushes that came during a restart or right after it */
static gboolean had_sound;      /* the decoder, since its start */
static guint chip_crashes;      /* flushes of one that never had any; MAT doesn't mind */
static guint silence;           /* silent frames of ours that LG's element got */
static gint bursts = -1;        /* what LG's chip packs for a receiver: AC-3 (0), DD+ (1), or not decided yet */
static gint sound_in;           /* since the last stream-start or flush, as LG counts it */
static gint playing_out;        /* 1 while the last track plays out, when `slow` */
static gint flushes;            /* flush-starts that LG's element was told of */
static guint no_segment;        /* sound that came out without one */
static gboolean based;          /* the decoder was told a segment since its start, and */
static guint no_base;           /* frames it got before that */
static gboolean mute;           /* the decoder takes sound and gives none yet */
static GstClockTime out_start;  /* of the last segment that came out */
static GPtrArray *late;         /* the segments LG kept and sent, two references each */
static gchar *started_format;
static GByteArray *taken;       /* what the decoder in use was fed */
static GArray *times, *heard;   /* of the frames it was fed, of the pieces it gave */
static guint discont, raw;      /* raw: buffers with what went in that came out */
static GstCaps *plain_caps;     /* what avdec_truehd was given */
static GstCaps *out_caps;

static int
fake_get_codec_type (gpointer decoder, guint *codec)
{
  g_assert_true (decoder == object);
  memcpy (codec, object + 0x18, sizeof *codec);
  return 0;
}

static void
take (GstBuffer *buffer)
{
  GstMapInfo map;
  GstClockTime pts = GST_BUFFER_PTS (buffer);
  g_assert_true (gst_buffer_map (buffer, &map, GST_MAP_READ));
  g_byte_array_append (taken, map.data, map.size);
  gst_buffer_unmap (buffer, &map);
  g_array_append_val (times, pts);
  if (GST_BUFFER_IS_DISCONT (buffer))
    discont++;
  gst_buffer_unref (buffer);
}

static void
forget (void)
{
  g_byte_array_set_size (taken, 0);
  g_array_set_size (times, 0);
  g_array_set_size (heard, 0);
  discont = raw = 0;
}

typedef struct { GstElement parent; guint8 raw[0x300]; GstPad *src; GstCaps *caps; GstEvent *segment; gboolean sent; } LgDec;
typedef struct { GstElementClass parent; } LgDecClass;
static GType lg_dec_get_type (void);
G_DEFINE_TYPE_WITH_CODE (LgDec, lg_dec, GST_TYPE_ELEMENT, {})

/* LG sends the segment it kept and drops one reference more than it has. */
static void
lg_dec_late_segment (LgDec *self)
{
  GstEvent *segment = g_steal_pointer (&self->segment);

  if (segment == NULL)
    return;
  if (late == NULL)
    late = g_ptr_array_new ();
  g_ptr_array_add (late, gst_event_ref (gst_event_ref (segment)));
  gst_pad_push_event (self->src, segment);
  gst_event_unref (segment);
}

static gboolean
lg_dec_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  LgDec *self = (LgDec *) parent;
  GstCaps *caps;

  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START)
    g_atomic_int_inc (&flushes);
  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP) {
    if (!had_sound && started_codec != mat)
      chip_crashes++;
    bursts = -1;
    g_atomic_int_set (&sound_in, 0);
    self->sent = FALSE;
  }
  if (GST_EVENT_TYPE (event) == GST_EVENT_SEGMENT)
    based = TRUE;
  /* Once it has sent sound, the next segment goes out after the next sound. */
  if (GST_EVENT_TYPE (event) == GST_EVENT_SEGMENT && self->sent) {
    gst_event_take (&self->segment, event);
    return TRUE;
  }
  /* The next track: LG waits until this one has played out, or for a flush. */
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START && slow && g_atomic_int_get (&sound_in)) {
    gint64 played = g_get_monotonic_time () + 2 * G_TIME_SPAN_SECOND;
    gint n = g_atomic_int_get (&flushes);
    g_atomic_int_set (&sound_in, 0);
    g_atomic_int_set (&playing_out, 1);
    while (g_atomic_int_get (&flushes) == n && g_get_monotonic_time () < played)
      g_usleep (100);
    g_atomic_int_set (&playing_out, 0);
  }
  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START
      && (g_atomic_int_get (&restarting) || g_get_monotonic_time () < restart_over + 50 * G_TIME_SPAN_MILLISECOND))
    g_atomic_int_inc (&early);
  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return gst_pad_event_default (pad, parent, event);
  gst_event_parse_caps (event, &caps);
  if (self->caps == NULL || !gst_caps_is_equal (self->caps, caps)) {
    const GstStructure *s = gst_caps_get_structure (caps, 0);
    guint codec = forced_codec ? forced_codec : gst_structure_has_name (s, "audio/x-ac3") ? 2 : 3;
    gint channels = 0;
    gpointer decoder = object;

    /* LG refuses more (lgadec_select_codec). */
    g_assert_true (gst_structure_get_int (s, "channels", &channels) && channels <= 6);
    gst_caps_replace (&self->caps, caps);
    memcpy (object + 0x18, &codec, sizeof codec);
    memcpy ((guint8 *) self + 0x204, &decoder, sizeof decoder);
    g_atomic_int_set (&restarting, 1);
    if (slow)
      g_usleep (60 * G_TIME_SPAN_MILLISECOND);
    caps = gst_caps_from_string ("audio/x-raw,format=S8,rate=8000,channels=1,DUMMY=1");
    gst_pad_push_event (self->src, gst_event_new_caps (caps));
    gst_caps_unref (caps);
    memcpy (&started_codec, object + 0x18, sizeof started_codec);
    started++;
    g_free (started_format);
    started_format = g_strdup (gst_structure_get_string (s, "stream-format"));
    caps = gst_caps_from_string ("audio/x-raw,format=S32LE,rate=48000,channels=10,es=true,codec-str=eac3,"
        "data-rate=192000,data-channels=2,data-bps=16,sample-number=1536,au-length=768,atmos=true");
    gst_caps_set_simple (caps, "codec", G_TYPE_UINT, started_codec, NULL);
    gst_pad_push_event (self->src, gst_event_new_caps (caps));
    gst_caps_unref (caps);
    had_sound = based = FALSE;
    bursts = -1;
    restart_over = g_get_monotonic_time ();
    g_atomic_int_set (&restarting, 0);
  }
  gst_event_unref (event);
  return TRUE;
}

/* The chip decides by the first frame after a start or a flush, and by Atmos objects. */
static void
pack (GstBuffer *buffer)
{
  guint8 head[24];
  gboolean atmos = FALSE;

  if (gst_buffer_extract (buffer, 0, head, sizeof head) < sizeof head || head[0] != 0x0b || head[1] != 0x77)
    return;
  if (bursts < 0)
    bursts = head[5] >> 3 > 10;
  if (gst_adecswitch_dependent_frame (buffer, &atmos) && atmos)
    bursts = 1;
}

/* Decoded sound comes without a time: 20 ms per frame in two pieces, each after
 * its metadata, of one kind and the other. The frame itself comes out as well. */
static GstFlowReturn
lg_dec_chain (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  (void) pad;
  if (gst_buffer_get_size (buffer) == sizeof eac3_silence
      && !gst_buffer_memcmp (buffer, 0, eac3_silence, sizeof eac3_silence)) {
    silence++;
    had_sound = TRUE;
    gst_buffer_unref (buffer);
    return GST_FLOW_OK;
  }
  pack (buffer);
  take (buffer);
  if (GST_IS_ELEMENT (parent) && !strcmp (G_OBJECT_TYPE_NAME (parent), "GstLgAudioDecAc3")) {
    had_sound = TRUE;
    no_base += !based;
    if (mute)
      return GST_FLOW_OK;
    LgDec *self = (LgDec *) parent;
    GstEvent *segment = gst_pad_get_sticky_event (self->src, GST_EVENT_SEGMENT, 0);
    if (segment == NULL)
      no_segment++;
    gst_clear_event (&segment);
    g_atomic_int_set (&sound_in, 1);
    for (guint i = 0; i < 5; i++) {
      static const guint flags[] = { 0x100000, 0, 0x800000, 0, 0x1000000 };
      guint size = flags[i] == 0 ? 480 * 40 : flags[i] == 0x1000000 ? 61440 : 312;
      GstBuffer *sound = gst_buffer_new_allocate (NULL, size, NULL);
      gst_buffer_memset (sound, 0, 0, size);
      GST_BUFFER_PTS (sound) = 0;
      GST_BUFFER_FLAG_SET (sound, flags[i]);
      gst_pad_push (self->src, sound);
    }
    self->sent = TRUE;
    lg_dec_late_segment (self);
  }
  return GST_FLOW_OK;
}

/* LG's element flushes its decoder when it stops. */
static GstStateChangeReturn
lg_dec_change_state (GstElement *element, GstStateChange transition)
{
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY && ((LgDec *) element)->caps != NULL
      && !had_sound && started_codec != mat)
    chip_crashes++;
  return GST_ELEMENT_CLASS (lg_dec_parent_class)->change_state (element, transition);
}

static void
lg_dec_finalize (GObject *obj)
{
  gst_caps_replace (&((LgDec *) obj)->caps, NULL);
  gst_clear_event (&((LgDec *) obj)->segment);
  G_OBJECT_CLASS (lg_dec_parent_class)->finalize (obj);
}

static void
lg_dec_class_init (LgDecClass *klass)
{
  G_OBJECT_CLASS (klass)->finalize = lg_dec_finalize;
  GST_ELEMENT_CLASS (klass)->change_state = lg_dec_change_state;
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "LG", "Codec/Decoder/Audio", "Test", "test");
}

static void
lg_dec_init (LgDec *self)
{
  GstPad *sink = any_pad ("sink", GST_PAD_SINK);
  self->src = any_pad ("src", GST_PAD_SRC);
  gst_pad_set_event_function (sink, lg_dec_event);
  gst_pad_set_chain_function (sink, lg_dec_chain);
  gst_element_add_pad (GST_ELEMENT (self), sink);
  gst_element_add_pad (GST_ELEMENT (self), self->src);
}

/* LG's proxy: a bin that has its decoder from the first caps on. */
typedef struct { GstBin parent; GstPad *sink, *src; } Proxy;
typedef struct { GstBinClass parent; } ProxyClass;
static GType proxy_get_type (void);
G_DEFINE_TYPE (Proxy, proxy, GST_TYPE_BIN)

static GstPadProbeReturn
proxy_probe (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  Proxy *self = data;
  (void) pad;
  if (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) == GST_EVENT_CAPS) {
    /* LG's proxy only links its Dolby decoder when what comes in is Dolby. */
    GstCaps *dolby = gst_caps_from_string ("audio/x-ac3; audio/x-eac3"), *in = gst_pad_peer_query_caps (self->sink, dolby);
    g_assert_false (gst_caps_is_empty (in));
    gst_caps_unref (in);
    in = gst_pad_peer_query_caps (self->sink, NULL);
    g_assert_true (gst_caps_can_intersect (in, dolby));
    gst_caps_unref (in);
    gst_caps_unref (dolby);
  }
  if (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) == GST_EVENT_CAPS
      && GST_BIN_NUMCHILDREN (self) == 0) {
    static const GTypeInfo type = { sizeof (LgDecClass), NULL, NULL, NULL, NULL, NULL,
        sizeof (LgDec), 0, NULL, NULL };
    GType lg = g_type_from_name ("GstLgAudioDecAc3");
    if (lg == 0)
      lg = g_type_register_static (lg_dec_get_type (), "GstLgAudioDecAc3", &type, 0);
    GstElement *decoder = g_object_new (lg, NULL);
    GstPad *target = gst_element_get_static_pad (decoder, "sink");
    gst_bin_add (GST_BIN (self), decoder);
    gst_ghost_pad_set_target (GST_GHOST_PAD (self->sink), target);
    gst_object_unref (target);
    target = gst_element_get_static_pad (decoder, "src");
    gst_ghost_pad_set_target (GST_GHOST_PAD (self->src), target);
    gst_object_unref (target);
    gst_element_sync_state_with_parent (decoder);
  }
  return GST_PAD_PROBE_OK;
}

static void
proxy_class_init (ProxyClass *klass)
{
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "Proxy", "Codec/Decoder/Audio", "Test", "test");
}

static void
proxy_init (Proxy *self)
{
  self->sink = gst_ghost_pad_new_no_target ("sink", GST_PAD_SINK);
  self->src = gst_ghost_pad_new_no_target ("src", GST_PAD_SRC);
  gst_pad_add_probe (self->sink, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, proxy_probe, self, NULL);
  gst_element_add_pad (GST_ELEMENT (self), self->sink);
  gst_element_add_pad (GST_ELEMENT (self), self->src);
}

typedef struct { GstElement parent; } Plain;
typedef struct { GstElementClass parent; } PlainClass;
static GType plain_get_type (void);
G_DEFINE_TYPE (Plain, plain, GST_TYPE_ELEMENT)
static gboolean
plain_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  GstCaps *caps;
  (void) pad; (void) parent;
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    gst_event_parse_caps (event, &caps);
    gst_caps_replace (&plain_caps, caps);
  }
  gst_event_unref (event);
  return TRUE;
}
static void
plain_class_init (PlainClass *klass)
{
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "Plain", "Codec/Decoder/Audio", "Test", "test");
}
static void
plain_init (Plain *self)
{
  GstPad *sink = any_pad ("sink", GST_PAD_SINK);
  gst_pad_set_event_function (sink, plain_event);
  gst_pad_set_chain_function (sink, lg_dec_chain);
  gst_element_add_pad (GST_ELEMENT (self), sink);
  gst_element_add_pad (GST_ELEMENT (self), any_pad ("src", GST_PAD_SRC));
}

static gboolean
out_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  GstCaps *caps;
  (void) pad; (void) parent;
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    gst_event_parse_caps (event, &caps);
    gst_caps_replace (&out_caps, caps);
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_SEGMENT) {
    const GstSegment *segment;
    gst_event_parse_segment (event, &segment);
    out_start = segment->start;
  }
  gst_event_unref (event);
  return TRUE;
}

static GstFlowReturn
out_chain (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  GstClockTime pts = GST_BUFFER_PTS (buffer);
  (void) pad; (void) parent;
  if (GST_BUFFER_FLAG_IS_SET (buffer, 0x1000000))
    raw++;
  else
    g_array_append_val (heard, pts);
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}

/* The pieces from @i on are @start and what follows, metadata with its sound. */
static void
heard_from (guint i, GstClockTime start, guint count)
{
  g_assert_cmpuint (heard->len, >=, i + count);
  for (guint k = 0; k < count; k++) {
    GstClockTime pts = g_array_index (heard, GstClockTime, i + k);
    g_assert_cmpint (ABS (GST_CLOCK_DIFF (start + k / 2 * 10 * GST_MSECOND, pts)), <=, 5 * GST_MSECOND);
    if (k % 2)
      g_assert_true (pts == g_array_index (heard, GstClockTime, i + k - 1));
  }
}

static GstPad *upstream;
static GstClockTime from;       /* the time play() starts at */

static void
track (const gchar *id, const gchar *text)
{
  GstCaps *caps = gst_caps_from_string (text);
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  forget ();
  g_assert_true (gst_pad_push_event (upstream, gst_event_new_stream_start (id)));
  g_assert_true (gst_pad_push_event (upstream, gst_event_new_caps (caps)));
  g_assert_true (gst_pad_push_event (upstream, gst_event_new_segment (&segment)));
  gst_caps_unref (caps);
}

/* Pushes @size bytes in pieces of @piece, or one access unit each for 0. */
static void
play (const gchar *data, gsize size, gsize piece)
{
  GstClockTime pts = from;
  for (gsize at = 0; at < size;) {
    gsize n = piece ? MIN (piece, size - at) : truehd_mat_unit_size ((const guint8 *) data + at, size - at);
    g_assert_cmpuint (n, >, 0);
    GstBuffer *buffer = gst_buffer_new_allocate (NULL, n, NULL);
    gst_buffer_fill (buffer, 0, data + at, n);
    if (!piece || at == 0)
      GST_BUFFER_PTS (buffer) = pts;
    pts += GST_SECOND / 1200;
    g_assert_cmpint (gst_pad_push (upstream, buffer), ==, GST_FLOW_OK);
    at += n;
  }
}

/* Unit 10 is nearly twice its share, which makes unit 11 late and would start it
 * 4 bytes before the middle code. LG's decoder loses sound there: unit 11 has to
 * wait for the code, and the units after it take up the delay. */
static int
packed (void *user, const uint8_t *frame, uint64_t pts)
{
  if (((guint8 *) user)[0] == 0)
    memcpy (user, frame, TRUEHD_MAT_SIZE);
  return 0;
}

static void
no_start_before_a_code (void)
{
  static TruehdMat m;
  static guint8 frame[TRUEHD_MAT_SIZE], unit[5104];

  truehd_mat_reset (&m);
  for (guint k = 0; k < 25; k++) {
    guint8 head[] = { 0xee, k, k * 40 >> 8, k * 40 & 0xff, 0xf8, 0x72, 0x6f, 0xba, 0 };
    memset (unit, 0x55, sizeof unit);
    memcpy (unit, head, k ? 4 : sizeof head);
    truehd_mat_add (&m, unit, k == 10 ? 5104 : 100, k, packed, frame);
  }
  for (guint k = 1; k < 23; k++) {
    guint8 head[] = { 0xee, k, k * 40 >> 8, k * 40 & 0xff };
    guint at = 0;
    while (at < sizeof frame - 4 && memcmp (frame + at, head, 4))
      at++;
    if (k == 11)
      g_assert_cmpuint (at, ==, 30708 + sizeof truehd_mat_middle);
    else if (k != 12)
      g_assert_cmpuint (at, ==, k * TRUEHD_MAT_UNIT);
    else
      g_assert_cmpuint (at, <, 13 * TRUEHD_MAT_UNIT - 100);
  }
  g_print ("ok    MAT frames: no unit starts right before a code, and a late one is made up for\n");
}

/* Held while the track's thread pushes: a queue stops it before a flush ends. */
static GMutex pushing;

/* A jump from the player's thread, @data us after the decoder began to start over. */
static gpointer
jump (gpointer data)
{
  gint64 give_up = g_get_monotonic_time () + 5 * G_TIME_SPAN_SECOND;
  while (!g_atomic_int_get (&restarting) && g_get_monotonic_time () < give_up)
    g_usleep (100);
  g_usleep (GPOINTER_TO_UINT (data));
  gst_pad_push_event (upstream, gst_event_new_flush_start ());
  g_mutex_lock (&pushing);
  gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
  g_mutex_unlock (&pushing);
  return NULL;
}

/* A jump while the last track plays out. Returns how long its flush took, in us. */
static gpointer
jump_out (gpointer data)
{
  gint64 begin = g_get_monotonic_time (), took;
  (void) data;
  while (!g_atomic_int_get (&playing_out) && g_get_monotonic_time () < begin + 5 * G_TIME_SPAN_SECOND)
    g_usleep (100);
  begin = g_get_monotonic_time ();
  gst_pad_push_event (upstream, gst_event_new_flush_start ());
  took = g_get_monotonic_time () - begin;
  gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
  return GINT_TO_POINTER ((gint) took);
}

static void
on (const gchar *path, gboolean yes, const gchar *text)
{
  g_unlink (path);
  if (yes)
    g_assert_true (g_file_set_contents (path, text, -1, NULL));
}

#define TRUEHD "audio/x-true-hd,rate=48000,channels=8"
#define SPEAKERS "1 tv_speaker auto\n"

/* One 32 ms unit of a Dolby track, from @n on in time: an AC-3 frame, and after it the
 * dependent DD+ frame of a Blu-ray style track. Kept in @all as well, if given. */
enum { AC3, CORE, CORE_ATMOS, EAC3 };

static void
unit (guint kind, guint n, GByteArray *all)
{
  /* The start of each frame. The dependent one is from a real 7.1 track with Atmos, and
   * the same without the bit that says so. */
  static const guint8 ac3[] = { 0x0b, 0x77, 0, 0, 30, 8 << 3 | 2, 0xe1 },
      eac3[] = { 0x0b, 0x77, 0, 0xbf, 0x3f, 0x87 },
      atmos[] = { 0x0b, 0x77, 0x44, 0x7f, 0x3a, 0x87, 0xe1, 0xf1, 0xa0, 0x02, 0x08, 0x08, 0x60 },
      plain[] = { 0x0b, 0x77, 0x44, 0x7f, 0x3a, 0x87, 0xe1, 0xf1, 0xa0, 0x02, 0x08, 0x00, 0x60 };

  for (guint i = 0; i < (kind == CORE || kind == CORE_ATMOS ? 2 : 1); i++) {
    GstBuffer *buffer = gst_buffer_new_allocate (NULL, 768, NULL);

    gst_buffer_memset (buffer, 0, n + 1, 768);
    gst_buffer_fill (buffer, 0, i == 0 ? kind == EAC3 ? eac3 : ac3 : kind == CORE ? plain : atmos,
        i == 0 ? kind == EAC3 ? sizeof eac3 : sizeof ac3 : sizeof plain);
    GST_BUFFER_PTS (buffer) = n * 32 * GST_MSECOND;
    if (all != NULL) {
      GstMapInfo map;
      g_assert_true (gst_buffer_map (buffer, &map, GST_MAP_READ));
      g_byte_array_append (all, map.data, map.size);
      gst_buffer_unmap (buffer, &map);
    }
    g_assert_cmpint (gst_pad_push (upstream, buffer), ==, GST_FLOW_OK);
  }
}

/* Three units of @kind reach LG's decoder as they are, or with a silent DD+ frame for the
 * first one's AC-3, at its time. */
static void
units (guint kind, gboolean swapped)
{
  GByteArray *all = g_byte_array_new ();

  forget ();
  for (guint n = 0; n < 3; n++)
    unit (kind, n, all);
  if (swapped) {
    g_byte_array_remove_range (all, 0, 768);
    g_byte_array_prepend (all, eac3_silence_51, sizeof eac3_silence_51);
  }
  g_assert_cmpuint (taken->len, ==, all->len);
  g_assert_cmpint (memcmp (taken->data, all->data, all->len), ==, 0);
  for (guint i = 0; i < times->len; i++)
    g_assert_cmpuint (g_array_index (times, GstClockTime, i), ==,
        i / (kind == CORE || kind == CORE_ATMOS ? 2 : 1) * 32 * GST_MSECOND);
  g_byte_array_unref (all);
}

/* A DD+ track whose first frame is AC-3. LG's chip then sent it to a receiver in AC-3
 * bursts, and it played chopped clicks (GitHub #162). */
static void
dd_plus_with_a_core (GstAdecSwitch *self)
{
#define DD "audio/x-ac3,rate=48000,channels=6"
  static const gchar *const arc[] = { "1 external_arc passThrough\n", "1 external_arc auto\n",
      "1 tv_speaker_external_arc passThrough\n" };
  static const gchar *const other[] = { SPEAKERS, "1 external_optical passThrough\n", NULL };
  /* Every field there is before the Atmos bit, all of them ones. */
  guint8 full[24] = { 0x0b, 0x77, 0x41, 0x7f, 0x3f, 0x87, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
      0xff, 0xff, 0xf0, 0x40, 0x03, 0x00 };
  GstBuffer *frame = gst_buffer_new_wrapped_full (0, full, sizeof full, 0, sizeof full, NULL, NULL);
  gboolean atmos = TRUE;
  GstSegment segment;
  guint n;

  g_assert_true (gst_adecswitch_dependent_frame (frame, &atmos));
  g_assert_false (atmos);
  full[16] = 0x43;
  g_assert_true (gst_adecswitch_dependent_frame (frame, &atmos));
  g_assert_true (atmos);
  full[2] &= 0x3f;              /* not a dependent one */
  g_assert_false (gst_adecswitch_dependent_frame (frame, &atmos));
  gst_buffer_unref (frame);

  no_base = 0;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  for (guint i = 0; i < G_N_ELEMENTS (arc); i++) {
    on (LGROUTE_OUTPUT, TRUE, arc[i]);
    track ("stereo", "audio/x-ac3,rate=48000,channels=2");
    track ("core", DD);
    n = started;
    units (CORE, TRUE);
    g_assert_cmpint (bursts, ==, 1);
    g_assert_true (g_atomic_int_get (&self->ddp_frames));       /* and LG's label says DD+ */
    /* After a jump again. */
    gst_pad_push_event (upstream, gst_event_new_flush_start ());
    gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    units (CORE, TRUE);
    g_assert_cmpint (bursts, ==, 1);
    g_assert_cmpuint (started, ==, n);
    /* The next track has the same caps, so LG doesn't restart its decoder. Another one of
     * the kind, or one with Atmos, plays on in the DD+ bursts. */
    track ("core 2", DD);
    units (CORE, FALSE);
    track ("atmos", DD);
    units (CORE_ATMOS, FALSE);
    g_assert_cmpint (bursts, ==, 1);
    g_assert_cmpuint (started, ==, n);
    /* Plain AC-3 gets a decoder of its own, and not a frame is missing. */
    track ("ac3", DD);
    units (AC3, FALSE);
    g_assert_cmpint (bursts, ==, 0);
    g_assert_cmpuint (started, ==, n + 1);
    g_assert_cmpuint (no_segment + no_base, ==, 0);
    /* LG restarts it for the next one by itself. */
    track ("ac3 2", DD);
    n = started;
    units (AC3, FALSE);
    g_assert_cmpint (bursts, ==, 0);
    track ("core 3", DD);
    units (CORE, TRUE);
    g_assert_cmpint (bursts, ==, 1);
    g_assert_cmpuint (started, ==, n + 1);
    g_assert_true (g_str_has_prefix (started_format, "ddp"));

    /* What is right already stays: Atmos, and DD+ without a core. */
    track ("stereo", "audio/x-ac3,rate=48000,channels=2");
    track ("atmos", DD);
    n = started;
    units (CORE_ATMOS, FALSE);
    g_assert_cmpint (bursts, ==, 1);
    g_assert_true (g_atomic_int_get (&self->ddp_frames));
    track ("ac3", DD);
    units (AC3, FALSE);
    g_assert_cmpuint (started, ==, n);
    track ("eac3", "audio/x-eac3,rate=48000,channels=6");
    n = started;
    units (EAC3, FALSE);
    g_assert_cmpint (bursts, ==, 1);
    g_assert_cmpuint (started, ==, n);

    /* A track that ends after one frame: it isn't kept. */
    track ("one frame", "audio/x-ac3,rate=48000,channels=1");
    unit (AC3, 0, NULL);
    g_assert_cmpuint (taken->len, ==, 0);
    gst_pad_push_event (upstream, gst_event_new_eos ());
    g_assert_cmpuint (taken->len, ==, 768);
    /* A jump right after the first frame: that one is gone with the rest. */
    track ("jump", "audio/x-ac3,rate=48000,channels=2");
    unit (AC3, 0, NULL);
    gst_pad_push_event (upstream, gst_event_new_flush_start ());
    gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    units (AC3, FALSE);
  }

  /* No receiver: as LG has it, frame by frame, with the label as before. */
  for (guint i = 0; i < G_N_ELEMENTS (other); i++) {
    on (LGROUTE_OUTPUT, other[i] != NULL, other[i]);
    track ("stereo", "audio/x-ac3,rate=48000,channels=2");
    track ("core", DD);
    n = started;
    unit (CORE, 0, NULL);
    g_assert_cmpuint (taken->len, ==, 2 * 768);
    units (CORE, FALSE);
    /* We don't know the output, so it may be a receiver: LG's own label stays. */
    g_assert_cmpint (g_atomic_int_get (&self->ddp_frames), ==, other[i] != NULL);
    track ("atmos", DD);
    units (CORE_ATMOS, FALSE);
    g_assert_true (g_atomic_int_get (&self->ddp_frames));
    track ("ac3", DD);
    unit (AC3, 0, NULL);
    g_assert_cmpuint (taken->len, ==, 768);
    units (AC3, FALSE);
    g_assert_cmpuint (started, ==, n);
  }
  on (LGROUTE_OUTPUT, TRUE, SPEAKERS);
  g_print ("ok    DD+ with an AC-3 core on a receiver: LG's decoder starts on DD+, also after a jump and between tracks\n");
}

int
main (int argc, char **argv)
{
  guint8 build_id[] = { 4, 0, 0, 0, 20, 0, 0, 0, 3, 0, 0, 0, 'G', 'N', 'U', 0,
    0x64, 0x3a, 0x53, 0x6f, 0xb3, 0xa2, 0x48, 0x92, 0xc4, 0xe0,
    0xca, 0xd5, 0x47, 0x49, 0x28, 0x31, 0xc3, 0xae, 0x24, 0x3e };
  gboolean unknown = argc == 2 && !strcmp (argv[1], "unknown");
  gboolean tv = argc == 5 && !strcmp (argv[1], "tv");
  gchar elf[400] = "", *thd = NULL, *hires = NULL, *ref = NULL;
  gsize size = 0, hires_size = 0, ref_size = 0;

  gst_init (&argc, &argv);
  g_assert_true (unknown || argc >= 3);
  taken = g_byte_array_new ();
  times = g_array_new (FALSE, FALSE, sizeof (GstClockTime));
  heard = g_array_new (FALSE, FALSE, sizeof (GstClockTime));
  g_mkdir_with_parents (LGROUTE_RUN, 0755);
  for (guint i = 0; tv && i < 20; i++)
    build_id[16 + i] = g_ascii_xdigit_value (argv[3][2 * i]) << 4 | g_ascii_xdigit_value (argv[3][2 * i + 1]);
  memcpy (elf + 276, build_id, sizeof build_id);
  if (unknown)
    elf[300]++;
  g_assert_true (g_file_set_contents (LG_AUDIODEC, elf, sizeof elf, NULL));
  g_assert_true (gst_element_register (NULL, "decproxy", GST_RANK_NONE, proxy_get_type ()));
  g_assert_true (gst_element_register (NULL, "avdec_truehd", GST_RANK_NONE, plain_get_type ()));

  GstElement *pipeline = gst_pipeline_new (NULL);
  GstAdecSwitch *self = g_object_new (GST_TYPE_ADECSWITCH, NULL);
  GstPad *out = any_pad ("out", GST_PAD_SINK);
  gst_bin_add (GST_BIN (pipeline), GST_ELEMENT (self));
  gst_pad_set_event_function (out, out_event);
  gst_pad_set_chain_function (out, out_chain);
  gst_pad_set_active (out, TRUE);
  g_assert_cmpint (gst_pad_link (self->srcpad, out), ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_element_set_state (pipeline, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  upstream = any_pad ("source", GST_PAD_SRC);
  gst_pad_use_fixed_caps (upstream);    /* asked for its caps, it says what it sends, as a demuxer does */
  gst_pad_set_active (upstream, TRUE);
  g_assert_cmpint (gst_pad_link (upstream, self->sinkpad), ==, GST_PAD_LINK_OK);

  if (unknown) {
    on (TRUEHD_LG_MARKER, TRUE, "");
    on (LGROUTE_OUTPUT, TRUE, SPEAKERS);
    track ("a", TRUEHD);
    g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
    g_print ("ok    TrueHD stays with our decoder on a firmware we don't know\n");
    goto done;
  }
  if (tv) {
    on (TRUEHD_LG_MARKER, TRUE, "");
    on (LGROUTE_OUTPUT, TRUE, SPEAKERS);
    g_assert_true (g_file_get_contents (argv[2], &thd, &size, NULL));
    mat = strtoul (argv[4], NULL, 10);
    track ("a", TRUEHD);
    play (thd, size, 0);
    g_assert_cmpstr (self->decoder_factory, ==, "decproxy");
    g_assert_cmpuint (started_codec, ==, mat);
    g_assert_cmpuint (taken->len, >, 5 * TRUEHD_MAT_SIZE);
    /* The number means something else in this library: our decoder. */
    mat++;
    track ("b", TRUEHD ",x=1");
    play (thd, size, 0);
    g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
    g_assert_cmpuint (started_codec, ==, LG_CODEC_EAC3);
    g_assert_cmpuint (taken->len, ==, size);
    g_print ("ok    TrueHD on LG's decoder with library %.8s, where MAT is %u\n", argv[3], mat - 1);
    goto done;
  }
  no_start_before_a_code ();
  g_assert_true (g_file_get_contents (argv[1], &thd, &size, NULL));
  g_assert_true (g_file_get_contents (argv[2], &hires, &hires_size, NULL));

  /* Off, or an output LG's decoder can't serve: our decoder, with nothing changed. */
  on (TRUEHD_LG_MARKER, FALSE, NULL);
  on (LGROUTE_OUTPUT, TRUE, SPEAKERS);
  track ("off", TRUEHD ",x=1");
  play (thd, size, 0);
  g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
  g_assert_cmpuint (taken->len, ==, size);
  g_assert_true (!memcmp (taken->data, thd, size));
  on (TRUEHD_LG_MARKER, TRUE, "");
  static const gchar *const no[] = { "1 external_arc passThrough\n", "1 external_arc pcm\n",
      "1 external_arc\n", "1 external_optical auto\n", "1 bt_soundbar auto\n", "" };
  for (guint i = 0; i < G_N_ELEMENTS (no); i++) {
    on (LGROUTE_OUTPUT, TRUE, no[i]);
    g_assert_false (gst_adecswitch_lg_output ());
  }
  static const gchar *const yes[] = { "1 external_arc auto\n", "1 tv_speaker_external_arc auto\n",
      "1 tv_speaker_external_arc passThrough\n", "1 tv_external_speaker auto\n", SPEAKERS };
  for (guint i = 0; i < G_N_ELEMENTS (yes); i++) {
    on (LGROUTE_OUTPUT, TRUE, yes[i]);
    g_assert_true (gst_adecswitch_lg_output ());
    g_assert_cmpint (gst_adecswitch_lg_receiver (), ==, i < 3);
  }
  on (LGROUTE_OUTPUT, TRUE, "1 external_arc passThrough\n");
  track ("arc", TRUEHD ",x=2");
  g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
  /* A C6 or G6 that reads Auto may still pass the track on. LG's decoder comes first if it's on. */
  GstCaps *caps = gst_caps_from_string (TRUEHD);
  on (LGROUTE_OUTPUT, TRUE, "1 external_arc auto\n");
  receiver = LGROUTE_READS_AUTO;
  unmixed = 0;
  g_assert_cmpstr (gst_adecswitch_factory_for_caps (caps), ==, "decproxy");
  on (TRUEHD_LG_MARKER, FALSE, NULL);
  g_assert_cmpstr (gst_adecswitch_factory_for_caps (caps), ==, "truehdmat");
  on (TRUEHD_LG_MARKER, TRUE, "");
  receiver = 0;
  unmixed = -1;
  gst_caps_unref (caps);
  on (LGROUTE_OUTPUT, TRUE, SPEAKERS);
  track ("96k", "audio/x-true-hd,rate=96000,channels=6");
  g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
  g_assert_cmpuint (started, ==, 0);

  /* On: LG's decoder is started as a MAT decoder and gets whole frames. */
  track ("one", TRUEHD);
  play (thd, size, 0);
  g_assert_cmpstr (self->decoder_factory, ==, "decproxy");
  g_assert_cmpuint (started, ==, 1);
  g_assert_cmpuint (started_codec, ==, mat);
  g_assert_cmpuint (taken->len, >, 5 * TRUEHD_MAT_SIZE);
  g_assert_cmpuint (taken->len % TRUEHD_MAT_SIZE, ==, 0);
  g_assert_cmpuint (discont, ==, 1);
  for (guint i = 0; i < times->len; i++) {
    GstClockTime pts = g_array_index (times, GstClockTime, i);
    g_assert_true (pts != GST_CLOCK_TIME_NONE);
    g_assert_cmpint (ABS (GST_CLOCK_DIFF (pts, i * TRUEHD_MAT_TIME)), <, 4 * GST_MSECOND);
  }
  if (argc > 3) {
    g_assert_true (g_file_get_contents (argv[3], &ref, &ref_size, NULL));
    g_assert_cmpuint (ref_size / TRUEHD_MAT_PERIOD, ==, times->len);
    for (guint i = 0; i < times->len; i++)
      for (guint k = 0; k < TRUEHD_MAT_SIZE; k++)
        g_assert_cmpuint (taken->data[i * TRUEHD_MAT_SIZE + k], ==,
            (guint8) ref[i * TRUEHD_MAT_PERIOD + 8 + (k ^ 1)]);
    g_print ("ok    TrueHD for LG's decoder: %u frames, the same as FFmpeg's\n", times->len);
  }
  heard_from (0, 0, 4 * times->len);
  g_assert_cmpuint (heard->len, ==, 4 * times->len);
  g_assert_cmpuint (raw, ==, 0);
  /* What LG says about the sound: as it is for a decoded Dolby track. */
  const GstStructure *s = gst_caps_get_structure (out_caps, 0);
  guint codec = 0;
  gboolean atmos = FALSE;
  for (const gchar *const *field = (const gchar *const[]) { "es", "codec-str", "data-rate",
          "data-channels", "data-bps", "sample-number", "au-length", NULL }; *field != NULL; field++)
    g_assert_false (gst_structure_has_field (s, *field));
  g_assert_true (gst_structure_get_uint (s, "codec", &codec) && codec == LG_CODEC_EAC3);
  g_assert_true (gst_structure_get_boolean (s, "atmos", &atmos) && atmos);

  /* Another TrueHD track with the same caps: started again, in any pieces. */
  GByteArray *first = g_byte_array_new ();
  g_byte_array_append (first, taken->data, taken->len);
  static const gsize pieces[] = { 7, 1000, 61440, 1 << 20 };
  gchar *format = g_strdup (started_format);
  for (guint i = 0; i < G_N_ELEMENTS (pieces); i++) {
    track ("again", TRUEHD);
    play (thd, size, pieces[i]);
    g_assert_cmpuint (started, ==, 2 + i);
    g_assert_cmpuint (started_codec, ==, mat);
    g_assert_cmpstr (started_format, !=, format);
    g_assert_cmpuint (taken->len, ==, first->len);
    g_assert_true (!memcmp (taken->data, first->data, first->len));
  }

  /* A seek into the middle: nothing old, and it starts on a major sync. */
  gst_pad_push_event (upstream, gst_event_new_flush_start ());
  gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (upstream, gst_event_new_segment (&segment));
  forget ();
  gsize middle = size / 2;
  while (truehd_mat_major_sync ((guint8 *) thd + middle, size - middle) == 0)
    middle++;
  from = 3 * GST_SECOND;
  play (thd + middle, size - middle, 5000);
  heard_from (0, from, 4 * times->len);
  g_assert_cmpuint (taken->len, >, TRUEHD_MAT_SIZE);
  g_assert_cmpint (truehd_mat_major_sync (taken->data + sizeof truehd_mat_start, 100), ==, 40);
  g_assert_cmpuint (discont, ==, 1);
  g_assert_cmpuint (started, ==, 5);

  /* A jump without a flush: the sound that was packed keeps its time, what comes
   * after has the new one. */
  from = 0;
  track ("jump", TRUEHD);
  play (thd, middle, 0);
  guint before = times->len;
  from = 60 * GST_SECOND;
  play (thd + middle, size - middle, 0);
  heard_from (0, 0, 4 * before);
  g_assert_cmpuint (times->len, >, before + 4);
  g_assert_cmpint (ABS (GST_CLOCK_DIFF (g_array_index (heard, GstClockTime, heard->len - 1),
              60 * GST_SECOND + (times->len - before) * TRUEHD_MAT_TIME)), <, 40 * GST_MSECOND);
  from = 0;

  /* Dolby Digital in between goes through the same decoder, untouched. */
  track ("ac3", "audio/x-ac3,rate=48000,channels=6");
  play (thd, 5000, 5000);
  g_assert_cmpuint (started, ==, 7);
  g_assert_cmpuint (started_codec, ==, LG_CODEC_AC3);
  heard_from (0, 0, 1);         /* its own time stamps, not ours */
  g_assert_cmpuint (raw, ==, 1);
  g_assert_cmpuint (taken->len, ==, 5000);
  g_assert_true (gst_structure_has_field (gst_caps_get_structure (out_caps, 0), "es"));
  track ("two", TRUEHD);
  play (thd, size, 0);
  g_assert_cmpuint (started_codec, ==, mat);
  g_assert_cmpuint (taken->len, ==, first->len);

  /* A 96 kHz stream behind caps that don't say so: our decoder takes over,
   * with the track's own caps and every byte. */
  track ("three", "audio/x-true-hd,channels=6");
  play (hires, hires_size, 0);
  g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
  g_assert_cmpuint (taken->len, ==, hires_size);
  g_assert_true (gst_structure_has_name (gst_caps_get_structure (plain_caps, 0), "audio/x-true-hd"));

  /* A jump while LG's decoder starts over for the next track, and right after:
   * the flush waits, the decoder is still a MAT decoder, and it plays. It has had no
   * sound yet, so it isn't told of the flush: that crashed the sound chip. */
  static const guint after[] = { 0, 20000, 61000, 90000 };
  slow = TRUE;
  for (guint i = 0; i < G_N_ELEMENTS (after); i++) {
    GThread *player = g_thread_new ("player", jump, GUINT_TO_POINTER (after[i]));
    GstCaps *caps = gst_caps_from_string (TRUEHD);
    guint n = started;
    gst_pad_push_event (upstream, gst_event_new_stream_start ("race"));
    gst_pad_push_event (upstream, gst_event_new_caps (caps));
    gst_caps_unref (caps);
    g_thread_join (player);
    g_assert_cmpint (early, ==, 0);
    g_assert_cmpuint (chip_crashes, ==, 0);
    g_assert_cmpuint (started, ==, n + 1);
    g_assert_cmpuint (started_codec, ==, mat);
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    forget ();
    play (thd, size, 0);
    g_assert_cmpstr (self->decoder_factory, ==, "decproxy");
    g_assert_cmpuint (taken->len, ==, first->len);
  }

  /* The same with the switch off, from one Dolby track to another. Sound follows the
   * caps at once, as from the demuxer, but none gets past a flush. */
  on (TRUEHD_LG_MARKER, FALSE, NULL);
  for (guint i = 0; i < 2 * G_N_ELEMENTS (after); i++) {
    GThread *player = g_thread_new ("player", jump, GUINT_TO_POINTER (after[i / 2]));
    GstCaps *caps = gst_caps_from_string (i % 2 ? "audio/x-eac3,rate=48000,channels=6" : "audio/x-ac3,rate=48000,channels=6");
    guint n = started;
    g_atomic_int_set (&sound_in, 0);    /* the last one has played out */
    g_mutex_lock (&pushing);
    gst_pad_push_event (upstream, gst_event_new_stream_start (i % 2 ? "dd+" : "dd"));
    gst_pad_push_event (upstream, gst_event_new_caps (caps));
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    gst_pad_push (upstream, gst_buffer_new_allocate (NULL, 8, NULL));
    g_mutex_unlock (&pushing);
    gst_caps_unref (caps);
    g_thread_join (player);
    g_assert_cmpint (early, ==, 0);
    g_assert_cmpuint (chip_crashes, ==, 0);
    g_assert_cmpuint (started, ==, n + 1);
    /* It plays on, and hears of the next jump. */
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    forget ();
    play (thd, 5000, 5000);
    g_assert_cmpuint (taken->len, ==, 5000);
    g_assert_cmpuint (no_segment, ==, 0);
    gint told = g_atomic_int_get (&flushes);
    gst_pad_push_event (upstream, gst_event_new_flush_start ());
    gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
    g_assert_cmpint (g_atomic_int_get (&flushes), ==, told + 1);
    g_assert_cmpuint (chip_crashes, ==, 0);
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    play (thd, 5000, 5000);
  }

  /* A jump while LG waits for the last track to play out ends that at once. */
  g_usleep (LG_RESTART_SETTLE_US);
  GThread *player = g_thread_new ("player", jump_out, NULL);
  g_assert_true (g_atomic_int_get (&sound_in));
  gst_pad_push_event (upstream, gst_event_new_stream_start ("next"));
  g_assert_cmpint (GPOINTER_TO_INT (g_thread_join (player)), <, 50 * G_TIME_SPAN_MILLISECOND);
  slow = FALSE;

  /* The segments that LG's element keeps. One goes out at once after a flush that went
   * around LG's element, and LG's own, too late, doesn't replace a newer one. */
  track ("kept", "audio/x-ac3,rate=48000,channels=2");
  play (thd, 5000, 5000);
  gst_pad_push_event (upstream, gst_event_new_stream_start ("kept 2"));
  GstCaps *next = gst_caps_from_string ("audio/x-ac3,rate=48000,channels=1");
  gst_pad_push_event (upstream, gst_event_new_caps (next));
  gst_caps_unref (next);
  gint told = g_atomic_int_get (&flushes);
  guint sent = late->len;
  for (guint i = 1; i <= 2; i++) {
    gst_pad_push_event (upstream, gst_event_new_flush_start ());
    gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
    segment.start = segment.time = i * GST_SECOND;
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    g_assert_cmpuint (out_start, ==, i * GST_SECOND);
    mute = i == 1;
    play (thd, 5000, 5000);
    g_assert_cmpuint (out_start, ==, i * GST_SECOND);
  }
  g_assert_cmpint (g_atomic_int_get (&flushes), ==, told + 1);
  g_assert_cmpuint (late->len, ==, sent + 1);
  /* Without a flush it goes out when LG sends it. */
  segment.start = segment.time = 3 * GST_SECOND;
  gst_pad_push_event (upstream, gst_event_new_segment (&segment));
  g_assert_cmpuint (out_start, ==, 2 * GST_SECOND);
  play (thd, 5000, 5000);
  g_assert_cmpuint (out_start, ==, 3 * GST_SECOND);
  g_assert_cmpuint (late->len, ==, sent + 2);
  /* With a jump before that, the old one doesn't come after the new one. */
  for (guint i = 4; i <= 5; i++) {
    segment.start = segment.time = i * GST_SECOND;
    gst_pad_push_event (upstream, gst_event_new_segment (&segment));
    g_assert_cmpuint (out_start, ==, i == 4 ? 3 * GST_SECOND : i * GST_SECOND);
    if (i == 4) {
      gst_pad_push_event (upstream, gst_event_new_flush_start ());
      gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
    }
  }
  play (thd, 5000, 5000);
  g_assert_cmpuint (out_start, ==, 5 * GST_SECOND);
  g_assert_cmpuint (late->len, ==, sent + 3);
  /* A jump while LG's decoder is parked for a TrueHD track: it gets no flush, and the
   * segment still goes out at once when it is used again. */
  track ("parks it", TRUEHD ",x=5");
  play (thd, 5000, 5000);
  g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
  gst_pad_push_event (upstream, gst_event_new_flush_start ());
  gst_pad_push_event (upstream, gst_event_new_flush_stop (TRUE));
  gst_pad_push_event (upstream, gst_event_new_stream_start ("again"));
  next = gst_caps_from_string ("audio/x-ac3,rate=48000,channels=2");
  gst_pad_push_event (upstream, gst_event_new_caps (next));
  gst_caps_unref (next);
  segment.start = segment.time = 6 * GST_SECOND;
  gst_pad_push_event (upstream, gst_event_new_segment (&segment));
  g_assert_cmpstr (self->decoder_factory, ==, "decproxy");
  g_assert_cmpuint (out_start, ==, 6 * GST_SECOND);
  play (thd, 5000, 5000);
  g_assert_cmpuint (out_start, ==, 6 * GST_SECOND);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  on (TRUEHD_LG_MARKER, TRUE, "");

  /* A Dolby track that ends before its first sound: LG's decoder gets a silent frame when
   * our decoder takes over, but not one that had sound or one for MAT. */
  on (TRUEHD_LG_MARKER, FALSE, NULL);
  for (guint i = 0; i < 2; i++) {
    guint before = silence;
    track ("short", i ? "audio/x-ac3,rate=48000,channels=2" : "audio/x-ac3,rate=48000,channels=1");
    g_assert_false (had_sound);
    if (i)
      play (thd, 5000, 5000);
    track ("not short", i ? TRUEHD ",x=6" : TRUEHD ",x=7");
    play (thd, 5000, 5000);
    g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
    g_assert_true (had_sound);
    g_assert_cmpuint (silence, ==, before + !i);
  }
  on (TRUEHD_LG_MARKER, TRUE, "");

  on (TRUEHD_LG_MARKER, FALSE, NULL);
  dd_plus_with_a_core (self);
  on (TRUEHD_LG_MARKER, TRUE, "");

  /* The decoder object isn't what we know: the same. */
  forced_codec = 7;
  gst_caps_replace (&plain_caps, NULL);
  track ("four", TRUEHD ",x=4");
  play (thd, size, 0);
  g_assert_cmpstr (self->decoder_factory, ==, "avdec_truehd");
  g_assert_cmpuint (started_codec, ==, 7);
  g_assert_cmpuint (taken->len, ==, size);
  g_assert_true (!memcmp (taken->data, thd, size));
  g_assert_nonnull (plain_caps);
  g_print ("ok    TrueHD on LG's decoder: opt-in, codec, tracks, pieces, seek, a jump during a restart and while LG waits, Dolby in between, fallback\n");
  g_byte_array_unref (first);
  g_free (format);

done:
  gst_element_set_state (pipeline, GST_STATE_NULL);
  g_assert_cmpuint (chip_crashes, ==, 0);
  gst_pad_unlink (upstream, self->sinkpad);
  gst_pad_unlink (self->srcpad, out);
  gst_pad_set_active (upstream, FALSE);
  gst_pad_set_active (out, FALSE);
  gst_object_unref (upstream);
  gst_object_unref (out);
  gst_object_unref (pipeline);
  /* LG dropped one reference too many of each, and it wasn't one that somebody needed. */
  for (guint i = 0; late != NULL && i < late->len; i++)
    g_assert_cmpint (GST_MINI_OBJECT_REFCOUNT_VALUE (g_ptr_array_index (late, i)), >=, 2);
  g_free (thd); g_free (hires); g_free (ref);
  return 0;
}
