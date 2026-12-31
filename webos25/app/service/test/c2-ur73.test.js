"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {ROOT, service, loadService, C, sh, write, exe, run, ok} = require("./helpers");
var {THD, tv, thd, mc} = require("./c2-tv");
var V = require("../../js/view.js");

/* Issue #166: a 65UR73006LA (HE_DTV_W23A_AFADATAA, chip LM21A) on 13.40.90. The C2's legacy
 * libgstlibav comes out garbled on that chip, so its set binds neither that nor gstcool.conf, and
 * the LM21U dtsdec decodes DTS to 16-bit stereo. */
var OWN = C.sets.filter(function (t) { return t.own; })[0];
var C2_24 = C.sets.filter(function (t) { return /23\.25\.55/.test(t.label); })[0];
var DTS = "libgstdtsdec.so", TS = "libgstmpegtsdemux.so";
var UR73 = {hw: "HE_DTV_W23A_AFADATAA", pid: "65UR73006LA", board: "LM21A_DVB", fw: "13.40.90", webos: "8.4.0", gst: "1.18.5"};

function ur73(opts) {
  var f = tv(Object.assign({own: true}, opts));
  write(path.join(f.payloadts, TS), "ts");
  write(path.join(f.target, TS), "stock ts");
  return f;
}
function mounted(f) {
  return fs.readFileSync(f.mountinfo, "utf8").trim().split("\n").slice(1).map(function (l) { return path.basename(l.split(" ")[4]); }).sort();
}
var BINDS = ["libgstisomp4.so", "libgstisomp4_1_8.so", "libgstmatroska.so", TS, "registry.bin"];
function probesFor(set, extra) {
  return Object.assign({HARDWARE_ID: UR73.hw, PRODUCT_ID: UR73.pid, BOARD_TYPE: UR73.board, WEBOS_MANUFACTURING_VERSION: UR73.fw,
    WEBOS_RELEASE: UR73.webos, GST_VERSION: UR73.gst, C2_HASH_TOOL: "1", C2_GSTCOOL_SHA256: "a".repeat(64),
    C2_LIBAV_SHA256: set.libav, C2_ISOMP4_SHA256: set.iso, C2_MATROSKA_SHA256: set.mkv}, extra);
}
function installed(extra) {
  return probesFor(OWN, Object.assign({C2_OWNED: "1", C2_BASELINE_VALID: "1", C2_FOREIGN: "0", C2_INSPECT_OK: "1",
    C2_FP_HARDWARE_ID: UR73.hw, C2_FP_PRODUCT_ID: UR73.pid, C2_FP_BOARD_TYPE: UR73.board, C2_FP_FIRMWARE: UR73.fw,
    C2_FP_WEBOS: UR73.webos, C2_FP_GSTREAMER: UR73.gst, C2_FP_LIBGSTLIBAV: OWN.libav, C2_FP_LIBGSTISOMP4: OWN.iso,
    C2_FP_LIBGSTMATROSKA: OWN.mkv, C2_FP_GSTCOOL: "a".repeat(64),
    C2_ISOMP4_SHA256: "b".repeat(64), C2_MATROSKA_SHA256: "c".repeat(64),
    C2_MOUNT_LIBAV: "none", C2_MOUNT_ISO: "owned", C2_MOUNT_MKV: "owned", C2_MOUNT_CONFIG: "none"}, extra));
}

/* The app, the report and detect-target.sh each pick the profile with a copy of the same lines. */
function between(text, from, to) { var at = text.indexOf(from); assert.ok(at >= 0, from); return text.slice(at, text.indexOf(to, at)); }
var restore = path.join(ROOT, "webos25/restore/report-tv.sh"), docs = path.join(ROOT, "webos25/docs/detect-target.sh");
var PICKERS = {
  app: between(service.DETECT_PROBE, "# --- PROFILE SELECTION ---", 'echo "PROFILE=$PROFILE"'),
  report: between(fs.readFileSync(restore, "utf8"), 'PROFILE=unknown\nC2_GATE_FAIL=', 'echo "PROFILE=$PROFILE"'),
  "detect-target": between(fs.readFileSync(docs, "utf8"), 'case "$GST_MM" in', 'emit PROFILE "$PROFILE"')
};
function select(o) {
  var v = Object.assign({}, UR73, o);
  var picked = Object.keys(PICKERS).map(function (name) {
    var r = sh(["GST_VERSION=" + v.gst, 'GST_MM=$(printf "%s" "$GST_VERSION" | cut -d. -f1-2)', "HARDWARE_ID=" + v.hw, "PRODUCT_ID=" + v.pid,
      "BOARD_TYPE=" + v.board, "WEBOS_RELEASE=" + v.webos, "WEBOS_MANUFACTURING_VERSION=" + v.fw, "LOADER=ld-linux.so.3",
      "FLOAT_ABI=soft", "HAS_DTS_AUDIODEC=no", "DCA_RANK=0"].join("\n") + "\n" + PICKERS[name] + '\nprintf "\\n%s" "$PROFILE"');
    assert.equal(r.status, 0, name + r.stderr);
    return r.stdout.split("\n").pop();
  });
  assert.equal(new Set(picked).size, 1, JSON.stringify(v) + picked);
  return picked[0];
}

test("a UR73 reaches the C2 profile in the app, the report and detect-target.sh", function () {
  ["65UR73006LA", "55UR73003LA", "50UR75006LK", "75UR80006LJ", "55UR81006LJ"].forEach(function (pid) {
    assert.equal(select({pid: pid}), C.C2, pid);
  });
  // Neither another model on this board, nor these models on another one, nor another GStreamer.
  [{pid: "55UR78006LK"}, {pid: "75UR91006LA"}, {pid: "OLED55CS6LA"}, {hw: "HE_DTV_W23M_AFADATAA", pid: "55UR81006LJ"}, {gst: "1.18.2"}].forEach(function (o) {
    assert.equal(select(o), "webos22-o22-c2-diagnostic", JSON.stringify(o));
  });
  assert.notEqual(select({hw: "HE_DTV_W23H_AFADATAA"}), C.C2);
});

test("Try anyway needs all three of LG's files, and the app says that no TV has run it", function () {
  var cv = service.compatVerdict(C.C2, probesFor(OWN));
  assert.deepEqual([cv.verdict, cv.canForce], ["unverified", true]);
  assert.match(cv.verdictReason, /DTS in stereo.*no TV has run it/);
  ["C2_LIBAV_SHA256", "C2_ISOMP4_SHA256", "C2_MATROSKA_SHA256"].forEach(function (k) {
    var one = {}; one[k] = "b".repeat(64);
    var bad = service.compatVerdict(C.C2, probesFor(OWN, one));
    assert.deepEqual([bad.verdict, bad.canForce], ["refused", false], k);
  });
  // A firmware with a C2's files would get the C2's decoder, which is wrong for this chip.
  assert.equal(service.compatVerdict(C.C2, probesFor(C2_24)).verdict, "refused");
  assert.equal(service.compatVerdict(C.C2, probesFor(OWN, {HARDWARE_ID: "HE_DTV_W23M_AFADATAA"})).verdict, "refused");
  // On, with our readers over LG's.
  assert.equal(service.compatVerdict(C.C2, installed()).verdict, "forced");
  assert.equal(service.compatVerdict(C.C2, installed({WEBOS_MANUFACTURING_VERSION: "13.50.00"})).verdict, "drift", "a firmware update");
});

test("Enable refuses another model, board or file before it changes anything", function () {
  [{pid: "55QNED80T6LA"}, {hw: "HE_DTV_W23M_AFADATAA"}, {hashes: {mkv: "b".repeat(64)}}, {hashes: {iso: "b".repeat(64)}},
    {hashes: {libav: "b".repeat(64)}}, {hashes: {libav: C2_24.libav, iso: C2_24.iso, mkv: C2_24.mkv}}].forEach(function (o) {
    var f = ur73(o), r = f.enable();
    assert.match(r.stdout, /^REFUSED=drift$/m, JSON.stringify(o));
    assert.deepEqual(mounted(f), []);
    assert.equal(fs.existsSync(f.state), false);
  });
});

test("Enable, a restart, Turn off and Remove: our decoder and readers, LG's libav and gstcool.conf stay", function () {
  var f = ur73(), r = f.enable();
  ok(r, "enable");
  [r, f.boot()].forEach(function (r) {
    assert.match(r.stdout, /^OK$/m, r.stdout + r.stderr);
    assert.match(r.stdout, /^TS_BOUND=1$/m);
    assert.match(r.stdout, /^MC_REG=0$/m, "our decoder is not the 5.1 one");
    assert.deepEqual(mounted(f), BINDS);
    assert.deepEqual(f.staged(), [DTS]);
    assert.equal(fs.existsSync(path.join(f.gst, "libgstlibav.so")), false);
    assert.equal(fs.existsSync(f.configSource), false);
    assert.equal(fs.readFileSync(f.gstcool, "utf8"), "avdec_dca=0\n");
    assert.match(fs.readFileSync(f.registrySource, "utf8"), new RegExp(f.dec + "/" + DTS));
    var kv = f.status();
    assert.deepEqual([kv.OWN, kv.NATIVE, kv.LIBAV, kv.CONFIG, kv.TS], ["1", "0", "none", "none", "owned"]);
    assert.equal(service.c2StatusBindsComplete(kv), true);
    assert.equal(service.c2StatusBindsComplete(Object.assign({}, kv, {OWN: "0"})), false, "a C2 needs both");
  });
  ok(run(f, service.c2Disable(false, f.o)), "Turn off");
  assert.deepEqual([mounted(f), fs.existsSync(f.hook), f.status().OWNER], [[], false, "1"]);
  assert.match(run(f, service.c2Enable(false, f.o)).stdout, /^OK$/m);
  assert.deepEqual(mounted(f), BINDS);
  // A power cut between the copy and the rename leaves this one.
  write(path.join(f.dec, DTS + ".new"), "half");
  assert.match(run(f, service.c2Disable(true, f.o)).stdout, /^OK$/m);
  assert.deepEqual([mounted(f), fs.existsSync(f.state), fs.existsSync(f.hook)], [[], false, false]);
  assert.equal(fs.readFileSync(f.gstcool, "utf8"), "avdec_dca=0\n");
});

test("without a decoder this TV can load, nothing is turned on", function () {
  var f = ur73(), r = f.enable({CANNOT_LOAD: "dtsdec"});
  assert.match(r.stdout, /^REFUSED=rollback$/m, r.stdout);
  assert.match(r.stdout, /our DTS decoder: this TV cannot load the decoder/);
  assert.deepEqual([mounted(f), fs.existsSync(f.state), fs.existsSync(f.hook)], [[], false, false]);
  // Later than that the C2 engine takes the binds off and keeps its record for Remove.
  [[{NOT_REGISTERED: "dtsdec"}, /registry proof missing dtsdec/], [{BREAKS_SCAN: "dtsdec"}, /registry generation failed/]].forEach(function (c) {
    f = ur73(); r = f.enable(c[0]);
    assert.match(r.stdout, /^REFUSED=recovery$/m, r.stdout);
    assert.match(r.stdout, c[1]);
    assert.deepEqual(mounted(f), []);
    assert.match(f.boot().stdout, /^REFUSED=recovery$/m);
    assert.deepEqual(mounted(f), [], "a restart binds nothing");
    assert.match(run(f, service.c2Disable(true, f.o)).stdout, /^OK$/m);
    assert.deepEqual([fs.existsSync(f.state), fs.existsSync(f.hook)], [false, false]);
  });
  f = ur73();
  fs.unlinkSync(path.join(f.payloadlm, DTS));
  assert.match(f.enable().stdout, /our DTS decoder: the decoder could not be copied/);
  assert.equal(fs.existsSync(f.state), false);
});

test("the decoder only ever decodes: what would make it send something to a receiver is taken away", function () {
  var f = ur73(), home = path.dirname(f.state);
  var flags = ["passthrough", "passthrough-dd", "passthrough-core"].map(function (n) { return path.join(home, "dtsc1", n); });
  function left() { flags.forEach(function (p) { write(p, ""); }); }
  function gone(when) { assert.deepEqual(flags.map(function (p) { return fs.existsSync(p); }), [false, false, false], when); }
  left(); ok(f.enable(), "enable"); gone("Enable");
  left(); ok(f.boot(), "boot"); gone("a restart");
  // Another C2 keeps what is there.
  var c2 = tv();
  write(path.join(path.dirname(c2.state), "dtsc1/passthrough"), "");
  ok(c2.enable(), "C2");
  assert.ok(fs.existsSync(path.join(path.dirname(c2.state), "dtsc1/passthrough")));
});

test("5.1 PCM and DTS to the receiver are refused and not offered", async function () {
  var f = ur73();
  ok(f.enable(), "enable");
  assert.match(f.multich(true).stdout, /^ERROR=5\.1 PCM is not available on this TV\.$/m);
  assert.match(run(f, service.c2Enable(false, f.o, {dtssend: true})).stdout, /^ERROR=Sending DTS is not available on this TV\.$/m);
  var kv = f.status();
  assert.deepEqual([mc(kv), kv.DTS_FLAG, kv.DTS_OK], [["0", "0", "0"], "0", "0"]);
  assert.equal(fs.existsSync(path.join(f.o.run, "dts-send.pid")), false);

  var out = run(f, service.c2StatusProbe(f.o)).stdout;
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: C.C2, probes: installed()}); },
    rootExec: function () { return Promise.resolve({stdout: out, stderr: ""}); }
  });
  function call(name, payload) { return new Promise(function (resolve) { m.handlers[name]({payload: payload || {}, respond: resolve}); }); }
  for (var p of [{enabled: true}, {enabled: true, dolbyDigital: true}]) assert.equal((await call("setPassthrough", p)).returnValue, false);
  assert.equal((await call("setHd44Passthrough", {enabled: true})).returnValue, false);
  var s = Object.assign(await call("status"), {webosVersion: "8.4.0"});
  assert.deepEqual([s.active, s.c2Own, s.c2Native, s.multichAvailable, s.dtsSendAvailable, s.tsBound], [true, true, false, false, false, true]);
  assert.match(s.mechanism, /DTS decoder and demuxers/);

  var r = V.receiver(s);
  assert.deepEqual(r.tiles.map(function (t) { return t.disabled; }), [false, true, true]);
  assert.deepEqual([r.multich.show, r.dtsSend.show, r.hbr.show, V.planChoice(s, "dts").steps.length], [false, false, false, 0]);
  assert.deepEqual(V.testedRows(s).map(function (x) { return x.state; }), ["warn", "no", "warn", "no"]);
  assert.match(V.testedRows(s)[0].note, /stereo, quieter than Dolby\. No TV has run it/);
  assert.equal(V.hero(s).title, "DTS sound is on");
  assert.equal(V.hero(Object.assign({}, s, {active: false})).title, "DTS sound is off");
});

test("Decode TrueHD is the C2's switch, and DTS never depends on it", function () {
  var f = ur73();
  ok(f.enable(), "enable");
  assert.deepEqual(thd(f.status()), ["0", "0", "1"]);
  var r = f.set(true);
  assert.match(r.stdout, /^THD_REG=1$/m, r.stdout);
  assert.deepEqual(f.staged(), [DTS, THD]);
  assert.match(f.boot().stdout, /^THD_REG=1$/m);
  r = f.boot({BREAKS_SCAN: "truehddec"});
  assert.match(r.stdout, /^OK$/m, r.stdout);
  assert.match(r.stdout, /^THD_SKIP=the media registry could not be built with the decoder$/m);
  assert.deepEqual([f.staged(), mounted(f)], [[DTS], BINDS]);
  ok(f.set(false), "off");
  assert.deepEqual(f.staged(), [DTS]);
});

test("the self-test decodes with our decoder", function () {
  var f = ur73();
  ok(f.enable(), "enable");
  var log = path.join(f.dir, "launch.log");
  exe(f.command("gst-launch-1.0"), 'echo "$*" >> "' + log + '"; [ "${FAIL_LAUNCH:-}" = 1 ] && exit 1; for a in "$@"; do case "$a" in location=*) out=${a#location=};; esac; done; dd if=/dev/zero of="$out" bs=100001 count=1 >/dev/null 2>&1');
  var r = run(f, service.c2SelfTest(f.o));
  assert.equal(r.stdout, "mp4=PASS:100001\nts=PASS:100001\nm2ts=PASS:100001\n");
  fs.readFileSync(log, "utf8").trim().split("\n").forEach(function (l) { assert.match(l, / ! dtsdec ! audioconvert ! wavenc /); });
  assert.match(run(f, service.c2SelfTest(f.o), {FAIL_LAUNCH: "1"}).stdout, /^mp4=FAIL:0$/m);
  // A registry without it is a failure, not a passed check of the readers alone.
  write(f.registrySource, "empty");
  assert.match(run(f, service.c2SelfTest(f.o), {FAIL_LAUNCH: "1"}).stdout, /^mp4=FAIL:0$/m);
});

test("an app update with a new decoder asks for Apply, only where the decoder is", function () {
  var probe = service.DETECT_PROBE, cmp = between(probe, "PD_DRIFT=", 'echo "PAYLOAD_MISSING_FILES') + 'echo';
  function stale(f, hook) {
    var app = path.join(f.dir, "app");
    [["cx", f.payload], ["c1-lm21u", f.payloadlm]].forEach(function (d) { fs.rmSync(path.join(app, "payload", d[0]), {recursive: true, force: true}); fs.cpSync(d[1], path.join(app, "payload", d[0]), {recursive: true}); });
    var r = run(f, ['APPBASE="' + app + '"', 'W25_HOME="' + app + '/none"', 'w25_md5() { cksum < "$1"; }', "PROFILE=" + C.C2, "HARDWARE_ID=" + UR73.hw,
      'C2_GST="' + f.gst + '"', 'C2_DEC="' + f.dec + '"', cmp.split("/var/lib/webosbrew/init.d/restore_dts_c2").join(hook || f.hook)].join("\n"));
    ok(r, "probe");
    var kv = {};
    r.stdout.split("\n").forEach(function (l) { var at = l.indexOf("="); if (at > 0) kv[l.slice(0, at)] = l.slice(at + 1); });
    var p = service.payloadStaleness(C.C2, kv);
    return p ? Array.from(p.payloadStaleFiles) : null;
  }
  var f = ur73(), c2 = tv();
  [f, c2].forEach(function (t) { ok(t.enable(), "enable"); assert.equal(stale(t), null); write(path.join(t.payloadlm, DTS), "new"); });
  assert.deepEqual(stale(f), [DTS]);
  assert.equal(stale(c2), null, "a C2 has no such file");
  assert.equal(stale(f, "/nowhere"), null, "Turn off is not undone");
  ok(run(f, service.c2Enable(false, f.o)), "Apply");
  assert.equal(fs.readFileSync(path.join(f.dec, DTS), "utf8"), "new");
  assert.equal(stale(f), null);
});

test("nothing of the C2 scripts reads the sound chip's files", function () {
  [service.c2InitScriptBody(), service.c2Enable(true), service.c2Disable(true), service.c2StatusProbe(), service.c2SelfTest()].forEach(function (s) {
    assert.doesNotMatch(s, /aaudio|lstatus|dot_module/);
  });
});
