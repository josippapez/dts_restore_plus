/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef LGROUTE_DELAY_H
#define LGROUTE_DELAY_H

/* LG's sound delay (its AV sync) for the renderer ADEC<port>, in ms. -1 when this TV has no such control. */
int lgroute_delay_get (int port);
/* 0 on success. */
int lgroute_delay_set (int port, int ms);
#endif
