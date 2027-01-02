"use strict";
/* A webOS 6 TV with the LM21U chip (a B1, #130, and a QNED91): its own dtsdec in place of the C1's, and
 * DTS turned into Dolby Digital 5.1 as a second way to a receiver. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var {ROOT, service, loadService, sh, ok, INSTALLED} = require("./helpers");
var {C1, CX, FEL_SO, call, c1App} = require("./c1-tv");
var V = require("../../js/view.js");

var PT = INSTALLED + "/dtsc1/passthrough", DD = PT + "-dd";

function tv(t, chip, profile) {
  var s = c1App(t, profile);
  s.write(s.app + "/c1-lm21u/libgstdtsdec.so", "dtsdec-lm21u");
  s.write("bin/nyx-cmd", '#!/bin/sh\ncase "$*" in *hardware_id) echo HE_DTV_' + (chip || "W21U") + '_AFADATAA ;; esac\n', 0o755);
  s.write("bin/luna-send", '#!/bin/sh\ncase "$*" in *supportDolbyHDRContents*) cat "' + s.path("dolby") + '"; exit ;; esac\n' +
    'echo \'{"settings":{"soundOutput":"external_arc","soundOutputDigital":"passThrough"}}\'; exec sleep 2\n', 0o755);
  s.write("proc/self/stat", "999999 (sh) S\n");
  s.dtsdec = function () { return s.read(s.cx + "/gst116/libgstdtsdec.so"); };
  s.on = function (dd) { return s.steps(service.c1PassthroughSteps(true, profile === CX, dd)); };
  s.off = function () { return s.steps(service.c1PassthroughSteps(false, profile === CX)); };
  // Profile 7: the parser of its own, LG's video driver and LG's config.
  s.write(s.app + "/c1-lm21u/libgstdovip7.so", "the LM21U parser");
  s.write("proc/kallsyms", "bf0a1000 T MDrv_HVD_GetDvFelStreamInfo\t[kdrv_msd93xbg]\nbf0b1000 T mbrg_DMS_SetFELMode\t[mlp_common_data]\n");
  s.dolby = function (yes) { s.write("dolby", '{"returnValue":true,"configs":{"tv.config.supportDolbyHDRContents":' + yes + '}}'); };
  s.dolby(true);
  s.boot = function () { ok(sh('sh "' + s.path(s.cx + "/init_dts.sh") + '"', s.env)); };
  s.p7 = function () {
    return {word: s.read("run/dts25/p7-own-rpu").trim(), marker: s.has("run/dts25/p7-dv"), fel: s.has("run/dts25/fel"),
      listed: /dovip7/.test(fs.readFileSync(s.reg, "utf8")), ranked: /^dovip7parse=130$/m.test(s.read("tmp/gstcool.conf"))};
  };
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

var HDR10 = {word: "", marker: false, fel: false, listed: false, ranked: false},
  BASE = {word: "base", marker: true, fel: false, listed: true, ranked: true},
  FULL = {word: "full", marker: true, fel: true, listed: true, ranked: true};

test("profile 7 stays HDR10 until one of the two switches is on, and goes back to it", async function (t) {
  var s = tv(t);
  assert.match(s.steps(service.cxEnable(true)), /^OK$/m);
  assert.deepEqual(s.p7(), HDR10);
  var st = await s.status();
  assert.deepEqual([st.p7OwnOffered, st.p7OwnRefusal, st.p7OwnRequested, st.p7DolbyVision, st.dvFelRequested, st.dvFelAvailable, st.dvFelRefusal],
    [true, "", false, false, false, true, ""]);

  var out = s.steps(service.lm21uP7Steps(true));
  assert.deepEqual(s.p7(), BASE);
  assert.equal((await call(C1, out, "setP7Own", {enabled: true})).summary, "Profile 7 films play as Dolby Vision, from the next video.");
  assert.equal(fs.statSync(s.path("run/dts25/fel.log")).mode & 0o777, 0o666, "LG's player isn't root");
  st = await s.status();
  assert.deepEqual([st.p7OwnRequested, st.p7DolbyVision, st.dvFelReady], [true, true, false]);

  // Both layers go before one, and turning them off leaves one.
  out = s.steps(service.c1DvFelSteps(true));
  assert.deepEqual(s.p7(), FULL);
  assert.equal((await call(C1, out, "setDvFel", {enabled: true})).summary, "Full Dolby Vision on, from the next video.");
  assert.equal(s.has(s.cx + "/" + FEL_SO), false, "never the C1's plugin");
  st = await s.status();
  assert.deepEqual([st.dvFelRequested, st.dvFelReady], [true, true]);
  // An app update, and a restart.
  s.steps(service.cxEnable(true));
  assert.deepEqual(s.p7(), FULL);
  assert.equal(s.has(s.cx + "/" + FEL_SO), false);
  fs.writeFileSync(s.reg, "stock");
  s.write("proc/mounts", "");
  fs.rmSync(s.path("run"), {recursive: true});
  fs.rmSync(s.path("tmp/gstcool.conf"));
  s.boot();
  assert.deepEqual(s.p7(), FULL);

  out = s.steps(service.lm21uP7Steps(false));
  assert.deepEqual(s.p7(), FULL);
  assert.equal((await call(C1, out, "setP7Own", {enabled: false})).summary, "Off. Full Dolby Vision still plays profile 7 films.");
  s.steps(service.lm21uP7Steps(true));
  s.steps(service.c1DvFelSteps(false));
  assert.deepEqual(s.p7(), BASE);
  s.steps(service.lm21uP7Steps(false));
  assert.deepEqual(s.p7(), HDR10);

  s.steps(service.lm21uP7Steps(true));
  s.steps(service.cxDisable());
  assert.deepEqual([s.p7().word, s.p7().marker], ["", false], "Turn off");
  assert.match(s.steps(service.lm21uP7Steps(true)), /^ERROR=Turn on DTS first\.$/m);
  s.steps(service.cxEnable(true));
  assert.deepEqual(s.p7(), BASE, "Turn off keeps the choice");
  s.steps(service.cxUninstall());
  assert.equal(s.has(INSTALLED + "/dtsc1/p7-own"), false);
});

test("the profile 7 switches change nothing for DTS", function (t) {
  var s = tv(t);
  s.steps(service.cxEnable(true));
  s.on(true);
  function dts() { return [s.dtsdec(), /^dtsdec=300$/m.test(s.read("tmp/gstcool.conf")), /gst116\/libgstdtsdec\.so/.test(fs.readFileSync(s.reg, "utf8")), s.flags()]; }
  var before = dts();
  [service.lm21uP7Steps(true), service.c1DvFelSteps(true), service.lm21uP7Steps(false), service.c1DvFelSteps(false)].forEach(function (x) {
    s.steps(x);
    assert.deepEqual(dts(), before);
  });
});

test("the switches say the real reason where profile 7 can't be Dolby Vision", async function (t) {
  async function refused(change, p7, fel) {
    var s = tv(t);
    s.steps(service.cxEnable(true));
    change(s);
    var st = await s.status();
    assert.deepEqual([st.p7OwnOffered, st.p7OwnRefusal, st.dvFelRefusal], [true, p7, fel]);
    assert.doesNotMatch(st.dvFelRefusal, /firmware 03\.53\.45/);
    var r = await call(C1, s.steps(service.c1DvFelSteps(true)), "setDvFel", {enabled: true});
    assert.deepEqual([r.returnValue, r.errorText], [false, fel], "the same words on a press");
    if (p7) assert.equal((await call(C1, s.steps(service.lm21uP7Steps(true)), "setP7Own", {enabled: true})).errorText, p7);
    assert.deepEqual(s.p7(), HDR10);
  }
  await refused(function (s) { s.dolby(false); }, "This TV has no Dolby Vision.", "This TV has no Dolby Vision.");
  await refused(function (s) { s.write("proc/kallsyms", "c0100000 T _stext\n"); }, "", "The video driver in this firmware can't take the second layer.");
  await refused(function (s) { fs.rmSync(s.path(s.app + "/c1-lm21u/libgstdovip7.so")); }, "The app is incomplete. Install it again.", "The app is incomplete. Install it again.");
  // No answer from LG's config is no reason to refuse.
  var s = tv(t);
  s.steps(service.cxEnable(true));
  s.write("dolby", "");
  assert.match(s.steps(service.lm21uP7Steps(true)), /^P7_FLAG=on$/m);
});

test("a firmware update that drops the second layer's calls leaves one layer, or HDR10", function (t) {
  var s = tv(t);
  s.steps(service.cxEnable(true));
  s.steps(service.c1DvFelSteps(true));
  s.write("proc/kallsyms", "");
  s.boot();
  assert.deepEqual(s.p7(), HDR10);
  assert.match(s.read("tmp/dtsenabler.log"), /FEL off: the video driver has no calls for the second layer/);
  s.steps(service.lm21uP7Steps(true));
  assert.deepEqual(s.p7(), BASE);
});

test("a C1 keeps its own profile 7 parser and FEL plugin, and refuses the LM21U switch", async function (t) {
  var s = tv(t, "W21O");
  s.steps(service.cxEnable(true));
  assert.equal(s.read(s.cx + "/dovip7/libgstdovip7.so"), "libgstdovip7.so");
  assert.deepEqual([s.p7().word, s.p7().marker], ["", true]);
  assert.match(s.steps(service.lm21uP7Steps(true)), /^ERROR=This is only for TVs with the LM21U chip\.$/m);
  s.steps(service.c1DvFelSteps(true));
  assert.deepEqual([s.p7().word, s.read("run/dts25/fel"), s.has(s.cx + "/" + FEL_SO)], ["", "2\n", true]);
  var st = await s.status();
  assert.deepEqual([st.p7OwnOffered, st.p7OwnRequested, st.p7DolbyVision], [false, false, true]);
});

test("init_4.4.sh leaves an LM21U TV alone: its kernels aren't the ones it knows", function () {
  var script = fs.readFileSync(ROOT + "/webos25/restore/init_4.4.sh", "utf8");
  ["4.4.84-899.19.koli.1", "4.4.84-899.kcl4tv.22"].forEach(function (k) { assert.equal(script.indexOf(k), -1); });
  assert.match(script, /4\.4\.84-229\.kcl4tv\.6/);
});

test("the profile 7 switches on the screen of an LM21U TV, and the C1's as before", function () {
  function s(over) { return Object.assign({profile: C1, otaId: "HE_DTV_W21U_AFADATAA", hookInstalled: true, p7OwnOffered: true, p7OwnRefusal: "", dvFelAvailable: true, dvFelRefusal: ""}, over || {}); }
  function own(over) { var v = V.p7OwnView(s(over)); return [v.show, v.checked, v.text, v.cls]; }
  assert.deepEqual(own(), [true, false, "Off. They play as HDR10", null]);
  assert.deepEqual(own({p7OwnRequested: true, p7DolbyVision: true}), [true, true, "On", "ok"]);
  assert.deepEqual(own({p7OwnRequested: true, p7DolbyVision: true, dvFelReady: true}), [true, true, "On. Full Dolby Vision is used instead", "ok"]);
  assert.deepEqual(own({p7DolbyVision: true, dvFelReady: true}), [true, false, "Off. Full Dolby Vision plays them", null]);
  assert.deepEqual(own({p7OwnRequested: true, payloadStale: true}), [true, true, "On. It starts after Apply", "warn"]);
  assert.deepEqual(own({p7OwnRequested: true}), [true, true, "On, not registered yet. Use Restart TV in More settings.", "warn"]);
  var none = V.p7OwnView(s({p7OwnRefusal: "This TV has no Dolby Vision."}));
  assert.deepEqual([none.show, none.disabled, none.note], [true, true, "This TV has no Dolby Vision."]);
  assert.equal(own({hookInstalled: false})[0], false);
  assert.equal(own({p7OwnOffered: false, otaId: "HE_DTV_W21O_AFABATAA"})[0], false, "a C1");
  assert.match(V.dvFelView(s()).desc, /Not tested on a TV like this one yet\. If a film stays black or looks wrong, turn it off\.$/);
  assert.match(V.dvFelView(s({otaId: "HE_DTV_W21O_AFABATAA"})).desc, /Two C1s/);
  var no = V.dvFelView(s({dvFelAvailable: false, dvFelRefusal: "This TV has no Dolby Vision."}));
  assert.deepEqual([no.disabled, no.note], [true, "This TV has no Dolby Vision."]);
});
