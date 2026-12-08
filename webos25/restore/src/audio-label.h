/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef AUDIO_LABEL_H
#define AUDIO_LABEL_H

#include <stdbool.h>
#include <stddef.h>
#include "atmos-state.h"

typedef enum {
    AUDIO_CODEC_UNKNOWN = 0,
    AUDIO_CODEC_AC3,
    AUDIO_CODEC_EAC3,
    AUDIO_CODEC_TRUEHD
} AudioCodec;

typedef struct {
    AudioCodec codec;
    AtmosState atmos;
} AudioLabel;

/* webOS audio input property values, not decoder factory names or caps. */
static inline const char *
audio_codec_to_string(AudioCodec codec)
{
    switch (codec) {
    case AUDIO_CODEC_UNKNOWN: return NULL;
    case AUDIO_CODEC_AC3:     return "ac3";
    case AUDIO_CODEC_EAC3:    return "eac3";
    case AUDIO_CODEC_TRUEHD:  return "true-hd";
    }
    return NULL;
}

static inline const char *
atmos_state_to_string(AtmosState state)
{
    switch (state) {
    case ATMOS_UNKNOWN: return NULL;
    case ATMOS_ABSENT:  return "none";
    case ATMOS_PRESENT: return "atmos";
    }
    return NULL;
}

static inline bool
audio_label_is_valid(AudioLabel label)
{
    return audio_codec_to_string(label.codec) != NULL
        && atmos_state_to_string(label.atmos) != NULL;
}
#endif
