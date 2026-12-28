"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var {service, loadService, C, write, exe, run, ok} = require("./helpers");
var {tv} = require("./c2-tv");

/* Send DTS to the receiver on a C2, G2 or CS with webOS 23: LG's decoder, with DTS added to the
 * list of what the receiver takes that LG's sound service picks from. */

// The CS owner's short list, with a receiver that lists plain DTS and DTS-HD but not DTS-HD MA.
function reply(short, long) {
  return '{"returnValue":true,"arcActivation":"eARC","advancedEarcCapability":[' +
    long.map(function (t) { return '{"audioCodingType":"' + t + '","maxChannelNumber":8}'; }).join(",") +
    '],"earcCapability":[' + short.map(function (t) { return '"' + t + '"'; }).join(",") + '],"subscribed":true}';
}
var SHORT = ["DD", "DD+", "MAT2PCM", "TrueHD", "PCM"];
var STATE = reply(SHORT, ["PCM", "DD", "DTS", "DTSHD", "TrueHD"]);
// As LG passes it on: without returnValue and subscribed.
var LG_VALUE = STATE.replace('"returnValue":true,', "").replace(',"subscribed":true', "");

function box(opts) {
  var f = tv(Object.assign({native: true}, opts));
  f.state_ = path.join(f.dir, "arc-state");
  f.sent = path.join(f.dir, "sent");
  write(f.state_, STATE + "\n");
  // -i: one event, then the subscription stays open.
  exe(f.command("luna-send"), 'case "$*" in "-i "*) cat "' + f.state_ + '"; exec /bin/sleep 30;; *getARCState*) cat "' + f.state_ + '";; *setSettings*) for a; do v=$a; done; echo "$v" >> "' + f.sent + '"; echo \'{"returnValue":true,"category":"external_arc"}\';; esac');
  exe(f.command("amixer"), 'echo "  : values=${EARC:-1}"');
  // The wait before the watcher subscribes again stays real: without it a watcher that is being
  // stopped starts another round, and that one sends after the stop.
  exe(f.command("sleep"), '[ "$1" = 5 ] && exec /bin/sleep 5; exit 0');
  f.sends = function () { return fs.existsSync(f.sent) ? fs.readFileSync(f.sent, "utf8").trim().split("\n") : []; };
  f.send = function (on) { return run(f, service.c2Enable(false, f.o, {dtssend: on})); };
  f.complete = function (env) { fs.rmSync(f.sent, {force: true}); ok(run(f, service.c2StatusProbe(f.o) + "\nc2_dts_complete", env), "complete"); return f.sends(); };
  f.pid = function () { var p = path.join(f.o.run, "dts-send.pid"); return fs.existsSync(p) ? Number(fs.readFileSync(p, "utf8")) : 0; };
  return f;
}
function alive(pid) { try { process.kill(pid, 0); return true; } catch (e) { return false; } }
function until(what, done) {
  var end = Date.now() + 10000;
  while (!done()) {
    assert.ok(Date.now() < end, "timed out: " + what);
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 50);
  }
}
function sentValue(line) {
  var p = JSON.parse(line);
  assert.equal(p.category, "external_arc");
  return p.value;
}

test("C2 send DTS: one watcher adds the types the receiver lists, after a restart too, until it is turned off", function () {
  var f = box();
  ok(f.enable(), "enable");
  assert.equal(f.status().DTS_OK, "1");
  assert.equal(f.pid(), 0, "off by default");
  try {
    var r = f.send(true);
    assert.match(r.stdout, /^OK$/m, r.stdout);
    var first = f.pid();
    assert.ok(alive(first));
    until("two sends for one event", function () { return f.sends().length === 2; });
    var value = sentValue(f.sends()[0]);
    assert.deepEqual(value.earcCapability, ["DTS", "DTSHD"].concat(SHORT), "only what is missing and listed");
    assert.deepEqual(value.advancedEarcCapability, JSON.parse(STATE).advancedEarcCapability, "the long list stays");
    assert.equal(f.sends()[1], f.sends()[0]);
    assert.deepEqual([f.status().DTS_FLAG, f.status().DTS_RUN], ["1", "1"]);

    fs.rmSync(f.sent);
    ok(f.boot(), "boot");
    var second = f.pid();
    assert.notEqual(second, first);
    until("the old watcher is gone", function () { return !alive(first); });
    until("the sends after a restart", function () { return f.sends().length === 2; });

    assert.match(f.multich(true).stdout, /^ERROR=Turn off Send DTS to the receiver first\.$/m);
    assert.equal(fs.existsSync(f.o.mcon), false);

    fs.rmSync(f.sent);
    ok(f.send(false), "off");
    until("the watcher stops", function () { return !alive(second); });
    assert.equal(f.pid(), 0);
    assert.equal(fs.existsSync(f.o.dtson), false);
    assert.equal(f.sends().at(-1), '{"category":"external_arc","value":' + LG_VALUE + "}", "LG's own list back");

    ok(f.send(true), "on again");
    var third = f.pid();
    fs.rmSync(f.sent, {force: true});
    assert.match(run(f, service.c2Disable(false, f.o)).stdout, /^OK$/m);
    until("Turn off stops it", function () { return !alive(third); });
    assert.equal(f.sends().at(-1), '{"category":"external_arc","value":' + LG_VALUE + "}");
    assert.match(run(f, service.c2Enable(true, f.o)).stdout, /^OK$/m, "Turn on brings the switch back");
    var fourth = f.pid();
    assert.ok(alive(fourth));
    assert.match(run(f, service.c2Disable(true, f.o)).stdout, /^OK$/m);
    until("Remove stops it", function () { return !alive(fourth); });
    assert.equal(fs.existsSync(f.state), false);
  } finally {
    if (alive(f.pid()) && f.pid()) run(f, 'pkill -P ' + f.pid() + '; kill ' + f.pid());
  }
});

test("C2 send DTS: nothing is sent with nothing to add, without eARC, or with the switch off", function () {
  var f = box();
  ok(f.enable(), "enable");
  write(f.o.dtson, "");
  fs.mkdirSync(f.o.run, {recursive: true});   // the watcher's start makes it
  assert.equal(f.complete().length, 1);
  assert.deepEqual(f.complete({EARC: "0"}), []);
  // The receiver lists no DTS.
  write(f.state_, reply(SHORT, ["PCM", "DD", "TrueHD"]) + "\n");
  assert.deepEqual(f.complete(), []);
  // LG's short list already has what the receiver lists.
  write(f.state_, reply(["DTS", "PCM"], ["PCM", "DTS"]) + "\n");
  assert.deepEqual(f.complete(), []);
  // No receiver yet.
  write(f.state_, '{"returnValue":true,"arcActivation":"not_ready","advancedEarcCapability":[],"earcCapability":[]}\n');
  assert.deepEqual(f.complete(), []);
  write(f.state_, STATE + "\n");
  fs.rmSync(f.o.dtson);
  assert.deepEqual(f.complete(), []);
});

test("C2 send DTS: not offered beside 5.1, or where LG's decoder or webOS 23 is missing", function () {
  var f = box();
  ok(f.enable(), "enable");
  ok(f.multich(true), "5.1");
  assert.match(f.send(true).stdout, /^ERROR=Turn off 5\.1 when the TV decodes first\.$/m);
  assert.equal(fs.existsSync(f.o.dtson), false);

  // webOS 24, where our libav decodes DTS.
  var other = box({native: false});
  ok(other.enable(), "enable");
  assert.equal(other.status().DTS_OK, "0");
  assert.match(other.send(true).stdout, /^ERROR=Sending DTS is not available on this TV\.$/m);
  write(other.o.dtson, "");
  ok(other.boot(), "boot");
  assert.equal(other.pid(), 0);
  ok(other.send(false), "off");
  assert.deepEqual(other.sends(), [], "nothing is sent there at all");
});

test("setDtsSend runs the C2 refresh, and is refused on any other TV", async function () {
  async function set(profile, on) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      compatVerdict: function () { return {verdict: "forced"}; },
      rootExec: function (script) {
        if (/c2_dec_stage/.test(script)) assert.match(script, on ? /true > "\$C2_DTSON"/ : /"\$C2_RM" -f "\$C2_DTSON" \|\| c2_recovery_fail/);
        return Promise.resolve({stdout: "OK\n", stderr: ""});
      }
    });
    var r = await new Promise(function (resolve) { m.handlers.setDtsSend({payload: {enabled: on}, respond: resolve}); });
    return [r.returnValue, r.summary || r.errorText];
  }
  assert.deepEqual(await set(C.C2, true), [true, "Send DTS to the receiver is on (experimental). Set Digital Sound Output to Pass Through, then play a DTS video."]);
  assert.deepEqual(await set(C.C2, false), [true, "Send DTS to the receiver is off."]);
  assert.equal((await set("webos25-armel-gst124", true))[0], false);
});
