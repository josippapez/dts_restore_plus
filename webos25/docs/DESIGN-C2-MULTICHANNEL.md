# DESIGN — 5.1 PCM to an eARC receiver on the C2/G2/CS profile

Status: **built, no TV has played with it yet.** It is the switch **5.1 when the TV decodes** in the app, off
by default. On an `OLED55CS6LA` (webOS 24, firmware `23.25.55`, GStreamer `1.18.5`) DTS decodes,
but it reaches the soundbar as **2.0 PCM** (issue #1). This is about output quality (2.0 to 5.1),
not about which files play.

## Why it is stereo without it

**The decoder mixes it.** On `04.40.93` and `23.25.55` the `webos22-o22-gst118` profile binds
`gst/libgstlibav.so`, built from `lgstreamer/gst-libav@lg` (1.14.4) with that repository's
`libav-Force-stereo-downmix-and-integer-output.patch`. Run under QEMU with a different tone in each
channel of a DTS 5.1 track, it outputs six channels of S32LE: the front left and right already hold
the full stereo mix, the other four are the unmixed originals. So it can never give discrete 5.1.

**LG's sink sends a receiver stereo.** That holds for LG's own decoder on `13.30.5x` too, which hands
the sink 8 channels on an OLED77CSPSA (issue #61).

Two things that do not change it: the codec capability config (`{name, channels}` entries advertise
a decoder and switch nothing), and `downmix.conf` (it tunes the mix, never the channel count).

## What it takes

Read from LG's code in three firmwares, `04.40.93`, `13.30.56` and `23.25.55`, which agree on all of it:

- **LG's sink** has the property `pcm-multi-ch`. With it, 3 to 8 channels go on as 8. It takes effect
  when the sink is configured, so it has to be set before the caps.
- **LG's `audiooutputd`** sends multichannel PCM only when the pipeline's description has codec
  exactly `pcm` with 6 or 8 channels, the receiver reports that many PCM channels, and Digital Sound
  Output is not PCM. LG's own description names the source codec, so the decoder sends its own
  after playback starts (`luna://com.webos.service.audiooutput/quality/setQualityAttribute`,
  `setAudioInputInfo`).
- **The channel order is LFE before centre**, the HDMI order. The sound chip copies the slots as they
  are. webOS 25 swaps the two itself and needs WAV order.
- **LG's stereo mix reads WAV order and drops the LFE.** With the LFE first, any stereo output would
  lose the dialogue.
- **7.1 plays as 5.1** when LG's mixer is in the path, so the sides and rears are folded together.

[webos-lghd](https://github.com/File48/webos-lghd) found the description and the slot order on an
`OLED55C24LA` with `23.25.55` and a Sonos soundbar (discussion #44).

## How the decoders do it

`restore/src/gst118/gstpcm51dec.c` is built twice by `restore/build-gst118.sh`: `dtsdec51` and
`truehddec51`. FFmpeg is linked in statically. GStreamer refuses a plugin only when it was built for a
newer minor version, so a 1.18.4 build loads on 1.18.2 and 1.18.5. Both rank above the stereo
decoders, which stay in place for when the switch is off.

| Situation | What goes out |
|---|---|
| Track with more than 2 channels, eARC on | 8 slots of S32LE, 5.1 in the first six |
| LG still sends the receiver stereo | The same in WAV order, so the dialogue is there |
| LG sends 6 or 8 channels (read from its ALSA control `Sndout EARC Outputtype`) | The LFE moves before the centre |
| LG stays on stereo after three requests, 2 s apart | Our own stereo mix |
| No eARC, or a mono or stereo track | Our own stereo mix |

It follows eARC going on and off during a film, and asks again if LG goes back to stereo. It turns the
sink's property off again when it stops, unless the next track's decoder has taken the sink over.
`/run/dtsc2/51.log` has one line per change.

## A film has to open

LG's player on webOS 23 and 24 builds its decoders with LG's own `decodebin3`, which differs from
GStreamer's in two ways that matter here:

- **It starts a decoder while it holds the lock it takes for a latency message.** A decoder that
  posts one from its start waits for itself. The film never opens, and after 60 seconds LG's Media
  Player says "This file cannot be recognized". Up to the build for issue #61, `gstpcm51dec.c` did
  that with `gst_audio_decoder_set_latency`. The first test of **Send TrueHD to the receiver** on a CS ended there. Under
  QEMU, with LG's files of `13.30.50` and `23.25.55`, TrueHD and DTS both hang on the old decoders and
  play with the new ones, so **5.1 when the TV decodes** had the same fault. Debian's `decodebin3` never
  hangs, so the tests check for the message itself.
- **It takes only the decoder with the highest rank**, and tries no other one when that fails.

So the boot script and the app play a short clip through LG's `decodebin3` with each of the two
decoders before the player gets them. One that doesn't finish in 30 seconds is left out, and the
stereo decoder below it plays. Without its clip on the TV a decoder is not checked, and stays.

`/run/dtsc2/51.log` has a line for every way a track can fail. When nothing has played 5 seconds
after the start, it says how far the film got, for example "nothing played yet: the player has not
finished starting the decoder" for the hang above.

## TrueHD as it is

**Send TrueHD to the receiver** (built, no TV has played with it yet) is a second mode of `truehddec51`
(`gst118/truehd-send.h`). Read from the firmware of a CS, `13.30.50`, webOS 23:

- LG's kernel sends a stream untouched when eARC is on, nothing is mixed in, and LG's player has built
  its own PCM bypass. That is the rule a C6 has too, and it needs no kernel module.
- `audiooutputd` leaves the mixer out for a track that is described as `truehd` when the receiver lists
  TrueHD. That is LG's own name for the track, so nothing has to be put back afterwards.
- The carrier is 8 channels of 16 bits at 192 kHz, and the first byte of a sample is the high one. Each
  buffer needs LG's bitstream flag, bit 17 there and bit 21 from webOS 24 on. So the app checks LG's sink file.

FFmpeg packs the track into the same bursts as on webOS 25. The first 0.5 s is silence, while the
receiver switches. `lgroute.c` is the code that sets LG's bypass up on a C6, built with the
settings in `gst118/lgroute-webos23.h`. If the kernel doesn't report `Pass-Through`, or anything fails
on the way, the element decodes: to stereo, or to 5.1 when that switch is on.
Before it gives up, `lgroute.c` has LG set its output up again, twice at most, as on a C6. So the film
runs without sound for up to about 3 seconds first.

The switch makes the marker `/run/dtsc2/truehd-send`. It holds `stereo` or `5.1`, for what decoded
sound becomes. `src/test/run-pcm51.sh send` tests it against a stand-in for the CS.

## Not known yet

1. **What a receiver plays.** The channel order is read from code, not heard. To check it, play a
   track with a tone in the centre only and in the LFE only, on Auto and on Pass Through.
2. **If LG lets TrueHD through.** `lgroute.log` says what LG's output did.
3. **Loudness.** There is no dialnorm or DRC, so DTS may be quiet. Make-up gain and DRC are
   [webOS 25 only](MULTI-MODEL.md#26-why-make-up-gain--drc-is-webos-25-only-and-should-stay-that-way).
