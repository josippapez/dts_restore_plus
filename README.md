# dts_restore_plus

https://github.com/josippapez/dts_restore_plus

Questions, testing and development chat: [Discord](https://discord.gg/2CNVuE5HmJ)

Getting this to work on each TV takes a lot of time. If it helps you, you can tip the developer: [![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/josippapez)

## Contents

- **For users and testers**: [What it is](#what-it-is), [Which TVs](#which-tvs), [Quick start](#quick-start), [The app, screen by screen](#the-app-screen-by-screen), [Receiver matrix](#receiver-matrix), [Troubleshooting](#troubleshooting)
- **Older TVs (webOS 3 to 6)**: [Install and uninstall](#older-tvs-webos-3-to-6), [OLED C1/G1](#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver), [Supported models](#supported-models), [Troubleshooting older TVs](#troubleshooting-older-tvs)
- **For maintainers**: [How it works](#how-it-works), [Decisions and hard limits](#decisions-and-hard-limits), [This fork vs. upstream](#this-fork-vs-upstream), [Project layout and contributing](#project-layout), [Licence](#licence)

## For users and testers

### What it is

Some LG TVs cannot play DTS or Dolby TrueHD, because LG removed (or never shipped) the decoders
in the firmware. This project puts them back on **rooted** LG webOS TVs. A rooted TV is one where
you have gained admin (root) access, see [webosbrew.org/rooting](https://www.webosbrew.org/rooting/).

The **DTS Enabler** app does the work. It adds DTS and TrueHD decoders to LG's own media player,
so files play in the Media Player and in apps that use it (Plex, Jellyfin, Stremio and so on).
If you have an eARC receiver, it can also send DTS-HD and TrueHD to the receiver untouched.
LG's own firmware files are never edited in place, and everything can be undone from the app.

> Background and the full development history are in
> [RootMyTV issue #72](https://github.com/RootMyTV/RootMyTV.github.io/issues/72).

### Which TVs

| TV | What you get | How |
|---|---|---|
| **webOS 25 platform**: the tested sets are C5, G5, C6, G6, C4, G4, C3, G3, G2, C2, CS, A2, B6, B5, B4, B3, UR7500, UA73 and UT81 (exact models and firmware in the [tested list](webos25/README.md#compatibility-gate-reversibility-and-self-heal)) | DTS and TrueHD decoded up to 7.1 channels, in MKV, MP4, TS and M2TS. Dolby Vision profile 7 (MKV, MP4 and M2TS) plays as Dolby Vision on firmware we've tested it on, and as HDR10 elsewhere, the same as LG's own player ([details](webos25/README.md#dolby-vision-profile-7-mkv-mp4-and-m2ts)). An experimental switch adds the full enhancement layer (FEL) of profile 7 films, working on a C5 with webOS 25 and a C2, C4, G2, G3 and G4 with webOS 26 so far. Optional: send the DTS core, or full DTS-HD and TrueHD, to a receiver. DTS-HD and TrueHD to an eARC receiver are reported working on a C2, G2, G3, G4, C3, C4 and G5 ([reports](webos25/README.md#send-dts-to-a-receiver-passthrough-opt-in)). On webOS 26 firmware (43.x) plain DTS came out as noise for testers on a C5 and a G5, so use DTS-HD and TrueHD to a receiver there. A C6, G6 or B6 can't send full DTS-HD or TrueHD, because it only loads kernel modules signed by LG | DTS Enabler app, or the CLI in [`webos25/`](webos25/README.md) |
| **OLED A1 / C1 / G1** (webOS 6) | DTS decoded to stereo, or the DTS core sent to an optical or ARC receiver. Dolby Vision profile 7 MKVs play as Dolby Vision on a C1 with webOS 6.4.0 or firmware 03.53.45. A C1 or G1 with other firmware gets this too, not tested on a TV yet. An experimental switch adds the full enhancement layer (FEL) of profile 7 films: on firmware 03.53.45 two C1s have played part of a film with it, one of them 30 minutes, no whole film yet. On firmware 03.15.95 to 03.51.15 it is not tested on a TV yet. Another experimental switch, for firmware 03.53.45, helps large films that stutter from an https address: it works on one C1. Experimental: DTS-HD to an eARC receiver, through LG's Dolby Digital Plus passthrough, and a Full-rate switch for DTS-HD MA, DTS:X, TrueHD and Atmos, both confirmed on a C1 only. One more experimental switch, for firmware 03.53.45, lets a player on one HDMI input send DTS, DTS-HD and DTS:X to an eARC receiver: works on one C1 with a soundbar on HDMI 1. TrueHD decoded to stereo behind an experimental switch, not tested on a TV yet. An A1 decodes DTS to the TV speakers. The app has been tested on a C1 with firmware 03.53.45, 03.41.05, 03.40.87 or 03.36.50, a G1 with firmware 03.53.45 and an A1 with webOS 6.5.3. Any other one needs a two-step opt-in. A B1 and a QNED91 on webOS 6 send DTS to an eARC soundbar as Dolby Digital 5.1 (experimental). Two experimental switches there play profile 7 MKVs as Dolby Vision, with one layer or both, not tested on a TV yet | DTS Enabler app, or the root `install.sh` ([steps below](#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver)) |
| **OLED CX, BX, some NanoCell** (webOS 3 to 6) | DTS decoded to stereo, plus Matroska Dolby Vision. On a CX or GX two experimental switches, not tested on a TV yet, [play profile 7 MKVs as Dolby Vision](#oled-cx-and-gx-webos-5-dolby-vision-profile-7-experimental), also with their full enhancement layer (FEL). On a CX with firmware 04.64.00, experimental DTS-HD to an eARC receiver as LG's E-AC-3 route: one CX with a Denon showed DTS-HD. TrueHD decoded to stereo behind an experimental switch, working on two CX TVs. A Full-rate switch for DTS-HD MA and DTS:X, with its own kernel module, experimental: one CX with a Denon plays DTS-HD at 48 and 96 kHz and TrueHD Atmos. Switching between DTS-HD and AC-3 tracks works there with app 2.113.1. For a receiver without DTS, sets with a Realtek chip have an experimental switch that [sends DTS as Dolby Digital Plus 5.1](#webos-5-with-a-realtek-chip-bx-dts-as-dolby-digital-plus-51-experimental), working on one BX. **Smoother films over HTTPS** is an experimental switch for firmware 04.64.00, working on one CX. Films that stopped once or twice a minute there played without a stop. DTS to an ARC or eARC receiver on sets with a Realtek chip, experimental, works on a NANO91 and a BX. The app has been tested on a CX and a BX with firmware 04.64.00, a NANO91 with 04.63.25, a NANO79 with 04.64.00 and a UN73 with 04.50.56. Any other webOS 5 TV needs a two-step opt-in | DTS Enabler app on webOS 5 TVs such as the CX, or the root `install.sh` ([steps below](#older-tvs-webos-3-to-6)) |
| **OLED C2 / G2 / CS** before webOS 25 (webOS 22 to 24) | DTS in MKV, MP4, TS and M2TS, decoded to stereo, or by LG's own decoder on webOS 23. The firmware can be a new one, as long as LG's files are the same as on a TV the app knows. Working on three CS TVs and a C2 with webOS 23. A 75UR91006LA passed the app's tests. No G2 owner has reported yet. Two experimental switches, not tested on a TV yet: **Decode TrueHD** plays TrueHD in MKV as stereo, and **5.1 when the TV decodes** sends decoded DTS and TrueHD to an eARC receiver as 5.1. On webOS 23 (firmware 13.30.5x and 13.30.85) a third experimental switch, **Send DTS to the receiver**, sends DTS, DTS-HD MA and DTS:X untouched to an eARC receiver: it works on one CS with a Samsung soundbar, also after a restart. Needs a two-step opt-in | DTS Enabler app ([details](webos25/app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in)) |
| **OLED C9, E9, W9** (webOS 4) | LG's own DTS decoder, so there is no DTS to restore, and the root `install.sh` would replace it with an older one. The app says so | None needed |
| **C4, G4, M4, T4** and **C3, G3, M3** before webOS 25 (webOS 23 and 24) | LG's own DTS decoder, so there is no DTS to restore. The app says so. On a C3, local MKV playback can still be gated by LG. One optional switch, **Smoother MKV films with many tracks** under **More settings**, fixes LG's MKV reader on the [firmware it knows](webos25/app/README.md#smoother-mkv-films-tvs-that-keep-lgs-own-reader): tested in an emulator only, on no TV. After an update to webOS 25 or 26 they use the first row | None needed for DTS. DTS Enabler app for the switch |
| **UR73**, and UR75, UR80 and UR81 with the same board (webOS 23, firmware 13.40.90, OTA ID `HE_DTV_W23A_AFADATAA`) | Experimental: DTS in MKV, MP4, TS and M2TS, decoded to stereo. It sounds quieter than Dolby. **Decode TrueHD**, also experimental, plays TrueHD in MKV as stereo. An experimental switch, off by default, sends DTS to an optical or ARC receiver as Dolby Digital 5.1 (Digital Sound Output on Pass Through). DTS itself never goes out. DTS plays in stereo on a 65UR73006LA (#166). TrueHD and Dolby Digital 5.1 are not tested on a TV yet. Needs a two-step opt-in, and LG's files must be the same as on the 65UR73006LA that was looked at | DTS Enabler app ([details](webos25/app/README.md#ur73-stereo-or-dolby-digital-51)) |
| **B2 and B3** before webOS 25, and other families | DTS is refused, with a reason. No safe method is known. The **Smoother MKV films** switch works only on [firmware whose MKV reader the app knows](webos25/app/README.md#smoother-mkv-films-tvs-that-keep-lgs-own-reader) (tested in an emulator only, on no TV; on any other one it is greyed out and asks for a report) | None for DTS |

Every TV not on a tested list is refused by default. The app offers
[**Turn on and try it**](#how-safety-works) (two presses) for the webOS 25 family and for webOS 5 and 6. Details per generation are in
[Supported models](#supported-models) and in the
[firmware evidence](webos25/docs/FIRMWARE-COMPATIBILITY.md).

### Quick start

You need a rooted TV with the **Homebrew Channel** installed. The Homebrew Channel is the app
store for rooted LG TVs.

1. Open the Homebrew Channel. **DTS Enabler** is in its list since December 2026.
2. Install it. The package is pulled from the GitHub release and its sha256 is verified.
   Updates arrive through the Homebrew Channel. On webOS 5 and 6, versions before 2.124.3 never
   show a new version in the app, so install the update there once from the Homebrew Channel.
3. Open the app. The big card on the home screen says whether DTS and TrueHD sound is on, and
   the header shows your model and webOS.
4. Press **Turn on** on that card. DTS and TrueHD stay on after a restart.
5. Press **Check it works**. The self-test runs by itself and checks that DTS and TrueHD decode
   on this TV. No speakers are needed. **More test clips** has short samples to play.
6. Play a DTS or TrueHD file from USB in LG's Media Player.

While DTS is on, the TV finishes an app update by itself: within half a minute after the app closes, a
message says the new version is in use. If you update from the Homebrew Channel, open the app once.
If the home card says one more step is needed, press **Apply**.

**To turn it off:** press **Turn off** (removes the startup script and our overrides) or, under
**More settings**, **Remove from TV** (Turn off, plus it deletes every file the app put on the TV). Turn off keeps
your choice on the **Sound** screen for the next **Turn on**. A full restart
afterwards guarantees a clean state: **Restart TV** under **More settings** does one. With Quick Start+
on, the remote's power button only puts the TV in standby.

**If you remove the app without turning it off first** on a webOS 5, 6 or 22 to 24 TV, restart the
TV. The app's files, settings and log are in its own folder, so they're gone with it, and the TV
starts as LG made it. If the TV stays on for two minutes, the links to them outside that folder go
too. If you updated from 2.114.1 or older, open the app once first, and press **Apply** if it asks: until then the
files are still outside the app's folder and stay on the TV. If you updated from 2.114.1 or older
and removed the app without opening it, install the app again and press **Remove from TV**.

#### Prefer SSH? The command line

With root SSH access, copy the `restore/` folder from the release tarball to the TV and run the
installer. From a git checkout, run
`cp webos25/kmod/earc-route-load.sh webos25/restore/kmod-out/` first and copy `webos25/restore`
instead: the DTS-HD passthrough loader is only in the release.

```sh
# on your computer
scp -r restore root@<TV-IP>:/tmp/dtsrestore

# on the TV, as root
cd /tmp/dtsrestore && sh install.sh
```

To remove it: `sh uninstall.sh` in the same folder. More options (`FORCE=1`, the read-only
check) are in [`webos25/README.md`](webos25/README.md).

#### The app, screen by screen

| Screen | What it does |
|---|---|
| **Home** | The header shows your model, webOS and the app version, with **Update to X** when a newer version is out. After an update, **What's new** is highlighted until you open it. It lists what changed for your TV. One card shows the state: on (**Check it works**, **Turn off**), off (**Turn on**), one more step when an update couldn't finish by itself (**Apply**), or a TV that isn't on the tested list (**Turn on and try it**, and **Send a report** once DTS is on. Where it can't run, only **Send a report**). Tiles below open **Sound**, **Volume** and **More settings**, each with a live summary. A tile is hidden where its feature doesn't exist on your TV. A switch or choice that can't work yet (DTS is off, or the TV lacks something it needs) is greyed out with a one-line reason |
| **Sound** | Where you listen (TV speakers or receiver: it follows the TV's sound output and only guides) and what the TV sends: **DTS-HD and TrueHD** (on webOS 25; **DTS-HD** on a C1), **DTS**, or **Let the TV decode it**. A choice that can't work on this TV is greyed out with the reason, for example any send while DTS is off. DTS-HD on an LG audio build nobody has tested is not greyed: it takes a second press, at your own risk, and then says it is being tried. **Your setup** shows the TV settings that decide it, the receiver's DTS-HD support where the TV has seen it, what goes to the receiver right now, and **My receiver plays DTS-HD anyway** for receivers that play DTS-HD without listing it. On a C1 with firmware 03.53.45, or 03.41.05 or 03.40.87 (webOS 6.4.0), DTS-HD goes inside LG's Dolby Digital Plus passthrough: one C1 with a Denon showed DTS-HD HI RES, and most 96/24 tracks go out as plain DTS. With **Full-rate DTS-HD** on, a Denon and a Pioneer SC-LX59 (behind an eARC extractor) on two C1s showed DTS-HD Master Audio. An OLED CX gets the same **DTS-HD** choice: one CX on 04.64.00 with a Denon showed DTS-HD |
| **Check it works** | Runs the self-test by itself and says so on the "Checked automatically" line. With a receiver path it also plays a DTS clip (on webOS 25 a TrueHD clip too), asks what the receiver's display shows (or what you hear, when **Sound** says you listen on the TV speakers), then jumps back three times to check the sound comes back, and ends with a result. **More test clips** has the sample clips for DTS in MP4, TS, M2TS and TrueHD in MKV. The TV downloads the clips from GitHub the first time they are needed: 3 MB for the check, 24 MB for all four. A C1 or CX with **Decode TrueHD** on gets the TrueHD clip only, and on a CX that clip is the whole check. **Report a problem** opens one screen with your TV, what was sent, your test answers and the last log lines. **Make the full report** adds everything `report-tv.sh` collects and shows a QR code: scan it with a phone on the same Wi-Fi. The TV serves it on your network for 10 minutes and sends nothing to the internet |
| **Volume** | Per codec a **Louder by** boost, and under **Dialogue and compression** a compression preset (Off, Light, Medium, Night), a dialogue boost and an A/B compare. Changes save on their own and apply from the next video. [Details](webos25/docs/WEBOS25-DTS.md#loudness--make-up-gain) |
| **More settings** | Four switches have drawn example pictures of what they change. **Show DTS tracks in apps** (experimental) makes apps such as Stremio offer DTS tracks. Leave it off for [Kodi](#dts-in-kodi). **Full-frame Dolby Vision** (experimental, webOS 25) is for videos that show darker bands over the picture because their Dolby Vision data marks a smaller picture. **Play Dolby Vision MKVs as HDR10** (webOS 25) plays profile 7 and 8.1 MKV files as HDR10, from the next video; profile 5 files stay Dolby Vision. **Full Dolby Vision (FEL)** (experimental, works on a C5, C2, CS and G3 with webOS 25 and, since 2.112.1, on a [C2, C4, G2, G3 and G4 with webOS 26](webos25/README.md#dolby-vision-profile-7-mkv-mp4-and-m2ts)) adds the second video layer of profile 7 films that have a full one, such as many UHD Blu-ray rips. Films with 50 or 60 pictures a second play without it. On a C1 or G1 it plays MKV only, and [two C1s with firmware 03.53.45 have played part of a film so far, one of them 30 minutes](#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver). On a CX or GX it needs the next switch on, and on a B1 or QNED91 it gives the TV both layers by itself. No TV of these has played it yet. LG's own player leaves it out. **Dolby Vision for profile 7 films** (experimental, on a [CX or GX](#oled-cx-and-gx-webos-5-dolby-vision-profile-7-experimental) and on webOS 6 TVs with the LM21U chip, [a B1 or QNED91](#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver), not tested on a TV yet) plays MKVs with profile 7 as Dolby Vision instead of HDR10, without the second layer. A C1 or G1 needs no switch for that. **TrueHD on LG's own route** (experimental, webOS 25, shown with DTS-HD and TrueHD) hands TrueHD to the TV as its own track, so it can show its Dolby Atmos notice. **Dolby Atmos in TrueHD** (experimental, webOS 25, shown only on firmware whose Dolby decoder the app knows, tested on a C5, a G5, a C6 and a G6) lets LG's own Dolby decoder play TrueHD on the TV speakers, with the Atmos objects, and for a soundbar or receiver with Digital Sound Output on Auto ([details](webos25/README.md#dolby-atmos-in-truehd-without-passthrough-opt-in)). **Smoother films over HTTPS** (experimental, C1, A1 and G1 with firmware 03.53.45, CX with 04.64.00) is for large films that stutter from an https address in apps that use LG's player, like Moonfin or Jellyfin. Kodi doesn't use it. It works on [one C1](#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver) and one CX. **Receiver extras**: **5.1 when the TV decodes** (7.1 is mixed down to 5.1), **DTS from HDMI devices** (experimental, webOS 25, for a receiver on optical or ARC without eARC: players and consoles on the TV's HDMI inputs can then send it basic DTS; [works on one C5 with a Pioneer over optical, ARC is untested](webos25/README.md#dts-from-hdmi-devices-opt-in)), **DTS:X to the receiver** (experimental, for a receiver that plays DTS:X but doesn't list it, like an LG SN8Y; verified on a C4 with an SN8Y), **Dolby Atmos for HDMI devices** (experimental, needs DTS:X to the receiver on, lets an Xbox or PS5 on an HDMI input pick Dolby Atmos on Pass Through when the receiver doesn't list it; verified on a C2 with a Samsung Q700A), on a C1 or G1 with firmware 03.53.45 another experimental **DTS from HDMI devices** (DTS, DTS-HD and DTS:X from one HDMI input to an eARC receiver, [works on one C1](webos25/app/README.md#dts-from-hdmi-devices-on-a-c1-or-g1-opt-in)) with **Prevent short dropouts** under it, for sound that cuts out for under a second, on a C1 or CX the experimental **Full-rate DTS-HD** and **Decode TrueHD** switches, on a CX or BX the experimental [**DTS as Dolby Digital Plus 5.1**](#webos-5-cx-bx-dts-as-dolby-digital-plus-51-experimental) for a receiver without DTS, and on a C2, G2 or CS before webOS 25 the experimental **Decode TrueHD** and **5.1 when the TV decodes** switches ([not tested on a TV yet](webos25/app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in)) and, on webOS 23, the experimental **Send DTS to the receiver** switch (works on one CS, no C2 or G2 has tried it). On a TV that keeps LG's own MKV reader (such as a C3 or C4 before webOS 25), **Smoother MKV films with many tracks** fixes the stutter on films with many subtitle or sound tracks ([tested in an emulator only, on no TV](webos25/app/README.md#smoother-mkv-films-tvs-that-keep-lgs-own-reader)). With Full-rate DTS-HD on, an OLED77C1PUB with a Denon showed DTS-HD MSTR on over a dozen DTS-HD MA films, 96/24 tracks included. **Fix slow Wi-Fi** (experimental, on any TV that uses Wi-Fi, off by default) is for a TV whose Wi-Fi sometimes gets very slow until it reconnects: it measures the speed every 10 minutes and reconnects when it's below 100 KB/s ([details](webos25/app/README.md#fix-slow-wi-fi), it runs on a C5, where the Wi-Fi hasn't been slow since). **This TV** shows the model, firmware and what has been tested on it, with **Technical details** (profile, plugin versions, receiver details and log, Refresh), **Test versions** (fixes and features for your TV that still need a tester: pick one, and the Homebrew Channel installs it like an update), **Restart TV** (a real restart, after a second press) and **Remove from TV** |

### Receiver matrix

What reaches the speakers or receiver, by input and connection. "Core" is the DTS 5.1 core inside
a DTS-HD track. Everything here needs a TV that the app has enabled.

| Track | TV speakers | Optical | ARC | eARC |
|---|---|---|---|---|
| **DTS 5.1** | Decoded | Core as bitstream with *DTS* picked (receiver showed DTS 5.1 on a 55UA73006LA). Without it, and on webOS 26, decoded stereo PCM | Same as eARC (the TV reports ARC and eARC as one output, so the app cannot tell them apart). Not reported separately | Core as bitstream (receiver showed DTS on a G2 with a Denon AVC-X3800H). On webOS 26 only with *DTS-HD and TrueHD* picked. Without the option, decoded PCM, usually stereo (see below) |
| **DTS-HD MA, DTS:X** | Decoded in software, lossless for MA, up to 7.1. No object audio, no DTS:X badge | Core only. On webOS 26 decoded stereo PCM | Not reported separately | Full bitstream with *DTS-HD and TrueHD*, on tested sink builds. Otherwise the core, decoded on webOS 26 |
| **TrueHD, Atmos** | Decoded in software, up to 7.1 (the full bed, not the objects). No Atmos badge. With *Dolby Atmos in TrueHD* on (experimental, tested on a C5, a G5, a C6 and a G6), LG's decoder plays the objects too | Decoded PCM only. TrueHD needs eARC | Not reported separately | Bitstream with *DTS-HD and TrueHD*, on tested sink builds. Otherwise decoded |
| **Dolby Digital, Atmos in DD+** | LG's own decoder, untouched | LG | LG | LG. For a Blu-ray style DD+ Atmos track, `adecswitch` corrects LG's label so the Atmos bitstream passes through. The same kind of track without Atmos (DD+ 7.1) goes out as DD+ too: a C5 with a Marantz SR6012 shows Dolby Digital Plus (#162). On a C1/G1 our MKV reader names such a track: a C1 with a Denon shows Dolby Atmos (#151) |

The speakers fold multichannel audio into the TV's built-in array. A receiver usually gets decoded
DTS or TrueHD as stereo, because LG sends it a 2-channel copy (measured on a G2 with a Denon
receiver). One tester reports multichannel PCM on a C3 with webOS 26. For surround, use a
passthrough option, or **5.1 when the TV decodes** on eARC: a G5 with a Sonos Beam Gen 2 and a G3
with a Sonos Arc, both on webOS 26, showed multichannel PCM 5.1 for a DTS-HD 7.1 track. With the TV speakers and a soundbar playing
together (WOW Orchestra) the switch asks LG for Dolby instead, not tested with a soundbar yet. A C2, G2 or CS before webOS 25 has the same
switch, not tested on a TV yet. On webOS 23 those three can send DTS itself to an eARC receiver
instead, with **Send DTS to the receiver** (it works on one CS with a Samsung soundbar).

### Troubleshooting

**First, collect a report.** Run this on the TV as root, right after the problem and before a
restart (the logs reset at every boot), and paste the whole output into a GitHub issue:

```sh
curl -fsSL https://raw.githubusercontent.com/josippapez/dts_restore_plus/main/webos25/restore/report-tv.sh | sh
```

The script is read-only. It prints your model and firmware, the stock plugin hashes, what the
app would pick for this TV, the app and boot logs, the eARC and HDMI state, the kernel module
state and the Dolby Vision state. What each part means:
[`webos25/README.md`](webos25/README.md#reporting-a-tv).

**Where to report.** [Issues](https://github.com/josippapez/dts_restore_plus/issues) for an
unsupported TV or a playback problem (there are templates for both), or
[Discord](https://discord.gg/2CNVuE5HmJ) for questions.

Common cases:

- **The app says you can try DTS on this TV.** Nobody has tried that model and firmware yet, so
  no report is needed first. Press **Turn on and try it** twice, play a film with DTS sound, then
  choose **Send a report**. If something stops playing, press **Turn off** and restart the
  TV. A restart alone does not undo it.
- **The app says the TV isn't supported.** Report it with the output above.
- **DTS or TrueHD plays but there is no sound on a receiver.** Check that *Settings > Sound >
  Advanced Settings > Digital Sound Output* is **Pass Through**. LG saves it for each input, so set
  it while a film plays, not on HDMI or live TV. It is only listed while the
  receiver is the sound output. Use **Show receiver log** in the app to see why HD was refused.
- **Loud noise on a receiver with DTS picked, on webOS 26.** Update the app and open it once.
  The TV then decodes DTS instead. On eARC, **DTS-HD and TrueHD** sends DTS too
  ([details](webos25/README.md#send-dts-to-a-receiver-passthrough-opt-in)).
- **Loud noise on a receiver with DTS picked, on a B1 or QNED91 with webOS 6.** Update the app
  and pick **Dolby Digital 5.1** (#130).
- **Loud noise on an audio-only file.** Passthrough works for videos only. Turn it off for music
  files.
- **webOS 11: "Denied method call".** The TV blocks the app's calls to the Homebrew Channel until
  its permission file lists the Homebrew group. Run this once over SSH, then press **Turn on**:

  ```sh
  F=/var/luna-service2-dev/client-permissions.d/io.github.josippapez.dtsenabler.service.service.json; grep -q hbchannel.service.group $F || sed -i 's/"\]}$/","org.webosbrew.hbchannel.service.group"]}/' $F; ls-control scan-services
  ```

  The boot hook adds it from 2.7.43 on, but after an update from 2.7.42 or older the app cannot
  install that hook by itself.
- **"Message not processed".** A call reached the app's service as it was shutting down, so it
  never ran. Press the button again.
- **Problems on CX, BX or C1:** see [Older TVs](#troubleshooting-older-tvs).

#### DTS in Kodi

Kodi 21 on LG TVs can pass through only Dolby Digital and Dolby Digital Plus. It has no DTS
option, and DTS Enabler can't add one. Kodi decodes DTS itself or converts it to Dolby Digital, so
a DTS film still has sound. TrueHD is converted too, and Kodi leaves out the second Dolby Vision
layer (FEL). For those, play the film in LG's Media Player or in Jellyfin. An
[open Kodi change](https://github.com/xbmc/xbmc/pull/30556) would send TrueHD and DTS-HD untouched.

Leave **Show DTS tracks in apps** off: with it on, Kodi 22 stops playing DTS ([why](webos25/README.md#show-dts-tracks-in-apps-separate-opt-in)).

#### Safety and limits

- **Root is required**, and the changes affect the whole TV, not one app. That is why unknown TVs
  are refused.
- **Everything is reversible** from the app. **Turn off** and **Remove from TV** rebuild a clean stock
  registry.
- **No object audio** by default. The TV doesn't render DTS:X objects, and TrueHD Atmos objects only
  with the experimental [Dolby Atmos in TrueHD](webos25/README.md#dolby-atmos-in-truehd-without-passthrough-opt-in)
  switch. A receiver renders them only when you send the full bitstream.
- **Passthrough is experimental** and tested on few TV and receiver combinations.
- **4K content cannot 2x fast-forward.** This is a stock LG limit that also applies to AC3 and AAC.
- Not endorsed by LG. See [Licence](#licence).

## Older TVs (webOS 3 to 6)

The original tool for OLED CX and other webOS 3 to 6 TVs comes from the upstream
[`lgstreamer/dts_restore`](https://github.com/lgstreamer/dts_restore). It bind-mounts recompiled
GStreamer libraries, built from **LG's own released sources** with DTS demux and decode switched
back on, over the nerfed ones, and raises the DTS decoder's priority. Everything is a bind mount: a restart
drops it, and the boot hook applies it again until you uninstall.

On webOS 5 and 6 the **DTS Enabler** app ([quick start](#quick-start)) does the same without SSH. On a
TV that isn't on its [tested list](webos25/app/README.md#cx-armv7-gst114--demuxer-override) it asks
first. The steps below are the command line for all of these TVs.

### Requirements

- A **rooted** LG TV (see [webosbrew.org/rooting](https://www.webosbrew.org/rooting/)) with the
  **Homebrew Channel** installed.
- **Root SSH access** to the TV (not telnet, which lacks the environment variables the installer
  needs).

### Install

```sh
cd /home/root
wget -O dts_restore_plus.tar.gz https://github.com/josippapez/dts_restore_plus/archive/refs/heads/main.tar.gz
tar -xzf dts_restore_plus.tar.gz && cd dts_restore_plus-main
./install.sh
```

| Option | What it does |
|---|---|
| `-y` | Skips the question on a model that isn't on the list |
| `--passthrough` | Also sends DTS to an optical or ARC receiver (C1/G1 only) |
| `--truehd` | Also decodes TrueHD to stereo (experimental, C1/G1 and CX) |
| `--p7` | Also plays Dolby Vision profile 7 MKVs as Dolby Vision on a CX or GX (experimental, not tested on a TV yet). A C1 or G1 does that without it |
| `--fel` | Also adds the full enhancement layer (FEL) of Dolby Vision profile 7 films (experimental, C1/G1 and CX/GX, confirmed with firmware 03.53.45 only). On a CX or GX it includes `--p7` |
| `--https` | Also makes the TV read films from https addresses faster (experimental, C1/G1 with firmware 03.53.45, CX with 04.64.00) |

The installer copies its payload to `/var/lib/webosbrew/dts_restore/` and registers a boot hook
at `/var/lib/webosbrew/init.d/restore_dts`, so the overrides **re-apply automatically on every
boot** until you uninstall. It also applies them at once, so no reboot is needed the first time. On
a C1 or G1 LG's media player already runs from boot, so the installer asks for a reboot there.

### Uninstall

```sh
cd /home/root/dts_restore_plus-main
./uninstall.sh
```

Then **fully power off** the TV to clear the GStreamer registry overlay. If **Quick Start+** is
on, the TV never truly powers off: unplug it, or turn off *Settings > General > Quick Start+*
and power-cycle.

### OLED CX (webOS 5): decode TrueHD to stereo (experimental)

A CX has no TrueHD decoder, so a TrueHD track plays silent. **Decode TrueHD** under **More
settings** in the app, or `./install.sh --truehd` ([Install](#install)), adds `truehddec`: the same decoder as the
C1's ([source](webos25/restore/src/gst116/gsttruehddec116.c)), built for the CX's GStreamer 1.14.4
([build script](webos25/restore/build-gst114.sh)). It decodes TrueHD and MLP to stereo for the TV
speakers or Bluetooth, and never sends TrueHD to a receiver as a bitstream. It is off by default.
The app offers the switch, and the installer stages the decoder, only after checking on the TV
that the CX libraries name a TrueHD track `audio/x-true-hd` and that the decoder loads in the TV's
own GStreamer. On one CX (OLED55CX6LA, 04.64.00) a Denon showed PCM 2.0 with it (#86), and TrueHD plays on an
OLED55CXPTA (04.64.00). Once it is on,
**Check it works** plays a TrueHD sample. Turn the switch off, or run `./install.sh` again without `--truehd`, then restart the TV to take it away.

### OLED CX and GX (webOS 5): Dolby Vision profile 7 (experimental)

LG plays an MKV with Dolby Vision profile 7, such as a UHD Blu-ray copy, as HDR10. **Not tested on a
TV yet:** two switches under **More settings**, both off by default.

- **Dolby Vision for profile 7 films** (`./install.sh --p7`) converts the Dolby Vision data to profile
  8.1 while the film plays. The app then uses the C1's MKV reader
  ([build script](webos25/restore/build-p7-114.sh)) and a
  [parser of its own](webos25/restore/src/gstdovip7.c).
- **Full Dolby Vision (FEL)** (`./install.sh --fel`) also adds the second video layer of films that have
  a full one. It needs the first switch, and firmware 03.21.22, 04.30.61, 04.40.76, 04.50.56, 04.63.25
  or 04.64.00. On another one it is greyed out and says so.

Both ran in an emulator with LG's own player files, and the second one also with the decoder code
of each of those firmwares: every picture came out with its Dolby Vision data, also after skips. What no
emulator shows is the picture on the screen. Films in MP4 and M2TS still play as HDR10. If a film
doesn't start, stops or looks wrong, turn the switch off, play it again and send a
[report](webos25/README.md#reporting-a-tv). No LG file is changed, and a BX has another chip and
doesn't see the switches.

### webOS 5 with a Realtek chip (BX): DTS as Dolby Digital Plus 5.1 (experimental)

When a webOS 5 TV decodes DTS, a receiver or soundbar gets stereo. **DTS as Dolby Digital Plus
5.1** under **More settings** in the app turns the DTS track into Dolby Digital Plus 5.1 at
960 kbit/s ([source](webos25/restore/src/gst114/gstdtseac3.c),
[build script](webos25/restore/build-gst114.sh)), which LG sends on like any Dolby track. It is
meant for a receiver or soundbar that doesn't play DTS.

- The sound is decoded and encoded again, so it isn't lossless, not even from DTS-HD. 6.1 and 7.1 become 5.1,
  and the heights of DTS:X are lost.
- A mono or stereo DTS track goes out as Dolby Digital Plus 2.0 at 448 kbit/s, so the receiver
  knows it is stereo and can spread it to the surrounds.
- *Digital Sound Output* has to be on **Pass Through**. On PCM the TV decodes the Dolby track and
  sends stereo. Auto is not tested.
- While **DTS** or **DTS-HD** is picked on the **Sound** screen the receiver gets that instead.
- It is off by default. The app offers it only on a TV with a Realtek chip, such as a BX, and only
  after the TV's own GStreamer has loaded the converter. A CX has a different chip and LG decoder,
  and nobody has tried it there. Turn it off and restart the TV to take it away, also before you go back to an older
  version of the app.
- Tested on an OLED55BX6LB (firmware 04.64.00) with a Sonos Arc. With test clips, DTS 5.1 and
  DTS-HD MA 7.1 arrive as Dolby Digital Plus 5.1, also after skips and a pause, and the player uses
  about a quarter of one CPU core. A 4K film with a DTS 5.1 and a DTS stereo track sounded right
  too.
- **Known limits.** DTS in an M2TS file stays silent: LG's M2TS reader on webOS 5 doesn't list the
  DTS track, so it never reaches the converter. And when a file has a gap of a few seconds in its sound, the
  sound can stay away after it. That was seen with a test clip made for it, also with plain AC3, and
  never with a real film.

### OLED C1/G1 (webOS 6): DTS to an optical or ARC receiver

On a C1/G1 (GStreamer 1.16) the installer and the DTS Enabler app also add a `dtsdec` built for
GStreamer 1.16 ([source](webos25/restore/src/gst116/gstdtsdec-c1.c),
[build script](webos25/restore/build-gst116.sh)). It decodes DTS to stereo, or sends the DTS core
to an optical or ARC receiver.

Install it with the app, or with `./install.sh`, adding `--passthrough` to send DTS to the receiver
([Install](#install)).

In the app, pick **DTS** on the **Sound** screen.

- **Passthrough** needs the receiver as the sound output and *Settings > Sound > Advanced
  Settings > Digital Sound Output* on **Pass Through**. The decoder checks this once a second and
  decodes otherwise, because the bitstream on TV speakers is loud noise. DTS-HD tracks send their
  DTS core.
- **After Dolby Atmos/MAT** (a PS5, for example) LG's PCM renderer keeps its metadata type at 3 and
  scales the samples, which turns the DTS bitstream into noise. So at each start the decoder waits
  until the watcher has set the type to 0. Without that answer within 2 seconds the TV decodes DTS,
  for example while one of LG's own decoders for Atmos or MP3 is still open. The watcher logs both
  to `/tmp/dts_restore.log` (`/tmp/dtsenabler.log` for the app). On an OLED55C11LB (03.53.45) a Denon
  shows DTS for a film played right after an MP3 (#151). On an OLED55G13LA a DTS film right after a
  Dolby Atmos one plays without noise (#143).
- **Don't read `status`, `lstatus` or `prop` files below `/proc/aaudio`** on these TVs. That makes the
  audio chip print its state, which has crashed one: no sound until a restart. The watcher doesn't.
- **Tested** on one OLED65C17LB (firmware 03.53.45) with an optical receiver: LG Media Player
  (USB) and Moonfin with Emby Direct Play reach the receiver as DTS 5.1.
- **TVs with the LM21U chip (experimental).** DTS sent as on a C1 came out as loud noise on an
  OLED55B16LA (B1, #130) and an 86QNED919PA. These TVs get their own decoder with two ways to a
  receiver. **Dolby Digital 5.1** turns DTS into Dolby Digital on the TV: it works on both, and their
  eARC soundbars show Dolby. **DTS** hands the track to LG's sound system as DTS and takes a second press:
  the QNED91 is silent with it, and the B1's soundbar shows PCM. With the CLI they are
  `./install.sh --dolby-digital` and `./install.sh --passthrough`. DTS-HD isn't available there.
- **Profile 7 on TVs with the LM21U chip (experimental, not tested on a TV yet).** Without a switch they play
  profile 7 MKVs as HDR10, as LG does. Under **More settings**, **Dolby Vision for profile 7 films** plays
  them as Dolby Vision without the second layer, and **Full Dolby Vision (FEL)** gives the TV's decoder both
  layers. LG's driver has code for both, but only a TV can show whether its decoder joins them. Both are off
  by default and need a TV with Dolby Vision. If a film stays black or looks wrong, turn the switch off: from
  the next video it is HDR10 again. The app only, not the CLI ([details](webos25/app/README.md#tvs-with-the-lm21u-chip-profile-7-as-dolby-vision-opt-in)).
- **Decoding to the TV speakers** works on an OLED48A16LA (A1, webOS 6.5.3): DTS core and
  DTS-HD MA, Moonfin with Jellyfin Direct Play (discussion #50).
- **TrueHD (experimental, not tested on a TV yet).** These TVs have no TrueHD decoder, so a
  TrueHD track is silent. **Decode TrueHD** under **More settings** in the
  app, or `./install.sh --truehd`, adds `truehddec`
  ([source](webos25/restore/src/gst116/gsttruehddec116.c)), which decodes TrueHD and MLP to
  stereo. It is off by default, and off leaves the TV as it was without it: turn the switch
  off, or run `./install.sh` again without `--truehd`, then restart the TV. It never sends
  TrueHD to a receiver as a bitstream. Once it is on, **More test clips** has a TrueHD sample. A CX has the same switch with its own build, see
  [OLED CX](#oled-cx-webos-5-decode-truehd-to-stereo-experimental).
- **Full Dolby Vision, FEL (experimental).** **Full Dolby Vision (FEL)** under **More settings**, or
  `./install.sh --fel`, adds the second video layer of profile 7 MKVs that have a full one. It is off
  by default and needs a TV firmware whose video decoder was checked: 03.15.95, 03.21.20, 03.36.50,
  03.40.87, 03.51.15, 03.53.31 or 03.53.45. On another one the switch is greyed out and says so.
  Only 03.53.45 has run it on a TV. For the others LG's decoder code ran in
  [a simulator](webos25/restore/src/test/dovifel/README.md). A tester's OLED65C14LB on 03.53.45 played
  about 5 minutes of a profile 7 MKV with TrueHD Atmos in a web app with direct play, with 13 pauses
  and skips, no dropped frames and nothing wrong in the picture. That was a test build that gives the
  TV the same video as the one in the app. A second C1 played 30 minutes of a film with 2.120.1,
  smoothly. With 2.126.0, LG's Media Player on a C1 played 2.5 minutes of A Bronx Tale (90 Mbit/s)
  smoothly. A whole film is not tested yet.
  If the picture stops or breaks, turn the switch off (or run
  `./install.sh` again without `--fel`) and send a [report](webos25/README.md#reporting-a-tv).
- **Smoother films over HTTPS (experimental).** Reading a large film from an https address can keep
  the TV's processor so busy that the picture stops. **Smoother films over HTTPS** under **More
  settings**, or `./install.sh --https`, gives LG's player a faster copy of the library that
  decrypts it ([build script](webos25/restore/build-https.sh)). Only LG's player uses it, and no LG
  file is replaced. Web apps like Moonfin and Jellyfin play through LG's player when they play a film
  directly. Kodi reads films itself, so the switch changes nothing there. It is off by default and needs firmware 03.53.45. On another one, or where
  another mod already replaces that library, the switch is greyed out and says so. On a tester's
  OLED65C14LB one heavy scene of about 75 seconds never stopped in 3 plays with it, and stopped in
  1 of 2 without it. It stays on after a restart. A whole film is not tested yet. To take it away,
  turn the switch off, or run `./install.sh` again without `--https`. Films from USB or an http
  address don't need it. A CX on firmware 04.64.00 has the same switch and the same files, because
  LG's library is the same there. One CX (OLED55CX6LA) has played a
  58 Mbps film with it. Whether it is smoother there is not known yet.
- **Blu-ray style Dolby Digital Plus in an MKV.** Such a track is a Dolby Digital 5.1 core with an
  extension for 7.1 or Atmos. LG names it Dolby Digital, and the receiver then shows Dolby Digital.
  The MKV reader we add to a C1/G1 names it Dolby Digital Plus, so LG sends it as it sends other Dolby
  Digital Plus tracks: on an OLED55C11LB (03.53.45) a Denon shows Dolby Atmos for a 7.1 Atmos track
  (#151). It is always on, while DTS is on.
- **Not tested:** HDMI ARC and DTS in MP4/TS/M2TS.
- **Native Emby app:** it decides DTS support from the model year, so the server transcodes.
- **Kodi:** see [DTS in Kodi](#dts-in-kodi). With DTS in `tv.model.edidType` its playback fails with
  `Resource Allocation Error` (601).

`./uninstall.sh` also removes the passthrough opt-in.

### Supported models

The shipped binaries are **GStreamer 1.14.4 / OLED CX** builds. They are field-confirmed working
on several later LG sets (per issue #72), even though extracted C2 firmware shows that not every
such set has a 1.14 stock runtime. There is a single library set. Models outside the list below
can still install (the installer just warns first), using the same binaries.

| Model family | webOS | GStreamer | Status |
|---|---|---|---|
| **OLED CX** | 5.x | 1.14.4 | **Reference target.** DTS to stereo. Dolby Vision profile 7 MKVs as Dolby Vision, also with the full enhancement layer (FEL): [experimental switches](#oled-cx-and-gx-webos-5-dolby-vision-profile-7-experimental), not tested on a TV yet. Experimental DTS-HD to an eARC receiver on firmware 04.64.00 (E-AC-3 route). Experimental Full-rate DTS-HD and TrueHD Atmos to an eARC receiver with its own kernel module: both play on one CX, and switching between DTS-HD and AC-3 tracks works there with app 2.113.1. Experimental TrueHD to stereo, working on two CX TVs. **Smoother films over HTTPS** is an experimental switch for firmware 04.64.00, working on one CX |
| OLED BX | 5.x | 1.14.4 | Same generation as CX, but with a Realtek chip. The app is tested on an OLED55BX6LB with firmware 04.64.00: DTS to a Sonos Arc over eARC, experimental, or [as Dolby Digital Plus 5.1](#webos-5-with-a-realtek-chip-bx-dts-as-dolby-digital-plus-51-experimental) for a receiver without DTS. It asks first on other firmware |
| OLED A1 / C1 / G1 | 6.x | 1.16.2 | Community-confirmed on a C1, a G1 and an A1. Dolby Vision profile 7 MKVs play as Dolby Vision on a C1 with webOS 6.4.0 or firmware 03.53.45, and with other firmware too, not tested on a TV yet. Their full enhancement layer (FEL) is an experimental switch: two C1s with firmware 03.53.45 have played part of a film with it, one of them 30 minutes. **Smoother films over HTTPS** is an experimental switch for firmware 03.53.45, working on one C1. Also gets a GStreamer 1.16 `dtsdec` with receiver passthrough ([above](#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver)). Experimental: DTS-HD to an eARC receiver, with a Full-rate switch for DTS-HD MA, DTS:X, TrueHD and Atmos, confirmed on a C1 only. **DTS from HDMI devices** is an experimental switch for firmware 03.53.45, working on one C1. TrueHD decode to stereo is an experimental switch no TV has run. A G1 with firmware 03.53.45 plays DTS with the TV decoding it (#158), sending DTS from it is untested. A B1 with firmware 03.60.96 sends DTS to an eARC soundbar as Dolby Digital 5.1 (#130). Profile 7 as Dolby Vision on a B1 or QNED91 is an experimental switch no TV has run |
| OLED C2 / G2 / CS | "22" to "24" | stock **1.18.2 / 1.18.5**; legacy payload 1.14.4 | The root installer only warns and applies its one legacy recipe. Use the DTS Enabler app instead: it checks LG's files first. Working on three CS TVs and a C2 with webOS 23, no G2 report yet. Experimental, not tested on a TV yet: TrueHD in MKV, and 5.1 to an eARC receiver. Experimental on webOS 23: DTS, DTS-HD MA and DTS:X to an eARC receiver, works on one CS with a Samsung soundbar ([details](webos25/app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in)) |
| NanoCell / LCD (UN7xxx, NANO7xx, 2020-2021) | 5.x / 6.x | 1.14-class | Community-confirmed with the original tool. The app is tested on a NANO91 with firmware 04.63.25, a NANO79 with firmware 04.64.00 and a UN73 with firmware 04.50.56, and asks first on the others. On webOS 5 sets with a Realtek chip it also offers DTS to an ARC or eARC receiver, experimental: a 55NANO916NA with an Onkyo over eARC and an OLED55BX6LB with a Sonos Arc show DTS, and a 65NANO79VND plays it through a Samsung home cinema on ARC. An 86QNED919PA with webOS 6 sends DTS to an eARC soundbar as Dolby Digital 5.1 ([above](#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver)) |
| webOS 22 / 23 / 24 (C3/C4, G3/G4, Realtek B2/B3) | 22 / 23 / 24 | stock **1.18.2 / 1.18.5** | C4/G4 already have DTS from LG (decode and passthrough) and need nothing from this project. C3/G3 have LG's DTS decoder too, but local MKV playback is gated. The app refuses a B2 or B3 and says why ([firmware evidence](webos25/docs/FIRMWARE-COMPATIBILITY.md)) |
| webOS 25 platform (C5, G5 and the other [tested sets](webos25/README.md#compatibility-gate-reversibility-and-self-heal)) | "10" / "11" | **1.24** | Not these binaries: needs a separate soft-float armel 1.24 build ([webos25/README.md](webos25/README.md)) |

### Persistence: what survives a reboot

| Applied | Survives reboot? | Reverted by |
|---|---|---|
| `/var/lib/webosbrew/init.d/restore_dts` boot hook | **Yes** | `uninstall.sh` |
| Library bind-mounts over `/usr/lib/gstreamer-1.0/` | No (re-applied each boot by the hook) | reboot / uninstall |
| `/tmp/gstcool.conf`, registry overlay, `/tmp/dv_disable` | No (`/tmp` is volatile) | reboot |
| GStreamer registry partition | Semi (regenerated to `/tmp` and overlaid) | full power-off |

### Tuning the stereo downmix

> **Only for a CX, BX or other webOS 5 TV set up with the root `install.sh`.** The DTS Enabler app
> writes these same values itself and does not read the file. A webOS 6 TV (C1, A1, G1) uses another
> decoder with a fixed mix: centre and surrounds at -3 dB, no LFE. The **webOS 25** build does **not** downmix. It
> decodes native discrete channels, up to 7.1 (verified on a C5). See
> [`webos25/README.md`](webos25/README.md).

DTS is decoded and mixed to stereo (see [Limitations](#limitations-of-the-cx-tool)). The settings
are in `/var/lib/webosbrew/dts_restore/downmix.conf`:

```ini
front=1.25
center=0.75
lfe=0.75
rear=0.75
rear2=0.70
```

**The names do not match what they change.** The decoder in `gst/libgstlibav.so` mixes the settings
up (measured with the shipped file under QEMU, not on a TV):

| Setting | What it changes |
|---|---|
| `front` | The centre channel (dialogue) |
| `rear2` | The front left and right, and the centre along with them |
| `center`, `lfe`, `rear` | Nothing. LFE and surrounds stay at 0.75, back surrounds at 0.70 |

So the values above play the front left and right at 0.70, about 5 dB below the 1.25 the file asks
for. `front=0.75` with `rear2=1.25` gives the mix the names describe. It is louder and may distort.

Edit it, then reboot. For an immediate change, delete `/tmp/gstcool.conf` and re-run
`/var/lib/webosbrew/dts_restore/init_dts.sh`.

### Dolby Vision toggle

Hybrid DV+HDR MKVs play as Dolby Vision by default. To force HDR instead (for example if DV shows
a black screen after seeking, see [Troubleshooting](#troubleshooting-older-tvs)), create
`/tmp/dv_disable`. The flag is checked at each playback start (no reboot needed) but **resets on
reboot** because `/tmp` is volatile. A remote-button toggle can be wired via
[magic_mapper](https://github.com/andrewfraley/magic_mapper) using
[this gist](https://gist.github.com/pbatard/ea04494c0de63cd5d38b1f607ef64fbd).

### Troubleshooting older TVs

- **"This video does not support audio" on the first play after boot**: close the video and
  play it again. LG keeps one media player started ahead of use, and the one from boot read
  the plugin list before the restore was applied; the next one reads the new list. The boot
  script ends that idle player itself once it has bound the new list. Not yet confirmed on a TV.
  (Reportedly no longer occurs on newer webOS.)
- **DV+HDR MKV shows a black screen after seeking / resuming**: the file's DV mastering is
  incompatible with LG's DV engine on a non-zero start. Use the `/tmp/dv_disable` switch to play
  it as HDR.
- **A hybrid DV file plays as HDR, not DV**: its DV configuration is incompatible with LG's
  implementation, so forcing DV would not work anyway.
- **Installer aborts under telnet**: use **ssh**. Telnet is missing `GST_REGISTRY_1_0`.
- **"Cannot install while the media player is running"**: close any playing video and retry.
- **Check what happened**: the boot hook logs to `/tmp/dts_restore.log`.

### Limitations of the CX tool

> These limitations describe the **CX / webOS 3 to 6** tool (the binaries in `gst/`). The
> **webOS 25** build is different: it decodes **discrete channels up to 7.1 (no downmix)**; see its
> own [limitations and caveats](webos25/README.md#per-codec-status).

- **Stereo only** (CX tool): the CX decoder mixes DTS into the front left and right channels. Its
  output still has six channels for a 5.1 track, but the front two already hold the full mix, so it
  is not discrete surround. This does **not** apply to the webOS 25 build, which emits discrete
  channels up to 7.1 (bit-exact against desktop ffmpeg on a C5 since webos25-2.43, DTS-HD MA
  lossless included).
- **Bitstream to a receiver:** the root `install.sh` can send only the DTS core, and only on a
  [C1/G1](#oled-c1g1-webos-6-dts-to-an-optical-or-arc-receiver). The DTS Enabler app also has
  experimental DTS-HD to an eARC receiver on a C1 and a CX ([Which TVs](#which-tvs)). For webOS 25,
  see the [receiver section](webos25/README.md#send-dts-to-a-receiver-passthrough-opt-in).
- **Root required.**
- **4K content cannot 2x fast-forward**: a stock LG limitation that also applies to AC3/AAC.

### Changelog (reconciling the issue-#72 timeline)

- **Dec 2022 (pre-release hacks):** swapped in *vanilla upstream* GStreamer libs. This lost 2x
  playback on all MKVs and had various DTS edge cases. **These limitations no longer apply.**
- **v3 (Dec 2022):** fixed floating-point-output DTS and rear-channel downmix ordering.
- **v1.0 (Jan 2023):** rebuilt the libraries from **LG's released source**, restoring 2x playback
  (it even works for DTS, except on 4K) and making the install permanent via the boot hook.
- **v2.0 (Nov 2025):** added `.mp4` DTS and Matroska Dolby Vision support.

### Building the libraries from source

The overrides are built from LG's published GStreamer sources under the
[`lgstreamer`](https://github.com/orgs/lgstreamer/repositories) org (released after an LGPL
compliance request), using the WebOSBrew SDK
([`meta-lg-webos-ndk`](https://github.com/webosbrew/meta-lg-webos-ndk/releases)). Per-`.so`
provenance:

- `libgstmatroska.so`, `libgstisomp4.so`, `libgstisomp4_1_8.so`: `lgstreamer/gst-plugins-good`
  @ `lg` (1.14.4): Matroska/mp4 DTS demux re-enabled + Matroska Dolby Vision added.
- `libgstlibav.so`: `lgstreamer/gst-libav` @ `lg` (1.14.4): DTS (dca) decode with forced stereo-
  integer downmix and `[downmix]`-coefficient support.
- `libgstmpegtsdemux.so`: `lgstreamer/gst-plugins-bad` @ `lg` (1.14.4): MPEG-TS/BD DTS demux
  (for `.m2ts`). It is not in `gst/`. The app uses our own build of it on a C2, G2 or CS
  (`webos25/restore/ts114-out/`).

For the webOS 25 binaries, see [`webos25/restore/`](webos25/restore/) and
[`RELEASING.md`](RELEASING.md).

## For maintainers

### How it works

Four short ideas explain the whole project. Each has a diagram.

#### The big picture

A video file goes through LG's media pipeline. We add two decoders to it and make LG's demuxers
(the parts that split a file into video and audio) hand DTS and TrueHD over. LG's audio sink only
accepts integer PCM (plain uncompressed audio), so our decoders produce exactly that.

```mermaid
flowchart TD
  file["Video file<br/>MKV, MP4, TS, M2TS"] --> demux["LG demuxer<br/>patched to expose DTS and TrueHD"]
  demux --> pick["adecswitch<br/>picks the decoder"]
  pick -->|DTS| dts["dtsdec<br/>(ours)"]
  pick -->|TrueHD| thd["avdec_truehd<br/>(ours)"]
  pick -->|Dolby| dolby["decproxy<br/>(LG's own)"]
  dts --> sink["LG audio sink<br/>integer PCM only"]
  thd --> sink
  dolby --> sink
  sink --> spk["TV speakers"]
  sink --> rx["Receiver<br/>ARC, eARC or optical"]
```

Why this is enough: LG ships no DTS or TrueHD decoder on webOS 25, and a decoder that outputs
floating-point audio is silently dropped by LG's sink. So `dtsdec` is patched to output 32-bit
integer PCM, and `avdec_truehd` already does. Both are rebuilt for the TV's 32-bit ARM soft-float
userspace. Details: [`webos25/README.md`](webos25/README.md#root-cause-verified-on-device).

How our parts get in without editing LG's files: the files are **bind-mounted** over LG's. A bind
mount makes the system show our file at LG's path, and it disappears on power-off or unmount. The
GStreamer plugin registry (the list of plugins LG's player knows) is the one exception, see
[how safety works](#how-safety-works).

#### What Turn on does, and what happens at every boot

**Turn on** and the boot hook run the same script. A restart drops the bind mounts, so the hook runs
the script again and re-applies everything.

```mermaid
sequenceDiagram
  participant You as You (app)
  participant Svc as App service (root)
  participant Boot as Boot script
  participant LG as LG system files
  You->>Svc: Press Turn on
  Svc->>Svc: Copy decoders to the TV
  Svc->>Boot: Install the script and the boot hook
  Boot->>LG: Measure stock plugins and configs (read only)
  Boot->>Boot: Safety checks
  Boot->>LG: Bind our plugins and edited configs over LG's
  Boot->>LG: Rebuild the plugin registry and check it
  Boot-->>You: Toast: applied, or why it stood down
  Note over Boot,LG: Every restart: the hook runs it again
```

The bound files are LG's `libgstlibav.so` (adds TrueHD), the MP4, MPEG-TS, MPEG-PS and Matroska
demuxers (add DTS and TrueHD in those containers, and Dolby Vision profile 7 in MP4, M2TS and MKV), the HEVC parser on
firmware whose Dolby Vision library we've tested, a codec list that gains
TrueHD and MLP, and `gstcool.conf`, where `avdec_truehd`, `avdec_mlp` and `adecswitch` get a high
rank so LG picks them. Our `dtsdec` is found through the regenerated registry. The configs are
made on the TV by editing its own live files, so nothing from LG ships in this project.

With **Full Dolby Vision (FEL)** on, the MP4 reader joins the two video tracks of a
[dual-track profile 7 MP4](webos25/README.md#dolby-vision-profile-7-mkv-mp4-and-m2ts)
before parsing. This fixes files that would stay on the loading screen.

#### What happens to a DTS or TrueHD track

By default DTS and TrueHD are decoded to PCM. That works everywhere. Two opt-ins send the original
bitstream to a receiver instead. A **bitstream** is the compressed audio as stored in the file,
left undecoded so the receiver can decode it. **eARC** is the HDMI port feature that carries
high-bitrate audio from the TV to a receiver.

The DTS decision, made when each track starts:

```mermaid
flowchart TD
  start["DTS track starts"] --> q1{{"Passthrough on and<br/>a receiver connected?"}}
  q1 -->|no| dec["Decode to PCM, up to 7.1"]
  q1 -->|yes| q2{{"Receiver lists<br/>no DTS?"}}
  q2 -->|yes| dec
  q2 -->|no| q3{{"48 kHz DTS core?"}}
  q3 -->|no| dec
  q3 -->|yes| q4{{"DTS-HD ready, and on<br/>the receiver's list?"}}
  q4 -->|yes| hd["Whole DTS-HD<br/>over eARC"]
  q4 -->|no| q5{{"webOS 26?"}}
  q5 -->|no| core["DTS core 5.1 to<br/>the receiver"]
  q5 -->|"yes, the core<br/>is noise there"| dec
```

The TrueHD decision:

```mermaid
flowchart TD
  s["TrueHD track starts"] --> a{{"DTS-HD and TrueHD picked, eARC on<br/>Pass Through, 48, 96 or 192 kHz?"}}
  a -->|no| d["avdec_truehd decodes<br/>to PCM, up to 7.1"]
  a -->|yes| b["truehdmat asks LG for<br/>the eARC bypass"]
  b --> c{{"Tested sink build,<br/>route armed?"}}
  c -->|yes| r["TrueHD bitstream<br/>to the receiver"]
  c -->|no| d
```

What the three modes mean:

- **Decode (default).** The TV decodes the track to PCM. DTS-HD MA decodes lossless. Object audio
  (DTS:X, Atmos) is not rendered, and software decoding does not produce the Atmos or DTS:X badge.
  TrueHD passthrough on the native ES route has a separate [Atmos notification path](webos25/docs/PASSTHROUGH.md#truehd-atmos-notification).
- **DTS**, picked on the **Sound** screen. The 48 kHz DTS core is packed as IEC 61937 (the standard wrapper
  for compressed audio over a stereo link) inside a 16-bit stereo stream, and the receiver decodes
  real DTS 5.1. The sound output must be ARC, eARC or optical, with *Digital Sound Output* on Pass
  Through or Auto. If the output changes to the speakers mid-video, that video goes silent instead
  of playing noise. Videos only: an audio-only DTS file can come out as loud noise. On webOS 26 this
  reaches the receiver as loud noise, so the TV decodes DTS there unless you press **DTS** twice.
- **DTS-HD and TrueHD** (experimental, eARC only). Needs all of these:

  | Needs | Why |
  |---|---|
  | eARC receiver, *Digital Sound Output* on **Pass Through** (not Auto) | Auto makes LG re-encode and mix TV sounds in |
  | An LG audio sink build on the tested list (five builds) | The routing uses private LG behaviour, so only builds seen working are allowed. Otherwise the app says "This TV's LG audio sink build is not on the tested list" and falls back to core or decode, unless you press DTS-HD and TrueHD a second time to try it anyway |
  | The `earc_route` kernel module, where the TV needs it | The app loads it while this option is on, and unloads it when you turn this option or the app's DTS off, or remove the app's files. A kernel module is code that runs inside the TV's operating system. See [`webos25/kmod/`](webos25/kmod/README.md) |

- **Receivers without DTS-HD.** With DTS-HD and TrueHD picked, the TV reads the receiver's list of
  formats. If DTS-HD isn't on it (a Sonos Beam Gen 2 or Arc lists only plain DTS), TrueHD still goes
  out as a bitstream, and DTS depends on the TV. On webOS 25 every DTS track goes out as plain DTS
  5.1, tested on one C5 with a Sonos soundbar. With **5.1 when the TV decodes** on, or if the receiver lists no
  DTS at all, the TV decodes DTS instead. On webOS 26 the TV always decodes it, because plain DTS is
  noise there. Decoded DTS reaches the receiver as stereo, or as 5.1 with **5.1 when the TV decodes** on.
  Some receivers play DTS-HD without listing it (a Samsung HW-Q70T), and their list looks the same
  as the Beam's. Turn on **My receiver plays DTS-HD anyway** (shown with DTS-HD and TrueHD picked,
  off by default) and the TV never decodes DTS for that reason: DTS-HD goes to the receiver.

Over optical only the DTS core is possible: S/PDIF has no room for DTS-HD, DTS:X or TrueHD.

Which TV and receiver pairs are reported working, and the exact builds:
[`webos25/README.md`](webos25/README.md#send-dts-to-a-receiver-passthrough-opt-in). How it works
inside: [`webos25/docs/PASSTHROUGH.md`](webos25/docs/PASSTHROUGH.md).

#### How safety works

Our files replace LG's at system level, and every app on the TV sees them. So the script refuses
whenever it is unsure, and it can always put the TV back.

```mermaid
flowchart TD
  go["Turn on or boot"] --> own{{"App still<br/>installed?"}}
  own -->|no| heal["Self-heal: drop binds, restore the<br/>stock registry, remove the hook"]
  own -->|yes| drift{{"Same firmware<br/>files as before?"}}
  drift -->|no| stand["Stand down, bind nothing.<br/>Cannot be forced"]
  drift -->|yes| known{{"TV on the<br/>tested list?"}}
  known -->|yes| apply["Bind our files"]
  known -->|no| refuse["Refused, with the reason"]
  refuse -->|Turn on and try it| apply
  apply --> reg{{"All six plugins<br/>found?"}}
  reg -->|no| undo["Drop binds,<br/>stock registry stays"]
  reg -->|yes| done["Commit: DTS and TrueHD work"]
```

- **Tested list.** The script compares three stock LG plugin files (by md5) and the model against
  a table of TVs where DTS and TrueHD were actually played. A byte-identical file set on an untested
  model is not counted as verified.
- **Turn on and try it.** For a TV that is not on the list, you can opt in with two presses. It applies
  only if our libraries load on that TV. The same on the CLI is `FORCE=1 sh install.sh`. Please
  report the result so the TV can be added.
- **Firmware update stand-down.** If an update changes any file we depend on, the script binds
  nothing and says so. This cannot be forced. To recover, press **Remove from TV**, then
  **Turn on**, then report the new values.
- **Registry check.** The plugin registry is the one thing written as a real copy, not a bind. It
  is only committed if `dtsdec`, `avdec_truehd`, `adecswitch`, `qtdemux`, `tsdemux` and
  `matroskademux` are all found in it.
- **Undo.** **Turn off** and **Remove from TV** unmount our files and rebuild a clean stock registry. If that
  rebuild fails, the app says the cleanup was deferred instead of claiming success, and the boot
  hook retries at the next start.
- **Self-heal.** If the app or CLI install is removed while the hook is still on the TV, the next
  boot removes the leftovers and restores LG's registry.
- **Kernel module.** The module is refused on kernels that enforce signed modules (it is not
  signed), on kernels where its derived addresses do not match, and when another DTS tool such as
  Glasshouse or lg-g5-dts is already active. It has run on webOS 25
  (`5.4.268-329.ptl4tv.5`), on C3, C4, G2, G3 and G5 sets with webOS 26 (`6.12.44-352`) and, as its own
  builds, on webOS 6 C1s and one CX. On every kernel except `5.4.268-329.ptl4tv.5` and `6.12.44-352` it loads only after a second press on **DTS-HD and TrueHD**.

### Decisions and hard limits

Each line is one decision or measured limit with the section that holds the reason. Detail lives in the linked section, not here.

**Audio path**
- LG's sink takes integer PCM only, so `dtsdec` emits S32LE and a float decoder would be silently dropped: [root cause](webos25/README.md#root-cause-verified-on-device).
- Our files are bind-mounted over LG's, never edited. The plugin registry is the one real copy, so Turn off and Remove from TV rebuild it: [how safety works](#how-safety-works).
- `adecswitch` is ranked in `[rank]` only (`adecswitch=0` in `[sw_decoder]`) so web apps' static MSE players never pick it, and on LG's own chips a `decproxy` is never taken to NULL during playback: [how the fix works](webos25/README.md#how-the-fix-works).
- DTS in TS needs PES substream 0x72, and TrueHD in TS needs the `#if 0` stream type case un-disabled, because the BD AC-3 substream on the same PID otherwise passes as a false TrueHD success: [per-codec status](webos25/README.md#per-codec-status).
- Software decode gives no object audio and no Atmos or DTS:X badge. Only a bitstream to a receiver renders objects: [what happens to a track](#what-happens-to-a-dts-or-truehd-track).
- On webOS 25, Dolby Vision profile 7 plays as HDR10 unless the firmware's RPU library was tested, which is what LG's player does too. webOS 5 and 6 convert it without that library, because with its webOS 5 and 6 builds films with a full enhancement layer keep the colour mapping that is meant for both layers together: [Dolby Vision](webos25/README.md#dolby-vision-profile-7-mkv-mp4-and-m2ts).
- The full enhancement layer (FEL) is added by LG's own decoder, from a stream we repackage as scalable HEVC. On webOS 25 one picture buffer always holds a grey picture of ours: without it, films break into green lines after a skip. webOS 26, and the G4 and G5 on webOS 25, have a new video decoder and get another form of the stream. A C1's decoder is that of webOS 25, but it adds another number of picture buffers, so the plugin there asks for its own. A CX has the same decoder, but LG's player takes the Dolby Vision data out in front of it, so the stream goes there in smaller pieces. The pictures must go out in display order, or films with many B-frames freeze. A picture leaves the stream's list as soon as nothing uses it, or films that keep six stutter: [Dolby Vision](webos25/README.md#dolby-vision-profile-7-mkv-mp4-and-m2ts).

**Passthrough**
- Optical carries the DTS core only. DTS-HD and TrueHD need eARC with Digital Sound Output on Pass Through (Auto makes LG re-encode and mix): [what happens to a track](#what-happens-to-a-dts-or-truehd-track).
- DTS-HD and TrueHD run only on an allowlist of LG audio sink builds, because the route uses private LG behavior: [passthrough](webos25/README.md#send-dts-to-a-receiver-passthrough-opt-in). A second press tries another sink build, and on a C1 untested LG libraries. That lifts only those lists, never the kernel module's refusals or the C1 kernel check.
- Passthrough is for videos only. Audio-only files can come out as loud noise: [passthrough](webos25/README.md#send-dts-to-a-receiver-passthrough-opt-in).
- The kernel module refuses unsigned loads where module signing is enforced (C6 on 43.11.71, 43.21.79 and 43.22.38, G6 on 43.22.54 and 43.99.98, B6 on 43.22.31), unmatched addresses, and other DTS tools: [kmod load](webos25/kmod/README.md#load-on-the-tv-as-root). On the C6 there's no way around it without LG's signing key.
- On a C1 the DTS-HD route is LG's Dolby Digital Plus passthrough. The first route (8-channel PCM) was silent and crashed audio DSP0, so it was withdrawn: [kernel 4.4](webos25/kmod/README.md#kernel-44-webos-6).

**Safety and reversibility**
- Unknown TVs are refused. A byte-identical plugin set on an untested model is not counted as verified: [how safety works](#how-safety-works).
- Firmware drift and a GStreamer version change stand the install down and can never be forced: [compatibility gate](webos25/README.md#compatibility-gate-reversibility-and-self-heal).
- Cleanup is deferred rather than half-done: the registry is rebuilt first and files are deleted only if that worked (a deleted plugin behind a live registry broke other apps' audio on a real C5): [compatibility gate](webos25/README.md#compatibility-gate-reversibility-and-self-heal).
- Every kernel write the module makes is listed with its undo, and the list must stay complete. On a C1 or CX most of them last until a restart: [kernel writes and their undo](webos25/kmod/README.md#kernel-writes-and-their-undo).

**Opt-ins and app design**
- Show DTS tracks in apps stays out of Turn on, and it leaves the audio list of the HDMI inputs as it was. Only **DTS from HDMI devices** changes that list. The old configd-restart method was dropped because it could orphan the main audio port (issue #5): [show DTS tracks](webos25/README.md#show-dts-tracks-in-apps-separate-opt-in).
- The A/B compare player URL never gets a `?r=` cache-buster: [A/B compare](webos25/app/README.md#ab-compare-hear-the-drc-on-the-same-clip).
- The diagnostic log lives under `/var/lib`, not `/tmp`, so it survives a reboot: [diagnostic log](webos25/app/README.md#diagnostic-log).
- C2, G2 and CS before webOS 25 are a two-step opt-in that needs LG's files to match a known TV, never forceable on a mismatch: [C2 profile](webos25/app/README.md#webos22-o22-gst118-c2-g2-and-cs-opt-in).
- C3 and C4 sets on webOS 23 and 24 have LG's own DTS decoder, so the app offers no DTS there: [which TVs](#which-tvs).

**Test media**
- Test files are never re-muxed with ffmpeg, size-trimmed or deduplicated, and TrueHD is tested from MKV: [test files](webos25/restore/testfiles/README.md).

### This fork vs. upstream

This is a fork of [`lgstreamer/dts_restore`](https://github.com/lgstreamer/dts_restore), the original
tool for the OLED CX and other webOS 3 to 6 TVs. This fork adds and changes the following on top of it.

**Added: webOS 25 support (new platform, `webos25/`).** The upstream tool is CX-only (armv7 /
GStreamer 1.14) and does **not** work on 2025 webOS-25 TVs (for example LG C5: 32-bit ARM
**soft-float**, GStreamer 1.24). `webos25/` is a self-contained tool that restores **both DTS and
TrueHD/MLP** there:

- `webos25/restore/`: prebuilt soft-float decoders (patched `dtsdec` to S32LE; `avdec_truehd` from
  a minimal ffmpeg) + patched container demuxers for **DTS and TrueHD in `.mp4`, `.ts` and
  `.m2ts`** + a single self-contained `install.sh`. Verified playing on a real C5, including
  against real Blu-ray DTS-HD MA samples.
- `webos25/app/`: the "DTS Enabler" webOS homebrew app (GUI), installed through the Homebrew
  Channel as described in [Quick start](#quick-start). `webos25/docs/`: design notes and the
  target-detection probe.
- **Loudness tuning:** DTS and TrueHD get a per-codec make-up gain, Dolby-style DRC presets
  (Off/Light/Medium/Night) and a dialogue (centre-channel) boost, all tunable from the app, with an
  in-app A/B compare that measures the difference on a test clip. The first install starts at
  +5 dB with the Medium preset. See
  [`webos25/docs/WEBOS25-DTS.md#loudness--make-up-gain`](webos25/docs/WEBOS25-DTS.md#loudness--make-up-gain)
  and [`webos25/restore/TUNING-RUNBOOK.md`](webos25/restore/TUNING-RUNBOOK.md).

**Modified: CX tool hardening (root files, on top of upstream).**

- `install.sh` / `uninstall.sh`: fixed the `#!/usr/bin/env sh` vs bash shebang, the off-by-one
  media-player check (`[s]tarfish` never self-matches), non-idempotent `ln -s`, missing root/tool
  preflight; added a community model allowlist, `set -u`, a self-owned payload dir (no dangling
  symlink), and a complete uninstall (unmounts + payload removal).
- `init_dts.sh` (shipped instead of heredoc-generated) + externalized `downmix.conf`.
- C1/G1 and CX decoders built here: DTS with receiver passthrough (C1/G1) and TrueHD to stereo.
- This `README.md` (was `README.txt`): model table, persistence model, troubleshooting, changelog.

The upstream CX binaries in `gst/` are unchanged, except for one patch in the MKV reader
(`libgstmatroska.so`): films with many subtitle tracks no longer keep the TV too busy to play. It is
tested offline only, no CX or C2 has run it yet.

### Project layout

| Path | What is there |
|---|---|
| `webos25/restore/` | The CLI: prebuilt binaries in `out/` and the `*-out/` folders (listed in [`RELEASING.md`](RELEASING.md)), `install.sh`, `uninstall.sh`, `init_dts25.sh` (the boot script), `report-tv.sh`, the `build*.sh` scripts and the C sources in `src/` |
| `webos25/app/` | The DTS Enabler app: `index.html` and `js/` (the screen), `service/` (the root-side logic in `lib/`, mirrors the CLI), [README](webos25/app/README.md) |
| `webos25/kmod/` | The `earc_route` kernel module and its loader. [README](webos25/kmod/README.md) |
| `webos25/docs/` | Design notes, [firmware evidence](webos25/docs/FIRMWARE-COMPATIBILITY.md), [passthrough findings](webos25/docs/PASSTHROUGH.md), [multi-model design](webos25/docs/MULTI-MODEL.md) |
| `gst/`, `install.sh`, `uninstall.sh`, `init_dts.sh`, `downmix.conf` | The CX tool, carried over from upstream |
| [`RELEASING.md`](RELEASING.md) | How a release is cut and why the prebuilt binaries are committed |
| [`CLAUDE.md`](CLAUDE.md) | Working rules for contributors and coding agents |

Contributing in one paragraph: the committed `.so` and `.ko` files are the source of truth and are
verified on a real TV. If you change a binary-affecting source, rebuild it, test it on a TV and
commit the binary in the same change. Releases are made by tagging. The app mechanism in
`webos25/app/service/lib/` must stay in step with `install.sh` and `init_dts25.sh`. All of this is in
[`RELEASING.md`](RELEASING.md).

## Licence

Everything here is **GNU LGPL v2.1 or later**, same as GStreamer and its plugins, except the kernel
module and its loader (`webos25/kmod/`), which are **GPL-2.0-only**. Nothing else links the module.

The licence, source and build script of every shipped file are listed in
[`webos25/app/licenses/NOTICE.md`](webos25/app/licenses/NOTICE.md), with the offer for the
corresponding source. ffmpeg is linked statically into some decoders. The published sources and build
scripts let anyone change it and relink them (LGPL-2.1 section 6).

**NOT endorsed by LG.** Provided "AS IS" without warranty of any kind; the entire risk as to
quality and performance is with you.

### Credits

- [`lgstreamer/dts_restore`](https://github.com/lgstreamer/dts_restore): the upstream CX tool and
  the LG GStreamer source releases it is built from.
- [RootMyTV issue #72](https://github.com/RootMyTV/RootMyTV.github.io/issues/72): the community
  thread where the work was developed and tested.
- [Glasshouse](https://github.com/rorygallagher2024/glasshouse): designed and qualified the eARC
  route that `earc_route` is derived from.
- [lg-g5-dts](https://github.com/dakenf/lg-g5-dts): the DTS-from-HDMI route behind the module's
  session load.
- Theo Mathieu: the HBR hooks of the kernel 4.4 module.
- [webosbrew](https://www.webosbrew.org/): rooting, the Homebrew Channel and the SDK used to
  build the libraries.
- Everyone who tested on their own TV and reported results on Discord and in issues.

