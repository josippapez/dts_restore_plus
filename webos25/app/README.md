# DTS Enabler (universal)

One webOS Homebrew app that restores DTS audio on rooted LG TVs **across
generations**. It detects the TV at runtime, picks the DTS mechanism for that
generation, and offers **Turn on**, **Turn off** and **Remove from TV**, a self-test
and the sound settings. No SSH and no hand-edited files.

In this file **Enable**, **Disable** and **Uninstall** are those three buttons and the
service methods behind them. After an app update Enable runs by itself while DTS is on
([how](#after-an-app-update)). Where it couldn't, the button is called **Apply**.

> Wraps the on-device work in `../restore/` (verified webOS-25 mechanism) and
> [`dts_restore`](https://github.com/lgstreamer/dts_restore) by Pete Batard (CX
> mechanism). Requires a **rooted** LG TV with the **Homebrew Channel**
> installed. Not endorsed by LG.

## Contents

- **Overview**: [The detect and branch model](#the-detect--branch-model), [Architecture](#architecture)
- **Mechanism per profile**: [webOS 25](#webos25-armel-gst124--decoder-inject--demux-enable-verified), [C2/G2/CS](#webos22-o22-gst118-c2-g2-and-cs-opt-in), [CX and C1](#cx-armv7-gst114--demuxer-override), [TVs that keep LG's MKV reader](#smoother-mkv-films-tvs-that-keep-lgs-own-reader)
- **Features and opt-ins (webOS 25)**: [Make-up gain and DRC](#make-up-gain--drc-control), [A/B compare](#ab-compare-hear-the-drc-on-the-same-clip), [Show DTS tracks in apps](#show-dts-tracks-in-apps-separate-opt-in-webos-25-only), [DTS:X](#dtsx-to-an-earc-receiver-separate-opt-in-any-profile), [Kernel module](#dts-hd-passthroughs-kernel-module)
- **Reference**: [The test clips](#the-test-clips), [Diagnostic log](#diagnostic-log), [Security model](#security-model), [Repository layout](#repository-layout)
- **Build and install**: [Build and package](#build--package), [Install](#install)
- **Status and switches**: [Status](#status), [Switches](#switches)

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
webos22-o22-gst118              C2/G2/CS opt-in, known LG files only
cx-armv7-gst114                 inherited CX demuxer override, tested list or opt-in
webos6-armel-gst116             the same + GStreamer 1.16 dtsdec (C1 class)
native-dts                      LG's own DTS decoder: nothing to offer
native-dts-gated                DTS switched off by LG, no profile here: nothing to offer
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
│  - D-pad navigable screens                                   │
│  - sends NO free-form text (switches, numbers, fixed names)  │
│         │ webOS.service.request / PalmServiceBridge          │
│         ▼                                                     │
│  JS service  (io.github.josippapez.dtsenabler.service)             │
│  service/service.js + service/lib/                           │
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
string sent to the Homebrew Channel (HBC) exec service through the hardened
`rootExec()` wrapper (`service/lib/root-exec.js`).

## Mechanism per profile

### `webos25-armel-gst124` — decoder-inject + demux-enable (VERIFIED)

Mirrors `../restore/install.sh` + `../restore/init_dts25.sh` exactly. Restores **DTS
and TrueHD/MLP decoding, including DTS and TrueHD in MKV, MP4, TS and M2TS**.

- **Enable:** re-detect, then run the same **compatibility gate** the CLI boot hook
  runs (see below) — refuse unless the TV's stock plugins match a verified set, or
  the caller opted into `force`. If the gate passes, stage the payloads — DTS
  (`libgstdtsdec.so` → `/run/dts25/home/dts25/`), the same-family
  stream-switch bin (`libgstadecswitch.so`, compiled rank 320, also →
  `/run/dts25/home/dts25/` — see `../README.md`), TrueHD (`libgstlibav.so` +
  ffmpeg libs → `/run/dts25/home/truehd/`), and the container demuxers (patched
  `libgstisomp4.so` + `libgstmpegtsdemux.so` with DTS and TrueHD support, and
  `libgstmatroska.so`, all three with Dolby Vision
  profile 7 enabled, plus `libgstmpegpsdemux.so`, the HEVC parser
  `libgstvideoparsersbad.so` and the FEL plugin `libgstdovifel.so`, which stays unused until its
  switch is on → `/run/dts25/home/demux25/`).
  Generate the two `/etc` overrides
  (codec-capability TRUEHD/MLP; gstcool `avdec_truehd/mlp=310`, and
  `adecswitch=320` in `[rank]` with
  `adecswitch=0` in `[sw_decoder]`, which ranks it in LG's `playbin3` pipelines only).
  Write the canonical `init_dts25.sh`, which bind-mounts our libav, the demuxers, and
  the overrides, then regenerates the media GStreamer registry and — only if `dtsdec`,
  `avdec_truehd`, `adecswitch`, `qtdemux`, `tsdemux`, **and** `matroskademux` all
  survive the scan — bind-mounts it over `/mnt/flash/data/gst_1_0_registry.arm.bin`. Symlink
  the boot hook and apply while playback is stopped. After mounting the registry,
  the hook checks for idle playback before refreshing the media workers.
  Enable and the CLI installer both require `libgstadecswitch.so` alongside
  `libgstdtsdec.so` and `libgstlibav.so`. The payload-drift check also covers it.
- **Disable:** remove the boot hook, drop every bind (libav, demuxers, both `/etc`
  overrides — with a lazy-detach (`umount -l`) fallback if a target is busy, e.g. the
  live C5's `WebAppMgr` holding `libgstlibav.so` mapped), the registry's included → LG
  originals restored. A registry that a release up to 2.113 wrote over LG's is rebuilt from
  LG's plugins. Staged libs kept.
- **Uninstall:** disable + remove `dts25`, `truehd`, `demux25` and `fel25` in the app's folder
  and in `/var/lib/webosbrew`.
- **Where the files are:** see "Where the files are" in `../README.md`. `rootExec` sets
  `$W25_HOME` to the folder in use before every command.
- **Test (self-check):** the `test` method decodes a DTS sample per
  container (mp4/ts/m2ts) through the media registry and returns PASS/FAIL — an
  objective "is the patch working" check independent of the speaker/output stage.
  **More test clips** on **Check it works** plays the samples (in-app `<video>`). The TV
  downloads each one when it is first needed: [the test clips](#the-test-clips).

#### Compatibility gate, drift stand-down, and self-heal

`detect`/`status` report a compatibility **verdict** — `verified`, `forced`,
`unverified`, or `drift` — alongside `verdictReason`, `verifiedLabel`, `canForce`, and
the three measured plugin md5s, derived from the same verified-sets table, `stock.fp`
drift check, and self-heal routine documented in full (with the concrete measured
values) in
[`../README.md#compatibility-gate-reversibility-and-self-heal`](../README.md#compatibility-gate-reversibility-and-self-heal).
`enable` accepts `{force: true}` as a strict boolean — honoured only when the last
`detect` reported `canForce: true` — to drive the UI's explicit **Turn on and
try it** opt-in; it is never interpolated into a shell command. Because the
gate, `stock.fp` drift stand-down, and the self-heal-on-removal boot behaviour all live
in the one canonical `init_dts25.sh` this app mirrors, they apply identically whether
the mechanism was installed via this app or via the CLI `restore/install.sh`.

#### After an app update

The script *installed on the TV* is only rewritten by Enable (or the CLI installer), so a set
enabled under an older app keeps that script and its verified-sets table until Enable runs
again. The service compares the installed gate-version stamp against the one this build ships
and reports `hookStale`, `hookStaleReason`, `hookGateVersion`, `appGateVersion` and
`hookScriptInstalled`. It also md5-compares what Enable would
write against what is installed, so an un-bumped stamp is still caught. The other
profiles have no gate version. There `hookStale` means the files are still in the folders that
2.113 and older used.

The **payload** has the same timing caveat. An app update replaces the bundled `payload/**`
`.so` but never re-runs Enable, so the TV keeps decoding with whatever it was last enabled
with. The binaries carry no version stamp. Both copies live on
the TV (the bundle in `payload/` and the staged copy in `installed/`, or in `/var/lib/webosbrew/` before Apply),
so the detect probe md5s them against each other — no hash has to be embedded in the app.
It reports `payloadStale`, `payloadStaleReason` and `payloadStaleFiles`, naming the files
that differ.

Our decoders, demuxers, HEVC parser and helpers are compared (the `w25_pd_cmp` lines in
`service/lib/detect.js`). `libavcodec.so.58` stands for the whole ffmpeg set, because those
libs move together. On webOS 5, 6 and 22-24 only the MKV reader (`libgstmatroska.so`) is
compared, on a C1 also the Full Dolby Vision (FEL) plugin, and only while DTS is on. A file this build ships that is absent from the staged set is reported as missing rather than drifted (a partial
stage, e.g. a TV enabled under a build that shipped no demuxers), and a TV with nothing
staged at all is reported as neither — it was simply never enabled.

Both checks **only report**. `updateWaiting` in the status says that Enable can finish the update
without a question: DTS is on, the TV is one Enable accepts, and the script on it isn't newer than
the app. So what a user turned off stays off, and no TV is refused, which would turn DTS off there.
The service method `finishUpdate` then runs Enable, and it is called from three places:

- **Right after an update from the app.** Replacing the package kills the service. So
  `finishAfterInstall` in `service/lib/methods-update.js` leaves a root shell that waits until the
  TV names another app version, then calls the new service and shows a message when it's done.
- **When the app opens**, for an update from the Homebrew Channel or if the first way failed.
- **Before a switch is turned on** or another choice is picked, if both failed.

The home card asks for **Apply** when it didn't work, and where `updateWaiting` is false.

Tried on an OLED77C51LA (webOS 10.3.1): the new files were in use 16 seconds after an install with the
app closed, and 19 seconds after opening the app. No other TV has run it yet.

### `webos22-o22-gst118`: C2, G2 and CS (opt-in)

For OLED C2, G2 and CS TVs before webOS 25, and the `75UR91006LA` class, which has the
same plugins, and for a few LCD sets with a [variant of its own](#ur73-stereo-or-dolby-digital-51). It is app-only: the root installer and the webOS 25 CLI don't use it. It
reuses the legacy files in `payload/cx/` and adds a TS demuxer from `payload/c2-ts/` and two
optional sets of decoders, with its own state, boot hook and recovery.

**What has been tested:**

| TV | Firmware | Result |
|---|---|---|
| OLED55CS6LA | 23.25.55 (webOS 9.2.2) | MP4, TS and M2TS play and pass the self-test. Disable, Uninstall and a new Enable work (issue #1) |
| OLED55CS9LA | 13.30.56 (webOS 8.3.0) | DTS plays, also after a restart (issue #37) |
| OLED77CSPSA | 13.30.50 (webOS 8.3.0) | DTS plays (issue #61) |
| OLED48C24LA | 13.30.85 (webOS 8.3.0) | DTS, DTS-HD and DTS:X play on the TV speakers and over optical, also after restarts and a full power-off (issue #139) |
| 75UR91006LA | 23.25.55 (webOS 9.2.2) | Passed the app's tests. Real files not confirmed (issue #78) |
| 65UR73006LA | 13.40.90 (webOS 8.4.0) | DTS plays in LG's Media Player over DLNA and in Jellyfin without transcoding, also after a pause and a restart (issue #166). Dolby Digital 5.1 not confirmed |

Not reported yet: a G2, a C2 on webOS 24, and any TV on 04.40.93 (webOS 7.4.0).

**Which TVs it accepts.** Every field must match: the OTA ID, the model, the webOS version with
its GStreamer version, the soft-float ABI, and the SHA-256 of the three stock plugins as one set. The
hash sets are `C2_EXPECTED_SETS` in `service/lib/cx-constants.js`. The firmware number can be a new
one, because LG ships the same plugins under several. Anything else is refused and can't be forced. A match still needs the two presses of **Turn on and try it**.

**Three ways it works:**

- **Our decoder** (04.40.93 and 23.25.55): binds the legacy libav, Matroska and MP4 plugins
  and raises `avdec_dca` from rank 0 to 290. DTS is decoded to stereo.
- **LG's decoder** (webOS 23, the `native` set): these TVs register LG's own `dts_audiodec`,
  so only the demuxers are bound and no rank changes.
- **Our LM21U decoder** (webOS 23 on an LM21A chip, the `own` set): see
  [UR73](#ur73-stereo-or-dolby-digital-51).

Details:

- **Enable** checks every payload file against the TV's loader first. It then saves the
  target identity, stock hashes, `gstcool.conf` and registry path, and installs a guarded
  boot hook. The TS demuxer is optional: if it doesn't load on the TV, MP4 and MKV still work.
- **Ownership and recovery:** state lives in `installed/c2` in the app's folder. The hook
  `/var/lib/webosbrew/init.d/restore_dts_c2` is a link to a script in there, so it stops working
  when the app is removed. Enable moves the state 2.113 and older kept in
  `/var/lib/webosbrew/dtsenabler/c2`. Enable refuses when the CX hook, someone else's
  C2 state or an existing mount is in the way. An interrupted Enable keeps its recovery state
  for a guarded teardown.
- **Disable and Uninstall** still work if the TV's identity changes after the install. They
  remove only mounts and files the app owns.
- **Decode TrueHD** (experimental, off by default) is under **More settings**, the same switch
  a CX has. It plays TrueHD in MKV as stereo. TrueHD in TS, M2TS or MP4 doesn't play. It uses
  the CX's decoder file unchanged, `payload/cx-truehd/libgsttruehddec.so` (built into
  `webos25/restore/gst114-out/`).
- **5.1 when the TV decodes** (experimental, off by default) is under **More settings**,
  **Receiver extras**. Decoded DTS, and TrueHD with **Decode TrueHD** on, goes to an eARC receiver
  as 5.1 PCM. 7.1 is mixed down to 5.1. It uses two decoders of our own, `payload/c2-51/`
  (built into `webos25/restore/gst118-out/`), which replace the stereo ones while it is on.
  [How it works](../docs/DESIGN-C2-MULTICHANNEL.md).
  - Digital Sound Output has to be on Auto or Pass Through, not PCM.
  - Without an eARC receiver, or when the TV keeps the receiver on stereo, the decoders mix to
    stereo. DTS is then quieter than with the switch off, by about 7 dB in an offline test.
  - They log to `/run/dtsc2/51.log`, which **Make the full report** includes.
- **Send DTS to the receiver** (experimental, off by default, webOS 23
  only) is under **More settings**, **Receiver extras**. It sends DTS, DTS-HD MA and DTS:X
  untouched to an eARC receiver. Digital Sound Output has to be on Pass Through, which the app
  doesn't change for you. It works on one CS (`OLED77CSPSA`, 13.30.50): its Samsung soundbar showed DTS,
  DTS-HD and DTS:X, also after two restarts without opening the app (issue #61). No C2 or G2 has tried
  it. `restore/dts-native-test.sh` does the same by hand.
  - LG's own decoder already hands the DTS to LG's eARC output. LG sends PCM because its short
    list of what the receiver takes leaves DTS out. A small watcher adds the DTS types that the
    receiver itself lists, about 1 and 5 seconds after each change of the eARC state, also after
    a restart. LG's own service replaces the list on each change, which is why it is sent again.
  - It can't be on together with **5.1 when the TV decodes**, whose decoder replaces LG's.
  - Turning it off gives LG's list back at once. The log is `/run/dtsc2/dts-send.log`, which
    **Make the full report** includes with the list in use.
  - webOS 22 has no DTS output, and webOS 24 also needs a kernel change, so neither has it.
- **Both decoder switches** appear once DTS is on, and only if the TV's own GStreamer can load the
  decoder (for 5.1, also only if LG's sound output has the multichannel setting). The choices
  are the markers `truehd.on` and `multich.on` in `installed/c2`, and the
  decoders are staged in `decoders/` there. If one can't load or breaks the plugin registry, it is
  dropped and DTS keeps working. **Turn off** keeps the choices, **Remove from TV** deletes them.
  Turn both off before you install an app version older than 2.110.0, which refuses to remove a
  setup that has these files. The same goes for **Send DTS to the receiver** and a version older
  than the one that added it.
  - **Not tested on a TV yet.** Both ran offline on the real `23.25.55` (webOS 24) system files
    under QEMU: install, switches on, reboot, playback through LG's `decodebin`, switches off
    and uninstall. The 5.1 decoders also play through LG's `decodebin3`, the one in its player, on the
    `13.30.50` and `23.25.55` files. Nothing has run against `04.40.93` system files.
  - Another project, [webos-lghd](https://github.com/File48/webos-lghd), plays TrueHD and sends
    5.1 PCM on an `OLED55C24LA` with `23.25.55`.
- **MKV films with many silent tracks** (dozens of subtitles) no longer flood the player: the CX's
  reader has the change described in [webos25/README.md](../README.md). Tested against LG's
  `23.25.55` system files under QEMU. No TV has run it yet. A restart after an app update is enough
  here: the boot script copies the reader again.
- **Not included:** make-up gain, DRC, A/B compare and sending DTS or TrueHD itself to a receiver.
- **Self-test:** decodes the MP4 sample, and the TS and M2TS samples when the TS demuxer is
  bound. With **Decode TrueHD** registered it also decodes the TrueHD sample. It uses the
  decoders LG's player would pick. On the `native` set with 5.1 off, the DTS part checks only
  that the demuxers hand out DTS. The self-test doesn't prove what comes out of the speakers.

#### UR73: stereo, or Dolby Digital 5.1

For the 65UR73006LA on 13.40.90 (webOS 8.4.0, OTA ID `HE_DTV_W23A_AFADATAA`, board `LM21A_DVB`,
issue #166). The UR75, UR80 and UR81 models with that OTA ID get it too, if their three files are the
same. **DTS plays on the 65UR73006LA** in LG's Media Player and in Jellyfin (#166), with a 2.1 soundbar on
optical. **Dolby Digital 5.1** and **Decode TrueHD** are not confirmed on a TV.

- **Turn on** binds our MKV, MP4 and TS readers and registers `payload/c1-lm21u/libgstdtsdec.so`, the
  decoder of the webOS 6 TVs with the LM21U chip. LG's libav and `gstcool.conf` stay as they are.
  The C2's libav would open LG's sound output with six channels of 32-bit PCM, which this chip
  plays as stereo, so the sound would be garbled.
- DTS plays as 16-bit stereo, unless **Dolby Digital 5.1** is picked. It is quieter than Dolby: the mix is about 7.7 dB lower, so that it can't clip.
- Unlike the TS reader, the decoder isn't optional: if the TV can't load it, Turn on refuses.
- **Decode TrueHD** works as on a C2.
- **Dolby Digital 5.1** (Sound screen, experimental, off until picked): the decoder turns the DTS core
  into Dolby Digital 5.1 at 640 kb/s for an optical or ARC receiver, as on a B1. Digital Sound Output
  has to be on **Pass Through**. With Auto or PCM, and on the TV speakers, Bluetooth or any other
  output, DTS is decoded to stereo.
- The switch is the markers `passthrough` and `passthrough-dd` in `installed/dtsc1`. `passthrough`
  alone would send DTS itself, so `passthrough-dd` is written first and removed last, and Turn on and
  the boot script delete a marker that lacks its pair, and `passthrough-core` always.
- While it is on, the boot script and Turn on run the C1's sound output watcher, which writes
  `/run/dtsc1/sound-output`. Switch off, Turn off and Remove stop it. It reads LG's settings only.
- A change of output during a film: away from the receiver, the decoder goes to stereo within about a
  second. Back to the receiver, it stays stereo until the next video.
- **Never offered here:** DTS itself to a receiver, **Send DTS to the receiver** and **5.1 when the
  TV decodes**. On the LM21U chip, DTS packed as PCM was loud noise and plain DTS was silent on
  one of two TVs. This TV has no `libgstlgaudiosink.so`, which the 5.1 switch needs.
- What it did with the last track is in `/run/dtsc1/last-decision`, which **Make the full report** includes.
  The self-test writes it too. LG's player writes it only if it runs as root, which nobody has checked here.
- **An app version older than this profile** can turn it off but not remove it. Press **Remove from TV**
  before you install one.
- **How it was tested:** the app's Turn on, boot script, self-test, Turn off and Remove ran against LG's
  13.40.90 files in an emulator. DTS clips in all four containers then played through LG's own player
  parts to a stand-in for the sound chip, as 16-bit stereo, and as Dolby Digital 5.1 with the switch on. The emulator can't show what the chip,
  the speakers or an optical receiver make of it, or whether the TV is fast enough.

How the evidence was gathered: [firmware evidence](../docs/FIRMWARE-COMPATIBILITY.md) and
[the TS demuxer](../docs/DESIGN-C2-TS-DEMUX.md).

### `cx-armv7-gst114` — demuxer-override

Mirrors the repo-root `install.sh` / `init_dts.sh`. CX-era firmware strips the
DTS pad from the demuxer, so the fix is library-override-centric.

**What has been tested.** Only these turn on directly (`CX_TESTED` in
`service/lib/cx-constants.js`). The GStreamer version has to match too.

| TV | Firmware | Result |
|---|---|---|
| OLED CX | 04.64.00 | DTS, DTS-HD and TrueHD play (OLED55CX6LA in #86, an OLED55CXPTA) |
| OLED BX | 04.64.00 (webOS 5.6.2) | DTS reaches a Sonos Arc over eARC as DTS 5.1, also from DTS-HD MA (OLED55BX6LB, #145). Test files only, no TV speakers yet |
| NanoCell NANO91 | 04.63.25 (webOS 5.6.1) | DTS reaches an Onkyo over eARC and plays on the TV speakers (55NANO916NA, #129) |
| NanoCell NANO79 | 04.64.00 (webOS 5.6.2) | DTS plays with **Let the TV decode it**, and with **DTS** it reaches a Samsung Blu-ray home cinema on ARC (65NANO79VND, #156) |
| LED UN73 | 04.50.56 (webOS 5.5.0) | DTS plays, also after a restart (55UN7300AUD, #159) |
| OLED C1 | 03.53.45 (webOS 6.5.3) | DTS plays (OLED65C17LB #43, #48, OLED65C1PTB #49, OLED77C1PUB, OLED65C14LB) |
| OLED C1 | 03.41.05 (webOS 6.4.0) | DTS plays (OLED55C1RLA, #72) |
| OLED C1 | 03.40.87 (webOS 6.4.0) | DTS, DTS-HD MA, DTS:X and TrueHD reach a Denon (OLED65C11LB, #142) |
| OLED C1 | 03.36.50 (webOS 6.3.3) | DTS plays, decoded by the TV, also through a Samsung soundbar (OLED65C1AUB, #178) |
| OLED G1 | 03.53.45 (webOS 6.5.3) | DTS plays with **Let the TV decode it**, and with **DTS** picked over eARC to a Samsung HW-Q900A (OLED55G13LA, #158). The tester went by the sound, the soundbar's display wasn't checked |
| OLED A1 | webOS 6.5.3, firmware number not reported | DTS plays on the TV speakers (OLED48A16LA, discussion #50) |

Every other webOS 5 or 6 TV is refused until the two presses of **Turn on and try it**, LCD sets
with the same GStreamer included. The choice is kept in `installed/dtsc1/opted-in` until **Remove from TV**.
A TV where 2.113 or older turned DTS on counts as opted in.

- **Files:** everything is in `installed/` in the app's folder: `cx/` (plugins, boot script),
  `dtsc1/` (settings), `dts25/4.4/` (DTS-HD) and `log/`. The compiled decoders find it through the
  link `/run/dts25/home`, which the boot script makes. Removing the app removes all of it. Only the boot
  hook link is left. It points nowhere, so after a restart the TV is stock.
- **The links of a removed app:** the CX, C1, C2 and MKV scripts start a loop that looks every
  60 seconds. When `installed/` has been gone for two looks and no install is running, it removes
  our boot hook links and the DTS:X env link, and ends. It touches no mount, so a player that is
  running goes on. A TV with only the DTS:X switch on has no boot script, so that link stays.
  Tested on a computer only, no TV has run this loop yet.
- **Enable:** stage the rebuilt LG `.so` set → `installed/cx/gst/`;
  bake the GStreamer registry path from the exec session into `env.conf`; write
  `init_dts.sh`; make the boot hook `/var/lib/webosbrew/init.d/restore_dts` a link to it;
  apply now. All of it is staged beside the live files and swapped in at the end, so a failed copy
  changes nothing. If no plugin could be bound, it goes back to stock.
- **From 2.113 or older:** an app update alone changes nothing. Enable, which then runs
  [by itself](#after-an-app-update), or any switch moves the settings from `/var/lib/webosbrew/{dtsenabler/cx,dtsc1,dts25/4.4}`
  and then deletes those folders. The root installer's `dts_restore` folder is left alone. Apply and
  Turn off also move the DTS:X hook out of `/var/lib/webosbrew/dts25`, on a C2, G2 or CS too.
- **At boot** the script bind-mounts (read-only) the demuxer/libav libs over
  `/usr/lib/gstreamer-1.0/`, refreshes the registry, and bumps `avdec_dca`
  `0→290` with a `[downmix]` section in `gstcool.conf`. A refresh after boot first takes our
  registry binds off LG's path (DTS-HD's too, which `init_4.4.sh` binds again) and deletes the
  `/tmp` copy. LG's `GST_REGISTRY_UPDATE=no` would otherwise keep the old registry until the
  next restart.
- **Disable:** remove the boot hook, best-effort unmount all overrides +
  gstcool + every registry bind of ours. LG's own files were never modified.
- **DTS-HD** (experimental): on kernel `4.4.84-219.jcl4tvmr.6` the Sound screen offers the C1's
  DTS-HD route (`setHd44Passthrough`, `restore/init_4.4.sh`). Its Full-rate switch loads the
  CX's own `earc_route-4.4-cx.ko`: one CX plays DTS-HD 96/24 and TrueHD Atmos with it.
  Switching between DTS-HD and AC-3 tracks works there since app 2.113.1.
  Details: [Switches](#switches).
- **Blu-ray style Dolby Digital Plus in an MKV** (C1/G1): `payload/c1/libgstmatroska.so` names such
  a track Dolby Digital Plus, so the receiver doesn't get plain Dolby Digital
  (`restore/src/matroska-ddp-core.h`). It works on a C1 with a Denon (#151). The CX's reader doesn't have it.
- **DTS to a receiver on a Realtek TV** (experimental, works over eARC on a NANO91 with an Onkyo, #129, and a BX with a Sonos Arc, #145): offered where the sound
  card is `Mars`, both of LG's gain controls look as expected and the TV loads
  `payload/cx-dts/libgstdtsdec.so`. LG's audio service sets a gain on the decoder input and on the ARC
  output for each film, which turns the bitstream into loud noise. So the boot script's watcher holds
  both at 0 dB while DTS goes out and puts LG's values back after it, and the decoder sends silence
  until they have held for a second. ARC and eARC only. If they can't be held, the TV decodes DTS.
  The decoder tells the watcher that DTS starts. With a film from USB that word doesn't arrive on
  that TV, and nobody knows why. So the watcher also looks once a second for a player that has
  the decoder loaded. The noise can then be heard for about a second at the start. The tester played
  two films from USB with a skip and a pause. They also heard noise once with **Let the TV decode it** picked.
- **Decode TrueHD** (experimental) stages `payload/cx-truehd/libgsttruehddec.so`, a GStreamer
  1.14.4 build of the C1's decoder, only after the TV's own GStreamer loads it. A CX tester's Denon showed PCM 2.0 with it (#86), and TrueHD plays on an OLED55CXPTA (04.64.00).
  Once it is registered, Check it works offers the TrueHD sample and nothing else.
  The [C2/G2/CS profile](#webos22-o22-gst118-c2-g2-and-cs-opt-in) uses the same file.
- **DTS as Dolby Digital Plus 5.1** (experimental) stages `payload/cx-eac3/libgstdtseac3.so`, only
  on a Realtek webOS 5 TV (the check of the DTS passthrough there) and after the TV's own GStreamer loads it. Its `dtseac3parse` decodes DTS and encodes E-AC-3 5.1 at
  960 kbit/s, or 2.0 at 448 kbit/s for a mono or stereo track. It is registered as a parser, which GStreamer tries before any decoder, so LG's own
  Dolby decoder takes over from there and no rank in `gstcool.conf` is needed. DTS or
  DTS-HD to the receiver takes its place: the boot script leaves the plugin out of the registry
  while the Realtek `dtsdec` passes DTS through, and `init_4.4.sh` out of its own. This build has
  run on one OLED55BX6LB (firmware 04.64.00) with test clips, and an earlier one with a film.
- **Uninstall:** disable, then delete our folders in `installed/` and the old ones under
  `/var/lib/webosbrew`.

### Smoother MKV films (TVs that keep LG's own reader)

LG's `matroskademux` sends a GAP event for each silent track on nearly every sound block, so
films with many subtitle or sound tracks stutter. TVs that get the app's own reader have the
fix. **Smoother MKV films with many tracks** under **More settings**, off by default, is for the
others: the `native-dts`, `native-dts-gated`, B2, B3, W23O and unknown profiles.
**Tested in an emulator (QEMU) only, on no TV.**

- **What it does.** It copies the TV's own `libgstmatroska.so`, writes the few changed bytes from
  `service/lib/mkv-readers.json`, and binds the copy over LG's. The repository never holds LG's
  file. Only a file whose SHA-256 is in the table is patched. Any other greys the switch and asks
  for a report. `restore/patch-lg-mkv-gaps.py` has the code those bytes are. The table has the
  readers of:

  | TV | Firmware |
  |---|---|
  | B2 | 03.33.86 (webOS 22), 23.25.55 (webOS 24) |
  | C3, G3 | 13.40.76 (webOS 23), 23.25.55 (webOS 24) |
  | B3 | 03.31.82 (webOS 23) |
  | C4, G4 | 23.23.30 (webOS 24) |

  In QEMU, LG's file and the patched copy gave the same tracks, buffers, events and seeks over
  seven films, apart from far fewer GAP events (626,397 against 1,261 on a film with five tracks,
  1,552 against 429 with eleven).
- **Files.** `installed/mkv/` in the app's folder. The hook
  `/var/lib/webosbrew/init.d/restore_dts_mkv` links into it, so it does nothing once the app is
  removed. The copy keeps LG's size, mode and time, so GStreamer's registry stays valid.
- **At boot** it binds only if LG's file still has the known hash and the copy the expected one:
  after a firmware update or a half-written copy the TV is stock.
- **Off** and **Remove from TV** unmount it and delete both. If an update moves the TV to a
  profile with the app's own reader, its Enable, Disable and Uninstall remove them first.
- The C2 family's diagnostic profile isn't offered it.

### Dolby Vision in MKV films (webOS 22 to 24)

LG's `matroskademux` on webOS 22, 23 and 24 knows no Dolby Vision, so profile 7 and 8.1 MKV films play
as HDR10. **Dolby Vision in MKV films** under **More settings**, off by default, is for OLED C2, G2
and CS (with DTS on), C3, G3, C4 and G4 before webOS 25, and other TVs of those years with LG's own video decoder.
**Full Dolby Vision (FEL)** can go on top of it and adds the second layer of profile 7 films.
**Not tested on a TV yet.** What was tested is LG's own player (`playbin3`, `decodebin3`, LG's decoder
element) of five firmwares in an emulator, and the program of LG's video decoder on a computer.

- **What it does.** It puts two plugins in front of LG's in the plugin list that LG's player reads: the C1's
  MKV reader (`payload/c1/libgstmatroska.so`) and `payload/dv-118/libgstdovifel.so`, which takes
  profile 7. Without the second layer it removes that layer and rewrites the metadata, as on a C1. No
  file of LG's changes: the list is a bind over LG's, and a restart without our boot hook gives
  LG's back. MP4, TS and M2TS films play as before.
- **Where it is offered.** GStreamer 1.18, LG's `libgstlxvideodec.so` and `librpu_m.so`, and a TV whose
  LG setting `tv.config.supportDolbyHDRContents` isn't `false`. It goes by what is there, not by the firmware
  number. With a `librpu_m.so` from the list in `service/lib/dv-mkv.js` LG's library rewrites the
  metadata. With any other (a 75UR91 on webOS 24) the plugin does it itself
  (`restore/src/dovi-rpu-p81.h`).
- **FEL** needs to know LG's video decoder, by the SHA-256 of `/lib/firmware/vdec.bin`. Any other greys the
  switch out and asks for a report:

  | TV | Firmware | What the plugin is told |
  |---|---|---|
  | C2, G2, CS | 04.40.93 (webOS 22) | `3`, or `2` with the driver's `vdec_lite_model` on |
  | C2, G2, CS | 13.30.85 (webOS 23) | `3` |
  | C3, G3 | 13.40.76 (webOS 23) | `3` |
  | C2, C3, G3, C4 | 23.25.55 and 23.23.30 (webOS 24) | `3` |
  | G4 | 23.23.30 (webOS 24) | `n`, the new decoder |

  The boot script writes it to `/run/dts25/fel`, and `restore/src/compat-fel-118.h` explains it. On the G4 one
  film stood still on the computer with 8 picture buffers and played with the two more that the plugin asks
  LG's decoder for. Whether the G4's webOS 24 takes that request isn't known.
- **On a C2, G2 or CS** the plugins go into the list the C2 profile builds anyway. If it can't be built with them, it is built
  without them, and DTS goes on. **On the other TVs** the switch makes a list of its own from
  LG's, with the boot hook `/var/lib/webosbrew/init.d/restore_dts_dv`. Every one of LG's plugins has to be in
  it, and the new elements have to load. Otherwise, or if something else has replaced LG's list, LG's stays.
- **DTS and TrueHD.** The reader hands them on as LG's does: the same track names, and the same decoded sound in the
  emulator with the switch on and off. It always names DTS tracks as DTS, which LG's reader does only when
  LG's player asks for it.
- **Files.** The switches are `installed/dv/mkv` and `installed/dv/fel`. The plugins run from a copy in `/run/dts25/dv`, so a film
  goes on when the app is removed. `/run/dts25/fel.log` says for each film what it got.
- **Smoother MKV films** does nothing while this is on. The C1's reader has that fix.

To test it: turn on **Dolby Vision in MKV films**, play a profile 7 MKV, skip a few times, and look for the
Dolby Vision badge and normal colours. Then the same with **Full Dolby Vision (FEL)**, and send a report
after each. Undo: the switch off, or a restart after removing the app.

### Fix slow Wi-Fi

On a C5 the Wi-Fi sometimes falls to 13 to 18 KB/s, on a good signal, and stays there until it
reconnects. The cause isn't known. The switch under **More settings**, off by default, looks for
that and reconnects. It's offered on every profile while the TV's internet goes through Wi-Fi.
**It runs on a C5, but the Wi-Fi hasn't been slow there since, so it hasn't had to reconnect yet.**
A reconnect by hand there took 4 seconds, and a 4K film from the internet played on. A check gets
600 to 1350 KB/s while such a film plays, so the film doesn't set it off.

- **What it does.** The boot script measures 40 seconds after the start and then every 10 minutes
  while the TV is on, and once when the switch is turned on. It downloads the first 300 KB of a
  fixed file of this repository from GitHub, for 8 seconds at most. Three results in a row below
  100 KB/s, and it runs `wpa_cli disconnect` and `reconnect`. The network is gone for about
  4 seconds. If two reconnects in a row don't help, it stops until the next start, so a slow
  internet line can't keep dropping the network. No answer from GitHub counts as unknown, not
  as slow.
- **Files.** `installed/wifi/` in the app's folder: the boot script, `log` with the last 40
  results (`fine`, `fixed`, `slow`, `lost` or `none`, the time, KB/s before and after), and `stat`
  with the counters of a MediaTek Wi-Fi chip just before the last reconnect. The switch shows the
  last result, and the full report has the last eight and the counters. The hook
  `/var/lib/webosbrew/init.d/restore_dts_wifi` links into it. Remove the app, and a loop removes
  the hook, as for the other hooks.
- **Turn off** leaves it on, since it has nothing to do with DTS. The switch itself and **Remove
  from TV** delete it.

## Features and opt-ins (webOS 25)

### Make-up gain & DRC control

DTS and TrueHD decode quieter than LG's native AAC/AC-3/Atmos, and neither
applies any dynamic range compression by default the way LG's own Dolby/DTS
decoders do — see
[`../docs/WEBOS25-DTS.md#loudness--make-up-gain`](../docs/WEBOS25-DTS.md#loudness--make-up-gain)
(mechanism) and its "Dynamic range compression (DRC) + dialogue boost"
subsection (the DRC model + the LG evidence behind it). The **Volume** screen
(webOS 25 only) has these controls for **DTS** and **TrueHD**, each codec with its own
config file:

- **Louder by**: make-up gain in dB, `[-20, +20]` in steps of `0.5`.
- **Compression**: **Off**, **Light**, **Medium** or **Night**. The service maps the name to
  the `drc`, `drc_boost` and `drc_cut` keys.
- **Dialogue boost**: centre channel in dB, `[-10, +10]` in steps of `0.5`.

The first Enable writes a starting config of +5 dB, Medium and no dialogue boost when there
is none yet. Existing settings are never overwritten.

- Changes save on their own. The app calls `setMakeupGain`, which clamps the numbers, checks
  the preset name against a fixed list, and writes both `gain.conf` files with a temporary
  file and `mv`, so a decoder never reads a half-written one.
- The screen reads the saved values back with `getMakeupGain`. Both methods are in
  `service/lib/methods-gain.js`, the screen's code is in `js/audio.js`.
- New values apply from the next video. No restart is needed.
- The config format, preset table and by-ear tuning steps are in
  [`../restore/TUNING-RUNBOOK.md`](../restore/TUNING-RUNBOOK.md).

#### A/B compare (hear the DRC on the same clip)

One press on **Render A/B** renders the DTS test clip **twice** on the TV and reports a
measured difference, so you don't have to trust your ears alone. It is at the bottom of the
**Volume** screen, under **Dialogue and compression**.

- **Render A/B** (`doAbRender()`, `js/audio.js`) calls the service's
  `abPreview` (`service/lib/methods-gain.js`). It takes **no parameters** —
  variant **B** is read from the on-disk `gain.conf`, never from the caller —
  and produces:
  - **A** — `drc-mode=off drc-boost=100 drc-cut=100 makeup-gain-db=0.0
    center-boost-db=0.0` (the fully inert path);
  - **B** — the same clip with the user's **saved** gain / preset / dialogue
    boost.
- **`gain.conf` is never touched.** Both variants are expressed as `dtsdec`
  **GObject properties** on the `gst-launch` command line (`w25AbProps()`,
  `service/lib/ab-preview.js`), which override the config file for that one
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
  own install directory, beside the test clips. The **More test clips**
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
  is ever refused the screen falls back to **numbers only** — the measured delta is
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
- **DTS only.** The clip is DTS, so this exercises the DTS decoder
  path, not TrueHD.

### Show DTS tracks in apps (separate opt-in, webOS 25 only)

Some apps hide DTS tracks before they reach the decoder: Stremio and Kodi 22 both decide
from `tv.model.edidType`, a configd value that reads `TrueHD` on a C5. The switch flips it
to `TrueHD+dts`, or to `ac3+dts` on sets that report `ac3`. Turn on / Turn off write a
marker file and then run the boot script with `W25_APPDTS=on|off`, which sets the value
live through configd's `setConfigs` and, on TVs whose factory value has no `dts`, hooks
the HDMI EDID by restarting `eim` once; the inputs then get an eARC receiver's sound list
back. Stremio sees it right away, Plex after a TV restart. configd saves it, and Off, Remove
and the boot script's watcher take it out again.
Kept out of Enable because the same value feeds the TV's eARC EDID.
Full mechanism, measurements and dead ends: `../README.md` § "Show DTS tracks in apps".

### DTS:X to an eARC receiver (separate opt-in, any profile)

For a receiver that plays DTS:X but lists DTS-HD without it, like an LG SN8Y. Turn on
copies `payload/webos25/libearcdtsx.so` to `/run/dts25/home/dts25/`, links
`/var/systemd/system/env/arccontroller.env` to a file next to it and restarts `arccontroller`, which then
lists DTS:X for the receiver and stops mixing it. It refuses when that env file is
someone else's, and takes it back out when arccontroller does not load the library.
Turn off and Uninstall remove it again. The app calls it **DTS:X to the receiver** and shows it wherever arccontroller reads that
env file. Details: `../README.md` § "DTS:X to an eARC receiver".

**Dolby Atmos for HDMI devices** sits under it and is greyed out until the DTS:X hook is
loaded. It calls `setEarcMat`, which writes or removes `/run/dts25/home/dts25/earc-mat`
and restarts arccontroller, so the hook also sets the MAT bit on the receiver's TrueHD
entry. An Xbox or PS5 on an HDMI input then offers Dolby Atmos on Pass Through. Turning
DTS:X off removes the file. Issue #104.

### DTS from HDMI devices (separate opt-in, webOS 25 only)

For a receiver on optical or ARC without eARC: the TV's HDMI inputs offer basic DTS and the
receiver gets it. The switch turns on **Show DTS tracks in apps** first (`setAppDts`), because LG's
HDMI service plays DTS only while `edidType` has it. It then calls `setHdmiDts`, which writes `hdmi-dts`, turns on the HDMI
EDID hook that Turn on or Apply installed, and loads `earc_route`, also while DTS-HD is off. Turning
the hook on or off restarts `eim`, after which the inputs get an eARC receiver's sound list back. It is hidden on a TV whose factory
`edidType` has `dts`, greyed out until DTS or DTS-HD is picked on **Sound**, and takes a second
press on a kernel nobody has tested. Turning passthrough off, Turn off and Remove turn it off.
Details and status: `../README.md` § "DTS from HDMI devices".
A C1 or G1 has a switch with the same name that works another way: see
[**DTS from HDMI devices** on a C1](#dts-from-hdmi-devices-on-a-c1-or-g1-opt-in).

### DTS from HDMI devices on a C1 or G1 (opt-in)

An experimental switch under **More settings**. A player on one HDMI input, picked with the four
buttons under the switch, can then send DTS, DTS-HD MA and DTS:X to an eARC receiver on Pass Through.
It works on one C1 (03.53.45, HDMI 1, #143) with a soundbar whose firmware its owner changed: DTS, DTS-HD MA
and TrueHD Atmos arrive in the right format, also after pauses, a switch to HDMI 2 and back, and a TV
restart. All four inputs still open. DTS from HDMI 2 to 4, other receivers and a G1 were not tried
([status](../kmod/README.md#kernel-44-webos-6)).

It needs DTS on, **DTS-HD** picked on **Sound** (that loads the module), an eARC receiver as the sound
output and the kernel of firmware 03.53.45. It needs nothing of Full-rate DTS-HD. Otherwise it is greyed out
with the reason. The app sees optical and the TV speakers, but not whether HDMI ARC is eARC. On optical,
**DTS** on **Sound** still sends what the TV itself plays. A CX and the TVs with the LM21U chip (B1, QNED91)
don't have the switch.

LG leaves the receiver's DTS formats out of what it tells the app on webOS 6, so the app can't see whether
the receiver plays DTS. With one that doesn't, leave this off: the players would send it DTS anyway.

`setHdmiDts` with an `input` from 1 to 4 runs `init_4.4.sh` with `HD44=hdmi`, which:

1. refuses while a video plays in LG's player
2. writes the input to `4.4/hdmi-dts`
3. writes it to the module's parameter `hdmi`
4. writes the drop-in `/run/systemd/system/eim.service.d/dtsenabler.conf`, which preloads
   `4.4/libedidhdmi.so` into LG's `eim`, the service that tells the HDMI devices what the TV takes
5. restarts `eim` (systemd restarts `arccontroller` with it) and then `extinput-integration`, which
   gives the new `eim` the receiver's list

If the module refuses the input, or `eim` doesn't stay up with the library, all of it is taken back and the
app says so. Another input goes through the same steps. The same input again restarts nothing.

At each boot `init_4.4.sh` does steps 3 to 5 once LG's boot is over and no film plays. The drop-in is in
`/run`, so after a restart `eim` is LG's own until then. If the TV went down during steps 4 and 5, the next
boot turns the switch off instead. Off, **Let the TV decode it**, **DTS**, Turn off and Remove set `hdmi`
to 0, delete the drop-in and the choice, and restart the services if they had the library. While the
module of an older app version is loaded, the choice waits for a TV restart.

The full report has it in the lines that start with `c1_hdmi_dts_`.

**Prevent short dropouts**, under it, is a switch of its own and off by default. LG's HDMI receiver can take
sound samples for the start of another format, and the TV then goes silent for 0.75 seconds. `setHdmiHold`
writes the choice to `4.4/hdmi-hold` and 150 to the module's parameter `hdmi_hold_ms`, and the module ignores
such changes on the picked input ([how](../kmod/README.md#kernel-44-webos-6)). It restarts nothing. It is off by
default because a change straight from one format to another, with no PCM in between, comes 0.15 seconds later.
DTS or Dolby marked as PCM is left to LG. On a C1 (03.53.45), test clips played by Kodi did the same with the switch
off and on: AC-3 reached the receiver as AC-3, and DTS as PCM, which is noise. `init_4.4.sh` sets it
again at each boot. The choice goes away with **Let the TV decode it**, **DTS**, Turn off and Remove.

### DTS-HD passthrough's kernel module

DTS-HD to a receiver needs the `earc_route` kernel module (see `../kmod/README.md`): it forces
LG's eARC bypass for the app's renderer, which LG otherwise mixes. The boot hook and
turning DTS-HD on load it; turning DTS-HD or passthrough off, Disable, Uninstall,
stand-down and self-heal unload it. **DTS from HDMI devices** needs it too and keeps it loaded
while DTS-HD is off.

- **Where it runs.** Kernels `5.4.268-329.ptl4tv.5` and `.2` (`earc_route-5.4.ko`) and
  `6.12.44-352` (`earc_route-6.12.ko`). `.5` and `6.12.44-352` load it directly. Any other
  kernel the module fits takes a second press. DTS-HD is refused while
  lg-dts-core or Glasshouse DTS forwarding is enabled. Elsewhere passthrough sends the
  DTS core.
- **Files.** Enable and `install.sh` stage both modules and `earc-route-load.sh` into
  `/run/dts25/home/dts25/hdmi/`. The systemd unit `dts25-earc.service` loads the module,
  with the loader's output in `/run/dts25/hdmi-watch.out`. The loader's exit code 20 means the
  module would not unload, which the app reports as "restart the TV".

## Reference

### The test clips

The four clips of **Check it works** and the A/B compare aren't in the `.ipk`, where they took
23 of 41 MB. The TV downloads each one the first time something needs it.

- **Where from:** the GitHub pre-release `test-clips-1`. The originals are in
  [`../restore/testfiles/`](../restore/testfiles/README.md). How to change one:
  [RELEASING.md](../../RELEASING.md#the-test-clips).
- **When:** the automatic check, which runs when **Check it works** opens on webOS 25 or a C2, gets
  the MP4 clip, and the TrueHD one on a TV that plays it (3 MB). **Run self-test** also gets the TS
  and M2TS clips (10 MB each) where the TV can test them. A **Play** button and **Render A/B** get
  their own clip. Nothing is downloaded before that.
- **How:** `needClips()` in `js/screens.js` calls the service's `getClip`
  (`service/lib/methods-clips.js`), which starts `service/get-clip.js` as root on the TV's own
  Node. It only asks GitHub's hosts, over https. A clip gets its name in `payload/testfiles/` once
  its size and SHA-256 match the table in `service/lib/clips.js`. It gives up after 20 seconds
  without data, or 3 minutes in all, and the screen says why.
- **Without the internet** the screen says that the TV needs it once for this. `test` leaves out a
  clip that isn't there, so it counts neither as a pass nor as a failure.

### Diagnostic log

`detect`, `status`, and every `enable`/`disable`/`uninstall` attempt append to
**`installed/log/dtsenabler.log`** in the app's folder — profile, verdict, `canForce`,
the refusal reason, the identity values (`PRODUCT_ID`, `HARDWARE_ID`, firmware,
webOS, GStreamer, loader, float ABI), `C2_GATE_FAIL`, and the measured stock
plugin hashes. Action entries add the outcome plus the builder's raw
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

The TV picks these files up on its own. The exception is webOS 11, which also wants the
Homebrew Channel's own group in the app's client permissions, and drops it at every app
install or update. The boot script adds it back (`w25_hb_permission` in
`../restore/init_dts25.sh`). A TV that shows "Denied method call" needs it added once by hand:
see [Troubleshooting](../../README.md#troubleshooting).

#### Rules for the service

- **Everything handed to the exec service runs as root.**
- This app takes **no caller-controlled shell text**. Paths, filenames, ranks,
  and commands are author constants. `enable` accepts only a strict boolean
  `force`; audio settings accept bounded numbers and fixed preset names that are
  validated before fixed shell builders are selected.
- The **detected profile** is the only value that steers behaviour, and it is
  matched against a fixed list of profiles before any mechanism runs. Diagnostic and unrecognised profiles are
  **refused**, never interpolated.
- Generated init scripts are written via `base64 -d` heredocs, so no content
  survives the write as shell syntax.
- The detection probe is strictly **read-only** — it inspects, it never mounts,
  copies, or modifies anything.

### Repository layout

```
webos25/app/
├── appinfo.json              # app metadata (id io.github.josippapez.dtsenabler)
├── icon.svg, icon.png        # launcher icon (the PNG is made from the SVG)
├── index.html                # every screen
├── css/style.css             # TV-remote styling + focus ring
├── js/                       # plain scripts sharing globals, loaded in index.html order.
│                             #   view.js decides what each TV shows, app.js starts it all
│                             #   whats-new.js is the text of What's new, one entry per release
├── service/
│   ├── service.js            # entry point: requires lib/ (Luna methods register on load)
│   ├── report-server.js      # serves the full report to a phone for 10 minutes
│   ├── get-clip.js           # downloads one test clip, started as root by getClip
│   ├── lib/                  # one CommonJS module per area (detect, shell builders, Luna methods, ...)
│   ├── test/                 # node tests for the service and the screens
│   └── package.json, services.json, *.role.json, *.api.json, *.perm.json
├── payload/                  # what goes on the TV. The .so and .ko files are git-ignored and
│                             #   copied from ../restore and ../../gst at packaging time
├── licenses/                 # NOTICE.md and the licence texts, shipped in the .ipk
├── .gitignore
└── README.md
```

## Build and install

### Build / package

The release workflow builds the `.ipk`. To package one locally, follow
[Package the `.ipk` locally](../../RELEASING.md#package-the-ipk-locally-optional--debugging).

A package with only some payloads works: the service refuses to enable on a profile whose
payload is missing and logs a warning to `/tmp/dtsenabler.log`.

### Install

**From the Homebrew Channel:** see the [quick start](../../README.md#quick-start).

**Sideload (development), TV in dev mode + rooted:**

```sh
ares-setup-device
ares-install ./io.github.josippapez.dtsenabler_*_all.ipk   # glob matches whatever version was packaged
ares-launch io.github.josippapez.dtsenabler
```

The Homebrew Channel must be installed on the TV — the app calls its exec
service for all root work.

**Test versions:** builds with a change that somebody still has to try. **More settings**,
**This TV**, **Test versions** lists the ones for your TV and installs the one you pick through the
Homebrew Channel, like an update, so it is [finished by itself](#after-an-app-update) too. The list
comes from this repo's GitHub pre-releases, shows only builds newer than the installed version, and
the service installs nothing that isn't in it. To go back, press **Turn off**, remove the app and
install it again from the Homebrew Channel. How a build gets on the list:
[`test-build`](../../.claude/skills/test-build/SKILL.md).

## Status and switches

### Status

| Profile | TVs | What it does | Tested |
|---|---|---|---|
| `webos25-armel-gst124` | webOS 25 and 26 | Adds DTS and TrueHD decoders and demuxers | Yes, on every set in the [tested list](../README.md#compatibility-gate-reversibility-and-self-heal). Any other needs **Turn on and try it** |
| `webos22-o22-gst118` | OLED C2, G2 and CS before webOS 25, 75UR91006LA, UR73 (webOS 23) | Legacy decoder and demuxers, or demuxers only where LG's decoder is present. A UR73 gets the LM21U `dtsdec` and the demuxers. Experimental: Decode TrueHD, 5.1 when the TV decodes, Send DTS to the receiver (webOS 23), DTS as Dolby Digital 5.1 (UR73), [Dolby Vision in MKV films](#dolby-vision-in-mkv-films-webos-22-to-24) and FEL | Three CS sets and a C2 (webOS 23) play DTS. No G2 yet. DTS to a receiver works on one CS. DTS plays in stereo on a UR73 (#166). No TV has run the other experimental parts ([details](#webos22-o22-gst118-c2-g2-and-cs-opt-in)) |
| `cx-armv7-gst114` | OLED CX, BX, NanoCell (webOS 5) | Rebuilt LG demuxers and decoder. Experimental: DTS-HD to a receiver, Full-rate DTS-HD, Decode TrueHD, DTS as Dolby Digital Plus 5.1 (one BX, test clips and one film), Smoother films over HTTPS on 04.64.00 | DTS as in upstream `dts_restore` 2.0. The experimental parts ran on a CX with a Denon (#86). Decode TrueHD works on two CX TVs. Smoother films over HTTPS stopped the stutter on one CX |
| `webos6-armel-gst116` | OLED A1, C1, G1 (webOS 6) | The CX files plus a GStreamer 1.16 `dtsdec` from `payload/c1/`, which can also pass DTS to a receiver. TVs with the LM21U chip (B1, QNED91) get the one from `payload/c1-lm21u/`, with Dolby Digital 5.1 as a second choice. Experimental: DTS-HD to eARC (`payload/4.4`), Full-rate DTS-HD, Decode TrueHD, and on 03.53.45 Full Dolby Vision (FEL), Smoother films over HTTPS and DTS from HDMI devices | DTS on a C1 and an A1. DTS-HD on C1s with a Denon: DTS-HD HI RES, and DTS-HD MSTR with Full-rate on. A Pioneer behind an eARC extractor shows DTS-HD Master Audio, TrueHD and Atmos with Full-rate on. A G1 (OLED55G13LA, 03.53.45) with a Samsung Q900A shows DTS:X and TrueHD Atmos with it on (#143). No TV has run Decode TrueHD. DTS from HDMI devices works on one C1 (#143). FEL: one C1 (OLED65C14LB) played about 5 minutes of a film with a test build, in a web app with direct play, and a second C1 played 30 minutes with 2.120.1. Smoother films over HTTPS works on the same C1. The LM21U `dtsdec` plays DTS as Dolby Digital 5.1 on a B1 and a QNED91 |
| `native-dts` | C3, G3, M3, C4, G4, M4, T4 before webOS 25 | No DTS: LG's own decoder is there, and the app says so. The [MKV reader switch](#smoother-mkv-films-tvs-that-keep-lgs-own-reader), and [Dolby Vision in MKV films](#dolby-vision-in-mkv-films-webos-22-to-24) and FEL | DTS needs none. The switches in an emulator only |
| `webos22-w22h-diagnostic`, `webos23-w23h-diagnostic` | B2 and B3 before webOS 25 | DTS refused, can't be forced. The MKV reader switch, if it knows the TV's reader | No |
| anything else | | DTS refused. The MKV reader switch, if it knows the TV's reader | No |

DTS decodes to **S32LE, up to 7.1** (DTS-HD MA lossless included), and TrueHD to **S32LE** —
LG's sink accepts only integer PCM. After the sink, the TV folds it into
its own speakers and sends a receiver a stereo copy, unless **5.1 when the TV decodes**
is on. Sending DTS to a receiver is an opt-in on webOS 25 and on a C2, G2 or CS with webOS 23 (see the
switches below and [`../README.md`](../README.md#send-dts-to-a-receiver-passthrough-opt-in)).
See `../docs/MULTI-MODEL.md` for the full gap list.

### Switches

Labels as in `index.html`. `js/view.js` decides what each TV shows, and
`service/test/view.test.js` runs it against the statuses in `service/test/fixtures/`.
The boot-script side is `restore/init_dts25.sh`.

- **Show DTS tracks in apps** (experimental): sets `tv.model.edidType` to a value with
  `dts`, so Stremio and Plex offer DTS tracks. Plex needs a TV restart first. Leave it off for
  [Kodi](../../README.md#dts-in-kodi). It does not change what the HDMI inputs offer.
  Off puts the factory value back. Greyed out while DTS is off, and on a TV whose `edidType`
  is not `TrueHD` or `ac3`, the two forms `restore/init_dts25.sh` can extend.
- **Full-frame Dolby Vision** (experimental): a switch on webOS 25, shown where the Dolby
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
- **Full Dolby Vision (FEL)** (experimental): a switch on webOS 25, shown where the Dolby
  Vision parser runs and while it is on. It calls `setDvFel`, which writes `on` or `off` to
  `dts25/dv-fel` and runs the boot script: that registers `libgstdovifel.so` from
  `/run/dts25/home/fel25/`, or takes it out again. `/run/dts25/fel` marks it live. Any
  failure with it in the registry scan is retried without it, so sound never depends on it.
  LG's waiting player is retired after a change, so it counts from the next video.
  On a TV with the new video decoder (webOS 26, G4, G5) the plugin asks LG's decoder for two more
  picture buffers before a film starts and gives them back after it.
  With the switch on, the MP4 reader joins the two tracks of a dual-track profile 7
  video before the FEL parser sees it. See
  [Dolby Vision profile 7](../README.md#dolby-vision-profile-7-mkv-mp4-and-m2ts).
  On a C1, A1 or G1 the same switch writes `installed/dtsc1/dv-fel` and stages
  `payload/c1/libgstdovifel.so` in `installed/cx/fel/`. The boot script
  (`cxInitScriptBody` in `service/lib/cx-shell.js`, and `init_dts.sh` for the root installer) uses it
  only beside the profile 7 parser and with the `vdec.bin` of firmware 03.53.45, and retries the
  registry scan without it. It writes the number of picture buffers LG's decoder adds into
  `/run/dts25/fel`, 4 with the driver's `vdec_lite_model` at N and otherwise 2, and the plugin
  reads it there. `init_4.4.sh` keeps the plugin in its own registry while that file exists. The switch is
  shown while DTS is on, and greyed out with the reason where it can't work.
  On webOS 22 to 24 it needs **Dolby Vision in MKV films** on, and `setDvFel` only writes what the
  video decoder is to `/run/dts25/fel`.
- **Dolby Vision in MKV films** (experimental, webOS 22 to 24, `setDvMkv`): see
  [above](#dolby-vision-in-mkv-films-webos-22-to-24).
- **DTS as Dolby Digital Plus 5.1** (experimental): a switch on a Realtek webOS 5 TV, shown while DTS is on and
  where the TV loads the converter. It calls `setDtsEac3`, which writes `installed/dtsc1/eac3` and
  stages the converter in `installed/cx/eac3/`. The boot script adds that folder to the registry
  scan. Greyed out while DTS or DTS-HD goes to the receiver.
- **Smoother films over HTTPS** (experimental): a switch on a C1, A1, G1 or CX, shown while DTS is on.
  LG's player decrypts https with `libnettle.so.4`, which does AES-GCM in software there. The switch
  calls `setHttpsFast`, which writes `installed/dtsc1/https` and stages `payload/c1/libnettle-fast.so`
  and `payload/c1/libgstsoup.so` in `installed/cx/https/`. The boot script copies them to
  `/run/dts25/https/` and puts that folder first in the plugin path. Our `libgstsoup.so` loads the
  faster library and then hands out LG's own http plugin, so only the player gets it and no LG file
  is replaced. `/run/dts25/https-on` marks it live and `/run/dts25/https.log` says what happened.
  `init_4.4.sh` keeps it in its own registry while it is live. If http is missing after the registry
  scan, the scan runs again without it. It needs LG's `libnettle.so.4` of firmware 03.53.45, or of
  04.64.00 on a CX, and is greyed out with the reason on another one or where something else is mounted over that library.
- **TrueHD on LG's own route (experimental)**: a switch on webOS 25, shown while DTS-HD and
  TrueHD is on and while it is on. It calls `setTruehdNative`, which writes or removes the
  `truehd-native-es` flag. truehdmat reads it when TrueHD starts: with it, TrueHD takes the
  native ES route on any LG sink build, so LG gets the Atmos field and the TV can show its
  notification. DTS keeps its route. From the next video; with it off nothing changes.
  Turning DTS-HD off clears it, as it does My receiver plays DTS-HD anyway. Right after an
  app update the staged decoder is still the old one, which ignores the flag, so until Apply
  the switch says it starts after Apply. Issue #101.
- **Dolby Atmos in TrueHD (experimental)**: a switch on webOS 25, shown where the status finds a
  build of LG's Dolby decoder that `adecswitch` knows (`THD_ATMOS_KNOWN`, the library's build id),
  and while it is on. It calls `setTruehdAtmos`, which writes or removes the `truehd-atmos` flag and
  starts the sound-output watcher, or stops it when nothing else needs it. On the TV speakers (alone,
  with optical or with a soundbar), and on ARC or eARC with Digital Sound Output on Auto, `adecswitch` then gives
  TrueHD to LG's decoder. The card says "Not tested on this TV
  yet" everywhere but on a C5 with webOS 25, a G5 with webOS 26, a C6 and a G6
  ([how it works](../README.md#dolby-atmos-in-truehd-without-passthrough-opt-in)). From the next video.
- **What should the TV send to it?** on the **Sound** screen: one choice of **DTS-HD and TrueHD**
  (**DTS-HD** on a C1 or CX), **DTS** or **Let the TV decode it**. A choice the TV can't do is greyed out with the reason.
  Every switch and tile follows the same rule: if it has a prerequisite, it is greyed out
  with a one-sentence reason until it holds (the view model in `js/view.js` decides, from
  the status the probes print). The webOS 25 choices, **5.1 when the TV decodes**, **Dolby
  Atmos in TrueHD**, **My receiver plays DTS-HD anyway**, Volume and **Show DTS tracks in apps** need DTS on. The C1
  choices need Enable, and **Full-rate DTS-HD** needs `ddp-ok` (`HD44_DDP`: LG's decoder and
  liblxa on the analysed list, or tried anyway) and the kernel module. **DTS from HDMI devices** on a C1
  needs DTS-HD picked, `external_arc` as the sound output, the kernel of 03.53.45 and the module of this app
  version (`HDMI_NO`). **DTS-HD** on a C1 or CX needs `external_arc` too. While its watcher is off, the status
  asks LG once (`SOUND_OUT`), and an output LG doesn't name greys nothing. A TV not on the tested list gets Turn on and try it
  instead of Turn on, or only Send a report where it can't run.
  Two prerequisites are untested rather than impossible, so they take a second press instead
  of greying the choice: webOS 25 DTS-HD on an LG sink build that is not on the tested list
  (`PT_SINK_OK=0`), and C1 DTS-HD on LG libraries that are not the analysed builds
  (`HD44_MATCH=0`). The second press writes `try-untested-sink` or `4.4/try-untested-libs`,
  which lifts only that list on the TV, and the choice then says "Trying it: not tested on
  this TV." Turning the choice off or Remove deletes it.
  Nothing else can be pressed past: kernel module refusals, a C1 kernel other than
  `4.4.84-229.kcl4tv.6` (a CX's other than `4.4.84-219.jcl4tvmr.6`), firmware drift, DTS being off, the TV's output settings, another app's
  `arccontroller.env` and an `edidType` without a DTS form stay greyed. An untested kernel the
  module fits and a TV not on the tested list keep their own second press. On webOS 25 and 26 a
  Digital Sound Output other than Pass Through takes a second press for **DTS-HD and TrueHD**: LG
  keeps that setting per input, and answers for the last one used (#76).
  - **DTS** writes the `passthrough` flag and starts the sound-output watcher. While the
    TV's output is ARC/eARC or optical with Digital Sound Out on Pass Through (or Auto on
    webOS 25), `dtsdec` sends the DTS core as IEC 61937 instead of decoding it. Videos only.
    On webOS 26 the core is loud noise, so it takes a second press, which also writes
    `try-plain-dts`. Without that file `dtsdec` decodes DTS there, and the app shows
    **Let the TV decode it** for a TV where only **DTS** was picked before the update. Every
    other choice and Remove delete the file.
    On a webOS 6 TV with the LM21U chip (`HE_DTV_W21U_*`, a B1 and a QNED91 so far) that is loud
    noise too (#130), so Turn on stages `payload/c1-lm21u/libgstdtsdec.so` in place of the C1's. It
    hands LG's sink the DTS frames themselves: the QNED91 is silent with it, and the B1's soundbar
    shows PCM. **DTS** takes a second press there.
  - **Dolby Digital 5.1** (the LM21U chip only, in DTS-HD's place) also writes `passthrough-dd`, and
    that `dtsdec` encodes the DTS core as Dolby Digital 5.1. It works on both TVs. **DTS** and
    **Let the TV decode it** delete the file.
  - **DTS-HD and TrueHD** (webOS 25) also writes the `passthrough-hd` flag. Needs eARC,
    Digital Sound Output on Pass Through, and an LG audio sink build on the tested list, or a
    second press, which also writes `try-untested-sink`. `w25_pt_start` in
    `restore/init_dts25.sh` then writes `/run/dts25/sink-ok` for the untested build.
    From **Let the TV decode it** the app turns passthrough on first, then HD.
  - **DTS-HD** (C1, firmware 03.53.45 or webOS 6.4.0's 03.41.05 and 03.40.87) calls `setHd44Passthrough`. It loads a kernel
    module that stays until the TV restarts, so it takes a second press. On LG libraries that
    are not the analysed builds that press also writes `4.4/try-untested-libs`, and
    `restore/init_4.4.sh` then writes `sink-ok` and `ddp-ok` for them.
    A DTS track without DTS-HD goes out as PCM samples, which LG's PCM renderer scales while its
    metadata type is above 1 (#48). So `dtsdec` waits up to 2 seconds at such a track's start until
    `init_4.4.sh` has set it to 0 and written the stream's name to `/run/dts25/renderer-ok`. Without
    that answer the TV decodes. No TV has played a plain DTS track with this version yet. The C1's own
    `dtsdec` does the same with the boot script and `/run/dtsc1/renderer-ok`, and works on a C1 (#151)
    and a G1 (#143).
  - **DTS-HD** (CX on kernel `4.4.84-219.jcl4tvmr.6`) is the C1's DTS-HD without
    the kernel module, which a CX loads only for Full-rate. Firmware 04.64.00's LG libraries are on the
    analysed list since a tester's Denon showed DTS-HD (#86); others take the second press.
    A DTS track without DTS-HD goes out as on a C1, but no CX has played one to a receiver yet,
    so there is no DTS choice. `restore/cx-dts-test.sh` lets a tester try it.
    LG's umediaserver keeps one media player started ahead of use, and the one from boot has
    read the registry before the bind, so the first DTS-HD play after a restart failed on a
    tester's CX. `init_4.4.sh` ends an idle player after it binds the registry, on a C1 too. A
    player is idle when LG's list has no entry of type `media`. The CX boot script does the
    same after its own bind. On the tester's CX it ended that player after each restart, and the
    first DTS-HD play worked (#86).
  - **Full-rate DTS-HD**, an experimental switch under **More settings**, shown while a C1 or CX sends DTS-HD, calls
    `setHd44Hbr`. On writes the `4.4/hbr` marker and runs `init_4.4.sh`, which sets
    `earc_route` to 8 channels at 192 kHz; `dtsddp` then sends 768 kHz bursts, so frames too
    large for 192 kHz stay DTS-HD. On an OLED77C1PUB (03.53.45) with a Denon, the receiver
    showed DTS-HD MSTR on over a dozen DTS-HD MA films and on 96/24 tracks, with no frames lost. On an
    OLED65C14LB a Pioneer SC-LX59 behind an eARC extractor showed DTS-HD Master Audio, TrueHD and Atmos. On a CX,
    turning it on also loads `earc_route-4.4-cx.ko`. On an OLED55CX6LA (04.64.00) with a Denon it
    played DTS-HD 96/24 as DTS-HD and TrueHD Atmos. Plays there often started as Dolby
    Surround, noise or silence until a jump or a second start. The likely cause is in LG's audio
    DSP: it lines its four eARC lanes up only when it starts from a full stop, and LG goes from
    stereo to our 8 channels with a stop and start back to back. On a CX `earc_route` therefore
    stops eARC when a play is set up, and LG's player starts it, once
    ([how](../kmod/README.md#kernel-44-webos-6)). `init_4.4.sh` restarts eARC (`Sndout Disconnect` and
    `Sndout Connect`) only for a play that LG's player did not start. With one start the tester's
    Denon switches modes once and shows DTS-HD for both files (#86). Off removes the
    marker.
  - **Test with my receiver** plays `payload/testfiles/DTS-in-mp4.mp4` (DTS-HD MA 5.1), or on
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
- The boot watcher writes the `decode-dts` flag when the eARC receiver lists no DTS-HD. TrueHD
  still goes to it. DTS goes out as plain DTS on webOS 25 (tested on one C5 with a Sonos soundbar), and the TV
  decodes it on webOS 26, with **5.1 when the TV decodes** on, or when the `rx-no-dts` flag says the
  receiver lists no DTS at all. Some receivers play DTS-HD without listing it
  (a Samsung HW-Q70T, issue #71), so **My receiver plays DTS-HD anyway** on the Sound screen
  (webOS 25, shown with DTS-HD on, off by default) writes the `rx-plays-dtshd` flag: the watcher
  then writes no `decode-dts` and removes it. Turning it off restarts the watcher, which reads
  the receiver's list again. The DTS:X switch's summary says the same when the receiver lists
  no DTS-HD: the DTS:X hook only sets a bit on an existing DTS-HD descriptor, so it adds nothing there.
- **5.1 when the TV decodes**: a switch under **More settings**, **Receiver extras** on
  webOS 25. It writes the `multich` flag and starts the sound-output watcher, whatever the
  receiver choice. While the output is ARC/eARC with Digital Sound Output on Pass Through or
  Auto, `adecswitch` sends decoded 5.1 and 7.1 as multichannel PCM instead of LG's stereo
  copy. With the TV speakers and a soundbar together (WOW Orchestra), LG makes the soundbar's
  sound itself, so `adecswitch` labels the pipeline Dolby and LG sends Dolby instead of stereo PCM.
  No TV has run that part yet. 7.1 is mixed down to 5.1. A C2, G2 or CS before webOS 25 has
  [its own version](#webos22-o22-gst118-c2-g2-and-cs-opt-in).
- **Smoother MKV films with many tracks** (More settings): see
  [above](#smoother-mkv-films-tvs-that-keep-lgs-own-reader).
- **Fix slow Wi-Fi** (More settings): see [above](#fix-slow-wi-fi).
- **Show receiver log**: prints the last 80 lines of `/run/dts25/lgroute.log`, for
  testers without SSH.
- **Turn on and try it**: on the home card, only for an untested TV the service says can be
  forced. It needs two presses and calls `enable` with `force: true`, which replaces system
  media plugins on a TV nobody has tested. **Turn off** undoes it. **Send a report** shows next to
  it only once DTS is on, because a TV gets on the tested list only after DTS has played on it.

## Licence

The app is LGPL-2.1-or-later. The kernel module and its loader are GPL-2.0-only. The licence,
source and build script of every file in the `.ipk` are in [`licenses/NOTICE.md`](licenses/NOTICE.md),
which a distributed `.ipk` must keep, together with its offer for the corresponding source.
