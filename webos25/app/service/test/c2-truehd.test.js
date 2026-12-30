"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {service, loadService, C, write, run, ok} = require("./helpers");
var {THD, tv, thd} = require("./c2-tv");

/* Decode TrueHD on a C2, G2 or CS. */
test("C2 TrueHD is off by default, and the switch is offered only once DTS is on", function () {
  var f = tv();
  assert.deepEqual(thd(f.status()), ["0", "0", "0"]);
  assert.match(f.set(true).stdout, /^ERROR=Turn on DTS first\.$/m);
  assert.equal(fs.existsSync(f.state), false, "a refused switch leaves nothing behind");
  var r = f.enable();
  ok(r, "enable");
  assert.match(r.stdout, /^THD_REG=0$/m);
  assert.equal(fs.existsSync(f.dec), false);
  assert.deepEqual(thd(f.status()), ["0", "0", "1"]);
  ok(run(f, service.c2Disable(false, f.o)), "disable");
  assert.deepEqual(thd(f.status()), ["0", "0", "0"]);
  assert.match(f.set(true).stdout, /^ERROR=Turn on DTS first\.$/m);
});

[false, true].forEach(function (native) {
  test("C2 TrueHD on, reboot, app update, off" + (native ? " (LG's own DTS decoder, 13.30.5x)" : ""), function () {
    var f = tv({native: native});
    ok(f.enable(), "enable");
    var r = f.set(true);
    ok(r, "on");
    assert.match(r.stdout, /^THD_REG=1$/m, r.stdout);
    assert.match(r.stdout, /^OK$/m);
    assert.equal(fs.readFileSync(f.decoder, "utf8"), "truehddec-114");
    assert.deepEqual(thd(f.status()), ["1", "1", "0"]);
    assert.equal(service.c2StatusBindsComplete(f.status()), true, "DTS stays complete");
    assert.equal(fs.readFileSync(f.gstcool, "utf8"), "avdec_dca=0\n", "no rank line is needed");

    r = f.boot();
    ok(r, "boot");
    assert.match(r.stdout, /^THD_REG=1$/m, r.stdout);
    assert.deepEqual(thd(f.status()), ["1", "1", "0"]);

    // An app update ships a new decoder, and Enable keeps the choice.
    write(path.join(f.payloadthd, THD), "truehddec-new");
    ok(run(f, service.c2Enable(false, f.o)), "enable after an update");
    assert.equal(fs.readFileSync(f.decoder, "utf8"), "truehddec-new");

    r = f.set(false);
    ok(r, "off");
    assert.match(r.stdout, /^OK$/m);
    assert.equal(fs.existsSync(f.dec), false);
    assert.deepEqual(thd(f.status()), ["0", "0", "1"]);
    assert.match(f.boot().stdout, /^THD_REG=0$/m);
  });
});

test("C2 TrueHD survives Turn off and on again, and Uninstall removes all of it", function () {
  var f = tv();
  ok(f.enable(), "enable");
  ok(f.set(true), "on");
  ok(run(f, service.c2Disable(false, f.o)), "disable");
  var r = run(f, service.c2Enable(false, f.o));
  assert.match(r.stdout, /^THD_REG=1$/m, r.stdout);
  // A power cut between the copy and the rename leaves the .new file.
  write(f.decoder + ".new", "half");
  assert.match(f.boot().stdout, /^THD_REG=1$/m);
  assert.deepEqual(f.staged(), [THD]);
  write(f.decoder + ".new", "half");
  r = run(f, service.c2Disable(true, f.o));
  assert.match(r.stdout, /^OK$/m, r.stdout);
  assert.equal(fs.existsSync(f.state), false);
});

test("C2 TrueHD: where the decoder cannot work, the switch refuses and changes nothing", function () {
  [[{noTrueHdCaps: true}, {}], [{}, {CANNOT_LOAD: "truehddec"}]].forEach(function (c) {
    var f = tv(c[0]);
    ok(f.enable(), "enable");
    var mounts = fs.readFileSync(f.mountinfo, "utf8");
    assert.match(f.set(true, c[1]).stdout, /^ERROR=TrueHD decoding is not available on this TV\.$/m);
    assert.equal(fs.readFileSync(f.mountinfo, "utf8"), mounts);
    assert.deepEqual([fs.existsSync(f.o.thdon), fs.existsSync(f.dec), fs.existsSync(f.o.recovery)], [false, false, false]);
  });
});

test("C2 TrueHD: a decoder that stops working never takes DTS down", function () {
  [[{CANNOT_LOAD: "truehddec"}, /^THD_SKIP=this TV cannot load the decoder$/m, false],
    [{NOT_REGISTERED: "truehddec"}, /^THD_SKIP=the decoder did not register$/m, false]].forEach(function (c) {
    var f = tv();
    ok(f.enable(), "enable");
    ok(f.set(true), "on");
    var r = f.boot(c[0]);
    ok(r, "boot");
    assert.match(r.stdout, /^THD_REG=0$/m, r.stdout);
    assert.match(r.stdout, c[1]);
    assert.match(r.stdout, /^OK$/m);
    assert.equal(fs.existsSync(f.decoder), c[2]);
    assert.equal(service.c2StatusBindsComplete(f.status()), true);
    assert.equal(fs.existsSync(f.o.recovery), false);
  });
});

test("C2 TrueHD: the payload missing from the app drops TrueHD with a reason", function () {
  var f = tv();
  ok(f.enable(), "enable");
  ok(f.set(true), "on");
  fs.unlinkSync(path.join(f.payloadthd, THD));
  var r = f.boot();
  assert.match(r.stdout, /^THD_SKIP=the decoder could not be copied$/m, r.stdout);
  assert.match(r.stdout, /^OK$/m);
});

test("C2 TrueHD: the scan keeps the plugin folders LG set", function () {
  var f = tv();
  ok(f.enable(), "enable");
  ok(f.set(true, {GST_PLUGIN_PATH_1_0: "/lg/plugins"}), "on");
  assert.ok(fs.readFileSync(f.o.registrySource, "utf8").includes("path=" + f.dec + ":/lg/plugins "));
});

test("C2 uninstall refuses a foreign file or a symlink in the TrueHD folder", function () {
  [function (f) { write(path.join(f.dec, "other.so"), "x"); },
    function (f) { fs.unlinkSync(f.decoder); fs.symlinkSync(f.registry, f.decoder); },
    function (f) { fs.unlinkSync(f.o.thdon); fs.mkdirSync(f.o.thdon); }].forEach(function (damage) {
    var f = tv();
    ok(f.enable(), "enable");
    ok(f.set(true), "on");
    damage(f);
    assert.match(run(f, service.c2Disable(true, f.o)).stdout, /unexpected entries or symlinks/);
    assert.equal(fs.existsSync(f.o.owner), true);
  });
});

test("C2 self-test decodes the TrueHD sample only while the decoder is registered", function () {
  var f = tv();
  ok(f.enable(), "enable");
  assert.doesNotMatch(run(f, service.c2SelfTest(f.o)).stdout, /truehd=/);
  ok(f.set(true), "on");
  assert.match(run(f, service.c2SelfTest(f.o)).stdout, /^truehd=PASS:\d+$/m);
  fs.unlinkSync(path.join(f.o.clips, "TrueHD-5.1.mkv"));
  assert.doesNotMatch(run(f, service.c2SelfTest(f.o)).stdout, /truehd=/, "the clip isn't on the TV");
});

test("setC1TrueHd on a C2 runs the refresh only for an install that is ours and unchanged", async function () {
  async function set(verdict, stdout) {
    var ran = 0;
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: C.C2, probes: {}}); },
      compatVerdict: function () { return {verdict: verdict, verdictReason: "the firmware changed"}; },
      rootExec: function (script) { ran += /c2_dec_stage/.test(script) ? 1 : 0; return Promise.resolve({stdout: stdout, stderr: ""}); }
    });
    var r = await new Promise(function (resolve) { m.handlers.setC1TrueHd({payload: {enabled: true}, respond: resolve}); });
    return [r.returnValue, r.summary || r.errorText, ran];
  }
  assert.deepEqual(await set("unverified", "OK\n"), [false, "Turn on DTS first.", 0]);
  assert.deepEqual(await set("drift", "OK\n"), [false, "the firmware changed", 0]);
  assert.deepEqual(await set("forced", "THD_REG=1\nOK\n"), [true, "TrueHD decoding on (experimental). Restart the TV, then play a TrueHD video.", 1]);
  assert.deepEqual(await set("forced", "THD_REG=0\nTHD_SKIP=this TV cannot load the decoder\nOK\n"),
    [true, "TrueHD decoding is on, but this TV cannot load the decoder. Restart the TV and check again.", 1]);
  assert.deepEqual(await set("forced", "REFUSED=recovery\nREASON=bind failed\n"), [false, "TrueHD decoding could not be changed: bind failed", 1]);
});
