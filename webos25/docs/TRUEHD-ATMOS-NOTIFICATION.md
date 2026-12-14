# TrueHD Atmos notification — C4 native ES MAT carrier

Scope: LG OLED C4 (o22n2, HE_DTV_W24G_AFABATAA), firmware
43.21.96 (43.21.96.01 in the extracted firmware identifier), December 2026.
The C4 investigation records static binary analysis only. The historical C5
section below preserves the earlier investigation.
The findings are specific to the examined firmware and code paths. Notification metadata is not proof
of object rendering or lossless transport by itself.

## Caps contract

In the examined LG audio sink, a successfully read `atmos` boolean caps
field produces `immersive=ATMOS`, regardless of the boolean value.
For non-Atmos content, **omit the field rather than setting it to false**.
For Atmos content, supply `atmos=(boolean)true`.

### Firmware evidence

`/usr/lib/gstreamer-1.0/libgstlgaudiosink.so`:

- SHA-256: `0180ba9fc389b7a9cf9a417adf1f2a576144d24b5b7aeefdf81adae53d83cbf2`
- ELF build ID: `e45c2ae0e841ff4abac2c57f32c12df233083f54`

The branch tests the return value of `gst_structure_get_boolean()`, not
the boolean it reads. Equivalent pseudocode (not original LG source):

```c
if (gst_structure_get_boolean(caps_structure, "atmos", &atmos)) {
    audio_info.atmos = atmos;
    gst_structure_set(info, "immersive", G_TYPE_STRING, "ATMOS", NULL);
} else {
    audio_info.atmos = FALSE;
    gst_structure_set(info, "immersive", G_TYPE_STRING, "none", NULL);
}
```

| Caps field | Sink media-info immersive value |
| --- | --- |
| absent | none |
| boolean false | ATMOS |
| boolean true | ATMOS |

The boolean itself is retained in the internal audio information. This
finding applies to the examined caps-event path.

## Dolby notification machinery

Static findings from the same firmware:

- `audiod`: `DolbyManager::startDolbyAtmosVisionPopupTimer()` uses a
  2000 ms timeout. `addDolbyVisionPopupStatus()` stores the incoming
  Vision flag without first comparing it with the previous value.
- `libpqc-ux-plugin.so.1.0.0`: `plugin::createHdrToast()` checks the
  current HDR type against the stored type and also checks two state
  flags before deciding whether to process an unchanged type.
  `uxAdapter::sendDolbyPopupInfoToAudio()` passes an empty callback.
- `pqcontroller`: `videoInfoParser::_parseVideoTimingInfo()` has a
  zero-initialization path that clears the local HDR field.

These observations do not establish runtime invocation order or the cause
of any particular notification.

## History

### 2026-08-19 — The "Dolby Atmos" / "DTS:X" badge (C5)

Investigated on the C5, because it is the question users actually
ask: *E-AC-3 content shows an Atmos badge and DTS/TrueHD content does not — can that
be fixed?*

**An AVR is not required for the badge.** The badge appears with **TV speakers only**
and no AVR attached. This observation does not establish object rendering.

The earlier investigation focused on **`libgstlgaudiodec.so`**, LG's
GStreamer audio decoder element, which contains an Atmos codepath:
`LGADEC_CODEC_EAC3_ATMOS`, `LGADEC_CODEC_AC4_ATMOS`, `INPUT_STREAM_ATMOS` /
`INPUT_STREAM_NON_ATMOS`, `atmos_decoding`, `isAtmos`, `lgadec_get_atmos`. Its sink
caps are:

```
audio/x-ac3  x-ac4  x-adpcm  x-alaw  x-eac3  x-flac  x-iamf  x-lpcm  x-lpcm-1
x-mulaw  x-opus  x-private-lg-lpcm  x-private-ts-lpcm  x-private1-ac3
x-private1-lpcm  x-private2-lpcm  x-raw  x-vorbis  x-wma
```

**No `audio/x-dts`. No `audio/x-true-hd`.** Only E-AC-3 and AC-4 have Atmos enums at
all in this element. DTS and TrueHD are absent from its advertised sink caps;
this limits that decoder path, not the entire LG audio stack or the separate
sink-caps reporting path.

**Original conclusion (C5, August 2026):** the Atmos/DTS:X badge was considered
unavailable based on the GStreamer decoder's caps. This conclusion is historical,
not a general limitation of notification reporting: the C4 sink-caps
findings above identify a separate Atmos metadata path.
