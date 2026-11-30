/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef LGROUTE_4_4_H
#define LGROUTE_4_4_H
#include "lgroute.h"

/* LG's verified audio sink in element's pipeline, or NULL with the reason logged. Waits
 * for it on the streaming thread, until a flush. */
GstElement *lgroute_sink (GstElement *element);
#endif
