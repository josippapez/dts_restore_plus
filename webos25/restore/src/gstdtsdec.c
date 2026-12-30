/* GStreamer DTS decoder plugin based on libdtsdec
 * Copyright (C) 2004 Ronald Bultje <rbultje@ronald.bitfreak.net>
 * Copyright (C) 2009 Jan Schmidt <thaytan@noraisin.net>
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Library General Public
 * License as published by the Free Software Foundation; either
 * version 2 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Library General Public License for more details.
 *
 * You should have received a copy of the GNU Library General Public
 * License along with this library; if not, write to the
 * Free Software Foundation, Inc., 51 Franklin St, Fifth Floor,
 * Boston, MA 02110-1301, USA.
 */

/* ==========================================================================
 * webOS 25 DTS-restore patch (four functional changes vs. upstream)
 * --------------------------------------------------------------------------
 * Vendored from gst-plugins-bad 1.22.0 (ext/dts/gstdtsdec.c). Functional
 * changes from upstream:
 *
 * 1. The sink pad template caps below (the GST_STATIC_CAPS string on the
 *    "sink" pad).
 *
 * Upstream:
 *     GST_STATIC_CAPS ("audio/x-dts; audio/x-private1-dts")
 * Patched:
 *     GST_STATIC_CAPS ("audio/x-dts; audio/x-private1-dts; "
 *                      "audio/x-unknown, codec-id=(string)A_DTS")
 *
 * WHY: On webOS 25 (LG C5), matroskademux does NOT tag the DTS track as
 * audio/x-dts. LG ships no DTS decoder, so the MKV DTS track is re-tagged as
 * "audio/x-unknown, codec-id=(string)A_DTS" with the raw DTS bytes preserved.
 * By widening the sink caps to also advertise that exact media type,
 * decodebin/decproxy will autoplug THIS dtsdec directly onto LG's retagged
 * stream — no need to patch matroskademux or any LG library.
 *
 * 2. A user-tunable "makeup-gain-db" property (float, default 0.0 dB =
 *    unity = exact no-op) applied in the float->S32 output conversion loop,
 *    BEFORE the existing integer clamp. The default value is read once at
 *    decoder init from /run/dts25/home/dts25/gain.conf (a single ASCII
 *    dB float; missing/empty/unparseable -> 0.0 dB unity; clamped to
 *    [-20, +20] dB); an explicit property set (e.g. the app self-test)
 *    overrides the config-file value.
 *
 * WHY: DTS plays noticeably quieter than LG's native AAC/AC-3/Atmos decoders
 * on webOS 25 because they bake in dialnorm/DRC that this custom decoder
 * does not apply. See .orchestration/dts-loudness-makeup-gain/EPIC.md
 * (ADR-001) for the full rationale and config-file contract.
 *
 * 3. A signal-driven dynamic range compressor (Dolby Line/RF-style profile,
 *    scaled by boost%/cut% exactly like LG's DSP parameters) plus a separate
 *    front-centre "dialogue" boost, both applied in the same output loop and
 *    both OFF by default. The same gain.conf gained four optional key=value
 *    lines: drc=off|line|rf, drc_boost=0..100, drc_cut=0..100, center=-10..10.
 *    A bare float on its own line still parses as the make-up gain, so
 *    existing config files keep working unchanged.
 *
 * WHY: a fixed make-up gain raises everything equally, so it cannot fix the
 * dialogue-vs-effects balance that LG's DSP gets from Dolby Line-mode DRC on
 * native AC-3/E-AC-3/Atmos. See .orchestration/dts-truehd-drc/EPIC.md for the
 * evidence base (LG kernel driver parameter model) and the binding DSP
 * contract. The DSP math lives in the self-contained "DRC CORE" block below;
 * the TrueHD decoder (ffmpeg mlpdec.c) carries a byte-for-byte port of it.
 *
 * 4. The decode backend is FFmpeg's dca decoder (libavcodec n4.4.4, linked
 *    statically by build.sh) instead of libdca, and parse() frames the core
 *    AND the DTS-HD extension substream (EXSS) that follows it.
 *
 * WHY: libdca decodes only the lossy 5.1 core; the EXSS bytes were dropped as
 * unsynced garbage. FFmpeg's decoder also handles XLL (DTS-HD MA lossless),
 * XBR/X96/XXCH (DTS-HD HRA, 96 kHz, 7.1) and LBR (DTS Express). Output is
 * still S32LE, now up to 8 channels and 192 kHz; lossless streams stay
 * bit-exact through the unity-gain path (24-bit samples are exact in float).
 * ========================================================================== */

/**
 * SECTION:element-dtsdec
 * @title: dtsdec
 *
 * Digital Theatre System (DTS) audio decoder
 *
 * ## Example launch line
 * |[
 * gst-launch-1.0 dvdreadsrc title=1 ! mpegpsdemux ! dtsdec ! audioresample ! audioconvert ! alsasink
 * ]| Play a DTS audio track from a dvd.
 * |[
 * gst-launch-1.0 filesrc location=abc.dts ! dtsdec ! audioresample ! audioconvert ! alsasink
 * ]| Decode a standalone file and play it.
 *
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifdef HAVE_STDINT_H
#include <stdint.h>
#endif

#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <math.h>

#include <gst/gst.h>
#include <gst/audio/audio.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/log.h>
#include <libavutil/mem.h>
#include <libavutil/opt.h>

#include "gstdtsdec.h"
#include "dtsdec-track.h"
#include "truehd-atmos.h"

/* webOS: LG's audiosink accepts only integer PCM (no F32/F64). Every FFmpeg
 * output format is converted to float per DRC block, then to S32LE
 * (native-endian S32 on the LE TV) in the output loop below. */
#define SAMPLE_WIDTH 32
#define SAMPLE_FORMAT GST_AUDIO_NE(S32)
#define SAMPLE_TYPE GST_AUDIO_FORMAT_S32

GST_DEBUG_CATEGORY_STATIC (dtsdec_debug);
#define GST_CAT_DEFAULT (dtsdec_debug)

enum
{
  PROP_0,
  PROP_DRC,
  PROP_MAKEUP_GAIN_DB,
  PROP_DRC_MODE,
  PROP_DRC_BOOST,
  PROP_DRC_CUT,
  PROP_CENTER_BOOST_DB,
  PROP_PASSTHROUGH
};

/* webOS 25 patch: on-device config file (host-specific, so it deliberately
 * lives OUTSIDE the portable DRC CORE block below). */
#define DTS_MAKEUP_GAIN_CONF_PATH "/run/dts25/home/dts25/gain.conf"

/* webOS 25 patch: DTS core passthrough. LG sends every non-Dolby PCM stream to
 * an eARC/ARC or optical receiver as a 2-channel 16-bit copy, so a decoded 5.1 track
 * arrives as stereo. Packed as IEC 61937 into that 16-bit stereo stream, the
 * DTS core gets through bit-exact for video playback (owner-tested on a G2 with
 * a Denon receiver, and over optical on a UA73: the receiver showed DTS). Opt-in by the marker file; the
 * boot hook's watcher keeps SOUND_OUTPUT as "<watcher pid> <soundOutput>
 * <soundOutputDigital>". A bitstream played on speakers is loud noise, so a
 * missing file, a dead watcher or any other output means decode as usual. */
#define DTS_PASSTHROUGH_MARKER "/run/dts25/home/dts25/passthrough"
#ifndef DTS_DECODE_MARKER
#define DTS_DECODE_MARKER "/run/dts25/home/dts25/decode-dts"
#define DTS_RX_NODTS_MARKER "/run/dts25/home/dts25/rx-no-dts"
#define DTS_MULTICH_MARKER "/run/dts25/home/dts25/multich"
#endif
#ifndef DTS_TRY_PLAIN_MARKER
#define DTS_TRY_PLAIN_MARKER "/run/dts25/home/dts25/try-plain-dts"
#endif
#define DTS_PASSTHROUGH_RECHECK_US (G_USEC_PER_SEC)
/* Opt-in (More settings, "TrueHD on LG's own route", issue #101): while this
 * exists when truehdmat starts, TrueHD takes the native ES route on any sink,
 * as the boot's native-es marker does for every codec on the verified build.
 * DTS keeps its route. */
#ifndef TRUEHD_NATIVE_ES_MARKER
#define TRUEHD_NATIVE_ES_MARKER "/run/dts25/home/dts25/truehd-native-es"
#endif

/* Full DTS-HD/TrueHD uses FFmpeg packing and LG-managed eARC routing. */
#define DTS_HD_RATE 768000
/* burst header (8) + DTS-HD start code (10), then the 16-bit BE frame length */
#define DTS_HD_LEN_OFFSET 18
/* lgaudiosink: bit 21 of the buffer flags selects LGAO_DATA_ES */
#define LGAO_BUFFER_FLAG_ES (1u << 21)

/* webOS 25 patch: the DRC CORE parses ASCII floats through this hook so it
 * stays locale-independent without depending on GLib. Inside the plugin that
 * means GLib's g_ascii_strtod(); the host unit test and the ffmpeg port
 * substitute the C library's strtod() in the "C" locale. */
#define DTS_DRC_STRTOD(nptr, endptr) g_ascii_strtod ((nptr), (endptr))

/*<<<DRC-CORE-BEGIN>>>*/
/* ==========================================================================
 * BEGIN DRC CORE
 * --------------------------------------------------------------------------
 * REFERENCE IMPLEMENTATION of the epic's DSP + config contract
 * (.orchestration/dts-truehd-drc/EPIC.md). Everything between the BEGIN/END
 * markers is deliberately dependency-free: plain C using only <math.h>,
 * <stdio.h>, <stdlib.h> and <string.h>, no GLib/GStreamer/libdca types. That
 * lets it be lifted verbatim into ffmpeg's mlpdec.c for the TrueHD decoder,
 * and lets webos25/restore/src/test/run-tests.sh extract everything between
 * the DRC-CORE-BEGIN / DRC-CORE-END marker comments and unit-test the exact
 * shipped code instead of a copy of it. Keep the two decoders in sync: change
 * the math HERE, then re-port.
 *
 * Cost model (target is armel soft-float, 5.1 @ 48 kHz):
 *   per block (256 samples): 1x log10f (detector) + 1x powf (dB->linear),
 *                            plus 2x expf only when mode/sample-rate changes.
 *   per sample:              1 float add (gain ramp) + 1 float multiply.
 * No transcendental and no double ever enters the per-sample path.
 * ========================================================================== */

/* ---- DRC modes (mirror LG's LX_AUD_DECODER_DRC_{OFF,LINE,RF}) ---------- */
#define DTS_DRC_MODE_OFF   0
#define DTS_DRC_MODE_LINE  1
#define DTS_DRC_MODE_RF    2

/* ---- ALL TUNABLE CONSTANTS LIVE IN THIS ONE BLOCK ---------------------- */

/* Decoder block size the detector/smoother run at (one libdca dca_block).
 * PORTING NOTE: the host code below this block still writes 256 literally
 * where upstream gstdtsdec.c already hardcoded it (buffer sizing, the output
 * loop). The MLP block size is NOT 256, so the mlpdec.c port must route every
 * one of those uses through this macro. */
#define DTS_DRC_BLOCK_SAMPLES 256

/* Detector output bounds. The floor keeps digital silence off -inf dBFS; the
 * ceiling bounds an over-range or non-finite block. Both matter for more than
 * tidiness: the smoother is stateful, so a single NaN or +inf level would
 * poison drc_smoothed_db for the rest of the stream (only _start() clears it)
 * and every later sample would convert from a NaN double. */
#define DTS_DRC_LEVEL_FLOOR_DB (-90.0f)
#define DTS_DRC_LEVEL_CEIL_DB (20.0f)

/* NOTE — there is deliberately NO silence gate here (epic amendment F retired
 * the one that used to live at this spot, and amendment E with it). Every
 * job it did is now covered elsewhere, and it made the worst case worse:
 *   - wind-up over quiet passages: handled by the boost decay in the curve
 *     below, which already targets 0 dB at -85 dBFS and lower;
 *   - non-finite levels: handled by dts_drc_level_dbfs()'s floor, which maps
 *     NaN to -90 dBFS (hence 0 dB of gain) before anything else sees it;
 *   - hard cut from an established high gain: a gate actively HURT this. It
 *     froze the pre-cut gain, so the next cue peaked at -0.42 dBFS — against
 *     -12.01 dBFS with no gate. Releasing normally is the correct response.
 * Do not reintroduce one in the mlpdec.c port. */

/* Config value ranges + defaults (epic "Config contract"). */
#define DTS_MAKEUP_GAIN_DB_MIN (-20.0f)
#define DTS_MAKEUP_GAIN_DB_MAX (20.0f)
#define DTS_DRC_PCT_MIN (0.0f)
#define DTS_DRC_PCT_MAX (100.0f)
#define DTS_DRC_CENTER_DB_MIN (-10.0f)
#define DTS_DRC_CENTER_DB_MAX (10.0f)

#define DTS_DRC_DEFAULT_GAIN_DB (0.0f)
#define DTS_DRC_DEFAULT_MODE DTS_DRC_MODE_OFF
#define DTS_DRC_DEFAULT_BOOST_PCT (100.0f)
#define DTS_DRC_DEFAULT_CUT_PCT (100.0f)
#define DTS_DRC_DEFAULT_CENTER_DB (0.0f)

/* Static compression curve + smoothing, one profile per mode.
 *
 * The shape follows the publicly documented structure of Dolby's Line/RF
 * profiles (null band, 2:1 early boost/cut regions, a steep max-boost region
 * at the bottom and a 20:1 limiting region at the top). These are a
 * documented-style APPROXIMATION chosen to mirror LG's DSP behaviour — they
 * are NOT Dolby's proprietary tables, and they are meant to be retuned here.
 *
 * Breakpoints, referenced to dBFS (from the epic's DSP contract). Read the
 * boost side left-to-right as rising level: the boost decays in from 0 dB at
 * -85, peaks, then falls away through the null band into the cuts.
 *   line: 0 dB <= -85 | decay -85..-50.5 | PEAK +12 at -50.5
 *         | 5:1 -50.5..-43 | 2:1 boost -43..-31 | null -31..-20
 *         | 2:1 cut -20..-10 | 20:1 cut > -10
 *   rf:   0 dB <= -85 | decay -85..-55.5 | PEAK +16 at -55.5
 *         | 5:1 -55.5..-43 | 2:1 boost -43..-31 | null -31..-24
 *         | 2:1 cut -24..-14 | 20:1 cut > -14
 * The two peak levels are derived, not stored — see the amendment D note below.
 *
 * maxboost_ratio is 5:1 (epic amendment A). The epic's original table gave the
 * region below -43 dBFS only as "boost, capped at +N dB" with no ratio, and
 * the 2:1 segment above it reaches just +6 dB at -43, so a steeper ratio is
 * needed for the cap to be reachable at all. 5:1 is a project choice, not a
 * Dolby figure; it keeps the curve continuous with the 2:1 segment.
 *
 * BOOST DECAY (epic amendment D) — the boost region PEAKS and then declines
 * linearly back to 0 dB at boost_zero_db, instead of holding the cap all the
 * way down to the detector floor:
 *
 *   line: +12 dB peak at -50.5 dBFS -> 0 dB at -85 dBFS
 *   rf:   +16 dB peak at -55.5 dBFS -> 0 dB at -85 dBFS
 *
 * Both peak levels are DERIVED, not stored: they are simply where the 5:1
 * ramp reaches max_boost_db, so retuning the cap or the ratio moves them
 * automatically and the curve stays continuous by construction.
 *
 * WHY the decay: material below roughly -60 dBFS is room tone, tape hiss and
 * dither — amplifying that by 12-20 dB was never the intent, and a plateau
 * held all the way down to the detector floor meant a slow fade-out wound the
 * gain up to the cap, so the next loud cue swelled and clipped. With the decay,
 * quiet-but-real material still gets the full boost while near-silence returns
 * toward unity, so a fade cannot wind up. This is also the ONLY thing standing
 * between a quiet passage and a swollen cue — see the amendment F note above.
 * rf's cap is +16 rather than +20 for the same reason: +20 dB was the dominant
 * term in the worst-case clip and is more than this use case needs.
 *
 * Retune here — and re-port to mlpdec.c if you do. TWO INVARIANTS keep the
 * curve continuous; both are easy to break by eye, so they are spelled out:
 *
 *   1. maxboost_ratio MUST be > 1. At exactly 1 the rise slope is 0 and the
 *      peak derivation divides by zero. The OFF row below holds ratio 1.0 and
 *      is safe ONLY because dts_drc_target_gain_db() returns early for any
 *      mode that is not LINE or RF — a port MUST keep that guard.
 *   2. max_boost_db must stay inside
 *        knee_boost < max_boost_db
 *                   < knee_boost + (maxboost_knee_db - boost_zero_db) * slope
 *      where knee_boost is the +6 dB the 2:1 segment reaches at -43 dBFS and
 *      slope is 1 - 1/maxboost_ratio. With the pinned constants that is
 *      6 < cap < 39.6 dB. Below it, the cap sits under the knee and the curve
 *      steps at -43; above it, the peak falls past boost_zero_db, the decay
 *      leg vanishes and the curve steps at -85.
 *
 * The detector MUST stay feed-forward. This curve is unimodal, so two input
 * levels can map to the same gain; that is harmless here because the detector
 * reads the decoded samples before any gain is applied. A port that measured
 * post-gain samples could limit-cycle on the decay leg.
 *
 * Smoothing time constants (one-pole, dB domain, per block):
 *   line: attack 10 ms / release 250 ms;  rf: attack 5 ms / release 150 ms. */
typedef struct
{
  float boost_knee_db;          /* lower edge of the null band            */
  float boost_ratio;            /* n:1 over maxboost_knee_db..boost_knee_db */
  float maxboost_knee_db;       /* below this the steeper max-boost region */
  float maxboost_ratio;
  float max_boost_db;           /* peak positive gain (cap)               */
  float boost_zero_db;          /* boost decays back to 0 dB here         */
  float cut_knee_db;            /* upper edge of the null band            */
  float cut_ratio;              /* n:1 over cut_knee_db..hardcut_knee_db  */
  float hardcut_knee_db;
  float hardcut_ratio;          /* n:1 above hardcut_knee_db (limiting)   */
  float attack_ms;
  float release_ms;
} DtsDrcProfile;

static const DtsDrcProfile dts_drc_profiles[3] = {
  /* [DTS_DRC_MODE_OFF] never evaluated; kept so the array is mode-indexed. */
  {0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, 0.0f},
  /* [DTS_DRC_MODE_LINE] */
  {-31.0f, 2.0f, -43.0f, 5.0f, 12.0f, -85.0f, -20.0f, 2.0f, -10.0f, 20.0f,
      10.0f, 250.0f},
  /* [DTS_DRC_MODE_RF] */
  {-31.0f, 2.0f, -43.0f, 5.0f, 16.0f, -85.0f, -24.0f, 2.0f, -14.0f, 20.0f,
      5.0f, 150.0f}
};

/* ---- END OF TUNABLE CONSTANTS ------------------------------------------ */

/* Locale-independent ASCII float parse; see the DTS_DRC_STRTOD note above. */
#ifndef DTS_DRC_STRTOD
#define DTS_DRC_STRTOD(nptr, endptr) strtod ((nptr), (endptr))
#endif

/* User settings as read from the config file / GObject properties. */
typedef struct
{
  float gain_db;                /* make-up gain, dB (legacy bare float)   */
  int drc_mode;                 /* DTS_DRC_MODE_*                         */
  float drc_boost_pct;          /* 0..100                                 */
  float drc_cut_pct;            /* 0..100                                 */
  float center_db;              /* -10..+10 dB                            */
} DtsDrcConfig;

/* NaN-safe by construction. The obvious `if (v > hi) ... if (v < lo) ...` form
 * is NOT: every comparison against NaN is false, so a NaN sailed through both
 * tests untouched and reached the DSP, where (gint32) NaN is undefined
 * behaviour and a NaN gain poisons the stateful smoother for the rest of the
 * stream. Testing `!(v > lo)` first inverts that — the predicate is TRUE for
 * NaN — so NaN lands on lo. Same reasoning as the detector floor's inverted
 * comparison; that path was hardened, this one was not. +/-inf are ordered and
 * clamp to hi/lo as before, and every finite value is unaffected (v == lo
 * returns lo, which is v). */
static float
dts_drc_clampf (float v, float lo, float hi)
{
  if (!(v > lo))
    return lo;
  if (v > hi)
    return hi;
  return v;
}

/* ASCII-only, locale-independent case-insensitive string equality. */
static int
dts_drc_ascii_ieq (const char *a, const char *b)
{
  while (*a != '\0' && *b != '\0') {
    char ca = *a++;
    char cb = *b++;

    if (ca >= 'A' && ca <= 'Z')
      ca = (char) (ca - 'A' + 'a');
    if (cb >= 'A' && cb <= 'Z')
      cb = (char) (cb - 'A' + 'a');
    if (ca != cb)
      return 0;
  }
  return (*a == '\0' && *b == '\0');
}

static int
dts_drc_mode_from_string (const char *s)
{
  if (s != NULL) {
    if (dts_drc_ascii_ieq (s, "line"))
      return DTS_DRC_MODE_LINE;
    if (dts_drc_ascii_ieq (s, "rf"))
      return DTS_DRC_MODE_RF;
  }
  /* "off" and anything unrecognised -> the default, which is off. */
  return DTS_DRC_MODE_OFF;
}

static const char *
dts_drc_mode_to_string (int mode)
{
  if (mode == DTS_DRC_MODE_LINE)
    return "line";
  if (mode == DTS_DRC_MODE_RF)
    return "rf";
  return "off";
}

/* ------------------------------------------------------------------------
 * 1. Level detector — per block, full-range channels only (LFE excluded).
 * ---------------------------------------------------------------------- */

/* Sum of squares over a planar [nch][nsamples] float buffer, skipping channel
 * skip_ch (pass -1 for none — that is how LFE is kept out of the detector).
 * *count_out receives the number of samples actually summed. */
static float
dts_drc_sum_squares (const float *planar, int nch, int nsamples, int skip_ch,
    int *count_out)
{
  float sum = 0.0f;
  int count = 0;
  int c, n;

  for (c = 0; c < nch; c++) {
    const float *p;

    if (c == skip_ch)
      continue;
    p = planar + c * nsamples;
    for (n = 0; n < nsamples; n++)
      sum += p[n] * p[n];
    count += nsamples;
  }

  *count_out = count;
  return sum;
}

/* Block RMS as dBFS. Uses 10*log10(mean square) == 20*log10(rms), so this
 * costs ONE log10f per block and no sqrtf. Floored at DTS_DRC_LEVEL_FLOOR_DB
 * so digital silence cannot produce -inf. */
static float
dts_drc_level_dbfs (float sum_sq, int count)
{
  float mean_sq, level_db;

  if (count <= 0 || sum_sq <= 0.0f)
    return DTS_DRC_LEVEL_FLOOR_DB;

  mean_sq = sum_sq / (float) count;
  level_db = 10.0f * log10f (mean_sq);

  /* Bound the result on BOTH sides, and note the inverted comparison: it is
   * what makes this NaN-safe. `NaN < floor` is false, so the obvious form
   * would return NaN, and because the smoother is stateful a single bad
   * sample would then poison drc_smoothed_db for the whole stream. */
  if (!(level_db > DTS_DRC_LEVEL_FLOOR_DB))
    return DTS_DRC_LEVEL_FLOOR_DB;
  return (level_db > DTS_DRC_LEVEL_CEIL_DB) ? DTS_DRC_LEVEL_CEIL_DB :
      level_db;
}

/* ------------------------------------------------------------------------
 * 2. Static curve — input level (dBFS) -> target gain (dB).
 * ---------------------------------------------------------------------- */
static float
dts_drc_target_gain_db (int mode, float level_dbfs)
{
  const DtsDrcProfile *p;
  float gain_db;

  if (mode != DTS_DRC_MODE_LINE && mode != DTS_DRC_MODE_RF)
    return 0.0f;
  p = &dts_drc_profiles[mode];

  if (level_dbfs > p->hardcut_knee_db) {
    /* limiting region: full 2:1 cut across the early-cut band, then n:1 */
    gain_db = -((p->hardcut_knee_db - p->cut_knee_db)
        * (1.0f - 1.0f / p->cut_ratio)
        + (level_dbfs - p->hardcut_knee_db)
        * (1.0f - 1.0f / p->hardcut_ratio));
  } else if (level_dbfs > p->cut_knee_db) {
    /* early-cut region */
    gain_db = -((level_dbfs - p->cut_knee_db) * (1.0f - 1.0f / p->cut_ratio));
  } else if (level_dbfs >= p->boost_knee_db) {
    /* null band — the whole point of the profile: leave dialogue alone */
    gain_db = 0.0f;
  } else if (level_dbfs >= p->maxboost_knee_db) {
    /* boost region */
    gain_db = (p->boost_knee_db - level_dbfs) * (1.0f - 1.0f / p->boost_ratio);
  } else {
    /* Max-boost region: rise at maxboost_ratio up to the cap, then DECAY
     * linearly back to 0 dB at boost_zero_db (amendment D). */
    float knee_boost = (p->boost_knee_db - p->maxboost_knee_db)
        * (1.0f - 1.0f / p->boost_ratio);
    float rise_slope = 1.0f - 1.0f / p->maxboost_ratio;
    /* Where the rise reaches the cap. Derived, so the curve is continuous by
     * construction however the cap or the ratio is retuned. */
    float peak_level_db = p->maxboost_knee_db
        - (p->max_boost_db - knee_boost) / rise_slope;

    if (level_dbfs >= peak_level_db) {
      gain_db = knee_boost + (p->maxboost_knee_db - level_dbfs) * rise_slope;
      if (gain_db > p->max_boost_db)
        gain_db = p->max_boost_db;
    } else if (level_dbfs > p->boost_zero_db) {
      /* Decay leg. Reaching this branch requires
       * boost_zero_db < level_dbfs < peak_level_db, which already implies
       * peak_level_db > boost_zero_db — so the divisor cannot be zero. */
      gain_db = p->max_boost_db * (level_dbfs - p->boost_zero_db)
          / (peak_level_db - p->boost_zero_db);
    } else {
      gain_db = 0.0f;
    }
  }

  return gain_db;
}

/* ------------------------------------------------------------------------
 * 3. Scale by boost%/cut% — mirrors LG's drc_boost_scl_factor /
 *    drc_cut_scl_factor (both 0..100).
 * ---------------------------------------------------------------------- */
static float
dts_drc_scale_gain_db (float gain_db, float boost_pct, float cut_pct)
{
  if (gain_db > 0.0f)
    return gain_db * (boost_pct * 0.01f);
  return gain_db * (cut_pct * 0.01f);
}

/* ------------------------------------------------------------------------
 * 4. Smoothing — one-pole in the dB domain, stepped once per block.
 * ---------------------------------------------------------------------- */

/* One-pole coefficient for a time constant of tau_ms, stepped every
 * block_period_s seconds. Only ever called when mode or sample rate changes,
 * so its expf() is not on the per-block path. */
static float
dts_drc_smooth_coef (float tau_ms, float block_period_s)
{
  float tau_s = tau_ms * 0.001f;

  if (tau_s <= 0.0f || block_period_s <= 0.0f)
    return 1.0f;
  return 1.0f - expf (-block_period_s / tau_s);
}

/* Attack when the target gain falls (signal got louder), release when it
 * rises. Pure arithmetic — no transcendental. */
static float
dts_drc_smooth_step (float smoothed_db, float target_db, float attack_coef,
    float release_coef)
{
  float coef;

  /* Self-recovering. This is the only stateful DSP here, so a NaN that ever
   * reached it would be an ABSORBING state: NaN compares false, takes the
   * release branch, and `smoothed + coef * (target - NaN)` is NaN again — on
   * every channel, on every later block, until _start()/flush. The clamp and
   * config hardening should make that unreachable; this makes it recoverable
   * regardless, by snapping to the next finite target instead of tracking
   * towards it. `smoothed_db != smoothed_db` is true for NaN only. */
  if (smoothed_db != smoothed_db)
    return target_db;

  coef = (target_db < smoothed_db) ? attack_coef : release_coef;

  return smoothed_db + coef * (target_db - smoothed_db);
}

/* dB -> linear, once per block. Exactly 1.0f at 0 dB (no powf rounding), which
 * is what makes the "no DRC" state an exact multiply-by-one. */
static float
dts_drc_db_to_linear (float db)
{
  return (db == 0.0f) ? 1.0f : powf (10.0f, db * (1.0f / 20.0f));
}

/* ------------------------------------------------------------------------
 * 5. Config file — epic "Config contract".
 *    - a bare float on its own line  -> make-up gain dB (legacy format)
 *    - key=value lines               -> drc / drc_boost / drc_cut / center
 *    - '#' comments and blank lines ignored, unknown keys ignored
 *    - unparseable value -> that key's default; out-of-range -> clamped
 *    - a missing or unreadable file is not an error: defaults are used
 * ---------------------------------------------------------------------- */
static void
dts_drc_config_defaults (DtsDrcConfig * cfg)
{
  cfg->gain_db = DTS_DRC_DEFAULT_GAIN_DB;
  cfg->drc_mode = DTS_DRC_DEFAULT_MODE;
  cfg->drc_boost_pct = DTS_DRC_DEFAULT_BOOST_PCT;
  cfg->drc_cut_pct = DTS_DRC_DEFAULT_CUT_PCT;
  cfg->center_db = DTS_DRC_DEFAULT_CENTER_DB;
}

static char *
dts_drc_lstrip (char *s)
{
  while (*s == ' ' || *s == '\t')
    s++;
  return s;
}

static void
dts_drc_rstrip (char *s)
{
  size_t n = strlen (s);

  while (n > 0) {
    char c = s[n - 1];

    if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
      break;
    s[--n] = '\0';
  }
}

/* 1 + *out set (clamped) when val starts with a parseable ASCII float,
 * 0 otherwise (caller keeps that setting's default). */
static int
dts_drc_parse_clamped (const char *val, float lo, float hi, float *out)
{
  char *end = NULL;
  double parsed = DTS_DRC_STRTOD (val, &end);

  /* strtod() accepts "nan"/"NaN"/"nan(chars)" — and this is reachable: the
   * companion app writes the config from JavaScript, where String(NaN) is
   * exactly "NaN". A NaN is not an out-of-range NUMBER, so the contract's
   * "out-of-range -> clamp" rule has no meaning for it (clamping needs an
   * ordering); treat it as unparseable and let the caller keep that key's
   * default. `parsed != parsed` is true for NaN only, so +/-inf still clamp. */
  if (end == val || parsed != parsed)
    return 0;
  *out = dts_drc_clampf ((float) parsed, lo, hi);
  return 1;
}

/* Apply one config line to cfg. *have_gain guards the legacy bare float so
 * the FIRST one wins (matching the pre-DRC reader, which stopped at it). */
static void
dts_drc_config_parse_line (DtsDrcConfig * cfg, char *line, int *have_gain)
{
  char *p, *eq, *key, *val;

  p = dts_drc_lstrip (line);
  if (*p == '\0' || *p == '\n' || *p == '\r' || *p == '#')
    return;

  eq = strchr (p, '=');
  if (eq != NULL) {
    key = p;
    *eq = '\0';
    val = dts_drc_lstrip (eq + 1);
    dts_drc_rstrip (key);
    dts_drc_rstrip (val);

    if (dts_drc_ascii_ieq (key, "drc")) {
      cfg->drc_mode = dts_drc_mode_from_string (val);
    } else if (dts_drc_ascii_ieq (key, "drc_boost")) {
      if (!dts_drc_parse_clamped (val, DTS_DRC_PCT_MIN, DTS_DRC_PCT_MAX,
              &cfg->drc_boost_pct))
        cfg->drc_boost_pct = DTS_DRC_DEFAULT_BOOST_PCT;
    } else if (dts_drc_ascii_ieq (key, "drc_cut")) {
      if (!dts_drc_parse_clamped (val, DTS_DRC_PCT_MIN, DTS_DRC_PCT_MAX,
              &cfg->drc_cut_pct))
        cfg->drc_cut_pct = DTS_DRC_DEFAULT_CUT_PCT;
    } else if (dts_drc_ascii_ieq (key, "center")) {
      if (!dts_drc_parse_clamped (val, DTS_DRC_CENTER_DB_MIN,
              DTS_DRC_CENTER_DB_MAX, &cfg->center_db))
        cfg->center_db = DTS_DRC_DEFAULT_CENTER_DB;
    }
    /* unknown key -> ignored, so newer config files stay readable */
    return;
  }

  if (!*have_gain && dts_drc_parse_clamped (p, DTS_MAKEUP_GAIN_DB_MIN,
          DTS_MAKEUP_GAIN_DB_MAX, &cfg->gain_db))
    *have_gain = 1;
}

/* Never fails: cfg always comes back fully populated. */
static void
dts_drc_config_read_file (const char *path, DtsDrcConfig * cfg)
{
  FILE *f;
  char line[256];
  int have_gain = 0;

  dts_drc_config_defaults (cfg);

  f = fopen (path, "r");
  if (f == NULL)
    return;

  while (fgets (line, sizeof (line), f) != NULL)
    dts_drc_config_parse_line (cfg, line, &have_gain);

  fclose (f);
}

/* ==========================================================================
 * END DRC CORE
 * ========================================================================== */
/*<<<DRC-CORE-END>>>*/

/* webOS 25 patch: sink caps widened to also accept LG's retagged raw DTS
 * ("audio/x-unknown, codec-id=(string)A_DTS"). See file header for rationale. */
static GstStaticPadTemplate sink_factory = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-dts; audio/x-private1-dts; audio/x-unknown, codec-id=(string)A_DTS")
    );

static GstStaticPadTemplate src_factory = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-raw, "
        "format = (string) { " SAMPLE_FORMAT ", " GST_AUDIO_NE (S16) " }, "
        "layout = (string) interleaved, "
        "rate = (int) [ 4000, 192000 ], " "channels = (int) [ 1, 16 ]")
    );



static gboolean gst_dtsdec_start (GstAudioDecoder * dec);
static gboolean gst_dtsdec_stop (GstAudioDecoder * dec);
static gboolean gst_dtsdec_set_format (GstAudioDecoder * bdec, GstCaps * caps);
static GstFlowReturn gst_dtsdec_parse (GstAudioDecoder * dec,
    GstAdapter * adapter, gint * offset, gint * length);
static GstFlowReturn gst_dtsdec_handle_frame (GstAudioDecoder * dec,
    GstBuffer * buffer);
static gboolean gst_dtsdec_sink_event (GstAudioDecoder * dec, GstEvent * event);

static GstFlowReturn gst_dtsdec_chain (GstPad * pad, GstObject * parent,
    GstBuffer * buf);

static void gst_dtsdec_set_property (GObject * object, guint prop_id,
    const GValue * value, GParamSpec * pspec);
static void gst_dtsdec_get_property (GObject * object, guint prop_id,
    GValue * value, GParamSpec * pspec);
static gboolean dtsdec_element_init (GstPlugin * plugin);

/* webOS 25 patch: make-up gain / DRC / centre-boost helpers (see file header
 * + EPIC). The DSP itself lives in the DRC CORE block above; these only bind
 * it to the GObject instance. */
static void gst_dtsdec_apply_makeup_gain_db (GstDtsDec * dts, gfloat gain_db);
static void gst_dtsdec_apply_center_boost_db (GstDtsDec * dts, gfloat boost_db);
static void gst_dtsdec_drc_reset (GstDtsDec * dts);
static void gst_dtsdec_drc_update_coefs (GstDtsDec * dts);
static void gst_dtsdec_hd_close (GstDtsDec * dts);

G_DEFINE_TYPE (GstDtsDec, gst_dtsdec, GST_TYPE_AUDIO_DECODER);
GST_ELEMENT_REGISTER_DEFINE_CUSTOM (dtsdec, dtsdec_element_init);

static void
gst_dtsdec_class_init (GstDtsDecClass * klass)
{
  GObjectClass *gobject_class;
  GstElementClass *gstelement_class;
  GstAudioDecoderClass *gstbase_class;

  gobject_class = (GObjectClass *) klass;
  gstelement_class = (GstElementClass *) klass;
  gstbase_class = (GstAudioDecoderClass *) klass;

  gobject_class->set_property = gst_dtsdec_set_property;
  gobject_class->get_property = gst_dtsdec_get_property;

  gst_element_class_add_static_pad_template (gstelement_class, &sink_factory);
  gst_element_class_add_static_pad_template (gstelement_class, &src_factory);
  gst_element_class_set_static_metadata (gstelement_class, "DTS audio decoder",
      "Codec/Decoder/Audio",
      "Decodes DTS audio streams",
      "Jan Schmidt <thaytan@noraisin.net>, "
      "Ronald Bultje <rbultje@ronald.bitfreak.net>");

  gstbase_class->start = GST_DEBUG_FUNCPTR (gst_dtsdec_start);
  gstbase_class->stop = GST_DEBUG_FUNCPTR (gst_dtsdec_stop);
  gstbase_class->set_format = GST_DEBUG_FUNCPTR (gst_dtsdec_set_format);
  gstbase_class->parse = GST_DEBUG_FUNCPTR (gst_dtsdec_parse);
  gstbase_class->handle_frame = GST_DEBUG_FUNCPTR (gst_dtsdec_handle_frame);
  gstbase_class->sink_event = GST_DEBUG_FUNCPTR (gst_dtsdec_sink_event);

  /**
   * GstDtsDec::drc
   *
   * Set to true to apply the recommended DTS dynamic range compression
   * to the audio stream. Dynamic range compression makes loud sounds
   * softer and soft sounds louder, so you can more easily listen
   * to the stream without disturbing other people.
   *
   * webOS 25 patch: accepted but has no effect. It drove libdca's in-stream
   * DRC; FFmpeg's dca decoder does not apply that metadata. Use drc-mode.
   */
  g_object_class_install_property (G_OBJECT_CLASS (klass), PROP_DRC,
      g_param_spec_boolean ("drc", "Dynamic Range Compression",
          "Use Dynamic Range Compression", FALSE,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  /**
   * GstDtsDec::makeup-gain-db
   *
   * webOS 25 patch: user-tunable make-up gain, in dB, applied to the
   * decoded PCM output (before the final S32 clamp). Default 0.0 dB is
   * unity — an exact no-op matching upstream behaviour. The default is
   * read once at decoder init from /run/dts25/home/dts25/gain.conf;
   * setting this property explicitly (e.g. the app self-test) overrides
   * that file value. Clamped to [-20.0, +20.0] dB.
   */
  g_object_class_install_property (G_OBJECT_CLASS (klass), PROP_MAKEUP_GAIN_DB,
      g_param_spec_float ("makeup-gain-db", "Make-up Gain (dB)",
          "User-tunable make-up gain in dB applied to decoded PCM output",
          DTS_MAKEUP_GAIN_DB_MIN, DTS_MAKEUP_GAIN_DB_MAX, 0.0,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  /**
   * GstDtsDec::drc-mode
   *
   * webOS 25 patch: dynamic range compression profile — "off" (default),
   * "line" (Dolby Line-mode-style, what LG's DSP applies to native Dolby
   * streams) or "rf" (heavier, night-listening). Unrecognised values mean
   * "off". Defaults come from /run/dts25/home/dts25/gain.conf ("drc=");
   * setting this property overrides the file value.
   *
   * Note this is distinct from #GstDtsDec:drc, which used to toggle libdca's
   * own in-stream dynamic-range metadata and is now a no-op.
   */
  g_object_class_install_property (G_OBJECT_CLASS (klass), PROP_DRC_MODE,
      g_param_spec_string ("drc-mode", "DRC Mode",
          "Dynamic range compression profile: \"off\", \"line\" or \"rf\"",
          "off", G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  /**
   * GstDtsDec::drc-boost
   *
   * webOS 25 patch: percentage of the DRC curve's boost (positive gain) that
   * is actually applied — mirrors LG's drc_boost_scl_factor. 0 disables
   * boosting, 100 (default) applies the full curve. Config key "drc_boost".
   */
  g_object_class_install_property (G_OBJECT_CLASS (klass), PROP_DRC_BOOST,
      g_param_spec_float ("drc-boost", "DRC Boost Scale (%)",
          "Percentage of the DRC curve's boost that is applied",
          DTS_DRC_PCT_MIN, DTS_DRC_PCT_MAX, DTS_DRC_DEFAULT_BOOST_PCT,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  /**
   * GstDtsDec::drc-cut
   *
   * webOS 25 patch: percentage of the DRC curve's cut (negative gain) that is
   * actually applied — mirrors LG's drc_cut_scl_factor. 0 disables cutting,
   * 100 (default) applies the full curve. Config key "drc_cut".
   */
  g_object_class_install_property (G_OBJECT_CLASS (klass), PROP_DRC_CUT,
      g_param_spec_float ("drc-cut", "DRC Cut Scale (%)",
          "Percentage of the DRC curve's cut that is applied",
          DTS_DRC_PCT_MIN, DTS_DRC_PCT_MAX, DTS_DRC_DEFAULT_CUT_PCT,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  /**
   * GstDtsDec::center-boost-db
   *
   * webOS 25 patch: extra gain in dB applied to the front-centre channel only
   * (the dialogue lift). Default 0.0 dB is an exact no-op. Has no effect on
   * layouts without a discrete front-centre channel — stereo, 2F1R, 2F2R, and
   * 4F2R (which has FRONT_LEFT/RIGHT_OF_CENTER but no FRONT_CENTER). Mono is
   * deliberately excluded too: lifting the only channel is just make-up gain,
   * which #GstDtsDec:makeup-gain-db already provides. Config key "center".
   */
  g_object_class_install_property (G_OBJECT_CLASS (klass),
      PROP_CENTER_BOOST_DB,
      g_param_spec_float ("center-boost-db", "Centre Boost (dB)",
          "Extra gain in dB applied to the front-centre (dialogue) channel",
          DTS_DRC_CENTER_DB_MIN, DTS_DRC_CENTER_DB_MAX,
          DTS_DRC_DEFAULT_CENTER_DB,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  /**
   * GstDtsDec::passthrough
   *
   * webOS 25 patch: 0 = always decode, 1 (default) = pass the DTS core through
   * as IEC 61937 when the opt-in marker exists and the TV sends sound to an
   * ARC/eARC or optical receiver (Pass Through or Auto), 2 = always pass through (testing only:
   * on speakers it is loud noise).
   */
  g_object_class_install_property (G_OBJECT_CLASS (klass), PROP_PASSTHROUGH,
      g_param_spec_int ("passthrough", "DTS passthrough",
          "0 = decode, 1 = pass through to an ARC/eARC/optical receiver when opted in, "
          "2 = always pass through", GST_DTSDEC_PASSTHROUGH_OFF,
          GST_DTSDEC_PASSTHROUGH_ALWAYS, GST_DTSDEC_PASSTHROUGH_AUTO,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));
}

/* webOS 25 patch: clamp + cache the linear multiplier for a dB gain value.
 * gain_db == 0.0 always yields an exact linear 1.0 (no powf rounding), so
 * the hot loop's multiply-by-linear-gain is a bit-exact no-op at unity. */
static void
gst_dtsdec_apply_makeup_gain_db (GstDtsDec * dts, gfloat gain_db)
{
  /* dts_drc_clampf(), not the hand-rolled `>`/`<` pair this used to carry: that
   * pair had the same NaN hole as the core's clamp did, and it is on the
   * SHIPPED gain path — a NaN here makes makeup_gain_linear NaN and every
   * output sample (gint32) NaN, i.e. undefined behaviour. Finite values clamp
   * to exactly the same result, so the shipped path is behaviour-unchanged. */
  gain_db = dts_drc_clampf (gain_db, DTS_MAKEUP_GAIN_DB_MIN,
      DTS_MAKEUP_GAIN_DB_MAX);

  dts->makeup_gain_db = gain_db;
  dts->makeup_gain_linear = (gain_db == 0.0f) ? 1.0f :
      powf (10.0f, gain_db / 20.0f);
}

/* webOS 25 patch: same clamp+cache treatment for the centre-channel boost.
 * 0.0 dB yields an exact linear 1.0, so the dialogue lift is a bit-exact
 * no-op when disabled. */
static void
gst_dtsdec_apply_center_boost_db (GstDtsDec * dts, gfloat boost_db)
{
  dts->center_boost_db =
      dts_drc_clampf (boost_db, DTS_DRC_CENTER_DB_MIN, DTS_DRC_CENTER_DB_MAX);
  dts->center_boost_linear = dts_drc_db_to_linear (dts->center_boost_db);
}

/* webOS 25 patch: clear the DRC runtime state (unity gain, nothing smoothed
 * yet) and force the smoothing coefficients to be recomputed. */
static void
gst_dtsdec_drc_reset (GstDtsDec * dts)
{
  dts->drc_smoothed_db = 0.0f;
  dts->drc_prev_linear = 1.0f;
  dts->drc_attack_coef = 1.0f;
  dts->drc_release_coef = 1.0f;
  dts->drc_coef_rate = 0;
  dts->drc_coef_mode = -1;
}

/* webOS 25 patch: (re)derive the per-block one-pole coefficients for the
 * current mode and sample rate. Called only when either changes, so its two
 * expf() calls never land on the per-block path. */
static void
gst_dtsdec_drc_update_coefs (GstDtsDec * dts)
{
  gint rate = (dts->sample_rate > 0) ? dts->sample_rate : 48000;

  if (dts->drc_mode == DTS_DRC_MODE_LINE || dts->drc_mode == DTS_DRC_MODE_RF) {
    const DtsDrcProfile *p = &dts_drc_profiles[dts->drc_mode];
    gfloat period = (gfloat) DTS_DRC_BLOCK_SAMPLES / (gfloat) rate;

    dts->drc_attack_coef = dts_drc_smooth_coef (p->attack_ms, period);
    dts->drc_release_coef = dts_drc_smooth_coef (p->release_ms, period);
  } else {
    dts->drc_attack_coef = 1.0f;
    dts->drc_release_coef = 1.0f;
  }

  dts->drc_coef_rate = dts->sample_rate;
  dts->drc_coef_mode = dts->drc_mode;
}

static void
gst_dtsdec_init (GstDtsDec * dtsdec)
{
  DtsDrcConfig cfg;

  dtsdec->dynamic_range_compression = FALSE;
  lgroute_init (&dtsdec->hd_route, GST_ELEMENT (dtsdec));

  /* webOS 25 patch: defaults for make-up gain, DRC and centre boost come from
   * the on-device config file (all-inert if it is absent/empty/invalid); an
   * explicit property set later (e.g. the app self-test) overrides these via
   * gst_dtsdec_set_property(). */
  dts_drc_config_read_file (DTS_MAKEUP_GAIN_CONF_PATH, &cfg);
  gst_dtsdec_apply_makeup_gain_db (dtsdec, cfg.gain_db);
  gst_dtsdec_apply_center_boost_db (dtsdec, cfg.center_db);
  dtsdec->drc_mode = cfg.drc_mode;
  dtsdec->drc_boost_pct =
      dts_drc_clampf (cfg.drc_boost_pct, DTS_DRC_PCT_MIN, DTS_DRC_PCT_MAX);
  dtsdec->drc_cut_pct =
      dts_drc_clampf (cfg.drc_cut_pct, DTS_DRC_PCT_MIN, DTS_DRC_PCT_MAX);
  gst_dtsdec_drc_reset (dtsdec);
  dtsdec->passthrough = GST_DTSDEC_PASSTHROUGH_AUTO;

  GST_INFO_OBJECT (dtsdec,
      "config at init: makeup-gain-db %.2f dB (linear %.4f), drc-mode %s, "
      "drc-boost %.0f%%, drc-cut %.0f%%, center-boost-db %.2f dB (linear %.4f)",
      dtsdec->makeup_gain_db, dtsdec->makeup_gain_linear,
      dts_drc_mode_to_string (dtsdec->drc_mode), dtsdec->drc_boost_pct,
      dtsdec->drc_cut_pct, dtsdec->center_boost_db,
      dtsdec->center_boost_linear);

  gst_audio_decoder_set_use_default_pad_acceptcaps (GST_AUDIO_DECODER_CAST
      (dtsdec), TRUE);
  GST_PAD_SET_ACCEPT_TEMPLATE (GST_AUDIO_DECODER_SINK_PAD (dtsdec));

  /* retrieve and intercept base class chain.
   * Quite HACKish, but that's dvd specs for you,
   * since one buffer needs to be split into 2 frames */
  dtsdec->base_chain = GST_PAD_CHAINFUNC (GST_AUDIO_DECODER_SINK_PAD (dtsdec));
  gst_pad_set_chain_function (GST_AUDIO_DECODER_SINK_PAD (dtsdec),
      GST_DEBUG_FUNCPTR (gst_dtsdec_chain));
}

static gboolean
gst_dtsdec_start (GstAudioDecoder * dec)
{
  GstDtsDec *dts = GST_DTSDEC (dec);
  const AVCodec *codec;

  GST_DEBUG_OBJECT (dec, "start");

  codec = avcodec_find_decoder (AV_CODEC_ID_DTS);
  if (codec == NULL) {
    GST_ELEMENT_ERROR (dts, LIBRARY, INIT, (NULL),
        ("FFmpeg was built without the dca decoder"));
    return FALSE;
  }
  dts->avctx = avcodec_alloc_context3 (codec);
  dts->frame = av_frame_alloc ();
  dts->pkt = av_packet_alloc ();
  if (dts->avctx == NULL || dts->frame == NULL || dts->pkt == NULL
      || avcodec_open2 (dts->avctx, codec, NULL) < 0) {
    GST_ELEMENT_ERROR (dts, LIBRARY, INIT, (NULL),
        ("could not open FFmpeg's dca decoder"));
    return FALSE;
  }

  dts->bit_rate = -1;
  dts->sample_rate = -1;
  dts->channels = 0;
  dts->channel_layout = 0;

  /* webOS 25 patch: a new stream starts with the compressor at unity. */
  gst_dtsdec_drc_reset (dts);
  dts->pt_decided = FALSE;
  dts->pt_active = FALSE;
  dts->pt_hd = FALSE;
  lgroute_init (&dts->hd_route, GST_ELEMENT (dts));
  dts->pt_skipped = 0;

  /* call upon legacy upstream byte support (e.g. seeking) */
  gst_audio_decoder_set_estimate_rate (dec, TRUE);

  return TRUE;
}

static void gst_dtsdec_hd_close (GstDtsDec * dts);
static void gst_dtsdec_hd_stop (GstDtsDec * dts, gboolean decide);

/* LG tears the renderer down after EOS; carrier feeding or mixer writes past it crash dsp2. */
static gboolean
gst_dtsdec_sink_event (GstAudioDecoder * dec, GstEvent * event)
{
  GstDtsDec *dts = GST_DTSDEC (dec);
  gboolean eos = GST_EVENT_TYPE (event) == GST_EVENT_EOS;
  gboolean ret;

  /* A tester's DTS:X stayed core DTS after a track switch until a restart. */
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    const gchar *id = NULL;
    gst_event_parse_stream_start (event, &id);
    if (dtsdec_redecide_on_track (dts->stream_id, id, dts->pt_decided, dts->pt_hd,
            dts->hd_route.failed)) {
      lgroute_log ("dts: new track, deciding passthrough again");
      gst_dtsdec_hd_stop (dts, TRUE);
      lgroute_init (&dts->hd_route, GST_ELEMENT (dts));
    }
    if (g_strcmp0 (dts->stream_id, id))
      dts->hd_route.replay = FALSE;
    g_free (dts->stream_id);
    dts->stream_id = g_strdup (id);
  }
  ret = GST_AUDIO_DECODER_CLASS (gst_dtsdec_parent_class)->sink_event (dec, event);

  /* A replay seeks this same pipeline; decide and arm again instead of sending an unrouted carrier. */
  if (eos) {
    gboolean routed = dts->hd_route.configured;
    if (dts->pt_hd)
      gst_dtsdec_hd_stop (dts, TRUE);
    else
      gst_dtsdec_hd_close (dts);
    dts->hd_route.replay = routed;
  }
  return ret;
}

static gboolean
gst_dtsdec_stop (GstAudioDecoder * dec)
{
  GstDtsDec *dts = GST_DTSDEC (dec);

  GST_DEBUG_OBJECT (dec, "stop");

  gst_dtsdec_hd_close (dts);
  g_clear_pointer (&dts->stream_id, g_free);
  avcodec_free_context (&dts->avctx);
  av_frame_free (&dts->frame);
  av_packet_free (&dts->pkt);
  av_freep (&dts->pktbuf);
  dts->pktbuf_size = 0;

  return TRUE;
}

/* webOS 25 patch: frame sizing without libdca.
 *
 * A DTS frame is a core frame, optionally followed by one DTS-HD extension
 * substream (EXSS) that carries XLL/XBR/X96/XXCH/LBR, or an EXSS on its own
 * (DTS Express). Both parts must reach the decoder as one packet; libdca's
 * syncinfo sized only the core, which is why the extension was lost.
 *
 * Returns the frame length at data[0], 0 if there is no frame start there,
 * or -1 if more bytes are needed to tell. Sizes come straight from the
 * headers, so the last frame of a stream is not held back waiting for the
 * next sync. The core checks mirror FFmpeg's dca_parser (the 16-bit forms
 * also require FTYPE=1 / SHORT=31, as it does), the 14-bit size matches what
 * libdca returned. */
#define DTS_SYNC_CORE_BE      0x7FFE8001u
#define DTS_SYNC_CORE_LE      0xFE7F0180u
#define DTS_SYNC_CORE_14B_BE  0x1FFFE800u
#define DTS_SYNC_CORE_14B_LE  0xFF1F00E8u
#define DTS_SYNC_EXSS         0x64582025u
#define DTS_MIN_CORE_SIZE     96

static guint
dts_read_be16 (const guint8 * d, gboolean le)
{
  return le ? (guint) (d[1] << 8 | d[0]) : (guint) (d[0] << 8 | d[1]);
}

/* Core FSIZE+1 in 16-bit-format bytes; -1 more data, 0 not a core header. */
static gint
dts_core_size (const guint8 * d, gint avail)
{
  guint32 sync;
  gint fsize;

  if (avail < 16)
    return -1;
  sync = GST_READ_UINT32_BE (d);

  if (sync == DTS_SYNC_CORE_BE || sync == DTS_SYNC_CORE_LE) {
    gboolean le = (sync == DTS_SYNC_CORE_LE);
    guint w2 = dts_read_be16 (d + 4, le), w3 = dts_read_be16 (d + 6, le);

    if ((w2 & 0xFC00) != 0xFC00)
      return 0;
    fsize = (gint) (((w2 & 0x3) << 12) | (w3 >> 4)) + 1;
    return fsize < DTS_MIN_CORE_SIZE ? 0 : fsize;
  }

  if (sync == DTS_SYNC_CORE_14B_BE || sync == DTS_SYNC_CORE_14B_LE) {
    gboolean le = (sync == DTS_SYNC_CORE_14B_LE);
    guint64 bits = 0;
    gint i;

    /* Pack the 14 payload bits of words 2..5: packed stream bits 28..83,
     * counted from the start of the sync, land at value bits 55..0. Bits
     * 28..31 end the sync (0001), bit 32 is FTYPE, 33..37 SHORT, and FSIZE
     * is bits 46..59, i.e. value bits 37..24. */
    for (i = 2; i < 6; i++)
      bits = (bits << 14) | (dts_read_be16 (d + 2 * i, le) & 0x3FFF);
    if (((bits >> 46) & 0x3FF) != 0x7F)
      return 0;
    fsize = (gint) ((bits >> 24) & 0x3FFF) + 1;
    if (fsize < DTS_MIN_CORE_SIZE)
      return 0;
    return fsize * 8 / 14 * 2;
  }

  return 0;
}

/* EXSS nuExtSSFsize+1; -1 more data, 0 not an EXSS header. */
static gint
dts_exss_size (const guint8 * d, gint avail)
{
  guint64 v;
  gint i;

  if (avail < 4)
    return -1;
  if (GST_READ_UINT32_BE (d) != DTS_SYNC_EXSS)
    return 0;
  if (avail < 10)
    return -1;

  /* 48 bits after the sync: UserDefinedBits(8) nExtSSIndex(2)
   * bHeaderSizeType(1) nuExtSSHeaderSize(8|12) nuExtSSFsize(16|20) */
  for (v = 0, i = 4; i < 10; i++)
    v = (v << 8) | d[i];
  if (v & ((guint64) 1 << 37))
    return (gint) ((v >> 5) & 0xFFFFF) + 1;
  return (gint) ((v >> 13) & 0xFFFF) + 1;
}

static gint
dts_frame_size (const guint8 * d, gint avail)
{
  gint core = dts_core_size (d, avail), ext;

  if (core == -1 && avail >= 4 && GST_READ_UINT32_BE (d) == DTS_SYNC_EXSS)
    core = 0;                   /* too short to rule out a core, but it's EXSS */
  if (core < 0)
    return -1;
  if (core == 0) {
    ext = dts_exss_size (d, avail);
    return ext;
  }
  if (avail < core + 4)
    return -1;                  /* can't see yet whether an EXSS follows */
  ext = dts_exss_size (d + core, avail - core);
  if (ext < 0)
    return -1;
  return core + ext;
}

static GstFlowReturn
gst_dtsdec_parse (GstAudioDecoder * bdec, GstAdapter * adapter,
    gint * _offset, gint * len)
{
  GstDtsDec *dts;
  guint8 *data;
  gint av, size;
  gint length = 0;
  GstFlowReturn result = GST_FLOW_EOS;

  dts = GST_DTSDEC (bdec);

  size = av = gst_adapter_available (adapter);
  data = (guint8 *) gst_adapter_map (adapter, av);

  /* find and read header */
  while (size >= 4) {
    length = dts_frame_size (data, size);

    if (length == 0) {
      /* shift window to re-find sync */
      data++;
      size--;
    } else if (length > 0 && length <= size) {
      GST_LOG_OBJECT (dts, "Sync: frame size %d", length);
      result = GST_FLOW_OK;
      break;
    } else {
      GST_LOG_OBJECT (dts, "Not enough data available (needed %d had %d)",
          length, size);
      break;
    }
  }
  gst_adapter_unmap (adapter);

  *_offset = av - size;
  *len = length;

  return result;
}

/* webOS 25 patch: FFmpeg AV_CH_* bit -> GStreamer position. The decoder's
 * planes come in ascending bit order (its default channel_order). */
static const struct
{
  guint64 av;
  GstAudioChannelPosition gst;
} dts_channel_map[] = {
  {AV_CH_FRONT_LEFT, GST_AUDIO_CHANNEL_POSITION_FRONT_LEFT},
  {AV_CH_FRONT_RIGHT, GST_AUDIO_CHANNEL_POSITION_FRONT_RIGHT},
  {AV_CH_FRONT_CENTER, GST_AUDIO_CHANNEL_POSITION_FRONT_CENTER},
  {AV_CH_LOW_FREQUENCY, GST_AUDIO_CHANNEL_POSITION_LFE1},
  {AV_CH_BACK_LEFT, GST_AUDIO_CHANNEL_POSITION_REAR_LEFT},
  {AV_CH_BACK_RIGHT, GST_AUDIO_CHANNEL_POSITION_REAR_RIGHT},
  {AV_CH_FRONT_LEFT_OF_CENTER, GST_AUDIO_CHANNEL_POSITION_FRONT_LEFT_OF_CENTER},
  {AV_CH_FRONT_RIGHT_OF_CENTER,
      GST_AUDIO_CHANNEL_POSITION_FRONT_RIGHT_OF_CENTER},
  {AV_CH_BACK_CENTER, GST_AUDIO_CHANNEL_POSITION_REAR_CENTER},
  {AV_CH_SIDE_LEFT, GST_AUDIO_CHANNEL_POSITION_SIDE_LEFT},
  {AV_CH_SIDE_RIGHT, GST_AUDIO_CHANNEL_POSITION_SIDE_RIGHT},
  {AV_CH_TOP_CENTER, GST_AUDIO_CHANNEL_POSITION_TOP_CENTER},
  {AV_CH_TOP_FRONT_LEFT, GST_AUDIO_CHANNEL_POSITION_TOP_FRONT_LEFT},
  {AV_CH_TOP_FRONT_CENTER, GST_AUDIO_CHANNEL_POSITION_TOP_FRONT_CENTER},
  {AV_CH_TOP_FRONT_RIGHT, GST_AUDIO_CHANNEL_POSITION_TOP_FRONT_RIGHT},
  {AV_CH_TOP_BACK_LEFT, GST_AUDIO_CHANNEL_POSITION_TOP_REAR_LEFT},
  {AV_CH_TOP_BACK_CENTER, GST_AUDIO_CHANNEL_POSITION_TOP_REAR_CENTER},
  {AV_CH_TOP_BACK_RIGHT, GST_AUDIO_CHANNEL_POSITION_TOP_REAR_RIGHT},
  {AV_CH_WIDE_LEFT, GST_AUDIO_CHANNEL_POSITION_WIDE_LEFT},
  {AV_CH_WIDE_RIGHT, GST_AUDIO_CHANNEL_POSITION_WIDE_RIGHT},
  {AV_CH_SURROUND_DIRECT_LEFT, GST_AUDIO_CHANNEL_POSITION_SURROUND_LEFT},
  {AV_CH_SURROUND_DIRECT_RIGHT, GST_AUDIO_CHANNEL_POSITION_SURROUND_RIGHT},
  {AV_CH_LOW_FREQUENCY_2, GST_AUDIO_CHANNEL_POSITION_LFE2},
};

/* Fill pos[] for `channels` planes of `layout`; FALSE if they don't agree. */
static gboolean
gst_dtsdec_positions (guint64 layout, gint channels,
    GstAudioChannelPosition * pos)
{
  gint n = 0;
  guint i;

  if (channels == 1 && (layout == 0 || layout == AV_CH_LAYOUT_MONO)) {
    pos[0] = GST_AUDIO_CHANNEL_POSITION_MONO;
    return TRUE;
  }
  for (i = 0; i < G_N_ELEMENTS (dts_channel_map); i++) {
    if (!(layout & dts_channel_map[i].av))
      continue;
    if (n == channels)
      return FALSE;
    pos[n++] = dts_channel_map[i].gst;
  }
  return n == channels;
}

static gboolean
gst_dtsdec_renegotiate (GstDtsDec * dts)
{
  gint channels = dts->channels;
  GstAudioChannelPosition to[GST_DTSDEC_MAX_CHANNELS];
  GstAudioInfo info;

  if (channels <= 0 || channels > GST_DTSDEC_MAX_CHANNELS)
    return FALSE;

  GST_INFO_OBJECT (dts, "dtsdec renegotiate, channels=%d, rate=%d, "
      "layout=0x%" G_GINT64_MODIFIER "x", channels, dts->sample_rate,
      dts->channel_layout);

  memcpy (to, dts->chan_pos, sizeof (GstAudioChannelPosition) * channels);
  gst_audio_channel_positions_to_valid_order (to, channels);
  gst_audio_get_channel_reorder_map (channels, dts->chan_pos, to,
      dts->channel_reorder_map);

  gst_audio_info_init (&info);
  gst_audio_info_set_format (&info,
      SAMPLE_TYPE, dts->sample_rate, channels, (channels > 1 ? to : NULL));

  return gst_audio_decoder_set_output_format (GST_AUDIO_DECODER (dts), &info);
}

static void
gst_dtsdec_update_streaminfo (GstDtsDec * dts)
{
  GstTagList *taglist;

  if (dts->bit_rate > 3) {
    taglist = gst_tag_list_new_empty ();
    gst_tag_list_add (taglist, GST_TAG_MERGE_APPEND, GST_TAG_BITRATE,
        (guint) dts->bit_rate, NULL);
    gst_audio_decoder_merge_tags (GST_AUDIO_DECODER (dts), taglist,
        GST_TAG_MERGE_REPLACE);
    if (taglist)
      gst_tag_list_unref (taglist);
  }
}

/* webOS 25 patch: copy `bs` samples starting at `off` of every plane into the
 * float DRC block (stride bs). S32P carries <= 24 significant bits and S16P
 * 16, so both convert to float exactly; FLTP is the lossy core / LBR. */
static void
gst_dtsdec_fill_block (GstDtsDec * dts, const AVFrame * frame, gint chans,
    gint off, gint bs)
{
  gint c, n;

  for (c = 0; c < chans; c++) {
    gfloat *dst = dts->samples + c * bs;

    switch (frame->format) {
      case AV_SAMPLE_FMT_FLTP:{
        const float *src = (const float *) frame->extended_data[c] + off;
        for (n = 0; n < bs; n++)
          dst[n] = src[n];
        break;
      }
      case AV_SAMPLE_FMT_S32P:{
        const int32_t *src = (const int32_t *) frame->extended_data[c] + off;
        for (n = 0; n < bs; n++)
          dst[n] = (gfloat) src[n] * (1.0f / 2147483648.0f);
        break;
      }
      case AV_SAMPLE_FMT_S16P:{
        const int16_t *src = (const int16_t *) frame->extended_data[c] + off;
        for (n = 0; n < bs; n++)
          dst[n] = (gfloat) src[n] * (1.0f / 32768.0f);
        break;
      }
      default:
        memset (dst, 0, sizeof (gfloat) * bs);
        break;
    }
  }
}

static GstFlowReturn
gst_dtsdec_output_frame (GstDtsDec * dts, const AVFrame * frame)
{
  GstAudioDecoder *bdec = GST_AUDIO_DECODER (dts);
  gint chans = frame->channels, i, num_blocks, nb = frame->nb_samples;
  guint64 layout = frame->channel_layout;
  GstFlowReturn result = GST_FLOW_OK;
  GstBuffer *outbuf;
  GstMapInfo map;
  guint8 *data;
  /* webOS 25 patch: DRC/centre-boost per-frame setup. */
  gint center_idx = -1, lfe_idx = -1, ci;
  gboolean gain_only;

  if (layout == 0)
    layout = av_get_default_channel_layout (chans);

  if (frame->format != AV_SAMPLE_FMT_FLTP && frame->format != AV_SAMPLE_FMT_S32P
      && frame->format != AV_SAMPLE_FMT_S16P)
    goto invalid_format;

  /* go over stream properties, renegotiate or update streaminfo if needed */
  if (dts->sample_rate != frame->sample_rate || dts->channels != chans
      || dts->channel_layout != layout) {
    if (chans <= 0 || chans > GST_DTSDEC_MAX_CHANNELS
        || !gst_dtsdec_positions (layout, chans, dts->chan_pos))
      goto invalid_layout;
    dts->sample_rate = frame->sample_rate;
    dts->channels = chans;
    dts->channel_layout = layout;
    GST_DEBUG_OBJECT (dts, "dtsdec: sample_rate:%d channels:%d format:%s",
        dts->sample_rate, chans,
        av_get_sample_fmt_name ((enum AVSampleFormat) frame->format));
    if (!gst_dtsdec_renegotiate (dts))
      goto failed_negotiation;
  }

  if (dts->avctx->bit_rate != dts->bit_rate) {
    dts->bit_rate = (gint) dts->avctx->bit_rate;
    gst_dtsdec_update_streaminfo (dts);
  }

  /* webOS 25 patch: locate the front-centre channel (the dialogue lift target)
   * and the LFE (excluded from the DRC level detector) in the decoder's
   * planar order. Layouts without a discrete centre simply get no lift. */
  for (ci = 0; ci < chans; ci++) {
    if (dts->chan_pos[ci] == GST_AUDIO_CHANNEL_POSITION_FRONT_CENTER)
      center_idx = ci;
    else if (dts->chan_pos[ci] == GST_AUDIO_CHANNEL_POSITION_LFE1)
      lfe_idx = ci;
  }

  /* webOS 25 patch: with no DRC and no centre boost there is nothing to do
   * beyond the make-up gain, so the output loop is the plain gain + convert.
   * At 0.0 dB the multiply is by an exact 1.0f, so drc=off, center=0,
   * gain=0 is a bit-exact no-op on the decoder's output. */
  gain_only = (dts->drc_mode == DTS_DRC_MODE_OFF
      && dts->center_boost_db == 0.0f);

  if (!gain_only && (dts->drc_coef_rate != dts->sample_rate
          || dts->drc_coef_mode != dts->drc_mode))
    gst_dtsdec_drc_update_coefs (dts);

  /* handle decoded data in DRC blocks of up to 256 samples */
  num_blocks = (nb + GST_DTSDEC_BLOCK_SAMPLES - 1) / GST_DTSDEC_BLOCK_SAMPLES;
  outbuf = gst_buffer_new_and_alloc ((gsize) nb * chans * (SAMPLE_WIDTH / 8));

  gst_buffer_map (outbuf, &map, GST_MAP_WRITE);
  data = map.data;
  {
    guint8 *ptr = data;
    for (i = 0; i < num_blocks; i++) {
      gint bs = MIN (GST_DTSDEC_BLOCK_SAMPLES, nb - i * GST_DTSDEC_BLOCK_SAMPLES);

      gst_dtsdec_fill_block (dts, frame, chans, i * GST_DTSDEC_BLOCK_SAMPLES,
          bs);
      if (gain_only) {
        gint n, c;
        gint *reorder_map = dts->channel_reorder_map;

        for (n = 0; n < bs; n++) {
          for (c = 0; c < chans; c++) {
            {
              /* webOS: convert the normalized float (~[-1,1]) to S32LE
               * with clamping, so LG's integer-only audiosink accepts it.
               * webOS 25 patch: apply the user-tunable make-up gain (linear;
               * default 1.0 = exact no-op) BEFORE the scale/clamp below, so
               * the existing clipping guard still protects the output. */
              gdouble sample = (gdouble) dts->samples[c * bs + n] *
                  (gdouble) dts->makeup_gain_linear;
              gdouble s = sample * 2147483648.0;
              if (s > 2147483647.0)
                s = 2147483647.0;
              else if (s < -2147483648.0)
                s = -2147483648.0;
              ((gint32 *) ptr)[n * chans + reorder_map[c]] = (gint32) s;
            }
          }
        }
      } else {
        /* webOS 25 patch: DRC and/or centre-boost path. See the DRC CORE
         * block for the algorithm; this is only its per-block host binding. */
        gint n, c;
        gint *reorder_map = dts->channel_reorder_map;
        gfloat drc_linear = 1.0f;
        gfloat from, to;

        if (dts->drc_mode != DTS_DRC_MODE_OFF) {
          gint count = 0;
          gfloat sum_sq, level_db, target_db;

          /* detector: block RMS over the full-range channels only */
          sum_sq = dts_drc_sum_squares ((const gfloat *) dts->samples, chans,
              bs, lfe_idx, &count);
          level_db = dts_drc_level_dbfs (sum_sq, count);
          target_db = dts_drc_scale_gain_db (dts_drc_target_gain_db
              (dts->drc_mode, level_db), dts->drc_boost_pct,
              dts->drc_cut_pct);
          dts->drc_smoothed_db = dts_drc_smooth_step (dts->drc_smoothed_db,
              target_db, dts->drc_attack_coef, dts->drc_release_coef);
          drc_linear = dts_drc_db_to_linear (dts->drc_smoothed_db);
        } else {
          dts->drc_smoothed_db = 0.0f;
        }

        /* Fold the make-up gain into the block's start/end factors, then ramp
         * linearly from the previous block's value so gain changes cannot
         * zipper. The DRC factor is identical on every channel (the stereo /
         * surround image is preserved); only the centre gets the extra lift. */
        from = dts->drc_prev_linear * dts->makeup_gain_linear;
        to = drc_linear * dts->makeup_gain_linear;
        dts->drc_prev_linear = drc_linear;

        /* BEGIN DRC per-sample apply — must stay free of transcendentals and
         * of doubles in the gain arithmetic (armel soft-float target): 1 float
         * add + 1 float multiply per sample. The double scale/clamp below is
         * the pre-existing S32 conversion, kept unchanged. The marker starts
         * HERE, above the gain declarations, so run-tests.sh actually sees
         * them — inside the inner loop alone the check would be vacuous. */
        for (c = 0; c < chans; c++) {
          gfloat chan_scale =
              (c == center_idx) ? dts->center_boost_linear : 1.0f;
          gfloat g = from * chan_scale;
          gfloat step = (to - from) * chan_scale * (1.0f / (gfloat) bs);
          const gfloat *in = dts->samples + c * bs;
          gint32 *out = ((gint32 *) ptr) + reorder_map[c];

          for (n = 0; n < bs; n++) {
            gdouble s;

            g += step;
            s = (gdouble) ((gfloat) in[n] * g) * 2147483648.0;
            if (s > 2147483647.0)
              s = 2147483647.0;
            else if (s < -2147483648.0)
              s = -2147483648.0;
            out[n * chans] = (gint32) s;
          }
        }
        /* END DRC per-sample apply */
      }
      ptr += (gsize) bs * chans * (SAMPLE_WIDTH / 8);
    }
  }
  gst_buffer_unmap (outbuf, &map);

  result = gst_audio_decoder_finish_frame (bdec, outbuf, 1);
  return result;

  /* ERRORS */
invalid_format:
  {
    GST_ELEMENT_ERROR (dts, STREAM, DECODE, (NULL),
        ("unexpected sample format %d", frame->format));
    return GST_FLOW_ERROR;
  }
invalid_layout:
  {
    GST_ELEMENT_ERROR (dts, STREAM, DECODE, (NULL),
        ("unsupported channel layout 0x%" G_GINT64_MODIFIER "x (%d channels)",
            layout, chans));
    return GST_FLOW_ERROR;
  }
failed_negotiation:
  {
    GST_ELEMENT_ERROR (dts, CORE, NEGOTIATION, (NULL), (NULL));
    return GST_FLOW_ERROR;
  }
}

/* webOS 25 patch: IEC 61937 framing of a DTS core, byte for byte what FFmpeg's
 * spdif muxer writes in its default (little-endian, core-only) mode: an 8-byte
 * burst preamble, the 16-bit big-endian core byte-swapped, zeros to the end of
 * the period. Only the 16-bit big-endian 48 kHz core, the form every DTS track
 * in MKV/MP4/TS carries. Returns the period in bytes (512, 1024 or 2048
 * samples x 2 channels x 2 bytes), or 0 if this frame cannot be sent. */
static gint
dts_iec61937_pack (const guint8 * d, gsize size, guint8 * out, gint out_size)
{
  guint blocks, type;
  gint core, period, length, i;

  if (size < 9 || GST_READ_UINT32_BE (d) != DTS_SYNC_CORE_BE)
    return 0;
  blocks = ((GST_READ_UINT16_BE (d + 4) >> 2) & 0x7f) + 1;
  core = (gint) ((GST_READ_UINT24_BE (d + 5) >> 4) & 0x3fff) + 1;
  if (((d[8] >> 2) & 0x0f) != 13)       /* SFREQ 13 = 48 kHz */
    return 0;
  switch (blocks) {
    case 16:
      type = 0x0B;
      break;
    case 32:
      type = 0x0C;
      break;
    case 64:
      type = 0x0D;
      break;
    default:
      return 0;
  }
  period = (gint) blocks << 7;
  if ((gsize) core > size || core + (core & 1) > period - 8)
    return 0;
  if (out == NULL)
    return period;
  if (out_size != period)
    return 0;

  /* FFmpeg sizes a core followed by a DTS-HD extension as the core alone, and
   * a frame that is only a core rounded up to whole 16-bit words. */
  length = ((gsize) core < size ? core : (core + 1) & ~1) << 3;

  memset (out, 0, period);
  GST_WRITE_UINT16_LE (out, 0xF872);
  GST_WRITE_UINT16_LE (out + 2, 0x4E1F);
  GST_WRITE_UINT16_LE (out + 4, type);
  GST_WRITE_UINT16_LE (out + 6, length);
  for (i = 0; i + 1 < core; i += 2) {
    out[8 + i] = d[i + 1];
    out[8 + i + 1] = d[i];
  }
  if (core & 1)
    out[8 + core] = d[core - 1];        /* a lone last byte goes MSB-aligned */
  return period;
}

/* FFmpeg's spdif muxer (spdif_header_dts4) sizes a DTS-HD burst as
 * hd_rate * samples / 48000 and refuses a period outside 512..16384, so a
 * 2048-sample core cannot be sent as HD at 768 kHz. core_period is what
 * dts_iec61937_pack() returns (samples x 4 bytes). */
static gboolean
dts_hd_period_ok (gint core_period, gint hd_rate)
{
  gint64 hd_period = (gint64) hd_rate * (core_period >> 2) / 48000;
  return hd_period >= 512 && hd_period <= 16384;
}

/* webOS 25 patch: TRUE when the boot hook's watcher, still alive, last saw the
 * TV sending sound to an ARC/eARC or optical receiver with Digital Sound Out
 * on Pass Through or Auto. Anything else, a missing file included, is FALSE.
 * Optical carries only this core; the HD carrier stays eARC-only
 * (lgroute_control_receiver).
 * Auto counts because the settings service reports "auto" even with Pass
 * Through selected until playback starts (owner-measured on a G2: the real
 * value arrived 0.6s after the first video had already chosen to decode), and
 * LG sends non-Dolby PCM down the same 2-channel bypass under both. */
static gboolean
dts_sound_output_is_receiver (void)
{
  gchar mode[64];
  return lgroute_core_output (mode)
      && (!strcmp (mode, "passThrough") || !strcmp (mode, "auto"));
}

static void
gst_dtsdec_hd_close (GstDtsDec * dts)
{
  avformat_free_context (dts->spdif);
  dts->spdif = NULL;
  lgroute_disarm (&dts->hd_route);
}

/* Leaves HD; the next frame decodes, or decides again when decide is set. */
static void
gst_dtsdec_hd_stop (GstDtsDec * dts, gboolean decide)
{
  gst_dtsdec_hd_close (dts);
  dts->pt_active = dts->pt_hd = FALSE;
  dts->pt_decided = !decide;
  dts->pt_skipped = 0;
  dts->sample_rate = -1;
  dts->channels = 0;
}

/* No private sink offsets or DSP edge rewiring. Unknown stacks decode. */
static gboolean
gst_dtsdec_hd_open (GstDtsDec * dts, enum AVCodecID codec)
{
  AVStream *st;
  guint8 *hdr;

  if (!lgroute_arm (&dts->hd_route))
    return FALSE;
  dts->hd_silence = 0;

  if (avformat_alloc_output_context2 (&dts->spdif, NULL, "spdif", NULL) < 0
      || !(st = avformat_new_stream (dts->spdif, NULL))
      || avio_open_dyn_buf (&dts->spdif->pb) < 0)
    goto fail;
  st->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
  st->codecpar->codec_id = codec;
  st->codecpar->sample_rate = 48000;
  /* dsp1's cpy_es8 takes the first byte of each word as its MSB: big-endian */
  if ((codec == AV_CODEC_ID_DTS
        && (av_opt_set_int (dts->spdif->priv_data, "dtshd_rate", DTS_HD_RATE, 0) < 0
          || av_opt_set_int (dts->spdif->priv_data, "dtshd_fallback_time", 0, 0) < 0))
      || av_opt_set (dts->spdif->priv_data, "spdif_flags", "be", 0) < 0)
    goto fail;
  if (avformat_write_header (dts->spdif, NULL) < 0)
    goto fail;
  avio_close_dyn_buf (dts->spdif->pb, &hdr);
  av_free (hdr);
  dts->spdif->pb = NULL;
  return TRUE;

fail:
  GST_WARNING_OBJECT (dts, "passthrough: FFmpeg spdif muxer unavailable");
  if (dts->spdif && dts->spdif->pb) {
    avio_close_dyn_buf (dts->spdif->pb, &hdr);
    av_free (hdr);
  }
  gst_dtsdec_hd_close (dts);
  return FALSE;
}

static gboolean
gst_dtsdec_hd_set_caps (GstDtsDec * dts)
{
  GstCaps *caps = lgroute_carrier_caps ();
  gboolean ok = gst_audio_decoder_set_output_caps (GST_AUDIO_DECODER (dts), caps);
  gst_caps_unref (caps);
  return ok;
}

static void
gst_dtsdec_hd_lead (GstDtsDec *dts, GstBuffer *buffer)
{
  /* Receiver setup occurs while sending zeroes, measured in carrier frames. */
  if (dts->hd_silence < 96000) {
    dts->hd_silence += gst_buffer_get_size (buffer) / 16;
    gst_buffer_memset (buffer, 0, 0, gst_buffer_get_size (buffer));
  }
  GST_BUFFER_FLAG_SET (buffer, LGAO_BUFFER_FLAG_ES);
}

/* One burst per frame; when the output stopped being a receiver, or a frame
 * cannot be packed whole, a burst of silence keeps the timing. A frame too
 * large for the burst is never sent: FFmpeg would strip it to the core.
 * NULL when the muxer rejects the frame: the caller leaves HD and decodes. */
static GstBuffer *
gst_dtsdec_hd_burst (GstDtsDec * dts, const guint8 * d, gsize size)
{
  AVPacket *pkt = dts->pkt;
  GstBuffer *outbuf;
  guint8 *data = NULL;
  gint len = 0;
  gboolean rejected;

  if (dts->pt_output_ok && avio_open_dyn_buf (&dts->spdif->pb) >= 0) {
    pkt->data = (guint8 *) d;
    pkt->size = (int) size;
    rejected = av_write_frame (dts->spdif, pkt) < 0;
    pkt->data = NULL;
    pkt->size = 0;
    len = avio_close_dyn_buf (dts->spdif->pb, &data);
    dts->spdif->pb = NULL;
    if (rejected) {
      GST_WARNING_OBJECT (dts, "passthrough: FFmpeg refused a %" G_GSIZE_FORMAT
          "-byte DTS frame, leaving HD", size);
      av_free (data);
      return NULL;
    }
    if (len > DTS_HD_LEN_OFFSET + 1
        && ((gsize) data[DTS_HD_LEN_OFFSET] << 8 | data[DTS_HD_LEN_OFFSET + 1]) != size) {
      GST_WARNING_OBJECT (dts, "passthrough: %" G_GSIZE_FORMAT "-byte DTS-HD "
          "frame does not fit one burst, muting it", size);
      av_freep (&data);
      len = 0;
    }
  }
  if (len > 0) {
    dts->pt_period = len;
    outbuf = gst_buffer_new_wrapped_full (0, data, len, 0, len, data, av_free);
  } else {
    av_free (data);
    outbuf = gst_buffer_new_allocate (NULL, dts->pt_period, NULL);
    gst_buffer_memset (outbuf, 0, 0, dts->pt_period);
  }
  gst_dtsdec_hd_lead (dts, outbuf);
  return outbuf;
}

static gboolean
gst_dtsdec_passthrough_allowed (GstDtsDec * dts)
{
  if (dts->passthrough == GST_DTSDEC_PASSTHROUGH_ALWAYS)
    return TRUE;
  if (dts->passthrough != GST_DTSDEC_PASSTHROUGH_AUTO)
    return FALSE;
  return g_file_test (DTS_PASSTHROUGH_MARKER, G_FILE_TEST_EXISTS)
      && dts_sound_output_is_receiver ();
}

#if GST_CHECK_VERSION (1, 20, 0)
/* On webOS 26 the plain DTS core is loud noise at the receiver. */
static gboolean
gst_dtsdec_core_is_noise (void)
{
  guint major, minor, micro, nano;

  gst_version (&major, &minor, &micro, &nano);
  return dtsdec_core_is_noise (major, minor, micro, DTS_TRY_PLAIN_MARKER);
}

/* The receiver takes plain DTS but no DTS-HD, and the TV can send it the core. On Digital
 * Sound Output Auto LG encodes the sound again, which makes noise of a bitstream (#76). */
static gboolean
gst_dtsdec_core_for_receiver (void)
{
  gchar mode[64];

  return dtsdec_core_for_rx (LGROUTE_HD, DTS_DECODE_MARKER, DTS_RX_NODTS_MARKER,
      DTS_MULTICH_MARKER) && !gst_dtsdec_core_is_noise ()
      && lgroute_core_output (mode) && !strcmp (mode, "passThrough");
}
#else /* the webOS 5 and 6 build: no such noise, and nothing writes the receiver markers */
#define gst_dtsdec_core_is_noise() FALSE
#define gst_dtsdec_core_for_receiver() FALSE
#endif

/* Decides once per stream, on its first frame that starts with a core: a
 * DTS-HD stream can open with a stray extension-only frame, which is dropped
 * while waiting (at most 8). Returns TRUE when this frame must be dropped. */
static gboolean
gst_dtsdec_passthrough_decide (GstDtsDec * dts, const guint8 * d, gsize size)
{
  GstAudioInfo info;
  GstAudioChannelPosition pos[2] = { GST_AUDIO_CHANNEL_POSITION_FRONT_LEFT,
    GST_AUDIO_CHANNEL_POSITION_FRONT_RIGHT
  };
  gboolean core_only = FALSE;
  gint period;

  if (!gst_dtsdec_passthrough_allowed (dts)) {
    dts->pt_decided = TRUE;
    return FALSE;
  }
  /* Here and not in gst_dtsdec_passthrough_allowed(): TrueHD's MAT bursts go
   * silent when that says no. */
  if (dts->passthrough == GST_DTSDEC_PASSTHROUGH_AUTO
      && dtsdec_decode_dts_rx (LGROUTE_HD, DTS_DECODE_MARKER,
          DTS_RX_NODTS_MARKER)) {
    core_only = gst_dtsdec_core_for_receiver ();
    if (!core_only) {
      dts->pt_decided = TRUE;
      lgroute_log ("dts: decoding, only TrueHD goes to the receiver");
      return FALSE;
    }
  }
  if (dts_core_size (d, (gint) size) <= 0 && dts->pt_skipped < 8) {
    dts->pt_skipped++;
    return TRUE;
  }
  dts->pt_decided = TRUE;
  period = dts_iec61937_pack (d, size, NULL, 0);
  if (period == 0) {
    GST_INFO_OBJECT (dts, "passthrough: not a 48 kHz DTS core, decoding");
    lgroute_log ("dts: not a 48 kHz DTS core, decoding");
    return FALSE;
  }

  if (core_only) {
    lgroute_log ("dts: the receiver lists no DTS-HD, sending plain DTS");
  } else if (!dts_hd_period_ok (period, DTS_HD_RATE)) {
    GST_INFO_OBJECT (dts, "passthrough: %d-byte core period is too long for "
        "DTS-HD at %d Hz, core only", period, DTS_HD_RATE);
    lgroute_log ("dts: %d-byte core period too long for HD, core only", period);
  } else if (gst_dtsdec_hd_open (dts, AV_CODEC_ID_DTS)) {
    if (gst_dtsdec_hd_set_caps (dts)) {
      dts->pt_active = TRUE;
      dts->pt_hd = TRUE;
      dts->pt_period = period * (DTS_HD_RATE / 48000);
      dts->pt_output_ok = TRUE;
      dts->pt_checked = g_get_monotonic_time ();
      GST_INFO_OBJECT (dts, "passthrough: sending whole DTS frames as "
          "IEC 61937 type IV at %d Hz", DTS_HD_RATE);
      lgroute_log ("dts: HD, whole %" G_GSIZE_FORMAT "-byte frames", size);
      return FALSE;
    }
    GST_WARNING_OBJECT (dts, "passthrough: ES caps refused, core only");
    lgroute_log ("dts: HD caps refused, core only");
    gst_dtsdec_hd_close (dts);
  } else {
    lgroute_log ("dts: HD route not armed, core only");
  }

  /* Also where DTS-HD is on but its route is not: the fallback is the same core. */
  if (dts->passthrough == GST_DTSDEC_PASSTHROUGH_AUTO && gst_dtsdec_core_is_noise ()) {
    lgroute_log ("dts: plain DTS is noise on webOS 26, decoding");
    return FALSE;
  }

  gst_audio_info_init (&info);
  gst_audio_info_set_format (&info, GST_AUDIO_FORMAT_S16LE, 48000, 2, pos);
  if (!gst_audio_decoder_set_output_format (GST_AUDIO_DECODER (dts), &info)) {
    GST_WARNING_OBJECT (dts, "passthrough: S16LE stereo refused, decoding");
    return FALSE;
  }
  dts->pt_active = TRUE;
  dts->pt_period = period;
  dts->pt_output_ok = TRUE;
  dts->pt_checked = g_get_monotonic_time ();
  GST_INFO_OBJECT (dts, "passthrough: sending the DTS core as IEC 61937, "
      "%d-byte bursts", period);
  return FALSE;
}

/* One burst per frame. If the sound output stops being a receiver mid-stream
 * the bursts turn to silence rather than noise; the next stream decodes. */
static GstBuffer *
gst_dtsdec_passthrough_burst (GstDtsDec * dts, const guint8 * d, gsize size)
{
  GstBuffer *outbuf;
  GstMapInfo omap;
  gint64 now;

  if (dts->passthrough == GST_DTSDEC_PASSTHROUGH_AUTO) {
    now = g_get_monotonic_time ();
    if (dts->pt_output_ok && now - dts->pt_checked >= DTS_PASSTHROUGH_RECHECK_US) {
      dts->pt_checked = now;
      dts->pt_output_ok = gst_dtsdec_passthrough_allowed (dts);
      if (!dts->pt_output_ok)
        GST_WARNING_OBJECT (dts, "passthrough: sound output changed, muting "
            "the rest of this stream");
    }
  }

  if (dts->pt_hd)
    return gst_dtsdec_hd_burst (dts, d, size);

  outbuf = gst_audio_decoder_allocate_output_buffer (GST_AUDIO_DECODER (dts),
      dts->pt_period);
  gst_buffer_map (outbuf, &omap, GST_MAP_WRITE);
  if (!dts->pt_output_ok
      || dts_iec61937_pack (d, size, omap.data, dts->pt_period) == 0)
    memset (omap.data, 0, dts->pt_period);
  gst_buffer_unmap (outbuf, &omap);
  return outbuf;
}

static GstFlowReturn
gst_dtsdec_handle_frame (GstAudioDecoder * bdec, GstBuffer * buffer)
{
  GstDtsDec *dts = GST_DTSDEC (bdec);
  GstFlowReturn result = GST_FLOW_OK;
  GstMapInfo map;
  gsize need;
  gint ret;

  /* no fancy draining */
  if (G_UNLIKELY (!buffer))
    return GST_FLOW_OK;

  /* finish_frame releases the input buffer, so every path unmaps first */
  gst_buffer_map (buffer, &map, GST_MAP_READ);
  if (!dts->pt_decided
      && gst_dtsdec_passthrough_decide (dts, map.data, map.size)) {
    gst_buffer_unmap (buffer, &map);
    return gst_audio_decoder_finish_frame (bdec, NULL, 1);
  }
  if (dts->pt_hd && dts->hd_route.failed) {
    GST_WARNING_OBJECT (dts, "HD route failed (%s), decoding", dts->hd_route.reason);
    lgroute_log ("dts: decoding instead (%s)", dts->hd_route.reason);
    gst_dtsdec_hd_stop (dts, FALSE);
  }
  if (dts->pt_active) {
    GstBuffer *outbuf = gst_dtsdec_passthrough_burst (dts, map.data, map.size);

    if (outbuf) {
      gst_buffer_unmap (buffer, &map);
      return gst_audio_decoder_finish_frame (bdec, outbuf, 1);
    }
    gst_dtsdec_hd_stop (dts, FALSE);
  }

  /* FFmpeg reads up to AV_INPUT_BUFFER_PADDING_SIZE past the end, which must
   * be zero, so the frame goes through a padded copy. */
  need = map.size + AV_INPUT_BUFFER_PADDING_SIZE;
  if (dts->pktbuf_size < need) {
    av_freep (&dts->pktbuf);
    dts->pktbuf = av_malloc (need);
    dts->pktbuf_size = dts->pktbuf ? need : 0;
  }
  if (dts->pktbuf == NULL) {
    gst_buffer_unmap (buffer, &map);
    return GST_FLOW_ERROR;
  }
  memcpy (dts->pktbuf, map.data, map.size);
  memset (dts->pktbuf + map.size, 0, AV_INPUT_BUFFER_PADDING_SIZE);
  dts->pkt->data = dts->pktbuf;
  dts->pkt->size = (int) map.size;
  gst_buffer_unmap (buffer, &map);

  ret = avcodec_send_packet (dts->avctx, dts->pkt);
  av_packet_unref (dts->pkt);
  if (ret < 0) {
    /* also marks discont */
    GST_AUDIO_DECODER_ERROR (dts, 1, STREAM, DECODE, (NULL),
        ("dts_frame error %d", ret), result);
    return result;
  }

  ret = avcodec_receive_frame (dts->avctx, dts->frame);
  if (ret == AVERROR (EAGAIN))
    return gst_audio_decoder_finish_frame (bdec, NULL, 1);
  if (ret < 0) {
    GST_AUDIO_DECODER_ERROR (dts, 1, STREAM, DECODE, (NULL),
        ("error decoding frame %d", ret), result);
    return result;
  }

  result = gst_dtsdec_output_frame (dts, dts->frame);
  av_frame_unref (dts->frame);
  return result;
}

static gboolean
gst_dtsdec_set_format (GstAudioDecoder * bdec, GstCaps * caps)
{
  GstDtsDec *dts = GST_DTSDEC (bdec);
  GstStructure *structure;

  structure = gst_caps_get_structure (caps, 0);

  if (structure && gst_structure_has_name (structure, "audio/x-private1-dts"))
    dts->dvdmode = TRUE;
  else
    dts->dvdmode = FALSE;

  return TRUE;
}

static GstFlowReturn
gst_dtsdec_chain (GstPad * pad, GstObject * parent, GstBuffer * buf)
{
  GstFlowReturn ret = GST_FLOW_OK;
  GstDtsDec *dts = GST_DTSDEC (parent);
  gint first_access;

  if (dts->dvdmode) {
    guint8 data[2];
    gsize size;
    gint offset, len;
    GstBuffer *subbuf;

    size = gst_buffer_get_size (buf);
    if (size < 2)
      goto not_enough_data;

    gst_buffer_extract (buf, 0, data, 2);
    first_access = (data[0] << 8) | data[1];

    /* Skip the first_access header */
    offset = 2;

    if (first_access > 1) {
      /* Length of data before first_access */
      len = first_access - 1;

      if (len <= 0 || offset + len > size)
        goto bad_first_access_parameter;

      subbuf = gst_buffer_copy_region (buf, GST_BUFFER_COPY_ALL, offset, len);
      GST_BUFFER_TIMESTAMP (subbuf) = GST_CLOCK_TIME_NONE;
      ret = dts->base_chain (pad, parent, subbuf);
      if (ret != GST_FLOW_OK) {
        gst_buffer_unref (buf);
        goto done;
      }

      offset += len;
      len = size - offset;

      if (len > 0) {
        subbuf = gst_buffer_copy_region (buf, GST_BUFFER_COPY_ALL, offset, len);
        GST_BUFFER_TIMESTAMP (subbuf) = GST_BUFFER_TIMESTAMP (buf);

        ret = dts->base_chain (pad, parent, subbuf);
      }
      gst_buffer_unref (buf);
    } else {
      /* first_access = 0 or 1, so if there's a timestamp it applies to the first byte */
      subbuf =
          gst_buffer_copy_region (buf, GST_BUFFER_COPY_ALL, offset,
          size - offset);
      GST_BUFFER_TIMESTAMP (subbuf) = GST_BUFFER_TIMESTAMP (buf);
      ret = dts->base_chain (pad, parent, subbuf);
      gst_buffer_unref (buf);
    }
  } else {
    ret = dts->base_chain (pad, parent, buf);
  }

done:
  return ret;

/* ERRORS */
not_enough_data:
  {
    GST_ELEMENT_ERROR (GST_ELEMENT (dts), STREAM, DECODE, (NULL),
        ("Insufficient data in buffer. Can't determine first_acess"));
    gst_buffer_unref (buf);
    return GST_FLOW_ERROR;
  }
bad_first_access_parameter:
  {
    GST_ELEMENT_ERROR (GST_ELEMENT (dts), STREAM, DECODE, (NULL),
        ("Bad first_access parameter (%d) in buffer", first_access));
    gst_buffer_unref (buf);
    return GST_FLOW_ERROR;
  }
}

static void
gst_dtsdec_set_property (GObject * object, guint prop_id, const GValue * value,
    GParamSpec * pspec)
{
  GstDtsDec *dts = GST_DTSDEC (object);

  switch (prop_id) {
    case PROP_DRC:
      dts->dynamic_range_compression = g_value_get_boolean (value);
      break;
    case PROP_MAKEUP_GAIN_DB:
      gst_dtsdec_apply_makeup_gain_db (dts, g_value_get_float (value));
      break;
    case PROP_DRC_MODE:
      dts->drc_mode = dts_drc_mode_from_string (g_value_get_string (value));
      break;
    case PROP_DRC_BOOST:
      dts->drc_boost_pct = dts_drc_clampf (g_value_get_float (value),
          DTS_DRC_PCT_MIN, DTS_DRC_PCT_MAX);
      break;
    case PROP_DRC_CUT:
      dts->drc_cut_pct = dts_drc_clampf (g_value_get_float (value),
          DTS_DRC_PCT_MIN, DTS_DRC_PCT_MAX);
      break;
    case PROP_CENTER_BOOST_DB:
      gst_dtsdec_apply_center_boost_db (dts, g_value_get_float (value));
      break;
    case PROP_PASSTHROUGH:
      dts->passthrough = g_value_get_int (value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
  }
}

static void
gst_dtsdec_get_property (GObject * object, guint prop_id, GValue * value,
    GParamSpec * pspec)
{
  GstDtsDec *dts = GST_DTSDEC (object);

  switch (prop_id) {
    case PROP_DRC:
      g_value_set_boolean (value, dts->dynamic_range_compression);
      break;
    case PROP_MAKEUP_GAIN_DB:
      g_value_set_float (value, dts->makeup_gain_db);
      break;
    case PROP_DRC_MODE:
      g_value_set_static_string (value,
          dts_drc_mode_to_string (dts->drc_mode));
      break;
    case PROP_DRC_BOOST:
      g_value_set_float (value, dts->drc_boost_pct);
      break;
    case PROP_DRC_CUT:
      g_value_set_float (value, dts->drc_cut_pct);
      break;
    case PROP_CENTER_BOOST_DB:
      g_value_set_float (value, dts->center_boost_db);
      break;
    case PROP_PASSTHROUGH:
      g_value_set_int (value, dts->passthrough);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
  }
}

typedef struct {
  GstDtsDec parent;
  gint pending;
  gboolean synced;
  AtmosState caps_atmos_state;
} GstTruehdMat;
typedef struct { GstDtsDecClass parent; } GstTruehdMatClass;
G_DEFINE_TYPE (GstTruehdMat, gst_truehd_mat, GST_TYPE_DTSDEC)

static gboolean
gst_truehd_mat_start (GstAudioDecoder * decoder)
{
  GstTruehdMat *self = (GstTruehdMat *) decoder;
  GstDtsDec *dts = GST_DTSDEC (decoder);
  self->pending = 0;
  self->synced = FALSE;
  self->caps_atmos_state = ATMOS_UNKNOWN;
  dts->pt_output_ok = TRUE;
  lgroute_init (&dts->hd_route, GST_ELEMENT (dts));
  /* Settled here, before the route arms, and kept until the element stops. */
  if (!dts->hd_route.native_es
      && g_file_test (TRUEHD_NATIVE_ES_MARKER, G_FILE_TEST_EXISTS)) {
    dts->hd_route.native_es = TRUE;
    lgroute_log ("truehd: native ES, opted in");
  }
  return TRUE;
}

static gboolean
gst_truehd_mat_stop (GstAudioDecoder * decoder)
{
  gst_dtsdec_hd_close (GST_DTSDEC (decoder));
  g_clear_pointer (&GST_DTSDEC (decoder)->stream_id, g_free);
  return TRUE;
}

static gboolean
gst_truehd_mat_set_format (GstAudioDecoder * decoder, GstCaps * caps)
{
  gint rate = 0;
  (void) decoder;
  if (gst_structure_has_field (gst_caps_get_structure (caps, 0), "rate")
      && (!gst_structure_get_int (gst_caps_get_structure (caps, 0), "rate", &rate)
          || (rate != 48000 && rate != 96000 && rate != 192000)))
    return FALSE;
  return TRUE;
}

/* adecswitch keeps this element across a TrueHD track switch, and the base
 * class's own STREAM_START flush leaves the advertised state alone (a seek
 * must not re-send caps). The new track decides its caps from its own first
 * major sync, so none of its frames goes out under the old track's. */
static gboolean
gst_truehd_mat_sink_event (GstAudioDecoder * decoder, GstEvent * event)
{
  GstTruehdMat *self = (GstTruehdMat *) decoder;
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START)
    self->caps_atmos_state = ATMOS_UNKNOWN;
  return GST_AUDIO_DECODER_CLASS (gst_truehd_mat_parent_class)->sink_event (decoder, event);
}

static GstFlowReturn
gst_truehd_mat_parse (GstAudioDecoder * decoder, GstAdapter * adapter,
    gint * offset, gint * length)
{
  gsize available = gst_adapter_available (adapter);
  const guint8 *data;
  (void) decoder;
  *offset = 0;
  *length = 0;
  if (available < 4)
    return GST_FLOW_EOS;
  data = gst_adapter_map (adapter, 4);
  *length = (GST_READ_UINT16_BE (data) & 0xfff) * 2;
  gst_adapter_unmap (adapter);
  if (*length < 8)
    return GST_FLOW_ERROR;
  return available >= (gsize) *length ? GST_FLOW_OK : GST_FLOW_EOS;
}

/* Closes HD and asks adecswitch for avdec_truehd; this frame is finished empty. */
static GstFlowReturn
gst_truehd_mat_fallback (GstAudioDecoder * decoder)
{
  GstTruehdMat *self = (GstTruehdMat *) decoder;
  GstDtsDec *dts = GST_DTSDEC (decoder);
  gint result;

  lgroute_log ("truehd: decoding instead (%s)",
      dts->hd_route.reason ? dts->hd_route.reason : "HD route not armed");
  gst_dtsdec_hd_close (dts);
  gst_element_post_message (GST_ELEMENT (dts),
      gst_message_new_element (GST_OBJECT (dts),
          gst_structure_new_empty ("truehdmat-fallback")));
  result = self->pending + 1;
  self->pending = 0;
  return gst_audio_decoder_finish_frame (decoder, NULL, result);
}

/* Native ES route only: the PCM carrier's caps stay as they were. */
static gboolean
gst_truehd_mat_set_caps (GstAudioDecoder * decoder, AtmosState state)
{
  GstCaps *caps = lgroute_carrier_caps ();
  /* LG lgaudiosink reports immersive=ATMOS if the boolean field is readable,
   * even when its value is FALSE. Omit the field for non-Atmos TrueHD. */
  if (state == ATMOS_PRESENT)
    gst_caps_set_simple (caps, "atmos", G_TYPE_BOOLEAN, TRUE, NULL);
  gboolean ok = gst_audio_decoder_set_output_caps (decoder, caps);
  gst_caps_unref (caps);
  return ok;
}

static GstFlowReturn
gst_truehd_mat_handle_frame (GstAudioDecoder * decoder, GstBuffer * input)
{
  GstTruehdMat *self = (GstTruehdMat *) decoder;
  GstDtsDec *dts = GST_DTSDEC (decoder);
  GstMapInfo map;
  AVPacket packet = { 0 };
  guint8 *data = NULL;
  gint size, result;
  AtmosState state;
  GstBuffer *output;

  if (!input) {
    if (self->pending) {
      result = self->pending;
      self->pending = 0;
      return gst_audio_decoder_finish_frame (decoder, NULL, result);
    }
    return GST_FLOW_OK;
  }
  if (!dts->spdif || dts->hd_route.failed) {
    /* hd_open arms the route, which settles native_es before any caps go out.
     * Only a track change right after the start still leaves native ES. */
    if (dts->hd_route.failed || !gst_dtsdec_hd_open (dts, AV_CODEC_ID_TRUEHD)
        || (!dts->hd_route.native_es && !dts->hd_route.configured
            && !gst_dtsdec_hd_set_caps (dts)))
      return gst_truehd_mat_fallback (decoder);
  }
  if (!gst_buffer_map (input, &map, GST_MAP_READ))
    return GST_FLOW_ERROR;
  if (map.size >= 8 && GST_READ_UINT32_BE (map.data + 4) == 0xf8726fba
      && (map.size < 10 || (map.data[8] >> 4) > 2)) {
    gst_buffer_unmap (input, &map);
    /* The 44.1 kHz family has no MAT carrier; later frames follow the failed path. */
    dts->hd_route.failed = TRUE;
    dts->hd_route.reason = "TrueHD rate outside the 48 kHz family";
    return gst_truehd_mat_fallback (decoder);
  }
  if (!self->synced) {
    self->synced = map.size >= 10
        && GST_READ_UINT32_BE (map.data + 4) == 0xf8726fba;
    if (!self->synced) {
      gst_buffer_unmap (input, &map);
      return gst_audio_decoder_finish_frame (decoder, NULL, 1);
    }
  }
  /* Native ES route: LG's sink reads Atmos off the carrier caps, so they are
   * set once, at the first frame whose profile is known, never from a guess
   * that a later major sync would flip. Frames before it finish empty, like the
   * ones before the first sync. A known profile that differs from the
   * advertised one (a real change mid-stream) updates them; a minor sync or
   * an invalid major sync (unknown) never does. */
  if (dts->hd_route.native_es) {
    state = truehd_atmos_profile (map.data, map.size);
    if (state == ATMOS_UNKNOWN && self->caps_atmos_state == ATMOS_UNKNOWN) {
      gst_buffer_unmap (input, &map);
      return gst_audio_decoder_finish_frame (decoder, NULL, 1);
    }
    if (state != ATMOS_UNKNOWN && state != self->caps_atmos_state) {
      if (!gst_truehd_mat_set_caps (decoder, state)) {
        gst_buffer_unmap (input, &map);
        return gst_truehd_mat_fallback (decoder);
      }
      self->caps_atmos_state = state;
      lgroute_log ("truehd: MAT carrier caps %s Atmos",
          state == ATMOS_PRESENT ? "with" : "without");
    }
  }
  if (avio_open_dyn_buf (&dts->spdif->pb) < 0) {
    gst_buffer_unmap (input, &map);
    return GST_FLOW_ERROR;
  }
  packet.data = map.data;
  packet.size = map.size;
  packet.pts = packet.dts = AV_NOPTS_VALUE;
  result = av_write_frame (dts->spdif, &packet);
  size = avio_close_dyn_buf (dts->spdif->pb, &data);
  dts->spdif->pb = NULL;
  gst_buffer_unmap (input, &map);
  if (result < 0 || size < 0) {
    av_free (data);
    return GST_FLOW_ERROR;
  }
  self->pending++;
  if (!size) {
    av_free (data);
    return GST_FLOW_OK;
  }
  output = gst_buffer_new_wrapped_full (0, data, size, 0, size, data, av_free);
  dts->pt_output_ok = dts->pt_output_ok && gst_dtsdec_passthrough_allowed (dts);
  if (!dts->pt_output_ok)
    gst_buffer_memset (output, 0, 0, size);
  gst_dtsdec_hd_lead (dts, output);
  result = self->pending;
  self->pending = 0;
  return gst_audio_decoder_finish_frame (decoder, output, result);
}

static void
gst_truehd_mat_flush (GstAudioDecoder * decoder, gboolean hard)
{
  GstTruehdMat *self = (GstTruehdMat *) decoder;
  GstDtsDec *dts = GST_DTSDEC (decoder);
  (void) hard;
  self->pending = 0;
  self->synced = FALSE;
  /* Seeking resets MAT accumulation, not the already configured renderer. */
  avformat_free_context (dts->spdif);
  dts->spdif = NULL;
}

static GstCaps *
gst_truehd_mat_getcaps (GstAudioDecoder * decoder, GstCaps * filter)
{
  GstCaps *caps = gst_pad_get_pad_template_caps (GST_AUDIO_DECODER_SINK_PAD (decoder));
  if (filter) {
    GstCaps *result = gst_caps_intersect_full (filter, caps, GST_CAPS_INTERSECT_FIRST);
    gst_caps_unref (caps);
    caps = result;
  }
  return caps;
}

static void
gst_truehd_mat_class_init (GstTruehdMatClass * klass)
{
  GstAudioDecoderClass *decoder = GST_AUDIO_DECODER_CLASS (klass);
  GstElementClass *element = GST_ELEMENT_CLASS (klass);
  GstPadTemplate *sink = gst_pad_template_new ("sink", GST_PAD_SINK,
      GST_PAD_ALWAYS, gst_caps_from_string ("audio/x-true-hd"));
  gst_element_class_set_static_metadata (element, "TrueHD MAT passthrough",
      "Codec/Decoder/Audio", "Send TrueHD unchanged to an eARC receiver", "DTS restore");
  gst_element_class_add_pad_template (element, sink);
  decoder->start = gst_truehd_mat_start;
  decoder->stop = gst_truehd_mat_stop;
  decoder->set_format = gst_truehd_mat_set_format;
  decoder->parse = gst_truehd_mat_parse;
  decoder->sink_event = gst_truehd_mat_sink_event;
  decoder->handle_frame = gst_truehd_mat_handle_frame;
  decoder->flush = gst_truehd_mat_flush;
  decoder->getcaps = gst_truehd_mat_getcaps;
}

static void
gst_truehd_mat_init (GstTruehdMat * self)
{
  (void) self;
}

static gboolean
dtsdec_element_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (dtsdec_debug, "dtsdec", 0, "DTS/DCA audio decoder");

  /* The static FFmpeg is private to this plugin, so this only quiets it: it
   * warns "not compiled with thread support" on every avcodec_open2(). */
  av_log_set_level (AV_LOG_ERROR);

  return gst_element_register (plugin, "dtsdec", GST_RANK_PRIMARY,
      GST_TYPE_DTSDEC)
      && gst_element_register (plugin, "truehdmat", GST_RANK_NONE,
        gst_truehd_mat_get_type ());
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  return GST_ELEMENT_REGISTER (dtsdec, plugin);
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    dtsdec,
    "Decodes DTS audio streams",
    plugin_init, VERSION, "GPL", GST_PACKAGE_NAME, GST_PACKAGE_ORIGIN);
