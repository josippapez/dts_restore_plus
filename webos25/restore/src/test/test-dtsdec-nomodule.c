/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* A C6 or G6 plays a DTS film: the real dtsdec and the real route without earc_route, in
 * front of a stand-in for LG's sink. Whenever the TV doesn't pass the carrier on, the sink
 * must get silence and then the decoded film. A receiver plays the carrier as white noise.
 * Usage: test-dtsdec-nomodule film.dts */
#define _GNU_SOURCE
#include <gst/gst.h>
/* The sink here is LG's own build. */
#define gst_plugin_feature_get_plugin(feature) ((void) (feature), (GstPlugin *) gst_object_ref (gst_registry_get ()))
#define gst_plugin_get_filename(plugin) ((void) (plugin), SINK_PLUGIN)
#include "test-lgroute-harness.h"
#include "test-lgroute-nomodule.h"
int lgroute_core_output (char mode[64]) { g_strlcpy (mode, "passThrough", 64); return 1; }

#ifndef GST_ELEMENT_REGISTER_DEFINE_CUSTOM
#define GST_ELEMENT_REGISTER_DECLARE(e) gboolean gst_element_register_##e (GstPlugin * plugin);
#define GST_ELEMENT_REGISTER_DEFINE_CUSTOM(e, f) \
  gboolean gst_element_register_##e (GstPlugin * plugin) { return f (plugin); }
#define GST_ELEMENT_REGISTER(e, p) gst_element_register_##e (p)
#endif
static void webos_26 (guint *major, guint *minor, guint *micro, guint *nano)
{
  *major = 1; *minor = 24; *micro = 10; *nano = 0;
}
#define gst_version webos_26
#define g_file_test(path, test) TRUE   /* DTS to a receiver is on */
#undef GST_CAT_DEFAULT
#include "../gstdtsdec.c"

static gchar *film;
static gsize film_size, film_at;
static GstClockTime film_time;
static GstDtsDec *decoder;
static GstPad *input;
static GstElement *player;
static struct { guint silent, carrier, sound; } got;
static guint without_bypass;   /* how many renderers LG's sink opens without a PCM bypass */

/* LG's sink builds its renderer when the caps come, and again for the route's restart. */
static gboolean sink_event (GstPad *pad, GstObject *parent, GstEvent *event)
{
  const gchar *id = "";
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START)
    gst_event_parse_stream_start (event, &id);
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS || strstr (id, RESTART_TAG)) {
    gboolean bypass = !without_bypass;
    if (!bypass) without_bypass--;
    renderer (FALSE, FALSE);
    renderer (TRUE, bypass);
    aren_tail = bypass ? 0x04230035 : 0x04230034;
  }
  return accept_event (pad, parent, event);
}

static GstFlowReturn sink_chain (GstPad *pad, GstObject *parent, GstBuffer *buffer)
{
  GstMapInfo map;
  gsize i = 0;
  (void) parent;
  g_assert_true (gst_buffer_map (buffer, &map, GST_MAP_READ));
  while (i < map.size && !map.data[i]) i++;
  if (pad_has_carrier (pad))
    i < map.size ? got.carrier++ : got.silent++;
  else
    got.sound += i < map.size;
  gst_buffer_unmap (buffer, &map);
  gst_buffer_unref (buffer);
  return GST_FLOW_OK;
}

static GstPad *any_pad (const gchar *name, GstPadDirection direction)
{
  GstPadTemplate *template = gst_pad_template_new (name, direction, GST_PAD_ALWAYS, gst_caps_new_any ());
  GstPad *pad = gst_pad_new_from_template (template, name);
  gst_object_unref (template);
  g_assert_true (gst_pad_set_active (pad, TRUE));
  return pad;
}

static void play (int frames)
{
  memset (&got, 0, sizeof got);
  while (frames--) {
    gint size = dts_frame_size ((guint8 *) film + film_at, film_size - film_at);
    if (size <= 0) {
      size = dts_frame_size ((guint8 *) film, film_size);
      film_at = 0;
    }
    GstBuffer *buffer = gst_buffer_new_allocate (NULL, size, NULL);
    gst_buffer_fill (buffer, 0, film + film_at, size);
    GST_BUFFER_PTS (buffer) = film_time;
    film_time += GST_SECOND * 512 / 48000;
    film_at += size;
    g_assert_cmpint (gst_pad_push (input, buffer), ==, GST_FLOW_OK);
  }
}

static void open_film (guint renderers_without_bypass)
{
  GstCaps *caps = gst_caps_from_string ("audio/x-dts,rate=48000,channels=6");
  GstSegment segment;
  g_unlink (ROUTE_LOG);
  renderer (FALSE, FALSE);
  without_bypass = renderers_without_bypass;
  aren_tail = found_tail = found_converter = 0;
  film_at = film_time = 0;
  player = gst_pipeline_new ("player");
  decoder = g_object_new (gst_dtsdec_get_type (), NULL);
  GstElement *sink = gst_element_factory_make ("audiosink", NULL);
  GstPad *pad = any_pad ("sink", GST_PAD_SINK);
  gst_pad_set_event_function (pad, sink_event);
  gst_pad_set_chain_function (pad, sink_chain);
  g_assert_true (gst_element_add_pad (sink, pad));
  gst_bin_add_many (GST_BIN (player), GST_ELEMENT (decoder), sink, NULL);
  g_assert_true (gst_element_link (GST_ELEMENT (decoder), sink));
  g_assert_cmpint (gst_element_set_state (player, GST_STATE_PLAYING), !=, GST_STATE_CHANGE_FAILURE);
  input = any_pad ("src", GST_PAD_SRC);
  pad = gst_element_get_static_pad (GST_ELEMENT (decoder), "sink");
  g_assert_cmpint (gst_pad_link (input, pad), ==, GST_PAD_LINK_OK);
  gst_object_unref (pad);
  gst_pad_push_event (input, gst_event_new_stream_start ("film"));
  gst_pad_push_event (input, gst_event_new_caps (caps));
  gst_caps_unref (caps);
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (input, gst_event_new_segment (&segment));
}

static void close_film (const gchar *reason)
{
  gchar *log = NULL, *line = g_strdup_printf ("dts: decoding instead (%s)\n", reason ? reason : "");
  g_assert_true (g_file_get_contents (ROUTE_LOG, &log, NULL, NULL));
  g_assert_nonnull (strstr (log, "armed on ADEC1 without earc_route"));
  g_assert_cmpint (strstr (log, line) != NULL, ==, reason != NULL);
  g_free (line); g_free (log);
  gst_element_set_state (player, GST_STATE_NULL);
  gst_object_unref (input);
  gst_object_unref (player);
  drain ();
}

int main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  g_assert_cmpint (argc, ==, 2);
  g_assert_true (g_file_get_contents (argv[1], &film, &film_size, NULL));
  g_assert_cmpint (g_mkdir_with_parents (LGROUTE_INSTANCES, 0700), ==, 0);
  g_rmdir (LGROUTE_INSTANCES "/04260026");   /* test-lgroute.c leaves it */
  int device = open (LGROUTE_AREN, O_RDWR | O_CREAT, 0600);
  g_assert_cmpint (device, >=, 0);
  g_unlink (LGROUTE_LEASE);
  g_assert_true (g_file_set_contents (LGROUTE_NO_MODULE, "", 0, NULL));
  g_assert_true (g_file_set_contents (LGROUTE_SINK_OK, "", 0, NULL));
  g_assert_true (gst_element_register (NULL, "audiosink", GST_RANK_NONE, test_sink_get_type ()));
  graph = before; graph_ok = FALSE;

  /* It passes: after the half second of silence a receiver needs, the film as it is. */
  status ("Pass-Through");
  open_film (0);
  play (100);
  g_assert_cmpuint (got.carrier, >, 40); g_assert_cmpuint (got.silent, >, 40); g_assert_cmpuint (got.sound, ==, 0);
  close_film (NULL);

  /* LG's sink opened its renderer without a PCM bypass, as at one start in fifty on a G6.
   * Half a second later the renderer restarts, has one, and the film passes. */
  open_film (1);
  play (20);
  g_assert_cmpuint (got.carrier, ==, 0); g_assert_cmpuint (got.sound, ==, 0);
  g_assert_cmpuint (decoder->hd_route.restarts, ==, 0);
  decoder->hd_route.restart_after = 0;
  play (100);
  g_assert_cmpuint (got.carrier, >, 40); g_assert_cmpuint (got.sound, ==, 0);
  close_film (NULL);

  /* LG's mix word stays on: Pass Through isn't in effect. */
  unmixed_result = 0;
  open_film (0);
  play (100);
  g_assert_cmpuint (got.carrier, ==, 0); g_assert_cmpuint (got.sound, ==, 0);
  decoder->hd_route.mixed_since -= NO_MODULE_WAIT;
  play (20);
  g_assert_cmpuint (got.carrier, ==, 0); g_assert_cmpuint (got.sound, >, 15);
  close_film ("LG keeps eARC mixing on");
  unmixed_result = 1;

  /* The kernel keeps the carrier in its mixer, through both restarts of LG's renderer. */
  status ("PCM");
  open_film (0);
  for (guint restarts = 0; restarts <= 2; restarts++) {
    play (100);
    g_assert_cmpuint (got.carrier, ==, 0); g_assert_cmpuint (got.sound, ==, 0);
    g_assert_cmpuint (decoder->hd_route.restarts, ==, restarts);
    decoder->hd_route.mixed_since -= G_TIME_SPAN_SECOND;
  }
  play (20);
  g_assert_cmpuint (got.carrier, ==, 0); g_assert_cmpuint (got.sound, >, 15);
  close_film ("LG keeps the carrier in its mixer");

  /* No PCM bypass after both restarts either. */
  open_film (3);
  for (guint restarts = 0; restarts < 2; restarts++) {
    play (20);
    g_assert_cmpuint (got.carrier, ==, 0); g_assert_cmpuint (got.sound, ==, 0);
    g_assert_cmpuint (decoder->hd_route.restarts, ==, restarts);
    decoder->hd_route.restart_after = 0;
  }
  play (20);
  g_assert_cmpuint (got.carrier, ==, 0); g_assert_cmpuint (got.sound, >, 15);
  close_film ("bypass converter missing, ambiguous, or not configurable");

  g_assert_cmpint (graph_reads, ==, 0);   /* reading the graph is what locked up a G6 */
  close (device);
  g_free (film);
  g_print ("test-dtsdec-nomodule: ok\n");
  return 0;
}
