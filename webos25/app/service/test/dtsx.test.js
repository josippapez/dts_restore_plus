"use strict";
/* DTS:X opt-in (issue #51): arccontroller preloads libearcdtsx.so through its env file.
 * The switch's shell runs against a temp root, with systemctl and pidof stubbed: a
 * restart "loads" the library when the env file names it and the file exists. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var h = require("./helpers");

var ENV = "/var/systemd/system/env/arccontroller.env";
var STATE = "/run/dts25/earcdtsx";
var APP = "/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler";
var DEST = APP + "/installed/dts25";
var LIB = DEST + "/libearcdtsx.so";
var MAT = DEST + "/earc-mat";

function tv() {
  var root = fs.mkdtempSync(path.join(os.tmpdir(), "dts-dtsx-"));
  var bin = path.join(root, "bin");
  h.write(path.join(root, APP, "payload/webos25/libearcdtsx.so"), "hook");
  h.write(path.join(root, "proc/1234/maps"), "00010000-00020000 r-xp /usr/sbin/arccontroller\n");
  h.exe(path.join(bin, "pidof"), "echo 1234");
  h.exe(path.join(bin, "systemctl"), [
    'R="$DTSX_ROOT"',
    'case "$1" in',
    '  show) [ -n "${NO_ENVFILE:-}" ] && { echo EnvironmentFiles=; exit 0; }; echo "EnvironmentFiles=$R' + ENV + ' (ignore_errors=yes)" ;;',
    '  restart) echo restart >> "$R/restarts"',
    '    if [ -z "${NO_LOAD:-}" ] && grep -q "$R' + LIB + '" "$R' + ENV + '" 2>/dev/null && [ -f "$R' + LIB + '" ]; then',
    '      echo "00030000-00040000 r-xp $R' + LIB + '" > "$R/proc/1234/maps"',
    '      mkdir -p "$R/run/dts25"; echo "${VERDICT:-dtsx 5f5401->5f5403}" > "$R' + STATE + '"',
    // Like the library: a second line while the MAT flag is there.
    '      [ -f "$R' + MAT + '" ] && echo "mat 677f00->677f01" >> "$R' + STATE + '"',
    '    else echo "00010000-00020000 r-xp /usr/sbin/arccontroller" > "$R/proc/1234/maps"; fi ;;',
    'esac'].join("\n"));
  return {root: root, bin: bin,
    file: function (p) { return path.join(root, p); },
    read: function (p) { try { return fs.readFileSync(path.join(root, p), "utf8"); } catch (e) { return null; } },
    restarts: function () { var t = this.read("restarts"); return t ? t.trim().split("\n").length : 0; },
    run: function (script, env) {
      script = (h.HOME_PRELUDE + "\n" + script).replace(/\/var\/|\/run\/|\/proc\/|\/media\/developer\/apps\/usr\/palm|\/usr\/palm/g, function (p) { return root + p; });
      var r = h.sh(script, Object.assign({PATH: bin + ":" + process.env.PATH, DTSX_ROOT: root}, env || {}));
      assert.equal(r.status, 0, r.stderr);
      var kv = {};
      r.stdout.split("\n").forEach(function (l) { var i = l.indexOf("="); if (i > 0) kv[l.slice(0, i)] = l.slice(i + 1); });
      return kv;
    }};
}

test("Turn on stages the library, writes arccontroller's env file and restarts it", function () {
  var t = tv();
  var kv = t.run(h.service.dtsxSteps(true));
  assert.equal(kv.ERROR, undefined);
  assert.equal(t.read(ENV), "LD_PRELOAD=" + t.root + LIB + "\n");
  assert.equal(fs.readlinkSync(t.file(ENV)), t.file(DEST + "/arccontroller.env"), "the env file goes away with the app");
  assert.equal(t.read(LIB), "hook");
  assert.equal(t.restarts(), 1);
  assert.deepEqual([kv.DTSX_UNIT, kv.DTSX_ENV, kv.DTSX_HOOKED, kv.DTSX_STATE], ["1", "ours", "1", "dtsx 5f5401->5f5403"]);
});

test("Turn on does not restart an arccontroller that already has the hook", function () {
  var t = tv();
  t.run(h.service.dtsxSteps(true));
  var kv = t.run(h.service.dtsxSteps(true));
  assert.equal(t.restarts(), 1);
  assert.equal(kv.DTSX_HOOKED, "1");
});

test("Turn on leaves an env file that isn't ours alone", function () {
  var t = tv();
  h.write(t.file(ENV), "LD_PRELOAD=/usr/lib/other.so\n");
  var kv = t.run(h.service.dtsxSteps(true));
  assert.equal(kv.ERROR, "other");
  assert.equal(t.read(ENV), "LD_PRELOAD=/usr/lib/other.so\n");
  assert.equal(t.restarts(), 0);
  assert.equal(kv.DTSX_ENV, "other");
});

test("Turn on refuses where arccontroller reads no env file", function () {
  var t = tv();
  var kv = t.run(h.service.dtsxSteps(true), {NO_ENVFILE: "1"});
  assert.equal(kv.ERROR, "unit");
  assert.equal(t.read(ENV), null);
  assert.equal(kv.DTSX_UNIT, "0");
});

test("Turn on takes the env file back out when arccontroller does not load the library", function () {
  var t = tv();
  var kv = t.run(h.service.dtsxSteps(true), {NO_LOAD: "1"});
  assert.equal(kv.ERROR, "load");
  assert.equal(t.read(ENV), null);
  assert.equal(t.restarts(), 2);
});

test("Turn off removes our env file and library and restarts arccontroller", function () {
  var t = tv();
  t.run(h.service.dtsxSteps(true));
  var kv = t.run(h.service.dtsxSteps(false));
  assert.equal(t.read(ENV), null);
  assert.equal(t.read(LIB), null);
  assert.equal(fs.existsSync(t.file(DEST)), false);
  assert.equal(t.restarts(), 2);
  assert.deepEqual([kv.DTSX_ENV, kv.DTSX_HOOKED], ["none", "0"]);
});

test("Turn off takes out the plain env file of a release up to 2.113, and a link into a folder that is gone", function () {
  var t = tv();
  h.write(t.file(ENV), "LD_PRELOAD=/var/lib/webosbrew/dts25/libearcdtsx.so\n");
  t.run(h.service.dtsxSteps(false));
  assert.equal(t.read(ENV), null);
  fs.symlinkSync("/gone/installed/dts25/arccontroller.env", t.file(ENV));
  t.run(h.service.dtsxSteps(false));
  assert.throws(function () { fs.lstatSync(t.file(ENV)); });
});

test("Turn off leaves an env file that isn't ours alone", function () {
  var t = tv();
  h.write(t.file(ENV), "LD_PRELOAD=/usr/lib/other.so\n");
  t.run(h.service.dtsxSteps(false));
  assert.equal(t.read(ENV), "LD_PRELOAD=/usr/lib/other.so\n");
  assert.equal(t.restarts(), 0);
});

test("Uninstall turns DTS:X off before it removes the library's folder", function () {
  var u = h.service.w25Uninstall();
  var off = u.indexOf("then rm -f " + ENV + "; fi");
  assert.ok(off > 0);
  assert.ok(off < u.indexOf('rm -rf "$APPBASE/installed/dts25"'));
});

function answer(stdout) {
  var s = h.loadService({rootExec: function () { return Promise.resolve({stdout: stdout}); }});
  return new Promise(function (resolve) { s.handlers.setDtsx({payload: {enabled: true}, respond: resolve}); });
}

test("setDtsx says what the receiver's list now says", async function () {
  var on = "DTSX_UNIT=1\nDTSX_ENV=ours\nDTSX_HOOKED=1\n";
  var r = await answer(on + "DTSX_STATE=dtsx 5f5401->5f5403\n");
  assert.equal(r.returnValue, true);
  assert.match(r.summary, /lists DTS:X now/);
  r = await answer(on + "DTSX_STATE=off: the receiver lists no DTS-HD\n");
  assert.equal(r.returnValue, true);
  assert.match(r.summary, /lists no DTS-HD/);
  // The hook only sets a bit on an existing DTS-HD descriptor, so with none it changes
  // nothing whatever the override says; the summary says which switch to use instead.
  assert.match(r.summary, /adds no DTS:X bit/);
  assert.match(r.summary, /My receiver plays DTS-HD anyway/);
  assert.doesNotMatch(r.summary, /nothing to change/);
  r = await answer(on + "DTSX_STATE=off: the receiver lists no DTS-HD\nRX_PLAYS_DTSHD=1\n");
  assert.match(r.summary, /no DTS:X bit to set/);
  assert.match(r.summary, /still goes to it/);
  r = await answer("ERROR=other\nDTSX_UNIT=1\nDTSX_ENV=other\nDTSX_HOOKED=0\n");
  assert.equal(r.returnValue, false);
  assert.match(r.summary, /isn't the app's/);
});

test("a tester's report lists the MAT flag file the eARC hook reads (issue #104)", function () {
  var hdr = fs.readFileSync(path.join(h.ROOT, "webos25/restore/src/earcdtsx.h"), "utf8");
  assert.ok(hdr.includes('#define EARCDTSX_MAT_FLAG "earc-mat"'));
  var report = fs.readFileSync(path.join(h.ROOT, "webos25/restore/report-tv.sh"), "utf8");
  assert.match(report, /^D=\$H\/dts25$/m);
  assert.match(report, /^for f in passthrough .*\bearc-mat\b[^;]*; do$/m);
});

test("Dolby Atmos for HDMI devices needs the DTS:X hook loaded (issue #104)", function () {
  var t = tv();
  var kv = t.run(h.service.earcMatSteps(true));
  assert.equal(kv.ERROR, "dtsx");
  assert.equal(t.read(MAT), null);
  assert.equal(t.restarts(), 0);
});

test("Dolby Atmos for HDMI devices writes the flag and restarts arccontroller so the hook reads it", function () {
  var t = tv();
  t.run(h.service.dtsxSteps(true));
  var kv = t.run(h.service.earcMatSteps(true));
  assert.equal(kv.ERROR, undefined);
  assert.equal(t.read(MAT), "");
  assert.equal(t.restarts(), 2);
  assert.deepEqual([kv.EARC_MAT, kv.EARC_MAT_STATE, kv.DTSX_STATE, kv.DTSX_HOOKED],
    ["1", "mat 677f00->677f01", "dtsx 5f5401->5f5403", "1"]);

  kv = t.run(h.service.earcMatSteps(false));
  assert.equal(t.read(MAT), null);
  assert.equal(t.restarts(), 3);
  assert.deepEqual([kv.EARC_MAT, kv.EARC_MAT_STATE, kv.DTSX_HOOKED], ["0", "", "1"]);
});

test("Turning DTS:X off takes the MAT flag with it, so its folder still goes", function () {
  var t = tv();
  t.run(h.service.dtsxSteps(true));
  t.run(h.service.earcMatSteps(true));
  var kv = t.run(h.service.dtsxSteps(false));
  assert.equal(t.read(MAT), null);
  assert.equal(fs.existsSync(t.file(DEST)), false);
  assert.equal(kv.EARC_MAT, "0");
});

function matAnswer(want, stdout) {
  var s = h.loadService({rootExec: function () { return Promise.resolve({stdout: stdout}); }});
  return new Promise(function (resolve) { s.handlers.setEarcMat({payload: {enabled: want}, respond: resolve}); });
}

test("setEarcMat says whether HDMI devices see Dolby Atmos now", async function () {
  var on = "DTSX_UNIT=1\nDTSX_ENV=ours\nDTSX_HOOKED=1\nDTSX_STATE=dtsx 5f5401->5f5403\nEARC_MAT=1\n";
  var r = await matAnswer(true, on + "EARC_MAT_STATE=mat 677f00->677f01\n");
  assert.deepEqual([r.returnValue, r.earcMatRequested, r.earcMatState], [true, true, "mat 677f00->677f01"]);
  assert.match(r.summary, /can pick Dolby Atmos now/);
  r = await matAnswer(true, on + "EARC_MAT_STATE=mat: the receiver lists no TrueHD\n");
  assert.match(r.summary, /lists no TrueHD/);
  r = await matAnswer(true, "ERROR=dtsx\nDTSX_HOOKED=0\nEARC_MAT=0\n");
  assert.equal(r.returnValue, false);
  assert.match(r.summary, /Turn on DTS:X to the receiver first/);
  r = await matAnswer(false, "DTSX_HOOKED=1\nEARC_MAT=0\n");
  assert.equal(r.returnValue, true);
  assert.match(r.summary, /receiver's own TrueHD entry/);
});
