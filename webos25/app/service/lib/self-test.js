/* Self-test (webOS 25): decodes each test clip that is on the TV through the real media
 * registry. Split out of service.js; the code is moved as it was. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var LOG = require("./constants").LOG;
var PAYLOAD_TESTS = require("./constants").PAYLOAD_TESTS;
var W25_REG_TARGET = require("./constants").W25_REG_TARGET;
var W25_THD_LIBS = require("./constants").W25_THD_LIBS;

/* =======================================================================
 * Self-test (webOS 25): decode each test clip that is on the TV through the REAL
 * media registry and report PASS/FAIL per container. This exercises the
 * exact demux+decode chain the media pipeline uses, so a PASS means the
 * patch is actually working (independent of speakers / the output stage).
 * A decode that produces real PCM yields a multi-100KB WAV; a broken chain
 * (demuxer doesn't emit audio/x-dts, or no decoder) yields a header-only or
 * absent file. Author constants only.
 * ===================================================================== */
var TEST_WAV_MIN = 100000;   // bytes; a real decode is far larger, a fail is ~44 (header) or 0
// `dec` is per-case because the TrueHD sample does not go through dtsdec. The
// TrueHD case is MKV, not TS, deliberately: a BluRay TrueHD track carries an AC-3
// substream on the SAME PID, so a TS case passes by decoding the AC-3 core even
// when the TrueHD pad was never exposed -- it would report the patch working when
// it is not. Matroska has no such fallback, so a PASS there is a real TrueHD decode.
var TEST_CASES = [
  { key: "mp4",    file: "DTS-in-mp4.mp4",     demux: "qtdemux",       dec: "dtsdec" },
  { key: "ts",     file: "DTS-HD-MA-5.1.ts",   demux: "tsdemux",       dec: "dtsdec" },
  { key: "m2ts",   file: "DTS-HD-MA-5.1.m2ts", demux: "tsdemux",       dec: "dtsdec" },
  { key: "truehd", file: "TrueHD-5.1.mkv",     demux: "matroskademux", dec: "avdec_truehd" }
];
function w25SelfTest() {
  var lines = [
    "set -u",
    APPBASE_PRELUDE,
    'LOG=' + LOG,
    'REG=' + W25_REG_TARGET,
    'OUT=/tmp/dtsenabler_selftest.wav',
    'export LD_LIBRARY_PATH=' + W25_THD_LIBS,
    '# GST_REGISTRY_FORK=no per CLAUDE.md rule 4: without it a plugin-scanner fork can hold the'
    + '' ,
    '# HBC exec pipe open past gst-launch itself. timeout 60 (was 25): the FIRST case pays the'
    ,
    '# whole cold-start cost (registry + dtsdec load); 25s was measured too tight under'
    ,
    '# post-boot load on the real C5 (2026-08-18) while the decode itself was fine.'
    ,
    'export GST_REGISTRY_1_0="$REG" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no',
    'echo "DTSDEC=$(gst-inspect-1.0 dtsdec >/dev/null 2>&1 && echo 1 || echo 0)"',
    'echo "TRUEHDDEC=$(gst-inspect-1.0 avdec_truehd >/dev/null 2>&1 && echo 1 || echo 0)"'
  ];
  TEST_CASES.forEach(function (t) {
    var f = PAYLOAD_TESTS + "/" + t.file;
    lines.push('F="' + f + '"');
    lines.push('rm -f "$OUT"');
    lines.push('if [ -f "$F" ]; then');
    lines.push('  timeout 60 gst-launch-1.0 -q filesrc location="$F" ! ' + t.demux + ' name=d d. ! queue ! ' + t.dec + ' ! audioconvert ! wavenc ! filesink location="$OUT" >/dev/null 2>&1');
    lines.push('  SZ=$(stat -c%s "$OUT" 2>/dev/null || echo 0)');
    lines.push('  if [ "$SZ" -ge ' + TEST_WAV_MIN + ' ]; then echo "' + t.key + '=PASS:$SZ"; else echo "' + t.key + '=FAIL:$SZ"; fi');
    lines.push('else echo "' + t.key + '=MISSING:0"; fi');
  });
  lines.push('rm -f "$OUT" 2>/dev/null');
  lines.push("exit 0");
  return lines.join("\n");
}

module.exports = {
  TEST_WAV_MIN: TEST_WAV_MIN,
  TEST_CASES: TEST_CASES,
  w25SelfTest: w25SelfTest
};
