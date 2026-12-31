"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {service, loadService, ROOT, sh, exe, write} = require("./helpers");

/* The status probes feed the prerequisite checks: what each new line prints on a TV. */
function statusOf(profile, stdout) {
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
    rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) { m.handlers.status({payload: {}, respond: resolve}); });
}

function stubs(files) {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-prereq-"));
  process.once("exit", function () { fs.rmSync(dir, {recursive: true, force: true}); });
  Object.keys(files).forEach(function (name) { exe(path.join(dir, name), files[name]); });
  return dir;
}
function lines(script, from, to) {
  var all = script.split("\n");
  var a = all.findIndex(function (l) { return l.indexOf(from) === 0; });
  var b = all.findIndex(function (l, i) { return i >= a && l.indexOf(to) === 0; });
  assert.ok(a >= 0 && b >= a, "probe lines " + from + " .. " + to);
  return all.slice(a, b + 1).join("\n");
}

var VERIFIED_SINK = "90dba3ef32704ce4096bf1e6045d2879d0c2192d507bc04d1e8e98437f420a43";

test("the webOS 25 status carries the sink check and the output read while the watcher is off", async function () {
  var s = await statusOf("webos25-armel-gst124", "HOOK=1\nPT_FLAG=0\nPT_OUT=\nSOUND_OUT=external_optical passThrough\nPT_SINK_OK=0\n");
  assert.deepStrictEqual([s.soundOutputNow, s.passthroughSinkOk, s.passthroughOutput], ["external_optical passThrough", false, ""]);
  assert.strictEqual(s.passthroughToReceiver, false, "a one-off reading does not claim a send");
  assert.strictEqual((await statusOf("webos25-armel-gst124", "PT_SINK_OK=1\n")).passthroughSinkOk, true);
});

test("the probe asks the compat block's sink table, so an untested LG sink reads 0", function () {
  var probe = service.w25StatusProbe();
  var script = lines(probe, "w25_pt_sink_verified() {", "}") + "\n" + lines(probe, "SINK_SHA=", "echo \"PT_SINK_OK");
  assert.ok(script.includes(VERIFIED_SINK));
  [[VERIFIED_SINK, "1"], ["0".repeat(64), "0"], ["", "0"]].forEach(function (c) {
    var bin = stubs({sha256sum: c[0] ? 'echo "' + c[0] + '  $1"' : "exit 1", busybox: "exit 1"});
    var r = sh(script, {PATH: bin + ":" + process.env.PATH});
    assert.strictEqual(r.stdout.trim(), "PT_SINK_OK=" + c[1], c[0] + " " + r.stderr);
  });
});

test("the probe reads the sound output once through luna when no watcher runs", function () {
  var script = lines(service.w25StatusProbe(), "P=$(cat /run/dts25/watcher.pid 2>/dev/null); S=;", "if [ -z \"$S\" ]");
  assert.ok(!/subscribe/.test(script), "read-only: no subscription");
  var reply = '{"returnValue":true,"category":"sound","settings":{"soundOutput":"external_arc","soundOutputDigital":"auto"}}';
  var bin = stubs({"luna-send": 'echo \'' + reply + '\'', timeout: 'shift; exec "$@"'});
  var r = sh(script + '\n', {PATH: bin + ":" + process.env.PATH});
  assert.strictEqual(r.stdout.trim(), "SOUND_OUT=external_arc auto", r.stderr);
  var none = stubs({"luna-send": "exit 1", timeout: 'shift; exec "$@"'});
  assert.strictEqual(sh(script + '\n', {PATH: none + ":" + process.env.PATH}).stdout.trim(), "SOUND_OUT=");
});

test("the C1 status carries the LG library match and whether ddp-ok is there", async function () {
  var s = await statusOf("webos6-armel-gst116", "HOOK=1\nLIBSTAGED=1\nHD44_KERNEL=4.4.84-229.kcl4tv.6\nHD44_DDP=0\nHD44_MATCH=1\n");
  assert.deepStrictEqual([s.hd44Ddp, s.hd44Match], [false, true]);
  s = await statusOf("webos6-armel-gst116", "HD44_DDP=1\nHD44_MATCH=0\n");
  assert.deepStrictEqual([s.hd44Ddp, s.hd44Match], [true, false]);
  assert.ok(service.cxStatusProbe().includes('echo "HD44_DDP=$([ -f /run/dts25/ddp-ok ] && echo 1 || echo 0)"'));
});

test("DTS-HD is offered on a C1 and a CX, each on its own kernel only", async function () {
  var available = function (profile, kernel) {
    return statusOf(profile, "HOOK=1\nHD44_KERNEL=" + kernel + "\n").then(function (s) { return s.hd44Available; });
  };
  assert.strictEqual(await available("webos6-armel-gst116", "4.4.84-229.kcl4tv.6"), true);
  assert.strictEqual(await available("cx-armv7-gst114", "4.4.84-219.jcl4tvmr.6"), true);
  assert.strictEqual(await available("cx-armv7-gst114", "4.4.84-229.kcl4tv.6"), false);
  assert.strictEqual(await available("webos6-armel-gst116", "4.4.84-219.jcl4tvmr.6"), false);
});

test("the C1 probe matches LG's sink, decoder and liblxa against init_4.4.sh's own lists", function () {
  var init = fs.readFileSync(path.join(ROOT, "webos25/restore/init_4.4.sh"), "utf8");
  var hashes = {};
  ["SINK", "ADEC", "LXA"].forEach(function (n) {
    hashes[n] = new RegExp("^" + n + "_SHA256=\"(\\S+)", "m").exec(init)[1];
  });
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-c1match-"));
  process.once("exit", function () { fs.rmSync(dir, {recursive: true, force: true}); });
  write(path.join(dir, "init_4.4.sh"), init);
  var script = lines(service.cxStatusProbe(), "HD44_MATCH=0", "echo \"HD44_MATCH").split("$APPBASE/payload/4.4").join(dir);
  function run(kernel, adec, sink, lxa) {
    var bin = stubs({uname: 'echo ' + kernel,
      sha256sum: 'case "$1" in *sink*) echo ' + (sink || hashes.SINK) + ';; *audiodec*) echo ' + adec + ';; *) echo ' + (lxa || hashes.LXA) + ';; esac'});
    return sh(script, {PATH: bin + ":" + process.env.PATH}).stdout.trim();
  }
  assert.strictEqual(run("4.4.84-229.kcl4tv.6", hashes.ADEC), "HD44_MATCH=1");
  assert.strictEqual(run("4.4.84-229.kcl4tv.6", "0".repeat(64)), "HD44_MATCH=0");
  assert.strictEqual(run("4.4.84-219.jcl4tvmr.6", hashes.ADEC), "HD44_MATCH=1", "a CX's kernel");
  assert.strictEqual(run("4.4.84-219.jcl4tvmr.6", "ae11095d4496f65037ce9a36dae913e09f3249519e201f7cfb4a3905434c2c6f",
    "d2eb5895a546a7fd91149fc219c51b61d1e04f7eb36752ffc045aa1e6220d213",
    "2a4c910631c84070956746961aeac605700feed9f446832285b62919e624bb1f"), "HD44_MATCH=1", "the CX 04.64.00 libraries (#86)");
  assert.strictEqual(run("5.4.1", hashes.ADEC), "HD44_MATCH=0");
});

/* Try anyway: the marker is the user's opt-in; it is in effect only where the tested list
 * does not already take what this TV has. */
test("the webOS 25 status says when DTS-HD is tried on an untested LG sink", async function () {
  var forced = function (stdout) { return statusOf("webos25-armel-gst124", stdout).then(function (s) { return s.passthroughSinkForced; }); };
  assert.strictEqual(await forced("PT_SINK_OK=0\nPT_SINK_TRY=1\n"), true);
  assert.strictEqual(await forced("PT_SINK_OK=1\nPT_SINK_TRY=1\n"), false, "a tested sink needs no opt-in");
  assert.strictEqual(await forced("PT_SINK_OK=0\nPT_SINK_TRY=0\n"), false);
  var line = lines(service.w25StatusProbe(), 'echo "PT_SINK_TRY=', 'echo "PT_SINK_TRY=');
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-sink-try-probe-"));
  process.once("exit", function () { fs.rmSync(dir, {recursive: true, force: true}); });
  var probe = line.split("$W25_HOME/dts25").join(dir);
  assert.strictEqual(sh(probe).stdout, "PT_SINK_TRY=0\n");
  write(path.join(dir, "try-untested-sink"), "");
  assert.strictEqual(sh(probe).stdout, "PT_SINK_TRY=1\n");
});

test("the webOS 25 status says when plain DTS is tried on webOS 26", async function () {
  assert.strictEqual((await statusOf("webos25-armel-gst124", "PT_PLAIN_TRY=1\n")).plainDtsForced, true);
  assert.strictEqual((await statusOf("webos25-armel-gst124", "PT_PLAIN_TRY=0\n")).plainDtsForced, false);
  assert.ok(service.w25StatusProbe().includes('PT_PLAIN_TRY=$([ -f $W25_HOME/dts25/try-plain-dts ]'));
});

test("the C1 status says when DTS-HD is tried on untested LG libraries", async function () {
  var forced = function (stdout) { return statusOf("webos6-armel-gst116", stdout).then(function (s) { return s.hd44Forced; }); };
  assert.strictEqual(await forced("HD44_MATCH=0\nHD44_TRY=1\n"), true);
  assert.strictEqual(await forced("HD44_MATCH=1\nHD44_TRY=1\n"), false, "analysed libraries need no opt-in");
  assert.strictEqual(await forced("HD44_MATCH=0\nHD44_TRY=0\n"), false);
  var line = lines(service.cxStatusProbe(), 'echo "HD44_TRY=', 'echo "HD44_TRY=');
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-c1-try-probe-"));
  process.once("exit", function () { fs.rmSync(dir, {recursive: true, force: true}); });
  var probe = line.split("$DTS_HOME/dts25/4.4").join(dir);
  assert.strictEqual(sh(probe).stdout, "HD44_TRY=0\n");
  write(path.join(dir, "try-untested-libs"), "");
  assert.strictEqual(sh(probe).stdout, "HD44_TRY=1\n");
});

test("the status says ARC or eARC from LG's answer, else from the mixer control, else nothing", async function () {
  async function link(profile, act, onOff) {
    return (await statusOf(profile, "ARC_ACT=" + act + "\nEARC_ON=" + onOff + "\nSOUND_OUT=external_arc passThrough\n")).arcLink;
  }
  for (var profile of ["webos25-armel-gst124", "webos6-armel-gst116"]) {
    assert.deepStrictEqual([await link(profile, "ARC", "0"), await link(profile, "eARC", "1"), await link(profile, "", "0"),
      await link(profile, "", "1"), await link(profile, "None", "0"), await link(profile, "not_ready", "0"),
      await link(profile, "ARC", "1"), await link(profile, "", "")], ["arc", "earc", "arc", "earc", "", "", "", ""], profile);
  }
  assert.strictEqual((await statusOf("webos6-armel-gst116", "SOUND_OUT=external_arc auto\n")).soundOutputNow, "external_arc auto");
});

test("ARC or eARC is asked only while the sound goes to HDMI ARC, and never from /proc/aaudio", function () {
  var probe = service.w25StatusProbe();
  assert.ok(service.cxStatusProbe().includes("getARCState"));
  assert.ok(!(probe + service.cxStatusProbe()).includes("/proc/aaudio"));
  var script = lines(probe, "AA=; EO=", "echo \"EARC_ON");
  var bin = stubs({"luna-send": 'echo \'{"arcActivation":"ARC","returnValue":true}\'', amixer: 'echo "  : values=0"', timeout: 'shift; exec "$@"'});
  function run(out) { return sh("S='" + out + "'\n" + script + "\n", {PATH: bin + ":" + process.env.PATH}).stdout.trim(); }
  assert.strictEqual(run("external_arc passThrough"), "ARC_ACT=ARC\nEARC_ON=0");
  ["external_optical passThrough", "tv_speaker pcm", ""].forEach(function (out) {
    assert.strictEqual(run(out), "ARC_ACT=\nEARC_ON=", out);
  });
});
