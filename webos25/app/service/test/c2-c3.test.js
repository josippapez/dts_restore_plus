"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {ROOT, service, C, sh, write, exe, run, ok} = require("./helpers");
var {tv} = require("./c2-tv");
var V = require("../../js/view.js");
var mkv = require("../lib/mkv-fix");

/* Issue #173: an OLED48C36LA (HE_DTV_W23O_AFABATAA) on 13.40.75. LG's files there are the C2
 * family's native set, so it takes that profile's demuxers-only mechanism, as does any webOS 23 TV
 * with that set and LG's dts_audiodec. */
var NATIVE = C.sets.filter(function (t) { return t.native; })[0];
var C2_24 = C.sets.filter(function (t) { return /23\.25\.55/.test(t.label); })[0];
var HW = "HE_DTV_W23O_AFABATAA";
var TS = "libgstmpegtsdemux.so";
var C3 = {hw: HW, pid: "OLED48C36LA", board: "O22_DVB", fw: "13.40.75", webos: "8.4.0", gst: "1.18.5", libav: NATIVE.libav};

/* The app, the report and detect-target.sh each pick the profile with a copy of the same lines. */
function between(text, from, to) { var at = text.indexOf(from); assert.ok(at >= 0, from); return text.slice(at, text.indexOf(to, at)); }
var PICKERS = {
  app: between(service.DETECT_PROBE, "# --- PROFILE SELECTION ---", 'echo "PROFILE=$PROFILE"'),
  report: between(fs.readFileSync(path.join(ROOT, "webos25/restore/report-tv.sh"), "utf8"), "PROFILE=unknown\nC2_GATE_FAIL=", 'echo "PROFILE=$PROFILE"'),
  "detect-target": between(fs.readFileSync(path.join(ROOT, "webos25/docs/detect-target.sh"), "utf8"), 'case "$GST_MM" in', 'emit PROFILE "$PROFILE"')
};
function select(o) {
  var v = Object.assign({}, C3, o);
  return Object.keys(PICKERS).map(function (name) {
    var r = sh(['sha256sum() { echo "' + v.libav + '  $1"; }', "GST_VERSION=" + v.gst, 'GST_MM=$(printf "%s" "$GST_VERSION" | cut -d. -f1-2)',
      "HARDWARE_ID=" + v.hw, "PRODUCT_ID=" + v.pid, "BOARD_TYPE=" + v.board, "WEBOS_RELEASE=" + v.webos,
      "WEBOS_MANUFACTURING_VERSION=" + v.fw, "LOADER=ld-linux.so.3", "FLOAT_ABI=soft", "HAS_DTS_AUDIODEC=" + (v.audiodec || "yes"),
      "DCA_RANK=0"].join("\n") + "\n" + PICKERS[name] + '\nprintf "\\n%s" "$PROFILE"');
    assert.equal(r.status, 0, name + r.stderr);
    return r.stdout.split("\n").pop();
  });
}
// detect-target.sh has no native-DTS fallback, so it names the board's own profile.
var TODAY = ["native-dts-gated", "native-dts-gated", "webos23-w23o-diagnostic"];

test("any webOS 23 TV with LG's decoder and the native set's libav takes the C2 profile", function () {
  ["OLED48C36LA", "OLED65C3PUA", "OLED77G36LA", "OLED77M39LA"].forEach(function (pid) {
    assert.deepEqual(select({pid: pid}), [C.C2, C.C2, C.C2], pid);
  });
  // An LX on the C2's board, and a board and model nobody has listed.
  [{hw: "HE_DTV_W22O_AFABATAA", pid: "27LX1QPGB"}, {hw: "HE_DTV_W99X_AFABATAA", pid: "XYZ123"}].forEach(function (o) {
    assert.deepEqual(select(o), [C.C2, C.C2, C.C2], JSON.stringify(o));
  });
});

test("without LG's decoder, on webOS 24 or with other files a TV stays where it was", function () {
  assert.deepEqual(select({audiodec: "no"}), ["webos23-w23o-diagnostic", "webos23-w23o-diagnostic", "webos23-w23o-diagnostic"]);
  var b3 = {hw: "HE_DTV_W23H_AFADATAA", pid: "55UR81006LJ", audiodec: "no"};
  assert.deepEqual(select(b3), ["webos23-w23h-diagnostic", "webos23-w23h-diagnostic", "webos23-w23h-diagnostic"]);
  [{webos: "9.2.2", fw: "23.25.55"}, {libav: C2_24.libav}, {libav: ""}, {gst: "1.18.2"}, {board: "unknown"}].forEach(function (o) {
    assert.deepEqual(select(o), TODAY, JSON.stringify(o));
  });
  // webOS 25 has its own profile whatever else matches.
  assert.equal(select({gst: "1.24.0", webos: "10.3.1"})[0], "webos25-armel-gst124");
});

test("the listed C2 family picks as before", function () {
  assert.deepEqual(select({hw: "HE_DTV_W22O_AFABATPU", pid: "OLED55CS9LA"}), [C.C2, C.C2, C.C2]);
  var legacy = {hw: "HE_DTV_W22O_AFABATPU", pid: "OLED55CS6LA", webos: "9.2.2", libav: C2_24.libav, audiodec: "no"};
  assert.deepEqual(select(legacy), [C.C2, C.C2, C.C2]);
});

function probes(set, extra) {
  return Object.assign({HARDWARE_ID: C3.hw, PRODUCT_ID: C3.pid, BOARD_TYPE: C3.board, WEBOS_MANUFACTURING_VERSION: C3.fw,
    WEBOS_RELEASE: C3.webos, GST_VERSION: C3.gst, C2_HASH_TOOL: "1", C2_GSTCOOL_SHA256: "a".repeat(64),
    C2_LIBAV_SHA256: set.libav, C2_ISOMP4_SHA256: set.iso, C2_MATROSKA_SHA256: set.mkv}, extra);
}

test("Try anyway is offered for the native set on any model, and says who has tried it", function () {
  var cv = service.compatVerdict(C.C2, probes(NATIVE, {HAS_DTS_AUDIODEC: "yes"}));
  assert.deepEqual([cv.verdict, cv.canForce], ["unverified", true]);
  assert.match(cv.verdictReason, /works on a CS and a C2 with the same LG files, no C3 has tried it yet/);
  var lx = service.compatVerdict(C.C2, probes(NATIVE, {HARDWARE_ID: "HE_DTV_W22O_AFABATAA", PRODUCT_ID: "27LX1QPGB"}));
  assert.equal(lx.canForce, true);
  assert.match(lx.verdictReason, /no TV like this one has tried it yet/);
  // The same set on a CS keeps its words.
  var cs = service.compatVerdict(C.C2, probes(NATIVE, {HARDWARE_ID: "HE_DTV_W22O_AFABATPU", PRODUCT_ID: "OLED55CS9LA"}));
  assert.match(cs.verdictReason, /demuxers only/);
  assert.match(cs.verifiedLabel, /C2\/G2\/CS/);
  var mixed = service.compatVerdict(C.C2, probes(NATIVE, {C2_MATROSKA_SHA256: C2_24.mkv}));
  assert.deepEqual([mixed.verdict, mixed.canForce], ["refused", false]);
});

test("matching files without dts_audiodec are refused with the reason", function () {
  [C.C2, "webos23-w23h-diagnostic"].forEach(function (profile) {
    var cv = service.compatVerdict(profile, probes(NATIVE, {HARDWARE_ID: "HE_DTV_W23H_AFADATAA", PRODUCT_ID: "55UR81006LJ", HAS_DTS_AUDIODEC: "no"}));
    assert.deepEqual([cv.verdict, cv.canForce], ["refused", false], profile);
    assert.match(cv.verdictReason, /no LG DTS decoder \(dts_audiodec\)/, profile);
  });
});

test("the Smoother MKV switch a C3 had on stays reachable, and DTS waits for it", function () {
  var on = probes(NATIVE, {C2_MATROSKA_SHA256: "b".repeat(64), C2_FOREIGN: "1", MKV_SWITCH: "1"});
  var cv = service.compatVerdict(C.C2, on);
  assert.deepEqual([cv.verdict, cv.canForce], ["refused", false]);
  assert.match(cv.verdictReason, /Turn it off under More settings/);
  assert.equal(mkv.mkvEligible(C.C2, {MKV_SWITCH: "1"}), true);
  assert.equal(mkv.mkvEligible(C.C2, {MKV_SWITCH: "1", C2_OWNED: "1"}), false);
  assert.equal(mkv.mkvEligible(C.C2, {}), false);
});

var BINDS = ["libgstisomp4.so", "libgstisomp4_1_8.so", "libgstmatroska.so", TS, "registry.bin"];
function mounted(f) {
  return fs.readFileSync(f.mountinfo, "utf8").trim().split("\n").slice(1).map(function (l) { return path.basename(l.split(" ")[4]); }).sort();
}
function c3Tv(o) {
  var v = Object.assign({}, C3, o);
  var f = tv({native: true}), set = Object.assign({}, NATIVE, v.hashes);
  exe(f.command("sha256sum"), 'case "$1" in *libgstlibav.so) h="' + set.libav + '";; *libgstisomp4.so) h="' + set.iso + '";; *libgstmatroska.so) h="' + set.mkv + '";; *gstcool.conf) h="' + "a".repeat(64) + '";; *) exec /usr/bin/shasum -a 256 "$1";; esac; echo "$h  $1"');
  exe(f.command("nyx-cmd"), 'case "$*" in *hardware_id) echo ' + v.hw + ';; *product_id) echo ' + v.pid + ';; *board_type) echo ' + v.board + ';; *webos_manufacturing_version) echo ' + v.fw + ';; *webos_release) echo ' + v.webos + ';; esac');
  write(path.join(f.payloadts, TS), "ts");
  write(path.join(f.target, TS), "stock ts");
  return f;
}

function noDecoder(f) {
  var p = f.command("gst-inspect-1.0"), body = fs.readFileSync(p, "utf8");
  write(p, body.replace('case "$1" in truehddec', '[ "$1" != dts_audiodec ] || [ -z "${NO_DCA:-}" ] || exit 1\ncase "$1" in truehddec'));
  return f;
}

test("Turn on takes any board and model with the native set, on webOS 23", function () {
  [{}, {pid: "OLED77G36LA"}, {hw: "HE_DTV_W99X_AFABATAA", pid: "27LX1QPGB", board: "XYZ"}].forEach(function (o) {
    var f = c3Tv(o), r = f.enable();
    assert.match(r.stdout, /^OK$/m, JSON.stringify(o) + r.stdout + r.stderr);
    assert.deepEqual(mounted(f), BINDS);
  });
});

test("Turn on refuses another set, webOS 24 and a TV without dts_audiodec before it changes anything", function () {
  [{webos: "9.2.2"}, {hashes: C2_24}, {hashes: {mkv: "b".repeat(64)}}, {env: {NO_DCA: "1"}}].forEach(function (o) {
    var f = noDecoder(c3Tv(o)), r = f.enable(o.env);
    assert.match(r.stdout, /^REFUSED=drift$/m, JSON.stringify(o));
    assert.deepEqual(mounted(f), []);
    assert.equal(fs.existsSync(f.state), false);
  });
});

test("a restart doesn't put the readers on without LG's decoder", function () {
  var f = noDecoder(c3Tv());
  assert.match(f.enable().stdout, /^OK$/m);
  var r = f.boot({NO_DCA: "1"});
  assert.doesNotMatch(r.stdout, /^OK$/m);
  assert.deepEqual(mounted(f), []);
});

test("a C3: Enable, a restart, Turn off and Remove, with TrueHD the only switch offered", function () {
  var f = c3Tv();
  [f.enable(), f.boot()].forEach(function (r) {
    assert.match(r.stdout, /^OK$/m, r.stdout + r.stderr);
    assert.deepEqual(mounted(f), BINDS);
    var kv = f.status();
    assert.deepEqual([kv.NATIVE, kv.LIBAV, kv.CONFIG, kv.TS], ["1", "none", "none", "owned"]);
    // The sink has pcm-multi-ch and webOS is 8, which is all a CS needs for these two.
    assert.deepEqual([kv.THD_OK, kv.MC_OK, kv.DTS_OK], ["1", "0", "0"]);
  });
  assert.match(f.multich(true).stdout, /^ERROR=5\.1 PCM is not available/m);
  assert.match(run(f, service.c2Enable(false, f.o, {dtssend: true})).stdout, /^ERROR=Sending DTS is not available/m);
  assert.deepEqual(f.staged(), []);
  assert.match(f.set(true).stdout, /^OK$/m);
  ok(run(f, service.c2Disable(false, f.o)), "Turn off");
  assert.deepEqual(mounted(f), []);
  assert.match(run(f, service.c2Enable(false, f.o)).stdout, /^OK$/m);
  assert.match(run(f, service.c2Disable(true, f.o)).stdout, /^OK$/m);
  assert.deepEqual([mounted(f), fs.existsSync(f.state), fs.existsSync(f.hook)], [[], false, false]);
});

test("the Tested on this model rows say what a C3 gets", function () {
  var s = {profile: C.C2, verdict: "unverified", canForce: true, c2Native: true, c2Listed: false, otaId: HW};
  var rows = V.testedRows(s);
  assert.match(rows[0].note, /no C3 has tried it yet/);
  assert.deepEqual(rows.map(function (r) { return r.state; }), ["warn", "no", "warn", "no"]);
  assert.match(V.testedRows(Object.assign({}, s, {otaId: "HE_DTV_W22O_AFABATAA"}))[0].note, /no TV like this one/);
  assert.match(V.testedRows(Object.assign({}, s, {c2Listed: true}))[0].note, /No G2 owner/);
});

test("a TV with LG's dts_audiodec isn't told that the decoder is missing", function () {
  var cv = service.compatVerdict("native-dts-gated", {HARDWARE_ID: HW});
  assert.equal(cv.verdict, "gated");
  assert.equal(cv.canForce, false);
  assert.match(cv.verdictReason, /dts_audiodec\) is on this TV/);
  assert.match(cv.verdictReason, /Report a problem > Make the full report/);
  assert.doesNotMatch(cv.verdictReason + cv.verifiedLabel, /not actually present|needs a decoder supplied/);
});
