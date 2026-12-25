/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* truehdmat's MAT carrier caps: the Atmos field LG's sink turns into the
 * toast. Drives the real element with synthetic TrueHD frames and records the
 * caps each output buffer leaves under.
 *
 * gstdtsdec.c is included; lgroute.c is linked with its arm step renamed, so
 * the route is "armed" without LG's sink and native_es follows the
 * LGROUTE_RUN/native-es file, as it does on a TV. */
#define _GNU_SOURCE
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <gst/gst.h>
#include <gst/audio/audio.h>
#include <gst/base/gstadapter.h>

/* GStreamer before 1.20 lacks the element-register macros gstdtsdec.c uses. */
#ifndef GST_ELEMENT_REGISTER_DEFINE_CUSTOM
#define GST_ELEMENT_REGISTER_DECLARE(e) gboolean gst_element_register_##e (GstPlugin * plugin);
#define GST_ELEMENT_REGISTER_DEFINE_CUSTOM(e, f) \
  gboolean gst_element_register_##e (GstPlugin * plugin) { return f (plugin); }
#define GST_ELEMENT_REGISTER(e, p) gst_element_register_##e (p)
#endif

#ifndef LGROUTE_RUN
#error "LGROUTE_RUN must name a scratch directory"
#endif
#ifndef TRUEHD_NATIVE_ES_MARKER
#error "TRUEHD_NATIVE_ES_MARKER must name a scratch file"
#endif
#include "../gstdtsdec.c"

gboolean
lgroute_arm (LgRoute * route)
{
  return !route->failed;
}

/* First major sync of a 48 kHz 5.1 stream, bytes 4..31 of test-truehd-atmos.c's
 * arrays. The Atmos one is a synthetic header, not an Atmos sample. */
static const guint8 plain_sync[28] = {
  0xf8, 0x72, 0x6f, 0xba, 0x00, 0x07, 0x80, 0x0f, 0xb7, 0x52, 0x00, 0x00,
  0x00, 0x00, 0x8c, 0x7f, 0x20, 0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0xe4, 0xd1
};
static const guint8 atmos_sync[28] = {
  0xf8, 0x72, 0x6f, 0xba, 0x00, 0x07, 0x80, 0x0f, 0xb7, 0x52, 0x00, 0x00,
  0x00, 0x00, 0x8c, 0x7f, 0x40, 0xbc, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  0x00, 0x00, 0x94, 0x12
};

enum { PLAIN, ATMOS, INVALID, MINOR };

#define MAX_OUT 512
static struct {
  int track;                    /* STREAM_START events seen at the sink */
  gboolean atmos_field, atmos_value;    /* the caps now on the sink pad */
  int caps_events;
  gboolean caps_field[16];
  int buffers;
  struct { int track; gboolean atmos_field; } buffer[MAX_OUT];
} rec;

static gboolean
sink_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  (void) pad;
  (void) parent;
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START)
    rec.track++;
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps;
    GstStructure *s;
    gst_event_parse_caps (event, &caps);
    s = gst_caps_get_structure (caps, 0);
    rec.atmos_field = gst_structure_has_field (s, "atmos");
    rec.atmos_value = FALSE;
    gst_structure_get_boolean (s, "atmos", &rec.atmos_value);
    g_assert_cmpint (rec.caps_events, <, 16);
    rec.caps_field[rec.caps_events++] = rec.atmos_field;
  }
  gst_event_unref (event);
  return TRUE;
}

static GstFlowReturn
sink_chain (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  (void) pad;
  (void) parent;
  g_assert_cmpint (rec.buffers, <, MAX_OUT);
  rec.buffer[rec.buffers].track = rec.track;
  rec.buffer[rec.buffers++].atmos_field = rec.atmos_field;
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}

typedef struct {
  GstElement *element;
  GstPad *src, *sink;
  guint timing;
} Rig;

static void
set_native_es (gboolean on)
{
  g_mkdir_with_parents (LGROUTE_RUN, 0755);
  if (on)
    g_assert_true (g_file_set_contents (LGROUTE_RUN "/native-es", "", 0, NULL));
  else
    unlink (LGROUTE_RUN "/native-es");
}

static void
rig_start (Rig * rig, gboolean native)
{
  GstCaps *caps = gst_caps_from_string ("audio/x-true-hd,rate=48000,channels=6");
  GstSegment segment;
  GstPadTemplate *tmpl;

  memset (&rec, 0, sizeof rec);
  memset (rig, 0, sizeof *rig);
  set_native_es (native);
  rig->element = g_object_new (gst_truehd_mat_get_type (), NULL);
  rig->src = gst_pad_new ("src", GST_PAD_SRC);
  tmpl = gst_pad_template_new ("sink", GST_PAD_SINK, GST_PAD_ALWAYS, gst_caps_new_any ());
  rig->sink = gst_pad_new_from_template (tmpl, "sink");
  gst_object_unref (tmpl);
  gst_pad_set_event_function (rig->sink, sink_event);
  gst_pad_set_chain_function (rig->sink, sink_chain);
  g_assert_true (gst_pad_set_active (rig->src, TRUE));
  g_assert_true (gst_pad_set_active (rig->sink, TRUE));
  g_assert_cmpint (gst_pad_link (rig->src, gst_element_get_static_pad (rig->element, "sink")),
      ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_pad_link (gst_element_get_static_pad (rig->element, "src"), rig->sink),
      ==, GST_PAD_LINK_OK);
  g_assert_cmpint (gst_element_set_state (rig->element, GST_STATE_PLAYING), !=,
      GST_STATE_CHANGE_FAILURE);
  gst_pad_push_event (rig->src, gst_event_new_stream_start ("track1"));
  gst_pad_push_event (rig->src, gst_event_new_caps (caps));
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (rig->src, gst_event_new_segment (&segment));
  gst_caps_unref (caps);
}

static void
rig_stop (Rig * rig)
{
  gst_element_set_state (rig->element, GST_STATE_NULL);
  gst_object_unref (rig->element);
  gst_object_unref (rig->src);
  gst_object_unref (rig->sink);
  set_native_es (FALSE);
}

/* One 64-byte access unit. A major sync carries the profile; a minor one,
 * or a major sync with a broken checksum, carries none. */
static void
push (Rig * rig, int kind, int count)
{
  while (count--) {
    guint8 *f = g_malloc0 (64);
    GstBuffer *buffer;
    GST_WRITE_UINT16_BE (f, 0x0020);
    GST_WRITE_UINT16_BE (f + 2, rig->timing);
    rig->timing += 40;
    if (kind != MINOR)
      memcpy (f + 4, kind == ATMOS ? atmos_sync : plain_sync, 28);
    if (kind == INVALID)
      f[31] ^= 0xff;
    buffer = gst_buffer_new_wrapped (f, 64);
    g_assert_cmpint (gst_pad_push (rig->src, buffer), ==, GST_FLOW_OK);
    /* Only the first frame of a sequence is a sync. */
    kind = MINOR;
  }
}

static void
switch_track (Rig * rig, const gchar * id)
{
  GstSegment segment;
  GstCaps *caps = gst_caps_from_string ("audio/x-true-hd,rate=48000,channels=6");
  gst_pad_push_event (rig->src, gst_event_new_stream_start (id));
  gst_pad_push_event (rig->src, gst_event_new_caps (caps));
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (rig->src, gst_event_new_segment (&segment));
  gst_caps_unref (caps);
}

/* The PCM carrier keeps the caps it always had: no Atmos field, whatever
 * the stream. */
static void
pcm_carrier (void)
{
  Rig rig;
  rig_start (&rig, FALSE);
  push (&rig, ATMOS, 80);
  g_assert_cmpint (rec.buffers, >, 0);
  g_assert_cmpint (rec.caps_events, ==, 1);
  g_assert_false (rec.caps_field[0]);
  rig_stop (&rig);
  g_print ("PCM carrier: an Atmos stream leaves without the Atmos field\n");
}

static void
native_profiles (void)
{
  Rig rig;
  rig_start (&rig, TRUE);
  push (&rig, ATMOS, 80);
  g_assert_cmpint (rec.buffers, >, 0);
  g_assert_cmpint (rec.caps_events, ==, 1);
  g_assert_true (rec.caps_field[0]);
  g_assert_true (rec.atmos_value);
  rig_stop (&rig);

  rig_start (&rig, TRUE);
  push (&rig, PLAIN, 80);
  g_assert_cmpint (rec.buffers, >, 0);
  g_assert_cmpint (rec.caps_events, ==, 1);
  g_assert_false (rec.caps_field[0]);
  rig_stop (&rig);
  g_print ("native ES: Atmos sets atmos=true, plain TrueHD has no field\n");
}

/* The More settings opt-in (issue #101): without the boot's native-es, the
 * marker alone puts TrueHD on native ES when the element starts. */
static void
opt_in (void)
{
  Rig rig;
  gchar *dir = g_path_get_dirname (TRUEHD_NATIVE_ES_MARKER);
  g_mkdir_with_parents (dir, 0755);
  g_free (dir);
  g_assert_true (g_file_set_contents (TRUEHD_NATIVE_ES_MARKER, "", 0, NULL));
  rig_start (&rig, FALSE);
  g_assert_true (GST_DTSDEC (rig.element)->hd_route.native_es);
  push (&rig, ATMOS, 80);
  g_assert_cmpint (rec.buffers, >, 0);
  g_assert_cmpint (rec.caps_events, ==, 1);
  g_assert_true (rec.caps_field[0]);
  g_assert_true (rec.atmos_value);
  rig_stop (&rig);

  rig_start (&rig, FALSE);
  push (&rig, PLAIN, 80);
  g_assert_cmpint (rec.buffers, >, 0);
  g_assert_false (rec.caps_field[0]);
  rig_stop (&rig);
  unlink (TRUEHD_NATIVE_ES_MARKER);

  rig_start (&rig, FALSE);
  g_assert_false (GST_DTSDEC (rig.element)->hd_route.native_es);
  push (&rig, ATMOS, 80);
  g_assert_cmpint (rec.caps_events, ==, 1);
  g_assert_false (rec.caps_field[0]);
  rig_stop (&rig);
  g_print ("opt-in: the marker alone takes TrueHD to native ES; without it, the PCM carrier\n");
}

/* A flag of FALSE would still read as Atmos to LG's sink, so a stream whose
 * first major sync is broken must not send caps, or the valid one flips them. */
static void
invalid_first_sync (void)
{
  Rig rig;
  rig_start (&rig, TRUE);
  push (&rig, INVALID, 40);
  g_assert_cmpint (rec.caps_events, ==, 0);
  g_assert_cmpint (rec.buffers, ==, 0);
  push (&rig, ATMOS, 80);
  g_assert_cmpint (rec.buffers, >, 0);
  g_assert_cmpint (rec.caps_events, ==, 1);
  g_assert_true (rec.caps_field[0]);
  for (int i = 0; i < rec.buffers; i++)
    g_assert_true (rec.buffer[i].atmos_field);
  rig_stop (&rig);
  g_print ("native ES: nothing leaves before the first valid major sync, caps never flip\n");
}

/* adecswitch keeps the element across a track switch. */
static void
track_switch (void)
{
  Rig rig;
  rig_start (&rig, TRUE);
  push (&rig, ATMOS, 80);
  g_assert_cmpint (rec.buffers, >, 0);
  g_assert_true (rec.atmos_field);
  switch_track (&rig, "track2");
  /* A stream that opens on a broken major sync, then 40 frames without one. */
  push (&rig, INVALID, 40);
  push (&rig, PLAIN, 80);
  int new_track = 0;
  for (int i = 0; i < rec.buffers; i++)
    if (rec.buffer[i].track == 2) {
      new_track++;
      g_assert_false (rec.buffer[i].atmos_field);
    }
  g_assert_cmpint (new_track, >, 0);
  g_assert_cmpint (rec.caps_events, ==, 2);
  rig_stop (&rig);
  g_print ("track switch: no buffer of the new track leaves under the old caps\n");
}

/* A seek keeps the advertised state; a real profile change updates it. */
static void
seek_and_change (void)
{
  Rig rig;
  GstSegment segment;
  rig_start (&rig, TRUE);
  push (&rig, ATMOS, 80);
  g_assert_cmpint (rec.caps_events, ==, 1);
  gst_pad_push_event (rig.src, gst_event_new_flush_start ());
  gst_pad_push_event (rig.src, gst_event_new_flush_stop (TRUE));
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (rig.src, gst_event_new_segment (&segment));
  push (&rig, ATMOS, 80);
  g_assert_cmpint (rec.caps_events, ==, 1);
  push (&rig, PLAIN, 80);
  g_assert_cmpint (rec.caps_events, ==, 2);
  g_assert_false (rec.caps_field[1]);
  rig_stop (&rig);
  g_print ("native ES: a seek keeps the caps, a profile change updates them\n");
}

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  GST_DEBUG_CATEGORY_INIT (dtsdec_debug, "dtsdec", 0, "test");
  /* An argument names one test, to see it fail or pass on its own. */
  static const struct { const char *name; void (*run) (void); } tests[] = {
    { "pcm_carrier", pcm_carrier }, { "native_profiles", native_profiles }, { "opt_in", opt_in },
    { "invalid_first_sync", invalid_first_sync }, { "track_switch", track_switch },
    { "seek_and_change", seek_and_change }
  };
  for (guint i = 0; i < G_N_ELEMENTS (tests); i++)
    if (argc < 2 || !strcmp (argv[1], tests[i].name))
      tests[i].run ();
  return 0;
}
