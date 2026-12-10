"use strict";
/* What Remove (and the explicit "DTS-HD off") must not leave behind. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var os = require("node:os");
var path = require("node:path");
var h = require("./helpers");

var ENV_OFF = "if grep -q libearcdtsx /var/systemd/system/env/arccontroller.env 2>/dev/null; then rm -f /var/systemd/system/env/arccontroller.env; fi";

// The DTS:X switch is offered wherever arccontroller reads its env file, so a C1, CX or C2
// that turned it on kept the hook after Remove.
test("Remove turns DTS:X off on the CX and C2 profiles too", function () {
  var cx = h.service.cxUninstall();
  assert.ok(cx.indexOf(ENV_OFF) !== -1, "CX uninstall removes our DTS:X env file");
  assert.ok(cx.indexOf("systemctl restart arccontroller") !== -1, "and restarts arccontroller");
  assert.ok(cx.indexOf(ENV_OFF) < cx.lastIndexOf("echo OK"), "before it reports OK");

  var f = h.fixture(), o = f.overrides();
  var c2 = h.service.c2Disable(true, o);
  assert.ok(c2.indexOf(ENV_OFF) !== -1, "C2 uninstall removes our DTS:X env file");
  assert.ok(c2.indexOf(ENV_OFF) < c2.lastIndexOf("echo OK"), "before it reports OK");
  // Disable keeps it, like every other marker, so Enable restores the same state.
  assert.ok(h.service.c2Disable(false, o).indexOf(ENV_OFF) === -1, "C2 Disable leaves DTS:X alone");
  assert.ok(h.service.cxDisable().indexOf(ENV_OFF) === -1, "CX Disable leaves DTS:X alone");
});

/* The disable steps' read of what "Show DTS tracks in apps: off" left behind. */
function appDtsOff(stock, edidAfter) {
  var dir = fs.mkdtempSync(path.join(os.tmpdir(), "dts-warn-edid-"));
  var lls = path.join(dir, "factorydb.json"), init = path.join(dir, "init_dts25.sh");
  h.write(lls, '{"tv.model":{"edidType":"' + stock + '"}}');
  h.write(init, '# W25_APPDTS=on|off\necho "EDIDTYPE=' + edidAfter + '"\n');
  var lines = h.service.w25Disable().split("\n");
  var from = lines.findIndex(function (l) { return l.indexOf('if grep -q "W25_APPDTS=on|off"') === 0; });
  var block = lines.slice(from, lines.indexOf("fi", from) + 1).join("\n")
    .split("/var/lib/webosbrew/dts25/init_dts25.sh").join(init);
  assert.ok(from !== -1 && block.length, "the revert block is in Disable");
  var stockFn = h.service.w25InitScriptBody().split("\n").filter(function (l) { return l.indexOf("w25_edid_stock() { ") === 0; });
  assert.equal(stockFn.length, 1);
  var r = h.sh(["set -u", "LLS=" + lls, stockFn[0], block].join("\n"));
  assert.equal(r.status, 0, r.stderr);
  return r.stdout;
}

// Disable and Remove share these steps. When configd does not answer, edidType keeps its dts
// form and the factory value is not back; Remove still deleted everything and said nothing.
test("Disable and Remove warn when edidType still lists DTS after the off mode", function () {
  assert.equal(appDtsOff("TrueHD", "TrueHD+dts"), "WARN_EDID=TrueHD+dts\n");
  assert.equal(appDtsOff("TrueHD", "TrueHD"), "", "factory value is back");
  assert.equal(appDtsOff("TrueHD+dts", "TrueHD+dts"), "", "a factory value with dts is not ours to undo");
  assert.equal(appDtsOff("TrueHD", ""), "", "an older script with no EDIDTYPE line says nothing");
  [h.service.w25Disable(), h.service.w25Uninstall()].forEach(function (s) {
    assert.ok(s.indexOf("WARN_EDID=") !== -1);
  });
});

function answer(action, stdout) {
  var s = h.loadService({
    detectProfile: function () { return Promise.resolve({profile: "webos25-armel-gst124", probes: {}}); },
    rootExec: function () { return Promise.resolve({stdout: stdout, stderr: ""}); },
    logActionResult: function () {}
  });
  return new Promise(function (resolve) { s.handlers[action]({payload: {}, respond: resolve}); });
}

test("the app surfaces the leftover edidType as a warning on Disable and Remove", async function () {
  for (var action of ["disable", "uninstall"]) {
    var r = await answer(action, "WARN_EDID=TrueHD+dts\nREG_REVERTED=1\nOK\n");
    assert.equal(r.returnValue, true, r.errorText);
    assert.match(r.warning, /Show DTS tracks in apps" is still on \(audio format TrueHD\+dts\)/);
    r = await answer(action, "REG_REVERTED=1\nOK\n");
    assert.equal(r.warning, undefined);
  }
});

// The Remove-defers-on-failed-registry case: the marker goes before the deferral gate.
test("a deferred Remove has already dropped the Show DTS tracks marker", function () {
  var u = h.service.w25Uninstall();
  var marker = u.indexOf('rm -f "/var/lib/webosbrew/dts25/appdts.enabled"');
  assert.ok(marker !== -1 && marker < u.indexOf("UNINSTALL_DEFERRED"));
});

// The switch is hidden while DTS-HD is off, so the marker came back on unasked at the next pick.
test("turning DTS-HD off clears My receiver plays DTS-HD anyway; other calls keep it", function () {
  var rx = 'rm -f "/var/lib/webosbrew/dts25/rx-plays-dtshd"';
  assert.ok(h.service.w25PassthroughSteps(true, false).indexOf(rx) !== -1);
  assert.ok(h.service.w25PassthroughSteps(false, false).indexOf(rx) !== -1);
  assert.ok(h.service.w25PassthroughSteps(true, true).indexOf(rx) === -1, "DTS-HD on keeps it");
  assert.ok(h.service.w25PassthroughSteps(false).indexOf(rx) === -1, "passthrough alone keeps it");
  assert.ok(h.service.w25Disable().indexOf(rx) === -1, "Disable keeps it");
});
