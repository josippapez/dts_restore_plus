"use strict";

/* "Fix slow Wi-Fi". The scripts run for real under a temp root, with stand-ins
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

var COUNTERS = "SSID = home\n[DBDC_0] :\nRX drop FIFO full = 15972\nRx reorder behind = 917103\nBSSID = 00:11:22:33:44:55\n";
var CNM = "SSID = home\nDBDC Mode : Enable\n";
function wait(ms) { Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, ms); }

/* speeds: what curl measures, in order, the last one for good ("none": no data).
 * rejoin: how many reconnects the TV needs.
 * counts: the late and the good packets the Wi-Fi chip counted, one pair for each look. */
function tv(t, speeds, rejoin, counts) {
  var r = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "dts-wifi-"))), bin = path.join(r, "bin");
  t.after(function () { fs.rmSync(r, {recursive: true, force: true}); });
  var p = function (f) { return path.join(r, f); };
  h.write(p("state"), "COMPLETED\n");
  h.write(p("calls"), "");
  h.write(p("freq"), "5180\n");
  h.write(p("rate"), "HE_SU\n");   // what the TV is joined with
  h.write(p("next"), "HE_SU\n");   // what it joins with next
  h.write(p("speeds"), speeds.join("\n") + "\n");
  h.write(p("proc/net/route"), WLAN);
  h.write(p("proc/uptime"), "9999.10 1.0\n");
  h.exe(path.join(bin, "wpa_cli"), 'case $3 in\n' +
    'status) echo "freq=$(cat ' + p("freq") + ')"; echo "wpa_state=$(cat ' + p("state") + ')" ;;\n' +
    'disconnect) echo off >> ' + p("calls") + '; echo DISCONNECTED > ' + p("state") + ' ;;\n' +
    'reconnect) echo on >> ' + p("calls") + '; [ "$(grep -c on ' + p("calls") + ')" -lt ' + (rejoin || 1) + ' ] || { echo COMPLETED > ' + p("state") + '; cat ' + p("next") + ' > ' + p("rate") + '; } ;;\nesac');
  h.exe(path.join(bin, "curl"), 'S=$(head -n 1 ' + p("speeds") + ')\n' +
    '[ "$(wc -l < ' + p("speeds") + ')" -lt 2 ] || { tail -n +2 ' + p("speeds") + ' > ' + p("s2") + '; mv ' + p("s2") + " " + p("speeds") + '; }\n' +
    'case $S in none) echo "000 0 0"; exit 28 ;; 404) echo "404 14 900" ;; *) echo "206 100000 $S" ;; esac');
  // The minute between two looks passes at once while "rounds" has any left, then the clock stands still.
  // Only for the loop of the last start: one that restart() has just stopped may still have its wait open.
  h.write(p("rounds"), "0\n");
  h.exe(path.join(bin, "sleep"), 'if [ "$1" = 60 ] && [ "$PPID" != "$(cat ' + p("run/dtsc1/wifi-links.pid") + ')" ]; then N=$(cat ' + p("rounds") + ')\n' +
    '  if [ "$N" -gt 0 ] && [ "$PPID" = "$(cat ' + p("run/dtsc1/wifi.pid") + ')" ]; then echo $((N - 1)) > ' + p("rounds") + '; exit 0; fi\n' +
    '  while [ -e ' + p("rounds") + ' ]; do /bin/sleep 0.05; done; exit 1; fi\n' +
    'if [ "$1" = 60 ]; then [ -e "' + p("fast") + '" ] || exit 1; exec /bin/sleep 0.02; fi; exec /bin/sleep 0.05');
  h.exe(path.join(bin, "pidof"), "exit 1");
  // The driver answers a command through the same file, and only to cat.
  h.write(p("STAT"), COUNTERS);
  h.write(p("GET_CNM"), CNM);
  if (counts) {
    h.write(p("proc/net/wlan/driver"), "");
    h.write(p("counts"), counts.join("\n") + "\n");
  }
  h.exe(path.join(bin, "cat"), 'if [ "$1" = ' + p("proc/net/wlan/driver") + ' ] && [ -e ' + p("counts") + ' ] && [ "$(/bin/cat "$1")" = STAT ]; then\n' +
    '  read -r B G < ' + p("counts") + '\n' +
    '  [ "$(wc -l < ' + p("counts") + ')" -lt 2 ] || { tail -n +2 ' + p("counts") + ' > ' + p("c2") + '; mv ' + p("c2") + " " + p("counts") + '; }\n' +
    '  printf "RX Success = 9\\nLast RX Rate = NSTS2_MCS0, BW20, $(/bin/cat ' + p("rate") + ')\\nRx reorder miss = 0\\nRx reorder within = $G\\nRx reorder ahead = 0\\nRx reorder behind = $B\\n"; exit 0; fi\n' +
    'if [ "$1" = ' + p("proc/net/wlan/driver") + ' ] && [ "$(/bin/cat "$1")" = "SET_CFG StaHE 0" ]; then [ -e ' + p("deaf") + ' ] || echo VHT > ' + p("next") + '; exit 0; fi\n' +
    'if [ "$1" = ' + p("proc/net/wlan/driver") + ' ]; then exec /bin/cat "' + r + '/$(/bin/cat "$1")"; fi; exec /bin/cat "$@"');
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
    loop: function () { return +fs.readFileSync(p("run/dtsc1/wifi.pid"), "utf8"); },
    runs: function () { try { process.kill(self.loop(), 0); return true; } catch (e) { return false; } },
    // rounds: how many times 10 minutes pass after it. minutes: how many more minutes.
    restart: function (rounds, minutes) {
      self.lines(1);
      if (self.runs()) process.kill(self.loop());
      fs.rmSync(p("run"), {recursive: true, force: true});
      h.write(p("rounds"), ((rounds || 0) * 10 + (minutes || 0)) + "\n");
      var res = h.sh('"' + p(HOOK) + '"', env);
      assert.equal(res.status, 0, "a hook that fails turns off every other one: " + res.stderr);
    },
    log: function () { try { return fs.readFileSync(p(DIR + "/log"), "utf8").trim().split("\n").filter(Boolean); } catch (e) { return []; } },
    // Waits until n lines are there and no check is running.
    lines: function (n) {
      var end = Date.now() + 25000;
      while ((self.log().length < n || fs.existsSync(p("run/dtsc1/wifi.lock"))) && Date.now() < end) {
        wait(20);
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
  assert.deepEqual(f.status(), {wifiCheckRequested: false, wifiCheckAvailable: true, wifiCheckLast: null, wifiCheckFixed: null, wifiCheckFive: false});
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

test("Wi-Fi that gets slow some time after the start is reconnected once, and the app shows it", function (t) {
  var f = tv(t, [GOOD, GOOD, GOOD, "13000", "14000.2", "15000", GOOD]);
  h.write(f.p("proc/net/wlan/driver"), "");
  f.run(wifi.wifiSteps(true));
  f.restart(3);
  assert.deepEqual(f.lines(5), ["fine 4700", "fine 4700", "fine 4700", "fixed 15 4700", "fine 4700"]);
  assert.equal(f.drops(), 1);
  assert.equal(f.runs(), true);
  var fixed = f.status().wifiCheckFixed;
  assert.deepEqual([fixed.state, fixed.before, fixed.after], ["fixed", 15, 4700]);
  assert.match(fs.readFileSync(f.p(DIR + "/stat"), "utf8"),
    /^\d{4}-\d\d-\d\d \d\d:\d\d\n\[DBDC_0\] :\nRX drop FIFO full = 15972\nRx reorder behind = 917103\nDBDC Mode : Enable\n$/);
});

test("one slow answer, no answer or an error page never drops the network", function (t) {
  var f = tv(t, [GOOD, "13000", "13000", GOOD, "none", "404", "13000", "none", GOOD]);
  f.run(wifi.wifiSteps(true));
  f.restart(3);
  assert.deepEqual(f.lines(5), ["fine 4700", "fine 4700", "none", "none", "none"]);
  assert.equal(f.drops(), 0);
});

test("a slow internet line drops the network twice, then nothing until the next start", function (t) {
  var f = tv(t, [GOOD, "50000"]);
  f.run(wifi.wifiSteps(true));
  f.restart(9);
  assert.deepEqual(f.lines(3), ["fine 4700", "slow 50 50", "slow 50 50"]);
  wait(500);
  assert.equal(f.drops(), 2);
  assert.equal(f.log().length, 3);
  assert.equal(f.runs(), false);
});

test("a reconnect that helps starts the count again", function (t) {
  var f = tv(t, [GOOD, "50000", "50000", "50000", "50000", "13000", "13000", "13000", GOOD, "50000"]);
  f.run(wifi.wifiSteps(true));
  f.restart(9);
  assert.deepEqual(f.lines(5), ["fine 4700", "slow 50 50", "fixed 13 4700", "slow 50 50", "slow 50 50"]);
});

test("turned on twice, one check every 10 minutes", function (t) {
  var f = tv(t, [GOOD]);
  f.run(wifi.wifiSteps(true));
  var loop = f.loop();
  f.run(wifi.wifiSteps(false));
  f.run(wifi.wifiSteps(true));
  assert.deepEqual(f.lines(1), ["fine 4700"]);
  assert.equal(f.loop(), loop);
  assert.equal(f.runs(), true);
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
    wait(300);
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
  // The loop that was already there makes this start one check, as a check that was half done.
  var res = h.sh('"' + f.p(DIR + "/boot.sh") + '" now', {PATH: f.p("bin") + ":" + process.env.PATH});
  assert.equal(res.status, 0);
  wait(500);
  assert.equal(f.drops(), 0);
});

test("the app removed while the TV is on takes the boot hook with it", function (t) {
  var f = tv(t, [GOOD]);
  h.write(f.p("fast"), "");
  f.run(wifi.wifiSteps(true));
  fs.rmSync(f.p(APP), {recursive: true});
  var end = Date.now() + 5000;
  while (f.linked() && Date.now() < end) wait(50);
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

test("most packets coming too late: reconnected within a minute, without a slow download", function (t) {
  // Measured on two C5s: 7 to 10 late packets for each good one while stuck.
  var f = tv(t, [GOOD], 1, ["100 9000", "4100 9500", "4800 9580", "4900 9600", "0 0"]);
  f.run(wifi.wifiSteps(true));
  f.restart(0, 3);
  assert.deepEqual(f.lines(3), ["fine 4700", "fine 4700", "fixed late 4700"]);
  wait(300);
  assert.equal(f.drops(), 1);
  assert.equal(f.runs(), true);
  var fixed = f.status().wifiCheckFixed;
  assert.deepEqual([fixed.state, fixed.before, fixed.after], ["fixed", "late", 4700]);
  assert.match(fs.readFileSync(f.p(DIR + "/stat"), "utf8"), /Rx reorder behind = 4900\n[\s\S]*Late packets in 10 s: 700, good ones: 80\n$/);
});

test("good Wi-Fi with some late packets, a short burst, few packets or a count that starts again: left alone", function (t) {
  [
    ["100 9000", "1800 300000", "3500 600000", "3500 600100"],
    ["100 9000", "4100 9500", "4110 20000", "4120 30000"],
    ["100 9000", "190 9001", "280 9002", "370 9003"],
    ["917103 128454", "300 5000", "600 9000", "900 20000"]
  ].forEach(function (counts) {
    var f = tv(t, [GOOD], 1, counts);
    f.run(wifi.wifiSteps(true));
    f.restart(0, 4);
    assert.deepEqual(f.lines(2), ["fine 4700", "fine 4700"]);
    wait(400);
    assert.equal(f.drops(), 0, counts.join(", "));
  });
});

test("late packets that stay after two reconnects: it stops until the next start", function (t) {
  var stuck = [];
  for (var i = 0; i < 40; i++) stuck.push((i * 4000) + " " + (i * 400));
  var f = tv(t, [GOOD, GOOD, "15000"], 1, stuck);
  f.run(wifi.wifiSteps(true));
  f.restart(0, 9);
  assert.deepEqual(f.lines(4), ["fine 4700", "fine 4700", "slow late 15", "slow late 15"]);
  wait(300);
  assert.equal(f.drops(), 2);
  assert.equal(f.runs(), false);
});

test("late packets while GitHub doesn't answer: reconnected, and not called slow", function (t) {
  var f = tv(t, [GOOD, GOOD, "none"], 1, ["100 9000", "4100 9500", "4800 9580", "4900 9600", "0 0"]);
  f.run(wifi.wifiSteps(true));
  f.restart(0, 4);
  assert.deepEqual(f.lines(3), ["fine 4700", "fine 4700", "fixed late"]);
  assert.deepEqual(f.status().wifiCheckFixed.after, null);
});

var STUCK = ["100 9000", "4100 9500", "4800 9580", "4900 9600", "0 0"];
function rate(f) { return fs.readFileSync(f.p("rate"), "utf8").trim(); }

test("stuck on Wi-Fi 6: goes on with Wi-Fi 5, also after a restart, until the switch is off", function (t) {
  var f = tv(t, [GOOD], 1, STUCK);
  f.run(wifi.wifiSteps(true));
  assert.equal(rate(f), "HE_SU", "good Wi-Fi keeps Wi-Fi 6");
  assert.equal(f.status().wifiCheckFive, false);
  f.restart(0, 3);
  f.lines(3);
  assert.equal(rate(f), "VHT");
  assert.equal(f.status().wifiCheckFive, true);
  // The TV restarts and has joined with Wi-Fi 6 again before the hook runs.
  h.write(f.p("rate"), "HE_SU\n"); h.write(f.p("next"), "HE_SU\n");
  f.restart(0, 2);
  f.lines(4);
  assert.equal(rate(f), "VHT");
  assert.equal(f.drops(), 2);
  f.run(wifi.wifiSteps(false));
  assert.equal(f.status().wifiCheckFive, false);
});

test("the hook runs before the TV joins: Wi-Fi 5 at once, no extra reconnect", function (t) {
  var f = tv(t, [GOOD], 1, ["0 0"]);
  f.run(wifi.wifiSteps(true));
  h.write(f.p(DIR + "/wifi5"), "");
  f.restart();
  assert.equal(fs.readFileSync(f.p("next"), "utf8"), "VHT\n");
  f.lines(2);
  h.write(f.p("rate"), "VHT\n");
  var drops = f.drops();
  f.restart(0, 3);
  f.lines(3); wait(300);
  assert.equal(f.drops(), drops);
});

test("a driver that stays on Wi-Fi 6 is asked three times, not for ever", function (t) {
  var f = tv(t, [GOOD], 1, ["0 0"]);
  f.run(wifi.wifiSteps(true));
  h.write(f.p(DIR + "/wifi5"), "");
  h.write(f.p("deaf"), "");
  f.restart(0, 8);
  f.lines(2); wait(1500);
  assert.equal(f.drops(), 3);
});

test("slow without late packets, or a 6 GHz network: Wi-Fi 6 stays on", function (t) {
  var slow = tv(t, [GOOD, "13000", "13000", "13000", GOOD], 1, ["100 9000", "100 19000"]);
  slow.run(wifi.wifiSteps(true));
  slow.restart(1);
  slow.lines(2);
  assert.equal(slow.drops(), 1);
  assert.equal(slow.status().wifiCheckFive, false);
  var six = tv(t, [GOOD], 1, STUCK);
  h.write(six.p("freq"), "5975\n");
  six.run(wifi.wifiSteps(true));
  six.restart(0, 3);
  assert.deepEqual(six.lines(3), ["fine 4700", "fine 4700", "fixed late 4700"]);
  assert.equal(rate(six), "HE_SU");
  assert.equal(six.status().wifiCheckFive, false);
});

test("the slow download notices it first: Wi-Fi 5 as well", function (t) {
  var f = tv(t, [GOOD, GOOD, "13000", "13000", "13000", GOOD], 1,
    ["0 9000"].concat(Array(9).fill("10 19000"), ["4100 19500", "0 0"]));
  f.run(wifi.wifiSteps(true));
  f.restart(1);
  assert.equal(f.lines(3)[2], "fixed 13 4700");
  assert.equal(f.status().wifiCheckFive, true);
});
