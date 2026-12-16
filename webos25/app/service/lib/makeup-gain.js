/* Make-up gain config files: clamping, presets and the shell that writes and reads
 * gain.conf. Split out of service.js; the code is moved as it was. */
"use strict";

var W25_DEST = require("./constants").W25_DEST;
var W25_THD_DEST = require("./constants").W25_THD_DEST;

/* =======================================================================
 * Make-up gain config files (per the EPIC config-file contract): a single
 * ASCII dB float, read by each decoder at init (dts25/gain.conf ->
 * gstdtsdec, truehd/gain.conf -> the ffmpeg mlpdec.c patch). Written from
 * the app via rootExec, mirroring the existing config-write pattern above
 * (mkdir -p the parent, write, no live-file editing needed here since
 * these are OUR files, not a bind-mount override of an LG /etc file).
 * No gstreamer registry re-init needed -- the decoder reads its config at
 * the NEXT playback init, so the value just needs to be on disk.
 * ===================================================================== */
var DTS_GAIN_CONF = W25_DEST + "/gain.conf";
var THD_GAIN_CONF = W25_THD_DEST + "/gain.conf";

/**
 * Clamp a caller-supplied gain to the contract range [-20, +20] dB and
 * round to 0.1 dB. Returns null (never NaN) for anything non-finite so
 * callers can reject bad input instead of silently writing garbage.
 */
function clampGainDb(v) {
  var n = Number(v);
  if (!isFinite(n)) return null;
  if (n < -20) n = -20;
  else if (n > 20) n = 20;
  return Math.round(n * 10) / 10;
}

/**
 * Clamp a caller-supplied center (dialogue) boost to the contract range
 * [-10, +10] dB and round to 0.1 dB. Returns null for non-finite input,
 * mirroring clampGainDb.
 */
function clampCenterDb(v) {
  var n = Number(v);
  if (!isFinite(n)) return null;
  if (n < -10) n = -10;
  else if (n > 10) n = 10;
  return Math.round(n * 10) / 10;
}

/* DRC preset -> config mapping (EPIC "Preset mapping", binding). Boost/cut
 * are irrelevant when mode is "off" (the decoder's inert guarantee bypasses
 * the whole DRC path), but we still write the contract's documented
 * defaults (100/100) for those fields rather than leaving them unset. */
var PRESET_MAP = {
  off:    { mode: "off",  boost: 100, cut: 100 },
  light:  { mode: "line", boost: 50,  cut: 50 },
  medium: { mode: "line", boost: 100, cut: 100 },
  night:  { mode: "rf",   boost: 100, cut: 100 }
};
var PRESET_ORDER = ["off", "light", "medium", "night"];

/** Validate a caller-supplied preset name against the enum. Returns the
 *  canonical key or null (never a caller-controlled string) so it can only
 *  ever reach the shell as one of the fixed PRESET_ORDER literals. */
function normalizePreset(v) {
  return (typeof v === "string" && PRESET_MAP.hasOwnProperty(v)) ? v : null;
}

/** Reverse-map a (mode, boost, cut) tuple read back from disk to the
 *  closest known preset name, for the UI to display. "off" always maps to
 *  Off regardless of boost/cut (they're inert there, per the decoders'
 *  inert guarantee). An exact match wins; otherwise fall back to the
 *  nearest named preset for that mode (Medium for a hand-edited "line",
 *  Night for a hand-edited "rf") so a config authored outside the app
 *  still shows a sane preset instead of nothing. */
function presetFromConfig(mode, boost, cut) {
  if (mode === "off") return "off";
  if (mode === "line") return (boost === 50 && cut === 50) ? "light" : "medium";
  if (mode === "rf") return "night";
  return "off";
}

/** Any DRC mode string other than "off"/"line"/"rf" (missing key, typo,
 *  hand-edit) falls back to "off", per the contract's "invalid -> default". */
function validDrcMode(v) { return (v === "off" || v === "line" || v === "rf") ? v : "off"; }

/** drc_boost / drc_cut percentage read back from disk; unparseable -> the
 *  contract default of 100. */
function drcPct(v) { return isFinite(parseFloat(v)) ? Math.round(Number(v)) : 100; }

/** Turn the KEY=VALUE output of w25GetGainScript() into the per-codec
 *  settings the UI (and the A/B preview) work in: {gain, preset, center}.
 *  Missing/unparseable values become the contract defaults (0 dB, preset
 *  Off, 0 dB centre), mirroring the decoders' own fault-tolerant parsing. */
function parseSavedConfig(kv) {
  function one(gainKey, drcKey, boostKey, cutKey, centerKey) {
    var gain = clampGainDb(parseFloat(kv[gainKey]));
    var center = clampCenterDb(parseFloat(kv[centerKey]));
    return {
      gain: gain === null ? 0 : gain,
      preset: presetFromConfig(validDrcMode(kv[drcKey]), drcPct(kv[boostKey]), drcPct(kv[cutKey])),
      center: center === null ? 0 : center
    };
  }
  return {
    dts: one("DTS_GAIN", "DTS_DRC", "DTS_BOOST", "DTS_CUT", "DTS_CENTER"),
    truehd: one("THD_GAIN", "THD_DRC", "THD_BOOST", "THD_CUT", "THD_CENTER")
  };
}

/** Write BOTH gain.conf files (temp file + mv so a decoder never reads a
 *  half-written file). mkdir -p the parent dirs first -- they may not
 *  exist yet if Enable was never run (decoders default to 0.0 dB unity
 *  regardless, per the contract's fault-tolerant default).
 *
 *  Each file gets the bare-float gain line FIRST (existing behavior,
 *  unchanged -- the decoders' first-data-line parse and w25ReadGain()
 *  below both depend on that), followed by the new `key=value` lines from
 *  the EPIC config contract. All substituted values are our own
 *  server-clamped numbers or one of the fixed PRESET_MAP mode strings, so
 *  nothing caller-controlled ever reaches the shell unescaped. */
function w25GainConfPrintf(path, gainDb, presetName, centerDb) {
  var p = PRESET_MAP[presetName];
  return 'printf "%s\\n%s\\n%s\\n%s\\n%s\\n" "' + gainDb.toFixed(1) + '" ' +
    '"drc=' + p.mode + '" "drc_boost=' + p.boost + '" "drc_cut=' + p.cut + '" ' +
    '"center=' + centerDb.toFixed(1) + '" > "' + path + '.tmp" && mv -f "' +
    path + '.tmp" "' + path + '"';
}

function w25GainConfWrite(path, gainDb, presetName, centerDb) {
  return w25GainConfPrintf(path, gainDb, presetName, centerDb) +
    ' || echo "FAIL: write ' + path + '"';
}

/* First-run audio defaults, seeded by Enable (and by restore/install.sh's
 * seed_gain_conf -- keep the two in sync, CLAUDE.md rule 3) when no
 * gain.conf exists yet.
 *
 * Gain and DRC shipped OPT-IN while the DSP was still unproven: no config
 * file meant fully inert (0.0 dB, DRC off), so enabling could not change
 * anyone's sound. Now that the curve is validated on-device, opt-in costs
 * more than it buys -- an untouched install leaves DTS/TrueHD quieter and
 * un-managed next to native AAC/AC-3, the very thing the feature fixes.
 * Users tune down from here rather than having to discover they must tune up.
 *
 * The values are EMPIRICAL, not theoretical: +5.0 dB with DRC line 100/100
 * is what the maintainer settled on by ear on a real C5 and ran as a hand-set
 * config (verified on-device 2026-07-29). It is also peak-safe by
 * construction -- line mode cuts 2:1 above -20 dBFS and limits 20:1 above
 * -10 dBFS -- and DRC-on mirrors LG's own native default for Dolby. */
var SEED_GAIN_DB = 5.0;
var SEED_PRESET = "medium";
var SEED_CENTER_DB = 0.0;

/** Seed one gain.conf, but ONLY when it does not exist yet -- Enable must
 *  never overwrite settings the user saved (re-running Enable is a normal
 *  recovery step). Logs rather than echoing, so Enable's stdout stays the
 *  bare "OK" its caller expects. */
function w25GainConfSeedScript(path) {
  return 'if [ -f "' + path + '" ]; then log "note: ' + path + ' exists; keeping saved audio settings"; ' +
    'elif ' + w25GainConfPrintf(path, SEED_GAIN_DB, SEED_PRESET, SEED_CENTER_DB) + '; then ' +
    'log "seeded first-run audio defaults -> ' + path + ' (+' + SEED_GAIN_DB.toFixed(1) +
    ' dB, DRC ' + PRESET_MAP[SEED_PRESET].mode + ' ' + PRESET_MAP[SEED_PRESET].boost +
    '/' + PRESET_MAP[SEED_PRESET].cut + ')"; ' +
    'else log "WARN: could not seed ' + path + '"; fi';
}

function w25SetGainScript(dtsDb, dtsPreset, dtsCenter, thdDb, thdPreset, thdCenter) {
  return [
    "set -u",
    'mkdir -p "' + W25_DEST + '" "' + W25_THD_DEST + '" || { echo "FAIL: mkdir"; exit 0; }',
    w25GainConfWrite(DTS_GAIN_CONF, dtsDb, dtsPreset, dtsCenter),
    w25GainConfWrite(THD_GAIN_CONF, thdDb, thdPreset, thdCenter),
    'echo OK',
    "exit 0"
  ].join("\n");
}

/** Read both gain.conf files back (for the UI to show the current value).
 *  Parses the same way the decoders do (see EPIC config-file contract): skip
 *  `#` comment lines and blank lines, take the first data line, strip its
 *  whitespace. So a hand-edited config with a comment reads back correctly. */
function w25ReadGain(path) {
  return "$(awk '/^[[:space:]]*#/{next} /^[[:space:]]*$/{next} " +
         "{gsub(/[[:space:]]/,\"\"); print; exit}' \"" + path + "\" 2>/dev/null)";
}

/** Read a single `key=value` line back out of a gain.conf, tolerating
 *  comments/blank lines and surrounding whitespace. Missing key -> empty
 *  string (the caller applies the contract's default). `key` is always one
 *  of our own literal constants, never caller input. */
function w25ReadKey(path, key) {
  // NB: copy $1 into a local (k) instead of gsub()-ing $1 directly. Assigning to
  // a field makes awk REBUILD $0 from the fields joined by OFS (a space), which
  // destroys the "=" -- so the later sub(/^[^=]*=/) matches nothing and the whole
  // "drc=rf" line comes back as "drcrf". That is not a BusyBox quirk; every awk
  // does it. Verified on the TV (BusyBox v1.35.0): buggy form -> "drcrf",
  // this form -> "rf".
  return "$(awk -F= '/^[[:space:]]*#/{next} { k=$1; gsub(/[[:space:]]/,\"\",k); " +
         'if (k == "' + key + '") { v=$0; sub(/^[^=]*=/,"",v); gsub(/[[:space:]]/,"",v); print v; exit } }\' "' +
         path + '" 2>/dev/null)';
}

function w25GetGainScript() {
  return [
    "DTS_GAIN=" + w25ReadGain(DTS_GAIN_CONF),
    "DTS_DRC=" + w25ReadKey(DTS_GAIN_CONF, "drc"),
    "DTS_BOOST=" + w25ReadKey(DTS_GAIN_CONF, "drc_boost"),
    "DTS_CUT=" + w25ReadKey(DTS_GAIN_CONF, "drc_cut"),
    "DTS_CENTER=" + w25ReadKey(DTS_GAIN_CONF, "center"),
    "THD_GAIN=" + w25ReadGain(THD_GAIN_CONF),
    "THD_DRC=" + w25ReadKey(THD_GAIN_CONF, "drc"),
    "THD_BOOST=" + w25ReadKey(THD_GAIN_CONF, "drc_boost"),
    "THD_CUT=" + w25ReadKey(THD_GAIN_CONF, "drc_cut"),
    "THD_CENTER=" + w25ReadKey(THD_GAIN_CONF, "center"),
    'echo "DTS_GAIN=$DTS_GAIN"',
    'echo "DTS_DRC=$DTS_DRC"',
    'echo "DTS_BOOST=$DTS_BOOST"',
    'echo "DTS_CUT=$DTS_CUT"',
    'echo "DTS_CENTER=$DTS_CENTER"',
    'echo "THD_GAIN=$THD_GAIN"',
    'echo "THD_DRC=$THD_DRC"',
    'echo "THD_BOOST=$THD_BOOST"',
    'echo "THD_CUT=$THD_CUT"',
    'echo "THD_CENTER=$THD_CENTER"',
    "exit 0"
  ].join("\n");
}

module.exports = {
  DTS_GAIN_CONF: DTS_GAIN_CONF,
  THD_GAIN_CONF: THD_GAIN_CONF,
  clampGainDb: clampGainDb,
  clampCenterDb: clampCenterDb,
  PRESET_MAP: PRESET_MAP,
  PRESET_ORDER: PRESET_ORDER,
  normalizePreset: normalizePreset,
  parseSavedConfig: parseSavedConfig,
  w25GainConfSeedScript: w25GainConfSeedScript,
  w25SetGainScript: w25SetGainScript,
  w25GetGainScript: w25GetGainScript
};
