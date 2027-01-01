"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var path = require("node:path");
var spawnSync = require("node:child_process").spawnSync;
var os = require("node:os");
var {service, loadService, ROOT, sh, write, exe, bindStack, APP_DIR, INSTALLED} = require("./helpers");
var CX_DIRS = require("../lib/cx-constants").CX_DIRS;
var {ZERO, aaudio, oldGuard, until} = require("./renderer-tv");

var HD44_INIT = "$DTS_HOME/dts25/4.4/init_4.4.sh";
function underRoot(script, r) {
  fs.mkdirSync(path.join(r, APP_DIR), {recursive: true});
  return script.replace(/\/var\/lib\/webosbrew|\/media\/developer|\/run\/dts/g, function (p) { return r + p; });
}

/* 4.4 DTS-HD is an experimental opt-in on top of the CX restore: the steps refuse
 * anything but the analysed kernel, stage the 4.4 payload, chain init_4.4.sh after
 * the CX boot hook, and turning it off never tries to unload the 4.4 module. */
test("4.4 DTS-HD steps refuse other kernels and a TV without the DTS restore", function () {
  var on = service.hd44Steps(true);
  assert.strictEqual(spawnSync("sh", ["-n"], { input: on, encoding: "utf8" }).status, 0);
  assert.ok(on.includes('case "$(uname -r)" in 4.4.84-229.kcl4tv.6|4.4.84-219.jcl4tvmr.6) ;; *) echo "ERROR=DTS-HD needs kernel'));
  assert.ok(on.lastIndexOf("/var/lib/webosbrew/init.d/restore_dts") < on.lastIndexOf('cp -f'), "needs Enable first");
  ["libgstdtsdec.so", "earc_route-4.4.ko", "earc-route-load.sh", "init_4.4.sh"].forEach(function (f) {
    assert.ok(on.includes(f), "stages " + f);
  });
  assert.ok(on.indexOf(': > "$DTS_HOME/dts25/4.4/enabled"') < on.lastIndexOf('sh "' + HD44_INIT + '"'), "marker before the apply");
});

// A C1 with its receiver on optical could pick DTS-HD, which can't get there (#186).
test("4.4 DTS-HD steps refuse an output that isn't eARC before they copy anything", function () {
  [["external_optical", "passThrough", "DTS-HD needs eARC. Optical carries only the DTS core."],
   ["tv_speaker", "passThrough", "DTS-HD needs an eARC receiver as the sound output."],
   ["external_arc", "auto", null], ["external_arc", "passThrough", null], ["", "", null]].forEach(function (c) {
    var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hd44-out-"))), bin = path.join(r, "bin");
    try {
      write(path.join(r, "var/lib/webosbrew/init.d/restore_dts"), "");
      exe(path.join(bin, "uname"), "echo 4.4.84-229.kcl4tv.6");
      exe(path.join(bin, "timeout"), '[ "$1" = -t ] || exit 1; shift 2; exec "$@"');
      exe(path.join(bin, "luna-send"), c[0] ? 'echo \'{"settings":{"soundOutput":"' + c[0] + '","soundOutputDigital":"' + c[1] + '"}}\'' : "exit 1");
      var res = sh(underRoot(service.hd44Steps(true), r), {PATH: bin + ":" + process.env.PATH});
      // Past the check it stops at the payload, which isn't there.
      assert.match(res.stdout, c[2] ? new RegExp("^ERROR=" + c[2].replace(/\./g, "\\.") + "$", "m") : /^ERROR=The 4\.4 payload is incomplete/m, c.join(" ") + res.stderr);
      assert.strictEqual(fs.existsSync(path.join(r, INSTALLED, "dts25/4.4")), !c[2], c.join(" "));
    } finally { fs.rmSync(r, {recursive: true, force: true}); }
  });
});

test("turning 4.4 DTS-HD on says whether this TV's LG audio build gets DTS-HD", function () {
  function on(stdout) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: "webos6-armel-gst116", probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return new Promise(function (resolve) { m.handlers.setHd44Passthrough({payload: {enabled: true}, respond: resolve}); });
  }
  assert.ok(service.hd44Steps(true).includes('echo "DDP=$([ -f /run/dts25/ddp-ok ]'));
  return Promise.all([
    on("DDP=1\nOK\n").then(function (res) { assert.match(res.summary, /^DTS-HD on \(experimental\)/); }),
    on("DDP=0\nLAST=x\nOK\n").then(function (res) { assert.match(res.summary, /plain DTS/); })
  ]);
});

test("full-rate DTS-HD needs DTS-HD on, then sets earc_route up through init_4.4.sh", function () {
  var on = service.hd44HbrSteps(true), off = service.hd44HbrSteps(false);
  assert.strictEqual(spawnSync("sh", ["-n"], { input: on, encoding: "utf8" }).status, 0);
  assert.ok(on.indexOf('[ -f "$DTS_HOME/dts25/4.4/enabled" ] || { echo "ERROR=Turn DTS-HD on first."') < on.indexOf(': > "$DTS_HOME/dts25/4.4/hbr"'));
  assert.ok(on.indexOf(': > "$DTS_HOME/dts25/4.4/hbr"') < on.lastIndexOf('sh "' + HD44_INIT + '"'), "marker before the apply");
  assert.strictEqual(spawnSync("sh", ["-n"], { input: off, encoding: "utf8" }).status, 0);
  function set(want, stdout, profile) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile || "webos6-armel-gst116", probes: {}}); },
      rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
      logActionResult: function () {}
    });
    return new Promise(function (resolve) { m.handlers.setHd44Hbr({payload: {enabled: want}, respond: resolve}); });
  }
  return Promise.all([
    set(true, "HBR_SET=1\nOK\n").then(function (res) { assert.match(res.summary, /^Full-rate DTS-HD on \(experimental\)/); }),
    set(true, "HBR_SET=\nOK\n").then(function (res) { assert.match(res.summary, /didn't take it. Restart the TV/); }),
    set(true, "ERROR=Turn DTS-HD on first.\n").then(function (res) { assert.strictEqual(res.errorText, "Turn DTS-HD on first."); }),
    set(false, "OK\n").then(function (res) { assert.match(res.summary, /^Full-rate DTS-HD off/); }),
    set(true, "HBR_SET=1\nOK\n", "cx-armv7-gst114").then(function (res) { assert.match(res.summary, /^Full-rate DTS-HD on/); }),
    set(true, "OK\n", "webos25-armel-gst124").then(function (res) { assert.strictEqual(res.returnValue, false); })
  ]);
});

test("4.4 DTS-HD off stops the watcher and never unloads the 4.4 module", function () {
  var off = service.hd44Steps(false);
  assert.strictEqual(spawnSync("sh", ["-n"], { input: off, encoding: "utf8" }).status, 0);
  assert.ok(off.includes("HD44=stop"));
  assert.ok(!/rmmod|delete_module/.test(off), "the 4.4 build has no exit");
});

// The Full-rate switch is hidden while DTS-HD is off, so its marker could not be cleared and
// the next turn-on applied Full-rate again unasked.
test("4.4 DTS-HD off clears the Full-rate marker too", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hd44-off-")));
  var dir = path.join(r, INSTALLED, "dts25/4.4");
  try {
    ["enabled", "hbr"].forEach(function (f) { write(path.join(dir, f), ""); });
    assert.strictEqual(sh(underRoot(service.hd44Steps(false), r)).status, 0);
    assert.strictEqual(fs.existsSync(path.join(dir, "enabled")), false);
    assert.strictEqual(fs.existsSync(path.join(dir, "hbr")), false, "Full-rate marker survived DTS-HD off");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

test("the boot script runs the 4.4 chain, Disable stops it before the hook, Uninstall removes it", function () {
  var lines = service.cxInitScriptBody().split("\n");
  assert.strictEqual(lines[lines.length - 1], '[ -f "' + HD44_INIT + '" ] && sh "' + HD44_INIT + '" </dev/null; exit 0');
  var disable = service.cxDisable();
  var stop = disable.indexOf("HD44=stop");
  assert.ok(stop >= 0 && stop < disable.indexOf('rm -f "/var/lib/webosbrew/init.d/restore_dts"'));
  assert.ok(service.cxUninstall().includes('"${DTS_HOME:?}/dts25/4.4"'));
});

// A C1 tester updated the app and pressed Enable: the boot chain kept running 2.86.1's init_4.4.sh.
test("Enable with DTS-HD on refreshes the staged 4.4 files from the updated app", function () {
  var enable = service.cxEnable(true);
  var refresh = service.hd44RefreshSteps();
  var at = enable.indexOf(refresh);
  assert.ok(at >= 0 && at < enable.indexOf('sh "$CX_DIR/init_dts.sh" </dev/null'), "refresh before the apply");
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hd44-refresh-")));
  var files = ["libgstdtsdec.so", "earc_route-4.4.ko", "earc-route-load.sh", "init_4.4.sh"];
  var staged = path.join(r, INSTALLED, "dts25/4.4");
  try {
    files.forEach(function (f) { write(path.join(r, "app/payload/4.4", f), "new " + f); write(path.join(staged, f), "old " + f); });
    var script = 'log() { :; }\nAPPBASE="' + r + '/app"; DTS_HOME="' + path.join(r, INSTALLED) + '"\n' + refresh;
    assert.strictEqual(sh(script).status, 0);
    files.forEach(function (f) { assert.strictEqual(fs.readFileSync(path.join(staged, f), "utf8"), "old " + f, "DTS-HD off: untouched"); });
    write(path.join(staged, "enabled"), "");
    assert.strictEqual(sh(script).status, 0);
    files.forEach(function (f) { assert.strictEqual(fs.readFileSync(path.join(staged, f), "utf8"), "new " + f); });
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

test("init_4.4.sh: off by default, exact kernel, never writes /usr, exits 0", function () {
  var script = fs.readFileSync(path.join(ROOT, "webos25/restore/init_4.4.sh"), "utf8");
  assert.strictEqual(spawnSync("sh", ["-n", "-c", script], { encoding: "utf8" }).status, 0);
  var gate = script.indexOf('\n[ "${HD44:-}" = hdmi ] || hd44_wanted || exit 0\n'), load = script.indexOf("\nhd44_load() {");
  assert.ok(load >= 0 && load < gate && gate < script.search(/hd44_load(?!\() *(;|$)/m), "the marker gates the module load");
  assert.ok(script.includes('  4.4.84-229.kcl4tv.6) HD44_KMOD=1 ;;\n  4.4.84-219.jcl4tvmr.6) HD44_KMOD=; [ -f "$HD44_DIR/hbr" ] && HD44_KMOD=1 ;;\n'));
  assert.ok(!/remount,rw|> *\/usr\//.test(script), "LG's /usr stays untouched");
  assert.ok(!/rmmod/.test(script));
  var lines = script.trim().split("\n");
  assert.strictEqual(lines[lines.length - 1], "exit 0");
  // A real run with no marker does nothing at all.
  var r = spawnSync("sh", ["-c", script.replace(/^HD44_DIR=.*$/m, "HD44_DIR=/nonexistent-hd44-dir")], { encoding: "utf8" });
  assert.strictEqual(r.status, 0);
  assert.strictEqual(r.stdout + r.stderr, "");
});

// The CX boot hook has already bound its registry when init_4.4.sh runs, and the rescan
// replaces the file under that bind, so only a fresh bind makes dtsdec reach LG's player.
// The C1's busybox timeout (before 1.30) takes -t SECS and runs "60" as the program otherwise.
var TIMEOUTS = {
  "busybox before 1.30": '[ "$1" = -t ] || { echo "timeout: can\'t execute \'$1\': No such file or directory" >&2; exit 127; }; shift 2; exec "$@"',
  "busybox 1.30 and coreutils": 'case "$1" in -*) echo "timeout: invalid option -- \'${1#-}\'" >&2; exit 1;; esac; shift; exec "$@"',
};
/* A TV's files under a temporary root, with init_4.4.sh rewritten to it. */
function hd44Tv(flavour) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hd44-")));
  var bin = path.join(r, "bin"), live = path.join(r, "registry.bin");
  exe(path.join(bin, "timeout"), TIMEOUTS[flavour]);
  write(path.join(r, INSTALLED, "dts25/4.4/enabled"), "");
  write(path.join(r, INSTALLED, "dts25/4.4/libgstdtsdec.so"), "dtsdec-4.4");
  write(path.join(r, INSTALLED, "dts25/4.4/earc-route-load.sh"), "echo loaded");
  write(live, "stock");
  write(path.join(r, "proc/mounts"), "x " + live + " bind 0 0\n");
  exe(path.join(bin, "uname"), "echo 4.4.84-229.kcl4tv.6");
  exe(path.join(bin, "mount"), 'for a in "$@"; do s=$t; t=$a; done; echo "$s $t" >> "' + r + '/binds"');
  exe(path.join(bin, "chown"), "exit 0");
  exe(path.join(bin, "luna-send"), "exit 0");
  exe(path.join(bin, "gst-inspect-1.0"), '[ "${GST_REGISTRY_UPDATE:-}" = yes ] && echo with-dtsdec > "$GST_REGISTRY_1_0"; [ -f "$GST_REGISTRY_1_0" ]');
  var script = fs.readFileSync(path.join(ROOT, "webos25/restore/init_4.4.sh"), "utf8")
    .replace(/\/usr\/bin\/gst-inspect-1\.0/g, "gst-inspect-1.0")
    .replace(/\/var\/lib\/webosbrew|\/run\/dts25|\/proc\/mounts|\/sys\/module|\/tmp\/|\/usr\/lib\/|\/media\/developer\/apps\/usr\/palm|\/usr\/palm/g, function (p) { return r + p; });
  fs.mkdirSync(path.join(r, "tmp"));
  var init = path.join(r, INSTALLED, "dts25/4.4/init_4.4.sh");
  write(init, script, 0o755);
  return {r: r, bin: bin, live: live, init: init};
}
Object.keys(TIMEOUTS).forEach(function (flavour) {
test("init_4.4.sh binds the rescanned registry over one the CX hook already bound (" + flavour + " timeout)", function () {
  var tv = hd44Tv(flavour), r = tv.r, bin = tv.bin, live = tv.live;
  try {
    // As the CX hook runs it: GST_REGISTRY_1_0 is the hook's copy, env.conf has LG's path.
    var copy = path.join(r, "tmp/gst_1_0_registry.arm.bin");
    write(copy, "cx");
    write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + live + '"\n');
    var res = sh('sh "' + tv.init + '"', {PATH: bin + ":" + process.env.PATH, GST_REGISTRY_1_0: copy});
    assert.strictEqual(res.status, 0, res.stderr);
    var reg = path.join(r, "run/dts25/registry.bin");
    assert.strictEqual(fs.readFileSync(reg, "utf8"), "with-dtsdec\n");
    assert.strictEqual(fs.existsSync(path.join(r, "binds")) && fs.readFileSync(path.join(r, "binds"), "utf8"), reg + " " + live + "\n");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});
});

test("init_4.4.sh logs why the new registry could not replace the old one", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  try {
    write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + tv.live + '"\n');
    exe(path.join(tv.bin, "mv"), 'case "$2" in *.c1) echo "mv: can\'t rename \'$2\': Device or resource busy" >&2; exit 1;; esac; exec /bin/mv "$@"');
    var res = sh('sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
    assert.match(fs.readFileSync(path.join(r, INSTALLED, "log/hd-4.4.log"), "utf8"),
      /WARN the new registry could not replace the old one, which stays: mv: can't rename '.*registry\.bin\.c1': Device or resource busy/);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// init_4.4.sh's scan names its directories, and the CX hook's gst116 is left out on purpose
// (its dtsdec is the one being replaced). The C1's TrueHD decoder has to be named, or
// turning DTS-HD on would take TrueHD away again.
test("init_4.4.sh scans the C1 TrueHD decoder's directory when it is staged", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var thd = path.join(r, INSTALLED, "cx/truehd116");
  var boot = function () {
    var res = sh('sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
    return fs.readFileSync(path.join(r, "scan.path"), "utf8");
  };
  try {
    write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + tv.live + '"\n');
    exe(path.join(tv.bin, "gst-inspect-1.0"), '[ "${GST_REGISTRY_UPDATE:-}" = yes ] && { echo "$GST_PLUGIN_PATH_1_0" > "' + r + '/scan.path"; echo with-dtsdec > "$GST_REGISTRY_1_0"; }; [ -f "$GST_REGISTRY_1_0" ]');
    var stock = r + "/usr/lib/gstreamer-1.0:/mnt/lg/res/lglib/gstreamer-1.0:" + path.join(r, INSTALLED, "dts25/4.4");
    assert.strictEqual(boot(), stock + "\n", "without it the scan is what it was");
    write(path.join(thd, "libgsttruehddec.so"), "truehddec");
    assert.strictEqual(boot(), stock + ":" + thd + "\n");
    var dovi = path.join(r, INSTALLED, "cx/dovip7");
    write(path.join(dovi, "libgstdovip7.so"), "dovip7");
    // Unverified librpu_m.so keeps dovip7 out of the scan; verified hash includes it.
    assert.strictEqual(boot(), stock + ":" + thd + "\n");
    ["2c1217c42728590168f3a29a3e9f95ed382d482423827552f1b6401bb8a738b3", "cab0dde09816ce2f7d77b8a141b843460d63aa6ea29b3c6682f8d948fc4280e2"].forEach(function (sha) {
      exe(path.join(tv.bin, "sha256sum"), 'echo "' + sha + '  $1"');
      assert.strictEqual(boot(), stock + ":" + thd + ":" + dovi + "\n", sha);
    });
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// A second run in the same boot (Enable, an app update) replaces the file its first run bound.
// Nothing can be bound over a bind of a replaced file, so a C1 tester's Enable failed with ENOENT
// and LG's player kept the boot registry. The earlier binds come off first; the CX one stays.
test("init_4.4.sh takes its own and replaced registry binds off before binding again", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r, bin = tv.bin, live = tv.live;
  var reg = path.join(r, "run/dts25/registry.bin"), state = path.join(r, "stale");
  var log = path.join(r, INSTALLED, "log/hd-4.4.log");
  var read = function (f) { return fs.existsSync(f) ? fs.readFileSync(f, "utf8") : ""; };
  var boot = function () {
    var res = sh('sh "' + tv.init + '"', {PATH: bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
  };
  try {
    write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + live + '"\n');
    // A replaced file shows 0 links through its bind; each umount takes the top bind off.
    exe(path.join(bin, "ls"), 'n=$(cat "' + state + '" 2>/dev/null || echo 0); if [ "$2" = "' + live + '" ] && [ "$n" -gt 0 ]; then echo "-rw-r--r-- 0 root root 5 Jan 1 00:00 $2"; else exec /bin/ls "$@"; fi');
    exe(path.join(bin, "umount"), 'echo "umount $1" >> "' + r + '/binds"; n=$(cat "' + state + '" 2>/dev/null || echo 0)\n' +
      'if [ "$n" -gt 0 ]; then echo $((n - 1)) > "' + state + '"; elif [ "$1" -ef "' + reg + '" ]; then rm -f "$1"; echo cx > "$1"; else exit 1; fi');

    // The tester's TV: two binds whose files were replaced, the CX hook's live bind under them.
    fs.mkdirSync(path.dirname(reg), {recursive: true});
    write(state, "2");
    boot();
    assert.strictEqual(read(path.join(r, "binds")), "umount " + live + "\numount " + live + "\n" + reg + " " + live + "\n");
    assert.match(read(log), /registered dtsdec in /);

    // Our own live bind on top: off, then the new one on.
    fs.rmSync(path.join(r, "binds"));
    fs.rmSync(live);
    fs.linkSync(reg, live);
    boot();
    assert.strictEqual(read(path.join(r, "binds")), "umount " + live + "\n" + reg + " " + live + "\n");

    // Only the CX hook's bind: left alone. A failed bind is logged as one.
    fs.rmSync(path.join(r, "binds"));
    exe(path.join(bin, "mount"), "exit 1");
    boot();
    assert.strictEqual(read(path.join(r, "binds")), "");
    assert.match(read(log), /WARN could not bind the registry over /);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// A file bound under another bind cannot be replaced (EBUSY). Up to 2.109.1 the CX boot script
// bound its registry on top of ours when Enable ran it with DTS-HD on, and that script stays
// staged after an app update until Enable is pressed: a CX tester's log said "mv: can't rename
// ... Device or resource busy" and LG's player kept the registry from the last restart (#86).
test("init_4.4.sh replaces its registry when a CX boot script's bind is on top of it", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r, live = tv.live;
  var reg = path.join(r, "run/dts25/registry.bin"), cx = path.join(r, "tmp/gst_1_0_registry.arm.bin");
  var env = {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""};
  try {
    write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + live + '"\n');
    var stack = bindStack(r, tv.bin, live);
    write(cx, "cx");
    write(reg, "from the last restart");
    [cx, reg, cx].forEach(function (src) { assert.strictEqual(sh('mount -n --bind "' + src + '" "' + live + '"', env).status, 0); });
    var res = sh('sh "' + tv.init + '"', env);
    assert.strictEqual(res.status, 0, res.stderr);
    assert.doesNotMatch(fs.readFileSync(path.join(r, INSTALLED, "log/hd-4.4.log"), "utf8"), /could not replace/);
    assert.strictEqual(fs.readFileSync(live, "utf8"), "with-dtsdec\n", "LG's player reads the new registry");
    assert.deepStrictEqual(stack.sources(), [reg]);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// LG's umediaserver keeps one player started ahead of use, and it read the registry when it
// started: before the bind at boot. A CX tester's first DTS-HD play after every restart said
// "This video does not support audio" and the next one worked (#86).
test("init_4.4.sh ends LG's idle media player after the bind, and none while LG lists a pipeline", async function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var log = path.join(r, INSTALLED, "log/hd-4.4.log"), asked = path.join(r, "asked");
  var player = require("node:child_process").spawn("sleep", ["10"]);
  var ended = new Promise(function (resolve) { player.on("exit", function (code, signal) { resolve(signal); }); });
  // What LG answers to each getActivePipelines call, in order; the last one repeats.
  var boot = function (answers, mount) {
    write(path.join(r, "answers"), answers.join("\n") + "\n");
    fs.rmSync(asked, {force: true});
    if (mount) exe(path.join(tv.bin, "mount"), mount);
    var res = sh('sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
  };
  try {
    write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + tv.live + '"\n');
    exe(path.join(tv.bin, "pidof"), '[ "$1" = starfish-media-pipeline ] && echo ' + player.pid);
    exe(path.join(tv.bin, "luna-send"), 'case "$*" in *com.webos.media/getActivePipelines*) ;; *) exit 0;; esac\n' +
      'echo x >> "' + asked + '"; n=$(grep -c . "' + asked + '"); a=$(sed -n "${n}p" "' + r + '/answers")\n' +
      '[ -n "$a" ] || a=$(tail -n 1 "' + r + '/answers"); [ "$a" = fail ] && exit 1; printf "%s\\n" "$a"');
    boot(['[{"id":"_abc","pid":' + player.pid + '}]']);
    boot(["[]", '[{"id":"_abc"}]']);
    boot(["fail"]);
    boot(["[]"], "exit 1");
    assert.strictEqual(player.exitCode === null && player.signalCode, null, "playing, no answer, or no new bind: left alone");
    assert.doesNotMatch(fs.readFileSync(log, "utf8"), /ended idle media player/);
    boot(["[]", "[ ]"], 'exit 0');
    assert.strictEqual(await ended, "SIGTERM");
    assert.strictEqual(fs.readFileSync(asked, "utf8"), "x\nx\n", "LG is asked twice");
    assert.match(fs.readFileSync(log, "utf8"), new RegExp("ended idle media player " + player.pid + ", started before this registry was bound\n"));
  } finally { player.kill("SIGKILL"); fs.rmSync(r, {recursive: true, force: true}); }
});

// 2.108.1 waited for the empty list webOS 25 sends. A CX's umediaserver (04.64.00) answers an
// object instead while nothing is loaded, so no idle player was ever ended there and the
// tester's first play still failed (#86). Whatever else LG answers goes in the log.
test("init_4.4.sh ends LG's idle media player on a CX, whose umediaserver says \"pipeline empty\"", async function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var log = path.join(r, INSTALLED, "log/hd-4.4.log");
  var player = require("node:child_process").spawn("sleep", ["10"]);
  var ended = new Promise(function (resolve) { player.on("exit", function (code, signal) { resolve(signal); }); });
  var boot = function (answer) {
    exe(path.join(tv.bin, "luna-send"), 'case "$*" in *com.webos.media/getActivePipelines*) ;; *) exit 0;; esac\n' + answer);
    var res = sh('sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
  };
  try {
    write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + tv.live + '"\n');
    exe(path.join(tv.bin, "pidof"), '[ "$1" = starfish-media-pipeline ] && echo ' + player.pid);
    boot("echo '{\"returnValue\":false,\"errorText\":\"Unknown method\"}'");
    boot("exit 1");
    assert.strictEqual(player.exitCode === null && player.signalCode, null, "not ended on an answer that does not say idle");
    var lines = fs.readFileSync(log, "utf8");
    assert.match(lines, new RegExp("media player " + player.pid + ' left running, LG did not say it is idle: \\{"returnValue":false,"errorText":"Unknown method"\\}\n'));
    assert.match(lines, new RegExp("media player " + player.pid + " left running, LG did not say it is idle: no answer\n"));
    boot("echo '{\"returnValue\":true,\"errorCode\":0,\"errorText\":\"No Error\",\"mediaId\":\"<anonymous>\",\"data\":\"pipeline empty\"}'");
    assert.strictEqual(await ended, "SIGTERM");
    assert.match(fs.readFileSync(log, "utf8"), new RegExp("ended idle media player " + player.pid + ", started before this registry was bound\n"));
  } finally { player.kill("SIGKILL"); fs.rmSync(r, {recursive: true, force: true}); }
});

// The same tester's CX listed LG's TV input connector after every restart, never "pipeline
// empty", so the idle player stayed and the first play still failed (#86). Only type "media"
// runs in starfish-media-pipeline. The keys after is_foreground are the ones in umediaserver's
// strings: the tester's log line ends there.
test("init_4.4.sh ends LG's idle media player when LG lists no media pipeline, only its TV input connector", async function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var log = path.join(r, INSTALLED, "log/hd-4.4.log");
  var player = require("node:child_process").spawn("sleep", ["10"]);
  var ended = new Promise(function (resolve) { player.on("exit", function (code, signal) { resolve(signal); }); });
  var connector = '{"resource":[],"sub_type":"card","sub_level":0,"type":"avconnector","level":4,"id":"_0wJRCVp8I5U4xa","is_managed":false,' +
    '"is_foreground":false,"policy_state":0,"is_boundary":false,"timestamp":51342,"is_focus":false}';
  var boot = function (answer) {
    write(path.join(r, "answer"), answer + "\n");
    var res = sh('sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
  };
  try {
    write(path.join(r, INSTALLED, "cx/env.conf"), 'BAKED_GST_REGISTRY="' + tv.live + '"\n');
    exe(path.join(tv.bin, "pidof"), '[ "$1" = starfish-media-pipeline ] && echo ' + player.pid);
    exe(path.join(tv.bin, "luna-send"), 'case "$*" in *com.webos.media/getActivePipelines*) cat "' + r + '/answer";; esac');
    boot("[" + connector + ', {"resource": [], "sub_type": "overlay", "type": "media", "id": "_1aBcD"}]');
    assert.strictEqual(player.exitCode === null && player.signalCode, null, "a media pipeline is listed: left alone");
    assert.match(fs.readFileSync(log, "utf8"), new RegExp("media player " + player.pid + " left running, LG lists a media pipeline: \\[\\{"));
    // A sub_type of "media" is not a media pipeline.
    boot("[" + connector.replace('"sub_type":"card"', '"sub_type":"media"') + "]");
    assert.strictEqual(await ended, "SIGTERM");
    assert.match(fs.readFileSync(log, "utf8"), new RegExp("ended idle media player " + player.pid + ", started before this registry was bound\n"));
  } finally { player.kill("SIGKILL"); fs.rmSync(r, {recursive: true, force: true}); }
});

// dtsddp drives LG's E-AC-3 decoder: only the analysed firmware reaches it. A C1 tester's DTS-HD
// played with it, so it no longer waits for the test marker.
test("init_4.4.sh: dtsddp needs the three analysed LG libraries, and a tester can turn it off", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var run = path.join(r, "run/dts25"), gc = path.join(r, "tmp/gstcool.conf");
  var marker = path.join(r, INSTALLED, "dts25/4.4/ddp-test");
  var GSTCOOL = "[buffering]\nlow=1\n\n[rank]\ndecproxy=300\n\n[sw_decoder]\navdec_dca=290\n";
  var libs = {
    "gstreamer-1.0/libgstlxaudiosink.so": "a3e8dc6ad3ed584c29008ca48579eed94ac7b27284982648f9d65d2a32d26f8d",
    "gstreamer-1.0/libgstlxaudiodec.so": "e1f1e251ccfdb7317c29d18ff967bb9c4a645feb91c962c0e84bec5893c15b4c",
    "liblxa.so.2.0.0": "873a3784306be7ae206f447265a96fe038f75d3b897ee86de994b78315edd8ed",
  };
  var lib = function (name) { return path.join(r, "usr/lib", name); };
  var boot = function (env) {
    var res = sh((env || "") + ' sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
    assert.strictEqual(res.stderr, "");
  };
  var ok = function (name) { return fs.existsSync(path.join(run, name)); };
  try {
    exe(path.join(tv.bin, "sha256sum"), 'printf "%s  %s\\n" "$(cat "$1")" "$1"');
    Object.keys(libs).forEach(function (name) { write(lib(name), libs[name]); });
    write(gc, GSTCOOL);
    boot();
    assert.ok(ok("sink-ok") && ok("ddp-ok"));
    var ranked = GSTCOOL.replace("[rank]\n", "[rank]\ndtsddp=310\ndtsdec=300\n");
    assert.strictEqual(fs.readFileSync(gc, "utf8"), ranked, "in [rank], no marker needed");
    assert.strictEqual(fs.readFileSync(marker, "utf8"), "2\n", "dtsddp reads its mode from it");
    boot();
    assert.strictEqual(fs.readFileSync(gc, "utf8"), ranked, "once");
    write(gc, GSTCOOL);
    write(marker, "1\n");
    boot();
    assert.strictEqual(fs.readFileSync(gc, "utf8"), ranked);
    assert.strictEqual(fs.readFileSync(marker, "utf8"), "1\n", "a tester's own mode stays");
    var plain = GSTCOOL.replace("[rank]\n", "[rank]\ndtsdec=300\n");
    write(gc, GSTCOOL);
    write(marker, "0\n");
    boot();
    assert.strictEqual(fs.readFileSync(gc, "utf8"), plain, "turned off by a tester");
    assert.strictEqual(fs.readFileSync(marker, "utf8"), "0\n");
    fs.unlinkSync(marker);
    write(gc, GSTCOOL);
    write(lib("liblxa.so.2.0.0"), "other");
    boot();
    assert.strictEqual(fs.readFileSync(gc, "utf8"), plain, "an untested LG build keeps dtsdec");
    write(lib("liblxa.so.2.0.0"), libs["liblxa.so.2.0.0"]);
    boot();
    Object.keys(libs).forEach(function (name) {
      write(lib(name), "other");
      boot();
      assert.ok(!ok("ddp-ok"), name);
      fs.unlinkSync(lib(name));
      boot();
      assert.ok(!ok("ddp-ok"), "no " + name);
      write(lib(name), libs[name]);
      boot();
      assert.ok(ok("ddp-ok"));
    });
    // A C1 on webOS 6.4.0 (kernel of 20 Nov 2024) has other builds that behave the same.
    var libs640 = {
      "gstreamer-1.0/libgstlxaudiosink.so": "9b1e153f36dcca8d5cb6630a479c6be2ee48deaa319f18b29c5920cde26d929d",
      "gstreamer-1.0/libgstlxaudiodec.so": "d52533b5457d4e815e84ed13eb65e9862a9da81212a9b55230b35e8d7c64f02e",
      "liblxa.so.2.0.0": "356c47d1567d3c0ebd7eabd9e9d6a8dcb4ba9c4679085d3cfc69c2f412ac737e",
    };
    Object.keys(libs640).forEach(function (name) { write(lib(name), libs640[name]); });
    boot();
    assert.ok(ok("sink-ok") && ok("ddp-ok"), "webOS 6.4.0");
    Object.keys(libs).forEach(function (name) { write(lib(name), libs[name]); });
    boot("HD44=stop");
    assert.ok(!ok("ddp-ok") && !ok("sink-ok"));
    assert.strictEqual(fs.readFileSync(gc, "utf8"), GSTCOOL);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// dtsddp's high bitrate needs earc_route set up as tested. Without the hbr marker the parameters
// stay as they are: Native Jelly sets the same ones.
test("init_4.4.sh sets earc_route's high bitrate only with the hbr marker", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var params = path.join(r, "sys/module/earc_route/parameters");
  var log = path.join(r, INSTALLED, "log/hd-4.4.log");
  var values = function () {
    return ["es_ch", "es_rate", "es_out"].map(function (name) { return fs.readFileSync(path.join(params, name), "utf8"); });
  };
  var boot = function () {
    var res = sh('sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
  };
  try {
    ["es_ch", "es_rate", "es_out"].forEach(function (name) { write(path.join(params, name), "0\n"); });
    boot();
    assert.deepStrictEqual(values(), ["0\n", "0\n", "0\n"]);
    write(path.join(r, INSTALLED, "dts25/4.4/hbr"), "");
    fs.chmodSync(path.join(params, "es_out"), 0o444);
    boot();
    assert.match(fs.readFileSync(log, "utf8"), /earc_route: high bitrate refused: 8 192000 0 \n$/);
    fs.chmodSync(path.join(params, "es_out"), 0o644);
    boot();
    assert.deepStrictEqual(values(), ["8\n", "192000\n", "1\n"]);
    assert.match(fs.readFileSync(log, "utf8"), /earc_route: high bitrate set \(es_ch 8, es_rate 192000, es_out 1\)\n$/);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// Left set, Full-rate's parameters let earc_route act on every eARC connection while an old
// pipeline holds the lease: on a C1 the other decoder's connection was forced onto eARC, which
// then underflowed. Both off switches put them back to 0, and only after our own Full-rate.
function hbrParams(r, values) {
  var params = path.join(r, "sys/module/earc_route/parameters");
  ["es_ch", "es_rate", "es_out"].forEach(function (name, i) { write(path.join(params, name), values[i] + "\n"); });
  return function () {
    return ["es_ch", "es_rate", "es_out"].map(function (name) { return fs.readFileSync(path.join(params, name), "utf8").trim(); });
  };
}
test("Full-rate off puts earc_route's high bitrate back to 0, only after our own Full-rate", function () {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hbr-")));
  var hbr = path.join(r, INSTALLED, "dts25/4.4/hbr");
  var off = underRoot(service.hd44HbrSteps(false), r).split("/sys/module").join(r + "/sys/module");
  try {
    var values = hbrParams(r, ["8", "192000", "1"]);
    write(hbr, "");
    assert.strictEqual(sh(off).status, 0);
    assert.deepStrictEqual(values(), ["0", "0", "0"]);
    assert.ok(!fs.existsSync(hbr));
    values = hbrParams(r, ["8", "192000", "1"]);
    assert.strictEqual(sh(off).status, 0);
    assert.deepStrictEqual(values(), ["8", "192000", "1"], "Native Jelly's own setting stays");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

test("init_4.4.sh HD44=stop puts earc_route's high bitrate back to 0, only after our own Full-rate", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var stop = function () {
    var res = sh('HD44=stop sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
  };
  try {
    fs.mkdirSync(path.join(r, "run/dts25"), {recursive: true});
    var values = hbrParams(r, ["8", "192000", "1"]);
    stop();
    assert.deepStrictEqual(values(), ["8", "192000", "1"], "Native Jelly's own setting stays");
    write(path.join(r, INSTALLED, "dts25/4.4/hbr"), "");
    stop();
    assert.deepStrictEqual(values(), ["0", "0", "0"]);
    assert.match(fs.readFileSync(path.join(r, INSTALLED, "log/hd-4.4.log"), "utf8"), /high bitrate reset/);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// A tester updated the app to 2.87.3 and restarted without pressing Enable: the boot chain ran
// the old staged init_4.4.sh, so ddp-ok and the dtsddp rank never came.
test("init_4.4.sh at boot takes the app's newer 4.4 files and runs the new script once", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var staged = path.join(r, INSTALLED, "dts25/4.4"), runs = path.join(r, "runs");
  var app = "/usr/palm/applications/io.github.josippapez.dtsenabler/payload/4.4";
  var media = path.join(r, "media/developer/apps" + app), rom = path.join(r, app.slice(1));
  var log = path.join(r, INSTALLED, "log/hd-4.4.log");
  var others = ["libgstdtsdec.so", "earc_route-4.4.ko", "earc-route-load.sh"];
  // This release's script is the staged one; the app's is it with a line that counts its runs
  // (and ends a loop at the tenth).
  var current = fs.readFileSync(tv.init, "utf8");
  var next = current.replace("\nset -u\n", '\nset -u\necho "new ${HD44_REFRESHED:-}" >> "' + runs +
    '"; [ "$(wc -l < "' + runs + '")" -lt 10 ] || exit 0\n');
  assert.notStrictEqual(next, current);
  var boot = function () {
    var res = sh('sh "' + staged + '/init_4.4.sh" </dev/null', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
    assert.strictEqual(res.stderr, "");
  };
  var read = function (file) { return fs.existsSync(file) ? fs.readFileSync(file, "utf8") : null; };
  var refreshes = function () { return (read(log) || "").split("refreshed from the app").length - 1; };
  var payload = function (dir, tag) {
    others.forEach(function (f) { write(path.join(dir, f), tag + " " + f + (f === "earc-route-load.sh" ? "\necho loaded" : "")); });
    write(path.join(dir, "init_4.4.sh"), next, 0o644);
  };
  try {
    fs.mkdirSync(path.join(r, "media/developer/apps"), {recursive: true});
    others.forEach(function (f) { write(path.join(staged, f), "old " + f + (f === "earc-route-load.sh" ? "\necho loaded" : "")); });
    write(path.join(staged, "init_4.4.sh"), current, 0o755);
    payload(media, "new");
    var inode = fs.statSync(path.join(staged, "libgstdtsdec.so")).ino;
    boot();
    others.concat("init_4.4.sh").forEach(function (f) { assert.strictEqual(read(path.join(staged, f)), read(path.join(media, f)), f); });
    assert.notStrictEqual(fs.statSync(path.join(staged, "libgstdtsdec.so")).ino, inode, "a new inode");
    assert.strictEqual(fs.statSync(path.join(staged, "init_4.4.sh")).mode & 0o777, 0o755);
    assert.ok(!fs.readdirSync(staged).some(function (f) { return /\.new$/.test(f); }));
    assert.strictEqual(read(runs), "new 1\n", "the new script ran once, without refreshing again");
    assert.ok(read(log).includes("refreshed from the app: libgstdtsdec.so earc_route-4.4.ko earc-route-load.sh init_4.4.sh\n"));
    assert.ok(fs.existsSync(path.join(r, INSTALLED + "/dts25/passthrough")), "and went on to set up");
    // Unchanged: nothing copied, no second start.
    boot();
    assert.strictEqual(read(runs), "new 1\nnew \n");
    assert.strictEqual(refreshes(), 1);
    // A cmp that never says equal (or none at all): the staged script starts the copy once,
    // and the copy does not refresh again.
    exe(path.join(tv.bin, "cmp"), "exit 2");
    boot();
    assert.strictEqual(read(runs), "new 1\nnew \nnew \nnew 1\n");
    fs.unlinkSync(path.join(tv.bin, "cmp"));
    // Without the opt-in marker nothing is copied.
    fs.unlinkSync(path.join(staged, "enabled"));
    payload(media, "newer");
    boot();
    assert.strictEqual(read(path.join(staged, "libgstdtsdec.so")), "new libgstdtsdec.so");
    // An app in the TV's own /usr/palm when /media has none.
    write(path.join(staged, "enabled"), "");
    var romApp = path.join(rom, "../..");
    fs.mkdirSync(path.dirname(romApp), {recursive: true});
    fs.renameSync(path.join(r, APP_DIR), romApp);
    staged = path.join(romApp, "installed/dts25/4.4");
    log = path.join(romApp, "installed/log/hd-4.4.log");
    payload(rom, "rom");
    boot();
    assert.strictEqual(read(path.join(staged, "libgstdtsdec.so")), "rom libgstdtsdec.so");
    assert.strictEqual(refreshes(), 3);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

/* Try anyway on LG libraries that are not the analysed builds: init_4.4.sh lets dtsddp run
 * on them while the user's marker is there. The kernel check is not the user's to lift. */
test("init_4.4.sh takes untested LG libraries only with the Try anyway marker, never another kernel", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var run = path.join(r, "run/dts25"), gc = path.join(r, "tmp/gstcool.conf");
  var marker = path.join(r, INSTALLED, "dts25/4.4/try-untested-libs");
  var log = path.join(r, INSTALLED, "log/hd-4.4.log");
  var GSTCOOL = "[rank]\ndecproxy=300\n";
  var lib = function (name) { return path.join(r, "usr/lib", name); };
  var names = ["gstreamer-1.0/libgstlxaudiosink.so", "gstreamer-1.0/libgstlxaudiodec.so", "liblxa.so.2.0.0"];
  var boot = function () {
    fs.rmSync(log, {force: true});
    write(gc, GSTCOOL);
    var res = sh('sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
    return {sink: fs.existsSync(path.join(run, "sink-ok")), ddp: fs.existsSync(path.join(run, "ddp-ok")),
      ranked: /dtsddp=310/.test(fs.readFileSync(gc, "utf8")), log: fs.existsSync(log) ? fs.readFileSync(log, "utf8") : ""};
  };
  try {
    exe(path.join(tv.bin, "sha256sum"), '[ -f "$1" ] || exit 1; printf "%s  %s\\n" "$(cat "$1")" "$1"');
    names.forEach(function (name) { write(lib(name), "other-" + name.length); });
    var s = boot();
    assert.deepStrictEqual([s.sink, s.ddp, s.ranked], [false, false, false]);
    assert.match(s.log, /HD refused: untested LG sink build/);
    write(marker, "");
    s = boot();
    assert.deepStrictEqual([s.sink, s.ddp, s.ranked], [true, true, true], "the user's Try anyway");
    assert.match(s.log, /DTS-HD tried anyway on untested LG libraries/);
    assert.match(s.log, /earc_route: loaded/, "the module loads as it does on analysed libraries");
    // A library that is not there has nothing to try.
    fs.unlinkSync(lib(names[2]));
    s = boot();
    assert.deepStrictEqual([s.sink, s.ddp], [true, false]);
    write(lib(names[2]), "other");
    // Another kernel, after the restart a firmware update takes (/run starts empty): refused
    // before the lists, and the marker changes nothing.
    fs.rmSync(run, {recursive: true, force: true});
    exe(path.join(tv.bin, "uname"), "echo 4.4.84-230.kcl4tv.6");
    s = boot();
    assert.deepStrictEqual([s.sink, s.ddp], [false, false]);
    assert.match(s.log, /refused: kernel 4\.4\.84-230\.kcl4tv\.6/);
    assert.doesNotMatch(s.log, /earc_route:/, "no module load on a kernel nobody analysed");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// A CX has its own earc_route build, which has only run in QEMU: it loads only for Full-rate.
test("init_4.4.sh on a CX: dtsddp with Try anyway, its own kernel module only with Full-rate", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var gc = path.join(r, "tmp/gstcool.conf"), params = path.join(r, "sys/module/earc_route/parameters");
  var log = path.join(r, INSTALLED, "log/hd-4.4.log");
  var dir = path.join(r, INSTALLED, "dts25/4.4"), app = path.join(r, APP_DIR, "payload/4.4");
  var boot = function () {
    var res = sh('sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
    return fs.readFileSync(log, "utf8");
  };
  try {
    exe(path.join(tv.bin, "uname"), "echo 4.4.84-219.jcl4tvmr.6");
    exe(path.join(tv.bin, "sha256sum"), '[ -f "$1" ] || exit 1; printf "%s  %s\\n" "$(cat "$1")" "$1"');
    ["gstreamer-1.0/libgstlxaudiosink.so", "gstreamer-1.0/libgstlxaudiodec.so", "liblxa.so.2.0.0"].forEach(function (name) {
      write(path.join(r, "usr/lib", name), "cx " + name);
    });
    write(path.join(dir, "try-untested-libs"), "");
    // The app ships both builds; the C1's, staged by an older app, goes.
    ["earc_route-4.4.ko", "earc_route-4.4-cx.ko"].forEach(function (f) { write(path.join(app, f), "app " + f); });
    write(path.join(dir, "earc_route-4.4.ko"), "old C1 build");
    write(path.join(params, "es_out"), "0\n");
    write(gc, "[rank]\ndecproxy=300\n");
    var text = boot();
    assert.ok(fs.existsSync(path.join(r, "run/dts25/ddp-ok")));
    assert.match(fs.readFileSync(gc, "utf8"), /^dtsddp=310$/m);
    assert.doesNotMatch(fs.readFileSync(gc, "utf8"), /^truehdddp=/m, "no Full-rate -> no earc_route -> no truehdddp rank");
    assert.match(text, /DTS-HD tried anyway on untested LG libraries/);
    assert.doesNotMatch(text, /refused|earc_route:/);
    assert.strictEqual(fs.readFileSync(path.join(params, "es_out"), "utf8"), "0\n", "Full-rate left alone");
    assert.strictEqual(fs.readFileSync(path.join(dir, "earc_route-4.4-cx.ko"), "utf8"), "app earc_route-4.4-cx.ko", "the CX's own build is staged");
    assert.ok(!fs.existsSync(path.join(dir, "earc_route-4.4.ko")), "the C1's build is not, so the loader finds one");
    write(path.join(dir, "hbr"), "");
    fs.rmSync(path.join(r, "sys/module/earc_route"), {recursive: true});
    assert.match(boot(), /earc_route: loaded/, "Full-rate loads the CX's module");
    write(path.join(params, "es_out"), "0\n");
    assert.match(boot(), /high bitrate set/, "and sets it up once it is there");
    assert.ok(!fs.existsSync(path.join(dir, "earc_route-4.4.ko")));
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

test("C1 DTS-HD's second press writes the libraries marker after the kernel check; off and Remove drop it", function () {
  var MARKER = "$DTS_HOME/dts25/4.4/try-untested-libs";
  var tried = service.hd44Steps(true, true), plain = service.hd44Steps(true);
  assert.strictEqual(spawnSync("sh", ["-n"], { input: tried, encoding: "utf8" }).status, 0);
  var write_ = tried.indexOf(': > "' + MARKER + '"');
  assert.ok(write_ > tried.indexOf('case "$(uname -r)" in'), "after the kernel check");
  assert.ok(write_ < tried.lastIndexOf('sh "' + HD44_INIT + '"'), "before init_4.4.sh reads it");
  assert.ok(plain.includes('rm -f "' + MARKER + '"') && !plain.includes(': > "' + MARKER + '"'), "a press without Try anyway drops it");
  assert.ok(service.cxUninstall().includes('"${DTS_HOME:?}/dts25/4.4"'), "Remove");
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hd44-try-off-")));
  var dir = path.join(r, INSTALLED, "dts25/4.4");
  try {
    ["enabled", "try-untested-libs"].forEach(function (f) { write(path.join(dir, f), ""); });
    assert.strictEqual(sh(underRoot(service.hd44Steps(false), r)).status, 0);
    assert.strictEqual(fs.existsSync(path.join(dir, "try-untested-libs")), false, "DTS-HD off");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// A C1 tester pressed Turn off and then Apply, and DTS-HD stayed off until they picked it again (#151).
test("Turn off stops DTS-HD but keeps the choice for the next Turn on, except a tried one", function () {
  var line = service.cxDisable().split("\n").filter(function (l) { return l.indexOf("HD44=stop") >= 0; });
  assert.strictEqual(line.length, 1);
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hd44-keep-"))), dir = path.join(r, INSTALLED, "dts25/4.4");
  var turnOff = function () {
    fs.rmSync(path.join(r, "stopped"), {force: true});
    assert.strictEqual(sh('log() { :; }\nDTS_HOME="' + path.join(r, INSTALLED) + '"\n' + line[0]).status, 0);
    assert.strictEqual(fs.readFileSync(path.join(r, "stopped"), "utf8"), "stop\n");
    return ["enabled", "hbr", "try-untested-libs"].filter(function (f) { return fs.existsSync(path.join(dir, f)); });
  };
  try {
    ["enabled", "hbr"].forEach(function (f) { write(path.join(dir, f), ""); });
    write(path.join(dir, "init_4.4.sh"), 'echo "$HD44" > "' + r + '/stopped"\n');
    assert.deepStrictEqual(turnOff(), ["enabled", "hbr"]);
    write(path.join(dir, "try-untested-libs"), "");
    assert.deepStrictEqual(turnOff().filter(function (f) { return f !== "hbr"; }), []);
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

test("setHd44Passthrough runs on a CX, and turning it off there names no kernel module", async function () {
  var ran = [];
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: "cx-armv7-gst114", probes: {}}); },
    rootExec: function (cmd) { ran.push(cmd); return Promise.resolve({stdout: "DDP=1\nOK\n", stderr: ""}); },
    logActionResult: function () {}
  });
  var call = function (payload) { return new Promise(function (resolve) { m.handlers.setHd44Passthrough({payload: payload, respond: resolve}); }); };
  assert.match((await call({enabled: true, tryUntested: true})).summary, /^DTS-HD on \(experimental\)/);
  assert.ok(ran[0].includes(': > "$DTS_HOME/dts25/4.4/try-untested-libs"'));
  assert.strictEqual((await call({enabled: false})).summary, "DTS-HD off: DTS is decoded again.");
});

test("setHd44Passthrough passes the libraries opt-in to the steps", async function () {
  var ran = [];
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: "webos6-armel-gst116", probes: {}}); },
    rootExec: function (cmd) { ran.push(cmd); return Promise.resolve({stdout: "DDP=1\nOK\n", stderr: ""}); },
    logActionResult: function () {}
  });
  var call = function (payload) { return new Promise(function (resolve) { m.handlers.setHd44Passthrough({payload: payload, respond: resolve}); }); };
  await call({enabled: true, tryUntested: true});
  await call({enabled: true});
  assert.ok(ran[0].includes(': > "$DTS_HOME/dts25/4.4/try-untested-libs"'));
  assert.ok(!ran[1].includes(': > "$DTS_HOME/dts25/4.4/try-untested-libs"'));
});

test("init_4.4.sh ranks truehdddp only with ddp-ok, ddp-test != 0 and hbr, and HD44=stop clears it", function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var gc = path.join(r, "tmp/gstcool.conf");
  var hbr = path.join(r, INSTALLED, "dts25/4.4/hbr");
  var marker = path.join(r, INSTALLED, "dts25/4.4/ddp-test");
  var GSTCOOL = "[buffering]\nlow=1\n\n[rank]\ndecproxy=300\n";
  var libs = {
    "gstreamer-1.0/libgstlxaudiosink.so": "9b1e153f36dcca8d5cb6630a479c6be2ee48deaa319f18b29c5920cde26d929d",
    "gstreamer-1.0/libgstlxaudiodec.so": "d52533b5457d4e815e84ed13eb65e9862a9da81212a9b55230b35e8d7c64f02e",
    "liblxa.so.2.0.0": "356c47d1567d3c0ebd7eabd9e9d6a8dcb4ba9c4679085d3cfc69c2f412ac737e",
  };
  var boot = function (env) {
    var res = sh((env || "") + ' sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
  };
  try {
    exe(path.join(tv.bin, "sha256sum"), 'printf "%s  %s\\n" "$(cat "$1")" "$1"');
    Object.keys(libs).forEach(function (name) { write(path.join(r, "usr/lib", name), libs[name]); });
    write(gc, GSTCOOL);
    boot();
    assert.ok(!fs.readFileSync(gc, "utf8").includes("truehdddp="), "no hbr marker -> no truehdddp rank");
    write(hbr, "");
    boot();
    var withThd = GSTCOOL.replace("[rank]\n", "[rank]\ntruehdddp=310\ndtsddp=310\ndtsdec=300\n");
    assert.strictEqual(fs.readFileSync(gc, "utf8"), withThd, "C1 + hbr + ddp-ok ranks truehdddp=310");
    boot();
    assert.strictEqual(fs.readFileSync(gc, "utf8"), withThd, "ranked only once");
    write(gc, GSTCOOL);
    write(marker, "0\n");
    boot();
    assert.ok(!fs.readFileSync(gc, "utf8").includes("truehdddp="), "ddp-test=0 skips truehdddp");
    write(gc, GSTCOOL);
    write(marker, "2\n");
    exe(path.join(tv.bin, "uname"), "echo 4.4.84-219.jcl4tvmr.6");
    fs.unlinkSync(hbr);
    boot();
    assert.ok(!fs.readFileSync(gc, "utf8").includes("truehdddp="), "a CX without Full-rate has no earc_route, so no truehdddp");
    assert.ok(fs.readFileSync(gc, "utf8").includes("dtsddp=310"), "CX still ranks dtsddp=310");
    write(gc, GSTCOOL);
    write(hbr, "");
    boot();
    assert.strictEqual(fs.readFileSync(gc, "utf8"), withThd, "a CX with Full-rate loads earc_route and ranks truehdddp");
    write(gc, withThd);
    boot("HD44=stop");
    assert.strictEqual(fs.readFileSync(gc, "utf8"), GSTCOOL, "HD44=stop removes truehdddp too");
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

// A CX tester's Full-rate plays started as noise, silence or Dolby Surround until a jump (#86).
// Once a play runs, the boot script fully stops LG's eARC output and starts it again.
function routeTv() {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-route-")));
  var log = path.join(r, "earc-route.log"), calls = path.join(r, "calls");
  var src = fs.readFileSync(path.join(ROOT, "webos25/restore/init_4.4.sh"), "utf8");
  var fns = src.slice(src.indexOf("hd44_restart_earc() {"), src.indexOf("hd44_record_route() {"));
  assert.ok(fns.includes("hd44_route_tick() {"));
  exe(path.join(r, "bin/sleep"), 'echo "sleep $1" >> "' + calls + '"');
  // LG's controls. fail-NAME holds how many writes of that control LG still refuses.
  exe(path.join(r, "bin/amixer"), 'n=${3#name=Sndout }\ncase "$2" in\n' +
    'cget) [ "$n" = "MainAudio Output" ] || exit 1; echo "  ; type=INTEGER,access=rw------,values=2,min=0,max=12,step=0"; echo "  : values=$(cat "' + r + '/main")" ;;\n' +
    'cset) echo "$n $4" >> "' + calls + '"; f="' + r + '/fail-$n"; [ -f "$f" ] || exit 0; k=$(cat "$f"); [ "$k" -gt 0 ] || exit 0; echo $((k - 1)) > "$f"; exit 1 ;;\nesac');
  write(path.join(r, "main"), "1,0\n");
  write(path.join(r, "lgroute.log"), "");
  return {
    r: r,
    // params LEASE ES_CH sets the module's parameters; armed, playing and stopped add dtsddp's lines.
    sh: function (steps) {
      fs.rmSync(calls, {force: true});
      var res = sh('set -u\nRUN="' + r + '" PARAMS="' + r + "/parameters\" ROUTE_SEEN='' PLAY_SEEN=''\n" + fns +
        'L="$RUN/lgroute.log"\nmkdir -p "$PARAMS"\nparams() { echo "$1" > "$PARAMS/lease"; echo "$2" > "$PARAMS/es_ch"; }\n' +
        'armed() { echo "$1 ddp: armed on ADEC0, mode 2" >> "$L"; }\nplaying() { echo "$1 ddp: eARC output 2,5,0,0,0 (PLAYING)" >> "$L"; }\n' +
        'stopped() { echo "t ddp: stopped after 9 groups" >> "$L"; }\ntick() { hd44_route_tick; }\n' + steps,
        {PATH: path.join(r, "bin") + ":" + process.env.PATH});
      assert.strictEqual(res.status, 0, res.stderr);
      assert.strictEqual(res.stderr, "");
      return fs.existsSync(calls) ? fs.readFileSync(calls, "utf8").trim().split("\n") : [];
    },
    log: function () {
      return fs.existsSync(log) ? fs.readFileSync(log, "utf8").trim().split("\n").map(function (l) { return l.replace(/^\d\d:\d\d:\d\d /, "").trim(); }) : [];
    }
  };
}
test("init_4.4.sh stops LG's eARC output, waits and starts it again, once per Full-rate play", function () {
  var tv = routeTv();
  try {
    assert.deepStrictEqual(tv.sh("params 1 8; tick; armed a; tick"), [], "not before the play starts");
    assert.deepStrictEqual(tv.sh("params 1 8; playing a; tick; tick; playing a; tick"),
      ["sleep 1", "Disconnect 32,1,0", "sleep 0.5", "Connect 32,1,0"], "once, not again after a seek");
    assert.deepStrictEqual(tv.log(), ["es_ch=8 lease=1", "es_ch=8 lease=1", "eARC restarted"]);
    assert.deepStrictEqual(tv.sh("params 1 8; armed b; playing b; stopped; tick"), [], "a play that stopped");
    assert.deepStrictEqual(tv.sh("params 1 0; armed c; playing c; tick"), [], "not at the normal rate");
    assert.deepStrictEqual(tv.sh("params 0 8; tick"), [], "not without the lease");
  } finally { fs.rmSync(tv.r, {recursive: true, force: true}); }
});
// A CX tester's Denon changed mode several times at each start (#86).
test("init_4.4.sh leaves eARC alone when LG's player started it after earc_route's stop, and restarts it otherwise", function () {
  var tv = routeTv(), quiet = path.join(tv.r, "parameters/quiet");
  try {
    write(quiet, "2\n");
    assert.deepStrictEqual(tv.sh("params 1 8; armed a; playing a; tick; tick"), ["sleep 1"]);
    assert.deepStrictEqual(tv.log(), ["es_ch=8 lease=1 quiet=2", "eARC started once, by LG's player"]);
    write(quiet, "1\n");
    assert.deepStrictEqual(tv.sh("params 1 8; armed b; playing b; tick"),
      ["sleep 1", "Disconnect 32,1,0", "sleep 0.5", "Connect 32,1,0"], "still stopped");
  } finally { fs.rmSync(tv.r, {recursive: true, force: true}); }
});
test("init_4.4.sh never leaves eARC disconnected when LG refuses a step or DTS-HD is turned off meanwhile", function () {
  var tv = routeTv();
  try {
    write(path.join(tv.r, "fail-Connect"), "2\n");
    assert.deepStrictEqual(tv.sh("params 1 8; armed a; playing a; tick").slice(1),
      ["Disconnect 32,1,0", "sleep 0.5", "Connect 32,1,0", "sleep 0.5", "Connect 32,1,0", "sleep 0.5", "Connect 32,1,0"]);
    assert.strictEqual(tv.log().pop(), "eARC restarted");
    write(path.join(tv.r, "fail-Disconnect"), "1\n");
    assert.deepStrictEqual(tv.sh("params 1 8; armed b; playing b; tick").slice(1), ["Disconnect 32,1,0"]);
    assert.strictEqual(tv.log().pop(), "eARC not restarted: LG did not disconnect it");
    write(path.join(tv.r, "main"), "16,0\n");
    assert.deepStrictEqual(tv.sh("params 1 8; armed c; playing c; tick"), ["sleep 1"]);
    assert.strictEqual(tv.log().pop(), "eARC not restarted: LG's main audio is 16,0");
    // HD44=stop ends the recorder with TERM: during the wait it must still connect.
    write(path.join(tv.r, "main"), "1,0\n");
    exe(path.join(tv.r, "bin/sleep"), 'echo "sleep $1" >> "' + tv.r + '/calls"; [ "$1" = 1 ] || kill -TERM "$PPID"');
    assert.deepStrictEqual(tv.sh("trap 'exit 0' TERM; params 1 8; armed d; playing d; tick").slice(-2), ["sleep 0.5", "Connect 32,1,0"]);
  } finally { fs.rmSync(tv.r, {recursive: true, force: true}); }
});
test("init_4.4.sh keeps earc_route's counters each time they move during a play, the last 80 lines", function () {
  var tv = routeTv();
  try {
    tv.sh("tick; params 0 0; tick");
    assert.deepStrictEqual(tv.log(), [], "no module, then no play");
    tv.sh("i=100; while [ $i -lt 190 ]; do params $i 0; tick; tick; i=$((i + 1)); done");
    assert.strictEqual(tv.log().length, 80);
    assert.strictEqual(tv.log()[79], "es_ch=0 lease=189");
  } finally { fs.rmSync(tv.r, {recursive: true, force: true}); }
});

test("init_4.4.sh starts the route recorder on a CX only, and HD44=stop ends it",
    {skip: !fs.existsSync("/proc/self/stat") && "needs Linux /proc"}, function () {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r;
  var pid = path.join(r, "run/dts25/recorder.pid");
  var run = function (prefix) {
    var res = sh((prefix || "") + 'sh "' + tv.init + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
    assert.strictEqual(res.status, 0, res.stderr);
  };
  var waitFor = function (file) {
    for (var i = 0; i < 30 && !fs.existsSync(file); i++) spawnSync("sleep", ["0.1"]);
    return fs.existsSync(file);
  };
  try {
    run();
    assert.ok(waitFor(path.join(r, "run/dts25/watcher.pid")), "the watcher started, so a recorder would have too");
    assert.ok(!fs.existsSync(pid), "no recorder on a C1");
    exe(path.join(tv.bin, "uname"), "echo 4.4.84-219.jcl4tvmr.6");
    run();
    assert.ok(waitFor(pid), "a CX starts one");
    run("HD44=stop ");
    assert.ok(!fs.existsSync(pid));
  } finally { fs.rmSync(r, {recursive: true, force: true}); }
});

/* A C1 idles with its PCM renderer at metadata type 4, and with DTS-HD on a plain DTS track reached a
 * Pioneer as PCM: init_dts.sh's guard (#48) follows a file this dtsdec does not write. So init_4.4.sh
 * has its own, which follows lgroute.log. The renderer is renderer-tv.js's. */
function rendererTv(kernel, before) {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r, script = tv.init, log = path.join(r, "run/dts25/lgroute.log");
  var body = fs.readFileSync(script, "utf8").split("/proc/aaudio").join(r + "/proc/aaudio");
  // Without Linux's /proc/self/stat (macOS) the watcher gets a pid no process has.
  if (!fs.existsSync("/proc/self/stat")) {
    write(path.join(r, "proc/self-stat"), "999999 (sh) S\n");
    body = body.replace(/\/proc\/self\/stat/g, path.join(r, "proc/self-stat"));
  }
  write(script, body, 0o755);
  exe(path.join(tv.bin, "usleep"), "exec sleep 0.1");
  if (kernel) exe(path.join(tv.bin, "uname"), "echo " + kernel);
  var read = function (f) { return fs.existsSync(path.join(r, f)) ? fs.readFileSync(path.join(r, f), "utf8") : null; };
  var t = {
    r: r, ren: aaudio(r),
    route: function (line) { fs.appendFileSync(log, "14:46:31.442 " + line + "\n"); },
    // As dtsdec logs it: gstdtsdec.c's line, then the gate's.
    ask: function (name) { t.route(CORE); t.route("dts: waiting for LG's sound renderer #" + name); },
    ok: function () { return read("run/dts25/renderer-ok"); },
    log: function () { return read(INSTALLED + "/log/hd-4.4.log") || ""; },
    answered: function (name) { until(function () { return "no answer to " + name + "\n" + t.log(); }, function () { return t.ok() === name + "\n"; }); },
    logged: function (re) { until(function () { return "no " + re + " in\n" + t.log(); }, function () { return re.test(t.log()); }); },
    settle: function () { sh("sleep 0.6"); },
    boot: function (env) {
      var res = sh((env || "") + ' sh "' + script + '"', {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: ""});
      assert.strictEqual(res.status, 0, res.stderr);
    },
    done: function () {
      fs.rmSync(path.join(r, INSTALLED, "dts25/4.4/enabled"), {force: true});
      t.ren.done();
      if (t.old) t.old.done();
      sh("sleep 0.5");
      fs.rmSync(r, {recursive: true, force: true});
    }
  };
  fs.mkdirSync(path.dirname(log), {recursive: true});
  t.ask("1.1");
  if (before) before(t);
  t.boot();
  sh("sleep 1");
  return t;
}
var CORE = "dts: HD route not armed, core only";
var KERNELS = {C1: "", CX: "4.4.84-219.jcl4tvmr.6"};

test("init_4.4.sh's noise guard opens no file that makes the audio DSP print", function () {
  var t = rendererTv();
  try {
    t.ask("4242.1");
    t.settle();
    t.boot("HD44=stop");
    sh("sleep 3");
    assert.deepStrictEqual(t.ren.printed(), []);
  } finally { t.done(); }
});

Object.keys(KERNELS).forEach(function (kind) {
  test("init_4.4.sh on a " + kind + ": dtsdec gets its answer only once the PCM renderer has taken type 0", function () {
    var t = rendererTv(KERNELS[kind]);
    try {
      assert.strictEqual(t.ren.cmd(), "", "acted on a play from before the watcher started");
      t.ren.hold();
      t.ask("4242.1");
      t.settle();
      assert.strictEqual(t.ok(), "", "answered before the renderer took the order");
      assert.strictEqual(t.ren.take(), ZERO);
      t.answered("4242.1");
      t.logged(/PCM renderer at metadata type 0 for DTS/);
    } finally { t.done(); }
  });
});

test("init_4.4.sh sets the PCM renderer's type for a DTS core only, and puts nothing back", function () {
  var t = rendererTv();
  try {
    ["ddp: armed on ADEC1, mode 2", "dts: HD, whole 8192-byte frames", "dts: not a 48 kHz DTS core, decoding"].forEach(t.route);
    t.settle();
    assert.strictEqual(t.ren.cmd(), "", "acted without a DTS core on PCM");
    t.ask("4242.1");
    t.answered("4242.1");
    assert.strictEqual(t.ren.cmd(), ZERO);
    t.ren.clear();
    t.boot("HD44=stop");
    t.settle();
    assert.strictEqual(t.ren.cmd(), "", "wrote again");
  } finally { t.done(); }
});

test("init_4.4.sh sets the type for a player that still runs an older dtsdec, which gives no name", function () {
  var t = rendererTv();
  try {
    t.route("dts: 4096-byte core period too long for HD, core only");
    until("not set at the start of a DTS core", function () { return t.ren.cmd() === ZERO; });
  } finally { t.done(); }
});

test("init_4.4.sh still answers after lgroute_log empties its file at 64 KB", function () {
  var t = rendererTv(), log = path.join(t.r, "run/dts25/lgroute.log");
  try {
    fs.appendFileSync(log, new Array(1200).join("14:46:31.442 ddp: ES buffer, 24576 bytes, f8724e1f00150180\n"));
    assert.ok(fs.statSync(log).size > 65536);
    t.settle();
    assert.strictEqual(t.ren.cmd(), "");
    // As freopen "w" does it: the same file, emptied.
    fs.writeFileSync(log, "14:46:32.001 " + CORE + "\n");
    t.ask("4242.1");
    t.answered("4242.1");
    t.ask("4242.2");
    t.answered("4242.2");
  } finally { t.done(); }
});

test("init_4.4.sh doesn't answer while LG's own decoder may raise the type, or without a renderer that takes it", function () {
  var t = rendererTv();
  try {
    t.ren.decoder("dec_mp3", true);
    t.ask("4242.1");
    t.logged(/WARN LG's decoder dsp0\/dec_mp3\/02750001\/ is open, so DTS is decoded/);
    assert.strictEqual(t.ok(), "");
    assert.strictEqual(t.ren.cmd(), "");
    // dtsdec has given up by now.
    t.route("dts: LG's sound renderer was not confirmed ready, decoding");
    t.settle();
    t.ren.decoder("dec_mp3", false);
    t.settle();
    assert.strictEqual(t.ok() + t.ren.cmd(), "", "acted for a stream that is decoded");
    // LG sets 0 for AC-3 and E-AC-3 and 1 for AAC, which are both safe.
    t.ren.decoder("dec_ddp", true);
    t.ren.decoder("dec_heaac", true);
    t.ask("4242.2");
    t.answered("4242.2");
    t.ren.refuse();
    t.ask("4242.3");
    t.logged(/WARN LG's PCM renderer did not take the order, so DTS is decoded/);
    t.ren.gone();
    t.ask("4242.4");
    t.logged(/WARN LG's PCM renderer was not found, so DTS is decoded/);
    assert.strictEqual(t.ok(), "4242.2\n");
  } finally { t.done(); }
});

// Enable after an update: the older guard never answers, and must not get to put the old type back.
test("init_4.4.sh takes the place of an older version's noise guard, which puts nothing back", function () {
  var t = rendererTv("", function (t) { t.old = oldGuard(t.r, path.join(t.r, "run/dts25/renderer.pid")); });
  try {
    assert.ok(!t.old.left().includes(t.old.pid), "the older guard still runs");
    t.ask("4242.1");
    t.answered("4242.1");
    assert.strictEqual(t.old.restored(), false);
  } finally { t.done(); }
});

/* restore/cx-dts-test.sh on a CX with the app installed and LG's analysed libraries. */
function cxTestTv(sound) {
  var tv = hd44Tv("busybox before 1.30"), r = tv.r, ren = aaudio(r);
  var payload = path.join(r, APP_DIR, "payload/4.4");
  var dir = path.join(r, INSTALLED, "dts25/4.4");
  var paths = function (s) { return s.split("/proc/aaudio").join(r + "/proc/aaudio"); };
  var init = paths(fs.readFileSync(tv.init, "utf8"));
  var script = paths(fs.readFileSync(path.join(ROOT, "webos25/restore/cx-dts-test.sh"), "utf8"))
    .replace(/\/var\/lib\/webosbrew|\/run\/dts25|\/media\/developer\/apps\/usr\/palm|\/usr\/palm/g, function (p) { return r + p; });
  if (!fs.existsSync("/proc/self/stat")) {
    write(path.join(r, "proc/self-stat"), "999999 (sh) S\n");
    fs.mkdirSync(path.join(r, "proc/999999"));
    init = init.replace(/\/proc\/self\/stat/g, path.join(r, "proc/self-stat"));
    script = script.replace('"/proc/$P"', '"' + r + '/proc/$P"');
  }
  fs.rmSync(dir, {recursive: true});
  write(path.join(payload, "init_4.4.sh"), init);
  write(path.join(payload, "libgstdtsdec.so"), "dtsdec-4.4");
  write(path.join(r, "var/lib/webosbrew/init.d/restore_dts"), "");
  write(path.join(r, INSTALLED, "cx/init_dts.sh"), "");
  write(path.join(r, "cx-dts-test.sh"), script);
  exe(path.join(tv.bin, "uname"), "echo 4.4.84-219.jcl4tvmr.6");
  exe(path.join(tv.bin, "timeout"), '[ "$1" = -t ] || exit 1; shift; exec perl -e \'alarm shift; exec @ARGV\' "$@"');
  exe(path.join(tv.bin, "usleep"), "exec sleep 0.1");
  exe(path.join(tv.bin, "luna-send"), 'case "$*" in *getSystemSettings*) echo \'{"settings":{' + sound + '}}\' ;; esac; case "$1" in -i) exec sleep 2 ;; esac');
  exe(path.join(tv.bin, "sha256sum"), 'printf "%s  %s\\n" "$(cat "$1")" "$1"');
  write(path.join(r, "usr/lib/gstreamer-1.0/libgstlxaudiosink.so"), "d2eb5895a546a7fd91149fc219c51b61d1e04f7eb36752ffc045aa1e6220d213");
  write(path.join(r, "usr/lib/gstreamer-1.0/libgstlxaudiodec.so"), "ae11095d4496f65037ce9a36dae913e09f3249519e201f7cfb4a3905434c2c6f");
  write(path.join(r, "usr/lib/liblxa.so.2.0.0"), "2a4c910631c84070956746961aeac605700feed9f446832285b62919e624bb1f");
  return {
    r: r, dir: dir, payload: payload, ren: ren,
    run: function (args, input) {
      var env = Object.assign({}, process.env, {PATH: tv.bin + ":" + process.env.PATH, GST_REGISTRY_1_0: "", SECONDS_TO_WATCH: "2"});
      return spawnSync("sh", ["-c", 'sh "' + r + '/cx-dts-test.sh" ' + (args || "")], {input: input === undefined ? "\n" : input, encoding: "utf8", env: env});
    },
    done: function () { ren.done(); fs.rmSync(r, {recursive: true, force: true}); }
  };
}
var CX_ARC = '"soundOutput":"external_arc","soundOutputDigital":"passThrough"';

test("cx-dts-test.sh sends plain DTS only with the noise guard running, then turns it all off", function () {
  var t = cxTestTv(CX_ARC);
  try {
    // What dtsdec would see during the watch. The guard sleeps with it too, also while ddp-test goes away.
    exe(path.join(t.r, "bin/sleep"), 'd="' + t.dir + '"; [ -f "$d/enabled" ] && [ -f "' + t.r + '/run/dts25/renderer.pid" ] && cp "$d/ddp-test" "' + t.r + '/seen.$$" 2>/dev/null && mv "' + t.r + '/seen.$$" "' + t.r + '/seen"; exec /bin/sleep "$@"');
    var res = t.run();
    assert.strictEqual(res.status, 0, res.stdout + res.stderr);
    assert.match(res.stdout, /renderer is there[\s\S]*LOWEST volume[\s\S]*NOW PLAY[\s\S]*Turned off/);
    assert.strictEqual(fs.readFileSync(path.join(t.r, "seen"), "utf8"), "0\n", "plain DTS, not DTS-HD");
    ["enabled", "ddp-test"].forEach(function (f) { assert.ok(!fs.existsSync(path.join(t.dir, f)), f + " left behind"); });
    assert.ok(!fs.existsSync(path.join(t.r, INSTALLED + "/dts25/passthrough")));
    // Reading the renderer's status or prop has the audio DSP print, which has crashed one.
    assert.deepStrictEqual(t.ren.printed(), []);
  } finally { t.done(); }
});

test("cx-dts-test.sh turns nothing on when noise can't be ruled out", function () {
  var gone = cxTestTv(CX_ARC), older = cxTestTv(CX_ARC), oldInit = path.join(older.payload, "init_4.4.sh");
  gone.ren.gone();
  write(oldInit, fs.readFileSync(oldInit, "utf8").split("renderer-ok").join("x"));
  [
    [gone, /renderer was not found/],
    [older, /an older noise guard\. Update DTS Enabler/],
    [cxTestTv('"soundOutput":"external_arc","soundOutputDigital":"auto"'), /Pass Through first/],
    [cxTestTv('"soundOutput":"tv_speaker","soundOutputDigital":"passThrough"'), /not HDMI ARC or optical/]
  ].forEach(function (c) {
    try {
      var res = c[0].run();
      assert.strictEqual(res.status, 1, res.stdout);
      assert.match(res.stdout, c[1]);
      assert.ok(!fs.existsSync(c[0].dir), "touched the TV");
    } finally { c[0].done(); }
  });
  // A guard that does not start.
  var t = cxTestTv(CX_ARC);
  try {
    var init = path.join(t.payload, "init_4.4.sh");
    write(init, fs.readFileSync(init, "utf8").replace("( hd44_watch_renderer )", "( : )"));
    var res = t.run();
    assert.strictEqual(res.status, 1, res.stdout);
    assert.match(res.stdout, /noise guard did not start/);
    assert.ok(!fs.existsSync(path.join(t.dir, "enabled")));
    assert.ok(!fs.existsSync(path.join(t.r, INSTALLED + "/dts25/passthrough")));
  } finally { t.done(); }
});
