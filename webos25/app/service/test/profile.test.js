"use strict";

var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var spawnSync = require("node:child_process").spawnSync;
var {service, C, sh, pathWithoutGst, write, tempDir, run, ok, initFn, SERVICE, ROOT, HOME_PRELUDE} = require("./helpers");

/* A registered dts_audiodec must not displace an exact-matched C2 profile.
 *
 * Regression for issue #1: an OLED55CS6LA matched all eleven C2 gates, but its
 * gstcool.conf carries dts_audiodec=290 + avdec_dca=0, so the behavioral override
 * relabelled it native-dts-gated and the opt-in button was never rendered. On the
 * C2 family that element registers over a 128 KB stub with no decoder internals,
 * so the override must yield to the exact gate -- while still firing for C3/C4,
 * where the decoder is real and the demuxer gate is the actual problem. */
test("native DTS detection preserves the webOS 25 and C2 profiles", function () {
  var probe = service.DETECT_PROBE;
  var start = probe.indexOf("# --- PROFILE SELECTION ---");
  var end = probe.indexOf('echo "PROFILE=$PROFILE"');
  assert.ok(start > 0 && end > start, "selection block not found in DETECT_PROBE");
  var block = probe.slice(start, end);

  function profileFor(v) {
    var pre = [
      "set -u",
      "GST_VERSION=" + v.gst,
      'GST_MM=$(printf "%s" "$GST_VERSION" | cut -d. -f1-2)',
      "HARDWARE_ID=" + v.hw,
      "PRODUCT_ID=" + v.pid,
      "BOARD_TYPE=" + (v.board || "O22_DVB"),
      "WEBOS_RELEASE=" + (v.webos || "9.2.2"),
      "WEBOS_MANUFACTURING_VERSION=" + (v.fw || "23.25.55"),
      "LOADER=" + (v.loader || "ld-linux.so.3"),
      "FLOAT_ABI=" + (v.abi || "soft"),
      "HAS_DTS_AUDIODEC=" + v.audiodec,
      "DCA_RANK=" + v.rank
    ].join("\n");
    var r = sh(pre + "\n" + block + '\nprintf "%s" "$PROFILE"');
    assert.strictEqual(r.status, 0, "selection block failed: " + r.stderr);
    // The block also echoes C2_GATE_FAIL, so take only the final printf.
    var lines = r.stdout.trim().split("\n");
    return lines[lines.length - 1].trim();
  }

  // The exact-matched C2/CS set from issue #1: keeps its own profile.
  assert.strictEqual(profileFor({
    gst: "1.18.5", hw: "HE_DTV_W22O_AFABATPU", pid: "OLED55CS6LA",
    audiodec: "yes", rank: "0"
  }), C.C2, "an exact C2 match must not be relabelled native-dts-gated");

  // The updated G3 keeps the webOS 25 restore path even with the stock DTS element
  // registered. The separate compatibility check decides whether Enable can run.
  assert.strictEqual(profileFor({
    gst: "1.24.0", hw: "HE_DTV_W23O_AFABATAA", pid: "OLED77G36LA",
    webos: "10.3.1", fw: "33.31.68", audiodec: "yes", rank: "0"
  }), "webos25-armel-gst124");

  // C3: decoder is real, demuxer gate off -> the override is correct here.
  assert.strictEqual(profileFor({
    gst: "1.18.4", hw: "HE_DTV_W23O_AFAAATAA", pid: "OLED55C34LA",
    audiodec: "yes", rank: "0"
  }), "native-dts-gated");

  // A C9 plays DTS itself, although LG's file has avdec_dca=0 too (issue #180).
  var c9 = { gst: "1.14.1", hw: "HE_DTV_W190_AFABABAA", pid: "OLED55C9PLA", webos: "4.10.2", fw: "05.50.00", audiodec: "yes", rank: "0" };
  assert.strictEqual(profileFor(c9), "native-dts");
  assert.strictEqual(service.compatVerdict("native-dts", {}).verdict, "native");
  assert.strictEqual(profileFor(Object.assign({}, c9, { audiodec: "no" })), "cx-armv7-gst114");

  // C3 with the rank already raised -> plain native.
  assert.strictEqual(profileFor({
    gst: "1.18.4", hw: "HE_DTV_W23O_AFAAATAA", pid: "OLED55C34LA",
    audiodec: "yes", rank: "290"
  }), "native-dts");

  // A C2-family set that does NOT match the exact gate keeps the diagnostic
  // profile rather than silently claiming native DTS.
  assert.strictEqual(profileFor({
    gst: "1.18.5", hw: "HE_DTV_W22O_AFABATPU", pid: "OLED55CS6LA",
    board: "unknown", audiodec: "no", rank: "0"
  }), "webos22-o22-c2-diagnostic");

  // ...and it must survive the override too: the diagnostic profile is the only one
  // that reports WHICH gate missed, so relabelling it hides that from the very TVs
  // that need it.
  assert.strictEqual(profileFor({
    gst: "1.18.5", hw: "HE_DTV_W22O_AFABATPU", pid: "OLED55CS6LA",
    board: "unknown", audiodec: "yes", rank: "0"
  }), "webos22-o22-c2-diagnostic",
    "a near-miss C2 must keep its diagnostic profile, not become native-dts-gated");
});

/* A webOS 25 set with LG's own dts_audiodec keeps the restore profile only when the
 * compatibility check knows it. The G3 row needed the exemption, but applied to every
 * 1.24 set it offered "Try anyway" to TVs that already have LG's DTS decoder. */
test("native DTS on webOS 25 is decided by the compatibility check", function () {
  var probe = service.DETECT_PROBE;
  var start = probe.indexOf("# --- NATIVE DTS ON WEBOS 25 ---");
  var end = probe.indexOf("# --- END NATIVE DTS ON WEBOS 25 ---");
  assert.ok(start > 0 && end > start, "native DTS block not found in DETECT_PROBE");
  var block = probe.slice(start, end);
  function profileAfterGate(v) {
    var pre = [
      "set -u", "PROFILE=webos25-armel-gst124",
      "HAS_DTS_AUDIODEC=" + v.audiodec, "DCA_RANK=" + v.rank, "VERDICT=" + v.verdict
    ].concat(v.near ? ["TABLE_NEAR_MATCH=" + v.near] : []).join("\n");
    var r = sh(pre + "\n" + block + '\nprintf "%s" "$PROFILE"');
    assert.strictEqual(r.status, 0, "native DTS block failed: " + r.stderr);
    var lines = r.stdout.trim().split("\n");
    return lines[lines.length - 1].trim();
  }
  // Not in the table, LG's decoder ranked: native DTS, as before the G3 row.
  assert.strictEqual(profileAfterGate({audiodec: "yes", rank: "290", verdict: "unverified"}), "native-dts");
  // An absent DCA rank still reports native DTS when LG's decoder is registered.
  assert.strictEqual(profileAfterGate({audiodec: "yes", rank: "absent", verdict: "unverified", near: "0"}), "native-dts");
  // Not in the table, LG's decoder at rank 0: LG's DTS is off, so the restore profile
  // and Try anyway stay (the G3 on 43.22.04 in issue #70).
  assert.strictEqual(profileAfterGate({audiodec: "yes", rank: "0", verdict: "unverified"}), "webos25-armel-gst124");
  // The G3: a verified row keeps the restore profile.
  assert.strictEqual(profileAfterGate({audiodec: "yes", rank: "0", verdict: "verified"}), "webos25-armel-gst124");
  // Same stock plugins as a verified TV, another model: keeps it, so Try anyway is offered.
  assert.strictEqual(profileAfterGate({audiodec: "yes", rank: "0", verdict: "unverified", near: "1"}), "webos25-armel-gst124");
  // Already installed by us: keeps it, so Disable stays reachable.
  assert.strictEqual(profileAfterGate({audiodec: "yes", rank: "0", verdict: "forced"}), "webos25-armel-gst124");
  assert.strictEqual(profileAfterGate({audiodec: "yes", rank: "0", verdict: "drift"}), "webos25-armel-gst124");
  // No LG decoder: the restore profile, whatever the verdict.
  assert.strictEqual(profileAfterGate({audiodec: "no", rank: "absent", verdict: "unverified"}), "webos25-armel-gst124");
});

/* Issue #3: a C1 on GStreamer 1.16.2 was refused as unknown, while upstream
 * dts_restore 2.0 (payload/cx is made from it) works there. */
test("a soft-float GStreamer 1.16 C1 selects the CX-payload profile", function () {
  var probe = service.DETECT_PROBE;
  var block = probe.slice(probe.indexOf("# --- PROFILE SELECTION ---"), probe.indexOf('echo "PROFILE=$PROFILE"'));
  function profileFor(loader, abi) {
    var pre = [
      "set -u", "GST_VERSION=1.16.2", 'GST_MM=$(printf "%s" "$GST_VERSION" | cut -d. -f1-2)',
      "HARDWARE_ID=HE_DTV_W21O_AFABATAA", "PRODUCT_ID=OLED55C11LB", "BOARD_TYPE=O20_DVB",
      "WEBOS_RELEASE=6.5.0", "WEBOS_MANUFACTURING_VERSION=03.51.16",
      "LOADER=" + loader, "FLOAT_ABI=" + abi, "HAS_DTS_AUDIODEC=no", "DCA_RANK=0"
    ].join("\n");
    var r = sh(pre + "\n" + block + '\nprintf "%s" "$PROFILE"');
    assert.strictEqual(r.status, 0, "selection block failed: " + r.stderr);
    var lines = r.stdout.trim().split("\n");
    return lines[lines.length - 1].trim();
  }
  assert.strictEqual(profileFor("ld-linux.so.3", "soft"), "webos6-armel-gst116");
  assert.strictEqual(profileFor("ld-linux-armhf.so.3", "hard"), "unknown-gst1.16-ld-linux-armhf.so.3");
  assert.ok(service.isKnownProfile("webos6-armel-gst116"));
  assert.strictEqual(service.compatVerdict("webos6-armel-gst116", {}).verdict, "unverified");
});

/* Show DTS tracks in apps sets tv.model.edidType live through configd's
 * setConfigs as root, the way the G5 project does: on a C5 nothing restarted and
 * nothing was written to disk, where the old bind + configd restart could leave
 * the TV without sound, volume or Home keys. Issue #7: a UR7500 reports "ac3". */
function appDtsShell(stock, live, extra) {
  var dir = tempDir("dts-edid-");
  var lls = path.join(dir, "factorydb.json"), state = path.join(dir, "live"), calls = path.join(dir, "calls");
  var user = path.join(dir, "configd_factory_db.json");
  write(lls, '{"tv.model":{"edidType":"' + stock + '","oledCPC":1}}');
  write(state, live);
  write(path.join(dir, "flag"), "");
  write(path.join(dir, "home/dts25/keep"), "");
  var eimEnv = path.join(dir, "eim.env"), hooked = path.join(dir, "hooked"), myEdid = path.join(dir, "libedidaudio.so");
  write(myEdid, "");
  write(path.join(dir, "eim.service"), "[Service]\nEnvironment=LD_PRELOAD=$LD_PRELOAD:/usr/lib/libsystrim.so.3\nExecStart=/usr/sbin/eim\n");
  var body = service.w25InitScriptBody().split("\n");
  function oneLine(name) {
    var l = body.filter(function (x) { return x.indexOf(name + "() { ") === 0; });
    assert.strictEqual(l.length, 1, name);
    return l[0];
  }
  function assignment(name) {
    var l = body.filter(function (x) { return x.indexOf(name + "=") === 0; });
    assert.strictEqual(l.length, 1, name);
    return l[0];
  }
  return {
    calls: calls, state: state, eimEnv: eimEnv, hooked: hooked, myEdid: myEdid,
    run: function (cmd) {
      var r = sh([
        "set -u", "LOG=/dev/null", "LLS=" + lls, "MYLLS=" + path.join(dir, "override"),
        "APPDTS_FLAG=" + path.join(dir, "flag"), "APPDTS_LAST=" + path.join(dir, "last"),
        "APPDTS_HIST=" + path.join(dir, "hist"), "CFG_USER=" + user,
        "EIM_ENV=" + eimEnv, "EIM_UNIT=" + path.join(dir, "eim.service"), "MYEDID=" + myEdid,
        "W25_HOME=" + path.join(dir, "home"), "EDID_STATE=" + path.join(dir, "edid-state"), "HDMI_DTS_FLAG=" + path.join(dir, "hdmi-dts"), "w25_eim_stale() { false; }",
        "w25_log() { :; }", "toast() { :; }", "w25_umount() { :; }", "sleep() { :; }",
        // eim loads the hook only when its env file names it, and the hook then
        // writes its verdict ($VERDICT, a remap by default).
        "w25_eim_hooked() { [ -f " + hooked + " ]; }",
        "systemctl() {",
        "  echo \"systemctl $*\" >> " + calls,
        "  if grep -q libedidaudio \"$EIM_ENV\" 2>/dev/null; then : > " + hooked + "; echo \"${VERDICT:-remap TrueHD+dts=4->3 ac3+dts=2->1}\" > \"$EDID_STATE\"",
        "  else rm -f " + hooked + "; fi",
        "}",
        // A pty-backed luna-send: replies end in CRLF.
        "script() {",
        "  case \"$4\" in",
        "    *getConfigs*) printf '{\"subscribed\":false,\"configs\":{\"tv.model.edidType\":\"%s\"},\"returnValue\":true}\\r\\n' \"$(cat " + state + ")\" ;;",
        "    *setConfigs*) printf '%s' \"$4\" | sed 's/.*\"tv.model.edidType\":\"\\([^\"]*\\)\".*/\\1/' > " + state + "; echo set >> " + calls + ";",
        "      [ -n \"${KEEP_USER:-}\" ] || printf '{\\n    \"com.webos.service.config\": {\\n        \"usrDefined\": [\\n            \"tv.model.edidType\"\\n        ]\\n    },\\n    \"tv.model\": {\\n        \"edidType\": \"%s\"\\n    }\\n}\\n' \"$(cat " + state + ")\" > " + user + ";",
        "      printf '{\"returnValue\":true}\\r\\n' ;;",
        "  esac",
        "}",
        oneLine("w25_luna"), initFn("w25_edid_get"), initFn("w25_edid_set"), oneLine("w25_edid_stock"),
        initFn("w25_edid_saved"), initFn("w25_edid_save"), initFn("w25_edid_write"), initFn("w25_edid_unsave"), initFn("w25_env_on"), initFn("w25_env_ours"), initFn("w25_eim_env"),
        initFn("w25_eim_restart"), initFn("w25_hdmi_hook_on"), initFn("w25_hdmi_hook_off"), assignment("HDMI_NOTE"),
        initFn("w25_appdts_report"), initFn("w25_appdts_target"), initFn("w25_appdts_apply"), initFn("w25_appdts_off"), initFn("w25_appdts_off_report"),
        extra || "", cmd, "cat " + path.join(dir, "last") + " 2>/dev/null; exit 0"
      ].join("\n"));
      assert.strictEqual(r.status, 0, r.stderr);
      return r.stdout;
    },
    live: function () { return fs.readFileSync(state, "utf8"); },
    user: user,
    log: function () { return fs.existsSync(calls) ? fs.readFileSync(calls, "utf8").split("\n").filter(Boolean) : []; },
    sets: function () { return this.log().filter(function (l) { return l === "set"; }).length; }
  };
}

/* With the opt-in on, eim built the HDMI-input EDIDs from "+dts" too, and a
 * streamer sent DTS the TV can't play from HDMI (silent). The hook keeps them
 * stock; it must be in eim before edidType gains "+dts" and stay until it loses it. */
test("the DTS-tracks opt-in keeps DTS off the HDMI inputs", function () {
  var t = appDtsShell("TrueHD", "TrueHD");
  var out = t.run("w25_appdts_apply");
  assert.deepStrictEqual(t.log(), ["systemctl restart eim", "set"], "hook first, then edidType");
  assert.strictEqual(fs.readFileSync(t.eimEnv, "utf8"), "LD_PRELOAD=" + t.myEdid + ":/usr/lib/libsystrim.so.3\n");
  assert.doesNotMatch(out, /HDMI devices/);
  // A G5 (43.21.77, webOS 26) has no env folder.
  t = appDtsShell("TrueHD", "TrueHD");
  var noDir = path.join(path.dirname(t.eimEnv), "system", "env", "eim.env");
  assert.doesNotMatch(t.run("EIM_ENV=" + noDir + "; w25_appdts_apply"), /HDMI devices/);
  assert.match(fs.readFileSync(noDir, "utf8"), /libedidaudio/);
  // Boot: eim already loaded it from the env file, so it is not restarted.
  t = appDtsShell("TrueHD", "TrueHD+dts");
  write(t.eimEnv, "LD_PRELOAD=" + t.myEdid + "\n");
  write(t.hooked, "");
  t.run("echo 'remap TrueHD+dts=4->3 ac3+dts=2->1' > \"$EDID_STATE\"; w25_appdts_apply");
  assert.deepStrictEqual(t.log(), []);
  // A TV that ships with dts plays it from HDMI: its inputs keep it.
  t = appDtsShell("TrueHD+dts", "TrueHD+dts");
  assert.match(t.run("w25_appdts_apply"), / on DTS tracks are on for apps\.$/m);
  assert.deepStrictEqual(t.log(), []);
  assert.strictEqual(fs.existsSync(t.eimEnv), false);
  // A build whose table the hook does not recognise still turns DTS on, and says so.
  t = appDtsShell("TrueHD", "TrueHD");
  assert.match(t.run("VERDICT='off: table not recognised' w25_appdts_apply"), / on DTS tracks are on for apps\. .*HDMI devices are still told/);
  assert.strictEqual(t.live(), "TrueHD+dts");
  // No hook staged, or someone else's env file: eim is left alone.
  t = appDtsShell("TrueHD", "TrueHD");
  fs.unlinkSync(t.myEdid);
  assert.match(t.run("w25_appdts_apply"), /HDMI devices are still told/);
  assert.deepStrictEqual(t.log(), ["set"]);
  t = appDtsShell("TrueHD", "TrueHD");
  write(t.eimEnv, "FOO=1\n");
  t.run("w25_appdts_apply");
  assert.strictEqual(fs.readFileSync(t.eimEnv, "utf8"), "FOO=1\n");
  assert.deepStrictEqual(t.log(), ["set"]);
});

test("turning the DTS-tracks opt-in off resets edidType before eim drops the hook", function () {
  var t = appDtsShell("TrueHD", "TrueHD+dts");
  write(t.eimEnv, "LD_PRELOAD=" + t.myEdid + "\n");
  write(t.hooked, "");
  t.run("w25_appdts_off");
  assert.deepStrictEqual(t.log(), ["set", "systemctl restart eim"]);
  assert.strictEqual(fs.existsSync(t.eimEnv), false);
  // Someone else's env file stays.
  t = appDtsShell("TrueHD", "TrueHD+dts");
  write(t.eimEnv, "FOO=1\n");
  t.run("w25_appdts_off");
  assert.strictEqual(fs.readFileSync(t.eimEnv, "utf8"), "FOO=1\n");
  assert.deepStrictEqual(t.log(), ["set"]);
});

test("the DTS-tracks opt-in sets the live value with setConfigs and reads it back", function () {
  var t = appDtsShell("TrueHD", "TrueHD");
  assert.match(t.run("APPDTS_QUIET=1 w25_appdts_apply"), / on DTS tracks are on for apps\. Reopen/);
  assert.strictEqual(t.live(), "TrueHD+dts");
  assert.match(fs.readFileSync(t.user, "utf8"), /"edidType": "TrueHD\+dts"/, "Plex reads it as the TV starts (issue #134)");
  // At boot, where it is set each time.
  t = appDtsShell("TrueHD", "TrueHD");
  assert.match(t.run("w25_appdts_apply"), / on DTS tracks are on for apps\.$/m);
  t = appDtsShell("ac3", "ac3");
  t.run("w25_appdts_apply");
  assert.strictEqual(t.live(), "ac3+dts");
  // Already on, but not saved, as gates 90 to 104 left it: saved without setting it again.
  t = appDtsShell("TrueHD", "TrueHD+dts");
  assert.match(t.run("w25_appdts_apply"), / on DTS tracks are on for apps\.$/m);
  assert.strictEqual(t.sets(), 0);
  var ours = fs.readFileSync(t.user, "utf8");
  assert.deepStrictEqual(JSON.parse(ours), { "com.webos.service.config": { usrDefined: ["tv.model.edidType"] }, "tv.model": { edidType: "TrueHD+dts" } });
  t.run("w25_appdts_apply");
  assert.strictEqual(fs.readFileSync(t.user, "utf8"), ours);
  t.run("w25_edid_unsave");
  assert.strictEqual(fs.existsSync(t.user), false, "and Off knows the file as ours");
  // Next to someone else's values, only ours changes.
  var others = function (v) { return '{"com.webos.service.config":{"usrDefined":["tv.model.edidType","tv.hw.x"]},"tv.model":{"edidType": "' + v + '"},"tv.hw":{"x":"y+dts"}}'; };
  t = appDtsShell("TrueHD", "TrueHD+dts");
  write(t.user, others("TrueHD"));
  t.run("w25_appdts_apply");
  assert.strictEqual(fs.readFileSync(t.user, "utf8"), others("TrueHD+dts"));
  t.run("w25_edid_unsave");
  assert.strictEqual(fs.readFileSync(t.user, "utf8"), others("TrueHD"));
  // A TV that ships with dts needs nothing saved.
  t = appDtsShell("TrueHD+dts", "TrueHD+dts");
  t.run("w25_appdts_apply");
  assert.strictEqual(fs.existsSync(t.user), false);
  // No known DTS form: nothing is written, and the reason is reported.
  t = appDtsShell("eac3", "eac3");
  assert.match(t.run("w25_appdts_apply"), / failed .*'eac3'/);
  assert.strictEqual(t.sets(), 0);
  // Without the marker the boot hook does nothing.
  t = appDtsShell("TrueHD", "TrueHD");
  t.run("rm -f \"$APPDTS_FLAG\"; w25_appdts_apply");
  assert.strictEqual(t.live(), "TrueHD");
});

// With Disable the TV cannot decode DTS, yet apps kept being offered DTS tracks because
// only Remove turned the switch off.
test("Disable turns Show DTS tracks in apps off before the boot hook goes, and drops its marker", function () {
  var d = service.w25Disable();
  var off = d.indexOf("W25_APPDTS=off sh ");
  assert.ok(off !== -1, "Disable reverts edidType");
  assert.ok(off < d.indexOf('rm -f "$W25_HOME/dts25/appdts.enabled"'), "marker removed once it is off");
  assert.ok(d.indexOf('rm -f "$W25_HOME/dts25/appdts.enabled"') < d.indexOf("\necho OK"), "Disable still ends OK");
  assert.strictEqual(service.w25Uninstall().split("W25_APPDTS=off sh ").length - 1, 1, "Remove runs it once");
});

// The off line the app reads for "Last attempt": without it the last "on" stayed, in green.
test("turning the DTS-tracks opt-in off reports it, and says when the value did not come back", function () {
  var t = appDtsShell("TrueHD", "TrueHD+dts");
  assert.match(t.run("w25_appdts_off; w25_appdts_off_report"), /^\d+ off DTS tracks are off for apps\.$/m);
  assert.ok(service.w25InitScriptBody().includes("off) w25_appdts_off; w25_appdts_off_report ;;"), "the toggle's off mode reports");
  // configd does not take the factory value back: still on, so not reported as off.
  t = appDtsShell("TrueHD", "TrueHD+dts");
  assert.match(t.run("w25_edid_set() { return 1; }; w25_appdts_off; w25_appdts_off_report"), /^\d+ failed DTS tracks are still on/m);
  // A TV whose factory value lists dts has nothing to turn off.
  t = appDtsShell("TrueHD+dts", "TrueHD+dts");
  assert.match(t.run("w25_appdts_off; w25_appdts_off_report"), /^\d+ off /m);
});

// Deleting the app without Remove left edidType, the eim hook and our DTS:X file behind
// for good, with no app left to undo them.
test("self-heal puts the app's system settings back when the app is gone", function () {
  var root = fs.mkdtempSync(path.join(os.tmpdir(), "dts-heal-"));
  var calls = path.join(root, "calls");
  var env = path.join(root, "arccontroller.env");
  var hook = path.join(root, "hook");
  function heal(opts) {
    write(path.join(root, "var/lib/webosbrew/dts25/x"), "");
    if (opts.flag) write(path.join(root, "var/lib/webosbrew/dts25/appdts.enabled"), "");
    write(env, opts.env || "");
    var r = sh([
      "HEAL_WHY=gone", "W25_HOME=" + root + "/var/lib/webosbrew", "EIM_ENV=" + path.join(root, "eim.env"), "ARC_ENV=" + env,
      "FEL_LIVE=" + root + "/fel", "P7_DV=" + root + "/p7", "HDMI_DTS_FLAG=" + root + "/hdmi", "HOOK=" + hook, "APPDTS_FLAG=" + root + "/var/lib/webosbrew/dts25/appdts.enabled",
      "w25_log() { :; }", "toast() { :; }", "w25_pt_stop_soft() { :; }", "w25_kmod_stop_soft() { :; }", "w25_drop_binds() { :; }",
      "w25_reg_is_ours() { :; }", "w25_refresh_media_workers() { :; }", initFn("w25_env_ours"),
      "w25_stock_registry() { " + (opts.regFail ? "return 1" : "return 0") + "; }", "w25_wait_boot() { :; }",
      "w25_appdts_off() { echo appdts-off >> " + calls + "; }",
      "pidof() { echo 1234; }", "systemctl() { echo \"systemctl $*\" >> " + calls + "; }",
      initFn("w25_self_heal").split("/run/dts25/home").join(root + "/run-home"),
      // The maps path is fixed in the script; point it at the temp root.
      initFn("w25_dtsx_off").split("\"/proc/").join("\"" + root + "/proc/"),
      "w25_self_heal", "wait"].join("\n"));
    assert.strictEqual(r.status, 0, r.stderr);
    return fs.existsSync(calls) ? fs.readFileSync(calls, "utf8").split("\n").filter(Boolean) : [];
  }
  try {
    // appdts marker present, our DTS:X file present, arccontroller has our library loaded.
    write(path.join(root, "proc/1234/maps"), "libearcdtsx\n");
    var c = heal({flag: true, env: "LD_PRELOAD=/var/lib/webosbrew/dts25/libearcdtsx.so\n"});
    assert.ok(c.indexOf("appdts-off") !== -1, "edidType and the eim hook are put back");
    assert.ok(c.indexOf("systemctl restart arccontroller") !== -1, "arccontroller drops our library");
    assert.strictEqual(fs.existsSync(env), false, "our arccontroller env file is removed");
    assert.strictEqual(fs.existsSync(path.join(root, "var/lib/webosbrew/dts25")), false, "state still removed");
    // Someone else's env file stays, and without the marker nothing about edidType is touched.
    fs.rmSync(calls, {force: true});
    c = heal({flag: false, env: "LD_PRELOAD=/usr/lib/other.so\n"});
    assert.deepStrictEqual(c, []);
    assert.strictEqual(fs.readFileSync(env, "utf8"), "LD_PRELOAD=/usr/lib/other.so\n");
    // A deferred heal keeps everything, settings included.
    fs.rmSync(calls, {force: true});
    c = heal({flag: true, regFail: true, env: "LD_PRELOAD=/var/lib/webosbrew/dts25/libearcdtsx.so\n"});
    assert.deepStrictEqual(c, []);
    assert.ok(fs.existsSync(env));
  } finally { fs.rmSync(root, {recursive: true, force: true}); }
});

test("turning the DTS-tracks opt-in off puts the factory value back and drops configd's override", function () {
  var t = appDtsShell("TrueHD", "TrueHD+dts");
  t.run("w25_appdts_off");
  assert.strictEqual(t.live(), "TrueHD");
  assert.strictEqual(fs.existsSync(t.user), false, "the override held only our key");
  // Someone else's overrides stay.
  t = appDtsShell("TrueHD", "TrueHD+dts");
  var other = '{"com.webos.service.config":{"usrDefined":["tv.model.edidType","tv.hw.x"]},"tv.model":{"edidType":"TrueHD"}}';
  write(t.user, other);
  t.run("KEEP_USER=1 w25_appdts_off");
  assert.strictEqual(fs.readFileSync(t.user, "utf8"), other);
  t = appDtsShell("ac3", "ac3");
  t.run("w25_appdts_off");
  assert.strictEqual(t.sets(), 0, "already stock");
});

test("the DTS-tracks toggle installs the current boot script before using its mode", function () {
  [true, false].forEach(function (on) {
    var script = service.w25AppDtsSteps(on);
    assert.strictEqual(spawnSync("sh", ["-n"], { input: script, encoding: "utf8" }).status, 0);
    assert.ok(Buffer.byteLength(JSON.stringify({ command: script })) < 120 * 1024, "fits a luna message");
    var install = script.indexOf("B64EOF\nchmod 0755");
    var mode = script.indexOf("W25_APPDTS=" + (on ? "on" : "off") + " sh ");
    assert.ok(install !== -1 && mode > install, "mode runs after the current script is written");
  });
  // Uninstall puts the factory value back while the script still exists.
  var u = service.w25Uninstall();
  assert.ok(u.indexOf("W25_APPDTS=off sh") !== -1 && u.indexOf("W25_APPDTS=off sh") < u.indexOf('rm -rf "'), "uninstall reverts before deleting");
  var body = service.w25InitScriptBody();
  var mode = body.indexOf('if [ -n "${W25_APPDTS:-}" ]; then');
  assert.ok(mode !== -1 && mode < body.indexOf("# --- G) self-heal"), "W25_APPDTS mode exits before the apply path");
});

/* Issue #10: webOS 11 refuses the service's Homebrew Channel calls ("Message not
 * processed") until org.webosbrew.hbchannel.service.group is in its client permissions. */
test("the boot hook adds the Homebrew Channel group to the service's permissions", function () {
  var fn = initFn("w25_hb_permission");
  if (process.platform === "darwin") fn = fn.replace("sed -i ", "sed -i '' ");
  function run(content) {
    var dir = tempDir("dts-perm-");
    var f = path.join(dir, "perm.json");
    write(f, content);
    var r = sh(["w25_log() { :; }", "HB_GROUP=org.webosbrew.hbchannel.service.group", "HB_PERM=" + f, fn, "w25_hb_permission"].join("\n"));
    assert.strictEqual(r.status, 0, r.stderr);
    return fs.readFileSync(f, "utf8");
  }
  var added = '{"io.github.josippapez.dtsenabler.service*":["public","org.webosbrew.hbchannel.service.group"]}';
  assert.strictEqual(run('{"io.github.josippapez.dtsenabler.service*":["public"]}'), added);
  assert.strictEqual(run(added), added);
  var other = '{"io.github.josippapez.dtsenabler.service*":["public"],"other":["x"]}';
  assert.strictEqual(run(other), other);
});

/* Issue #13: the luna hub drops any message over 128 KiB and the app only sees
 * "Message not processed". 2.7.45's Enable script was 133,818 bytes, so Enable
 * failed on every TV. It must stay under the limit with room to grow, and the
 * boot script it writes must still come out byte for byte. */
test("the Enable call fits a luna message and writes the exact boot script", function () {
  var script = service.w25Enable(false);
  var size = Buffer.byteLength(JSON.stringify({ command: script }));
  assert.ok(size < 120 * 1024, "Enable exec payload is " + size + " bytes; the hub drops anything over 131072");
  var lines = script.split("\n");
  var start = lines.findIndex(function (l) { return /^base64 -d <<'B64EOF' \| gzip -dc > /.test(l); });
  assert.ok(start !== -1, "boot script heredoc not found");
  var end = lines.indexOf("B64EOF", start);
  var dir = tempDir("dts-enable-");
  var out = path.join(dir, "init.sh");
  var block = [lines[start].replace(/> "[^"]*"$/, '> "' + out + '"')].concat(lines.slice(start + 1, end + 1));
  var r = sh(block.join("\n"));
  assert.strictEqual(r.status, 0, r.stderr);
  assert.strictEqual(fs.readFileSync(out, "utf8"), service.w25InitScriptBody());
});

test("profile 7: LG's RPU library where we know the build, our own conversion elsewhere", function () {
  var dir = tempDir("dts-p7-parser-");
  var at = function (f) { return path.join(dir, f); };
  var staged = at("staged.so"), old = at("old.so"), lx = at("lx.so"), omx = at("omx.so"), flag = at("p7-own"), marker = at("run/p7-own-rpu");
  write(staged, "parser that reads " + marker);
  write(old, "parser from an earlier version");
  write(lx, "");
  write(omx, "");
  // C5 and the rest of webOS 25, webOS 26 (#83), C6 and G6.
  var lg = ["a7434cf3b77c46be2d806e17bf38bfaeacfa51decec6fc64ee75089707827c83",
    "0b9a2d14c354a4219eac35520270b7713bf1450e402adaa1007c60e0737cf39a",
    "172be3da94259af739b582bd2f95928a44fe6bb30c98796104cd0cb1338f4194"];
  var script = [
    "set -u",
    "MYLIBS= LD_SO=trace_loader P7_OWN=" + marker + " P7_FLAG=" + flag,
    'w25_log() { echo "log $*"; }',
    'sha256sum() { [ "$1" = /usr/lib/librpu_m.so ] && [ -n "$NATIVE_HASH" ] && printf "%s  %s\\n" "$NATIVE_HASH" "$1"; }',
    'trace_loader() { printf "%s\\n" "$TRACE_OUTPUT"; return "$TRACE_STATUS"; }',
    initFn("w25_p7_wanted"),
    initFn("w25_p7_parser_ready"),
    'if w25_p7_parser_ready; then echo ready; fi; echo "$P7_KIND|$P7_WHY"'
  ].join("\n");
  // want: the marker's word, "" where the parser runs without one, null where the stock parser stays.
  function check(over, kind, want, why) {
    fs.rmSync(flag, { force: true });
    if (over.flag) write(flag, over.flag + "\n");
    write(marker, "left by the last run");
    var res = sh(script, Object.assign({ MYPARSE: staged, LGPARSE: staged, LXVDEC: lx, LGOMX: at("none"), NATIVE_HASH: "another build",
      TRACE_OUTPUT: "", TRACE_STATUS: "0" }, over));
    var said = JSON.stringify(over) + "\n" + res.stdout + res.stderr;
    assert.strictEqual(res.status, 0, said);
    assert.strictEqual(/^ready$/m.test(res.stdout), want !== null, said);
    assert.strictEqual(fs.existsSync(marker) ? fs.readFileSync(marker, "utf8").trim() : "", want || "", said);
    assert.ok(res.stdout.trim().endsWith(kind + "|" + why), said);
  }
  var bound = "our parser is not bound";   // until the registry is proven
  lg.forEach(function (hash) {
    check({ NATIVE_HASH: hash }, "lg", "", bound);
    // The switch is for the other TVs, and a parser from before it still works here.
    check({ NATIVE_HASH: hash, flag: "off", MYPARSE: old }, "lg", "", bound);
  });
  var realtek = { LXVDEC: at("none"), LGOMX: omx, NATIVE_HASH: "" };
  check({}, "own", "rpu", bound);
  check({ NATIVE_HASH: "" }, "own", "rpu", bound);
  check({ flag: "off" }, "own", null, "not switched on");
  check({ MYPARSE: old }, "own", null, "the installed parser is an old one");
  check(realtek, "base", null, "not switched on");
  check(Object.assign({ flag: "on" }, realtek), "base", "base", bound);
  check(Object.assign({ flag: "on" }, realtek, { MYPARSE: old }), "base", null, "the installed parser is an old one");
  check(Object.assign({ flag: "on" }, realtek, { LGOMX: at("none") }), "none", null, "this TV's video decoder is not one we know");
  [{ NATIVE_HASH: lg[0] }, {}].forEach(function (tv) {
    var kind = tv.NATIVE_HASH ? "lg" : "own";
    check(Object.assign({ TRACE_OUTPUT: "libdl.so.2 => not found" }, tv), kind, null, "loader could not resolve the parser dependencies");
    check(Object.assign({ TRACE_STATUS: "1" }, tv), kind, null, "loader could not resolve the parser dependencies");
    check(Object.assign({ MYPARSE: at("none") }, tv), "none", null, "the app has no parser for this TV");
    check(Object.assign({ LGPARSE: at("none") }, tv), "none", null, "the app has no parser for this TV");
  });
});

test("registry proof loads every factory from the bound video parser and only retries its failures", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-p7-registry-"));
  var events = path.join(dir, "events");
  var core = "dtsdec avdec_truehd adecswitch qtdemux tsdemux matroskademux".split(" ");
  var parsers = "h263parse h264parse diracparse mpegvideoparse mpeg4videoparse pngparse jpeg2000parse h265parse vc1parse vp9parse av1parse".split(" ");
  var script = [
    "set -u",
    "P7_WHY='our parser is not bound'",
    "LGPARSE=/usr/lib/gstreamer-1.0/libgstvideoparsersbad.so",
    "LGPSD=/usr/lib/gstreamer-1.0/libgstmpegpsdemux.so",
    'event() { printf "%s\\n" "$*" >> "$EVENTS"; }',
    'w25_bound() { [ "$1" = "$LGPARSE" ] && printf "%s\\n" "$PARSER_BOUND"; }',
    'grep() {',
    '  [ "$1" = -q ] || return 2',
    '  if [ "$2" = gst_vc1_parse_sequence_header ]; then [ "$3" = /usr/lib/libgstcodecparsers-1.0.so.0 ] && [ "$VC1_LIB" = 1 ]; return $?; fi',
    '  [ "$2" = " $LGPSD " ] && [ "$3" = /proc/mounts ] && [ "$PS_BOUND" = 1 ]',
    '}',
    'rm() { [ "$CLEAR_CACHE" = 1 ] && command rm "$@"; }',
    'w25_umount() { event detach; [ "$1" = "$LGPARSE" ] && [ "$DETACH_OK" = 1 ] || return 1; PARSER_BOUND=0; }',
    'w25_log() { event "$*"; }',
    'timeout() {',
    '  if [ "$1" = 5 ]; then [ "$3" = --no-colors ] && "$2" "$4"; return $?; fi',
    '  [ "$1" = 30 ] && [ "$GST_REGISTRY_1_0" = "$REG_NEW" ] && [ "$GST_REGISTRY_UPDATE" = yes ] && [ "$GST_REGISTRY_FORK" = no ] && [ ! -e "$REG_NEW" ] || return 2',
    '  event "scan $PARSER_BOUND"',
    '  status=$BOUND_SCAN; [ "$PARSER_BOUND" = 1 ] || status=$STOCK_SCAN',
    '  case "$status" in',
    '    empty) : > "$REG_NEW" ;;',
    '    timeout) printf "partial cache" > "$REG_NEW"; return 124 ;;',
    '    *) printf "registry cache" > "$REG_NEW" ;;',
    '  esac',
    '}',
    'inspect() {',
    '  [ "$GST_REGISTRY_1_0" = "$REG_NEW" ] && [ "$GST_REGISTRY_UPDATE" = no ] && [ "$GST_REGISTRY_FORK" = no ] || return 2',
    '  event "$1"',
    '  [ "$1" != "$MISSING" ] || return 1',
    '  filename=$LGPARSE',
    '  [ "$1" != "$FOREIGN" ] || filename=/mnt/lg/res/lglib/gstreamer-1.0/libgstvideoparsersbad.so',
    '  printf "Plugin Details:\\n  Filename                 %s\\n" "$filename"',
    '}',
    initFn("w25_reg_has_all").replaceAll("/usr/bin/gst-inspect-1.0", "inspect"),
    initFn("w25_scan_registry"),
    initFn("w25_prove_registry"),
    'w25_prove_registry; printf "%s:%s\\n" "$?" "$REG_MISS"'
  ].join("\n");

  function check(overrides, result, expected) {
    write(events, "");
    var env = {
      EVENTS: events, LOG: path.join(dir, "log"), REG_NEW: path.join(dir, "registry"),
      PARSER_BOUND: "1", PS_BOUND: "0", DETACH_OK: "1", MISSING: "", FOREIGN: "",
      CLEAR_CACHE: "1", BOUND_SCAN: "ok", STOCK_SCAN: "ok", VC1_LIB: "1"
    };
    write(env.REG_NEW, "stale registry cache");
    var run = sh(script, Object.assign(env, overrides));
    assert.strictEqual(run.status, 0, run.stderr);
    assert.strictEqual(run.stdout.trim(), result, JSON.stringify(overrides));
    assert.deepStrictEqual(fs.readFileSync(events, "utf8").trim().split("\n").filter(Boolean), expected);
  }

  function fallback(factory, inspected) {
    return ["scan 1"].concat(core, inspected, [
      "detach",
      "P7 parser removed after registry proof failed (" + factory + "); rescanning with the stock parser",
      "scan 0"
    ], core);
  }

  try {
    check({}, "0:", ["scan 1"].concat(core, parsers));
    // A C6: the codec parser library has no VC-1, so vc1parse is not asked for (#124).
    check({ VC1_LIB: "0", MISSING: "vc1parse" }, "0:", ["scan 1"].concat(core, parsers.filter(function (e) { return e !== "vc1parse"; })));
    check({ PARSER_BOUND: "0" }, "0:", ["scan 0"].concat(core));
    check({ MISSING: "qtdemux" }, "1:qtdemux", ["scan 1"].concat(core.slice(0, 4)));
    check({ PS_BOUND: "1", MISSING: "mpegpsdemux" }, "1:mpegpsdemux", ["scan 1"].concat(core, "mpegpsdemux"));
    check({ MISSING: "av1parse" }, "0:", fallback("av1parse", parsers));
    check({ FOREIGN: "vp9parse" }, "0:", fallback("vp9parse", parsers.slice(0, -1)));
    check({ MISSING: "av1parse", DETACH_OK: "0" }, "1:av1parse", ["scan 1"].concat(core, parsers, "detach"));
    check({ CLEAR_CACHE: "0" }, "1:could not clear the temporary registry cache", []);
    check({ BOUND_SCAN: "timeout" }, "1:fresh registry scan failed", ["scan 1"]);
    check({ BOUND_SCAN: "empty" }, "1:fresh registry scan produced no cache", ["scan 1"]);
    check({ MISSING: "av1parse", STOCK_SCAN: "timeout" }, "1:fresh registry scan failed", fallback("av1parse", parsers).slice(0, -core.length));
    check({ MISSING: "av1parse", STOCK_SCAN: "empty" }, "1:fresh registry scan produced no cache", fallback("av1parse", parsers).slice(0, -core.length));
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

// Issue #60: a G6 loads plugins from a third folder (hlsdemux2, dashdemux2), so
// a registry rebuilt from the two hardcoded ones dropped it.
test("registry rebuilds scan the plugin folders of the media pipeline", function () {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-gst-path-"));
  var two = "/usr/lib/gstreamer-1.0:/mnt/lg/res/lglib/gstreamer-1.0";
  var three = two + ":/usr/palm/resources/com.webos.resource.media-framework.resource/lib/gstreamer-1.0";
  var local = function (text) {
    return text.replaceAll("/tmp/", dir + "/").replaceAll("/proc/", dir + "/proc/").replaceAll("/etc/systemd/", dir + "/etc/systemd/");
  };
  var uninstall = fs.readFileSync(path.join(ROOT, "webos25/restore/uninstall.sh"), "utf8");
  var lookup = uninstall.slice(uninstall.indexOf("\nGST_PATH="), uninstall.indexOf("\nCLEAN_REG="));
  assert.match(lookup, /GST_PATH:=/, "uninstall plugin path lookup not found");
  var script = [
    "set -u",
    'w25_plugin_binds_present() { return 1; }',
    'w25_log() { :; }',
    'pgrep() { [ "$2" = starfish-media-pipeline ] && [ -n "$PIDS" ] && echo $PIDS; }',
    'timeout() { printf "%s\\n" "$GST_PLUGIN_PATH_1_0" >> "$OUT"; printf reg > "$GST_REGISTRY_1_0"; }',
    local(initFn("w25_gst_path")),
    local(initFn("w25_stock_registry")),
    initFn("w25_scan_registry"),
    "w25_stock_registry; w25_scan_registry",
    local(lookup),
    'echo "$GST_PATH" >> "$OUT"'
  ].join("\n");

  function check(pids, conf, environ, expected) {
    fs.rmSync(path.join(dir, "etc"), {recursive: true, force: true});
    fs.rmSync(path.join(dir, "proc"), {recursive: true, force: true});
    if (conf) write(path.join(dir, "etc/systemd/system.conf.d/81-ums.conf"), conf);
    if (environ) write(path.join(dir, "proc/42/environ"), environ);
    var env = {W25_HOME: "/home", OUT: path.join(dir, "out"), PIDS: pids, LOG: path.join(dir, "log"),
      REG: path.join(dir, "reg"), REG_NEW: path.join(dir, "regtmp")};
    write(env.OUT, "");
    var res = sh(script, env);
    assert.equal(res.status, 0, res.stderr);
    assert.deepEqual(fs.readFileSync(env.OUT, "utf8").trim().split("\n"),
      [expected, expected + ":/home/dts25", expected], JSON.stringify({pids, conf, environ}));
  }

  try {
    check("", "", "", two);
    check("", "DefaultEnvironment=GST_PLUGIN_PATH=/usr/lib/gstreamer-0.10\nDefaultEnvironment=GST_PLUGIN_PATH_1_0=" + three + "\n", "", three);
    // Any user can start a process with the name of the pipeline: its
    // environment must never choose the folders root loads plugins from.
    check("42", "DefaultEnvironment=GST_PLUGIN_PATH_1_0=" + two + "\n", "GST_PLUGIN_PATH_1_0=/media/developer/evil\0", two);
    check("42", "", "GST_PLUGIN_PATH_1_0=/media/developer/evil\0", two);
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("our registry is mounted over LG's, never written to disk, before the boot hook reports APPLIED", function () {
  var boot = service.w25InitScriptBody();
  var publish = /^w25_bind_registry\(\) \{\n[\s\S]+$/m.exec(boot);
  assert.ok(publish, "registry publication block not found");
  assert.doesNotMatch(boot, /cp -f "\$REG_(NEW|LIVE)"/);
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-registry-commit-"));
  var env = {
    REG: path.join(dir, "live"), REG_NEW: path.join(dir, "new"), REG_LIVE: path.join(dir, "bound"),
    LOG: path.join(dir, "log"), EVENTS: path.join(dir, "events"), VERDICT: "verified",
    LGPARSE: "/usr/lib/gstreamer-1.0/libgstvideoparsersbad.so", P7_DV: path.join(dir, "run/p7-dv"),
    P7_STATE: path.join(dir, "p7-state"), P7_OWN: path.join(dir, "none"), P7_KIND: "lg", P7_WHY: "our parser is not bound"
  };
  var script = [
    "set -u",
    'event() { printf "%s\\n" "$*" >> "$EVENTS"; }',
    'w25_prove_registry() { REG_MISS=qtdemux; [ "$PROOF_OK" = 1 ]; }',
    'w25_log() { :; }',
    'toast() { :; }',
    'w25_bound() { [ "$1" = "$LGPARSE" ] && echo "$PARSER_BOUND"; }',
    'w25_umount() { event "umount $(basename "$1")"; }',
    'w25_refresh_media_workers() { event refresh; }',
    'w25_take_over() { event take-over; }',
    'w25_appdts_start() { event appdts; }',
    'w25_guard_start() { event guard; }',
    'w25_guard_stop() { :; }',
    'w25_pt_stop_soft() { event stop-passthrough; }',
    'w25_kmod_stop_soft() { :; }',
    'w25_fel_drop() { :; }',
    'w25_drop_binds() { event unmount; }',
    'w25_reg_is_ours() { return 1; }',
    'mount() { event "bind $(cat "$3")"; [ "$MOUNT_OK" = 1 ]; }',
    'w25_edid_saved() { return 1; }',
    initFn("w25_stand_down"), initFn("w25_refuse"),
    publish[0]
  ].join("\n");

  function check(proof, mount, stdout, events, parser, marker) {
    write(env.REG, "original");
    write(env.REG_NEW, "replacement");
    write(env.EVENTS, "");
    fs.rmSync(path.join(dir, "run"), { recursive: true, force: true });
    var result = sh(script, Object.assign({}, env, { PROOF_OK: proof, MOUNT_OK: mount, PARSER_BOUND: parser || "0", HDMI_DTS_FLAG: "/nonexistent" }));
    assert.strictEqual(result.status, 0, result.stderr);
    assert.strictEqual(result.stdout.trim(), stdout);
    assert.deepStrictEqual(fs.readFileSync(env.EVENTS, "utf8").trim().split("\n"), events);
    assert.strictEqual(fs.readFileSync(env.REG, "utf8"), "original", "LG's file on disk stays");
    assert.strictEqual(fs.existsSync(env.P7_DV), !!marker, "P7 Dolby Vision marker");
    if (stdout === "APPLIED=verified")
      assert.strictEqual(fs.readFileSync(env.P7_STATE, "utf8").trim(), marker ? "lg" : "lg our parser is not bound", "what the app shows");
  }

  var refusal = "REFUSED=pipeline\nREASON=", stop = ["stop-passthrough", "unmount"];
  var commit = ["umount live", "bind replacement"];
  try {
    check("1", "1", "APPLIED=verified", commit.concat("refresh", "take-over", "appdts", "guard"));
    // Our demuxers tag profile 7 as Dolby Vision only while our parser is bound.
    check("1", "1", "APPLIED=verified", commit.concat("refresh", "take-over", "appdts", "guard"), "1", true);
    check("0", "1", refusal + "the regenerated plugin registry failed validation (qtdemux)", stop, "1", false);
    check("1", "0", refusal + "could not mount the regenerated plugin registry", commit.concat(stop));
  } finally {
    fs.rmSync(dir, { recursive: true, force: true });
  }
});

test("the P7 Dolby Vision marker is cleared before the demuxers are bound", function () {
  var boot = service.w25InitScriptBody();
  var clear = boot.indexOf('\nrm -f "$P7_DV"\n');
  assert.ok(clear > 0, "marker is never cleared");
  assert.ok(clear < boot.indexOf('mount -n --bind -o ro "$MYMKV" "$LGMKV"'), "marker cleared after the demuxer binds");
});

/* The generated script must resolve $APPBASE, not carry it as a literal.
 *
 * Regression for issue #1's actual cause: c2Q() single-quotes every config value,
 * which is correct for all of them except the payload path -- the one value that
 * deliberately contains a shell variable. Emitting C2_PAYLOAD='$APPBASE/payload/cx'
 * made the existence check test a path containing a dollar sign, so every C2 enable
 * failed as "payload file absent" and rolled back. No C2/G2 TV had ever completed
 * an enable because of it.
 *
 * Every other test builds the script with testOverrides, which substitutes a real
 * temp path and so never exercises the indirection. This one deliberately uses the
 * DEFAULT config. */
test("the default generated script expands $APPBASE in the payload path", function () {
  var script = service.c2Enable(true);

  var line = script.split("\n").filter(function (l) { return l.indexOf("C2_PAYLOAD=") === 0; })[0];
  assert.ok(line, "no C2_PAYLOAD assignment in the generated script");
  assert.ok(line.indexOf("'$APPBASE") === -1,
    "C2_PAYLOAD must not be single-quoted around $APPBASE: " + line);

  // Behavioral, not just textual: run the prelude plus the assignment and confirm
  // the value the script would actually use contains no unexpanded variable.
  var prelude = script.split("\n").slice(0, 30).filter(function (l) {
    return l.indexOf("APPBASE=") === 0 || l.indexOf("C2_PAYLOAD=") === 0;
  }).join("\n");
  var r = sh(prelude + '\nprintf "%s" "$C2_PAYLOAD"');
  assert.strictEqual(r.status, 0, "prelude failed: " + r.stderr);
  assert.ok(r.stdout.indexOf("$") === -1,
    "resolved payload path still contains a variable: " + r.stdout);
  assert.match(r.stdout, /\/payload\/cx$/);
});

/* A `refused` SHA verdict must say WHICH fault occurred.
 *
 * From issue #1: after an interrupted enable, every stock hash came back empty and
 * the app said only "SHA-256 is unavailable or returned an invalid digest". That one
 * sentence covers three different faults -- no hashing tool, unreadable targets, and
 * a malformed digest -- and because !hashable is evaluated before the foreign-bind
 * case it also masks a leftover bind. The owner had no way to act on it. */
test("the SHA refusal distinguishes no-tool, unreadable, and malformed", function () {
  var full = "a".repeat(64);

  var noTool = service.compatVerdict(C.C2, {C2_HASH_TOOL: "0", C2_GSTCOOL_SHA256: ""});
  assert.strictEqual(noTool.verdict, "refused");
  assert.match(noTool.verdictReason, /No working sha256sum/);

  // Tool present, targets unreadable: name them and point at the likely cause.
  var unreadable = service.compatVerdict(C.C2, {
    C2_HASH_TOOL: "1", C2_LIBAV_SHA256: "", C2_ISOMP4_SHA256: "",
    C2_MATROSKA_SHA256: "", C2_GSTCOOL_SHA256: ""
  });
  assert.strictEqual(unreadable.verdict, "refused");
  assert.strictEqual(unreadable.canForce, false);
  assert.match(unreadable.verdictReason, /Could not read these stock files/);
  assert.match(unreadable.verdictReason, /libgstlibav\.so/);
  assert.match(unreadable.verdictReason, /libgstmatroska\.so/);
  assert.match(unreadable.verdictReason, /reboot/i);

  // A digest that is present but not 64 hex chars is a different fault, and must
  // NOT be reported as an unreadable file.
  var malformed = service.compatVerdict(C.C2, {
    C2_HASH_TOOL: "1", C2_LIBAV_SHA256: full, C2_ISOMP4_SHA256: full,
    C2_MATROSKA_SHA256: full, C2_GSTCOOL_SHA256: "zz"
  });
  assert.strictEqual(malformed.verdict, "refused");
  assert.match(malformed.verdictReason, /invalid digest/);
  assert.ok(malformed.verdictReason.indexOf("Could not read") === -1,
    "a malformed digest must not be reported as an unreadable file");
});

/* Every generated C2 script must define $APPBASE before using it.
 *
 * All of them run under `set -u`, and only two of the six that embed the C2 vars
 * prepended APPBASE_PRELUDE. When C2_PAYLOAD started expanding $APPBASE (2.7.7),
 * DETECT_PROBE and the boot hook died on that assignment line and every line after
 * it silently never ran -- the C2 fields came back empty and the app refused with
 * "no working sha256sum". 2.7.7 was verified against the enable script only, which
 * was one of the two that happened to be correct. */
/* Same failure on webOS 25: w25AppDtsSteps copied $APPBASE/payload/... under `set -u`
 * without the prelude, so "Show DTS tracks in apps" stopped right after writing the
 * marker and only took effect at the next boot (c0ssie1's CS and our C5, 2.7.77). */
test("every generated webOS 25 script defines $APPBASE before using it", function () {
  var scripts = {
    "w25AppDtsSteps(on)": service.w25AppDtsSteps(true),
    "w25AppDtsSteps(off)": service.w25AppDtsSteps(false),
    "w25Enable": service.w25Enable(false),
    "w25Disable": service.w25Disable(),
    "w25Uninstall": service.w25Uninstall(),
    "w25InitScriptBody": service.w25InitScriptBody(),
    "w25PassthroughSteps(on)": service.w25PassthroughSteps(true),
    "w25PassthroughSteps(off)": service.w25PassthroughSteps(false),
    "w25PassthroughSteps(hd)": service.w25PassthroughSteps(true, true)
  };
  Object.keys(scripts).forEach(function (name) {
    // As the service sends it: rootExec's prelude goes first.
    var lines = (name === "w25InitScriptBody" ? "" : HOME_PRELUDE + "\n").concat(scripts[name]).split("\n");
    var use = lines.findIndex(function (l) {
      return l.indexOf("$APPBASE") >= 0 && l.indexOf("APPBASE=/media") !== 0;
    });
    if (use === -1) return;
    var def = lines.findIndex(function (l) { return l.indexOf("APPBASE=") === 0; });
    assert.notStrictEqual(def, -1, name + " uses $APPBASE but never defines it");
    assert.ok(def < use, name + " defines APPBASE at line " + def + " but uses it at " + use);
  });
});

test("every generated C2 script defines $APPBASE before using it", function () {
  var scripts = {
    DETECT_PROBE: service.DETECT_PROBE,
    c2Enable: service.c2Enable(true),
    c2Disable: service.c2Disable(false),
    c2InitScriptBody: service.c2InitScriptBody(),
    c2StatusProbe: service.c2StatusProbe(),
    c2SelfTest: service.c2SelfTest()
  };
  Object.keys(scripts).forEach(function (name) {
    var lines = scripts[name].split("\n");
    var use = lines.findIndex(function (l) {
      return l.indexOf("$APPBASE") >= 0 && l.indexOf("APPBASE=/media") !== 0;
    });
    if (use === -1) return;                       // does not use it: nothing to prove
    var def = lines.findIndex(function (l) { return l.indexOf("APPBASE=") === 0; });
    assert.notStrictEqual(def, -1, name + " uses $APPBASE but never defines it");
    assert.ok(def < use,
      name + " defines APPBASE at line " + def + " but uses it at " + use);
  });

  // Behavioral: the probe must run to completion under `set -u` on a machine with
  // none of the TV's tools, and still emit its C2 fields. An unbound variable would
  // abort it mid-script with a zero exit from the last successful echo.
  var r = sh(service.DETECT_PROBE, {PATH: pathWithoutGst()});
  assert.strictEqual(r.status, 0, "probe exited " + r.status + ": " + r.stderr);
  assert.ok(r.stderr.indexOf("unbound variable") === -1,
    "probe hit an unbound variable: " + r.stderr);
  ["C2_HASH_TOOL=", "C2_OWNED=", "C2_FOREIGN=", "C2_MOUNT_LIBAV="].forEach(function (k) {
    assert.ok(r.stdout.indexOf("\n" + k) >= 0 || r.stdout.indexOf(k) === 0,
      "probe did not emit " + k + " (it aborted before the C2 block)");
  });
});

/* Every self-test case the C2 shell can emit must be mapped by the handler.
 *
 * check-kv-sync.js covers the UPPER_SNAKE probe keys, but cannot judge the short
 * lowercase self-test keys (`mp4`, `ts`, `m2ts`) because those substrings appear all
 * over service.js and app.js. That is exactly the gap the 2.7.14 bug fell through:
 * the shell ran ts/m2ts and the handler's file map listed only mp4, so the results
 * were discarded and the UI showed "-" while all three clips actually played. */
test("the C2 self-test handler maps every case its shell can emit", function () {
  var shell = service.c2SelfTest();

  // Cases the shell can produce: the literal mp4 echo plus the `for c in ...` loop.
  var emitted = {};
  (shell.match(/echo\s+"([a-z0-9]+)=(?:PASS|FAIL)/g) || []).forEach(function (m) {
    emitted[m.replace(/echo\s+"/, "").replace(/=.*/, "")] = true;
  });
  var loop = shell.match(/for\s+c\s+in\s+([a-z0-9 ]+);\s*do/);
  if (loop) loop[1].trim().split(/\s+/).forEach(function (w) { emitted[w] = true; });

  assert.ok(emitted.mp4, "the self-test must still cover mp4");
  assert.ok(emitted.ts && emitted.m2ts,
    "the self-test shell should emit ts and m2ts; got " + Object.keys(emitted).join(","));

  // The handler's file map is the consumer. Read it out of the source rather than
  // duplicating the list here, so the test tracks the real mapping.
  var src = require("./helpers").serviceSource();
  var mapLine = src.match(/var files = \{([^}]*)\};/);
  assert.ok(mapLine, "could not find the self-test file map in the handler");
  var mapped = {};
  (mapLine[1].match(/([a-z0-9]+)\s*:/g) || []).forEach(function (k) {
    mapped[k.replace(/\s*:$/, "")] = true;
  });

  Object.keys(emitted).forEach(function (k) {
    assert.ok(mapped[k],
      "the C2 self-test shell emits '" + k + "=' but the handler's file map does not " +
      "list it, so that result is silently discarded (this is the 2.7.14 bug)");
  });
});

/* Issue #55: a forced webOS 25 install logged the C2 installer's mount inspection,
 * which reads our own webOS 25 binds as "foreign" (C2_FOREIGN=1, C2_INSPECT_OK=0),
 * and the owner of that TV took it for the reason DTS did not play. Those fields
 * describe a C2 install, so the app log carries them only where one applies. */
test("the app log carries the C2 mount inspection only where a C2 install applies", function () {
  var loadService = require("./helpers").loadService;
  var c2Fields = /^(C2_OWNED|C2_FOREIGN|C2_INSPECT_OK|C2_RECOVERY_PRESENT|inspectReason|mountDebug|mounts)=/;
  var probes = {C2_OWNED: "0", C2_FOREIGN: "1", C2_INSPECT_OK: "0", C2_RECOVERY_PRESENT: "0",
    C2_INSPECT_REASON: "foreign, stacked, duplicate, or ambiguous mount at /usr/lib/gstreamer-1.0/libgstlibav.so",
    C2_MOUNT_DEBUG: "LIBAV[foreign,n=1]", C2_MOUNT_LIBAV: "foreign",
    C2_LIBAV_SHA256: "a".repeat(64), PRODUCT_ID: "75UT81006LA.BPIFLJP"};
  function logged(profile, extra) {
    var entries = [];
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: Object.assign({}, probes, extra || {})}); },
      rootExec: function () { return Promise.resolve({stdout: "", stderr: ""}); },
      logEvent: function (tag, fields) { entries.push({tag: tag, fields: fields}); return Promise.resolve(null); }
    });
    return new Promise(function (resolve) { m.handlers.detect({payload: {}, respond: resolve}); }).then(function () {
      var entry = entries.filter(function (e) { return e.tag === "detect"; })[0];
      assert.ok(entry, "detect wrote no log entry");
      return entry.fields;
    });
  }
  return Promise.all([
    logged("webos25-armel-gst124").then(function (fields) {
      var c2 = fields.filter(function (f) { return c2Fields.test(f); });
      assert.equal(c2.length, 0, "a webOS 25 status must not carry the C2 installer's mount verdicts: " + c2.join(" "));
      assert.ok(fields.indexOf("libgstlibav=" + "a".repeat(64)) >= 0, "the plugin hashes stay");
      assert.ok(fields.indexOf("PRODUCT_ID=75UT81006LA.BPIFLJP") >= 0);
    }),
    logged("webos25-armel-gst124", {C2_OWNED: "1"}).then(function (fields) {
      assert.ok(fields.indexOf("C2_FOREIGN=1") >= 0, "a leftover C2 install is still diagnosed");
    }),
    logged(C.C2).then(function (fields) {
      assert.ok(fields.indexOf("C2_FOREIGN=1") >= 0, "the C2 profile keeps its inspection");
      assert.ok(fields.some(function (f) { return /^mountDebug=LIBAV\[foreign/.test(f); }));
    })
  ]);
});

test("status says when the removed app is still being cleaned up, whatever the TV reads as", function () {
  var loadService = require("./helpers").loadService;
  function cleaning(profile, value) {
    var m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {CLEANING_UP: value}}); },
      rootExec: function () { return Promise.resolve({stdout: "", stderr: ""}); }
    });
    return new Promise(function (resolve) { m.handlers.status({payload: {}, respond: resolve}); })
      .then(function (s) { return s.cleaningUp; });
  }
  return Promise.all([cleaning("webos25-armel-gst124", "1"), cleaning("unknown", "1"), cleaning("webos25-armel-gst124", "0"), cleaning("unknown")])
    .then(function (seen) { assert.deepEqual(seen, [true, true, false, false]); });
});
