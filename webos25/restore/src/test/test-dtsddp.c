/* Host test for the webOS 6 DTS-HD bin (gstdtsddp.c); see test-dtsddp-harness.h for how it
 * is set up. One translation unit: each area header adds its cases. Argv: DIR [cx]. */
#include "test-dtsddp-harness.h"
#include "test-dtsddp-route.h"
#include "test-dtsddp-fallback.h"
#include "test-dtsddp-hbr.h"
#include "test-dtsddp-renderer.h"

int main (int argc, char **argv)
{
  gsize in_size, ref_size;
  gchar *path;

  gst_init (&argc, &argv);
  g_assert_true (argc == 2 || (argc == 3 && !strcmp (argv[2], "cx")));
  sink_has_pcm = argc == 2;
  path = g_build_filename (argv[1], "ddp-dts.in", NULL);
  g_assert_true (g_file_get_contents (path, (gchar **) &dts, &in_size, NULL));
  g_free (path);
  path = g_build_filename (argv[1], "ddp-dts.ref", NULL);
  g_assert_true (g_file_get_contents (path, (gchar **) &ref, &ref_size, NULL));
  g_free (path);
  g_assert_cmpint (ref_size, ==, DDP_CHUNK);
  path = g_build_filename (argv[1], "ddp-dts-hbr.ref", NULL);
  g_assert_true (g_file_get_contents (path, (gchar **) &hbr_ref, &ref_size, NULL));
  g_free (path);
  g_assert_cmpint (ref_size, ==, 3 * DDP_HBR_BURST);
  for (int i = 0; i < 3; i++)
    frame_at[i + 1] = frame_at[i] + dts_frame_size (dts + frame_at[i], (gint) (in_size - frame_at[i]));
  g_assert_cmpint (frame_at[3], ==, in_size);

  g_mkdir_with_parents (LGROUTE_RUN, 0700);
  g_file_set_contents (DDP_OK, "", 0, NULL);
  g_file_set_contents (LGROUTE_SINK_OK, "", 0, NULL);
  sunk = g_ptr_array_new_with_free_func ((GDestroyNotify) gst_buffer_unref);
  seen = g_string_new (NULL);
  dec_seen = g_string_new (NULL);
  fed = g_array_new (FALSE, FALSE, sizeof (GstClockTime));
  g_assert_true (GST_ELEMENT_REGISTER (dtsdec, NULL));
  g_assert_true (gst_element_register (NULL, "audiosink", GST_RANK_NONE, fake_sink_get_type ()));

  /* Before the stand-in exists: a TV without LG's decoder. */
  start ("2");
  push_group (0);
  g_assert_null (bin->conv);
  g_assert_cmpint (logged ("ddp: not used: LG's E-AC-3 decoder did not start\n"), ==, 1);
  stop ();
  g_assert_true (gst_element_register (NULL, "ac3_audiodec", GST_RANK_NONE, fake_dec_get_type ()));

  if (sink_has_pcm) {
    test_renderer_gate ();
    test_gates ();
    test_swap ();
    test_timeline ();
    test_fall_back ();
    test_control ();
    test_async ();
    test_hbr ();
    test_truehd (argv[1]);
  } else {
    test_cx_sink ();
    test_one_start ();
  }

  g_ptr_array_unref (sunk);
  g_string_free (seen, TRUE);
  g_string_free (dec_seen, TRUE);
  g_array_unref (fed);
  g_free (fed_caps);
  g_free (dts);
  g_free (ref);
  g_free (hbr_ref);
  g_unlink (DTS_RENDERER_OK);
  g_unlink (DDP_MARKER);
  g_unlink (DDP_OK);
  g_unlink (LGROUTE_SINK_OK);
  g_unlink (ROUTE_LOG);
  g_rmdir (LGROUTE_RUN);
  return 0;
}
