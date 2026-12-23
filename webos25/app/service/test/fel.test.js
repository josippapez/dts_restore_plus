"use strict";
/* Full Dolby Vision (FEL): an off-by-default plugin of its own, registered only while wanted. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {ROOT, service, loadService, sh, write, ok, initFn} = require("./helpers");

var boot = service.w25InitScriptBody();
var publish = /^REG_RESTORE=\n[\s\S]+$/m.exec(boot)[0];
var core = "dtsdec avdec_truehd adecswitch qtdemux tsdemux matroskademux".split(" ");

function fixture(t) {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-fel-"));
  t.after(function () { fs.rmSync(dir, {recursive: true, force: true}); });
  return dir;
}

/* The boot script from the FEL block to the registry commit, with a stubbed GStreamer. */
function bootRun(t, over) {
  var dir = fixture(t);
  var env = Object.assign({
    EVENTS: path.join(dir, "events"), LOG: path.join(dir, "log"), REG: path.join(dir, "live"),
    REG_TMP: path.join(dir, "candidate"), P7_DV: path.join(dir, "run/p7-dv"),
    LGPARSE: "/lg/parse.so", LGPSD: "/lg/psd.so", LXVDEC: path.join(dir, "libgstlxvideodec.so"),
    MYFEL: path.join(dir, "demux25/libgstdovifel.so"), FEL_DIR: path.join(dir, "fel25"),
    FEL_FLAG: path.join(dir, "dts25/dv-fel"), FEL_LIVE: path.join(dir, "run/fel"),
    FEL_DEFAULT: "off", VERDICT: "verified", PARSER_BOUND: "1", SCAN: "ok", MISSING: ""
  }, over.env || {});
  write(env.EVENTS, "");
  write(env.LXVDEC, over.decoder === undefined ? "caps shvc-layer" : over.decoder);
  if (over.payload !== false) write(env.MYFEL, "plugin");
  if (over.flag !== null) write(env.FEL_FLAG, over.flag === undefined ? "on\n" : over.flag);
  // Left by the previous run: whatever is not wanted now must go.
  write(path.join(env.FEL_DIR, "libgstdovifel.so"), "old");
  write(env.FEL_LIVE, "");
  var res = sh([
    "set -u",
    'event() { printf "%s\\n" "$*" >> "$EVENTS"; }',
    'w25_log() { event "log $*"; }',
    'toast() { :; }',
    'w25_bound() { [ "$1" = "$LGPARSE" ] && echo "$PARSER_BOUND"; }',
    'w25_gst_path() { echo /lg; }',
    'w25_umount() { event detach; PARSER_BOUND=0; }',
    'w25_refresh_media_workers() { event "refresh ${W25_REFRESH_MEDIA:-0}"; }',
    'w25_stand_down() { event stand-down; }',
    'timeout() {',
    '  if [ "$1" = 5 ]; then "$2" "$4"; return $?; fi',
    '  case $GST_PLUGIN_PATH_1_0 in *fel25*) w=with ;; *) w=without ;; esac',
    '  event "scan $w"',
    '  case "$SCAN:$w" in crash:with|broken:*) return 139 ;; esac',
    '  printf cache > "$REG_TMP"',
    '}',
    'inspect() { [ "$1" != "$MISSING" ] || return 1; printf "  Filename %s\\n" "$LGPARSE"; }',
    initFn("w25_fel_wanted"),
    initFn("w25_fel_drop"),
    initFn("w25_fel_prepare"),
    "w25_fel_prepare",
    initFn("w25_reg_has_all").replaceAll("/usr/bin/gst-inspect-1.0", "inspect"),
    initFn("w25_scan_registry"),
    initFn("w25_prove_registry"),
    publish
  ].join("\n"), env);
  ok(res, "boot");
  var events = fs.readFileSync(env.EVENTS, "utf8").trim().split("\n");
  return {
    out: res.stdout.trim(), events: events,
    scans: events.filter(function (e) { return /^scan/.test(e); }),
    line: events.filter(function (e) { return /^log FEL o/.test(e); }),
    plugin: fs.existsSync(path.join(env.FEL_DIR, "libgstdovifel.so")),
    live: fs.existsSync(env.FEL_LIVE), p7: fs.existsSync(env.P7_DV)
  };
}

test("boot script: FEL on registers the plugin, marks it live and retires idle players", function (t) {
  var r = bootRun(t, {env: {W25_REFRESH_MEDIA: "1"}});
  assert.equal(r.out, "APPLIED=verified");
  assert.deepEqual(r.scans, ["scan with"]);
  assert.ok(r.plugin && r.live && r.p7);
  assert.deepEqual(r.line, ["log FEL on: profile 7 films use their enhancement layer"]);
  assert.ok(r.events.indexOf("refresh 1") >= 0);
  // An empty marker counts as on, too.
  assert.ok(bootRun(t, {flag: ""}).live);
});

test("boot script: FEL off, and on without a prerequisite, leaves no plugin behind", function (t) {
  [
    [{flag: null}, /not switched on/],
    [{flag: "off\n"}, /not switched on/],
    [{payload: false}, /is not installed/],
    [{decoder: "caps without the layer"}, /takes no second layer/],
    [{env: {PARSER_BOUND: "0"}}, /parser is not bound/]
  ].forEach(function (c) {
    var r = bootRun(t, c[0]);
    assert.equal(r.out, "APPLIED=verified", JSON.stringify(c[0]));
    assert.deepEqual(r.scans, ["scan without"]);
    assert.ok(!r.plugin && !r.live, JSON.stringify(c[0]));
    assert.equal(r.line.length, 1);
    assert.match(r.line[0], c[1]);
  });
});

test("boot script: a plugin that breaks the scan or doesn't register is dropped, DTS and profile 7 stay", function (t) {
  [{env: {SCAN: "crash"}}, {env: {MISSING: "dovifelparse"}}].forEach(function (c) {
    var r = bootRun(t, c);
    assert.equal(r.out, "APPLIED=verified", JSON.stringify(c));
    assert.deepEqual(r.scans, ["scan with", "scan without"]);
    assert.ok(!r.plugin && !r.live && r.p7, JSON.stringify(c));
    assert.ok(r.events.indexOf("detach") < 0, "our parser stays");
    assert.match(r.line[0], /FEL off: the registry failed with it/);
  });
  // A core failure is still a refusal.
  var r = bootRun(t, {env: {MISSING: core[0]}});
  assert.match(r.out, /^REFUSED=pipeline/);
  assert.ok(r.events.indexOf("stand-down") >= 0);
  assert.match(bootRun(t, {env: {SCAN: "broken"}}).out, /^REFUSED=pipeline/);
});

test("a stand-down drops the plugin once no registry names it", function (t) {
  var dir = fixture(t);
  function run(args, ours, rebuilt) {
    write(path.join(dir, "fel25/libgstdovifel.so"), "plugin");
    write(path.join(dir, "fel"), "");
    sh([
      "set -u",
      "FEL_DIR=" + dir + "/fel25 FEL_LIVE=" + dir + "/fel",
      'w25_pt_stop_soft() { :; }', 'w25_kmod_stop_soft() { :; }', 'w25_drop_binds() { :; }', 'w25_log() { :; }',
      "w25_reg_is_ours() { return " + (ours ? 0 : 1) + "; }",
      "w25_stock_registry() { return " + (rebuilt ? 0 : 1) + "; }",
      initFn("w25_fel_drop"),
      initFn("w25_stand_down"),
      "w25_stand_down " + args
    ].join("\n"));
    return fs.existsSync(path.join(dir, "fel25"));
  }
  assert.equal(run("", false, true), false);
  assert.equal(run("", true, true), false);
  assert.equal(run("", true, false), true);
  assert.equal(run("restore-registry", true, true), false);
  assert.equal(run("restore-registry", true, false), true);
});

test("Disable, Remove, self-heal and uninstall.sh drop the folder and the live file", function () {
  [service.w25Disable(), service.w25Uninstall()].forEach(function (s) {
    assert.ok(s.includes('rm -f "$FEL_LIVE"'));
    assert.ok(s.indexOf('[ "$REG_REVERTED" != 1 ] || w25_fel_drop') > s.indexOf('echo "REG_REVERTED='));
    assert.doesNotMatch(s, /rm -f "?\/var\/lib\/webosbrew\/dts25\/dv-fel/, "Turn off keeps the choice");
  });
  assert.ok(initFn("w25_self_heal").includes("/var/lib/webosbrew/fel25"));
  var uninstall = fs.readFileSync(path.join(ROOT, "webos25/restore/uninstall.sh"), "utf8");
  assert.match(uninstall, /^FEL_DIR=\/var\/lib\/webosbrew\/fel25$/m);
  assert.match(uninstall, /for D in [^\n]*"\$FEL_DIR"; do/);
  assert.match(uninstall, /^rm -f \/run\/dts25\/fel$/m);
});

test("Enable and install.sh stage the plugin, and drop a stale one a package no longer ships", function (t) {
  var install = fs.readFileSync(path.join(ROOT, "webos25/restore/install.sh"), "utf8");
  var dir = fixture(t);
  var src = path.join(dir, "cli/fel-out/libgstdovifel.so"), dest = path.join(dir, "dest");
  var block = install.slice(install.indexOf("\nFEL_SOURCE="), install.indexOf("\n# --- 2d."));
  var run = function () {
    ok(sh(["log() { :; }", 'replace_file() { cp "$1" "$2"; }', "SELF_DIR=" + dir + "/cli DMX_DEST=" + dest, block].join("\n")));
    return fs.existsSync(path.join(dest, "libgstdovifel.so"));
  };
  write(path.join(dest, "keep"), "");
  write(src, "plugin");
  assert.equal(run(), true);
  fs.rmSync(src);
  assert.equal(run(), false);
  var enable = service.w25Enable(false);
  assert.ok(enable.includes("/payload/webos25-demux/libgstdovifel.so"));
  assert.ok(enable.includes('rm -f "$MYFEL"'));
});

test("the switch writes its choice and runs the installed script only while DTS is on", function (t) {
  var dir = fixture(t);
  var dts = path.join(dir, "dts25"), hook = path.join(dir, "hook"), init = path.join(dts, "init_dts25.sh");
  function run(on) {
    var r = sh(service.w25DvFelSteps(on)
      .split("/var/lib/webosbrew/init.d/restore_dts25").join(hook)
      .split("/var/lib/webosbrew/dts25").join(dts)
      .split("/var/lib/webosbrew/demux25").join(dir + "/demux25")
      .split("/run/dts25/fel").join(dir + "/fel"));
    ok(r, "switch");
    return r.stdout;
  }
  var script = 'w25_fel_wanted() {\n:\n}\necho "ran $W25_REFRESH_MEDIA" >> ' + dir + "/runs\n: > " + dir + "/fel\necho APPLIED=verified";
  write(init, script);
  assert.match(run(true), /^DV_FEL=1$/m);
  assert.equal(fs.readFileSync(path.join(dts, "dv-fel"), "utf8"), "on\n");
  assert.ok(!fs.existsSync(path.join(dir, "runs")), "DTS off: nothing is applied");
  write(hook, "");
  var out = run(true);
  assert.match(out, /^FEL_RAN=1$/m);
  assert.match(out, /^DV_FEL_LIVE=1$/m);
  assert.match(out, /^FEL_STAGED=0$/m);
  assert.match(run(false), /^DV_FEL=0$/m);
  assert.equal(fs.readFileSync(path.join(dts, "dv-fel"), "utf8"), "off\n");
  assert.equal(fs.readFileSync(path.join(dir, "runs"), "utf8"), "ran 1\nran 1\n");
  // A script from before this switch would only reapply what it knows.
  write(init, 'echo old >> ' + dir + "/runs");
  assert.doesNotMatch(run(true), /FEL_RAN/);
  assert.doesNotMatch(fs.readFileSync(path.join(dir, "runs"), "utf8"), /old/);
});

test("the switch's refresh retires an idle player, never a playing one", function (t) {
  var proc = fixture(t);
  write(path.join(proc, "42/stat"), "42 (media worker) S" + " 0".repeat(18) + " 100\n");
  write(path.join(proc, "42/cmdline"), "/usr/sbin/starfish-media-pipeline\0pipeline_process\0");
  function refresh(active) {
    var r = sh([
      boot.match(/^w25_refresh_media_workers\(\) \([\s\S]*?^\)/m)[0],
      'pidof() { echo 42; }', 'timeout() { printf "%s" "$ACTIVE"; }', 'w25_log() { :; }',
      'kill() { printf "%s\\n" "$*"; }', 'w25_refresh_media_workers "$PROC"'
    ].join("\n"), {PROC: proc, ACTIVE: active, W25_REFRESH_MEDIA: "1"});
    ok(r);
    return r.stdout.trim();
  }
  assert.equal(refresh("[]"), "-TERM 42");
  assert.equal(refresh('[{"pid":42}]'), "");
});

var w25 = "webos25-armel-gst124";
function call(profile, stdout, method, payload) {
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
    rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) { m.handlers[method]({payload: payload || {}, respond: resolve}); });
}

test("setDvFel reports what the TV did, and only on webOS 25", async function () {
  async function set(stdout, enabled) { return call(w25, stdout, "setDvFel", {enabled: enabled !== false}); }
  assert.equal((await set("DV_FEL=1\nFEL_RAN=1\nFEL_STAGED=1\nDV_FEL_LIVE=1\n")).summary, "Full Dolby Vision on, from the next video.");
  assert.match((await set("DV_FEL=1\nFEL_STAGED=1\nDV_FEL_LIVE=0\n")).summary, /after Apply/);
  assert.match((await set("DV_FEL=1\nFEL_RAN=1\nFEL_STAGED=0\nDV_FEL_LIVE=0\n")).summary, /after Apply/);
  assert.match((await set("DV_FEL=1\nFEL_RAN=1\nFEL_STAGED=1\nDV_FEL_LIVE=0\n")).summary, /not registered yet/);
  assert.match((await set("DV_FEL=0\nFEL_RAN=1\n", false)).summary, /off/);
  assert.equal((await set("DV_FEL=0\n")).returnValue, false, "an unwritten marker is not success");
  var refused = await set("DV_FEL=1\nREFUSED=drift\nREASON=the TV changed\nFEL_RAN=1\n");
  assert.equal(refused.returnValue, false);
  assert.equal(refused.errorText, "the TV changed");
  assert.equal((await call("webos6-armel-gst116", "DV_FEL=1\n", "setDvFel", {enabled: true})).returnValue, false);
});

test("status offers FEL only with every prerequisite", async function () {
  var all = {HOOK: "1", DTSDEC: "1", P7DV: "1", FEL_PAYLOAD: "1", FEL_DECODER: "1", DV_FEL: "1", DV_FEL_LIVE: "1"};
  function status(over) {
    var kv = Object.assign({}, all, over);
    return call(w25, Object.keys(kv).map(function (k) { return k + "=" + kv[k]; }).join("\n"), "status");
  }
  var s = await status();
  assert.deepEqual([s.dvFelAvailable, s.dvFelRequested, s.dvFelReady], [true, true, true]);
  for (var k of ["HOOK", "DTSDEC", "P7DV", "FEL_PAYLOAD", "FEL_DECODER"]) {
    var o = {};
    o[k] = "0";
    assert.equal((await status(o)).dvFelAvailable, false, k);
  }
  assert.ok(service.w25StatusProbe().includes("shvc-layer"));
  assert.ok(service.DETECT_PROBE.includes("/payload/webos25-demux/libgstdovifel.so"));
});
