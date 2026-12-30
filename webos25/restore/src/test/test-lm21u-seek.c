/* test-lm21u-seek: play a pipeline, seek once with a flush, play to the end.
 * gst-launch cannot seek. Used by lm21u-tests.sh.
 *
 *   test-lm21u-seek "<pipeline>" <ms of playing before the seek> <seek to, ms>
 *
 * Exit 0 when the pipeline reached EOS after the seek.
 */

#include <stdlib.h>
#include <gst/gst.h>

int
main (int argc, char **argv)
{
  GstElement *pipeline;
  GstMessage *msg;
  GstBus *bus;
  GError *error = NULL;
  int result = 1;

  gst_init (&argc, &argv);
  if (argc != 4) {
    g_printerr ("usage: %s <pipeline> <play ms> <seek ms>\n", argv[0]);
    return 2;
  }
  pipeline = gst_parse_launch (argv[1], &error);
  if (!pipeline || error) {
    g_printerr ("pipeline: %s\n", error ? error->message : "none");
    return 2;
  }
  bus = gst_element_get_bus (pipeline);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  if (gst_element_get_state (pipeline, NULL, NULL,
          60 * GST_SECOND) != GST_STATE_CHANGE_SUCCESS) {
    g_printerr ("the pipeline did not start\n");
    goto done;
  }
  g_usleep ((gulong) atoi (argv[2]) * 1000);
  if (!gst_element_seek_simple (pipeline, GST_FORMAT_TIME,
          GST_SEEK_FLAG_FLUSH | GST_SEEK_FLAG_ACCURATE,
          (gint64) atoi (argv[3]) * GST_MSECOND)) {
    g_printerr ("the seek failed\n");
    goto done;
  }
  msg = gst_bus_timed_pop_filtered (bus, 300 * GST_SECOND,
      GST_MESSAGE_EOS | GST_MESSAGE_ERROR);
  if (msg && GST_MESSAGE_TYPE (msg) == GST_MESSAGE_EOS) {
    result = 0;
  } else if (msg) {
    gst_message_parse_error (msg, &error, NULL);
    g_printerr ("error: %s\n", error->message);
    g_clear_error (&error);
  } else {
    g_printerr ("no EOS after the seek\n");
  }
  if (msg)
    gst_message_unref (msg);

done:
  gst_element_set_state (pipeline, GST_STATE_NULL);
  gst_object_unref (bus);
  gst_object_unref (pipeline);
  gst_deinit ();
  return result;
}
