# Releasing (webOS 25 / `dts_restore_plus`)

This fork ships **prebuilt binaries, verified on a TV** except where this page says otherwise.
Releases are cut by **pushing a version tag**: a GitHub Action (`.github/workflows/release.yml`)
packages the committed binaries and publishes the assets. **It does not rebuild the `.so` from
source.** The committed binaries are what users get, so they must be current *before* you tag.

## Build reproducibility check (CI)

`.github/workflows/build.yml` rebuilds the eleven binary folders from source on
GitHub's arm64 runners and compares them with the committed binaries by SHA-256
(`.github/scripts/compare-build.py`). It runs on pushes to `main` and on pull
requests that touch the sources, build scripts, binary folders or the kernel
module, and by hand from the Actions tab. A rebuilt binary that differs from
the committed one, or a missing one, fails the check, and only then are the
rebuilt files uploaded. It publishes nothing: releases stay as described above,
and on-device testing is still required. Kernel modules are built compile-only,
without the private firmware captures, so their export checks against a real
kernel do not run in CI. The inherited CX/C2 binaries in `gst/` are not rebuilt; the Tests
workflow checks that `gst/libgstmatroska.so` is upstream's file plus our one patch.
Proposed by shark300 in [issue #64](https://github.com/josippapez/dts_restore_plus/issues/64).

## The rule (read this before changing anything binary-affecting)

The single source of truth for the shipped binaries is:

```
gst/                          four LG GStreamer 1.14.4 legacy plugins (CX/C2 app payload);
                              libgstmatroska.so has our patch for silent MKV tracks
webos25/restore/out/         libgstdtsdec.so                     (DTS decoder, ffmpeg dca static)
                              lgroute-control                     (ALSA mixer validation/recovery helper)
webos25/restore/truehd-out/  libgstlibav.so + libav*/libsw*      (TrueHD/MLP)
webos25/restore/switch-out/  libgstadecswitch.so                 (track A stream-switch bin)
webos25/restore/edid-out/    libedidaudio.so                     (eim hook: DTS on the HDMI inputs only with its switch)
                              libearcdtsx.so                      (arccontroller hook: DTS:X for a
                              receiver that lists DTS-HD without it, the app's DTS:X switch;
                              with dts25/earc-mat, MAT on its TrueHD SAD)
                              libedidhdmi.so                      (eim hook on a C1/G1: DTS on the one HDMI
                              input that earc_route plays; experimental opt-in, off by default, no TV has run it)
webos25/restore/demux-out/   libgstisomp4.so, libgstmpegtsdemux.so (MP4/TS/M2TS DTS and TrueHD,
                              MP4/M2TS Dolby Vision profile 7), libgstmatroska.so (MKV DV profile 7)
                              libgstmpegpsdemux.so (DTS in .vob; not verified on a TV yet)
                              libgstvideoparsersbad.so (HEVC Dolby Vision profile 7 RPU normalization)
webos25/restore/fel-out/     libgstdovifel.so                    (Dolby Vision profile 7 with its full enhancement
                              layer: experimental opt-in, off by default)
webos25/restore/ts114-out/   libgstmpegtsdemux.so                (1.14.4 build, C2 app profile)
webos25/restore/p7-114-out/  libgstdovip7.so, libgstmatroska.so  (1.14.4 build, C1/G1 Dolby Vision profile 7)
webos25/restore/fel-114-out/ libgstdovifel.so                    (the same for C1/G1, GStreamer 1.16:
                              experimental opt-in, off by default)
webos25/restore/p7-cx-out/   libgstdovip7.so, libgstdovifel.so   (both for the CX and GX, GStreamer 1.14:
                              experimental opt-ins, off by default, no TV has run them)
webos25/restore/https-out/   libnettle-fast.so, libgstsoup.so    (faster AES-GCM for LG's player over https, C1/G1
                              on 03.53.45 and CX on 04.64.00: experimental opt-in, off by default)
webos25/restore/gst116-out/  libgstdtsdec.so                     (GStreamer 1.16 dtsdec, C1/G1: root
                              installer and C1 app profile)
                             libgsttruehddec.so                  (GStreamer 1.16 TrueHD/MLP decoder, C1/G1:
                              experimental opt-in, off by default)
webos25/restore/lm21u-out/   libgstdtsdec.so                     (GStreamer 1.16 dtsdec for webOS 6 TVs with
                              the LM21U chip, run on a B1 and a QNED91)
webos25/restore/p7-lm21u-out/ libgstdovip7.so                    (Dolby Vision profile 7 on those TVs, one layer
                              or both: experimental opt-in, off by default, no TV has run it)
webos25/restore/gst114-out/  libgsttruehddec.so                  (GStreamer 1.14.4 TrueHD/MLP decoder, CX
                              and C2/G2/CS: experimental opt-in, off by default)
                             libgstdtsdec.so                     (GStreamer 1.14.4 dtsdec, Realtek webOS 5 TVs:
                              experimental opt-in, off by default)
                             libgstdtseac3.so                    (GStreamer 1.14.4 DTS to Dolby Digital Plus
                              converter, webOS 5: experimental opt-in, off by default)
webos25/restore/gst118-out/  libgstdtsdec51.so, libgsttruehddec51.so (GStreamer 1.18 decoders with 5.1 PCM output,
                              C2/G2/CS: experimental opt-in, off by default)
webos25/restore/kmod-out/    earc_route-5.4.ko, earc_route-6.12.ko, earc_route-4.4.ko, earc_route-4.4-cx.ko (webos25/kmod, GPL-2.0-only)
webos25/restore/4.4-out/     libgstdtsdec.so                     (kernel 4.4 build: webOS 6 C1/G1 and the CX)
```

The app's `webos25/app/payload/**` `.so` are **git-ignored** generated copies. At
package time the webOS-25 payload comes from `webos25/restore/**`, while the shared
CX/experimental-C2 legacy payload comes from the four tracked files in root `gst/`.
Never edit a generated `payload/**` binary.

**If you touch anything that affects those binaries, you MUST rebuild + re-verify
+ re-commit them, then re-release.** "Affects those binaries" includes:

- the sources of the committed binaries, all in `webos25/restore/src/`:
  `gstdtsdec.c`, `gstdtsdec.h`, `dtsdec-track.h` (the DTS patch);
  `lgroute.c`, `lgroute.h`, `lgroute-graph.h`, `lgroute-delay.c`, `lgroute-delay.h` (linked into
  `libgstdtsdec.so`);
  `lgroute-control.c`, `lgroute-control.h` (linked into `libgstdtsdec.so` and
  `libgstadecswitch.so`, and built alone as `out/lgroute-control`; both `gst118-out/` files link
  `lgroute-control.c` too).
  `4.4-out/libgstdtsdec.so` is built from `gstdtsdec.c`, `lgroute-control.c` and most of these
  headers too, so rebuild it with `build-4.4.sh` when they change;
  `luna-call.h` (linked into `libgstdtsdec.so`, `libgstadecswitch.so` and both `gst118-out/` files);
  `gstadecswitch.c`, `gstadecswitch.h`, `truehd-mat.h` (TrueHD on LG's own decoder, checked on a C5
  with firmware 33.31.68 and a C6 with 43.21.98, the other rows of `lg_decoders[]` have run on no TV); `truehd-atmos.h`, `mlp-bitstream.h`, `atmos-state.h`,
  `audio-label.h` (TrueHD Atmos detection and LG's input label); `edidaudio.c`, `edidaudio.h`; `earcdtsx.c`, `earcdtsx.h`;
  `gst116/gstdtsdec-c1.c` and `gst116/gstdtsdec116.c` (the C1/G1 dtsdec in `gst116-out/`, verified on
  a C1, not a C5; the second is included by the next two dtsdecs too, so all three change);
  `gst116/renderer-gate.h` (the noise guard's side of `gst116-out/` and `4.4-out/`, see below);
  `gst116/gstdtsdec114.c` (the Realtek webOS 5 dtsdec in
  `gst114-out/`, see below); `gst116/gstdtsdeclm21u.c` (the LM21U dtsdec in `lm21u-out/`, see below);
  `gst116/gsttruehddec116.c` (the C1/G1 TrueHD decoder in `gst116-out/`, and the CX build of it in
  `gst114-out/`, see below); `gst114/gstdtseac3.c` (the webOS 5 Dolby Digital Plus converter in
  `gst114-out/`, see below); `gst118/gstpcm51dec.c` (both files in `gst118-out/`, see below)
- the `dts_support` demuxer patch, the DTS-HD substream (0x72) tsdemux patch, the Dolby
  Vision profile 7 matroska/qtdemux patches, or their version, in `webos25/restore/build-demux.sh`
- the TrueHD/AC-3 tsdemux patch in `webos25/restore/patch-hdmv-truehd-ac3.py`
- the MKV patch for silent tracks in `webos25/restore/patch-mkv-gaps.py`, used by `build-demux.sh` and
  `build-p7-114.sh`: rebuild both and run `src/test/mkv-gaps/run.py`. The CX and C2 family get the
  same change from `webos25/restore/patch-cx-mkv-gaps.py`, so change both together. LG's own readers
  get it on the TV from `webos25/app/service/lib/mkv-readers.json` (`patch-lg-mkv-gaps.py`): no
  binary of theirs is committed
- the MKV patch for Blu-ray style Dolby Digital Plus in `webos25/restore/patch-mkv-ddp-core.py` and
  `src/matroska-ddp-core.h`, used by `build-p7-114.sh` only: run `src/test/mkv-ddp-core/run.py`, and
  have a C1 with a receiver play such a film
- the MKV patch for fonts over 50 MB in `webos25/restore/patch-mkv-large-fonts.py`, used by the same
  two scripts: rebuild both and run `src/test/mkv-fonts/run.py`. The CX and C2 family don't have it
- the M2TS Dolby Vision profile 7 patch in `webos25/restore/patch-m2ts-p7.py` and
  `webos25/restore/src/tsdemux-p7.h`
- the dual-track MP4 Dolby Vision profile 7 patch in `webos25/restore/patch-mp4-p7.py` and
  `webos25/restore/src/qtdemux-p7.h`
- the MP4 TrueHD and large `moov` patch in `webos25/restore/patch-mp4-truehd.py` and
  `webos25/restore/src/qtdemux-truehd-index.h`
- the MP4 subtitle patch in `webos25/restore/patch-mp4-text.py`
- the HEVC parser's Dolby Vision profile 7 RPU normalization in
  `webos25/restore/patch-p7-rpu-state.py`, `webos25/restore/src/dovi-rpu-normalize.h`, and
  `webos25/restore/src/gstdovip7.c`
- the LM21U profile 7 parser in `p7-lm21u-out/`: `webos25/restore/src/gst116/gstdovip7lm21u.c`, `dovi-rpu-own.h`,
  `dovi-rpu-p81.h` and `dovi-rpu-normalize.h` (see below)
- the FEL plugin in `fel-out/`: `gstdovifel.c`, `felshvc.c`, `felshvc.h`, and `dovi-rpu-normalize.h`
  above, all in `webos25/restore/src/`. `fel-114-out/` is built from the same files and
  `compat-fel-114.h`, so rebuild it with `build-fel-114.sh` when they change
- profile 7 on webOS 5 and 6: `dovi-rpu-webos5-6.h`, `dovi-rpu-own.h` and `dovi-rpu-p81.h` in
  `webos25/restore/src/` go into `libgstdovip7.so` of `p7-114-out/`, `fel-114-out/` and both files of
  `p7-cx-out/`. That last folder also has `compat-p7-cx.h` and is built by `build-p7-cx.sh`
- the https files in `https-out/`: `gstsoupfast.c` and `nettle-2.7.1-armv8.patch` in
  `webos25/restore/src/https/`, built by `build-https.sh`
- `webos25/restore/build.sh`, `build-truehd.sh`, `build-demux.sh`, `build-switch.sh`,
  `build-edid.sh`, `build-ts114.sh`, `build-p7-114.sh`, `build-gst116.sh`, `build-gst114.sh`, `build-lm21u.sh`, `build-p7-lm21u.sh`, `build-gst118.sh`, `build-fel.sh`, `build-fel-114.sh`, `build-p7-cx.sh`, `build-https.sh`, `build-4.4.sh` (and `src/lgroute-4.4.c`, `src/lgroute-4.4.h`,
  `src/compat-4.4.h`, `src/gstdtsddp.c`, `src/eac3-silence.h`, which `gstadecswitch.c` uses too)
  (toolchain, flags, pinned sources, ABI — for `build.sh` that includes the ffmpeg
  `n4.4.4` tag, its configure flags and the pinned Debian snapshot)
- the kernel module in `webos25/kmod/`: `core/`, `platform/`, `target/`, `earc_route_brk.c`,
  `build.sh`, `build.py`. Rebuild with `webos25/kmod/build.sh` (see its
  README), copy `out/earc_route-*.ko` into `webos25/restore/kmod-out/`, and run the
  module on a TV of that kernel generation (audit, self-test, the mode the opt-in
  loads, unload) before committing it

`earc-route-load.sh` is not vendored: the release workflow copies it from `webos25/kmod/` into
the CLI tarball's `kmod-out/` and the app's `payload/webos25-hdmi/` and `payload/4.4/`. The 6.12
module has run on a C3, C4, G2, G3 and G5 with webOS 26 (kernel 6.12.44-352) and loads there without
an extra step. On a kernel nobody has tested, the app asks for a second press first.

**The C1 TrueHD decoder is an opt-in that no TV has run.** `gst116-out/libgsttruehddec.so`
is checked by `build-gst116.sh` only: the ABI report and its QEMU tests, which decode
`testfiles/TrueHD-5.1.mkv` bit-exact against a reference mix. Nothing stages, scans or ranks
it until the user turns on **Decode TrueHD** under **More settings** in the app, or runs the
root `install.sh --truehd`. With the switch off a C1 install is the same as before it existed
(`c1.test.js` checks the rank file, the scan path and the binds). After changing its source, rebuild, commit the binary and the report
with the source, and have it played on a C1 before the switch loses its experimental label.

**The CX TrueHD decoder is the same kind of opt-in.** `gst114-out/libgsttruehddec.so` is
`gsttruehddec116.c` built by `build-gst114.sh` against LG's GStreamer 1.14.4 headers (a 1.16
plugin is refused by a 1.14 core). Debian 11's libm exports `exp`, `exp2`, `log` and `pow` as
`GLIBC_2.29`, which the CX's glibc 2.28 lacks, so the script pins them to `GLIBC_2.4` and fails
the build on any symbol newer than 2.28. Its BUILD-REPORT.txt holds the ABI report and the QEMU
tests (matroskademux 1.14.4 into truehddec, bit-exact against the same reference mix
minus its first 640 frames: LG's 1.14.4 matroskademux drops an audio block that comes before the
first video key frame, and TrueHD needs the next major sync, so a CX loses the first 13 ms). It goes
into `payload/cx-truehd/` (not `payload/cx`, which the C2 profile shares). The
[C2/G2/CS profile](webos25/app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in) has the same
switch and uses this file unchanged. No TV of that profile has run it. The app offers the
switch only after the status probe passes on the TV, and `install.sh --truehd` runs the same
check. Two CX TVs on 04.64.00 have played TrueHD with it: an OLED55CX6LA, as PCM 2.0 on a Denon
(#86), and an OLED55CXPTA. Changing `gsttruehddec116.c` changes both `gst116-out/` and
`gst114-out/`.

**The noise guard on the C1, G1 and CX has two sides.** LG's PCM renderer turns a DTS bitstream into
loud noise while its metadata type is above 1. `dtsdec` names each stream in
`/run/dtsc1/last-decision` (`4.4-out/`: `/run/dts25/lgroute.log`) and waits. The watcher in
`init_dts.sh`, `cx-shell.js` and `init_4.4.sh` sets the type to 0 and answers in `renderer-ok`, so
change all of them together. It must never read a `status`, `lstatus` or `prop` file below
`/proc/aaudio`: that makes the audio DSP print, which has crashed one. `build-gst116.sh` and step 17 of
`run-tests.sh` test the decoder's side, `c1.test.js` and `hd-4.4.test.js` the watcher's. After a
change, have a C1 or G1 (`gst116-out/`) and a C1 and a CX (`4.4-out/`) play DTS after an MP3 or Dolby
Atmos, with the receiver turned down. A C1 and a G1 have run the `gst116-out/` side: DTS after an MP3
reached a Denon as DTS (#151), and DTS after Dolby Atmos had no noise on a G1 (#143). Nobody has
played a plain DTS track with the `4.4-out/` side yet, or tried a CX.

**The Realtek webOS 5 DTS passthrough is an opt-in that three TVs have run** (#129, a 55NANO916NA on 04.63.25, #145, an OLED55BX6LB on 04.64.00, and #156, a 65NANO79VND on 04.64.00). It is offered only
where the sound card is `Mars`, both of LG's gain controls have the expected layout and the TV's
GStreamer loads the decoder. `gst114-out/libgstdtsdec.so` is `gstdtsdec114.c`: the C1's dtsdec behind
a gate that sends silence until the boot script's watcher has put LG's gains at 0 dB, because any
other gain turns the bitstream into loud noise. The two talk through `/run/dtsc1/last-decision` and
`/run/dtsc1/gains-ok`, so change both together. `build-gst114.sh` tests the plugin's side and
`realtek.test.js` the watcher's. After a change, have a Realtek TV play a film from its start, after a seek,
a pause and a second film, and check that its own speakers sound right afterwards.

**The LM21U dtsdec has run on three TVs.** A UR73 with webOS 23 gets it too: it decodes DTS there (#166), Dolby Digital 5.1 isn't confirmed
([app README](webos25/app/README.md#ur73-stereo-or-dolby-digital-51)). On webOS 6 TVs with the LM21U chip (an OLED55B16LA, #130,
and an 86QNED919PA) the C1's DTS passthrough is loud noise at the receiver.
`lm21u-out/libgstdtsdec.so` is `gstdtsdeclm21u.c`, which includes the C1's `gstdtsdec116.c` unchanged
and never lets its IEC 61937 bursts out. With the same opt-in and the same live check it hands LG's
own sink the DTS frame in the form LG's own decoders use there (`dts-native`), or, with the flag
`passthrough-dd` next to `passthrough`, the DTS core encoded again as Dolby Digital at 640 kb/s
(`dolby-digital`). Anything unexpected is decoded to stereo as on a C1. `build-lm21u.sh` builds it
with the toolchain and sysroot of `build-gst116.sh` and runs `src/test/lm21u-tests.sh` under QEMU
against `src/test/gstlmfakesink.c`, a stand-in that reads buffers as LG's sink does, and then
builds six broken copies of the source and requires that the test for each fails.
`sh src/test/run-lm21u-host.sh` runs the same tests on a host build with AddressSanitizer. With `passthrough-dd` both TVs play DTS on an eARC soundbar, which shows Dolby. With `passthrough`
alone the QNED91 is silent and the B1's soundbar shows PCM. Nobody has reported a seek, a pause or a
second film yet. After a change, have a tester play a DTS and a DTS-HD film from the start, after each
of those, and switch to the TV speakers mid-play.

**The LM21U profile 7 parser is an opt-in no TV has run.** `p7-lm21u-out/libgstdovip7.so` is
`gst116/gstdovip7lm21u.c`, built by `build-p7-lm21u.sh` with the toolchain of `build-fel-114.sh`. It has the
name and place of the C1's `dovip7parse`, and the boot script uses it only while one of its two switches is on.
With `base` it makes one layer of profile 8.1 (`dovi-rpu-p81.h`, without LG's library), with `full` it leaves
both layers in the stream. The host tests (`src/test/test-dovip7-lm21u.c`) check both, skips, and that every
other stream stays as it is. The committed file also ran under QEMU in LG's own player, decode proxy and
OMX plugin from 03.53.45, and what they handed to the chip was compared with the film and with
`dovi_tool -m 2 convert --discard`. What the chip makes of it is the open part: after a change, have a tester play a
profile 7 MKV with each switch and send a full report **while it plays** (`u8DVProfile` and the `BL pts` and
`EL pts` lines).

**The webOS 5 Dolby Digital Plus converter is an opt-in that one BX has run, with test clips and one film.**
`gst114-out/libgstdtseac3.so` is `gst114/gstdtseac3.c`, built by `build-gst114.sh` with a static
FFmpeg of its own (the dca decoder and the eac3 encoder, with NEON). It goes into
`payload/cx-eac3/`, and the app stages it only while **DTS as Dolby Digital Plus 5.1** is on. The
status probe offers the switch only on a Realtek TV (`marsPrereq`, as for the DTS passthrough), until a CX owner
has tried it, and where the TV's own GStreamer loads the file. The script's QEMU
tests check the shipped file (format, rate, every channel in its place, decodebin picks it), and
`webos25/restore/src/test/run-dtseac3.sh` tests the source: seeks, gaps, damaged frames, data that
isn't DTS, DVD packs, DTS-HD MA, and mono and stereo tracks. It also takes other DTS files, for 6.1,
7.1 and 96 kHz. After changing the source, rebuild, commit the binary and the report with it, and have it played on a
webOS 5 TV with a receiver.

**The C1/G1 Full Dolby Vision (FEL) plugin is an opt-in, confirmed by two testers.**
`fel-114-out/libgstdovifel.so` is the plugin of `fel-out/` for GStreamer 1.16. An OLED65C14LB
(03.53.45) played about 5 minutes of a profile 7 MKV with TrueHD Atmos with the test build, in a
web app with direct play: 13 pauses and skips, 6,769 frames, none dropped. A second C1 played
30 minutes of a film smoothly with the file of 2.120.1. The file of 2.126.0 played 2.5
minutes of A Bronx Tale smoothly in LG's Media Player on a C1 (03.53.45), and Gemini Man with 60
pictures a second without the second layer, as meant. The committed file only adds a log for the new
decoder (#169), which a C1 doesn't have. A whole film is not tested. Since 2.120.1 it adds the full frame for
**Full-frame Dolby Vision**, a switch the C1 doesn't have, takes pictures that nothing uses any
more out of the stream's lists, and leaves the second layer out of films above 30 pictures a
second. The last two have run on a C5, whose decoder works the same way. One more difference to
the test build is where the number of picture buffers comes from (`src/compat-fel-114.h`): LG's
decoder adds 4 of its own when the driver's `vdec_lite_model` is N, as on that C1, and by LG's
code 2 when it is Y, which no TV has confirmed. The test build always counted on 4. Ours gets the
number from the boot script. With a wrong number the film stands still or the decoder runs out of
buffers, so check both when you change it. The boot script and the app only use the plugin with
a `vdec.bin` on the list in `cx-constants.js` and `init_dts.sh`. Only that of 03.53.45 has run it on a
TV. LG's code of the others ran in a simulator: see
[`src/test/dovifel/README.md`](webos25/restore/src/test/dovifel/README.md). Do that first for a new
firmware, then add its hash.

**Profile 7 on webOS 5 and 6 converts its RPUs itself, and no TV has run that yet.**
`libgstdovip7.so` in `p7-114-out/`, `fel-114-out/libgstdovifel.so` and `p7-cx-out/` were rebuilt on
2027-01-02 with `dovi-rpu-p81.h` in place of LG's `librpu_m.so`. In an emulator with LG's C1 library,
films with a minimal enhancement layer, profile 8.1, HDR10 and the two-layer stream of FEL films come
out byte for byte as before. A film with a full one and the FEL switch off differs: LG's library left
its mapping as it was, now it is identity, as `dovi_tool` makes it. Have a C1 play both kinds.

**The CX and GX profile 7 files are opt-ins no TV has run.** `p7-cx-out/` has the two plugins above
with `compat-p7-cx.h`, built by `build-p7-cx.sh`, and the app adds `p7-114-out/libgstmatroska.so`, all in
`payload/cx-p7/`. LG's player there splits the Dolby Vision data off in front of the decoder and puts
it back by time, so each picture's RPU needs the time of its picture. After a change, play a film with
LG's `libdv_ves_dmx_m.so` and count pictures and metadata, then have a CX owner play it.

**The C1/G1 and CX https files are an opt-in, confirmed by one tester on a C1 and one on a CX.** `https-out/libnettle-fast.so` is
nettle 2.7.1 with ARMv8 AES-GCM, and `https-out/libgstsoup.so` loads it into LG's player only. An
OLED65C14LB (03.53.45) ran these exact files: one heavy scene never stopped in 3 plays, and stopped
in 1 of 2 with the switch off. A whole film is not tested. `build-https.sh` checks the
result against the unpatched nettle with `src/test/https/gcm-compare.c`. The boot script and the app only use them with the
`libnettle.so.4` of 03.53.45, or of 04.64.00 on a CX. LG's CX file has the same code as the C1's,
so both get these files. An OLED55CX6LA loaded them while it played a 58 Mbps film (#86). With the switch
off the film stopped once or twice a minute, with it on not at all, and the player used about 40 % less CPU time. After a rebuild, have a C1 play a large film over https.

**The C2/G2/CS 5.1 decoders are an opt-in no TV has run.** `gst118-out/libgstdtsdec51.so` and
`libgsttruehddec51.so` are `src/gst118/gstpcm51dec.c` built twice by `build-gst118.sh`. Its QEMU
tests cover the stereo output on a 1.18.4 core, bit-exact against FFmpeg. The 5.1 output, its
timing and the fall back to stereo are tested on the host by `src/test/run-pcm51.sh`, against a
stand-in for LG's sink. Neither shows what a receiver plays.

Both also play a clip through LG's own `decodebin3` under QEMU, on the system files of 13.30.50 and
23.25.55. Repeat that after a rebuild: a decoder that hangs LG's player can still pass
`build-gst118.sh`, which has Debian's `decodebin3`.

**The kernel 4.4 DTS-HD binaries run on testers' C1 and CX TVs, not on the C5.**
`4.4-out/libgstdtsdec.so` and `kmod-out/earc_route-4.4*.ko` go into `payload/4.4/` with
`init_4.4.sh`. The app stages and loads them only after the user picks **DTS-HD**. We have no C1
or CX, so a rebuild is tested in QEMU against extracted firmware, then run by a tester.

- **C1.** The `dtsdec` played DTS-HD MA 5.1 and 7.1 to a Denon. The module, with its HBR hooks
  armed by `es_*`, played TrueHD Atmos, DTS-HD MA and DTS:X from another app to an LG S95QR. With
  **Full-rate DTS-HD** on, a Denon showed DTS-HD MSTR on an OLED77C1PUB. The file of app
  2.115.0 played DTS-HD MA to a receiver on an OLED65C14LB. The committed one differs from it only in
  the names of local symbols.
- **C1, DTS from HDMI devices.** `edid-out/libedidhdmi.so` goes into `payload/4.4/` too. Both files ran
  on one C1 (03.53.45, HDMI 1) in test build 2.126.907 (#143). The module with **Prevent short
  dropouts** ran on the same C1 as its owner's build of the same source (#175).
- **CX.** The same `dtsdec` runs on kernel `4.4.84-219.jcl4tvmr.6` without the module: on an
  OLED55CX6LA (04.64.00) a tester's Denon showed DTS-HD. `earc_route-4.4-cx.ko` is the CX's own
  build of the module, loaded only with **Full-rate DTS-HD** on. The module and `libgstdtsdec.so`
  of app 2.110.1 to 2.112.0 start eARC once for each play. With them the tester's Denon switched
  modes once and showed DTS-HD for a 48 kHz and a 96 kHz file, and another app's sound worked
  afterwards (#86). After a switch from a DTS-HD track AC-3 could be silent there up to app
  2.112.1. With the module of app 2.112.2 it had sound. After a switch back the Denon could
  stay on Dolby Surround, up to app 2.112.3. With the committed module, in app 2.113.1, it shows DTS-HD
  again after each switch. Repeat switches in both directions when the module changes.

**Rebuilt on 2026-12-23 for a new settings path, not run on a TV yet:**
`fel-114-out/libgstdovifel.so` and both files in `gst118-out/`. They
read their settings under `/run/dts25/home` instead of `/var/lib/webosbrew`. The disassembly has the
same instructions as before, with only addresses changed, and the QEMU tests pass.

The C1's and the CX's builds share one ABI, so `init_4.4.sh` deletes the other kernel's build
before the loader runs.

Editing `install.sh` / `init_dts25.sh` / the app JS/HTML does **not** require a
rebuild — but still cut a new release so the tarball/`.ipk` carry the change.
The root `gst/*.so` files are inherited prebuilt artifacts and must remain unchanged
unless a separately verified CX/C2 binary update is intentionally being shipped. They are upstream's
files (`git show 730f00d:gst/<file>`) without the debug info, except `libgstmatroska.so`.

**`gst/libgstmatroska.so` is upstream's file with one patch, and no CX or C2 has run it yet.**
`webos25/restore/patch-cx-mkv-gaps.py` changes the code that sends GAP events for silent tracks and
nothing else: two instructions, 22 new ones after the code, and that segment's size. A build from LG's
public source would have changed the compiler (upstream used GCC 6.2) under the whole reader. To
change the patch, take upstream's file (`git show 730f00d:gst/libgstmatroska.so`), run the script,
and run the [comparison with upstream's file](webos25/restore/src/test/cx-mkv/README.md): every track,
buffer and event has to stay the same. `patch-cx-mkv-gaps.py --check` undoes the patch in memory and
expects upstream's exact file.

## The test clips

The app's package has no test clips. A TV downloads them from the pre-release **`test-clips-1`** when
somebody runs a test (`webos25/app/service/get-clip.js`). GitHub has no bandwidth limit on release
files. It does limit downloads from `raw.githubusercontent.com`, so don't move them there.

**Never delete that release or its files.** Every installed app that names it needs them.

To change or add a clip:

1. Put it in `webos25/restore/testfiles/` and read the warnings in
   [its README](webos25/restore/testfiles/README.md) first.
2. Publish all clips under the next number. Apps that are already installed keep using the old one:

   ```sh
   cd webos25/restore/testfiles
   gh release create test-clips-2 --prerelease --latest=false --target main \
     --title "Test clips for DTS Enabler" \
     --notes "The short clips DTS Enabler downloads when you run a sound test. There's nothing to install here." \
     DTS-in-mp4.mp4 DTS-HD-MA-5.1.ts DTS-HD-MA-5.1.m2ts TrueHD-5.1.mkv
   ```

3. Put the new address, size and SHA-256 in `webos25/app/service/lib/clips.js`, and the size in
   `TEST_FILES` in `webos25/app/js/screens.js`. `clips.test.js` compares both with the files.

Packaging leaves `webos25/app/payload/testfiles/` out, so a copy that lies there doesn't get into an
`.ipk` again.

## No debug info in the libraries

Every build script strips its libraries (`arm-linux-gnueabi-strip --strip-unneeded`), and three of
the `gst/` files are stripped too. The debug info was FFmpeg's and upstream's, 20 MB of it, and no TV reads it.
What a TV loads is byte for byte the same as before. `stripped.test.js` fails when a library with
debug info comes back.

**Merging a branch from before 2026-12-29:** if it changed `out/`, `4.4-out/` or `gst116-out/`, Git
reports a conflict on the library. Take the branch's file and strip it in the image that built it.
That gives the same file as a rebuild, so the reproducibility check passes:

```sh
docker run --rm -v "$PWD/webos25/restore:/r" dts25-dtsdec-build \
  arm-linux-gnueabi-strip --strip-unneeded /r/out/libgstdtsdec.so
```

`4.4-out/` has the image `dts25-dtsdec-4.4-build`, `gst116-out/` has `dts-gst116-build`. If the image
isn't there, run the folder's build script instead.

**Never strip `gst/libgstmatroska.so`.** Our patch sits outside every section of the file, so `strip`
wipes it and the MKV reader crashes. `patch-cx-mkv-gaps.py --check` notices that.

## The boot script's three copies must match

The DTS+TrueHD boot script exists in three places:

1. `webos25/restore/init_dts25.sh` — canonical, and the **only** one a human edits.
2. The base64 `INIT_B64` heredoc payload in `webos25/restore/install.sh` — generated.
3. The `W25_INIT_HEAD`/`W25_COMPAT_SH`/`W25_INIT_MAIN` arrays that
   `w25InitScriptBody()` renders in `webos25/app/service/lib/boot-script.js` — generated.

If they drift, the CLI installer, an already-installed TV and the Homebrew app end up
running **different** boot scripts. See `CLAUDE.md` rule 3.

**Changing the boot script — including adding a verified TV to the gate's table — is a
two-step edit:**

```sh
# 1. edit webos25/restore/init_dts25.sh only, then:
sh webos25/restore/sync-init.sh          # regenerate copies 2 and 3 from it
sh webos25/restore/check-init-sync.sh    # verify, the same way CI does
```

`sync-init.sh` rewrites the `install.sh` blob and the three `lib/boot-script.js` arrays from the
canonical file. It refuses to write anything unless it can locate every target precisely
— it computes both files in memory first, so a failure on either blocks writes to both
rather than half-writing one — and it is idempotent (a second run reports "already in
sync" and changes nothing). Never edit the base64 blob by hand: nobody can review
that change.

It also refuses, writing nothing, if the canonical script's body changed since the last
sync while its hand-maintained `W25_GATE_VERSION` stamp did not. That stamp is how the app
notices an installed boot script is older than the one it ships (`hookStale`), so an
un-bumped stamp would make that detection go quiet on exactly the TVs that need it. **Bump
`W25_GATE_VERSION` whenever you change the script's behaviour, then run `sync-init.sh`.**
The app also md5-compares what Enable would write against what is installed, so a stale
stamp is caught at runtime too — but the generator is where it should be caught.

If `check-revert-sync.sh` exits **2** rather than 1, that is a setup error, not a violated
invariant: its extractor stopped matching one of the three scripts, almost always because
the unmount loop was reformatted. Fix the extractor (or the formatting) — an exit 2 means
the guard has stopped guarding, which is worse than a failure.

`check-init-sync.sh` decodes copy 2, evaluates copy 3 without loading `webos-service`,
and diffs both against copy 1, printing a unified diff and naming whichever drifted. It
also calls `webos25/restore/check-revert-sync.sh`, which covers a *different* duplication
the three copies don't include: the set of bind targets `install.sh`/`uninstall.sh`
unmount, and the `GST_PLUGIN_PATH_1_0` used to regenerate a clean **stock** registry. It
compares extracted sets and values rather than whole lines, so formatting or variable
renames never false-fail — only a genuinely missing bind target or a diverged registry
path does. A missing bind target in `uninstall.sh` is exactly the "not fully reversible"
defect the compatibility work fixed, which is why it is guarded rather than trusted.

The release workflow runs `check-init-sync.sh` before packaging, so a drifted release
fails instead of shipping mismatched boot scripts. Both scripts need only POSIX `sh`,
`node`, `base64` and `diff` — all present on macOS, Linux and the CI image.

## License texts ship inside both artifacts

`webos25/app/licenses/` (`GPL-2.0.txt`, `LGPL-2.1.txt`, `MIT-qrcode-generator.txt`,
`NOTICE.md`) is committed and is picked up automatically by `ares-package`, so a local `.ipk`
build carries it too. The release workflow copies it into `restore/` before tarring so the CLI
tarball ships the same texts; that copy is gitignored build output, never a second source.

[`NOTICE.md`](webos25/app/licenses/NOTICE.md) is the only per-file licence table. Add a row when
a new file ships. It also carries the source offer, which LGPL-2.1 requires because our decoders
link ffmpeg statically. The only GPL artifacts are the kernel module and its loader,
`earc-route-load.sh` (GPL-2.0-only).

## Rebuild + verify (only when the binaries are affected)

```sh
cd webos25/restore
./build.sh          # -> out/libgstdtsdec.so, out/lgroute-control
./build-4.4.sh      # -> 4.4-out/libgstdtsdec.so
./build-demux.sh <gstreamer-webos-25 checkout> demux-out
                    # -> demux-out/libgst{isomp4,mpegtsdemux,matroska,mpegpsdemux,videoparsersbad}.so
```

`build-truehd.sh` (`truehd-out/`) runs inside a container: use the command in
[TRUEHD-BUILD.md](webos25/restore/src/TRUEHD-BUILD.md#reproduce). `build-demux.sh` needs a checkout of
[`lgstreamer/gstreamer-webos-25`](https://github.com/lgstreamer/gstreamer-webos-25);
`.github/workflows/build.yml` has the commit. Every other folder has a script of the same name:
`switch-out/` is `build-switch.sh`, `gst116-out/` is `build-gst116.sh`, and so on. The kernel
module is `webos25/kmod/build.sh`.

Each build prints an ABI report — **confirm ARM EABI5 soft-float
(`e_flags 0x05000200`), interpreter `ld-linux.so.3`, max GLIBC ≤ 2.35** before
trusting the output (`build.sh` also fails unless it exports **0 ffmpeg symbols**).
Then **verify on a real webOS-25 TV** (install, play a DTS
MKV + an mp4/ts/m2ts DTS file; a TrueHD MKV **and** a TrueHD `.ts`/`.m2ts`).
If `libgstdtsdec.so` or `libgstmpegtsdemux.so` changed, also confirm that a DTS-HD MA 7.1
file decodes to **8 channels**, and that DTS-HD in `.ts`/`.m2ts` decodes **lossless**
(tsdemux passes substream 0x72): its decoded PCM matches a desktop `ffmpeg` decode of the
same file bit for bit, after GStreamer's 40 ms segment clip at the start. A core-only
decode does not match.
For a rebuilt `libgstmpegtsdemux.so`, run the
[HDMV TrueHD/AC-3 QEMU regression tests](webos25/restore/src/test/hdmv-ac3/README.md)
to verify track order and payload routing, and the
[M2TS profile 7 tests](webos25/restore/src/test/m2ts-p7/README.md). On the TV, play an M2TS
with two video tracks (the AVS Forum FEL test clip, or a tsMuxeR file of a UHD Blu-ray): it must
show the **Dolby Vision** badge, skip cleanly, and with **Full Dolby Vision (FEL)** on
`/run/dts25/fel.log` must say `FEL from`.
If `libgstmatroska.so` changed, also play a Dolby Vision profile 7 MKV (MEL and FEL) in
LG's Media Player: it must show the **Dolby Vision** badge with correct colours (stock
plays it as HDR10), a P8.1/P5 MKV must still show Dolby Vision, and a DTS MKV must have
sound (this build drops DTS tracks unless `dts_support` defaults TRUE). With **Play Dolby
Vision MKVs as HDR10** on, a P7 and a P8.1 MKV must show HDR10 and a P5 MKV must still show
Dolby Vision. Its ABI report must
list `NEEDED libbz2.so.1` (the C5 has no `libbz2.so.1.0`). Only then commit the new `.so`.
If `libgstisomp4.so` changed, run the
[MP4 TrueHD QEMU regression tests](webos25/restore/src/test/mp4-truehd/README.md), the
[dual-track MP4 profile 7 tests](webos25/restore/src/test/mp4-p7/README.md) and the
[MP4 subtitles test](webos25/restore/src/test/mp4-text/README.md).
On the TV, stop playback and enable the override. Without rebooting, play a
long TrueHD/Atmos MP4 and seek to multiple positions. In an MP4 with video,
AC-3 and TrueHD, switch between the audio tracks and confirm playback continues.
Play a P7 MP4 (Dolby Vision badge), a P8.1 MP4 (still Dolby Vision), and
`DTS-in-mp4.mp4` (still has sound). With **Full Dolby Vision (FEL)** on, check that a
dual-track P7 FEL MP4 starts, `/run/dts25/fel.log` says `FEL from` and playback continues
after a skip. A dual-track MEL file must also start.
If `libgstvideoparsersbad.so` changed, confirm that P7 FEL plays correctly after a cold
boot and after P5, P8 and P7 MEL titles. Cover single-layer MKV and dual-layer MP4.
Play a full-frame P7 title after one with RPU letterbox offsets and confirm that it
resets the active area. Play the AVS Forum FEL test clip past 0:26 with **Full Dolby Vision
(FEL)** off and confirm that there are no colour flashes. With it on they are right: that clip
carries another film's metadata.
If `libgstdovifel.so` changed, turn on **Full Dolby Vision (FEL)** and play a P7 FEL MKV in LG's
Media Player: `/run/dts25/fel.log` must say `FEL from`. Skip at least 15 times and watch a few
seconds after each: green or white lines mean that the decoder's first picture buffer was lost
(`park ()` in `felshvc.c`). Play to the end, skip back from there, and play a P7 MEL and a P8.1
MKV as well. Start the FEL film again at least 10 times with 5 skips each: one picture buffer too
many broke only one play in four. Use a film coded like a disc, with several B-frames in a row:
simpler clips played while real films froze. `dmesg` must not show `ed new timeout` or
`dpb_base[19]`, and its `display_picture` lines must say `res 3840x2160`: 1920x1080 means that the
enhancement layer was shown by itself after a skip. Also play a film that keeps six pictures for
others, like the two of issue #163: the last `VDISP0` line in `dmesg` must say `d0`, no picture
dropped. A profile 7 file with 50 or 60 pictures a second must play and log `more than 30 pictures
a second`. The line in `fel.log` ends in `(old decoder)` or `(new decoder)`. The new one, on webOS
26 and on a G4 or G5, gets another form of the stream (`felshvc_set_webos26 ()`), which a C5 on
webOS 25 never plays: it needs its own test on a TV with that decoder. There `fel.log` must also
say `2 more picture buffers`, and `dmesg` `ed_delay_count=2`. For a film that comes near the picture
buffer limit, skip back before the warning: a new peak in picture buffer demand must be logged
again with its film time. Stop playback and check that `FEL picture buffers:` summarizes the pictures from
before and after the skip.

The TrueHD `.ts`/`.m2ts` case is easy to skip and easy to be fooled by: BD TrueHD
carries an AC-3 compatibility substream on the **same PID**, so if the TrueHD pad is
not exposed the AC-3 core decodes and playback sounds perfectly normal. Confirm the
audio-track list actually offers a TrueHD track, or that the decoder negotiates the
**side**-pair channel mask (`0x0c0f`) rather than AC-3's **rear** pair (`0x003f`).
An **ffmpeg-muxed** TS cannot verify this — ffmpeg does not write BD PES substream
framing, so TrueHD comes out as 2 channels and decodes to nothing. Use tsMuxeR or a
straight disc copy.

## Cut a release

1. Make sure the binaries in `webos25/restore/**` are current and committed
   (rebuilt + verified if they were affected — see above).
2. Pick the version, MAJOR.MINOR.PATCH: a bug fix bumps PATCH (`2.82.0` → `2.82.1`),
   a feature MINOR (`2.83.0`), a breaking change MAJOR (`3.0.0`). A release that brings in a
   branch with test builds always bumps MINOR: those are numbered `X.Y.9NN`, and a tester isn't
   offered anything lower ([rule](.claude/rules/branches.md)). Set it in
   `webos25/app/appinfo.json` + `webos25/app/service/package.json`; the tag carries
   the same number (`webos25-2.82.1` ships app `2.82.1`). The workflow refuses a tag
   that is not `webos25-MAJOR.MINOR.PATCH` or does not match the app
   (`check-app-version.sh`).
   Add the version to `webos25/app/js/whats-new.js` too: what changed for the people who use the
   app, in plain words. The app's **What's new** screen and the release page show that text, and
   the check refuses a version without it.
3. Tag and push — the workflow does the rest:

   ```sh
   git tag webos25-2.82.1
   git push origin webos25-2.82.1
   ```

   The Action packages `dts_restore_plus-restore-<tag>.tar.gz` (the CLI:
   `restore/` with `install.sh`) **and** builds
   `io.github.josippapez.dtsenabler_<ver>_all.ipk` (the app), then publishes a GitHub
   release with both. You can also trigger it manually from the Actions tab
   (workflow_dispatch, supply the tag name).

## Package the `.ipk` locally (optional / debugging)

```sh
cd webos25/app
# populate payloads from committed source-of-truth binaries (generated files are ignored)
rm -f  payload/webos25/libdca.so.0     # left by pre-2.43 builds; would be packaged unused
cp -f  ../restore/out/libgstdtsdec.so                                    payload/webos25/
cp -f  ../restore/switch-out/libgstadecswitch.so                        payload/webos25/
cp -f  ../restore/edid-out/libedidaudio.so                              payload/webos25/
cp -f  ../restore/edid-out/libearcdtsx.so                               payload/webos25/
cp -f  ../restore/out/lgroute-control                                 payload/webos25/
cp -Pf ../restore/truehd-out/libgstlibav.so ../restore/truehd-out/libav*.so* \
       ../restore/truehd-out/libsw*.so*                                 payload/webos25-truehd/
cp -f  ../restore/demux-out/libgstisomp4.so ../restore/demux-out/libgstmpegtsdemux.so \
       ../restore/demux-out/libgstmatroska.so ../restore/demux-out/libgstmpegpsdemux.so \
       ../restore/demux-out/libgstvideoparsersbad.so \
       ../restore/fel-out/libgstdovifel.so                             payload/webos25-demux/
mkdir -p payload/webos25-hdmi
cp -f  ../restore/kmod-out/earc_route-5.4.ko ../restore/kmod-out/earc_route-6.12.ko \
       ../kmod/earc-route-load.sh                                     payload/webos25-hdmi/
mkdir -p payload/cx
cp -f  ../../gst/libgstlibav.so ../../gst/libgstisomp4.so \
       ../../gst/libgstmatroska.so ../../gst/libgstisomp4_1_8.so          payload/cx/
mkdir -p payload/c2-ts
cp -f  ../restore/ts114-out/libgstmpegtsdemux.so                       payload/c2-ts/
mkdir -p payload/c2-51
cp -f  ../restore/gst118-out/libgstdtsdec51.so \
       ../restore/gst118-out/libgsttruehddec51.so                     payload/c2-51/
mkdir -p payload/c1
cp -f  ../restore/gst116-out/libgstdtsdec.so \
       ../restore/gst116-out/libgsttruehddec.so \
       ../restore/p7-114-out/libgstdovip7.so \
       ../restore/p7-114-out/libgstmatroska.so \
       ../restore/fel-114-out/libgstdovifel.so \
       ../restore/https-out/libnettle-fast.so \
       ../restore/https-out/libgstsoup.so                             payload/c1/
mkdir -p payload/c1-lm21u
cp -f  ../restore/lm21u-out/libgstdtsdec.so \
       ../restore/p7-lm21u-out/libgstdovip7.so                        payload/c1-lm21u/
mkdir -p payload/cx-truehd
cp -f  ../restore/gst114-out/libgsttruehddec.so                        payload/cx-truehd/
mkdir -p payload/cx-dts
cp -f  ../restore/gst114-out/libgstdtsdec.so                           payload/cx-dts/
mkdir -p payload/cx-eac3
cp -f  ../restore/gst114-out/libgstdtseac3.so                          payload/cx-eac3/
mkdir -p payload/cx-p7
cp -f  ../restore/p7-cx-out/libgstdovip7.so \
       ../restore/p7-cx-out/libgstdovifel.so \
       ../restore/p7-114-out/libgstmatroska.so                        payload/cx-p7/
mkdir -p payload/4.4
cp -f  ../restore/4.4-out/libgstdtsdec.so ../restore/kmod-out/earc_route-4.4.ko \
       ../restore/kmod-out/earc_route-4.4-cx.ko ../restore/edid-out/libedidhdmi.so \
       ../kmod/earc-route-load.sh ../restore/init_4.4.sh                payload/4.4/
mkdir -p payload/report
cp -f  ../restore/report-tv.sh                                         payload/report/
# Use the locked CLI (Node.js 20+). Keep service JavaScript unminified.
npm ci --prefix ../../packaging/webos-cli
npm run --prefix ../../packaging/webos-cli package        # -> dist/io.github.josippapez.dtsenabler_<ver>_all.ipk
```

All four root `gst/` files are required for packaging even though C2 binds
`libgstisomp4_1_8.so` only when that stock target exists. The C2-specific TS demuxer
goes in `payload/c2-ts/` because `payload/cx/` is shared with the CX profile.

## Checklist

- [ ] Binaries in `webos25/restore/**` current (rebuilt + on-device-verified if affected),
      including `kmod-out/*.ko` against the `webos25/kmod/` sources
- [ ] Four tracked root `gst/*.so` files copied into generated `payload/cx/`, and
      `python3 webos25/restore/patch-cx-mkv-gaps.py --check` passes (the test workflow runs it)
- [ ] `webos25/restore/out/BUILD-REPORT.txt` and `webos25/restore/demux-out/BUILD-REPORT.txt`
      reflect the current build
- [ ] A DTS-HD MA 7.1 file decodes to 8 channels (if `libgstdtsdec.so` changed)
- [ ] DTS-HD in `.ts`/`.m2ts` decodes lossless — tsdemux passes substream 0x72, output
      bit-exact against desktop `ffmpeg` (if `libgstdtsdec.so` or `libgstmpegtsdemux.so` changed)
- [ ] A Dolby Vision profile 7 MKV / MP4 / M2TS shows the Dolby Vision badge on a real webOS-25 TV
      (if `libgstmatroska.so` / `libgstisomp4.so` / `libgstmpegtsdemux.so` changed)
- [ ] MP4 TrueHD QEMU regression tests and on-device TrueHD playback and seeking pass
      (if `libgstisomp4.so` changed)
- [ ] If `libgstvideoparsersbad.so` changed, confirm the replacement is mounted on the
      TV and record the model, firmware, and playback results in the demux build report.
      In addition to the P7 checks above, play H.264 SDR, HEVC HDR10, and Dolby Vision
      P5 and P8.1 in LG's Media Player. Check startup, picture and sound, and the
      expected HDR10 or Dolby Vision badge. Repeat playback in one or two apps and
      include AV1 or VP9 when compatible samples are available.
- [ ] `sh webos25/restore/check-init-sync.sh` passes (the release workflow also runs it)
- [ ] `node --test webos25/app/service/test/media-workers.test.js` passes (the release
      workflow runs this before packaging)
- [ ] `sh webos25/restore/check-manifest-floor.sh` passes (the workflow runs it too) —
      the Homebrew listing floor in `packaging/homebrew/*.yml` must not exclude a webOS
      release the service gates a profile on. `>=10.0` once shipped alongside a C2
      profile gated on webOS 7.4.0, making that profile unreachable
- [ ] `sh webos25/restore/check-glibc-floor.sh` passes (the test workflow runs it):
      `edid-out/libearcdtsx.so` also loads on webOS 6, whose glibc is 2.28
- [ ] `appinfo.json` and `service/package.json` both carry the tag's MAJOR.MINOR.PATCH
- [ ] Docs updated: `README.md` (Which TVs, app screens, Supported models), `webos25/app/README.md`,
      `webos25/README.md`, `webos25/kmod/README.md` where the module changed, the Homebrew listing
      in `packaging/homebrew/*.yml`, `webos25/app/licenses/NOTICE.md` for a new file, and this file
- [ ] Tag pushed → release workflow green → assets present on the release
