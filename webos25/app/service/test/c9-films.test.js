"use strict";

/* "TrueHD and Dolby Vision in MKV films" on a C9. The scripts run for real under a temp root, with
 * stand-ins for mount and GStreamer: a registry is a text file that lists its features. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var h = require("./helpers");
var wifiCleanup = require("../lib/wifi-check").wifiCleanup;
var c9 = require("../lib/c9-films");
var V = require("../../js/view");

var KV = {HARDWARE_ID: "HE_DTV_W19O_AFABATAA", WEBOS_RELEASE: "4.10.2", GST_VERSION: "1.14.1", LOADER: "ld-linux.so.3", FLOAT_ABI: "soft"};
var DIR = h.INSTALLED + "/c9", PAYLOAD = h.APP_DIR + "/payload";
var LIB = "usr/lib/gstreamer-1.0/libgstmatroska.so", REG = "mnt/flash/data/gst_1_0_registry.arm.bin", CONF = "etc/gst/gstcool.conf";
var HOOK = "var/lib/webosbrew/init.d/restore_dts_c9", P7 = "run/dts25/p7-dv", RPU = "usr/lib/librpu_m.so";
var PATHS = /\/var\/lib\/webosbrew|\/media\/developer|\/usr\/lib\/lib|\/usr\/lib\/gstreamer-1\.0\/lib|\/proc\/|\/tmp\/dtsenabler\.log|\/mnt\/flash|\/etc\/gst|\/run\/dts25/g;
var STOCK = {}; STOCK[LIB] = "LG's reader"; STOCK[REG] = "matroska:  matroskademux\nlx:  dts_audiodec\n";
STOCK[CONF] = "[buffering]\nx=1\n\n[rank]\ndts_audiodec=290\n\n[sw_decoder]\navdec_dca=0\n";

function tv(t) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-c9-"))), bin = path.join(r, "bin");
  t.after(function () { fs.rmSync(r, {recursive: true, force: true}); });
  var p = function (f) { return path.join(r, f); };
  var mounts = p("proc/mounts");
  function boot() {
    fs.rmSync(p("binds"), {recursive: true, force: true});
    fs.rmSync(p("run"), {recursive: true, force: true});
    Object.keys(STOCK).forEach(function (f) { fs.rmSync(p(f), {force: true}); h.write(p(f), STOCK[f]); });
    h.write(mounts, "");
  }
  boot();
  h.write(p(RPU), "LG's RPU parser");
  h.write(p("build"), "501");
  h.write(p(PAYLOAD + "/c9/libgstmatroska.so"), "our reader");
  h.write(p(PAYLOAD + "/c9/libgsttruehddec.so"), "truehddec:  truehddec");
  h.write(p(PAYLOAD + "/c9/libgstdovip7.so"), "dovip7:  dovip7parse");
  h.write(p(PAYLOAD + "/testfiles/TrueHD-5.1.mkv"), "sample");
  h.exe(path.join(bin, "mount"), 's=; t=; for a in "$@"; do s=$t; t=$a; done; [ -f "$s" ] && [ -f "$t" ] || exit 1\n' +
    'case "$t" in *"$(cat "' + p("refuse") + '" 2>/dev/null || echo none)"*) exit 1 ;; esac\n' +
    'mkdir -p "' + p("binds") + '"; mv "$t" "' + p("binds") + '/${t##*/}"; ln "$s" "$t"; echo "$s $t bind 0 0" >> "' + mounts + '"');
  h.exe(path.join(bin, "umount"), 'for a in "$@"; do t=$a; done; grep -q " $t " "' + mounts + '" || exit 1\n' +
    'grep -v " $t " "' + mounts + '" > "' + mounts + '.new"; mv "' + mounts + '.new" "' + mounts + '"; rm -f "$t"; mv "' + p("binds") + '/${t##*/}" "$t"');
  h.exe(path.join(bin, "sha256sum"), 'exec /usr/bin/shasum -a 256 "$1"');
  h.exe(path.join(bin, "nyx-cmd"), 'cat "' + p("build") + '"');
  h.exe(path.join(bin, "timeout"), '[ "$1" != -t ] || shift; shift; exec "$@"');
  h.exe(path.join(bin, "gst-inspect-1.0"), 'if [ "$GST_REGISTRY_UPDATE" = yes ]; then { cat "' + p("lost") + '" 2>/dev/null || cat "$GST_REGISTRY_1_0.lg" 2>/dev/null || printf "matroska:  matroskademux\\nlx:  dts_audiodec\\n"\n' +
    '  IFS=:; for d in $GST_PLUGIN_PATH_1_0; do case "$d" in *installed/c9*) grep -h "^[a-z0-9]*:  " "$d"/*.so; echo ;; esac; done; } > "$GST_REGISTRY_1_0"\n' +
    'else sed "s/$/: a plugin/" "$GST_REGISTRY_1_0"; echo; echo "Total count: 9 plugins"; fi');
  h.exe(path.join(bin, "gst-launch-1.0"), 'grep -q truehddec "$GST_REGISTRY_1_0" && [ ! -e "' + p("silent") + '" ]');
  ["killall", "chown"].forEach(function (c) { h.exe(path.join(bin, c), "exit 0"); });
  h.exe(path.join(bin, "pidof"), "exit 1");
  fs.mkdirSync(p("tmp"));
  function map(s) { return s.replace(PATHS, function (x) { return r + x; }); }
  var env = {PATH: bin + ":" + process.env.PATH};
  var self = {
    p: p,
    set: function (f, text) { h.write(p(f), text); },
    has: function (f) { return fs.existsSync(p(f)); },
    linked: function () { try { return fs.lstatSync(p(HOOK)).isSymbolicLink(); } catch (e) { return false; } },
    read: function (f) { return fs.readFileSync(p(f), "utf8"); },
    run: function (script) {
      // The boot script is in there in base64, with the same paths.
      var res = h.sh(map(script.replace(/(B64EOF'\n)([A-Za-z0-9+\/=]+)/, function (m, a, b) {
        return a + Buffer.from(map(Buffer.from(b, "base64").toString()), "utf8").toString("base64");
      })), env);
      assert.equal(res.status, 0, res.stderr);
      return res.stdout;
    },
    restart: function () {
      boot();
      if (!fs.existsSync(p(HOOK))) return;
      var res = h.sh('"' + p(HOOK) + '"', env);
      assert.equal(res.status, 0, "a hook that fails turns off every other one: " + res.stderr);
    },
    status: function () {
      var kv = {};
      self.run(c9.c9FilmsProbe()).split("\n").forEach(function (l) { var m = /^(\w+)=(.*)$/.exec(l); if (m) kv[m[1]] = m[2]; });
      return c9.addC9Fields({}, kv);
    },
    on: function () { return self.read(LIB) === "our reader" && /^truehddec:/m.test(self.read(REG)) && /\[rank\]\ntruehddec=300\ndovip7parse=130\ndts_audiodec=290/.test(self.read(CONF)); },
    stock: function () { return Object.keys(STOCK).every(function (f) { return self.read(f) === STOCK[f]; }) && self.read("proc/mounts") === "" && !self.has(P7); },
    gone: function () { return self.stock() && !self.linked() && !self.has(DIR); }
  };
  return self;
}

/* The profile 7 part needs LG's exact parser, so the stand-in gets its hash through sha256sum. */
function knownParser(f) {
  h.exe(f.p("bin/sha256sum"), 'case "$1" in *librpu_m.so) echo "3fae4b8fb22f9a6b80b35e22b5fef8fdfd5074a915d4c3d662782976f78f2ae7  $1" ;; *) exec /usr/bin/shasum -a 256 "$1" ;; esac');
}

test("on binds the three files, a restart does it again, and off leaves nothing", function (t) {
  var f = tv(t);
  knownParser(f);
  assert.equal(f.status().c9FilmsRequested, false);
  assert.match(f.run(c9.c9FilmsSteps(true)), /^C9_P7=1\nOK$/m);
  assert.ok(f.on());
  assert.ok(f.has(P7));
  assert.match(f.read(CONF), /\[sw_decoder\]\navdec_dca=0/, "LG's DTS settings stay");
  assert.deepEqual(f.status(), {c9FilmsShow: true, c9FilmsRequested: true, c9FilmsActive: true, c9FilmsProfile7: true, c9FilmsForeign: false, c9FilmsOld: false, c9FilmsUpdated: false});
  f.restart();
  assert.ok(f.on() && f.has(P7));
  assert.match(f.run(c9.c9FilmsSteps(true)), /^OK$/m, "again, with ours already bound");
  assert.ok(f.on());
  assert.equal(f.run(c9.c9FilmsSteps(false)), "OK\n");
  assert.ok(f.gone());
});

test("an app update with a new file asks to turn it off and on again", function (t) {
  var f = tv(t);
  f.run(c9.c9FilmsSteps(true));
  assert.equal(f.status().c9FilmsOld, false);
  f.set(PAYLOAD + "/c9/libgstmatroska.so", "a newer reader");
  assert.equal(f.status().c9FilmsOld, true);
  assert.match(V.c9FilmsView(f.status()).text, /app was updated/);
  f.set(PAYLOAD + "/c9/libgstmatroska.so", "our reader");
  f.set(DIR + "/boot.id", "an older one");
  assert.equal(f.status().c9FilmsOld, true);
});

test("another RPU parser leaves profile 7 in HDR10 and the rest on", function (t) {
  var f = tv(t);
  assert.match(f.run(c9.c9FilmsSteps(true)), /^C9_P7=0\nOK$/m);
  assert.ok(f.on());
  assert.equal(f.has(P7) || /dovip7:/.test(f.read(REG)), false);
  assert.match(V.c9FilmsView(f.status()).text, /Profile 7 films stay HDR10/);
});

test("after a firmware update the TV stays stock until it is turned on again", function (t) {
  var f = tv(t);
  f.run(c9.c9FilmsSteps(true));
  f.set("build", "502");
  f.restart();
  assert.ok(f.stock());
  var s = f.status();
  assert.deepEqual([s.c9FilmsRequested, s.c9FilmsActive, s.c9FilmsUpdated], [true, false, true]);
  assert.match(V.c9FilmsView(s).text, /firmware was updated/);
  assert.match(f.run(c9.c9FilmsSteps(true)), /^OK$/m);
  assert.ok(f.on());
});

test("anything that goes wrong puts LG's files back", function (t) {
  var f = tv(t);
  function fails(why) {
    assert.match(f.run(c9.c9FilmsSteps(true)), new RegExp("^ERROR=" + why + "$", "m"));
    assert.ok(f.gone(), why);
    assert.ok(c9.C9_ERRORS[why]);
  }
  f.set("lost", "matroska:  matroskademux\n");
  fails("registry");                        // one of LG's plugins isn't listed any more
  fs.unlinkSync(f.p("lost"));
  f.set(PAYLOAD + "/c9/libgsttruehddec.so", "junk");
  fails("registry");
  f.set(PAYLOAD + "/c9/libgsttruehddec.so", "truehddec:  truehddec");
  f.set("silent", "");
  fails("sample");
  fs.unlinkSync(f.p("silent"));
  ["libgstmatroska", "registry", "gstcool"].forEach(function (target) { f.set("refuse", target); fails("mount"); });
  fs.unlinkSync(f.p("refuse"));
  fs.unlinkSync(f.p(PAYLOAD + "/c9/libgstmatroska.so"));
  fails("write");
});

test("someone else's file is left alone", function (t) {
  var f = tv(t);
  f.set("other.so", "someone else's reader");
  f.run('mount -n --bind "' + f.p("other.so") + '" /usr/lib/gstreamer-1.0/libgstmatroska.so');
  assert.equal(f.run(c9.c9FilmsSteps(true)), "ERROR=mounted\n");
  assert.equal(f.status().c9FilmsForeign, true);
  assert.equal(V.c9FilmsView(f.status()).disabled, true);
  assert.equal(f.run(c9.c9FilmsSteps(false)), "OK\n");
  assert.equal(f.read(LIB), "someone else's reader");
});

test("the hook does nothing once the app is removed", function (t) {
  var f = tv(t);
  f.run(c9.c9FilmsSteps(true));
  fs.rmSync(f.p(h.APP_DIR), {recursive: true});
  f.restart();
  assert.ok(f.stock());
});

function service(kv, stdout, seen) {
  return h.loadService({
    detectProfile: function () { return Promise.resolve({profile: "native-dts", probes: kv}); },
    rootExec: function (c) { seen.push(c); return Promise.resolve({stdout: stdout, stderr: ""}); },
    logActionResult: function () {}, logDiagnostic: function () {}
  });
}
function call(s, method, payload) {
  return new Promise(function (resolve) { s.handlers[method]({payload: payload || {}, respond: resolve}); });
}

test("only a C9 gets the switch, in place of the MKV one, and Remove turns it off", async function () {
  var r = await call(service(KV, "C9_ON=0\nC9_ACTIVE=0\nC9_STATE=\nC9_P7=0\nC9_FOREIGN=0\n", []), "status");
  assert.deepEqual([r.c9FilmsShow, r.mkvFixShow, r.verdict], [true, undefined, "native"]);
  assert.match(V.hero(r).text, /TrueHD/);
  var seen = [];
  r = await call(service(KV, "C9_P7=0\nOK\n", seen), "setC9Films", {enabled: true});
  assert.equal(r.returnValue, true);
  assert.match(r.summary, /HDR10/);
  assert.equal(seen[0], c9.c9FilmsSteps(true));
  r = await call(service(KV, "ERROR=sample\n", []), "setC9Films", {enabled: true});
  assert.equal(r.errorText, c9.C9_ERRORS.sample);
  seen = [];
  assert.equal((await call(service(KV, "OK\n", seen), "uninstall")).returnValue, true);
  assert.equal(seen[0], wifiCleanup() + "\n" + c9.c9FilmsSteps(false));
  for (var other of [{HARDWARE_ID: "HE_DTV_W19H_AFADABAA"}, {HARDWARE_ID: "HE_DTV_W20O_AFABABAA", WEBOS_RELEASE: "5.4.0", GST_VERSION: "1.14.4"}, {FLOAT_ABI: "hard"}, {GST_VERSION: "1.16.2"}]) {
    var kv = Object.assign({}, KV, other);
    seen = [];
    assert.equal((await call(service(kv, "OK\n", seen), "setC9Films", {enabled: true})).returnValue, false);
    assert.equal(seen.length, 0);
    assert.equal((await call(service(kv, "", []), "status")).c9FilmsShow, undefined);
  }
});

test("a 2019 TV with LG's own DTS decoder is native, whatever avdec_dca's rank says", function () {
  var probe = h.service.DETECT_PROBE;
  var block = probe.slice(probe.indexOf("# --- PROFILE SELECTION ---"), probe.indexOf('echo "PROFILE=$PROFILE"'));
  function profile(webos, gst, audiodec) {
    var r = h.sh('set -u; GST_VERSION=' + gst + '; GST_MM=1.14; HARDWARE_ID=x; WEBOS_RELEASE=' + webos + '; LOADER=ld-linux.so.3; FLOAT_ABI=soft; DCA_RANK=0; HAS_DTS_AUDIODEC=' + audiodec + '\n' + block + '\nprintf "%s" "$PROFILE"');
    assert.equal(r.status, 0, r.stderr);
    return r.stdout.trim().split("\n").pop();
  }
  assert.equal(profile("4.10.2", "1.14.1", "yes"), "native-dts");
  assert.equal(profile("5.4.0", "1.14.4", "no"), "cx-armv7-gst114");
  assert.equal(h.service.compatVerdict("native-dts", KV).verdict, "native");
});

test("the service loads on Node 0.12, which has no Buffer.from or Object.assign", function () {
  var service = fs.readFileSync(path.join(__dirname, "../service.js"), "utf8");
  var shim = service.slice(service.indexOf("if (!Buffer.from"), service.indexOf('require("./lib/methods-core")'));
  function OldBuffer(v, e) { this.v = [v, e]; }
  var O = {};
  Function("Buffer", "Object", "Uint8Array", shim)(OldBuffer, O, {});
  assert.deepEqual(OldBuffer.from("a", "utf8").v, ["a", "utf8"]);
  assert.deepEqual(O.assign({a: 1}, {b: 2}, {a: 3}), {a: 3, b: 2});
});
