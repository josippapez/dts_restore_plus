"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {service, loadService, C, run, ok, write} = require("./helpers");
var {tv, thd, mc} = require("./c2-tv");

/* Send TrueHD to the receiver on a C2, G2 or CS with webOS 23: truehddec51 sends it while the
 * marker in /run exists, and the marker says what decoded sound becomes. */
function box(opts) {
  var f = tv(Object.assign({native: true}, opts));
  f.mark = path.join(f.o.run, "truehd-send");
  f.marker = function () { return fs.existsSync(f.mark) ? fs.readFileSync(f.mark, "utf8").trim() : null; };
  f.reboot = function (env) { fs.rmSync(f.o.run, {recursive: true, force: true}); return f.boot(env); };
  return f;
}
function send(kv) { return [kv.SEND_FLAG, kv.SEND_REG, kv.SEND_OK]; }

test("C2 send TrueHD: its decoder and marker come and go with the switch, also after a restart", function () {
  var f = box();
  ok(f.enable(), "enable");
  assert.deepEqual(send(f.status()), ["0", "0", "1"]);
  assert.match(f.thdsend(true).stdout, /^ERROR=Turn on Decode TrueHD first\.$/m);
  ok(f.set(true), "TrueHD");
  assert.deepEqual([f.staged(), f.marker()], [["libgsttruehddec.so"], null], "off by default");

  var r = f.thdsend(true);
  assert.match(r.stdout, /^SEND_REG=1$/m, r.stdout);
  assert.doesNotMatch(r.stdout, /(THD|MC|SEND)_SKIP/);
  assert.deepEqual([f.staged(), f.marker()], [["libgsttruehddec.so", "libgsttruehddec51.so"], "stereo"]);
  assert.deepEqual([send(f.status()), thd(f.status())[1], mc(f.status())[1]], [["1", "1", "1"], "1", "0"]);
  assert.equal(service.c2StatusBindsComplete(f.status()), true);

  ok(f.reboot(), "boot");
  assert.deepEqual([f.marker(), send(f.status())], ["stereo", ["1", "1", "1"]]);

  ok(f.multich(true), "5.1");
  assert.equal(f.marker(), "5.1");
  ok(f.multich(false), "5.1 off");
  assert.equal(f.marker(), "stereo");

  ok(f.set(false), "TrueHD off");
  assert.deepEqual([f.staged(), f.marker(), send(f.status())], [[], null, ["1", "0", "1"]]);
  ok(f.set(true), "TrueHD on again");
  assert.equal(f.marker(), "stereo");

  ok(f.thdsend(false), "off");
  assert.deepEqual([f.staged(), f.marker(), fs.existsSync(f.o.thdsend)], [["libgsttruehddec.so"], null, false]);
  ok(f.thdsend(true), "on again");
  assert.match(run(f, service.c2Disable(true, f.o)).stdout, /^OK$/m);
  assert.equal(fs.existsSync(f.state), false, "Remove leaves nothing");
});

test("C2 send TrueHD: with Send DTS on, LG keeps decoding DTS", function () {
  var f = box();
  ok(f.enable(), "enable");
  ok(f.set(true), "TrueHD");
  write(f.o.dtson, "");
  ok(f.thdsend(true), "send");
  assert.deepEqual(f.staged(), ["libgsttruehddec.so", "libgsttruehddec51.so"], "no DTS decoder of ours");
  run(f, service.c2Disable(true, f.o));   // stops the DTS watcher
});

test("C2 send TrueHD: a decoder that fails leaves the stereo one", function () {
  ["CANNOT_LOAD", "NOT_REGISTERED", "BREAKS_SCAN", "HANGS"].forEach(function (how) {
    var f = box(), env = {};
    env[how] = "truehddec51";
    ok(f.enable(), "enable");
    ok(f.set(true), "TrueHD");
    var r = f.thdsend(true, env);
    assert.match(r.stdout, /^SEND_REG=0$/m, how + r.stdout);
    assert.match(r.stdout, /^SEND_SKIP=.+/m, how);
    assert.doesNotMatch(r.stdout, /^MC_SKIP/m, how);
    assert.deepEqual(f.staged(), how === "BREAKS_SCAN" ? [] : ["libgsttruehddec.so"], how);
    assert.equal(send(f.status())[1], "0", how);
    if (how === "HANGS") assert.doesNotMatch(fs.readFileSync(f.registrySource, "utf8"), /truehddec51/, "the player no longer finds it");
    assert.equal(service.c2StatusBindsComplete(f.status()), true, how);
  });
});

test("C2 send TrueHD: only with webOS 23 and the sound output it was made for", function () {
  [{otherSink: true}, {native: false}, {oldSink: true}].forEach(function (opts) {
    var f = box(opts);
    ok(f.enable(), "enable");
    ok(f.set(true), "TrueHD");
    assert.equal(f.status().SEND_OK, "0");
    assert.match(f.thdsend(true).stdout, /^ERROR=Sending TrueHD is not available on this TV\.$/m);
    // An update that changed LG's sound output: the switch is still on.
    write(f.o.thdsend, "");
    var r = f.reboot();
    assert.match(r.stdout, /^SEND_SKIP=LG's sound output is not the one this was made for$/m, r.stdout);
    assert.deepEqual([f.staged(), f.marker()], [["libgsttruehddec.so"], null], "stereo as before");
    ok(f.thdsend(false), "it can be turned off");
  });
});

test("setTrueHdSend runs the C2 refresh, and is refused on any other TV", async function () {
  async function set(profile, on, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      compatVerdict: function () { return {verdict: "forced"}; },
      rootExec: function (script) {
        if (/c2_dec_stage/.test(script)) assert.match(script, on ? /true > "\$C2_THDSEND"/ : /"\$C2_RM" -f "\$C2_THDSEND" \|\| c2_recovery_fail/);
        return Promise.resolve({stdout: stdout, stderr: ""});
      }
    });
    var r = await new Promise(function (resolve) { m.handlers.setTrueHdSend({payload: {enabled: on}, respond: resolve}); });
    return [r.returnValue, r.summary || r.errorText];
  }
  assert.deepEqual(await set(C.C2, true, "SEND_REG=1\nOK\n"),
    [true, "Send TrueHD to the receiver is on (experimental). Set Digital Sound Output to Pass Through, restart the TV, then play a TrueHD video."]);
  assert.deepEqual(await set(C.C2, true, "SEND_REG=0\nSEND_SKIP=this TV cannot load the decoder\nOK\n"),
    [true, "Send TrueHD to the receiver is on, but this TV cannot load the decoder. Restart the TV and check again."]);
  assert.deepEqual(await set(C.C2, false, "SEND_REG=0\nOK\n"), [true, "Send TrueHD to the receiver is off. Restart the TV to finish."]);
  assert.deepEqual(await set(C.C2, true, "ERROR=Turn on Decode TrueHD first.\n"), [false, "Turn on Decode TrueHD first."]);
  assert.equal((await set("webos25-armel-gst124", true, "OK\n"))[0], false);
});
