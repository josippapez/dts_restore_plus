"use strict";
/* 10-bit H.264 films: an off-by-default plugin of its own, registered only while wanted. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {ROOT, service, sh, write, ok, initFn} = require("./helpers");
var {call} = require("./c1-tv");
var V = require("../../js/view.js");

var boot = service.w25InitScriptBody();
var publish = /^w25_bind_registry\(\) \{\n[\s\S]+$/m.exec(boot)[0];
var w25 = "webos25-armel-gst124";

function fixture(t) {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-hi10-"));
  t.after(function () { fs.rmSync(dir, {recursive: true, force: true}); });
  return dir;
}

/* The boot script from the opt-in plugins to the registry commit, with a stubbed GStreamer.
 * FEL is on as well: the two must not take each other along. */
function bootRun(t, over) {
  var dir = fixture(t);
  var env = Object.assign({
    EVENTS: path.join(dir, "events"), LOG: path.join(dir, "log"), REG: path.join(dir, "live"),
    REG_NEW: path.join(dir, "candidate"), REG_LIVE: path.join(dir, "bound"), P7_DV: path.join(dir, "run/p7-dv"),
    LGPARSE: "/lg/parse.so", LGPSD: "/lg/psd.so", LXVDEC: path.join(dir, "libgstlxvideodec.so"),
    MYFEL: path.join(dir, "demux25/libgstdovifel.so"), FEL_DIR: path.join(dir, "fel25"),
    FEL_FLAG: path.join(dir, "dts25/dv-fel"), FEL_LIVE: path.join(dir, "run/fel"), FEL_DEFAULT: "off",
    P7_STATE: path.join(dir, "run/p7-state"), P7_OWN: path.join(dir, "run/p7-own-rpu"), P7_KIND: "lg", P7_WHY: "",
    MYHI10: path.join(dir, "demux25/libgsthi10dec.so"), HI10_DIR: path.join(dir, "hi10dec"),
    HI10_FLAG: path.join(dir, "dts25/hi10"), HI10_LIVE: path.join(dir, "run/hi10"),
    HDMI_DTS_FLAG: path.join(dir, "hdmi-dts"), VERDICT: "verified", SCAN: "ok", MISSING: "", FITS: "1"
  }, over.env || {});
  write(env.EVENTS, "");
  write(env.LXVDEC, "caps shvc-layer");
  write(env.MYFEL, "plugin");
  write(env.FEL_FLAG, "on\n");
  if (over.payload !== false) write(env.MYHI10, "plugin");
  if (over.flag !== null) write(env.HI10_FLAG, over.flag === undefined ? "on\n" : over.flag);
  // Left by the previous run: whatever is not wanted now must go.
  write(path.join(env.HI10_DIR, "libgsthi10dec.so"), "old");
  write(env.HI10_LIVE, "");
  var res = sh([
    "set -u",
    'event() { printf "%s\\n" "$*" >> "$EVENTS"; }',
    'w25_log() { event "log $*"; }', 'toast() { :; }',
    'w25_bound() { [ "$1" = "$LGPARSE" ] && echo 1; }',
    'w25_gst_path() { echo /lg; }', 'w25_umount() { :; }',
    'w25_refresh_media_workers() { :; }', 'w25_take_over() { :; }', 'w25_appdts_start() { :; }', 'w25_guard_start() { :; }', 'mount() { :; }',
    'w25_refuse() { event stand-down; }',
    'w25_hi10_fits() { [ "$1" = "$MYHI10" ] && [ "$FITS" = 1 ]; }',
    'timeout() {',
    '  if [ "$1" = 5 ]; then "$2" "$4"; return $?; fi',
    '  case $GST_PLUGIN_PATH_1_0 in *:"$FEL_DIR"*) w=fel ;; *) w= ;; esac',
    '  case $GST_PLUGIN_PATH_1_0 in *:"$HI10_DIR") w="$w hi10" ;; esac',
    '  event "scan $w"',
    '  case "$SCAN:$w" in crash:*hi10) return 139 ;; esac',
    '  printf cache > "$REG_NEW"',
    '}',
    // The plugin is named like its decoder, so only --exists tells whether the decoder is there.
    'inspect() { [ "$1" != --exists ] || { [ "$2" != "$MISSING" ]; return $?; }; [ "$1" != hi10dec ] || return 0; [ "$1" != "$MISSING" ] || return 1; printf "  Filename %s\\n" "$LGPARSE"; }',
    initFn("w25_fel_wanted"), initFn("w25_fel_drop"), initFn("w25_fel_prepare"), "w25_fel_prepare",
    /^w25_hi10_wanted\(\) .*$/m.exec(boot)[0], initFn("w25_hi10_drop"), initFn("w25_hi10_prepare"), "w25_hi10_prepare",
    initFn("w25_reg_has_all").replaceAll("/usr/bin/gst-inspect-1.0", "inspect"),
    initFn("w25_scan_registry"),
    initFn("w25_prove_registry"),
    publish
  ].join("\n"), env);
  ok(res, "boot");
  var events = fs.readFileSync(env.EVENTS, "utf8").trim().split("\n");
  return {
    out: res.stdout.trim(),
    scans: events.filter(function (e) { return /^scan/.test(e); }),
    line: events.filter(function (e) { return /^log 10-bit H.264 o/.test(e); }).join(),
    plugin: fs.existsSync(path.join(env.HI10_DIR, "libgsthi10dec.so")),
    live: fs.existsSync(env.HI10_LIVE), fel: fs.existsSync(env.FEL_LIVE)
  };
}

test("boot script: on registers the plugin beside FEL's and marks it live", function (t) {
  var r = bootRun(t, {});
  assert.equal(r.out, "APPLIED=verified");
  assert.deepEqual(r.scans, ["scan fel hi10"]);
  assert.ok(r.plugin && r.live && r.fel);
  assert.equal(r.line, "log 10-bit H.264 on: the processor decodes it");
});

test("boot script: off, and on without what it needs, leaves no plugin behind", function (t) {
  [
    [{flag: null}, /not switched on/],
    [{flag: "off\n"}, /not switched on/],
    [{payload: false}, /is not installed/],
    [{env: {FITS: "0"}}, /video sink is not the one it was made for/]
  ].forEach(function (c) {
    var r = bootRun(t, c[0]);
    assert.equal(r.out, "APPLIED=verified", JSON.stringify(c[0]));
    assert.deepEqual(r.scans, ["scan fel"]);
    assert.ok(!r.plugin && !r.live && r.fel, JSON.stringify(c[0]));
    assert.match(r.line, c[1]);
  });
});

test("boot script: a plugin that breaks the scan or registers no decoder is dropped, the rest stays", function (t) {
  [{env: {SCAN: "crash"}}, {env: {MISSING: "hi10dec"}}].forEach(function (c) {
    var r = bootRun(t, c);
    assert.equal(r.out, "APPLIED=verified", JSON.stringify(c));
    assert.deepEqual(r.scans, ["scan fel hi10", "scan fel"]);
    assert.ok(!r.plugin && !r.live && r.fel, JSON.stringify(c));
    assert.match(r.line, /off: the registry failed with it/);
  });
  // FEL as the culprit: both are out, and sound is there.
  var r = bootRun(t, {env: {MISSING: "dovifelparse"}});
  assert.deepEqual(r.scans, ["scan fel hi10", "scan fel", "scan "]);
  assert.equal(r.out, "APPLIED=verified");
});

/* gst-inspect-1.0 with a file prints the plugin and its elements. Both outputs are from GStreamer 1.22. */
test("the fit check wants the decoder in the plugin's list, not only the plugin", function (t) {
  var dir = fixture(t), head = "Plugin Details:\n  Name                     hi10dec\n  Filename                 /x/libgsthi10dec.so\n\n";
  function fits(text, code) {
    write(path.join(dir, "text"), text);
    return sh(['timeout() { cat "' + dir + '/text"; return ' + (code || 0) + "; }",
      initFn("w25_hi10_fits"), 'w25_hi10_fits /x/libgsthi10dec.so && echo yes || echo no'].join("\n")).stdout.trim();
  }
  assert.equal(fits(head + "  hi10dec: 10-bit H.264 decoder\n\n  1 features:\n  +-- 1 elements\n"), "yes");
  assert.equal(fits(head + "\n  0 features:\n"), "no");
  assert.equal(fits("", 124), "no");
});

test("Disable, Remove, self-heal, stand-down and uninstall.sh drop the folder and the live file", function () {
  [service.w25Disable(), service.w25Uninstall()].forEach(function (s) {
    assert.ok(s.includes('rm -f "$FEL_LIVE" "$HI10_LIVE"'));
    assert.doesNotMatch(s, /rm -f "?\$W25_HOME\/dts25\/hi10/, "Turn off keeps the choice");
  });
  assert.ok(service.w25Uninstall().includes("/hi10dec\""));
  assert.ok(initFn("w25_self_heal").includes("$W25_HOME/hi10dec"));
  assert.match(initFn("w25_stand_down"), /w25_hi10_drop/);
  var uninstall = fs.readFileSync(path.join(ROOT, "webos25/restore/uninstall.sh"), "utf8");
  assert.match(uninstall, /^HI10_DIR=\/var\/lib\/webosbrew\/hi10dec$/m);
  assert.match(uninstall, /for D in [^\n]*"\$HI10_DIR" [^\n]*"\$APP_HOME\/hi10dec"; do/);
  assert.match(uninstall, /^rm -f [^\n]*\/run\/dts25\/hi10 /m);
});

test("Enable and install.sh stage the plugin, and drop a stale one a package no longer ships", function (t) {
  var install = fs.readFileSync(path.join(ROOT, "webos25/restore/install.sh"), "utf8");
  var dir = fixture(t);
  var src = path.join(dir, "cli/hi10-out/libgsthi10dec.so"), dest = path.join(dir, "dest");
  var block = install.slice(install.indexOf("\nHI10_SOURCE="), install.indexOf("\n# --- 2d."));
  function run() {
    ok(sh(["log() { :; }", 'replace_file() { cp "$1" "$2"; }', "SELF_DIR=" + dir + "/cli DMX_DEST=" + dest, block].join("\n")));
    return fs.existsSync(path.join(dest, "libgsthi10dec.so"));
  }
  write(path.join(dest, "keep"), "");
  write(src, "plugin");
  assert.equal(run(), true);
  fs.rmSync(src);
  assert.equal(run(), false);
  var enable = service.w25Enable(false);
  assert.ok(enable.includes("/payload/webos25-demux/libgsthi10dec.so"));
  assert.ok(enable.includes('rm -f "$MYHI10"'));
  assert.ok(service.DETECT_PROBE.includes("/payload/webos25-demux/libgsthi10dec.so"));
});

test("the switch writes its choice and runs the installed script only while DTS is on", function (t) {
  var dir = fixture(t);
  var dts = path.join(dir, "dts25"), hook = path.join(dir, "hook"), init = path.join(dts, "init_dts25.sh");
  function run(on) {
    var r = sh(service.w25Hi10Steps(on)
      .split("/var/lib/webosbrew/init.d/restore_dts25").join(hook)
      .split("$W25_HOME/dts25").join(dts)
      .split("$W25_HOME/demux25").join(dir + "/demux25")
      .split("/run/dts25/hi10").join(dir + "/live"));
    ok(r, "switch");
    return r.stdout;
  }
  write(init, 'w25_hi10_wanted() { :; }\necho ran >> ' + dir + "/runs\n: > " + dir + "/live\necho APPLIED=verified");
  assert.match(run(true), /^HI10=1$/m);
  assert.equal(fs.readFileSync(path.join(dts, "hi10"), "utf8"), "on\n");
  assert.ok(!fs.existsSync(path.join(dir, "runs")), "DTS off: nothing is applied");
  write(hook, "");
  var out = run(true);
  assert.match(out, /^HI10_RAN=1$/m);
  assert.match(out, /^HI10_LIVE=1$/m);
  assert.match(out, /^HI10_STAGED=0$/m);
  assert.match(run(false), /^HI10=0$/m);
  assert.equal(fs.readFileSync(path.join(dts, "hi10"), "utf8"), "off\n");
  assert.equal(fs.readFileSync(path.join(dir, "runs"), "utf8"), "ran\nran\n");
  // A script from before this switch would only reapply what it knows.
  write(init, 'echo old >> ' + dir + "/runs");
  assert.doesNotMatch(run(true), /HI10_RAN/);
  assert.doesNotMatch(fs.readFileSync(path.join(dir, "runs"), "utf8"), /old/);
});

test("setHi10 reports what the TV did, and only on webOS 25", async function () {
  async function set(stdout, enabled) { return call(w25, stdout, "setHi10", {enabled: enabled !== false}); }
  assert.equal((await set("HI10=1\nHI10_RAN=1\nHI10_STAGED=1\nHI10_LIVE=1\n")).summary, "10-bit H.264 films on, from the next video.");
  assert.match((await set("HI10=1\nHI10_STAGED=1\nHI10_LIVE=0\n")).summary, /after Apply/);
  assert.match((await set("HI10=1\nHI10_RAN=1\nHI10_STAGED=0\nHI10_LIVE=0\n")).summary, /after Apply/);
  assert.match((await set("HI10=1\nHI10_RAN=1\nHI10_STAGED=1\nHI10_LIVE=0\n")).summary, /not registered yet/);
  assert.match((await set("HI10=0\nHI10_RAN=1\n", false)).summary, /off/);
  assert.equal((await set("HI10=0\n")).returnValue, false, "an unwritten marker is not success");
  assert.equal((await set("HI10=1\nREFUSED=drift\nREASON=the TV changed\n")).errorText, "the TV changed");
  assert.equal((await call("webos6-armel-gst116", "HI10=1\n", "setHi10", {enabled: true})).returnValue, false);
});

test("status and the switch say why it can't be used", async function () {
  async function status(over) {
    var kv = Object.assign({HOOK: "1", DTSDEC: "1", HI10: "1", HI10_LIVE: "1", HI10_PAYLOAD: "1", HI10_FITS: "1"}, over);
    return call(w25, Object.keys(kv).map(function (k) { return k + "=" + kv[k]; }).join("\n"), "status");
  }
  var s = await status();
  assert.deepEqual([s.hi10Requested, s.hi10Ready, s.hi10Refusal], [true, true, ""]);
  assert.match((await status({DTSDEC: "0"})).hi10Refusal, /Turn on DTS first/);
  assert.match((await status({HI10_PAYLOAD: "0"})).hi10Refusal, /incomplete/);
  assert.match((await status({HI10_FITS: "0"})).hi10Refusal, /webOS 25/);
  assert.ok(service.w25StatusProbe().includes(initFn("w25_hi10_fits").trim()), "asked as the boot script asks it");

  function view(over) { return V.hi10View(Object.assign({profile: w25, model: "OLED77C51LA", dtsActive: true, hi10Refusal: ""}, over)); }
  var v = view();
  assert.deepEqual([v.show, v.checked, v.disabled, v.text], [true, false, false, "Off"]);
  assert.match(v.desc, /Works on a C5\.$/);
  assert.match(view({model: "OLED65G48LW"}).desc, /Not tested on this TV yet\.$/);
  v = view({hi10Refusal: "Doesn't work on this TV yet."});
  assert.deepEqual([v.disabled, v.note], [true, "Doesn't work on this TV yet."]);
  assert.equal(view({hi10Requested: true, hi10Ready: true}).text, "On");
  assert.match(view({hi10Requested: true}).text, /Restart TV/);
  assert.match(view({hi10Requested: true, payloadStale: true}).text, /after Apply/);
  v = view({hi10Requested: true, hi10Refusal: "Doesn't work on this TV yet."});
  assert.deepEqual([v.text, v.disabled], ["On, not used. Doesn't work on this TV yet.", false]);
  assert.equal(view({dtsActive: false}).show, false);
  assert.equal(view({profile: "webos6-armel-gst116"}).show, false);
});
