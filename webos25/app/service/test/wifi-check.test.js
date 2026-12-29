"use strict";

/* "Fix slow Wi-Fi after a TV start". The scripts run for real under a temp root, with stand-ins
 * for wpa_cli, curl and the clock. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var h = require("./helpers");
var wifi = require("../lib/wifi-check");

var APP = "media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler";
var DIR = APP + "/installed/wifi", HOOK = "var/lib/webosbrew/init.d/restore_dts_wifi";
var PATHS = /\/run\/dtsc1|\/var\/lib\/webosbrew|\/media\/developer|\/proc\//g;
var WLAN = "Iface Destination Gateway\nwlan0 00000000 0164A8C0\nwlan0 0064A8C0 00000000\n";
var GOOD = "4700000.5";

/* speeds: what curl measures, in order, the last one for good ("none": no data).
 * rejoin: how many reconnects the TV needs. */
function tv(t, speeds, rejoin) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-wifi-"))), bin = path.join(r, "bin");
  t.after(function () { fs.rmSync(r, {recursive: true, force: true}); });
  var p = function (f) { return path.join(r, f); };
  h.write(p("state"), "COMPLETED\n");
  h.write(p("calls"), "");
  h.write(p("speeds"), speeds.join("\n") + "\n");
  h.write(p("proc/net/route"), WLAN);
  h.write(p("proc/uptime"), "9999.10 1.0\n");
  h.exe(path.join(bin, "wpa_cli"), 'case $3 in\n' +
    'status) echo "wpa_state=$(cat ' + p("state") + ')" ;;\n' +
    'disconnect) echo off >> ' + p("calls") + '; echo DISCONNECTED > ' + p("state") + ' ;;\n' +
    'reconnect) echo on >> ' + p("calls") + '; [ "$(grep -c on ' + p("calls") + ')" -lt ' + (rejoin || 1) + ' ] || echo COMPLETED > ' + p("state") + ' ;;\nesac');
  h.exe(path.join(bin, "curl"), 'S=$(head -n 1 ' + p("speeds") + ')\n' +
    '[ "$(wc -l < ' + p("speeds") + ')" -lt 2 ] || { tail -n +2 ' + p("speeds") + ' > ' + p("s2") + '; mv ' + p("s2") + " " + p("speeds") + '; }\n' +
    'case $S in none) echo "000 0 0"; exit 28 ;; 404) echo "404 14 900" ;; *) echo "206 100000 $S" ;; esac');
  h.exe(path.join(bin, "sleep"), 'if [ "$1" = 60 ]; then [ -e "' + p("fast") + '" ] || exit 1; exec /bin/sleep 0.02; fi; exec /bin/sleep 0.01');
  h.exe(path.join(bin, "pidof"), "exit 1");
  fs.mkdirSync(p(APP), {recursive: true});
  function map(s) { return s.replace(PATHS, function (x) { return r + x; }); }
  var env = {PATH: bin + ":" + process.env.PATH};
  var self = {
    p: p,
    linked: function () { try { return fs.lstatSync(p(HOOK)).isSymbolicLink(); } catch (e) { return false; } },
    run: function (script) {
      var res = h.sh(map(script.replace(/BOOT=([A-Za-z0-9+\/=]+)/g, function (m, b) {
        return "BOOT=" + Buffer.from(map(Buffer.from(b, "base64").toString()), "utf8").toString("base64");
      })), env);
      assert.equal(res.status, 0, res.stderr);
      return res.stdout;
    },
    restart: function () {
      var res = h.sh('"' + p(HOOK) + '"', env);
      assert.equal(res.status, 0, "a hook that fails turns off every other one: " + res.stderr);
    },
    log: function () { try { return fs.readFileSync(p(DIR + "/log"), "utf8").trim().split("\n").filter(Boolean); } catch (e) { return []; } },
    // Waits until n lines are there and no check is running.
    lines: function (n) {
      var end = Date.now() + 8000;
      while ((self.log().length < n || fs.existsSync(p("run/dtsc1/wifi.lock"))) && Date.now() < end) {
        Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 20);
      }
      return self.log().map(function (l) { return l.replace(/ \d{4}-\d\d-\d\d \d\d:\d\d/, "").trim(); });
    },
    drops: function () { return (fs.readFileSync(p("calls"), "utf8").match(/off/g) || []).length; },
    status: function () {
      var kv = {};
      self.run("set -u\n" + wifi.wifiProbeLines().join("\n")).split("\n").forEach(function (l) { var m = /^(\w+)=(.*)$/.exec(l); if (m) kv[m[1]] = m[2]; });
      return wifi.addWifiFields({}, kv);
    }
  };
  return self;
}

test("on checks at once, a good Wi-Fi stays connected, and off leaves nothing", function (t) {
  var f = tv(t, [GOOD]);
  assert.deepEqual(f.status(), {wifiCheckRequested: false, wifiCheckAvailable: true, wifiCheckLast: null, wifiCheckFixed: null});
  assert.match(f.run(wifi.wifiSteps(true)), /^WIFI_LAST=fine \d{4}-\d\d-\d\d \d\d:\d\d 4700 ?\nOK\n$/);
  assert.equal(f.drops(), 0);
  var s = f.status();
  assert.equal(s.wifiCheckRequested, true);
  assert.equal(s.wifiCheckLast.state, "fine");
  assert.equal(s.wifiCheckLast.before, 4700);
  assert.equal(f.run(wifi.wifiSteps(false)), "OK\n");
  assert.equal(f.linked(), false);
  assert.equal(fs.existsSync(f.p(DIR)), false);
});

test("after a start a slow Wi-Fi is reconnected once, and the app can show both speeds", function (t) {
  var f = tv(t, [GOOD, "13000", "14000.2", "15000", GOOD]);
  f.run(wifi.wifiSteps(true));
  f.restart();
  assert.deepEqual(f.lines(5), ["fine 4700", "fixed 15 4700", "fine 4700", "fine 4700", "fine 4700"]);
  assert.equal(f.drops(), 1);
  var fixed = f.status().wifiCheckFixed;
  assert.deepEqual([fixed.state, fixed.before, fixed.after], ["fixed", 15, 4700]);
});

test("one slow answer, no answer or an error page never drops the network", function (t) {
  var f = tv(t, [GOOD, "13000", "13000", GOOD, "none", "404", "13000", "none", GOOD]);
  f.run(wifi.wifiSteps(true));
  f.restart();
  assert.deepEqual(f.lines(5), ["fine 4700", "fine 4700", "none", "none", "none"]);
  assert.equal(f.drops(), 0);
});

test("a slow internet line drops the network twice per start at most", function (t) {
  var f = tv(t, [GOOD, "50000"]);
  f.run(wifi.wifiSteps(true));
  f.restart();
  assert.deepEqual(f.lines(3), ["fine 4700", "slow 50 50", "slow 50 50"]);
  Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 500);
  assert.equal(f.drops(), 2);
  assert.equal(f.log().length, 3);
});

test("a TV that doesn't rejoin at once is asked again", function (t) {
  var f = tv(t, ["13000", "13000", "13000", GOOD], 4);
  f.run(wifi.wifiSteps(true));
  assert.deepEqual(f.lines(1), ["fixed 13 4700"]);
  assert.equal(fs.readFileSync(f.p("state"), "utf8"), "COMPLETED\n");
});

test("a network cable, also next to Wi-Fi, or no Wi-Fi: not offered, and the check does nothing", function (t) {
  ["Iface Destination Gateway\neth0 00000000 0164A8C0\n", WLAN + "eth0 00000000 0164A8C0\n", "Iface Destination Gateway\n"].forEach(function (route) {
    var f = tv(t, ["13000"]);
    f.run(wifi.wifiSteps(true));
    f.lines(1);
    var drops = f.drops();
    h.write(f.p("proc/net/route"), route);
    assert.equal(f.status().wifiCheckAvailable, false);
    f.restart();
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 300);
    assert.equal(f.drops(), drops);
    f.run(wifi.wifiSteps(false));
    assert.equal(f.run(wifi.wifiSteps(true)), "ERROR=nowifi\n");
    assert.equal(f.linked(), false);
  });
});

test("turned off while a check runs: the network isn't dropped any more", function (t) {
  var f = tv(t, [GOOD, "13000"]);
  f.run(wifi.wifiSteps(true));
  fs.rmSync(f.p(HOOK));
  var res = h.sh('"' + f.p(DIR + "/boot.sh") + '" now', {PATH: f.p("bin") + ":" + process.env.PATH});
  assert.equal(res.status, 0);
  Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 500);
  assert.equal(f.drops(), 0);
});

test("the app removed while the TV is on takes the boot hook with it", function (t) {
  var f = tv(t, [GOOD]);
  h.write(f.p("fast"), "");
  f.run(wifi.wifiSteps(true));
  fs.rmSync(f.p(APP), {recursive: true});
  var end = Date.now() + 5000;
  while (f.linked() && Date.now() < end) Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 50);
  assert.equal(f.linked(), false);
});

test("Remove deletes the hook and the files, also when the switch was never on", function (t) {
  var f = tv(t, [GOOD]);
  f.run("set -u\n" + wifi.wifiCleanup());
  f.run(wifi.wifiSteps(true));
  f.run("set -u\n" + wifi.wifiCleanup());
  assert.equal(f.linked(), false);
  assert.equal(fs.existsSync(f.p(DIR)), false);
});
