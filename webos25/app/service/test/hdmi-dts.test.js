"use strict";

/* Basic DTS from HDMI devices, for a receiver on optical or normal ARC. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var spawnSync = require("node:child_process").spawnSync;
var {loadService, service, sh, write, initFn} = require("./helpers");

function oneLine(name) {
  var l = service.w25InitScriptBody().split("\n").filter(function (x) { return x.indexOf(name + "() { ") === 0; });
  assert.strictEqual(l.length, 1, name);
  return l[0];
}

function tv(t) {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-hdmi-"));
  t.after(function () { fs.rmSync(dir, {recursive: true, force: true}); });
  function file(name) { return path.join(dir, name); }
  var env = ["set -u", "HDMI_DTS_FLAG=" + file("hdmi-dts"), "HDMI_DTS_LIST=" + file("list"), "EARC_OPTICAL=" + file("optical"),
    "HDMI_DTS_PENDING=" + file("pending"), "HDMI_DTS_HELD=" + file("held"), "HDMI_PORTS=" + file("ports"),
    "PT_OUT=" + file("out"), "RX_NODTS=" + file("rx-no-dts"), "APPDTS_FLAG=" + file("appdts"),
    // Records each call with what the module and the list said at that moment.
    'script() { echo "$4 list=$([ -e ' + file("list") + ' ] && echo 1 || echo 0) optical=$(cat ' + file("optical") + ' 2>/dev/null)" >> ' + file("calls") + "; }",
    "w25_log() { :; }", oneLine("w25_luna"), initFn("w25_hdmi_picture"), initFn("w25_hdmi_number"),
    initFn("w25_hdmi_refresh"), initFn("w25_hdmi_pending"), initFn("w25_hdmi_dts_set"), initFn("w25_hdmi_dts_sync")].join("\n");
  return {
    file: file, env: env,
    // The state after an output change and two 5 s looks, or after the given calls only.
    sync: function (out, cmd) {
      if (out) write(file("out"), "123 " + out + "\n"); else fs.rmSync(file("out"), {force: true});
      var r = sh(env + "\n" + (cmd || "w25_hdmi_dts_sync; w25_hdmi_dts_sync look; w25_hdmi_dts_sync look"));
      assert.strictEqual(r.status, 0, r.stderr);
      assert.strictEqual(r.stderr, "");
      var optical = fs.existsSync(file("optical")) ? fs.readFileSync(file("optical"), "utf8").trim() : "-";
      return (fs.existsSync(file("list")) ? "listed" : "stock") + " " + optical;
    },
    calls: function () {
      var c = fs.existsSync(file("calls")) ? fs.readFileSync(file("calls"), "utf8").split("\n").filter(Boolean) : [];
      fs.rmSync(file("calls"), {force: true});
      return c;
    }
  };
}

test("HDMI devices are offered DTS only for optical alone or HDMI ARC on Pass Through, also with WOW Orchestra", function (t) {
  var tvs = tv(t);
  write(tvs.file("optical"), "0\n");
  assert.strictEqual(tvs.sync("external_optical passThrough"), "stock 0", "the switch is off");
  write(tvs.file("hdmi-dts"), "");
  assert.strictEqual(tvs.sync("external_optical passThrough"), "listed 1");
  // The TV's speakers play with these two, and the module sees the same optical mask.
  assert.strictEqual(tvs.sync("tv_external_speaker passThrough"), "stock 0");
  assert.strictEqual(tvs.sync("tv_speaker passThrough"), "stock 0");
  assert.strictEqual(tvs.sync("external_optical auto"), "stock 0");
  assert.strictEqual(tvs.sync("external_arc passThrough"), "listed 0", "ARC needs no optical rule");
  assert.strictEqual(tvs.sync("external_arc pcm"), "stock 0");
  // The TV's speakers and a soundbar together (WOW Orchestra, #134).
  assert.strictEqual(tvs.sync("tv_speaker_external_arc passThrough"), "listed 0");
  assert.strictEqual(tvs.sync("tv_speaker_external_arc auto"), "stock 0");
  tvs.sync("external_optical passThrough");
  assert.strictEqual(tvs.sync(""), "stock 0", "the watcher or its subscription is gone");
  // A receiver that lists no DTS would play it as hiss.
  write(tvs.file("rx-no-dts"), "");
  assert.strictEqual(tvs.sync("external_arc passThrough"), "stock 0");
  assert.strictEqual(tvs.sync("tv_speaker_external_arc passThrough"), "stock 0");
});

test("without the module, or with an older one, HDMI devices keep LG's list", function (t) {
  var tvs = tv(t);
  write(tvs.file("hdmi-dts"), "");
  assert.strictEqual(tvs.sync("external_optical passThrough"), "stock -");
  assert.strictEqual(tvs.sync("external_arc passThrough"), "stock -");
  assert.deepStrictEqual(tvs.calls(), []);
  // The module loads after the watcher's first look, and can go away again.
  write(tvs.file("optical"), "0\n");
  assert.strictEqual(tvs.sync("external_optical passThrough"), "listed 1");
  fs.unlinkSync(tvs.file("optical"));
  assert.strictEqual(tvs.sync("external_optical passThrough"), "stock -");
});

test("LG rebuilds each input's list once per change, after the module is set", function (t) {
  var tvs = tv(t);
  write(tvs.file("hdmi-dts"), "");
  write(tvs.file("optical"), "0\n");
  tvs.sync("external_optical passThrough");
  var calls = tvs.calls();
  assert.deepStrictEqual(calls, [1, 2, 3, 4].map(function (n) {
    return "luna-send -n 1 luna://com.webos.service.eim/updateEdid '{\"id\":\"HDMI_" + n + "\",\"values\":\"{\\\"hpd_reset\\\":true}\"}' list=1 optical=1";
  }));
  calls.forEach(function (c) { JSON.parse(JSON.parse(c.replace(/^[^']*'|'[^']*$/g, "")).values); });
  tvs.sync("external_optical passThrough");
  assert.deepStrictEqual(tvs.calls(), [], "nothing changed");
  tvs.sync("tv_speaker auto");
  assert.strictEqual(tvs.calls().filter(function (c) { return / list=0 optical=0$/.test(c); }).length, 4);
});

test("a short drop of the sound output doesn't reconnect the HDMI devices", function (t) {
  var tvs = tv(t), change = "w25_hdmi_dts_sync", look = "w25_hdmi_dts_sync look";
  write(tvs.file("hdmi-dts"), "");
  assert.strictEqual(tvs.sync("external_arc passThrough", look), "stock -", "the module isn't loaded yet");
  write(tvs.file("optical"), "0\n");
  assert.strictEqual(tvs.sync("external_arc passThrough", look), "listed 0", "the first look applies at once");
  tvs.calls();
  // eARC drops to the TV's speakers and comes back 1.5 s later, also when a look falls in between.
  assert.strictEqual(tvs.sync("tv_speaker passThrough", change), "listed 0");
  assert.strictEqual(tvs.sync("external_arc passThrough", change), "listed 0");
  assert.strictEqual(tvs.sync("tv_speaker passThrough", change + "; " + look), "listed 0");
  assert.strictEqual(tvs.sync("external_arc passThrough", change), "listed 0");
  assert.strictEqual(tvs.sync("tv_speaker passThrough", change + "; " + look), "listed 0", "a second drop starts over");
  assert.strictEqual(tvs.sync("external_arc passThrough", change + "; " + look), "listed 0");
  assert.deepStrictEqual(tvs.calls(), []);
  assert.strictEqual(tvs.sync("tv_speaker passThrough", change + "; " + look + "; " + look), "stock 0", "it stays on the speakers");
  assert.strictEqual(tvs.calls().length, 4);
  // What may go to optical doesn't wait: the TV's speakers would play it.
  tvs.sync("external_optical passThrough");
  assert.strictEqual(tvs.sync("tv_external_speaker passThrough", change), "listed 0");
  assert.strictEqual(sh(tvs.env + "\nw25_hdmi_dts_set 0 0 now").status, 0);
  assert.strictEqual(tvs.sync("external_arc passThrough", change), "listed 0", "off and on again starts fresh");
});

/* One HDMI port as a C5 (33.31.68) shows it. */
function port(tvs, p, hdmi, clk, stable) {
  var dir = path.join(tvs.file("ports"), "port" + p);
  fs.mkdirSync(dir, {recursive: true});
  write(path.join(dir, "status"), "\t[3]  Pixel Clk[00594000]  / Real Vreq[60]\n[RAW Sync Info]\n" +
    "\t[7]  TMDS Clk[" + clk + "] / Pixel Clk[" + clk + "]\n[Stable Sync Info]\n\t[13] TMDS Clk[0000594000] / Pixel Clk[0000594000]\n" +
    "\t[39] is5Vconnected[" + (clk ? 1 : 0) + "], isHPD[1], isHDCP22[1]\n\t[45] Stable Time Updated[" + stable + "] / RestartHPDStamp[18192932] / UI HdrOverride[0]\n");
  write(path.join(dir, "edid_file_rw"), "0x00 0xFF 0xE3 0x05 0xC0 0x00 0x6D 0x03 0x0C 0x00 0x" + hdmi + "0 0x00 0xB8 0x3C\n0x20 0x00\n");
}

test("a device gets the new list only once its picture is steady", function (t) {
  var tvs = tv(t);
  function told(cmd) {
    if (cmd) { var r = sh(tvs.env + "\n" + cmd); assert.strictEqual(r.status, 0, r.stderr); assert.strictEqual(r.stderr, ""); }
    return tvs.calls().map(function (c) { return +/HDMI_(\d)/.exec(c)[1]; });
  }
  write(tvs.file("hdmi-dts"), "");
  write(tvs.file("optical"), "0\n");
  port(tvs, 0, 4, "0000594000", 100);
  port(tvs, 1, 3, "", 0);
  tvs.sync("external_optical passThrough");
  assert.deepStrictEqual(told(), [1, 2, 3], "no device there, so nothing to wait for");
  assert.deepStrictEqual(told("w25_hdmi_pending"), [], "first look");
  port(tvs, 0, 4, "0000594040", 100);
  assert.deepStrictEqual(told("w25_hdmi_pending"), [4], "the measured clock wobbles");
  assert.deepStrictEqual(told("w25_hdmi_pending"), [], "once");

  port(tvs, 0, 4, "0000000000", 100);
  tvs.sync("external_optical auto");
  assert.deepStrictEqual(told(), [1, 2, 3]);
  assert.deepStrictEqual(told("w25_hdmi_pending; w25_hdmi_pending; w25_hdmi_pending"), [], "asleep");
  port(tvs, 0, 4, "0000148500", 100);
  assert.deepStrictEqual(told("w25_hdmi_pending"), [], "waking");
  port(tvs, 0, 4, "0000594000", 200);
  assert.deepStrictEqual(told("w25_hdmi_pending"), [], "the picture changed");
  assert.deepStrictEqual(told("w25_hdmi_pending"), [4]);

  port(tvs, 0, 4, "0000000000", 200);
  tvs.sync("external_optical passThrough");
  told();
  port(tvs, 0, 4, "", 0);
  assert.deepStrictEqual(told("w25_hdmi_pending"), [4], "unplugged: it reads the list when it is plugged in");
});

test("a stopping watcher leaves no input waiting", function (t) {
  var tvs = tv(t);
  function numbers() { return tvs.calls().map(function (c) { return +/HDMI_(\d)/.exec(c)[1]; }); }
  write(tvs.file("hdmi-dts"), "");
  write(tvs.file("optical"), "0\n");
  port(tvs, 0, 4, "0000594000", 100);
  tvs.sync("external_optical passThrough");
  // PT_OUT goes first, so the watcher itself can still take the list away.
  tvs.sync("");
  assert.deepStrictEqual(numbers(), [1, 2, 3, 1, 2, 3]);
  assert.strictEqual(sh(tvs.env + "\nw25_hdmi_dts_set 0 0 now").status, 0);
  assert.deepStrictEqual(numbers(), [1, 2, 3, 4]);
  assert.strictEqual(sh(tvs.env + "\nw25_hdmi_dts_set 0 0 now").status, 0);
  assert.deepStrictEqual(numbers(), [], "passthrough's own switch makes no calls without the option");
  assert.match(initFn("w25_pt_stop"), /w25_hdmi_dts_set 0 0 now\n/);
  assert.match(service.w25InitScriptBody(), /rm -f "\$HDMI_DTS_FLAG"\n      w25_hdmi_dts_set 0 0 now\n/);
});

test("the watcher looks on an output change and every 5 s", function () {
  var watch = initFn("w25_pt_watch");
  assert.ok(watch.indexOf('mv -f "$PT_OUT.tmp" "$PT_OUT"') < watch.indexOf("w25_hdmi_dts_sync"));
  assert.match(initFn("w25_pt_reread_loop"), /w25_pt_reread "\$1"\n    w25_hdmi_dts_sync look\n    w25_hdmi_pending\n/);
  var body = service.w25InitScriptBody();
  assert.match(body, /if \[ -f "\$HDMI_DTS_FLAG" \]; then \( w25_wait_boot; w25_hdmi_hook_on \)/, "boot puts the hook in");
});

test("the HDMI hook stays in eim while either switch needs it, and eim restarts for a replaced one", function (t) {
  var tvs = tv(t), log = tvs.file("log"), envFile = tvs.file("eim.env"), hook = tvs.file("libedidaudio.so");
  write(hook, "");
  write(tvs.file("home/dts25/keep"), "");
  write(envFile, "LD_PRELOAD=" + hook + "\n");
  function run(cmd, stale) {
    fs.rmSync(log, {force: true});
    var r = sh([tvs.env, "EIM_ENV=" + envFile, "EIM_UNIT=" + tvs.file("none"), "MYEDID=" + hook, "EDID_STATE=" + tvs.file("state"),
      "w25_eim_hooked() { true; }", "w25_eim_stale() { " + (stale ? "true" : "false") + "; }", "sleep() { :; }",
      'systemctl() { echo "$*" >> ' + log + "; echo remap > " + tvs.file("state") + "; }",
      "W25_HOME=" + tvs.file("home"), initFn("w25_env_on"), initFn("w25_env_ours"), initFn("w25_eim_env"),
      initFn("w25_eim_restart"), initFn("w25_hdmi_hook_on"), initFn("w25_hdmi_hook_off"), cmd].join("\n"));
    assert.strictEqual(r.status, 0, r.stderr);
    return fs.existsSync(log) ? fs.readFileSync(log, "utf8").trim() : "";
  }
  write(tvs.file("hdmi-dts"), "");
  assert.strictEqual(run("w25_hdmi_hook_off"), "", "DTS tracks off, HDMI DTS still on");
  assert.ok(fs.existsSync(envFile));
  write(tvs.file("state"), "remap\n");
  assert.strictEqual(run("w25_hdmi_hook_on"), "");
  assert.strictEqual(run("w25_hdmi_hook_on", true), "restart eim", "an update replaced the library");
  fs.unlinkSync(tvs.file("hdmi-dts"));
  assert.strictEqual(run("w25_hdmi_hook_off"), "restart eim");
  assert.strictEqual(fs.existsSync(envFile), false);
});

/* eim starts without the eARC receiver's list and is on the bus a moment later. LG's HDMI
 * service keeps what it gave each input and doesn't send it again by itself. The hook code is
 * taken as one piece, so this also runs on a script that restarts eim directly. */
test("an eim restart leaves the HDMI inputs with the eARC receiver's own list", function (t) {
  var body = service.w25InitScriptBody();
  var code = body.slice(body.indexOf("w25_env_on() {"), body.indexOf("# Appended to the"));
  // $1: what LG's service last gave, $2: the calls eim misses after the restart.
  function restart(data, missed, cmd) {
    var tvs = tv(t), hook = tvs.file("libedidaudio.so"), eim = tvs.file("eim"), calls = tvs.file("calls");
    write(hook, "");
    write(tvs.file("home/dts25/keep"), "");
    write(tvs.file("eim.env"), "LD_PRELOAD=" + hook + "\n");
    write(tvs.file("lists"), data ? JSON.stringify({deviceInfo: [{dynamicEdid: true, SADs: "3d1ec0", inputPort: 1}], data: data, returnValue: true}) + "\r\n" : "");
    write(eim, "old\n");
    var r = sh([tvs.env, "EIM_ENV=" + tvs.file("eim.env"), "EIM_UNIT=" + tvs.file("none"), "MYEDID=" + hook, "EDID_STATE=" + tvs.file("state"),
      "W25_HOME=" + tvs.file("home"), code,
      "w25_eim_hooked() { " + (cmd === "w25_hdmi_hook_off" ? "true" : "false") + "; }", "w25_eim_stale() { false; }",
      "sleep() { echo sleep >> " + calls + "; }",
      "systemctl() { echo \"$*\" >> " + calls + "; : > " + eim + "; echo " + missed + " > " + tvs.file("missed") + "; echo remap > " + tvs.file("state") + "; }",
      "script() {",
      "  case $4 in",
      "    *extinputs.hdmi/getProperties*) cat " + tvs.file("lists") + " ;;",
      "    *eim/updateEdid*)",
      "      n=$(cat " + tvs.file("missed") + ")",
      "      if [ \"$n\" -gt 0 ]; then echo $((n - 1)) > " + tvs.file("missed") + "; printf '{\"returnValue\":false,\"errorText\":\"com.webos.service.eim is not running.\"}\\r\\n'",
      "      else printf '%s\\n' \"$4\" >> " + eim + "; printf '{\"returnValue\":true}\\r\\n'; fi ;;",
      "  esac",
      "}", cmd].join("\n"));
    assert.strictEqual(r.status, 0, r.stderr);
    assert.strictEqual(r.stderr, "");
    var lists = {};
    fs.readFileSync(eim, "utf8").split("\n").filter(Boolean).forEach(function (c) {
      var m = JSON.parse(c.replace(/^[^']*'|'[^']*$/g, ""));
      lists[m.id] = JSON.parse(m.values);
    });
    var log = fs.readFileSync(calls, "utf8").split("\n").filter(Boolean);
    return {lists: lists, restarts: log.filter(function (c) { return c === "restart eim"; }).length, waits: log.filter(function (c) { return c === "sleep"; }).length};
  }
  function input(n, type, sads, sadb) { return {inputType: "hdmi", inputPort: n, sads: sads, sadb: sadb, ctrlType: type}; }
  function given(sads, sadb) {
    return {hpd_reset: true, is_earc: true, earc_audio: sads, earc_speaker_allocation: sadb, is_earc_speaker_allocation: sadb !== ""};
  }
  // The order of the keys isn't fixed, and an input can have another list than the rest.
  var receiver = [input(1, 2, "351748095707", "4f0000"), {ctrlType: 2, sadb: "", sads: "095707", inputPort: 3, inputType: "hdmi"}, input(4, 0, "", "")];
  ["w25_hdmi_hook_on", "w25_hdmi_hook_off"].forEach(function (cmd) {
    var r = restart(receiver, 3, cmd);
    assert.deepStrictEqual(r, {lists: {HDMI_1: given("351748095707", "4f0000"), HDMI_3: given("095707", "")}, restarts: 1, waits: 3}, cmd);
    // Without an eARC receiver, or without an answer, nothing is sent and nothing waits.
    [[input(1, 0, "", ""), input(2, 1, "", "")], [], null].forEach(function (data) {
      assert.deepStrictEqual(restart(data, 3, cmd), {lists: {}, restarts: 1, waits: 0}, cmd + " " + JSON.stringify(data));
    });
    r = restart(receiver, 1000, cmd);
    assert.deepStrictEqual(r, {lists: {}, restarts: 1, waits: 20}, "an eim that never comes back holds nothing up");
  });
});

test("the switch checks what it needs, fits a luna message, and leaves nothing behind", function () {
  var on = service.w25HdmiDtsSteps(true), off = service.w25HdmiDtsSteps(false);
  [on, off, service.w25HdmiDtsSteps(true, true)].forEach(function (s) {
    var r = spawnSync("sh", ["-n"], {input: s, encoding: "utf8"});
    assert.strictEqual(r.status, 0, r.stderr);
    assert.ok(Buffer.byteLength(JSON.stringify({command: s})) < 110 * 1024);
  });
  var flag = on.indexOf(': > "$W25_HOME/dts25/hdmi-dts"');
  assert.ok(on.indexOf("Turn on Send DTS to a receiver first") < flag && on.indexOf("R=$(w25_kmod_refusal)") < flag);
  assert.ok(on.indexOf("W25_PT=stop") < flag && flag < on.indexOf("W25_HDMI_DTS=on") && on.indexOf("W25_HDMI_DTS=on") < on.lastIndexOf("W25_PT=start"));
  assert.match(off, /W25_HDMI_DTS=off/);
  assert.match(service.w25PassthroughSteps(false), /hdmi-dts" \] \|\| W25_HDMI_DTS=off/, "passthrough off takes it along");
  var disable = service.w25Disable();
  assert.ok(disable.indexOf('rm -f "$W25_HOME/dts25/hdmi-dts"') < disable.indexOf("$(W25_APPDTS=off"));
  assert.ok(disable.indexOf('rm -f "$W25_HOME/dts25/hdmi-dts"') > 0);
  var uninstall = fs.readFileSync(path.join(__dirname, "../../../restore/uninstall.sh"), "utf8");
  assert.ok(uninstall.indexOf('rm -f "$DTS_DEST/hdmi-dts"') > 0 && uninstall.indexOf('rm -f "$DTS_DEST/hdmi-dts"') < uninstall.indexOf("$(W25_APPDTS=off"));
  assert.match(initFn("w25_self_heal"), /rm -f "\$HDMI_DTS_FLAG"/);
});

test("a TV whose own list has DTS is refused before the hook goes in", function (t) {
  var tvs = tv(t), body = service.w25InitScriptBody();
  var mode = body.slice(body.indexOf('if [ -n "${W25_HDMI_DTS:-}" ]; then'), body.indexOf('if [ "${W25_KMOD:-}" = run ]; then'));
  function on(edidType) {
    write(tvs.file("lls"), '{"edidType":"' + edidType + '"}');
    var r = sh([tvs.env, "LLS=" + tvs.file("lls"), oneLine("w25_edid_stock"), "w25_hdmi_hook_on() { echo hook; }", "W25_HDMI_DTS=on", mode].join("\n"));
    assert.strictEqual(r.status, 0, r.stderr);
    return r.stdout.trim();
  }
  assert.strictEqual(on("TrueHD"), "hook");
  assert.strictEqual(on("ac3"), "hook");
  assert.match(on("TrueHD+dts"), /^ERROR=This TV already tells HDMI devices/);
  assert.match(on("ac3+dts"), /^ERROR=This TV already tells HDMI devices/);
});

var w25 = "webos25-armel-gst124";
function call(profile, stdout, method, payload, probes) {
  var script;
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: profile, probes: probes || {}}); },
    rootExec: function (cmd) { script = cmd; return Promise.resolve({stdout: stdout, stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) {
    m.handlers[method]({payload: payload || {}, respond: function (r) { r.script = script; resolve(r); }});
  });
}

test("setHdmiDts says whether HDMI devices are offered DTS yet, and why it was refused", async function () {
  function set(stdout, payload) { return call(w25, stdout, "setHdmiDts", payload || {enabled: true}); }
  var r = await set("HDMI_DTS=1\nHDMI_DTS_LISTED=1\nPT_OUT=external_optical passThrough\n");
  assert.deepStrictEqual([r.returnValue, r.enabled, r.listed], [true, true, true]);
  assert.match(r.summary, /^DTS from HDMI devices on\. .*about 10 seconds after its picture appears/);
  assert.doesNotMatch(r.script, /: > "\$KMOD_DIR\/try-unverified"/);
  r = await set("HDMI_DTS=1\nHDMI_DTS_LISTED=0\n", {enabled: true, tryUnverified: true});
  assert.match(r.summary, /It starts once the sound goes to a receiver on ARC/);
  assert.match(r.script, /: > "\$KMOD_DIR\/try-unverified"/);
  assert.match((await set("HDMI_DTS=0\nHDMI_DTS_LISTED=0\n", {enabled: false})).summary, /^DTS from HDMI devices off\. .*unplug/);
  assert.strictEqual((await set("HDMI_DTS=0\n")).returnValue, false, "an unwritten marker is not success");
  assert.match((await set("KMOD_REFUSED=kernel\nKMOD_KERNEL=9.9\n")).errorText, /does not fit this TV's kernel \(9\.9\)/);
  assert.strictEqual((await set("ERROR=No.\n")).errorText, "No.");
  assert.strictEqual((await call("webos6-armel-gst116", "HDMI_DTS=1\n", "setHdmiDts", {enabled: true})).returnValue, false);
});

test("status offers the switch only where the factory list has no DTS", async function () {
  async function status(kv, probes) { return call(w25, kv, "status", {}, probes); }
  var s = await status("EDID_STOCK=TrueHD\nHDMI_DTS=1\nHDMI_DTS_LISTED=1\n", {KMOD_REFUSAL: "crashed"});
  assert.deepStrictEqual([s.hdmiDtsAvailable, s.hdmiDtsRequested, s.hdmiDtsListed, s.kmodCrashed], [true, true, true, true]);
  s = await status("EDID_STOCK=ac3+dts\nHDMI_DTS=0\nHDMI_DTS_LISTED=\n");
  assert.deepStrictEqual([s.hdmiDtsAvailable, s.hdmiDtsRequested, s.hdmiDtsListed, s.kmodCrashed], [false, false, false, false]);
  assert.strictEqual((await status("EDID_STOCK=\n")).hdmiDtsAvailable, false, "an unread list");
  var probe = service.w25StatusProbe();
  assert.match(probe, /^w25_edid_stock\(\) /m);
  assert.match(probe, /^LLS=\/tmp\/var\/run\/tvconfig/m);
  assert.strictEqual(spawnSync("sh", ["-n"], {input: probe, encoding: "utf8"}).status, 0);
});

test("stopping the watcher ends its followers and their luna-send, and nothing else", {skip: process.platform !== "linux" && "needs /proc"}, function (t) {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-pt-stop-"));
  t.after(function () { fs.rmSync(dir, {recursive: true, force: true}); });
  var r = sh([initFn("w25_pt_stop").split("/run/dts25").join(dir), "w25_hdmi_dts_set() { :; }",
    "sleep 61 & OTHER=$!",
    "sh -c 'echo $$ > " + dir + "/watcher.pid; (sleep 62 & echo $! > " + dir + "/grand; wait) & echo $! > " + dir + "/child; wait' &",
    "WATCHER=$!", "i=0; while [ ! -s " + dir + "/grand ] || [ ! -s " + dir + "/child ]; do sleep 0.1; done",
    "GRAND=$(cat " + dir + "/grand); CHILD=$(cat " + dir + "/child)",
    "w25_pt_stop || echo failed", "wait $WATCHER 2>/dev/null",
    "for p in $GRAND $CHILD $WATCHER; do [ ! -d /proc/$p ] || [ \"$(cut -d' ' -f3 /proc/$p/stat)\" = Z ] || echo alive; done",
    "kill $OTHER && echo other"].join("\n"));
  assert.strictEqual(r.stdout, "other\n", r.stderr);
});

test("the app's on and off commands run through under set -u, on a stand-in TV", function (t) {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-hdmi-run-"));
  t.after(function () { fs.rmSync(dir, {recursive: true, force: true}); });
  var dest = path.join(dir, "dts25"), run = path.join(dir, "run"), log = path.join(dir, "log");
  fs.mkdirSync(path.join(dest, "hdmi"), {recursive: true});
  fs.mkdirSync(run);
  write(path.join(dest, "passthrough"), "");
  // The boot script stands in for itself: it logs its mode and does what the real one does with the markers.
  var stub = path.join(dir, "init.stub");
  write(stub, 'echo "PT=${W25_PT:-} HDMI=${W25_HDMI_DTS:-}" >> ' + log + "\n" +
    'if [ "${W25_HDMI_DTS:-}" = off ]; then rm -f ' + dest + "/hdmi-dts " + run + "/hdmi-dts-core; fi\n" +
    'if [ "${W25_HDMI_DTS:-}" = on ] && [ -f ' + dir + "/refuse ]; then echo ERROR=No.; fi\n" +
    'if [ "${W25_PT:-}" = start ]; then echo "1 external_optical passThrough" > ' + run + "/sound-output; " +
    "[ ! -f " + dest + "/hdmi-dts ] || echo listed > " + run + "/hdmi-dts-core; fi\nexit 0\n");
  function steps(on) {
    fs.rmSync(log, {force: true});
    fs.rmSync(log + ".waits", {force: true});
    fs.rmSync(path.join(run, "hdmi-dts-core"), {force: true});
    var s = service.w25HdmiDtsSteps(on).split("$W25_HOME/dts25").join(dest).split("/run/dts25").join(run)
      .replace(/base64 -d <<'B64EOF' \| gzip -dc > (\S+)\n[\s\S]*?\nB64EOF/, "cp " + stub + " $1")
      .replace(/R=\$\(w25_kmod_refusal\)/, "R=");
    var r = sh("sleep() { echo . >> " + log + ".waits; }; setsid() { \"$@\"; }\n" + s);
    assert.strictEqual(r.stderr, "");
    return {status: r.status, out: r.stdout, log: fs.readFileSync(log, "utf8").trim().split("\n"),
      waits: fs.existsSync(log + ".waits") ? fs.readFileSync(log + ".waits", "utf8").length / 2 : 0};
  }
  var r = steps(true);
  assert.strictEqual(r.status, 0);
  assert.strictEqual(r.out, "HDMI_DTS=1\nHDMI_DTS_LISTED=1\nPT_OUT=external_optical passThrough\n");
  assert.deepStrictEqual(r.log, ["PT=stop HDMI=", "PT= HDMI=on", "PT=start HDMI="]);
  // On the TV speakers nothing gets listed, so there is nothing to wait for.
  var stubText = fs.readFileSync(stub, "utf8");
  write(stub, stubText.replace("external_optical passThrough", "tv_speaker auto").replace("echo listed", ": echo listed"));
  r = steps(true);
  assert.strictEqual(r.out, "HDMI_DTS=1\nHDMI_DTS_LISTED=0\nPT_OUT=tv_speaker auto\n");
  assert.ok(r.waits <= 1, "no wait for a list on the TV speakers: " + r.waits);
  // With WOW Orchestra the list comes, so the switch waits for it.
  write(stub, stubText.replace("external_optical passThrough", "tv_speaker_external_arc passThrough").replace("echo listed", ": echo listed"));
  r = steps(true);
  assert.ok(r.waits >= 15, "waits for the list with WOW Orchestra: " + r.waits);
  write(stub, stubText);
  r = steps(false);
  assert.strictEqual(r.status, 0);
  assert.strictEqual(r.out, "HDMI_DTS=0\nHDMI_DTS_LISTED=\nPT_OUT=external_optical passThrough\n");
  assert.deepStrictEqual(r.log, ["PT=stop HDMI=", "PT= HDMI=off", "PT=start HDMI="]);
  write(path.join(dir, "refuse"), "");
  r = steps(true);
  assert.strictEqual(r.status, 1);
  assert.match(r.out, /^ERROR=No\.$/m);
  assert.strictEqual(fs.existsSync(path.join(dest, "hdmi-dts")), false);
  assert.strictEqual(r.log[r.log.length - 1], "PT=start HDMI=", "passthrough is running again");
});
