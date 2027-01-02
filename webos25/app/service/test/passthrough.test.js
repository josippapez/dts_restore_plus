"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var spawnSync = require("node:child_process").spawnSync;
var {service, sh, write, exe, tempDir, run, ok, initFn, loadService, ROOT, SERVICE} = require("./helpers");

/* Issue #12: the passthrough toggle. dtsdec only sends the bitstream to
 * external_arc or external_optical with Pass Through or Auto; on speakers it
 * would be loud noise. */
test("the passthrough toggle only reports a receiver for ARC/eARC or optical", function () {
  assert.strictEqual(service.w25PtReceiver("external_arc passThrough"), true);
  assert.strictEqual(service.w25PtReceiver("external_arc auto"), true);
  assert.strictEqual(service.w25PtReceiver("external_arc pcm"), false);
  assert.strictEqual(service.w25PtReceiver("external_optical passThrough"), true);
  assert.strictEqual(service.w25PtReceiver("external_optical auto"), true);
  assert.strictEqual(service.w25PtReceiver("external_optical pcm"), false);
  // Optical carries only the core: the HD carrier stays eARC-only.
  assert.strictEqual(service.w25HdOutput("external_optical passThrough"), false);
  assert.strictEqual(service.w25PtReceiver("tv_external_speaker auto"), false);
  assert.strictEqual(service.w25PtReceiver(""), false);
  [true, false].forEach(function (on) {
    var script = service.w25PassthroughSteps(on);
    var r = spawnSync("sh", ["-n"], { input: script, encoding: "utf8" });
    assert.strictEqual(r.status, 0, "generated script is not valid sh: " + r.stderr);
    assert.ok(script.includes(on ? "W25_PT=start" : "W25_PT=stop"));
  });
  // The boot script must handle that mode before it gets anywhere near applying.
  var body = service.w25InitScriptBody();
  var mode = body.indexOf('if [ -n "${W25_PT:-}" ]; then');
  assert.ok(mode !== -1 && mode < body.indexOf("# --- G) self-heal"),
    "W25_PT mode must exit before the apply path");
});

test("DTS-HD shares the passthrough lifecycle and Disable restores eARC first", function () {
  [true, false, undefined].forEach(function (hd) {
    var script = service.w25PassthroughSteps(true, hd);
    var r = spawnSync("sh", ["-n"], { input: script, encoding: "utf8" });
    assert.strictEqual(r.status, 0, "generated script is not valid sh: " + r.stderr);
    var stop = script.indexOf("\nW25_PT=stop ");
    assert.ok(Buffer.byteLength(JSON.stringify({command: script})) < 120 * 1024,
      "the toggle must fit within the luna message limit");
    assert.ok(stop >= 0 && stop < script.indexOf(': > "$FLAG"'), "stop before changing the passthrough marker");
    assert.ok(stop < script.indexOf("W25_PT=start"), "stop before starting the watcher");
    if (typeof hd === "boolean") {
      var marker = hd ? ': > "$W25_HOME/dts25/passthrough-hd"'
        : 'rm -f "$W25_HOME/dts25/passthrough-hd"';
      assert.ok(script.indexOf(marker) > stop, "stop before changing the HD marker");
    } else {
      assert.ok(!script.includes('> "$W25_HOME/dts25/passthrough-hd"'));
    }
  });
  var body = service.w25InitScriptBody();
  assert.ok(!body.includes("W25_HD="));
  assert.ok(body.includes("\nw25_pt_stop_soft\nw25_pt_start\n"),
    "boot apply must stop passthrough before restarting it after Disable");
  assert.ok(initFn("w25_stand_down").includes("w25_pt_stop_soft"), "stand-down must not stall on a failed stop");
  assert.ok(initFn("w25_self_heal").includes("w25_pt_stop_soft"), "self-heal must not stall on a failed stop");
  assert.ok(body.includes("stop) w25_pt_stop || exit 1; w25_kmod_stop || exit 1 ;;"), "the app toggle keeps failing hard");
  assert.ok(!body.includes("--recover"), "HD never writes LG's mixer, so there is nothing to recover");
  assert.ok(!body.includes("hdroute.sh"));
  assert.ok(service.w25PassthroughSteps(true, true).includes("/lgroute-control ]"));
  assert.ok(!service.w25PassthroughSteps(true, true).includes("HD_RUNNING"));
  var off = service.w25PassthroughSteps(false);
  var offStop = off.indexOf("\nW25_PT=stop ");
  assert.ok(offStop >= 0 && offStop < off.indexOf('rm -f "$FLAG"'), "stop before clearing the passthrough marker");
  var disable = service.w25Disable();
  var stop = disable.indexOf("\nw25_pt_stop_soft\n");
  assert.ok(stop >= 0 && stop < disable.indexOf('rm -f "/var/lib/webosbrew/init.d/restore_dts25"'),
    "Disable must stop passthrough before removing the hook");
  assert.ok(stop < disable.lastIndexOf("\nw25_drop_binds\n"), "Disable must stop passthrough before dropping binds");
});

test("CLI install decodes the canonical stop script before unmounting", function () {
  var installer = path.join(ROOT, "webos25/restore/install.sh");
  var source = fs.readFileSync(installer, "utf8");
  var decode = source.split("\n").find(function (line) { return line.startsWith("embedded_init() {"); });
  var command = "embedded_init | W25_PT=stop sh || exit 1";
  assert.ok(source.indexOf(command) > 0 && source.indexOf(command) < source.indexOf('\nfor T in '), "stop must precede unmounting");
  var result = spawnSync("sh", ["-c", decode + "\nembedded_init", installer],
    {encoding: "utf8", timeout: 2000});
  assert.ifError(result.error);
  ok(result, "decode embedded stop script without executing it");
  assert.equal(result.stdout, service.w25InitScriptBody());
});

test("CLI uninstall never runs an outdated init and continues past a failed stop", function () {
  var source = fs.readFileSync(path.join(ROOT, "webos25/restore/uninstall.sh"), "utf8");
  var start = source.indexOf('\nSTOP_SCRIPT=');
  var end = source.indexOf('\n# --- 1. Remove boot hook');
  assert.ok(start >= 0 && end > start, "uninstall stop block must precede hook removal");
  var block = source.slice(start, end);
  [false, true].forEach(function (modern) {
    var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-cli-stop-"));
    try {
      var called = path.join(dir, "called"), hook = path.join(dir, "hook-removed");
      exe(path.join(dir, "init_dts25.sh"),
        (modern ? "W25_GATE_VERSION=35\n" : "W25_GATE_VERSION=34\n") +
        'printf "%s" "$W25_PT" > "$CALLED"\nexit ' + (modern ? 7 : 0));
      var result = spawnSync("sh", ["-c", 'log() { echo "$*"; }' + block + '\nprintf hook > "$HOOK_SENTINEL"', path.join(dir, "uninstall.sh")],
        {encoding: "utf8", timeout: 2000, env: Object.assign({}, process.env,
          {DTS_DEST: path.join(dir, "installed"), APP_HOME: path.join(dir, "app"), CALLED: called, HOOK_SENTINEL: hook})});
      assert.ifError(result.error);
      assert.equal(result.status, 0, result.stderr);
      assert.equal(fs.existsSync(called), modern, "outdated init must never execute");
      if (modern) {
        assert.equal(fs.readFileSync(called, "utf8"), "stop");
        assert.match(result.stdout, /WARN passthrough stop failed/);
      }
      assert.equal(fs.existsSync(hook), true, "a failed stop must not block uninstall");
    } finally {
      fs.rmSync(dir, {recursive: true, force: true});
    }
  });
});

test("passthrough stop withdraws permission and clears watcher state", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-pt-stop-"));
  try {
    var runtime = path.join(dir, "run"), pid = path.join(runtime, "watcher.pid");
    var output = path.join(runtime, "sound-output");
    write(pid, "99999999\n");
    write(output, "99999999 external_arc passThrough\n");
    var fn = initFn("w25_pt_stop").replace("/run/dts25", runtime).split("/proc/").join(dir + "/proc/");
    var result = sh(["w25_hdmi_dts_set() { echo \"hdmi $*\"; }", fn, "w25_pt_stop"].join("\n"));
    assert.equal(result.stdout, "hdmi 0 0 now\n", "HDMI devices are no longer offered DTS");
    assert.ifError(result.error);
    assert.equal(result.status, 0, result.stderr + result.stdout);
    assert.equal(fs.existsSync(output), false, "shutdown permission must be withdrawn");
    assert.equal(fs.existsSync(pid), false);
    assert.equal(fs.existsSync(path.join(runtime, "stopping")), true);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("soft stop logs and reports a failed stop without failing", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-soft-stop-"));
  try {
    var log = path.join(dir, "log");
    var result = sh([
      'w25_log() { echo "$*" >> "' + log + '"; }',
      "w25_pt_stop() { echo 'ERROR=The passthrough watcher did not stop; settings were kept.'; return 1; }",
      initFn("w25_pt_stop_soft"), "w25_pt_stop_soft"].join("\n"));
    assert.equal(result.status, 0, result.stderr);
    assert.equal(result.stdout, "WARN_PT_STOP=The passthrough watcher did not stop; settings were kept.\n");
    assert.match(fs.readFileSync(log, "utf8"), /WARN passthrough stop failed/);
    var clean = sh(["w25_pt_stop() { :; }", initFn("w25_pt_stop_soft"), "w25_pt_stop_soft"].join("\n"));
    assert.equal(clean.status, 0);
    assert.equal(clean.stdout, "");
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("Disable succeeds with a warning when passthrough did not stop cleanly", function () {
  var mocked = loadService({
    detectProfile: function () { return Promise.resolve({profile: "webos25-armel-gst124", probes: {}}); },
    rootExec: function () { return Promise.resolve({stdout: "WARN_PT_STOP=stuck\nOK\n", stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) {
    mocked.handlers.disable({payload: {}, respond: resolve});
  }).then(function (response) {
    assert.equal(response.returnValue, true, response.errorText);
    assert.match(response.warning, /Passthrough did not stop cleanly \(stuck\)/);
  });
});

test("failed passthrough and Disable calls report failure to the app", function () {
  var error = "The passthrough watcher did not stop; settings were kept.";
  return Promise.all(["setPassthrough", "disable"].map(function (method) {
    var mocked = loadService({
      detectProfile: function () { return Promise.resolve({profile: "webos25-armel-gst124", probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: "ERROR=" + error + "\n", stderr: ""}); },
      logActionResult: function () {}
    });
    return new Promise(function (resolve) {
      mocked.handlers[method]({payload: {enabled: false}, respond: resolve});
    }).then(function (response) {
      assert.equal(response.returnValue, false, method + " must not report success after a stop failure");
      assert.ok(response.errorText.includes(error), method + " must preserve the stop error");
    });
  }));
});

test("HD readiness uses the read-only ALSA check, not a route daemon", function () {
  var script = service.w25PassthroughSteps(true, true);
  assert.match(script, /timeout 5 .*lgroute-control --check/);
  assert.ok(!script.includes("hdroute.pid"));
  assert.ok(!script.includes("HD_RUNNING"));
  var source = require("./helpers").serviceSource();
  assert.ok(source.includes('base.passthroughHdReady = base.passthroughRequested && w25HdOutput(kv.PT_OUT) && kv.HD_READY === "1"'));
  assert.ok(!source.includes("passthroughHdRunning"));
});

/* A Sonos Beam Gen 2 lists plain DTS but no DTS-HD, and showed "unsupported" for
 * every DTS track with Full DTS-HD on. The boot watcher reads the receiver's own
 * list and turns on dtsdec's decode-dts marker; a DTS-HD receiver turns it off. */
var BEAM_GEN2 = '{"arcActivation":"eARC","advancedEarcCapability":[{"audioCodingType":"PCM","maxChannelNumber":8,"hexSAD":"0f0707"},{"audioCodingType":"DTS","maxChannelNumber":6,"hexSAD":"3d04c0"},{"audioCodingType":"DD","maxChannelNumber":6,"hexSAD":"150750"},{"audioCodingType":"DD+","maxChannelNumber":8,"hexSAD":"570703"},{"audioCodingType":"MAT2PCM","maxChannelNumber":8,"hexSAD":"677e03"},{"audioCodingType":"TrueHD","maxChannelNumber":8,"hexSAD":"677e03"}],"earcATMOS":true,"earcCapability":["PCM","DD","DD+","MAT2PCM","TrueHD"],"returnValue":true}';
var DTSHD_RX = '{"arcActivation":"eARC","advancedEarcCapability":[{"audioCodingType":"DTSX_P1","maxChannelNumber":8,"hexSAD":"5f7e03"},{"audioCodingType":"DTSHD_MA","maxChannelNumber":8,"hexSAD":"5f7e03"},{"audioCodingType":"DTS","maxChannelNumber":6,"hexSAD":"3d1ec0"},{"audioCodingType":"DD","maxChannelNumber":6,"hexSAD":"150750"},{"audioCodingType":"PCM","maxChannelNumber":8,"hexSAD":"0f7f07"}],"returnValue":true}';
var NO_RX = '{"arcActivation":"not_ready","advancedEarcCapability":[],"earcCapability":[],"returnValue":true}';

test("the eARC receiver's own format list decides whether DTS is decoded on the TV", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-rx-"));
  try {
    var flag = path.join(dir, "decode-dts");
    var fns = ['w25_log() { echo "LOG $*"; }', "RX_DECODE='" + flag + "'",
      initFn("w25_rx_dtshd"), initFn("w25_rx_apply")].join("\n");
    var verdict = function (reply) {
      var r = sh(fns + '\nw25_rx_dtshd "$RX_REPLY"', {RX_REPLY: reply});
      assert.strictEqual(r.status, 0, r.stderr);
      return r.stdout.trim();
    };
    assert.strictEqual(verdict(BEAM_GEN2), "no");
    assert.strictEqual(verdict(DTSHD_RX), "yes");
    // The raw descriptor decides too: format code 11 is DTS-HD whatever LG calls it.
    assert.strictEqual(verdict('{"advancedEarcCapability":[{"audioCodingType":"X","hexSAD":"5f7e01"}]}'), "yes");
    assert.strictEqual(verdict(NO_RX), "unknown");
    assert.strictEqual(verdict('{"arcActivation":"eARC","returnValue":true}'), "unknown");
    var apply = function (reply) {
      var r = sh(fns + '\nw25_rx_apply "$(w25_rx_dtshd "$RX_REPLY")"', {RX_REPLY: reply});
      assert.strictEqual(r.status, 0, r.stderr);
      return r.stdout;
    };
    assert.match(apply(BEAM_GEN2), /LOG receiver lists no DTS-HD/);
    assert.ok(fs.existsSync(flag));
    assert.strictEqual(apply(BEAM_GEN2), "", "no change, no log line");
    assert.strictEqual(apply(NO_RX), "");
    assert.ok(fs.existsSync(flag), "an empty list (eARC not up yet) keeps the last decision");
    assert.match(apply(DTSHD_RX), /LOG receiver lists DTS-HD/);
    assert.ok(!fs.existsSync(flag));
    assert.strictEqual(apply(NO_RX), "");
    assert.ok(!fs.existsSync(flag));
    // The follower runs inside the sound-output watcher, so Disable stops it.
    assert.match(initFn("w25_pt_watch"), /\n  w25_rx_follow &\n/);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

/* Issue #76: on a C2 the settings subscription kept the Auto it read at boot while a
 * fresh read already said Pass Through, so the first DTS-HD play went out as core noise. */
test("the watcher reads the sound output again while it is not Pass Through", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-reread-"));
  try {
    var bin = path.join(dir, "bin"), runtime = path.join(dir, "run");
    var out = path.join(runtime, "sound-output"), calls = path.join(dir, "calls");
    exe(path.join(bin, "luna-send"), 'echo call >> "' + calls + '"\necho "$LUNA_REPLY"');
    exe(path.join(bin, "timeout"), 'shift\nexec "$@"');
    var fns = ['w25_log() { echo "LOG $*"; }', "PT_RUN='" + runtime + "'", "PT_OUT='" + out + "'",
      initFn("w25_pt_reread")].join("\n");
    var reread = function (reply) {
      var r = sh(fns + "\nw25_pt_reread 4242", {PATH: bin + ":" + process.env.PATH, LUNA_REPLY: reply});
      assert.strictEqual(r.status, 0, r.stderr);
      return r.stdout;
    };
    var PT = '{"subscribed":false,"settings":{"soundOutputDigital":"passThrough","soundOutput":"external_arc"},"returnValue":true}';
    var AUTO = PT.replace("passThrough", "auto");
    write(out, "4242 external_arc auto\n");
    assert.match(reread(PT), /LOG sound output read again: external_arc passThrough \(the subscription said external_arc auto\)/);
    assert.strictEqual(fs.readFileSync(out, "utf8"), "4242 external_arc passThrough\n");
    // On Pass Through it does not read at all.
    fs.rmSync(calls, {force: true});
    assert.strictEqual(reread(AUTO), "");
    assert.ok(!fs.existsSync(calls));
    // A real Auto is read and left as it is.
    write(out, "4242 external_arc auto\n");
    assert.strictEqual(reread(AUTO), "");
    assert.ok(fs.existsSync(calls));
    assert.strictEqual(fs.readFileSync(out, "utf8"), "4242 external_arc auto\n");
    // Without the file (subscription down, or Disable ran) or while stopping, nothing is written.
    fs.rmSync(out);
    assert.strictEqual(reread(PT), "");
    assert.ok(!fs.existsSync(out));
    write(out, "4242 external_arc auto\n");
    write(path.join(runtime, "stopping"), "");
    assert.strictEqual(reread(PT), "");
    assert.strictEqual(fs.readFileSync(out, "utf8"), "4242 external_arc auto\n");
    // It runs inside the watcher, so Disable stops it with the watcher.
    assert.match(initFn("w25_pt_watch"), /\n  w25_pt_reread_loop "\$WPID" &\n/);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

/* #71: a Samsung HW-Q70T lists DTS, DD, DD+, TrueHD and PCM, so its list looks like a
 * Sonos Beam Gen 2's, yet it plays DTS-HD and DTS:X. "My receiver plays DTS-HD anyway"
 * (the rx-plays-dtshd marker) keeps the watcher from writing decode-dts. */
var Q70T = '{"arcActivation":"eARC","advancedEarcCapability":[{"audioCodingType":"DTS","maxChannelNumber":8,"hexSAD":"3f1ec0"},{"audioCodingType":"DD","maxChannelNumber":8,"hexSAD":"170750"},{"audioCodingType":"DD+","maxChannelNumber":8,"hexSAD":"570703"},{"audioCodingType":"TrueHD","maxChannelNumber":8,"hexSAD":"677f00"},{"audioCodingType":"PCM","maxChannelNumber":8,"hexSAD":"0f7f07"},{"audioCodingType":"PCM","maxChannelNumber":2,"hexSAD":"097f07"}],"returnValue":true}';

test("with the receiver-plays-DTS-HD marker on, the follower never writes decode-dts and removes it", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-rx-plays-"));
  try {
    var flag = path.join(dir, "decode-dts"), marker = path.join(dir, "rx-plays-dtshd");
    var fns = ['w25_log() { echo "LOG $*"; }', "RX_DECODE='" + flag + "'", "RX_PLAYS_HD='" + marker + "'",
      initFn("w25_rx_dtshd"), initFn("w25_rx_apply")].join("\n");
    var apply = function (reply) {
      var r = sh(fns + '\nw25_rx_apply "$(w25_rx_dtshd "$RX_REPLY")"', {RX_REPLY: reply});
      assert.strictEqual(r.status, 0, r.stderr);
      return r.stdout;
    };
    // Off (no marker): the Q70T's list is treated like the Beam's, as before.
    assert.match(apply(Q70T), /LOG receiver lists no DTS-HD/);
    assert.ok(fs.existsSync(flag));
    // On: a marker left by an earlier reply is removed, and no reply writes it again.
    write(marker);
    assert.match(apply(Q70T), /LOG DTS-HD override on/);
    assert.ok(!fs.existsSync(flag));
    assert.strictEqual(apply(Q70T), "", "nothing to remove, nothing logged");
    assert.strictEqual(apply(BEAM_GEN2), "");
    assert.strictEqual(apply(DTSHD_RX), "");
    assert.strictEqual(apply(NO_RX), "");
    assert.ok(!fs.existsSync(flag), "no reply writes decode-dts while the override is on");
    // Off again: the next reply decides as it always did.
    fs.unlinkSync(marker);
    assert.match(apply(BEAM_GEN2), /LOG receiver lists no DTS-HD/);
    assert.ok(fs.existsSync(flag));
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("setRxPlaysDtshd writes or removes the marker, survives a restart, and restarts the watcher on off", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-rx-plays-steps-"));
  try {
    var bin = path.join(dir, "bin"), calls = path.join(dir, "calls");
    fs.mkdirSync(bin);
    write(path.join(bin, "setsid"), '#!/bin/sh\nshift 2\necho "start" >> ' + calls + '\necho "1 external_arc passThrough" > ' + dir + '/sound-output\n');
    write(path.join(bin, "sh"), '#!/bin/sh\necho "$W25_PT" >> ' + calls + "\n");
    write(path.join(bin, "base64"), "#!/bin/sh\ncat\n");
    fs.readdirSync(bin).forEach(function (f) { fs.chmodSync(path.join(bin, f), 0o755); });
    var run = function (script) {
      return spawnSync("/bin/sh", ["-c", script.split("$W25_HOME/dts25").join(dir).split("/run/dts25").join(dir)],
        {encoding: "utf8", env: Object.assign({}, process.env, {PATH: bin + ":" + process.env.PATH})});
    };
    var log = function () {
      var l = fs.existsSync(calls) ? fs.readFileSync(calls, "utf8").trim().split("\n").filter(Boolean) : [];
      fs.rmSync(calls, {force: true});
      return l;
    };
    write(path.join(dir, "decode-dts"));
    var r = run(service.w25RxPlaysDtshdSteps(true));
    assert.strictEqual(r.status, 0, r.stderr);
    assert.match(r.stdout, /^RX_PLAYS_DTSHD=1$/m);
    assert.match(r.stdout, /^DECODE_DTS=0$/m);
    assert.ok(fs.existsSync(path.join(dir, "rx-plays-dtshd")));
    assert.ok(!fs.existsSync(path.join(dir, "decode-dts")));
    // The marker is a file under the persistent folder: a repeat changes nothing.
    assert.match(run(service.w25RxPlaysDtshdSteps(true)).stdout, /^RX_PLAYS_DTSHD=1$/m);
    log();
    // Off with the watcher wanted: marker gone, watcher restarted so the follower decides again.
    write(path.join(dir, "passthrough"));
    assert.match(run(service.w25RxPlaysDtshdSteps(false)).stdout, /^RX_PLAYS_DTSHD=0$/m);
    assert.ok(!fs.existsSync(path.join(dir, "rx-plays-dtshd")));
    var l = log();
    assert.deepStrictEqual(l, ["stop", "start"]);
    // Off with nothing wanting the watcher: it is not started.
    fs.unlinkSync(path.join(dir, "passthrough"));
    run(service.w25RxPlaysDtshdSteps(false));
    assert.deepStrictEqual(log(), []);
    assert.ok(Buffer.byteLength(JSON.stringify({command: service.w25RxPlaysDtshdSteps(true)})) < 120 * 1024);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("setRxPlaysDtshd answers only on webOS 25, and status reports the marker", function () {
  function mocked(profile, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return function (method, payload) {
      return new Promise(function (resolve) { m.handlers[method]({payload: payload || {}, respond: resolve}); });
    };
  }
  var w25 = "webos25-armel-gst124";
  return Promise.all([
    mocked(w25, "RX_PLAYS_DTSHD=1\nDECODE_DTS=0\n")("setRxPlaysDtshd", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.strictEqual(res.enabled, true);
    }),
    mocked(w25, "RX_PLAYS_DTSHD=0\n")("setRxPlaysDtshd", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false, "an unwritten marker is not success");
    }),
    mocked("webos6-armel-gst116", "RX_PLAYS_DTSHD=1\n")("setRxPlaysDtshd", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false);
    }),
    mocked(w25, "HD_FLAG=1\nRX_PLAYS_DTSHD=1\n")("status").then(function (s) { assert.strictEqual(s.rxPlaysDtshd, true); }),
    mocked(w25, "HD_FLAG=1\nRX_PLAYS_DTSHD=0\n")("status").then(function (s) { assert.strictEqual(s.rxPlaysDtshd, false); })
  ]);
});

/* #59: a Klipsch Flexus Core 200 lists DD, DD+, MAT, TrueHD and PCM but no DTS, so
 * with only "DTS" on the core went out and played as hiss. A list without DTS in
 * any form sets rx-no-dts, which makes dtsdec decode DTS while TrueHD still goes out. */
var KLIPSCH = '{"arcActivation":"eARC","advancedEarcCapability":[{"audioCodingType":"DD","maxChannelNumber":6,"hexSAD":"150750"},{"audioCodingType":"DD+","maxChannelNumber":8,"hexSAD":"570603"},{"audioCodingType":"MAT2PCM","maxChannelNumber":8,"hexSAD":"675407"},{"audioCodingType":"TrueHD","maxChannelNumber":8,"hexSAD":"675407"},{"audioCodingType":"PCM","maxChannelNumber":8,"hexSAD":"0f7f07"},{"audioCodingType":"PCM","maxChannelNumber":6,"hexSAD":"0d7f07"},{"audioCodingType":"PCM","maxChannelNumber":2,"hexSAD":"097f07"}],"returnValue":true}';

test("a receiver that lists no DTS at all gets DTS decoded on the TV", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-rx-nodts-"));
  try {
    var flag = path.join(dir, "rx-no-dts");
    var fns = ['w25_log() { echo "LOG $*"; }', "RX_NODTS='" + flag + "'",
      initFn("w25_rx_anydts"), initFn("w25_rx_nodts")].join("\n");
    var verdict = function (reply) {
      var r = sh(fns + '\nw25_rx_anydts "$RX_REPLY"', {RX_REPLY: reply});
      assert.strictEqual(r.status, 0, r.stderr);
      return r.stdout.trim();
    };
    assert.strictEqual(verdict(KLIPSCH), "no");
    assert.strictEqual(verdict(BEAM_GEN2), "yes", "plain DTS is still DTS");
    assert.strictEqual(verdict(DTSHD_RX), "yes");
    // The raw descriptor decides too: format code 7 is DTS whatever LG calls it.
    assert.strictEqual(verdict('{"advancedEarcCapability":[{"audioCodingType":"X","hexSAD":"3d04c0"}]}'), "yes");
    assert.strictEqual(verdict(NO_RX), "unknown");
    var apply = function (reply) {
      var r = sh(fns + '\nw25_rx_nodts "$(w25_rx_anydts "$RX_REPLY")"', {RX_REPLY: reply});
      assert.strictEqual(r.status, 0, r.stderr);
      return r.stdout;
    };
    assert.match(apply(KLIPSCH), /LOG receiver lists no DTS: DTS is decoded/);
    assert.ok(fs.existsSync(flag));
    assert.strictEqual(apply(NO_RX), "");
    assert.ok(fs.existsSync(flag), "an empty list (eARC not up yet) keeps the last decision");
    assert.match(apply(BEAM_GEN2), /LOG receiver lists DTS: DTS goes to it/);
    assert.ok(!fs.existsSync(flag));
    assert.match(initFn("w25_rx_follow"), /w25_rx_nodts "\$\(w25_rx_anydts "\$line"\)"/);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

/* #94: a Samsung HW-F450 on HDMI ARC lists DD and PCM, so rx-no-dts was written. Moved
 * to optical, arccontroller sends an empty list, which kept the marker, and DTS stayed
 * decoded with "DTS" on. The list is the ARC receiver's, so it holds on ARC only, with or
 * without the TV's speakers. */
test("the ARC receiver's no-DTS marker does not apply on optical", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-rx-optical-"));
  try {
    var flag = path.join(dir, "rx-no-dts"), outFile = path.join(dir, "sound-output"), asked = path.join(dir, "asked");
    var fns = ['w25_log() { echo "LOG $*"; }', "RX_NODTS='" + flag + "'", "PT_OUT='" + outFile + "'",
      'timeout() { echo x >> "' + asked + '"; printf "%s\\n" "$RX_REPLY"; }',
      initFn("w25_rx_anydts"), initFn("w25_rx_nodts"), initFn("w25_rx_output")].join("\n");
    var run = function (call, reply) {
      var r = sh(fns + "\n" + call, {RX_REPLY: reply || ""});
      assert.strictEqual(r.status, 0, r.stderr);
      return r.stdout;
    };
    var OPTICAL = '{"arcActivation":"None","advancedEarcCapability":[],"audioDeviceType":"none","earcCapability":[]}';
    var F450 = '{"arcActivation":"ARC","advancedEarcCapability":[{"audioCodingType":"DD","maxChannelNumber":6,"hexSAD":"150750"},{"audioCodingType":"PCM","maxChannelNumber":2,"hexSAD":"097f07"}]}';
    // On ARC the soundbar's list sets the marker, as before.
    write(outFile, "1 external_arc passThrough\n");
    assert.match(run('w25_rx_nodts "$(w25_rx_anydts "$RX_REPLY")"', F450), /LOG receiver lists no DTS/);
    assert.ok(fs.existsSync(flag));
    // The output moves to optical: the watcher's call clears it without asking arccontroller.
    write(outFile, "1 external_optical passThrough\n");
    assert.match(run("w25_rx_output external_optical"), /LOG sound output is external_optical, not HDMI ARC/);
    assert.ok(!fs.existsSync(flag), "the marker is gone on optical");
    assert.ok(!fs.existsSync(asked));
    // On optical neither the empty list nor a list from a soundbar still on HDMI sets it.
    run('w25_rx_nodts "$(w25_rx_anydts "$RX_REPLY")"', OPTICAL);
    run('w25_rx_nodts "$(w25_rx_anydts "$RX_REPLY")"', F450);
    assert.ok(!fs.existsSync(flag));
    // Back on ARC the list is read once and the marker returns.
    write(outFile, "1 external_arc passThrough\n");
    assert.match(run("w25_rx_output external_arc", F450), /LOG receiver lists no DTS/);
    assert.ok(fs.existsSync(flag));
    assert.ok(fs.existsSync(asked));
    // WOW Orchestra is that same soundbar plus the TV's speakers.
    write(outFile, "1 tv_speaker_external_arc passThrough\n");
    assert.strictEqual(run("w25_rx_output tv_speaker_external_arc", F450), "");
    assert.ok(fs.existsSync(flag), "the marker stays with WOW Orchestra");
    fs.rmSync(flag);
    assert.match(run("w25_rx_output tv_speaker_external_arc", F450), /LOG receiver lists no DTS/);
    // The watcher calls it when the output changes, from the subscription and the re-read.
    assert.match(initFn("w25_pt_reread"), /\[ "\$out" = "\$cur_out" \] \|\| w25_rx_output "\$out"/);
    assert.match(service.w25InitScriptBody(), /\[ "\$out" = "\$rx_last" \] \|\| \{ rx_last=\$out; w25_rx_output "\$out"; \}/);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("passthrough stop also kills the watcher's grandchildren (the receiver follower's luna-send)", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-pt-tree-"));
  try {
    var runtime = path.join(dir, "run"), proc = path.join(dir, "proc"), killed = path.join(dir, "killed");
    write(path.join(runtime, "watcher.pid"), "100\n");
    write(path.join(proc, "100/stat"), "100 (sh) S 1 1\n");
    write(path.join(proc, "200/stat"), "200 (sh) S 100 1\n");
    write(path.join(proc, "300/stat"), "300 (luna-send) S 200 1\n");
    write(path.join(proc, "400/stat"), "400 (other) S 1 1\n");
    var fn = initFn("w25_pt_stop").replace("/run/dts25", runtime).split("/proc/").join(proc + "/");
    var stub = 'kill() { echo "$1" >> "' + killed + '"; [ "$1" = 100 ] && echo "100 (sh) Z 1 1" > "' + proc + '/100/stat"; return 0; }';
    var result = sh([stub, "w25_hdmi_dts_set() { :; }", fn, "w25_pt_stop"].join("\n"));
    assert.equal(result.status, 0, result.stderr + result.stdout);
    assert.deepStrictEqual(fs.readFileSync(killed, "utf8").trim().split("\n").sort(), ["100", "200", "300"]);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("status reports whether DTS is decoded on the TV", function () {
  function mocked(stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: "webos25-armel-gst124", probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return new Promise(function (resolve) { m.handlers.status({payload: {}, respond: resolve}); });
  }
  assert.ok(!("setDecodeDts" in loadService({}).handlers), "the manual TrueHD-only switch is gone");
  return Promise.all([
    mocked("HD_FLAG=1\nDECODE_DTS=1\n").then(function (s) { assert.strictEqual(s.decodeDtsRequested, true); }),
    mocked("HD_FLAG=1\nDECODE_DTS=0\n").then(function (s) { assert.strictEqual(s.decodeDtsRequested, false); }),
    mocked("HD_FLAG=1\nDECODE_DTS=1\nRX_NO_DTS=1\n").then(function (s) { assert.strictEqual(s.rxNoDts, true); }),
    mocked("HD_FLAG=1\nDECODE_DTS=1\nRX_NO_DTS=0\n").then(function (s) { assert.strictEqual(s.rxNoDts, false); })
  ]);
});

/* A G5 tester's Sonos takes no DTS bitstream; decoded DTS reaches it as 5.1 PCM.
 * The sound-output watcher has to run for it without Send DTS to a receiver. */
test("5.1 PCM writes its marker and keeps the watcher running with or without passthrough", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-multich-"));
  try {
    var bin = path.join(dir, "bin"), calls = path.join(dir, "calls");
    fs.mkdirSync(bin);
    write(path.join(bin, "setsid"), '#!/bin/sh\nshift 2\necho "start $1" >> ' + calls + '\necho "1 external_arc auto" > ' + dir + '/sound-output\n');
    write(path.join(bin, "sh"), '#!/bin/sh\necho "$W25_PT" >> ' + calls + "\n");
    write(path.join(bin, "base64"), "#!/bin/sh\ncat\n");
    fs.readdirSync(bin).forEach(function (f) { fs.chmodSync(path.join(bin, f), 0o755); });
    var run = function (script) {
      return spawnSync("/bin/sh", ["-c", script.split("$W25_HOME/dts25").join(dir).split("/run/dts25").join(dir)],
        {encoding: "utf8", env: Object.assign({}, process.env, {PATH: bin + ":" + process.env.PATH})});
    };
    var log = function () {
      var l = fs.existsSync(calls) ? fs.readFileSync(calls, "utf8").trim().split("\n").filter(Boolean) : [];
      fs.rmSync(calls, {force: true});
      return l;
    };
    var r = run(service.w25MultichSteps(true));
    assert.strictEqual(r.status, 0, r.stderr);
    assert.match(r.stdout, /^MULTICH=1$/m);
    assert.match(r.stdout, /^PT_OUT=external_arc auto$/m);
    assert.ok(fs.existsSync(path.join(dir, "multich")));
    var l = log();
    assert.strictEqual(l.length, 1);
    assert.match(l[0], /W25_PT=start/);
    // Passthrough off must not take the watcher away from it.
    write(path.join(dir, "passthrough"));
    run(service.w25PassthroughSteps(false));
    l = log();
    assert.strictEqual(l[0], "stop");
    assert.match(l[1] || "", /W25_PT=start/);
    // Off: the watcher stays for passthrough, and stops without it.
    write(path.join(dir, "passthrough"));
    assert.match(run(service.w25MultichSteps(false)).stdout, /^MULTICH=0$/m);
    assert.deepStrictEqual(log(), []);
    fs.unlinkSync(path.join(dir, "passthrough"));
    run(service.w25MultichSteps(false));
    assert.deepStrictEqual(log(), ["stop"]);
    run(service.w25PassthroughSteps(false));
    assert.deepStrictEqual(log(), ["stop"], "neither wants it: not started again");
    assert.ok(Buffer.byteLength(JSON.stringify({command: service.w25MultichSteps(true)})) < 120 * 1024,
      "the toggle must fit within the luna message limit");
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

/* The build-id note as it stands in LG's library, for the id in our own table. */
function atmosDecoder(id) {
  return Buffer.concat([Buffer.alloc(0x114), Buffer.from("040000001400000003000000474e5500" + id, "hex"), Buffer.alloc(64)]);
}

/* adecswitch reads the sound output from the watcher's file, so this switch needs the watcher too. */
test("Dolby Atmos in TrueHD writes its marker, keeps the watcher running and asks for a known decoder", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-thdatmos-"));
  try {
    var bin = path.join(dir, "bin"), calls = path.join(dir, "calls"), lib = path.join(dir, "libgstlgaudiodec.so");
    fs.mkdirSync(bin);
    write(path.join(bin, "setsid"), '#!/bin/sh\nshift 2\necho "start $1" >> ' + calls + '\necho "1 tv_speaker auto" > ' + dir + '/sound-output\n');
    write(path.join(bin, "sh"), '#!/bin/sh\necho "$W25_PT" >> ' + calls + "\n");
    write(path.join(bin, "base64"), "#!/bin/sh\ncat\n");
    fs.readdirSync(bin).forEach(function (f) { fs.chmodSync(path.join(bin, f), 0o755); });
    var run = function (script) {
      return spawnSync("/bin/sh", ["-c", script.split("$W25_HOME/dts25").join(dir).split("/run/dts25").join(dir)
        .split("/usr/lib/gstreamer-1.0/libgstlgaudiodec.so").join(lib)],
        {encoding: "utf8", env: Object.assign({}, process.env, {PATH: bin + ":" + process.env.PATH})});
    };
    var log = function () {
      var l = fs.existsSync(calls) ? fs.readFileSync(calls, "utf8").trim().split("\n").filter(Boolean) : [];
      fs.rmSync(calls, {force: true});
      return l;
    };
    var marker = path.join(dir, "truehd-atmos");
    // No library, then another build of it: refused, and nothing is started.
    [null, atmosDecoder("00112233445566778899aabbccddeeff00112233")].forEach(function (head) {
      if (head) fs.writeFileSync(lib, head);
      assert.match(run(service.w25ThdAtmosSteps(true)).stdout, /^ERROR=This TV's Dolby decoder is a version the app doesn't know yet\.$/m);
      assert.ok(!fs.existsSync(marker));
      assert.deepStrictEqual(log(), []);
    });
    service.W25_THD_ATMOS_DECODERS.forEach(function (id) {
      fs.writeFileSync(lib, atmosDecoder(id));
      assert.strictEqual(run(service.w25ThdAtmosKnownSh()).status, 0, id);
    });
    fs.writeFileSync(lib, atmosDecoder(service.W25_THD_ATMOS_DECODERS[0]));
    var r = run(service.w25ThdAtmosSteps(true));
    assert.strictEqual(r.status, 0, r.stderr);
    assert.match(r.stdout, /^THD_ATMOS=1$/m);
    assert.match(r.stdout, /^PT_OUT=tv_speaker auto$/m);
    assert.ok(fs.existsSync(marker));
    assert.match(log().join(), /^start W25_PT=start/);
    // Turning the other two off must not take the watcher away from it.
    write(path.join(dir, "passthrough"));
    run(service.w25PassthroughSteps(false));
    var l = log();
    assert.strictEqual(l[0], "stop");
    assert.match(l[1] || "", /W25_PT=start/);
    run(service.w25MultichSteps(false));
    assert.deepStrictEqual(log(), []);
    // Off: the watcher stays for 5.1 PCM, and stops without it. Off also works after a firmware update.
    fs.unlinkSync(lib);
    write(path.join(dir, "multich"));
    assert.match(run(service.w25ThdAtmosSteps(false)).stdout, /^THD_ATMOS=0$/m);
    assert.ok(!fs.existsSync(marker));
    assert.deepStrictEqual(log(), []);
    fs.unlinkSync(path.join(dir, "multich"));
    run(service.w25ThdAtmosSteps(false));
    assert.deepStrictEqual(log(), ["stop"]);
    assert.ok(Buffer.byteLength(JSON.stringify({command: service.w25ThdAtmosSteps(true)})) < 120 * 1024,
      "the toggle must fit within the luna message limit");
    // The path, the marker and the list of decoders are the ones adecswitch reads.
    var src = fs.readFileSync(path.join(ROOT, "webos25", "restore", "src", "gstadecswitch.c"), "utf8");
    assert.ok(src.includes('#define TRUEHD_LG_MARKER "/run/dts25/home/dts25/truehd-atmos"'));
    assert.ok(service.w25ThdAtmosSteps(true).includes(": > $W25_HOME/dts25/truehd-atmos"));
    assert.ok(service.w25ThdAtmosKnownSh().includes(src.match(/#define LG_AUDIODEC "([^"]+)"/)[1]));
    var table = src.slice(src.indexOf("lg_decoders[] = {"));
    var ids = table.slice(0, table.indexOf("\n};")).match(/\{ \{[^}]+\}/g).map(function (id) {
      return id.match(/0x[0-9a-f]{2}/g).map(function (b) { return b.slice(2); }).join("");
    });
    assert.strictEqual(ids.join(), service.W25_THD_ATMOS_DECODERS.join());
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("setTruehdAtmos reports what the TV did, and only on webOS 25", function () {
  function mocked(profile, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return function (method, payload) {
      return new Promise(function (resolve) { m.handlers[method]({payload: payload || {}, respond: resolve}); });
    };
  }
  var w25 = "webos25-armel-gst124";
  return Promise.all([
    mocked(w25, "THD_ATMOS=1\nPT_OUT=tv_speaker auto\n")("setTruehdAtmos", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.match(res.summary, /on, from the next video\.$/);
    }),
    mocked(w25, "THD_ATMOS=1\nPT_OUT=external_arc passThrough\n")("setTruehdAtmos", {enabled: true}).then(function (res) {
      assert.match(res.summary, /starts on the TV speakers, or on a receiver with Digital Sound Output on Auto\.$/);
    }),
    mocked(w25, "THD_ATMOS=1\nPT_OUT=external_arc auto\n")("setTruehdAtmos", {enabled: true}).then(function (res) {
      assert.match(res.summary, /on, from the next video\.$/);
    }),
    mocked(w25, "THD_ATMOS=1\nPT_OUT=tv_speaker_external_arc passThrough\n")("setTruehdAtmos", {enabled: true}).then(function (res) {
      assert.match(res.summary, /on, from the next video\.$/);
    }),
    mocked(w25, "THD_ATMOS=0\n")("setTruehdAtmos", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false, "an unwritten marker is not success");
    }),
    mocked("webos6-armel-gst116", "THD_ATMOS=1\n")("setTruehdAtmos", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false);
    }),
    mocked(w25, "THD_ATMOS=1\nTHD_ATMOS_KNOWN=1\nPT_OUT=tv_speaker passThrough\n")("status").then(function (s) {
      assert.deepStrictEqual([s.truehdAtmosRequested, s.truehdAtmosAvailable, s.truehdAtmosOutputOk], [true, true, true]);
    }),
    mocked(w25, "THD_ATMOS=1\nTHD_ATMOS_KNOWN=1\nPT_OUT=tv_external_speaker auto\n")("status").then(function (s) {
      assert.deepStrictEqual([s.truehdAtmosRequested, s.truehdAtmosAvailable, s.truehdAtmosOutputOk], [true, true, true], "speakers and optical together (#154)");
    }),
    mocked(w25, "THD_ATMOS=1\nTHD_ATMOS_KNOWN=0\nPT_OUT=tv_speaker_optical auto\n")("status").then(function (s) {
      assert.deepStrictEqual([s.truehdAtmosRequested, s.truehdAtmosAvailable, s.truehdAtmosOutputOk], [true, false, false]);
    })
  ]);
});

test("the watcher is wanted for passthrough, 5.1 PCM or Dolby Atmos in TrueHD", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-wanted-"));
  try {
    var body = service.w25InitScriptBody();
    var line = body.split("\n").filter(function (l) { return l.indexOf("w25_pt_wanted() {") === 0; });
    assert.strictEqual(line.length, 1);
    var wanted = function () {
      return sh(["PT_FLAG=" + dir + "/pt", "MC_FLAG=" + dir + "/mc", "AT_FLAG=" + dir + "/at", line[0], "w25_pt_wanted && echo yes || echo no"].join("\n")).stdout.trim();
    };
    assert.strictEqual(wanted(), "no");
    write(path.join(dir, "mc"));
    assert.strictEqual(wanted(), "yes");
    fs.unlinkSync(path.join(dir, "mc"));
    write(path.join(dir, "at"));
    assert.strictEqual(wanted(), "yes");
    fs.unlinkSync(path.join(dir, "at"));
    write(path.join(dir, "pt"));
    assert.strictEqual(wanted(), "yes");
    assert.match(initFn("w25_pt_start"), /w25_pt_wanted \|\| return 0/);
    assert.strictEqual((initFn("w25_pt_watch").match(/w25_pt_wanted/g) || []).length, 2);
    // Only passthrough loads the kernel module, for DTS-HD or for DTS from HDMI devices.
    assert.match(body, /w25_module_wanted\(\) \{ \[ -f "\$PT_FLAG" \] && \{ \[ -f "\$HD_FLAG" \] \|\| \[ -f "\$HDMI_DTS_FLAG" \]; \}; \}/);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("setMultich reports what the TV did, and only on webOS 25", function () {
  function mocked(profile, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return function (method, payload) {
      return new Promise(function (resolve) { m.handlers[method]({payload: payload || {}, respond: resolve}); });
    };
  }
  var w25 = "webos25-armel-gst124";
  return Promise.all([
    mocked(w25, "MULTICH=1\nPT_OUT=external_arc auto\n")("setMultich", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.match(res.summary, /^5\.1 PCM on, from the next video\.$/);
    }),
    mocked(w25, "MULTICH=1\nPT_OUT=tv_speaker auto\n")("setMultich", {enabled: true}).then(function (res) {
      assert.match(res.summary, /starts once/);
    }),
    mocked(w25, "MULTICH=1\nPT_OUT=tv_speaker_external_arc passThrough\n")("setMultich", {enabled: true}).then(function (res) {
      assert.match(res.summary, /^On, from the next video\. LG sends the soundbar Dolby/);
    }),
    mocked(w25, "MULTICH=1\nPT_OUT=tv_speaker_external_arc passThrough\n")("status").then(function (s) {
      assert.strictEqual(s.multichToReceiver, true);
    }),
    mocked(w25, "MULTICH=1\nPT_OUT=tv_speaker_external_arc pcm\n")("status").then(function (s) {
      assert.strictEqual(s.multichToReceiver, false);
    }),
    mocked(w25, "MULTICH=0\n")("setMultich", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false, "an unwritten marker is not success");
    }),
    mocked("webos6-armel-gst116", "MULTICH=1\n")("setMultich", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false);
    }),
    mocked(w25, "MULTICH=1\nPT_OUT=external_arc passThrough\n")("status").then(function (s) {
      assert.strictEqual(s.multichRequested, true);
      assert.strictEqual(s.multichToReceiver, true);
    }),
    mocked(w25, "MULTICH=1\nPT_OUT=external_arc pcm\n")("status").then(function (s) {
      assert.strictEqual(s.multichToReceiver, false);
    }),
    mocked(w25, "MULTICH=0\nPT_OUT=external_arc auto\n")("status").then(function (s) {
      assert.strictEqual(s.multichRequested, false);
      assert.strictEqual(s.multichToReceiver, false);
    })
  ]);
});

/* Issue #89: the parser reads this marker when a stream starts, so the switch only writes it. */
test("full-frame Dolby Vision writes and removes its marker and reports it", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-dvfull-"));
  try {
    var run = function (script) {
      return spawnSync("/bin/sh", ["-c", script.split("$W25_HOME/dts25").join(dir + "/dts25").split("/run/dts25").join(dir)],
        {encoding: "utf8"});
    };
    var r = run(service.w25DvL5FullSteps(true));
    assert.strictEqual(r.status, 0, r.stderr);
    assert.match(r.stdout, /^DV_L5_FULL=1$/m);
    assert.match(r.stdout, /^P7DV=0$/m);
    assert.ok(fs.existsSync(path.join(dir, "dts25", "dv-l5-full")));
    write(path.join(dir, "p7-dv"));
    assert.match(run(service.w25DvL5FullSteps(true)).stdout, /^P7DV=1$/m);
    r = run(service.w25DvL5FullSteps(false));
    assert.match(r.stdout, /^DV_L5_FULL=0$/m);
    assert.ok(!fs.existsSync(path.join(dir, "dts25", "dv-l5-full")));
    // The path the parser reads (dovi-rpu-normalize.h) and the one the app writes agree.
    var header = fs.readFileSync(path.join(ROOT, "webos25", "restore", "src", "dovi-rpu-normalize.h"), "utf8");
    assert.ok(header.includes('#define DOVI_L5_FULL_MARKER "/run/dts25/home/dts25/dv-l5-full"'));
    assert.ok(service.w25DvL5FullSteps(true).includes("$W25_HOME/dts25/dv-l5-full"));
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("setDvL5Full reports what the TV did, and only on webOS 25", function () {
  function mocked(profile, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return function (method, payload) {
      return new Promise(function (resolve) { m.handlers[method]({payload: payload || {}, respond: resolve}); });
    };
  }
  var w25 = "webos25-armel-gst124";
  return Promise.all([
    mocked(w25, "DV_L5_FULL=1\nP7DV=1\n")("setDvL5Full", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.match(res.summary, /^Full-frame Dolby Vision on, from the next video\.$/);
    }),
    mocked(w25, "DV_L5_FULL=1\nP7DV=0\n")("setDvL5Full", {enabled: true}).then(function (res) {
      assert.match(res.summary, /after the next restart/);
    }),
    mocked(w25, "DV_L5_FULL=0\nP7DV=1\n")("setDvL5Full", {enabled: false}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.match(res.summary, /off/);
    }),
    mocked(w25, "DV_L5_FULL=0\n")("setDvL5Full", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false, "an unwritten marker is not success");
    }),
    mocked("webos6-armel-gst116", "DV_L5_FULL=1\n")("setDvL5Full", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false);
    }),
    mocked(w25, "DV_L5_FULL=1\n")("status").then(function (s) {
      assert.strictEqual(s.dvL5FullRequested, true);
    }),
    mocked(w25, "DV_L5_FULL=0\n")("status").then(function (s) {
      assert.strictEqual(s.dvL5FullRequested, false);
    })
  ]);
});

/* Issue #104: our MKV reader checks this marker when a stream starts, so the switch only writes it. */
test("Dolby Vision as HDR10 writes and removes its marker and reports it", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-dvhdr10-"));
  try {
    var run = function (script) {
      return spawnSync("/bin/sh", ["-c", script.split("$W25_HOME/dts25").join(dir + "/dts25")], {encoding: "utf8"});
    };
    var r = run(service.w25DvHdr10Steps(true));
    assert.strictEqual(r.status, 0, r.stderr);
    assert.match(r.stdout, /^DV_HDR10=1$/m);
    assert.match(r.stdout, /^MKVBIND=/m);
    assert.ok(fs.existsSync(path.join(dir, "dts25", "dv-hdr10")));
    r = run(service.w25DvHdr10Steps(false));
    assert.match(r.stdout, /^DV_HDR10=0$/m);
    assert.ok(!fs.existsSync(path.join(dir, "dts25", "dv-hdr10")));
    // The path the MKV reader checks (build-demux.sh) and the one the app writes agree.
    var build = fs.readFileSync(path.join(ROOT, "webos25", "restore", "build-demux.sh"), "utf8");
    assert.ok(build.includes('g_file_test ("/run/dts25/home/dts25/dv-hdr10", G_FILE_TEST_EXISTS)'));
    assert.ok(service.w25DvHdr10Steps(true).includes(": > $W25_HOME/dts25/dv-hdr10"));
    // A tester's report lists it with the other opt-ins.
    var report = fs.readFileSync(path.join(ROOT, "webos25", "restore", "report-tv.sh"), "utf8");
    assert.match(report, /^for f in passthrough .* dv-hdr10\b[^;]*; do$/m);
    assert.match(report, /^echo "report_version=21"$/m);
    assert.ok(report.includes('echo "optin_dv-fel=on" || echo "optin_dv-fel=off"'));
    assert.ok(report.includes('echo "fel_live=$([ -e /run/dts25/fel ]'));
    assert.ok(report.includes("tail -n 200 /run/dts25/fel.log"));
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

/* Issue #101: truehdmat reads this marker when TrueHD starts, so the switch only writes it. */
test("TrueHD on LG's own route writes and removes its marker and reports it", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-thdnative-"));
  try {
    var run = function (script) {
      return spawnSync("/bin/sh", ["-c", script.split("$W25_HOME/dts25").join(dir + "/dts25")],
        {encoding: "utf8"});
    };
    var r = run(service.w25TruehdNativeSteps(true));
    assert.strictEqual(r.status, 0, r.stderr);
    assert.match(r.stdout, /^TRUEHD_NATIVE=1$/m);
    assert.match(r.stdout, /^PT_HD=0$/m);
    assert.ok(fs.existsSync(path.join(dir, "dts25", "truehd-native-es")));
    write(path.join(dir, "dts25", "passthrough"));
    assert.match(run(service.w25TruehdNativeSteps(true)).stdout, /^PT_HD=0$/m, "DTS alone is not DTS-HD and TrueHD");
    write(path.join(dir, "dts25", "passthrough-hd"));
    assert.match(run(service.w25TruehdNativeSteps(true)).stdout, /^PT_HD=1$/m);
    r = run(service.w25TruehdNativeSteps(false));
    assert.match(r.stdout, /^TRUEHD_NATIVE=0$/m);
    assert.ok(!fs.existsSync(path.join(dir, "dts25", "truehd-native-es")));
    // The path truehdmat reads (gstdtsdec.c) and the one the app writes agree.
    var src = fs.readFileSync(path.join(ROOT, "webos25", "restore", "src", "gstdtsdec.c"), "utf8");
    assert.ok(src.includes('#define TRUEHD_NATIVE_ES_MARKER "/run/dts25/home/dts25/truehd-native-es"'));
    assert.ok(service.w25TruehdNativeSteps(true).includes(": > $W25_HOME/dts25/truehd-native-es"));
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

/* The shipped MKV reader is the build of that source: it checks the marker, and only for
 * profile 8 with compatibility id 1 and profile 7 with id 6, never profile 5. */
test("the MKV reader gates Dolby Vision as HDR10 on the marker and an HDR10 base layer", function () {
  var build = fs.readFileSync(path.join(ROOT, "webos25", "restore", "build-demux.sh"), "utf8");
  assert.ok(build.includes("return ((profile == 8 && comp_id == 1) || (profile == 7 && comp_id == 6))"));
  var so = fs.readFileSync(path.join(ROOT, "webos25", "restore", "demux-out", "libgstmatroska.so"));
  assert.ok(so.includes("/run/dts25/home/dts25/dv-hdr10"), "the committed libgstmatroska.so is older than build-demux.sh");
});

test("setDvHdr10 reports what the TV did, and only on webOS 25", function () {
  function mocked(profile, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return function (method, payload) {
      return new Promise(function (resolve) { m.handlers[method]({payload: payload || {}, respond: resolve}); });
    };
  }
  var w25 = "webos25-armel-gst124";
  return Promise.all([
    mocked(w25, "DV_HDR10=1\nMKVBIND=1\n")("setDvHdr10", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.strictEqual(res.summary, "Dolby Vision MKVs play as HDR10, from the next video.");
    }),
    mocked(w25, "DV_HDR10=1\nMKVBIND=0\n")("setDvHdr10", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.match(res.summary, /press Apply/);
    }),
    mocked(w25, "DV_HDR10=0\nMKVBIND=1\n")("setDvHdr10", {enabled: false}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.match(res.summary, /Dolby Vision again/);
    }),
    mocked(w25, "DV_HDR10=0\n")("setDvHdr10", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false, "an unwritten marker is not success");
    }),
    mocked("webos6-armel-gst116", "DV_HDR10=1\n")("setDvHdr10", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false);
    }),
    mocked(w25, "DV_HDR10=1\n")("status").then(function (s) {
      assert.strictEqual(s.dvHdr10Requested, true);
    }),
    mocked(w25, "DV_HDR10=0\n")("status").then(function (s) {
      assert.strictEqual(s.dvHdr10Requested, false);
    })
  ]);
});

test("setTruehdNative reports what the TV did, and only on webOS 25", function () {
  function mocked(profile, stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return function (method, payload) {
      return new Promise(function (resolve) { m.handlers[method]({payload: payload || {}, respond: resolve}); });
    };
  }
  var w25 = "webos25-armel-gst124";
  return Promise.all([
    mocked(w25, "TRUEHD_NATIVE=1\nPT_HD=1\n")("setTruehdNative", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.match(res.summary, /^TrueHD on LG's own route, from the next video\.$/);
    }),
    mocked(w25, "TRUEHD_NATIVE=1\nPT_HD=0\n")("setTruehdNative", {enabled: true}).then(function (res) {
      assert.match(res.summary, /once DTS-HD and TrueHD is on/);
    }),
    mocked(w25, "TRUEHD_NATIVE=0\nPT_HD=1\n")("setTruehdNative", {enabled: false}).then(function (res) {
      assert.strictEqual(res.returnValue, true);
      assert.match(res.summary, /usual route/);
    }),
    mocked(w25, "TRUEHD_NATIVE=0\n")("setTruehdNative", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false, "an unwritten marker is not success");
    }),
    mocked("webos6-armel-gst116", "TRUEHD_NATIVE=1\n")("setTruehdNative", {enabled: true}).then(function (res) {
      assert.strictEqual(res.returnValue, false);
    }),
    mocked(w25, "TRUEHD_NATIVE=1\n")("status").then(function (s) {
      assert.strictEqual(s.truehdNativeRequested, true);
    }),
    mocked(w25, "TRUEHD_NATIVE=0\n")("status").then(function (s) {
      assert.strictEqual(s.truehdNativeRequested, false);
    })
  ]);
});

test("HD readiness distinguishes sink builds, helper and eARC failures", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-hd-ready-"));
  try {
    var script = service.w25HdReadinessSteps()
      .split("/run/dts25").join(dir)
      .split("$W25_HOME/dts25").join(dir);
    assert.match(sh(script).stdout, /HD_REASON=untested-sink\nHD_READY=0/);
    write(path.join(dir, "sink-ok"));
    assert.match(sh(script).stdout, /HD_REASON=missing-helper\nHD_READY=0/);
    exe(path.join(dir, "lgroute-control"), "exit 1");
    var bounded = 'timeout() { shift; "$@"; }\n' + script;
    assert.match(sh(bounded).stdout, /HD_REASON=earc-unavailable\nHD_READY=0/);
    exe(path.join(dir, "lgroute-control"), "exit 0");
    assert.match(sh(bounded).stdout, /HD_REASON=no-module\nHD_READY=0\nHD_WITHOUT_MODULE=0/);
    assert.match(service.w25HdReason("no-module", "external_arc passThrough"), /kernel module is not loaded/);
    write(path.join(dir, "no-module"));
    assert.match(sh(bounded).stdout, /HD_REASON=ready\nHD_READY=1\nHD_WITHOUT_MODULE=1/, "a TV that sends it without the module");
    fs.unlinkSync(path.join(dir, "no-module"));
    var loaded = bounded.split("/sys/module/earc_route").join(dir);
    assert.match(sh(loaded).stdout, /HD_REASON=ready\nHD_READY=1/);
    // LG's sound driver hung: the check ignores timeout's signal, and the kernel shows it as D.
    exe(path.join(dir, "lgroute-control"), "trap '' TERM; sleep 20");
    fs.mkdirSync(path.join(dir, "4711"));
    write(path.join(dir, "4711/stat"), "4711 (lgroute-control) D 1 1");
    var stuck = 'timeout() { shift; "$@"; }\nsleep() { command sleep 0.01; }\n' + script.split("/proc/").join(dir + "/");
    var began = Date.now();
    assert.match(sh(stuck).stdout, /HD_REASON=sound-stuck\nHD_READY=0/);
    assert.ok(Date.now() - began < 10000, "the status doesn't wait for it");
    write(path.join(dir, "4711/stat"), "4711 (lgroute-control) S 1 1");
    assert.match(sh(stuck).stdout, /HD_REASON=earc-unavailable\nHD_READY=0/);
    assert.match(service.w25HdReason("sound-stuck", "external_optical auto"), /Unplug the TV/);
    assert.match(service.w25HdReason("untested-sink", "external_arc passThrough"), /tested list/);
    assert.equal(service.w25HdReason("ready", "external_arc passThrough"), "");
    assert.match(service.w25HdReason("ready", "tv_speaker pcm"), /Pass Through/);
    assert.match(service.w25HdReason("ready", "external_arc auto"), /^Waiting for Digital Sound Output on Pass Through/);
    // On optical the readiness probe reports earc-unavailable, never ready.
    assert.match(service.w25HdReason("earc-unavailable", "external_optical passThrough"), /needs eARC/);
    assert.match(service.w25HdReason("untested-sink", "external_optical auto"), /needs eARC/);
    ok(spawnSync("sh", ["-n"], {input: service.w25PassthroughSteps(true, true), encoding: "utf8"}), "HD toggle syntax");
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

// The mode isn't checked: LG keeps it per input, and lgroute checks it for each film.
test("HD can only be turned on with an eARC receiver as the sound output", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-hd-mode-"));
  try {
    exe(path.join(dir, "lgroute-control"), "exit 0");
    var lines = service.w25PassthroughSteps(true, true).split("\n");
    var guard = lines.slice(1, 4).join("\n").split("/run/dts25").join(dir)
      .split("$W25_HOME/dts25").join(dir) + "\necho PASSED";
    ["auto", "pcm", "passThrough"].forEach(function (mode) {
      write(path.join(dir, "sound-output"), "1 external_arc " + mode + "\n");
      assert.match(sh(guard).stdout, /PASSED/, mode);
    });
    ["tv_speaker passThrough", "tv_speaker_external_arc passThrough"].forEach(function (out) {
      write(path.join(dir, "sound-output"), "1 " + out + "\n");
      var r = sh(guard);
      assert.doesNotMatch(r.stdout, /PASSED/, out);
      assert.match(r.stdout, /ERROR=DTS-HD needs an eARC receiver/);
    });
    ["passThrough", "auto"].forEach(function (mode) {
      write(path.join(dir, "sound-output"), "1 external_optical " + mode + "\n");
      var r = sh(guard);
      assert.doesNotMatch(r.stdout, /PASSED/, "optical " + mode);
      assert.match(r.stdout, /ERROR=DTS-HD needs eARC/);
    });
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

/* Discussion #17: 2.60 allowlisted the G2 33.22.95 sink for DTS-HD but not its
 * plugins, so Enable still said "Unsupported TV". */
test("the verified set covers the G2 on firmware 33.22.95", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED55G26LA; }",
    "GST_MM_NOW=1.24 M_LIBAV=ff330d3578ce83da402d686f4b5ad5c4",
    "M_ISOMP4=09d6385016be02c4552e719f3a01ef52 M_MPEGTS=b0380d3c66d382c15504b81b09ff94bd",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG G2 OLED55G26LA (webOS 10.2.2, GStreamer 1.24.0)", r.stderr);
});

test("native ES is selected only for the exact tested C2 build", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-native-es-"));
  try {
    var release = path.join(dir, "release");
    write(release, "Rockhopper release 10.3.1-3006 (ponytail-papikonda)\n");
    var fn = initFn("w25_native_es").split("/etc/starfish-release").join(release);
    var hash = "90dba3ef32704ce4096bf1e6045d2879d0c2192d507bc04d1e8e98437f420a43";
    function select(model, kernel, sink) {
      return sh(['w25_product_id() { echo "' + model + '"; }',
        'uname() { echo "' + kernel + '"; }', fn, 'w25_native_es "' + sink + '"'].join("\n")).status;
    }
    assert.strictEqual(select("OLED42C27LA", "5.4.268-329.ptl4tv.5", hash), 0);
    assert.notStrictEqual(select("OLED55G26LA", "5.4.268-329.ptl4tv.5", hash), 0);
    assert.notStrictEqual(select("OLED42C27LA", "6.12.44-352", hash), 0);
    assert.notStrictEqual(select("OLED42C27LA", "5.4.268-329.ptl4tv.5", "unknown"), 0);
    write(release, "Rockhopper release 10.3.1-3007 (ponytail-papikonda)\n");
    assert.notStrictEqual(select("OLED42C27LA", "5.4.268-329.ptl4tv.5", hash), 0);
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

test("the verified set covers the G3 on firmware 33.31.68", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED77G36LA; }",
    "GST_MM_NOW=1.24 M_LIBAV=0fd6d65ac9e3a78b393a615eaff8ac0b",
    "M_ISOMP4=cf4d9bb9e3c3ad83f1a75a399d2f0b93 M_MPEGTS=772fb3b29e224423035eec9e93615b23",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG G3 OLED77G36LA (webOS 10.3.1, GStreamer 1.24.0)", r.stderr);
});

test("the verified set covers the UT81 on firmware 33.22.86", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo 75UT81006LA.BPIFLJP; }",
    "GST_MM_NOW=1.24 M_LIBAV=5cf50dcb495ff34ced38a6ed3798d87e",
    "M_ISOMP4=09d6385016be02c4552e719f3a01ef52 M_MPEGTS=b0380d3c66d382c15504b81b09ff94bd",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG UT81 75UT81006LA (webOS 10.2.2, GStreamer 1.24.0)", r.stderr);
});

test("the verified set covers the G5 OLED65G56LS on firmware 43.21.96", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED65G56LS.DEUQLJP; }",
    "GST_MM_NOW=1.24 M_LIBAV=b6bd548d7ce362613fff6674a4556b85",
    "M_ISOMP4=eb2eb413e1c7eb79e5b2410e8874c42b M_MPEGTS=a5faf1715dd48b1545bfdb2df8368925",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG G5 OLED65G56LS (webOS 11.2.0, firmware 43.21.96, GStreamer 1.24.10)", r.stderr);
});

test("the verified set covers the C6 OLED77C62LA on firmware 43.21.79", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED77C62LA.CEUQLJP; }",
    "GST_MM_NOW=1.24 M_LIBAV=6f65d9b227544502e89031d3f1fc7288",
    "M_ISOMP4=24a41b3fb814b8df8d87b4748d57541d M_MPEGTS=4c0ba70033691ff1c665f8c8356fd46f",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG C6 OLED77C62LA (firmware 43.21.79, GStreamer 1.24.10)", r.stderr);
});

test("the verified set covers the C6 OLED77C6ELB on firmware 43.11.71", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED77C6ELB.CEUQLJP; }",
    "GST_MM_NOW=1.24 M_LIBAV=ef654f3c0a6d55000e261967e1a13ca3",
    "M_ISOMP4=b1e1c1de5cc96b24511710c5a9566dd5 M_MPEGTS=a99bb8693c4694d491e7a6d0217b4ae3",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG C6 OLED77C6ELB (firmware 43.11.71, GStreamer 1.24.10)", r.stderr);
});

test("the verified set covers the B5 OLED48B5PUA on firmware 43.22.72", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED48B5PUA.DUSQLJR; }",
    "GST_MM_NOW=1.24 M_LIBAV=4626c50fefd51be7df5ecef78241eab3",
    "M_ISOMP4=61cd58e420b151d168d8a53ac0a71c0e M_MPEGTS=ab6f349937c03ba95d0ebcfcb0d625e1",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG B5 OLED48B5PUA (firmware 43.22.72, GStreamer 1.24.10)", r.stderr);
});

test("the verified set covers the B6 OLED55B62LA on firmware 43.22.31", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED55B62LA.CEUQLJP; }",
    "GST_MM_NOW=1.24 M_LIBAV=c476594b0c6a0316e6b2027458547508",
    "M_ISOMP4=49aba4f6213ad4e7399e16f4a9b8f63a M_MPEGTS=510a75379cd8d22e56728c246326a1cb",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG B6 OLED55B62LA (firmware 43.22.31, GStreamer 1.24.10)", r.stderr);
});

test("the verified set covers the C6 OLED77C6HUP on firmware 43.21.98", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED77C6HUP.DUSQLJR; }",
    "GST_MM_NOW=1.24 M_LIBAV=c476594b0c6a0316e6b2027458547508",
    "M_ISOMP4=49aba4f6213ad4e7399e16f4a9b8f63a M_MPEGTS=510a75379cd8d22e56728c246326a1cb",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG C6 OLED77C6HUP (firmware 43.21.98, GStreamer 1.24.10)", r.stderr);
});

test("the verified set covers the G6 OLED65G66LS on firmware 43.22.54", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED65G66LS.DEUQLJP; }",
    "GST_MM_NOW=1.24 M_LIBAV=c476594b0c6a0316e6b2027458547508",
    "M_ISOMP4=49aba4f6213ad4e7399e16f4a9b8f63a M_MPEGTS=510a75379cd8d22e56728c246326a1cb",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG G6 OLED65G66LS (firmware 43.22.54, GStreamer 1.24.10)", r.stderr);
});

test("the verified set covers the B4 OLED55B46LA on firmware 43.22.79", function () {
  var script = [
    initFn("w25_fp_differs"), initFn("w25_verdict"),
    "w25_fp_get() { :; }", "w25_product_id() { echo OLED55B46LA.DPIQDJP; }",
    "GST_MM_NOW=1.24 M_LIBAV=4626c50fefd51be7df5ecef78241eab3",
    "M_ISOMP4=4ecaf3c54aeeb62549eab2b1e24876b9 M_MPEGTS=f1eb4c9aa6989487493ac58eb9543afa",
    "w25_verdict", 'echo "$VERDICT|$LABEL"'
  ].join("\n");
  var r = sh(script);
  assert.strictEqual(r.stdout.trim(), "verified|LG B4 OLED55B46LA (firmware 43.22.79, GStreamer 1.24.10)", r.stderr);
});

test("the verified set covers the C4, G4, G3, C2 and G2 on webOS 26, the B3 and A2 on 33.31.75, the C4 on 33.31.69, the C3 and the G3 on 43.21.71, the C3 on 43.21.96, the C5 on 33.30.80", function () {
  var webos26 = "M_LIBAV=b6bd548d7ce362613fff6674a4556b85 M_ISOMP4=fc669a9c2b03581fcb2f88654129989d M_MPEGTS=45eade4fe51301b9b736fe6789669018";
  [
    ["OLED77C47LA.DVSQLJP", webos26, "LG C4 OLED77C47LA (firmware 43.21.96, GStreamer 1.24.10)"],
    ["OLED65C38LA", webos26, "LG C3 OLED65C38LA (firmware 43.21.96, GStreamer 1.24.10)"],
    ["OLED77G36LA", webos26, "LG G3 OLED77G36LA (firmware 43.22.04, GStreamer 1.24.10)"],
    ["OLED65G48LW.DEUQDJP", webos26, "LG G4 OLED77G45LW (firmware 43.21.96, GStreamer 1.24.10)"],
    ["OLED55G42LW.DEUQLJP", "M_LIBAV=cb40b8b3bcda13d2c5a662762f8ff1b2 M_ISOMP4=d4e37523bcd2b00c16fc8792d75e1ae4 M_MPEGTS=66ac51a0c81efbb8a705d0c60ab62cfa",
      "LG G4 OLED55G42LW (webOS 11.2.0, GStreamer 1.24.10)"],
    ["OLED65C22LB", "M_LIBAV=cb40b8b3bcda13d2c5a662762f8ff1b2 M_ISOMP4=d4e37523bcd2b00c16fc8792d75e1ae4 M_MPEGTS=66ac51a0c81efbb8a705d0c60ab62cfa",
      "LG C2 OLED65C22LB (firmware 43.21.74, GStreamer 1.24.10)"],
    ["OLED48C24LA", webos26, "LG C2 OLED48C24LA (firmware 43.22.27, GStreamer 1.24.10)"],
    ["OLED65G23LA", webos26, "LG G2 OLED65G23LA (firmware 43.22.27, GStreamer 1.24.10)"],
    ["OLED55B33LA", "M_LIBAV=73e01f3d1ed9d9feb95f1260bfdda2f9 M_ISOMP4=cf4d9bb9e3c3ad83f1a75a399d2f0b93 M_MPEGTS=772fb3b29e224423035eec9e93615b23",
      "LG B3 OLED55B33LA (webOS 10.3.2, GStreamer 1.24.0)"],
    ["OLED77C4PUA.DUSQLJR", "M_LIBAV=0fd6d65ac9e3a78b393a615eaff8ac0b M_ISOMP4=cf4d9bb9e3c3ad83f1a75a399d2f0b93 M_MPEGTS=772fb3b29e224423035eec9e93615b23",
      "LG C4 OLED77C4PUA (webOS 10.3.1, GStreamer 1.24.0)"],
    ["OLED55C35LA", "M_LIBAV=0fd6d65ac9e3a78b393a615eaff8ac0b M_ISOMP4=cf4d9bb9e3c3ad83f1a75a399d2f0b93 M_MPEGTS=772fb3b29e224423035eec9e93615b23",
      "LG C3 OLED55C35LA (webOS 10.3.1, GStreamer 1.24.0)"],
    ["OLED65C39LC", "M_LIBAV=cb40b8b3bcda13d2c5a662762f8ff1b2 M_ISOMP4=d4e37523bcd2b00c16fc8792d75e1ae4 M_MPEGTS=66ac51a0c81efbb8a705d0c60ab62cfa",
      "LG C3 OLED65C31LA (webOS 11.2.0, GStreamer 1.24.10)"],
    ["OLED65G33LA", "M_LIBAV=cb40b8b3bcda13d2c5a662762f8ff1b2 M_ISOMP4=d4e37523bcd2b00c16fc8792d75e1ae4 M_MPEGTS=66ac51a0c81efbb8a705d0c60ab62cfa",
      "LG G3 OLED65G33LA (webOS 11.2.0, GStreamer 1.24.10)"],
    ["OLED55A29LA", "M_LIBAV=73e01f3d1ed9d9feb95f1260bfdda2f9 M_ISOMP4=cf4d9bb9e3c3ad83f1a75a399d2f0b93 M_MPEGTS=772fb3b29e224423035eec9e93615b23",
      "LG A2 OLED55A29LA (webOS 10.3.2, GStreamer 1.24.0)"],
    ["OLED65C5PUA.DUSQLJR", "M_LIBAV=cda26d25d5f5ea2dac269b79f50bf2b6 M_ISOMP4=393fafc4eab7bfc7e84166cff8778115 M_MPEGTS=7e8dd94b0b3659b5eb9f0f7735b14cb3",
      "LG C5 OLED65C5PUA (webOS 10.3.0, GStreamer 1.24.0)"]
  ].forEach(function (tv) {
    var script = [
      initFn("w25_fp_differs"), initFn("w25_verdict"),
      "w25_fp_get() { :; }", "w25_product_id() { echo " + tv[0] + "; }",
      "GST_MM_NOW=1.24 " + tv[1],
      "w25_verdict", 'echo "$VERDICT|$LABEL"'
    ].join("\n");
    var r = sh(script);
    assert.strictEqual(r.stdout.trim(), "verified|" + tv[2], r.stderr);
  });
});

test("HD sink allowlist accepts exact tested hashes only", function () {
  var fn = initFn("w25_pt_sink_verified");
  var known = "90dba3ef32704ce4096bf1e6045d2879d0c2192d507bc04d1e8e98437f420a43";
  ok(sh(fn + '\nw25_pt_sink_verified "' + known + '"'), "known sink");
  var g2 = "792caa7e048a8550ec3c67e0fd4c9d94684d0633e0ff250a2bcbd0e29d538fe9"; // G2 33.22.95
  ok(sh(fn + '\nw25_pt_sink_verified "' + g2 + '"'), "G2 33.22.95 sink");
  var g3 = "21ad477c010fc6cb2e6989ff263892981b9d26d28cd83d1736edc3331bf80745"; // G3 33.31.68
  ok(sh(fn + '\nw25_pt_sink_verified "' + g3 + '"'), "G3 33.31.68 sink");
  var c3 = "0180ba9fc389b7a9cf9a417adf1f2a576144d24b5b7aeefdf81adae53d83cbf2"; // C3 43.21.71
  ok(sh(fn + '\nw25_pt_sink_verified "' + c3 + '"'), "C3 43.21.71 sink");
  var g5 = "8dff6d1b17f0d451e9965247ee1741fbb9f7081e1c4e818db05db9f30d225d35"; // G5 43.21.77
  ok(sh(fn + '\nw25_pt_sink_verified "' + g5 + '"'), "G5 43.21.77 sink");
  ["", "x", known.slice(1), "a".repeat(64)].forEach(function (hash) {
    assert.notEqual(sh(fn + '\nw25_pt_sink_verified "' + hash + '"').status, 0);
  });
});

/* Testers without SSH photograph the newest route log lines from the app. */
test("the receiver log shows the last 80 route log lines and nothing else", function () {
  var dir = tempDir("dts-routelog-");
  var lines = [];
  for (var i = 1; i <= 90; i++) lines.push("line " + i);
  write(path.join(dir, "lgroute.log"), lines.join("\n") + "\n");
  var script = service.w25RouteLogSteps();
  assert.match(script, /^tail -n 80 \/run\/dts25\/lgroute\.log /);
  var r = sh(script.replace("/run/dts25", dir));
  assert.strictEqual(r.status, 0);
  assert.strictEqual(r.stdout, lines.slice(10).join("\n") + "\n");
  // No log yet: empty output, still a success.
  r = sh(script.replace("/run/dts25", path.join(dir, "missing")));
  assert.strictEqual(r.status, 0);
  assert.strictEqual(r.stdout, "");
});

/* Try anyway on an LG sink build that is not on the tested list: the boot script writes
 * sink-ok for it while the user's marker is there, and nothing else reads the marker. */
test("w25_pt_start takes an untested LG sink only with the Try anyway marker", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-sink-try-"));
  try {
    var runDir = path.join(dir, "run"), marker = path.join(dir, "try-untested-sink"), log = path.join(dir, "log");
    var bin = path.join(dir, "bin");
    exe(path.join(bin, "sha256sum"), '[ -n "$HASH" ] || exit 1; echo "$HASH  $1"');
    exe(path.join(bin, "busybox"), "exit 1");
    var script = [
      'PT_RUN="' + runDir + '"', 'PT_PID="' + runDir + '/watcher.pid"', 'PT_SINK_TRY="' + marker + '"',
      "w25_pt_wanted() { true; }", 'w25_log() { echo "$*" >> "' + log + '"; }',
      // Native ES is the exact tested C2 build's: a forced sink must never reach it.
      "w25_native_es() { true; }", "w25_pt_watch() { :; }",
      initFn("w25_pt_sink_verified"), initFn("w25_pt_start"), "w25_pt_start"
    ].join("\n");
    function start(hash) {
      fs.rmSync(log, {force: true});
      var r = sh(script, {PATH: bin + ":" + process.env.PATH, HASH: hash});
      assert.strictEqual(r.status, 0, r.stderr);
      return [fs.existsSync(path.join(runDir, "sink-ok")), fs.existsSync(path.join(runDir, "native-es")),
        fs.existsSync(log) ? fs.readFileSync(log, "utf8") : ""];
    }
    var untested = "a".repeat(64), tested = "90dba3ef32704ce4096bf1e6045d2879d0c2192d507bc04d1e8e98437f420a43";
    var r = start(untested);
    assert.deepStrictEqual(r.slice(0, 2), [false, false]);
    assert.match(r[2], /HD refused: untested LG sink build/);
    write(marker, "");
    r = start(untested);
    assert.deepStrictEqual(r.slice(0, 2), [true, false], "the user's Try anyway");
    assert.match(r[2], /HD tried anyway: untested LG sink build \(a{64}\)/);
    assert.deepStrictEqual(start("").slice(0, 2), [false, false], "no sink to hash: nothing to try");
    assert.deepStrictEqual(start(tested).slice(0, 2), [true, true], "a tested sink is unchanged");
    fs.unlinkSync(marker);
    assert.deepStrictEqual(start(untested).slice(0, 2), [false, false], "marker gone: refused again");
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
  // Only the sink list reads it: the kernel module's refusal, the stand-down and the gate do not.
  var body = service.w25InitScriptBody();
  assert.strictEqual(body.split("$PT_SINK_TRY").length - 1, 1, "read in one place");
  assert.ok(initFn("w25_pt_start").includes('[ -f "$PT_SINK_TRY" ]'));
  assert.ok(body.includes("PT_SINK_TRY=$W25_HOME/dts25/try-untested-sink\n"));
  assert.strictEqual(fs.readFileSync(path.join(ROOT, "webos25/restore/init_dts25.sh"), "utf8").split("$PT_SINK_TRY").length - 1, 1);
});

test("DTS-HD's second press writes the sink marker before the watcher starts; DTS-HD off removes it", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-sink-try-steps-"));
  var marker = path.join(dir, "try-untested-sink");
  try {
    var bin = path.join(dir, "bin"), calls = path.join(dir, "calls");
    exe(path.join(bin, "setsid"), '[ -f "' + marker + '" ] && echo "start with marker" >> "' + calls + '" || echo start >> "' + calls + '"\n' +
      'echo "1 external_arc passThrough" > "' + dir + '/sound-output"');
    exe(path.join(bin, "sh"), 'echo "${W25_PT:-other}" >> "' + calls + '"');
    exe(path.join(bin, "base64"), "cat");
    exe(path.join(bin, "uname"), "echo 5.4.268-329.ptl4tv.5");
    exe(path.join(dir, "lgroute-control"), "exit 0");
    write(path.join(dir, "hdmi/earc-route-load.sh"), "");
    write(path.join(dir, "sound-output"), "1 external_arc passThrough\n");
    var steps = function (on, hd, trySink) {
      var r = spawnSync("/bin/sh", ["-c", service.w25PassthroughSteps(on, hd, false, trySink)
        .split("$W25_HOME/dts25").join(dir).split("/run/dts25").join(dir)],
        {encoding: "utf8", env: Object.assign({}, process.env, {PATH: bin + ":" + process.env.PATH})});
      assert.match(r.stdout, /^OK$/m, r.stdout + r.stderr);
      var l = fs.readFileSync(calls, "utf8").trim().split("\n");
      fs.rmSync(calls);
      return l;
    };
    assert.deepStrictEqual(steps(true, true, true), ["other", "stop", "start with marker"], "the watcher starts with it");
    assert.ok(fs.existsSync(path.join(dir, "passthrough-hd")) && fs.existsSync(marker));
    steps(true, undefined);
    assert.ok(fs.existsSync(marker), "passthrough alone leaves DTS-HD's choice alone");
    steps(true, false);
    assert.ok(!fs.existsSync(marker), "DTS-HD off");
    steps(true, true, true);
    steps(false, false);
    assert.ok(!fs.existsSync(marker), "Off");
    steps(true, true, true);
    assert.deepStrictEqual(steps(true, true), ["other", "stop", "start"], "a press without Try anyway drops an old one");
    assert.ok(!fs.existsSync(marker));
  } finally {
    fs.rmSync(dir, {recursive: true, force: true});
  }
});

/* #75: dtsdec sends plain DTS on webOS 26 only while this marker exists. */
test("only DTS's second press on webOS 26 writes the plain DTS marker, any other choice drops it", async function () {
  var ran = [];
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: "webos25-armel-gst124", probes: {}}); },
    rootExec: function (cmd) { ran.push(cmd); return Promise.resolve({stdout: "OK\n", stderr: ""}); },
    logActionResult: function () {}
  });
  var call = function (payload) { return new Promise(function (resolve) { m.handlers.setPassthrough({payload: payload, respond: resolve}); }); };
  await call({enabled: true, hd: false, tryPlainDts: true});
  await call({enabled: true, hd: false});
  await call({enabled: true, hd: true});
  await call({enabled: false, hd: false, tryPlainDts: true});
  var write = ': > "$W25_HOME/dts25/try-plain-dts"', drop = 'rm -f "$W25_HOME/dts25/try-plain-dts"';
  assert.deepStrictEqual(ran.map(function (c) { return [c.includes(write), c.includes(drop)]; }),
    [[true, false], [false, true], [false, true], [false, true]]);
  assert.ok(ran[0].indexOf(write) < ran[0].indexOf(': > "$FLAG"'), "before passthrough turns on");
  // The file the decoder reads.
  assert.ok(fs.readFileSync(path.join(ROOT, "webos25/restore/src/gstdtsdec.c"), "utf8")
    .includes('#define DTS_TRY_PLAIN_MARKER "/run/dts25/home/dts25/try-plain-dts"'));
});

test("setPassthrough passes the sink opt-in to the steps, and status reports it in effect", async function () {
  var ran = [];
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: "webos25-armel-gst124", probes: {}}); },
    rootExec: function (cmd) { ran.push(cmd); return Promise.resolve({stdout: "OK\n", stderr: ""}); },
    logActionResult: function () {}
  });
  var call = function (payload) { return new Promise(function (resolve) { m.handlers.setPassthrough({payload: payload, respond: resolve}); }); };
  await call({enabled: true, hd: true, tryUntestedSink: true});
  await call({enabled: true, hd: true});
  assert.ok(ran[0].includes(': > "$W25_HOME/dts25/try-untested-sink"'));
  assert.ok(!ran[1].includes(': > "$W25_HOME/dts25/try-untested-sink"'));
  assert.ok(ran[1].includes('rm -f "$W25_HOME/dts25/try-untested-sink"'));
});
