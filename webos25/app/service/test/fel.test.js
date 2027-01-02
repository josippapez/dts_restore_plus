"use strict";
/* Full Dolby Vision (FEL): an off-by-default plugin of its own, registered only while wanted. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {ROOT, service, sh, write, ok, initFn, INSTALLED} = require("./helpers");
var {C1, FEL_SO, call, c1Tv, c1App} = require("./c1-tv");

var boot = service.w25InitScriptBody();
var publish = /^w25_bind_registry\(\) \{\n[\s\S]+$/m.exec(boot)[0];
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
    REG_NEW: path.join(dir, "candidate"), REG_LIVE: path.join(dir, "bound"), P7_DV: path.join(dir, "run/p7-dv"),
    LGPARSE: "/lg/parse.so", LGPSD: "/lg/psd.so", LXVDEC: path.join(dir, "libgstlxvideodec.so"),
    MYFEL: path.join(dir, "demux25/libgstdovifel.so"), FEL_DIR: path.join(dir, "fel25"),
    FEL_FLAG: path.join(dir, "dts25/dv-fel"), FEL_LIVE: path.join(dir, "run/fel"),
    P7_STATE: path.join(dir, "p7-state"), P7_OWN: path.join(dir, "p7-own"), P7_KIND: "own", P7_WHY: "",
    HDMI_DTS_FLAG: path.join(dir, "hdmi-dts"), FEL_DEFAULT: "off", VERDICT: "verified", PARSER_BOUND: "1", SCAN: "ok", MISSING: ""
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
    'w25_umount() { [ "$1" = "$LGPARSE" ] || return 0; event detach; PARSER_BOUND=0; }',
    'w25_refresh_media_workers() { event refresh; }', 'w25_take_over() { :; }', 'w25_appdts_start() { :; }', 'w25_guard_start() { :; }', 'mount() { :; }',
    'w25_refuse() { event stand-down; }',
    'nyx() { [ "$3" = hardware_id ] && echo "${BOARD:-}"; }',
    'timeout() {',
    '  if [ "$1" = 5 ]; then "$2" "$4"; return $?; fi',
    '  case $GST_PLUGIN_PATH_1_0 in *fel25*) w=with ;; *) w=without ;; esac',
    '  event "scan $w"',
    '  case "$SCAN:$w" in crash:with|broken:*) return 139 ;; esac',
    '  printf cache > "$REG_NEW"',
    '}',
    'inspect() { [ "$1" != "$MISSING" ] || return 1; printf "  Filename %s\\n" "$LGPARSE"; }',
    initFn("w25_fel_wanted"),
    initFn("w25_fel_drop"),
    initFn("w25_fel_prepare").replace("nyx-cmd", "nyx"),
    "w25_fel_prepare", "HI10_ON=0",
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
  var r = bootRun(t, {});
  assert.equal(r.out, "APPLIED=verified");
  assert.deepEqual(r.scans, ["scan with"]);
  assert.ok(r.plugin && r.live && r.p7);
  assert.deepEqual(r.line, ["log FEL on: profile 7 films use their enhancement layer"]);
  assert.ok(r.events.indexOf("refresh") >= 0);
  // An empty marker counts as on, too.
  assert.ok(bootRun(t, {flag: ""}).live);
});

test("boot script: Realtek's decoder has no property for the second layer, its P7 switch is enough", function (t) {
  var r = bootRun(t, {decoder: "", env: {P7_KIND: "base", BOARD: "HE_DTV_W24H_AFADATAA"}});
  assert.ok(r.plugin && r.live);
  assert.deepEqual(r.line, ["log FEL on: profile 7 films use their enhancement layer"]);
  // That switch off: the parser isn't bound.
  assert.match(bootRun(t, {decoder: "", env: {P7_KIND: "base", PARSER_BOUND: "0"}}).line[0], /parser is not bound/);
  assert.ok(!bootRun(t, {decoder: "", flag: null, env: {P7_KIND: "base"}}).live, "off by default");
});

test("boot script: a second layer only on the Realtek boards it is known to fit", function (t) {
  function on(id, kind) { return bootRun(t, {decoder: kind === "base" ? "" : undefined, env: {P7_KIND: kind, BOARD: id}}); }
  ["HE_DTV_W22H_AFADATAA", "HE_DTV_W23H_AFADATAA", "HE_DTV_W24A_AFADATAA", "HE_DTV_W27H_AFADATAA", "unknown", ""].forEach(function (id) {
    var r = on(id, "base");
    assert.ok(!r.plugin && !r.live && r.p7, id + " keeps profile 7 as 8.1");
    assert.ok(r.line[0].indexOf("isn't known to fit this TV's video chip (" + (id || "board unknown") + ")") > 0, r.line[0]);
  });
  ["HE_DTV_W24H_AFADATAA", "HE_DTV_W25H_AFADATAA", "HE_DTV_W26H_AFADATAA"].forEach(function (id) { assert.ok(on(id, "base").live, id); });
  assert.ok(on("HE_DTV_W23O_AFABATAA", "own").live, "not LG's own chips");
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
  function run(ours, rebuilt) {
    write(path.join(dir, "fel25/libgstdovifel.so"), "plugin");
    write(path.join(dir, "fel"), "");
    sh([
      "set -u",
      "FEL_DIR=" + dir + "/fel25 FEL_LIVE=" + dir + "/fel",
      'w25_pt_stop_soft() { :; }', 'w25_kmod_stop_soft() { :; }', 'w25_drop_binds() { :; }', 'w25_guard_stop() { :; }', 'w25_log() { :; }',
      "w25_reg_is_ours() { return " + (ours ? 0 : 1) + "; }",
      "w25_stock_registry() { return " + (rebuilt ? 0 : 1) + "; }",
      initFn("w25_fel_drop"),
      "w25_hi10_drop() { :; }",
      initFn("w25_stand_down"),
      "w25_stand_down"
    ].join("\n"));
    return fs.existsSync(path.join(dir, "fel25"));
  }
  assert.equal(run(false, true), false);
  assert.equal(run(true, true), false);
  assert.equal(run(true, false), true);
});

test("Disable, Remove, self-heal and uninstall.sh drop the folder and the live file", function () {
  [service.w25Disable(), service.w25Uninstall()].forEach(function (s) {
    assert.ok(s.includes('rm -f "$FEL_LIVE" "$HI10_LIVE"'));
    assert.ok(s.indexOf('[ "$REG_REVERTED" != 1 ] || { w25_fel_drop; w25_hi10_drop; }') > s.indexOf('echo "REG_REVERTED='));
    assert.doesNotMatch(s, /rm -f "?\$W25_HOME\/dts25\/dv-fel/, "Turn off keeps the choice");
  });
  assert.ok(initFn("w25_self_heal").includes("$W25_HOME/fel25"));
  var uninstall = fs.readFileSync(path.join(ROOT, "webos25/restore/uninstall.sh"), "utf8");
  assert.match(uninstall, /^FEL_DIR=\/var\/lib\/webosbrew\/fel25$/m);
  assert.match(uninstall, /for D in [^\n]*"\$FEL_DIR" [^\n]*"\$APP_HOME\/fel25"[^\n]*; do/);
  assert.match(uninstall, /^rm -f \/run\/dts25\/fel /m);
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
      .split("$W25_HOME/dts25").join(dts)
      .split("$W25_HOME/demux25").join(dir + "/demux25")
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
    ].join("\n"), {PROC: proc, ACTIVE: active});
    ok(r);
    return r.stdout.trim();
  }
  assert.equal(refresh("[]"), "-TERM 42");
  assert.equal(refresh('[{"pid":42}]'), "");
});

var w25 = "webos25-armel-gst124";

test("setDvFel reports what the TV did, and only on webOS 25 and the C1", async function () {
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
  assert.equal((await call("cx-armv7-gst114", "DV_FEL=1\n", "setDvFel", {enabled: true})).returnValue, false);
});

test("setP7Own writes the switch, runs the boot script, and reports what the TV did", async function (t) {
  var dir = fixture(t);
  var dts = path.join(dir, "dts25"), hook = path.join(dir, "hook"), init = path.join(dts, "init_dts25.sh");
  function run(on) {
    var r = sh(service.w25P7OwnSteps(on)
      .split("/var/lib/webosbrew/init.d/restore_dts25").join(hook)
      .split("$W25_HOME/dts25").join(dts));
    ok(r, "switch");
    return r.stdout;
  }
  // DTS off: only remembered.
  var out = run(true);
  assert.match(out, /^P7_FLAG=on$/m);
  assert.doesNotMatch(out, /P7_RAN/);
  assert.equal(fs.readFileSync(path.join(dts, "p7-own"), "utf8"), "on\n");
  write(hook, "");
  // A boot script from before the switch isn't run.
  write(init, "echo RAN >&2; exit 1\n");
  assert.doesNotMatch(run(true), /P7_RAN/);
  write(init, "w25_p7_wanted() {\n  :\n}\necho REFUSED=drift\necho REASON=changed\n");
  out = run(false);
  assert.match(out, /^P7_FLAG=off$/m);
  assert.match(out, /^REFUSED=drift\nREASON=changed\nP7_RAN=1$/m);

  async function set(stdout, enabled) { return call(w25, stdout, "setP7Own", {enabled: enabled !== false}); }
  assert.match((await set("P7_FLAG=on\nP7_RAN=1\nP7DV=1\nP7_STATE=base\n")).summary, /as Dolby Vision, from the next video/);
  assert.match((await set("P7_FLAG=on\nP7DV=0\n")).summary, /after Apply/);
  assert.equal((await set("P7_FLAG=on\nP7_RAN=1\nP7DV=0\nP7_STATE=base our parser is not bound\n")).summary, "On, but not in use: our parser is not bound.");
  assert.match((await set("P7_FLAG=off\nP7_RAN=1\nP7DV=0\n", false)).summary, /as HDR10/);
  assert.equal((await set("P7_FLAG=off\n")).returnValue, false, "an unwritten switch is not success");
  assert.equal((await set("P7_FLAG=on\nREFUSED=drift\nREASON=the TV changed\nP7_RAN=1\n")).errorText, "the TV changed");
  assert.equal((await call(C1, "P7_FLAG=on\n", "setP7Own", {enabled: true})).returnValue, false);
});

test("status says how profile 7 plays and why not", async function () {
  async function p7(stdout) {
    var s = await call(w25, "HOOK=1\nDTSDEC=1\n" + stdout, "status");
    return [s.p7DolbyVision, s.p7Kind, s.p7Why, s.p7OwnRequested];
  }
  assert.deepEqual(await p7("P7DV=1\nP7_STATE=lg \n"), [true, "lg", "", false]);
  assert.deepEqual(await p7("P7DV=1\nP7_STATE=own \nP7_FLAG=\n"), [true, "own", "", true]);
  assert.deepEqual(await p7("P7DV=0\nP7_STATE=own not switched on\nP7_FLAG=off\n"), [false, "own", "not switched on", false]);
  assert.deepEqual(await p7("P7DV=0\nP7_STATE=base not switched on\nP7_FLAG=\nDV_TV=true\n"), [false, "base", "not switched on", false]);
  assert.deepEqual(await p7("P7DV=1\nP7_STATE=base\nP7_FLAG=on\nDV_TV=\n"), [true, "base", "", true]);
  assert.deepEqual(await p7("P7DV=0\nP7_STATE=base not switched on\nDV_TV=false\n"), [false, "none", "this TV has no Dolby Vision", false]);
  // A boot script from an earlier version leaves no such file.
  assert.deepEqual(await p7("P7DV=1\nP7_STATE=\n"), [true, "", "", false]);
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
  // Realtek's decoder has no such property. This computer has no LG decoder either.
  var line = service.w25StatusProbe().split("\n").filter(function (l) { return l.includes("FEL_DECODER="); });
  assert.equal(line.length, 1);
  [["base not switched on", "1"], ["own ", "0"], ["", "0"]].forEach(function (c) {
    assert.equal(sh("P7_STATE='" + c[0] + "'\n" + line[0], {}).stdout.trim(), "FEL_DECODER=" + c[1], c[0]);
  });
  assert.ok(service.DETECT_PROBE.includes("/payload/webos25-demux/libgstdovifel.so"));
});

/* webOS 6 (C1/G1): the same switch with a build of its own. */
[["app", INSTALLED + "/cx", "tmp/dtsenabler.log", function () { return service.cxInitScriptBody(); }],
  ["root", "var/lib/webosbrew/dts_restore", "tmp/dts_restore.log", function () { return fs.readFileSync(path.join(ROOT, "init_dts.sh"), "utf8"); }]
].forEach(function (kind) {
  function boot(t, over) {
    var tv = c1Tv(t), dir = kind[1];
    if (over.vdec) tv.write("vdec.sha", over.vdec);
    if (over.lite) tv.write("sys/module/fwload_vdec/parameters/vdec_lite_model", over.lite);
    tv.write(dir + "/gst116/libgstdtsdec.so", "dtsdec");
    if (!over.noP7) tv.write(dir + "/dovip7/libgstdovip7.so", "p7");
    if (over.staged !== false) tv.write(dir + "/" + FEL_SO, "fel");
    // Left by the run before.
    tv.write("run/dts25/fel", "");
    tv.write(dir + "/init_dts.sh", tv.move(kind[3]()), 0o755);
    tv.boot = function (env) { ok(sh('sh "' + tv.path(dir + "/init_dts.sh") + '"', Object.assign({}, tv.env, env || {})), kind[0]); };
    tv.log = function () { return tv.read(kind[2]).split("\n").filter(function (l) { return /FEL/.test(l); }); };
    tv.boot({BAD: over.bad || ""});
    return tv;
  }

  test("webOS 6 " + kind[0] + " boot script: FEL is scanned beside the P7 parser, marked live, and its log is open to LG's player", function (t) {
    var tv = boot(t, {});
    assert.deepEqual(tv.scans(), ["with"]);
    assert.ok(tv.has("run/dts25/fel") && tv.has("run/dts25/p7-dv"));
    assert.equal(fs.statSync(tv.path("run/dts25/fel.log")).mode & 0o777, 0o666);
    assert.match(tv.read("tmp/gstcool.conf"), /^dovip7parse=130$/m);
    assert.doesNotMatch(tv.read("tmp/gstcool.conf"), /dovifel/, "its rank is built in");
    assert.match(tv.log().join("\n"), /FEL on:/);
    assert.equal(tv.read("run/dts25/fel"), "2\n", "the driver's setting can't be read here");
    // The next run finds the registry as it should be. Then the switch goes off.
    tv.boot();
    assert.deepEqual(tv.scans(), []);
    assert.ok(tv.has("run/dts25/fel"));
    fs.rmSync(tv.path(kind[1] + "/fel"), {recursive: true});
    tv.boot();
    assert.deepEqual(tv.scans(), ["without"]);
    assert.ok(!tv.has("run/dts25/fel") && tv.has("run/dts25/p7-dv"));
  });

  test("webOS 6 " + kind[0] + " boot script: the plugin is told how many buffers the video decoder adds", function (t) {
    [["Y\n", "2\n"], ["N\n", "4\n"]].forEach(function (c) {
      var tv = boot(t, {lite: c[0]});
      assert.equal(tv.read("run/dts25/fel"), c[1], c[0]);
      assert.equal(fs.statSync(tv.path("run/dts25/fel")).mode & 0o004, 0o004, "LG's player can read it");
    });
  });

  test("webOS 6 " + kind[0] + " boot script: FEL stays out without the exact decoder firmware or the P7 parser, and says why", function (t) {
    [[{staged: false}, null], [{vdec: "0".repeat(64)}, /FEL off: unrecognized vdec\.bin \(0{64}\)/], [{noP7: true}, /FEL off: the P7 parser is not in use/]].forEach(function (c) {
      var tv = boot(t, c[0]);
      assert.deepEqual(tv.scans(), ["without"], JSON.stringify(c[0]));
      assert.ok(!tv.has("run/dts25/fel"), JSON.stringify(c[0]));
      assert.equal(tv.has("run/dts25/p7-dv"), !c[0].noP7);
      if (c[1]) assert.match(tv.log().join("\n"), c[1]);
      else assert.deepEqual(tv.log(), [], "a C1 or CX without the switch logs nothing about it");
    });
  });

  test("webOS 6 " + kind[0] + " boot script: a FEL plugin that breaks the scan or doesn't register is left out, DTS and Profile 7 stay", function (t) {
    ["crash", "missing"].forEach(function (bad) {
      var tv = boot(t, {bad: bad});
      assert.deepEqual(tv.scans(), ["with", "without"], bad);
      assert.match(fs.readFileSync(tv.reg, "utf8"), /gst116\/libgstdtsdec\.so/, bad);
      assert.ok(tv.has("run/dts25/p7-dv") && !tv.has("run/dts25/fel"), bad);
      assert.match(tv.log().join("\n"), /FEL off: the registry failed with it/);
    });
  });
});

test("init_4.4.sh keeps a live FEL plugin in its own scan, and drops it when that scan fails with it", function (t) {
  function run(over) {
    var tv = c1Tv(t), hd = INSTALLED + "/dts25/4.4";
    tv.write(hd + "/enabled", "");
    tv.write(hd + "/libgstdtsdec.so", "dtsdec-4.4");
    tv.write(hd + "/earc-route-load.sh", "echo loaded");
    tv.write(tv.cx + "/env.conf", 'BAKED_GST_REGISTRY="' + tv.reg + '"\n');
    tv.write(tv.cx + "/dovip7/libgstdovip7.so", "p7");
    tv.write(tv.cx + "/" + FEL_SO, "fel");
    tv.write("tmp/gstcool.conf", "[rank]\navdec_dca=290\ndovip7parse=130\n");
    if (over.live !== false) tv.write("run/dts25/fel", "");
    tv.write(hd + "/init_4.4.sh", tv.move(fs.readFileSync(path.join(ROOT, "webos25/restore/init_4.4.sh"), "utf8")), 0o755);
    ok(sh('sh "' + tv.path(hd + "/init_4.4.sh") + '"', Object.assign({}, tv.env, {GST_REGISTRY_1_0: "", BAD: over.bad || ""})), "init_4.4.sh");
    fs.rmSync(tv.path(hd + "/enabled"));   // ends its watchers
    return tv;
  }
  var tv = run({});
  assert.deepEqual(tv.scans(), ["with"]);
  assert.match(fs.readFileSync(tv.reg, "utf8"), /cx\/fel\/libgstdovifel\.so/);
  assert.ok(tv.has("run/dts25/fel"));
  tv = run({live: false});
  assert.deepEqual(tv.scans(), ["without"], "the CX hook refused it on this TV");
  ["crash", "missing"].forEach(function (bad) {
    tv = run({bad: bad});
    assert.deepEqual(tv.scans(), ["with", "without"], bad);
    assert.match(fs.readFileSync(tv.reg, "utf8"), /4\.4\/libgstdtsdec\.so/);
    assert.ok(!tv.has("run/dts25/fel") && tv.has("run/dts25/p7-dv"), bad);
    assert.match(tv.read(INSTALLED + "/log/hd-4.4.log"), /FEL off: the registry failed with it/);
  });
});

var OFF = {flag: false, plugin: false, live: false}, ON = {flag: true, plugin: true, live: true};

test("the C1 switch: off by default, on from the next video, kept by Enable, and off, Turn off and Remove take it away", async function (t) {
  var tv = c1App(t);
  tv.steps(service.cxEnable(true));
  assert.deepEqual(tv.fel(), OFF);
  var s = await tv.status();
  assert.deepEqual([s.dvFelAvailable, s.dvFelRequested, s.dvFelReady, s.dvFelRefusal], [true, false, false, ""]);

  var out = tv.steps(service.c1DvFelSteps(true));
  assert.deepEqual(tv.fel(), ON);
  assert.equal((await call(C1, out, "setDvFel", {enabled: true})).summary, "Full Dolby Vision on, from the next video.");
  s = await tv.status();
  assert.deepEqual([s.dvFelRequested, s.dvFelReady], [true, true]);

  tv.steps(service.cxEnable(true));
  assert.deepEqual(tv.fel(), ON);
  // A CX never gets the C1's plugin, whatever the marker says.
  tv.steps(service.cxEnable(false));
  assert.deepEqual(tv.fel(), {flag: true, plugin: false, live: false});
  tv.steps(service.cxEnable(true));

  tv.scans();
  out = tv.steps(service.c1DvFelSteps(false));
  assert.deepEqual(tv.fel(), OFF);
  assert.deepEqual(tv.scans(), ["without"]);
  assert.equal((await call(C1, out, "setDvFel", {enabled: false})).summary, "Full Dolby Vision off, from the next video.");

  tv.steps(service.c1DvFelSteps(true));
  tv.steps(service.cxDisable());
  assert.equal(tv.fel().live, false);
  assert.equal(tv.fel().flag, true, "Turn off keeps the choice");
  // It can be taken back while DTS is off, and nothing is applied then.
  tv.scans();
  out = tv.steps(service.c1DvFelSteps(false));
  assert.deepEqual(tv.fel(), OFF);
  assert.deepEqual(tv.scans(), []);
  assert.equal((await call(C1, out, "setDvFel", {enabled: false})).returnValue, true);

  tv.steps(service.cxEnable(true));
  tv.steps(service.c1DvFelSteps(true));
  tv.steps(service.cxUninstall());
  assert.deepEqual(tv.fel(), OFF);
});

test("the C1 switch says why it can't be turned on, and a press then changes nothing", async function (t) {
  async function refused(change, why) {
    var tv = c1App(t);
    tv.steps(service.cxEnable(true));
    change(tv);
    var s = await tv.status();
    assert.equal(s.dvFelAvailable, false, String(why));
    assert.match(s.dvFelRefusal, why);
    var out = tv.steps(service.c1DvFelSteps(true)), r = await call(C1, out, "setDvFel", {enabled: true});
    assert.equal(r.returnValue, false);
    assert.equal(r.errorText, s.dvFelRefusal, "the same words on the switch and on a press");
    assert.deepEqual(tv.fel(), OFF, String(why));
  }
  await refused(function (tv) { tv.write("vdec.sha", "0".repeat(64)); }, /firmware 03\.53\.45/);
  await refused(function (tv) { fs.rmSync(tv.path("run/dts25/p7-dv")); }, /Profile 7/);
  await refused(function (tv) { fs.rmSync(tv.path(tv.app + "/c1/libgstdovifel.so")); }, /incomplete/);
  await refused(function (tv) { fs.rmSync(tv.path("var/lib/webosbrew/init.d/restore_dts")); }, /^Turn on DTS first\.$/);
});

test("the C1 switch after a firmware change: the plugin is out at the next start, and the status says so", async function (t) {
  var tv = c1App(t);
  tv.steps(service.cxEnable(true));
  tv.steps(service.c1DvFelSteps(true));
  tv.write("vdec.sha", "f".repeat(64));
  // A restart: LG's own registry and /run are fresh.
  write(tv.reg, "stock");
  tv.write("proc/mounts", "");
  fs.rmSync(tv.path("run"), {recursive: true});
  tv.scans();
  ok(sh('sh "' + tv.path(tv.cx + "/init_dts.sh") + '"', tv.env));
  assert.deepEqual(tv.scans(), ["without"]);
  assert.ok(tv.has("run/dts25/p7-dv"));
  var s = await tv.status();
  assert.deepEqual([s.dvFelRequested, s.dvFelReady, s.dvFelAvailable], [true, false, false]);
  assert.match(s.dvFelRefusal, /firmware 03\.53\.45/);
});

test("a CX status has no FEL fields", async function (t) {
  var s = await call("cx-armv7-gst114", c1App(t).steps(service.cxStatusProbe()), "status");
  assert.equal("dvFelAvailable" in s, false);
});

test("the switch on a C1: shown with DTS on, locked with the reason, and never locked while on", function () {
  var V = require("../../js/view.js");
  function view(over) { return V.dvFelView(Object.assign({profile: C1, model: "OLED55C16LA", hookInstalled: true, dvFelAvailable: true, dvFelRefusal: ""}, over || {})); }
  var v = view();
  assert.deepEqual([v.show, v.checked, v.disabled, v.text], [true, false, false, "Off"]);
  assert.match(v.desc, /Two C1s have played part of a film, no whole film yet\.$/);
  v = view({dvFelAvailable: false, dvFelRefusal: "Only works with TV firmware 03.53.45 so far."});
  assert.deepEqual([v.show, v.disabled, v.note], [true, true, "Only works with TV firmware 03.53.45 so far."]);
  assert.equal(view({hookInstalled: false}).show, false);
  assert.equal(view({dvFelRequested: true, dvFelReady: true}).text, "On");
  v = view({dvFelRequested: true, dvFelAvailable: false, dvFelRefusal: "Only works with TV firmware 03.53.45 so far."});
  assert.deepEqual([v.disabled, v.cls, v.text], [false, "warn", "On, not used. Only works with TV firmware 03.53.45 so far."]);
  assert.equal(view({profile: "cx-armv7-gst114"}).show, false);
});
