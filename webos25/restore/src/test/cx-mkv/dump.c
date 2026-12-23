/* Play FILE through matroskademux and print all that leaves it: caps, events, and the times, flags
 * and SHA-1 of every buffer. GAP events are summed up at the end of each track. Then the same after four seeks: to the middle, a part that stops
 * early, back near the start, and backwards. */
#include <gst/gst.h>
#include <stdio.h>

static GstElement *pipeline;
static GMutex lock;
static GCond cond;
static gint pads, ended;

typedef struct { guint count; GstClockTime from, first, last, jump; } Gaps;

static GstPadProbeReturn
seen (GstPad * pad, GstPadProbeInfo * info, gpointer data)
{
  const gchar *name = GST_PAD_NAME (pad);
  Gaps *gaps = data;

  if (info->type & GST_PAD_PROBE_TYPE_BUFFER) {
    GstBuffer *buf = GST_PAD_PROBE_INFO_BUFFER (info);
    GstMapInfo map;
    gchar *sum;

    gst_buffer_map (buf, &map, GST_MAP_READ);
    sum = g_compute_checksum_for_data (G_CHECKSUM_SHA1, map.data, map.size);
    printf ("buffer %s pts=%" G_GUINT64_FORMAT " dts=%" G_GUINT64_FORMAT " dur=%" G_GUINT64_FORMAT
        " flags=%x size=%u %s\n", name, GST_BUFFER_PTS (buf), GST_BUFFER_DTS (buf),
        GST_BUFFER_DURATION (buf), GST_BUFFER_FLAGS (buf), (guint) map.size, sum);
    g_free (sum);
    gst_buffer_unmap (buf, &map);
    return GST_PAD_PROBE_OK;
  }

  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
  if (GST_EVENT_TYPE (event) == GST_EVENT_GAP) {
    GstClockTime start, duration;
    gst_event_parse_gap (event, &start, &duration);
    if (!gaps->count++) {
      gaps->from = start;
      gaps->first = start + duration;
      gaps->jump = 0;
    } else {
      gaps->jump = MAX (gaps->jump, start + duration - gaps->last);
    }
    gaps->last = start + duration;
  } else {
    const GstStructure *s = gst_event_get_structure (event);
    gchar *text = s ? gst_structure_to_string (s) : g_strdup ("");
    printf ("event %s %s %s\n", name, GST_EVENT_TYPE_NAME (event), text);
    g_free (text);
  }
  if (GST_EVENT_TYPE (event) == GST_EVENT_EOS) {
    if (gaps->count)
      printf ("gaps %s %u %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT " %" G_GUINT64_FORMAT " %"
          G_GUINT64_FORMAT "\n", name, gaps->count, gaps->from, gaps->first, gaps->last, gaps->jump);
    gaps->count = 0;
    g_mutex_lock (&lock);
    ended++;
    g_cond_signal (&cond);
    g_mutex_unlock (&lock);
  }
  return GST_PAD_PROBE_OK;
}

static void
pad_added (GstElement * demux, GstPad * pad, gpointer data)
{
  GstElement *sink = gst_element_factory_make ("fakesink", NULL);
  GstPad *sinkpad = gst_element_get_static_pad (sink, "sink");
  GstCaps *caps = gst_pad_get_current_caps (pad);
  gchar *text = caps ? gst_caps_to_string (caps) : g_strdup ("none");

  printf ("pad %s %s\n", GST_PAD_NAME (pad), text);
  g_free (text);
  if (caps)
    gst_caps_unref (caps);
  pads++;
  g_object_set (sink, "sync", FALSE, "async", FALSE, NULL);
  gst_bin_add (GST_BIN (pipeline), sink);
  gst_element_sync_state_with_parent (sink);
  gst_pad_link (pad, sinkpad);
  gst_object_unref (sinkpad);
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM |
      GST_PAD_PROBE_TYPE_EVENT_FLUSH, seen, g_new0 (Gaps, 1), NULL);
}

static gboolean
wait_end (GstElement * demux)
{
  GstPad *sinkpad = gst_element_get_static_pad (demux, "sink");
  gint64 until = g_get_monotonic_time () + 900 * G_TIME_SPAN_SECOND;
  gboolean ok = TRUE;

  g_mutex_lock (&lock);
  while (ok && (!pads || ended < pads))
    ok = g_cond_wait_until (&cond, &lock, until);
  g_mutex_unlock (&lock);
  /* a part that stops early can end with more than one EOS for a track */
  while (ok && gst_pad_get_task_state (sinkpad) == GST_TASK_STARTED)
    g_usleep (1000);
  gst_object_unref (sinkpad);
  ended = 0;
  if (!ok)
    printf ("TIMEOUT\n");
  return ok;
}

int
main (int argc, char **argv)
{
  static const struct { gdouble rate; GstSeekFlags flags; gint from, to; } seeks[] = {
    { 1.0, GST_SEEK_FLAG_KEY_UNIT, 50, -1 },
    { 1.0, GST_SEEK_FLAG_ACCURATE, 20, 45 },
    { 1.0, GST_SEEK_FLAG_ACCURATE, 10, -1 },
    { -1.0, GST_SEEK_FLAG_KEY_UNIT, 0, 60 },
  };
  GstElement *src, *demux;
  GError *error = NULL;
  gint64 length = 0;
  guint i, major, minor, micro, nano;

  gst_init (&argc, &argv);
  for (i = 2; i < (guint) argc; i++) {
    if (!gst_plugin_load_file (argv[i], &error)) {
      printf ("LOAD FAILED %s\n", error->message);
      return 1;
    }
  }
  gst_version (&major, &minor, &micro, &nano);
  printf ("core %u.%u.%u\n", major, minor, micro);
  pipeline = gst_pipeline_new (NULL);
  src = gst_element_factory_make ("filesrc", NULL);
  demux = gst_element_factory_make ("matroskademux", NULL);
  g_object_set (src, "location", argv[1], NULL);
  gst_bin_add_many (GST_BIN (pipeline), src, demux, NULL);
  gst_element_link (src, demux);
  g_signal_connect (demux, "pad-added", G_CALLBACK (pad_added), NULL);
  gst_element_set_state (pipeline, GST_STATE_PLAYING);
  if (!wait_end (demux))
    return 1;
  gst_element_query_duration (demux, GST_FORMAT_TIME, &length);
  printf ("length %" G_GINT64_FORMAT "\n", length);
  for (i = 0; i < G_N_ELEMENTS (seeks); i++) {
    gint64 to = seeks[i].to < 0 ? -1 : length / 100 * seeks[i].to;
    printf ("seek %u\n", i);
    if (!gst_element_send_event (demux, gst_event_new_seek (seeks[i].rate, GST_FORMAT_TIME,
                GST_SEEK_FLAG_FLUSH | seeks[i].flags, GST_SEEK_TYPE_SET, length / 100 * seeks[i].from,
                to < 0 ? GST_SEEK_TYPE_NONE : GST_SEEK_TYPE_SET, to))) {
      printf ("seek refused\n");
      continue;
    }
    if (!wait_end (demux))
      return 1;
  }
  printf ("done\n");
  gst_element_set_state (pipeline, GST_STATE_NULL);
  return 0;
}
