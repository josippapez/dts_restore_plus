"use strict";
/* A webOS 6 TV with the LM21U chip (a B1, #130, and a QNED91): its own dtsdec in place of the C1's, and
 * DTS turned into Dolby Digital 5.1 as a second way to a receiver. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var {service, loadService, INSTALLED} = require("./helpers");
var {C1, CX, c1App} = require("./c1-tv");
var V = require("../../js/view.js");

var PT = INSTALLED + "/dtsc1/passthrough", DD = PT + "-dd";

function tv(t, chip, profile) {
  var s = c1App(t, profile);
  s.write(s.app + "/c1-lm21u/libgstdtsdec.so", "dtsdec-lm21u");
  s.write("bin/nyx-cmd", '#!/bin/sh\ncase "$*" in *hardware_id) echo HE_DTV_' + (chip || "W21U") + '_AFADATAA ;; esac\n', 0o755);
  s.write("bin/luna-send", '#!/bin/sh\necho \'{"settings":{"soundOutput":"external_arc","soundOutputDigital":"passThrough"}}\'; exec sleep 2\n', 0o755);
  s.write("proc/self/stat", "999999 (sh) S\n");
  s.dtsdec = function () { return s.read(s.cx + "/gst116/libgstdtsdec.so"); };
  s.on = function (dd) { return s.steps(service.c1PassthroughSteps(true, profile === CX, dd)); };
  s.off = function () { return s.steps(service.c1PassthroughSteps(false, profile === CX)); };
  s.flags = function () { return [s.has(PT), s.has(DD)]; };
  return s;
}

test("Turn on stages the chip's own dtsdec, and the C1 keeps its own", function (t) {
  var b1 = tv(t), c1 = tv(t, "W21O");
  [b1, c1].forEach(function (s) { assert.match(s.steps(service.cxEnable(true)), /^OK$/m); });
  assert.equal(b1.dtsdec(), "dtsdec-lm21u");
  assert.equal(c1.dtsdec(), "libgstdtsdec.so");
  assert.match(b1.read("tmp/gstcool.conf"), /^dtsdec=300$/m);
});

test("the receiver gets DTS or Dolby Digital, never both, and off takes both away", async function (t) {
  var s = tv(t);
  assert.match(s.on(true), /^ERROR=Turn on DTS first\.$/m);
  assert.deepEqual(s.flags(), [false, false]);
  s.steps(service.cxEnable(true));
  assert.match(s.on(true), /^OK$/m);
  assert.deepEqual(s.flags(), [true, true]);
  var st = await s.status();
  assert.deepEqual([st.passthroughRequested, st.passthroughDdRequested], [true, true]);
  s.steps(service.cxEnable(true));
  assert.deepEqual(s.flags(), [true, true], "after an app update");
  assert.match(s.on(false), /^OK$/m);
  assert.deepEqual(s.flags(), [true, false]);
  s.on(true);
  assert.match(s.off(), /^OK$/m);
  assert.deepEqual(s.flags(), [false, false]);
});

test("a C1 refuses Dolby Digital before it changes anything", function (t) {
  var s = tv(t, "W21O");
  s.steps(service.cxEnable(true));
  assert.match(s.on(true), /^ERROR=Dolby Digital 5\.1 from DTS is not available on this TV\.$/m);
  assert.deepEqual(s.flags(), [false, false]);
});

test("setPassthrough passes dolbyDigital on for a webOS 6 TV only", async function () {
  async function pressed(profile, payload) {
    var script = "", m = loadService({
      detectProfile: function () { return Promise.resolve({profile: profile, probes: {}}); },
      rootExec: function (s) { script = s; return Promise.resolve({stdout: "PT_OUT=external_arc passThrough\nOK\n", stderr: ""}); },
      logActionResult: function () {}
    });
    var r = await new Promise(function (ok) { m.handlers.setPassthrough({payload: payload, respond: ok}); });
    return [script.indexOf(': > "$DTS_HOME/dtsc1/passthrough-dd"') >= 0, r.summary];
  }
  assert.deepEqual(await pressed(C1, {enabled: true, dolbyDigital: true}), [true, "Dolby Digital 5.1 goes to your receiver from the next video."]);
  assert.deepEqual(await pressed(C1, {enabled: true}), [false, "Passthrough on: DTS goes to your receiver from the next video."]);
  assert.equal((await pressed(CX, {enabled: true, dolbyDigital: true}))[0], false);
});

test("the Sound screen offers Dolby Digital in DTS-HD's place, and only on that chip", function () {
  var c1 = require("./fixtures/c1-03.21.05.json");
  c1 = c1.status || c1;
  function b1(over) { return Object.assign({}, c1, {otaId: "HE_DTV_W21U_AFADATAA"}, over); }
  function ids(s) { return V.receiver(s).tiles.map(function (x) { return x.id; }); }
  assert.deepEqual(ids(b1()), ["off", "dts", "dd"]);
  assert.deepEqual(ids(c1), ["off", "dts", "dtshd"]);
  var dd = b1({passthroughRequested: true, passthroughDdRequested: true, passthroughToReceiver: true});
  assert.equal(V.choiceOf(dd), "dd");
  assert.equal(V.receiver(dd).now.text, "DTS goes to the receiver as Dolby Digital 5.1.");
  assert.deepEqual(V.planChoice(b1({passthroughRequested: false}), "dd"), {steps: [{method: "setPassthrough", params: {enabled: true, dolbyDigital: true}}], arm: ""});
  assert.deepEqual(V.planChoice(dd, "dts").steps, [{method: "setPassthrough", params: {enabled: true}}], "from Dolby Digital to DTS");
  assert.deepEqual(V.planChoice(dd, "off").steps, [{method: "setPassthrough", params: {enabled: false}}]);
  assert.equal(V.testExpected(dd, "dts", "rx"), "dd");
  assert.equal(V.testVerdict(dd, "dd", "yes", "dts", "rx").ok, true);
  // A marker left on a C1 changes nothing there.
  assert.equal(V.choiceOf(Object.assign({}, c1, {passthroughRequested: true, passthroughDdRequested: true})), "dts");
});
