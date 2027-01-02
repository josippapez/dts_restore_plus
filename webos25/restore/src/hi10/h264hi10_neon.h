/* 10-bit H.264 pixel functions for 32-bit and 64-bit ARM, see h264hi10_neon.c.
 * This file is part of FFmpeg, LGPL-2.1-or-later. */
#ifndef AVCODEC_H264HI10_NEON_H
#define AVCODEC_H264HI10_NEON_H

#include "h264chroma.h"
#include "h264dsp.h"
#include "h264qpel.h"

void ff_h264dsp_init_hi10_neon(H264DSPContext *c, int chroma_format_idc);
void ff_h264qpel_init_hi10_neon(H264QpelContext *c);
void ff_h264chroma_init_hi10_neon(H264ChromaContext *c);

#endif
