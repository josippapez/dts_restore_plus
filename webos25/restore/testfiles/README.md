# DTS container test files

Ready-to-play samples to verify the webOS 25 container-DTS patch (mp4/ts/m2ts).
Copy them to a USB stick, plug it into the TV, and open each in the **Media Player**.
You should hear audio; before the patch these containers played silent.

The app plays the same four files on **Check it works**. They aren't in its package: it downloads
each one from the `test-clips-1` release when it needs it. These are the originals. After a change,
publish them again: [RELEASING.md](../../../RELEASING.md#the-test-clips).

| File | Container | Content | Exercises |
|------|-----------|---------|-----------|
| `DTS-HD-MA-5.1.ts`   | MPEG-TS, 188-byte packets       | H.262 video + **DTS-HD MA 5.1** | `tsdemux`, 188-byte stride (.ts) |
| `DTS-HD-MA-5.1.m2ts` | **BDAV M2TS, 192-byte packets** | same elementary streams         | `tsdemux`, 192-byte stride (.m2ts) |
| `DTS-in-mp4.mp4`     | ISO-BMFF | H.264 video + **DTS 5.1** (dtsc)| `qtdemux` (.mp4) |

Notes:
- The audio in all three files is DTS-HD MA 5.1: every frame is a DTS core plus
  an extension substream carrying XLL. Since webos25-2.43 all three decode
  **lossless** (ffmpeg `dca` in dtsdec, and tsdemux passes PES substream 0x72);
  before that the open decoder (libdca) played the 5.1 core only.
- Provenance: audio/`.ts` from samples.ffmpeg.org (A-codecs/DTS); the `.mp4` is
  that DTS-HD MA stream re-muxed (under the `dtsc` fourcc) with an H.264 video
  track via GPAC/MP4Box.
- Decode is verified on a real C5: native discrete 5.1 (6 distinct channels),
  bit-exact against desktop ffmpeg since 2.43 (the libdca build matched a
  reference core decoder within ~0.1–0.2 dB per channel). No stereo downmix
  (unlike the CX/upstream tool).

## The `.m2ts` is a real BDAV stream, not a renamed `.ts`

Until 2026-08-18 `DTS-HD-MA-5.1.m2ts` was a byte-identical copy of the `.ts`
(same md5), so the `.m2ts` self-test case only proved that the extension routed
to `tsdemux` — it exercised no code the `.ts` case didn't. Blu-ray `.m2ts` is
genuinely different: each 188-byte transport packet carries a 4-byte
TP_extra_header (2-bit `copy_permission_indicator` + 30-bit 27 MHz
`arrival_time_stamp`), giving a **192-byte** stride that the GStreamer mpegts
packetizer has to auto-detect. The file is now that.

It is generated from the `.ts` by [`make-m2ts.py`](make-m2ts.py), which only
prepends the TP_extra_header — the 188-byte packets, PIDs and PMT (stream_type
`0x86`) are passed through untouched, so the BluRay/HDMV layout LG's demuxer
needs is preserved. Arrival timestamps are interpolated from the source stream's
own PCRs. Regenerate with:

```sh
./make-m2ts.py DTS-HD-MA-5.1.ts DTS-HD-MA-5.1.m2ts
```

Verified on the dev host after generation:
- `tsdemux` reports `have packetsize detected: 192 bytes` for the `.m2ts` and
  `188 bytes` for the `.ts` — the two cases now take different paths.
- `filesrc ! tsdemux ! dcaparse ! avdec_dca ! audioconvert ! wavenc` yields a
  **byte-identical** WAV from both files (sha256 `52cfe4b0…`), so the wrapping
  does not disturb the audio.

**Do NOT "dedupe" this back to a copy of the `.ts`.**

## Don't trim or re-mux the `.ts` and `.m2ts`

- **No size-trimming.** They used to be cut to 2,444,000 bytes, which is only 0.874 s. That ends
  before the dialogue starts, so the play-by-ear check played background music and stopped
  (reported 2026-07-22). The full length is 3.877 s.
- **No re-muxing with ffmpeg.** Re-encoding the video with `-c:a copy` gives the same 3.88 s in
  1.7 MB, with a bit-identical DTS stream (md5 `241ba06f…`). But on the C5 the patched `tsdemux`
  exposes no audio stream at all from an ffmpeg-muxed TS: `gst-discoverer-1.0` finds
  "audio #2: DTS" in this Blu-ray original and nothing in the ffmpeg one, and the decode fails with
  `not-linked`. Retyping the PMT from `0x82` (DTS core) to `0x86` (DTS-HD MA) doesn't fix it, so
  LG's demuxer needs something else of the Blu-ray layout.

## TrueHD test vector

The same holds for **TrueHD**, with a symptom that is easier to mistake for success:
an ffmpeg-muxed BDAV m2ts carrying TrueHD Atmos 7.1 *is* recognised (LG's demuxer
reports `audio: Dolby TrueHD`) but as **2 channels**, and it decodes to nothing —
ffmpeg does not write the BD PES substream framing the HDMV TrueHD path selects with
`target_pes_substream = 0x72`. A TrueHD `.ts`/`.m2ts` test vector therefore has to be
a genuine disc rip or tsMuxeR output; an ffmpeg mux will produce a false negative.

`TrueHD-5.1.mkv` (TrueHD 5.1, side layout) exercises `matroskademux` + `avdec_truehd`.

The TrueHD sample is MKV on purpose. A BluRay TrueHD track carries an AC-3
substream on the SAME PID, so a .ts case passes by decoding the AC-3 core even
when the TrueHD pad was never exposed -- it would report the patch working when
it is not. Matroska has no such fallback. It is a synthetic 4s 6-channel tone
bed (ffmpeg -c:a truehd), not a clip, because it only has to prove the decoder
runs; channel_layout is 5.1(side), which is what a real TrueHD track negotiates.
