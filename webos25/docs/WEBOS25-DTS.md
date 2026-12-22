# webOS 25: TS container coverage and loudness

Two topics: which DTS and TrueHD `.ts`/`.m2ts` files play, and how the make-up gain and DRC work.
For everything else, start at [`../README.md`](../README.md).

## TS container coverage — which `.ts`/`.m2ts` files actually work

LG's `tsdemux` has a `dts_support` field that defaults to FALSE.
[`build-demux.sh`](../restore/build-demux.sh) turns it on. That gate wraps **five** DTS
recognition sites, and which one a file lands in is decided entirely by its PMT:

| Case in LG's `tsdemux.c` | condition | result |
|---|---|---|
| `ST_BD_AUDIO_DTS`, `_HD`, `_HD_MASTER_AUDIO` | **HDMV programs only** (`program->registration_id == DRF_ID_HDMV`), stream_type 0x82/0x85/0x86 | `audio/x-dts` |
| DVB extension descriptor | DTS-UHD, decoder profile 0 | `audio/x-dtsx` |
| `GST_MTS_DESC_DVB_DTS` | descriptor 0x7B | `audio/x-dts` |
| `DRF_ID_DTS1` and the others | per-stream registration id `DTS1`/`DTS2`/`DTS3`/`DTSH` | `set_caps_for_private_dts()` |
| `ST_PS_AUDIO_DTS` | stream_type **0x8A** | `audio/x-dts` |

Note there is **no bare stream_type path for 0x82 outside an HDMV program**, by
design (see the SCTE warning below). Upstream GStreamer 1.24 has no `dts_support`
field at all — the gate is LG's; the recognition matrix is upstream's, plus LG's
additions (0x82 in the HDMV branch, `DTSH`, and the DVB-DTS/DTS-UHD descriptor
paths). Flipping the gate therefore yields **upstream coverage or better**, never
less.

In the HDMV case LG keeps only PES substream 0x71, the DTS core. `build-demux.sh` removes that
filter, so substream 0x72 with the DTS-HD extension reaches the decoder too.

Measured on a rooted C5 with the self-test pipeline
(`filesrc ! tsdemux name=d d. ! queue ! dtsdec ! audioconvert ! wavenc`), while LG's 0x71 filter
was still in place:

| how the file was muxed | PMT | result |
|---|---|---|
| BluRay disc / tsMuxeR (`restore/testfiles/*.ts`) | HDMV + 0x86 + real 0x71 substream | ✅ 4,230,548 B |
| `ffmpeg -f mpegts` (default) | 0x82, no HDMV registration | ❌ no audio pad, `not-linked` |
| ffmpeg, PMT hand-retyped 0x82 → 0x86 | 0x86, no HDMV registration | ❌ still `not-linked` |
| `ffmpeg -f mpegts -mpegts_m2ts_mode 1` | **HDMV** + 0x82, no substream header | ⚠️ recognised, **44-byte WAV — silent** |
| ffmpeg, PMT hand-retyped 0x82 → **0x8A** | 0x8A | ✅ 4,228,268 B |
| DVB broadcast carrying descriptor 0x7B | 0x06 + DVB DTS descriptor | ✅ per code; untested (no source) |

Two failure modes, two distinct causes:

1. **Default ffmpeg TS gets no audio pad at all.** 0x82/0x85/0x86 are consulted
   *only* inside the HDMV branch, so without the program's HDMV registration
   descriptor nothing claims the stream. This is why retyping to 0x86 does not
   help — the stream_type is irrelevant until the program is HDMV.
2. **`-mpegts_m2ts_mode 1` was recognised but silent.** It *does* enter the HDMV
   branch, where the 0x71 filter dropped every payload, because ffmpeg writes no BluRay
   PES substream header. It has not been measured again without the filter.

**Do NOT "fix" this by adding a non-HDMV 0x82 case.** In LG's own tree,
`gst-plugins-bad/gst-libs/gst/mpegts/gst-scte-section.h`:

```c
GST_MPEGTS_STREAM_TYPE_SCTE_SUBTITLING = 0x82,   /* Subtitling data */
GST_MPEGTS_STREAM_TYPE_SCTE_SIT        = 0x86,   /* Splice Information Table */
```

Outside HDMV those values are SCTE-27 subtitling and SCTE-35 splice information
(ad-insertion signalling, ubiquitous in cable/OTT). Claiming them globally would
route subtitle and splice PIDs into `dtsdec` on live TV — which is exactly why
upstream confines them to HDMV programs. If bare-0x82 DTS files ever show up in
real user reports, the defensible fix is **content-based**: peek the PES payload
for the DTS sync word (`0x7FFE8001` and its variants) before typing an otherwise
unclaimed private stream as DTS. That is real demuxer logic, not a default flip,
and like any demuxer change it is **binary-affecting** — rebuild, verify on a real
webOS-25 TV, re-commit the `.so` in the same change (see
[`.claude/rules/releasing.md`](../../.claude/rules/releasing.md)).

**User-facing guidance:** MKV and MP4 work. For `.ts`/`.m2ts` use tsMuxeR or a
straight disc copy. Avoid `ffmpeg -mpegts_m2ts_mode 1` for DTS, and if
you only have an ffmpeg-muxed `.ts`, remux to MKV with `-c copy`.

**The ffmpeg-mux warning applies to TrueHD too, with a different symptom.** Measured
2026-08-19: an ffmpeg-muxed BDAV m2ts carrying TrueHD Atmos 7.1 *is* recognised —
LG's demuxer exposes `audio: Dolby TrueHD` — but it reports **2 channels** instead of
8 and decodes to **nothing**. ffmpeg does not write the BD PES substream framing that
the HDMV TrueHD path's `target_pes_substream = 0x72` selects, so the substream never
resolves. Same conclusion as DTS: use tsMuxeR or a disc copy, never an ffmpeg mux.

How TrueHD in `.ts`, `.m2ts` and `.mp4` was enabled is in
[Per-codec status](../README.md#per-codec-status).

## Loudness / make-up gain

> **Scope: webOS 25 only, deliberately.** The reason is in
> [`MULTI-MODEL.md` §2.6](MULTI-MODEL.md#26-why-make-up-gain--drc-is-webos-25-only-and-should-stay-that-way).
> Read it before widening that gate.

DTS and TrueHD decoded without this play **noticeably quieter** than LG's native
AAC / AC-3 / Atmos on the same TV. LG's closed native decoders bake in dialnorm/DRC loudness
management; upstream `dtsdec` and stock ffmpeg's `mlpdec` apply **none**. There is no per-stream
DTS DIALNORM parsing here: the fix is a fixed, user-tunable **make-up gain**, not true dialnorm
normalization.

**Mechanism:** each decoder gets a make-up gain (dB) applied to its decoded PCM
immediately **before** the scale/clamp to integer, so the clipping guard still protects the
output:

- **DTS** (`gstdtsdec.c`): a `makeup-gain-db` GObject property. The default is read
  once at decoder init from the config file below, cached as a linear multiplier
  (`gst_dtsdec_apply_makeup_gain_db()`) and applied in the output loop of
  `gst_dtsdec_output_frame()`.
- **TrueHD/MLP**: `build-truehd.sh` applies an inline source patch to ffmpeg
  n4.4.4's `libavcodec/mlpdec.c` before `./configure`. The patch
  reads the config file once at decoder init, caches a linear multiplier
  on `MLPDecodeContext`, and scales the packed PCM output in `output_data()`
  with a saturating S32/S16 clamp. The patch is confined to the mlp/truehd
  translation unit — it cannot touch AAC/AC-3/E-AC-3/ALAC decoding in the
  shared `libgstlibav.so` (see [`TRUEHD-BUILD.md`](../restore/src/TRUEHD-BUILD.md)).

**Config files.** DTS reads `/var/lib/webosbrew/dts25/gain.conf`, TrueHD/MLP reads
`/var/lib/webosbrew/truehd/gain.conf`. The keys, ranges and presets are in the
[tuning runbook](../restore/TUNING-RUNBOOK.md). Both decoders parse them the same way:

- A single ASCII float is the make-up gain in dB. Other lines are `key=value`. `#` comments,
  blank lines and unknown keys are ignored.
- A missing or empty file means **0.0 dB and DRC off** (never fails decode). 0.0 dB is an exact
  linear `1.0`, so gain 0, `drc=off` and `center=0` together are a bit-exact no-op.
- Out-of-range **finite** values clamp to the nearest bound, and so does `±inf`.
- A value that fails to parse **at all, including `nan`**, falls back to that key's default
  instead. Clamping a NaN `center` to its low bound would silently turn a parse failure into a
  −10 dB dialogue **cut**, and a NaN gain into −20 dB. **Known, accepted exception:** the GObject
  *property* setters (`makeup-gain-db`, `center-boost-db`) do land on their low bound for a NaN.
  Only `gst-launch` and the self-test can reach them.
- A change takes effect on the **next playback**. No registry re-init is needed.

**First-run seeding.** `restore/install.sh` (`seed_gain_conf`) and the app's Turn on write a
starting config of **+5.0 dB, `drc=line` 100/100, `center=0.0`** (preset *Medium*) for both
codecs, **only when the file does not already exist**. The maintainer settled on that value
**by ear** on a real C5. So the inert path above applies only if the config was deleted or never
seeded.

**App control:** the app's **Volume** screen sets all of this per codec, with **Louder by**,
**Compression** and **Dialogue boost**, and has an **A/B compare** that measures the difference
in dB. See [`../app/README.md`](../app/README.md#make-up-gain--drc-control).

### Dynamic range compression (DRC) + dialogue boost

The make-up gain above raises everything equally, so it cannot fix a
different problem: native AC-3/E-AC-3/Atmos on this TV sound "managed" —
dialogue rides above effects — while DTS/TrueHD do not. That is not a
guess; it is provable from LG's own kernel driver.

**The evidence.** LG's audio DSP driver (`kdriver/core/aud/common/imc/cmd/`,
from LG's published webOS 25 kernel source, `soc_GO/linux-and-kdriver_paluma-5-*.tar.gz`)
exposes exactly this parameter model:

- `module_cmd_ddc.h` — `DdcCmdSetParam.drc_mode`: **0 = Line (the default)**,
  1 = RF; `drc_cut_scl_factor` and `drc_boost_scl_factor`, both **0–100**.
  Line mode is Dolby's broadcast/Line profile — **DRC is ON by default** for
  Dolby streams on this TV.
- `module_cmd_dts.h` — `DtsCmdSetParam.drc_percent`, **0 (default)–100** →
  **DTS DRC is OFF by default**. LG does not compress DTS even though the
  parameter exists.
- LG's closed `libgstlgaudiodec.so` carries the matching strings
  `LGADEC_DRC_LINE` / `LGADEC_DRC_RF`, `LX_AUD_DECODER_DRC_{OFF,LINE,RF}`,
  `PROP_DOLBY_DRC_MODE`, `PROP_DEFAULT_PRL` — the same off/line/rf enum.
- On the decode side, ffmpeg's `mlpdec.c` (n4.4.4, stock) carries **zero**
  dialnorm/DRC/gain handling — TrueHD has no metadata this path could even
  use.

So native Dolby content is DRC'd by LG's DSP and DTS/TrueHD are not — the
dialogue-vs-effects gap is real and structural, not a mixing artifact. To
close it, both custom decoders generate their own DRC, mirroring LG's
`mode` + `boost%` + `cut%` model. **This mirrors the shape LG documents its
defaults with — it is a documented-style approximation of Dolby's Line/RF
profiles, not Dolby's proprietary compression tables**, and every constant
in it is a tunable, commented value in the decoder source, not a licensed
figure.

**The curve.** Per-block (256 samples) RMS across the full-range channels
only (LFE excluded), converted to dBFS, mapped through a peak-and-decay
compression profile per mode:

| | null band | boost decays to 0 dB at | boost peaks at | cut ratio |
|---|---|---|---|---|
| `line` | −31…−20 dBFS | −85 dBFS | **+12 dB** @ −50.5 dBFS | 2:1, then 20:1 above −10 dBFS |
| `rf`   | −31…−24 dBFS | −85 dBFS | **+16 dB** @ −55.5 dBFS | 2:1, then 20:1 above −14 dBFS |

Below the peak the curve rises at 5:1 up to the cap; between the null band
and the peak it is a gentler 2:1. Unlike a classic compressor, the boost
region does not plateau at the cap all the way down to silence — it
**decays back to 0 dB at −85 dBFS**. That is deliberate: material below
roughly −60 dBFS is room tone and dither, not something meant to be
amplified 12–16 dB, and a held plateau meant a slow fade-out wound the gain
up to the cap so the next loud cue could swell and clip. There is also
**deliberately no silence gate**. Holding the smoothed gain during digital silence
measured *worse*: a hard cut from an established high gain froze at that gain, so
the next cue peaked at −0.42 dBFS instead of −12.01 dBFS with no gate at all. The
boost decay does the wind-up-prevention job without that failure mode.

The target gain is scaled by `drc_boost`/`drc_cut` percentages (mirroring
LG's scale factors) and smoothed one-pole in the dB domain (line: 10 ms
attack / 250 ms release; rf: 5 ms / 150 ms), then applied identically to
every channel — preserving the stereo/surround image — while a *separate*
centre-channel boost (`center`, dB) lifts dialogue specifically. The reference
implementation is the "DRC CORE" block in `gstdtsdec.c` (self-contained plain C, ported
byte-for-byte into the TrueHD `mlpdec.c` patch — see
[`../restore/src/TRUEHD-BUILD.md`](../restore/src/TRUEHD-BUILD.md)).

**Tuning + release runbook:** see
[`../restore/TUNING-RUNBOOK.md`](../restore/TUNING-RUNBOOK.md) for the config format, the presets,
the by-ear tuning procedure and the rebuild → on-device-verify → recommit → tag release
loop required whenever `gstdtsdec.c` or `build-truehd.sh` changes (per
[`.claude/rules/releasing.md`](../../.claude/rules/releasing.md)).
