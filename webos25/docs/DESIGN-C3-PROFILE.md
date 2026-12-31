# DESIGN — C3/G3/M3 (and other webOS 23 TVs with the CS's files)

Status: **implemented through the C2 profile, untested on a C3.** There is no `webos23-o22n-gst118`
profile and no state folder of its own: a C3 takes the `native` set of
[`webos22-o22-gst118`](../app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in)
(`C2_EXPECTED_SETS` in `app/service/lib/cx-constants.js`), with its state, boot hook and recovery.

An `OLED48C36LA` on webOS `8.4.0` (firmware 13.40.75,
[#173](https://github.com/josippapez/dts_restore_plus/issues/173)) reports the same stock libav, MP4
and TS plugins (MD5) as CS and C2 sets where the owners confirmed DTS plays. Its report had no
Matroska hash.

The gate reads facts, not a model list: webOS 8 with GStreamer 1.18.5, soft-float, the SHA-256 of
libav, MP4 and Matroska as that one set, and LG's `dts_audiodec` registered. The OTA ID, board and
model can be anything. A webOS 24 or later TV isn't affected. A webOS 23 TV with other files stays
where it was.

Not offered outside C2, G2, CS and `75UR91006LA`: **5.1 when the TV decodes** and **Send DTS to the
receiver**. The first relies on how LG's sound service and the sound chip take 8 channels, the second
on LG's receiver list and the DTS output in the DSP and kernel. Both were read from C2 and CS
firmware, and the app's live checks (a property name in LG's sink, the webOS version) don't prove
them on another TV. **Decode TrueHD** is offered: it gives LG's sink stereo PCM, and the TV's own
GStreamer has to load the decoder first.

Evidence base: extracted C3 webOS 23 firmware (see
[`FIRMWARE-COMPATIBILITY.md`](FIRMWARE-COMPATIBILITY.md#c3-o22n--w23o-lgs-decoder-is-there-the-demuxers-hide-dts-from-it)),
LG's own webOS GStreamer source, upstream `lgstreamer/dts_restore`, and owner reports.

## Why a C3 may need a profile

`libgstlgaudiodec.so` registers `dts_audiodec`, and `gstcool.conf` raises it from 128 to
**rank 290**. So the decoder is there.

In the webOS 23 image the stock demuxers hide DTS from it: Matroska emits
`audio/x-unknown, codec-id=A_DTS` rather than `audio/x-dts`. One owner had to install upstream
`dts_restore` on a C3 to get DTS playing.

That is not true for every C3. An OLED55C35LA on webOS 24 (`23.25.55`) sent DTS from MP4
and TS to a receiver without this app (issue #68). So ask a webOS 23 owner which files fail
without the app.

## The mechanism: demuxers only — and no rank change

This is the part that differs from the CX profile, and it is the whole point.

Upstream's `init_dts.sh` does three things: bind un-nerfed demuxers, regenerate the
registry, and `sed "s/avdec_dca=0/avdec_dca=290/" /etc/gst/gstcool.conf`. That third
step is correct **for CX**, which has no native DTS decoder.

On C3 that step is unnecessary and arguably harmful. `dts_audiodec` is already at 290,
so raising `avdec_dca` to 290 creates a tie between LG's hardware-backed decoder and a
software one, resolved by registry order rather than intent. Routing to LG's decoder is
strictly better:

- LG's decoder brings its own loudness handling, so make-up gain and DRC are not needed (see
  [`MULTI-MODEL.md` §2.6](MULTI-MODEL.md#26-why-make-up-gain--drc-is-webos-25-only-and-should-stay-that-way))
- DSP-offloaded decode rather than CPU software decode
- No decoder payload at all, so no ABI, soft-float, GStreamer-version or
  `DT_NEEDED` matching to get wrong

So: **bind demuxers, regenerate the registry, touch no ranks and no `gstcool.conf`.**

### Payload

The `native` set's: `libgstmatroska.so`, `libgstisomp4.so` (and `_1_8` where the TV has it) from
`payload/cx/`, and `libgstmpegtsdemux.so` from `payload/c2-ts/`. No `libgstlibav.so`, which would
inject ffmpeg's decoders next to LG's. These are LG's GStreamer 1.14.4 builds loaded by 1.18.5, which
works on the CS TVs. Each is checked with the TV's loader before anything mounts.

### An upgraded C3 does NOT come here

A C3 on webOS 25 or 26 reports GStreamer 1.24 and uses `webos25-armel-gst124`. Its stock plugins on
`33.31.68` and `43.21.71` are in the
[tested list](../README.md#compatibility-gate-reversibility-and-self-heal). LG's `dts_audiodec` is
still registered on both.

## What the CS TVs answered, and what a C3 must still show

By the owners' reports in issues #37 and #61, with this mechanism:

- the 1.14 demuxers load on GStreamer 1.18.5, and LG's `dts_audiodec` plays DTS with the ranks
  untouched
- DTS plays from MKV, MP4 and TS
- LG's decoder hands LG's sink 8 channels
- DTS is about as loud as other tracks
- it still works after a restart

Still open on a real C3, G3 or M3 on webOS 23:

- [ ] An owner's test (#173)
- [ ] Which containers fail on stock firmware
- [ ] The same five points as above, plus Disable, Uninstall and the drift/recovery paths
- [ ] What a receiver gets

The app's self-test only checks that the demuxers hand out `audio/x-dts` here. LG's DSP decoders
hang in a plain `gst-launch` pipeline, so playback has to be checked by ear.
