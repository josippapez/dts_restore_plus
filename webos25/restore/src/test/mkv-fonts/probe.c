/* Stream FILE through matroskademux: "track PAD", "buffer PAD PTS_NS" and "flush PAD" lines, then "end" or "error". */
#include <gst/gst.h>
#include <stdio.h>
#include <string.h>

static GstElement *pipeline;

static GstPadProbeReturn
seen (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  if (info->type & GST_PAD_PROBE_TYPE_BUFFER)
    printf ("buffer %s %" G_GUINT64_FORMAT "\n", GST_PAD_NAME (pad),
        GST_BUFFER_PTS (GST_PAD_PROBE_INFO_BUFFER (info)));
  else
    printf ("flush %s\n", GST_PAD_NAME (pad));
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
  gst_pad_link (pad, sinkpad);
  gst_object_unref (sinkpad);
  printf ("track %s\n", GST_PAD_NAME (pad));
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_FLUSH, seen, NULL,
      NULL);
}

int
main (int argc, char **argv)
{
  GstElement *src, *queue, *demux;
  GstMessage *end;
  GError *error = NULL;
  gchar *why = NULL;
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
  queue = gst_element_factory_make ("queue", NULL);     /* makes it a stream, as over HTTP */
  demux = gst_element_factory_make ("matroskademux", NULL);
  g_object_set (src, "location", argv[1], NULL);
  gst_bin_add_many (GST_BIN (pipeline), src, queue, demux, NULL);
  gst_element_link_many (src, queue, demux, NULL);
  g_signal_connect (demux, "pad-added", G_CALLBACK (pad_added), NULL);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  end = gst_bus_timed_pop_filtered (GST_ELEMENT_BUS (pipeline), 60 * GST_SECOND,
      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  if (end && GST_MESSAGE_TYPE (end) == GST_MESSAGE_ERROR) {
    gst_message_parse_error (end, &error, &why);
    printf ("error %s\n", why && strrchr (why, '\n') ? strrchr (why, '\n') + 1 : error->message);
  } else {
    puts (end ? "end" : "error no end after 60 s");
  }
  gst_element_set_state (pipeline, GST_STATE_NULL);
  return 0;
}
