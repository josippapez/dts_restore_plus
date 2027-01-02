"use strict";

/* Dolby Vision in MKV films on webOS 22 to 24 (lib/dv-mkv.js). The scripts run for real under a temp
 * root, with a gst-inspect that writes a list the way GStreamer does: the first plugin of a name wins. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var h = require("./helpers");
var c2tv = require("./c2-tv").tv;
var dv = require("../lib/dv-mkv");
var mkv = require("../lib/mkv-fix");
var V = require("../../js/view.js");

var REG = "mnt/flash/data/gst_1_0_registry.arm.bin", LG = "usr/lib/gstreamer-1.0", HOOK = "var/lib/webosbrew/init.d/restore_dts_dv";
var HOME = h.INSTALLED + "/dv", PLUGIN = h.APP_DIR + "/payload/dv-118/libgstdovifel.so", READER = h.APP_DIR + "/payload/c1/libgstmatroska.so";
var P7 = "run/dts25/p7-dv", FEL = "run/dts25/fel", LIST = "run/dts25/dv/registry.bin";
var PATHS = /\/run\/|\/var\/lib\/webosbrew|\/media\/developer|\/usr\/(?:lib|bin)\/|\/proc\/|\/sys\/|\/mnt\/flash|\/mnt\/lg\/|\/etc\/systemd\/|\/tmp\/dtsenabler\.log/g;
var OWN = "run/dts25/p7-own-rpu", NO_DECODER = "This TV's video decoder isn't one this works with.", NO_DV = "This TV has no Dolby Vision.";

function kvOf(text) {
  var out = {};
  text.split("\n").forEach(function (l) { var m = /^(\w+)=(.*)$/.exec(l); if (m) out[m[1]] = m[2]; });
  return out;
}
// The firmware files the scripts hash, and the hash each one has here.
function sums(dir, files) {
  return "case \"$1\" in " + Object.keys(files).map(function (f) { return f + ') echo "$(cat "' + dir + "/" + files[f] + '")  $1";;'; }).join(" ") +
    ' *) exec /usr/bin/shasum -a 256 "$1";; esac';
}

/* A TV that keeps LG's own DTS. */
function native(t) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-dv-"))), bin = path.join(r, "bin");
  t.after(function () { h.rmTree(r); });
  var p = function (f) { return path.join(r, f); };
  ["libgstmatroska.so", "libgstisomp4.so", "libgstdtsdec.so"].forEach(function (f) { h.write(p(LG + "/" + f), "LG's " + f); });
  h.write(p(LG + "/libgstlxvideodec.so"), "shvc-layer");
  h.write(p("usr/lib/librpu_m.so"), "rpu");
  h.write(p(PLUGIN), "our plugin");
  h.write(p(READER), "our reader");
  h.write(p("rpu.sha"), dv.DV_RPU[3]);
  h.write(p("vdec.sha"), dv.DV_VDEC[3][0]);
  function lgList() { return fs.readdirSync(p(LG)).sort().map(function (f) { return "\0" + p(LG + "/" + f) + "\0x"; }).join(""); }
  h.write(p(REG), lgList());
  h.exe(path.join(bin, "sha256sum"), sums(r, {"*librpu_m.so": "rpu.sha", "*vdec.bin": "vdec.sha"}));
  h.exe(p("usr/bin/gst-inspect-1.0"), [
    'if [ "$#" = 0 ]; then',
    '  [ -z "${SCAN_FAILS:-}" ] || exit 1',
    '  seen=" "; : > "$GST_REGISTRY_1_0"; IFS=:',
    '  for d in $GST_PLUGIN_PATH_1_0 "' + p(LG) + '"; do for f in "$d"/*.so; do [ -e "$f" ] || continue; b=${f##*/}',
    '    case "$seen" in *" $b "*) continue;; esac',
    '    [ "$b" != "${DROPS:-}" ] || continue',
    '    seen="$seen$b "; printf "\\0%s\\0x" "$f" >> "$GST_REGISTRY_1_0"; done; done; exit 0',
    'fi',
    '[ "$1" != "${CANNOT_LOAD:-}" ] || exit 1',
    'case $1 in dovifelparse) b=dovifel;; matroskademux) b=matroska;; qtdemux) b=isomp4;; esac',
    'grep -q "/libgst$b.so" "$GST_REGISTRY_1_0"'
  ].join("\n"));
  h.exe(path.join(bin, "killall"), 'echo "$*" >> "' + p("killed") + '"');
  h.exe(path.join(bin, "pidof"), "exit 1");
  h.exe(path.join(bin, "script"), 'case "$*" in *supportDolbyHDRContents*) cat "' + p("config") + '" 2>/dev/null;; esac');
  h.exe(path.join(bin, "sleep"), 'if [ "$1" = 60 ]; then [ -e "' + p("fast") + '" ] || exit 1; exec /bin/sleep 0.02; fi; exec /bin/sleep "$@"');
  fs.mkdirSync(p("tmp"));
  var binds = h.bindStack(r, bin, p(REG));
  function map(s) { return s.replace(PATHS, function (x) { return r + x; }); }
  var self = {
    p: p, binds: binds,
    has: function (f) { return fs.existsSync(p(f)); },
    read: function (f) { return fs.readFileSync(p(f), "utf8"); },
    linked: function () { try { return fs.lstatSync(p(HOOK)).isSymbolicLink(); } catch (e) { return false; } },
    env: function (extra) { return Object.assign({PATH: bin + ":" + process.env.PATH, APPBASE: p(h.APP_DIR), GST_REGISTRY_1_0: p(REG)}, extra); },
    run: function (script, extra) {
      // The boot script is written from base64.
      var res = h.sh(map(script.replace(/echo ([A-Za-z0-9+\/=]{200,}) \| base64/g, function (m, b) {
        return "echo " + Buffer.from(map(Buffer.from(b, "base64").toString()), "utf8").toString("base64") + " | base64";
      })), self.env(extra));
      assert.equal(res.status, 0, res.stderr);
      assert.equal(res.stderr, "");
      return res.stdout;
    },
    restart: function (extra) {
      while (binds.count()) h.sh('umount "' + p(REG) + '"', self.env());
      h.rmTree(p("run"));
      if (!fs.existsSync(p(HOOK))) return;
      var env = self.env(extra);
      // The Homebrew Channel's hooks run without the player's variables.
      delete env.GST_REGISTRY_1_0; delete env.APPBASE;
      var res = h.sh('unset GST_REGISTRY_1_0 APPBASE; "' + p(HOOK) + '"', env);
      assert.equal(res.status, 0, "a hook that fails turns off every other one: " + res.stderr);
    },
    status: function () { return kvOf(self.run(dv.dvStatusProbe())); },
    list: function () { return self.read(REG).split("\0").filter(function (x) { return x[0] === "/"; }).map(function (x) { return path.relative(r, x); }).sort(); },
    stock: function () {
      assert.equal(self.read(REG), lgList(), "LG's own list");
      assert.equal(binds.count(), 0);
      [P7, FEL, OWN].forEach(function (f) { assert.equal(self.has(f), false, f); });
    },
    gone: function () { self.stock(); assert.equal(self.linked(), false); assert.equal(self.has(HOME), false); }
  };
  return self;
}

test("root only scans LG's folders, whatever a process or LG's list names", function (t) {
  var f = native(t), evil = f.p("home/app/evil.so");
  h.write(evil, "evil");
  // A process with the player's name and a list of its own, and the same variable in our environment.
  h.write(f.p("home/app/list.bin"), "\0" + evil + "\0x");
  h.write(f.p("proc/77/environ"), "GST_REGISTRY_1_0=" + f.p("home/app/list.bin") + "\0");
  h.exe(f.p("bin/pidof"), "echo 77");
  assert.equal(f.run(dv.dvSteps(true), {GST_REGISTRY_1_0: f.p("home/app/list.bin")}), "OK\n");
  assert.equal(f.list().some(function (x) { return /evil/.test(x); }), false);
  assert.equal(f.read("home/app/list.bin"), "\0" + evil + "\0x");
  f.run(dv.dvSteps(false));
  // A plugin in LG's list from somewhere else: nothing is changed.
  fs.appendFileSync(f.p(REG), "\0" + evil + "\0x");
  assert.match(f.run(dv.dvSteps(true)), /^ERROR=The new plugin list differs/m);
  // LG's own setting wins over the built-in folders.
  h.write(f.p("etc/systemd/system.conf.d/81-ums.conf"), "DefaultEnvironment=GST_PLUGIN_PATH_1_0=" + f.p(LG) + ":" + f.p("home/app") + "\n");
  assert.equal(f.run(dv.dvSteps(true)), "OK\n");
  assert.equal(f.list().indexOf("home/app/evil.so") >= 0, true);
});

test("on puts both plugins in front of LG's in the player's list, and off leaves LG's own", function (t) {
  var f = native(t);
  assert.deepEqual(f.status(), {DV_LIB: "1", DV_MKV: "0", DV_MKV_LIVE: "0", DV_NO: "", DV_FEL_NO: "", DV_FEL: "0", DV_FEL_LIVE: "0"});
  assert.equal(f.run(dv.dvSteps(true)), "OK\n");
  assert.deepEqual(f.list(), ["run/dts25/dv/libgstdovifel.so", "run/dts25/dv/libgstmatroska.so",
    LG + "/libgstdtsdec.so", LG + "/libgstisomp4.so", LG + "/libgstlxvideodec.so"]);
  assert.equal(f.read("run/dts25/dv/libgstmatroska.so"), "our reader");
  assert.equal(fs.statSync(f.p(LIST)).mode & 0o777, 0o644, "LG's player isn't root");
  assert.deepEqual([f.has(P7), f.has(FEL), f.has(OWN)], [true, false, false], "one layer until the other switch is on");
  assert.deepEqual([f.status().DV_MKV, f.status().DV_MKV_LIVE], ["1", "1"]);
  // Again, over our own list.
  assert.equal(f.run(dv.dvSteps(true)), "OK\n");
  assert.equal(f.binds.count(), 1);
  f.restart();
  assert.deepEqual([f.binds.count(), f.has(P7), f.list().length], [1, true, 5]);
  assert.match(f.read("tmp/dtsenabler.log"), /\[dts-dv .*\] on$/m);
  assert.equal(f.run(dv.dvSteps(false)), "OK\n");
  f.gone();
  f.restart();
  f.stock();
});

test("Full Dolby Vision tells the plugin which decoder the TV has, and needs the other switch", function (t) {
  var f = native(t);
  assert.equal(f.run(dv.dvFelSteps(true)), "ERROR=Turn on Dolby Vision in MKV films first.\n");
  f.run(dv.dvSteps(true));
  [[3, "", "3"], [4, "", "n"], [0, "", "2"], [0, "N", "3"], [0, "Y", "2"], [2, "", "3"]].forEach(function (c) {
    h.write(f.p("vdec.sha"), dv.DV_VDEC[c[0]][0]);
    if (c[1]) h.write(f.p(f.run('echo "' + require("../lib/cx-constants").C1_LITE_MODEL + '"').trim().slice(f.p("").length)), c[1] + "\n");
    assert.equal(f.run(dv.dvFelSteps(true)), "DV_FEL=1\nDV_FEL_LIVE=1\n");
    assert.equal(f.read(FEL), c[2] + "\n", JSON.stringify(c));
  });
  f.restart();
  assert.equal(f.read(FEL), "3\n", "and again at the next start");
  assert.equal(f.run(dv.dvFelSteps(false)), "DV_FEL=0\nDV_FEL_LIVE=0\n");
  assert.equal(f.has(P7), true, "Dolby Vision itself stays");
  // A decoder nobody has looked at, and one without a second layer.
  h.write(f.p("vdec.sha"), "0".repeat(64));
  assert.match(f.run(dv.dvFelSteps(true)), /^ERROR=This TV's video decoder isn't one the app knows yet\./);
  h.write(f.p(LG + "/libgstlxvideodec.so"), "no layers");
  assert.equal(f.run(dv.dvFelSteps(true)), "ERROR=This TV's video decoder takes no second layer.\n");
  assert.equal(f.has(FEL), false);
  // Turned off together.
  h.write(f.p(LG + "/libgstlxvideodec.so"), "shvc-layer");
  h.write(f.p("vdec.sha"), dv.DV_VDEC[3][0]);
  f.run(dv.dvFelSteps(true));
  f.run(dv.dvSteps(false));
  f.gone();
});

test("whatever goes wrong, the TV keeps LG's own list, and the reason is told", function (t) {
  [[{CANNOT_LOAD: "dovifelparse"}, "This TV can't load the plugins (dovifelparse)."],
    [{CANNOT_LOAD: "qtdemux"}, "This TV can't load the plugins (qtdemux)."],
    [{DROPS: "libgstdtsdec.so"}, "The new plugin list differs in more than the new plugins."],
    [{DROPS: "libgstdovifel.so"}, "This TV can't load the plugins (dovifelparse)."]].forEach(function (c) {
    var f = native(t);
    assert.equal(f.run(dv.dvSteps(true), c[0]), "ERROR=" + c[1] + "\n");
    f.gone();
    // The same at a start, with the switch on from before: it stays on, and says so.
    f.run(dv.dvSteps(true));
    f.restart(c[0]);
    f.stock();
    assert.ok(f.read("tmp/dtsenabler.log").indexOf("off: " + c[1]) > 0);
    assert.deepEqual([f.status().DV_MKV, f.status().DV_MKV_LIVE], ["1", "0"]);
  });
});

test("with a Dolby Vision library nobody has checked the plugin converts the metadata itself", function (t) {
  var f = native(t);
  h.write(f.p("rpu.sha"), "f".repeat(64));
  assert.equal(f.status().DV_NO, "");
  f.run(dv.dvSteps(true));
  assert.deepEqual([f.read(OWN), f.has(P7)], ["base\n", true]);
  f.run(dv.dvFelSteps(true));
  assert.equal(f.read(OWN), "base\n");
  // An update brings one we know.
  h.write(f.p("rpu.sha"), dv.DV_RPU[3]);
  f.restart();
  assert.equal(f.has(OWN), false);
  h.write(f.p("rpu.sha"), "f".repeat(64));
  f.restart();
  f.run(dv.dvSteps(false));
  f.gone();
});

test("a TV without Dolby Vision, without LG's decoder or with an incomplete app is refused", function (t) {
  var f = native(t);
  h.write(f.p("config"), '{"configs": {"tv.config.supportDolbyHDRContents": false}, "returnValue": true}');
  assert.equal(f.status().DV_NO, NO_DV);
  assert.equal(f.run(dv.dvSteps(true)), "ERROR=" + NO_DV + "\n");
  f.gone();
  h.write(f.p("config"), '{"configs": {"tv.config.supportDolbyHDRContents": true}, "returnValue": true}');
  assert.equal(f.status().DV_NO, "");
  fs.rmSync(f.p("usr/lib/librpu_m.so"));
  assert.deepEqual([f.status().DV_LIB, f.status().DV_NO], ["0", NO_DECODER]);
  assert.equal(f.run(dv.dvSteps(true)), "ERROR=" + NO_DECODER + "\n");
  f.gone();
  h.write(f.p("usr/lib/librpu_m.so"), "rpu");
  fs.rmSync(f.p(PLUGIN));
  assert.equal(f.run(dv.dvSteps(true)), "ERROR=The app is incomplete. Install it again.\n");
  f.gone();
});

test("a list that something else replaced is left alone, by on and by off", function (t) {
  var f = native(t);
  h.write(f.p("other.bin"), f.read(REG) + "someone else's");
  h.sh('mount -n --bind "' + f.p("other.bin") + '" "' + f.p(REG) + '"', f.env());
  assert.equal(f.run(dv.dvSteps(true)), "ERROR=Something else on this TV has already replaced LG's list of plugins.\n");
  f.run(dv.dvCleanup(true));
  assert.deepEqual(f.binds.sources(), [f.p("other.bin")]);
  assert.equal(f.linked(), false);
});

test("the app removed while the TV is on: the boot hook goes, and the list keeps working until the restart", function (t) {
  var f = native(t);
  h.write(f.p("fast"), "");
  f.run(dv.dvSteps(true));
  h.rmTree(f.p(h.APP_DIR));
  var end = Date.now() + 5000;
  while (f.linked() && Date.now() < end) Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 50);
  assert.equal(f.linked(), false);
  f.list().forEach(function (x) { assert.ok(f.has(x), x); });
  f.restart();
  f.stock();
});

test("another mechanism's Enable, Turn off and Remove take the list away, and only Remove forgets the switches", function (t) {
  var f = native(t);
  f.run(dv.dvSteps(true));
  f.run(dv.dvCleanup(false));
  f.stock();
  assert.deepEqual([f.linked(), f.status().DV_MKV], [false, "1"]);
  f.run(dv.dvCleanup(true));
  f.gone();
});

/* --- a C2, G2 or CS, through the C2 engine's own list --- */

function c2(t) {
  var f = c2tv(), dir = f.dir, d = function (x) { return path.join(dir, x); };
  t.after(function () { h.rmTree(dir); });
  Object.assign(f.o, {dvhome: d("dv-home"), dvrun: d("dv-run"), dvplugin: d("plugin.so"), dvreader: d("reader.so"), dvrpu: d("librpu_m.so"),
    dvlxvdec: d("lxvideodec.so"), dvvdec: d("vdec.bin"), dvlite: d("lite"), dvp7: d("live/p7-dv"), dvlive: d("live/fel"), dvown: d("live/own")});
  h.write(f.o.dvplugin, "our plugin"); h.write(f.o.dvreader, "our reader"); h.write(f.o.dvrpu, "rpu");
  h.write(f.o.dvlxvdec, "shvc-layer"); h.write(f.o.dvvdec, "vdec");
  h.write(d("rpu.sha"), dv.DV_RPU[0]); h.write(d("vdec.sha"), dv.DV_VDEC[0][0]);
  var sum = fs.readFileSync(f.command("sha256sum"), "utf8").replace(/^#!.*\n/, "").trim();
  h.exe(f.command("sha256sum"), 'case "$1" in *librpu_m.so) echo "$(cat "' + d("rpu.sha") + '")  $1"; exit;; *vdec.bin) echo "$(cat "' + d("vdec.sha") + '")  $1"; exit;; esac\n' + sum);
  h.exe(f.command("script"), 'cat "' + d("config") + '" 2>/dev/null');
  // The scan also finds our two plugins.
  var inspect = fs.readFileSync(f.command("gst-inspect-1.0"), "utf8").replace(/^#!.*\n/, "").trim();
  h.exe(f.command("gst-inspect-1.0"), [
    'if [ "$1" = dovifelparse ]; then [ -z "${CANNOT_LOAD_DV:-}" ] || exit 1; grep -q "/libgstdovifel.so" "$GST_REGISTRY_1_0"; exit $?; fi',
    'if [ "$#" = 0 ]; then case ":${GST_PLUGIN_PATH_1_0:-}:" in *":' + f.o.dvrun + ':"*) [ -z "${DV_BREAKS_SCAN:-}" ] || exit 139; DV_FILES="' +
      f.o.dvrun + "/libgstdovifel.so " + f.o.dvrun + '/libgstmatroska.so";; esac; fi',
    "(", inspect, ")", "rc=$?",
    '[ "$#" != 0 ] || [ "$rc" != 0 ] || echo "${DV_FILES:-}" >> "$GST_REGISTRY_1_0"',
    "exit $rc"].join("\n"));
  f.dvmkv = function (on, env) { return h.run(f, h.service.c2Enable(false, f.o, {dvmkv: on}), env); };
  f.inList = function () { return fs.existsSync(f.registrySource) && /libgstdovifel/.test(fs.readFileSync(f.registrySource, "utf8")); };
  f.now = function () { return [fs.existsSync(path.join(f.o.dvhome, "mkv")), f.inList(), fs.existsSync(f.o.dvp7)]; };
  f.complete = function () { assert.equal(h.service.c2StatusBindsComplete(f.status()), true, "DTS stays complete"); };
  return f;
}

test("C2: the plugins join the list DTS already has, next to its own decoders", function (t) {
  var f = c2(t);
  assert.match(f.dvmkv(true).stdout, /^ERROR=Turn on DTS first\.$/m);
  h.ok(f.enable(), "enable");
  assert.deepEqual(f.now(), [false, false, false], "off by default");
  f.set(true);
  var r = f.dvmkv(true);
  assert.match(r.stdout, /^DV_REG=1$/m, r.stdout + r.stderr);
  assert.match(r.stdout, /^OK$/m);
  assert.deepEqual(f.now(), [true, true, true]);
  f.complete();
  assert.equal(f.status().THD_REG, "1", "TrueHD stays");
  h.write(path.join(f.o.dvhome, "fel"), "");
  fs.rmSync(path.dirname(f.o.dvp7), {recursive: true});
  r = f.boot();
  assert.match(r.stdout, /^DV_REG=1$/m, r.stdout);
  assert.deepEqual(f.now(), [true, true, true]);
  assert.equal(fs.readFileSync(f.o.dvlive, "utf8"), "2\n", "webOS 22 with the lite decoder");
  h.ok(f.dvmkv(false), "off");
  assert.deepEqual(f.now().concat(fs.existsSync(f.o.dvlive), fs.existsSync(f.o.dvhome)), [false, false, false, false, false]);
  f.complete();
});

test("C2: where the plugins don't work, DTS and its decoders go on without them", function (t) {
  [[{DV_BREAKS_SCAN: "1"}, null, "The media registry could not be built with it."], [{CANNOT_LOAD_DV: "1"}, null, "The media registry could not be built with it."],
    [{}, "no library", NO_DECODER]].forEach(function (c) {
    var f = c2(t);
    h.ok(f.enable(), "enable");
    f.set(true);
    f.dvmkv(true);
    if (c[1]) fs.rmSync(f.o.dvrpu);
    var r = f.boot(c[0]);
    assert.match(r.stdout, /^DV_REG=0$/m, r.stdout);
    assert.ok(r.stdout.indexOf("\nDV_SKIP=" + c[2] + "\n") > 0, r.stdout);
    assert.match(r.stdout, /^OK$/m);
    assert.deepEqual(f.now(), [true, false, false]);
    assert.equal(f.status().THD_REG, "1");
    f.complete();
  });
});

test("C2: Turn off and Remove end it, and the switch can go off while DTS is off", function (t) {
  var f = c2(t);
  h.ok(f.enable(), "enable");
  h.write(path.join(f.dir, "config"), '{"configs":{"tv.config.supportDolbyHDRContents":false}}');
  assert.match(f.dvmkv(true).stdout, /^ERROR=This TV has no Dolby Vision\.$/m);
  f.complete();
  fs.rmSync(path.join(f.dir, "config"));
  h.write(path.join(f.dir, "rpu.sha"), "f".repeat(64));
  f.dvmkv(true);
  assert.equal(fs.readFileSync(f.o.dvown, "utf8"), "base\n", "a 75UR91 on webOS 24");
  assert.match(h.run(f, h.service.c2Disable(false, f.o)).stdout, /^OK$/m);
  assert.deepEqual([fs.existsSync(path.join(f.o.dvhome, "mkv")), fs.existsSync(f.o.dvp7)], [true, false]);
  assert.match(f.dvmkv(false).stdout, /^OK$/m);
  assert.equal(fs.existsSync(f.o.dvhome), false);
});

/* --- the service and the screen --- */

function service(profile, probes, kv, seen) {
  return h.loadService({
    detectProfile: function () { return Promise.resolve({profile: profile, probes: probes}); },
    logActionResult: function () { return Promise.resolve(); },
    rootExec: function (script) { seen.push(script); return Promise.resolve({stdout: kv, stderr: "", returnValue: true}); }
  });
}
function call(s, method, payload) {
  return new Promise(function (resolve) { s.handlers[method]({payload: payload || {}, respond: resolve}); });
}
var PROBE = "DV_LIB=1\nDV_MKV=1\nDV_MKV_LIVE=1\nDV_NO=\nDV_FEL_NO=\nDV_FEL=1\nDV_FEL_LIVE=1\n";

test("only webOS 22 to 24 is asked, and only there the switches show", async function () {
  for (var c of [["native-dts", "1.18.5", true], ["webos22-o22-gst118", "1.18.2", true], ["webos25-armel-gst124", "1.24.0", false],
    ["c1-o20-gst116", "1.16.2", false], ["native-dts", "1.16.3", false], ["webos22-o22-c2-diagnostic", "1.18.2", false]]) {
    assert.equal(dv.dvEligible(c[0], {GST_VERSION: c[1]}), c[2], c.join(" "));
  }
  var seen = [], r = await call(service("native-dts", {GST_VERSION: "1.18.5"}, PROBE, seen), "status");
  assert.ok(seen.some(function (x) { return x.indexOf(dv.dvStatusProbe()) > 0 && x.indexOf(mkv.mkvStatusProbe()) > 0; }));
  assert.deepEqual([r.dvMkvShow, r.dvMkvRequested, r.dvMkvReady, r.dvFelRequested, r.dvFelReady, r.dvFelRefusal], [true, true, true, true, true, ""]);
  assert.equal(r.mkvFixShow, true);
  seen = [];
  r = await call(service("webos25-armel-gst124", {GST_VERSION: "1.24.0"}, "OK\n", seen), "setDvMkv", {enabled: true});
  assert.deepEqual([r.returnValue, seen.length], [false, 0]);
  r = await call(service("native-dts", {GST_VERSION: "1.18.5"}, "OK\n", seen), "setDvMkv", {enabled: true});
  assert.deepEqual([r.returnValue, seen[0] === dv.dvSteps(true)], [true, true]);
  seen = [];
  r = await call(service("native-dts", {GST_VERSION: "1.18.5"}, "DV_FEL=1\nDV_FEL_LIVE=1\n", seen), "setDvFel", {enabled: true});
  assert.deepEqual([r.returnValue, r.summary, seen[0] === dv.dvFelSteps(true)], [true, "Full Dolby Vision on, from the next video.", true]);
});

test("the switches on the screen: locked with the reason, and never locked while on", function () {
  function view(name, over) { return V[name](Object.assign({profile: "native-dts", verdict: "native", dvMkvShow: true, dvMkvRefusal: "", dvFelRefusal: ""}, over)); }
  function short(v) { return [v.show, v.checked, v.disabled, v.text, v.note]; }
  assert.deepEqual(short(view("dvMkvView")), [true, false, false, "Off", ""]);
  assert.deepEqual(short(view("dvMkvView", {dvMkvRefusal: NO_DV})), [true, false, true, "Off", NO_DV]);
  assert.deepEqual(short(view("dvMkvView", {dvMkvRequested: true, dvMkvReady: true})), [true, true, false, "On", ""]);
  assert.deepEqual(short(view("dvMkvView", {dvMkvRequested: true, dvMkvRefusal: "Turn on DTS first."})), [true, true, false, "On, not used. Turn on DTS first.", ""]);
  assert.equal(view("dvMkvView", {dvMkvRequested: true}).text, "On, not in use. Use Restart TV in More settings.");
  assert.equal(V.dvMkvView({profile: "native-dts"}).show, false);
  assert.deepEqual(short(view("dvFelView", {dvFelRefusal: "Turn on Dolby Vision in MKV films first."})),
    [true, false, true, "Off", "Turn on Dolby Vision in MKV films first."]);
  assert.match(view("dvFelView").desc, /Not tested on a TV with this webOS version yet\.$/);
  assert.equal(view("dvFelView", {dvFelRequested: true, dvFelReady: true}).text, "On");
});

test("the CLI's uninstall takes the boot hook away too", function () {
  assert.match(fs.readFileSync(path.join(h.ROOT, "webos25/restore/uninstall.sh"), "utf8"), /rm -f \/var\/lib\/webosbrew\/init\.d\/restore_dts_dv /);
});
