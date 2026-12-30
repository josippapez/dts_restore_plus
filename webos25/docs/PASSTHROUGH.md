# DTS, DTS-HD and TrueHD passthrough on webOS 25: how it works and what was ruled out

The TV can send DTS, DTS-HD and TrueHD to a receiver undecoded. It is an opt-in on the
app's **Sound** screen. LG's sink accepts only `audio/x-raw`, so the
bitstream travels as IEC 61937 inside PCM caps, and LG's output has to pass it on untouched.

On webOS 26 testers got loud noise from the plain DTS core, so `dtsdec` decodes DTS there
instead, unless `try-plain-dts` exists. DTS-HD and TrueHD are reported working there, and the
DTS-HD carrier takes plain DTS tracks too. The tested TVs and receivers, and what happens when a receiver lists no DTS
or no DTS-HD, are in
[Send DTS to a receiver](../README.md#send-dts-to-a-receiver-passthrough-opt-in).

## Full DTS-HD over eARC

One C2 build (`w25_native_es`) uses LG's native ES bypass without synthetic renderer
restarts, except when a stream plays again after its end: LG keeps its renderer over the
end, and the app's looped TrueHD test then ran seven times too slowly on a C2 and a C3
(#147, #150). Other profiles use the PCM bypass. At a track switch, TVs whose own
kernel already takes DTS-HD (C3/G3, C4/G4) switch to native ES, where LG kept the
PCM carrier at the old track's pace. The rest keep the PCM carrier and restart
LG's renderer, as in webos25-2.79: native ES there left DTS:X silent on a G5.
When the track changes within a second of the start (a player resuming onto a saved
track), that C2 build moves to the PCM bypass as well: a C2 on native ES went silent
there (#97).
Both carry FFmpeg's IEC 61937 packing at 192 kHz. HD needs Digital Sound Output
on Pass Through: Auto re-encodes and mixes TV sounds in.

LG mixes any input codec missing from the receiver's short eARC list, which omits
DTS on many soundbars. The PCM carrier is described to LG as 8-channel PCM while it
plays, as in webos25-2.79, and LG's own label comes back when it stops. Only if LG
keeps the carrier mixed for a second, where 2.79 decoded, does the decoder take `earc_route`'s
`/dev/earc_route` lease, which forces the bypass: held from the start, it left
DTS:X silent on a G5 (#39). Native ES takes the lease at once. Without the module
loaded HD is not offered. The carrier stays silent until eARC is unmixed. While it holds
the lease, the plugin clears LG's mix word itself. If eARC stays mixed for another second,
the TV decodes the rest of that track. If HD never arms, DTS goes out as the core on webOS 25
and is decoded on webOS 26.

LG's mixer word is only its request. The kernel says which route it took in
`/proc/lgtv-driver/audio/sndout`: `[ARC] OutputCodec=Pass-Through` is the bypass,
a codec name (`PCM`, `MAT`, ...) means the mixer or an encoder feeds eARC, and a
carrier sent that way is white noise at the receiver. Once a TV has shown
`Pass-Through` there since boot (`/run/dts25/bypass-seen`), the carrier is silent
whenever the kernel is not on the bypass, and the TV decodes after a second of it.
With the lease held, a codec name there has the route ask LG once per stream to
set its eARC output up again, also before the first `Pass-Through`: after a TV
restart a C4 kept the first play on `PCM` until asked.
The carrier is also silent while LG plays it too slowly. Testers' TVs played it at a quarter of its
rate, as if it were 48 kHz sound, and one soundbar then showed multichannel PCM and played static.
The first time that happens in a play while sound is waiting in front of LG's sink, the route
restarts LG's renderer once, as after a resume. That brought a C2 back from static to clean DTS-HD.
If the pace doesn't recover, the TV decodes after three slow quarter seconds in a row. A stream that
arrives too slowly has nothing waiting, and restarts nothing.

A seek in the first two seconds of a play is a resume, and restarts LG's renderer without waiting
for static: that C2's resumes came 0.76 to 1.17 seconds after the start. A seek that comes before
LG's sink has played at all counts too, however late: in Jellyfin a C5's came up to 2.8 seconds in.
Once a play has had a restart the limit is one second, so skipping around doesn't use up the two
restarts a play gets.

A track switch restarts LG's renderer too, because it keeps the old track's pace. The route sees a
switch when the old track's buffers still arrive after it arms, or when LG's sink has another track's
caps at that moment. The second is a player that changes track before playback starts: Nuvio on a C5
opens on AC-3 and goes to TrueHD half a second later, with no AC-3 buffer left to arrive.

While the PCM carrier plays, the route holds LG's own sound delay (**AV Sync**, the ALSA control
`Delay InputOutput`) at 0 for its renderer. A C5 tester's LG set 95 ms, and all three TrueHD starts
crashed the TV's audio DSP within 6 ms of applying it, one until a TV restart. With AV Sync on
**Bypass** there was no delay and no crash. LG writes the delay only when its own value changes, so the
route puts it back a second after the carrier is gone. An AV Sync adjustment therefore does nothing
during passthrough. The route log says `LG delays the sound by 95 ms, held at 0`.

HD needs a known LG sink build (`w25_pt_sink_verified` in
[`init_dts25.sh`](../restore/init_dts25.sh)). An unknown build is refused until the user
presses **DTS-HD and TrueHD** a second time.

## DTS core over optical

Optical (S/PDIF) carries the DTS core as IEC 61937 in the same 48 kHz 16-bit
stereo stream as ARC, as DVD players have always sent it. LG passes that PCM to
the optical output unchanged for video playback. `dtsdec` therefore passes the core
through when the watcher reports `external_optical` (`lgroute_core_output()`).
The HD carrier needs eARC bandwidth, so `lgroute_control_receiver()` stays
`external_arc`-only and optical never arms the HD route.

## Multichannel PCM

`dtsdec` already hands LG's sink every decoded channel: a 5.1 DTS file played in LG's
Media Player negotiates `audio/x-raw, S32LE, 48000, channels=6` on the sink pad.

At a receiver that still arrives as stereo, because LG builds a 2-channel copy of
non-Dolby PCM. Two changes together give multichannel PCM over eARC: LG's sink property
`pcm-multi-ch`, and LG's audio label for the pipeline (`setAudioInputInfo`) reading
codec `pcm` with the channel count. Seen at a soundbar on a G5 (#16), on a CS (discussion
#17), and on a C2 with [webos-lghd](https://github.com/File48/webos-lghd) (discussion #44).

`adecswitch` does both while the file `/run/dts25/home/dts25/multich` exists (the
app's **5.1 when the TV decodes**) and the sound output is ARC/eARC. It does not change
what the app's **DTS** choice sends undecoded.

LG plays 8 channels as 5.1. On the CS, every speaker played with a 5.1 track, but the side
surrounds were silent with 7.1. `adecswitch` therefore folds the sides into the rears.

A TV with a Realtek chip (webOS 25 and 26) has another sink, `rtkalsasink`, and the switch did
nothing there. That sink takes 48 kHz 16-bit PCM with 2 or 6 channels, and on webOS 26 with 8 as well. Two
things made stereo of a decoded track:

- The sink takes 6 channels only as 5.1 with the surrounds called rear, and 8 only as 7.1. GStreamer
  mixes every other track down to 2 channels: 5.1 as decoders name it, 5.0, 6.1, and 7.1 on webOS 25.
  `adecswitch` lays the track out for the sink first (table below).
- LG labels the track by its source, `true-hd`. LG's output rules don't know that word and ask for
  stereo (`Sndout EARC Outputtype` 2,1,0,0,1 in issue #148). With `pcm` and the channel count it is
  2,1,6,0,0.

This works only with Digital Sound Output on Pass Through, because on Auto LG encodes the receiver's
sound itself.

| Decoded track | webOS 26 (sink takes 8) | webOS 25 (sink takes 6) |
|---|---|---|
| 5.1, 5.0, 4.0 | 5.1 | 5.1 |
| 6.1 | 7.1, the back channel from both rears at -3 dB | 5.1, the back channel in both surrounds at -3 dB |
| 7.1 | 7.1 | 5.1, sides and rears together at -3 dB each |

In 7.1 the sides go before the rears, because the firmware sends the channels on in the order they come and
HDMI has the sides first. A 24-bit or 96 kHz track is not bit for bit the same.

This was read in the B4's 43.22.79 (`libumi`, the kernel and the audio firmware) and run in QEMU with the
players and sinks of a B4 on 43.22.79 and an A2 on 33.31.75 and a pretended sound chip. With a DTS-HD MA 7.1
film track whose 8 channels all differ, each channel arrived in its place, within 2 steps of 16 bits. No
Realtek TV has run it yet, and no receiver has confirmed the order.

A C2, G2 or CS before webOS 25 needs the same two things, with the LFE before the centre:
[how our decoders do it there](DESIGN-C2-MULTICHANNEL.md).

### DTS-HD untouched on a Realtek TV

Our own route can't do it: the sink and the kernel's playback device stop at 48 kHz. LG's own DTS element,
`omxdtsdec`, gives the track to the audio chip, and the chip's firmware can send the source's DTS-HD frames on.
That firmware has a DTS decoder on the B4 and B3 only
([which TVs](FIRMWARE-COMPATIBILITY.md#dts-in-the-audio-chip-of-realtek-tvs)). The chip can also be set not to
use it, which we leave alone.

`adecswitch` hands DTS to LG's element while the file `dts-lg` exists and Digital Sound Output is on Pass
Through. It's for a test on a B4 or B3, so the app has no switch for it:

```sh
touch /run/dts25/home/dts25/dts-lg   # then start the film again
rm /run/dts25/home/dts25/dts-lg      # back to our decoder
```

The receiver showing DTS-HD MA or DTS:X proves it. In QEMU LG's B4 libraries gave a pretended chip a DTS-HD MA
7.1 track unchanged. No TV has run it.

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
ABI.

**Consequence:** software decoding (`dtsdec` and ffmpeg) is the only way to decode DTS on
the TV itself on webOS 25. Native decoding would add DSP offload and DTS:X object
rendering on the TV. A receiver gets DTS:X through passthrough.

LG's demuxers and parsers provide a bitstream signalling mechanism:
they set an **`immersive=ATMOS` caps field** (`tsdemux.c` via
`gst_ts_demux_set_caps_for_private_atmos_audio()`, `qtdemux.c` and `gstac3parse.c`,
which also reads it back). But it is set on **bitstream**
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

## TrueHD Atmos notification

The MAT carrier tells LG's sink which Atmos profile it detected. Correcting LG's
label by polling instead (#63) could show the Dolby notification twice on a C4
(43.21.96, #90). This concerns notification metadata, not proof of object
rendering or lossless transport.

**Native ES route only.** The `atmos` field is added on the native ES route
(the route log says `native ES bypass tail`) and nowhere else. The PCM carrier
(`configured converter`) keeps its caps without the field and never
reported Atmos. Native ES is the tested C2 build and, on TVs whose own kernel
takes DTS-HD (see Full DTS-HD over eARC), a stream that arms while LG's sink
already holds caps: a switch from another codec's track, and a C4's first
DTS-HD play after a restart (#77). Other fresh plays start on the PCM carrier.
The route is settled when the decoder arms it, before the first carrier caps go
out, and stays fixed until it is disarmed.

**TrueHD opt-in.** More settings > TrueHD on LG's own route (experimental, off by
default, issue #101) puts TrueHD on native ES on any TV while DTS-HD and TrueHD is
on. truehdmat reads `/run/dts25/home/dts25/truehd-native-es` when it starts,
after the boot's `native-es`, and the route log says `truehd: native ES, opted in`.
DTS keeps its route. On a C4 (OLED77C47LA, 43.21.96) the TV then showed its Atmos notice and the
soundbar reported Dolby Atmos (issue #161).

How LG turns the flag into a notification, across 15 firmware releases, is in
[ATMOS-REPORTING.md](ATMOS-REPORTING.md).

### Caps contract

In the examined webOS 24–26 LG audio sinks, which include all five builds HD
accepts, a successfully read `atmos` boolean caps field produces
`immersive=ATMOS`, regardless of the boolean value. The builds, their hashes and
what older sinks do are in
[Firmware evidence](ATMOS-REPORTING.md#firmware-evidence) and
[Firmware compatibility](ATMOS-REPORTING.md#firmware-compatibility).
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
| PCM carrier | any | No `atmos` |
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
E-AC-3 label correction remains; TrueHD labels are not polled or
rewritten.
