/* LG-managed HD bypass transport: native ES on the verified C2, and at a track
 * switch where LG's own kernel takes DTS-HD.
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#define _GNU_SOURCE
#include "lgroute.h"
#include "lgroute-delay.h"
#include "lgroute-graph.h"
#include "luna-call.h"
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MODULE_GRAPH "/proc/aaudio/dot_module_connection"
#ifndef LGROUTE_INSTANCES
#define LGROUTE_INSTANCES "/proc/aaudio/instances"
#endif
#define SINK_PLUGIN "/usr/lib/gstreamer-1.0/libgstlgaudiosink.so"
#ifndef LGROUTE_SINK_WAIT
#define LGROUTE_SINK_WAIT (2 * G_TIME_SPAN_SECOND)
#endif
#ifndef LGROUTE_AREN
#define LGROUTE_AREN "/dev/lg/aren0"
#endif
/* _IOR('R', 0x23, u32): the last module of this renderer's bypass chain, its
 * lipsync. A passive read (aren_get_tail_uid, renderer_get_uid_bypass_tail);
 * the same number in the 33.31.x kernels of the C5, G5 and G2/C2. */
#define AREN_GET_BYPASS_TAIL_UID 0x80045223u
#define ES_FLAG LGROUTE_ES_FLAG
/* Flushes are not GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM; a seek or resume sends them. */
#define EVENT_PROBE_MASK (GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH)

GST_DEBUG_CATEGORY_STATIC (lgroute_debug);
#define GST_CAT_DEFAULT (lgroute_debug)
/* LG's debug config never routes our category to legacy-log, so testers only see this file. */
#define ROUTE_LOG LGROUTE_RUN "/lgroute.log"
/* The carrier's bytes per second: 192 kHz, 8 channels, 16 bit. */
#define CARRIER_BYTES_PER_SECOND (192000 * 8 * 2)
#define PACE_WINDOW (GST_SECOND / 4)
/* How long after LG's own track-change restart ours may follow. */
#define RESTART_SETTLE (500 * G_TIME_SPAN_MILLISECOND)
/* How long a pending renderer restart may wait for LG's sink to play. */
#define RESTART_WAIT (3 * G_TIME_SPAN_SECOND)
/* How long after the start a flush still counts as a player's resume. A C2's
 * flushed 0.76 to 1.17 s after the setup, and LG played the late ones at a
 * quarter of the rate. After a restart of ours it is 1 s: a viewer skipping
 * around then must not use up the restarts, or the TV decodes. Before the first
 * one, a flush LG's sink has not played ahead of counts at any time: in Jellyfin
 * a C5's came up to 2.8 s after the setup, and those plays were noise. */
#define RESUME_WINDOW(route) (((route)->restarts ? 1 : 2) * G_TIME_SPAN_SECOND)
/* earc_route places no DTS-HD status probes where LG's own kernel already takes
 * DTS-HD (C3/G3, G4). There native ES switched cleanly (a G3); where the module
 * adds them, a G5 played a native ES DTS:X switch as silence, and the PCM
 * carrier with a renderer restart played it on that G5 and on a G2. */
#ifndef LGROUTE_HD_PROBES
#define LGROUTE_HD_PROBES "/sys/module/earc_route/parameters/hd_probes_registered"
#endif
#ifndef LGROUTE_SNDOUT
#define LGROUTE_SNDOUT "/proc/lgtv-driver/audio/sndout"
#endif
/* This TV's kernel has reported its bypass route in LGROUTE_SNDOUT since boot. */
#define BYPASS_SEEN LGROUTE_RUN "/bypass-seen"
#ifndef LGROUTE_LEASE
#define LGROUTE_LEASE "/dev/earc_route"
#endif
/* How long LG may keep the PCM carrier mixed before earc_route takes the route:
 * the second after which webos25-2.79 decoded instead, so every stream 2.79
 * played runs without the lease. LG's brief re-mixes (about 15 ms every 3 s on
 * a G5) and a relabel LG takes late never reach it. */
#define LEASE_AFTER G_TIME_SPAN_SECOND
/* How long LG may keep its mix word on where there is no lease to take, as in samuelncui's
 * plugin. A G5 took our label only 1.5 s after a resume (#66), and a C2 still mixed the
 * carrier 0.9 s after it had (#123). Only the lease got those two going. */
#define NO_MODULE_WAIT (4 * G_TIME_SPAN_SECOND)

/* How often the restore below looks whether the carrier is gone, and for how
 * long it must have been. */
#ifndef DELAY_POLL
#define DELAY_POLL (250 * G_TIME_SPAN_MILLISECOND)
#endif
#define DELAY_CLEAR_POLLS 4

/* earc_route forces LG's eARC bypass for the leased renderer, so LG never mixes
 * the carrier as a codec the receiver lacks. The lease lasts as long as this
 * descriptor: the kernel drops it on close, a crash or kill included. -1 if not taken.
 * The PCM carrier takes it only once LG keeps the carrier mixed: held from the
 * start, a G5 played every DTS:X track silent, and the same plugin played it
 * once the lease was released (#39). */
static int app_lease (gint value)
{
  gchar text = '0' + value;
  int fd = open (LGROUTE_LEASE, O_WRONLY | O_CLOEXEC);
  if (fd >= 0 && write (fd, &text, 1) != 1) {
    close (fd);
    fd = -1;
  }
  return fd;
}

void lgroute_log (const gchar *format, ...)
{
  FILE *log = fopen (ROUTE_LOG, "a");
  if (log && fseek (log, 0, SEEK_END) == 0 && ftell (log) > 65536)
    log = freopen (ROUTE_LOG, "w", log);
  if (!log)
    return;
  GDateTime *now = g_date_time_new_now_local ();
  gchar *when = LGROUTE_WHEN (now);
  g_date_time_unref (now);
  fprintf (log, "%.12s ", when);
  va_list args;
  va_start (args, format);
  vfprintf (log, format, args);
  va_end (args);
  fputc ('\n', log);
  g_free (when);
  fclose (log);
}

/* luna-send blocks for up to 2 s, so it never runs on a streaming thread: one
 * ordered worker sends every request. A request owns copies of what it needs
 * and shares only the session, so it never touches an LgRoute. */
struct LgSession {
  gint refs, reporting, accepted;   /* accepted: LG took our last label */
  gint64 grace;   /* until when LG got more time, see mixed_from */
  gchar pipeline[64], codec[32], immersive[16];   /* LG's own report, written by the worker only */
};

typedef struct {
  LgSession *session;
  gboolean restore;
  gchar resource[16];
} Request;

/* Guards the LgRoute fields that name what is armed (sink, sinkpad, probe ids,
 * session, resource), and the lazy worker. Never held across a GStreamer or luna call. */
static GMutex route_lock;
/* The transport of the last configured carrier: a sink still holding carrier caps keeps it. */
static gboolean carrier_native;
static GThreadPool *worker_pool;
static gint outstanding;

static void session_unref (LgSession *session)
{
  if (g_atomic_int_dec_and_test (&session->refs))
    g_free (session);
}

/* Values reach a JSON payload; anything beyond [A-Za-z0-9_.-] is refused. */
static gboolean token (const gchar *value)
{
  return value && *value && !value[strspn (value,
      "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")];
}

/* audiod forwards this to UMI, which reapplies the digital output policy. */
static gboolean input_set (const gchar *pipeline, const gchar *resource, const gchar *codec,
    const gchar *channel, const gchar *immersive)
{
  if (!token (pipeline) || !token (resource) || !token (codec)
      || !token (immersive) || (channel && !token (channel)))
    return FALSE;
  gchar *payload = g_strdup_printf ("{\"categoryType\":\"audioInputInfo\","
      "\"requestType\":\"setAudioInputInfo\",\"pipelineInfo\":{\"pipelineId\":\"%s\","
      "\"resource\":\"%s\",\"sourceType\":\"MEDIA\"},\"categoryInfo\":{\"codec\":\"%s\"%s%s%s,"
      "\"immersive\":\"%s\"}}", pipeline, resource, codec,
      channel ? ",\"channel\":\"" : "", channel ? channel : "", channel ? "\"" : "", immersive);
  gboolean ok = luna_call ("luna://com.webos.service.audio/tv/setQualityAttribute", payload, NULL);
  g_free (payload);
  return ok;
}

static gboolean field (const gchar *object, const gchar *key, gchar *value, gsize size)
{
  gchar *pattern = g_strdup_printf ("\"%s\":\"", key);
  const gchar *start = strstr (object, pattern), *stop;
  gsize length = strlen (pattern);
  g_free (pattern);
  if (!start || !(stop = strchr (start + length, '"')) || (gsize) (stop - start - length) >= size)
    return FALSE;
  g_strlcpy (value, start + length, stop - start - length + 1);
  return TRUE;
}

/* This pipeline's id (from -scom.webos.pipeline.<id>) and LG's own report for it. */
static gboolean input_query (LgSession *session)
{
  static const gchar prefix[] = "-scom.webos.pipeline.";
  gchar *args = NULL, *reply = NULL;
  gsize length = 0;
  if (!g_file_get_contents ("/proc/self/cmdline", &args, &length, NULL))
    return FALSE;
  for (gchar *arg = args; arg < args + length; arg += strlen (arg) + 1)
    if (g_str_has_prefix (arg, prefix))
      g_strlcpy (session->pipeline, arg + sizeof prefix - 1, sizeof session->pipeline);
  g_free (args);
  gchar *key = g_strdup_printf ("\"pipelineId\":\"%s\"", session->pipeline);
  gboolean ok = token (session->pipeline)
      && luna_call ("luna://com.webos.service.audio/tv/getAudioInputProperty", "{}", &reply);
  gchar *match = ok ? strstr (reply, key) : NULL, *object = match, *end;
  g_free (key);
  while (object && object > reply && *object != '{')
    object--;
  if ((end = match ? strchr (match, '}') : NULL))
    *end = 0;
  ok = end && field (object, "codec", session->codec, sizeof session->codec);
  if (ok && !field (object, "immersive", session->immersive, sizeof session->immersive))
    g_strlcpy (session->immersive, "none", sizeof session->immersive);
  g_free (reply);
  if (!ok) session->pipeline[0] = 0;
  return ok;
}

static void run_request (gpointer data, gpointer unused)
{
  Request *request = data;
  LgSession *session = request->session;
  (void) unused;
  if (request->restore) {
    /* The restore lands after the caller moved on: if LG already reports
     * something other than our label, it has described the next stream and
     * the saved codec would overwrite it. */
    LgSession now = { 0 };
    if (!session->pipeline[0])
      ;
    else if (LGROUTE_INPUT_QUERY (&now) && g_strcmp0 (now.codec, "pcm"))
      g_debug ("lgroute: LG reports \"%s\", not restoring \"%s\"", now.codec, session->codec);
    else
      lgroute_log ("restored %s's label at LG to codec \"%s\", immersive \"%s\": %s", request->resource,
          session->codec, session->immersive,
          LGROUTE_INPUT_SET (session->pipeline, request->resource, session->codec, NULL, session->immersive)
          ? "accepted" : "refused");
  } else {
    gboolean accepted = FALSE;
    if (!session->pipeline[0] && !LGROUTE_INPUT_QUERY (session))
      lgroute_log ("LG does not report this pipeline, " LGROUTE_LABEL " not described");
    else {
      accepted = LGROUTE_INPUT_SET (session->pipeline, request->resource, "pcm", "8", "none");
      lgroute_log ("described %s to LG as " LGROUTE_LABEL ": %s", request->resource,
          accepted ? "accepted" : "refused");
    }
    g_atomic_int_set (&session->accepted, accepted);
    g_atomic_int_set (&session->reporting, 0);
  }
  session_unref (session);
  g_free (request);
  g_atomic_int_dec_and_test (&outstanding);
}

/* Takes the caller's session reference. */
static void queue_request (LgSession *session, const gchar *resource, gboolean restore)
{
  Request *request = g_new0 (Request, 1);
  request->session = session;
  request->restore = restore;
  g_strlcpy (request->resource, resource, sizeof request->resource);
  g_mutex_lock (&route_lock);
  if (!worker_pool)
    worker_pool = g_thread_pool_new (run_request, NULL, 1, FALSE, NULL);
  g_atomic_int_inc (&outstanding);
  gboolean ok = g_thread_pool_push (worker_pool, request, NULL);
  g_mutex_unlock (&route_lock);
  if (!ok) {
    if (!restore) g_atomic_int_set (&session->reporting, 0);
    g_atomic_int_dec_and_test (&outstanding);
    session_unref (session);
    g_free (request);
  }
}

/* LG mixes any codec missing from the receiver's short eARC list (DTS on most
 * soundbars); 8-channel PCM matches, so LG itself writes the unmixed output.
 * This is what put the PCM carrier on eARC in webos25-2.79, where a G5 and a G2
 * played DTS:X that the up-front lease of 2.80 left silent.
 * Asynchronous; while one report is in flight the next one is dropped. */
static void report_pcm (LgRoute *route)
{
  gchar resource[sizeof route->resource];
  g_mutex_lock (&route_lock);
  LgSession *session = route->session;
  if (!route->resource[0]) {
    g_mutex_unlock (&route_lock);
    return;
  }
  if (!session) {
    session = route->session = g_new0 (LgSession, 1);
    session->refs = 1;
  }
  g_atomic_int_inc (&session->refs);
  g_strlcpy (resource, route->resource, sizeof resource);
  g_mutex_unlock (&route_lock);
  if (g_atomic_int_compare_and_exchange (&session->reporting, 0, 1))
    queue_request (session, resource, FALSE);
  else
    session_unref (session);
}

/* From when the second counts in which LG has to pass the carrier on. Without earc_route
 * LG gets more time while its mixer word is on, up to NO_MODULE_WAIT. On a TV that reads
 * Auto, which can be true, only until it took our label: Pass Through would have cleared
 * the word by then. */
static gint64 mixed_from (LgRoute *route, gboolean word_on, gboolean reads_auto, gint64 now)
{
  gint64 from = route->mixed_since;
  g_mutex_lock (&route_lock);
  LgSession *session = route->no_module ? route->session : NULL;
  if (session) {
    if (word_on && !(reads_auto && g_atomic_int_get (&session->accepted)))
      session->grace = now;
    from = MAX (from, session->grace);
  }
  g_mutex_unlock (&route_lock);
  return from;
}

/* The boot script hashes SINK_PLUGIN once and writes LGROUTE_SINK_OK on a match. */
static gboolean verified_sink (GstElement *sink)
{
  GstElementFactory *factory = gst_element_get_factory (sink);
  GstPlugin *plugin;
  gboolean ok;
  if (!factory || strcmp (GST_OBJECT_NAME (factory), "audiosink")
      || !g_object_class_find_property (G_OBJECT_GET_CLASS (sink), "pcm-multi-ch"))
    return FALSE;
  plugin = gst_plugin_feature_get_plugin (GST_PLUGIN_FEATURE (factory));
  if (!plugin)
    return FALSE;
  ok = !g_strcmp0 (gst_plugin_get_filename (plugin), SINK_PLUGIN)
      && access (LGROUTE_SINK_OK, F_OK) == 0;
  gst_object_unref (plugin);
  return ok;
}

GstCaps *lgroute_carrier_caps (void)
{
  return gst_caps_new_simple ("audio/x-raw", "format", G_TYPE_STRING, "S16LE",
      "layout", G_TYPE_STRING, "interleaved", "rate", G_TYPE_INT, 192000,
      "channels", G_TYPE_INT, 8, "channel-mask", GST_TYPE_BITMASK, (guint64) 0xc3f,
      "acmod", G_TYPE_UINT, (guint) 0, "es", G_TYPE_BOOLEAN, TRUE,
      "codec-str", G_TYPE_STRING, "mat", "clock-x4", G_TYPE_BOOLEAN, TRUE,
      "data-rate", G_TYPE_INT, 192000, "data-channels", G_TYPE_INT, 8,
      "data-bps", G_TYPE_INT, 16, NULL);
}

/* LG builds a new converter whenever it rebuilds the renderer. The rebuilt one
 * lacks our setup, and LG's next start event describes plain PCM because the
 * carrier needs pcm-multi-ch on (lgao_push_first_event), so the receiver gets
 * noise. One such rebuild was seen mid-play after a resume. */
static gboolean converter_present (LgRoute *route)
{
  gchar *path = g_strdup_printf (LGROUTE_INSTANCES "/%s", route->converter);
  gboolean present = route->converter[0] && g_file_test (path, G_FILE_TEST_IS_DIR);
  g_free (path);
  return present;
}

/* LG's sink keeps the one /dev/lg/aren0 descriptor of this process open for as
 * long as its renderer exists; nothing else here opens that device. */
static gboolean own_bypass_tail (gchar uid[9])
{
  DIR *dir = opendir ("/proc/self/fd");
  int fd = -1, count = 0;
  for (struct dirent *entry; dir && (entry = readdir (dir));) {
    gchar path[64], target[64];
    g_snprintf (path, sizeof path, "/proc/self/fd/%s", entry->d_name);
    ssize_t n = readlink (path, target, sizeof target - 1);
    if (n > 0 && (target[n] = 0, !strcmp (target, LGROUTE_AREN)) && count++ == 0)
      fd = atoi (entry->d_name);
  }
  if (dir) closedir (dir);
  guint32 tail = 0;
  if (count != 1 || ioctl (fd, AREN_GET_BYPASS_TAIL_UID, &tail) < 0 || !tail || tail == G_MAXUINT32)
    return FALSE;
  g_snprintf (uid, 9, "%08x", tail);
  return TRUE;
}

/* What /proc/aaudio/instances says about the modules LG builds its bypass from:
 * links named by uid, each to ../processors/<dsp>/<module>/<uid>/. */
enum { RTS, SRCBIN, LIPSYNC, KINDS };
typedef struct {
  guint32 uid[KINDS][64];
  guint n[KINDS];
  gboolean complete;
} Modules;

static void list_modules (Modules *modules)
{
  static const gchar *const kinds[KINDS] = { "/rts/", "/srcbin/", "/lipsync/" };
  DIR *dir = opendir (LGROUTE_INSTANCES);
  memset (modules, 0, sizeof *modules);
  modules->complete = dir != NULL;
  for (struct dirent *entry; dir && (entry = readdir (dir));) {
    gchar target[128], *end;
    guint32 uid = (guint32) g_ascii_strtoull (entry->d_name, &end, 16);
    ssize_t n = end - entry->d_name == 8 && !*end
        ? readlinkat (dirfd (dir), entry->d_name, target, sizeof target - 1) : -1;
    if (n <= 0)
      continue;
    target[n] = 0;
    for (guint kind = 0; kind < KINDS; kind++) {
      if (!strstr (target, kinds[kind]))
        continue;
      if (modules->n[kind] < G_N_ELEMENTS (modules->uid[kind]))
        modules->uid[kind][modules->n[kind]++] = uid;
      else
        modules->complete = FALSE;
    }
  }
  if (dir) closedir (dir);
}

static gboolean has_module (const Modules *modules, guint kind, guint32 uid)
{
  for (guint i = 0; i < modules->n[kind]; i++)
    if (modules->uid[kind][i] == uid)
      return TRUE;
  return FALSE;
}

/* The modules of one kind that before does not have: how many, and the lowest and
 * highest of them. */
static guint new_modules (const Modules *now, const Modules *before, guint kind,
    guint32 *low, guint32 *high)
{
  guint count = 0;
  *low = *high = 0;
  for (guint i = 0; i < now->n[kind]; i++) {
    guint32 uid = now->uid[kind][i];
    if (has_module (before, kind, uid))
      continue;
    *low = count ? MIN (*low, uid) : uid;
    *high = MAX (*high, uid);
    count++;
  }
  return count;
}

/* Taken as LG's sink is about to build its renderer, on the sink's streaming thread
 * like the reader below. A process has one renderer (own_bypass_tail). */
static Modules modules_before;
static guint32 found_tail, found_converter;

static void before_renderer (void)
{
  gchar uid[9];
  guint32 tail = own_bypass_tail (uid) ? (guint32) g_ascii_strtoull (uid, NULL, 16) : 0;
  /* LG's sink rebuilds its renderer at a new track's STREAM_START, which can pass
   * before the route is on its pad, and not again at the same caps. The renderer
   * there now is then the one to look at, and the last list is from before it. */
  if (modules_before.complete && tail && tail != found_tail && !has_module (&modules_before, LIPSYNC, tail))
    return;
  list_modules (&modules_before);
}

/* Where earc_route cannot be, the bypass's converter is found without the module
 * graph. Printing the graph takes LG's module list lock before each module's, LG's
 * connecting takes them the other way round (ml_show, aud_modlist_connect_inst), and
 * samuelncui's G6 lost its sound until a restart when the two met. Listing the links
 * takes neither.
 * LG numbers modules in the order it makes them, builds the renderer's own chain
 * first, then its PCM bypass as one rts, one srcbin and one lipsync
 * (renderer_create_bypass_pipeline). So once a new rts says there is a PCM bypass,
 * and the kernel's answer for our renderer is the newest lipsync, the newest srcbin
 * is its converter. Anything else decodes. */
static gboolean find_converter (gchar uid[9])
{
  Modules now;
  gchar tail_uid[9];
  guint32 tail = own_bypass_tail (tail_uid) ? (guint32) g_ascii_strtoull (tail_uid, NULL, 16) : 0;
  guint32 low, high, first, converter;
  list_modules (&now);
  if (tail && tail == found_tail && has_module (&now, SRCBIN, found_converter)) {
    converter = found_converter;   /* LG kept the renderer, as at a replay */
  } else {
    guint n_rts = new_modules (&now, &modules_before, RTS, &low, &high);
    guint n_lipsync = new_modules (&now, &modules_before, LIPSYNC, &low, &high);
    guint n_srcbin = new_modules (&now, &modules_before, SRCBIN, &first, &converter);
    /* The numbers start over after 0xefff, where the newest is no longer the highest. */
    if (!tail || !now.complete || !modules_before.complete || n_rts != 1 || !n_lipsync || high != tail
        || !n_srcbin || converter - first >= 8 || converter >> 24 != tail >> 24) {
      lgroute_log ("cannot tell this renderer's PCM bypass: lipsync %08x, new since the start: "
          "%u rts, %u lipsync up to %08x, %u srcbin %08x-%08x%s", tail, n_rts, n_lipsync, high,
          n_srcbin, first, converter, now.complete && modules_before.complete ? "" : ", list incomplete");
      return FALSE;
    }
    found_tail = tail;
    found_converter = converter;
  }
  g_snprintf (uid, 9, "%08x", converter);
  return TRUE;
}

/* The converter takes the carrier's format on both sides, so it changes nothing. */
static gboolean set_converter (const gchar *uid)
{
  static const char cmd[] = "0x50020020 192000 8 16 0 0 192000 8 16\n";
  gchar *path = g_strdup_printf (LGROUTE_INSTANCES "/%s/cmd", uid);
  int fd = open (path, O_WRONLY | O_CLOEXEC);
  g_free (path);
  gboolean ok = fd >= 0 && write (fd, cmd, sizeof cmd - 1) == (ssize_t) (sizeof cmd - 1);
  if (fd >= 0) close (fd);
  return ok;
}

static gboolean configure_converter (LgRoute *route)
{
  gchar *graph = NULL, *uid = route->converter, tail[9];
  uid[0] = 0;
  if (route->no_module)
    return (route->own = find_converter (uid)) && set_converter (uid);
  if (!g_file_get_contents (MODULE_GRAPH, &graph, NULL, NULL))
    return FALSE;
  /* Another loaded pipeline can hold a PCM bypass chain of its own (the app's
   * sample player left one, and a movie in another app then found two). The
   * kernel names ours by its lipsync. Once it has, and the graph shows that
   * lipsync, a chain ending anywhere else belongs to someone else: without a
   * converter on ours, LG did not build our PCM bypass, and the only chain in
   * the graph must not be taken for it. Where the kernel cannot say, the one
   * chain in the graph is ours, as before. */
  gchar *node = own_bypass_tail (tail) ? g_strdup_printf ("lipsync_%s_", tail) : NULL;
  gboolean own = node && strstr (graph, node);
  gboolean ok = FALSE;
  gchar **lines = g_strsplit (graph, "\n", -1);
  for (guint index = 0; route->native_es && own && lines[index]; index++) {
    gchar source[96], target[96], source_impl[32], target_impl[32], source_uid[9], target_uid[9];
    if (sscanf (lines[index], " %95s -> %95[^; ]", source, target) == 2
        && lgroute_graph_node (source, source_impl, source_uid)
        && lgroute_graph_node (target, target_impl, target_uid)
        && !strcmp (source_impl, "queue") && !strcmp (target_impl, "lipsync")
        && !strcmp (target_uid, tail)) {
      g_strlcpy (uid, tail, sizeof route->converter);
      ok = TRUE;
      break;
    }
  }
  g_strfreev (lines);
  if (!route->native_es) {
    ok = lgroute_bypass_converter (graph, own ? tail : NULL, uid);
    if (own && !ok)
      lgroute_log ("this renderer's bypass (lipsync %s) has no PCM converter", tail);
  }
  route->own = own;
  g_free (node);
  g_free (graph);
  if (!ok || route->native_es)
    return ok;
  return set_converter (uid);
}

/* The sink is read under the lock but driven outside it, so a disarm on another
 * thread can neither free it under us nor wait on a pad we are blocked in. */
static void set_pcm (LgRoute *route, gboolean on)
{
  /* A failed route only waits for its disarm. A tester's TV logged a failed
   * route turning LG's bypass on for the next track as its audio locked up. */
  if (route->failed)
    return;
  g_mutex_lock (&route_lock);
  GstElement *sink = route->sink ? gst_object_ref (route->sink) : NULL;
  g_mutex_unlock (&route_lock);
  if (!sink)
    return;
  g_object_set (sink, "pcm-multi-ch", on && !route->native_es, NULL);
  gst_object_unref (sink);
}

static GstPadProbeReturn silence (GstPadProbeInfo *info)
{
  GstBuffer *buffer = gst_buffer_make_writable (GST_PAD_PROBE_INFO_BUFFER (info));
  if (!buffer)
    return GST_PAD_PROBE_DROP;
  GST_PAD_PROBE_INFO_DATA (info) = buffer;
  gst_buffer_memset (buffer, 0, 0, gst_buffer_get_size (buffer));
  return GST_PAD_PROBE_OK;
}

/* The [ARC] section of LG's sound-output status, or NULL. */
static gchar *arc_status (void)
{
  gchar *file = NULL, *section, *end;
  if (!g_file_get_contents (LGROUTE_SNDOUT, &file, NULL, NULL))
    return NULL;
  section = strstr (file, "[ARC]\n");
  if (section && (end = strstr (section, "\n[")))
    *end = 0;
  section = g_strdup (section);
  g_free (file);
  return section;
}

static gboolean arc_value (const gchar *status, const gchar *name, gchar value[32])
{
  gchar *key = g_strdup_printf ("\n%s=", name);
  const gchar *found = status ? strstr (status, key) : NULL;
  if (found) {
    found += strlen (key);
    g_strlcpy (value, found, MIN (strcspn (found, "\n") + 1, 32));
  }
  g_free (key);
  return found != NULL;
}

/* LG's own account of its ARC/eARC output, for the route log: receiver testers
 * mostly send this log, and it is where the kernel says what it did. */
static gchar *lg_output (void)
{
  static const gchar *const names[] = { "ArcMode", "OutputCodec", "OutputChannel", "Mute", "Underflow" };
  GString *text = g_string_new (NULL);
  gchar *status = arc_status (), value[32];
  for (guint i = 0; i < G_N_ELEMENTS (names); i++)
    if (arc_value (status, names[i], value))
      g_string_append_printf (text, " %s=%s", names[i], value);
  g_free (status);
  if (text->len)
    g_string_prepend (text, "; LG output:");
  return g_string_free (text, FALSE);
}

/* The route LG's kernel took to the ARC/eARC output: 1 = its bypass (renderer
 * bypass port -> mixer bypass port -> output, shown as "Pass-Through"), 0 = its
 * mixer or an encoder (shown as that output codec), -1 = not shown. */
static int lg_bypassing (void)
{
  static const gchar *const mixed[] = { "PCM", "DD", "DDP", "AAC", "MAT" };
  gchar *status = arc_status (), codec[32];
  int state = -1;
  if (arc_value (status, "OutputCodec", codec)) {
    if (!strcmp (codec, "Pass-Through"))
      state = 1;
    for (guint i = 0; i < G_N_ELEMENTS (mixed); i++)
      if (!strcmp (codec, mixed[i]))
        state = 0;
  }
  g_free (status);
  return state;
}

/* Every give-up goes through here so a tester's log names the reason. */
static void route_fail (LgRoute *route, const gchar *reason)
{
  route->failed = TRUE;
  route->reason = reason;
  GST_WARNING_OBJECT (route->element, "lgroute: HD transport failed: %s", reason);
  lgroute_log ("failed, decoding instead: %s", reason);
}

/* Accept the exact carrier with or without the TrueHD Atmos flag. */
static gboolean caps_match_carrier (const GstCaps *caps)
{
  GstCaps *carrier = lgroute_carrier_caps ();
  gboolean same = caps && gst_caps_is_equal (caps, carrier);
  if (caps && !same) {
    gst_caps_set_simple (carrier, "atmos", G_TYPE_BOOLEAN, TRUE, NULL);
    same = gst_caps_is_equal (caps, carrier);
  }
  gst_caps_unref (carrier);
  return same;
}

static gboolean pad_has_carrier (GstPad *pad)
{
  GstCaps *current = pad ? gst_pad_get_current_caps (pad) : NULL;
  gboolean same = caps_match_carrier (current);
  if (current) gst_caps_unref (current);
  return same;
}

/* LG's sound delay for our renderer, held at 0 while the PCM carrier passes. On a
 * tester's C5 LG set 95 ms, and in all three starts the audio DSP crashed within
 * 6 ms of applying it to the carrier, once until a TV restart. With LG's AV sync
 * on Bypass, which sets none, it did not. All guarded by route_lock. */
static LgRoute *delay_route;      /* the armed route the delay is held for */
static gint delay_ms, delay_port; /* what LG had set, 0 when nothing is held */
static GWeakRef delay_sink;       /* the last route's sink */
static guint delay_clear;         /* how many polls in a row found the carrier gone from it */
static gboolean delay_restoring, delay_refused;

static gboolean carrier_gone (GstElement *sink)
{
  if (GST_STATE (sink) < GST_STATE_PAUSED)
    return TRUE;
  GstPad *pad = gst_element_get_static_pad (sink, "sink");
  gboolean gone = !pad_has_carrier (pad);
  if (pad) gst_object_unref (pad);
  return gone;
}

/* LG writes the delay only when its own value changes, so it has to be put back
 * for the sound that follows. On a sink still playing the carrier that would be
 * the very change that crashes, so it waits until the carrier has been gone for
 * a second. A route that plays meanwhile takes the held delay over. */
static gpointer restore_delay (gpointer unused)
{
  (void) unused;
  for (;;) {
    g_usleep (DELAY_POLL);
    GstElement *sink = g_weak_ref_get (&delay_sink);
    gboolean gone = !sink || carrier_gone (sink);
    g_mutex_lock (&route_lock);
    delay_clear = gone ? delay_clear + 1 : 0;
    gboolean done = delay_route || delay_clear >= DELAY_CLEAR_POLLS;
    gint port = delay_port, ms = delay_route ? 0 : delay_ms;
    if (done) {
      delay_restoring = FALSE;
      if (ms) delay_ms = 0;
    }
    g_mutex_unlock (&route_lock);
    if (sink) gst_object_unref (sink);
    if (!done)
      continue;
    /* Anything but 0 is LG's own for what plays now. */
    if (ms && lgroute_delay_get (port) == 0)
      lgroute_log ("LG's sound delay of %d ms %s", ms, lgroute_delay_set (port, ms) ? "could not be put back" : "is back");
    return NULL;
  }
}

/* On every carrier buffer: LG sets the delay about 0.1 s after the carrier's
 * caps, and the DSP applies it about 0.35 s after the first buffer in PLAYING. */
static void hold_delay (LgRoute *route)
{
  gint port = route->lease - 1, ms = lgroute_delay_get (port);
  g_mutex_lock (&route_lock);
  /* A disarmed route's last buffers change nothing. */
  gboolean ours = route->sink != NULL;
  if (ours && ms > 0) {
    delay_ms = ms;
    delay_port = port;
  }
  if (ours && delay_ms)
    delay_route = route;
  g_mutex_unlock (&route_lock);
  if (!ours || ms <= 0)
    return;
  gboolean held = lgroute_delay_set (port, 0) == 0;
  if (held || !delay_refused)
    lgroute_log ("LG delays the sound by %d ms, %s", ms, held ? "held at 0 while the carrier passes" : "and it could not be cleared");
  delay_refused = !held;
}

/* The caller holds route_lock. */
static void release_delay (LgRoute *route, GstElement *sink)
{
  if (delay_route != route)
    return;
  delay_route = NULL;
  g_weak_ref_set (&delay_sink, sink);
  delay_clear = 0;
  if (!delay_restoring) {
    delay_restoring = TRUE;
    g_thread_unref (g_thread_new ("lgroute-delay", restore_delay, NULL));
  }
}

/* LG's own kernel takes DTS-HD: earc_route placed no status probes for it. */
static gboolean lg_takes_hd (void)
{
  gchar *probes = NULL;
  gboolean takes = g_file_get_contents (LGROUTE_HD_PROBES, &probes, NULL, NULL)
      && !strcmp (g_strstrip (probes), "0");
  g_free (probes);
  return takes;
}

/* At arm time: a sink still holding the carrier (a replay, or HD to HD) keeps
 * the last carrier's transport. One holding another codec's caps is a track
 * switch, where the PCM carrier kept the old track's pace, a quarter speed on a
 * G3; native ES switched cleanly there. */
static gboolean switch_native_es (GstPad *pad)
{
  if (pad_has_carrier (pad))
    return carrier_native;
  return lg_takes_hd () && gst_pad_has_current_caps (pad);
}

static void restart_pace (LgRoute *route)
{
  route->window_start = route->last_push = 0;
  route->window_media = 0;
  route->slow_windows = 0;
  route->queue_low = G_MAXINT16;
}

static gboolean sink_playing (LgRoute *route)
{
  g_mutex_lock (&route_lock);
  GstElement *sink = route->sink ? gst_object_ref (route->sink) : NULL;
  g_mutex_unlock (&route_lock);
  gboolean playing = sink && GST_STATE (sink) == GST_STATE_PLAYING
      && GST_STATE_PENDING (sink) == GST_STATE_VOID_PENDING;
  if (sink) gst_object_unref (sink);
  return playing;
}

/* After a resume or a rebuild, have LG's sink restart its renderer the way it
 * does on a track switch, so the next buffer sends a fresh bitstream start.
 * Twice at most; after that the decoder takes over. Native ES restarts only for
 * a replay, see arm_on_carrier. */
static gboolean restart_wanted (LgRoute *route, const gchar *why)
{
  if ((route->native_es && !route->replay) || route->restarts >= 2)
    return FALSE;
  route->pending_push = 0;   /* the wait counts from the next buffer */
  route->restart_pending = TRUE;
  route->restart_after = 0;
  lgroute_log ("%s: restarting LG's renderer once the sink plays", why);
  return TRUE;
}

/* A player resuming onto a saved track opens the default one, seeks and then
 * switches, within half a second. A C2 on native ES then showed PCM on the
 * soundbar and stayed silent, through a later track switch too, while the PCM
 * carrier with its renderer restart played the same resume. The lease goes as
 * well: held from the start of a PCM carrier it left DTS:X silent on a G5. */
static void leave_native_es (LgRoute *route)
{
  g_mutex_lock (&route_lock);
  int lease_fd = route->lease_fd;
  route->lease_fd = -1;
  g_mutex_unlock (&route_lock);
  if (lease_fd >= 0)
    close (lease_fd);
  route->native_es = FALSE;
  restart_wanted (route, "track change right after the start (resume), leaving native ES");
}

#define RESTART_TAG "/lgroute-restart"

/* A new stream id is what makes LG's sink close, reopen and restart the
 * renderer; event_probe sees it too and redoes our setup on the next buffer.
 * The id is the stream's own, cut at our tag, with the number after the one
 * the pad holds. A replay arms with our last restart's id still on the pad:
 * built on it, the tags nested until the 100-byte cut sent the same id twice.
 * On a C2 the fifth play of a looped clip then kept LG's renderer, which
 * played the carrier three times too slowly. */
static gboolean restart_renderer (LgRoute *route)
{
  g_mutex_lock (&route_lock);
  GstPad *pad = route->sinkpad ? gst_object_ref (route->sinkpad) : NULL;
  g_mutex_unlock (&route_lock);
  if (!pad)
    return FALSE;
  route->restart_pending = FALSE;
  route->restarts++;
  const gchar *tag = strstr (route->stream_id, RESTART_TAG);
  gsize base = tag ? (gsize) (tag - route->stream_id) : strlen (route->stream_id);
  guint number = tag ? (guint) g_ascii_strtoull (tag + strlen (RESTART_TAG), NULL, 10) : 0;
  gchar *id = g_strdup_printf ("%.*s" RESTART_TAG "%u", (int) MIN (base, 100), route->stream_id, number + 1);
  gboolean sent = gst_pad_send_event (pad, gst_event_new_stream_start (id));
  g_free (id);
  gst_object_unref (pad);
  return sent && route->first;
}

/* How many buffers wait in the queue playsink puts in front of LG's sink, -1 if
 * there is none. It tells LG playing too slowly (buffers wait) from a stream
 * that arrives too slowly (none do). */
static gint16 queue_level (LgRoute *route)
{
  g_mutex_lock (&route_lock);
  GstPad *pad = route->sinkpad ? gst_object_ref (route->sinkpad) : NULL;
  g_mutex_unlock (&route_lock);
  gint16 level = -1;
  for (guint hop = 0; pad && level < 0 && hop < 16; hop++) {
    GstPad *from = gst_pad_get_peer (pad);
    gst_clear_object (&pad);
    while (from && GST_IS_GHOST_PAD (from)) {         /* into a bin */
      GstPad *target = gst_ghost_pad_get_target (GST_GHOST_PAD (from));
      gst_object_unref (from);
      from = target;
    }
    GstObject *parent = from ? gst_object_get_parent (GST_OBJECT (from)) : NULL;
    if (parent && GST_IS_GHOST_PAD (parent)) {        /* out of a bin */
      pad = GST_PAD (gst_object_ref (parent));
    } else if (parent && GST_IS_ELEMENT (parent)) {
      GstElement *element = GST_ELEMENT (parent);
      GstElementFactory *factory = gst_element_get_factory (element);
      if (factory && !strcmp (GST_OBJECT_NAME (factory), "queue")) {
        guint buffers = 0;
        g_object_get (element, "current-level-buffers", &buffers, NULL);
        level = MIN (buffers, G_MAXINT16);
      } else {
        GST_OBJECT_LOCK (element);
        if (element->numsinkpads == 1)
          pad = gst_object_ref (element->sinkpads->data);
        GST_OBJECT_UNLOCK (element);
      }
    }
    if (parent) gst_object_unref (parent);
    if (from) gst_object_unref (from);
  }
  if (pad) gst_object_unref (pad);
  return level;
}

/* LG plays the carrier at its own rate, so the pushes keep that pace. After a
 * resume one TV took four times as long, fell 10 s behind and the receiver
 * played noise: three slow windows in a row mean that, not a stall or a pause,
 * which show up as a single long gap.
 * A renderer restart cured every such start we know the cause of (resume, track
 * switch, replay), so the first slow window with buffers waiting for LG all
 * along asks for one: a C2 played a DTS-HD film four times too slowly from its
 * start, and the same film played after a resume had restarted the renderer. */
static gboolean carrier_slow (LgRoute *route, gsize size, gint64 now)
{
  gboolean playing = sink_playing (route);
  route->played |= playing;
  gint64 gap = now - route->last_push;
  route->last_push = now;
  if (!playing || !route->window_start || gap > 500 * G_TIME_SPAN_MILLISECOND) {
    route->window_start = playing ? now : 0;
    route->window_media = 0;
    route->slow_windows = 0;
    route->queue_low = G_MAXINT16;
    return FALSE;
  }
  gint16 level = queue_level (route);
  route->queue_low = MIN (route->queue_low, level);
  route->window_media += gst_util_uint64_scale (size, GST_SECOND, CARRIER_BYTES_PER_SECOND);
  if (route->window_media < PACE_WINDOW)
    return FALSE;
  guint64 took = (guint64) (now - route->window_start) * GST_USECOND;
  if (took > 3 * route->window_media) {
    route->slow_windows++;
    gchar *lg = lg_output ();
    lgroute_log ("carrier slow: %" G_GUINT64_FORMAT " ms of audio took %" G_GUINT64_FORMAT " ms, sending silence (%s)%s",
        route->window_media / GST_MSECOND, took / GST_MSECOND, route->queue_low > 0 ? "LG is slow"
        : route->queue_low < 0 ? "no queue to tell why" : "the stream came late", lg);
    g_free (lg);
    if (route->queue_low > 0 && !route->pace_restarted)
      route->pace_restarted = restart_wanted (route, "LG plays the carrier too slowly");
  } else {
    route->slow_windows = 0;
  }
  route->window_start = now;
  route->window_media = 0;
  route->queue_low = G_MAXINT16;
  return route->slow_windows >= 3;
}

static GstPadProbeReturn event_probe (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  LgRoute *route = data;
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
  GST_LOG_OBJECT (route->element, "lgroute: event %s (configured=%d unmixed=%d)",
      GST_EVENT_TYPE_NAME (event), route->configured, route->unmixed);
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    const gchar *id = NULL;
    gst_event_parse_stream_start (event, &id);
    if (!id)
      id = "";
    if (!route->configured) {
      g_strlcpy (route->stream_id, id, sizeof route->stream_id);
    } else if (route->stream_id[0] && !g_strcmp0 (route->stream_id, id)) {
      /* LG's sink rebuilds its renderer only when the id changes. */
      GST_INFO_OBJECT (route->element, "lgroute: repeated STREAM_START \"%s\", route kept", id);
    } else {
      /* The sink restarts the renderer (close, open, config), which re-arms its
       * FIRST event and drops our converter setup: redo both for this stream.
       * Carrier data waits for the new caps and a fresh mixer reading. */
      GST_INFO_OBJECT (route->element, "lgroute: stream id \"%s\" -> \"%s\", renderer "
          "will restart, redoing route setup", route->stream_id, id);
      g_strlcpy (route->stream_id, id, sizeof route->stream_id);
      /* Where LG's kernel takes DTS-HD, the PCM carrier would keep the old
       * track's pace, so those TVs stay on native ES. */
      if (route->native_es && !lg_takes_hd ()
          && g_get_monotonic_time () - route->configured_at < G_TIME_SPAN_SECOND)
        leave_native_es (route);
      route->configured = route->first = route->feeding = route->unmixed = FALSE;
      route->next_check = route->mixed_since = 0;
      restart_pace (route);
      /* Sticky caps outlive STREAM_START and identical caps are never sent
       * again, so after a track switch the carrier already on the pad is this
       * stream's caps. The flag must be set before LG's sink reopens. */
      if (route->no_module)
        before_renderer ();
      if (pad_has_carrier (pad)) {
        route->first = TRUE;
        set_pcm (route, TRUE);
      }
      /* The end of the id tells tracks and our own restarts apart. */
      lgroute_log ("new stream \"%.60s\", route setup %s", id + (strlen (id) > 60 ? strlen (id) - 60 : 0),
          route->first ? "redone on the next buffer" : "waits for caps");
    }
    return GST_PAD_PROBE_OK;
  }
  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP) {
    /* Seeks and resumes flush; the next carrier buffer must see LG's current mixer state. */
    GST_INFO_OBJECT (route->element, "lgroute: FLUSH_STOP, mixer state re-read before next carrier");
    route->next_check = 0;
    route->unmixed = FALSE;
    restart_pace (route);
    /* A resume seeks right after the route starts, and then stayed silent or
     * played noise, while seeks later in playback kept working. */
    if (!route->native_es && route->configured
      && (g_get_monotonic_time () - route->configured_at < RESUME_WINDOW (route)
        || (!route->restarts && !route->played))) {
      if (!restart_wanted (route, "seek right after the start (resume)"))
        route_fail (route, "seek right after the start (resume)");
    } else
      lgroute_log ("flush, converter %s %s", route->converter, converter_present (route) ? "present" : "gone");
  }
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    GstCaps *caps = NULL;
    gst_event_parse_caps (event, &caps);
    gboolean is_carrier = caps_match_carrier (caps);
    if (!is_carrier) {
      /* The earlier stream's own caps, queued like its buffers. */
      if (route->waiting)
        return GST_PAD_PROBE_OK;
      route_fail (route, "HD transport replaced by another format");
      g_mutex_lock (&route_lock);
      route->events = 0;   /* this probe removes itself */
      g_mutex_unlock (&route_lock);
      lgroute_disarm (route);
      return GST_PAD_PROBE_REMOVE;
    }
    route->waiting = FALSE;
    if (route->configured) {
      /* Identical caps do not make LG's sink reopen the renderer. */
      GST_INFO_OBJECT (route->element, "lgroute: repeated carrier CAPS, route kept");
      return GST_PAD_PROBE_OK;
    }
    GST_INFO_OBJECT (route->element, "lgroute: carrier CAPS, renderer setup pending");
    if (route->no_module && !route->first)
      before_renderer ();
    route->first = TRUE;
    route->feeding = FALSE;
    restart_pace (route);
    set_pcm (route, TRUE);
  }
  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn buffer_probe (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  LgRoute *route = data;
  (void) pad;
  if (route->failed)
    return GST_PAD_PROBE_DROP;
  /* Not for an earlier track's buffers, nor native ES, where no crash was seen. */
  if (!route->waiting && !route->native_es)
    hold_delay (route);
  if (route->configured && !route->restart_pending && !converter_present (route)
      && !restart_wanted (route, "LG rebuilt its audio path")) {
    route_fail (route, "LG rebuilt its audio path without our setup");
    return GST_PAD_PROBE_DROP;
  }
  if (route->restart_pending) {
    if (!sink_playing (route) || g_get_monotonic_time () < route->restart_after) {
      /* A tester's C5 resumed DTS-HD in Stremio and the restart never came: 100 s
       * of silence until the file closed. A G5 got there 1.6 s after its resume.
       * Only time with buffers arriving counts: a pause stops them. */
      gint64 now = g_get_monotonic_time ();
      if (now - route->pending_push > 500 * G_TIME_SPAN_MILLISECOND)
        route->restart_since = now;
      route->pending_push = now;
      if (now - route->restart_since >= RESTART_WAIT) {
        g_mutex_lock (&route_lock);
        GstElement *sink = route->sink ? gst_object_ref (route->sink) : NULL;
        g_mutex_unlock (&route_lock);
        lgroute_log ("LG's sink did not play within %d s of the restart request (%s, pending %s)",
            (int) (RESTART_WAIT / G_TIME_SPAN_SECOND),
            sink ? gst_element_state_get_name (GST_STATE (sink)) : "gone",
            sink ? gst_element_state_get_name (GST_STATE_PENDING (sink)) : "-");
        if (sink) gst_object_unref (sink);
        route_fail (route, "LG's sink never played for the renderer restart");
        return GST_PAD_PROBE_DROP;
      }
      /* The restart starts LG's renderer at once, so it waits for playback;
       * until then the receiver gets silence, typed PCM like any carrier, or ES
       * as the decoder sends it on native ES. */
      GstBuffer *buffer = gst_buffer_make_writable (GST_PAD_PROBE_INFO_BUFFER (info));
      if (!buffer)
        return GST_PAD_PROBE_DROP;
      GST_PAD_PROBE_INFO_DATA (info) = buffer;
      if (!route->native_es)
        GST_BUFFER_FLAG_UNSET (buffer, ES_FLAG);
      return silence (info);
    }
    if (!restart_renderer (route)) {
      route_fail (route, "LG's renderer did not restart");
      return GST_PAD_PROBE_DROP;
    }
  }
  if (!route->configured) {
    if (!route->first) {
      /* The route arms on the new track's first frame, while the previous
       * track's buffers are still queued in LG's playsink (its aqueue) ahead
       * of our caps: until those arrive, a buffer is the old track's and
       * passes untouched. A tester's G5 logged "armed" and this failure
       * 8-22 ms apart on every switch back to TrueHD and on a DTS track switch. */
      if (route->waiting) {
        if (!route->draining)
          lgroute_log ("earlier stream still draining, passed through");
        route->draining = TRUE;
        return GST_PAD_PROBE_OK;
      }
      /* The decoder disarms at its EOS while LG's playsink queue still feeds
       * the sink the stream's last buffers, and the probe outlives the disarm
       * by a few ms. Those buffers pass, as they do once it is gone: failing
       * on one left a looped clip decoding core for the rest of its replays,
       * at three of five ends on a C2. */
      g_mutex_lock (&route_lock);
      gboolean disarmed = !route->sink;
      g_mutex_unlock (&route_lock);
      if (disarmed)
        return GST_PAD_PROBE_OK;
      route_fail (route, "carrier arrived before renderer caps");
      return GST_PAD_PROBE_DROP;
    }
    route->first = FALSE;
    set_pcm (route, FALSE);
    route->configured = configure_converter (route);
    if (!route->configured) {
      if (!route->no_module || !restart_wanted (route, "LG built no PCM bypass")) {
        route_fail (route, "bypass converter missing, ambiguous, or not configurable");
        return GST_PAD_PROBE_DROP;
      }
      /* About one start in fifty on samuelncui's G6: LG's sink had opened its renderer without
       * the bypass, and set up again it had one. This restart waits like the one for a track
       * switch below and stands in for it. event_probe redoes only a configured route. */
      route->restart_after = g_get_monotonic_time () + RESTART_SETTLE;
      route->draining = route->switched = FALSE;
      route->configured = TRUE;
      return silence (info);
    }
    GST_INFO_OBJECT (route->element, "lgroute: bypass transport verified, first carrier buffer");
    route->configured_at = g_get_monotonic_time ();
    route->played = FALSE;
    carrier_native = route->native_es;
    if (route->native_es)
      lgroute_log ("native ES bypass tail %s of this renderer", route->converter);
    else
      lgroute_log ("configured converter %s%s", route->converter, route->own ? " of this renderer" : "");
    /* After a track switch LG's renderer keeps the old track's pace: a G3 and
     * another tester's TV played every such carrier four times too slowly. Restart it, as
     * after a resume. Native ES needs no restart. */
    if (route->draining || route->switched) {
      route->draining = route->switched = FALSE;
      /* LG has restarted the renderer itself for the new track a moment ago
       * and is still rewiring its output. A tester's TV, with ours following
       * 10-20 ms later, twice hung in the restart with LG's audio driver
       * locked (TV audio gone until a reboot) and once found no converter. */
      if (restart_wanted (route, "track switch"))
        route->restart_after = route->configured_at + RESTART_SETTLE;
    }
    if (!route->native_es) {
      report_pcm (route);
    } else {
      if (route->lease_fd < 0)
        route->lease_fd = app_lease (route->lease);
      if (route->lease_fd < 0) {
        route_fail (route, "earc_route did not take the lease");
        return GST_PAD_PROBE_DROP;
      }
      lgroute_log ("earc_route holds LG's bypass for %s", route->resource);
    }
  } else {
    GstBuffer *buffer = gst_buffer_make_writable (GST_PAD_PROBE_INFO_BUFFER (info));
    if (!buffer)
      return GST_PAD_PROBE_DROP;
    GST_PAD_PROBE_INFO_DATA (info) = buffer;
    if (route->native_es)
      GST_BUFFER_FLAG_SET (buffer, ES_FLAG);
    else
      GST_BUFFER_FLAG_UNSET (buffer, ES_FLAG);
    if (!route->feeding) {
      set_pcm (route, TRUE);
      route->feeding = TRUE;
    }
  }
  gint64 now = g_get_monotonic_time ();
  gboolean due = now >= route->next_check, was_unmixed = route->unmixed;
  /* Read on every buffer: LG can switch eARC back to mixed at any time, and a mixed
   * eARC plays the carrier as noise. It is one cheap ALSA ioctl read. */
  char why[LGROUTE_WHY] = "sound output is not a receiver";
  int receiver = lgroute_control_receiver ();
  int unmixed = receiver ? lgroute_control_unmixed_why (why) : -1;
  /* LG mixes a codec the receiver does not list; with the lease, earc_route keeps
   * LG from setting the mix word again once this clears it. */
  if (unmixed == 0 && route->lease_fd >= 0 && lgroute_control_unmix () == 0)
    unmixed = lgroute_control_unmixed_why (why);
  /* LG's mixer word is what LG asked for, not what the kernel did. A tester's
   * TV log had LG's mixer taking the carrier as 8-channel PCM, its queue full,
   * while the word read unmixed: white noise at the receiver. The kernel's
   * status names the route it took. It counts once this TV has shown its
   * bypass there, so a kernel that words it differently changes nothing. */
  gboolean status_mixed = FALSE;
  if (unmixed > 0 && (due || !route->unmixed)) {
    int bypassing = lg_bypassing ();
    if (bypassing > 0 && access (BYPASS_SEEN, F_OK)) {
      g_file_set_contents (BYPASS_SEEN, "", 0, NULL);
      gchar *lg = lg_output ();
      lgroute_log ("LG's output is Pass-Through, the first this boot%s", lg);
      g_free (lg);
    }
    /* Without earc_route nothing can take the carrier back out of LG's mixer, so
     * it waits for the kernel to say Pass-Through, on the first play too. */
    route->in_mixer = route->no_module ? bypassing <= 0 : bypassing == 0 && !access (BYPASS_SEEN, F_OK);
    status_mixed = bypassing == 0;
  }
  gboolean in_mixer = unmixed > 0 && route->in_mixer, word_on = unmixed == 0;
  /* After a track switch LG keeps the previous track's mixer route; rewriting
   * the output type makes it run _set_output again, where the lease bypasses.
   * On the first play after boot LG's renderer opened while Digital Sound Out
   * read "auto" and kept eARC on PCM, before this TV had shown a bypass: the
   * mixed status alone asks LG again. */
  if ((in_mixer || status_mixed) && route->lease_fd >= 0 && !route->rerouted) {
    route->rerouted = TRUE;
    gchar *lg = lg_output ();
    lgroute_log ("LG has eARC mixed, asking LG to route it again%s", lg);
    g_free (lg);
    lgroute_control_unmix ();
  }
  if (in_mixer)
    unmixed = 0;
  /* The sink takes no buffers while it prerolls or is paused, so that time says
   * nothing about LG's mixer. A G2 read "mixed" on the preroll buffer and gave
   * up on the next one, 1.7 s later, without the second it is meant to wait. */
  if (route->mixed_since && now - route->last_push > 500 * G_TIME_SPAN_MILLISECOND)
    route->mixed_since = 0;
  /* An unavailable reading gets the same second: a tester's TrueHD route failed
   * on one, at the moment LG switched tracks. */
  if (unmixed > 0)
    route->mixed_since = 0;
  else if (!route->mixed_since)
    route->mixed_since = now;
  if (unmixed == 0 && !route->native_es) {
    /* LG's pipeline can re-report the real codec; describe the carrier again. Each label
     * turns the word on for a moment, so once it is off and only LG's kernel has to follow,
     * a TV without earc_route is left alone. */
    if (due && (word_on || !route->no_module))
      report_pcm (route);
    if (!route->no_module && route->lease_fd < 0 && now - route->mixed_since >= LEASE_AFTER) {
      if ((route->lease_fd = app_lease (route->lease)) < 0) {
        route_fail (route, "earc_route did not take the lease");
        return GST_PAD_PROBE_DROP;
      }
      /* The lease gets its own second to unmix eARC. */
      route->mixed_since = now;
      lgroute_log ("LG kept the carrier mixed, earc_route holds LG's bypass for %s", route->resource);
    }
  }
  route->unmixed = unmixed > 0;
  if (route->unmixed != was_unmixed) {
    /* A G6 lost the converter's setting each time LG switched eARC (samuelncui's plugin). */
    if (route->unmixed && route->no_module)
      set_converter (route->converter);
    GST_INFO_OBJECT (route->element, "lgroute: eARC now %s (reading %d)",
        route->unmixed ? "unmixed, carrier passes" : "mixed or unavailable, sending silence", unmixed);
    gchar *lg = lg_output ();
    if (unmixed < 0)
      lgroute_log ("eARC Pass Through unavailable (%s), sending silence%s", why, lg);
    else
      lgroute_log ("eARC %s%s", route->unmixed ? "unmixed, carrier passes" : in_mixer
          ? "unmixed but LG's mixer has the carrier, sending silence" : "mixed, sending silence", lg);
    g_free (lg);
  }
  /* LG's policy rewrites can mix briefly; only a lasting mix means TV sound overlays the carrier. */
  if (route->mixed_since && (now - route->mixed_since >= NO_MODULE_WAIT
      || now - mixed_from (route, word_on, receiver == LGROUTE_READS_AUTO, now) >= G_TIME_SPAN_SECOND)) {
    /* A tester's TV kept a switched track in LG's mixer like this. With earc_route, asking LG
     * to route it again (above) moves it; without, LG connects a new renderer anew. */
    if (in_mixer && route->no_module && restart_wanted (route, "LG keeps the carrier in its mixer"))
      return silence (info);
    if (unmixed < 0)
      g_snprintf (route->unavailable, sizeof route->unavailable, "eARC Pass Through unavailable (%s)", why);
    route_fail (route, unmixed < 0 ? route->unavailable
        : in_mixer ? "LG keeps the carrier in its mixer" : "LG keeps eARC mixing on");
    return GST_PAD_PROBE_DROP;
  }
  if (carrier_slow (route, gst_buffer_get_size (GST_PAD_PROBE_INFO_BUFFER (info)), now)) {
    route_fail (route, "LG plays the carrier too slowly");
    return GST_PAD_PROBE_DROP;
  }
  if (due)
    route->next_check = now + 250 * G_TIME_SPAN_MILLISECOND;
  /* Mixed eARC would play the carrier as noise, and so does a carrier LG plays
   * at the wrong speed (a tester heard seconds of it before the third slow
   * window): send silence until LG unmixes and the pace is back. */
  return route->unmixed && !route->slow_windows ? GST_PAD_PROBE_OK : silence (info);
}

/* The factories of the sinks under top, for the route log. */
static gchar *sink_names (GstObject *top)
{
  GString *names = g_string_new (NULL);
  GstIterator *iterator = GST_IS_BIN (top) ? gst_bin_iterate_recurse (GST_BIN (top)) : NULL;
  GValue value = G_VALUE_INIT;
  GstIteratorResult result;
  while (iterator && (result = gst_iterator_next (iterator, &value)) != GST_ITERATOR_DONE
      && result != GST_ITERATOR_ERROR) {
    if (result == GST_ITERATOR_RESYNC) {
      gst_iterator_resync (iterator);
      g_string_truncate (names, 0);
      continue;
    }
    GstElement *element = g_value_get_object (&value);
    GstElementFactory *factory = gst_element_get_factory (element);
    if (!GST_IS_BIN (element) && GST_OBJECT_FLAG_IS_SET (element, GST_ELEMENT_FLAG_SINK))
      g_string_append_printf (names, " %s", factory ? GST_OBJECT_NAME (factory) : "?");
    g_value_reset (&value);
  }
  g_value_unset (&value);
  if (iterator) gst_iterator_free (iterator);
  return g_string_free (names, FALSE);
}

void lgroute_init (LgRoute *route, GstElement *element)
{
  static gsize category;
  if (g_once_init_enter (&category)) {
    GST_DEBUG_CATEGORY_INIT (lgroute_debug, "dtsdec-lgroute", 0, "LG eARC HD transport");
    g_once_init_leave (&category, 1);
  }
  luna_call_start ();
  memset (route, 0, sizeof *route);
  route->element = element;
  route->lease_fd = -1;
  route->native_es = !access (LGROUTE_RUN "/native-es", F_OK);
}

/* The first verified LG sink under top; count the verified ones, total every audiosink. */
static GstElement *find_sink (GstObject *top, unsigned *count, unsigned *total)
{
  GstElement *sink = NULL;
  *count = *total = 0;
  if (!GST_IS_BIN (top))
    return NULL;
  GstIterator *iterator = gst_bin_iterate_all_by_element_factory_name (GST_BIN (top), "audiosink");
  GValue value = G_VALUE_INIT;
  for (GstIteratorResult result; (result = gst_iterator_next (iterator, &value)) != GST_ITERATOR_DONE
      && result != GST_ITERATOR_ERROR;) {
    if (result == GST_ITERATOR_RESYNC) {
      gst_iterator_resync (iterator);
      gst_clear_object (&sink);
      *count = *total = 0;
      continue;
    }
    GstElement *element = g_value_get_object (&value);
    ++*total;
    if (verified_sink (element) && !(*count)++)
      sink = gst_object_ref (element);
    g_value_reset (&value);
  }
  g_value_unset (&value);
  gst_iterator_free (iterator);
  return sink;
}

/* TRUE once an LG audio sink under top has caps: the pipeline has played a
 * track, so this first frame is a track switch and not the start of a file. */
static gboolean sink_has_caps (GstObject *top)
{
  gboolean has = FALSE;
  if (!GST_IS_BIN (top))
    return FALSE;
  GstIterator *iterator = gst_bin_iterate_all_by_element_factory_name (GST_BIN (top), "audiosink");
  GValue value = G_VALUE_INIT;
  for (GstIteratorResult result; !has && (result = gst_iterator_next (iterator, &value)) != GST_ITERATOR_DONE
      && result != GST_ITERATOR_ERROR;) {
    if (result == GST_ITERATOR_RESYNC) {
      gst_iterator_resync (iterator);
      continue;
    }
    GstPad *pad = gst_element_get_static_pad (g_value_get_object (&value), "sink");
    has = pad && gst_pad_has_current_caps (pad);
    if (pad) gst_object_unref (pad);
    g_value_reset (&value);
  }
  g_value_unset (&value);
  gst_iterator_free (iterator);
  return has;
}

/* A tester's TrueHD to DTS switch read eARC unavailable once, and the DTS track
 * stayed core only and silent; the end-of-session report read it healthy. LG
 * rewires its eARC output at a track switch while the earlier track drains, so
 * there it is read again for up to 500 ms. A first play does not wait. */
static int earc_after_switch (LgRoute *route, char why[LGROUTE_WHY])
{
  GstObject *top = gst_object_ref (route->element), *parent;
  while ((parent = gst_object_get_parent (top))) {
    gst_object_unref (top);
    top = parent;
  }
  gboolean switching = GST_IS_ELEMENT (top) && GST_STATE_TARGET (top) >= GST_STATE_PAUSED
      && sink_has_caps (top);
  gst_object_unref (top);
  if (!switching)
    return -1;
  gchar first[LGROUTE_WHY];
  g_strlcpy (first, why, sizeof first);
  GstPad *input = gst_element_get_static_pad (route->element, "sink");
  gint64 start = g_get_monotonic_time (), deadline = start + 500 * G_TIME_SPAN_MILLISECOND, now;
  int unmixed = -1;
  while (unmixed < 0 && (now = g_get_monotonic_time ()) < deadline
      && !(input && GST_PAD_IS_FLUSHING (input))) {
    g_usleep (MIN (50 * G_TIME_SPAN_MILLISECOND, deadline - now));
    unmixed = lgroute_control_unmixed_why (why);
  }
  gst_clear_object (&input);
  gchar *then = unmixed < 0 ? g_strdup_printf ("unavailable (%s)", why) : g_strdup (unmixed ? "unmixed" : "mixed");
  lgroute_log ("track switch: eARC Pass Through unavailable (%s), read again for %" G_GINT64_FORMAT " ms: %s",
      first, (g_get_monotonic_time () - start) / G_TIME_SPAN_MILLISECOND, then);
  g_free (then);
  return unmixed;
}

/* Why lgroute_control_receiver() says no. A G5 tester with Full DTS-HD off was
 * told the sound output was wrong. */
static const gchar *not_receiver_why (void)
{
  gchar mode[64];
  if (access (LGROUTE_PT, F_OK))
    return "Send DTS to a receiver is off";
  if (access (LGROUTE_HD, F_OK))
    return "Full DTS-HD / TrueHD is off";
  return lgroute_sound_output (mode) ? "Digital Sound Out is not on Pass Through"
      : "sound output is not ARC/eARC";
}

/* A replay re-arms on a pad that already holds the carrier caps and may not
 * resend them. After the end, LG's sink sent its start event only for the
 * second buffer, once the flag was back on, and set its bypass up for plain
 * 8-channel PCM: a C5 on webOS 26 then played every replayed carrier three
 * times too slowly, noise at the receiver. A renderer restart makes that event
 * the carrier's again, as on the first play. Native ES restarts here too: LG
 * kept the renderer over the end, and the app's looped TrueHD test then ran
 * seven times too slowly from its second play on, on a C2 and a C3 (#147, #150). */
static void arm_on_carrier (LgRoute *route, GstPad *pad)
{
  route->first = TRUE;
  route->feeding = route->waiting = FALSE;
  set_pcm (route, TRUE);
  if (!route->replay)
    return;
  GstEvent *start = gst_pad_get_sticky_event (pad, GST_EVENT_STREAM_START, 0);
  const gchar *id = NULL;
  if (start)
    gst_event_parse_stream_start (start, &id);
  g_strlcpy (route->stream_id, id ? id : "", sizeof route->stream_id);
  if (start)
    gst_event_unref (start);
  restart_wanted (route, "replay after the end");
}

/* Until our caps reach the sink, what arrives there is the earlier stream's.
 * Other caps on it mean a track switch even if none of that stream's buffers
 * follow: a player that changes track before playback starts leaves none. */
static void wait_for_carrier (LgRoute *route, GstPad *pad)
{
  route->waiting = TRUE;
  route->switched = gst_pad_has_current_caps (pad) && !pad_has_carrier (pad);
}

gboolean lgroute_arm (LgRoute *route)
{
  char why[LGROUTE_WHY];
  g_mutex_lock (&route_lock);
  gboolean armed = route->sink != NULL;
  g_mutex_unlock (&route_lock);
  if (armed)
    return !route->failed;
  if (route->failed) {
    lgroute_log ("not armed: gave up earlier on this track (%s)", route->reason ? route->reason : "?");
    return FALSE;
  }
  int receiver = lgroute_control_receiver ();
  if (!receiver) {
    lgroute_log ("not armed: %s", not_receiver_why ());
    return FALSE;
  }
  gboolean module = !access (LGROUTE_LEASE, W_OK);
  if (!module && access (LGROUTE_NO_MODULE, F_OK)) {
    lgroute_log ("not armed: earc_route is not loaded");
    return FALSE;
  }
  if (lgroute_control_unmixed_why (why) < 0 && earc_after_switch (route, why) < 0) {
    lgroute_log ("not armed: eARC Pass Through unavailable (%s)", why);
    return FALSE;
  }
  GstElement *sink = NULL;
  GstObject *top = gst_object_ref (route->element), *parent;
  while ((parent = gst_object_get_parent (top))) {
    gst_object_unref (top);
    top = parent;
  }
  unsigned count = 0, total = 0;
  /* A first frame can arrive before LG's playsink has built its audio chain: a
   * tester's DTS:X opened as core DTS ("0 audiosink elements; playbin3-2 is
   * READY, going PAUSED"), and on a G5 the sink came 100-300 ms later. Only
   * while the pipeline starts or runs: in one going to NULL the sink is gone
   * for good, and a tester's log had this wait hold a closing file for 1.75 s. */
  gint64 deadline = g_get_monotonic_time () + LGROUTE_SINK_WAIT;
  GstPad *input = gst_element_get_static_pad (route->element, "sink");
  gboolean starting = GST_IS_ELEMENT (top) && GST_STATE_TARGET (top) >= GST_STATE_PAUSED;
  while (!(sink = find_sink (top, &count, &total)) && !total && starting
      && g_get_monotonic_time () < deadline && !(input && GST_PAD_IS_FLUSHING (input)))
    g_usleep (50 * G_TIME_SPAN_MILLISECOND);
  gst_clear_object (&input);
  if (count != 1 || !sink) {
    route->reason = "no unique verified LG sink in pipeline";
    /* Testers' opens logged 0 verified sinks, once in a pipeline that armed on
     * a later track. What decides the fix: LG's sink present but not the
     * verified build, no audio sink yet (and the pipeline starting, playing or
     * stopping), or another sink in its place. */
    gchar *sinks = sink_names (top);
    lgroute_log ("not armed: %u verified LG sinks in the pipeline (%u audiosink elements; %s is %s, going %s; sinks:%s)",
        count, total, GST_OBJECT_NAME (top),
        GST_IS_ELEMENT (top) ? gst_element_state_get_name (GST_STATE (top)) : "?",
        GST_IS_ELEMENT (top) ? gst_element_state_get_name (GST_STATE_PENDING (top)) : "?",
        sinks[0] ? sinks : " none");
    g_free (sinks);
    gst_object_unref (top);
    gst_clear_object (&sink);
    return FALSE;
  }
  gst_object_unref (top);
  GstPad *pad = gst_element_get_static_pad (sink, "sink");
  if (!pad) { gst_object_unref (sink); return FALSE; }
  gchar resource[sizeof route->resource] = "";
  GObjectClass *klass = G_OBJECT_GET_CLASS (sink);
  if (g_object_class_find_property (klass, "index") && g_object_class_find_property (klass, "mixer")) {
    guint index = 0;
    gboolean mixer = FALSE;
    g_object_get (sink, "index", &index, "mixer", &mixer, NULL);
    g_snprintf (resource, sizeof resource, "%s%u", mixer ? "AMIXER" : "ADEC", index);
    route->lease = !mixer && index <= 1 ? (gint) index + 1 : 0;
  }
  if (!route->lease) {
    lgroute_log ("not armed: %s has no earc_route lease", resource[0] ? resource : "LG's sink");
    gst_object_unref (pad);
    gst_object_unref (sink);
    return FALSE;
  }
  route->no_module = !module;
  /* LG connects its ES bypass only for its own decoders, or with earc_route's lease. */
  if (route->no_module)
    route->native_es = FALSE;
  else
    route->native_es |= switch_native_es (pad);
  /* The probes run at once on sticky events, so the route is published first. */
  wait_for_carrier (route, pad);
  g_mutex_lock (&route_lock);
  route->sink = sink;
  route->sinkpad = pad;
  g_strlcpy (route->resource, resource, sizeof route->resource);
  g_mutex_unlock (&route_lock);
  gulong events = gst_pad_add_probe (pad, EVENT_PROBE_MASK, event_probe, route, NULL);
  gulong buffers = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, buffer_probe, route, NULL);
  g_mutex_lock (&route_lock);
  route->events = events;
  route->buffers = buffers;
  g_mutex_unlock (&route_lock);
  if (pad_has_carrier (pad))
    arm_on_carrier (route, pad);
  route->replay = FALSE;
  /* What LG's renderer is set up for when a track switch arms the route. */
  GstCaps *playing = gst_pad_get_current_caps (pad);
  gchar *was = playing && !route->first ? gst_caps_to_string (playing) : NULL;
  lgroute_log ("armed on %s%s%s%s%.200s", resource[0] ? resource : "LG sink",
      route->no_module ? " without earc_route" : "",
      receiver == LGROUTE_READS_AUTO ? ", Digital Sound Out reads Auto" : "",
      was ? ", sink has " : "", was ? was : "");
  g_free (was);
  if (playing) gst_caps_unref (playing);
  return TRUE;
}

/* Callable from several threads at once (the sink's and the decoder's streaming
 * threads, an old decoder's teardown): the first caller takes everything, so
 * the probes are removed and the lease released exactly once. */
void lgroute_disarm (LgRoute *route)
{
  g_mutex_lock (&route_lock);
  GstElement *sink = route->sink;
  GstPad *pad = route->sinkpad;
  gulong events = route->events, buffers = route->buffers;
  LgSession *session = route->session;
  gchar resource[sizeof route->resource];
  g_strlcpy (resource, route->resource, sizeof resource);
  if (sink)
    release_delay (route, sink);
  route->sink = NULL;
  route->sinkpad = NULL;
  route->events = route->buffers = 0;
  route->session = NULL;
  route->mixed_since = 0;
  route->first = route->feeding = route->configured = route->unmixed = FALSE;
  route->restart_pending = route->waiting = route->draining = route->in_mixer = route->rerouted = FALSE;
  route->restarts = 0;
  route->pace_restarted = route->switched = FALSE;
  int lease_fd = route->lease_fd;
  route->lease_fd = -1;
  route->lease = 0;
  route->restart_after = 0;
  route->stream_id[0] = 0;
  route->resource[0] = 0;
  restart_pace (route);
  g_mutex_unlock (&route_lock);
  if (lease_fd >= 0)
    close (lease_fd);
  /* Queued behind any report for this pipeline; it reads LG's codec from the session. */
  if (session)
    queue_request (session, resource, TRUE);
  if (sink)
    lgroute_log ("disarmed");
  if (pad) {
    if (events) gst_pad_remove_probe (pad, events);
    if (buffers) gst_pad_remove_probe (pad, buffers);
  }
  if (sink && !LGROUTE_MULTI_TAKEN (sink))
    g_object_set (sink, "pcm-multi-ch", FALSE, NULL);
  gst_clear_object (&pad);
  gst_clear_object (&sink);
}
