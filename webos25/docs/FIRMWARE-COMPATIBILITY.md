# Firmware-derived compatibility evidence for LG webOS (webOS 6 and 22 to 26)

Started: 2026-08-19

This report evaluates the firmware-analysis suggestion from
[`webosbrew/apps-repo#206`](https://github.com/webosbrew/apps-repo/pull/206#issuecomment-5337054774):
download LG firmware, extract its root filesystem with
[`epk2extract`](https://github.com/openlgtv/epk2extract), combine that with
[`dev-toolbox-cli`](https://github.com/webosbrew/dev-toolbox-cli) and the
[webOS Brew Table of Hardware](https://www.webosbrew.org/toh/), and use the result to
identify additional models worth testing.

## Verdict

The workflow is useful and worked across the analyzed webOS 6 and 22 to 26 firmware. It can
establish a strong **firmware-only compatibility candidate**, but it cannot turn an untested TV
into a hardware-verified target.

This page holds what the firmware images show. For what runs on real TVs, see the
[tested webOS 25 list](../README.md#compatibility-gate-reversibility-and-self-heal), the
[C2/G2/CS profile](../app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in) and
[Which TVs](../../README.md#which-tvs).

The safe evidence labels are:

| Label | Meaning |
|---|---|
| **Hardware verified** | The payload was enabled and real media was played through LG's media pipeline on that target. |
| **Firmware match** | Extracted stock artifacts are byte-identical to a hardware-verified baseline, but the target itself was not tested. |
| **Firmware analyzed** | ABI, packages, dependencies, and configuration were inspected, but one or more relevant artifacts or paths differ. |
| **Unknown** | No extracted firmware and no on-device evidence. |

Only the first label should produce the user-facing verdict `verified`.

## webOS 25 target families

The generated model data in
[`@webosbrew/caniroot`](https://github.com/webosbrew/caniroot) separates the TVs that
shipped with webOS 25 into four machine/OTA families. Marketing year and webOS release
are not sufficient compatibility keys. Boards from 2022 to 2024 that LG updated to webOS 25
keep their own OTA ID, like the G2 [below](#g2-upgraded-to-webos-25-w22o-on-platform-1031).

| Machine | OTA ID | Representative models | SoC family | Firmware result |
|---|---|---|---|---|
| `o22n3` | `HE_DTV_W25G_AFABATAA` | OLED C5, QNED9M | LG/LX | C5: the hardware baseline |
| `o24n` | `HE_DTV_W25O_AFABATAA` | OLED G5, M5 | LG/LX | G5: same artifacts as the C5. No M5 has been tested |
| `k24n` | `HE_DTV_W25H_AFADATAA` | OLED B5, higher QNED/LCD | Realtek | B5: its own libav, configs and audio path |
| `k25lp` | `HE_DTV_W25P_AFADATAA` | lower QNED, NanoCell, UA/LCD | Realtek | Audio files of 43.22.79 read, see [below](#dts-in-the-audio-chip-of-realtek-tvs). A UA73 is in the tested list |

There are separate Japanese OTA variants. Region/tuner variants should remain in
the manifest even when their rootfs artifacts later prove identical.

## Firmware inputs and integrity

LG's current `downloadFile` endpoint returned `403`/`NoAuthority` during this pass.
The images were therefore obtained through the independent
[EPK Firmware Archive](https://tv.slada.sk/), whose
[`processed_fw.json`](https://tv.slada.sk/processed_fw.json) records firmware
metadata and checksums. Every downloaded ZIP or direct EPK recorded below matched the
index checksum.

| Target | Firmware | ZIP SHA-256 | EPK SHA-256 |
|---|---|---|---|
| G5 / `W25O` | `33.31.69.01`, webOS `10.3.1-3007` | `45395d5a511d14425c5e7a50cca29e18e2bf3cf1cdfab0977d7127f37ed91efa` | `ff291f10454e782c8e0d5b227a7c8748a2acd6d0adefd8c5d7fbe2e2e11c8910` |
| B5 / `W25H` | `33.31.68.01`, webOS `10.3.1-3006` | `967723d63fea3d56fe00809245bb48efff9e5d06029e8c079d25ad8c56e2609b` | `f46cbc6f2de0a370853f4d350aefd5aa4b4cded3e5c057cbf9361a8e86555551` |

The comparison baseline was the real C5 on firmware `33.31.68`, webOS `10.3.1`.
Its pristine values came from `/var/lib/webosbrew/dts25/stock.fp`, not from the
currently bind-mounted live plugin paths.

Firmware images are not committed to this repository.

## Artifact results

### Files protected by the current gate

MD5 is shown because the shipping compatibility table and `stock.fp` use MD5 as an
identity key. SHA-256 should also be retained in any generated analysis manifest.

| Stock artifact | C5 `W25G` (hardware baseline) | G5 `W25O` | B5 `W25H` |
|---|---|---|---|
| `libgstlibav.so` | `0fd6d65ac9e3a78b393a615eaff8ac0b` | **same** | `73e01f3d1ed9d9feb95f1260bfdda2f9` |
| `libgstisomp4.so` | `57fe57060774f248c05af5a411fc9a8f` | **same** | **same** |
| `libgstmpegtsdemux.so` | `9b84a95cf29bc025553c7dee829b7cc1` | **same** | **same** |
| `device_codec_capability_config.json` | `b3a197a9e8d17f6bb8db7a2845b1d3cf` | **same** | `51321be9bc6639e51b9d348e1a2b4068` |
| `gstcool.conf` | `37d568cec3b7ace6e171a71a76210b42` | **same** | `e9b440e8162eb2352a9ef364ff9903e4` |

The gate matches the GStreamer version, the three plugin MD5 values and the product ID. A TV
that matches only the hashes is reported as untested and needs the two-step opt-in, so a
firmware match is never shown as a hardware test.

### ABI and package evidence

Both extracted targets have:

- `/lib/ld-linux.so.3`;
- ELF32, little-endian ARM, EABI5;
- ELF flags `0x05000200` (`soft-float ABI`);
- ARMv7-A, Thumb-2, VFPv3, and NEON attributes;
- GStreamer `1.24.0-1240.27.ptl4tv.33`;
- glibc 2.35-era dependencies; and
- the same `DT_NEEDED` set for each inspected stock plugin.

The G5 package revisions identify LG builds (`soclg2`/`soclg3`). The B5 revisions
identify Realtek builds (`socrtk5`). For `libgstlibav.so` this results in a distinct
binary and build ID even though file size (145,352 bytes), soname, and dynamic
dependencies are the same. The current payload replaces that file and bundles its
own FFmpeg libraries, so this difference does not itself prove incompatibility; it
does prove that platform-specific builds exist and should not be ignored.

### Common control path and SoC-specific output path

The following G5 and B5 files are byte-identical to the C5 baseline:

- `/usr/lib/gstreamer-1.0/libgstdecproxy.so`;
- `/usr/lib/libgstcool-1.0.so.0.2400.0`; and
- `/usr/sbin/umediaserver`.

G5 additionally has the same `libgstlgaudiodec.so`, `gstcool.conf`, and codec
capability JSON as C5. Its resource-manager config differs only in O22/O24 video
resource names and additional O24 video resources; the audio resource quantities
are unchanged.

B5 crosses a real mechanism boundary:

- C5/G5 default to `audio=audiosink`, with `pcm_audiodec` and the LG audio decoder
  factories present in `gstcool.conf`.
- B5 defaults to `audio=rtkalsasink`, ranks `omxlpcmdec`, carries
  `libgstrtkalsa.so`/`libgstrtkaudio-1.0.so`, and has no
  `libgstlgaudiodec.so`.
- B5 still has the same common `decproxy`/`umediaserver` userspace and advertises
  DTS/DTSH/DTSE in the codec-capability JSON.

Static inspection can show that the injected software decoders fit the userspace
ABI. What the Realtek sink does with their multichannel PCM is in
[Multichannel PCM](PASSTHROUGH.md#multichannel-pcm).

### Realtek tunnel mode silences software decoders

Read in the UT81's 33.22.86 image (`W24P`, md5s match the owner's report). The sink's
part is the same in the B5's 43.22.72 (`W25H`).

- LG's hardware decoders for AC-3 and E-AC-3 run in "half-tunnel" mode: the audio DSP
  plays the track itself, and `rtkalsasink` replaces every PCM buffer with zeros.
- The mode and a "have decoder" flag live in the `gst.rtk.audio.info` context that LG's
  elements share. The decoder sets both when it starts and clears only the second when it
  closes. The sink leaves the mode when the decoder is gone **and** its ring buffer is
  empty, which a seek does and a track switch does not.
- The DSP firmware makes the same check on its side: it keeps the port in tunnel mode for as
  long as a hardware decoder exists on it.

So a film that started on AC-3 stayed silent after a switch to DTS or TrueHD, with
`adecswitch` (its parked `decproxy` kept the decoder alive) and without it (the mode was never
cleared). `adecswitch` now destroys the `decproxy` there and clears the mode.

LG's decoder library skips tunnel mode when `/home/nonetunnel` exists, which is a quick way to
tell whether a silent track on a Realtek TV is this problem. `/home` is read-only, so:

```sh
mkdir -p /tmp/h/root && mount -o rbind /home/root /tmp/h/root && touch /tmp/h/nonetunnel && chmod 755 /tmp/h && mount -o rbind /tmp/h /home
```

A restart undoes it.

### DTS in the audio chip of Realtek TVs

LG's `omxdtsdec` element is in all of these webOS 25 and 26 images, but it only hands the track to the
audio chip. Read in the chip's own firmware (`ACPU1.bin`, the table of decoder types), and in
`libgstrtkalsa.so` for the PCM channels:

| OTA ID | TVs | Firmware | DTS decoder in the chip | PCM channels the sink takes |
|---|---|---|---|---|
| `W22H` | A2, B2 | 33.31.75 | no | 2, 6 |
| `W22H` | A2, B2 | 43.22.79 | no | 2, 6, 8 |
| `W23H` | B3 | 43.22.79 | yes | 2, 6, 8 |
| `W24H` | B4 | 33.31.75 | yes | 2, 6 |
| `W24H` | B4 | 43.22.79 | yes | 2, 6, 8 |
| `W23P` | UR7500, UR8x | 43.22.79 | no | 2, 6, 8 |
| `W24P` | UT81 | 43.22.79 | no | 2, 6, 8 |
| `W25H` | B5 | 43.22.79 | no | 2, 6, 8 |
| `W25P` | UA73 | 43.22.79 | no | 2, 6, 8 |
| `W26H` | B6 | 43.22.53 | not read | 2, 6, 8 |
| `W20H` | BX, NANO91 | 04.64.00 (webOS 5) | not read | 2, 6 |
| `W20P` | NANO79, UN7x | 04.64.00 (webOS 5) | no sign of one | 2, 6 |

A "yes" is what the firmware can do. A fuse in the chip can still turn it off, and its state on real TVs is
unknown. What follows from this is in
[DTS-HD untouched on a Realtek TV](PASSTHROUGH.md#dts-hd-untouched-on-a-realtek-tv).

On webOS 5 the sink takes 6 channels, but there is no known way to ask for 5.1 at the receiver: LG's
`libumi` always leaves the channel count of `Sndout EARC Outputtype` at 0, and the kernel only logs that field.
What the chip sends on its own was not read, because its firmware is packed.

### TrueHD to a receiver on Realtek TVs

Read in the B4's 43.22.79 (`W24H`, asked for in issue #148). No TV has run any of it.

- LG's player doesn't send TrueHD. It decodes the track in software, and `rtkalsasink` takes only
  16-bit 48 kHz PCM.
- The way out exists. The ALSA control `Sndout EARC Outputtype` has a TrueHD setting that sends the
  source's own Dolby MAT frames over eARC. Root can set it without a kernel module.
- It needs a TrueHD track in the audio chip. The chip's plain TrueHD decoder is an empty stub. Its MAT
  decoder is real, but only the HDMI input uses it, and no library of LG's asks for it with sound from
  memory. It is also behind Realtek's licence check, which we leave alone.

So the open question is whether the chip accepts MAT from a program.
[`probe-out/rtk-mat-probe`](../restore/src/rtk-mat-probe.c) asks it: it sends 2 seconds of Dolby Digital as a
check, then 2 seconds of TrueHD, and plays nothing on the speakers or the receiver. It knows the B4's
43.22.79 only and stops on other firmware. In QEMU, with LG's own `librpccore.so` and a pretended chip, every
whole MAT frame arrived intact.

Copy it to the TV, stop any playback, and run as root:

```sh
chmod +x /tmp/rtk-mat-probe && /tmp/rtk-mat-probe; dmesg | tail -50
```

| Last line | Meaning |
|---|---|
| `YES, the audio chip decodes TrueHD from memory` | The next step can be built: TrueHD from LG's player to the receiver |
| `NO, the audio chip gave no sound for TrueHD` | Not possible this way on that firmware |
| `the probe doesn't work on this TV` | Dolby Digital failed too, so it says nothing about TrueHD |
| `no answer` | The chip hung. Restart the TV if it has no sound |

## Older generations (webOS 6 / 22 / 23 / 24)

Same machine/OTA keying and evidence labels as above. The last column is what the images
show, not what was tested on a TV.

| Machine | OTA ID | Representative models | SoC family | Firmware result |
|---|---|---|---|---|
| `o20n` | `HE_DTV_W21O_AFABATAA` | OLED C1 / G1 | LG/LX | No usable DTS decoder: LG's takes `audio/x-dtsl` only, and ffmpeg `dca` is not compiled in. GStreamer 1.16.2. Newest build is webOS 6.5.3 |
| `o22` | `HE_DTV_W22O_AFABATAA`, `HE_DTV_W22O_AFABATPU` | OLED C2 / G2 / CS, LX1Q/LX3Q, ART90 | LG/LX | No DTS decoder on webOS 22 (`04.40.90` and `04.40.93`, GStreamer 1.18.2). webOS 24 (`23.25.55`, GStreamer 1.18.5) registers LG's |
| `o22n` | `HE_DTV_W23O_AFABATAA` | OLED C3 / G3, M3 | LG/LX | LG's DTS decoder is registered. The stock demuxers do not hand it DTS by default |
| `o22n2` | `HE_DTV_W24G_AFABATAA` | OLED C4 | LG/LX | Native DTS by product and press evidence. The decoder was not checked here |
| `o24` | `HE_DTV_W24O_AFABATAA` | OLED G4 / M4 / T4 | LG/LX | Native DTS by product and press evidence. The decoder was not checked here |
| `k8hp` | `HE_DTV_W22H_AFADATAA` (analyzed global image `AFABATPU`) | OLED B2, QNED8x, UQ7x/9x | Realtek | No DTS decoder (GStreamer 1.18.2) |
| `k8hpp` | `HE_DTV_W23H_AFADATAA` | OLED B3, QNED8x, UR8x | Realtek | Registers `omxdtsdec1` at rank 0 (GStreamer 1.18.5) |

### Firmware inputs (older generations)

| Target | Firmware | ZIP SHA-256 | EPK SHA-256 |
|---|---|---|---|
| C2 / `W22O` | `04.40.93.01`, platform 7.4.0 (direct EPK) | — | `43fd884fe875374060ff1d03bb7d1afa0c0f7c85f5a673dc27c54f75bf053eca` |
| C3 / `W23O` | `03.33.25.01`, platform 8.3.1 | `b825682db22c2dcb03dd003427e1e4710ccdea105da7c3674e44e236056d5038` | `5d6961d048fcc5f18cdddcb6ec4f33d84de01207efba450f4a52076b7fee87f6` |
| B2 / `W22H` | `03.33.86.01`, platform 7.3.1 (direct EPK) | — | `d150d9cf77c334ce89b18e04ab5aed2f6b6e0c48df0f87db1d12df130fe0c527` |
| B3 / `W23H` | `03.31.82.01`, platform 8.3.1 | `173ff0c4fd1ab815c524650dfd31ba97962e897fb7e4e5abf008d14700fcd861` | `46a564bb1e1e0c824d77283871b4aa5f0b75edaf91af7ccee3e66e61b0a7a395` |

C2 and B3 were extracted and inspected, then their large temporary trees were removed
after checksums and results were recorded. Images are not committed to this repository.

### C2 (`o22` / `W22O`) — re-tagged input and no registered decoder

- Runtime: GStreamer `1.18.2-1182.webos4tv.12`, ELF32 ARM EABI5 soft-float.
- Decoder inventory: stock `libgstlgaudiodec.so` registers 12 factories but no
  `dts_audiodec`; stock `libgstlibav.so` has no `avdec_dca`. This is true even though
  `gstcool.conf` still contains `dts_audiodec=290`/`avdec_dca=0` and the capability
  JSON lists DTS/DTSH/DTSE.
- Container behavior: stock Matroska emits
  `audio/x-unknown, codec-id=(string)A_DTS`, so a normal DTS decoder cannot autoplug.
- Payload compatibility test: the repository's GStreamer 1.14.4 Matroska and libav
  plugins both load in the stock 1.18.2 rootfs under QEMU. The patched demuxer emits
  six-channel `audio/x-dts`, and `avdec_dca` decodes it to six-channel S32LE. This is
  userspace compatibility evidence, not a playback test. No TV on this firmware has
  reported yet.
- Product evidence: [RTINGS' C2 review](https://www.rtings.com/tv/reviews/lg/c2-oled)
  reports that the TV does not support DTS formats.

Selected artifact SHA-256: `libgstlgaudiodec.so`
`3be7e2fd06306740519d7d9672f38de04f5235cb79cb405aaf04b9ae7bf85a22`;
`libgstlibav.so` `6957fb676c11b3d6937b9c20cb8fb499167c233519b1881d03631c85fdedd2da`;
`libgstmatroska.so` `83d2cd366abf264469406f4e5bc94d0f2544335c13ab9238ad7d6b9134ef4a18`;
`libgstisomp4.so` `163007136c14e5373f8b47c6bef530a6730b61d68a28213bf01feccb6d5dbff7`;
`libgstmpegtsdemux.so` `5a0200daf8d1676b6ca4cf51b5cdfa68b417736a4e36aba8fc1f23486ba7b092`.

The app has a two-step opt-in for this firmware and for later C2/G2/CS builds up to webOS 24. Its gate,
mechanism and test results are in
[`webos22-o22-gst118`](../app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in).

### C3 (`o22n` / `W23O`): LG's decoder is there, the demuxers hide DTS from it

- Runtime: GStreamer `1.18.5-1185.webos4tv.8`, ELF32 ARM EABI5 soft-float.
- Decoder: `libgstlgaudiodec.so` registers `dts_audiodec` (rank 128, `gstcool.conf`
  raises it to 290) with sink caps `audio/x-dts`, `audio/x-private1-dts`,
  `audio/x-dtsx`, `audio/x-dtsh`, `audio/x-dtse`, `audio/x-dtsl`; source caps are
  interleaved raw PCM 1–384000 Hz, 1–8 channels.
- Demux is product-gated: stock Matroska emits `audio/x-unknown, codec-id=A_DTS`;
  the exposed `enable-dts` property defaults **false**, and setting it true emits
  `audio/x-dts, channels=6, rate=48000`. Stock MP4 emits
  `audio/x-gst-fourcc-dtsc`; `qtdemux` exposes no ordinary GObject DTS property.
- Player framework: `libpf-1.0.so.1.0.0` carries `platformSupportDTS`/`dts-support`
  and DTS caps/parser paths, but no text configuration value was found — app
  control is binary-evidence only, runtime value not proven.
- Product evidence: [LG documents C3](https://www.lg.com/us/tvs/lg-oled65c3pua-oled-4k-tv)
  as **DTS:X (by-pass only)**. The files say otherwise: `gstcool.conf` *raises*
  `dts_audiodec` to rank 290.

Two owner reports:

- An owner ran upstream `lgstreamer/dts_restore` on a C3 and DTS played. Which containers
  were blocked before was not recorded.
- An OLED55C35LA on webOS 24 (`23.25.55`) sent DTS from an MP4 and a TS
  file to a receiver without this app (issue #68). MKV was not reported.

The gate is the one this project already flips for webOS 25. In LG's published webOS 25
`matroska-demux.c` the `enable-dts` property backs a `dts_support` field that defaults to
false. The plan for a C3 still on webOS 23 is in
[`DESIGN-C3-PROFILE.md`](DESIGN-C3-PROFILE.md).

Selected artifact SHA-256: `libgstlgaudiodec.so`
`698d578f00a50164770c30f5d1058f90c5824bf720b87ea6b9486ae8e00e90e9`;
`libgstlibav.so` `99156a09fec83e869533f3e1359732fed8f83b4f70dcca44871fd5facadea2df`;
`libgstmatroska.so` `d07223a1cf35739690df9cc35f1a3303e3251b303085550816fbe67e8e879f6c`;
`libgstisomp4.so` `ddd4ee8af9181f74dc93c2bc5de9c053fd114bcf387f742ae153f56024ac023d`;
`libgstmpegtsdemux.so` `bd15f72db07b9d75b6446aa406e16e74af268c4fb1283ceed725a4c2e0810dac`.

### B2 (`k8hp` / `W22H`) — no decoder, no passthrough, misleading shared configs

- Runtime: GStreamer `1.18.2-1182.webos4tv.12-r0webos1starfish1`, ELF32 ARM EABI5,
  e_flags `0x05000200` soft-float.
- Decoder inventory: `libgstomx.so` registers 30 factories but **no DTS factory**;
  `gstomx.conf` has no `omxdtsdec1`; stock `libgstlibav.so` has no `avdec_dca`.
- Container behavior: stock Matroska has no `enable-dts` property and emits
  `audio/x-unknown, codec-id=A_DTS`; stock MP4 emits `audio/x-gst-fourcc-dtsc`;
  the DTS-HD MA TS sample exposes its video pad but no DTS audio pad.
- Output/passthrough boundary: `rtkalsasink` statically accepts framed
  `audio/x-dts`, but [RTINGS reports](https://www.rtings.com/tv/reviews/lg/b2-oled)
  the B2 supports **neither DTS nor DTS:X
  passthrough**. Sink caps do not prove enabled product behavior.
- Misleading shared declarations: B2's capability JSON lists DTS/DTSH/DTSE and is
  byte-identical to B3's (`7afdeb7bfeca7a9d4f48a0f2fa990fab43a3fa8e33e9e2af230871424c3cbbd4`);
  `gstcool.conf` is byte-identical to B3's (`38396936dc4bd39a5001f547828c599a317e888c8564d9b57c788f3b601c7290`).
  B3 nevertheless adds an `omxdtsdec1` factory and product passthrough, so these
  files are **not sufficient discriminators** within the Realtek family.
- Payload compatibility test: the repository's GStreamer 1.14.4 `libgstmatroska.so`
  loads under B2's 1.18.2 runtime and emits six-channel `audio/x-dts`; the repo
  `libgstlibav.so` then decodes it to six-channel S32LE under QEMU. That proves
  userspace plugin compatibility only — B2's Realtek sink advertises raw S16LE (not
  S32LE), so the closed decproxy/conversion/HAL path still requires hardware
  testing.

Selected artifact SHA-256: `libgstomx.so`
`4550d08009cbd194116ddb70ded0cb126cbb3f0f8d4d38bbe98e2043a8edb5cc`;
`libgstlibav.so` `9ccb788af60e99a470ac0fbb7929464f3147291a31089f7d2288a6c6d34a4bf4`;
`libgstmatroska.so` `3fde98059ddd1539ed0e9bdededbc90a8bb367916aedce67811d0c4ca0335660`;
`libgstisomp4.so` `8aceccc45b628104474cd912a19ead94d9bc174676b99927d6540ea669ab9dc9`;
`libgstmpegtsdemux.so` `7f0478198d41756260d770d709ea92e2a3c472ddd5da3582379e9a3966736e63`;
`libgstdecproxy.so` `767b183bd8a20e291e03ab1d757431c8d347ed0ae7deffdfb042b002ce4b35fd`;
`libgstrtkalsa.so` `bd2e602b0c5549625bd8ffc8e76e56a8ba793634ed36e32fe0ac292c26accd45`.

### B3 (`k8hpp` / `W23H`) — adds `omxdtsdec1` and product passthrough

- Runtime: GStreamer 1.18.5, ELF32 ARM EABI5 soft-float.
- Decoder inventory: `libgstomx.so` registers `omxdtsdec1`; its `gstomx.conf`
  entry uses `GstOMXDTSDec` with rank 0. The common `decproxy` remains ranked 300,
  so factory presence does not by itself establish the selected playback path.
- Output/passthrough boundary: `rtkalsasink` accepts compressed `audio/x-dts`, and
  [RTINGS reports](https://www.rtings.com/tv/reviews/lg/b3-oled) DTS passthrough.
  Neither source proves local file decoding through the closed hardware path.
- Capability JSON and `gstcool.conf` are byte-identical to B2 (hashes above), so
  those two shared files cannot discriminate product support.

Selected artifact SHA-256: `libgstomx.so`
`4fc5ccf8d29e4ebd0a4fe0cca437a6576de86249bc4e5e70c3c1bd43c9806862`;
`libgstlibav.so` `81cd482043943c43243326bccc155da00b60cb108b9e1e57a3f30ec4c34775c3`;
`libgstmatroska.so` `d07223a1cf35739690df9cc35f1a3303e3251b303085550816fbe67e8e879f6c`;
`libgstisomp4.so` `ddd4ee8af9181f74dc93c2bc5de9c053fd114bcf387f742ae153f56024ac023d`;
`libgstmpegtsdemux.so` `bd15f72db07b9d75b6446aa406e16e74af268c4fb1283ceed725a4c2e0810dac`;
`libgstrtkalsa.so` `a8e2f51a2c7278bab405083178624c373f3e6c1062d9da8919c3a8b96c6d4f38`.

### C4 / G4 / M4 / T4 (`o22n2` / `W24G`; `o24` / `W24O`): native DTS on webOS 24

LG's [C4 specification](https://www.lg.com/us/tvs/lg-oled65c4pua-oled-4k-tv) says
"bypass-only", but the 2024 sets have full DTS support by press and product evidence: local
decoding and passthrough. DTS:X inside DTS-HD MA decodes to the internal speakers and DTS
passes through over HDMI. Only DTS:X IMAX Enhanced is absent. So on webOS 24 the app offers
nothing.

### LG's DTS support by year

| Year | Models | LG's own DTS | What this project adds |
|---|---|---|---|
| 2020 | CX | removed by a firmware update | the root installer or the app |
| 2021 | C1 / G1 | absent | the app's webOS 6 profile, or the root installer |
| 2022 | C2 / G2 / CS | absent on webOS 22 (`04.40.93`). On webOS 23, a CS (`13.30.50` or `13.30.56`) and a C2 (`13.30.85`), LG's decoder plays once the demuxers are replaced (issues #37, #61 and #139) | [an opt-in](../app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in) |
| 2023 | C3 / G3 / M3 | restored | nothing on webOS 23 and 24, where the demuxers can still hide DTS |
| 2024 | C4 / G4 / M4 / T4 | full decode and passthrough | nothing on webOS 24 |
| 2025 | C5 / G5 and later | dropped again | the webOS 25 profile |

A 2022 to 2024 TV that was updated to webOS 25 or later uses the webOS 25 profile.

Sources for the years:
[HDTVTest](https://www.hdtvtest.co.uk/news/lg-quitely-drops-support-for-dts-sound-on-its-2025-t-vs),
[FlatpanelsHD](https://www.flatpanelshd.com/news.php?subaction=showfull&id=1743140114),
[HomeCineSolutions](https://en.homecinesolutions.fr/blog/posts/871-lg-drops-dts-support-on-its-2025-tvs-what-you-lose-and-what-stays-the-same).
The extracted C3 files agree with them.

LG's spec page says "bypass-only" for both C3 and C4, and both decode DTS. Trust extracted
files or an owner's report over the spec sheet.

### C1/G1 (`o20n` / `W21O`): the decoder is missing

Read from
`lib32-starfish-global-secured-o20n-koli-47-03.53.45_prodkey_usb_V3_SECURED.epk`
(1.4 GB).

Identity, for a gate:

| field | value |
|---|---|
| machine / OTA | `o20n` / `HE_DTV_W21O_AFABATAA` |
| platform | `6.5.3` (archive shows the range `6.0.1` → `6.5.3`) |
| firmware | `03.53.45.01` |
| GStreamer | **1.16.2** (`libgstreamer-1.0.so.0.1602.0`) |
| kernel | `4.4.84-223` |
| starfish release | `Rockhopper release 6.0.1-4529 (kisscurl-kalaupapa)` (earliest build) |

The C1 never got webOS 25: its newest build is still platform 6.5.3. So it has its own app
profile, `webos6-armel-gst116`, with a `dtsdec` built for GStreamer 1.16. For what works on real
TVs, see [Which TVs](../../README.md#which-tvs).

What is missing, layer by layer (all *read* from the extracted rootfs):

| layer | state |
|---|---|
| `libgstmatroska.so` | **not nerfed** — `A_DTS` present, `audio/x-dts` caps present, no `enable-dts` gate property |
| `libgstlxaudiodec.so` (LG's decoder, LX-generation name) | sink caps accept `audio/x-dtsl` **only** — no `audio/x-dts`, `x-dtsh`, `x-dtse`, `x-dtsx`. Retains `LXADEC_CODEC_DTS_CD` / `LXADEC_CODEC_DTS_EXPRESS` enums and the same vestigial `isDtsCoreless` / `isDTSSeamless` fields seen on the C5 |
| `/etc/gst/gstcool.conf` | `dts_audiodec=290`, **`avdec_dca=0`** |

So the demuxer already emits `audio/x-dts`, and LG's own decoder will not accept it.
`gstcool.conf` also carries `avdec_dca=0` -- the exact string upstream
`lgstreamer/dts_restore`'s `init_dts.sh` rewrites to `290`.

**That looks like a one-line rank fix, and it is not.** Verified against the extracted
`libgstlibav.so`: ffmpeg's `dca` decoder is **not compiled in**, so there is no element
for a rank bump to enable. `avdec_dca=0` is a leftover config entry, not a lever.

Method and control, because the descriptor tables make this easy to get wrong:
`avcodec_descriptors` is compiled in regardless of which decoders are enabled, so
names like `DCA (DTS Coherent Acoustics)` and `DTS Express` prove nothing. A compiled
decoder is instead detectable by its own error strings. Positive control on the same
binary -- AAC internals are plainly present (`channel element %d.%d duplicate`,
`Expected to read %d SBR bytes actually read %d.`, `frame sync error`), so the
technique works on this file. Against that control, **no DCA internals appear at all**
(and none for MLP/TrueHD either).

The C2's `libgstlibav.so` on `04.40.90` contains **no DCA string whatsoever**, not even the
descriptor.

### CS on webOS 24 (`W22O`, firmware `23.25.55`): LG's decoder is registered

Read from `23.25.55.01-HE_DTV_W22O_AFABATPU` (webOS `9.2.2`, GStreamer `1.18.5`), the build on
the `OLED55CS6LA` in issue #1.

| layer | state |
|---|---|
| `gstcool.conf` | `dts_audiodec=290`, `avdec_dca=0` |
| `libgstlibav.so` | 128 KB, compared with 2.4 MB on the C1. Exports `gst_plugin_libav_register` and links `libavfilter.so.7`. The string check used on the C1 file says nothing here: AAC internals are not in this file either |
| `libgstlgaudiodec.so` | registers `dts_audiodec`. Caps: `audio/x-dts`, `audio/x-dtse`, `audio/x-dtsh`, `audio/x-dtsl`, `audio/x-dtsx`, `audio/x-private1-dts`. Five `LGADEC_CODEC_DTS_*` enums (`DTS_CD`, `DTS_EXPRESS`, `DTS_HD`, `DTS_HD_DTS`, `DTS_M6`) |
| `libgstmatroska.so`, `libgstisomp4.so`, `libgstmpegtsdemux.so` | DTS is not stripped, but it is gated by `dts-support` |

`avdec_dca=0` is a dead entry here too. `gst-inspect-1.0` finds no `avdec_dca` on a C3 with the
same plugin files (issue #68), so raising the rank does nothing.

LG's element registers here, so detection could take this TV for one with native DTS. The C2
profiles therefore win over that check, in `app/service/lib/detect.js` and in
`restore/report-tv.sh`. `restore/check-report-sync.sh` and `app/service/test/profile.test.js`
keep the two in step.

### G2 upgraded to webOS 25 (`W22O` on platform 10.3.1)

An `OLED77G26LA` (issue #2) is a **2022 panel upgraded to webOS 25**. The KR mirror names the
package `ReNEW25@22_O22_33.31.68` and the EPK is
`starfish-global-secured-o22-papikonda-3006-33.31.68`.

Identity: `HE_DTV_W22O_AFABATPU`, firmware `33.31.68.01`, platform `10.3.1`,
GStreamer `1.24.0`. That is the same OTA ID as the CS above, but a webOS 25 build, so the
webOS 25 profile applies.

The stock `libgstlibav.so` is byte-identical to the C5's, and both demuxers differ. The hashes
are in the tested list. The C2 (`OLED55C21LA`, issue #4) has the same three files and its own
row.

The capability config here lists **AC3, EAC3, DTS, DTSH and DTSE only, no TRUEHD or MLP**, so
TrueHD depends on the override `install.sh` generates, as on the C5. To test TrueHD, use a file
with one TrueHD track and no AC-3 track: with a normal Blu-ray track the AC-3 fallback sounds
fine either way.

### CS/C2 vs C3 at the same release: selected userspace artifacts match

Can C3's GStreamer files be copied to a CS/C2, since both run GStreamer 1.18.x? Both images were
extracted at the same release, `23.25.55.01`, platform `9.2.2`,
`Rockhopper release 9.2.2-61 (ombre-okapi)`:

- CS/C2 `23.25.55.01-HE_DTV_W22O_AFABATPU` (`o22`)
- C3 `23.25.55.01-HE_DTV_W23O_AFABATAA` (`o22n`)

| artifact | result |
|---|---|
| `libgstlgaudiodec.so` (holds `dts_audiodec`) | **byte-identical**, md5 `500d52b8a0b7…`, 1,139,012 B |
| `libgstlibav.so`, `libgstisomp4.so` | **byte-identical**, SHA-256 `499d56a598bd…` and `f84fd5b7af3e…` (owner reports in issues #1 and #68) |
| `libgstmatroska.so` | **byte-identical**, md5 `d909e2441511…` |
| `libgstmpegtsdemux.so` | **byte-identical**, md5 `4fe99d5b70d6…` |
| `gstcool.conf` DTS ranks | identical: `dts_audiodec=290`, `avdec_dca=0` |
| capability `DTS` entry | identical: `"channels": 6` (whole file differs elsewhere) |
| DSP decoder module names | identical lists |
| **`lib/firmware/audio_a0_dsp0.bin`** | **DIFFERS** — `8741bd01…` (7,092,424 B) vs `25ade509…` (7,092,680 B) |

There is therefore no obvious replacement among these selected userspace artifacts.
That narrower result must not be expanded to "every DTS component is identical": the
capability files and DSP firmware are not byte-identical. Additional common media binaries
were checked:

| layer | result |
|---|---|
| `libpf-1.0.so.1.0.0` (contains `platformSupportDTS`/`dts-support` strings) | **byte-identical**; not proven to answer the query |
| `libplayerAPIs.so.1.0.0` | **byte-identical** |
| `usr/sbin/starfish-media-pipeline` | **byte-identical** |
| `etc/palm/audiooutputd-hwdata/audioPackages.json` | neither lists a DTS package (`lgse`, `pulseAudio`, `ms12` only) |
| `usr/lib/aa/libaa_dtsx.so` (10 KB, read on the CS/C2) | `dtsx_src`, `mod_dtsxsrc`, `DTSHDHDR`: a hook to the DSP, far too small to be a codec |
| capability config | differs only in a copyright year |
| DSP blob | different files, but both contain the metadata strings `DTSX2 Decoder 6.019.101.0`, package `DTSX_TV_Hybrid_32fx_HiFi3_SS_SPFPU_7`, Xperi SDK commit `a95204d5363204154db0c8feb4a3825de778a2c8` |

The strings establish that both differing DSP images were built with matching DTS:X
package metadata. They do not establish that the executable module is identical,
licensed for either product, reachable at runtime, or functional on the CS/C2. The
factory, caps, rank, and six-channel capability entry are likewise static declarations.

**For MKV, another project names what stops DTS.**
[webos-lghd](https://github.com/File48/webos-lghd) reports that on a C2 with `23.25.55` LG's stock
`matroskademux` hands DTS out as `audio/x-unknown, codec-id=A_DTS`. LG's `dts_audiodec` doesn't
accept that, so MKV DTS is silent without our demuxer.

**What decides it for MP4 and TS is still unknown.** On this firmware a C3 sent DTS from MP4 and
TS to a receiver without the app (issue #68). For the CS in issue #1, playback before the app was
not recorded. On webOS 23 (`13.30.56`), DTS did not play on a CS9 until its owner replaced the
demuxers, and then LG's decoder played it (issue #37). Nobody has reported trying the demuxers
alone on a CS or C2 with `23.25.55`.

Published webOS 25 source shows the demuxers asking for `dts-support` through a custom query on
the connected pipeline (a "Smart property"). It does not show which component answers, and a
`platformSupportDTS` string in `libpf` does not prove that `libpf` supplies the value. No text
key was found in the rootfs. Equal binaries can also branch on model or runtime inputs. The
source is GStreamer 1.24, not the exact 1.18.5 binary compared here.

So changing a demuxer's default may be overwritten when something answers the query. A live test
on `23.25.55` must identify the selected decoder, prove that the DSP path works, capture the
negotiated channel count, and tell local decoding from bitstream passthrough. The static files
cannot show multichannel output or LG's loudness handling.

## `epk2extract`: a missing key file looks like a missing key

`epk2extract` reports `ERROR: Cannot decrypt EPK content (proper AES key is missing)`
in two completely different situations, and they look identical:

1. the AES key for that chipset/OS combo genuinely is not public, **or**
2. it never loaded any keys at all.

Tell them apart by the lines above the error. A real key miss prints one
`[+] Trying AES Key <hex>` line per candidate before failing. If you see
`Trying known AES keys...` followed immediately by the error and **no `[+]` lines**,
zero keys were loaded and the verdict is meaningless.

The cause is the key search path. The config directory is the executable's own directory on
macOS, and `AES.key` is read from there, with no `keys/` subdirectory. So for a CMake build the
keys must be copied to `build/src/` next to the `epk2extract` binary. Putting them in
`keys/`, in `build/`, or in `build/src/keys/` all fail silently apart from a single
`Error: Cannot open key file.` printed *before* the banner, which is easy to dismiss
as noise about `MTK.key`.

Related, and still true: the key is per **chipset/OS combo**, and for a combo with no
public key the only known recovery route is root access on that unit
([epk2extract#24](https://github.com/openlgtv/epk2extract/issues/24), maintainer
reply). So prefer the ORIGINAL firmware generation for a board over the newest one --
an old board running a new webOS is a fresh combo and may genuinely be unkeyed.

## Firmware archive

Images beyond what LG's support pages still offer come from
[`tv.slada.sk`](https://tv.slada.sk/processed_fw.json) (about 4 MB of JSON). Its `fws` map
is keyed by mirror path, and each entry carries `zipFileSha256`, `zipFileSizeBytes` and a
list of `epks` with `platformVersion`, `firmwareversion`, `firmwareotaID`,
`starfishRelease`, `kernelVersion` and `buildTimestamp`. That is **header metadata only** --
no rootfs contents -- but it is enough to pin a gate's identity fields without downloading
anything, and it exposes the full per-board upgrade path (the C3 alone has 26 distinct
builds from platform 8.1.0 to 10.3.1). A few entries have a zero byte size and are simply
absent (e.g. the C2's `04.40.93.01`).

- **Match on `firmwareotaID`, not on the version string.** LG reuses version numbers across
  boards: a `23.25.55` in the JP mirror is a `W23H` (Realtek B3) build, not the C2 family's.
- Download from `https://tv.slada.sk/<relativePath>` with `curl -L --globoff`, because the file
  names contain parentheses. Check `zipFileSha256`.
- The CS image used here is
  `mirror2/UK/ruM3H7hNU8VG0Tc3ChteHA---Software_File(Version_23.25.55).zip`, sha256
  `9a732d00cc3d0ef0021f7f11b703ecb7acc6ec7e7b6f4b9bafca20e783a158ef`.
- The C2-family rootfs is a zstd squashfs. Use a zstd-capable `unsquashfs` (Homebrew `squashfs`):
  the one bundled with epk2extract silently emits only the `.pak` files. `unsquashfs -l
  rootfs.pak` lists the tree without extracting it.

## Reproducible workflow

The tested sequence was:

1. Resolve a model to machine and OTA ID with TOH/caniroot.
2. Resolve a firmware file from an official LG page or the archive's
   `processed_fw.json`; record firmware version, source, size, ZIP SHA-256, and EPK
   SHA-256.
3. Build `openlgtv/epk2extract` and run it against the EPK. Current master includes
   AES/RSA material for the analyzed older families and the webOS 25
   `o22n3`/`o24n`/`k24n`/`k25lp` families.
4. For images that contain `super.pak`, parse `dpmeta.pak`, carve the logical
   partitions out, and run `epk2extract` on each resulting squashfs image. The older
   images analyzed here emitted `rootfs.pak` and `bsppart.pak` directly.
5. Run `webosbrew-fw-symbols-extract` against the directory named
   `<firmware-version>-<OTA-ID>`.
6. Run a project-specific pass over the GStreamer plugin directory and the five
   gate artifacts, recording hashes, build IDs, ELF attributes, `DT_NEEDED`, package
   ownership/version, and relevant config deltas.

The public helper
[`unpack-super.sh`](https://github.com/gprot42/webos-scripts-public/blob/main/unpack-super.sh)
worked unchanged for the LX G5 image. It currently hardcodes logical partitions on
`/dev/mmcblk0p28`; the Realtek B5 image uses `/dev/mmcblk0p29`. General automation
must parse the device path from `dpmeta.pak` instead of fixing it to `p28`.

### Kernel for the HDMI module (`webos25/kmod`)

The kernel module is built per kernel release, not per firmware. The steps are in
[`kmod/README.md`](../kmod/README.md#adding-a-kernel). In an image, the kernel is
`/boot/Image.lz4-<release>` in the rootfs, in LG's LZ4P container (33.22.x EPKs have no
`kernel.pak`), and the stock module is
`/lib/modules/<release>/kernel/aspectratiodrv.ko`.

## Tool assessment

### `epk2extract`

Works for the EPK v3 images inspected here. The tested revision was
`94c95fdf6d189bf177cc2e126579190531d84c51`.

It provides the essential decryption, package extraction, and squashfs extraction.
It does not provide a compatibility verdict; that policy belongs in this project.

### `dev-toolbox-cli`

Useful for package versions and top-level ELF sonames, dependencies, and exported
symbols. The tested revision was
`ea38b20ced68124fa914ac8625cc072ad94e39b2` (`0.9.0`). It emitted:

| Firmware | Library index entries | Package entries |
|---|---:|---:|
| G5 `W25O` | 1,881 | 1,878 |
| B5 `W25H` | 1,735 | 1,787 |

For this project it has an important gap: `fw-extract` scans `lib`, `usr/lib`, and
the directories listed by `ld.so.conf`, but it does not recurse into
`/usr/lib/gstreamer-1.0`. Consequently it emitted no JSON for
`libgstlibav.so`, `libgstisomp4.so`, or `libgstmpegtsdemux.so`.

Its per-library JSON also contains package, `DT_NEEDED`, and symbol data, but no
content hash, build ID, ELF architecture/float ABI, or GStreamer factory/caps data.
A small project-specific analyzer is still required unless those fields and plugin
directories are added upstream.

### TOH / caniroot

Useful for model fan-out, machine, OTA ID, codename, and region. The tested caniroot
revision was `70067eb37140037f4071d994fa949c62babbcd8d`.

The table maps identity; it does not establish media-pipeline compatibility. Use
the full OTA ID and firmware version as manifest keys, not a marketing model name or
only the webOS major release.

## What firmware analysis can and cannot prove

It can prove:

- loader, ELF class/machine/float ABI, and required symbol versions;
- package versions and SoC-specific package revisions;
- byte identity or drift of every file the payload shadows;
- presence and static dependencies of GStreamer/core media components;
- config schema and exact config deltas; and
- whether a target is worth requesting from a tester.

It cannot prove:

- successful registry scanning under the TV's real environment;
- `decodebin`/`decproxy` factory selection during Media Player playback;
- closed `umediaserver` resource acquisition and stream-content validation;
- sink/HAL acceptance of the decoder's negotiated PCM format and channel count;
- audible output, eARC behavior, or downstream downmixing; or
- reboot, Disable, Uninstall, and firmware-drift behavior on that target.

An earlier DTS-retag experiment on a C5 is the concrete warning: source and caps
analysis predicted a coherent path, but the real closed resource manager rejected
the stream content before the converter could run.

## Compatibility policy

1. **`verified` needs playback on that model.** Matching files alone give an untested verdict
   and the opt-in.
2. **Refuse by default without a hardware report.** An exact firmware and artifact match may
   offer the two-step opt-in. A partial match and every diagnostic-only family stay refused.
3. **On-device checks decide.** Loader resolution, post-bind plugin inspection, registry commit
   gating and drift stand-down stay required even when the firmware matches.
4. **Record results by OTA ID and firmware version.** A later LG update can change the rootfs
   without changing the marketing model.
5. **Test one TV per machine/OTA family.** A result on one family does not carry over to another.
