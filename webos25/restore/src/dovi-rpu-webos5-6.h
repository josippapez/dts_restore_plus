/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Profile 7 on webOS 5 and 6 (CX, C1): always our own conversion (dovi-rpu-p81.h), whatever
 * build of librpu_m.so the TV has.
 *
 * LG's library there has another layout than that of webOS 24 and 25, and dovi_payload_fel ()
 * doesn't find the residual in it. So a full enhancement layer's film kept the mapping that is
 * meant for both layers together, while only one is shown: wrong colours, as on webOS 25 before
 * we made that mapping identity (#88). The films with a minimal one came out right.
 *
 * In place of dovi-rpu-normalize.h, which this includes. */
#ifndef DOVI_RPU_WEBOS5_6_H
#define DOVI_RPU_WEBOS5_6_H

#define DOVI_OWN_RPU
#include "dovi-rpu-own.h"

static GstBuffer *
dovi_own_always (GstElement * element, GstBuffer * input, gboolean byte_stream, guint length_size)
{
  DoviOwn *s = g_object_get_qdata (G_OBJECT (element), dovi_state_key ());

  if (!s) {                     /* the first buffer of a stream */
    s = g_new0 (DoviOwn, 1);
    dovi_p81_init (&s->p81);
    s->p81.full_area = GPOINTER_TO_INT (g_object_get_data (G_OBJECT (element), DOVI_L5_FULL_KEY));
    s->base_only = TRUE;        /* and the enhancement layer goes, as before */
    g_object_set_qdata_full (G_OBJECT (element), dovi_state_key (), s, dovi_own_free);
  }
  return dovi_own_buffer (element, s, input, byte_stream ? 0 : length_size);
}

#define dovi_normalize_buffer dovi_own_always
#define dovi_convert_buffer dovi_own_always
#endif
