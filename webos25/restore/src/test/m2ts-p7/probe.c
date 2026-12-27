/* probe <coreelements> <demux plugin> <input> <output-dir> <dolby-vision-support> [seek ms]...
 * Demuxes a file and writes the buffers of every pad to <output-dir>/<pad>, each after a line
 * "<PTS> <DTS> <size>". The seeks are done one after the other, each once data has come. */
#include <gst/gst.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static GMutex lock;
static GCond arrived;
static guint buffers;           /* since the last seek */

static GstPadProbeReturn
answer (GstPad * pad, GstPadProbeInfo * info, gpointer supported)
{
  GstStructure *s =
      gst_query_writable_structure (GST_PAD_PROBE_INFO_QUERY (info));

  (void) pad;
  if (!s || !gst_structure_has_name (s, "smart-properties"))
    return GST_PAD_PROBE_OK;
  gst_structure_set (s, "dolby-vision-support", G_TYPE_BOOLEAN,
      supported != NULL, NULL);
  return GST_PAD_PROBE_HANDLED;
}

static GstPadProbeReturn
record (GstPad * pad, GstPadProbeInfo * info, gpointer file)
{
  (void) pad;
  if (info->type & GST_PAD_PROBE_TYPE_BUFFER) {
    GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER (info);
    GstMapInfo map;

    if (!gst_buffer_map (buffer, &map, GST_MAP_READ))
      abort ();
    fprintf (file, "%" G_GINT64_FORMAT " %" G_GINT64_FORMAT " %zu\n",
        (gint64) GST_BUFFER_PTS (buffer), (gint64) GST_BUFFER_DTS (buffer),
        map.size);
    fwrite (map.data, 1, map.size, file);
    gst_buffer_unmap (buffer, &map);
    g_mutex_lock (&lock);
    buffers++;
    g_cond_signal (&arrived);
    g_mutex_unlock (&lock);
  } else if (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) ==
      GST_EVENT_FLUSH_STOP) {
    rewind (file);
    if (ftruncate (fileno (file), 0))
      abort ();
  } else if (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) == GST_EVENT_EOS) {
    fflush (file);
  }
  return GST_PAD_PROBE_OK;
}

static void
pad_added (GstElement * demux, GstPad * pad, gpointer directory)
{
  GstObject *pipeline = gst_object_get_parent (GST_OBJECT (demux));
  GstElement *sink = gst_element_factory_make ("fakesink", NULL);
  GstPad *sink_pad = gst_element_get_static_pad (sink, "sink");
  GstCaps *caps = gst_pad_get_current_caps (pad);
  gchar *text = gst_caps_to_string (caps);
  gchar *name = g_build_filename (directory, GST_PAD_NAME (pad), NULL);
  FILE *file = fopen (name, "w");

  if (!file)
    abort ();
  g_print ("PAD\t%s\t%s\n", GST_PAD_NAME (pad), text);
  /* Pace the short MP4 seek fixture so it cannot reach EOS before the seek. */
  g_object_set (sink, "sync", g_getenv ("P7_PROBE_MP4") != NULL,
      "async", FALSE, NULL);
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER |
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH,
      record, file, (GDestroyNotify) (GCallback) fclose);
  gst_bin_add (GST_BIN (pipeline), sink);
  if (gst_pad_link (pad, sink_pad) != GST_PAD_LINK_OK ||
      !gst_element_sync_state_with_parent (sink))
    abort ();
  g_free (name);
  g_free (text);
  gst_caps_unref (caps);
  gst_object_unref (sink_pad);
  gst_object_unref (pipeline);
}

static void
wait_for_data (void)
{
  gint64 end = g_get_monotonic_time () + 10 * G_TIME_SPAN_SECOND;

  g_mutex_lock (&lock);
  while (buffers < 40)
    if (!g_cond_wait_until (&arrived, &lock, end))
      break;
  buffers = 0;
  g_mutex_unlock (&lock);
}

int
main (int argc, char **argv)
{
  GstElement *pipeline, *source, *demux;
  GstPad *pad;
  GstBus *bus;
  GstMessage *message;
  gboolean ok;
  int i;

  gst_init (NULL, NULL);
  for (i = 1; i <= 2; i++) {
    GError *error = NULL;
    GstPlugin *plugin = gst_plugin_load_file (argv[i], &error);

    if (!plugin)
      g_error ("%s", error->message);
    gst_object_unref (plugin);
  }
  pipeline = gst_pipeline_new (NULL);
  source = gst_element_factory_make ("filesrc", NULL);
  demux = gst_element_factory_make (g_getenv ("P7_PROBE_MP4") ?
      "qtdemux" : "tsdemux", NULL);
  g_object_set (source, "location", argv[3], NULL);
  gst_bin_add_many (GST_BIN (pipeline), source, demux, NULL);
  pad = gst_element_get_static_pad (source, "src");
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_QUERY_UPSTREAM, answer,
      atoi (argv[5]) ? pipeline : NULL, NULL);
  gst_object_unref (pad);
  g_signal_connect (demux, "pad-added", G_CALLBACK (pad_added), argv[4]);
  if (!gst_element_link (source, demux))
    return 1;
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  for (i = 6; i < argc; i++) {
    wait_for_data ();
    if (!gst_element_seek_simple (pipeline, GST_FORMAT_TIME,
            GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_KEY_UNIT,
            atoi (argv[i]) * GST_MSECOND))
      g_error ("the seek failed");
  }
  bus = gst_element_get_bus (pipeline);
  message = gst_bus_timed_pop_filtered (bus, 20 * GST_SECOND,
      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  ok = message && GST_MESSAGE_TYPE (message) == GST_MESSAGE_EOS;
  if (message && !ok) {
    GError *error;
    gchar *debug;

    gst_message_parse_error (message, &error, &debug);
    g_printerr ("%s\n%s\n", error->message, debug);
    g_error_free (error);
    g_free (debug);
  }
  gst_clear_message (&message);
  gst_object_unref (bus);
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_object_unref (pipeline);
  gst_deinit ();
  return !ok;
}
