/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Put in front of gstdovifel.c and felshvc.c by build-fel-118.sh (webOS 22 to 24, GStreamer
 * 1.18, built with 1.14 headers). */
#include <gst/gst.h>
#include <stdio.h>

/* LG's MKV reader there shows no Dolby Vision, so ours comes with this plugin and it plays every
 * profile 7 film. The second layer is a switch of its own. While that is on the boot script leaves
 * this file, which says what LG's video decoder is, going by the hash of its firmware:
 *   3    that of webOS 25, which adds 3 picture buffers in each layer
 *   2    the same with the lite model of webOS 22, which adds 2
 *   n    the new one (G4). gstdovifel.c looks for vx_codec in the firmware, but webOS 22 has that
 *        as well, for H.266 only.
 * Without the file a film plays without its second layer. */
#ifndef FEL_DECODER_FILE
#define FEL_DECODER_FILE "/run/dts25/fel"
#endif

static inline int
fel_decoder (void)
{
  FILE *f = fopen (FEL_DECODER_FILE, "r");
  int c = f ? fgetc (f) : 0;

  if (f)
    fclose (f);
  return c == '2' || c == '3' || c == 'n' ? c : 0;
}

/* Kept for the player's life: the switch can go off while a film runs. */
static inline int
fel_decoder_kept (void)
{
  static int kept;

  if (!kept)
    kept = fel_decoder ();
  return kept;
}

#define DOVIFEL_OFF() (fel_decoder () == 0)
#define DOVIFEL_WEBOS26 (fel_decoder_kept () == 'n')
#define SPARE_BUFFERS (fel_decoder_kept () == '2' ? 2 : 3)

/* A film that plays without its second layer has it taken out, as with gstdovip7.c. */
#define DOVI_STRIP_EL
/* Where LG's librpu_m.so is a build that nobody has checked. The boot script says so. */
#define DOVI_OWN_RPU

/* GStreamer 1.16 */
#define gst_clear_caps(caps) gst_caps_replace (caps, NULL)
#define gst_clear_buffer(buffer) gst_buffer_replace (buffer, NULL)

/* webOS 6 asks every element that is added to its player what its factory says about it, and
 * crashes if there is none. Not known here, so dovifelconv gets one as well. */
#define gst_element_register(plugin, name, rank, type) \
  ((gst_element_register) (plugin, "dovifelconv", GST_RANK_NONE, dovi_fel_conv_get_type ()) \
      && (gst_element_register) (plugin, name, rank, type))
