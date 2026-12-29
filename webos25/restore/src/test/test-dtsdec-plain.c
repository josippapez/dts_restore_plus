/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* #75: dtsdec must not send the plain DTS core on webOS 26, where the receiver plays it as
 * loud noise. Discussion 155: on webOS 25 a receiver that lists plain DTS but no DTS-HD gets
 * the core while DTS-HD and TrueHD is picked. Asks the real element, on the version of GStreamer each webOS has.
 *
 * gstdtsdec.c is included; lgroute.c is linked with its arm step renamed, as in
 * test-truehdmat-caps.c. The webOS 5 and 6 build (GStreamer before 1.20) has no such gate. */
#define _GNU_SOURCE
#include <gst/gst.h>
#include <gst/audio/audio.h>
#include <gst/base/gstadapter.h>

#ifndef GST_ELEMENT_REGISTER_DEFINE_CUSTOM
#define GST_ELEMENT_REGISTER_DECLARE(e) gboolean gst_element_register_##e (GstPlugin * plugin);
#define GST_ELEMENT_REGISTER_DEFINE_CUSTOM(e, f) \
  gboolean gst_element_register_##e (GstPlugin * plugin) { return f (plugin); }
#define GST_ELEMENT_REGISTER(e, p) gst_element_register_##e (p)
#endif

static guint fake_micro;
static void
fake_version (guint * major, guint * minor, guint * micro, guint * nano)
{
  *major = 1; *minor = 24; *micro = fake_micro; *nano = 0;
}

/* A receiver on Pass Through, with passthrough picked. */
#define gst_version fake_version
#define g_file_test(path, test) TRUE
#define lgroute_core_output fake_core_output
#define DTS_TRY_PLAIN_MARKER LGROUTE_RUN "/try-plain-dts"
#define LGROUTE_HD LGROUTE_RUN "/plain-hd"
#define DTS_DECODE_MARKER LGROUTE_RUN "/plain-decode"
#define DTS_RX_NODTS_MARKER LGROUTE_RUN "/plain-nodts"
#define DTS_MULTICH_MARKER LGROUTE_RUN "/plain-multich"
#include "../gstdtsdec.c"

static const char *fake_mode = "passThrough";
int
fake_core_output (char mode[64])
{
  strcpy (mode, fake_mode);
  return 1;
}

static gboolean route_ready;
gboolean
lgroute_arm (LgRoute * route)
{
  (void) route;
  return route_ready;
}

enum { DECODES, CORE, WHOLE };

static int
sends (guint micro, gboolean ready)
{
  /* A 48 kHz core frame of 512 samples: its header, then silence. */
  static const guint8 frame[2012] = { 0x7f, 0xfe, 0x80, 0x01, 0xfc, 15 << 2, 0x7d, 0xb0, 13 << 2 };
  GstDtsDec *dts = g_object_new (gst_dtsdec_get_type (), "passthrough", GST_DTSDEC_PASSTHROUGH_AUTO, NULL);
  int result;

  fake_micro = micro;
  route_ready = ready;
  gst_object_ref_sink (dts);
  g_assert_true (gst_dtsdec_start (GST_AUDIO_DECODER (dts)));
  g_assert_false (gst_dtsdec_passthrough_decide (dts, frame, sizeof frame));
  g_assert_true (dts->pt_decided);
  result = !dts->pt_active ? DECODES : dts->pt_hd ? WHOLE : CORE;
  gst_dtsdec_stop (GST_AUDIO_DECODER (dts));
  gst_object_unref (dts);
  return result;
}

static void
mark (const gchar * marker, gboolean on)
{
  if (on)
    g_assert_true (g_file_set_contents (marker, "", 0, NULL));
  else
    unlink (marker);
}

int
main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  g_mkdir_with_parents (LGROUTE_RUN, 0755);
  unlink (DTS_TRY_PLAIN_MARKER);
  mark (LGROUTE_HD, FALSE);
  mark (DTS_DECODE_MARKER, FALSE);
  mark (DTS_RX_NODTS_MARKER, FALSE);
  mark (DTS_MULTICH_MARKER, FALSE);

  g_assert_cmpint (sends (0, FALSE), ==, CORE);         /* webOS 25 */
  g_assert_cmpint (sends (10, TRUE), ==, WHOLE);        /* DTS-HD's carrier works on webOS 26 */
#if GST_CHECK_VERSION (1, 20, 0)
  g_assert_cmpint (sends (10, FALSE), ==, DECODES);
  g_assert_true (g_file_set_contents (DTS_TRY_PLAIN_MARKER, "", 0, NULL));
#endif
  g_assert_cmpint (sends (10, FALSE), ==, CORE);
  unlink (DTS_TRY_PLAIN_MARKER);

  /* DTS-HD and TrueHD picked, the DTS-HD route ready, and a receiver without DTS-HD. */
  mark (LGROUTE_HD, TRUE);
  g_assert_cmpint (sends (0, TRUE), ==, WHOLE);
  mark (DTS_DECODE_MARKER, TRUE);
#if GST_CHECK_VERSION (1, 20, 0)
  g_assert_cmpint (sends (0, TRUE), ==, CORE);
  g_assert_cmpint (sends (10, TRUE), ==, DECODES);      /* noise on webOS 26 */
  fake_mode = "auto";           /* LG encodes the sound again */
  g_assert_cmpint (sends (0, TRUE), ==, DECODES);
  fake_mode = "passThrough";
  mark (DTS_MULTICH_MARKER, TRUE);      /* lossless 5.1 PCM instead of the core */
  g_assert_cmpint (sends (0, TRUE), ==, DECODES);
  mark (DTS_MULTICH_MARKER, FALSE);
#else
  g_assert_cmpint (sends (0, TRUE), ==, DECODES);
#endif
  mark (DTS_RX_NODTS_MARKER, TRUE);     /* no DTS at all */
  g_assert_cmpint (sends (0, TRUE), ==, DECODES);
  mark (DTS_RX_NODTS_MARKER, FALSE);
  mark (DTS_DECODE_MARKER, FALSE);
  mark (LGROUTE_HD, FALSE);
  puts ("test-dtsdec-plain: ok");
  return 0;
}
