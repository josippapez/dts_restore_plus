"use strict";
/* Dolby Vision profile 7 on each kind of webOS 5 and 6 TV: the switches it sees, and which of our files LG's
 * player gets with them. */
var test = require("node:test").test;
var assert = require("node:assert/strict");
var fs = require("node:fs");
var {service, INSTALLED} = require("./helpers");
var {CX, C1, O20, c1App} = require("./c1-tv");
var V = require("../../js/view.js");

var MKV = "cx/gst/libgstmatroska.so", P7 = "cx/dovip7/libgstdovip7.so", FEL = "cx/fel/libgstdovifel.so";
var OTHER_CHIP = O20.replace("o20", "k7l");

/* KIND: profile, hardware id, the start of vdec.bin (null: none).
 * own, fel: the switch at first. "hidden", "on offer", or why it is greyed out.
 * then: what plays a profile 7 film with no switch, with the profile 7 one, and with both. */
var KINDS = {
  "CX or GX": {profile: CX, chip: "W20O", vdec: O20, own: "on offer", fel: "Turn on Dolby Vision for profile 7 films first.",
    then: [[], ["cx-p7 P7"], ["cx-p7 P7", "cx-p7 FEL"]], mkv: ["cx", "cx-p7", "cx-p7"]},
  "webOS 5 with another chip": {profile: CX, chip: "W20K", vdec: OTHER_CHIP, own: "hidden", fel: "hidden",
    then: [[], [], []], mkv: ["cx", "cx", "cx"]},
  "C1 or G1": {profile: C1, chip: "W21O", vdec: O20, own: "hidden", fel: "on offer",
    then: [["c1 P7"], ["c1 P7"], ["c1 P7", "c1 FEL"]], mkv: ["c1", "c1", "c1"]},
  "B1 or QNED91 (LM21U)": {profile: C1, chip: "W21U", vdec: null, own: "on offer", fel: "on offer",
    then: [[], ["lm21u P7, base"], ["lm21u P7, full"]], mkv: ["c1", "c1", "c1"]},
  "webOS 6 with another chip": {profile: C1, chip: "W21K", vdec: OTHER_CHIP, own: "hidden", fel: "hidden",
    then: [[], [], []], mkv: ["c1", "c1", "c1"]}
};

Object.keys(KINDS).forEach(function (name) {
  var k = KINDS[name], cx = k.profile === CX;
  test(name + ": profile 7 switches and the files in use", async function (t) {
    var tv = c1App(t, k.profile);
    tv.write("bin/nyx-cmd", '#!/bin/sh\ncase "$*" in *hardware_id) echo HE_DTV_' + k.chip + '_AFABATAA ;; esac\n', 0o755);
    tv.write("proc/kallsyms", "bf0a1000 T MDrv_HVD_GetDvFelStreamInfo\t[a]\nbf0b1000 T mbrg_DMS_SetFELMode\t[b]\n");
    if (k.vdec) tv.write("lib/firmware/vdec.bin", k.vdec); else fs.rmSync(tv.path("lib/firmware/vdec.bin"));
    tv.write(tv.app + "/c1-lm21u/libgstdtsdec.so", "lm21u dtsdec");
    [["c1", "c1"], ["cx-p7", "cx-p7"], ["c1-lm21u", "lm21u"]].forEach(function (d) {
      tv.write(tv.app + "/" + d[0] + "/libgstdovip7.so", d[1] === "lm21u" ? "LM21U parser" : d[1] + " P7");
      if (d[1] === "lm21u") return;
      tv.write(tv.app + "/" + d[0] + "/libgstdovifel.so", d[1] + " FEL");
      tv.write(tv.app + "/" + d[0] + "/libgstmatroska.so", d[1]);
    });
    tv.write(tv.app + "/cx/libgstmatroska.so", "cx");
    function enable() { assert.match(tv.steps(service.cxEnable(!cx)), /^OK$/m); }
    /* What the registry of LG's player lists, by what the file is. */
    function inUse() {
      var reg = fs.readFileSync(tv.reg, "utf8"), word = tv.read("run/dts25/p7-own-rpu").trim(), list = [];
      if (reg.indexOf("/" + P7) >= 0) list.push(tv.read(INSTALLED + "/" + P7).replace("LM21U parser", "lm21u P7") + (word && ", " + word));
      if (reg.indexOf("/" + FEL) >= 0) list.push(tv.read(INSTALLED + "/" + FEL));
      assert.equal(tv.has("run/dts25/p7-dv"), list.length > 0, "the MKV reader hands profile 7 on only with a parser");
      assert.equal(tv.has("run/dts25/fel"), /FEL|full/.test(list.join()));
      return list;
    }
    function seen(v) { return !v.show ? "hidden" : v.disabled ? v.note : "on offer"; }
    async function screen() {
      var s = Object.assign(await tv.status(), {otaId: "HE_DTV_" + k.chip + "_AFABATAA"});
      return {own: V.p7OwnView(s), fel: V.dvFelView(s)};
    }
    var setOwn = cx ? service.cxP7Steps : service.lm21uP7Steps;

    enable();
    assert.deepEqual([inUse(), tv.read(INSTALLED + "/" + MKV)], [k.then[0], k.mkv[0]], "no switch");
    var now = await screen();
    assert.deepEqual([seen(now.own), seen(now.fel), now.own.checked, now.fel.checked], [k.own, k.fel, false, false]);

    tv.steps(setOwn(true));
    assert.deepEqual([inUse(), tv.read(INSTALLED + "/" + MKV)], [k.then[1], k.mkv[1]], "the profile 7 switch");
    assert.equal(tv.has(INSTALLED + "/dtsc1/p7-own"), k.own === "on offer", "one name on every TV, and a refused press leaves none");
    tv.steps(service.c1DvFelSteps(true, cx));
    enable();
    assert.deepEqual([inUse(), tv.read(INSTALLED + "/" + MKV)], [k.then[2], k.mkv[2]], "both, also after an app update");
    now = await screen();
    assert.deepEqual([now.own.checked, now.fel.checked], [k.own === "on offer", k.fel !== "hidden"]);

    tv.steps(service.c1DvFelSteps(false, cx));
    tv.steps(setOwn(false));
    assert.deepEqual([inUse(), tv.read(INSTALLED + "/" + MKV)], [k.then[0], k.mkv[0]], "both off");
  });
});
