/* ../lgroute.c with webOS 23's sound service: see lgroute-webos23.h.
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#include <glib.h>
#include "lgroute-webos23.h"

static gboolean webos23_query (gchar pipeline[64], gchar codec[32]);
static gboolean webos23_label (const gchar * pipeline, const gchar * resource);

#pragma GCC diagnostic ignored "-Wunused-function"      /* webOS 25's input_set and input_query */
#include "../lgroute.c"
#include "pcm51-label.h"

static gboolean
webos23_query (gchar pipeline[64], gchar codec[32])
{
  g_strlcpy (codec, "truehd", 32);
  return pcm51_pipeline_id (pipeline);
}

static gboolean
webos23_label (const gchar * pipeline, const gchar * resource)
{
  return token (resource) && pcm51_label (pipeline, resource, "truehd", 8);
}
