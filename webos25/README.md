# DTS + TrueHD/MLP audio restore for webOS 25

Restores **DTS** and **Dolby TrueHD / MLP** audio playback on rooted LG TVs
that match a verified webOS 25 configuration. The boot hook reapplies the changes
after reboot. Disable or Uninstall removes the bind mounts and regenerates a clean
stock GStreamer plugin registry if it was replaced. Unverified configurations
require an explicit experimental opt-in. See the verified TV sets under
[Compatibility gate, reversibility, and self-heal](#compatibility-gate-reversibility-and-self-heal).

In this file **Enable**, **Disable** and **Uninstall** are the app's **Turn on**, **Turn off** and
**Remove from TV**. After an app update Enable runs
[by itself](app/README.md#after-an-app-update) while DTS is on.

## Contents

- **Using it**: [Quick install](#quick-install-prebuilt--no-build-needed), [Install the app](#install-the-app-no-ssh), [Reporting a TV](#reporting-a-tv)
- **How it works**: [Folder layout](#folder-layout), [Root cause](#root-cause-verified-on-device), [Target ABI](#target-abi-the-other-crux), [How the fix works](#how-the-fix-works), [Per-codec status](#per-codec-status), [Dolby Vision profile 7](#dolby-vision-profile-7-mkv-mp4-and-m2ts), [10-bit H.264 films](#10-bit-h264-films-opt-in)
- **Optional features**: [Show DTS tracks in apps](#show-dts-tracks-in-apps-separate-opt-in), [DTS:X to an eARC receiver](#dtsx-to-an-earc-receiver-opt-in-issue-51), [Send DTS to a receiver](#send-dts-to-a-receiver-passthrough-opt-in), [Make-up gain and DRC](#make-up-gain--drc-dtstruehd-quieter-and-less-dynamically-managed-than-native)
- **Safety**: [Compatibility gate, reversibility, and self-heal](#compatibility-gate-reversibility-and-self-heal)
- **Building and maintaining**: [Build](#build)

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

That one command stages both decoders, applies the overrides, installs the boot hook
that applies them again after every restart, and turns everything on. Then play a DTS
or TrueHD file. It logs to `/tmp/dts25.log`. To revert: `sh uninstall.sh`, then restart
the TV for a fully clean state.

### Install the app (no SSH)

The **DTS Enabler** app does the same from the TV. Install steps are in the
[quick start](../README.md#quick-start).

The app also covers TVs this CLI doesn't: the
[C2, G2 and CS before webOS 25](app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in) and
[webOS 5 and 6 TVs](app/README.md#cx-armv7-gst114--demuxer-override).

### Reporting a TV

For a playback problem, open **Report a problem** in the app (on the **Sound** and **Check it
works** screens), press **Make the full report** and scan the QR code with your phone. For a TV
the app refuses, or without the app, run this on the TV as root and paste the whole output
into a GitHub issue:

```sh
curl -fsSL https://raw.githubusercontent.com/josippapez/dts_restore_plus/main/webos25/restore/report-tv.sh | sh
```

`report-tv.sh` is read-only: it writes nothing but a scratch file in `/tmp` that it
removes, and it gives up on any read of LG's audio driver after 5 seconds. Reading LG's
HDMI audio status adds a few lines to the kernel log. It prints the
loader/ABI, GStreamer and identity values, the stock plugin hashes, any existing
install, what the live registry loads, the profile the app would pick, the app, service,
boot and eARC route logs, LG audio sink, output setup and DSP crash lines, the eARC and
HDMI input state, and the DTS-HD kernel module's state with its kernel log lines. For Dolby
Vision it prints which FEL and demuxer builds are installed, why FEL is off, and what LG's
video decoder logged. It also prints `KERNEL_RELEASE` (`uname -r`), which decides whether the
kernel module in [`kmod/`](kmod/README.md) can support the TV. Run it right after the problem,
before a restart: the route log and the kernel log start over at every boot.

## How it works

### Folder layout

- `restore/` — the CLI tool: prebuilt binaries (`out/` and the `*-out/` folders),
  `install.sh`/`uninstall.sh` and the `build*.sh` scripts that rebuild them.
- `app/` — the "DTS Enabler" webOS homebrew app (GUI enable/disable/uninstall).
- `docs/` — design notes (`MULTI-MODEL.md`), firmware evidence and proof labels
  (`FIRMWARE-COMPATIBILITY.md`), the target-detection probe (`detect-target.sh`), and
  TS container coverage and loudness (`WEBOS25-DTS.md`).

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
verbatim and symlinked from `/var/lib/webosbrew/init.d/restore_dts25`).

**Where the files are.** The app keeps them in its own folder:
`/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler/installed/`,
with `dts25/`, `truehd/`, `demux25/`, `fel25/` and `log/` in it. `install.sh` keeps the same
folders in `/var/lib/webosbrew/`, and so did the app up to 2.113. On the TV
`/run/dts25/home` always links to the one in use, so this page uses that path. An app update
alone changes nothing there: Enable moves an older install and its settings, and removes the
old folders once the new ones work. If that fails, the older install goes on. The app and
`install.sh` take over from each other the same way.


1. **DTS decoder** — the patched `dtsdec` (sink caps widened to also accept
   `audio/x-unknown, codec-id=A_DTS`; output S32LE; ffmpeg's `dca` decoder linked in
   statically, so nothing else is bundled) is staged in `/run/dts25/home/dts25/`.
   `decodebin`/`decproxy` autoplug it directly onto LG's retagged stream.

2. **TrueHD decoder** — our `libgstlibav.so` (with `avdec_truehd`/`avdec_mlp`)
   + minimal ffmpeg libs are staged in `/run/dts25/home/truehd/{,libs/}`, and
   our libgstlibav is **bind-mounted over** LG's TrueHD-less
   `/usr/lib/gstreamer-1.0/libgstlibav.so` (name-dedup would otherwise pick LG's).

2c. **Container demuxers (mp4/ts/m2ts DTS)** — patched `libgstisomp4.so` and
   `libgstmpegtsdemux.so` (built with `dca=true` **and** `dts_support` defaulting
   TRUE) are staged in `/run/dts25/home/demux25/` and **bind-mounted over** LG's
   `/usr/lib/gstreamer-1.0/libgst{isomp4,mpegtsdemux}.so` **before** the registry
   regen, so the demuxers emit `audio/x-dts` for mp4/ts/m2ts instead of an
   untargetable fourcc. A patched `libgstmatroska.so` is staged and bound the same way. All
   three play Dolby Vision profile 7 (see
   [Dolby Vision profile 7](#dolby-vision-profile-7-mkv-mp4-and-m2ts)), other video is
   untouched. `libgstvideoparsersbad.so` (the HEVC
   parser profile 7 needs) is bound on TVs with LG's video decoder, and on Realtek TVs with the switch on.
   `libgstmpegpsdemux.so` adds DTS in `.vob` files. No TV has played one with it yet.

3. **Codec capability** — `TRUEHD` + `MLP` audio-codec objects are added to
   `/etc/umediaserver/device_codec_capability_config.json` so `umediaserver`
   allocates a decoder resource for those codecs. Applied by bind-mounting an
   **edited copy** over the original.

4. **The rank lever (key for TrueHD)** — `avdec_truehd=310` and `avdec_mlp=310`
   are added to the `[sw_decoder]` section of `/etc/gst/gstcool.conf`, so LG
   autoplugs the **SW** decoder instead of its HW path. Applied by bind-mounting
   an edited copy.

4b. **`adecswitch` (same-family stream-switch bin)** — `libgstadecswitch.so`
   (compiled rank 320) is staged in `/run/dts25/home/dts25/` alongside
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
   Atmos bitstream through. Without Atmos the label is the same as for plain Dolby Digital, so the
   bin looks for a DD+ frame in the track's first buffers. The track still starts as PCM for a moment.
   LG's sound chip also picks between Dolby Digital and DD+ for the receiver by the first frame it gets.
   Without Atmos it sent such a track as Dolby Digital while eARC was set for DD+, and the receiver
   played chopped clicks (issue #162, a C5 with a Marantz). So with a receiver the bin swaps the first
   frame after a start, a jump or a track change for a silent DD+ one of 32 ms. If it can't, LG's label
   stays and the receiver gets stereo PCM. With it that C5 plays the track clean from the start, after
   a jump and after a pause.

   AAC isn't one of its families, so a change to or from an AAC track still makes `decodebin3`
   replace the whole bin. A seek in that moment starts its flush in the old decoder and ends it in
   the new one, where the end is lost, and LG's sink then waited for ever. The bin passes that end on:
   the new one when it finds the sink still flushing, the old one when it is unlinked mid-flush.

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
   `LD_LIBRARY_PATH=/run/dts25/home/truehd/libs` and a plugin path that
   includes `/run/dts25/home/dts25`) so it contains `dtsdec`, `avdec_truehd`
   and `adecswitch` alongside the container demuxers, then bind-mounted
   from `/run/dts25/registry.bin` over `/mnt/flash/data/gst_1_0_registry.arm.bin`. The
   file on disk stays LG's own. See "Compatibility gate, reversibility, and self-heal"
   below for exactly what gates that.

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

For MP4, the [patched](restore/patch-mp4-truehd.py) `qtdemux` exposes `mlpa` tracks as framed
TrueHD. It accepts `moov` boxes up to 128 MiB and groups contiguous samples within each chunk
of compatible, nonfragmented tracks, within the existing sample-index memory limit. Declared
sync points are kept. It also [fixes](restore/patch-mp4-text.py) LG's MP4 subtitles, which lost the
first one or two letters of every line.

**Caveats (honest):**
- **Discrete 5.1 reaches LG's sink — confirmed in real playback, no downmix in the pipeline.**
  Measured on a real C5: `dtsdec` emits native discrete 5.1 (6 channels of distinct content) as
  S32LE/48 kHz — with libdca, within ~0.1–0.2 dB per channel of a reference core decoder; since
  webos25-2.43 (ffmpeg `dca`), bit-exact against desktop ffmpeg. During actual
  Media-Player playback the GStreamer debug log shows LG's `audiosink` negotiating
  `audio/x-raw, S32LE, 48000, channels=6` (its sink pad advertises `channels=[1,10]`), so full 5.1
  PCM is delivered end-to-end to LG's audio HAL — there is **no stereo downmix anywhere in the
  GStreamer path** (unlike the CX/upstream tool, which force-downmixes to 2.0). A BD-LPCM re-frame is
  therefore **not needed** to reach a multichannel sink. **What happens after the sink is LG's:** the
  internal speakers fold 5.1 into the built-in array, and a receiver gets a stereo copy, over eARC
  too (measured on a G2 with a Denon). For 5.1 PCM over eARC, turn on the app's **5.1 when the TV
  decodes** ([how it works](docs/PASSTHROUGH.md#multichannel-pcm)).
  Optical/S-PDIF is a two-channel PCM link and cannot carry 5.1 PCM. The app's **DTS** choice sends
  the DTS 5.1 core as a bitstream there instead.
- **DTS-HD:** since webos25-2.43 `dtsdec` uses ffmpeg's `dca` decoder, which decodes DTS-HD MA
  **lossless** (XLL), DTS-HD HRA (XBR/X96), 7.1, 96/192 kHz and DTS Express, not just the 5.1
  core. Verified on a C5: DTS-HD MA 5.1 in `.mp4`/`.ts`/`.m2ts` and a DTS-HD MA 7.1 MKV
  (8 channels) decode bit-exact against desktop ffmpeg. DTS:X objects are not rendered (see
  the badge caveat below). Before 2.43, libdca decoded the core only.
- **TrueHD Atmos:** the **full base bed decodes** — measured on a C5, a real
  `Dolby TrueHD + Dolby Atmos` 7.1 MKV yields `audio/x-raw, S32LE, 48000, channels=8`
  (`channel-mask=0x0c3f`) with no substream or downmix warnings. Only the **object layer** is
  dropped, which no open decoder renders. LG's own decoder can, see
  [below](#dolby-atmos-in-truehd-without-passthrough-opt-in).
- **No object audio in software decode.** The decoded DTS or TrueHD bed does not
  produce the Dolby Atmos or DTS:X badge. TrueHD passthrough can instead signal
  Atmos through the MAT carrier caps on the verified sink builds, on the native ES route only. On
  other TVs, More settings > TrueHD on LG's own route (experimental, issue #101) puts TrueHD on
  that route; DTS keeps its own. See
  [TrueHD Atmos notification](docs/PASSTHROUGH.md#truehd-atmos-notification).

### Dolby Atmos in TrueHD without passthrough (opt-in)

More settings > **Dolby Atmos in TrueHD** (experimental, off by default) lets LG's own Dolby decoder
play TrueHD instead of ours. It decodes the Atmos objects, which our decoder can't.

- **When it is used:** TrueHD at 48 kHz, from the next video, on these sound outputs. Everything else,
  96 and 192 kHz TrueHD included, is decoded as before.
  - The TV's own speakers, also with the optical output on at the same time.
  - A soundbar or receiver on ARC or eARC, with *Digital Sound Output* on **Auto**. On a C6 the TV
    then shows Dolby Atmos, what the soundbar got isn't known yet. LG should send what its decoder
    plays as Dolby MAT or Dolby Digital Plus, so Atmos could reach the receiver without the kernel
    module. On **Pass Through** the receiver would get stereo from LG's decoder, so ours decodes there.
  - The TV speakers and a soundbar together, as with WOW Orchestra. On a C6 the TV shows Dolby Atmos.
    What the soundbar gets isn't known, and is stereo at worst, as without the switch.

  The original track to the receiver is still better where it works: **DTS-HD and TrueHD** on the
  **Sound** screen goes first.
- **Which TVs:** only firmware whose decoder library `adecswitch` knows. The switch is hidden on
  others. A newer firmware often has the same library, so it can work there too.

  | TV | webOS 25 | webOS 26 |
  |---|---|---|
  | C2 | 33.31.68 | 43.21.94 |
  | C3 | 33.31.68 | 43.21.96 |
  | C4 | 33.31.69 | 43.21.96, 43.22.04 |
  | G4 | 33.31.69 | not checked |
  | C5 | 33.31.68 (tested), 33.31.69 | 43.21.96, 43.22.04 |
  | G5 | 33.31.69 | 43.21.96 (tested) |
  | C6 | | 43.21.98 (tested), 43.22.38 |
  | G6 | | 43.22.54 (tested) |

- **Tested:** on one C6 with 43.21.98 (issue #124): the TV reports Atmos for a TrueHD film and shows
  its notice, and the film has sound. On one C5 with 33.31.68 LG's sound chip reports TrueHD with
  Atmos, 16 input channels, and playing, pausing, 260 jumps and track changes work, mostly tested
  muted. One film has played there with the sound on, and the TV showed its Dolby Atmos notice. How it sounds and the lip-sync aren't
  confirmed yet. A G5 with 43.21.96 and a G6 with 43.22.54 show the notice too (issue #154). The
  other rows come from reading LG's library, no TV has run them. If TrueHD is
  silent there, turn the switch off.
- **Update to 2.120.1 or later:** in 2.119.0 and 2.120.0 a jump during a track change could crash
  LG's sound chip, and the TV had no sound until it was restarted. Fixed and tested on a C5 with
  about 100 track changes followed by a jump.
- **Volume screen:** its TrueHD settings change our decoder only, so they do nothing here. LG's
  own sound settings apply, as with Dolby Digital Plus.

How it works: `adecswitch` packs TrueHD into Dolby MAT frames (`truehd-mat.h`, checked against
FFmpeg's packing) and plugs `decproxy` as it does for Dolby Digital Plus. The media server then
grants LG's `GstLgAudioDecAc3`. Just before that starts, `adecswitch` changes the codec in LG's
decoder object from E-AC-3 to MAT, which LG's library and sound chip support but no LG app uses. The
place of that field and the number of MAT can differ per build, so `lg_decoders[]` lists them by the
library's build id. The change is made only if LG's own `lgadec_get_codec_name` calls that number
MAT and `lgadec_get_codec_type` agrees before and after. If they don't, TrueHD is decoded as before.
LG's element restarts its decoder for every track. A flush during that restart kept the codec at
E-AC-3, and the sound chip crashes when it has to flush a Dolby decoder that never got any sound. That
can also happen between two Dolby tracks with the switch off, so on every TV in `lg_decoders[]`
`adecswitch` holds a flush back until the restart is over (at most about 0.1 s) and sends it around a
decoder without sound. LG's element then keeps the next segment and frees it once too often, so
`adecswitch` holds one more reference to it and sends it on itself. LG's element also keeps such a
segment through a jump and sends it after the new one, which put the film at a wrong position, so
`adecswitch` stops the old one.

A film can also start on its Dolby track and change to TrueHD or DTS a few milliseconds later. LG's
element flushes its decoder when the film is closed, and that crashed the chip too. So a decoder that
is put aside without sound gets one silent frame first. Reproduced and fixed on a C5 (33.31.68).

LG's decoder returns no time stamps for MAT, so `adecswitch` counts the samples. The marker is
`/run/dts25/home/dts25/truehd-atmos`. The sound-output watcher runs for it too, because `adecswitch`
reads the output from it.

### Starting programs from the media player

LG's sound driver deadlocks when another process still has a copy of the player's sound output while
LG closes and reopens it: `can not open audio renderer. already opened`, then no sound on the TV until
a restart. The plugins start `luna-send` for LG's audio label, and a new process has copies of all the
player's open files until it closes them. So `luna-call.h` starts it from a thread that has no files
of the player. Never start a process from a plugin any other way. Reproduced and fixed on a C5 (33.31.68).

### Dolby Vision profile 7 (MKV, MP4 and M2TS)

**Profile 7 playing as HDR10 is expected.** That is what LG's own player does with profile 7
in MKV, MP4 and M2TS, and what a TV with the app turned off does. What a TV gets with it on
depends on two of LG's files, and the app shows it, with the reason if it stays HDR10, under
More settings > Technical details > Dolby Vision profile 7:

| TV | Profile 7 | FEL switch | State |
|---|---|---|---|
| LG's video decoder, and a build of LG's Dolby library (`/usr/lib/librpu_m.so`) that we know | Dolby Vision, converted by LG's library | yes | works, see below. A C6 on 43.21.98 plays it (#124). The G6 (43.21.63) has the same library, but no G6 has run it yet |
| LG's video decoder, another build of the library, such as a C6 on 43.11.71 | Dolby Vision, with [our own conversion](#profile-7-without-lgs-library) | yes | not tested on a TV yet |
| Realtek's video decoder: B3, B4, B5, B6, A2 and others, which have no such library | HDR10, or Dolby Vision with the switch **Dolby Vision for profile 7 films** (experimental, off by default) | with that switch on ([how](#fel-on-a-realtek-tv)) | not tested on a TV yet |
| A Realtek TV that LG sells without Dolby Vision, such as a UT81 | HDR10 | no | the TV has no Dolby Vision to turn on |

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

- DV comes from the **base layer + RPU metadata**. The HEVC parser disables the FEL residual
  request for this playback path and keeps the profile 7 signalling. A FEL mapping is designed for the base layer plus
  the residual, so the parser also sets it to identity, as `dovi_tool -m 2` does
  (issue #88). MEL keeps its mapping.
- **Only where that parser runs.** The boot script writes `/run/dts25/p7-dv` once the
  parser is bound, and the three demuxers signal profile 7 as Dolby Vision only while that
  file exists. Without it profile 7 plays as HDR10, as on a stock TV, instead of washed out or
  with bars. `/run/dts25/p7-state` says which conversion the TV has and why it isn't in use.
- <a id="profile-7-without-lgs-library"></a>**Without LG's library** (not tested on a TV yet).
  `src/dovi-rpu-p81.h` is our own conversion of the metadata (RPU). In an emulator it wrote the
  same bytes as LG's library for all RPUs of the test films, with each of the four builds for
  webOS 24 to 26 that we have ([numbers](restore/src/test/p7-rpu/README.md)). The boot script turns it on by
  itself where LG's library is a build it doesn't know and the TV has LG's video decoder: the
  decoder then gets what it gets on the TVs above. TVs with a build we know keep LG's library,
  so nothing changes there. An RPU it can't convert goes on as it is.
  - **On a Realtek TV** the switch also takes the enhancement layer out and marks the film as
    profile 8.1: the decoder gets what `dovi_tool -m 2 convert --discard` makes, byte for byte. That
    such a TV plays it is likely: a B4 on webOS 24 does with files converted that way
    ([webos-mkv-dolbyvision #5](https://github.com/kewe87/webos-mkv-dolbyvision/issues/5)).
  - Realtek's Dolby decoder opens one video decoder, for the base layer, and turns Dolby Vision off
    for a film that it sees as FEL. So the film's own second layer can't be used there, but it can go
    into [the stream of the FEL switch](#fel-on-a-realtek-tv).
  - `/run/dts25/fel.log` has a line for each film with the number of RPUs converted.
  - To undo it, turn the switch off. `dts25/p7-own` holds `on` or `off`.
- **MP4 too (since webos25-2.44):** `qtdemux.c` has the same gate, folded the same way in
  `libgstisomp4.so`. It reads the DOVI config only from the `dvcC`/`dvvC` box, so the MKV
  `hvcE` fix has no MP4 counterpart. Verified with P7 MEL/FEL MP4s (DV badge, sound), a P8.1
  MP4 (still DV) and DTS in MP4 (still decodes).
- **MP4 with two video tracks:** with **Full Dolby Vision (FEL)** on, playback could
  stall before the first picture. LG combines the tracks after parsing, but the FEL
  parser needs both to start. Our MP4 reader (`patch-mp4-p7.py`, `src/qtdemux-p7.h`)
  pairs pictures by decoding time and gives the parser one track with both layers
  and the original RPU. This applies to unencrypted, non-fragmented profile 7 files
  with one `hev1` or `hvc1` base track, one `dvhe` or `dvh1` enhancement track and
  four-byte NAL lengths. For `dvh1`, the reader puts the parameter sets from `hvcC`
  before the first enhancement picture at startup and after a skip. With FEL off,
  LG still combines the tracks. After a skip in such a file the picture goes on from the
  next keyframe, up to a second later, with FEL on or off. Played on a C5 (33.31.68) with
  `hvc1` + `dvh1` and `hev1` + `dvhe` files, skips included.
- **M2TS with two video tracks:** a UHD Blu-ray stream has the main video on one PID (0x1011)
  and the enhancement layer with the RPU on another (0x1015). LG's `tsdemux` gives them out as
  two unrelated videos and plays the first as HDR10. Ours (`patch-m2ts-p7.py`,
  `src/tsdemux-p7.h`) joins them into one stream, as `dovi_tool mux` does and as an MKV has it,
  and gives out one video track. It finds the pair by the disc's PIDs, or by the DOVI
  descriptor that other muxers write. Frames are paired by decoding time, because the two
  layers can be coded in different orders. If a partner is missing, and while the player
  fast-forwards, the main video goes on alone. Every other stream is given out as before.
- **MKV films with many subtitle tracks:** LG's `matroskademux` tells the player that a silent
  track has nothing yet, for each silent track and nearly every block of sound. With TrueHD and 40
  subtitle tracks a C5 played 3 seconds in 14 (a C1 owner reported the same on a film). Ours
  (`patch-mkv-gaps.py`) does that at most twice a second for a track, and the same film plays at full
  speed. The readers for the C1, the CX and the C2, G2 and CS have the same change, checked in QEMU only.
  TVs that keep LG's own reader get it from an app switch that patches their own file
  ([app README](app/README.md#smoother-mkv-films-tvs-that-keep-lgs-own-reader)), also checked in QEMU only.
- **MKV films with very large subtitle fonts:** LG's `matroskademux` gives up on a web stream with
  over 50 MB of fonts in it, and apps show "Fail To Demultiplex". An anime episode with 42 styled
  subtitle tracks had 615 MB. Ours (`patch-mkv-large-fonts.py`) jumps over them, and that
  episode plays on a C5. The C1's reader has the same change, checked in QEMU only. The CX, C2, G2
  and CS don't have it.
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
  While `/run/dts25/home/dts25/dv-l5-full` exists when a stream starts (More settings >
  Full-frame Dolby Vision), the parser writes every L5 active area as the full frame and
  also rewrites profile 8 RPUs. Letterbox bars are black either way. Without the flag
  nothing changes. On a C2 (43.22.27), a P8 IMAX encode cropped to 3840x2016 with L5
  top/bottom 72 lost its bands with the flag and showed them again without it.
- **Dolby Vision MKVs as HDR10 (opt-in, issue #104).** While
  `/run/dts25/home/dts25/dv-hdr10` exists when a stream starts (More settings > Play
  Dolby Vision MKVs as HDR10), our MKV reader leaves the Dolby Vision caps fields off
  profile 8.1 (compatibility id 1) and profile 7 (id 6) tracks, so LG plays their HDR10 base
  layer. Profile 5 has no HDR10 base layer and stays Dolby Vision, as do 8.2 and 8.4.
  MKV only; MP4 and TS are not changed. Without the flag nothing changes.
- **Full Dolby Vision, FEL (opt-in, experimental).** Without it, and in LG's own player, a
  profile 7 film plays its base layer with the Dolby Vision metadata, and the residual in the
  enhancement layer is left out. With the switch on (More settings > Full Dolby Vision (FEL),
  or `dts25/dv-fel` holding `on` and a new run of the boot script), `libgstdovifel.so` takes
  over the parsing of profile 7 streams. It repackages both layers as two-layer scalable HEVC
  (SHVC) plus one picture of ours per film frame, which tells LG's decoder to add the two. The
  coded pictures are copied, not encoded again, and the metadata goes out as profile 8.1.
  - It needs our profile 7 parser and a video decoder that takes a second layer. The boot script
    checks both, and without them the switch says why it is off.
  - Films with a minimal enhancement layer (MEL), and streams it can't handle, play as before.
  - **Full-frame Dolby Vision** works together with it: the plugin writes the full frame into the
    metadata itself. Tested on a C5: a film test clip kept both layers, also after a jump and a pause.
    Up to app 2.120.1 a film played without its enhancement layer while that was on.
  - Works on one C5 (33.31.68) with FEL films in MKV, MP4 and M2TS in LG's player: 24 pictures
    a second, skipping, the end of the film, sound.
  - Works on one C2 (OLED65C26LD, webOS 26 43.22.27) since app 2.112.1: its owner played a FEL
    test clip and skipped in it without a broken picture (issue #111). webOS 26 has a new video
    decoder, so our stream has a form of its own there. Apps 2.111.0 and 2.112.0 break the picture
    on webOS 26. A second C2 (OLED48C24LA, same firmware) played it together with **Full-frame
    Dolby Vision** and skipped fine. A G3 (OLED65G33LA, webOS 26 43.21.71) played seven minutes of a
    FEL film with ten skips (issue #140), and another G3 owner on 43.22.04 reports it works.
    A C4 (OLED77C47LA, 43.21.96) played Kodi's FEL test clips in Plex, with five skips forward and back (issue #161). A G4
    (OLED65G48LW, 43.21.96) plays FEL films. Two of them stuttered up to app 2.125.0. With 2.126.0 both are
    smooth, and A Bronx Tale dropped none of 3,556 pictures (issue #163).
    A G2 (OLED65G23LA, 43.22.27) played a FEL test clip without a decoder error (issue #182).
    A G6 (OLED65G66LS, 43.22.54) played part of a FEL film with both layers and no dropped pictures (issue #191).
    A C2 with webOS 25 (OLED55C2PSA, 33.31.68) plays FEL films smoothly, while the TV's kernel log
    fills with `ves_cpb_update_rptr` warnings. A CS with webOS 25 (OLED77CS9LA, 33.31.61) plays Kodi's FEL
    test clips and several FEL films. A C1 with webOS 6 has [a build of its own](../README.md#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver).
  - <a id="fel-on-a-realtek-tv"></a>**On a Realtek TV** (experimental: two
    B4s tried it, one showed both layers and then froze, the other froze at once) it needs **Dolby
    Vision for profile 7 films** on as well. The chip's own firmware decodes two-layer HEVC and scales the
    lower layer up by itself: read in the files of the B4 and B5 (43.22.79). The B6's file is
    encrypted, so nobody knows there. The A2, B2 and B3 have such a decoder too, but it stays off on them:
    the chip keeps the motion of each picture for the next ones, and there its room for a second
    layer, a fixed size, holds at most 7 pictures in 4K where it writes at least 8. The rest would go over other memory.
    On the B4 and B5 that room grows with the largest picture LG's player names (the decoder's
    `resource-info` property). It is made for one layer, and two layers get half of it each. The same size also decides how big the
    chip's 12 picture buffers are, and a B4 has 202 MB for those, so twice the height wouldn't fit. Our plugin
    names 26368x512 for these films: room for all 12 pictures, with buffers of 174 MB. This is worked out
    from the firmware and its kernel, not tested on a TV yet. In an emulator the B4's own code read every header of our
    stream for two films to the last bit. Three things differ from the stream for LG's chips
    (`felshvc_set_realtek ()`): the metadata belongs to the upper layer, there is no grey picture,
    and the picture numbers go on after a skip, because the chip hides pictures by their number.
    What only a TV can tell: whether the chip is fast enough (a film needs about as many pixels a
    second as 4K at 60). If a film stutters or the picture is wrong, turn the
    switch off.

    Both layers share the chip's 12 picture buffers, and two 1080p pictures take the place of one in 4K. When
    none is left the chip waits forever and the picture stands still. So the plugin counts how many a film
    needs, two for the screen included, and allows 11. It looks at the first second of the film before the decoder
    opens. A film that needs more plays as profile 8.1, and `fel.log` says `the enhancement layer can't be used: it
    needs 12 picture buffers, 11 at most` with the pictures of each layer. If that comes later in the
    film, FEL ends there and doesn't come back until the film starts again. Of three real films we
    counted, two need 10 and one needs 8. `FEL picture buffer demand` in the log is what this film needs.

    With FEL on, `fel.log` says `FEL from` and ends in `(Realtek decoder)`. Before it comes `room for two layers`.
    A decoder that is open already can't make that room, so the film then plays as profile 8.1 and the log says
    `no FEL: the decoder has no room for two layers`. FEL also stays off where the TV's board isn't one of
    the three above (W24H, W25H, W26H) or can't be read.
  - On a G3 with webOS 25, a dual-track `hvc1` + `dvh1` MP4 played in Dolby Vision
    with FEL on and off, also after a skip. With FEL on, the decoder reported two
    layers. See the [build report](restore/demux-out/BUILD-REPORT.txt).
  - The G4 and G5 have that new decoder on webOS 25 too. Up to app 2.112.2 they got the old
    decoder's form there, which breaks the picture, so update the app before you turn this on. The
    plugin now looks for the decoder's own name (`vx_codec` in `/lib/firmware/vdec.bin`) instead of
    the webOS version. "webOS 26" below means the new decoder, and "webOS 25" the old one.
  - The picture differs from the exact Dolby formula by less than one 10-bit code on average, in
    luma and in colour. The worst pictures of one test clip are about 3 codes off in colour, mostly
    in strongly coloured areas. A user measured 0.1 to 0.2 on 364 frames of a film (issue #185).
  - The player's own info can say 1920x1080 while it is on: it reads the size of the first layer,
    and the enhancement layer goes first. The TV still gets the 4K picture.
  - webOS 25: LG's decoder can lose track of its first picture buffer when a skip cuts off a hidden
    picture, and film pictures that share it break into green lines. So a grey picture that is
    never shown holds that buffer for the whole film.
  - webOS 25: the decoder's hardware has room for 19 picture buffers of both layers together. The
    enhancement layer takes up to 9, so the 4K layer gets 10. With 11 the whole picture broke
    after a few skips, about one time in four.
  - Our pictures go to the decoder in the order in which they are shown. In coding order the
    finished ones waited in there for earlier ones, and films with several B-frames in a row
    needed more than 10 buffers: the picture stood still for good.
  - webOS 25: LG's decoder shows the enhancement layer by itself once five of its pictures came in
    a row. So never more than four grey ones go out together. With five, the first picture after a
    skip was wrong, for as long as the player was still loading.
  - webOS 26: the 4K layer gets 8 buffers, whatever the stream asks for, and one more reference
    than the stream declares drops the picture. So no grey picture holds a buffer there, and the
    stream declares level 6. The decoder shows the enhancement layer whenever a frame's 4K picture
    is hidden, so all pictures of that layer are marked as not for display.
  - Some films keep six pictures for the ones after them, and up to app 2.125.0 the decoder ran out of
    picture buffers with them: a C5 dropped 33 pictures in 38 seconds of one. The bitrate isn't the
    reason, a film of 99 Mbit/s that keeps fewer played fine. The plugin now takes a picture out of
    the list as soon as nothing uses it any more, and the C5 plays two such films without a drop.
  - webOS 26: the plugin also asks LG's decoder for two more buffers while a film plays, with a
    setting the decoder has for that (`ed_delay_count`). It leaves the setting alone when the video
    memory (`vpb` in `/proc/hma/status`) is too small for them. In LG's decoder code on a computer,
    one of those films stops without them and plays with them. The C4 above dropped 299 of 3,338
    pictures of such a film with app 2.125.0. With the fix it dropped none of 9,843, skips included (issue #161).
  - Films with more than 30 pictures a second play without their enhancement layer. The decoder draws
    four pictures for each of the film's, and a C5 dropped 12 % of a clip with 50 a second and 11 % of
    one with 60.
  - It logs to `/run/dts25/fel.log`: whether a film uses its enhancement layer, and why not.
    On the new decoder it also logs a new peak in picture buffer demand near, at or over
    the limit, with the film time. After a skip it starts logging new peaks again, but the
    `FEL picture buffers:` summary when the film ends or stops counts the whole playback.
    This is calculated buffer demand, not a reading of the decoder's actual buffer occupancy.
    If the picture breaks, send the [full report](#reporting-a-tv) right after playing the file.
- **Known issue:** with the stock HEVC parser, a P7 **FEL** MKV or MP4 on a C5 could
  start with a green/blue tint after hours of uptime. Replay or a reboot cleared it.
  This can still happen when normalization fails and the parser passes through the
  original RPU.

### 10-bit H.264 films (opt-in)

Hi10P files (H.264 High 10, mostly anime) don't play on these TVs: the video chip's H.264 core is an
8-bit one, and its firmware turns the file away (`bitDepth != 0` in `dmesg`). With **10-bit H.264
films** on in **More settings** (or `dts25/hi10` holding `on` and a new run of the boot script), the
TV's processor decodes them with FFmpeg and hands the pictures to LG's own video sink. Everything
behind the decoder stays LG's: the picture settings, subtitles, sound, pause and skipping.

- Only H.264 with 9 or 10 bits, 4:2:0, up to 1920x1080. All other H.264 stays with LG's decoder.
  12-bit and 4:2:2 or 4:4:4 files still don't play.
- The pictures reach the screen with 8 bits, dithered.
- Works on one C5 (33.31.68). Three clips ran at 24 pictures a second with none dropped, one of
  them a busy 1920x1080 one, with pausing and skipping. That one used 1.2 of the 4 processor cores,
  the others less. With Origin's upscaler on, two of them still dropped none. A whole film, fast
  forward, interlaced files and 50 or 60 pictures a second are not tested.
- It costs up to 135 MB of memory while such a film plays, and nothing otherwise.
- The plugin is used only where LG's video sink has the form it was written for. The boot script asks
  it at each start, and elsewhere the switch is greyed out.

Which other TVs could get it:

| TVs | What it needs |
|---|---|
| C2, C3, C4, G4 and G5 on webOS 25 | Their firmware has the same sink, so the switch should work as it is. Not tested. An older TV has a slower processor, so a busy film may stutter |
| The same TVs and newer OLEDs on webOS 26 | The sink's picture record is four bytes longer, so the plugin needs a second form and a test there |
| C2, C3, C4 and G4 on webOS 22 to 24 | Another form of that record and an older GStreamer, so a build of its own |
| TVs with a Realtek chip, such as the B series | They don't have this sink. It would take another way to the screen |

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
Kodi 21 doesn't read the key. What Kodi does with DTS on its own:
[DTS in Kodi](../README.md#dts-in-kodi).

On webOS 26 it depends on the TV whether a web app can read the key. LG's config service refused
it on a G5 (43.21.77, error -6), and Moonfin could read it on a C2 (43.22.27, issue #83). Where it
is refused, the opt-in does nothing for web apps. The app says so under the switch on webOS 26.

The app's **Show DTS tracks in apps** switch flips it to `TrueHD+dts`, or to `ac3+dts` on
sets that report `ac3` (a UR7500 does). It is deliberately **not** part of Enable and
defaults to off.

**The opt-in does not change the HDMI inputs' audio list (gate 48).** With an eARC receiver
on Pass Through, LG itself offers that receiver's DTS on the inputs. Otherwise LG's `eim` builds the EDID for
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
after a replug or a TV restart. With an eARC receiver the inputs get its list back after that
restart (gate 105, see [DTS from HDMI devices](#dts-from-hdmi-devices-opt-in)).

**How it is set (gate 47, app 2.7.65).** As root, through configd's own `setConfigs`
— the same way the [LG G5 DTS project](https://github.com/dakenf/lg-g5-dts) sets it.
The change is live and nothing restarts: measured on a C5, configd, `audiooutputd`,
`arccontroller` and `audiod` kept their pids. The app's own service identity may not
call `setConfigs` (`configd.internal`), so the app runs it through the boot script's
`W25_APPDTS=on|off` mode on the Homebrew exec bridge. `luna-send` prints its reply only
to a terminal, so the script wraps it in `script(1)`.

configd saves the value in `/var/preferences/configd_factory_db.json` and applies it at every
boot, and it stays saved while the switch is on (gate 108). LG's web app manager reads it only
once, as it starts, and hands it to each web app's engine. Plex asks that engine, so with
gates 90 to 104, which set the value later in the boot, it saw no DTS until the web app manager
was restarted (a C5 on webOS 26, issue #134). With the value saved, Plex offers DTS there
after a cold start (OLED42C52LA, 43.22.04), and web pages on a C5 with webOS 25 (33.31.68) are
told about DTS too. Stremio asks configd itself. After the switch is
turned on, Plex needs a TV restart. The boot hook checks the value at each boot while the marker
`/run/dts25/home/dts25/appdts.enabled` exists. **Turn off**, **Remove** and **uninstall** set the
factory value back (read from `/tmp/var/run/tvconfig/lls/factorydb.json`). So does a start that
applies nothing, for instance after a firmware update, until the next one that does.

**Every attempt reports its outcome.** A toast says whether DTS tracks turned on or
failed and why. The same line goes to `/run/dts25/home/dts25/appdts.last` (shown in
the app as "Last attempt") and to a 50-line history in
`/run/dts25/home/dts25/appdts.log`.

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

The app's **DTS:X to the receiver** switch (**More settings**, **Receiver extras**) turns it
on. It copies `libearcdtsx.so`
(`src/earcdtsx.c`, built by `build-edid.sh`) to `/run/dts25/home/dts25/`, links
`/var/systemd/system/env/arccontroller.env` to a file next to it with an `LD_PRELOAD` for
it, and restarts `arccontroller`. The library sets the bit on the receiver's DTS-HD SAD in the one
`VIDIOC_G_EXT_CTRLS` reply arccontroller reads it from, so no LG file changes and
nothing depends on one firmware build. Its verdict goes to `/run/dts25/earcdtsx`:
`dtsx 5f5401->5f5403`, `off: the receiver lists no DTS-HD`, or `waiting: no capability
data from the receiver`. The link persists, so arccontroller has the hook from boot. With the app gone it points at
nothing, which the unit ignores.

It is separate from Enable and shows on any TV whose arccontroller unit reads that env
file, TVs with LG's own DTS decoder included. On a TV that isn't on the tested list it asks for a
second press. Turn off and Uninstall remove the env file
only when it is the app's, then restart arccontroller. Verified on a C4 (OLED77C47LA,
33.31.68 and 43.21.96) with an SN8Y. On a C5 the hook loads and reports `waiting` with
no receiver attached.

**MAT for an Xbox (experimental, issue #104).** An Xbox offers Dolby Atmos for home
theater only when the HDMI input's TrueHD SAD has bit 0 of byte 3 set (MAT). On Pass
Through LG copies the receiver's TrueHD SAD to the HDMI inputs, and a Samsung Q700A
lists `677f00`, so the Xbox refuses Atmos. On Auto the inputs get LG's own `670407` and
the Xbox offers it. The app's **Dolby Atmos for HDMI devices** switch, under the DTS:X
one, writes `/run/dts25/home/dts25/earc-mat` and restarts arccontroller, and the
library also sets that bit. It needs the DTS:X switch on, and turning that off removes
the file too. The verdict gets a second line: `mat 677f00->677f01` or `mat: the receiver
lists no TrueHD`. Verified with the file on a C2 (33.31.68) with a Q700A: an Xbox Series X
and a PS5 Pro on an HDMI input both offered Dolby Atmos on Pass Through, and the bar
showed Dolby Atmos. The same on a G1 (OLED55G13LA, 03.53.45) with a Q900A and a PS5, where
the TV passes MAT on (`2,7,0,0,0`). Once the bar showed nothing with the same signal, and turning
the bar off and on can bring the message back. With the switch off that PS5 sent plain Dolby
Digital, on Auto too (#143).

The DTS:X library needs only `GLIBC_2.4` symbols, because the switch also shows on webOS 6: a
C1 on 03.53.45 has glibc 2.28, and a build that needed `GLIBC_2.34` never loaded there.
The C1's arccontroller reads the receiver's capability data with the same control
(`0x0098B901`, 268 bytes, CDS at byte 8), so the hook applies there too. That the C1
then passes DTS:X unmixed is not tested yet.

### DTS from HDMI devices (opt-in)

Without eARC, LG offers no DTS on its HDMI inputs, so a player, streamer or console there
decodes DTS itself. The app's **DTS from HDMI devices** switch (**More settings**,
**Receiver extras**, experimental) offers them basic DTS (the core) and sends it on to a
receiver on optical or ARC. DTS-HD does not fit either cable. It needs:

- **DTS** or **DTS-HD and TrueHD** picked on the **Sound** screen;
- a kernel `earc_route` can load on;
- a factory edidType without `dts`: a TV that has it already offers DTS on its inputs;
- **Show DTS tracks in apps**, which the switch turns on as well. LG's HDMI service checks the
  edidType too and otherwise says "Audio is not supported". Kodi 22 can't play DTS while it is on.
  Turning **DTS from HDMI devices** off leaves it on;
- Digital Sound Output on Pass Through. LG keeps that setting for each HDMI input, so set it
  while the device's input is on screen;
- on optical, the receiver as the only sound output. While the TV's speakers play along with
  optical, HDMI devices are not offered DTS, because raw DTS could come out of them as noise.
  On ARC the TV's speakers may play along (WOW Orchestra).

The app writes `/run/dts25/home/dts25/hdmi-dts` and runs the boot script with
`W25_HDMI_DTS=on|off`. While the sound output fits, the passthrough watcher creates
`/run/dts25/hdmi-dts-core`, and `libedidaudio.so` in `eim` then adds DTS 5.1 at 48 kHz to
the list LG builds for each input (gate 87). The watcher asks `eim` to build the lists again
(`updateEdid` with `hpd_reset`), which makes a device re-read its list without a replug. For
optical it also sets the module's `optical` parameter. On ARC it keeps DTS off the list when
the receiver lists none.

A Google TV Streamer misses the new list while it sleeps, also after it wakes, and it came up
at 720p when the list arrived while it was waking. So the watcher announces the list to an
input with a device only once that device's picture was the same for 5 s, read from
`/proc/lg/hdmi20/port<n>/status` (`/run/dts25/hdmi-dts-pending` holds the inputs that wait).
The screen goes black for about 2 s then. Turning the switch off tells devices at once, so one
that is asleep keeps the old list: unplug its HDMI cable and plug it back in.

The list changes only when two looks 5 s apart agree (gate 107). On a G5 (43.21.77) with a Denon
X4400H the sound output dropped from eARC to the TV's speakers for about 1.5 s, and gate 105 and
older took DTS off the list and put it back each time. Every change is a hotplug, so a PC lost
its picture and sound about once a minute (`HDMI devices are offered basic DTS: no`, then `yes`
in the boot hook log). On a C5 (33.31.68) with sound on optical, five changes to the TV's speakers of
1.5 to 4 s left the list and the HDMI picture alone, and a longer one took DTS off the list after
about 6 s. Nobody has tried it with an eARC receiver yet.

**With an eARC receiver** LG offers the receiver's own list on the inputs, and restarting `eim` to
load or drop the hook lost it: devices were offered stereo PCM until the TV restarted (seen on a
C5 on 33.31.68). The list comes from LG's HDMI service (`extinput-integration`), which skips a list
it has already sent and doesn't notice that `eim` is a new one. So after each `eim` restart the
boot script asks that service what it gave each input (`getProperties` with `edidInfo`) and
repeats its `updateEdid` call for the inputs with an eARC receiver's list (`ctrlType` 2), as soon
as `eim` answers (gate 105). Read in the C5's 33.31.68 and the C6's 43.21.79. A tester's C5
(33.31.68) with a Samsung HW-Q900F keeps its multichannel sound with it. A receiver with Dolby Atmos on ARC without eARC loses its Atmos entry the same way until the
TV restarts; nobody has reported that.

**Status.** On a C5 (33.31.68) with sound on optical and no receiver connected, a Google TV
Streamer picked up the new list and sent DTS, also after it had slept, the kernel took it as DTS
for optical, and the TV's speakers stayed silent. On another C5 (33.31.61) a Vu+ Solo 4K plays DTS
through a Pioneer receiver on optical, and the receiver shows DTS (issue #110). It had no sound until
Digital Sound Output was on Pass Through instead of Auto. On a third C5 (33.31.68) a Dune HD Pro Vision 4K
on Passthrough sends DTS-HD MA to a Samsung HW-Q900F over eARC, and the soundbar shows DTS-HD. With
WOW Orchestra, an Onn 4K Pro sends DTS to a G5 (33.31.69): an LG S95AR shows DTS and the TV's speakers
play along, both clean (issue #134). Nobody has reported it on ARC without eARC yet. mihir-io's
[LG-C5-DTS-Passthrough](https://github.com/mihir-io/LG-C5-DTS-Passthrough), whose optical rule
this follows, reports DTS over optical and ARC on another C5.

### Send DTS to a receiver (passthrough, opt-in)

LG sends any non-Dolby PCM to an ARC/eARC or optical receiver as a 2-channel 16-bit
copy, so decoded DTS 5.1 reaches a receiver as stereo. Picking **DTS** on the app's
**Sound** screen makes `dtsdec` send the DTS core as IEC 61937 inside that 16-bit stereo stream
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
  (`w25_pt_sink_verified` in `restore/init_dts25.sh`: five builds). Reported working by
  their owners:

  | TV | Firmware | Receiver | What reached it |
  |---|---|---|---|
  | C5 OLED77C5PUA | not given | Denon AVR-X4800H | DTS, DTS-HD, DTS:X, TrueHD Atmos. A film started on its TrueHD track was noise (issue #57, open) |
  | C5 OLED55C57LA | 33.31.68 | Sonos Arc | TrueHD 5.1 (issue #67) |
  | C5 | webOS 25 | Sonos Arc or Arc Ultra | TrueHD 5.1 and Atmos, plus plain DTS 5.1 for DTS and DTS-HD MA (discussion #155) |
  | C2 | not given | Samsung Q995GF | DTS-HD, TrueHD |
  | C2 OLED65C24LA | 33.31.68 | Denon AVR-X2800H | DTS-HD, TrueHD Atmos (issue #103) |
  | C2 OLED65C22LB | 43.21.74 | Sonos Arc | TrueHD Atmos. It takes no DTS-HD, so the TV decodes DTS. **5.1 when the TV decodes** works there (issue #188) |
  | C2 OLED48C24LA | 43.22.27 | LG S95TR | DTS:X, TrueHD Atmos (issue #97) |
  | C2 | webOS 26 | Denon AVR-X3300W behind an eARC adapter | DTS in films. The app's test clip crackled |
  | CS | 33.31.68 | Samsung HW-Q930F | DTS, DTS-HD and DTS:X demos (discussion #17) |
  | G2 OLED55G26LA | 33.22.95 | Denon AVR-S770H | DTS-HD, TrueHD 7.1, before the kernel module. DTS-HD now loads it after a second press, not tested there |
  | G2 OLED65G23LA | 43.22.27 | Samsung HW-Q800C | DTS:X, TrueHD Atmos (issue #182) |
  | C3 OLED55C32LA | 43.21.71 | Denon DHT-S517 | TrueHD Atmos |
  | C3 OLED65C31LA | 43.21.71 | Denon | DTS:X, TrueHD Atmos |
  | C3 OLED55C35LA | 33.31.68 | Denon AVR-X1700H | DTS-HD, TrueHD (issue #68) |
  | G3 OLED77G36LA | 33.31.68 | Marantz | TrueHD Atmos |
  | G3 OLED65G33LA | 43.21.71 | Sonos Arc | TrueHD Atmos. It takes no DTS-HD, so the TV decodes DTS, as 5.1 PCM with **5.1 when the TV decodes** on (issue #140) |
  | G3 OLED77G36LA | 43.22.04 | Denon AVC-X3800H | DTS-HD, TrueHD Atmos (issue #70) |
  | C4 OLED83C47LA | 43.22.04 | Denon AVR-X4400H | DTS-HD MA, TrueHD Atmos (issue #98) |
  | C4 OLED77C47LA | 43.21.96 | LG SN8Y | TrueHD Atmos with **TrueHD on LG's own route** on, with the TV's own notice (issue #161) |
  | G4 OLED77G45LW | 33.23.05 | not given | TrueHD, after **Turn on and try it** (issue #153) |
  | G4 OLED55G42LW | 43.21.73 | Samsung HW-Q930D | DTS-HD, TrueHD (issue #160) |
  | G4 OLED77G45LW | 43.21.96 | Denon AVR-X6700H | TrueHD (issue #157) |
  | G5 OLED65G56LS | 43.21.77, 43.21.96 | Sonos Beam Gen 2 | TrueHD 5.1, 7.1, Atmos. It takes no DTS-HD, so the TV decodes DTS (issue #53) |
  | G5 OLED65G53LS | 43.21.77 | Denon AVR-X4400H | DTS-HD MA and TrueHD, also after skipping. Atmos and plain DTS play, but the receiver calls both TrueHD (Discord) |
  | G5 OLED77G55LW | 43.21.96 | LG S95TR | DTS:X (issue #99) |
  | G5 OLED83G54LW | 33.31.68 | Samsung HW-Q70T | DTS-HD, DTS:X (named on its display) and TrueHD (issues #39 and #71) |

  On a G5 OLED65G5RLA (43.21.96) an LG S80TR shows DTS:X for DTS-HD MA files and Dolby Atmos
  for TrueHD, the only labels it has for them (issue #66). An LG S95TR shows plain DTS for
  DTS-HD MA and names only DTS:X (issue #99). Other TV and receiver combinations are unverified.

  On any other sink build the boot script does not write `/run/dts25/sink-ok`, the app
  reports "This TV's LG audio sink build is not on the tested list", and HD is refused
  (core and decode still work). The only things that read `/run/dts25/sink-ok` are the app's readiness check and the
  plugin, and they test only that the file exists. A second press on **DTS-HD and TrueHD**
  writes `/run/dts25/home/dts25/try-untested-sink`, and while it exists the boot script
  writes `sink-ok` for any sink build it can hash. That is untested. It lifts only the sink
  list: the kernel module keeps its own refusals. Picking **DTS** or **Let the TV decode it**, or
  **Remove from TV**, deletes it.
- **AV Sync does nothing during full DTS-HD and TrueHD passthrough.** LG's sound delay crashed the audio
  chip on a tester's C5 at the start of TrueHD films, so it is held at 0 until the film ends
  ([details](docs/PASSTHROUGH.md#full-dts-hd-over-earc)). Set a delay on the receiver instead.
- **Receivers without DTS-HD.** The boot script follows arccontroller's `getARCState` and
  writes the marker `/run/dts25/home/dts25/decode-dts` when the receiver's audio
  descriptors have no DTS-HD (format code 11), and removes it when they do. An empty list
  (no receiver, eARC not up yet) keeps the last decision. With **DTS-HD and TrueHD** picked,
  the marker keeps `dtsdec` from sending DTS-HD while TrueHD still goes out as a bitstream.
  On webOS 25, with Digital Sound Output on Pass Through, it sends the DTS core instead if the
  receiver lists DTS (a Sonos Arc). Tested on one C5 with a Sonos soundbar. It decodes every DTS track on
  webOS 26, where the core is noise, for a receiver without any DTS, and while **5.1 when the TV
  decodes** is on, because that is lossless and the core isn't. The marker is read when a DTS
  track starts, so it applies from the next video. With only **DTS** picked it does nothing and
  the DTS core passes through.
  Some receivers play DTS-HD without listing it (a Samsung HW-Q70T plays DTS:X and lists
  none, issue #71) and their list cannot be told from a Sonos Beam Gen 2's. The app's
  **My receiver plays DTS-HD anyway** switch (off by default, shown with DTS-HD on) writes
  `/run/dts25/home/dts25/rx-plays-dtshd`. While it exists the watcher never writes
  `decode-dts` and removes it, so DTS-HD goes to the receiver. The DTS:X hook above does not
  help such a receiver: it only sets a bit on a DTS-HD descriptor the receiver already lists.
- **Receivers without any DTS.** The same watcher writes `/run/dts25/home/dts25/rx-no-dts`
  when the list has no DTS of any kind (a Klipsch Flexus Core 200, issue #59). DTS is then
  decoded on the TV with only **DTS** picked too, and the route log says `dts: decoding, only
  TrueHD goes to the receiver`. The list comes from the HDMI ARC receiver, so the marker holds
  only while the sound output is HDMI ARC: on optical it is removed, and it is read again
  when the output returns to HDMI ARC (issue #94).
- **Videos only.** LG applies −3 dB / +3 dB to audio-only files (music), which breaks
  the bitstream, so an audio-only DTS file can come out as loud noise.
- **Plain DTS is loud noise on webOS 26.** Testers on a C2 (optical), a G3, a C5 and a G5 got
  noise with **DTS** picked. It works on one C6 (43.11.71) with a JBL Bar 9.1 on eARC, after
  pressing **DTS** twice (issue #187). The cause is in how
  webOS 26 plays the stereo stream that carries the core, and isn't known in detail. So
  `dtsdec` decodes DTS there instead of sending the core, also when **DTS-HD and TrueHD** is
  picked but its route isn't ready. The route log says `dts: plain DTS is noise on webOS 26,
  decoding`. An update does this for a TV that already had **DTS** picked, once Enable has
  put the new decoder on it.
  - On eARC, pick **DTS-HD and TrueHD**. It sends plain DTS tracks too, inside the DTS-HD
    carrier: a C2 on webOS 26 with an LG S95TR showed DTS for a DTS 5.1 track (issue #97).
    The receiver has to list DTS-HD, otherwise the TV decodes DTS on webOS 26.
  - On optical, or on a TV that can't load the kernel module (C6, G6, B6), the TV decodes DTS on
    webOS 26, unless the last step below works on it.
  - To hear for yourself whether your TV has the noise, turn the receiver down and press **DTS**
    twice, or create `/run/dts25/home/dts25/try-plain-dts` next to `passthrough`. Any other
    choice, or **Remove from TV**, deletes that file.
- **48 kHz, 16-bit DTS core** (every DTS track in MKV, MP4 and TS). Anything else is
  decoded.

How it works: the marker `/run/dts25/home/dts25/passthrough` turns it on. A watcher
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
that renders a DTS test clip twice (DRC off vs. your saved settings)
and reports a measured dB delta, so you don't have to trust your ears alone.
See
[`docs/WEBOS25-DTS.md#loudness--make-up-gain`](docs/WEBOS25-DTS.md#loudness--make-up-gain)
for the mechanism (including the DRC model and the LG evidence behind it) and
[`restore/TUNING-RUNBOOK.md`](restore/TUNING-RUNBOOK.md) for the by-ear tuning
steps and the test/rebuild/verify/release loop.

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
| LG G2 OLED55G26LA (webOS 10.2.2) | 1.24.0 | `ff330d3578ce83da402d686f4b5ad5c4` | `09d6385016be02c4552e719f3a01ef52` | `b0380d3c66d382c15504b81b09ff94bd` |
| LG C2 OLED55C21LA (webOS 10.3.1) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG CS OLED55CS6LA (webOS 10.3.1) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG C4 OLED77C4PUA (webOS 10.3.1, firmware 33.31.69) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG UR7500 43UR7500PSC (webOS 10.3.1) | 1.24.0 | `73e01f3d1ed9d9feb95f1260bfdda2f9` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG G5 OLED77G54LW (webOS 11.2.0) | 1.24.10 | `cb40b8b3bcda13d2c5a662762f8ff1b2` | `8fa3f7b96a045765a28a62011ff02a66` | `fc717f70284deebecd4a1ea1254617e7` |
| LG C5 OLED65C5PUA (webOS 10.3.0, firmware 33.30.80) | 1.24.0 | `cda26d25d5f5ea2dac269b79f50bf2b6` | `393fafc4eab7bfc7e84166cff8778115` | `7e8dd94b0b3659b5eb9f0f7735b14cb3` |
| LG C5 OLED65C5PUA (webOS 11.2.0) | 1.24.10 | `cb40b8b3bcda13d2c5a662762f8ff1b2` | `8fa3f7b96a045765a28a62011ff02a66` | `fc717f70284deebecd4a1ea1254617e7` |
| LG G2 OLED77G23LA (webOS 11.2.0) | 1.24.10 | `cb40b8b3bcda13d2c5a662762f8ff1b2` | `d4e37523bcd2b00c16fc8792d75e1ae4` | `66ac51a0c81efbb8a705d0c60ab62cfa` |
| LG G5 OLED65G56LS (webOS 10.3.0) | 1.24.0 | `3c8efc3a8af078f64d18fd2ce4f3ef71` | `18172fc834da68c7f31f36e46afbc5bd` | `2c7a44bc37a01a9f22adf93444467655` |
| LG G5 OLED65G56LS (webOS 11.2.0, firmware 43.21.96) | 1.24.10 | `b6bd548d7ce362613fff6674a4556b85` | `eb2eb413e1c7eb79e5b2410e8874c42b` | `a5faf1715dd48b1545bfdb2df8368925` |
| LG UA73 55UA73006LA (webOS 10.3.2) | 1.24.0 | `3697edfd5fbb50309c54d28f76b6fc6b` | `d79a311c3783a7498576b7a88c0c8a97` | `772fb3b29e224423035eec9e93615b23` |
| LG UT81 75UT81006LA (webOS 10.2.2) | 1.24.0 | `5cf50dcb495ff34ced38a6ed3798d87e` | `09d6385016be02c4552e719f3a01ef52` | `b0380d3c66d382c15504b81b09ff94bd` |
| LG C6 OLED77C6ELB (webOS 11.1.0, firmware 43.11.71) | 1.24.10 | `ef654f3c0a6d55000e261967e1a13ca3` | `b1e1c1de5cc96b24511710c5a9566dd5` | `a99bb8693c4694d491e7a6d0217b4ae3` |
| LG C6 OLED77C62LA (firmware 43.21.79) | 1.24.10 | `6f65d9b227544502e89031d3f1fc7288` | `24a41b3fb814b8df8d87b4748d57541d` | `4c0ba70033691ff1c665f8c8356fd46f` |
| LG B5 OLED48B5PUA (firmware 43.22.72) | 1.24.10 | `4626c50fefd51be7df5ecef78241eab3` | `61cd58e420b151d168d8a53ac0a71c0e` | `ab6f349937c03ba95d0ebcfcb0d625e1` |
| LG B4 OLED55B46LA (firmware 43.22.79) | 1.24.10 | `4626c50fefd51be7df5ecef78241eab3` | `4ecaf3c54aeeb62549eab2b1e24876b9` | `f1eb4c9aa6989487493ac58eb9543afa` |
| LG B6 OLED55B62LA (firmware 43.22.31) | 1.24.10 | `c476594b0c6a0316e6b2027458547508` | `49aba4f6213ad4e7399e16f4a9b8f63a` | `510a75379cd8d22e56728c246326a1cb` |
| LG C6 OLED77C6HUP (firmware 43.21.98) | 1.24.10 | `c476594b0c6a0316e6b2027458547508` | `49aba4f6213ad4e7399e16f4a9b8f63a` | `510a75379cd8d22e56728c246326a1cb` |
| LG G6 OLED65G66LS (webOS 11.2.0, firmware 43.22.54) | 1.24.10 | `c476594b0c6a0316e6b2027458547508` | `49aba4f6213ad4e7399e16f4a9b8f63a` | `510a75379cd8d22e56728c246326a1cb` |
| LG C4 OLED77C47LA, G4 OLED77G45LW, C3 OLED65C38LA (firmware 43.21.96), G3 OLED77G36LA (43.22.04), C2 OLED48C24LA, G2 OLED65G23LA (43.22.27) | 1.24.10 | `b6bd548d7ce362613fff6674a4556b85` | `fc669a9c2b03581fcb2f88654129989d` | `45eade4fe51301b9b736fe6789669018` |
| LG B3 OLED55B33LA, A2 OLED55A29LA (webOS 10.3.2, firmware 33.31.75) | 1.24.0 | `73e01f3d1ed9d9feb95f1260bfdda2f9` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG C3 OLED55C35LA (webOS 10.3.1, firmware 33.31.68) | 1.24.0 | `0fd6d65ac9e3a78b393a615eaff8ac0b` | `cf4d9bb9e3c3ad83f1a75a399d2f0b93` | `772fb3b29e224423035eec9e93615b23` |
| LG C3 OLED65C31LA, G3 OLED65G33LA (webOS 11.2.0, firmware 43.21.71), G4 OLED55G42LW (43.21.73), C2 OLED65C22LB (43.21.74) | 1.24.10 | `cb40b8b3bcda13d2c5a662762f8ff1b2` | `d4e37523bcd2b00c16fc8792d75e1ae4` | `66ac51a0c81efbb8a705d0c60ab62cfa` |

A TV whose stock hashes are **not** in the table is refused by default — Enable/the boot
hook show the probed values so they can be reported for a future entry — with an explicit
two-step **Turn on and try it** opt-in that applies the override only if the
payload's own dynamic dependencies actually resolve on that TV. This is deliberately **not**
a soname-equality check against stock: the verified C5's **stock** `libgstlibav.so` links
**ffmpeg 5.x** (`libavcodec.so.59`, `libavformat.so.59`, `libavutil.so.57`,
`libavfilter.so.8`, 145352 B, md5 `0fd6d65ac9e3a78b393a615eaff8ac0b`), while **ours** links
**ffmpeg 4.4** (`.58`/`.58`/`.56`/`.7`) resolved through
`RUNPATH=/run/dts25/home/truehd/libs` — a check that demanded matching stock sonames
would reject the very TV the payload is verified on. Enabling therefore moves gst-libav's
software decoders from LG's ffmpeg 5 build to our ffmpeg 4.4 build.

**Firmware-drift stand-down.** `/run/dts25/home/dts25/stock.fp` records, from the last time the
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

**Registry commit gate.** After binding, the regenerated registry is only mounted over
`/mnt/flash/data/gst_1_0_registry.arm.bin` if `dtsdec`, `avdec_truehd`, `adecswitch`,
`qtdemux`, `tsdemux`, **and** `matroskademux` all survive the scan; if any is missing, the
binds are dropped instead and the TV is left on its stock registry.

**Removing the app without Turn off.** The boot script and all our files go with the app's
folder, so nothing of ours runs at the next boot. Nothing else on disk names them: the registry
there is LG's, and the hook and the two env files are links that point
at nothing, which the TV ignores. Until then a small watcher the boot script starts looks
every 5 seconds, sees that the app's folder is gone and undoes the rest: binds, registry,
edidType, the links. If the TV loses power in those seconds with **Show DTS tracks in apps** on,
edidType stays at `TrueHD+dts`: installing the app again and turning the switch on and off puts it
back. It waits while an app is being installed, so an update that moves the
folder aside doesn't set it off. Until it has run, our `libgstlibav.so` stays bound and can't
find its FFmpeg libraries, so AAC through gst-libav fails: for 10 seconds when measured on a C5.
LG's registry is put on disk before ours is mounted over it. If LG's can't be rebuilt, the file is
emptied and LG's own service scans again at the next boot.

**Self-heal for an install in `/var/lib/webosbrew`.** At boot, finding neither the app's
folder nor `/var/lib/webosbrew/dts25/.cli-install`, the hook does the same clean-up, removes
the state folders and unlinks itself. `.cli-install` is written by `install.sh`, so an SSH
install is never healed away by mistake.

**A refused install reverts, it does not stop half-way.** Both installers drop existing binds before
they measure (so the fingerprints they read are pristine), which means a refusal on a TV that *was*
enabled would otherwise leave it with the binds gone but our registry still live. Every refusal branch
therefore stands the TV down properly — binds dropped, ours over the registry included — and the message says what happened rather than claiming nothing changed.

**Disable and Uninstall can report a deferral.** Both are gated on the stock-registry rebuild
succeeding. If it fails, the app answers with `registryReverted: false` (and `uninstallDeferred: true`
where files were kept), the staged files stay put, and the UI says so instead of printing "registry
restored to stock" — because in that state our decoder may keep working until the registry is rebuilt.
`uninstall.sh` prints the same thing as `INCOMPLETE` and asks for a re-run. A revert that did not happen
is never reported as a clean one; the same applies to an override that could not be detached even
lazily, which surfaces as `unmountWarning`.

**Cleanup is deferred rather than half-done.** While one of our plugins can't be detached, or a
registry an older release left on disk still names them, deleting the files would leave the live
registry pointing at nothing, which broke other apps' audio on a real C5 on 2026-07-23. So the
clean-up rebuilds LG's registry *first* and deletes our files only if that worked. If not, it keeps
the files, says so, and tries again at the next boot. `uninstall.sh` follows the same rule and asks
for a re-run.

**An incomplete install is refused, not deleted.** Self-heal only fires when nothing owns the
install any more (no app directory *and* no `.cli-install`). A payload that is merely incomplete —
`libgstdtsdec.so` or `libgstlibav.so` missing — is a different case: the hook binds nothing, deletes
nothing and keeps the boot hook, so re-opening the app or re-running `install.sh` repairs it. It does
repair one thing: if a registry of ours is still live while our plugins are gone, it puts LG's
back. The two container demuxers stay **optional** — a build without
`demux-out/` is a normal MKV-only install, not a fault.

**Forcing from the CLI.** The app's two-step **Turn on and try it** only ever offers itself for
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

**Read-only preflight.** `W25_CHECK=1 sh /run/dts25/home/dts25/init_dts25.sh` runs the whole gate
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
updating the app, never Enable, because that would overwrite the newer gate
with the older one. A deliberately Disabled TV is not nagged either. The stamp is
`W25_GATE_VERSION` in `restore/init_dts25.sh`. It is versioned
independently of the app version on purpose: a cosmetic app release must not invalidate a current hook,
and a gate change must not hide behind an unchanged app version. The app additionally md5-compares what
Enable *would* write against what is installed, so an un-bumped stamp is still caught.

**Reversibility, precisely.** Most of the mechanism above is a **bind-mount** over a stock
file, undone by Disable/Uninstall. Note a reboot does *not* disable anything: it drops the
mounts, then the boot hook re-applies them. Only Disable/Uninstall removes the hook. (A
half-applied Enable is the exception — its recovery marker survives, so the next boot
detaches and refuses instead of retrying.) The GStreamer plugin
registry is a bind too. Only one that a release up to 2.113 copied over LG's has to be
regenerated from the pristine on-disk plugins (`uninstall.sh` step 2b). A bind can also be **busy** at Disable time — on the C5,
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
own live `/etc` files (steps 3 and 4 of [How the fix works](#how-the-fix-works)). This package
**ships no LG config file**.

## Building and maintaining

### Build

The binaries are committed, so `install.sh` works without a build. Which script makes which
file, how to run each one, and what to test before committing the result are in
[`RELEASING.md`](../RELEASING.md). Every build prints an ABI report (ELF class, `e_flags`,
`NEEDED`/`RPATH`, highest GLIBC symbol). Check that it says soft-float `0x05000200` before you
copy anything to a TV.
