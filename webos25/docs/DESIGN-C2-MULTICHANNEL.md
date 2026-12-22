# DESIGN — discrete multichannel DTS for the C2/G2/CS profile

Status: **DRAFT, nothing built.** On an `OLED55CS6LA` (webOS 24, firmware `23.25.55`,
GStreamer `1.18.5`) DTS decodes, but it reaches the soundbar as **2.0 PCM** (issue #1). This is
about output quality (2.0 to 5.1), not about which files play.

It does not cover the native set (webOS 23, `13.30.5x`). There LG's own decoder runs, and on an
OLED77CSPSA it hands LG's sink 8 channels (issue #61).

## Why it is stereo: the decoder mixes it

On `04.40.93` and `23.25.55` the `webos22-o22-gst118` profile binds `gst/libgstlibav.so`, built from
`lgstreamer/gst-libav@lg` (1.14.4) with that repository's
`libav-Force-stereo-downmix-and-integer-output.patch`.

Run on a 1.14.4 core under QEMU with a different tone in each channel of a DTS 5.1 track,
that binary outputs six channels of S32LE. The front left and right already hold the full
stereo mix (front, centre, LFE and surround). The other four are the unmixed originals. That is
why [`FIRMWARE-COMPATIBILITY.md`](FIRMWARE-COMPATIBILITY.md) records six-channel output from a
decoder described as stereo only. The patch does it because, in its author's words, LG's sink
"says it's multichannel, but it only outputs stereo".

So this decoder can never give discrete 5.1. If the TV did play all six channels, the centre
and surrounds would come out twice. A new decoder is needed.

## What is known about the output

- **The HDMI link is not the limit on that CS.** Its soundbar, a Samsung HW-Q930F, is on eARC
  (issue #1). Plain ARC and optical carry at most 2-channel PCM, whatever the decoder emits.
- **5.1 PCM over eARC works on this firmware, by another project's report.**
  [webos-lghd](https://github.com/File48/webos-lghd) decodes DTS and TrueHD with FFmpeg on an
  `OLED55C24LA` with `23.25.55` and sends 5.1 PCM to a Sonos soundbar (discussion #44). After
  decoding it tells LG's `audiooutputd` that the stream is PCM. Without that step the TV picks
  stereo.
- webOS 25 needs the same label, plus a sink property:
  [Multichannel PCM](PASSTHROUGH.md#multichannel-pcm). Whether the 1.18 sink needs the property
  too is not known.

Two things this is **not**:

- **Not the codec capability config.** `device_codec_capability_config.json` entries
  are `{name, channels}` only. They advertise a decoder and switch nothing: a C5 still lists
  `DTS`, `DTSE` and `DTSH`
  [without having the decoder](PASSTHROUGH.md#can-we-just-re-enable-the-tvs-native-dts-or-port-a-c4s--no-settled).
- **Not `downmix.conf`.** That file tunes the mix coefficients
  (`front`/`center`/`lfe`/`rear`/`rear2`), never the channel count. LG's `gstavauddec.c` pushes
  them into `context->downmix.*`, and the downmix itself happens inside the patched libavcodec
  dca decoder.

## Try first: LG's own decoder

On `23.25.55` LG's `dts_audiodec` is registered. On a C3 with the same plugin files, DTS from MP4
and TS reached a receiver without the app (see [CS/C2 vs C3](FIRMWARE-COMPATIBILITY.md#csc2-vs-c3-at-the-same-release-selected-userspace-artifacts-match)).
Binding only the demuxers, as on the native set, needs no new binary. Nobody has reported trying
it on a CS or C2 with `23.25.55`, and it may do nothing there.

## The plan: our `dtsdec` for GStreamer 1.18

Retarget this project's own `gstdtsdec.c` (ffmpeg `dca`, linked statically) to GStreamer 1.18,
and set the `audiooutputd` label as above.

- It adds one decoder element. The alternative is a second `libgstlibav.so` built from upstream
  gst-libav and ffmpeg without the downmix patch. That would replace the whole libav plugin,
  with every `avdec_*` on the TV.
- It already emits discrete channels up to 7.1 and decodes DTS-HD MA losslessly on webOS 25.
- `restore/src/gst116/gstdtsdec116.c` is already a `dtsdec` for another GStreamer version, 1.16.
  That one mixes to stereo by design.

**Why it will load.** `gst_plugin_check_version()` rejects a plugin only when its major version
differs or its minor version is newer than the TV's. That is why the 1.14.4 files load on the
1.18.5 core today. No LG source for webOS 22 to 24 is needed. Debian bullseye
has GStreamer 1.18.4 and `armel`, and `build-demux.sh` already builds in `debian:11-slim` for
this ABI.

**Deployment.** Give it its own payload directory and its own switch, off by default. `payload/cx/`
stays as it is, so a failure falls back to today's stereo path.

## Open questions

1. **Loudness.** Without LG's downmix there is also no dialnorm or DRC, so DTS may be quiet. Our
   `dtsdec` has make-up gain and DRC, but the app keeps those on webOS 25. Offering them here
   means changing that rule in
   [`MULTI-MODEL.md` §2.6](MULTI-MODEL.md#26-why-make-up-gain--drc-is-webos-25-only-and-should-stay-that-way)
   too.
2. **What the sink receives.** Read the channel count at the mixer input, with a known-stereo
   control first. The method is in §3.6 of the
   [retag runbook](../restore/dts2lpcm/retag-staging/RUNBOOK-hardware-verification.md). Whether
   that interface exists on webOS 24 is unconfirmed. `avdec_dca`'s negotiated channel count
   says nothing: it reads six channels, with the stereo mix in the front two.
