/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef EARCDTSX_H
#define EARCDTSX_H
#include <stddef.h>

/* arccontroller runs as root, so the verdict goes under root-only /run. */
#define EARCDTSX_DIR "/run/dts25"
#define EARCDTSX_STATE EARCDTSX_DIR "/earcdtsx"
/* While this exists, the TrueHD SAD gets the MAT bit too. */
#define EARCDTSX_MAT_FLAG "/var/lib/webosbrew/dts25/earc-mat"

/* LG's control for the receiver's eARC capability data, read with
 * VIDIOC_G_EXT_CTRLS: a 268-byte struct whose 256-byte CDS starts at byte 8. */
#define EARCDTSX_CTRL 0x0098B901u
#define EARCDTSX_CDS_OFFSET 8
#define EARCDTSX_CDS_SIZE 256

/* Sets the DTS:X bit on every DTS-HD SAD in a CDS, walking it the way LG's
 * EarcCapability::setEarcCurrentCapability() does. Returns how many DTS-HD
 * SADs it found, or -1 when the data is not a version 1 CDS. When sad is not
 * NULL, it gets the first DTS-HD SAD as it was, before the change. When mat is
 * not NULL, every TrueHD (format 12) SAD also gets the MAT bit, and mat gets
 * the first one as it was; with none, mat stays as the caller left it. */
int earcdtsx_patch (unsigned char *cds, size_t n, unsigned char sad[3], unsigned char mat[3]);
#endif
