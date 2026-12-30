/* Play FILE through matroskademux and ac3parse, twice: "caps PAD NAME" and "buffer PAD SIZE PTS_NS"
 * lines. The second time follows a stop, as when the player starts a film again, and a seek. */
#include <gst/gst.h>
#include <stdio.h>

static GstElement *pipeline;

static GstPadProbeReturn
seen (GstPad * pad, GstPadProbeInfo * info, gpointer name)
{
  if (info->type & GST_PAD_PROBE_TYPE_BUFFER) {
    GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER (info);
    printf ("buffer %s %u %" G_GUINT64_FORMAT "\n", (gchar *) name,
        (guint) gst_buffer_get_size (buffer), GST_BUFFER_PTS (buffer));
  } else if (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) == GST_EVENT_CAPS) {
    GstCaps *caps;
    gchar *text;
    gst_event_parse_caps (GST_PAD_PROBE_INFO_EVENT (info), &caps);
    text = gst_caps_to_string (caps);
    printf ("caps %s %s\n", (gchar *) name, text);
    g_free (text);
  }
  return GST_PAD_PROBE_OK;
}

static void
pad_added (GstElement * demux, GstPad * pad, gpointer data)
{
  GstElement *parse = gst_element_factory_make ("ac3parse", NULL);
  GstElement *sink = gst_element_factory_make ("fakesink", NULL);
  GstPad *sinkpad = gst_element_get_static_pad (parse, "sink");
  GstPad *srcpad = gst_element_get_static_pad (parse, "src");

  g_object_set (sink, "sync", FALSE, "async", FALSE, NULL);
  gst_bin_add_many (GST_BIN (pipeline), parse, sink, NULL);
  gst_element_link (parse, sink);
  gst_pad_add_probe (srcpad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM,
      seen, g_strdup (GST_PAD_NAME (pad)), g_free);
  gst_element_sync_state_with_parent (sink);
  gst_element_sync_state_with_parent (parse);
  gst_pad_link (pad, sinkpad);
  gst_object_unref (sinkpad);
  gst_object_unref (srcpad);
}

static int
play (const gchar * file, gboolean seek)
{
  GstElement *src = gst_element_factory_make ("filesrc", NULL);
  GstElement *demux = gst_element_factory_make ("matroskademux", NULL);
  GstMessage *end;
  int failed;

  pipeline = gst_pipeline_new (NULL);
  g_object_set (src, "location", file, NULL);
  gst_bin_add_many (GST_BIN (pipeline), src, demux, NULL);
  gst_element_link (src, demux);
  g_signal_connect (demux, "pad-added", G_CALLBACK (pad_added), NULL);
  gst_element_set_state (pipeline, GST_STATE_PAUSED);
  gst_element_get_state (pipeline, NULL, NULL, 10 * GST_SECOND);
  if (seek) {
    printf ("seek\n");
    gst_element_seek_simple (pipeline, GST_FORMAT_TIME, GST_SEEK_FLAG_FLUSH, GST_SECOND);
  }
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  end = gst_bus_timed_pop_filtered (GST_ELEMENT_BUS (pipeline), 60 * GST_SECOND,
      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  failed = !end || GST_MESSAGE_TYPE (end) != GST_MESSAGE_EOS;
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_object_unref (pipeline);
  return failed;
}

int
main (int argc, char **argv)
{
  GError *error = NULL;
  int i;

  gst_init (&argc, &argv);
  for (i = 2; i < argc; i++) {
    if (!gst_plugin_load_file (argv[i], &error)) {
      fprintf (stderr, "%s\n", error->message);
      return 1;
    }
  }
  if (play (argv[1], FALSE))
    return 1;
  printf ("again\n");
  return play (argv[1], TRUE);
}
