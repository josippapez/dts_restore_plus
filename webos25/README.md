# DTS + TrueHD/MLP audio restore for webOS 25

Restores **DTS** and **Dolby TrueHD / MLP** audio playback on rooted LG TVs
that match a verified webOS 25 configuration. The boot hook reapplies the changes
after reboot. Disable or Uninstall removes the bind mounts and regenerates a clean
stock GStreamer plugin registry if it was replaced. Unverified configurations
require an explicit experimental opt-in. See the verified TV sets under
[Compatibility gate, reversibility, and self-heal](#compatibility-gate-reversibility-and-self-heal).

## Contents

- **Using it**: [Quick install](#quick-install-prebuilt--no-build-needed), [Install the app](#install-the-app-via-the-homebrew-channel-no-ssh), [Reporting a TV](#reporting-a-tv)
- **How it works**: [Folder layout](#folder-layout), [Root cause](#root-cause-verified-on-device), [Target ABI](#target-abi-the-other-crux), [How the fix works](#how-the-fix-works), [Per-codec status](#per-codec-status), [Dolby Vision profile 7](#dolby-vision-profile-7-mkv-and-mp4)
- **Optional features**: [Show DTS tracks in apps](#show-dts-tracks-in-apps-separate-opt-in), [DTS:X to an eARC receiver](#dtsx-to-an-earc-receiver-opt-in-issue-51), [Send DTS to a receiver](#send-dts-to-a-receiver-passthrough-opt-in), [Make-up gain and DRC](#make-up-gain--drc-dtstruehd-quieter-and-less-dynamically-managed-than-native)
- **Safety**: [Compatibility gate, reversibility, and self-heal](#compatibility-gate-reversibility-and-self-heal)
- **Building and maintaining**: [Build](#build), [Install (on the TV, as root)](#install-on-the-tv-as-root)

## Using it

### Quick install (prebuilt — no build needed)

The DTS and TrueHD decoders — plus the container demuxers — are **prebuilt and
bundled** in `restore/` (`restore/out/` + `restore/truehd-out/` +
`restore/demux-out/`), and `restore/install.sh` is a **single self-contained
script** (the boot hook is embedded in it). You do NOT need Docker or to build
anything.

On a rooted webOS-25 TV with the Homebrew Channel + root SSH:

```sh
# from your computer: copy restore/ from the release tarball to the TV
scp -r restore root@<TV-IP>:/tmp/dtsrestore
# from a git checkout, add the DTS-HD passthrough loader first (only the release has it):
#   cp webos25/kmod/earc-route-load.sh webos25/restore/kmod-out/
#   scp -r webos25/restore root@<TV-IP>:/tmp/dtsrestore

# on the TV, as root:
cd /tmp/dtsrestore && sh install.sh
```

That one command stages both decoders, applies the routing overrides (all
bind-mounts), installs the reboot-persistent boot hook, and activates it now —
then play a DTS or TrueHD file. To revert: `sh uninstall.sh`.

### Install the app via the Homebrew Channel (no SSH)

Prefer a GUI? Add this repository in the Homebrew Channel
(**Settings → Add repository**):

```
https://josippapez.github.io/dts_restore_plus/api/apps.json
```

Then install **DTS Enabler** from the list (Enable / Disable / Uninstall + a
self-test and play-by-ear). The `.ipk` is pulled from the GitHub release and
sha256-verified; updates flow automatically. Requires a rooted TV with the
Homebrew Channel. (The CLI `restore/install.sh` above remains the SSH-based route.)

The app package also contains an **app-only experimental C2/G2 profile** named
`webos22-o22-gst118`. It is selected only for the exact analyzed global `W22O`
identity, firmware, ABI, GStreamer version, and stock plugin SHA-256 set; even then,
Enable requires the explicit two-step experimental opt-in and the UI says hardware
verification **NO**. It restores only the legacy MKV/MP4 DTS path (no TS/M2TS,
TrueHD, gain controls, or A/B compare). The webOS-25 CLI does not install this
profile. See [`app/README.md`](app/README.md#webos22-o22-gst118--exact-firmware-legacy-override-experimental-not-hardware-verified)
and [`docs/FIRMWARE-COMPATIBILITY.md`](docs/FIRMWARE-COMPATIBILITY.md#implemented-c2-app-policy-version-260).

### Reporting a TV

To report an unsupported or refused TV, open **Report a problem** in the app, press
**Make the full report** and scan the QR code with your phone. Without the app, run this
on the TV as root and paste the whole output into a GitHub issue:

```sh
curl -fsSL https://raw.githubusercontent.com/josippapez/dts_restore_plus/main/webos25/restore/report-tv.sh | sh
```

`report-tv.sh` is read-only: it writes nothing but a scratch file in `/tmp` that it
removes, and it gives up on any read of LG's audio driver after 5 seconds. Reading LG's
HDMI audio status adds a few lines to the kernel log. It prints the
loader/ABI, GStreamer and identity values, the stock plugin hashes, any existing
install, what the live registry loads, the profile the app would pick, the app, service,
boot and eARC route logs, LG audio sink, output setup and DSP crash lines, the eARC and
HDMI input state, and the DTS-HD kernel module's state with its kernel log lines. It also
prints `KERNEL_RELEASE` (`uname -r`), which decides whether the kernel module in
[`kmod/`](kmod/README.md) can support the TV. Run it right after the problem, before a
restart: the route log and the kernel log start over at every boot.

## How it works

### Folder layout

- `restore/` — the CLI tool: prebuilt decoders (`out/`, `truehd-out/`) + container
  demuxers (`demux-out/`) + `install.sh`/`uninstall.sh` + the `build*.sh` scripts to
  rebuild them (Docker).
- `app/` — the "DTS Enabler" webOS homebrew app (GUI enable/disable/uninstall).
- `docs/` — design notes (`MULTI-MODEL.md`), firmware evidence and proof labels
  (`FIRMWARE-COMPATIBILITY.md`), the target-detection probe (`detect-target.sh`),
  background (`WEBOS25-DTS.md`), and `experimental/`.

### Root cause (verified on-device)

LG ships webOS 25 with **no DTS decoder and no TrueHD decoder**, and:

- **DTS:** `matroskademux` re-tags the MKV DTS track as
  `audio/x-unknown, codec-id=(string)A_DTS` (raw DTS bytes preserved). There is
  no `dts_audiodec` / `avdec_dca` to decode it.
- **TrueHD:** LG's `libgstlibav.so` is built **without** the TrueHD/MLP
  decoders, and its HW audio path (`audiooutputd`) does not handle TrueHD.

**The crux — integer PCM only:** LG's `audiosink` accepts only integer PCM
(S8..S32), **no float**. A decoder that emits `F32LE` is negotiated and then
**silently dropped** (no audio, no error). Both fixes therefore produce/keep
**S32LE**:

- `dtsdec` is patched to convert its decoder's output to **S32LE** (clamped). Since
  webos25-2.43 that decoder is ffmpeg's `dca`, linked in statically, not libdca.
- `avdec_truehd` already emits native **S32** PCM, so it works as-is.

### Target ABI (the other crux)

- LG C5, OLED77C51LA, chassis o22n3, webOS 10.3.1 "Rockhopper".
- Kernel is aarch64, but the **GStreamer userspace is 32-bit ARM, EABI5
  soft-float** (`ld-linux.so.3`, `e_flags 0x05000200`) — Debian's `armel` port.
- glibc **2.35**, GStreamer **1.24.0**, glib 2.72.
- All shipped `.so` are armel soft-float with max GLIBC symbol `<= 2.35`.
  The legacy CX payload is also ELF32 ARM EABI5 soft-float, but targets GStreamer
  1.14 and is incompatible with this 1.24 runtime.

### How the fix works

Everything below is applied at boot by the canonical `init_dts25.sh` (installed
verbatim and symlinked from `/var/lib/webosbrew/init.d/restore_dts25`):

1. **DTS decoder** — the patched `dtsdec` (sink caps widened to also accept
   `audio/x-unknown, codec-id=A_DTS`; output S32LE; ffmpeg's `dca` decoder linked in
   statically, so nothing else is bundled) is staged in `/var/lib/webosbrew/dts25/`.
   `decodebin`/`decproxy` autoplug it directly onto LG's retagged stream.

2. **TrueHD decoder** — our `libgstlibav.so` (with `avdec_truehd`/`avdec_mlp`)
   + minimal ffmpeg libs are staged in `/var/lib/webosbrew/truehd/{,libs/}`, and
   our libgstlibav is **bind-mounted over** LG's TrueHD-less
   `/usr/lib/gstreamer-1.0/libgstlibav.so` (name-dedup would otherwise pick LG's).

2c. **Container demuxers (mp4/ts/m2ts DTS)** — patched `libgstisomp4.so` and
   `libgstmpegtsdemux.so` (built with `dca=true` **and** `dts_support` defaulting
   TRUE) are staged in `/var/lib/webosbrew/demux25/` and **bind-mounted over** LG's
   `/usr/lib/gstreamer-1.0/libgst{isomp4,mpegtsdemux}.so` **before** the registry
   regen, so the demuxers emit `audio/x-dts` for mp4/ts/m2ts instead of an
   untargetable fourcc. Video pads (H.264/HEVC/DV) are untouched. A patched
   `libgstmatroska.so` is staged and bound the same way; with the patched
   `libgstisomp4.so` it plays Dolby Vision profile 7 in MKV and MP4 (see
   "Dolby Vision profile 7 (MKV and MP4)" below).

3. **Codec capability** — `TRUEHD` + `MLP` audio-codec objects are added to
   `/etc/umediaserver/device_codec_capability_config.json` so `umediaserver`
   allocates a decoder resource for those codecs. Applied by bind-mounting an
   **edited copy** over the original.

4. **The rank lever (key for TrueHD)** — `avdec_truehd=310` and `avdec_mlp=310`
   are added to the `[sw_decoder]` section of `/etc/gst/gstcool.conf`, so LG
   autoplugs the **SW** decoder instead of its HW path. Applied by bind-mounting
   an edited copy.

4b. **`adecswitch` (same-family stream-switch bin)** — `libgstadecswitch.so`
   (compiled rank 320) is staged in `/var/lib/webosbrew/dts25/` alongside
   `dtsdec`. `gstcool.conf` gets `adecswitch=320` in `[rank]` and `adecswitch=0`
   in `[sw_decoder]` (see "Where it is ranked" below). It fronts Dolby
   (AC-3/E-AC-3), TrueHD/MLP and DTS caps ahead
   of `decproxy` (rank 300) so `decodebin3` keeps one bin across a same-family
   stream switch instead of tearing the hardware decoder down mid-switch, while
   still handing Dolby off to `decproxy` for the actual decode. Because uMS sends
   the `acquired-resource` grant only once per pipeline, and stock `decodebin3`
   used to earn a re-grant by removing and recreating the decoder, the bin caches
   that event and replays it into every `decproxy` it plugs later; without the
   replay a Dolby decoder created after a track switch stays a `fakeadec` puppet,
   emits nothing and stalls the pipeline.
   It also corrects LG's label for a Blu-ray style Dolby Digital Plus track (a
   Dolby Digital core plus a DD+ extension, as on the Dolby Atmos demo discs). LG
   has such a track as plain `ac3`, asks the receiver link for Dolby Digital and
   ends up sending stereo PCM, with or without this tool. For a few seconds after
   each Dolby track starts, the bin looks at LG's label and rewrites `ac3` with
   Atmos (which plain Dolby Digital cannot carry) to `eac3`, so LG passes the DD+
   Atmos bitstream through. The track still starts as PCM for a moment.

   **On LG's own chips, a `decproxy` is never taken to NULL while playback is running.** Switching
   away from Dolby parks it instead: unlinked and locked, but still alive and
   still owning its DSP decoder, and the next switch back reuses it. Taking one
   to NULL takes over a second on a C5, and any flush landing inside that window
   kills audio DSP0 in `eform_flush()` — which a seek does, and so does the video
   sink, which forces a pipeline flush whenever the video codec changes while
   PAUSED. Parking removes that operation from playback entirely rather than
   trying to time it; the parked decoder is released when the bin leaves PAUSED.
   A live `decproxy` absorbs a flush without complaint.

   **On Realtek TVs it is taken down instead.** There LG's Dolby decoder plays on
   the audio DSP itself, and while it exists LG's sink overwrites all PCM with
   silence, ours included. So the bin destroys the `decproxy` before our decoder's
   sound arrives, as LG's `decodebin3` does, and clears the mode the sink checks:
   [Realtek tunnel mode](docs/FIRMWARE-COMPATIBILITY.md#realtek-tunnel-mode-silences-software-decoders).

   **Where it is ranked.** LG applies `[rank]` and then `[sw_decoder]` once per
   process, and only its `playbin3` player (`GenericPipeline` in `libpf`) applies
   `[rank]` a second time. With `adecswitch=320` in `[rank]` and `adecswitch=0` in
   `[sw_decoder]`, the bin is ranked in those pipelines and nowhere else. It must
   stay out of LG's static players, which web apps use for MSE audio (HBO Max,
   Disney+): they create the top-ranked decoder for the codec themselves and hand
   it the audio resource as a property, and they set `decproxy` to rank 0 for
   that reason. At rank 320 everywhere, the bin was picked there for AC-3 and
   E-AC-3, its inner `decproxy` waited for a grant nobody sends, and playback
   hung at the start. Checked on a C5 (33.31.68) with an MSE page in a web app:
   E-AC-3 and AC-3 hang at 0 s without the two lines and play with them, and file
   playback still goes through the bin.

   `[rank] adecswitch=0` is the kill switch: it reverts to stock `decodebin3`
   behaviour without touching the boot script. TrueHD passthrough needs the bin.

5. **Registry** — the media GStreamer registry is regenerated (with
   `LD_LIBRARY_PATH=/var/lib/webosbrew/truehd/libs` and a plugin path that
   includes `/var/lib/webosbrew/dts25`) so it contains `dtsdec`, `avdec_truehd`
   and `adecswitch` alongside the container demuxers, then written to
   `/mnt/flash/data/gst_1_0_registry.arm.bin`. See "Compatibility gate,
   reversibility, and self-heal" below for exactly what gates that write.

### Per-codec status

| Codec        | Element        | Output | Status on LG C5                 |
|--------------|----------------|--------|---------------------------------|
| DTS / DTS-HD | `dtsdec` (patched) | S32LE (up to 7.1) | **Verified, persistent** |
| TrueHD       | `avdec_truehd` | S32LE (up to 7.1) | **Verified, persistent** |
| MLP          | `avdec_mlp`    | S32LE  | Enabled alongside TrueHD        |

**Container support:** **MKV, `.mp4`, and `.ts`/`.m2ts` are all supported** for DTS. LG ships
`qtdemux`/`tsdemux` with DTS demuxing compiled out *and* gated behind a runtime `dts_support`
property that defaults FALSE — so stock mp4 DTS came out as untargetable `audio/x-gst-fourcc-dtsc`
and `.ts` DTS didn't route. The fix rebuilds those two demuxers from LG's webOS-25 source with
`dca=true` **and** a 2-line patch flipping `dts_support` to default TRUE
(`qtdemux.c` / `tsdemux.c`), staged in `restore/demux-out/` and bind-mounted by the boot hook.
Verified on the C5 against **real Blu-ray DTS-HD MA content**: a 5.1 `.ts` sample decodes to
`audio/x-raw, S32LE, 6 channels (FL FR FC LFE RL RR), 48000 Hz`, an `.mp4` (dtsc) decodes to PCM,
and normal AAC mp4 playback is unaffected. Since webos25-2.43 `tsdemux` also passes PES
substream **0x72** (the DTS-HD extension) instead of only the 0x71 core, so DTS-HD MA in
`.ts`/`.m2ts` decodes lossless: bit-exact against desktop ffmpeg on the C5.

**TrueHD containers:** MKV, `.mp4`, `.ts` and `.m2ts`. TrueHD in
MPEG-TS needed its own fix: separately from DTS, LG wraps the BluRay TrueHD stream-type case
in `tsdemux.c` in `#if 0` and falls through to `goto done`, so stream_type `0x83`
(`ST_BD_AUDIO_AC3_TRUE_HD`) was silently dropped and the pad never exposed. What actually
decoded was the **AC-3 compatibility substream carried on the same BD PID** — which is why
TrueHD in `.ts`/`.m2ts` "played fine" while not being TrueHD at all. LG's own comment gates it
on *"until we have ability to decode this codec"*, and this payload ships `avdec_truehd`, so
`build-demux.sh` un-`#if-0`s the case (the `target_pes_substream = 0x72` inside it is what
selects the TrueHD substream over the AC-3 core). Verified on the C5: a real BD m2ts carrying
TrueHD 5.1 + AC-3 previously exposed only the AC-3 tracks, and now reports
`audio: Dolby TrueHD, Channels: 6 (FL FR FC LFE SL SR)` decoding to
`audio/x-raw, S32LE, 6 channels, 48000 Hz` — the side-pair channel mask (`0x0c0f`) rather than
AC-3's rear-pair (`0x003f`) proving it is the TrueHD substream. DTS in `.ts`/`.m2ts` re-checked
unchanged.

For MP4, the patched `qtdemux` exposes `mlpa` tracks as framed TrueHD. It accepts
`moov` boxes up to 128 MiB and compacts compatible TrueHD sample tables within the
existing sample-index memory limit while preserving declared sync points.

**Caveats (honest):**
- **Discrete 5.1 reaches LG's sink — confirmed in real playback, no downmix in the pipeline.**
  Measured on a real C5: `dtsdec` emits native discrete 5.1 (6 channels of distinct content) as
  S32LE/48 kHz — with libdca, within ~0.1–0.2 dB per channel of a reference core decoder; since
  webos25-2.43 (ffmpeg `dca`), bit-exact against desktop ffmpeg. During actual
  Media-Player playback the GStreamer debug log shows LG's `audiosink` negotiating
  `audio/x-raw, S32LE, 48000, channels=6` (its sink pad advertises `channels=[1,10]`), so full 5.1
  PCM is delivered end-to-end to LG's audio HAL — there is **no stereo downmix anywhere in the
  GStreamer path** (unlike the CX/upstream tool, which force-downmixes to 2.0). A BD-LPCM re-frame is
  therefore **not needed** to reach a multichannel sink. **The only remaining variable is the TV's
  own output stage:** internal speakers fold 5.1 into the built-in array, while **HDMI eARC to an AVR**
  carries the multichannel PCM subject to the "Digital Sound Output" setting. Optical/S-PDIF is a
  two-channel PCM link, so it cannot carry 5.1 from a decode-to-PCM path at all — eARC is the only
  multichannel PCM route out (over optical, the app's **DTS** choice sends the DTS 5.1 core as a
  bitstream instead). Confirm 5.1 on an AVR's input display; this half is the TV's routing, not
  something this project measures.
- **DTS-HD:** since webos25-2.43 `dtsdec` uses ffmpeg's `dca` decoder, which decodes DTS-HD MA
  **lossless** (XLL), DTS-HD HRA (XBR/X96), 7.1, 96/192 kHz and DTS Express, not just the 5.1
  core. Verified on a C5: DTS-HD MA 5.1 in `.mp4`/`.ts`/`.m2ts` and a DTS-HD MA 7.1 MKV
  (8 channels) decode bit-exact against desktop ffmpeg. DTS:X objects are not rendered (see
  the badge caveat below). Before 2.43, libdca decoded the core only.
- **TrueHD Atmos:** the **full base bed decodes** — measured on a C5, a real
  `Dolby TrueHD + Dolby Atmos` 7.1 MKV yields `audio/x-raw, S32LE, 48000, channels=8`
  (`channel-mask=0x0c3f`) with no substream or downmix warnings. Only the **object layer** is
  dropped, which no open decoder renders.
- **No object audio in software decode.** The decoded DTS or TrueHD bed does not
  produce the Dolby Atmos or DTS:X badge. TrueHD passthrough can instead signal
  Atmos through the MAT carrier caps on the verified sink builds, on the native ES route only. See
  [TrueHD Atmos notification](docs/PASSTHROUGH.md#truehd-atmos-notification).

### Dolby Vision profile 7 (MKV and MP4)

**Profile 7 playing as HDR10 is expected.** That is what LG's own player does with profile 7
in MKV and MP4. We turn on Dolby Vision for profile 7 only on firmware whose Dolby Vision
library (`/usr/lib/librpu_m.so`) we have tested. Everywhere else, and on any TV with the app
turned off, profile 7 plays as HDR10, as it would without this project. The app shows which
one a TV gets under More settings > Technical details > Dolby Vision profile 7. To get a firmware
added, open an issue with the app's full report, which includes that library's hash.

Stock LG `matroskademux` plays a Dolby Vision **profile 7** MKV (UHD Blu-ray) as plain
HDR10: it returns early with *"Dolby Vision profile 7 is not supported, but can play as
HDR10"*. `build-demux.sh` rebuilds `libgstmatroska.so` from LG's webOS-25 source with that
gate folded into the profile ≤ 7 / `dvcC` branch, and with the `BlockAdditionMapping`
parser reading the DOVI config only from a `dvcC`/`dvvC` mapping — UHD-BD remuxes carry a
second `hvcE` mapping (the enhancement layer's HEVC config) whose bytes otherwise overwrite
the profile and break playback.

Verified on a C5 in LG's Media Player: P7 MEL and P7 FEL MKVs show the **Dolby Vision**
badge with correct colours; P8.1 and P5 MKVs still play as Dolby Vision with Atmos; TrueHD
and DTS in MKV are unaffected.

- DV comes from the **base layer + RPU metadata**. On firmware with a supported native
  RPU library, the HEVC parser disables the FEL residual request for this playback path
  and keeps the profile 7 signalling. A FEL mapping is designed for the base layer plus
  the residual, so the parser also sets it to identity, as `dovi_tool -m 2` does
  (issue #88). MEL keeps its mapping.
- **Only where that parser runs.** The boot script writes `/run/dts25/p7-dv` once the
  parser is bound, and the three demuxers signal profile 7 as Dolby Vision only while that
  file exists. Without it (an RPU library the parser was not tested with, such as a C3 on
  43.21.71) profile 7 plays as HDR10, as on a stock TV, instead of washed out or with bars.
- **MP4 too (since webos25-2.44):** `qtdemux.c` has the same gate, folded the same way in
  `libgstisomp4.so`. It reads the DOVI config only from the `dvcC`/`dvvC` box, so the MKV
  `hvcE` fix has no MP4 counterpart. Verified with P7 MEL/FEL MP4s (DV badge, sound), a P8.1
  MP4 (still DV) and DTS in MP4 (still decodes).
- With normalization active, each P7 stream starts with a full-frame active area and
  applies its own RPU offsets. On an LG G3 (firmware 33.31.68), P7 FEL played after
  a cold boot and after P5, P8 and P7 MEL titles. Tests covered single-layer MKV
  and dual-layer MP4, along with Dolby Vision, HDR10 and SDR in the USB player and
  web apps. Audio decoding and passthrough worked. The earlier parser also cleared
  inherited letterbox offsets when switching to a full-frame P7 title. See the
  [demux build report](restore/demux-out/BUILD-REPORT.txt) for the tested artifact.
- **Full-frame Dolby Vision (opt-in, issue #89).** Some TVs dim what falls outside the L5
  active area. A release cropped to the picture that keeps the master's L5, or one whose L5
  stays at 2.39:1 while the picture opens up, then shows dimmed bands over real picture.
  While `/var/lib/webosbrew/dts25/dv-l5-full` exists when a stream starts (More settings >
  Full-frame Dolby Vision), the parser writes every L5 active area as the full frame and
  also rewrites profile 8 RPUs. Letterbox bars are black either way. Without the flag
  nothing changes. On a C2 (43.22.27), a P8 IMAX encode cropped to 3840x2016 with L5
  top/bottom 72 lost its bands with the flag and showed them again without it.
- **Dolby Vision MKVs as HDR10 (opt-in, issue #104).** While
  `/var/lib/webosbrew/dts25/dv-hdr10` exists when a stream starts (More settings > Play
  Dolby Vision MKVs as HDR10), our MKV reader leaves the Dolby Vision caps fields off
  profile 8.1 (compatibility id 1) and profile 7 (id 6) tracks, so LG plays their HDR10 base
  layer. Profile 5 has no HDR10 base layer and stays Dolby Vision, as do 8.2 and 8.4.
  MKV only; MP4 and TS are not changed. Without the flag nothing changes.
- **Known issue:** with the stock HEVC parser, a P7 **FEL** MKV or MP4 on a C5 could
  start with a green/blue tint after hours of uptime. Replay or a reboot cleared it.
  This can still happen when normalization fails and the parser passes through the
  original RPU.

## Optional features

### Show DTS tracks in apps (separate opt-in)

Some apps decide whether to offer a DTS track from a capability string the TV
reports, `tv.model.edidType`, rather than from what the pipeline can decode.
Stremio hides DTS outright unless that string mentions `dts` (it reads the key
over `luna://com.webos.service.config`), and Kodi 22 uses the same key for
`SupportsDTS()`. On a C5 it reads `TrueHD`, so DTS tracks never appear even with
the patch active and working.

Kodi 22 is the exception: with `dts` in the key it stops converting DTS to AC-3 and
hands it to LG's player, and playback doesn't start (a G5 on webOS 26, issue #66).
Leave the switch off for Kodi. Kodi 21 doesn't read the key.

On webOS 26, LG's config service refuses `tv.model.edidType` to web apps (error -6,
seen on a G5 on 43.21.77), so the opt-in can't reach apps that run as web pages there.
The app says so under the switch on webOS 26.

The app's **Show DTS tracks in apps** card flips it to `TrueHD+dts`, or to `ac3+dts` on
sets that report `ac3` (a UR7500 does). It is deliberately **not** part of Enable and
defaults to off.

**HDMI inputs keep their stock audio list (gate 48).** LG's `eim` builds the EDID for
every HDMI input from the same value, so on its own the opt-in adds DTS and DTS-HD to
all of them. The TV cannot decode DTS that arrives over HDMI: measured on a C5, a Google
TV Streamer then sent a DTS 5.1 track as DTS and the TV stayed silent. So while the
opt-in is on, and the factory edidType has no `dts` (gate 49: a TV that ships with it
keeps it on its inputs), `eim` preloads `libedidaudio.so` (`src/edidaudio.c`, built by
`build-edid.sh`), which makes LG's EDID builder use the edidType without `+dts`. The
HDMI EDIDs come out byte-identical to stock while apps still see `TrueHD+dts`. It is
loaded through `/var/systemd/system/env/eim.env`, which LG's unit already reads, so it
is there from boot. The hook only remaps when it finds LG's own edidType table in
`libhdmi-conn-protocol` and leaves any other build alone; the app then says HDMI devices
are still told about DTS. Turning the opt-in on or off restarts `eim` once (LG's
`arccontroller` restarts with it). A device that was already plugged in sees the change
after a replug or a TV restart.

**How it is set (gate 47, app 2.7.65).** As root, through configd's own `setConfigs`
— the same way the [LG G5 DTS project](https://github.com/dakenf/lg-g5-dts) sets it.
The change is live and nothing restarts: measured on a C5, configd, `audiooutputd`,
`arccontroller` and `audiod` kept their pids. The app's own service identity may not
call `setConfigs` (`configd.internal`), so the app runs it through the boot script's
`W25_APPDTS=on|off` mode on the Homebrew exec bridge. `luna-send` prints its reply only
to a terminal, so the script wraps it in `script(1)`.

configd keeps the value as a user override in `/var/preferences/configd_factory_db.json`
and applies it again at every boot; the boot hook re-applies it too while the marker
`/var/lib/webosbrew/dts25/appdts.enabled` exists. **Turn off** and **uninstall** set the
factory value back (read from `/tmp/var/run/tvconfig/lls/factorydb.json`) and delete
that override file when our key is all it holds.

**Every attempt reports its outcome.** A toast says whether DTS tracks turned on or
failed and why. The same line goes to `/var/lib/webosbrew/dts25/appdts.last` (shown in
the app as "Last attempt") and to a 50-line history in
`/var/lib/webosbrew/dts25/appdts.log`.

**Why the old method is gone.** Up to app 2.7.64 the boot hook bound an edited
`factorydb.json`, patched `configd_db.json` and restarted configd. That restart killed
`audiooutputd` and could orphan the main audio port, so the TV could lose its sound,
volume keys or Home and Mute buttons until the next restart (issue #5), and it needed a
reboot to apply. After updating the app, press Turn on once so the TV gets the new boot
script; the next restart clears what the old method left.

### DTS:X to an eARC receiver (opt-in, issue #51)

Some receivers play DTS:X but list DTS-HD without the DTS:X bit. An LG SN8Y lists
`5f5401`, so LG mixes DTS:X on its way to eARC (Sndout EARC Outputtype `2,10,0,0,1`)
and the soundbar gets no DTS:X. With the bit set (`5f5403`), LG picks DTS:X itself
(`2,11,0,0,0`) for any source.

The app's **DTS:X to an eARC receiver** card turns it on. It copies `libearcdtsx.so`
(`src/earcdtsx.c`, built by `build-edid.sh`) to `/var/lib/webosbrew/dts25/`, writes
`/var/systemd/system/env/arccontroller.env` with an `LD_PRELOAD` for it, and restarts
`arccontroller`. The library sets the bit on the receiver's DTS-HD SAD in the one
`VIDIOC_G_EXT_CTRLS` reply arccontroller reads it from, so no LG file changes and
nothing depends on one firmware build. Its verdict goes to `/run/dts25/earcdtsx`:
`dtsx 5f5401->5f5403`, `off: the receiver lists no DTS-HD`, or `waiting: no capability
data from the receiver`. The env file persists, so arccontroller has the hook from boot.

It is separate from Enable and shows on any TV whose arccontroller unit reads that env
file, TVs with LG's own DTS decoder included. Turn off and Uninstall remove the env file
only when it is the app's, then restart arccontroller. Verified on a C4 (OLED77C47LA,
33.31.68 and 43.21.96) with an SN8Y. On a C5 the hook loads and reports `waiting` with
no receiver attached.

**MAT for an Xbox (experimental, issue #104).** An Xbox offers Dolby Atmos for home
theater only when the HDMI input's TrueHD SAD has bit 0 of byte 3 set (MAT). On Pass
Through LG copies the receiver's TrueHD SAD to the HDMI inputs, and a Samsung Q700A
lists `677f00`, so the Xbox refuses Atmos. On Auto the inputs get LG's own `670407` and
the Xbox offers it. The app's **Dolby Atmos for HDMI devices** switch, under the DTS:X
one, writes `/var/lib/webosbrew/dts25/earc-mat` and restarts arccontroller, and the
library also sets that bit. It needs the DTS:X switch on, and turning that off removes
the file too. The verdict gets a second line: `mat 677f00->677f01` or `mat: the receiver
lists no TrueHD`. Verified with the file on a C2 (33.31.68) with a Q700A: an Xbox Series X
and a PS5 Pro on an HDMI input both offered Dolby Atmos on Pass Through, and the bar
showed Dolby Atmos.

The library needs only `GLIBC_2.4` symbols, because the switch also shows on webOS 6: a
C1 on 03.53.45 has glibc 2.28, and a build that needed `GLIBC_2.34` never loaded there.
The C1's arccontroller reads the receiver's capability data with the same control
(`0x0098B901`, 268 bytes, CDS at byte 8), so the hook applies there too. That the C1
then passes DTS:X unmixed is not tested yet.

### Send DTS to a receiver (passthrough, opt-in)

LG sends any non-Dolby PCM to an ARC/eARC or optical receiver as a 2-channel 16-bit
copy, so decoded DTS 5.1 reaches a receiver as stereo. Picking **DTS** in the app's
**Sound to your receiver** makes `dtsdec` send the DTS core as IEC 61937 inside that 16-bit stereo stream
instead of decoding it, and the receiver decodes real DTS 5.1. Tested on a G2 with a
Denon AVC-X3800H over eARC: the receiver showed DTS in Plex Direct Play and in the
Media Player, through seeking, pausing and volume changes. Also tested over optical
(S/PDIF) on a 55UA73006LA (webOS 10.3.2, firmware 33.31.80): the receiver showed DTS 5.1.

- **Only to a receiver.** `dtsdec` passes through only while the TV sends sound to
  `external_arc` (ARC/eARC) or `external_optical` (optical) with Digital Sound Out on
  Pass Through or Auto. On the speakers, or any other output, it decodes as before. If the
  output changes to the speakers or any other output during a video, the rest of that
  video is silent rather than noise. Switching between ARC/eARC and optical keeps the
  DTS core going; a full DTS-HD stream decodes for the rest of that video instead.
- **Optical carries the core only.** S/PDIF has the bandwidth for the DTS 5.1 core and
  nothing more: DTS-HD MA, DTS:X and TrueHD need eARC.
- **Core by default.** The experimental **DTS-HD and TrueHD** eARC choice uses
  LG-managed routing on an exact allowlist of LG audio sink builds
  (`w25_pt_sink_verified` in `restore/init_dts25.sh`: five builds). Reported working:
  a C2 with a Samsung Q995GF (DTS-HD and TrueHD; the code does not say which listed build that is); a G2
  (OLED55G26LA, 33.22.95) with a Denon AVR-S770H (DTS-HD and TrueHD 7.1 bitstream); a G3
  (OLED77G36LA, 33.31.68) with a Marantz receiver (TrueHD Atmos reported by the tester); a C3
  (OLED55C32LA, 43.21.71, webOS 26) with a Denon DHT-S517 (TrueHD Atmos); a G5
  (OLED65G56LS, 43.21.77, webOS 26) with a Sonos Beam Gen 2 (TrueHD 5.1, 7.1 and Atmos);
  and the same model on 43.21.96 with a Sonos Beam Gen 2 (TrueHD bitstream, reported by
  its owner (issue #53) — DTS was decoded on the TV there, so 43.21.96 has no DTS-core
  passthrough report); and a C4 (OLED83C47LA, 43.22.04, webOS 26) with a Denon AVR-X4400H
  (DTS-HD MA and TrueHD Atmos, issue #98).
  Separately, a CS (33.31.68) with a Samsung HW-Q930F played DTS, DTS-HD and DTS:X
  demos with app 2.7.71 or later (discussion #17).
  On any other sink build the boot script does not write `/run/dts25/sink-ok`, the app
  reports "This TV's LG audio sink build is not on the tested list", and HD is refused
  (core and decode still work). The only things that read `/run/dts25/sink-ok` are the app's readiness check and the
  plugin, and they test only that the file exists. A second press on **DTS-HD and TrueHD**
  writes `/var/lib/webosbrew/dts25/try-untested-sink`, and while it exists the boot script
  writes `sink-ok` for any sink build it can hash. That is untested. It lifts only the sink
  list: the kernel module keeps its own refusals. Picking DTS or Off, or Remove, deletes it.
  Other TV/receiver combinations are unverified.
- **Receivers without DTS-HD.** The boot script follows arccontroller's `getARCState` and
  writes the marker `/var/lib/webosbrew/dts25/decode-dts` when the receiver's audio
  descriptors have no DTS-HD (format code 11), and removes it when they do. An empty list
  (no receiver, eARC not up yet) keeps the last decision. With **DTS-HD and TrueHD** picked,
  the marker makes `dtsdec` decode every DTS track while TrueHD still goes out as a
  bitstream. It is read when a DTS track starts, so it applies from the next video.
  Without it, the marker does nothing and the DTS core passes through.
  Some receivers play DTS-HD without listing it (a Samsung HW-Q70T plays DTS:X and lists
  none, issue #71) and their list cannot be told from a Sonos Beam Gen 2's. The app's
  **My receiver plays DTS-HD anyway** switch (off by default, shown with DTS-HD on) writes
  `/var/lib/webosbrew/dts25/rx-plays-dtshd`. While it exists the watcher never writes
  `decode-dts` and removes it, so DTS-HD goes to the receiver. The DTS:X hook above does not
  help such a receiver: it only sets a bit on a DTS-HD descriptor the receiver already lists.
- **Receivers without any DTS.** The same watcher writes `/var/lib/webosbrew/dts25/rx-no-dts`
  when the list has no DTS of any kind (a Klipsch Flexus Core 200, issue #59). DTS is then
  decoded on the TV with only **DTS** picked too, and the route log says `dts: decoding, only
  TrueHD goes to the receiver`. The list comes from the HDMI ARC receiver, so the marker holds
  only while the sound output is HDMI ARC: on optical it is removed, and it is read again
  when the output returns to HDMI ARC (issue #94).
- **Videos only.** LG applies −3 dB / +3 dB to audio-only files (music), which breaks
  the bitstream, so an audio-only DTS file can come out as loud noise.
- **Loud noise on webOS 26.** Testers on a C5 and a G5 (43.21.77, Sonos Beam Gen 2) got
  noise instead of DTS, cause not known yet, and nobody has reported it working there. The
  app warns about it on webOS 26.
- **48 kHz, 16-bit DTS core** (every DTS track in MKV, MP4 and TS). Anything else is
  decoded.

How it works: the marker `/var/lib/webosbrew/dts25/passthrough` turns it on. A watcher
started by the boot hook (and by the app's toggle) keeps
`/run/dts25/sound-output` as `<pid> <soundOutput> <soundOutputDigital>` from a
`getSystemSettings` subscription. `dtsdec` reads it when a stream starts and once a
second after that, and treats a missing file or a dead watcher as "not a receiver".
`/run` is root-only, so nothing else can claim a receiver is attached. The settings
service reports Digital Sound Out as `auto` until playback starts even when Pass
Through is selected, which is why Auto counts too. The bursts match
`ffmpeg -c:a copy -f spdif` byte for byte (`src/test/test-iec61937.c`).

### Make-up gain + DRC (DTS/TrueHD quieter and less dynamically managed than native)

Both custom decoders now apply a tunable make-up gain so DTS/TrueHD match LG's
native AAC/AC-3/Atmos loudness, **plus** a dynamic range compressor (DRC
presets Off/Light/Medium/Night) and a dialogue (centre-channel) boost that
mirror LG's own Dolby DRC parameter model — LG's DSP applies Dolby Line-mode
DRC to native content by default but none to DTS, which is the real reason
dialogue is harder to follow on DTS/TrueHD than on native Atmos. All of it is
tunable from the app, no rebuild needed — including an **in-app A/B compare**
that renders the bundled DTS sample twice (DRC off vs. your saved settings)
and reports a measured dB delta, so you don't have to trust your ears alone.
See
[`docs/WEBOS25-DTS.md#loudness--make-up-gain`](docs/WEBOS25-DTS.md#loudness--make-up-gain)
for the mechanism (including the DRC model and the LG evidence behind it) and
[`restore/TUNING-RUNBOOK.md`](restore/TUNING-RUNBOOK.md) for the by-ear tuning
steps and the test/rebuild/verify/release loop.

*(To rebuild the binaries instead of using the bundled ones, see
`restore/build.sh` (DTS) and `restore/build-truehd.sh` (TrueHD) — requires Docker.)*

## Safety

### Compatibility gate, reversibility, and self-heal

**Verified TV sets.** Before binding anything, both the boot hook and Enable check the
live md5 of the three stock plugins we shadow (`libgstlibav.so`, `libgstisomp4.so`,
`libgstmpegtsdemux.so`) against a table of verified sets keyed on those hashes plus the
GStreamer major.minor version:

| Set | GStreamer | stock `libgstlibav.so` md5 | stock `libgstisomp4.so` md5 | stock `libgstmpegtsdemux.so` md5 |
|---|---|---|---|---|
| LG C5 OLED77C51LA (webOS 10.3.1) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `57fe57060774f248c05af5a411fc9a8f` | `9b84a95cf29bc025553c7dee829b7cc1` |
| LG G5 OLED77G55LW (webOS 10.3.1) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `57fe57060774f248c05af5a411fc9a8f` | `9b84a95cf29bc025553c7dee829b7cc1` |
| LG G3 OLED77G36LA (webOS 10.3.1, firmware 33.31.68) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG G2 OLED77G26LA/OLED77G29LA (webOS 10.3.1) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG C2 OLED55C21LA (webOS 10.3.1) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG CS OLED55CS6LA (webOS 10.3.1) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG C4 OLED77C4PUA (webOS 10.3.1, firmware 33.31.69) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG UR7500 43UR7500PSC (webOS 10.3.1) | 1.24.0 | `73e01f3d1ed9d9feb95f1260bfdda2f9` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG G5 OLED77G54LW (webOS 11.2.0) | 1.24.10 | `cb40b8b3bcda13d2c5a662762f8ff1b2` | `8fa3f7b96a045765a28a62011ff02a66` | `fc717f70284deebecd4a1ea1254617e7` |
| LG C5 OLED65C5PUA (webOS 11.2.0) | 1.24.10 | `cb40b8b3bcda13d2c5a662762f8ff1b2` | `8fa3f7b96a045765a28a62011ff02a66` | `fc717f70284deebecd4a1ea1254617e7` |
| LG G2 OLED77G23LA (webOS 11.2.0) | 1.24.10 | `cb40b8b3bcda13d2c5a662762f8ff1b2` | `d4e37523bcd2b00c16fc8792d75e1ae4` | `66ac51a0c81efbb8a705d0c60ab62cfa` |
| LG G5 OLED65G56LS (webOS 10.3.0) | 1.24.0 | `3c8efc3a8af078f64d18fd2ce4f3ef71` | `18172fc834da68c7f31f36e46afbc5bd` | `2c7a44bc37a01a9f22adf93444467655` |
| LG G5 OLED65G56LS (webOS 11.2.0, firmware 43.21.96) | 1.24.10 | `b6bd548d7ce362613fff6674a4556b85` | `eb2eb413e1c7eb79e5b2410e8874c42b` | `a5faf1715dd48b1545bfdb2df8368925` |
| LG UA73 55UA73006LA (webOS 10.3.2) | 1.24.0 | `3697edfd5fbb50309c54d28f76b6fc6b` | `d79a311c3783a7498576b7a88c0c8a97` | `772fb3b29e224423035eec9e93615b23` |
| LG UT81 75UT81006LA (webOS 10.2.2) | 1.24.0 | `5cf50dcb495ff34ced38a6ed3798d87e` | `09d6385016be02c4552e719f3a01ef52` | `b0380d3c66d382c15504b81b09ff94bd` |
| LG C6 OLED77C62LA (firmware 43.21.79) | 1.24.10 | `6f65d9b227544502e89031d3f1fc7288` | `24a41b3fb814b8df8d87b4748d57541d` | `4c0ba70033691ff1c665f8c8356fd46f` |
| LG B5 OLED48B5PUA (firmware 43.22.72) | 1.24.10 | `4626c50fefd51be7df5ecef78241eab3` | `61cd58e420b151d168d8a53ac0a71c0e` | `ab6f349937c03ba95d0ebcfcb0d625e1` |
| LG B6 OLED55B62LA (firmware 43.22.31) | 1.24.10 | `c476594b0c6a0316e6b2027458547508` | `49aba4f6213ad4e7399e16f4a9b8f63a` | `510a75379cd8d22e56728c246326a1cb` |
| LG C4 OLED77C47LA (firmware 43.21.96), G3 OLED77G36LA (43.22.04), C2 OLED48C24LA (43.22.27) | 1.24.10 | `b6bd548d7ce362613fff6674a4556b85` | `fc669a9c2b03581fcb2f88654129989d` | `45eade4fe51301b9b736fe6789669018` |
| LG B3 OLED55B33LA (webOS 10.3.2, firmware 33.31.75) | 1.24.0 | `73e01f3d1ed9d9feb95f1260bfdda2f9` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |

A TV whose stock hashes are **not** in the table is refused by default — Enable/the boot
hook show the probed values so they can be reported for a future entry — with an explicit
two-step **"Try anyway (experimental)"** opt-in that applies the override only if the
payload's own dynamic dependencies actually resolve on that TV. This is deliberately **not**
a soname-equality check against stock: the verified C5's **stock** `libgstlibav.so` links
**ffmpeg 5.x** (`libavcodec.so.59`, `libavformat.so.59`, `libavutil.so.57`,
`libavfilter.so.8`, 145352 B, md5 `0fd6d65ac9e3a78b393a615eaff8ac0b`), while **ours** links
**ffmpeg 4.4** (`.58`/`.58`/`.56`/`.7`) resolved through
`RUNPATH=/var/lib/webosbrew/truehd/libs` — a check that demanded matching stock sonames
would reject the very TV the payload is verified on. Enabling therefore moves gst-libav's
software decoders from LG's ffmpeg 5 build to our ffmpeg 4.4 build.

**Firmware-drift stand-down.** `/var/lib/webosbrew/dts25/stock.fp` records, from the last time the
gate passed, the pristine hashes of the plugins we shadow **and** of the two live `/etc` files we
bind snapshots of (`device_codec_capability_config.json`, `gstcool.conf`). If a firmware update changes
any of them, the boot hook stands itself down — toast, nothing bound — instead of applying a payload
verified against a stock file the TV no longer has. The `/etc` pair is in there because those snapshots
are derived at install time and only change via OTA: without them, an update that rewrote only
`gstcool.conf` would keep the verdict `verified` while the hook quietly reverted LG's own config change,
system-wide, indefinitely. Drift is therefore evaluated **before** the verified-sets table match — the
table keys on the plugin hashes and cannot express `/etc` state, so "has this TV changed since we
recorded it" outranks "does this TV look like a known-good one". Protection engages from the first apply
under a build that records those keys; an older `stock.fp` that never had them does not read as drift.

`libgstmatroska.so` (shadowed for Dolby Vision profile 7) is recorded in `stock.fp` too, but it is
not a key of the verified-sets table above, whose rows predate it. It is drift-checked like the `/etc`
pair: an older `stock.fp` without it is not drift, and protection engages from the next unbound
measurement (the next boot or Enable).

**Registry commit gate.** After binding, the regenerated registry is only copied over
`/mnt/flash/data/gst_1_0_registry.arm.bin` if `dtsdec`, `avdec_truehd`, `adecswitch`,
`qtdemux`, `tsdemux`, **and** `matroskademux` all survive the scan; if any is missing, the
binds are dropped instead and the TV is left on its stock registry.

**Self-heal on removal.** Removing the payload (app or CLI) while still enabled no longer
leaves a dangling override: at the next boot, finding neither the app's install directory
nor `/var/lib/webosbrew/dts25/.cli-install`, the hook drops every bind, regenerates the
clean stock registry (the same routine `uninstall.sh` step 2b uses), removes the state
directories, and unlinks itself. `.cli-install` is written by `install.sh` so an SSH/CLI
install is never healed away by mistake; the app's Enable removes it, so whichever surface you last
used to manage the install is the one that owns it.

**A refused install reverts, it does not stop half-way.** Both installers drop existing binds before
they measure (so the fingerprints they read are pristine), which means a refusal on a TV that *was*
enabled would otherwise leave it with the binds gone but our registry still live. Every refusal branch
therefore stands the TV down properly — binds dropped, stock registry regenerated if one of ours was
live — and the message says what happened rather than claiming nothing changed.

**Disable and Uninstall can report a deferral.** Both are gated on the stock-registry rebuild
succeeding. If it fails, the app answers with `registryReverted: false` (and `uninstallDeferred: true`
where files were kept), the staged files stay put, and the UI says so instead of printing "registry
restored to stock" — because in that state our decoder may keep working until the registry is rebuilt.
`uninstall.sh` prints the same thing as `INCOMPLETE` and asks for a re-run. A revert that did not happen
is never reported as a clean one; the same applies to an override that could not be detached even
lazily, which surfaces as `unmountWarning`.

**Cleanup is deferred rather than half-done.** The heal regenerates LG's registry *first* and deletes
our files only if that succeeded. That regen is a cold-cache full plugin scan under `timeout`, running at
boot — the busiest moment on the box — and if it times out, deleting the plugins anyway would leave the
live registry pointing at files that no longer exist, which is exactly what broke other apps' audio on a
real C5 on 2026-07-23. So on failure the hook keeps the binds dropped, keeps the state, keeps itself
installed, toasts that cleanup was deferred, and retries at the next boot. `uninstall.sh` follows the
same rule: if it cannot rebuild a stock registry it says so loudly and leaves the files in place for a
re-run, rather than reporting a clean uninstall it did not achieve.

**An incomplete install is refused, not deleted.** Self-heal only fires when nothing owns the
install any more (no app directory *and* no `.cli-install`). A payload that is merely incomplete —
`libgstdtsdec.so` or `libgstlibav.so` missing — is a different case: the hook binds nothing, deletes
nothing and keeps the boot hook, so re-opening the app or re-running `install.sh` repairs it. It does
repair one thing: if a registry *we* wrote is still live while our plugins are gone (the `cp -f`
registry outlives our files, which is what broke other apps' audio on a real C5 on 2026-07-23), it
regenerates the stock registry. The two container demuxers stay **optional** — a build without
`demux-out/` is a normal MKV-only install, not a fault.

**Forcing from the CLI.** The app's two-step "Try anyway (experimental)" only ever offers itself for
an `unverified` verdict. The CLI equivalent is explicit:

```sh
FORCE=1 sh install.sh     # apply on an unverified set, recording forced=1 in stock.fp
```

Like the app, `FORCE=1` only ever applies to an `unverified` verdict — it can never override a
**drift** verdict (stock plugins changed since the last successful apply) or a GStreamer major.minor
change: both stand the install down unconditionally regardless of `FORCE`, which is the fail-safe
against a firmware update the payload was never checked against. That is not a dead end: Uninstall
removes `stock.fp`, so **Uninstall then Enable** puts the TV back into the `unverified` flow, where the
ordinary two-step opt-in applies — the same explicit consent, without a special case for drift. Reporting
the new fingerprints so the set can be added to the table is the durable fix.

**Read-only preflight.** `W25_CHECK=1 sh /var/lib/webosbrew/dts25/init_dts25.sh` runs the whole gate
and prints `VERDICT=`, `REASON=`, `LABEL=`, `CANFORCE=`, `LOADER=`, `LOADER_STAGED=`, `GST_MM=`,
`PRODUCT_ID=`, `WEBOS_RELEASE=` and the measured `MD5_*` values, without mounting, copying or writing
anything. (`REFUSED=`/`REASON=` are what the *apply* path prints when it stands down — don't parse for
`REFUSED=` in check mode.) `install.sh` and the app's Enable both use it rather than duplicating the
gate; the boot hook runs the same gate inline, from the same shared block. One caveat worth knowing:
the *installed* script is only rewritten by Enable or `install.sh`, so a TV enabled under an older app
keeps that script — and its verified-sets table — until Enable is pressed again. The app reports
`hookStale` when its embedded copy is newer than the installed one; pressing Enable refreshes it. The
installed script carries a gate-version stamp, and `detect`/`status` expose `hookStale`,
`hookStaleReason`, `hookGateVersion`, `appGateVersion`, `hookScriptInstalled` and `hookNewer`. The
comparison is numeric and directional: an installed script *newer* than the app (a CLI tarball ahead of
the Homebrew Channel, which is normal — the two tracks are independent) reports `hookNewer` and advises
updating the app, never "press Enable", because pressing Enable there would overwrite the newer gate
with the older one. A deliberately Disabled TV is not nagged either. The gate stamp shipped with this
release is `2`. The stamp is versioned
independently of the app version on purpose: a cosmetic app release must not invalidate a current hook,
and a gate change must not hide behind an unchanged app version. The app additionally md5-compares what
Enable *would* write against what is installed, so an un-bumped stamp is still caught.

**Reversibility, precisely.** Most of the mechanism above is a **bind-mount** over a stock
file, undone by Disable/Uninstall. Note a reboot does *not* disable anything: it drops the
mounts, then the boot hook re-applies them. Only Disable/Uninstall removes the hook. (A
half-applied Enable is the exception — its recovery marker survives, so the next boot
detaches and refuses instead of retrying.) The one exception is the GStreamer
plugin registry: it is written with a persistent `cp -f`, not a bind, so Disable/Uninstall
explicitly regenerate a clean stock registry from the pristine on-disk plugins to revert
it (`uninstall.sh` step 2b). A bind can also be **busy** at Disable time — on the C5,
`umount /usr/lib/gstreamer-1.0/libgstlibav.so` returns `target is busy` because
`WebAppMgr` (pid 3492) has it mapped live; the fallback is a lazy detach (`umount -l`), and
existing mappings finish out against our lib until a reboot clears them fully.

**System-wide reach is the point, not an accident.** The overrides sit at the rootfs
GStreamer plugin paths, so every app jail that maps them sees ours too — measured on the
C5: 27 jail-side binds per shadowed library (28 counting the rootfs one), and both
Netflix's and the browser's jail views hash to our libraries. That is DTS/TrueHD working
anywhere the media pipeline is used, which is the point of the app — not a leak.
Jail-side binds are deliberately left alone by Disable/Uninstall (detaching them would
break that jail's own view); a jail picks up stock again on its own next restart, or on a
TV reboot.

**Also:** the registry regen still runs in-process under `timeout` so a hung scan cannot
trip the Homebrew Channel failsafe, and every refusal/abort path posts a fail-safe toast
and `exit 0`s.

**Config overrides are generated on the TV at install time** by editing the TV's
own live `/etc` files (see below) — this package **ships no LG config file**.

## Building and maintaining

### Build

Both builds are reproducible Docker / cross-builds and print an ABI report
(ELF class, `e_flags`, `NEEDED`/`RPATH`, max GLIBC symbol) so you can confirm
soft-float `0x05000200` before deploying.

```sh
./build.sh          # -> out/libgstdtsdec.so                      (patched dtsdec + static ffmpeg dca)
./build-truehd.sh   # -> truehd-out/libgstlibav.so + libav*/libsw* (gst-libav + ffmpeg n4.4.4)
./build-demux.sh    # -> demux-out/libgst{isomp4,mpegtsdemux,matroska}.so   (container DTS, MP4/TS TrueHD, Dolby Vision P7)
```

`build.sh` needs Docker with arm64 emulation
(`docker run --privileged --rm tonistiigi/binfmt --install arm64` once).
`build-truehd.sh` runs inside `debian:11-slim --platform linux/arm64`. See
`src/gstdtsdec.c` (DTS patch) and `src/TRUEHD-BUILD.md` (TrueHD recipe notes).

The built `.so` artifacts are committed under `restore/out/` and
`restore/truehd-out/` so `install.sh` can deploy without a rebuild.

### Install (on the TV, as root)

Copy the `restore/` folder (with populated `out/` and `truehd-out/`) to
the TV, then:

```sh
sh install.sh
```

`install.sh` stages both payloads, **generates both config overrides by editing
the TV's live /etc files**:

- capability config: `awk` inserts the `TRUEHD` + `MLP` objects **after the DTSE
  entry** of `/etc/umediaserver/device_codec_capability_config.json`;
- gstcool: `awk` inserts `avdec_truehd=310` + `avdec_mlp=310` **right after the
  `[sw_decoder]` header** of `/etc/gst/gstcool.conf`;

writes the edited copies under `/var/lib/webosbrew/truehd/`, installs the
canonical `init_dts25.sh`, symlinks the boot hook, applies everything now, and
restarts `starfish-media-pipeline`. It is idempotent, guarded, logs to
`/tmp/dts25.log`, and always exits 0 (safe as a boot hook).

Remove everything with:

```sh
sh uninstall.sh     # unmounts all binds (capability, gstcool, libav, isomp4,
                    # mpegtsdemux — with a lazy-detach fallback if one is busy),
                    # regenerates a clean stock registry, removes the state dirs + hook
```

A reboot after uninstall guarantees a fully clean state.

