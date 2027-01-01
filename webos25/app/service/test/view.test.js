"use strict";
/* What the home, test and report screens show for each kind of TV: js/view.js against
 * the statuses in fixtures/ (each one says where it came from). */
var test = require("node:test");
var assert = require("node:assert");
var fs = require("node:fs");
var path = require("node:path");
var V = require("../../js/view.js");

function fx(name) {
  return JSON.parse(fs.readFileSync(path.join(__dirname, "fixtures", name + ".json"), "utf8"));
}
function tile(r, id) { return r.tiles.filter(function (t) { return t.id === id; })[0]; }
function with_(s, extra) { return Object.assign({}, s, extra); }

test("every fixture lands on its own kind of screen", function () {
  assert.deepStrictEqual(
    ["c1-03.21.05", "c1-03.53.45-hd44", "w25-c5", "w25-g5-webos26", "w25-kmod-untested", "c2", "cx", "native"]
      .map(function (n) { return V.kind(fx(n)); }),
    ["c1", "c1", "w25", "w25", "w25", "c2", "cx", "native"]);
  // An app-owned C2 install reports through the C2 branch even under the webOS 25 profile.
  assert.strictEqual(V.kind(with_(fx("w25-c5"), { c2Native: false })), "c2");
});

test("a C1 on an untested firmware can send DTS but not DTS-HD, and says why", function () {
  var s = fx("c1-03.21.05");
  var rows = V.testedRows(s);
  assert.deepStrictEqual(rows.map(function (r) { return r.state; }), ["warn", "ok", "warn"]);
  assert.strictEqual(rows[2].note, "Tested on firmware 03.53.45 only");
  var r = V.receiver(s);
  assert.strictEqual(r.choice, "dts");
  assert.strictEqual(tile(r, "dtshd").disabled, true);
  assert.strictEqual(tile(r, "dtshd").note, "Not tested on firmware 03.21.05 yet.");
  assert.deepStrictEqual(r.checks.map(function (c) { return c.ok; }), [true, true]);
  assert.strictEqual(r.howTo, "");
  assert.strictEqual(r.now.cls, "ok");
  assert.strictEqual(r.multich.show, false);
});

test("webOS 25 only says it waits for a receiver when the sound output is not known", function () {
  function now(out, hd) {
    var ok = /^external_(arc|optical) (passThrough|auto)$/.test(out);
    return V.receiver(with_(fx("w25-c5"), { active: true, passthroughRequested: true, passthroughHdRequested: hd,
      decodeDtsRequested: false, passthroughOutput: out, passthroughToReceiver: ok })).now;
  }
  [true, false].forEach(function (hd) {
    assert.deepStrictEqual(now("external_arc pcm", hd), { text: "Digital Sound Output is PCM. Set it to Pass Through.", cls: "warn" });
    assert.deepStrictEqual(now("tv_speaker passThrough", hd), { text: "Sound goes to the TV speakers or another output.", cls: "warn" });
    // WOW Orchestra, on a G5 (#133) and a C6.
    assert.deepStrictEqual(now("tv_speaker_external_arc passThrough", hd), { text: "Sound goes to the TV speakers and the soundbar together, so the app can't send DTS. Set Sound Out to the soundbar only.", cls: "warn" });
    assert.deepStrictEqual(now("", hd), { text: "Waiting for an ARC, eARC or optical receiver.", cls: "warn" });
    assert.strictEqual(now("external_arc passThrough", hd).cls, "ok");
  });
});

test("a C1 on 03.53.45 offers DTS-HD and shows it on", function () {
  var s = with_(fx("c1-03.53.45-hd44"), { arcLink: "earc" });
  assert.strictEqual(V.testedRows(s)[2].state, "ok");
  var r = V.receiver(s);
  assert.strictEqual(r.choice, "dtshd");
  assert.strictEqual(tile(r, "dtshd").disabled, false);
  assert.strictEqual(r.now.text, "DTS-HD goes to the eARC receiver.");
});

test("the C1's full-rate DTS-HD switch shows only while DTS-HD is picked", function () {
  var s = fx("c1-03.53.45-hd44");
  assert.deepStrictEqual(V.receiver(s).hbr, { show: true, checked: false, desc: "Keeps 96/24 tracks in DTS-HD and sends TrueHD to the receiver. Works on a C1.", text: "Off", cls: null, disabled: false, note: "" });
  var on = V.receiver(with_(s, { hd44HbrRequested: true, hd44HbrReady: true })).hbr;
  assert.deepStrictEqual([on.checked, on.text, on.cls], [true, "On", "ok"]);
  var waiting = V.receiver(with_(s, { hd44HbrRequested: true, hd44HbrReady: false })).hbr;
  assert.deepStrictEqual([waiting.text, waiting.cls], ["On, waiting for the kernel module. Use Restart TV in More settings.", "warn"]);
  assert.strictEqual(V.receiver(fx("c1-03.21.05")).hbr.show, false);
  assert.strictEqual(V.receiver(fx("w25-g5-webos26")).hbr.show, false);
});

test("the C1's experimental TrueHD switch shows on the C1 profile once DTS is enabled, off by default", function () {
  var s = with_(fx("c1-03.53.45-hd44"), { c1TrueHdAvailable: true, hookInstalled: true });
  assert.deepStrictEqual(V.receiver(s).c1TrueHd,
    { show: true, checked: false, desc: "Plays TrueHD as stereo. Not tested yet.", text: "Off", cls: null });
  var on = V.receiver(with_(s, { c1TrueHdRequested: true, c1TrueHdReady: true })).c1TrueHd;
  assert.deepStrictEqual([on.checked, on.text, on.cls], [true, "On", "ok"]);
  // A restart scans the plugins afresh, which is what registered it on a CX tester's TV.
  var pending = V.receiver(with_(s, { c1TrueHdRequested: true })).c1TrueHd;
  assert.deepStrictEqual([pending.text, pending.cls], ["On, not registered yet. Use Restart TV in More settings.", "warn"]);
  // CX testers have played TrueHD with it (#86); no C1 has yet.
  assert.strictEqual(V.receiver(with_(fx("cx"), { c1TrueHdAvailable: true, hookInstalled: true })).c1TrueHd.desc,
    "Plays TrueHD as stereo. Works on a CX.");
  assert.strictEqual(V.receiver(with_(s, { hookInstalled: false })).c1TrueHd.show, false);
  assert.strictEqual(V.receiver(fx("cx")).c1TrueHd.show, false);
  assert.strictEqual(V.receiver(fx("w25-g5-webos26")).c1TrueHd.show, false);
});

test("the C1 passes DTS through on Pass Through only, so Auto is flagged with the fix", function () {
  var r = V.receiver(with_(fx("c1-03.21.05"), { passthroughOutput: "external_arc auto", passthroughToReceiver: false }));
  assert.deepStrictEqual(r.checks.map(function (c) { return c.ok; }), [true, false]);
  assert.match(r.howTo, /Digital Sound Output > Pass Through/);
  // webOS 25 sends the DTS core on Auto too.
  var w = V.receiver(with_(fx("w25-c5"), { passthroughRequested: true, passthroughOutput: "external_arc auto" }));
  assert.deepStrictEqual(w.checks.map(function (c) { return c.ok; }), [true, true]);
});

test("webOS 25 with the receiver off: Off is picked and DTS-HD is still offered", function () {
  var s = fx("w25-c5");
  var r = V.receiver(s);
  assert.strictEqual(r.choice, "off");
  assert.deepStrictEqual(r.checks, []);
  assert.strictEqual(tile(r, "dtshd").disabled, false);
  assert.strictEqual(tile(r, "dts").note, "");
  assert.deepStrictEqual(V.testedRows(s).map(function (x) { return x.state; }), ["ok", "ok", "ok", "ok"]);
});

test("webOS 26 warns about DTS noise on the DTS tile and the tested list", function () {
  var s = fx("w25-g5-webos26");
  assert.match(tile(V.receiver(s), "dts").note, /Loud noise on webOS 26/);
  assert.strictEqual(V.testedRows(s)[1].state, "warn");
  // Plain DTS works inside the DTS-HD carrier (a C2 with an S95TR, #97), so the app points there.
  assert.match(V.testedRows(s)[1].note, /Use DTS-HD and TrueHD on eARC/);
  assert.strictEqual(V.testedRows(with_(s, { kmodRefusal: "Not on this TV.", kmodCanTry: false }))[1].note, "Loud noise on webOS 26");
  assert.strictEqual(tile(V.receiver(s), "dtshd").desc, "DTS, DTS-HD and TrueHD tracks over eARC.");
  assert.strictEqual(V.testedRows(s)[2].state, "ok");
  assert.strictEqual(V.testedRows(s)[2].note, "Works on a C2, C3, C4, G3, G4 and G5");
  for (var v of ["10.3.1", "6.5.0", "unknown"]) {
    assert.strictEqual(tile(V.receiver(with_(s, { webosVersion: v })), "dts").note, "", v);
  }
});

test("a receiver without DTS-HD: DTS-HD stays picked and the card says DTS is decoded", function () {
  var r = V.receiver(fx("w25-g5-webos26"));
  assert.strictEqual(r.choice, "dtshd");
  assert.match(r.now.text, /TrueHD goes to the receiver. The TV decodes DTS/);
  assert.deepStrictEqual([r.multich.show, r.multich.checked, r.multich.text], [true, true, "On"]);
});

test("webOS 25 and a receiver with plain DTS but no DTS-HD: TrueHD and plain DTS both go out", function () {
  // Discussion 155: a C5 with a Sonos Arc.
  var s = with_(fx("w25-g5-webos26"), { webosVersion: "10.3.1", multichRequested: false, multichToReceiver: false });
  function seen(x) { return [V.receiver(x).now.text, V.testExpected(x, "dts")]; }
  var plain = "TrueHD and plain DTS go to the receiver, because it doesn't take DTS-HD.";
  var decoded = "TrueHD goes to the receiver. The TV decodes DTS, because the receiver doesn't take DTS-HD.";
  assert.deepStrictEqual(seen(s), [plain, "dts"]);
  assert.match(V.receiver(s).rxPlaysDtshd.text, /gets plain DTS/);
  assert.match(V.receiver(s).multich.desc, /While this is off, your receiver gets DTS tracks as plain DTS/);
  // Decoded where the decoder decodes it: 5.1 PCM picked, no DTS on the list, Auto, webOS 26, or the old decoder before Apply.
  [{ multichRequested: true }, { rxNoDts: true }, { passthroughOutput: "external_arc auto" }, { webosVersion: "11.2.0" },
    { payloadStaleFiles: ["libgstdtsdec.so"] }].forEach(function (extra) {
    assert.deepStrictEqual(seen(with_(s, extra)), [decoded, "pcm"], JSON.stringify(extra));
  });
  assert.match(V.receiver(with_(s, { webosVersion: "11.2.0" })).rxPlaysDtshd.text, /The TV decodes DTS/);
  assert.ok(!/plain DTS/.test(V.receiver(with_(s, { rxNoDts: true })).multich.desc));
});

test("a C2 shows Decode TrueHD and 5.1 only where the service offers them", function () {
  var s = with_(fx("c2"), { active: true, hookInstalled: true, soundOutputNow: "external_arc auto" });
  assert.deepStrictEqual([V.receiver(s).c1TrueHd.show, V.receiver(s).multich.show, V.canPlayThd(s)], [false, false, false]);

  var offered = with_(s, { c1TrueHdAvailable: true, multichAvailable: true });
  var r = V.receiver(offered);
  assert.deepStrictEqual([r.c1TrueHd.text, r.c1TrueHd.desc], ["Off", "Plays TrueHD as stereo. Not tested on a TV yet."]);
  assert.deepStrictEqual([r.multich.text, r.multich.checked, r.multich.disabled, r.multich.desc],
    ["Off", false, false, "Needs eARC. 7.1 is mixed down to 5.1. Not tested on a TV yet."]);

  function multich(extra) { var m = V.receiver(with_(offered, extra)).multich; return [m.checked, m.text, m.cls]; }
  assert.deepStrictEqual(multich({ multichRequested: true }), [true, "On, not registered yet. Use Restart TV in More settings.", "warn"]);
  assert.deepStrictEqual(multich({ multichRequested: true, multichReady: true }),
    [true, "On, waiting for an eARC receiver with Digital Sound Output on Auto or Pass Through", "warn"]);
  assert.deepStrictEqual(multich({ multichRequested: true, multichReady: true, multichToReceiver: true }), [true, "On", "ok"]);
  assert.strictEqual(V.canPlayThd(with_(offered, { c1TrueHdReady: true })), true);
});

test("DTS-HD is greyed out with the reason when it cannot work", function () {
  var base = with_(fx("w25-c5"), { passthroughRequested: true });
  var cases = [
    [{ passthroughOutput: "external_optical passThrough" }, "Needs eARC. Optical carries only the DTS core."],
    [{ passthroughOutput: "tv_speaker passThrough" }, "Needs an eARC receiver as the sound output."],
    [{ kmodRefusal: "This TV only loads kernel modules signed by LG." }, "This TV only loads kernel modules signed by LG."]
  ];
  cases.forEach(function (c) {
    var t = tile(V.receiver(with_(base, c[0])), "dtshd");
    assert.deepStrictEqual([t.disabled, t.note], [true, c[1]], JSON.stringify(c[0]));
  });
});

test("an untested kernel: the DTS-HD tile itself is the Try anyway, after two presses", function () {
  var s = fx("w25-kmod-untested");
  var t = tile(V.receiver(s), "dtshd");
  assert.deepStrictEqual([t.disabled, t.noteKind], [false, "warn"]);
  assert.ok(/Press twice/.test(t.note), t.note);
  assert.strictEqual(V.testedRows(s)[2].state, "warn");
  var plan = V.planChoice(s, "dtshd");
  assert.strictEqual(plan.steps[plan.steps.length - 1].params.tryUnverified, true);
  assert.ok(plan.arm);
  // Passthrough off: it is turned on first, and the DTS-HD step still carries the opt-in.
  plan = V.planChoice(with_(s, { passthroughRequested: false }), "dtshd");
  assert.deepStrictEqual(plan.steps.map(function (st) { return !!st.params.tryUnverified; }), [false, true]);
});

// LG keeps the mode per input, so it can say Auto with Pass Through set for another (#76, and a G5 on 43.21.77).
test("a mode other than Pass Through doesn't lock DTS-HD, it takes two presses", function () {
  [["external_arc auto", "Auto"], ["external_arc pcm", "PCM"]].forEach(function (c) {
    ["passthroughOutput", "soundOutputNow"].forEach(function (from) {
      var o = {}; o[from] = c[0];
      var s = with_(fx("w25-c5"), o);
      var t = tile(V.receiver(s), "dtshd");
      assert.deepStrictEqual([t.disabled, t.note, t.noteKind],
        [false, "The TV says Digital Sound Output is on " + c[1] + ". LG saves it for each input, so set Pass Through while a film plays. Or press twice.", "warn"], from);
      assert.strictEqual(V.planChoice(s, "dtshd").arm, "Press again if it's on Pass Through. Start with the volume low");
    });
  });
  assert.strictEqual(V.planChoice(with_(fx("w25-c5"), { soundOutputNow: "external_arc passThrough" }), "dtshd").arm, "");
});

test("an untested kernel: the note names the mode too", function () {
  var s = with_(fx("w25-kmod-untested"), { passthroughOutput: "external_arc auto" });
  assert.deepStrictEqual([tile(V.receiver(s), "dtshd").disabled, tile(V.receiver(s), "dtshd").note],
    [false, "The TV says Digital Sound Output is on Auto. Not tested on this TV yet. Press twice to try it at your own risk."]);
});

test("a tested kernel loads DTS-HD on one press, with no opt-in", function () {
  var plan = V.planChoice(with_(fx("w25-c5"), { passthroughRequested: true }), "dtshd");
  assert.deepStrictEqual([plan.arm, !!plan.steps[0].params.tryUnverified], ["", false]);
});

test("C2, CX and native TVs: no receiver options, and the tested list says so", function () {
  ["c2", "cx"].forEach(function (n) {
    var r = V.receiver(fx(n));
    assert.strictEqual(r.show, true, n);
    assert.deepStrictEqual(r.tiles.map(function (t) { return t.disabled; }), [false, true, true], n);
    assert.strictEqual(r.choice, "off", n);
    assert.strictEqual(V.testedRows(fx(n))[1].state, "no", n);
    assert.deepStrictEqual(V.planChoice(fx(n), "dts").steps, [], n);
  });
  assert.strictEqual(V.receiver(fx("native")).show, false);
  assert.deepStrictEqual(V.testedRows(fx("native")).map(function (r) { return r.state; }), ["ok"]);
  assert.strictEqual(V.receiver({ profile: "webos23-w23h-diagnostic", verdict: "refused" }).show, false);
  // A C2 with LG files the app doesn't know (#139). One it offers Try anyway keeps both.
  assert.strictEqual(V.receiver({ profile: "webos22-o22-gst118", verdict: "refused", c2Native: false }).show, false);
  assert.deepStrictEqual(V.testedRows({ profile: "webos22-o22-gst118", verdict: "refused", c2Native: false }), []);
  assert.strictEqual(V.receiver({ profile: "webos22-o22-gst118", verdict: "unverified", c2Native: true }).show, true);
  assert.deepStrictEqual(V.testedRows({ profile: "webos23-w23h-diagnostic", verdict: "refused" }), []);
});

test("webOS 25 choices map to setPassthrough calls, DTS-HD from Off in two", function () {
  var off = fx("w25-c5");
  var dts = with_(off, { passthroughRequested: true, passthroughOutput: "external_arc passThrough" });
  var hd = with_(dts, { passthroughHdRequested: true });
  function calls(s, to) { return V.planChoice(s, to).steps.map(function (c) { return c.method + " " + JSON.stringify(c.params); }); }
  assert.deepStrictEqual(calls(off, "dtshd"), [
    'setPassthrough {"enabled":true}', 'setPassthrough {"enabled":true,"hd":true}']);
  assert.deepStrictEqual(calls(dts, "dtshd"), ['setPassthrough {"enabled":true,"hd":true}']);
  assert.deepStrictEqual(calls(hd, "dts"), ['setPassthrough {"enabled":true,"hd":false}']);
  assert.deepStrictEqual(calls(hd, "off"), ['setPassthrough {"enabled":false,"hd":false}']);
  assert.deepStrictEqual(calls(off, "dts"), ['setPassthrough {"enabled":true,"hd":false}']);
  assert.deepStrictEqual(calls(dts, "dts"), []);
  assert.strictEqual(V.planChoice(off, "dtshd").arm, "");
});

test("a CX on its known kernel can try DTS-HD, with a second press, and turn it off", function () {
  var cx = with_(fx("cx"), { hd44Available: true, hd44Match: false, arcLink: "earc" });
  var r = V.receiver(cx);
  assert.deepStrictEqual(r.tiles.map(function (t) { return t.disabled; }), [false, true, false]);
  assert.match(r.tiles[2].note, /not on the tested list. Press twice/);
  assert.strictEqual(r.hbr.show, false, "no kernel module, no Full-rate");
  assert.deepStrictEqual(V.planChoice(cx, "dtshd").steps, [{ method: "setHd44Passthrough", params: { enabled: true, tryUntested: true } }]);
  assert.match(V.planChoice(cx, "dtshd").arm, /Press again/);
  assert.deepStrictEqual(V.planChoice(cx, "dts").steps, []);
  assert.strictEqual(V.testedRows(cx)[2].state, "warn");
  var on = with_(cx, { hd44Requested: true, hd44Forced: true, hd44Output: "external_arc passThrough" });
  assert.strictEqual(V.receiver(on).choice, "dtshd");
  assert.strictEqual(V.receiver(on).now.text, "DTS-HD goes to the eARC receiver.");
  assert.strictEqual(V.receiver(on).tiles[2].note, "Trying it: not tested on this TV.");
  assert.deepStrictEqual(V.planChoice(on, "off").steps, [{ method: "setHd44Passthrough", params: { enabled: false } }]);
  assert.deepStrictEqual(V.receiver(with_(cx, { active: false })).tiles[2].disabled, true, "needs DTS on first");
});

test("a CX on the tested LG libraries (04.64.00) gets DTS-HD with one press", function () {
  var cx = with_(fx("cx"), { hd44Available: true, hd44Match: true });
  var r = V.receiver(cx);
  assert.strictEqual(r.tiles[2].disabled, false);
  assert.strictEqual(r.tiles[2].note, "", "no untested warning");
  assert.deepStrictEqual(V.planChoice(cx, "dtshd"), { steps: [{ method: "setHd44Passthrough", params: { enabled: true } }], arm: "" });
  assert.deepStrictEqual([V.testedRows(cx)[2].state, V.testedRows(cx)[2].note], ["ok", "Works on a CX with a Denon receiver"]);
  assert.match(V.receiver(with_(cx, { hd44Requested: true })).hbr.desc, /On a CX, the receiver switches modes a few times at the start/);
});

test("C1 choices: DTS-HD asks for a second press, and leaving it turns it off first", function () {
  var dts = fx("c1-03.21.05");
  var hd = fx("c1-03.53.45-hd44");
  function calls(s, to) { return V.planChoice(s, to).steps.map(function (c) { return c.method + " " + c.params.enabled; }); }
  assert.deepStrictEqual(calls(dts, "dtshd"), ["setHd44Passthrough true"]);
  assert.match(V.planChoice(dts, "dtshd").arm, /Press again/);
  assert.deepStrictEqual(calls(hd, "dts"), ["setHd44Passthrough false"]);
  assert.deepStrictEqual(calls(hd, "off"), ["setHd44Passthrough false", "setPassthrough false"]);
  assert.deepStrictEqual(calls(dts, "off"), ["setPassthrough false"]);
  assert.deepStrictEqual(calls(with_(dts, { passthroughRequested: false }), "dts"), ["setPassthrough true"]);
});

test("a webOS 6 TV with the LM21U chip points to Dolby Digital 5.1, and DTS takes a second press there", function () {
  var c1 = fx("c1-03.21.05");
  var b1 = with_(c1, { otaId: "HE_DTV_W21U_AFADATAA" });
  var b1Off = with_(b1, { passthroughRequested: false });
  assert.match(tile(V.receiver(b1Off), "dts").note, /QNED91 is silent with it.*press twice/);
  assert.match(tile(V.receiver(b1Off), "dd").note, /Works on a B1 and a QNED91/);
  assert.match(tile(V.receiver(b1), "dts").note, /Pick Dolby Digital 5\.1/);
  assert.deepStrictEqual([V.testedRows(b1)[1].state, V.testedRows(b1)[1].note], ["ok", "Works as Dolby Digital 5.1 on a B1 and a QNED91"]);
  assert.match(V.planChoice(b1Off, "dts").arm, /Press again/);
  assert.deepStrictEqual(V.planChoice(b1Off, "dts").steps, [{ method: "setPassthrough", params: { enabled: true } }]);
  assert.strictEqual(V.planChoice(b1, "off").arm, "");
  // Not turned on yet: that comes first.
  assert.strictEqual(tile(V.receiver(with_(b1Off, { hookInstalled: false })), "dts").note, "Turn on DTS first.");
  // The C1 itself (W21O) stays as it was.
  assert.strictEqual(tile(V.receiver(c1), "dts").note, "");
  assert.strictEqual(V.testedRows(c1)[1].note, "Works on a C1");
  assert.strictEqual(V.planChoice(with_(c1, { passthroughRequested: false }), "dts").arm, "");
});

test("the test result: works only when the receiver shows what was picked and skipping is fine", function () {
  var dts = fx("c1-03.21.05");
  assert.strictEqual(V.testVerdict(dts, "dts", "yes").ok, true);
  assert.strictEqual(V.testVerdict(dts, "pcm", "yes").title, "The TV decoded it instead");
  assert.strictEqual(V.testVerdict(dts, "dts", "silent").title, "It plays, but skipping breaks the sound");
  assert.strictEqual(V.testVerdict(dts, "noise", "yes").ok, false);
  assert.strictEqual(V.testVerdict(fx("c1-03.53.45-hd44"), "dts", "yes").title, "It may be DTS-HD");
  // Off: PCM or the TV speakers both count.
  var off = fx("w25-c5");
  assert.strictEqual(V.testVerdict(off, "tv", "yes").ok, true);
  assert.strictEqual(V.testVerdict(off, "pcm", "yes").ok, true);
  // A receiver without DTS-HD gets decoded DTS on purpose.
  assert.strictEqual(V.testExpected(fx("w25-g5-webos26"), "dts"), "pcm");
});

test("a blank soundbar display sends you to a USB file instead of a verdict", function () {
  var hd = fx("w25-g5-webos26");
  var thd = V.testVerdict(hd, "blank", "yes", "truehd");
  assert.deepStrictEqual([thd.ok, thd.title], [false, "The display didn't say what arrived"]);
  assert.match(thd.text, /TrueHD Atmos file from USB/);
  assert.match(V.testVerdict(hd, "blank", "yes", "dts").text, /DTS-HD MA or DTS:X file from USB/);
  assert.strictEqual(V.testVerdict(hd, "blank", "late", "dts").title, "It plays, but skipping breaks the sound");
});

test("on the TV speakers the test expects the TV to play it, whatever is sent to a receiver", function () {
  var hd = fx("w25-g5-webos26");
  assert.strictEqual(V.testExpected(hd, "dts", "tv"), "tv");
  assert.strictEqual(V.testVerdict(hd, "tv", "yes", "dts", "tv").ok, true);
  assert.strictEqual(V.testVerdict(hd, "dtshd", "yes", "dts", "tv").ok, false);
  assert.strictEqual(V.testVerdict(hd, "noise", "", "dts", "tv").title, "The TV played noise");
  assert.doesNotMatch(V.testVerdict(hd, "silent", "", "dts", "tv").text, /receiver/);
  assert.strictEqual(V.testingLabel(hd, "tv"), "Testing: DTS and TrueHD on the TV speakers");
  assert.strictEqual(V.testingLabel(fx("c1-03.21.05"), "tv"), "Testing: DTS on the TV speakers");
});

test("the TrueHD test: the receiver gets TrueHD only with DTS-HD and TrueHD picked on webOS 25", function () {
  var hd = fx("w25-g5-webos26");
  // TrueHD still goes out when the TV decodes DTS for a receiver without DTS-HD.
  assert.strictEqual(V.testExpected(hd, "truehd"), "truehd");
  assert.strictEqual(V.testExpected(fx("w25-kmod-untested"), "truehd"), "pcm");
  assert.strictEqual(V.testExpected(fx("w25-c5"), "truehd"), "pcm");
  var works = V.testVerdict(hd, "truehd", "yes", "truehd");
  assert.deepStrictEqual([works.ok, works.title, works.text],
    [true, "It works", "Your receiver gets Dolby TrueHD, and the sound comes back after skipping. Nothing else to do."]);
  assert.strictEqual(V.testVerdict(hd, "pcm", "yes", "truehd").text,
    "TrueHD didn't reach the receiver. Check the two settings on the Sound screen, then test again.");
  assert.match(V.testVerdict(fx("w25-c5"), "tv", "yes", "truehd").text, /^The TV plays TrueHD/);
  assert.deepStrictEqual(V.codecsFor(hd).map(function (c) { return c.id; }), ["dts", "truehd"]);
  assert.deepStrictEqual(V.codecsFor(fx("c1-03.21.05")).map(function (c) { return c.id; }), ["dts"]);
});

test("the report shows the TV, what was sent and the answers", function () {
  var rep = V.reportRows(fx("c1-03.21.05"), { kernel: "4.4.84-229.kcl4tv.5", appVersion: "2.91.0", log: "a\nb",
    tests: { dts: { display: "dts", skip: "silent", at: "5 Dec 2026, 20:14", ok: false } } });
  function val(rows, label) { return rows.filter(function (r) { return r[0] === label; })[0]; }
  assert.deepStrictEqual(val(rep.tv, "Kernel"), ["Kernel", "4.4.84-229.kcl4tv.5", null]);
  assert.deepStrictEqual(val(rep.tv, "DTS patch"), ["DTS patch", "On", "ok"]);
  assert.match(val(V.reportRows(fx("native"), {}).tv, "DTS patch")[1], /plays DTS by itself$/);
  assert.strictEqual(val(rep.what, "Sending")[1], "DTS to the receiver");
  assert.strictEqual(val(rep.what, "Sound output")[1], "HDMI ARC or eARC, Pass Through");
  assert.deepStrictEqual(val(rep.what, "DTS test"), ["DTS test", "DTS, stayed silent after a jump", "warn"]);
  assert.strictEqual(val(rep.what, "TrueHD test"), undefined);
  assert.strictEqual(val(rep.what, "Tested")[1], "5 Dec 2026, 20:14");
  assert.strictEqual(rep.log, "a\nb");
  var none = V.reportRows(fx("w25-g5-webos26"), {});
  assert.strictEqual(val(none.what, "DTS test")[1], "Not tested");
  assert.strictEqual(val(none.what, "TrueHD test")[1], "Not tested");
  assert.strictEqual(val(none.what, "Sending")[1], "DTS-HD and TrueHD to the receiver, decoded sound as 5.1 PCM");
  var both = V.reportRows(fx("w25-g5-webos26"), { tests: {
    dts: { display: "pcm", skip: "yes", at: "1", ok: true }, truehd: { display: "truehd", skip: "late", at: "2", ok: false } } });
  assert.deepStrictEqual(val(both.what, "DTS test"), ["DTS test", "PCM or Multi Ch, came back every time", "ok"]);
  assert.deepStrictEqual(val(both.what, "TrueHD test"), ["TrueHD test", "Dolby TrueHD, came back late after a jump", "warn"]);
  assert.strictEqual(val(both.what, "Tested")[1], "2");
  assert.match(V.reportText(both), /^Model: .*\n[\s\S]*TrueHD test: Dolby TrueHD, came back late after a jump\n[\s\S]*Last log lines:\nNo log lines yet\.$/);
});

test("the home card's state comes from the status", function () {
  var s = fx("w25-c5");
  assert.strictEqual(V.hero(s).state, "on");
  assert.strictEqual(V.hero(with_(s, { active: false })).state, "off");
  assert.strictEqual(V.hero(with_(s, { hookStale: true })).state, "refresh");
  assert.strictEqual(V.hero(with_(s, { active: false, payloadStale: true })).state, "refresh");
  assert.strictEqual(V.hero(with_(s, { soundStuck: true })).state, "on");
  assert.match(V.hero(with_(s, { soundStuck: true, hookStale: true })).title, /sound has stopped/);
  assert.strictEqual(V.hero(with_(s, { supported: false, verdict: "unverified" })).state, "unsupported");
  assert.match(V.hero(with_(s, { supported: false, verdict: "drift" })).title, /paused/);
  assert.strictEqual(V.hero(fx("native")).state, "native");
  ["unverified", "native", "verified"].forEach(function (verdict) {
    assert.strictEqual(V.hero(with_(s, { supported: false, verdict: verdict, cleaningUp: true })).state, "cleaning", verdict);
  });
  // A stale note on a TV the app refuses is not something Apply can fix.
  assert.strictEqual(V.hero(with_(s, { supported: false, verdict: "refused", hookStale: true })).state, "unsupported");
});

test("the receiver's own DTS-HD support shows only where the TV has seen it", function () {
  var s = with_(fx("w25-g5-webos26"), { passthroughHdReady: true });
  var r = V.receiver(s);
  assert.deepStrictEqual(r.checks.map(function (c) { return c.label; }), ["Sound output", "Digital Sound Output", "Your receiver"]);
  assert.deepStrictEqual(r.checks[2], { label: "Your receiver", value: "Doesn't list DTS-HD", ok: false });
  assert.strictEqual(r.howTo, "", "a receiver without DTS-HD is not a Pass Through problem");
  assert.strictEqual(tile(r, "dtshd").badge, "");
  var told = V.receiver(with_(s, { rxPlaysDtshd: true, decodeDtsRequested: false })).checks[2];
  assert.deepStrictEqual([told.value, told.ok], ["Told to expect DTS-HD", true]);
  var takes = V.receiver(with_(s, { decodeDtsRequested: false }));
  assert.deepStrictEqual([takes.checks[2].value, takes.checks[2].ok], ["Takes DTS-HD and TrueHD", true]);
  assert.strictEqual(tile(takes, "dtshd").badge, "Best for your receiver");
  // No receiver reading, or the other generations: no third check, no badge.
  assert.strictEqual(V.receiver(fx("w25-c5")).checks.length, 0);
  assert.strictEqual(V.receiver(fx("c1-03.53.45-hd44")).checks.length, 2);
});

test("where you listen follows the sound output, and guesses from the choice without one", function () {
  var s = fx("w25-c5");
  assert.strictEqual(V.listening(with_(s, { passthroughOutput: "external_arc passThrough" })), "rx");
  assert.strictEqual(V.listening(with_(s, { passthroughRequested: true, passthroughOutput: "external_optical auto" })), "rx");
  assert.strictEqual(V.listening(with_(s, { passthroughOutput: "tv_speaker pcm" })), "tv");
  assert.strictEqual(V.listening(s), "tv");
  assert.strictEqual(V.listening(with_(s, { passthroughRequested: true })), "rx");
});

test("the tile summaries say what is set now", function () {
  assert.strictEqual(V.volumeSummary({ dts: 0, truehd: 0 }), "DTS and TrueHD play at their normal level.");
  assert.strictEqual(V.volumeSummary({ dts: 3, truehd: 3 }), "DTS and TrueHD play +3 dB.");
  assert.strictEqual(V.volumeSummary({ dts: 1.5, truehd: -2 }), "DTS +1.5 dB, TrueHD -2 dB.");
  assert.strictEqual(V.soundSummary(fx("w25-c5")), "The TV decodes DTS and TrueHD.");
  assert.strictEqual(V.soundSummary(fx("native")), "");
});

test("the test pill says what the test checks", function () {
  var s = fx("w25-c5");
  assert.strictEqual(V.testingLabel(s), "Testing: the TV decodes it, so the receiver should show PCM");
  assert.strictEqual(V.testingLabel(with_(s, { passthroughRequested: true })), "Testing: DTS to the receiver");
  assert.strictEqual(V.testingLabel(fx("w25-g5-webos26")), "Testing: DTS-HD and TrueHD to the receiver, decoded sound as 5.1 PCM");
});

/* Prerequisite checks: a switch or tile is offered only where it can work, and says why when it can't. */
var TURN_ON = "Turn on DTS first.";

test("Turn on is offered only on a TV that is verified or opted in", function () {
  var off = with_(fx("w25-c5"), { active: false });
  assert.strictEqual(V.hero(off).state, "off");
  ["unverified", "drift", "refused", "gated"].forEach(function (verdict) {
    assert.strictEqual(V.hero(with_(off, { verdict: verdict })).state, "unsupported", verdict);
  });
  assert.strictEqual(V.hero(with_(off, { verdict: "forced" })).state, "off");
  // The first C2 install is always unverified, and its Turn on is refused without the opt-in.
  assert.strictEqual(V.hero(with_(fx("c2"), { active: false, verdict: "unverified" })).state, "unsupported");
  assert.strictEqual(V.hero(with_(fx("c2"), { active: true, verdict: "forced" })).state, "on");
  // Where it is already on, Turn off stays reachable. The C1 and CX have no verdict and keep Turn on.
  assert.strictEqual(V.hero(fx("w25-kmod-untested")).state, "on");
  assert.strictEqual(V.hero(with_(fx("c1-03.21.05"), { active: false })).state, "off");
  assert.strictEqual(V.hero(with_(fx("cx"), { active: false })).state, "off");
});

test("with DTS off, Sound says so and the receiver test is greyed", function () {
  var w25 = V.receiver(with_(fx("w25-c5"), { active: false }));
  assert.deepStrictEqual([w25.now.text, w25.now.cls, w25.test.disabled], ["DTS and TrueHD sound is off.", "warn", true]);
  assert.strictEqual(V.soundSummary(with_(fx("w25-c5"), { active: false })), "DTS and TrueHD sound is off.");
  // The C1 counts Enable as on.
  var c1 = V.receiver(with_(fx("c1-03.21.05"), { hookInstalled: false }));
  assert.deepStrictEqual([c1.now.text, c1.test.disabled], ["DTS sound is off.", true]);
  ["w25-c5", "c1-03.21.05", "c2", "cx"].forEach(function (n) {
    assert.strictEqual(V.receiver(fx(n)).test.disabled, false, n);
  });
});

test("with DTS off, the webOS 25 choices that send it, the volume and the app switches are greyed with the reason", function () {
  var s = with_(fx("w25-g5-webos26"), { active: false, passthroughRequested: false, passthroughHdRequested: false,
    multichRequested: false, rxPlaysDtshd: false, edidType: "TrueHD" });
  var r = V.receiver(s);
  ["dts", "dtshd"].forEach(function (id) {
    assert.deepStrictEqual([tile(r, id).disabled, tile(r, id).note], [true, TURN_ON], id);
  });
  assert.strictEqual(tile(r, "off").disabled, false);
  assert.deepStrictEqual([r.multich.disabled, r.multich.note], [true, TURN_ON]);
  var vol = V.volumeView(s);
  assert.deepStrictEqual([vol.disabled, vol.note], [true, TURN_ON]);
  assert.deepStrictEqual([V.appDtsView(s).disabled, V.appDtsView(s).note], [true, TURN_ON]);
  var rx = V.receiver(with_(s, { passthroughRequested: true, passthroughHdRequested: true })).rxPlaysDtshd;
  assert.deepStrictEqual([rx.disabled, rx.note], [true, TURN_ON]);
  // With DTS on nothing is greyed, and a switch that is already on can always be turned off.
  var on = with_(s, { active: true });
  assert.deepStrictEqual([tile(V.receiver(on), "dts").disabled, V.receiver(on).multich.disabled, V.volumeView(on).disabled, V.appDtsView(on).disabled],
    [false, false, false, false]);
  assert.match(V.receiver(with_(on, { passthroughOutput: "tv_speaker_external_arc passThrough" })).multich.desc, /soundbar gets Dolby\. Not tested on a TV yet\.$/);
  var stuck = V.receiver(with_(s, { multichRequested: true })).multich;
  assert.deepStrictEqual([stuck.checked, stuck.disabled, stuck.note], [true, false, ""]);
});

/* #75: plain DTS reached receivers as loud noise on webOS 26, one press away. */
test("webOS 26: DTS takes two presses, and without the second the TV decodes it", function () {
  var held = with_(fx("w25-g5-webos26"), { passthroughHdRequested: false, passthroughHdReady: false, decodeDtsRequested: false });
  // DTS picked in an older app: dtsdec decodes now, and the app says so.
  assert.strictEqual(V.choiceOf(held), "off");
  assert.strictEqual(V.receiver(held).now.text, "The TV decodes DTS and TrueHD.");
  var plan = V.planChoice(held, "dts");
  assert.deepStrictEqual(plan.steps, [{ method: "setPassthrough", params: { enabled: true, hd: false, tryPlainDts: true } }]);
  assert.strictEqual(plan.arm, "Press again once the receiver is turned down");
  assert.strictEqual(V.choiceOf(with_(held, { payloadStaleFiles: ["libgstdtsdec.so"] })), "dts", "the old decoder still sends it until Apply");
  var tried = with_(held, { plainDtsForced: true });
  assert.strictEqual(V.choiceOf(tried), "dts");
  assert.match(tile(V.receiver(tried), "dts").note, /pick Let the TV decode it/);
  assert.match(V.reportText(V.reportRows(tried, {})), /\nTried anyway: Plain DTS on webOS 26\n/);
  // DTS-HD picked but its route not ready used to fall back to the same noise.
  var waiting = with_(held, { passthroughHdRequested: true });
  assert.strictEqual(V.choiceOf(waiting), "dtshd");
  assert.deepStrictEqual(V.receiver(waiting).now, { text: "DTS-HD isn't ready, so the TV decodes DTS and TrueHD.", cls: "warn" });
  // webOS 25 is as it was.
  var w25 = with_(held, { webosVersion: "10.3.1" });
  assert.strictEqual(V.choiceOf(w25), "dts");
  assert.deepStrictEqual(V.planChoice(with_(w25, { passthroughRequested: false }), "dts"),
    { steps: [{ method: "setPassthrough", params: { enabled: true, hd: false } }], arm: "" });
});

var SINK_TRY = "This TV's LG audio sink build is not on the tested list. Press twice to try it at your own risk.";

test("an untested LG sink build: DTS-HD takes two presses and says why, after the TV settings", function () {
  var base = with_(fx("w25-c5"), { passthroughRequested: false });
  assert.strictEqual(tile(V.receiver(base), "dtshd").disabled, false);
  var untested = with_(base, { passthroughSinkOk: false });
  var sink = tile(V.receiver(untested), "dtshd");
  assert.deepStrictEqual([sink.disabled, sink.note, sink.noteKind], [false, SINK_TRY, "warn"]);
  // The second press carries the opt-in on the DTS-HD step only, and no kernel opt-in.
  var plan = V.planChoice(untested, "dtshd");
  assert.deepStrictEqual(plan.steps.map(function (st) { return st.params; }),
    [{ enabled: true }, { enabled: true, hd: true, tryUntestedSink: true }]);
  assert.strictEqual(plan.arm, "Press again to try it on a TV nobody has tested");
  assert.deepStrictEqual(V.planChoice(base, "dtshd").steps[1].params, { enabled: true, hd: true }, "a tested sink: no opt-in");
  // A TV setting or DTS being off is named first: those are not the user's to accept.
  [[{ soundOutputNow: "external_optical passThrough" }, "Needs eARC. Optical carries only the DTS core."],
   [{ active: false }, TURN_ON]].forEach(function (c) {
    var t = tile(V.receiver(with_(untested, c[0])), "dtshd");
    assert.deepStrictEqual([t.disabled, t.note], [true, c[1]], JSON.stringify(c[0]));
  });
  // A kernel the module refuses outright stays greyed whatever the sink.
  var signed = tile(V.receiver(with_(untested, { kmodRefusal: "This TV only loads kernel modules signed by LG." })), "dtshd");
  assert.deepStrictEqual([signed.disabled, signed.note], [true, "This TV only loads kernel modules signed by LG."]);
  // An untested kernel too: one note for both, and both opt-ins on the second press.
  var both = with_(fx("w25-kmod-untested"), { passthroughSinkOk: false });
  assert.deepStrictEqual([tile(V.receiver(both), "dtshd").disabled, tile(V.receiver(both), "dtshd").note],
    [false, "This TV's kernel and LG audio sink build are not on the tested list. Press twice to try it at your own risk."]);
  assert.deepStrictEqual(V.planChoice(both, "dtshd").steps[0].params, { enabled: true, hd: true, tryUnverified: true, tryUntestedSink: true });
});

test("DTS-HD tried on an untested LG sink says so on the choice, and the report lists it", function () {
  var on = with_(fx("w25-c5"), { passthroughRequested: true, passthroughHdRequested: true, passthroughOutput: "external_arc passThrough",
    passthroughToReceiver: true, passthroughHdReady: true, passthroughSinkOk: false, passthroughSinkForced: true });
  var t = tile(V.receiver(on), "dtshd");
  assert.deepStrictEqual([V.receiver(on).choice, t.disabled, t.note, t.noteKind], ["dtshd", false, "Trying it: not tested on this TV.", "warn"]);
  // Not ready yet: the reason it is not is the more useful note.
  var waiting = tile(V.receiver(with_(on, { passthroughHdReady: false, passthroughHdReason: "The DTS-HD kernel module is not loaded. Open the receiver log." })), "dtshd");
  assert.strictEqual(waiting.note, "The DTS-HD kernel module is not loaded. Open the receiver log.");
  assert.strictEqual(tile(V.receiver(with_(on, { passthroughSinkForced: false })), "dtshd").note, "");
  var row = V.reportRows(on, {}).what.filter(function (r) { return r[0] === "Tried anyway"; });
  assert.deepStrictEqual(row, [["Tried anyway", "DTS-HD on an untested LG audio sink build", "warn"]]);
  assert.match(V.reportText(V.reportRows(on, {})), /\nTried anyway: DTS-HD on an untested LG audio sink build\n/);
  assert.strictEqual(V.reportRows(fx("w25-c5"), {}).what.filter(function (r) { return r[0] === "Tried anyway"; }).length, 0);
});

test("the output read while the watcher is off applies to DTS-HD", function () {
  var base = with_(fx("w25-c5"), { passthroughRequested: false });
  [["external_optical passThrough", "Needs eARC. Optical carries only the DTS core."],
   ["tv_speaker passThrough", "Needs an eARC receiver as the sound output."]].forEach(function (c) {
    var t = tile(V.receiver(with_(base, { soundOutputNow: c[0] })), "dtshd");
    assert.deepStrictEqual([t.disabled, t.note], [true, c[1]], c[0]);
  });
  assert.strictEqual(tile(V.receiver(with_(base, { soundOutputNow: "external_arc passThrough", passthroughSinkOk: true })), "dtshd").disabled, false);
});

test("a C1 offers DTS and DTS-HD only once Enable has run, and DTS-HD only on analysed LG libraries", function () {
  var s = fx("c1-03.53.45-hd44");
  var fresh = with_(s, { hookInstalled: false, payloadStaged: false, passthroughRequested: false, hd44Requested: false });
  var r = V.receiver(fresh);
  [["dts"], ["dtshd"]].forEach(function (id) {
    assert.deepStrictEqual([tile(r, id[0]).disabled, tile(r, id[0]).note], [true, TURN_ON], id[0]);
  });
  assert.strictEqual(tile(r, "off").disabled, false);
  var staged = V.receiver(with_(fresh, { hookInstalled: true, payloadStaged: true }));
  assert.deepStrictEqual([tile(staged, "dts").disabled, tile(staged, "dtshd").disabled], [false, false]);
  var other = tile(V.receiver(with_(fresh, { hookInstalled: true, payloadStaged: true, hd44Match: false })), "dtshd");
  assert.deepStrictEqual([other.disabled, other.note, other.noteKind],
    [false, "This TV's LG audio libraries are not on the tested list. Press twice to try it at your own risk.", "warn"]);
  assert.strictEqual(tile(V.receiver(with_(fresh, { hookInstalled: true, payloadStaged: true, hd44Match: false })), "dts").disabled, false);
});

test("a C1 on untested LG libraries can try DTS-HD, and says so while it does", function () {
  var dts = with_(fx("c1-03.53.45-hd44"), { hd44Requested: false, hd44Match: false, hd44Ddp: false });
  var plan = V.planChoice(dts, "dtshd");
  assert.deepStrictEqual(plan.steps, [{ method: "setHd44Passthrough", params: { enabled: true, tryUntested: true } }]);
  assert.strictEqual(plan.arm, "Press again to try it. The kernel module stays until restart");
  assert.deepStrictEqual(V.planChoice(with_(dts, { hd44Match: true }), "dtshd").steps[0].params, { enabled: true }, "analysed: no opt-in");
  var on = with_(fx("c1-03.53.45-hd44"), { hd44Match: false, hd44Forced: true });
  var t = tile(V.receiver(on), "dtshd");
  assert.deepStrictEqual([t.disabled, t.note, t.noteKind], [false, "Trying it: not tested on this TV.", "warn"]);
  assert.deepStrictEqual(V.reportRows(on, {}).what.filter(function (r) { return r[0] === "Tried anyway"; }),
    [["Tried anyway", "DTS-HD on untested LG audio libraries", "warn"]]);
  // An untested firmware is not the user's to accept: its kernel module patches LG's kernel code.
  var fw = tile(V.receiver(with_(fx("c1-03.21.05"), { hd44Match: false })), "dtshd");
  assert.deepStrictEqual([fw.disabled, fw.note], [true, "Not tested on firmware 03.21.05 yet."]);
});

test("full-rate DTS-HD needs the kernel module and a decoder build that gets DTS-HD", function () {
  var s = fx("c1-03.53.45-hd44");
  assert.strictEqual(V.receiver(s).hbr.disabled, false);
  var noKmod = V.receiver(with_(s, { kmodLoaded: false })).hbr;
  assert.deepStrictEqual([noKmod.disabled, noKmod.note], [true, "Needs the kernel module, which loads when DTS-HD is on."]);
  var noDdp = V.receiver(with_(s, { hd44Ddp: false })).hbr;
  assert.deepStrictEqual([noDdp.disabled, noDdp.note], [true, "This TV's LG decoder build is not on the tested list, so the receiver gets plain DTS."]);
  // Already on: it can still be turned off.
  assert.strictEqual(V.receiver(with_(s, { hd44Ddp: false, hd44HbrRequested: true })).hbr.disabled, false);
});

test("DTS from HDMI devices on a C1 says what it waits for", function () {
  var on = with_(fx("c1-03.53.45-hd44"), { hdmiDtsRequested: true, hdmiDtsInput: 1, hdmiDtsReady: true, hdmiDtsList: "hdmi1: DTS and DTS-HD" });
  function state(more) { var v = V.receiver(with_(on, more)).hdmiDts; return [v.text, v.cls]; }
  assert.deepStrictEqual(state({}), ["On. HDMI 1 can send DTS and DTS-HD", "ok"]);
  assert.deepStrictEqual(state({ hdmiDtsList: "hdmi1: DTS" }), ["On. HDMI 1 can send DTS, but its list has no room for DTS-HD", "ok"]);
  assert.deepStrictEqual(state({ hdmiDtsList: "hdmi1: no room for DTS" }), ["On, but the list of HDMI 1 has no room for DTS. Try another input.", "warn"]);
  assert.deepStrictEqual(state({ hdmiDtsList: "" }), ["On, waiting for the receiver's list of formats", "warn"]);
  assert.deepStrictEqual(state({ hd44Output: "external_arc auto" }), ["On, waiting for an eARC receiver with Digital Sound Output on Pass Through", "warn"]);
  assert.match(state({ hdmiDtsReady: false })[0], /^On, not in use yet\. It starts about a minute after the TV\./);
  // Already on: it can still be turned off.
  assert.strictEqual(V.receiver(with_(on, { hdmiDtsRefusal: "Why." })).hdmiDts.disabled, false);
  assert.strictEqual(V.receiver(with_(on, { hdmiDtsRequested: false, hdmiDtsRefusal: "Why." })).hdmiDts.disabled, true);
});

test("Show DTS tracks in apps is greyed on an edidType it has no DTS form for", function () {
  var s = with_(fx("w25-c5"), { edidType: "TrueHD" });
  assert.strictEqual(V.appDtsView(s).disabled, false);
  assert.strictEqual(V.appDtsView(with_(s, { edidType: "ac3" })).disabled, false);
  var odd = V.appDtsView(with_(s, { edidType: "dd" }));
  assert.deepStrictEqual([odd.disabled, odd.note], [true, "This TV reports 'dd', which has no DTS form the app can add."]);
  assert.match(V.appDtsView(with_(s, { edidType: "" })).note, /reports 'nothing'/);
  // Already showing DTS: it can be turned off whatever the form.
  assert.strictEqual(V.appDtsView(with_(s, { edidType: "dd+dts", appDtsActive: true })).disabled, false);
  // LG's own value has DTS (a B4 on webOS 26, #114): Off could not take it away.
  var own = V.appDtsView(with_(s, { edidType: "TrueHD+dts", appDtsActive: true, appDtsFactory: true }));
  assert.deepStrictEqual([own.disabled, own.note], [true, "LG already has this on for your TV, so there's nothing to change."]);
});

test("DTS:X to the receiver is greyed while another arccontroller.env is in place", function () {
  var s = { dtsxAvailable: true };
  assert.strictEqual(V.dtsxView(s).disabled, false);
  assert.strictEqual(V.dtsxView({ dtsxAvailable: true, dtsxForeign: true }).disabled, true);
  assert.strictEqual(V.dtsxView({ dtsxAvailable: false }).disabled, true);
  assert.match(V.dtsxText({ dtsxForeign: true })[0], /isn't the app's/);
});

test("Dolby Atmos for HDMI devices is greyed until DTS:X to the receiver is on (issue #104)", function () {
  var off = V.earcMatView({ dtsxAvailable: true });
  assert.deepStrictEqual([off.show, off.checked, off.disabled, off.text], [true, false, true, "Off. Needs DTS:X to the receiver on"]);
  var hooked = { dtsxAvailable: true, dtsxRequested: true, dtsxActive: true };
  assert.strictEqual(V.earcMatView(hooked).disabled, false);
  assert.strictEqual(V.earcMatView(with_(hooked, { earcMatRequested: true, earcMatState: "mat 677f00->677f01" })).text,
    "On. HDMI devices see Dolby Atmos now");
  var none = V.earcMatView(with_(hooked, { earcMatRequested: true, earcMatState: "mat: the receiver lists no TrueHD" }));
  assert.deepStrictEqual([none.text, none.cls], ["On, but the receiver lists no TrueHD", "warn"]);
  // Left on without the hook: it can still be turned off.
  var stray = V.earcMatView({ dtsxAvailable: true, earcMatRequested: true });
  assert.deepStrictEqual([stray.disabled, stray.cls], [false, "warn"]);
  assert.strictEqual(V.earcMatView({ dtsxAvailable: false }).show, false);
});

test("A/B Render needs the staged decoder", function () {
  var s = with_(fx("w25-c5"), { dtsPayloadStaged: false });
  var v = V.volumeView(s);
  assert.deepStrictEqual([v.abDisabled, v.abNote], [true, TURN_ON]);
  assert.strictEqual(V.volumeView(with_(s, { dtsPayloadStaged: true })).abDisabled, false);
  assert.strictEqual(V.volumeView(fx("c2")).abDisabled, true);
});

test("a C2 offers Send DTS to the receiver only where the service does, and never beside 5.1", function () {
  var s = with_(fx("c2"), { active: true, hookInstalled: true, soundOutputNow: "external_arc passThrough", multichAvailable: true });
  assert.strictEqual(V.receiver(s).dtsSend.show, false);
  var offered = with_(s, { dtsSendAvailable: true });
  function send(extra) { var d = V.receiver(with_(offered, extra)).dtsSend; return [d.checked, d.disabled, d.text, d.cls, d.note]; }
  assert.deepStrictEqual(send({}), [false, false, "Off", null, ""]);
  assert.deepStrictEqual(send({ multichRequested: true }), [false, true, "Off", null, "Turn off 5.1 when the TV decodes first."]);
  assert.deepStrictEqual(send({ dtsSendRequested: true, dtsSendRunning: true }), [true, false, "On", "ok", ""]);
  assert.deepStrictEqual(send({ dtsSendRequested: true, dtsSendRunning: true, soundOutputNow: "external_arc auto" }),
    [true, false, "On, waiting for an eARC receiver with Digital Sound Output on Pass Through", "warn", ""]);
  assert.strictEqual(send({ dtsSendRequested: true })[2], "On, not running. Use Restart TV in More settings.");
  var on = with_(offered, { dtsSendRequested: true, dtsSendRunning: true });
  var m = V.receiver(on).multich;
  assert.deepStrictEqual([m.disabled, m.note], [true, "Turn off Send DTS to the receiver first."]);
  assert.strictEqual(V.receiver(on).now.text, "DTS goes to an eARC receiver that takes it.");
  assert.strictEqual(V.testExpected(on, "dts", "rx"), "dts");
});

/* ---------------------------------------------------------------------- */
/* Setup warnings                                                          */
/* ---------------------------------------------------------------------- */

var ARC_TEXT = "Your receiver is on ARC, and this needs eARC. If the receiver has eARC, turn it on in its menu and in the TV's sound settings.";

/** A verified webOS 25 TV that sends to a receiver on HDMI. 26: the same on webOS 26. */
function sending(extra) {
  return with_(fx("w25-c5"), Object.assign({ active: true, passthroughRequested: true,
    passthroughOutput: "external_arc passThrough", soundOutputNow: "external_arc passThrough",
    passthroughToReceiver: true, arcLink: "earc" }, extra));
}
var ON_26 = { webosVersion: "11.2.0" };
var PLAIN_26 = Object.assign({ plainDtsForced: true }, ON_26);
var HD = { passthroughHdRequested: true, passthroughHdReady: true };
var ON_ARC = { arcLink: "arc", arcPlain: true };
function hdOnArc(extra) {
  return sending(Object.assign({ passthroughHdRequested: true, passthroughHdReady: false,
    passthroughHdReason: "eARC is unavailable or its audio controls could not be verified." }, ON_ARC, extra));
}

test("webOS 26 with plain DTS picked is a warning, pointing at DTS-HD only on eARC where it can work", function () {
  var noise = "DTS is noise or silence at the receiver on webOS 26. Pick ";
  function now(extra) { return V.receiver(sending(Object.assign({}, PLAIN_26, extra))).now; }
  assert.deepStrictEqual(now({}), { text: noise + "DTS-HD and TrueHD.", cls: "warn" });
  [{ arcLink: "arc" }, ON_ARC, { arcLink: "" }, { kmodRefusal: "No.", kmodCanTry: false },
    { arcLink: "", passthroughOutput: "external_optical passThrough" }].forEach(function (e) {
    assert.deepStrictEqual(now(e), { text: noise + "Let the TV decode it.", cls: "warn" }, JSON.stringify(e));
  });
  var s = sending(Object.assign({}, PLAIN_26, ON_ARC, { passthroughOutput: "external_arc auto", passthroughToReceiver: false }));
  assert.match(V.soundSummary(s), /^DTS is noise or silence/);
  var pcm = V.receiver(with_(s, { passthroughOutput: "external_arc pcm" }));
  assert.match(pcm.now.text, /^DTS is noise/);
  assert.strictEqual(pcm.howTo, "", "Pass Through would not help");
  assert.match(tile(V.receiver(s), "dts").note, /Loud noise on webOS 26/);
});

test("DTS-HD picked on plain ARC: no green tick, the ARC text, and no Pass Through box", function () {
  var r = V.receiver(hdOnArc({ passthroughOutput: "external_arc auto" }));
  assert.deepStrictEqual(r.now, { text: ARC_TEXT, cls: "warn" });
  assert.deepStrictEqual(r.checks[0], { label: "Sound output", value: "HDMI ARC. This needs eARC", ok: false });
  assert.strictEqual(r.checks.length, 2);
  assert.strictEqual(r.howTo, "");
  assert.strictEqual(tile(r, "dtshd").note, "Needs eARC. The receiver is on ARC.");
  assert.strictEqual(tile(r, "dtshd").disabled, false);
  assert.strictEqual(V.soundSummary(hdOnArc()), ARC_TEXT);
});

test("plain ARC is on the DTS-HD tile before it is picked, over the untested and Auto notes", function () {
  var s = sending(Object.assign({ passthroughSinkOk: false, passthroughOutput: "external_arc auto" }, ON_ARC));
  var hd = tile(V.receiver(s), "dtshd");
  assert.deepStrictEqual([hd.note, hd.noteKind, hd.disabled], [ARC_TEXT, "warn", false]);
  var c1 = with_(fx("c1-03.21.05"), Object.assign({ hd44Available: true, soundOutputNow: "external_arc passThrough" }, ON_ARC));
  assert.strictEqual(tile(V.receiver(c1), "dtshd").note, ARC_TEXT);
  var cx = with_(fx("cx"), Object.assign({ hd44Available: true, soundOutputNow: "external_arc passThrough" }, ON_ARC));
  assert.strictEqual(tile(V.receiver(cx), "dtshd").note, ARC_TEXT);
});

test("a C1 and a CX sending DTS-HD on plain ARC are warned too", function () {
  var c1 = with_(fx("c1-03.53.45-hd44"), ON_ARC);
  var cx = with_(fx("cx"), Object.assign({ hd44Available: true, hd44Requested: true, hd44Output: "external_arc passThrough" }, ON_ARC));
  [c1, cx].forEach(function (s) {
    var r = V.receiver(s);
    assert.deepStrictEqual(r.now, { text: ARC_TEXT, cls: "warn" });
    assert.strictEqual(r.checks[0].ok, false);
  });
});

test("an unknown or unconfirmed link warns nothing and doesn't say eARC is there", function () {
  ["", "arc"].forEach(function (link) {
    var r = V.receiver(with_(fx("c1-03.53.45-hd44"), { arcLink: link }));
    assert.strictEqual(r.now.text, "DTS-HD goes to the receiver.");
    assert.deepStrictEqual(r.checks[0], { label: "Sound output", value: "Receiver on HDMI ARC or eARC", ok: null });
  });
  assert.deepStrictEqual(V.receiver(sending(Object.assign({}, HD, { arcLink: "", passthroughHdReady: false }))).checks[0].ok, null);
  // DTS-HD that is ready to go out has had its eARC controls checked.
  assert.strictEqual(V.receiver(sending(Object.assign({}, HD, { arcLink: "" }))).checks[0].value, "Receiver on HDMI eARC");
});

test("ARC counts only after two reads about five seconds apart", function () {
  var a = V.arcSeen(null, "arc", 1000);
  assert.strictEqual(a.plain, false);
  assert.strictEqual(V.arcSeen(a, "arc", 2000).plain, false);
  assert.strictEqual(V.arcSeen(a, "arc", 6500).plain, true);
  assert.strictEqual(V.arcSeen(a, "earc", 6500).since, 0);
  assert.strictEqual(V.arcSeen(a, "", 6500).plain, false);
  assert.strictEqual(V.arcSeen(a, "arc", 3600000).plain, false, "an hour-old reading is not the other one");
});

test("a receiver that lists no DTS, with DTS picked, isn't called green", function () {
  var says = "Your receiver says it doesn't play DTS, so the TV decodes it.";
  assert.deepStrictEqual(V.receiver(sending({ rxNoDts: true })).now, { text: says, cls: "warn" });
  assert.strictEqual(V.receiver(sending({ rxNoDts: false })).now.text, "DTS goes to the receiver.");
});

test("Let the TV decode it with a receiver: it gets stereo, and the line names what would give more", function () {
  function now(s) { var n = V.receiver(s).now; assert.strictEqual(n.cls, null); return n.text; }
  var off = { active: true, soundOutputNow: "external_arc passThrough", arcLink: "earc" };
  var w25 = with_(fx("w25-c5"), off);
  var both = "The TV decodes DTS and TrueHD, so your receiver gets stereo.";
  assert.strictEqual(now(w25), both + " For the original sound, pick DTS-HD and TrueHD.");
  assert.strictEqual(now(with_(w25, { arcLink: "arc" })), both + " For 5.1, pick DTS.");
  assert.strictEqual(now(with_(w25, { soundOutputNow: "external_optical passThrough", arcLink: "" })), both + " For 5.1, pick DTS.");
  assert.strictEqual(now(with_(w25, { kmodRefusal: "No.", kmodCanTry: false })), both + " For 5.1, pick DTS.");
  assert.strictEqual(now(with_(w25, Object.assign({ arcLink: "arc" }, ON_26))), both);
  assert.strictEqual(now(with_(w25, { multichRequested: true, multichToReceiver: true })), "The TV decodes DTS and TrueHD.");
  var one = "The TV decodes DTS, so your receiver gets stereo.";
  var c1 = with_(fx("c1-03.21.05"), Object.assign({ passthroughRequested: false, passthroughOutput: "" }, off));
  assert.strictEqual(now(c1), one + " For 5.1, pick DTS.");
  assert.strictEqual(now(with_(c1, { hd44Available: true })), one + " For the original sound, pick DTS-HD.");
  assert.strictEqual(now(with_(c1, { otaId: "HE_DTV_W21U_AFADATAA" })), one + " For 5.1, pick Dolby Digital 5.1.");
  var cx = with_(fx("cx"), { active: true, soundOutputNow: "external_arc passThrough", arcLink: "earc", hd44Available: true });
  assert.strictEqual(now(cx), one + " For the original sound, pick DTS-HD.");
  assert.strictEqual(now(with_(cx, { hd44Available: false })), one);
});

test("Sound follows the TV's real sound output while nothing is sent", function () {
  var w25 = with_(fx("w25-c5"), { soundOutputNow: "external_arc passThrough" });
  assert.strictEqual(V.listening(w25), "rx");
  assert.strictEqual(V.listening(with_(fx("c1-03.21.05"), { passthroughRequested: false, passthroughOutput: "",
    soundOutputNow: "external_optical passThrough" })), "rx");
  assert.strictEqual(V.listening(with_(w25, { soundOutputNow: "tv_speaker_external_arc passThrough" })), "rx");
  assert.strictEqual(V.listening(with_(w25, { soundOutputNow: "tv_speaker pcm" })), "tv");
});

test("speakers and soundbar together wins over the other warnings", function () {
  var r = V.receiver(sending(Object.assign({}, PLAIN_26, ON_ARC, { passthroughOutput: "tv_speaker_external_arc passThrough" })));
  assert.match(r.now.text, /^Sound goes to the TV speakers and the soundbar together/);
  assert.strictEqual(r.howTo, "");
  var off = with_(fx("w25-c5"), { soundOutputNow: "tv_speaker_external_arc passThrough" });
  assert.match(V.receiver(off).now.text, /together/);
});

test("a CX that turns DTS into Dolby Digital Plus isn't told that its receiver gets stereo", function () {
  var cx = with_(fx("cx"), { active: true, soundOutputNow: "external_arc passThrough", dtsEac3Requested: true, dtsEac3Ready: true });
  assert.strictEqual(V.receiver(cx).now.text, "The TV turns DTS into Dolby Digital Plus 5.1.");
});

test("DTS off and stuck sound come before every warning", function () {
  assert.strictEqual(V.receiver(hdOnArc({ active: false })).now.text, "DTS and TrueHD sound is off.");
  var stuck = V.receiver(hdOnArc({ soundStuck: true }));
  assert.match(stuck.now.text, /sound has stopped responding/);
  assert.strictEqual(stuck.howTo, "");
});

test("an untested model that can be tried says how, and keeps the old text where it can't", function () {
  var s = with_(fx("w25-c5"), { verdict: "unverified", canForce: true, active: false });
  assert.strictEqual(V.hero(s).text,
    "Nobody has tried it on this model and firmware yet. Turn it on, play a film with DTS sound at a low volume, then send a report, also when it works. We don't need one before that.");
  assert.strictEqual(V.hero(with_(s, { canForce: false })).text, "To keep the TV safe, DTS stays off. Send a report and your model can be added.");
});

test("a TV that can never send DTS-HD says so on the tile; an unknown LG kernel asks for a report", function () {
  var cant = "This TV can't send DTS-HD or TrueHD to a receiver. ";
  var s = sending(Object.assign({ kmodRefusal: "Technical reason.", kmodCode: "signed", kmodCanTry: false, passthroughSinkOk: false }, ON_ARC));
  function note(extra) { return tile(V.receiver(with_(s, extra)), "dtshd").note; }
  assert.strictEqual(note({}), cant + "For DTS 5.1, pick DTS.");
  assert.strictEqual(note(ON_26), cant + "Pick Let the TV decode it.");
  assert.strictEqual(note({ kmodCode: "kernel", realtekSink: true }), cant + "For DTS 5.1, pick DTS.");
  assert.strictEqual(note({ kmodCode: "kernel", realtekSink: false }), "Technical reason. Send a report and it can be added.");
  assert.strictEqual(note({ kmodCode: "crashed" }), "Technical reason.");
  assert.strictEqual(V.receiver(s).details.filter(function (r) { return r[0] === "Kernel module"; })[0][1], "Technical reason.");
  var picked = V.receiver(with_(s, { passthroughHdRequested: true }));
  assert.strictEqual(tile(picked, "dtshd").note, cant + "For DTS 5.1, pick DTS.");
  assert.notStrictEqual(picked.now.text, ARC_TEXT);
});

test("DTS shown while DTS-HD was sent may be DTS-HD, unless the receiver is on plain ARC", function () {
  var r = V.testVerdict(sending(HD), "dts", "yes", "dts");
  assert.deepStrictEqual([r.ok, r.title, r.text], [false, "It may be DTS-HD",
    "Your receiver shows DTS. Many soundbars show that for DTS-HD too. Play a DTS:X film: if it shows DTS:X, DTS-HD arrives."]);
  var arc = V.testVerdict(hdOnArc(), "dts", "yes", "dts");
  assert.deepStrictEqual([arc.title, arc.text], ["The receiver got plain DTS", ARC_TEXT]);
});

test("Sound says it is about the TV's own films, and names Receiver extras only where an HDMI switch is", function () {
  var first = "This is for films the TV plays itself.";
  var second = " For players and consoles on HDMI, see Receiver extras in More settings.";
  assert.strictEqual(V.receiver(fx("w25-c5")).notes[1], first);
  assert.strictEqual(V.receiver(with_(fx("w25-c5"), { hdmiDtsAvailable: true })).notes[1], first + second);
  assert.strictEqual(V.receiver(with_(fx("w25-c5"), { dtsxAvailable: true })).notes[1], first + second);
  assert.strictEqual(V.receiver(fx("c1-03.21.05")).notes[1], first);
});

test("It works carries the hint about apps that convert; a failed test doesn't", function () {
  assert.strictEqual(V.testVerdict(fx("c1-03.21.05"), "dts", "yes").hint,
    "Still no DTS in an app? Plex, Jellyfin and Emby have to play the film directly, without converting it. Kodi converts DTS-HD and TrueHD itself.");
  assert.strictEqual(V.testVerdict(fx("c1-03.21.05"), "pcm", "yes").hint, undefined);
});

test("TVs on eARC, with an unknown link, without a receiver, a C2 and a native TV show no new warning", function () {
  var quiet = [sending(HD), sending(Object.assign({ arcLink: "" }, HD)), sending({}), fx("w25-c5"),
    with_(fx("w25-c5"), { soundOutputNow: "tv_speaker pcm" }), fx("w25-g5-webos26"), fx("c1-03.21.05"),
    with_(fx("c1-03.53.45-hd44"), { arcLink: "earc" }), fx("cx"), fx("c2"), fx("native")];
  quiet.forEach(function (s) {
    var r = V.receiver(s);
    if (!r.show) return;
    var shown = [r.now.text].concat(r.tiles.map(function (t) { return t.note; }), r.checks.map(function (c) { return c.value; })).join(" ");
    assert.doesNotMatch(shown, /noise or silence|receiver is on ARC|needs eARC|gets stereo|doesn't play DTS|can't send DTS-HD/i, s._source);
  });
});
