/* In-app A/B preview (webOS 25; DTS path only). Split out of service.js; the code is
 * moved as it was. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var PAYLOAD_TESTS = require("./constants").PAYLOAD_TESTS;
var W25_DEST = require("./constants").W25_DEST;
var W25_THD_LIBS = require("./constants").W25_THD_LIBS;
var DTS_GAIN_CONF = require("./makeup-gain").DTS_GAIN_CONF;
var PRESET_MAP = require("./makeup-gain").PRESET_MAP;
var THD_GAIN_CONF = require("./makeup-gain").THD_GAIN_CONF;
var TEST_WAV_MIN = require("./self-test").TEST_WAV_MIN;

/* =======================================================================
 * In-app A/B preview (webOS 25; DTS path only)
 * ---------------------------------------------------------------------
 * Renders the bundled DTS sample TWICE through `dtsdec` -- once with the
 * whole DRC/gain path inert (A: drc-mode=off, gain 0, centre 0) and once
 * with the user's SAVED gain.conf settings (B) -- so the difference can be
 * heard on identical content, back to back, without leaving the app.
 *
 * WHY PROPERTIES, NOT THE CONFIG FILE: every variant is expressed as
 * dtsdec GObject properties on the gst-launch command line (drc-mode,
 * drc-boost, drc-cut, makeup-gain-db, center-boost-db). gain.conf is
 * therefore never written, moved or even re-read, so the A/B cannot leave
 * the user's settings altered. The script hashes BOTH gain.conf files
 * before and after and returns the hashes so that is provable, not
 * merely asserted.
 *
 * WHERE THE RENDERED WAVs GO -- the app's own install dir, next to the
 * bundled samples ($APPBASE/payload/testfiles). Reason: the shipped
 * play-by-ear buttons already load `payload/testfiles/DTS-in-mp4.mp4` as
 * a RELATIVE URL from index.html and that works on the device, so a file
 * dropped in that same directory is reachable by the same mechanism.
 * /tmp has no such evidence behind it and is very likely outside the
 * app's document root, so it is not used. The directory is probed for
 * writability first and the call fails cleanly (never silently) if it is
 * read-only.
 *
 * VERIFIED ON DEVICE (C5, webOS 25): a 16-bit stereo RIFF/WAV from that
 * directory DOES play through the platform pipeline --
 *   gst-launch-1.0 playbin3 uri=file://<app>/payload/testfiles/..._a.wav
 * reaches EOS cleanly. The renders stay 16-bit stereo PCM (most broadly
 * supported WAV flavour, ~6x smaller than the native 5.1/S32 output);
 * both variants go through the identical downmix, so the A-vs-B
 * difference is preserved.
 *
 * WHY THE FILENAMES CARRY A STAMP: the player must never serve the
 * PREVIOUS render, but a `?r=<n>` cache-buster on the URL is fatal here.
 * webOS hands the <audio> src to starfish-media-pipeline, whose filesrc
 * URI handler does NOT strip the query, so it opens the literal path
 * "..._a.wav?r=1" and fails with "Resource not found" (reproduced with
 * playbin3 on the TV; that is the "player refused the clip" report).
 * A fresh basename per render gives a genuinely distinct URL with no
 * query string at all.
 *
 * MEASUREMENT: a second pass per variant through GStreamer's `level`
 * element (there is no ffmpeg on the TV), parsed from `gst-launch-1.0 -m`
 * bus messages. This pass deliberately does NOT include the stereo
 * capsfilter, so the numbers describe the decoder's native output. If
 * `level` is not registered on this TV the numbers are reported as "na"
 * rather than invented.
 * ===================================================================== */
var AB_SAMPLE    = "DTS-in-mp4.mp4";              // bundled clip used for both variants
var AB_PREFIX    = "dtsenabler_ab_";              // every render matches AB_PREFIX + "*.wav"
var AB_REL_URL   = "payload/testfiles/";          // relative to index.html (see above)
var AB_MIN_BYTES = TEST_WAV_MIN;                  // same "real PCM" floor as the self-test
var AB_TIMEOUT_S = 40;                            // per gst-launch run; a real render is ~seconds
var AB_LEVEL_NS  = 100000000;                     // `level interval=` -> one report per 100 ms

/* awk program that turns `gst-launch-1.0 -m` level messages into
 * "<tag>_MEAN=" (arithmetic mean of every per-channel rms dB value) and
 * "<tag>_PEAK=" (max per-channel peak dB). Tokens that are not numeric
 * (notably "-inf" for digital silence) are skipped rather than coerced to
 * 0, which would drag the mean up. Written to the TV via a base64 heredoc
 * and run with `awk -f`, the same way the install awk programs are, so no
 * part of it survives the write as shell syntax. */
var AB_LEVEL_AWK = [
  '{',
  '  n = index($0, "rms=(GValueArray)<"); if (n == 0) next;',
  '  s = substr($0, n + 18); e = index(s, ">"); if (e == 0) next; r = substr(s, 1, e - 1);',
  '  n = index($0, "peak=(GValueArray)<"); if (n == 0) next;',
  '  s = substr($0, n + 19); e = index(s, ">"); if (e == 0) next; p = substr(s, 1, e - 1);',
  '  c = split(r, a, ",");',
  '  for (i = 1; i <= c; i++) {',
  '    v = a[i]; sub(/^[^0-9+-]*/, "", v);',
  '    if (v !~ /^[+-]?[0-9]/) continue;',
  '    x = v + 0; if (x > -900) { sum += x; cnt++ }',
  '  }',
  '  c = split(p, a, ",");',
  '  for (i = 1; i <= c; i++) {',
  '    v = a[i]; sub(/^[^0-9+-]*/, "", v);',
  '    if (v !~ /^[+-]?[0-9]/) continue;',
  '    x = v + 0; if (!hp || x > pk) { pk = x; hp = 1 }',
  '  }',
  '}',
  'END {',
  '  if (cnt > 0) printf "%s_MEAN=%.1f\\n", t, sum / cnt; else printf "%s_MEAN=na\\n", t;',
  '  if (hp) printf "%s_PEAK=%.1f\\n", t, pk; else printf "%s_PEAK=na\\n", t;',
  '}'
].join("\n");

/** Build the dtsdec property list for one A/B variant. Every value is one
 *  of our own server-clamped numbers or a fixed PRESET_MAP mode literal,
 *  so nothing caller-controlled reaches the shell. */
function w25AbProps(gainDb, presetName, centerDb) {
  var p = PRESET_MAP[presetName];
  return [
    "drc-mode=" + p.mode,
    "drc-boost=" + p.boost,
    "drc-cut=" + p.cut,
    "makeup-gain-db=" + gainDb.toFixed(1),
    "center-boost-db=" + centerDb.toFixed(1)
  ].join(" ");
}

/**
 * The A/B render + measure script. `saved` is {gain, preset, center} as
 * read back from the DTS gain.conf, i.e. variant B. `nameA`/`nameB` are the
 * stamped basenames for this render (see AB_PREFIX above).
 *
 * Exit codes are captured straight after each `gst-launch` (never after a
 * pipe, where `$?` would be the parser's status), and every file is size-
 * checked before it is reported as rendered.
 */
function w25AbScript(saved, nameA, nameB) {
  var propsA = w25AbProps(0, "off", 0);
  var propsB = w25AbProps(saved.gain, saved.preset, saved.center);
  var b64awk = Buffer.from(AB_LEVEL_AWK, "utf8").toString("base64");
  return [
    "set -u",
    APPBASE_PRELUDE,
    'DIR="' + PAYLOAD_TESTS + '"',
    'SRC="$DIR/' + AB_SAMPLE + '"',
    'A="$DIR/' + nameA + '"',
    'B="$DIR/' + nameB + '"',
    'AWKF=/tmp/dtsenabler_ab_level.awk',
    'MSG=/tmp/dtsenabler_ab_level.txt',
    // dtsdec is NOT on the default plugin path, and the TrueHD ffmpeg libs live
    // with our payload.
    // GST_REGISTRY_FORK=no keeps the plugin scanner in-process so it cannot hold
    // the HBC exec pipe open (see CLAUDE.md).
    'export LD_LIBRARY_PATH=' + W25_THD_LIBS,
    'export GST_PLUGIN_PATH=' + W25_DEST,
    'export GST_REGISTRY_FORK=no',
    // --- config fingerprints BEFORE anything runs -------------------------
    'conf_hash() { if [ -f "$1" ]; then h=$(md5sum "$1" 2>/dev/null | cut -d" " -f1); [ -n "$h" ] || h=nohash; else h=absent; fi; printf "%s" "$h"; }',
    'DTS_CONF_BEFORE=$(conf_hash "' + DTS_GAIN_CONF + '")',
    'THD_CONF_BEFORE=$(conf_hash "' + THD_GAIN_CONF + '")',
    'echo "DTS_CONF_BEFORE=$DTS_CONF_BEFORE"',
    'echo "THD_CONF_BEFORE=$THD_CONF_BEFORE"',
    'bail() { echo "ERR=$1"; echo "DIR=$DIR"; echo "DTS_CONF_AFTER=$DTS_CONF_BEFORE"; echo "THD_CONF_AFTER=$THD_CONF_BEFORE"; exit 0; }',
    // --- preconditions ----------------------------------------------------
    '[ -f "$SRC" ] || bail sample-missing',
    // Purge by prefix, not just this render's two names: earlier stamped takes
    // would otherwise pile up in the app dir.
    'rm -f "$DIR"/' + AB_PREFIX + '*.wav "$MSG" "$AWKF" 2>/dev/null',
    'PROBE="$DIR/.dtsenabler_ab_probe"',
    'if touch "$PROBE" 2>/dev/null; then rm -f "$PROBE" 2>/dev/null; else bail render-dir-readonly; fi',
    'if gst-inspect-1.0 level >/dev/null 2>&1; then HAVE_LEVEL=1; else HAVE_LEVEL=0; fi',
    'echo "LEVEL=$HAVE_LEVEL"',
    'base64 -d > "$AWKF" <<\'B64ABAWK\'',
    b64awk,
    "B64ABAWK",
    // --- render one variant to a 16-bit stereo WAV ------------------------
    'render() {',
    '  tag=$1; out=$2; shift 2',
    '  rm -f "$out" 2>/dev/null',
    '  timeout ' + AB_TIMEOUT_S + ' gst-launch-1.0 -q filesrc location="$SRC" ! qtdemux ! dtsdec "$@" ! audioconvert ! "audio/x-raw,format=S16LE,channels=2" ! wavenc ! filesink location="$out" >/dev/null 2>&1',
    '  rc=$?',
    '  sz=$(stat -c%s "$out" 2>/dev/null || echo 0)',
    '  echo "${tag}_RC=$rc"',
    '  echo "${tag}_BYTES=$sz"',
    '  echo "${tag}_PROPS=$*"',
    '}',
    // --- measure one variant with the `level` element ---------------------
    'measure() {',
    '  tag=$1; shift',
    '  if [ "$HAVE_LEVEL" != "1" ]; then echo "${tag}_MEAN=na"; echo "${tag}_PEAK=na"; return; fi',
    '  rm -f "$MSG" 2>/dev/null',
    '  timeout ' + AB_TIMEOUT_S + ' gst-launch-1.0 -m filesrc location="$SRC" ! qtdemux ! dtsdec "$@" ! audioconvert ! level interval=' + AB_LEVEL_NS + ' ! fakesink > "$MSG" 2>/dev/null',
    '  rc=$?',
    '  if [ "$rc" -eq 0 ] && [ -s "$MSG" ]; then awk -v t="$tag" -f "$AWKF" "$MSG"; else echo "${tag}_MEAN=na"; echo "${tag}_PEAK=na"; fi',
    '  rm -f "$MSG" 2>/dev/null',
    '}',
    'render A "$A" ' + propsA,
    'render B "$B" ' + propsB,
    'measure A ' + propsA,
    'measure B ' + propsB,
    'rm -f "$AWKF" 2>/dev/null',
    // --- config fingerprints AFTER ---------------------------------------
    'DTS_CONF_AFTER=$(conf_hash "' + DTS_GAIN_CONF + '")',
    'THD_CONF_AFTER=$(conf_hash "' + THD_GAIN_CONF + '")',
    'echo "DTS_CONF_AFTER=$DTS_CONF_AFTER"',
    'echo "THD_CONF_AFTER=$THD_CONF_AFTER"',
    "exit 0"
  ].join("\n");
}

/** Delete the rendered A/B wavs (the app calls this when it goes away). */
function w25AbCleanupScript() {
  return [
    "set -u",
    APPBASE_PRELUDE,
    'rm -f "' + PAYLOAD_TESTS + '"/' + AB_PREFIX + '*.wav 2>/dev/null',
    'echo OK',
    "exit 0"
  ].join("\n");
}

/** Parse "<tag>_*" keys out of the A/B script output into a variant object. */
function abVariant(kv, tag, name, label) {
  var bytes = parseInt(kv[tag + "_BYTES"], 10);
  if (!isFinite(bytes)) bytes = 0;
  function num(v) { var n = parseFloat(v); return isFinite(n) ? n : null; }
  return {
    label: label,
    file: name,
    url: AB_REL_URL + name,
    bytes: bytes,
    rendered: parseInt(kv[tag + "_RC"], 10) === 0 && bytes >= AB_MIN_BYTES,
    props: kv[tag + "_PROPS"] || "",
    meanDb: num(kv[tag + "_MEAN"]),
    peakDb: num(kv[tag + "_PEAK"])
  };
}

module.exports = {
  AB_SAMPLE: AB_SAMPLE,
  AB_PREFIX: AB_PREFIX,
  w25AbScript: w25AbScript,
  w25AbCleanupScript: w25AbCleanupScript,
  abVariant: abVariant
};
