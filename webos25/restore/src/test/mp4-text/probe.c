/* Play FILE through qtdemux: "text PTS_NS HEX" for each subtitle, then "end" or "error". */
#include <gst/gst.h>
#include <stdio.h>
#include <string.h>

static GstElement *pipeline;

static GstPadProbeReturn
seen (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  GstBuffer *buf = GST_PAD_PROBE_INFO_BUFFER (info);
  GstMapInfo map;
  gsize i;

  gst_buffer_map (buf, &map, GST_MAP_READ);
  printf ("text %" G_GUINT64_FORMAT " ", GST_BUFFER_PTS (buf));
  for (i = 0; i < map.size; i++)
    printf ("%02x", map.data[i]);
  puts ("");
  gst_buffer_unmap (buf, &map);
  return GST_PAD_PROBE_OK;
}

static void
pad_added (GstElement * demux, GstPad * pad, gpointer data)
{
  GstElement *sink = gst_element_factory_make ("fakesink", NULL);
  GstPad *sinkpad = gst_element_get_static_pad (sink, "sink");

  g_object_set (sink, "sync", FALSE, "async", FALSE, NULL);
  gst_bin_add (GST_BIN (pipeline), sink);
  gst_element_sync_state_with_parent (sink);
  if (g_str_has_prefix (GST_PAD_NAME (pad), "subtitle"))
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, seen, NULL, NULL);
  gst_pad_link (pad, sinkpad);
  gst_object_unref (sinkpad);
}

int
main (int argc, char **argv)
{
  GstElement *src, *demux;
  GstMessage *end;
  GError *error = NULL;
  int i;

  gst_init (&argc, &argv);
  for (i = 2; i < argc; i++) {
    if (!gst_plugin_load_file (argv[i], &error)) {
      fprintf (stderr, "%s\n", error->message);
      return 1;
    }
  }
  pipeline = gst_pipeline_new (NULL);
  src = gst_element_factory_make ("filesrc", NULL);
  demux = gst_element_factory_make ("qtdemux", NULL);
  g_object_set (src, "location", argv[1], NULL);
  gst_bin_add_many (GST_BIN (pipeline), src, demux, NULL);
  gst_element_link (src, demux);
  g_signal_connect (demux, "pad-added", G_CALLBACK (pad_added), NULL);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  end = gst_bus_timed_pop_filtered (GST_ELEMENT_BUS (pipeline), 60 * GST_SECOND,
      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  puts (end && GST_MESSAGE_TYPE (end) == GST_MESSAGE_EOS ? "end" : "error");
  gst_element_set_state (pipeline, GST_STATE_NULL);
  return 0;
}
