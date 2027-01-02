"use strict";

/* What the app store's review asked for on webOS 5, 6 and 22 to 24 (webosbrew/apps-repo#206):
 * everything lives in the app's folder, the boot hook is a link into it, a TV nobody has tried
 * asks first, and removing the app without Turn off leaves a stock TV after a restart. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var {service, loadService, sh, write, rmTree, exe, fixture, run, ok} = require("./helpers");
var CX_DIRS = require("../lib/cx-constants").CX_DIRS;

var APP = "media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler";
var INST = APP + "/installed", WB = "var/lib/webosbrew", HOOK = WB + "/init.d/restore_dts";
var CX = "cx-armv7-gst114", C1 = "webos6-armel-gst116", C2 = "webos22-o22-gst118";
var LIBS = ["libgstisomp4.so", "libgstlibav.so", "libgstmatroska.so"];
var PATHS = /\/var\/(?:lib\/webosbrew|tmp\/|systemd)|\/run\/dts|\/media\/developer|\/usr\/lib\/|\/lib\/firmware|\/proc\/|\/sys\/|\/etc\/gst\/|\/usr\/bin\/gst-inspect-1\.0|\/tmp\//g;

/* A CX or C1: the scripts run for real under a temp root. A bind shows the source file itself.
 * restart() is a new boot: LG's files again, an empty /run and /tmp, then init.d. */
function tv(t) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-appdir-"))), bin = path.join(r, "bin");
  t.after(function () {
    var pids = [];
    try { pids = fs.readFileSync(path.join(r, "guards"), "utf8").split("\n").filter(Boolean); } catch (e) { /* none ran */ }
    pids.forEach(function (pid) { try { process.kill(Number(pid)); } catch (e) { /* it ended */ } });
    rmTree(r);
  });
  var p = function (f) { return path.join(r, f); };
  var gst = p("usr/lib/gstreamer-1.0"), reg = p("lg/registry.bin"), mounts = p("proc/mounts");
  function stock() {
    LIBS.forEach(function (f) { fs.rmSync(path.join(gst, f), {force: true}); write(path.join(gst, f), "LG " + f); });
    ["tmp", "run", "binds"].forEach(function (d) { fs.rmSync(p(d), {recursive: true, force: true}); });
    fs.mkdirSync(p("tmp"));
    fs.mkdirSync(p("run"));
    fs.rmSync(reg, {force: true});
    write(reg, "LG registry");
    fs.rmSync(p("etc/gst/gstcool.conf"), {force: true});
    write(p("etc/gst/gstcool.conf"), "[sw_decoder]\navdec_dca=0\n");
    write(mounts, "");
  }
  stock();
  exe(path.join(bin, "mount"), '[ "${FAIL_BIND:-}" != 1 ] || exit 1; s=; t=; for a in "$@"; do s=$t; t=$a; done; [ -f "$s" ] && [ -f "$t" ] || exit 1\n' +
    'mkdir -p "' + p("binds") + '"; [ -e "' + p("binds") + '/${t##*/}" ] || mv "$t" "' + p("binds") + '/${t##*/}"; ln -f "$s" "$t"; echo "$s $t bind 0 0" >> "' + mounts + '"');
  exe(path.join(bin, "umount"), 'for a in "$@"; do t=$a; done; grep -q " $t " "' + mounts + '" || exit 1\n' +
    'grep -v " $t " "' + mounts + '" > "' + mounts + '.n"; mv "' + mounts + '.n" "' + mounts + '"; rm -f "$t"; mv "' + p("binds") + '/${t##*/}" "$t"');
  exe(path.join(bin, "gst-inspect-1.0"), '[ "${GST_REGISTRY_UPDATE:-}" != no ] || { [ -s "$GST_REGISTRY_1_0" ]; exit; }; echo "scan ${GST_PLUGIN_PATH_1_0:-}" > "$GST_REGISTRY_1_0"');
  exe(path.join(bin, "uname"), "echo 4.4.84-229.kcl4tv.6");
  exe(path.join(bin, "md5sum"), 'cksum < "$1"');
  ["chown", "luna-send", "killall", "systemctl"].forEach(function (c) { exe(path.join(bin, c), "exit 0"); });
  exe(path.join(bin, "pidof"), '[ "$1" = ApplicationInstallerUtility ] && [ -e "' + p("installing") + '" ]');
  // The links guard sleeps 60 s. It ends at once unless a test lets it run, fast.
  exe(path.join(bin, "sleep"), 'if [ "$1" = 60 ]; then [ -e "' + p("fast") + '" ] || exit 1; echo "$PPID" >> "' + p("guards") + '"; exec /bin/sleep 0.02; fi; exec /bin/sleep "$@"');
  exe(path.join(bin, "timeout"), '[ "$1" = -t ] || exit 127; shift 2; exec "$@"');
  [WB + "/init.d", "var/tmp"].forEach(function (d) { fs.mkdirSync(p(d), {recursive: true}); });
  function map(s) {
    return s.replace(PATHS, function (x) { return x === "/usr/bin/gst-inspect-1.0" ? "gst-inspect-1.0" : r + x; });
  }
  function mapAll(s) {
    return map(s.replace(/(<<'B64EOF'\n)(.*)(\nB64EOF)/g, function (m, a, b64, z) {
      return a + Buffer.from(map(Buffer.from(b64, "base64").toString()), "utf8").toString("base64") + z;
    }));
  }
  var env = {PATH: bin + ":" + process.env.PATH, GST_REGISTRY_1_0: reg, GST_PLUGIN_PATH: ""};
  var self = {
    r: r, p: p, map: map, reg: reg,
    has: function (f) { return fs.existsSync(p(f)); },
    read: function (f) { return self.has(f) ? fs.readFileSync(p(f), "utf8") : null; },
    write: function (f, s, mode) { write(p(f), s, mode); },
    install: function () {
      LIBS.forEach(function (f) { self.write(APP + "/payload/cx/" + f, "DTS " + f); });
      ["libgstdtsdec.so", "libgsttruehddec.so", "libgstdovip7.so", "libgstdovifel.so"].forEach(function (f) { self.write(APP + "/payload/c1/" + f, "C1 " + f); });
      ["libgstdtsdec.so", "earc_route-4.4.ko", "earc_route-4.4-cx.ko", "earc-route-load.sh"].forEach(function (f) { self.write(APP + "/payload/4.4/" + f, "new " + f); });
      self.write(APP + "/payload/4.4/init_4.4.sh", "exit 0\n");
    },
    press: function (script, over) { return sh(mapAll(script), Object.assign({}, env, over || {})).stdout; },
    // LG's run-parts: what is executable and there runs, whatever comes back.
    restart: function () {
      stock();
      var d = p(WB + "/init.d");
      fs.readdirSync(d).sort().forEach(function (f) {
        if (!/^[A-Za-z0-9_-]+$/.test(f) || !fs.existsSync(path.join(d, f))) return;
        var res = sh('"' + path.join(d, f) + '"', Object.assign({}, env, {GST_REGISTRY_1_0: ""}));
        assert.equal(res.status, 0, "a hook that fails turns off every other one: " + res.stderr);
      });
    },
    on: function () { return LIBS.every(function (f) { return self.read("usr/lib/gstreamer-1.0/" + f) === "DTS " + f; }); },
    // LG's plugins, registry and ranks: nothing of ours in use.
    stock: function () {
      return LIBS.every(function (f) { return self.read("usr/lib/gstreamer-1.0/" + f) === "LG " + f; }) &&
        fs.readFileSync(reg, "utf8") === "LG registry" && !/dtsdec|avdec_dca=290/.test(self.read("etc/gst/gstcool.conf")) && self.read("proc/mounts") === "";
    },
    // Every file outside the app's folder that lasts over a restart.
    left: function () {
      var out = [];
      (function walk(d) {
        fs.readdirSync(p(d), {withFileTypes: true}).forEach(function (e) {
          var f = d + "/" + e.name;
          if (e.isDirectory()) walk(f); else out.push(f.slice(WB.length + 1));
        });
      })(WB);
      return out.sort();
    },
    probe: function () {
      var from = service.DETECT_PROBE.indexOf("# --- webOS 5, 6 and 22-24: opted in");
      if (from < 0) return {};
      return kv(self.press(service.DETECT_PROBE.slice(from, service.DETECT_PROBE.indexOf("\nC2_STATE=", from))));
    }
  };
  // What the status check says about the files a profile runs from.
  self.payload = function (profile, chip) {
    var P = service.DETECT_PROBE, at = P.indexOf("# --- PROBE 8"), kvs;
    kvs = kv(self.press([CX_DIRS, 'C2_GST="$DTS_HOME/c2/gst"', /^w25_md5\(\).*$/m.exec(P)[0], "PROFILE=" + profile, "HARDWARE_ID=" + (chip || "unknown"),
      P.slice(at, P.indexOf("# --- PROBE 9", at))].join("\n")));
    return service.payloadStaleness(profile, kvs);
  };
  self.install();
  return self;
}
function kv(text) {
  var out = {};
  text.split("\n").forEach(function (l) { var i = l.indexOf("="); if (i > 0) out[l.slice(0, i)] = l.slice(i + 1); });
  return out;
}

/* What 2.113 left on a C1 with every switch on, and the SSH installer's folder beside it. */
var MARKERS = ["dtsc1/passthrough", "dtsc1/truehd", "dtsc1/dv-fel", "dts25/4.4/enabled", "dts25/4.4/hbr", "dts25/4.4/ddp-test", "dts25/4.4/try-untested-libs"];
function old(t) {
  var s = tv(t), cx = WB + "/dtsenabler/cx";
  LIBS.forEach(function (f) { s.write(cx + "/gst/" + f, "DTS " + f); });
  s.write(cx + "/env.conf", 'BAKED_GST_REGISTRY="' + s.reg + '"\n');
  s.write(cx + "/init_dts.sh", '#!/bin/sh\nfor f in "' + s.p(cx) + '"/gst/*.so; do mount -n --bind -o ro "$f" "' + s.p("usr/lib/gstreamer-1.0") + '/${f##*/}"; done\nexit 0\n', 0o755);
  s.write(HOOK, '#!/bin/sh\nexec sh "' + s.p(cx) + '/init_dts.sh"\n', 0o755);
  MARKERS.forEach(function (f) { s.write(WB + "/" + f, f === "dts25/4.4/ddp-test" ? "2\n" : ""); });
  s.write(WB + "/dts25/4.4/libgstdtsdec.so", "old");
  s.write(WB + "/dtsenabler/hd-4.4.log", "a line from before\n");
  s.write(WB + "/dts_restore/init_dts.sh", "the SSH installer's");
  s.restart();
  return s;
}

function press(profile, probes, payload, stdout) {
  var ran = [];
  var m = loadService({
    detectProfile: function () { return Promise.resolve({profile: profile, probes: probes}); },
    rootExec: function (s) { ran.push(s); return Promise.resolve({stdout: stdout || "OK\n", stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) { m.handlers[payload.action || "enable"]({payload: payload, respond: resolve}); })
    .then(function (res) { return {res: res, ran: ran}; });
}

// The review's TV: a webOS 5 LCD set. 2.112.2 turned DTS on there without a question.
var LCD = {PRODUCT_ID: "32LX6900PJA", WEBOS_RELEASE: "5.3.0", WEBOS_MANUFACTURING_VERSION: "04.64.00", GST_VERSION: "1.14.4"};
var CX55 = Object.assign({}, LCD, {PRODUCT_ID: "OLED55CX6LA"});
var BX55 = Object.assign({}, LCD, {PRODUCT_ID: "OLED55BX6LB", WEBOS_RELEASE: "5.6.2"});
var NANO91 = Object.assign({}, LCD, {PRODUCT_ID: "55NANO916NA", WEBOS_RELEASE: "5.6.1", WEBOS_MANUFACTURING_VERSION: "04.63.25"});
var NANO79 = Object.assign({}, LCD, {PRODUCT_ID: "65NANO79VND", WEBOS_RELEASE: "5.6.2", WEBOS_MANUFACTURING_VERSION: "04.64.00"});
var UN73 = Object.assign({}, LCD, {PRODUCT_ID: "55UN7300AUD", WEBOS_RELEASE: "5.5.0", WEBOS_MANUFACTURING_VERSION: "04.50.56"});
var C165 = {PRODUCT_ID: "OLED65C14LB", WEBOS_RELEASE: "6.5.3", WEBOS_MANUFACTURING_VERSION: "03.53.45", GST_VERSION: "1.16.2"};

test("a webOS 5 LCD set is refused until Try anyway, and Turn off and Remove never ask", async function () {
  var r = await press(CX, LCD, {});
  assert.equal(r.res.returnValue, false);
  assert.deepEqual(r.ran, [], "nothing runs");
  assert.deepEqual([r.res.verdict, r.res.canForce, r.res.supported], ["unverified", true, true]);
  assert.match(r.res.errorText, /^Nobody has tried DTS on this model and firmware yet\. Choose Turn on and try it/);
  assert.equal((await press(CX, LCD, {force: "true"})).res.returnValue, false, "only a literal true");
  r = await press(CX, LCD, {force: true});
  assert.equal(r.res.returnValue, true);
  assert.equal(r.ran.length, 1);
  for (var action of ["disable", "uninstall"]) assert.equal((await press(CX, LCD, {action: action})).res.returnValue, true, action);
});

test("tested CX, BX, NANO91, NANO79, UN73, C1, G1 and A1 sets apply directly, and only on the firmware they were tested with", async function () {
  for (var c of [[CX, CX55], [CX, BX55], [CX, NANO91], [CX, NANO79], [CX, UN73], [C1, C165], [C1, Object.assign({}, C165, {PRODUCT_ID: "OLED55C1RLA", WEBOS_RELEASE: "6.4.0", WEBOS_MANUFACTURING_VERSION: "03.41.05"})],
    [C1, Object.assign({}, C165, {PRODUCT_ID: "OLED65C11LB", WEBOS_RELEASE: "6.4.0", WEBOS_MANUFACTURING_VERSION: "03.40.87"})],
    [C1, Object.assign({}, C165, {PRODUCT_ID: "OLED65C1AUB", WEBOS_RELEASE: "6.3.3", WEBOS_MANUFACTURING_VERSION: "03.36.50"})],
    [C1, Object.assign({}, C165, {PRODUCT_ID: "OLED55G13LA"})],
    [C1, Object.assign({}, C165, {PRODUCT_ID: "OLED48A16LA", WEBOS_MANUFACTURING_VERSION: "03.53.40"})]]) {
    var v = service.compatVerdict(c[0], c[1]);
    assert.deepEqual([v && v.verdict, v && v.canForce], ["verified", false], c[1].PRODUCT_ID);
    assert.equal((await press(c[0], c[1], {})).res.returnValue, true, c[1].PRODUCT_ID);
  }
  [[CX, CX55, {WEBOS_MANUFACTURING_VERSION: "04.50.99"}], [CX, BX55, {WEBOS_MANUFACTURING_VERSION: "04.63.25"}], [CX, NANO91, {PRODUCT_ID: "55NANO816NA"}], [CX, NANO91, {WEBOS_MANUFACTURING_VERSION: "04.64.00"}], [CX, NANO79, {WEBOS_MANUFACTURING_VERSION: "04.63.25"}], [CX, UN73, {WEBOS_MANUFACTURING_VERSION: "04.64.00"}],
    [C1, C165, {WEBOS_MANUFACTURING_VERSION: "03.51.16"}], [C1, C165, {PRODUCT_ID: "OLED55G13LA", WEBOS_MANUFACTURING_VERSION: "03.51.16"}], [C1, C165, {PRODUCT_ID: "OLED55B16LA"}], [C1, C165, {GST_VERSION: "1.16.3"}], [C1, {}, {}]
  ].forEach(function (c) {
    var kv = Object.assign({}, c[1], c[2]), v = service.compatVerdict(c[0], kv);
    assert.deepEqual([v && v.verdict, v && v.canForce], ["unverified", true], JSON.stringify(c[2]));
  });
});

test("Try anyway is remembered over Turn off, and Remove forgets it", function (t) {
  var s = tv(t), asked = function () { return service.compatVerdict(CX, Object.assign({}, LCD, s.probe())); };
  assert.equal(asked().verdict, "unverified");
  assert.match(s.press(service.cxEnable(false, true)), /^VERDICT=forced\n(.*\n)*OK$/m);
  assert.deepEqual([asked().verdict, asked().canForce], ["forced", false]);
  s.press(service.cxDisable());
  assert.equal(asked().verdict, "forced");
  s.press(service.cxUninstall());
  assert.equal(asked().verdict, "unverified");
});

test("a TV an older version turned on is not asked again, and is told to press Apply", function (t) {
  var s = old(t), kv = Object.assign({}, LCD, s.probe());
  assert.ok(s.on(), "an app update alone changes nothing");
  assert.equal(service.compatVerdict(CX, kv).verdict, "forced");
  var h = service.hookStaleness(CX, kv, "");
  assert.equal(h && h.hookStale, true);
  assert.match(h.hookStaleReason, /Press Apply/);
  assert.match(s.press(service.cxEnable(false)), /^OK$/m);
  kv = Object.assign({}, LCD, s.probe());
  assert.equal(service.compatVerdict(CX, kv).verdict, "forced", "still opted in after Apply");
  assert.equal(service.hookStaleness(CX, kv, ""), null);
});

test("Enable keeps everything in the app's folder, and the boot hook is a link into it", function (t) {
  var s = tv(t);
  assert.match(s.press(service.cxEnable(true)), /^OK$/m);
  assert.ok(s.on());
  assert.match(fs.readFileSync(s.reg, "utf8"), /cx\/gst116/, "LG's player finds our decoder");
  assert.deepEqual(s.left(), ["init.d/restore_dts"]);
  assert.equal(fs.lstatSync(s.p(HOOK)).isSymbolicLink(), true);
  assert.equal(fs.readlinkSync(s.p(HOOK)), s.p(INST + "/cx/init_dts.sh"));
  assert.equal(fs.readlinkSync(s.p("run/dts25/home")), s.p(INST));
  // LG's players map the live files, so they are copies of the app's, never the app's own.
  assert.notEqual(fs.statSync(s.p("usr/lib/gstreamer-1.0/libgstlibav.so")).ino, fs.statSync(s.p(APP + "/payload/cx/libgstlibav.so")).ino);
  s.restart();
  assert.ok(s.on(), "and after a restart");
  assert.equal(fs.readlinkSync(s.p("run/dts25/home")), s.p(INST), "the decoders' settings are found again");
  // An app update and Apply put new files over: a file in use is never written into.
  var ino = fs.statSync(s.p(INST + "/cx/gst/libgstlibav.so")).ino, held = fs.openSync(s.p(INST + "/cx/gst/libgstlibav.so"), "r");
  assert.match(s.press(service.cxEnable(true)), /^OK$/m);
  assert.notEqual(fs.statSync(s.p(INST + "/cx/gst/libgstlibav.so")).ino, ino);
  fs.closeSync(held);
  assert.ok(s.on());
  assert.deepEqual(fs.readdirSync(s.p(INST)).sort(), ["cx", "dtsc1", "log"]);
});

test("an app update with a new MKV reader asks for Apply, which puts it in use", function (t) {
  var MKV = "libgstmatroska.so";
  [[CX, "cx"], [C1, "c1"]].forEach(function (c) {
    var s = tv(t), c1 = c[0] === C1, live = "usr/lib/gstreamer-1.0/" + MKV;
    if (c1) s.write(APP + "/payload/c1/" + MKV, "DTS P7");
    assert.equal(s.payload(c[0]), null, "nothing to say before Turn on");
    assert.match(s.press(service.cxEnable(c1)), /^OK$/m);
    assert.equal(s.payload(c[0]), null, c[0]);
    s.write(APP + "/payload/" + c[1] + "/" + MKV, "DTS new");
    s.restart();
    assert.notEqual(s.read(live), "DTS new", "an app update alone changes nothing");
    var p = s.payload(c[0]);
    assert.deepEqual([p.payloadStale, Array.from(p.payloadStaleFiles)], [true, [MKV]]);
    assert.match(s.press(service.cxEnable(c1)), /^OK$/m);
    assert.equal(s.read(live), "DTS new");
    assert.equal(s.payload(c[0]), null);
    s.write(APP + "/payload/" + c[1] + "/" + MKV, "DTS newer");
    assert.match(s.press(service.cxDisable()), /^OK$/m);
    assert.equal(s.payload(c[0]), null, "Turn off is not undone");
  });
  // A C1 with Full Dolby Vision (FEL) on also compares that plugin.
  var fel = tv(t), FEL = "libgstdovifel.so";
  assert.match(fel.press(service.cxEnable(true)), /^OK$/m);
  fel.write(INST + "/dtsc1/dv-fel", "");
  assert.match(fel.press(service.cxEnable(true)), /^OK$/m);
  assert.equal(fel.payload(C1), null);
  fel.write(APP + "/payload/c1/" + FEL, "C1 new " + FEL);
  assert.deepEqual(Array.from(fel.payload(C1).payloadStaleFiles), [FEL]);
  assert.match(fel.press(service.cxEnable(true)), /^OK$/m);
  assert.equal(fel.read(INST + "/cx/fel/" + FEL), "C1 new " + FEL);
  assert.equal(fel.payload(C1), null);
  fel.write(APP + "/payload/c1/" + FEL, "C1 newer " + FEL);
  fs.rmSync(fel.p(INST + "/dtsc1/dv-fel"));
  assert.equal(fel.payload(C1), null, "nothing to say while the switch is off");
  // Its profile 7 wrapper changed with the MKV reader staying the same.
  fel.write(APP + "/payload/c1/libgstdovip7.so", "C1 new libgstdovip7.so");
  assert.deepEqual(Array.from(fel.payload(C1).payloadStaleFiles), ["libgstdovip7.so"]);
  assert.match(fel.press(service.cxEnable(true)), /^OK$/m);
  assert.equal(fel.payload(C1), null);
  // A CX with Dolby Vision for profile 7 films on runs another MKV reader and two plugins of its own.
  var cx = tv(t), P7 = APP + "/payload/cx-p7/";
  [MKV, "libgstdovip7.so", FEL].forEach(function (f) { cx.write(P7 + f, "DTS P7 " + f); });
  assert.match(cx.press(service.cxEnable(false)), /^OK$/m);
  cx.write(P7 + MKV, "DTS P7 new");
  assert.equal(cx.payload(CX), null, "nothing of it in use yet");
  cx.write(INST + "/dtsc1/p7-own", "on");
  assert.match(cx.press(service.cxEnable(false)), /^OK$/m);
  assert.equal(cx.payload(CX), null);
  cx.write(APP + "/payload/cx/" + MKV, "DTS not in use");
  assert.equal(cx.payload(CX), null);
  [MKV, "libgstdovip7.so", FEL].forEach(function (f) { cx.write(P7 + f, "DTS newer " + f); });
  assert.deepEqual(Array.from(cx.payload(CX).payloadStaleFiles), [MKV, "libgstdovip7.so"]);
  // The LM21U chip's own dtsdec, over the C1's that an older version staged.
  var b1 = tv(t), LM21U = "HE_DTV_W21U_AFADATAA";
  assert.match(b1.press(service.cxEnable(true)), /^OK$/m);
  assert.equal(b1.payload(C1, LM21U), null, "this app has none");
  b1.write(APP + "/payload/c1-lm21u/libgstdtsdec.so", "LM21U dtsdec");
  assert.deepEqual(Array.from(b1.payload(C1, LM21U).payloadStaleFiles), ["libgstdtsdec.so"]);
  assert.equal(b1.payload(C1, "HE_DTV_W21O_AFABATAA"), null);
  // Its own profile 7 parser too, and with Full Dolby Vision on it needs no plugin of the C1's.
  ["libgstdovip7.so", FEL].forEach(function (f) { b1.write(APP + "/payload/c1/" + f, "C1 " + f); });
  b1.write(APP + "/payload/c1-lm21u/libgstdovip7.so", "LM21U parser");
  assert.deepEqual(Array.from(b1.payload(C1, LM21U).payloadStaleFiles), ["libgstdtsdec.so", "libgstdovip7.so"]);
  b1.write(INST + "/cx/gst116/libgstdtsdec.so", "LM21U dtsdec");
  b1.write(INST + "/cx/dovip7/libgstdovip7.so", "LM21U parser");
  b1.write(INST + "/dtsc1/dv-fel", "");
  assert.equal(b1.payload(C1, LM21U), null);
  var s = tv(t);
  s.write(INST + "/c2/gst/" + MKV, "DTS old");
  assert.equal(s.payload(C2), null, "off");
  s.write(WB + "/init.d/restore_dts_c2", "");
  assert.deepEqual(Array.from(s.payload(C2).payloadStaleFiles), [MKV]);
  s.write(INST + "/c2/gst/" + MKV, "DTS " + MKV);
  assert.equal(s.payload(C2), null);
});

test("the app removed without Turn off: stock after a restart, and it installs again", function (t) {
  var s = tv(t);
  s.press(service.cxEnable(true));
  s.press(service.c1PassthroughSteps(true));
  fs.rmSync(s.p(APP), {recursive: true});
  s.restart();
  assert.ok(s.stock());
  assert.deepEqual(s.left(), ["init.d/restore_dts"], "only the link, which now points nowhere");
  assert.equal(s.has("run/dts25") || s.has("run/dtsc1"), false);
  s.install();
  assert.equal(kv(s.press(service.cxStatusProbe())).HOOK, "0");
  assert.match(s.press(service.cxEnable(true)), /^OK$/m);
  s.restart();
  assert.ok(s.on());
});

function until(what, done) {
  var end = Date.now() + 10000;
  while (!done()) {
    assert.ok(Date.now() < end, "timed out: " + what);
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 50);
  }
}
function wait() { Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 500); }
function isLink(f) { try { return fs.lstatSync(f).isSymbolicLink(); } catch (e) { return false; } }

test("the app removed while the TV is on takes its own links with it, and nothing else", function (t) {
  var s = tv(t), ENV = "var/systemd/system/env/arccontroller.env", OTHER = WB + "/init.d/restore_dts_mkv";
  s.write("fast", "");
  assert.match(s.press(service.cxEnable(true)), /^OK$/m);
  fs.mkdirSync(path.dirname(s.p(ENV)), {recursive: true});
  fs.symlinkSync(s.p(INST + "/dts25/arccontroller.env"), s.p(ENV));
  fs.symlinkSync("/nowhere", s.p(OTHER));
  s.write("installing", "");
  fs.renameSync(s.p(APP), s.p("aside"));
  wait();
  assert.ok(isLink(s.p(HOOK)) && isLink(s.p(ENV)), "not while the TV is installing");
  fs.renameSync(s.p("aside"), s.p(APP));
  fs.rmSync(s.p("installing"));
  wait();
  assert.ok(isLink(s.p(HOOK)) && isLink(s.p(ENV)), "not while the app is there");
  fs.rmSync(s.p(APP), {recursive: true});
  until("the links go", function () { return !isLink(s.p(HOOK)) && !isLink(s.p(ENV)); });
  assert.ok(isLink(s.p(OTHER)), "somebody else's link stays");
  assert.ok(LIBS.every(function (f) { return s.read("usr/lib/gstreamer-1.0/" + f) !== "LG " + f; }), "what runs is left alone");
  s.restart();
  assert.ok(s.stock());
});

test("Apply moves every setting out of the old folders, then deletes those, not the SSH installer's", function (t) {
  var s = old(t);
  assert.match(s.press(service.cxEnable(true)), /^OK$/m);
  assert.ok(s.on());
  MARKERS.forEach(function (f) { assert.notEqual(s.read(INST + "/" + f), null, f); });
  assert.equal(s.read(INST + "/dts25/4.4/ddp-test"), "2\n", "with what it held");
  assert.equal(s.read(INST + "/dts25/4.4/libgstdtsdec.so"), "new libgstdtsdec.so");
  assert.match(s.read(INST + "/log/hd-4.4.log"), /^a line from before$/m);
  assert.deepEqual(s.left(), ["dts_restore/init_dts.sh", "init.d/restore_dts"]);
  assert.equal(fs.lstatSync(s.p(HOOK)).isSymbolicLink(), true);
  s.restart();
  assert.ok(s.on());
});

test("a switch that is off in the old folders is off after Apply", function (t) {
  var s = old(t);
  // Left in the new place by an Apply that failed; the old folders are the ones in use.
  s.write(INST + "/dtsc1/truehd", "");
  fs.rmSync(s.p(WB + "/dtsc1/truehd"));
  s.press(service.cxEnable(true));
  assert.equal(s.has(INST + "/dtsc1/truehd"), false);
});

test("a failed Apply leaves the older install running, now and after a restart", function (t) {
  [
    function (s) { fs.rmSync(s.p(APP + "/payload/cx"), {recursive: true}); return {}; },   // incomplete app
    function (s) { exe(s.p("bin/cp"), 'case "$*" in *libgstmatroska.so*) echo "No space left on device" >&2; exit 1;; esac; exec /bin/cp "$@"'); return {}; },
    function (s) { exe(s.p("bin/ln"), 'case "$*" in *restore_dts*) exit 1;; esac; exec /bin/ln "$@"'); return {}; }
  ].forEach(function (break_, i) {
    var s = old(t), env = break_(s), before = s.left();
    assert.match(s.press(service.cxEnable(true), env), /^ERROR=/m, "case " + i);
    assert.deepEqual(s.left(), before, "case " + i);
    assert.equal(s.has(INST + "/cx"), false, "case " + i);
    assert.ok(s.on(), "case " + i);
    s.restart();
    assert.ok(s.on(), "case " + i);
  });
});

test("Enable where not one plugin can be replaced says so and leaves the TV stock", function (t) {
  var s = tv(t);
  assert.match(s.press(service.cxEnable(false), {FAIL_BIND: "1"}), /^ERROR=LG's media plugins could not be replaced, so DTS stays off\.$/m);
  s.restart();
  assert.ok(s.stock());
  assert.deepEqual(s.left(), []);
});

test("Turn off and Remove clear the old folders and the new one", function (t) {
  [old, tv].forEach(function (make) {
    var s = make(t);
    if (make === tv) s.press(service.cxEnable(true));
    assert.match(s.press(service.cxDisable()), /^OK$/m);
    assert.ok(s.stock());
    var kept = make === old ? ["dts_restore/init_dts.sh"] : [];
    assert.deepEqual(s.left(), kept);
    if (make === old) assert.ok(s.has(INST + "/dtsc1/passthrough"), "Turn off keeps the choices");
    s.restart();
    assert.ok(s.stock());

    s = make(t);
    if (make === tv) s.press(service.cxEnable(true));
    assert.match(s.press(service.cxUninstall()), /^OK$/m);
    assert.ok(s.stock());
    assert.deepEqual(s.left(), kept);
    assert.deepEqual(fs.readdirSync(s.p(INST)), ["log"]);
  });
});

test("a switch pressed before Apply moves the older install first", function (t) {
  var s = old(t);
  fs.rmSync(s.p(WB + "/dtsc1/truehd"));
  assert.match(s.press(service.c1TrueHdSteps(true, false)), /^OK$/m);
  assert.deepEqual(s.left(), ["dts_restore/init_dts.sh", "init.d/restore_dts"]);
  assert.ok(s.has(INST + "/dtsc1/truehd") && s.has(INST + "/dtsc1/passthrough"));
  assert.ok(s.has(INST + "/cx/truehd116/libgsttruehddec.so"));
  s.restart();
  assert.ok(s.on());
});

/* DTS:X to the receiver is offered here too, and 2.113 kept its library outside the app's folder,
 * where arccontroller loads it at every start. */
test("Apply and Turn off move the DTS:X hook into the app's folder, and Remove takes it out", function (t) {
  var ENV = "var/systemd/system/env/arccontroller.env", LIB = "/dts25/libearcdtsx.so";
  function on() {
    var s = old(t);
    s.write(APP + "/payload/webos25/libearcdtsx.so", "new hook");
    s.write(WB + LIB, "old hook");
    ["earc-mat", "rx-plays-dtshd", "passthrough", "passthrough-hd"].forEach(function (f) { s.write(WB + "/dts25/" + f, ""); });
    s.write(ENV, "LD_PRELOAD=" + s.p(WB + LIB) + "\n");
    return s;
  }
  [service.cxEnable(true), service.cxDisable()].forEach(function (step) {
    var s = on();
    assert.match(s.press(step), /^OK$/m);
    assert.equal(s.read(ENV), "LD_PRELOAD=" + s.p(INST + LIB) + "\n");
    assert.equal(s.read(INST + LIB), "new hook");
    assert.ok(s.has(INST + "/dts25/earc-mat") && s.has(INST + "/dts25/rx-plays-dtshd"));
    assert.ok(!s.left().some(function (f) { return /^dts25/.test(f); }), s.left().join());
    fs.rmSync(s.p(APP), {recursive: true});
    assert.equal(s.read(ENV), null, "without the app there is nothing to load");
  });
  // Every switch looks in installed/dts25 once it exists, so a failed Apply must not leave one.
  var s = on();
  fs.rmSync(s.p(APP + "/payload/cx"), {recursive: true});
  assert.match(s.press(service.cxEnable(true)), /^ERROR=/m);
  assert.equal(s.read(ENV), "LD_PRELOAD=" + s.p(WB + LIB) + "\n");
  assert.ok(!s.has(INST + "/dts25") && s.has(WB + LIB) && s.has(WB + "/dts25/4.4/enabled") && s.has(WB + "/dts25/passthrough"));

  s = on();
  assert.match(s.press(service.cxUninstall()), /^OK$/m);
  assert.equal(s.read(ENV), null);
  assert.throws(function () { fs.lstatSync(s.p(ENV)); });
  assert.deepEqual(s.left(), ["dts_restore/init_dts.sh"]);
  assert.deepEqual(fs.readdirSync(s.p(INST)), ["log"]);

  s = on();
  s.write(ENV, "LD_PRELOAD=/usr/lib/other.so\n");
  s.press(service.cxEnable(true));
  assert.equal(s.read(ENV), "LD_PRELOAD=/usr/lib/other.so\n", "somebody else's file stays");

  var move = "/libearcdtsx.so /var/systemd/system/env/arccontroller.env 2>/dev/null; then\n  if mkdir";
  [service.c2Enable(true), service.c2Disable(false)].forEach(function (c) { assert.ok(c.indexOf(move) > 0, "C2 too"); });
});

test("no step is too long for a Luna message", function () {
  [service.cxEnable(true, true), service.cxDisable(), service.cxUninstall(), service.c1TrueHdSteps(true, false), service.c1TrueHdSteps(true, true),
    service.c1DvFelSteps(true), service.cxP7Steps(true), service.c1HttpsSteps(true), service.c1PassthroughSteps(true), service.hd44Steps(true, true, false), service.hd44HbrSteps(true, false),
    service.c2Enable(true), service.c2Disable(true)].forEach(function (s, i) {
    assert.ok(JSON.stringify({command: s}).length < 120 * 1024, i + ": " + JSON.stringify({command: s}).length);
  });
});

/* --- C2, G2 and CS (webOS 22 to 24): the same engine, on its own fixture --- */

function c2(t, fromOld) {
  var f = fixture(), o = f.overrides();
  t.after(function () { fs.rmSync(f.dir, {recursive: true, force: true}); });
  f.o = o;
  f.oldDir = path.join(f.dir, "old/c2");
  f.newMounts = function () { return fs.readFileSync(f.mountinfo, "utf8").split("\n").slice(1).join("\n"); };
  f.boot = function () {
    write(f.mountinfo, "1 0 0:1 / / rw - fake root rw\n");
    return fs.existsSync(f.hook) ? run(f, 'exec sh "' + f.hook + '"') : null;
  };
  f.enable = function (first, env) { return run(f, service.c2Enable(first, o), env); };
  f.status = function () { return kv(run(f, service.c2StatusProbe(o)).stdout); };
  if (fromOld) {
    // 2.113's install: the same files in the old folder, and the hook a file of its own.
    var was = {oldState: path.join(f.dir, "none")};
    Object.keys(o).forEach(function (k) { if (typeof o[k] === "string" && o[k].indexOf(f.state) === 0) was[k] = f.oldDir + o[k].slice(f.state.length); });
    ok(run(f, service.c2Enable(true, Object.assign({}, o, was))), "old install");
    var body = fs.readFileSync(f.hook);
    fs.rmSync(f.hook);
    fs.rmSync(was.hookSource, {force: true});
    write(f.hook, body, 0o755);
    write(path.join(f.oldDir, "truehd.on"), "");
    fs.rmSync(path.join(f.dir, "home-link"), {force: true});
  }
  return f;
}

test("C2: the boot hook is a link into the app's folder, and without the app the TV starts stock", function (t) {
  var f = c2(t);
  ok(f.enable(true), "enable");
  assert.equal(fs.lstatSync(f.hook).isSymbolicLink(), true);
  assert.equal(fs.readlinkSync(f.hook), f.hookSource);
  assert.equal(fs.readlinkSync(path.join(f.dir, "home-link")), f.dir);
  ok(f.boot(), "boot");
  assert.match(f.newMounts(), /libgstlibav\.so/);
  fs.rmSync(f.state, {recursive: true});
  assert.equal(f.boot(), null, "a link that points nowhere runs nothing");
  assert.equal(f.newMounts(), "");
  // Installed again, the left-over link is not somebody else's hook.
  var r = f.enable(true);
  assert.match(r.stdout, /^OK$/m, r.stdout + r.stderr);
  assert.equal(fs.readlinkSync(f.hook), f.hookSource);
});

test("C2: the app removed while the TV is on takes its boot hook with it", function (t) {
  var out = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-hook-"))), tmp = process.env.TMPDIR;
  t.after(function () { fs.rmSync(out, {recursive: true, force: true}); });
  // Folders above the app's, as on a TV: without them the guard takes it for a shutdown.
  process.env.TMPDIR = path.join(out, "usr/apps");
  fs.mkdirSync(process.env.TMPDIR, {recursive: true});
  var f = c2(t);
  if (tmp === undefined) delete process.env.TMPDIR; else process.env.TMPDIR = tmp;
  // The hook is outside the app's folder, as on a TV.
  f.hook = f.o.hook = path.join(out, "hook");
  // Outside too: the guard still needs it once the app is gone.
  exe(path.join(out, "sleep"), 'exec /bin/sleep 0.02');
  ok(f.enable(true, {PATH: out + ":" + f.bin + ":" + process.env.PATH}), "enable");
  assert.ok(isLink(f.hook));
  fs.renameSync(f.state, path.join(out, "state"));
  fs.renameSync(f.dir, path.join(out, "app"));
  until("the hook goes", function () { return !isLink(f.hook); });
  fs.renameSync(path.join(out, "app"), f.dir);
});

test("C2: a new MKV reader from an app update is in use after Apply or a restart", function (t) {
  var f = c2(t), mkv = path.join(f.payload, "libgstmatroska.so"), used = path.join(f.o.gst, "libgstmatroska.so");
  ok(f.enable(true), "enable");
  write(mkv, "new for Apply");
  ok(f.enable(false), "Apply");
  assert.equal(fs.readFileSync(used, "utf8"), "new for Apply");
  write(mkv, "new for the restart");
  ok(f.boot(), "boot");
  assert.equal(fs.readFileSync(used, "utf8"), "new for the restart");
  assert.match(f.newMounts(), /libgstmatroska\.so/);
});

test("C2: somebody else's hook, file or link, still stops Enable", function (t) {
  [function (f) { write(f.hook, "echo other\n"); }, function (f) { fs.symlinkSync("/etc/hosts", f.hook); }, function (f) { fs.symlinkSync("/nowhere", f.hook); }].forEach(function (put) {
    var f = c2(t);
    put(f);
    assert.match(f.enable(true).stdout, /^REFUSED=foreign$/m);
  });
});

test("C2: an older install keeps working after an app update, and Apply moves it with its settings", function (t) {
  var f = c2(t, true), hook = fs.readFileSync(f.hook, "utf8");
  ok(f.boot(), "the old hook still runs");
  assert.match(f.newMounts(), /old\/c2\/gst\/libgstlibav\.so/);
  assert.deepEqual([f.status().OWNER, f.status().BASELINE, f.status().HOOK], ["1", "1", "exact"], JSON.stringify(f.status()));
  assert.equal(fs.readFileSync(f.hook, "utf8"), hook, "status changes nothing");
  var baseline = fs.readFileSync(path.join(f.oldDir, "baseline"), "utf8");
  var r = f.enable(false);
  assert.match(r.stdout, /^OK$/m, r.stdout + r.stderr);
  assert.equal(fs.existsSync(path.dirname(f.oldDir)), false);
  assert.equal(fs.readlinkSync(f.hook), f.hookSource);
  assert.ok(fs.existsSync(path.join(f.state, "truehd.on")));
  var id = function (s) { return s.split("\n").filter(function (l) { return !/^(init|hook)_sha256/.test(l); }).join("\n"); };
  assert.equal(id(fs.readFileSync(path.join(f.state, "baseline"), "utf8")), id(baseline), "LG's files as first measured");
  ok(f.boot(), "boot");
  assert.match(f.newMounts(), /state\/gst\/libgstlibav\.so/);
});

test("C2: an Apply that fails half way leaves the older install for the next start", function (t) {
  var f = c2(t, true);
  var r = f.enable(false, {FAIL_LN: "1"});
  assert.match(r.stdout, /^REFUSED=rollback$/m, r.stdout + r.stderr);
  assert.equal(fs.existsSync(f.state), false);
  ok(f.boot(), "boot");
  assert.match(f.newMounts(), /old\/c2\/gst\/libgstlibav\.so/);
  assert.match(f.enable(false).stdout, /^OK$/m, "and the next Apply works");
});

test("C2: Turn off and Remove clear an older install too", function (t) {
  var f = c2(t, true);
  assert.match(run(f, service.c2Disable(false, f.o)).stdout, /^OK$/m);
  assert.equal(fs.existsSync(path.dirname(f.oldDir)), false);
  assert.equal(fs.existsSync(f.hook), false);
  assert.ok(fs.existsSync(path.join(f.state, "truehd.on")), "Turn off keeps the choices");
  f = c2(t, true);
  assert.match(run(f, service.c2Disable(true, f.o)).stdout, /^OK$/m);
  [path.dirname(f.oldDir), f.state, f.hook].forEach(function (p) { assert.equal(fs.existsSync(p), false, p); });
});
