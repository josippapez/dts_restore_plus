/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Put in front of gstdovifel.c and felshvc.c by build-fel-114.sh (webOS 6, GStreamer 1.14
 * headers). gstdovifel.c itself stays as it is: fel-out/libgstdovifel.so has its line
 * numbers in it. */
#include <gst/gst.h>
#include <stdio.h>

#define FELSHVC_WEBOS6 1

/* Where the decoder of webOS 25 adds 3 picture buffers in each layer, that of webOS 6 adds 4,
 * or 2 with its driver's vdec_lite_model on. A C1 that says N there used buffers up to 9
 * when asked for 6, and up to 12 when asked for 8. The 2 is only read in LG's code. Counting on too many, the film stands
 * still. Counting on too few, a film with many references needs more than the 19 the
 * hardware knows. Only root can read the setting, so the boot script leaves the number in
 * the file that says this plugin is in use. */
#ifndef WEBOS6_SPARE_FILE
#define WEBOS6_SPARE_FILE "/run/dts25/fel"
#endif

static inline int
webos6_spare_buffers (void)
{
  static int spare;

  if (!spare) {
    FILE *f = fopen (WEBOS6_SPARE_FILE, "r");

    spare = f && fgetc (f) == '4' ? 4 : 2;
    if (f)
      fclose (f);
  }
  return spare;
}

#define SPARE_BUFFERS (webos6_spare_buffers ())

/* GStreamer 1.16 */
#define gst_clear_caps(caps) gst_caps_replace (caps, NULL)
#define gst_clear_buffer(buffer) gst_buffer_replace (buffer, NULL)

/* webOS 6 asks every element that is added to its player what its factory says about it,
 * and crashes if there is none. dovifelconv has one only if it is registered as well. */
#define gst_element_register(plugin, name, rank, type) \
  ((gst_element_register) (plugin, "dovifelconv", GST_RANK_NONE, dovi_fel_conv_get_type ()) \
      && (gst_element_register) (plugin, name, rank, type))

/* A film that can't use its enhancement layer plays without it, as with gstdovip7.c. */
#include "dovi-rpu-webos5-6.h"
