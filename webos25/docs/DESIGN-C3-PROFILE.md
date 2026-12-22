# DESIGN — C3/G3/M3 profile (`webos23-o22n-gst118`)

Status: **draft, not implemented for a C3.** No C3 on webOS 23 firmware has been available, and
a bind mechanism has to run on a real TV before it ships. This is the spec to implement against
when one appears.

The same mechanism already ships for one C2-family firmware set. An OLED55CS9LA on `13.30.56`
(webOS 23, GStreamer 1.18.5) has the same stock libav, MP4, Matroska and TS plugins as the C3
image below. The app handles it, and `13.30.50`, as the `native` set of
[`webos22-o22-gst118`](../app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in)
(`C2_EXPECTED_SETS` in `app/service/lib/cx-constants.js`).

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
before building anything.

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

Four files, all already in the app package:

| file | from | why |
|---|---|---|
| `libgstmatroska.so` | `payload/cx/` | MKV |
| `libgstisomp4.so` | `payload/cx/` | MP4 DTS (`audio/x-gst-fourcc-dtsc` stock) |
| `libgstisomp4_1_8.so` | `payload/cx/` | the `_1_8` variant, bound only when the stock target exists |
| `libgstmpegtsdemux.so` | `payload/c2-ts/` | `.ts`/`.m2ts` |

Deliberately **excluded: `libgstlibav.so`.** Binding it would inject ffmpeg's decoders
and reintroduce the routing ambiguity this design exists to avoid. Its absence is what
keeps decode on LG's native path.

These are LG's GStreamer **1.14.4** builds loaded by a **1.18.5** runtime. That works on the CS
TVs. It must still be gated by a loader check (below).

## Gate

Mirror the C2 profile's exact-match posture; do not invent a looser one.

- OTA `HE_DTV_W23O_AFABATAA`, product `OLED*C3*`/`OLED*G3*`/`OLED*M3*`, known board
  `o22n`
- webOS release / platform 8.3.1, firmware `03.33.25.01`
- GStreamer `1.18.5`, `/lib/ld-linux.so.3`, soft-float
- The stock SHA-256s of that firmware, listed in
  [`FIRMWARE-COMPATIBILITY.md`](FIRMWARE-COMPATIBILITY.md#c3-o22n--w23o-lgs-decoder-is-there-the-demuxers-hide-dts-from-it)
- `LD_TRACE_LOADED_OBJECTS` must resolve for each bound `.so` before anything mounts
- **Additionally, and specific to this profile:** `dts_audiodec` must be registered.
  If it is not, this is not the C3 case the design was written for — refuse. That is
  the behavioural check that makes the profile self-limiting.

GStreamer 1.18.5 alone must never select it. It is a two-step experimental opt-in until someone
runs it.

### An upgraded C3 does NOT come here

A C3 on webOS 25 reports GStreamer 1.24 and uses `webos25-armel-gst124`. On `33.31.68` its stock
plugins match the tested G2 set, but there is no C3 row, so it goes through the opt-in. An
OLED55C35LA there sent DTS-HD and TrueHD to a Denon receiver (issue #68). LG's `dts_audiodec` is
still registered on that firmware.

## State, ownership, teardown

Reuse the C2 engine's shape verbatim rather than writing a third one — dedicated
namespace `/var/lib/webosbrew/dtsenabler/c3`, hook
`/var/lib/webosbrew/init.d/restore_dts_c3`, complete-baseline requirement, recovery
marker, mount-source ownership checks, allowlist-before-mutation, snapshot-and-restore
on any cleanup failure, no recursive removal. First enable refuses if a legacy CX hook,
a C2 install, or any managed bind is already live, so three mechanisms can never
co-own a TV.

Simpler than C2 in two ways: no `gstcool.conf` override to generate or bind, and no
decoder payload to trace.

## What the CS TVs answered, and what a C3 must still show

By the owners' reports in issues #37 and #61, with this mechanism:

- the 1.14 demuxers load on GStreamer 1.18.5, and LG's `dts_audiodec` plays DTS with the ranks
  untouched
- DTS plays from MKV, MP4 and TS
- LG's decoder hands LG's sink 8 channels
- DTS is about as loud as other tracks
- it still works after a restart

Still open on a real C3, G3 or M3 on webOS 23:

- [ ] Find an owner willing to test
- [ ] Which containers fail on stock firmware
- [ ] The same five points as above, plus Disable, Uninstall and the drift/recovery paths
- [ ] What a receiver gets

The app's self-test only checks that the demuxers hand out `audio/x-dts` here. LG's DSP decoders
hang in a plain `gst-launch` pipeline, so playback has to be checked by ear.
