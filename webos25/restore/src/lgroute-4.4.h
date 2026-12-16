/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef LGROUTE_4_4_H
#define LGROUTE_4_4_H
#include "lgroute.h"

/* LG's verified audio sink in element's pipeline, or NULL with the reason logged. Waits
 * for it on the streaming thread, until a flush. */
GstElement *lgroute_sink (GstElement *element);
/* The sink's ADEC index, whether it is a mixer input and whether its PCM bypass is on. */
void lgroute_sink_state (GstElement *sink, guint *index, gboolean *mixer, gboolean *pcm);
#endif
