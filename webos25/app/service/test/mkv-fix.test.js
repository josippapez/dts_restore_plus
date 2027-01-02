"use strict";

/* "Smoother MKV films": the TV's own MKV reader, patched from the table. The scripts run for
 * real under a temp root, with a made-up reader and a made-up table entry. LG's files are
 * private and never in the tests. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var crypto = require("node:crypto");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var h = require("./helpers");
var mkv = require("../lib/mkv-fix");
var dvCleanup = require("../lib/dv-mkv").dvCleanup;
var dvSteps = require("../lib/dv-mkv").dvSteps;
var wifiCleanup = require("../lib/wifi-check").wifiCleanup;

var APP = "media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler";
var DIR = APP + "/installed/mkv", LIB = "usr/lib/gstreamer-1.0/libgstmatroska.so";
var HOOK = "var/lib/webosbrew/init.d/restore_dts_mkv";
var PATHS = /\/run\/dtsc1|\/var\/lib\/webosbrew|\/media\/developer|\/usr\/lib\/|\/proc\/|\/tmp\/dtsenabler\.log/g;

var TABLE = require("../lib/mkv-readers.json").readers.slice();
function sha(b) { return crypto.createHash("sha256").update(b).digest("hex"); }
// Zeros, 0xff, "%" and a backslash: what a shell's printf could get wrong.
var STOCK = Buffer.concat([Buffer.from("LG's MKV reader 0123456789"), Buffer.alloc(16)]);
var PATCHED = Buffer.from(STOCK);
var EDITS = [[2, Buffer.from([0, 255, 37, 92])], [30, Buffer.from([1, 2, 3, 4, 5, 6])]].map(function (e) {
  var old = STOCK.slice(e[0], e[0] + e[1].length).toString("hex");
  e[1].copy(PATCHED, e[0]);
  return [e[0], old, e[1].toString("hex")];
});
var ENTRY = {sha256: sha(STOCK), size: STOCK.length, patchedSha256: sha(PATCHED), edits: EDITS};

function useTable(entry) { mkv.MKV_READERS.length = 0; mkv.MKV_READERS.push(entry); }
useTable(ENTRY);

function tv(t) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-mkv-"))), bin = path.join(r, "bin");
  t.after(function () { fs.rmSync(r, {recursive: true, force: true}); useTable(ENTRY); });
  var p = function (f) { return path.join(r, f); };
  var mounts = p("proc/mounts"), lg = STOCK, when = new Date("2025-03-04T05:06:07Z");
  function boot() {
    fs.rmSync(p("binds"), {recursive: true, force: true});
    fs.rmSync(p(LIB), {force: true});
    h.write(p(LIB), lg, 0o755);
    fs.utimesSync(p(LIB), when, when);
    h.write(mounts, "");
  }
  boot();
  h.exe(path.join(bin, "mount"), 's=; t=; for a in "$@"; do s=$t; t=$a; done; [ -f "$s" ] && [ -f "$t" ] || exit 1\n' +
    'mkdir -p "' + p("binds") + '"; mv "$t" "' + p("binds") + '/lib"; ln "$s" "$t"; echo "$s $t bind 0 0" >> "' + mounts + '"');
  h.exe(path.join(bin, "umount"), 'for a in "$@"; do t=$a; done; grep -q " $t " "' + mounts + '" || exit 1\n' +
    ': > "' + mounts + '"; rm -f "$t"; mv "' + p("binds") + '/lib" "$t"');
  h.exe(path.join(bin, "sha256sum"), 'exec /usr/bin/shasum -a 256 "$1"');
  h.exe(path.join(bin, "killall"), "exit 0");
  h.exe(path.join(bin, "pidof"), "exit 1");
  // The links guard sleeps 60 s. It ends at once unless a test lets it run, fast.
  h.exe(path.join(bin, "sleep"), 'if [ "$1" = 60 ]; then [ -e "' + p("fast") + '" ] || exit 1; exec /bin/sleep 0.02; fi; exec /bin/sleep "$@"');
  fs.mkdirSync(p("tmp"));
  fs.mkdirSync(p(APP), {recursive: true});
  function map(s) { return s.replace(PATHS, function (x) { return r + x; }); }
  var env = {PATH: bin + ":" + process.env.PATH};
  var self = {
    p: p,
    has: function (f) { return fs.existsSync(p(f)); },
    linked: function () { try { return fs.lstatSync(p(HOOK)).isSymbolicLink(); } catch (e) { return false; } },
    read: function (f) { return fs.readFileSync(p(f)); },
    run: function (script) {
      // The boot script the on script writes holds the same paths, in base64.
      var res = h.sh(map(script.replace(/BOOT=([A-Za-z0-9+\/=]+)/g, function (m, b) {
        return "BOOT=" + Buffer.from(map(Buffer.from(b, "base64").toString()), "utf8").toString("base64");
      })), env);
      assert.equal(res.status, 0, res.stderr);
      return res.stdout;
    },
    update: function (bytes) { lg = bytes; },
    restart: function () {
      boot();
      if (!fs.existsSync(p(HOOK))) return;
      var res = h.sh('"' + p(HOOK) + '"', env);
      assert.equal(res.status, 0, "a hook that fails turns off every other one: " + res.stderr);
    },
    status: function () {
      var out = {};
      self.run(mkv.mkvStatusProbe()).split("\n").forEach(function (l) { var m = /^(\w+)=(.*)$/.exec(l); if (m) out[m[1]] = m[2]; });
      return out;
    },
    on: function () { return self.read(LIB).equals(PATCHED); },
    stock: function () { return self.read(LIB).equals(lg) && fs.readFileSync(mounts, "utf8") === ""; }
  };
  return self;
}

test("the app removed while the TV is on takes the MKV boot hook with it, after a restart too", function (t) {
  [false, true].forEach(function (restarted) {
    var f = tv(t);
    if (!restarted) h.write(f.p("fast"), "");
    f.run(mkv.mkvSteps(true));
    if (restarted) { h.write(f.p("fast"), ""); fs.rmSync(f.p("run"), {recursive: true, force: true}); f.restart(); }
    fs.rmSync(f.p(APP), {recursive: true});
    var end = Date.now() + 5000;
    while (f.linked() && Date.now() < end) Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 50);
    assert.equal(f.linked(), false, restarted ? "started by the boot script" : "started by the switch");
  });
});

test("on binds a patched copy with LG's mode and time, and off leaves nothing", function (t) {
  var f = tv(t);
  assert.deepEqual(f.status(), {MKV_ON: "0", MKV_ACTIVE: "0", MKV_FOREIGN: "0", MKV_SHA: ENTRY.sha256});
  var was = fs.statSync(f.p(LIB));
  assert.equal(f.run(mkv.mkvSteps(true)), "OK\n");
  assert.ok(f.on());
  var now = fs.statSync(f.p(LIB));
  assert.equal(now.size, was.size);
  assert.equal(now.mode, was.mode);
  assert.equal(Math.floor(now.mtimeMs / 1000), Math.floor(was.mtimeMs / 1000));
  assert.equal(fs.readlinkSync(f.p(HOOK)), f.p(DIR + "/boot.sh"));
  assert.deepEqual(f.status(), {MKV_ON: "1", MKV_ACTIVE: "1", MKV_FOREIGN: "0", MKV_SHA: ENTRY.sha256});
  // Again, with ours already mounted: LG's file is read from under it.
  assert.equal(f.run(mkv.mkvSteps(true)), "OK\n");
  assert.ok(f.on());
  assert.equal(f.run(mkv.mkvSteps(false)), "OK\n");
  assert.ok(f.stock());
  assert.equal(f.linked(), false);
  assert.equal(f.has(DIR), false);
});

test("a reader that isn't in the table is refused, and so is an entry that doesn't add up", function (t) {
  var f = tv(t);
  f.update(Buffer.from("another firmware's reader"));
  f.restart();
  assert.equal(f.run(mkv.mkvSteps(true)), "ERROR=unknown\n");
  assert.ok(f.stock());
  assert.equal(f.linked() || f.has(DIR), false);
  f.update(STOCK);
  f.restart();
  [{size: 1}, {patchedSha256: sha(Buffer.from("x"))}, {edits: [[0, "0000", "1111"]]}].forEach(function (wrong) {
    useTable(Object.assign({}, ENTRY, wrong));
    assert.equal(f.run(mkv.mkvSteps(true)), "ERROR=patch\n", JSON.stringify(wrong));
    assert.ok(f.stock());
    assert.equal(f.linked() || f.has(DIR), false);
  });
});

test("something else mounted over the reader is refused and left alone", function (t) {
  var f = tv(t);
  h.write(f.p("other.so"), "someone else's reader");
  f.run('mount -n --bind "' + f.p("other.so") + '" /usr/lib/gstreamer-1.0/libgstmatroska.so');
  assert.equal(f.run(mkv.mkvSteps(true)), "ERROR=mounted\n");
  assert.equal(f.status().MKV_FOREIGN, "1");
  assert.equal(f.run(mkv.mkvSteps(false)), "OK\n");
  assert.equal(f.read(LIB).toString(), "someone else's reader");
});

test("the boot hook applies it again, and does nothing after a firmware update, a half-written copy or app removal", function (t) {
  var f = tv(t);
  f.run(mkv.mkvSteps(true));
  f.restart();
  assert.ok(f.on());
  fs.writeFileSync(f.p(DIR + "/libgstmatroska.so.new"), "half");   // ignored
  var copy = f.read(DIR + "/libgstmatroska.so");
  fs.unlinkSync(f.p(DIR + "/libgstmatroska.so"));
  fs.writeFileSync(f.p(DIR + "/libgstmatroska.so"), copy.slice(0, 5));
  f.restart();
  assert.ok(f.stock(), "a copy cut short is never mounted");
  fs.writeFileSync(f.p(DIR + "/libgstmatroska.so"), copy);
  f.update(Buffer.from("new firmware's reader"));
  f.restart();
  assert.ok(f.stock(), "another reader: nothing is mounted");
  assert.equal(f.status().MKV_ON, "1");
  f.update(STOCK);
  fs.rmSync(f.p(APP), {recursive: true});
  f.restart();
  assert.ok(f.stock());
});

test("leftovers of a power cut don't stop the next on", function (t) {
  var f = tv(t);
  h.write(f.p(DIR + "/libgstmatroska.so.new"), "half");
  h.write(f.p(DIR + "/boot.sh.new"), "half");
  h.write(f.p(HOOK + ".new"), "half");
  assert.equal(f.run(mkv.mkvSteps(true)), "OK\n");
  assert.ok(f.on());
  assert.equal(f.has(DIR + "/libgstmatroska.so.new") || f.has(HOOK + ".new"), false);
});

test("after an update to webOS 26 the leftover is cleaned up, and the app's own reader stays", function (t) {
  var f = tv(t);
  f.run(mkv.mkvSteps(true));
  f.update(Buffer.from("webOS 26 reader"));
  f.restart();
  // The webOS 25 profile's own reader, bound over LG's.
  h.write(f.p("ours25.so"), "the app's reader");
  f.run('mount -n --bind "' + f.p("ours25.so") + '" /usr/lib/gstreamer-1.0/libgstmatroska.so');
  assert.equal(f.run("set -u\n" + mkv.mkvCleanup()), "");
  assert.equal(f.read(LIB).toString(), "the app's reader");
  assert.equal(f.linked() || f.has(DIR), false);
});

test("the cleanup also takes our bind off, after the app was installed again", function (t) {
  var f = tv(t);
  f.run(mkv.mkvSteps(true));
  fs.rmSync(f.p(DIR), {recursive: true});
  assert.equal(f.run(mkv.mkvCleanup()), "");
  assert.ok(f.stock());
});

function service(profile, stdout, seen) {
  return h.loadService({
    detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
    rootExec: function (c) { seen.push(c); return Promise.resolve({stdout: stdout, stderr: ""}); },
    logActionResult: function () {}, logDiagnostic: function () {}
  });
}
function call(s, method, payload) {
  return new Promise(function (resolve) { s.handlers[method]({payload: payload || {}, respond: resolve}); });
}

test("only TVs that keep LG's reader are offered it", async function () {
  for (var profile of ["webos25-armel-gst124", "cx-armv7-gst114", "webos6-armel-gst116", "webos22-o22-gst118", "webos22-o22-c2-diagnostic"]) {
    var seen = [], r = await call(service(profile, "OK\n", seen), "setMkvFix", {enabled: true});
    assert.equal(r.returnValue, false, profile);
    assert.equal(seen.length, 0);
    assert.equal(mkv.mkvEligible(profile, {}), false);
  }
  for (var native of ["native-dts", "native-dts-gated", "webos22-w22h-diagnostic", "webos23-w23h-diagnostic", "webos23-w23o-diagnostic", "unknown-gst1.18-x"]) {
    var status = await call(service(native, "MKV_ON=0\nMKV_ACTIVE=0\nMKV_FOREIGN=0\nMKV_SHA=" + ENTRY.sha256 + "\n", []), "status");
    assert.deepEqual([status.mkvFixShow, status.mkvFixSupported, status.mkvFixRequested], [true, true, false], native);
  }
  assert.equal(mkv.mkvEligible("native-dts", {C2_OWNED: "1"}), false);
});

test("Remove turns it off on a TV with nothing else of ours, and other profiles clean it up first", async function () {
  var seen = [], r = await call(service("native-dts", "OK\n", seen), "uninstall");
  assert.equal(r.returnValue, true, r.errorText);
  // Remove takes the Wi-Fi check too. Turn on and Turn off leave it alone.
  assert.equal(seen[0], wifiCleanup() + "\n(\n" + dvSteps(false) + "\n)\n" + mkv.mkvSteps(false));
  for (var action of ["enable", "disable", "uninstall"]) {
    seen = [];
    await call(service("webos25-armel-gst124", "OK\n", seen), action);
    assert.ok(seen[0].indexOf(mkv.mkvCleanup()) === 0, action);
    assert.ok(seen[0].indexOf(dvCleanup(action === "uninstall")) > 0, action);
    assert.equal(seen[0].indexOf(wifiCleanup()) > 0, action === "uninstall", action);
  }
  var uninstall = fs.readFileSync(path.join(h.ROOT, "webos25/restore/uninstall.sh"), "utf8");
  assert.match(uninstall, /rm -f \/var\/lib\/webosbrew\/init\.d\/restore_dts_mkv/);
});

test("the table's entries add up", function () {
  assert.ok(TABLE.length);
  TABLE.forEach(function (e) {
    assert.match(e.sha256 + e.patchedSha256, /^[0-9a-f]{128}$/);
    assert.ok(e.tvs);
    var end = 0;
    e.edits.slice().sort(function (a, b) { return a[0] - b[0]; }).forEach(function (d) {
      assert.match(d[1] + d[2], /^([0-9a-f]{2})+$/);
      assert.equal(d[1].length, d[2].length);
      assert.ok(d[0] >= end && d[0] + d[1].length / 2 <= e.size, "edits don't overlap or grow the file");
      end = d[0] + d[1].length / 2;
    });
  });
});
