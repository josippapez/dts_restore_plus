# DTS / TrueHD bitstream passthrough on webOS 25 — feasibility (investigation)

**Question:** can we send an *undecoded* DTS or Dolby TrueHD bitstream to an AVR
(eARC/ARC/optical) — i.e. real passthrough — instead of software-decoding to PCM
(what this project does today)?

**DTS core passthrough works; full DTS-HD / TrueHD is experimental.**
Receiver-confirmed DTS-HD and TrueHD on a C2 OLED42C27LA (firmware 33.31.68)
with a Samsung Q995GF. Five LG audio sink builds are on the allowlist
(`w25_pt_sink_verified` in `restore/init_dts25.sh`); besides the C2, a G2
OLED55G26LA (33.22.95) with a Denon AVR-S770H confirmed DTS-HD and TrueHD 7.1
bitstream, and a G3 OLED77G36LA (33.31.68) with a Marantz receiver reported TrueHD
Atmos. A CS (33.31.68) with a Samsung HW-Q930F played DTS, DTS-HD and DTS:X demos
with app 2.7.71 or later (discussion #17). Other combinations are unverified.

## Full DTS-HD over eARC

The exact tested C2 build uses LG's native ES bypass without synthetic renderer
restarts. Other profiles use the PCM bypass. At a track switch, TVs whose own
kernel already takes DTS-HD (C3/G3, G4) switch to native ES, where LG kept the
PCM carrier at the old track's pace. The rest keep the PCM carrier and restart
LG's renderer, as in webos25-2.79: native ES there left DTS:X silent on a G5.
Both carry FFmpeg's IEC 61937 packing at 192 kHz. HD needs Digital Sound Output
on Pass Through: Auto re-encodes and mixes TV sounds in.

LG mixes any input codec missing from the receiver's short eARC list, which omits
DTS on many soundbars. The PCM carrier is described to LG as 8-channel PCM while it
plays, as in webos25-2.79, and LG's own label comes back when it stops. Only if LG
keeps the carrier mixed for a second, where 2.79 decoded, does the decoder take `earc_route`'s
`/dev/earc_route` lease, which forces the bypass: held from the start, it left
DTS:X silent on a G5 (#39). Native ES takes the lease at once. Without the module
loaded HD is not offered. The carrier stays silent until eARC is unmixed. The
helper clears eARC mixing; if it stays on for a second, the stream falls back to
the core.

LG's mixer word is only its request. The kernel says which route it took in
`/proc/lgtv-driver/audio/sndout`: `[ARC] OutputCodec=Pass-Through` is the bypass,
a codec name (`PCM`, `MAT`, ...) means the mixer or an encoder feeds eARC, and a
carrier sent that way is white noise at the receiver. Once a TV has shown
`Pass-Through` there since boot (`/run/dts25/bypass-seen`), the carrier is silent
whenever the kernel is not on the bypass, and falls back after a second of it.
With the lease held, a codec name there has the route ask LG once per stream to
set its eARC output up again, also before the first `Pass-Through`: after a TV
restart a C4 kept the first play on `PCM` until asked.
The carrier is also silent while LG plays it too slowly.

Unknown sink builds refuse HD. The older investigation below describes the stock
software-decoding path.

## DTS core over optical

Optical (S/PDIF) carries the DTS core as IEC 61937 in the same 48 kHz 16-bit
stereo stream as ARC, as DVD players have always sent it. LG passes that PCM to
the optical output unchanged for video playback: owner-tested on a 55UA73006LA
(webOS 10.3.2, firmware 33.31.80) with Sound Out on Optical and Digital Sound Out
on Pass Through, the receiver showed DTS 5.1. `dtsdec` therefore passes the core
through when the watcher reports `external_optical` (`lgroute_core_output()`).
The HD carrier needs eARC bandwidth, so `lgroute_control_receiver()` stays
`external_arc`-only and optical never arms the HD route.

## Why

1. **LG's GStreamer audio sink takes PCM only.** The only sink is `lgaudiosink`
   (element name `audiosink`, `libgstlgaudiosink.so`); its sink pad accepts **only
   `audio/x-raw` (S8..S32 integer PCM)** — never `audio/x-dts`, `audio/x-ac3`,
   `audio/x-eac3`, or `audio/x-true-hd`. So a bitstream cannot even be expressed at
   the sink. No rank/caps change forces a sink to accept caps it doesn't advertise.
2. **Everything is decoded to PCM before the sink.** Even AC3 goes
   `ac3_audiodec (audio/x-ac3 → audio/x-raw)`. There is no `dcaparse`/`dtsparse` on
   the device, and no IEC61937-packing element in GStreamer to wrap a bitstream.
3. **`device_codec_capability_config.json` has no passthrough switch.** Entries are
   `{name, channels}` only (AC3/EAC3/DTS/DTSH/DTSE/TRUEHD/MLP) — a *decode*
   capability advertisement, not a bitstream flag. AC3 and DTS are identical in shape.
4. **Passthrough lives in the closed HAL.** `audiooutputd`'s
   `libelement-audio-decoder.so` (`Element::DecoderAudio`) tracks `codecSrc` vs
   `codecDecoded` and exposes `drvSetTPDecoderOutputMode` / `TPDecoderOutputMode`;
   `libelement-audio-ahdmi.so` (`Element::HdmiAudio`) drives the eARC/ARC output.
   Its `src_codec_ext_type_t` enum *does* include `dts_hd`, `dts_hd_ma`, `dts_x_p1/p2`,
   `dts_express`, `truehd`, `truehd_atmos`, `eac3_atmos`, `mat_atmos`, `ac4_atmos` —
   so the platform recognizes these as bitstream types — but the routing (decode vs
   bitstream) is decided at runtime from **source codec + eARC EDID + the user's
   "Digital Sound Output" (Auto/Pass-Through/PCM) setting**, inside compiled code and
   the SoC audio driver. There is no JSON/caps lever to flip.

## Multichannel PCM — already delivered to the sink (BD-LPCM reframe NOT needed)

Update after on-device verification: LG's `audiosink` (`lgaudiosink`) advertises
`audio/x-raw … channels=[1,10]`, and a **real Media-Player playback** of a 5.1 DTS
file shows it negotiating `audio/x-raw, S32LE, 48000, channels=6` on its sink pad.
So the current `dtsdec → S32LE 5.1 → audiosink` path **already hands full discrete
5.1 PCM to LG's audio HAL** — there is no stereo downmix in the GStreamer path.

The **DTS → BluRay-LPCM reframe** (the `experimental/gst-dtstolpcm/` idea) was
premised on the sink being stereo-only; since the sink takes up to 10 channels
directly, that reframe is **unnecessary** to reach a multichannel sink. It would
only matter if LG's HAL gated eARC multichannel output specifically to the
proprietary `pcm_audiodec` path — which can be checked with an AVR (see below).

**At a receiver LG still sends stereo:** it builds a 2-channel copy of non-Dolby PCM.
Two changes together give multichannel PCM over eARC: LG's sink property
`pcm-multi-ch`, and LG's audio label for the pipeline (`setAudioInputInfo`) reading
codec `pcm` with the channel count. Seen at a soundbar on a G5 (GitHub #16), on a CS,
and on a C2 with [webos-lghd](https://github.com/File48/webos-lghd) (discussion #44).
`adecswitch` does both while the file `/var/lib/webosbrew/dts25/multich` exists (the
app's **Send decoded sound as 5.1 PCM**) and the sound output is ARC/eARC. A G5 (43.21.77,
webOS 26) with a Sonos Beam Gen 2 showed multichannel PCM 5.1 for DTS-HD 7.1; the
channel mapping is not checked yet. What the **DTS** choice sends untouched is
not changed: DTS is decoded only with Off, or with DTS-HD and TrueHD picked and a receiver that
lists no DTS-HD (unless **My receiver plays DTS-HD anyway** is on). LG plays 8 channels as 5.1, so the side channels of 7.1 are folded into the
rears.

## Likely impossible without proprietary reverse-engineering

- Rebuilding LG's closed `lgaudiosink` / `lxaudiodec` / `liblxa` / audio HAL.

## "Can we just re-enable the TV's native DTS, or port a C4's?" — no, settled

Asked because the 2024 sets (C4/G4/M4/T4) keep full native DTS while the 2025 sets
dropped it, so transplanting LG's own decoder looks tempting. Measured on the C5
(2026-08-21):

- **The capability advertisement survived.** `device_codec_capability_config.json`
  still lists `DTS`, `DTSE` and `DTSH`, and the HAL's `src_codec_ext_type_t` still
  enumerates `dts_hd`, `dts_hd_ma`, `dts_x_p1/p2`, `dts_express`. This is why the
  platform *looks* DTS-capable from configuration alone.
- **The decoder element's DTS path is gone.** `libgstlgaudiodec.so` exposes no
  `audio/x-dts` sink cap and no `LGADEC_CODEC_DTS*` enum (compare the present
  `LGADEC_CODEC_EAC3_ATMOS` / `_AC4_ATMOS`). Of 27 case-insensitive "dts" matches in
  that binary, all but two are **ADTS** (AAC) false positives; the survivors are the
  dead field names `isDTSSeamless` and `isDtsCoreless`. So there is no flag to flip —
  unlike C3, where `dts_audiodec` is registered with full DTS caps and only the
  Matroska `enable-dts` gate is off.
- **The DSP cannot decode DTS either — this is the decisive one.** `/proc/aaudio/
  module/` contains exactly two DTS modules: `DTSENC_P0` (en**coder**) and
  `DTSVIRTUALX` (Virtual:X post-processing). DTS encode and Virtual:X are licensed
  separately from DTS decode, and LG kept only those. The per-DSP decoder list
  confirms it — `/proc/aaudio/processors/dsp0/` holds one `dec_*` node per codec the
  DSP firmware can actually decode:

  ```
  dec_ac4   dec_amrnb  dec_amrwb  dec_ddp   dec_dra   dec_flac  dec_heaac
  dec_iamf  dec_mat    dec_mp3    dec_mpegh dec_ogg   dec_opus  dec_pcm   dec_wma
  ```

  Every codec is present except DTS. There is **no `dec_dts`** — the decoder is
  physically absent from the DSP firmware, not disabled.

**So "port C3's files to a C5" cannot work, at either layer.** C3's
`libgstlgaudiodec.so` is a thin wrapper that asks the DSP for a `dec_dts` that does
not exist here, so the element would load and then have nothing to call. Going deeper
and transplanting C3's DSP firmware is not a plugin swap but replacing the audio
subsystem's firmware across SoC generations (`o22n` → `o22n3`), and C3's firmware is
**not a superset**: the C5 list above includes `dec_mat` (Dolby MAT/Atmos), `dec_ac4`,
`dec_mpegh` and `dec_iamf`, which a 2023 build does not carry. The trade would be DTS
in exchange for losing Atmos, AC-4 and MPEG-H — on top of near-certain failure and
risk to the whole audio path.

So the missing link is not merely the userspace element: the decode capability is
absent from the DSP as well. Dropping a C4's `libgstlgaudiodec.so` onto a C5 would
install a wrapper with nothing behind it — and it would additionally have to survive
a GStreamer version change (webOS 24 → 1.24) and a different SoC-generation HAL/DSP
ABI. LG removed DTS from the 2025 line for licensing, so the decoder is genuinely not
shipped, not merely disabled.

**Consequence, and it is the useful one:** software decode (this project's
`dtsdec` and ffmpeg path) is not a workaround for a lever we failed to find
— it is the only available mechanism on webOS 25. What native decode would have
bought, and what is therefore permanently out of reach here: DSP-offloaded decoding,
and the DTS:X badge with DAP object rendering. (DTS-HD MA lossless was on this list
until webos25-2.43; `dtsdec` now decodes it in software.)

LG's demuxers and parsers provide a bitstream signalling mechanism:
they set an **`immersive=ATMOS` caps field** (`tsdemux.c:3031/3156/3742/3786`
via `gst_ts_demux_set_caps_for_private_atmos_audio()`, `qtdemux.c:15180`,
`gstac3parse.c:650`, read back at `gstac3parse.c:960`). But it is set on **bitstream**
caps for E-AC-3/AC-4 only, feeding the same `lgaudiodec` that will not accept DTS or
TrueHD. `libgstdecproxy.so` and `libgstcool` contain no `immersive`/`ATMOS` strings.
The shipped `libavcodec` has **zero** `atmos|OAMD|EMDF|joc` strings, so our decoder
has no object awareness either. This limits the decoder path, not Atmos
notification reporting for passthrough: the MAT carrier uses a separate
sink caps contract, documented in
[TrueHD Atmos notification](#truehd-atmos-notification).

What our path *does* deliver, measured: a real `Dolby TrueHD + Dolby Atmos` 7.1 MKV
decodes to the **full 8-channel bed** (`S32LE 48000 channels=8 mask=0x0c3f`), with no
substream or downmix warnings. Only the object layer is lost — which no open decoder
renders. DTS matches that since webos25-2.43: `dtsdec` uses ffmpeg's XLL-capable `dca`
decoder (before, libdca decoded the 5.1 **core** only), and a DTS-HD MA 7.1 MKV decodes
to 8 channels, bit-exact against desktop ffmpeg on the C5. DTS:X objects are not
rendered; what a DTS:X title's bed decodes to has not been measured.

**Output stage note:** on this TV `/proc/aaudio/instances/03250001`
(`output_speaker`) reports `output-channels=4`, and with no AVR the live audio graph
terminates at `output_speaker`/`output_hp` with no `OUT_ARC`/`OUTES_ARC`/`MATENC`
node. So everything folds to 4 channels regardless — any "more channels" upgrade is
inaudible until an AVR is attached over eARC.

## TrueHD Atmos notification

The previous TrueHD label polling (#63) could produce duplicate Dolby
notifications on C4 (43.21.96, #90). The MAT carrier can instead advertise
the detected Atmos profile to LG's sink. This concerns notification
metadata, not proof of object rendering or lossless transport.

**Native ES route only.** The `atmos` field is added on the native ES route
(the route log says `native ES bypass tail`) and nowhere else. The PCM carrier
(`configured converter`) keeps its caps without the field, as before, and never
reported Atmos. Native ES is the tested C2 build and, on TVs whose own kernel
takes DTS-HD (see Full DTS-HD over eARC), a stream that arms while LG's sink
already holds caps: a switch from another codec's track, and a C4's first
DTS-HD play after a restart (#77). Other fresh plays start on the PCM carrier.
The route is settled when the decoder arms it, before the first carrier caps go
out, and stays fixed until it is disarmed.

How LG turns the flag into a notification, across 15 firmware releases, is in
[ATMOS-REPORTING.md](ATMOS-REPORTING.md).

### Caps contract

In the examined webOS 24–26 LG audio sinks, a successfully read
`atmos` boolean caps field produces `immersive=ATMOS`, regardless of the
boolean value.
For non-Atmos content, **omit the field rather than setting it to false**.
For Atmos content, supply `atmos=(boolean)true`.

The examined component is `/usr/lib/gstreamer-1.0/libgstlgaudiosink.so`.

In `gst_lg_audio_render_event()`, the branch tests the return value of
`gst_structure_get_boolean()`, not the boolean it reads. Equivalent
pseudocode (not original LG source):

```c
if (gst_structure_get_boolean(caps_structure, "atmos", &atmos)) {
    audio_info.atmos = atmos;
    gst_structure_set(info, "immersive", G_TYPE_STRING, "ATMOS", NULL);
} else {
    audio_info.atmos = FALSE;
    gst_structure_set(info, "immersive", G_TYPE_STRING, "none", NULL);
}
```

| Caps field | Sink media-info immersive value |
| --- | --- |
| absent | `none` |
| boolean `false` | `ATMOS` |
| boolean `true` | `ATMOS` |

The boolean itself is retained in the internal audio information. This
finding applies to the examined caps-event path.

### Implementation

`truehd_atmos_profile()` in [`truehd-atmos.h`](../restore/src/truehd-atmos.h)
uses a valid TrueHD major sync to identify the 16-channel spatial
presentation (four substreams and the presentation bit), following the
FFmpeg profile check. Minor syncs, invalid headers and unsupported
substream counts are unknown observations, not evidence of plain TrueHD.

In [`gstdtsdec.c`](../restore/src/gstdtsdec.c), `gst_truehd_mat_handle_frame()`
and `gst_truehd_mat_set_caps()` apply the sink contract:

| Route | Detected profile | Carrier caps |
| --- | --- | --- |
| PCM carrier | any | No `atmos`, as before |
| Native ES | `ATMOS_PRESENT` | Set `atmos=(boolean)true` |
| Native ES | `ATMOS_ABSENT` | Omit `atmos` |
| Native ES | `ATMOS_UNKNOWN`, before the stream's first caps | No caps yet: the frame finishes empty, like the frames before the first major sync |
| Native ES | `ATMOS_UNKNOWN`, after caps have been configured | Preserve the existing caps |

The caps are set once, at the first frame whose profile is known, so the
unknown-to-known flip that would show a second toast never happens. A
subsequent known profile change updates caps; repeating the same profile
does not. `gst_truehd_mat_start()` initializes the advertised state to unknown,
and so does `STREAM_START`: the switch keeps the same decoder across a track
change, and the new track decides its caps from its own first major sync, so
none of its frames goes out under the old track's caps.
`gst_truehd_mat_flush()` resets MAT accumulation and synchronization, but
preserves the advertised profile across seeks (a seek sends no new caps).

`caps_match_carrier()` in [`lgroute.c`](../restore/src/lgroute.c) accepts
both carrier caps variants. A rejected output caps update requests
fallback to `avdec_truehd`. In
[`gstadecswitch.c`](../restore/src/gstadecswitch.c), the existing AC-3 to
E-AC-3 label correction remains; TrueHD labels are no longer polled or
rewritten.

### Firmware evidence

| Model and firmware | webOS | HD allowlist match | SHA-256 | ELF build ID |
| --- | --- | --- | --- | --- |
| C2 04.40.93 | 22 | no | `92f41f40b7004d19b8e25dddfe51b238b7cc1c74bfb8b874efdd7773a46bfeed` | `0ba975a30437a54707d33bc06672e71af74024e1` |
| C3 13.40.76 | 23 | no | `9a2e32f05658bfa09942c1f3645210b2c12808e583d7f671f469935ae95d9ba8` | `114a991f7fd049c0f24b2291e1929393f93e4d8b` |
| C2 23.25.55 | 24 | no | `a9c012247a6e83cf2f605bbd0a84ac508d3f381dcdd089712fb08373ffefcf88` | `6d90675e011b0354ceed96b12b26af93884a0cdd` |
| C4 23.23.30 | 24 | no | `22250f5d5094cb9b2e0afe5386590edc00261d28454b446e8737f36c27fcde06` | `45e8c39df5b5e76daced2a6420c8662c69718f8f` |
| G2 33.22.95 | 25 | yes | `792caa7e048a8550ec3c67e0fd4c9d94684d0633e0ff250a2bcbd0e29d538fe9` | `e9f48b12b3b8d4c2aaf5f00a8ce5153aed48eeed` |
| C4 33.31.69 | 25 | yes | `21ad477c010fc6cb2e6989ff263892981b9d26d28cd83d1736edc3331bf80745` | `102ae7f6ecf660ac0b55bc713554408490d00337` |
| C5 33.31.69 | 25 | yes | `90dba3ef32704ce4096bf1e6045d2879d0c2192d507bc04d1e8e98437f420a43` | `a7977a3e730e6d0a6c70eb3ddd2b9ae04ee45d7f` |
| C3/C4 43.21.96 | 26 | yes | `0180ba9fc389b7a9cf9a417adf1f2a576144d24b5b7aeefdf81adae53d83cbf2` | `e45c2ae0e841ff4abac2c57f32c12df233083f54` |
| C2 43.21.94, C5 43.21.96 | 26 | yes | `8dff6d1b17f0d451e9965247ee1741fbb9f7081e1c4e818db05db9f30d225d35` | `df3e2257162b0dd301825e765703da5224c7ab1f` |
| C6 43.21.98 | 26 | no | `883093db3a2b9b518ddf37231eaebb7b62723737dc9417510f091a929906bde5` | `e2a0c6708449c6517a4bb6b3c3db571bc3bef001` |

Static analysis covers all five distinct HD passthrough allowlisted sink
builds (seven firmware releases). The three other webOS 24–26 releases
with the same caps contract are not allowlisted. The examined webOS 22–23
sinks retain the boolean but do not assign immersive metadata in this
caps path. The examined webOS 4.5–6 LX sinks lack the field name.
No change to the allowlist is made here.

## Remaining unknowns (only worth chasing with an AVR attached)

1. Play a DTS title and read `/tmp/gst.log` (gstcool sets `GST_DEBUG=5`) + `PmLog`
   for `TPDecoderOutputMode`, `codecSrc`/`codecDecoded`, and whether `audio-ahdmi`
   ever selects a bitstream mode — shows what the HAL chooses and why.
2. Read the AVR's advertised caps as the TV sees them via `com.webos.service.eim` /
   `com.webos.service.extinputs.eim` (EDID/eARC) — does the sink even signal DTS/TrueHD?
3. `strings` the SoC audio driver / `libAudioResources.so` for the
   `src_codec_ext_type_t` → output-mode mapping table — that table (or a driver
   ioctl), not a config file, is the true gate.
