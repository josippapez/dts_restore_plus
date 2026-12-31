"use strict";
/* DTS as Dolby Digital Plus 5.1 on a Realtek webOS 5 TV (a BX): the switch, the boot script and the screens. */
var test = require("node:test");
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {service, exe, sh, write, ROOT, INSTALLED} = require("./helpers");
var {CX, C1, call, c1App} = require("./c1-tv");
var HD44_FILES = require("../lib/constants").HD44_FILES;
var V = require("../../js/view.js");

var FLAG = INSTALLED + "/dtsc1/eac3", SO = INSTALLED + "/cx/eac3/libgstdtseac3.so";

function cxTv(t, opts) {
  var tv = c1App(t, CX);
  if (!(opts || {}).noPayload) tv.write(tv.app + "/cx-eac3/libgstdtseac3.so", "dtseac3");
  // The Realtek chip's sound card with LG's two gains (realtek.test.js has all of it).
  tv.write(tv.app + "/cx-dts/libgstdtsdec.so", "dtsdec-114");
  tv.write("proc/asound/cards", " 0 [" + ((opts || {}).card || "Mars") + "           ]: x - x\n");
  exe(path.join(tv.r, "bin/amixer"), 'case "$*" in *"Gain Input"*) n=24 ;; *"Gain Output"*) n=9 ;; *) exit 1 ;; esac; echo "  : values=$(seq -s, $n)"');
  // The TV's GStreamer refuses the file: wrong ABI, a missing symbol.
  if ((opts || {}).cannotLoad) exe(path.join(tv.r, "bin/gst-inspect-1.0"), "exit 1");
  tv.set = function (on) { return tv.steps(service.cxEac3Steps(on)); };
  tv.listed = function () { return /\/eac3\/libgstdtseac3\.so/.test(tv.read("lg/registry.bin")); };
  tv.state = function () { return {flag: tv.has(FLAG), staged: tv.has(SO), listed: tv.listed()}; };
  tv.reboot = function () { tv.write("proc/mounts", ""); tv.write("lg/registry.bin", "stock"); return tv.steps(tv.read(INSTALLED + "/cx/init_dts.sh")); };
  return tv;
}
var OFF = {flag: false, staged: false, listed: false}, ON = {flag: true, staged: true, listed: true};

test("DTS as Dolby Digital Plus is off by default, and needs DTS on first", function (t) {
  var tv = cxTv(t);
  assert.match(tv.set(true), /^ERROR=Turn on DTS first\.$/m);
  assert.match(tv.steps(service.cxEnable(false)), /^OK$/m);
  assert.deepEqual(tv.state(), OFF);
});

test("on puts the converter in LG's registry, and it survives a restart and Enable", function (t) {
  var tv = cxTv(t);
  tv.steps(service.cxEnable(false));
  assert.match(tv.set(true), /^EAC3_REG=1\nOK$/m);
  assert.deepEqual(tv.state(), ON);
  // A parser goes before decoders whatever its rank: nothing of it in gstcool.conf.
  assert.doesNotMatch(tv.read("tmp/gstcool.conf"), /eac3/);
  tv.reboot();
  assert.deepEqual(tv.state(), ON);
  // An app update brings a new file, and Enable stages it.
  tv.write(tv.app + "/cx-eac3/libgstdtseac3.so", "dtseac3 2");
  assert.match(tv.steps(service.cxEnable(false)), /^OK$/m);
  assert.deepEqual(tv.state(), ON);
  assert.equal(tv.read(SO), "dtseac3 2");
});

test("off, Turn off and Remove leave nothing of it in use", function (t) {
  var tv = cxTv(t);
  tv.steps(service.cxEnable(false));
  var before = tv.read("lg/registry.bin");
  tv.set(true);
  assert.match(tv.set(false), /^EAC3_REG=0\nOK$/m);
  assert.deepEqual(tv.state(), OFF);
  assert.equal(tv.read("lg/registry.bin"), before);
  tv.set(true);
  tv.steps(service.cxUninstall());
  assert.equal(tv.has(FLAG), false);
  assert.equal(tv.has(SO), false);
});

// The run of init_4.4.sh that DTS-HD turns on: it binds a registry without the converter.
test("DTS-HD off puts the converter back in LG's registry, without a restart", function (t) {
  var tv = cxTv(t);
  HD44_FILES.split(" ").forEach(function (f) { tv.write(tv.app + "/4.4/" + f, f); });
  tv.write(tv.app + "/4.4/init_4.4.sh", '[ "${HD44:-}" = stop ] && exit 0\n[ -f "' + tv.path(INSTALLED) + '/dts25/4.4/enabled" ] || exit 0\necho "/4.4/libgstdtsdec.so" > "' + tv.reg + '"\n');
  tv.steps(service.cxEnable(false));
  tv.set(true);
  assert.match(tv.steps(service.hd44Steps(true, true, true)), /^OK$/m);
  assert.equal(tv.listed(), false);
  assert.match(tv.steps(service.hd44Steps(false, false, true)), /^OK$/m);
  assert.deepEqual(tv.state(), ON);
  // Without the converter nothing else runs.
  tv.set(false);
  tv.write("lg/registry.bin", "as DTS-HD left it");
  tv.steps(service.hd44Steps(false, false, true));
  assert.equal(tv.read("lg/registry.bin"), "as DTS-HD left it");
});

test("a file without its marker is not used: the power went away while the switch was working", function (t) {
  var tv = cxTv(t);
  tv.steps(service.cxEnable(false));
  tv.write(SO, "dtseac3");
  tv.reboot();
  assert.equal(tv.listed(), false);
});

test("a marker that can't be written is an error, and leaves the switch off", function (t) {
  var tv = cxTv(t);
  tv.steps(service.cxEnable(false));
  tv.write(FLAG + "/in-the-way", "");
  assert.match(tv.set(true), /^ERROR=The switch could not be saved\.$/m);
  assert.equal(tv.has(SO), false);
  assert.equal(tv.listed(), false);
});

test("where the TV cannot load it, the switch refuses and changes nothing", function (t) {
  [{cannotLoad: true}, {noPayload: true}].forEach(function (opts) {
    var tv = cxTv(t, opts);
    tv.steps(service.cxEnable(false));
    assert.match(tv.set(true), /^ERROR=This TV can't turn DTS into Dolby Digital Plus\.$/m);
    assert.deepEqual(tv.state(), OFF);
    assert.match(tv.steps(service.cxStatusProbe(true)), /^EAC3_OK=0$/m);
  });
});

test("a CX has another chip and LG decoder: it isn't offered there and the switch refuses, though the TV loads the converter", async function (t) {
  var tv = cxTv(t, {card: "LXAUDIO"});
  tv.steps(service.cxEnable(false));
  assert.match(tv.set(true), /^ERROR=This TV can't turn DTS into Dolby Digital Plus\.$/m);
  assert.deepEqual(tv.state(), OFF);
  assert.equal((await tv.status()).dtsEac3Available, false);
  assert.equal((await cxTv(t).status()).dtsEac3Available, true, "a BX");
});

test("the check scans from a private folder, never a fixed path in /tmp", function () {
  assert.match(service.cxStatusProbe(true), /THD_PROBE=\$\(mktemp -d[^\n]*\n[^\n]*\n[^\n]*cx-eac3/);
  // The name the plugin registers: the pretend gst-inspect takes any.
  assert.match(service.cxStatusProbe(true), /cx-eac3"[^\n]*gst-inspect-1\.0 dtseac3parse /);
  assert.match(fs.readFileSync(path.join(ROOT, "webos25/restore/src/gst114/gstdtseac3.c"), "utf8"), /"dtseac3parse"/);
});

test("the TrueHD decoder and the converter work side by side", function (t) {
  var tv = cxTv(t);
  tv.write(tv.app + "/cx-truehd/libgsttruehddec.so", "truehddec");
  tv.write(tv.app + "/cx/libgstmatroska.so", "audio/x-true-hd");
  tv.steps(service.cxEnable(false));
  tv.set(true);
  assert.match(tv.steps(service.c1TrueHdSteps(true, true)), /^OK$/m);
  assert.deepEqual(tv.state(), ON);
  tv.set(false);
  assert.match(tv.read("lg/registry.bin"), /truehd116\/libgsttruehddec\.so/);
  assert.deepEqual(tv.state(), OFF);
});

test("the status offers it on webOS 5 only, where the check passed or while it is on", async function () {
  async function status(profile, out) {
    var r = await call(profile, out, "status");
    return [r.dtsEac3Available, r.dtsEac3Requested, r.dtsEac3Ready];
  }
  assert.deepEqual(await status(CX, "HOOK=1\nEAC3_OK=1\n"), [true, false, false]);
  assert.deepEqual(await status(CX, "HOOK=1\nEAC3_OK=0\n"), [false, false, false]);
  assert.deepEqual(await status(CX, "HOOK=1\nEAC3_OK=0\nEAC3_FLAG=1\nEAC3_REG=1\n"), [true, true, true]);
  assert.deepEqual(await status(C1, "HOOK=1\nEAC3_OK=1\n"), [false, false, false]);
});

test("setDtsEac3 answers with what happened, and only on webOS 5", async function () {
  var on = await call(CX, "EAC3_REG=1\nOK\n", "setDtsEac3", {enabled: true});
  assert.equal(on.returnValue, true);
  assert.match(on.summary, /Restart the TV, then play a DTS video\.$/);
  assert.match((await call(CX, "EAC3_REG=0\nOK\n", "setDtsEac3", {enabled: true})).summary, /did not register/);
  assert.match((await call(CX, "EAC3_REG=0\nOK\n", "setDtsEac3", {enabled: false})).summary, /off/);
  var refused = await call(CX, "ERROR=Turn on DTS first.\n", "setDtsEac3", {enabled: true});
  assert.deepEqual([refused.returnValue, refused.errorText], [false, "Turn on DTS first."]);
  assert.equal((await call(C1, "OK\n", "setDtsEac3", {enabled: true})).returnValue, false);
});

function status(over) {
  return Object.assign({}, require("./fixtures/cx.json"), {hookInstalled: true, payloadStaged: true, active: true, dtsEac3Available: true}, over || {});
}
function screen(over) { return V.receiver(status(over)); }

test("the screen: hidden where it can't work, and it says what the receiver gets", function () {
  assert.equal(screen({dtsEac3Available: false}).dtsEac3.show, false);
  assert.equal(screen({hookInstalled: false}).dtsEac3.show, false);
  var off = screen();
  assert.deepEqual([off.dtsEac3.show, off.dtsEac3.checked, off.dtsEac3.text, off.dtsEac3.disabled], [true, false, "Off", false]);
  assert.match(off.tiles[0].desc, /A receiver gets stereo\.$/);
  var on = screen({dtsEac3Requested: true, dtsEac3Ready: true});
  assert.deepEqual([on.dtsEac3.checked, on.dtsEac3.text, on.dtsEac3.cls], [true, "On", "ok"]);
  assert.match(on.tiles[0].desc, /A receiver gets Dolby Digital Plus 5\.1\.$/);
  assert.match(on.now.text, /Dolby Digital Plus 5\.1/);
  // Nobody turns it on to listen to the TV's own speakers.
  assert.deepEqual([off.listen, on.listen], ["tv", "rx"]);
  var waiting = screen({dtsEac3Requested: true});
  assert.match(waiting.dtsEac3.text, /Restart TV/);
  assert.match(waiting.tiles[0].desc, /stereo/);
});

test("DTS or DTS-HD to the receiver takes its place: it can't be turned on, only off", function () {
  [["DTS-HD", {hd44Available: true, hd44Requested: true}], ["DTS", {passthroughAvailable: true, passthroughRequested: true}]].forEach(function (c) {
    var off = screen(c[1]).dtsEac3;
    assert.deepEqual([off.disabled, off.note], [true, "Pick Let the TV decode it first."]);
    var r = screen(Object.assign({dtsEac3Requested: true, dtsEac3Ready: true}, c[1])), on = r.dtsEac3;
    assert.deepEqual([on.disabled, on.cls, on.text], [false, "warn", "On, not used while " + c[0] + " goes to the receiver"]);
    assert.doesNotMatch(r.now.text, /Dolby/);
  });
});

test("the receiver test expects Dolby Digital while the converter is in use", function () {
  var on = {dtsEac3Requested: true, dtsEac3Ready: true};
  function expected(over, codec, where) { return V.testExpected(status(over), codec || "dts", where || "rx"); }
  assert.equal(expected(on), "dd");
  assert.equal(V.testingLabel(status(on), "rx"), "Testing: DTS to the receiver as Dolby Digital Plus 5.1");
  assert.equal(V.testVerdict(status(on), "dd", "yes", "dts", "rx").ok, true);
  assert.equal(V.testVerdict(status(on), "pcm", "yes", "dts", "rx").ok, false);
  // The converter takes DTS only, and on the TV speakers nothing is sent.
  assert.deepEqual([expected(on, "truehd"), expected(on, "dts", "tv")], ["pcm", "tv"]);
  // Off, or not registered yet: the TV decodes DTS.
  [{}, {dtsEac3Requested: true}].forEach(function (over) {
    assert.equal(expected(over), "pcm");
    assert.equal(V.testingLabel(status(over), "rx"), "Testing: the TV decodes it, so the receiver should show PCM");
  });
  assert.equal(expected(Object.assign({passthroughAvailable: true, passthroughRequested: true}, on)), "dts");
});

test("a tester's report says that the converter is on", function (t) {
  var s = Object.assign({}, require("./fixtures/cx.json"), {hookInstalled: true, active: true, dtsEac3Available: true, dtsEac3Requested: true, dtsEac3Ready: true});
  function sending(over) { return V.reportRows(Object.assign({}, s, over || {})).what[0][1]; }
  assert.equal(sending(), "DTS to the receiver as Dolby Digital Plus 5.1");
  assert.equal(sending({dtsEac3Ready: false}), "Nothing. The TV decodes it");
  assert.equal(sending({passthroughAvailable: true, passthroughRequested: true}), "DTS to the receiver");
  var src = fs.readFileSync(path.join(ROOT, "webos25/restore/report-tv.sh"), "utf8");
  assert.match(src, /^  for e in [^\n]*\bdtseac3parse\b[^\n]*; do$/m);
  var line = src.split("\n").filter(function (l) { return l.indexOf("optin_cx_eac3") !== -1; });
  assert.equal(line.length, 1);
  var tv = cxTv(t), run = 'GST_MM=1.14; C1="' + tv.path(INSTALLED) + '/dtsc1"\n' + line[0];
  assert.match(sh(run).stdout, /^optin_cx_eac3=off$/m);
  write(tv.path(FLAG), "");
  assert.match(sh(run).stdout, /^optin_cx_eac3=on$/m);
});
