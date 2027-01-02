"use strict";
/* Dolby Vision for profile 7 films on a CX or GX, and its second layer (FEL): the switches, the boot script and the screens. */
var test = require("node:test");
var assert = require("node:assert/strict");
var fs = require("node:fs");
var {service, sh, write, ok, INSTALLED} = require("./helpers");
var {CX, C1, O20, call, c1App} = require("./c1-tv");
var V = require("../../js/view.js");

var P7 = INSTALLED + "/dtsc1/p7", FEL = INSTALLED + "/dtsc1/dv-fel", CXD = INSTALLED + "/cx/";
var CX_VDEC = "dc79ac91cb7f95874d51ae5cdf1f29a285bedf17749aa45a8aece6536957ece8"; // 04.64.00
var OFF = {p7: false, mkv: "cx libgstmatroska.so", p7Live: false, fel: false, felLive: false};
var ON = {p7: true, mkv: "cx-p7 libgstmatroska.so", p7Live: true, fel: false, felLive: false};
var FULL = Object.assign({}, ON, {fel: true, felLive: true});

function cxTv(t) {
  var tv = c1App(t, CX);
  tv.write("vdec.sha", CX_VDEC);
  tv.write("usr/lib/gstreamer-1.0/libgstmatroska.so", "LG matroska");
  tv.enable = function () { assert.match(tv.steps(service.cxEnable(false)), /^OK$/m); };
  tv.p7 = function (on) { return tv.steps(service.cxP7Steps(on)); };
  tv.setFel = function (on) { return tv.steps(service.c1DvFelSteps(on, true)); };
  tv.state = function () {
    assert.equal(tv.has(CXD + "dovip7/libgstdovip7.so"), tv.has(P7), "the wrapper goes with the switch");
    assert.equal(tv.has(CXD + "fel/libgstdovifel.so"), tv.has(FEL), "the FEL plugin goes with its switch");
    return {p7: tv.has(P7), mkv: tv.read(CXD + "gst/libgstmatroska.so"), p7Live: tv.has("run/dts25/p7-dv"), fel: tv.has(FEL), felLive: tv.has("run/dts25/fel")};
  };
  tv.reboot = function () {
    write(tv.reg, "stock");
    tv.write("proc/mounts", "");
    fs.rmSync(tv.path("run"), {recursive: true, force: true});
    ok(sh('sh "' + tv.path(CXD + "init_dts.sh") + '"', tv.env));
  };
  return tv;
}

test("CX profile 7: off by default, needs DTS on, and nothing of it is on the TV until the switch", async function (t) {
  var tv = cxTv(t);
  assert.match(tv.p7(true), /^ERROR=Turn on DTS first\.$/m);
  assert.equal(tv.has(P7), false);
  tv.enable();
  assert.deepEqual(tv.state(), OFF);
  assert.doesNotMatch(fs.readFileSync(tv.reg, "utf8"), /dovi/);
  assert.doesNotMatch(tv.read("tmp/gstcool.conf"), /dovi/);
  var s = await tv.status();
  assert.deepEqual([s.p7OwnOffered, s.p7OwnRequested, s.p7DolbyVision, s.p7OwnRefusal], [true, false, false, ""]);
});

test("CX profile 7: on takes the other MKV reader and the CX wrapper, and it survives Enable and a restart", async function (t) {
  var tv = cxTv(t);
  tv.enable();
  var out = tv.p7(true);
  assert.deepEqual(tv.state(), ON);
  assert.equal((await call(CX, out, "setP7Own", {enabled: true})).summary, "Profile 7 films play as Dolby Vision, from the next video.");
  assert.equal(tv.read("usr/lib/gstreamer-1.0/libgstmatroska.so"), "cx-p7 libgstmatroska.so", "over LG's");
  assert.equal(tv.read(CXD + "dovip7/libgstdovip7.so"), "cx-p7 libgstdovip7.so", "the CX build, not the C1's");
  assert.match(fs.readFileSync(tv.reg, "utf8"), /dovip7\/libgstdovip7\.so/);
  assert.match(tv.read("tmp/gstcool.conf"), /^dovip7parse=130$/m);
  assert.equal(fs.statSync(tv.path("run/dts25/fel.log")).mode & 0o666, 0o666, "LG's player notes there what it converted");
  tv.enable();
  assert.deepEqual(tv.state(), ON);
  tv.reboot();
  assert.deepEqual(tv.state(), ON);
  var s = await tv.status();
  assert.deepEqual([s.p7OwnRequested, s.p7DolbyVision, s.dvFelAvailable], [true, true, true]);
});

test("CX profile 7: off, Turn off and Remove put everything back", async function (t) {
  var tv = cxTv(t);
  tv.enable();
  var before = fs.readFileSync(tv.reg, "utf8"), cool = tv.read("tmp/gstcool.conf");
  tv.p7(true);
  tv.setFel(true);
  assert.deepEqual(tv.state(), FULL);
  var out = tv.p7(false);
  assert.deepEqual(tv.state(), OFF, "Full Dolby Vision goes with it");
  assert.equal(fs.readFileSync(tv.reg, "utf8"), before);
  assert.equal(tv.read("tmp/gstcool.conf"), cool);
  assert.equal(tv.read("usr/lib/gstreamer-1.0/libgstmatroska.so"), "cx libgstmatroska.so");
  assert.equal((await call(CX, out, "setP7Own", {enabled: false})).summary, "Profile 7 films play as HDR10, from the next video.");
  tv.p7(true);
  tv.steps(service.cxDisable());
  assert.deepEqual([tv.has("run/dts25/p7-dv"), tv.has(P7)], [false, true], "Turn off keeps the choice");
  // It can be taken back while DTS is off, and DTS stays off.
  assert.match(tv.p7(false), /^P7_FLAG=off$/m);
  assert.equal(tv.has("var/lib/webosbrew/init.d/restore_dts"), false);
  tv.enable();
  assert.deepEqual(tv.state(), OFF);
  tv.p7(true);
  tv.steps(service.cxUninstall());
  assert.deepEqual([tv.has(P7), tv.has(CXD + "dovip7"), tv.has("run/dts25/p7-dv")], [false, false, false]);
});

test("CX Full Dolby Vision: needs the profile 7 switch and a decoder that was checked, and plays the CX build", async function (t) {
  var tv = cxTv(t);
  tv.enable();
  assert.match(tv.setFel(true), /^ERROR=Turn on Dolby Vision for profile 7 films first\.$/m);
  assert.deepEqual(tv.state(), OFF);
  tv.p7(true);
  tv.setFel(true);
  assert.deepEqual(tv.state(), FULL);
  assert.equal(tv.read(CXD + "fel/libgstdovifel.so"), "cx-p7 libgstdovifel.so", "the CX build, not the C1's");
  tv.reboot();
  assert.deepEqual(tv.state(), FULL);
  tv.setFel(false);
  assert.deepEqual(tv.state(), ON);
  // A firmware nobody checked: the base layer still plays as Dolby Vision.
  tv.write("vdec.sha", "0".repeat(64));
  assert.match(tv.setFel(true), /^ERROR=Not checked with this TV firmware yet\./m);
  assert.deepEqual(tv.state(), ON);
});

test("CX profile 7: a press that can't work says why and changes nothing", async function (t) {
  for (var c of [
    [function (tv) { tv.write("lib/firmware/vdec.bin", O20.replace("o20", "k7l")); }, "Only for the CX and GX.", false],
    [function (tv) { fs.rmSync(tv.path(tv.app + "/cx-p7/libgstmatroska.so")); }, "The app is incomplete. Install it again.", true]
  ]) {
    var tv = cxTv(t);
    tv.enable();
    c[0](tv);
    var s = await tv.status();
    assert.deepEqual([s.p7OwnRefusal, s.p7OwnOffered], [c[1], c[2]]);
    var r = await call(CX, tv.p7(true), "setP7Own", {enabled: true});
    assert.deepEqual([r.returnValue, r.errorText], [false, c[1]]);
    assert.deepEqual(tv.state(), OFF);
  }
  for (var profile of [C1, "webos23-w23o-diagnostic"]) {
    assert.equal((await call(profile, "P7_FLAG=on\n", "setP7Own", {enabled: true})).returnValue, false, profile);
  }
  assert.match((await call(CX, "P7_FLAG=on\nP7DV=0\n", "setP7Own", {enabled: true})).summary, /not registered yet/);
});

test("a marker left on another webOS 5 TV does nothing at boot: DTS plays, LG's parser stays", function (t) {
  var tv = cxTv(t);
  tv.enable();
  tv.p7(true);
  tv.write("lib/firmware/vdec.bin", O20.replace("o20", "k7l"));
  tv.reboot();
  assert.equal(tv.has("run/dts25/p7-dv"), false);
  assert.doesNotMatch(fs.readFileSync(tv.reg, "utf8"), /dovi/);
  assert.match(tv.read("tmp/gstcool.conf"), /^avdec_dca=290$/m);
  assert.doesNotMatch(tv.read("tmp/gstcool.conf"), /dovi/);
});

test("the switches on a CX: shown with DTS on, locked with the reason, and never locked while on", function () {
  function p7(over) { return V.p7OwnView(Object.assign({profile: CX, model: "OLED55CX6LA", hookInstalled: true, p7OwnOffered: true, p7OwnRefusal: ""}, over || {})); }
  var v = p7();
  assert.deepEqual([v.show, v.checked, v.disabled, v.text], [true, false, false, "Off. They play as HDR10"]);
  assert.equal(p7({hookInstalled: false}).show, false);
  assert.equal(p7({p7OwnOffered: false}).show, false, "another chip");
  assert.equal(p7({profile: C1}).show, false, "a C1 needs no switch");
  v = p7({p7OwnRefusal: "The app is incomplete. Install it again."});
  assert.deepEqual([v.disabled, v.note], [true, "The app is incomplete. Install it again."]);
  assert.equal(p7({p7OwnRequested: true, p7DolbyVision: true}).text, "On");
  assert.match(p7({p7OwnRequested: true, p7DolbyVision: true, payloadStale: true}).text, /after Apply/);
  v = p7({p7OwnRequested: true, p7OwnRefusal: "Only for the CX and GX."});
  assert.deepEqual([v.disabled, v.cls, v.text], [false, "warn", "On, not used. Only for the CX and GX."]);

  function fel(over) { return V.dvFelView(Object.assign({profile: CX, model: "OLED55CX6LA", hookInstalled: true, p7OwnOffered: true, dvFelAvailable: true, dvFelRefusal: ""}, over || {})); }
  v = fel();
  assert.deepEqual([v.show, v.disabled, v.text], [true, false, "Off"]);
  assert.match(v.desc, /No CX has played it yet\.$/);
  assert.equal(fel({p7OwnOffered: false}).show, false);
  v = fel({dvFelAvailable: false, dvFelRefusal: "Turn on Dolby Vision for profile 7 films first."});
  assert.deepEqual([v.disabled, v.note], [true, "Turn on Dolby Vision for profile 7 films first."]);
});
