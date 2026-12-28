/* Harness for test-lgroute.c: fakes for LG's control files, module list and luna-send,
 * a stand-in LG sink, the lgroute.c under test (#included with its I/O redirected) and
 * the helpers every area uses. Included by test-lgroute.c only. */
#define _GNU_SOURCE
#include <gst/gst.h>
#include <glib/gstdio.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#define LGROUTE_RUN "/tmp/lgroute-test-run"
#define LGROUTE_INSTANCES "/tmp/lgroute-test-run/instances"
/* LG's renderer device is a plain file here; the kernel's answer is aren_tail. */
#define LGROUTE_AREN "/tmp/lgroute-test-run/aren0"
#define LGROUTE_SINK_WAIT (600 * G_TIME_SPAN_MILLISECOND)
#define LGROUTE_SNDOUT "/tmp/lgroute-test-run/sndout"
#define LGROUTE_LEASE "/tmp/lgroute-test-run/earc_route"
#define LGROUTE_HD_PROBES "/tmp/lgroute-test-run/hd_probes_registered"
#define LGROUTE_PT "/tmp/lgroute-test-run/passthrough"
#define LGROUTE_HD "/tmp/lgroute-test-run/passthrough-hd"
#define DELAY_POLL (10 * G_TIME_SPAN_MILLISECOND)
#include "../lgroute.h"
#include "../lgroute-delay.h"

/* What LG has built, as its module graph prints it. The route sees it only as the
 * links in LGROUTE_INSTANCES (show_modules). */
static const char *graph;
static gboolean graph_ok = TRUE, receiver = TRUE, writes_ok = TRUE, short_write;
static int unmixed_result = 1, checks, formats, graph_reads;
static char destination[128];
static int last_lease = -1, lease_writes, lease_open;
/* earc_route loaded: its app_route parameter can be opened. */
static gboolean module_loaded = TRUE;

/* One module as the kernel lists it: instances/<uid> -> ../processors/dsp2/<kind>/<uid>/. */
static void module (const gchar *kind, const gchar *uid, gboolean there)
{
  gchar *link = g_strdup_printf (LGROUTE_INSTANCES "/%s", uid);
  gchar *target = g_strdup_printf ("../processors/dsp2/%s/%s/", kind, uid);
  gchar *folder = g_strdup_printf (LGROUTE_RUN "/processors/dsp2/%s/%s", kind, uid);
  g_unlink (link);
  if (there) {
    g_assert_cmpint (g_mkdir_with_parents (folder, 0700), ==, 0);
    g_assert_cmpint (symlink (target, link), ==, 0);
  }
  g_free (link); g_free (target); g_free (folder);
}

/* LG gives each module it makes a new number, so a renderer it builds again has other
 * ones than the graph text. Not LG's own (up to 9) nor another app's (from f0). */
static guint32 renderers;
static guint32 built (guint32 uid)
{
  return graph_ok && (uid & 0xffff) > 9 && (uid & 0xffff) < 0xf0 ? uid + 0x10 * renderers : uid;
}

/* A test that sets graph_ok to FALSE makes its own links. */
static void show_modules (void)
{
  static gchar shown[64][9];
  static guint n;
  if (!graph_ok) return;
  while (n) module ("", shown[--n], FALSE);
  gchar **words = g_strsplit_set (graph, " \n;", -1);
  for (guint i = 0; words[i]; i++) {
    gchar *id = strstr (words[i], "_0"), kind[32], uid[9];
    if (!id || strlen (id) < 10 || (gsize) (id - words[i]) >= sizeof kind) continue;
    g_strlcpy (kind, words[i], id - words[i] + 1);
    g_snprintf (uid, sizeof uid, "%08x", built (strtoul (id + 1, NULL, 16)));
    guint seen = 0;
    while (seen < n && strcmp (shown[seen], uid)) seen++;
    if (seen < n) continue;
    g_assert_cmpuint (n, <, G_N_ELEMENTS (shown));
    module (kind, uid, TRUE);
    g_strlcpy (shown[n++], uid, 9);
  }
  g_strfreev (words);
}

/* LG's sink closes its renderer and builds another. */
static void build_renderer (void)
{
  renderers++;
  show_modules ();
}

static DIR *open_folder (const char *name)
{
  if (!strcmp (name, LGROUTE_INSTANCES)) show_modules ();
  return opendir (name);
}

static int
open_property (const char *filename, int flags, ...)
{
  g_assert_true ((flags & O_ACCMODE) == O_WRONLY);
  if (!strcmp (filename, LGROUTE_LEASE)) {
    if (!module_loaded || lease_open) { errno = module_loaded ? EBUSY : ENOENT; return -1; }
    lease_open = 1;
    return 124;
  }
  g_strlcpy (destination, filename, sizeof destination);
  return 123;
}

static ssize_t
write_property (int fd, const void *buffer, size_t size)
{
  if (fd == 124) {
    g_assert_cmpuint (size, ==, 1);
    last_lease = *(const char *) buffer - '0';
    lease_writes++;
    return size;
  }
  g_assert_cmpint (fd, ==, 123);
  if (!writes_ok) return -1;
  gchar *converter = g_strdup_printf (LGROUTE_INSTANCES "/%08x/cmd", built (0x04260026));
  g_assert_cmpstr (destination, ==, converter);
  g_free (converter);
  static const char expected[] = "0x50020020 192000 8 16 0 0 192000 8 16\n";
  g_assert_cmpmem (buffer, size, expected, sizeof expected - 1);
  if (short_write) return size - 1;
  formats++;
  return size;
}

static int close_property (int fd)
{
  if (fd == 124) { g_assert_true (lease_open); lease_open = 0; return 0; }
  g_assert_cmpint (fd, ==, 123);
  return 0;
}
int lgroute_control_receiver (void) { return receiver; }
static gboolean arc_output;
int lgroute_sound_output (char mode[64]) { g_strlcpy (mode, "auto", 64); return arc_output; }
/* -1 for this many reads, then unmixed_result. */
static int unavailable_reads;
int lgroute_control_unmixed_why (char why[LGROUTE_WHY])
{
  checks++;
  int result = unavailable_reads > 0 ? (unavailable_reads--, -1) : unmixed_result;
  if (result < 0) g_strlcpy (why, "Sndout EARC OnOff is 0, not on", LGROUTE_WHY);
  return result;
}
/* LG's "Delay InputOutput" for the renderer under test; -1 without the control. */
static gint lg_delay, delay_writes, delay_write_port = -1;
static gboolean delay_write_fails;
int lgroute_delay_get (int port) { (void) port; return g_atomic_int_get (&lg_delay); }
int lgroute_delay_set (int port, int ms)
{
  delay_write_port = port;
  g_atomic_int_inc (&delay_writes);
  if (delay_write_fails) return -1;
  g_atomic_int_set (&lg_delay, ms);
  return 0;
}
static gchar luna_dir[] = "/tmp/lgroute-luna-XXXXXX", luna_send[64];
#define LUNA_SEND luna_send
#include "../luna-call.h"   /* before the fakes below: it closes real files */

/* Count LG input reports from the fake luna-send's log. */
static int luna_count (const gchar *needle)
{
  gchar *path = g_build_filename (luna_dir, "log", NULL), *log = NULL;
  int n = 0;
  if (g_file_get_contents (path, &log, NULL, NULL))
    for (const gchar *p = log; (p = strstr (p, needle)); p++) n++;
  g_free (path); g_free (log);
  return n;
}
/* Whether a clear of the mix word takes (earc_route's probe in place); counts calls. */
static gboolean unmix_takes;
static int unmixes;
int lgroute_control_unmix (void)
{
  unmixes++;
  if (unmix_takes && unmixed_result == 0) unmixed_result = 1;
  return 0;
}
static gboolean
read_file (const gchar *filename, gchar **contents, gsize *length, GError **error)
{
  if (!strcmp (filename, "/proc/self/cmdline")) {
    static const char args[] = "starfish-media-pipeline\0pipeline_process\0-scom.webos.pipeline._p1\0";
    *contents = g_malloc (sizeof args - 1);
    memcpy (*contents, args, sizeof args - 1);
    *length = sizeof args - 1;
    return TRUE;
  }
  /* Printing LG's module graph can lock its driver for good, so no route may read it. */
  if (!strcmp (filename, "/proc/aaudio/dot_module_connection")) {
    graph_reads++;
    return FALSE;
  }
  return g_file_get_contents (filename, contents, length, error);
}
/* AREN_GET_BYPASS_TAIL_UID; 0 fails like a kernel without it. */
static guint32 aren_tail;

static int
aren_ioctl (int fd, unsigned long request, ...)
{
  va_list args;
  (void) fd;
  g_assert_cmphex (request, ==, 0x80045223u);
  va_start (args, request);
  guint32 *tail = va_arg (args, guint32 *);
  va_end (args);
  if (!aren_tail) { errno = ENOTTY; return -1; }
  *tail = built (aren_tail);
  return 0;
}
#define ioctl aren_ioctl
#define g_file_get_contents read_file
#define opendir open_folder
#define open open_property
#define write write_property
#define close close_property
#include "../lgroute.c"
#undef ioctl
#undef g_file_get_contents
#undef opendir
#undef open
#undef write
#undef close

/* Wait for the luna worker to finish everything queued. */
static void drain (void)
{
  for (int i = 0; i < 2000 && g_atomic_int_get (&outstanding); i++) g_usleep (10000);
  g_assert_cmpint (g_atomic_int_get (&outstanding), ==, 0);
}

static void set_lg_codec (const gchar *codec)
{
  gchar *path = g_build_filename (luna_dir, "state", NULL);
  g_file_set_contents (path, codec, -1, NULL);
  g_free (path);
}

typedef struct { GstElement parent; gboolean pcm; } TestSink;
typedef struct { GstElementClass parent; } TestSinkClass;
G_DEFINE_TYPE (TestSink, test_sink, GST_TYPE_ELEMENT)
static void set_property (GObject *object, guint id, const GValue *value, GParamSpec *spec)
{
  (void) id; (void) spec;
  ((TestSink *) object)->pcm = g_value_get_boolean (value);
}
static void get_property (GObject *object, guint id, GValue *value, GParamSpec *spec)
{
  (void) id; (void) spec;
  g_value_set_boolean (value, ((TestSink *) object)->pcm);
}
static void test_sink_class_init (TestSinkClass *klass)
{
  GObjectClass *object = G_OBJECT_CLASS (klass);
  object->set_property = set_property; object->get_property = get_property;
  g_object_class_install_property (object, 1, g_param_spec_boolean ("pcm-multi-ch", "pcm", "pcm", FALSE, G_PARAM_READWRITE));
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "test sink", "Sink/Audio", "stands in for LG's sink", "test");
}
static void test_sink_init (TestSink *self) { (void) self; }

static const char before[] =
  "digraph {\n}\n";
static const char after[] =
  "digraph {\n"
  "gain_041b0021_0000000000000001_out0 -> mixerbin_04270001_0000000000000002_in0;\n"
  "appsrc_08110001_0000000000000001_out0 -> srcbin_04260025_0000000000000002_in0;\n"
  "srcbin_04260025_0000000000000001_out0 -> lipsync_04230034_0000000000000002_in0;\n"
  "appsrc_08110002_0000000000000001_out0 -> rts_0425000a_0000000000000002_in0;\n"
  "rts_0425000a_000000001891f88e_out0 -> srcbin_04260026_00000000ad31c67e_in0;\n"
  "srcbin_04260026_00000000ad31c67e_out0 -> lipsync_04230035_00000000b582ed71_in0;\n"
  "lipsync_04230034_000000005b58d631_out0 -> gain_041b0021_00000000658bf012_in0;\n"
  "lipsync_04230003_00000000e762b497_out0 -> gain_041b0006_00000000b582ed71_in0;\n}\n";

/* The same for native ES: LG's ES bypass. */
static const char native_graph[] =
    "digraph {\nqueue_04180027_0000000000000001_out0 -> lipsync_04230029_0000000000000002_in0;\n}\n";

/* LG's sink builds a renderer for new caps and for a new stream id, once the probe
 * has let the event through. */
static void lg_sink_event (GstEvent *event, GstEvent *last)
{
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps, *had = NULL;
    gst_event_parse_caps (event, &caps);
    if (last) gst_event_parse_caps (last, &had);
    if (!had || !gst_caps_is_equal (caps, had)) build_renderer ();
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START && last) {
    const gchar *id, *had;
    gst_event_parse_stream_start (event, &id);
    gst_event_parse_stream_start (last, &had);
    if (strcmp (id, had)) build_renderer ();
  }
}

static GstPadProbeReturn
caps_event (LgRoute *route)
{
  GstCaps *caps = lgroute_carrier_caps ();
  GstEvent *event = gst_event_new_caps (caps);
  gst_caps_unref (caps);
  GstPadProbeInfo info = {0};
  info.type = GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM; info.data = event;
  gboolean first = !route->configured;
  GstPadProbeReturn result = event_probe (NULL, &info, route);
  if (first) lg_sink_event (event, NULL);
  gst_event_unref (event);
  return result;
}

static gboolean last_silent;

static GstPadProbeReturn
carrier (LgRoute *route, gboolean expect_es)
{
  GstBuffer *buffer = gst_buffer_new_allocate (NULL, 32768, NULL);
  gst_buffer_memset (buffer, 0, 0x5a, 32768);
  GST_BUFFER_FLAG_SET (buffer, ES_FLAG);
  GstPadProbeInfo info = {0}; info.type = GST_PAD_PROBE_TYPE_BUFFER; info.data = buffer;
  GstPadProbeReturn result = buffer_probe (NULL, &info, route);
  if (result == GST_PAD_PROBE_OK) {
    guint8 byte = 1;
    gst_buffer_extract (info.data, 100, &byte, 1);
    last_silent = byte == 0;
    g_assert_cmpint (!!GST_BUFFER_FLAG_IS_SET ((GstBuffer *) info.data, ES_FLAG), ==, expect_es);
  }
  gst_buffer_unref (info.data);
  return result;
}

static void reset (LgRoute *route)
{
  drain ();
  set_lg_codec ("dts");
  lgroute_init (route, NULL);
  route->lease = 2;
  route->sink = g_object_new (test_sink_get_type (), NULL);
  g_strlcpy (route->resource, "ADEC1", sizeof route->resource);
  graph = before; graph_ok = receiver = writes_ok = TRUE; graph_reads = 0; unmixed_result = 1; unavailable_reads = 0;
  short_write = FALSE; aren_tail = 0;
}

static gchar *replace_text (const gchar *text, const gchar *old, const gchar *replacement)
{
  gchar **parts = g_strsplit (text, old, -1);
  gchar *result = g_strjoinv (replacement, parts);
  g_strfreev (parts);
  return result;
}

static GstPadProbeReturn
send_event (LgRoute *route, GstEvent *event)
{
  GstPadProbeInfo info = {0};
  info.type = GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM; info.data = event;
  GstEvent *last = GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START ? gst_event_new_stream_start (route->stream_id) : NULL;
  GstPadProbeReturn result = event_probe (NULL, &info, route);
  lg_sink_event (event, last);
  if (last) gst_event_unref (last);
  gst_event_unref (event);
  return result;
}

static gboolean accept_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  (void) parent;
  GstEvent *last = GST_EVENT_IS_STICKY (event) ? gst_pad_get_sticky_event (pad, GST_EVENT_TYPE (event), 0) : NULL;
  lg_sink_event (event, last);
  if (last) gst_event_unref (last);
  gst_event_unref (event);
  return TRUE;
}

static GstFlowReturn accept_buffer (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  (void) pad; (void) parent;
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}

static gpointer add_sink_late (gpointer pipeline)
{
  g_usleep (150 * G_TIME_SPAN_MILLISECOND);
  gst_bin_add (GST_BIN (pipeline), gst_element_factory_make ("audiosink", NULL));
  return NULL;
}

/* A route on a real linked pad, so probes see events sent to the pad. */
static void wire (LgRoute *route, GstPad **pad, GstPad **source)
{
  *pad = gst_pad_new ("restart", GST_PAD_SINK); *source = gst_pad_new ("src", GST_PAD_SRC);
  gst_pad_set_event_function (*pad, accept_event);
  gst_pad_set_chain_function (*pad, accept_buffer);
  g_assert_true (gst_pad_set_active (*pad, TRUE));
  g_assert_true (gst_pad_set_active (*source, TRUE));
  g_assert_cmpint (gst_pad_link (*source, *pad), ==, GST_PAD_LINK_OK);
  route->sinkpad = gst_object_ref (*pad);
  route->events = gst_pad_add_probe (*pad, EVENT_PROBE_MASK, event_probe, route, NULL);
  route->buffers = gst_pad_add_probe (*pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, route, NULL);
  GstCaps *caps = lgroute_carrier_caps ();
  GstSegment segment;
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (*source, gst_event_new_stream_start ("movie"));
  gst_pad_push_event (*source, gst_event_new_caps (caps));
  gst_pad_push_event (*source, gst_event_new_segment (&segment));
  gst_caps_unref (caps);
}

static void unwire (LgRoute *route, GstPad *pad, GstPad *source)
{
  gst_element_set_state (route->sink, GST_STATE_NULL);
  lgroute_disarm (route);
  gst_pad_unlink (source, pad);
  gst_object_unref (source); gst_object_unref (pad);
}

/* The pushed buffer's first byte as LG's sink would get it (0 = silence). */
static guint8 pushed_byte;
static gboolean pushed_es;
static GstPadProbeReturn after_route (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  (void) pad; (void) data;
  gst_buffer_extract (GST_PAD_PROBE_INFO_BUFFER (info), 0, &pushed_byte, 1);
  pushed_es = GST_BUFFER_FLAG_IS_SET (GST_PAD_PROBE_INFO_BUFFER (info), ES_FLAG);
  return GST_PAD_PROBE_OK;
}

static void push_carrier (GstPad *source)
{
  GstBuffer *buffer = gst_buffer_new_allocate (NULL, 32768, NULL);
  gst_buffer_memset (buffer, 0, 0x5a, 32768);
  GST_BUFFER_FLAG_SET (buffer, ES_FLAG);
  gst_pad_push (source, buffer);
}

static gchar *pad_stream_id (GstPad *pad)
{
  GstEvent *event = gst_pad_get_sticky_event (pad, GST_EVENT_STREAM_START, 0);
  const gchar *id = NULL;
  gst_event_parse_stream_start (event, &id);
  gchar *copy = g_strdup (id);
  gst_event_unref (event);
  return copy;
}

