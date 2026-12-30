/* The decoder's side of the noise guard on kernel 4.4 (C1, G1, CX).
 *
 * LG's PCM renderer scales the samples while its metadata type is above 1, and a DTS bitstream
 * then plays as loud noise. Only root may set the type, so the boot script's watcher does.
 * dtsdec names each stream it wants to pass through and waits here. It sends DTS only once
 * the watcher has set the type to 0 and answered with that name.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef RENDERER_GATE_H
#define RENDERER_GATE_H
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <gst/gst.h>

/* The watcher looks five times a second. */
#ifndef RENDERER_GATE_WAIT
#define RENDERER_GATE_WAIT (2 * G_USEC_PER_SEC)
#endif
#define RENDERER_GATE_NAME 48
#define RENDERER_GATE_REFUSED "LG's sound renderer was not confirmed ready"

static void
renderer_gate_name (gchar name[RENDERER_GATE_NAME])
{
  g_snprintf (name, RENDERER_GATE_NAME, "%ld.%" G_GINT64_FORMAT,
      (long) getpid (), g_get_monotonic_time ());
}

/* TRUE once the watcher has answered in file with name. Ends early when pad flushes. */
static gboolean
renderer_gate_wait (const gchar * file, const gchar * name, GstPad * pad)
{
  gint64 end = g_get_monotonic_time () + RENDERER_GATE_WAIT;

  do {
    gchar got[RENDERER_GATE_NAME] = "";
    FILE *f = fopen (file, "r");

    if (f) {
      if (fscanf (f, "%47s", got) != 1)
        got[0] = 0;
      fclose (f);
    }
    if (!strcmp (got, name))
      return TRUE;
    if (GST_PAD_IS_FLUSHING (pad))
      return FALSE;
    g_usleep (20000);
  } while (g_get_monotonic_time () < end);
  return FALSE;
}
#endif
