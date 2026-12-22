# DTS Enabler (universal)

One webOS Homebrew app that restores DTS audio on rooted LG TVs **across
generations**. It detects the TV at runtime, picks the correct DTS-restore
mechanism for that generation, and offers **Enable / Disable / Uninstall** plus
a live **status panel** — no SSH, no hand-editing files, no guessing which
binary set to use.

This app **supersedes** the single-target `dts-enabler-app/` (which only knew
the CX demuxer-override mechanism and would have been actively harmful on a
webOS-25 TV — see MULTI-MODEL.md §3.1).

> Wraps the on-device work in `../restore/` (verified webOS-25 mechanism) and
> [`dts_restore`](https://github.com/lgstreamer/dts_restore) by Pete Batard (CX
> mechanism). Requires a **rooted** LG TV with the **Homebrew Channel**
> installed. Not endorsed by LG.

## Contents

- **Overview**: [The detect and branch model](#the-detect--branch-model), [Architecture](#architecture)
- **Mechanism per profile**: [webOS 25](#webos25-armel-gst124--decoder-inject--demux-enable-verified), [C2/G2](#webos22-o22-gst118--exact-firmware-legacy-override-experimental-not-hardware-verified), [CX](#cx-armv7-gst114--demuxer-override)
- **Features and opt-ins (webOS 25)**: [Make-up gain and DRC](#make-up-gain--drc-control), [A/B compare](#ab-compare-hear-the-drc-on-the-same-clip), [Show DTS tracks in apps](#show-dts-tracks-in-apps-separate-opt-in-webos-25-only), [DTS:X](#dtsx-to-an-earc-receiver-separate-opt-in-any-profile), [Kernel module](#dts-hd-passthroughs-kernel-module)
- **Reference**: [Diagnostic log](#diagnostic-log), [Security model](#security-model), [Repository layout](#repository-layout)
- **Build and install**: [Build and package](#build--package), [Install](#install)
- **Status and toggles**: [Status](#status-honest), [Experimental toggles](#experimental-toggles)

## Overview

### The detect → branch model

The app never assumes a mechanism. On launch (and on every **Refresh**) the JS
service runs a **read-only** detection probe (the logic of
`../docs/detect-target.sh`, embedded as a constant) that measures the axes that
decide binary compatibility and fix strategy:

1. **On-device identity** — hardware/OTA ID, product ID, board type, firmware,
   and webOS release. These are mandatory parts of the C2/G2 gate.
2. **CPU arch / float ABI of the GStreamer userspace** — dynamic loader name +
   the ELF `e_flags` float-ABI nibble of a real `/usr/lib/gstreamer-1.0/*.so`
   (not `uname -m`: the C5 has an aarch64 kernel but a 32-bit soft-float
   userspace).
3. **GStreamer version** — `gst-inspect-1.0 --version` (drives plugin ABI).
4. **How LG disabled DTS** — which decoders are registered, and a static
   heuristic on `libgstmatroska.so` (A_DTS re-tag vs. demux nerf).
5. **Stock artifact identity** — the mechanism-specific hashes used to refuse
   firmware or plugin drift before any override is applied.

The probe takes a few seconds, so the app first shows the last status it got on this TV
(kept in the app's local storage) and replaces it when the probe answers. Until then a
press only shows "Checking this TV, one moment".

Those collapse to a **profile**, and the profile selects the mechanism:

```
PROFILE                         ACTION
webos25-armel-gst124            verified/experimental webOS-25 mechanism
webos22-o22-gst118              exact-firmware C2/G2 opt-in, hardware unverified
cx-armv7-gst114                 inherited CX demuxer override
webos6-armel-gst116             CX demuxer override + GStreamer 1.16 dtsdec (C1 class)
webos22/23 diagnostic profiles  refuse with family-specific evidence
unknown / unknown-*             refuse cleanly
```

`enable` / `disable` / `uninstall` each **re-detect** (they never trust the
client) and dispatch to the matching mechanism's hardcoded command builder. An
unknown/unsupported profile is refused with a clear message — we never apply an
ABI-mismatched mechanism (CX 1.14 libs on a 1.24 TV would break MKV/MP4). The
diagnostic B2/C3/B3 profiles are deliberately non-forceable.

### Architecture

```
┌──────────────────────────────────────────────────────────────┐
│  DTS Enabler web app  (io.github.josippapez.dtsenabler)             │
│  index.html + js/*.js + css/style.css                        │
│  - D-pad navigable UI, status panel, Enable/Disable/Uninstall│
│  - sends NO free-form parameters (methods take none)         │
│         │ webOS.service.request / PalmServiceBridge          │
│         ▼                                                     │
│  JS service  (io.github.josippapez.dtsenabler.service)             │
│  service/service.js                                          │
│  - detects the profile (read-only probe)                    │
│  - branches to the matched mechanism's command builder      │
│  - all shell is author constants (empty injection surface)  │
│         │ luna://org.webosbrew.hbchannel.service/exec         │
│         ▼                                                     │
│  Homebrew Channel exec service  (runs as ROOT)              │
│         ▼                                                     │
│  webOS 25: stage dtsdec+libav, regen+bind media registry    │
│  C2/G2:    exact-gated legacy libs, dedicated owned state   │
│  CX:       bind-mount demuxer libs, bump avdec_dca, gstcool │
└──────────────────────────────────────────────────────────────┘
```

The app holds **no elevation of its own**. Every privileged action is a shell
string sent to the Homebrew Channel (HBC) exec service via the hardened
`rootExec()` wrapper carried over from the single-target app.

## Mechanism per profile

### `webos25-armel-gst124` — decoder-inject + demux-enable (VERIFIED)

Mirrors `../restore/install.sh` + `../restore/init_dts25.sh` exactly. Restores **DTS
and TrueHD/MLP decoding, including DTS and TrueHD in MKV, MP4, TS and M2TS**.

- **Enable:** re-detect, then run the same **compatibility gate** the CLI boot hook
  runs (see below) — refuse unless the TV's stock plugins match a verified set, or
  the caller opted into `force`. If the gate passes, stage the payloads — DTS
  (`libgstdtsdec.so` → `/var/lib/webosbrew/dts25/`), the same-family
  stream-switch bin (`libgstadecswitch.so`, compiled rank 320, also →
  `/var/lib/webosbrew/dts25/` — see `../README.md`), TrueHD (`libgstlibav.so` +
  ffmpeg libs → `/var/lib/webosbrew/truehd/`), and the container demuxers (patched
  `libgstisomp4.so` + `libgstmpegtsdemux.so` with DTS and TrueHD support, and
  `libgstmatroska.so` with Dolby Vision
  profile 7 enabled → `/var/lib/webosbrew/demux25/`).
  Generate the two `/etc` overrides
  (codec-capability TRUEHD/MLP; gstcool `avdec_truehd/mlp=310`, and
  `adecswitch=320` in `[rank]` with
  `adecswitch=0` in `[sw_decoder]`, which ranks it in LG's `playbin3` pipelines only).
  Write the canonical `init_dts25.sh`, which bind-mounts our libav, the demuxers, and
  the overrides, then regenerates the media GStreamer registry and — only if `dtsdec`,
  `avdec_truehd`, `adecswitch`, `qtdemux`, `tsdemux`, **and** `matroskademux` all
  survive the scan — writes it to `/mnt/flash/data/gst_1_0_registry.arm.bin`. Symlink
  the boot hook and apply while playback is stopped. After committing the registry,
  the hook checks for idle playback before refreshing the media workers.
  Enable and the CLI installer both require `libgstadecswitch.so` alongside
  `libgstdtsdec.so` and `libgstlibav.so`. The payload-drift check also covers it.
- **Disable:** remove the boot hook, drop every bind (libav, demuxers, both `/etc`
  overrides — with a lazy-detach (`umount -l`) fallback if a target is busy, e.g. the
  live C5's `WebAppMgr` holding `libgstlibav.so` mapped), then regenerate a clean
  **stock** registry and `cp -f` it over the media one (the registry is a persistent
  copy, not a bind, so it is reverted this way rather than unmounted) → LG originals
  restored. Staged libs kept.
- **Uninstall:** disable + `rm -rf /var/lib/webosbrew/{dts25,truehd,demux25}`.
- **Test (self-check):** the `test` method decodes a bundled DTS sample per
  container (mp4/ts/m2ts) through the media registry and returns PASS/FAIL — an
  objective "is the patch working" check independent of the speaker/output stage.
  The UI also offers **play-by-ear** of the bundled samples (in-app `<video>`).

#### Compatibility gate, drift stand-down, and self-heal

`detect`/`status` report a compatibility **verdict** — `verified`, `forced`,
`unverified`, or `drift` — alongside `verdictReason`, `verifiedLabel`, `canForce`, and
the three measured plugin md5s, derived from the same verified-sets table, `stock.fp`
drift check, and self-heal routine documented in full (with the concrete measured
values) in
[`../README.md#compatibility-gate-reversibility-and-self-heal`](../README.md#compatibility-gate-reversibility-and-self-heal).
`enable` accepts `{force: true}` as a strict boolean — honoured only when the last
`detect` reported `canForce: true` — to drive the UI's explicit **"Try anyway
(experimental)"** opt-in; it is never interpolated into a shell command. Because the
gate, `stock.fp` drift stand-down, and the self-heal-on-removal boot behaviour all live
in the one canonical `init_dts25.sh` this app mirrors, they apply identically whether
the mechanism was installed via this app or via the CLI `restore/install.sh`.

With one timing caveat worth knowing: the script *installed on the TV* is only rewritten
by Enable (or the CLI installer), so a set enabled under an older app keeps that script —
and its verified-sets table — until Enable is pressed again. Rather than silently
rewriting a privileged script during a read-only detect, the service compares the
installed gate-version stamp against the one this build ships and reports `hookStale`,
`hookStaleReason`, `hookGateVersion`, `appGateVersion` and `hookScriptInstalled`; the UI
shows a note asking the user to press Enable. It also md5-compares what Enable would
write against what is installed, so an un-bumped stamp is still caught. On the CX profile
no compatibility verdict is reported at all, and the display is unchanged from before the
gate existed.

The **payload** has the same timing caveat, and needed its own check. An app update
replaces the bundled `payload/**` `.so` but never re-runs Enable, so the TV keeps decoding
with whatever it was last enabled with — and unlike the boot script the binaries carry no
version stamp to compare, so a stale decoder was previously invisible. Both copies live on
the TV (the bundle under the app directory, the staged copy under `/var/lib/webosbrew/`),
so the detect probe md5s them against each other — no hash has to be embedded in the app.
It reports `payloadStale`, `payloadStaleReason` and `payloadStaleFiles`, naming the files
that differ, and the UI shows a note asking the user to press Enable.

Seven files are compared: `libgstdtsdec.so` (DTS), `libgstadecswitch.so`,
`libgstlibav.so` plus `libavcodec.so.58` as the representative of the ffmpeg set — those libs
move together, so one is enough to catch a TrueHD payload swap without hashing a dozen files —
and `libgstisomp4.so` + `libgstmpegtsdemux.so` + `libgstmatroska.so` (container demuxers). A file this build ships
that is absent from the staged set is reported as missing rather than drifted (a partial
stage, e.g. a TV enabled under a build that shipped no demuxers), and a TV with nothing
staged at all is reported as neither — it was simply never enabled.

Like the hook-version check this **only reports**. It deliberately does not re-stage on
detect: doing so would re-apply a mechanism the user may have chosen to Disable, which is
the same reason the gate-version nag never rewrites the script by itself.

### `webos22-o22-gst118` — exact-firmware legacy override (EXPERIMENTAL; NOT HARDWARE VERIFIED)

This is an **app-only tester profile** in version 2.6.0. It does not change the
repo-root CX installer or the webOS-25 CLI. It reuses the four immutable legacy
files packaged in `payload/cx/`, but has its own state, boot hook, ownership
inspection, recovery path, and persisted baseline.

Detection selects the profile only when every identity and ABI field matches:

- hardware/OTA ID `HE_DTV_W22O_AFABATAA`;
- an OLED product ID containing `C2` or `G2`, plus a known board type;
- firmware `04.40.93` or `04.40.93.01`, webOS `7.4.0`;
- GStreamer `1.18.2`; and
- `/lib/ld-linux.so.3` with an ELF32 ARM EABI5 soft-float GStreamer userspace.

The read-only verdict then requires SHA-256 support and exact pristine hashes:

| Stock plugin | Required SHA-256 |
|---|---|
| `libgstlibav.so` | `6957fb676c11b3d6937b9c20cb8fb499167c233519b1881d03631c85fdedd2da` |
| `libgstisomp4.so` | `163007136c14e5373f8b47c6bef530a6730b61d68a28213bf01feccb6d5dbff7` |
| `libgstmatroska.so` | `83d2cd366abf264469406f4e5bc94d0f2544335c13ab9238ad7d6b9134ef4a18` |

`sha256sum` is preferred, with `busybox sha256sum` as the only fallback. An
unavailable tool, malformed digest, identity mismatch, other regional OTA ID,
other firmware, or stock hash mismatch is a hard refusal and cannot be forced.
Even an exact match reports **"firmware matched, hardware verification NO"** and
requires the same two-step **Try anyway (experimental)** UI flow; the service
accepts only the literal boolean `{force: true}` on the confirmed call.

- **Enable:** require all four payload files (`libgstlibav.so`,
  `libgstisomp4.so`, `libgstmatroska.so`, `libgstisomp4_1_8.so`), trace each
  through `/lib/ld-linux.so.3` before mutation, persist the target identity,
  stock hashes, `gstcool.conf`, registry path, and generated-file hashes, then
  install an authenticated regular-file guard hook. The mechanism binds libav,
  Matroska, and isomp4; `_1_8` is bound only if that stock target exists. It
  raises `avdec_dca` from rank 0 to 290 and builds an app-owned registry with
  `GST_REGISTRY_FORK=no`.
- **Ownership and recovery:** mutable state is isolated at
  `/var/lib/webosbrew/dtsenabler/c2`; the regular hook is
  `/var/lib/webosbrew/init.d/restore_dts_c2`. First enable refuses the legacy CX
  hook, any foreign C2 hook/state, or any managed target already mounted. Detect,
  boot, Disable, and Uninstall inspect complete mount sources/layers and the
  authenticated init/hook content. An interrupted transaction keeps coherent
  owner/baseline/recovery state for guarded teardown instead of guessing.
- **Disable/Uninstall:** owner-first routing remains available if the TV identity
  changes after installation. Only exact app-owned mounts and files are removed;
  foreign or stacked mounts are refused.
- **Capability boundary:** the package has Matroska and MP4 demux paths but no
  legacy MPEG-TS payload. C2/G2 therefore has MKV/MP4 DTS only, with no TS/M2TS,
  TrueHD/MLP, make-up gain, DRC, or A/B compare.
- **Self-test:** decodes only bundled `DTS-in-mp4.mp4` through `qtdemux !
  avdec_dca` using the persisted app-owned registry with registry updates and
  scanner forks disabled. A PASS proves userspace decode through the owned
  mechanism; it does **not** prove LG Media Player playback, sink/HAL output,
  reboot persistence, or audible hardware behavior.

The status panel exposes the OTA ID and firmware, exact verdict/reason, measured
hashes, owner/recovery state, and the permanent hardware-verification **NO** label.
B2/W22H and B3/W23H get diagnostic-only refusal profiles. C3/G3/M3 and
C4/G4/M4/T4 have LG's own DTS decoder, so the app reports native DTS and offers
nothing (see the table below). Other C2/G2 firmware remains unsupported/unknown.

### `cx-armv7-gst114` — demuxer-override

Mirrors the repo-root `install.sh` / `init_dts.sh`. CX-era firmware strips the
DTS pad from the demuxer, so the fix is library-override-centric.

- **Enable:** stage the rebuilt LG `.so` set → `/var/lib/webosbrew/dtsenabler/cx/gst/`;
  bake the GStreamer registry path from the exec session into `env.conf`; write
  `init_dts.sh`; install the boot hook `/var/lib/webosbrew/init.d/restore_dts`;
  apply now. The init script bind-mounts (read-only) the demuxer/libav libs over
  `/usr/lib/gstreamer-1.0/`, refreshes the registry, and bumps `avdec_dca`
  (a refresh after boot deletes the `/tmp` copy first: LG's `GST_REGISTRY_UPDATE=no` would keep
  it as it was, so a switch only took effect at the next restart; and before that it takes
  our registry binds off LG's path, DTS-HD's too, which `init_4.4.sh` then binds again: a
  file bound under another bind cannot be deleted or replaced, so up to 2.109.1 Enable or a
  switch on a TV with DTS-HD on still waited for a restart)
  `0→290` with a `[downmix]` section in `gstcool.conf`.
- **Disable:** remove the boot hook, best-effort unmount all overrides +
  gstcool + every registry bind of ours (up to 2.109.1 one, and none on a CX, where LG's
  registry path is a symlink). LG's own files were never modified.
- **DTS-HD (test build):** on kernel `4.4.84-219.jcl4tvmr.6` the Sound screen offers the C1's
  DTS-HD route (`setHd44Passthrough`, `restore/init_4.4.sh`). Its Full-rate switch loads the
  CX's own `earc_route-4.4-cx.ko`: one CX plays DTS-HD 96/24 and TrueHD Atmos with it.
  Plays there often start as Dolby, noise or silence, and the fix for that has run on no TV yet.
  See the C1 profile below.
- **Decode TrueHD (experimental):** stages `payload/cx-truehd/libgsttruehddec.so`, a GStreamer
  1.14.4 build of the C1's decoder, only after the TV's own GStreamer loads it. A CX tester's Denon showed PCM 2.0 with it (#86), and TrueHD plays on an OLED55CXPTA (04.64.00).
  Once it is registered, Check it works offers the bundled TrueHD sample and nothing else.
- **Uninstall:** disable + `rm -rf /var/lib/webosbrew/dtsenabler/cx`.

## Features and opt-ins (webOS 25)

### Make-up gain & DRC control

DTS and TrueHD decode quieter than LG's native AAC/AC-3/Atmos, and neither
applies any dynamic range compression by default the way LG's own Dolby/DTS
decoders do — see
[`../docs/WEBOS25-DTS.md#loudness--make-up-gain`](../docs/WEBOS25-DTS.md#loudness--make-up-gain)
(mechanism) and its "Dynamic range compression (DRC) + dialogue boost"
subsection (the DRC model + the LG evidence behind it). The
`webos25-armel-gst124` profile's status panel has a **Make-up gain & dynamic
range** card (`index.html:65-161`) with three controls per codec (**DTS** and
**TrueHD**, each writing its own config file):

- **Gain** — dB stepper, range `[-20, +20]`, step `0.5`, default `0.0` (the
  original make-up gain, unchanged).
- **DRC preset** — cycles **Off → Light → Medium → Night** (`index.html:85-92`,
  `112-119`; cycling logic `stepPreset()`, `js/audio.js`). Maps to the
  `drc`/`drc_boost`/`drc_cut` config keys per the epic's preset table; the
  service does the actual mapping and clamping, the app only displays the
  name.
- **Dialogue boost** — centre-channel dB stepper, range `[-10, +10]`, step
  `0.5`, default `0.0` (`index.html:93-100`, `120-127`; `stepCenter()`,
  `js/audio.js`).

Both new controls share the existing **stepper** idiom (`[-] value [+]`,
`data-nav` spatial navigation, no `<input type=number>` so no on-screen
keyboard) already used for gain.

- **Save audio settings** (`saveGain()` in `js/audio.js`) calls the service's
  `setMakeupGain({dts, truehd, presetDts, presetThd, centerDts, centerThd})`
  (`service/service.js:1269-1321`), which clamps gain/centre and validates the
  preset against a fixed enum server-side — rejecting anything non-finite or
  unrecognised **before** it reaches a shell command — then writes both
  `gain.conf` files via `rootExec` (`w25GainConfWrite`, `service/service.js:259-265`):
  the bare-float gain line first (preserving the legacy format), then
  `drc=`/`drc_boost=`/`drc_cut=`/`center=` lines, written temp-file-then-`mv`
  so a decoder never reads a half-written value.
- On load (and Refresh), the panel calls `loadGain()` (`js/audio.js`),
  which calls the service's `getMakeupGain()` (`service/service.js:1329-1354` —
  reads both files back, deriving the displayed preset name from the raw
  `(drc, drc_boost, drc_cut)` tuple since the config contract has no separate
  "preset" key) to populate all three controls per codec.
- New values take effect on the **next playback** — no re-detect, no reboot,
  no rebuild. Only available on the `webos25-armel-gst124` profile; refused
  cleanly elsewhere.
- For the full config-file format (including the four new keys), the
  preset table, how DRC interacts with make-up gain, and the by-ear tuning +
  release runbook (now gated by `src/test/run-tests.sh` before any
  cross-build), see
  [`../restore/TUNING-RUNBOOK.md`](../restore/TUNING-RUNBOOK.md).

#### A/B compare (hear the DRC on the same clip)

"I can't hear any difference between presets" is the failure mode this card is
built against — and it has already bitten once (the 2.4.0 read-back bug wrote
`drc=off` back over the user's selection, so the presets really were inert).
The **A/B compare** block at the bottom of the same card (`index.html:133-161`)
removes that class of doubt: one press renders the bundled DTS clip **twice**
on-device and reports a measured number, not an impression.

- **Render A/B** (`doAbRender()`, `js/audio.js`) calls the service's
  `abPreview()` (`service/service.js:1362-1433`). It takes **no parameters** —
  variant **B** is read from the on-disk `gain.conf`, never from the caller —
  and produces:
  - **A** — `drc-mode=off drc-boost=100 drc-cut=100 makeup-gain-db=0.0
    center-boost-db=0.0` (the fully inert path);
  - **B** — the same clip with the user's **saved** gain / preset / dialogue
    boost.
- **`gain.conf` is never touched.** Both variants are expressed as `dtsdec`
  **GObject properties** on the `gst-launch` command line (`w25AbProps()`,
  `service/service.js:820-830`), which override the config file for that one
  process. The script md5s **both** `gain.conf` files before the first render
  and after the last one and returns the hashes, so "unchanged" is proof rather
  than a claim — the UI shows them.
- **Measured delta.** There is no ffmpeg on the TV, so a second pass per variant
  runs GStreamer's `level` element and the RMS/peak values are parsed out of the
  `gst-launch-1.0 -m` bus messages (`AB_LEVEL_AWK`). On the C5 with
  `DTS-in-mp4.mp4` the ground truth is `drc=off` → mean −44.6 dB / peak −14.9 dB
  vs `drc-mode=rf` → −40.9 / −14.5, i.e. **+3.7 dB mean, +0.4 dB peak**. If
  `level` is not registered on the TV the numbers are reported as *not measured*
  with the reason — never invented.
- **Where the renders go, and why.** `$APPBASE/payload/testfiles/` — the app's
  own install directory, beside the bundled samples. The existing play-by-ear
  buttons already load `payload/testfiles/DTS-in-mp4.mp4` as a **relative URL**
  from `index.html` and that works on the device, so a file written into the
  same directory is reachable by the same mechanism; `/tmp` has no such evidence
  behind it and is very likely outside the app's document root. The directory is
  probed for writability first and the call fails with a clear message (never
  silently) if the install is read-only.
- **Verified on hardware (C5, webOS 25):** the in-app player *does* play the
  renders. They are written as **16-bit stereo PCM** (the most broadly supported
  WAV flavour, and ~6× smaller than the native 5.1/S32 output); both variants
  share the identical downmix so the A-vs-B difference is unaffected. If playback
  is ever refused the card degrades to **numbers only** — the measured delta is
  computed on-device and stays valid.
- **No `?r=` cache-buster on the player URL — ever.** webOS hands the `<audio>`
  `src` to `starfish-media-pipeline`, whose `filesrc` URI handler does **not**
  strip the query, so it opens a file literally named `…_a.wav?r=1` and errors
  with *Resource not found* (that was the "the in-app player refused the rendered
  clip" bug; reproduced directly with `gst-launch-1.0 playbin3 uri=…wav?r=1`).
  Freshness comes from the **filename** instead: every render gets a stamped
  basename (`AB_PREFIX + "a_" + <base36 stamp> + ".wav"`), so each take has a
  genuinely distinct, query-free URL.
- The renders are cleared by prefix (`dtsenabler_ab_*.wav`) at the start of every
  A/B and by `abCleanup()` when the app goes away, so at most one pair (~1.5 MB)
  is ever left on disk.
- **DTS only.** The bundled samples are DTS, so this exercises the DTS decoder
  path; it says so on the card and does not imply TrueHD coverage.

### Show DTS tracks in apps (separate opt-in, webOS 25 only)

Some apps hide DTS tracks before they reach the decoder: Stremio and Kodi 22 both decide
from `tv.model.edidType`, a configd value that reads `TrueHD` on a C5. The card flips it
to `TrueHD+dts`, or to `ac3+dts` on sets that report `ac3`. Turn on / Turn off write a
marker file and then run the boot script with `W25_APPDTS=on|off`, which sets the value
live through configd's `setConfigs` and, on TVs whose factory value has no `dts`, hooks
the HDMI EDID by restarting `eim` once. No TV restart is needed. The live value is not
saved, so the boot hook sets it again after every restart while the marker is there.
Kept out of Enable because the same value feeds the TV's eARC EDID.
Full mechanism, measurements and dead ends: `../README.md` § "Show DTS tracks in apps".

### DTS:X to an eARC receiver (separate opt-in, any profile)

For a receiver that plays DTS:X but lists DTS-HD without it, like an LG SN8Y. Turn on
copies `payload/webos25/libearcdtsx.so` to `/var/lib/webosbrew/dts25/`, writes
`/var/systemd/system/env/arccontroller.env` and restarts `arccontroller`, which then
lists DTS:X for the receiver and stops mixing it. It refuses when that env file is
someone else's, and takes it back out when arccontroller does not load the library.
Turn off and Uninstall remove it again. The card shows wherever arccontroller reads that
env file. Details: `../README.md` § "DTS:X to an eARC receiver".

**Dolby Atmos for HDMI devices** sits under it and is greyed out until the DTS:X hook is
loaded. It calls `setEarcMat`, which writes or removes `/var/lib/webosbrew/dts25/earc-mat`
and restarts arccontroller, so the hook also sets the MAT bit on the receiver's TrueHD
entry. An Xbox or PS5 on an HDMI input then offers Dolby Atmos on Pass Through. Turning
DTS:X off removes the file. Issue #104.

### DTS-HD passthrough's kernel module

DTS-HD to a receiver needs the `earc_route` kernel module (see `../kmod/README.md`): it forces
LG's eARC bypass for the app's renderer, which LG otherwise mixes. The boot hook and
turning DTS-HD on load it; turning DTS-HD or passthrough off, Disable, Uninstall,
stand-down and self-heal unload it.

- **Where it runs.** Kernels `5.4.268-329.ptl4tv.5` and `.2` (`earc_route-5.4.ko`) and
  6.12 (`earc_route-6.12.ko`, not yet run on a 6.12 TV). DTS-HD is refused while
  lg-dts-core or Glasshouse DTS forwarding is enabled. Elsewhere passthrough sends the
  DTS core.
- **Files.** Enable and `install.sh` stage both modules and `earc-route-load.sh` into
  `/var/lib/webosbrew/dts25/hdmi/`. A holder (`setsid`, pid in `/run/dts25/hdmi.pid`)
  keeps the module loaded, with the loader's output in `/run/dts25/hdmi-watch.out`; it
  records 20 when the module would not unload, which the app reports as "restart the TV".

## Reference

### Diagnostic log

`detect`, `status`, and every `enable`/`disable`/`uninstall` attempt append to
**`/var/lib/webosbrew/dtsenabler/dtsenabler.log`** — profile, verdict, `canForce`,
the refusal reason, the identity values (`PRODUCT_ID`, `HARDWARE_ID`, firmware,
webOS, GStreamer, loader, float ABI), `C2_GATE_FAIL`, and the three measured stock
plugin SHA-256s. Action entries add the outcome plus the builder's raw
`REFUSED=`/`REASON=` output, which is the only place the apply-time reason exists —
the app shows it in a toast that auto-hides, so "it fails" otherwise arrives with
nothing attached. Action entries are never deduped: two identical failures in a row
are exactly what you need to see.

Three deliberate choices:

- **Under `/var/lib`, not `/tmp`.** The CLI logs to `/tmp/dts25.log`, but `/tmp` is
  cleared on these TVs, so an owner asked for "the log" after a refusal finds
  nothing. That is exactly what happened on issue #1.
- **`DETECT_PROBE` stays read-only.** The probe still mounts, copies and writes
  nothing; the service writes the log *after* the probe returns.
- **Consecutive identical entries are collapsed, and the file is capped at 400
  lines.** Status is re-rendered on focus and after every action; an unchanged
  verdict logged 40 times buries the one line that matters.

The log deliberately survives Disable/Uninstall — it is the post-mortem record of
what happened. Delete it by hand if you want it gone.

### Security model

#### Exec-bridge permissions (why the service can reach hbchannel)

hbchannel's `/exec` is already a **public** method that accepts any caller (once the
TV is rooted, hbchannel rewrites the device LS2 config to `allowedNames:["*"]` /
`inbound:["*"]`). The gate is on **our** side: a JS service's default role does not
grant **outbound** access, so its call to hbchannel is rejected. We therefore ship
three ACG manifest files next to `services.json` (discovered by naming convention;
appinstalld builds the `manifests.d` entry from them):

- `io.github.josippapez.dtsenabler.service.role.json` — `permissions[].outbound:["*"]`
  (the load-bearing line — lets us call `org.webosbrew.hbchannel.service`),
  `inbound:["*"]`, `allowedNames`.
- `io.github.josippapez.dtsenabler.service.api.json` — declares our own methods `public`.
- `io.github.josippapez.dtsenabler.service.perm.json` — client/outbound ACG grant.

**Guaranteed fallback (rooted TV):** if a given firmware doesn't auto-discover them,
copy the three files into the live LS2 dev config and restart the hub once:

```sh
cp io.github.josippapez.dtsenabler.service.role.json /var/luna-service2-dev/roles.d/
cp io.github.josippapez.dtsenabler.service.api.json  /var/luna-service2-dev/api-permissions.d/
cp io.github.josippapez.dtsenabler.service.perm.json /var/luna-service2-dev/client-permissions.d/
ls-control scan-services 2>/dev/null || killall -HUP ls-hubd 2>/dev/null || reboot
```

This is exactly the mechanism hbchannel uses for itself
(`webos-homebrew-channel/services/elevate-service.ts`). **Status: shipped in the
service dir; on-device auto-discovery vs. the fallback is still to be confirmed.**

#### Rules for the service

- **Everything handed to the exec service runs as root.**
- This app takes **no caller-controlled shell text**. Paths, filenames, ranks,
  and commands are author constants. `enable` accepts only a strict boolean
  `force`; audio settings accept bounded numbers and fixed preset names that are
  validated before fixed shell builders are selected.
- The **detected profile** is the only value that steers behaviour, and it is
  matched against a fixed allowlist (`PROFILE_W25`, `PROFILE_C2`, `PROFILE_CX`)
  before any mechanism runs. Diagnostic and unrecognised profiles are
  **refused**, never interpolated.
- Generated init scripts are written via `base64 -d` heredocs, so no content
  survives the write as shell syntax.
- The detection probe is strictly **read-only** — it inspects, it never mounts,
  copies, or modifies anything.

### Repository layout

```
webos25/app/
├── appinfo.json              # app metadata (id io.github.josippapez.dtsenabler)
├── icon.svg                  # placeholder launcher icon (convert to icon.png)
├── index.html                # status panel + Enable/Disable/Uninstall UI
├── css/style.css             # TV-remote styling + focus ring
├── js/                       # controller (plain scripts sharing globals, loaded in index.html order):
│   │                         #   core.js (service bridge, DOM helpers), render-status.js, actions.js,
│   │                         #   receiver.js, screens.js, audio.js, nav.js (D-pad), app.js (startup, loads last)
├── service/
│   ├── package.json          # JS service manifest
│   ├── services.json         # Luna service + method registration
│   ├── service.js            # entry point: requires lib/ (Luna methods register on load)
│   └── lib/                  # one CommonJS module per area (detect, shell builders, Luna methods, ...)
├── payload/
│   ├── webos25/              # <- drop libgstdtsdec.so + libgstadecswitch.so (see README)
│   │   ├── .gitkeep
│   │   └── README
│   └── cx/                   # <- shared immutable CX/C2 legacy .so set
│       ├── .gitkeep
│       └── README
├── .gitignore
└── README.md
```

## Build and install

### Build / package

Prereqs: the [webOS CLI](https://github.com/webosose/ares-cli)
(`npm i -g @webosose/ares-cli`), plus the vendored payload for each profile you
want to support.

```sh
# 1. Populate the payloads (see payload/*/README for provenance)
rm -f payload/webos25/libdca.so.0     # left by pre-2.43 builds; would be packaged unused
cp ../restore/out/libgstdtsdec.so                              payload/webos25/
cp ../restore/switch-out/libgstadecswitch.so                   payload/webos25/
cp ../restore/truehd-out/libgstlibav.so ../restore/truehd-out/libav*.so* \
   ../restore/truehd-out/libsw*.so*                            payload/webos25-truehd/
cp ../restore/demux-out/libgstisomp4.so ../restore/demux-out/libgstmpegtsdemux.so \
   ../restore/demux-out/libgstmatroska.so ../restore/demux-out/libgstmpegpsdemux.so payload/webos25-demux/
cp ../restore/kmod-out/earc_route-*.ko ../kmod/earc-route-load.sh \
   payload/webos25-hdmi/                                       # earc_route
# small DTS samples for the self-test / play-by-ear (already bundled)
# payload/testfiles/{DTS-in-mp4.mp4,DTS-HD-MA-5.1.ts,DTS-HD-MA-5.1.m2ts}
cp -f ../../gst/*.so                                           payload/cx/  # shared CX + C2
mkdir -p payload/c1 && cp -f ../restore/gst116-out/libgstdtsdec.so ../restore/gst116-out/libgsttruehddec.so payload/c1/  # C1 only
mkdir -p payload/cx-truehd && cp -f ../restore/gst114-out/libgsttruehddec.so payload/cx-truehd/  # CX only (payload/cx is shared with C2)
mkdir -p payload/report && cp -f ../restore/report-tv.sh payload/report/   # the full report

# 2. Generate the icon
rsvg-convert -w 80 -h 80 icon.svg > icon.png

# 3. Package app + service into one .ipk (-s bundles the JS service dir)
ares-package . service
# -> io.github.josippapez.dtsenabler_<version>_all.ipk  (<version> = appinfo.json "version")
```

You can ship an `.ipk` with only one payload populated (e.g. webOS-25 only): the
service just refuses to enable on a profile whose payload is absent, logging a
clear WARN to `/tmp/dtsenabler.log`.

### Install

**Via Homebrew Channel — add our repository (works now, everyone):**
In the Homebrew Channel go to **Settings → Add repository** and paste:

```
https://josippapez.github.io/dts_restore_plus/api/apps.json
```

"DTS Enabler" then appears in the app list and installs — the `.ipk` is pulled from
the GitHub release and its **sha256 is verified** against the hosted manifest
(`https://github.com/josippapez/dts_restore_plus/releases/latest/download/io.github.josippapez.dtsenabler.manifest.json`).
Updates flow automatically as new releases are tagged (the repo is regenerated by CI).

*(Or, once accepted into the official [`webosbrew/apps-repo`](https://github.com/webosbrew/apps-repo), it appears in HBC by default with no custom repo — see `packaging/homebrew/`.)*

**Sideload (development), TV in dev mode + rooted:**

```sh
ares-setup-device
ares-install ./io.github.josippapez.dtsenabler_*_all.ipk   # glob matches whatever version was packaged
ares-launch io.github.josippapez.dtsenabler
```

The Homebrew Channel must be installed on the TV — the app calls its exec
service for all root work.

## Status and toggles

### STATUS (honest)

Current app and service version: **2.6.0**.

| Profile | TV family | Mechanism | Status |
|---|---|---|---|
| `webos25-armel-gst124` | LG C5 / G5 (webOS 25, GStreamer 1.24, armel soft-float) | decoder-inject (patched dtsdec, FFmpeg dca) + TrueHD (avdec_truehd) | **Mechanism VERIFIED playing on a real C5** (via the `restore/` CLI install): both DTS and TrueHD decode and play, LG's sink receives `audio/x-raw, S32LE` (5.1 for DTS, and 8ch/7.1 for a TrueHD Atmos title — its full base bed), persistent across reboot. NOTE: the exec-bridge **role/permission manifest is now shipped** (service `*.role.json` with `outbound:["*"]` + api/perm files — see "Exec-bridge permissions"), so the app's detect/enable/test should reach the Homebrew Channel; **on-device confirmation (auto-discovery vs. the `/var/luna-service2-dev/` fallback) is pending**. The `restore/install.sh` CLI path remains the verified route. The app now also stages the **container demuxers** and includes a **self-test + play-by-ear** for mp4/ts/m2ts. |
| `webos22-o22-gst118` | Exact global OLED C2/G2/CS `W22O` (and the `75UR91006LA` class, `W23M`, issue #78, same plugin build, untested), firmware `04.40.93`/`04.40.93.01` (webOS `7.4.0`, GStreamer `1.18.2`) or `23.25.55`/`23.25.55.01` (webOS `9.2.2`, GStreamer `1.18.5`), soft-float | exact-gated legacy libav/Matroska/isomp4 override + `avdec_dca` rank | **EXPERIMENTAL; hardware verification NO.** Requires exact identity plus the three stock SHA-256 values and a two-step opt-in. Firmware inspection, QEMU plugin load/decode, and community reports support a tester path, but no rooted C2/G2 ran Enable, playback, reboot, Disable, or Uninstall. MP4 self-test only; MKV/MP4 capability, no TS/M2TS/TrueHD/gain/A-B. |
| `cx-armv7-gst114` | OLED CX / BX / NanoCell (GStreamer 1.14) | demuxer-override (rebuilt LG libs + `avdec_dca` rank); plus an experimental **Decode TrueHD** switch (`payload/cx-truehd/`, a 1.14.4 build of the C1's `truehddec`, ranked 300) that is offered only after the status probe has checked the decoder loads in the TV's GStreamer, the staged matroska names TrueHD `audio/x-true-hd` and `gstcool.conf` has the `avdec_dca` line | **Carried over.** One CX tester (#86) ran it, with DTS-HD to a Denon. The TrueHD switch worked on that CX too. The CX kernel module has run under QEMU only. The payload is ELF32 ARM EABI5 soft-float, like LG's own libraries in CX firmware 04.64.00. Confirm the target with `detect` before trusting field compatibility. |
| `webos6-armel-gst116` | OLED C1 class (webOS 6, GStreamer 1.16, `ld-linux.so.3` soft-float) | same as `cx-armv7-gst114`, same payload, plus a GStreamer 1.16 `dtsdec` from `payload/c1/` ranked above `avdec_dca`; plus an opt-in DTS-HD to eARC (`payload/4.4`: a 1.16 `dtsdec` and `earc_route-4.4.ko`) on kernel `4.4.84-229.kcl4tv.6` | **UNVERIFIED by this project.** Upstream `dts_restore` 2.0, whose plugins are byte-identical to `payload/cx`, was reported working on a C1 with GStreamer 1.16.2. The `dtsdec` decodes to stereo, or with **DTS** picked in **Sound to your receiver** passes the DTS core to an optical/ARC receiver on Pass Through; a contributor verified passthrough on one C1. The DTS-HD opt-in is off by default. It sends DTS-HD inside LG's E-AC-3 passthrough, on the analysed 03.53.45 and 03.41.05 libraries: a tester's C1 with a Denon played DTS-HD MA 5.1 and 7.1 (shown as DTS-HD HI RES), and with the Full-rate switch an OLED77C1PUB with a Denon showed DTS-HD MSTR. Its first route (8-channel PCM) was silent there and is withdrawn. **Decode TrueHD (experimental)** is a second opt-in, off by default: it stages `payload/c1/libgsttruehddec.so`, a GStreamer 1.16 decoder that turns TrueHD and MLP into stereo PCM. No TV has run it; it is checked under QEMU only. |
| C3/G3/M3 (`W23O`) | webOS 23, GStreamer 1.18.5 | **none needed** | **Native DTS — LG restored it in 2023.** `dts_audiodec` is registered and `gstcool.conf` raises it to rank 290. Only local **MKV** is gated (`enable-dts` defaults false). Owner-reported working via upstream `dts_restore`. The current `webos23-w23o-diagnostic` refusal is **wrong and pending removal** — see [`../docs/FIRMWARE-COMPATIBILITY.md`](../docs/FIRMWARE-COMPATIBILITY.md). |
| C4/G4/M4/T4 (`W24G`, `W24O`) | webOS 24 | **none needed** | **Native DTS, local decode *and* passthrough.** Nothing for this app to add; must not be offered a mechanism, and must not report "unknown". Product/press evidence, not extracted firmware. |
| B2/W22H, B3/W23H | webOS 22/23, GStreamer 1.18.2/1.18.5 | diagnostic only | **Explicit non-forceable refusal profiles.** B2 has no registered decoder and an unverified Realtek sink path; B3 has a distinct proprietary decoder/sink path. |
| Other C2/G2 firmware; anything else | — | none | Exact C2 mismatches receive a C2 diagnostic refusal; unrecognized targets remain unsupported/unknown. |
| anything else | — | none | Detector emits `unknown-*`; app refuses. |

Open questions: DTS decodes to **S32LE, up to 7.1** (DTS-HD MA lossless included), and TrueHD to **S32LE** —
LG's integer-only sink accepts these (confirmed on-device; the earlier F32LE issue
was fixed by converting dtsdec's output to S32LE). The remaining unknown is whether
the TV **renders full surround** to speakers/eARC or downmixes to stereo (not
independently measured). Sending DTS to a receiver is an opt-in on webOS 25 (see the
toggles below and [`../README.md`](../README.md#send-dts-to-a-receiver-passthrough-opt-in)).
See `../docs/MULTI-MODEL.md` for the full gap list.

### Experimental toggles

Labels as in `index.html`. `js/view.js` decides what each TV shows, and
`service/test/view.test.js` runs it against the statuses in `service/test/fixtures/`.
The boot-script side is `restore/init_dts25.sh`.

- **Show DTS tracks in apps (experimental)**: sets `tv.model.edidType` to a value with
  `dts`, so Stremio offers DTS tracks. Kodi 22 then stops playing DTS (issue #66), so
  leave it off for Kodi. HDMI inputs keep their stock audio list.
  Off puts the factory value back. Greyed out while DTS is off, and on a TV whose `edidType`
  is not `TrueHD` or `ac3`, the two forms `restore/init_dts25.sh` can extend.
- **Full-frame Dolby Vision (experimental)**: a switch on webOS 25, shown where the Dolby
  Vision parser runs (`/run/dts25/p7-dv`) and while it is on. It calls `setDvL5Full`, which
  writes or removes the `dv-l5-full` flag. The HEVC parser reads it when a stream starts:
  with it, every L5 active area is written as the full frame and profile 8 also goes
  through the RPU rewrite. From the next video; with it off nothing changes. Right after an
  app update the staged parser is still the old one, which ignores the flag, so until Apply
  the switch says it starts after Apply. Issue #89.
- **Play Dolby Vision MKVs as HDR10**: a switch on webOS 25, shown where our MKV reader is
  bound and while it is on. It calls `setDvHdr10`, which writes or removes the `dv-hdr10`
  flag. The MKV reader checks it when a stream starts: with it, profile 7 and 8.1 files
  play as HDR10, and profile 5 files stay Dolby Vision. From the next video; with it off
  nothing changes. Right after an app update the staged reader is still the old one, which
  ignores the flag, so until Apply the switch says it starts after Apply. Issue #104.
- **Sound to your receiver**: one choice of **Off**, **DTS** or **DTS-HD**, shown on webOS 25,
  the C1, the C2 and the CX. A choice the TV can't do is greyed out with the reason.
  Every switch and tile follows the same rule: if it has a prerequisite, it is greyed out
  with a one-sentence reason until it holds (the view model in `js/view.js` decides, from
  the status the probes print). The webOS 25 choices, **5.1 when the TV decodes**, **My
  receiver plays DTS-HD anyway**, Volume and **Show DTS tracks in apps** need DTS on. The C1
  choices need Enable, and **Full-rate DTS-HD** needs `ddp-ok` (`HD44_DDP`: LG's decoder and
  liblxa on the analysed list, or tried anyway) and the kernel module. A TV not on the tested list gets Send a report
  instead of Turn on.
  Two prerequisites are untested rather than impossible, so they take a second press instead
  of greying the choice: webOS 25 DTS-HD on an LG sink build that is not on the tested list
  (`PT_SINK_OK=0`), and C1 DTS-HD on LG libraries that are not the analysed builds
  (`HD44_MATCH=0`). The second press writes `try-untested-sink` or `4.4/try-untested-libs`,
  which lifts only that list on the TV, and the choice then says "Trying it: not tested on
  this TV." Turning the choice off or Remove deletes it.
  Nothing else can be pressed past: kernel module refusals, a C1 kernel other than
  `4.4.84-229.kcl4tv.6` (a CX's other than `4.4.84-219.jcl4tvmr.6`), firmware drift, DTS being off, the TV's output settings, another app's
  `arccontroller.env` and an `edidType` without a DTS form stay greyed. An untested kernel the
  module fits and a TV not on the tested list keep their own Try anyway.
  - **DTS** writes the `passthrough` flag and starts the sound-output watcher. While the
    TV's output is ARC/eARC or optical with Digital Sound Out on Pass Through (or Auto on
    webOS 25), `dtsdec` sends the DTS core as IEC 61937 instead of decoding it. Videos only.
  - **DTS-HD and TrueHD** (webOS 25) also writes the `passthrough-hd` flag. Needs eARC,
    Digital Sound Output on Pass Through, and an LG audio sink build on the tested list, or a
    second press, which also writes `try-untested-sink`. `w25_pt_start` in
    `restore/init_dts25.sh` then writes `/run/dts25/sink-ok` for the untested build.
    From Off the app turns passthrough on first, then HD.
  - **DTS-HD** (C1, firmware 03.53.45 or webOS 6.4.0's 03.41.05) calls `setHd44Passthrough`. It loads a kernel
    module that stays until the TV restarts, so it takes a second press. On LG libraries that
    are not the analysed builds that press also writes `4.4/try-untested-libs`, and
    `restore/init_4.4.sh` then writes `sink-ok` and `ddp-ok` for them.
  - **DTS-HD** (CX on kernel `4.4.84-219.jcl4tvmr.6`) is the C1's DTS-HD without
    the kernel module, which a CX loads only for Full-rate. Firmware 04.64.00's LG libraries are on the
    analysed list since a tester's Denon showed DTS-HD (#86); others take the second press.
    Switching from DTS-HD to an AC-3 track in the same file played stereo PCM until 2.104.0.
    The first DTS-HD play after a restart said "This video does not support audio" on a
    tester's CX: LG's umediaserver keeps one media player started ahead of use (`pool_size = 1`),
    and it had read the registry before the bind. `init_4.4.sh` ends an idle one after it
    binds the registry, on a C1 too, and never while LG lists a media pipeline. 2.108.1 waited for
    the empty list webOS 25 answers to `getActivePipelines`; a CX's umediaserver (04.64.00)
    answers an object whose `data` is `"pipeline empty"`, so nothing was ended there and the
    first play still failed. 2.109.1 took both answers as idle, and still ended nothing on
    the tester's CX: after a restart the list there holds LG's TV input connector
    (`"type":"avconnector"`). A player is idle now when the list has no entry of type
    `media`, the only type `umediaserver_resource_config.txt` runs in
    `starfish-media-pipeline`; any other answer is logged in `hd-4.4.log`. The CX boot
    script does the same after its own bind, so a C1 or CX with DTS-HD off is covered too
    (after one press of Enable, which rewrites that script). No TV has run this yet.
  - **Full-rate DTS-HD (experimental)**, a switch shown while a C1 or CX sends DTS-HD, calls
    `setHd44Hbr`. On writes the `4.4/hbr` marker and runs `init_4.4.sh`, which sets
    `earc_route` to 8 channels at 192 kHz; `dtsddp` then sends 768 kHz bursts, so frames too
    large for 192 kHz stay DTS-HD. On an OLED77C1PUB (03.53.45) with a Denon, the receiver
    showed DTS-HD MSTR on over a dozen DTS-HD MA films and on 96/24 tracks, with no frames lost. On a CX,
    turning it on also loads `earc_route-4.4-cx.ko`. On an OLED55CX6LA (04.64.00) with a Denon it
    played DTS-HD 96/24 as DTS-HD and TrueHD Atmos, but sound dropped out mid-file and after some
    starts and track switches; the module now keeps LG's PCM eARC word off the playing stream, a
    change the same CX has since played without dropouts. Plays there often start as Dolby
    Surround, noise or silence until a jump or a second start. The likely cause is in LG's audio
    DSP: it lines its four eARC lanes up only when it starts from a full stop, and LG goes from
    stereo to our 8 channels with a stop and start back to back. 2.109.7 connected eARC again,
    which is the same quick stop and start, and did not help. `init_4.4.sh` on a CX now
    disconnects eARC one to three seconds into each play, waits half a second and connects it
    again (`Sndout Disconnect` and `Sndout Connect`). No TV has run that yet. Off removes the marker.
  - **Test it with your receiver** plays `payload/testfiles/DTS-in-mp4.mp4` (DTS-HD MA 5.1), or on
    webOS 25 `TrueHD-5.1.mkv` as well, asks what the receiver shows, then jumps back three
    times. The report keeps one row per clip. **Report a problem** shows one screen to
    photograph; the service's read-only `report` method adds the kernel version and the
    last log lines.
  - **Make the full report** calls `shareReport`. As root it writes the Report screen's rows
    and the output of `payload/report/report-tv.sh` to `/tmp/dts25-share/report.txt`, then
    starts `service/report-server.js` detached on port 8799. That server answers only
    `/<32 hex token>` (a page with Download, Copy and a link to new issues) and
    `/<token>/report.txt`, and exits after 10 minutes. A new report stops the old server.
    The screen shows the link as a QR code (`js/vendor/qrcode.js`, MIT).
    On a CX with DTS-HD on `init_4.4.sh` also keeps `earc_route`'s counters in
    `/run/dts25/earc-route.log` each time they move during a play, and the report prints them (#86).
- The boot watcher writes the `decode-dts` flag when the eARC receiver lists no DTS-HD, so
  TrueHD still goes to it and DTS is decoded. Some receivers play DTS-HD without listing it
  (a Samsung HW-Q70T, issue #71), so **My receiver plays DTS-HD anyway** in the receiver card
  (webOS 25, shown with DTS-HD on, off by default) writes the `rx-plays-dtshd` flag: the watcher
  then writes no `decode-dts` and removes it. Turning it off restarts the watcher, which reads
  the receiver's list again. The DTS:X switch's summary says the same when the receiver lists
  no DTS-HD: the DTS:X hook only sets a bit on an existing DTS-HD descriptor, so it adds nothing there.
- **Send decoded sound as 5.1 PCM (experimental)**: a switch in the receiver card on
  webOS 25. It writes the `multich` flag and starts the sound-output watcher, whatever the
  receiver choice. While the output is ARC/eARC with Digital Sound Output on Pass Through or
  Auto, `adecswitch` sends decoded 5.1 and 7.1 as multichannel PCM instead of LG's stereo
  copy. 7.1 is mixed down to 5.1.
- **Show receiver log**: prints the last 80 lines of `/run/dts25/lgroute.log`, for
  testers without SSH.
- **Try anyway (experimental)**: not a card. It appears in the This TV card only
  for an untested TV the service says can be forced, and needs two presses. It calls
  `enable` with `force: true`, which replaces system media plugins on a TV nobody has
  tested. **Disable** undoes it.

## Licence

App code: LGPL-2.1-or-later. The vendored `.so` payloads (not committed here) are
LGPL-2.1-or-later too: ffmpeg is configured without `--enable-gpl`, and since
webos25-2.43 `libgstdtsdec.so` links ffmpeg's `dca` decoder statically instead of the
GPL libdca. A distributed `.ipk` must keep the corresponding-source offer in
`licenses/NOTICE.md`; for that static ffmpeg, the source plus `restore/build.sh` are
also what let anyone relink the plugin (LGPL-2.1 section 6). Full table in the
[root README](../../README.md#licence).

