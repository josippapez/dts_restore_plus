/* Kernel 4.4 (webOS 6): lgroute.h's API, and the sink lookup gstdtsddp.c arms on.
 *
 * The 8-channel PCM carrier (pcm-multi-ch under an earc_route lease) is withdrawn: on a C1
 * it was silent and crashed audio DSP0. dtsdec never arms here, so it passes the DTS core
 * through or decodes.
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#define _GNU_SOURCE
#include "lgroute-4.4.h"
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define SINK_PLUGIN "/usr/lib/gstreamer-1.0/libgstlxaudiosink.so"
#ifndef LGROUTE_SINK_WAIT
#define LGROUTE_SINK_WAIT (2 * G_TIME_SPAN_SECOND)
#endif
#define ROUTE_LOG LGROUTE_RUN "/lgroute.log"

/* ponytail: the log duplicates lgroute.c's; sharing it shifts __LINE__ in the
 * shipped webOS 25 binary, so merge it with its next on-TV rebuild. */
void lgroute_log (const gchar *format, ...)
{
  FILE *log = fopen (ROUTE_LOG, "a");
  if (log && fseek (log, 0, SEEK_END) == 0 && ftell (log) > 65536)
    log = freopen (ROUTE_LOG, "w", log);
  if (!log)
    return;
  GDateTime *now = g_date_time_new_now_local ();
  /* Not "%T.%f": %f is GLib 2.66, and the C1's older GLib returned NULL, logging "(null)". */
  gchar *when = g_date_time_format (now, "%T");
  fprintf (log, "%s.%03d ", when, g_date_time_get_microsecond (now) / 1000);
  g_date_time_unref (now);
  va_list args;
  va_start (args, format);
  vfprintf (log, format, args);
  va_end (args);
  fputc ('\n', log);
  g_free (when);
  fclose (log);
}

/* A CX's sink has no pcm-multi-ch, so its PCM bypass cannot be on. */
void lgroute_sink_state (GstElement *sink, guint *index, gboolean *mixer, gboolean *pcm)
{
  *pcm = FALSE;
  g_object_get (sink, "index", index, "mixer", mixer, NULL);
  if (g_object_class_find_property (G_OBJECT_GET_CLASS (sink), "pcm-multi-ch"))
    g_object_get (sink, "pcm-multi-ch", pcm, NULL);
}

/* The boot script hashes SINK_PLUGIN once and writes LGROUTE_SINK_OK on a match. */
static gboolean verified_sink (GstElement *sink)
{
  GstElementFactory *factory = gst_element_get_factory (sink);
  GObjectClass *klass = G_OBJECT_GET_CLASS (sink);
  GstPlugin *plugin;
  gboolean ok;
  if (!factory || strcmp (GST_OBJECT_NAME (factory), "audiosink")
      || !g_object_class_find_property (klass, "index") || !g_object_class_find_property (klass, "mixer"))
    return FALSE;
  plugin = gst_plugin_feature_get_plugin (GST_PLUGIN_FEATURE (factory));
  if (!plugin)
    return FALSE;
  ok = !g_strcmp0 (gst_plugin_get_filename (plugin), SINK_PLUGIN) && access (LGROUTE_SINK_OK, F_OK) == 0;
  gst_object_unref (plugin);
  return ok;
}

GstCaps *lgroute_carrier_caps (void)
{
  return gst_caps_new_simple ("audio/x-raw", "format", G_TYPE_STRING, "S16LE",
      "layout", G_TYPE_STRING, "interleaved", "rate", G_TYPE_INT, 192000,
      "channels", G_TYPE_INT, 8, "channel-mask", GST_TYPE_BITMASK, (guint64) 0xc3f, NULL);
}

/* The first verified LG sink under top; count the verified ones, total every audiosink.
 * The hash in sink-ok pins its index and mixer properties. */
static GstElement *find_sink (GstObject *top, unsigned *count, unsigned *total)
{
  GstElement *sink = NULL;
  *count = *total = 0;
  if (!GST_IS_BIN (top))
    return NULL;
  /* gst_bin_iterate_all_by_element_factory_name is 1.18; webOS 6 has 1.16. */
  GstIterator *it = gst_bin_iterate_recurse (GST_BIN (top));
  GValue value = G_VALUE_INIT;
  for (GstIteratorResult r; (r = gst_iterator_next (it, &value)) != GST_ITERATOR_DONE && r != GST_ITERATOR_ERROR;) {
    if (r == GST_ITERATOR_RESYNC) {
      gst_iterator_resync (it);
      g_clear_object (&sink);
      *count = *total = 0;
      continue;
    }
    GstElement *candidate = g_value_get_object (&value);
    GstElementFactory *factory = gst_element_get_factory (candidate);
    if (factory && !strcmp (GST_OBJECT_NAME (factory), "audiosink"))
      ++*total;
    if (verified_sink (candidate) && !(*count)++)
      sink = gst_object_ref (candidate);
    g_value_reset (&value);
  }
  g_value_unset (&value);
  gst_iterator_free (it);
  return sink;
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

GstElement *lgroute_sink (GstElement *element)
{
  GstObject *top = gst_object_ref (GST_OBJECT (element)), *parent;
  while ((parent = gst_object_get_parent (top))) {
    gst_object_unref (top);
    top = parent;
  }
  /* A C1 tester's DTS-HD MA plays mostly went out as core DTS with no LG sink found.
   * As on webOS 25 (a G5's sink came 100-300 ms after the first frame), wait for an
   * audiosink while the pipeline starts or runs, never while it closes. */
  unsigned count = 0, total = 0;
  gint64 deadline = g_get_monotonic_time () + LGROUTE_SINK_WAIT;
  GstPad *input = gst_element_get_static_pad (element, "sink");
  gboolean starting = GST_IS_ELEMENT (top) && GST_STATE_TARGET (top) >= GST_STATE_PAUSED;
  GstElement *sink;
  while (!(sink = find_sink (top, &count, &total)) && !total && starting
      && g_get_monotonic_time () < deadline && !(input && GST_PAD_IS_FLUSHING (input)))
    g_usleep (50 * G_TIME_SPAN_MILLISECOND);
  if (input)
    gst_object_unref (input);
  if (count != 1 || !sink) {
    gchar *sinks = sink_names (top);
    lgroute_log ("ddp: not armed: %u verified LG sinks in the pipeline (%u audiosink elements; %s is %s, going %s; sinks:%s)",
        count, total, GST_OBJECT_NAME (top),
        GST_IS_ELEMENT (top) ? gst_element_state_get_name (GST_STATE (top)) : "?",
        GST_IS_ELEMENT (top) ? gst_element_state_get_name (GST_STATE_PENDING (top)) : "?",
        sinks[0] ? sinks : " none");
    g_free (sinks);
    g_clear_object (&sink);
  }
  gst_object_unref (top);
  return sink;
}

void lgroute_init (LgRoute *route, GstElement *element)
{
  memset (route, 0, sizeof *route);
  route->element = element;
  route->lease_fd = -1;
}

gboolean lgroute_arm (LgRoute *route)
{
  /* truehdmat asks again for every frame. */
  if (!route->failed)
    lgroute_log ("not armed: PCM route withdrawn");
  route->failed = TRUE;
  route->reason = "PCM route withdrawn";
  return FALSE;
}

void lgroute_disarm (LgRoute *route)
{
  (void) route;
}
