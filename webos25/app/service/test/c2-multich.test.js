"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {service, loadService, C, write, exe, run, ok} = require("./helpers");
var {tv, thd, mc} = require("./c2-tv");

/* 5.1 when the TV decodes on a C2, G2 or CS, and what both decoder switches share. */
test("C2 decoders: one that breaks the TV's registry is dropped, and DTS stays on", function () {
  [{BREAKS_SCAN: "truehddec"}, {BREAKS_PROOF: "truehddec"}].forEach(function (broken) {
    var f = tv();
    ok(f.enable(), "enable");
    ["press", "boot"].forEach(function (when) {
      var r = when === "press" ? f.set(true, broken) : f.boot(broken);
      ok(r, when);
      assert.match(r.stdout, /^THD_REG=0$/m, r.stdout);
      assert.match(r.stdout, /^THD_SKIP=the media registry could not be built with the decoder$/m);
      assert.match(r.stdout, /^OK$/m);
      assert.deepEqual(f.staged(), []);
      assert.equal(service.c2StatusBindsComplete(f.status()), true, "DTS stays complete");
      assert.equal(fs.existsSync(f.o.recovery), false);
      assert.deepEqual(thd(f.status()), ["1", "0", "0"]);
    });
    assert.match(f.boot().stdout, /^THD_REG=1$/m, "back once it works again");
    assert.match(f.set(false, broken).stdout, /^OK$/m, "and it can be turned off");
  });
});

test("C2 decoders: neither switch is offered while the install is in recovery", function () {
  var f = tv();
  ok(f.enable(), "enable");
  assert.deepEqual([f.status().THD_OK, f.status().MC_OK], ["1", "1"]);
  write(f.o.recovery, "");
  assert.deepEqual([f.status().THD_OK, f.status().MC_OK], ["0", "0"]);
});

test("C2 5.1 PCM: its decoders come and go with both switches, and nothing is left behind", function () {
  var f = tv();
  assert.match(f.multich(true).stdout, /^ERROR=Turn on DTS first\.$/m);
  ok(f.enable(), "enable");
  assert.deepEqual(mc(f.status()), ["0", "0", "1"]);

  var r = f.multich(true);
  assert.match(r.stdout, /^MC_REG=1$/m, r.stdout);
  assert.equal(fs.existsSync(f.o.run), true, "the folder of the decoders' log");
  assert.deepEqual(f.staged(), ["libgstdtsdec51.so"]);
  assert.deepEqual(mc(f.status()), ["1", "1", "0"]);
  assert.deepEqual(thd(f.status()), ["0", "0", "1"], "TrueHD stays its own switch");

  r = f.set(true);
  assert.match(r.stdout, /^THD_REG=1$/m, r.stdout);
  assert.match(r.stdout, /^MC_REG=1$/m, r.stdout);
  assert.deepEqual(f.staged(), ["libgstdtsdec51.so", "libgsttruehddec.so", "libgsttruehddec51.so"]);
  assert.equal(service.c2StatusBindsComplete(f.status()), true);

  r = f.boot();
  assert.match(r.stdout, /^MC_REG=1$/m, r.stdout);
  assert.deepEqual(mc(f.status()), ["1", "1", "0"]);

  // TrueHD still plays in stereo where only the 5.1 TrueHD decoder fails.
  r = f.boot({CANNOT_LOAD: "truehddec51"});
  assert.match(r.stdout, /^THD_REG=1$/m, r.stdout);
  assert.match(r.stdout, /^MC_SKIP=this TV cannot load the decoder$/m);
  assert.deepEqual(f.staged(), ["libgstdtsdec51.so", "libgsttruehddec.so"]);

  // One that LG's player hangs with: a film must open, so LG's own decoder plays.
  r = f.boot({HANGS: "dtsdec51"});
  assert.match(r.stdout, /^MC_REG=0$/m, r.stdout);
  assert.match(r.stdout, /^MC_SKIP=a test clip did not play with the decoder$/m);
  assert.match(r.stdout, /^OK$/m);
  assert.deepEqual(f.staged(), ["libgsttruehddec.so", "libgsttruehddec51.so"]);

  // Without the clips there is nothing to try them with, so both stay.
  fs.rmSync(f.o.clips, {recursive: true});
  r = f.boot();
  assert.match(r.stdout, /^MC_REG=1$/m, r.stdout);
  assert.doesNotMatch(r.stdout, /MC_SKIP/);
  assert.deepEqual(f.staged(), ["libgstdtsdec51.so", "libgsttruehddec.so", "libgsttruehddec51.so"]);

  ok(f.multich(false), "off");
  assert.deepEqual(f.staged(), ["libgsttruehddec.so"]);
  assert.deepEqual(mc(f.status()), ["0", "0", "1"]);
  ok(f.multich(true), "on again");
  assert.match(run(f, service.c2Disable(true, f.o)).stdout, /^OK$/m);
  assert.equal(fs.existsSync(f.state), false);
});

test("C2 5.1 PCM is offered only where LG's sink can send it and the decoder loads", function () {
  [[{oldSink: true}, {}], [{}, {CANNOT_LOAD: "dtsdec51"}]].forEach(function (c) {
    var f = tv(c[0]);
    ok(f.enable(), "enable");
    assert.equal(run(f, service.c2StatusProbe(f.o), c[1]).stdout.match(/^MC_OK=(.)$/m)[1], "0");
    assert.match(f.multich(true, c[1]).stdout, /^ERROR=5\.1 PCM is not available on this TV\.$/m);
    assert.equal(fs.existsSync(f.o.mcon), false);
  });
});

test("C2 self-test plays through the decoders LG's player picks", function () {
  [false, true].forEach(function (native) {
    var f = tv({native: native}), log = path.join(f.dir, "launched");
    exe(f.command("gst-launch-1.0"), 'echo "$*" >> "' + log + '"; for a in "$@"; do case "$a" in location=*.wav) head -c 200000 /dev/zero > "${a#location=}";; esac; done');
    ok(f.enable(), "enable");
    ok(f.multich(true), "5.1");
    ok(f.set(true), "TrueHD");
    var r = run(f, service.c2SelfTest(f.o));
    assert.match(r.stdout, /^truehd=PASS:\d+$/m, r.stdout);
    assert.match(r.stdout, /^mp4=PASS:\d+$/m, r.stdout);
    var launched = fs.readFileSync(log, "utf8");
    assert.match(launched, /! truehddec51 !/);
    assert.match(launched, /qtdemux .*! dtsdec51 !/);
    assert.doesNotMatch(launched, /avdec_dca|! truehddec !/);
  });
});

test("setMultich on a C2 runs the same refresh", async function () {
  async function set(on, verdict, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: C.C2, probes: {}}); },
      compatVerdict: function () { return {verdict: verdict, verdictReason: "the firmware changed"}; },
      rootExec: function (script) {
        if (/c2_dec_stage/.test(script)) assert.match(script, on ? /true > "\$C2_MCON"/ : /"\$C2_RM" -f "\$C2_MCON" \|\| c2_recovery_fail/);
        return Promise.resolve({stdout: stdout, stderr: ""});
      }
    });
    var r = await new Promise(function (resolve) { m.handlers.setMultich({payload: {enabled: on}, respond: resolve}); });
    return [r.returnValue, r.summary || r.errorText];
  }
  assert.deepEqual(await set(true, "unverified", "OK\n"), [false, "Turn on DTS first."]);
  assert.deepEqual(await set(true, "drift", "OK\n"), [false, "the firmware changed"]);
  assert.deepEqual(await set(true, "forced", "MC_REG=1\nOK\n"), [true, "5.1 PCM on (experimental). Restart the TV, then play a DTS video."]);
  assert.deepEqual(await set(true, "forced", "MC_REG=0\nMC_SKIP=the decoder did not register\nOK\n"),
    [true, "5.1 PCM is on, but the decoder did not register. Restart the TV and check again."]);
  assert.deepEqual(await set(false, "forced", "OK\n"), [true, "5.1 PCM off. Restart the TV to finish."]);
  assert.deepEqual(await set(true, "forced", "REFUSED=recovery\nREASON=bind failed\n"), [false, "5.1 PCM could not be changed: bind failed"]);
});

test("C2 status fills both switches, only where a press can work", async function () {
  async function status(stdout, verdict) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: C.C2, probes: {}}); },
      compatVerdict: function () { return {verdict: verdict || "forced"}; },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); }
    });
    return new Promise(function (resolve) { m.handlers.status({payload: {}, respond: resolve}); });
  }
  function truehd(r) { return [r.c1TrueHdAvailable, r.c1TrueHdRequested, r.c1TrueHdReady]; }
  function multich(r) { return [r.multichAvailable, r.multichRequested, r.multichReady, r.multichToReceiver]; }
  assert.deepEqual(truehd(await status("OWNER=1\nTHD_FLAG=0\nTHD_REG=0\nTHD_OK=1\n")), [true, false, false]);
  assert.deepEqual(truehd(await status("OWNER=1\nTHD_FLAG=0\nTHD_REG=0\nTHD_OK=0\n")), [false, false, false]);
  // Once it is on, it stays visible so it can be turned off.
  assert.deepEqual(truehd(await status("OWNER=1\nTHD_FLAG=1\nTHD_REG=1\nTHD_OK=0\n")), [true, true, true]);
  assert.deepEqual(truehd(await status("OWNER=1\nTHD_FLAG=1\nTHD_REG=1\nTHD_OK=0\n", "drift")), [false, true, true]);
  assert.deepEqual(multich(await status("OWNER=1\nMC_FLAG=0\nMC_REG=0\nMC_OK=1\nSOUND_OUT=external_arc auto\n")), [true, false, false, false]);
  assert.deepEqual(multich(await status("OWNER=1\nMC_FLAG=1\nMC_REG=1\nMC_OK=0\nSOUND_OUT=external_arc auto\n")), [true, true, true, true]);
  assert.deepEqual(multich(await status("OWNER=1\nMC_FLAG=1\nMC_REG=1\nMC_OK=0\nSOUND_OUT=tv_speaker auto\n")), [true, true, true, false]);
  assert.deepEqual(multich(await status("OWNER=1\nMC_FLAG=0\nMC_REG=0\nMC_OK=1\n", "drift")), [false, false, false, false]);
});
