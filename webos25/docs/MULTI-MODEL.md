# Multi-model DTS-restore: making the fix span LG webOS generations

How the fix differs across LG TV families, on the three axes that determine binary
compatibility and fix strategy:

1. **CPU arch / float ABI** of the *GStreamer userspace* (not the kernel).
2. **GStreamer version** (drives plugin ABI and build system).
3. **How LG disabled DTS** (drives *which* fix mechanism to apply).

Labels used here: **[VERIFIED]** (observed on a TV), **[FIRMWARE]** (read from an extracted
firmware image but not run on that target) and **[ASSUMED]** (inference, community report, or
external knowledge). The firmware details are in
[`FIRMWARE-COMPATIBILITY.md`](FIRMWARE-COMPATIBILITY.md). For the TVs that work, see
[Which TVs](../../README.md#which-tvs) and the
[tested webOS 25 list](../README.md#compatibility-gate-reversibility-and-self-heal).

Every method needs a rooted TV: [webosbrew.org/rooting](https://www.webosbrew.org/rooting/).

---

## 1. Decision matrix (per target family)

Every family read so far has a **32-bit ARM EABI5 soft-float** GStreamer userspace with
`/lib/ld-linux.so.3`, also where the kernel is aarch64. So the GStreamer version and the way LG
disabled DTS decide the fix.

| Target family | GStreamer | How LG disabled DTS | Profile and fix |
|---|---|---|---|
| **CX-class** (CX, BX, 2020-2021 NanoCell/LCD) | **1.14.4** on a CX and a BX `[VERIFIED]`; 1.14-class for the rest `[ASSUMED]` | **Demuxer nerf**: DTS is stripped from `libgstmatroska.so` and the MP4 demuxers | `cx-armv7-gst114`: **override the demuxers and libav** with files rebuilt from LG source, **raise `avdec_dca`** from 0 to 290 in `gstcool.conf`, refresh the registry |
| **webOS 6** (`o20n`, `W21O`; A1/C1/G1) | **1.16.2** `[VERIFIED]` on a C1 | **Decoder absent**: the demuxer emits DTS, LG's decoder takes `audio/x-dtsl` only, and ffmpeg `dca` is not compiled in `[FIRMWARE]` | `webos6-armel-gst116`: the CX files plus our own `dtsdec`, built for 1.16 and ranked above `avdec_dca` |
| **webOS 22 to 24 / C2-class** (`o22`, `W22O`; C2/G2/CS) | **1.18.2** on webOS 22 (`04.40.93`), **1.18.5** on webOS 23 (`13.30.5x`, `13.30.85`) and 24 (`23.25.55`) | On `04.40.93`: **re-tag and no decoder** `[FIRMWARE]`. On `13.30.56`: LG's decoder works, but the demuxers hide DTS from it (CS9 tester report, issue #37). `13.30.85` has the same plugins, and DTS plays on a C2 (issue #139). On `23.25.55`: LG's decoder is registered, but the stock Matroska demuxer hands DTS out as `audio/x-unknown, codec-id=A_DTS`, which `dts_audiodec` doesn't accept, so MKV DTS is silent without our demuxer ([webos-lghd](https://github.com/File48/webos-lghd)'s report on a C2) | [`webos22-o22-gst118`](../app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in), an opt-in in the app |
| **webOS 23 / UR73** (`W23A`, chip LM21A; 65UR73, same firmware for UR75, UR80 and UR81) | **1.18.5** `[FIRMWARE]` | **Re-tag and no decoder** `[FIRMWARE]`. The chip plays 32-bit PCM as stereo only, so the C2's libav (six channels, 32-bit) would be garbled | The C2 profile with a set of its own: the LM21U `dtsdec` and the C2's demuxers, DTS to stereo, or to a receiver as Dolby Digital 5.1 (off by default). [DTS in stereo works on a 65UR73006LA](../app/README.md#ur73-stereo-or-dolby-digital-51) |
| **webOS 23 / C3-class** (`o22n`, `W23O`; C3/G3/M3) | **1.18.5** `[FIRMWARE]` | **Gated decoder**: `dts_audiodec` ships at rank 290, but Matroska emits `audio/x-unknown, codec-id=A_DTS` by default and MP4 emits `audio/x-gst-fourcc-dtsc` `[FIRMWARE]` | No profile. The plan is demuxers only: [`DESIGN-C3-PROFILE.md`](DESIGN-C3-PROFILE.md) |
| **webOS 22 / B2-class**, Realtek (`k8hp`, `W22H`; B2, QNED8x, UQ7x/9x) | **1.18.2** `[FIRMWARE]` | **No registered DTS decoder**; the demuxers re-tag DTS; RTINGS reports no DTS passthrough | Refused, see [2.4](#24-b2b3-diagnostic-refusal-only) |
| **webOS 23 / B3-class**, Realtek (`k8hpp`, `W23H`; B3, QNED8x, UR8x) | **1.18.5** `[FIRMWARE]` | Registers `omxdtsdec1` at rank 0 `[FIRMWARE]`; RTINGS reports DTS passthrough | Refused, see [2.4](#24-b2b3-diagnostic-refusal-only) |
| **webOS 24 / C4-class** (`o22n2`, `W24G`; `o24`, `W24O`; C4/G4/M4/T4) | Not recorded here | DTS works natively, by press and product evidence | None needed |
| **webOS 25 and later, LG chips** (C5, G5 and updated older boards) | **1.24.x** `[VERIFIED]` | **Re-tag and no decoder**: `matroskademux` emits `audio/x-unknown, codec-id=(string)A_DTS` with the raw DTS bytes, and a C5 ships no `dts_audiodec`, `avdec_dca` or `dtsdec` `[VERIFIED]` | `webos25-armel-gst124`: **inject our patched `dtsdec`**, plus fingerprint-gated overrides for TrueHD and MP4/TS DTS. See [How the fix works](../README.md#how-the-fix-works) |
| **webOS 25 and later, Realtek** (B5, UA73, UT81 and others) | **1.24.x** `[VERIFIED]` | The B5's `33.31.68` image has the C5's MP4 and TS demuxers. Its libav, configs and audio path differ `[FIRMWARE]` | The same profile. Sound goes through `rtkalsasink`: see [Realtek tunnel mode](FIRMWARE-COMPATIBILITY.md#realtek-tunnel-mode-silences-software-decoders) |

A 2022 to 2024 board on webOS 25 can still register LG's `dts_audiodec` (an OLED55C35LA does,
issue #68). It uses the webOS 25 profile all the same.

### Notes on the two DTS-disable mechanisms (they are genuinely different fixes)

- **CX (demuxer nerf).** The demuxer never emits a usable DTS pad, so the decoder rank is
  irrelevant until you swap in a demuxer that *does* demux DTS. The fix is therefore
  **library-override-centric**: bind-mount the rebuilt demuxers and the `libgstlibav.so` that
  provides `avdec_dca`, plus a one-line `gstcool.conf` rank bump so it autoplugs. This is what
  [`init_dts.sh`](../../init_dts.sh) does.
- **webOS 25 (re-tag + decoder-absent).** The demuxer is fine structurally but re-labels the DTS
  track as `audio/x-unknown`, and there is **no decoder at all**. The fix is
  **decoder-injection-centric**: add a *new* plugin whose caps deliberately match LG's
  `audio/x-unknown, codec-id=A_DTS` so `decodebin`/`decproxy` autoplugs it, and get it into the
  registry the media process trusts. A decoder with only the normal DTS caps would never be
  selected. The TrueHD and MP4/TS overrides are separate 1.24 builds, guarded by stock
  fingerprints.

---

## 2. Per-target build recipe summary

The app picks the profile in [`lib/detect.js`](../app/service/lib/detect.js). Each profile's
commands are fixed in code, not loaded from a manifest. The webOS 25, CX and C2 profiles keep
separate state and boot hooks. The diagnostic profiles can never be forced.

### 2.1 CX-class: `cx-armv7-gst114`

- **Build what:** plugins from LG's released 1.14.4 source:
  `libgstmatroska.so`, `libgstisomp4.so`, `libgstisomp4_1_8.so` from `lgstreamer/gst-plugins-good@lg`
  (DTS demux re-enabled + MKV Dolby Vision) and `libgstlibav.so` from `lgstreamer/gst-libav@lg`
  (dca decode + forced stereo-integer downmix + `[downmix]` coefficients). These are the four
  files in [`gst/`](../../gst/).
- **Toolchain:** WebOSBrew SDK: `meta-lg-webos-ndk` + `starfish-sdk-x86_64`, triplet
  **`arm-webos-linux-gnueabi`**, targeting CX-era **armv7a-neon**. Build system: **autotools**
  (`git checkout tags/1.14.0 -b lg && ./configure --disable-gtk-doc …`) `[ASSUMED]`.
- **Target ABI:** a CX on 04.64.00 reports loader `ld-linux.so.3`, e_flags `0x05000200` and
  GStreamer 1.14.4 (issue #86) `[VERIFIED]`.
- **Selected when** the detector reports GStreamer `1.14.x`.

### 2.2 webOS 25: `webos25-armel-gst124`

This is the DTS decoder only. The TrueHD/libav, demuxer and `adecswitch` payloads are described
in [`../README.md`](../README.md#how-the-fix-works).

- **Build what:** a **single patched `dtsdec`** plugin (`libgstdtsdec.so`) from **gst-plugins-bad
  1.22** source (ABI-stable against the TV's 1.24 loader), with the sink caps widened to also
  accept `audio/x-unknown, codec-id=A_DTS`. ffmpeg n4.4.4's `dca` decoder is linked in
  **statically** (DTS-HD MA lossless, up to 7.1; no bundled library, no `RPATH`).
  `[VERIFIED` build + on-device load]
- **Toolchain:** **Debian armel cross** via Docker: `arm-linux-gnueabi-gcc` (soft-float EABI5).
  The one hard limit is **max referenced GLIBC symbol ≤ 2.35**, the C5's glibc. All other
  dependencies are present on the TV. `[VERIFIED]`
- **Output:** S32LE, up to 7.1, because LG's sink takes integer PCM only. What a receiver gets
  is in [Multichannel PCM](PASSTHROUGH.md#multichannel-pcm).
- **Selected when** the detector reports GStreamer `1.24.x`, loader `ld-linux.so.3` and
  soft-float. The [gate](../README.md#compatibility-gate-reversibility-and-self-heal) then
  decides whether the TV is a tested one.

### 2.3 webOS 6 and the C2/G2/CS firmwares

- **`webos6-armel-gst116`:** the CX payload plus a `dtsdec` for GStreamer 1.16, built by
  [`restore/build-gst116.sh`](../restore/build-gst116.sh).
- **`webos22-o22-gst118`** (webOS 22 to 24): it reuses the CX files and adds LG's 1.14.4 TS
  demuxer ([`DESIGN-C2-TS-DEMUX.md`](DESIGN-C2-TS-DEMUX.md)). The only build for GStreamer 1.18 is
  the optional pair of 5.1 decoders ([`DESIGN-C2-MULTICHANNEL.md`](DESIGN-C2-MULTICHANNEL.md)). The gate, mechanism and
  test results are in
  [`../app/README.md`](../app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in). A UR73 on webOS 23
  gets the webOS 6 LM21U `dtsdec` ([`restore/build-lm21u.sh`](../restore/build-lm21u.sh)) in place of
  the CX's libav. DTS plays with it on a 65UR73006LA.

### 2.4 B2/B3: diagnostic refusal only

No defensible local-playback recipe exists for these two Realtek families. A B2 has no
registered DTS decoder. A B3 registers `omxdtsdec1` at rank 0, but nothing shows that it decodes
local files. The Realtek sink path is unverified on both. The app emits
`webos22-w22h-diagnostic` or `webos23-w23h-diagnostic` with family-specific reasons and never
offers force. No family can inherit the C2 mechanism from a GStreamer version match alone.

A B3 updated to webOS 25 uses the webOS 25 profile instead.

### 2.5 C3/C4 on webOS 23 and 24: native decoder present, so NOT a refusal

LG's DTS history is in
[LG's DTS support by year](FIRMWARE-COMPATIBILITY.md#lgs-dts-support-by-year).

- **C4/G4/M4/T4:** native DTS, decode and passthrough. Nothing to add.
- **C3/G3/M3:** the decoder is there, but the stock demuxers hide DTS from it by default
  `[FIRMWARE]`. One owner needed upstream `lgstreamer/dts_restore` on a C3 to get DTS playing.
  On an OLED55C35LA on webOS 24 (`23.25.55`), DTS in MP4 and TS reached a receiver without the app
  (issue #68).

Detection looks at what the TV registers, not at a model list: `dts_audiodec` in the registry,
plus `avdec_dca`'s rank in `gstcool.conf`. So it also covers regional variants.

### 2.6 Why make-up gain / DRC is webOS-25 only, and should stay that way

This looks like a feature gap and is not one. **DRC exists because our software
decoders apply no loudness management, while LG's native decoders bake in
dialnorm/DRC.** It is implemented inside decoders *we build* — `gstdtsdec.c` for DTS
and the `mlpdec.c` patch in `build-truehd.sh` for TrueHD — so it can only exist where
we inject our own decoder.

| Generation | LG's DTS decoder | Correct approach | DRC needed? |
|---|---|---|---|
| C4/G4/M4/T4 on webOS 24 | present, working | nothing | no |
| C3/G3/M3 on webOS 23/24 | present, rank 290 | un-nerf the demuxer only | **no, LG's own applies** |
| CS and C2 on webOS 23 (`13.30.5x`, `13.30.85`) | present, works once the demuxers are replaced | un-nerf the demuxer only | **no, LG's own applies** |
| C2/G2 on webOS 22 (`04.40.93`), C1/G1 | absent | inject a decoder | yes, would need porting |
| webOS 25 and later | absent on a C5 | inject a decoder | yes, implemented |

So DRC is a **workaround for not having LG's decoder**, not a general feature. On a
generation that still has one, routing to it is strictly better than injecting ours:
you get LG's DSP decode *and* its loudness handling, with no decoder payload to match to
the TV's ABI and GStreamer version.

That is also why a C3 should not get upstream's rank change. Upstream's `init_dts.sh` raises
`avdec_dca` to 290, which is right for a CX, where no native DTS decoder exists. On a C3
`dts_audiodec` is *already* at 290, so the better fix is to un-nerf the demuxer and
**leave the ranks alone**. On an OLED55CS9LA, which has the same stock files as the analyzed C3,
LG's decoder then plays DTS about as loud as other tracks, by its owner's report (issue #37).

The app therefore refuses the gain, DRC and A/B endpoints off `webos25-armel-gst124`
([`lib/methods-gain.js`](../app/service/lib/methods-gain.js)). **Do not "fix" that by widening
it.** The generations that would need DRC are the ones without LG's decoder, and porting it
there means a second DRC-aware decoder payload for GStreamer 1.16 or 1.18.

---

## 3. The root installer

[`install.sh`](../../install.sh) in the repository root is the CX tool. It has one CX library set
in [`gst/`](../../gst/) and one mechanism ([`init_dts.sh`](../../init_dts.sh)), with additions
for webOS 6. It has no profiles.

### 3.1 Never run it on a webOS 25 TV

Its platform check is an **allowlist that only suppresses a warning**. On any TV it applies the
*same* CX 1.14.4 demuxer overrides. On a webOS 25 TV that bind-mounts 1.14 libraries over 1.24
ones and **breaks** MKV/MP4 playback. Use the [webOS 25 installer](../README.md) or the app
there.

---

## 4. Open points

- **No G2 on webOS 22 to 24 has reported**, no C2 on webOS 24, and no TV on `04.40.93`. The C2-family
  results come from CS TVs and one C2 on webOS 23.
- **No C3 on webOS 23 firmware has been tried** with a demuxers-only fix.
- **B2/B3:** the stock Realtek sink path is unverified for local DTS files.
- **B9/C9:** reuse of the CX libraries is a community *request*, not a confirmed report.
- **Machine/model mapping** (`o22`/`o22n`/`o22n2`/`o24`/`k8hp`/`k8hpp` and the webOS-25
  `o22n3`/`o24n`/`k24n`/`k25lp` with their OTA IDs) comes from the
  external TOH/caniroot data, not LG source in this tree. Firmware extraction confirms the OTA IDs
  embedded in the analyzed images but does not independently prove every marketing-model mapping.
