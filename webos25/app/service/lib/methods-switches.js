/* Luna methods for the opt-in switches: HD 4.4 passthrough, C1 TrueHD, passthrough,
 * multichannel, full-frame Dolby Vision, Dolby Vision as HDR10, TrueHD on LG's own route, Dolby Atmos in TrueHD,
 * receiver, App-DTS, DTS:X
 * and MAT. Split out of service.js; the code is moved as it was. */
"use strict";

var C2_OWN_HW = require("./cx-constants").C2_OWN_HW;
var HBC_REBOOT = require("./constants").HBC_REBOOT;
var PROFILE_C1 = require("./constants").PROFILE_C1;
var PROFILE_C2 = require("./constants").PROFILE_C2;
var PROFILE_CX = require("./constants").PROFILE_CX;
var PROFILE_W25 = require("./constants").PROFILE_W25;
var c2DdOff = require("./c2-shell").c2DdOff;
var c2Enable = require("./c2-shell").c2Enable;
var c1PassthroughSteps = require("./cx-shell").c1PassthroughSteps;
var c1PtReceiver = require("./cx-shell").c1PtReceiver;
var c1DvFelSteps = require("./cx-shell").c1DvFelSteps;
var c1HttpsSteps = require("./cx-shell").c1HttpsSteps;
var c1TrueHdSteps = require("./cx-shell").c1TrueHdSteps;
var cxEac3Steps = require("./cx-shell").cxEac3Steps;
var compatVerdict = require("./detect").compatVerdict;
var detectProfile = require("./detect").detectProfile;
var isCxPayloadProfile = require("./detect").isCxPayloadProfile;
var addDtsxFields = require("./dtsx").addDtsxFields;
var dtsxSteps = require("./dtsx").dtsxSteps;
var dtsxSummary = require("./dtsx").dtsxSummary;
var earcMatSteps = require("./dtsx").earcMatSteps;
var earcMatSummary = require("./dtsx").earcMatSummary;
var hd44HbrSteps = require("./hd44").hd44HbrSteps;
var hd44HdmiSteps = require("./hd44").hd44HdmiSteps;
var hd44HoldSteps = require("./hd44").hd44HoldSteps;
var hd44Steps = require("./hd44").hd44Steps;
var logActionResult = require("./logging").logActionResult;
var MKV_ERRORS = require("./mkv-fix").MKV_ERRORS;
var mkvEligible = require("./mkv-fix").mkvEligible;
var mkvSteps = require("./mkv-fix").mkvSteps;
var parseKv = require("./parse-kv").parseKv;
var rootExec = require("./root-exec").rootExec;
var service = require("./runtime").service;
var w25AppDtsSteps = require("./w25-optin").w25AppDtsSteps;
var w25HdOutput = require("./w25-optin").w25HdOutput;
var w25HdReason = require("./w25-optin").w25HdReason;
var w25KmodReason = require("./w25-optin").w25KmodReason;
var w25MultichOutput = require("./w25-optin").w25MultichOutput;
var w25MultichShared = require("./w25-optin").w25MultichShared;
var w25DvL5FullSteps = require("./w25-optin").w25DvL5FullSteps;
var w25DvHdr10Steps = require("./w25-optin").w25DvHdr10Steps;
var w25DvFelSteps = require("./w25-optin").w25DvFelSteps;
var w25P7OwnSteps = require("./w25-optin").w25P7OwnSteps;
var w25Hi10Steps = require("./w25-optin").w25Hi10Steps;
var w25HdmiDtsSteps = require("./w25-optin").w25HdmiDtsSteps;
var w25TruehdNativeSteps = require("./w25-optin").w25TruehdNativeSteps;
var w25ThdAtmosOutput = require("./w25-optin").w25ThdAtmosOutput;
var w25ThdAtmosSteps = require("./w25-optin").w25ThdAtmosSteps;
var w25MultichSteps = require("./w25-optin").w25MultichSteps;
var w25PassthroughSteps = require("./w25-optin").w25PassthroughSteps;
var w25PtReceiver = require("./w25-optin").w25PtReceiver;
var w25RxPlaysDtshdSteps = require("./w25-optin").w25RxPlaysDtshdSteps;
var wifiResult = require("./wifi-check").wifiResult;
var wifiSteps = require("./wifi-check").wifiSteps;

/* setHd44Passthrough: {enabled:boolean}. Kernel 4.4 (C1, CX) only, experimental and off by default. */
service.register("setHd44Passthrough", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  var tryUntested = !!(message.payload && message.payload.tryUntested);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_C1 && d.profile !== PROFILE_CX) {
      message.respond({ returnValue: false, profile: d.profile,
        errorText: "DTS-HD on kernel 4.4 is only available on the C1 and CX profiles (found '" + d.profile + "')." });
      return;
    }
    return rootExec(hd44Steps(want, tryUntested, d.profile === PROFILE_CX)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "DTS-HD could not be changed." });
        return;
      }
      logActionResult("hd-4.4", d.profile, want ? "on" : "off", kv.LAST || "");
      message.respond({
        returnValue: true, profile: d.profile, enabled: want,
        summary: want
          ? (kv.DDP === "1" ? "DTS-HD on (experimental): DTS-HD tracks go to the eARC receiver from the next video."
            : "DTS-HD is not tested on this TV's LG audio build, so the receiver gets plain DTS.")
          : "DTS-HD off: DTS is decoded again." + (d.profile === PROFILE_C1
            ? " The kernel module stays loaded, idle, until the TV restarts." : "")
      });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setHd44Hbr: {enabled:boolean}. C1 or CX DTS-HD at eARC's full rate, experimental. Needs DTS-HD
 * on, which checks the kernel. */
service.register("setHd44Hbr", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_C1 && d.profile !== PROFILE_CX) {
      message.respond({ returnValue: false, profile: d.profile,
        errorText: "Full-rate DTS-HD is only available on the C1 and CX profiles (found '" + d.profile + "')." });
      return;
    }
    return rootExec(hd44HbrSteps(want, d.profile === PROFILE_CX)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "Full-rate DTS-HD could not be changed." });
        return;
      }
      logActionResult("hd-4.4-hbr", d.profile, want ? "on" : "off", want ? "es_out=" + (kv.HBR_SET || "") : "");
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "Full-rate DTS-HD off, from the next video."
          : kv.HBR_SET === "1" ? "Full-rate DTS-HD on (experimental), from the next video."
          : "Full-rate DTS-HD is on, but the kernel module didn't take it. Restart the TV." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* rebootTv: a real restart, through the Homebrew Channel. With Quick Start+ on, the remote's
 * power button only puts the TV in standby, which keeps what a switch left behind. */
service.register("rebootTv", function (message) {
  logActionResult("reboot", "", "ok", "").then(function () {
    service.call(HBC_REBOOT, {}, function (msg) {
      var p = (msg && msg.payload) || {};
      message.respond(p.returnValue === false
        ? { returnValue: false, errorText: p.errorText || "The Homebrew Channel could not restart the TV." }
        : { returnValue: true });
    });
  });
});

/* setC1TrueHd: {enabled:boolean}. TrueHD decoded to stereo on a C1, a CX or a C2/G2/CS, experimental. */
service.register("setC1TrueHd", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile === PROFILE_C2) return c2Switch(message, d, { truehd: want }, "TrueHD decoding");
    if (d.profile !== PROFILE_C1 && d.profile !== PROFILE_CX) {
      message.respond({ returnValue: false, profile: d.profile,
        errorText: "TrueHD decoding is only available on the C1, CX and C2/G2/CS profiles (found '" + d.profile + "')." });
      return;
    }
    return rootExec(c1TrueHdSteps(want, d.profile === PROFILE_CX)).then(function (r) { trueHdAnswer(message, d, want, r); });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

function trueHdAnswer(message, d, want, r) {
  var kv = parseKv(r.stdout);
  if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
    message.respond({ returnValue: false, errorText: kv.ERROR || "TrueHD decoding could not be changed." });
    return;
  }
  logActionResult("c1-truehd", d.profile, want ? "on" : "off", "registry=" + (kv.THD_REG || ""));
  message.respond({ returnValue: true, profile: d.profile, enabled: want,
    summary: !want ? "TrueHD decoding off. Restart the TV to finish."
      : kv.THD_REG === "1" ? "TrueHD decoding on (experimental). Restart the TV, then play a TrueHD video."
      : "TrueHD decoding is on, but " + (kv.THD_SKIP || "the decoder did not register") + ". Restart the TV and check again." });
}

/* setDtsEac3: {enabled:boolean}. DTS as Dolby Digital Plus 5.1 on a Realtek webOS 5 TV, experimental. */
service.register("setDtsEac3", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_CX) {
      message.respond({ returnValue: false, profile: d.profile,
        errorText: "DTS as Dolby Digital Plus is only available on webOS 5 (found '" + d.profile + "')." });
      return;
    }
    return rootExec(cxEac3Steps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "DTS as Dolby Digital Plus could not be changed." });
        return;
      }
      logActionResult("cx-eac3", d.profile, want ? "on" : "off", "registry=" + (kv.EAC3_REG || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "DTS as Dolby Digital Plus is off. Restart the TV to finish."
          : kv.EAC3_REG === "1" ? "DTS as Dolby Digital Plus is on (experimental). Restart the TV, then play a DTS video."
          : "DTS as Dolby Digital Plus is on, but the converter did not register. Restart the TV and check again." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* Decode TrueHD, 5.1 PCM and Send DTS to the receiver on a C2, G2 or CS. Each refreshes the whole
 * install, so it needs the same go-ahead as Enable: a refresh on changed firmware would take DTS off. */
function c2Switch(message, d, switches, name) {
  var compat = compatVerdict(d.profile, d.probes || {});
  if (!compat || compat.verdict !== "forced") {
    message.respond({ returnValue: false, profile: d.profile,
      errorText: compat && compat.verdict === "drift" ? compat.verdictReason : "Turn on DTS first." });
    return;
  }
  return rootExec(c2Enable(false, undefined, switches)).then(function (r) {
    var kv = parseKv(r.stdout);
    var truehd = "truehd" in switches;
    var want = switches[Object.keys(switches)[0]];
    if (truehd && !kv.REASON) return trueHdAnswer(message, d, want, r);
    if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
      message.respond({ returnValue: false, errorText: kv.ERROR || name + " could not be changed" + (kv.REASON ? ": " + kv.REASON : ".") });
      return;
    }
    if (switches.dd) {
      var toReceiver = c1PtReceiver(kv.PT_OUT, false);
      logActionResult("passthrough", d.profile, "on, as Dolby Digital", "soundOutput=" + (kv.PT_OUT || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: true, soundOutput: kv.PT_OUT || "", receiver: toReceiver,
        summary: toReceiver ? "Dolby Digital 5.1 goes to your receiver from the next video."
          : "Dolby Digital 5.1 is on. It starts once the TV sends sound to an optical or ARC receiver with Digital Sound Output on Pass Through." });
      return;
    }
    if ("dtssend" in switches) {
      logActionResult("dts-send", d.profile, want ? "on" : "off", "");
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: want ? "Send DTS to the receiver is on (experimental). Set Digital Sound Output to Pass Through, then play a DTS video."
          : "Send DTS to the receiver is off." });
      return;
    }
    logActionResult("multich", d.profile, want ? "on" : "off", "registry=" + (kv.MC_REG || ""));
    message.respond({ returnValue: true, profile: d.profile, enabled: want,
      summary: !want ? "5.1 PCM off. Restart the TV to finish."
        : kv.MC_REG === "1" ? "5.1 PCM on (experimental). Restart the TV, then play a DTS video."
        : "5.1 PCM is on, but " + (kv.MC_SKIP || "the decoder did not register") + ". Restart the TV and check again." });
  });
}

service.register("setPassthrough", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  var hd = message.payload && message.payload.hd;
  var tryUnverified = !!(message.payload && message.payload.tryUnverified);
  var tryUntestedSink = !!(message.payload && message.payload.tryUntestedSink);
  var tryPlainDts = !!(message.payload && message.payload.tryPlainDts);
  detectProfile().then(function (d) {
    if (d.profile === PROFILE_C1 || d.profile === PROFILE_CX) {
      var cx = d.profile === PROFILE_CX;
      var dd = want && !cx && !!(message.payload && message.payload.dolbyDigital);
      return rootExec(c1PassthroughSteps(want, cx, dd)).then(function (r) {
        var kv = parseKv(r.stdout);
        var out = kv.PT_OUT || "";
        if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
          message.respond({ returnValue: false, errorText: kv.ERROR || "Passthrough settings could not be changed." });
          return;
        }
        logActionResult("passthrough", d.profile, !want ? "off" : dd ? "on, as Dolby Digital" : "on", "soundOutput=" + out);
        message.respond({
          returnValue: true,
          profile: d.profile,
          enabled: want,
          soundOutput: out,
          receiver: c1PtReceiver(out, cx),
          summary: !want ? "Passthrough off: DTS is decoded again."
            : c1PtReceiver(out, cx) ? (dd ? "Dolby Digital 5.1 goes to your receiver from the next video."
              : "Passthrough on: DTS goes to your receiver from the next video.")
            : "Passthrough on. It starts once the TV sends sound to an " + (cx ? "ARC or eARC" : "optical or ARC") + " receiver with Digital Sound Output on Pass Through."
        });
      });
    }
    // A UR73 has Dolby Digital 5.1 only: DTS itself must never leave its decoder.
    if (d.profile === PROFILE_C2 && (d.probes || {}).HARDWARE_ID === C2_OWN_HW && !hd) {
      if (want && message.payload.dolbyDigital) return c2Switch(message, d, { dd: true }, "Dolby Digital 5.1");
      if (!want) {
        return rootExec(c2DdOff()).then(function (r) {
          var kv = parseKv(r.stdout);
          if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
            message.respond({ returnValue: false, errorText: kv.ERROR || "Passthrough settings could not be changed." });
            return;
          }
          logActionResult("passthrough", d.profile, "off", "");
          message.respond({ returnValue: true, profile: d.profile, enabled: false, summary: "Passthrough off: DTS is decoded again." });
        });
      }
    }
    if (d.profile !== PROFILE_W25) {
      message.respond({
        returnValue: false, profile: d.profile, supported: false,
        errorText: "DTS passthrough is only available on the webOS 25 and C1/G1 profiles (found '" + d.profile + "')."
      });
      return;
    }
    return rootExec(w25PassthroughSteps(want, hd, tryUnverified, tryUntestedSink, tryPlainDts)).then(function (r) {
      var kv = parseKv(r.stdout);
      var out = kv.PT_OUT || "";
      var refused = w25KmodReason(kv.KMOD_REFUSED, kv.KMOD_KERNEL);
      if (refused || kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
        message.respond({ returnValue: false, errorText: refused || kv.ERROR || "Passthrough settings could not be changed." });
        return;
      }
      logActionResult("passthrough", d.profile, want ? "on" : "off", "soundOutput=" + out);
      message.respond({
        returnValue: true,
        profile: d.profile,
        enabled: want,
        soundOutput: out,
        receiver: w25PtReceiver(out),
        warning: kv.WARN_KMOD || "",
        summary: kv.WARN_KMOD || (!want ? "Passthrough off: DTS is decoded again."
          : hd === true ? (kv.HD_READY === "1" && w25HdOutput(out)
            ? "DTS-HD ready: whole DTS tracks go to your eARC receiver from the next video."
            : "DTS-HD requested. " + w25HdReason(kv.HD_REASON, out))
          : hd === false ? "DTS-HD off: the receiver gets only the DTS core again."
          : w25PtReceiver(out) ? "Passthrough on: DTS goes to your receiver from the next video."
          : "Passthrough on. It starts once the TV sends sound to an ARC/eARC or optical receiver.")
      });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setDtsSend: {enabled:boolean}. DTS itself to an eARC receiver, C2/G2/CS with webOS 23. */
service.register("setDtsSend", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile === PROFILE_C2) return c2Switch(message, d, { dtssend: want }, "Sending DTS");
    message.respond({ returnValue: false, profile: d.profile, supported: false,
      errorText: "Sending DTS is only available on a C2, G2 or CS with webOS 23 (found '" + d.profile + "')." });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setMultich: {enabled:boolean}. adecswitch does it on webOS 25, decoders of our own on a C2. */
service.register("setMultich", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile === PROFILE_C2) return c2Switch(message, d, { multich: want }, "5.1 PCM");
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "5.1 PCM is only available on the webOS 25 and C2/G2/CS profiles (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25MultichSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.MULTICH !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "The setting could not be changed." });
        return;
      }
      logActionResult("multich", d.profile, want ? "on" : "off", "soundOutput=" + (kv.PT_OUT || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "5.1 PCM off: decoded sound reaches the receiver as before, from the next video."
          : w25MultichOutput(kv.PT_OUT) ? "5.1 PCM on, from the next video."
          : w25MultichShared(kv.PT_OUT) ? "On, from the next video. LG sends the soundbar Dolby while the TV speakers play too."
          : "5.1 PCM on. It starts once the TV sends sound to an eARC receiver with Digital Sound Output on Auto or Pass Through." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setMkvFix: {enabled:boolean}. Only a TV that keeps LG's own MKV reader is offered it; off
 * works on any TV. */
service.register("setMkvFix", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (want && !mkvEligible(d.profile, d.probes || {})) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "This TV doesn't need it: the app's own MKV reader has the fix." });
      return;
    }
    return rootExec(mkvSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
        message.respond({ returnValue: false, errorText: MKV_ERRORS[kv.ERROR] || "The setting could not be changed." });
        return;
      }
      logActionResult("mkv-fix", d.profile, want ? "on" : "off", r.stdout);
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: kv.WARN_UNMOUNT ? "Off after the TV restarts."
          : want ? "Smoother MKV films on, from the next video." : "Smoother MKV films off, from the next video." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setWifiCheck: {enabled:boolean}. Any TV on Wi-Fi, whatever its profile: it touches nothing of LG's
 * player. Turning it on checks once at the same time. */
service.register("setWifiCheck", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  rootExec(wifiSteps(want)).then(function (r) {
    var kv = parseKv(r.stdout);
    if (kv.ERROR || !/^OK$/m.test(r.stdout || "")) {
      message.respond({ returnValue: false, errorText: kv.ERROR === "nowifi"
        ? "This TV isn't on Wi-Fi right now." : "The setting could not be changed." });
      return;
    }
    logActionResult("wifi-check", "", want ? "on" : "off", r.stdout);
    var last = wifiResult(kv.WIFI_LAST);
    message.respond({ returnValue: true, enabled: want, last: last,
      summary: !want ? "Wi-Fi check off."
        : !last ? "Wi-Fi check on. It looks slow now, so it checks again and reconnects if it stays slow."
        : last.state === "none" ? "Wi-Fi check on. GitHub didn't answer, so the speed isn't known yet."
        : "Wi-Fi check on. Your Wi-Fi is fine now." });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setDvL5Full: {enabled:boolean}. webOS 25 only: the Dolby Vision parser is in no other payload. */
service.register("setDvL5Full", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "Full-frame Dolby Vision is only available on the webOS 25 profile (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25DvL5FullSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.DV_L5_FULL !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "The setting could not be changed." });
        return;
      }
      logActionResult("dv-l5-full", d.profile, want ? "on" : "off", "p7dv=" + (kv.P7DV || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "Full-frame Dolby Vision off, from the next video."
          : kv.P7DV === "1" ? "Full-frame Dolby Vision on, from the next video."
          : "Full-frame Dolby Vision on. It starts once the Dolby Vision parser is in use, after the next restart." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setDvHdr10: {enabled:boolean}. webOS 25 only: the MKV reader that checks the marker is in no other payload. */
service.register("setDvHdr10", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "Play Dolby Vision MKVs as HDR10 is only available on the webOS 25 profile (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25DvHdr10Steps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.DV_HDR10 !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "The setting could not be changed." });
        return;
      }
      logActionResult("dv-hdr10", d.profile, want ? "on" : "off", "mkvbind=" + (kv.MKVBIND || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "Dolby Vision MKVs play as Dolby Vision again, from the next video."
          : parseInt(kv.MKVBIND, 10) > 0 ? "Dolby Vision MKVs play as HDR10, from the next video."
          : "On. It starts once the app's MKV reader is in use: press Apply." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setTruehdNative: {enabled:boolean}. webOS 25 only: truehdmat reads the marker when TrueHD starts. */
service.register("setTruehdNative", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "TrueHD on LG's own route is only available on the webOS 25 profile (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25TruehdNativeSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.TRUEHD_NATIVE !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "The setting could not be changed." });
        return;
      }
      logActionResult("truehd-native-es", d.profile, want ? "on" : "off", "pt_hd=" + (kv.PT_HD || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "TrueHD back on the usual route, from the next video."
          : kv.PT_HD === "1" ? "TrueHD on LG's own route, from the next video."
          : "TrueHD on LG's own route. It starts once DTS-HD and TrueHD is on." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setTruehdAtmos: {enabled:boolean}. webOS 25 only: adecswitch gives TrueHD to LG's own Dolby
 * decoder on the TV speakers. */
service.register("setTruehdAtmos", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "Dolby Atmos in TrueHD is only available on the webOS 25 profile (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25ThdAtmosSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.THD_ATMOS !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "The setting could not be changed." });
        return;
      }
      logActionResult("truehd-atmos", d.profile, want ? "on" : "off", "soundOutput=" + (kv.PT_OUT || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "Dolby Atmos in TrueHD off, from the next video."
          : w25ThdAtmosOutput(kv.PT_OUT) ? "Dolby Atmos in TrueHD on, from the next video."
          : "Dolby Atmos in TrueHD on. It starts on the TV speakers, or on a receiver with Digital Sound Output on Auto." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setP7Own: {enabled:boolean}. webOS 25 only: profile 7 without the RPU library of LG that we know. */
service.register("setP7Own", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "This is only available on the webOS 25 profile (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25P7OwnSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.REFUSED || kv.P7_FLAG !== (want ? "on" : "off")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || kv.REASON || "The setting could not be changed." });
        return;
      }
      logActionResult("p7-own", d.profile, want ? "on" : "off", "p7dv=" + (kv.P7DV || "") + " state=" + (kv.P7_STATE || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "Profile 7 films play as HDR10, from the next video."
          : kv.P7DV === "1" ? "Profile 7 films play as Dolby Vision, from the next video."
          : kv.P7_RAN !== "1" ? "Saved. It starts after Apply."
          : "On, but not in use: " + (kv.P7_STATE || "").split(" ").slice(1).join(" ") + "." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setDvFel: {enabled:boolean}. webOS 25 and the C1: Full Dolby Vision for profile 7 films. */
service.register("setDvFel", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25 && d.profile !== PROFILE_C1) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "Full Dolby Vision is only available on the webOS 25 and C1/G1 profiles (found '" + d.profile + "')." });
      return;
    }
    return rootExec(d.profile === PROFILE_C1 ? c1DvFelSteps(want) : w25DvFelSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.REFUSED || kv.DV_FEL !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || kv.REASON || "The setting could not be changed." });
        return;
      }
      logActionResult("dv-fel", d.profile, want ? "on" : "off", "live=" + (kv.DV_FEL_LIVE || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "Full Dolby Vision off, from the next video."
          : kv.DV_FEL_LIVE === "1" ? "Full Dolby Vision on, from the next video."
          : kv.FEL_RAN !== "1" || kv.FEL_STAGED !== "1" ? "Full Dolby Vision on. It starts after Apply."
          : "Full Dolby Vision on, not registered yet. Use Restart TV in More settings." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setHi10: {enabled:boolean}. webOS 25 only: the TV's processor decodes 10-bit H.264 films. */
service.register("setHi10", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "10-bit H.264 films are only available on the webOS 25 profile (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25Hi10Steps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.REFUSED || kv.HI10 !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || kv.REASON || "The setting could not be changed." });
        return;
      }
      logActionResult("hi10", d.profile, want ? "on" : "off", "live=" + (kv.HI10_LIVE || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "10-bit H.264 films off, from the next video."
          : kv.HI10_LIVE === "1" ? "10-bit H.264 films on, from the next video."
          : kv.HI10_RAN !== "1" || kv.HI10_STAGED !== "1" ? "10-bit H.264 films on. It starts after Apply."
          : "10-bit H.264 films on, not registered yet. Use Restart TV in More settings." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setHttpsFast: {enabled:boolean}. C1 and CX only: LG's player decrypts https:// films with the
 * faster libnettle. */
service.register("setHttpsFast", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (!isCxPayloadProfile(d.profile)) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "Faster HTTPS films are only available on the C1/G1 and CX profiles (found '" + d.profile + "')." });
      return;
    }
    return rootExec(c1HttpsSteps(want, d.profile === PROFILE_CX)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.HTTPS_FAST !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "The setting could not be changed." });
        return;
      }
      logActionResult("https-fast", d.profile, want ? "on" : "off", "live=" + (kv.HTTPS_LIVE || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: !want ? "Faster HTTPS films off, from the next video."
          : kv.HTTPS_LIVE === "1" ? "Faster HTTPS films on, from the next video."
          : "Faster HTTPS films on, not in use yet. Use Restart TV in More settings." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setHdmiDts: {enabled:boolean, tryUnverified?:boolean, input?:1-4}. webOS 25: basic DTS from HDMI
 * devices for a receiver on optical or normal ARC. C1/G1: DTS, DTS-HD and DTS:X from one HDMI input
 * for an eARC receiver. input is needed there. */
service.register("setHdmiDts", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  var tryUnverified = !!(message.payload && message.payload.tryUnverified);
  detectProfile().then(function (d) {
    if (d.profile === PROFILE_C1) return c1HdmiDts(message, d, want);
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "DTS from HDMI devices is only available on the webOS 25 and C1/G1 profiles (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25HdmiDtsSteps(want, tryUnverified)).then(function (r) {
      var kv = parseKv(r.stdout);
      var refused = w25KmodReason(kv.KMOD_REFUSED, kv.KMOD_KERNEL);
      if (refused || kv.ERROR || kv.HDMI_DTS !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: refused || kv.ERROR || "The setting could not be changed." });
        return;
      }
      var listed = parseInt(kv.HDMI_DTS_LISTED, 10) > 0;
      logActionResult("hdmi-dts", d.profile, want ? "on" : "off", "listed=" + listed + "\nsoundOutput=" + (kv.PT_OUT || ""));
      // Turning it off can remove the hook, so a device that sleeps now can't be told later.
      message.respond({ returnValue: true, profile: d.profile, enabled: want, listed: listed,
        summary: want && !listed ? "DTS from HDMI devices on. It starts once the sound goes to a receiver on ARC, or on optical without the TV speakers, on Pass Through."
          : want ? "DTS from HDMI devices on. A device picks it up about 10 seconds after its picture appears, and the screen goes black for a moment."
          : "DTS from HDMI devices off. If a device was asleep, unplug its HDMI cable and plug it back in." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

function c1HdmiDts(message, d, want) {
  var input = want ? message.payload.input : 0;
  if (want && [1, 2, 3, 4].indexOf(input) < 0) {
    message.respond({ returnValue: false, profile: d.profile, errorText: "Pick an HDMI input from 1 to 4." });
    return;
  }
  return rootExec(hd44HdmiSteps(input)).then(function (r) {
    var kv = parseKv(r.stdout);
    var done = want ? kv.HDMI_INPUT === String(input) && kv.HDMI_SET === String(input) : !kv.HDMI_INPUT && !kv.HDMI_SET;
    if (kv.ERROR || !done) {
      message.respond({ returnValue: false, errorText: kv.ERROR || (want ? "The setting could not be changed."
        : "Could not turn it off completely. Use Restart TV in More settings.") });
      return;
    }
    logActionResult("hdmi-dts", d.profile, want ? "on, HDMI " + input : "off", "list=" + (kv.HDMI_LIST || ""));
    message.respond({ returnValue: true, profile: d.profile, enabled: want, input: input,
      summary: !want ? "DTS from HDMI devices off. If a device still sends DTS, restart it."
        : /: DTS/.test(kv.HDMI_LIST) ? "DTS from HDMI " + input + " on (experimental). Restart the device on it, so that it sees the change."
        : /no room/.test(kv.HDMI_LIST) ? "DTS from HDMI " + input + " is on, but that input's list has no room for DTS. Try another input."
        : "DTS from HDMI " + input + " on (experimental). It starts once an eARC receiver is on, with Digital Sound Output on Pass Through." });
  });
}

/* setHdmiHold: {enabled:boolean}. C1/G1: Prevent short dropouts, with DTS from HDMI devices. */
service.register("setHdmiHold", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_C1) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "Prevent short dropouts is only available on the C1/G1 profile (found '" + d.profile + "')." });
      return;
    }
    return rootExec(hd44HoldSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      var set = parseInt(kv.HOLD_MS, 10) > 0;
      if (kv.ERROR || (kv.HOLD === "1") !== want || set !== want) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "The setting could not be changed." });
        return;
      }
      logActionResult("hdmi-hold", d.profile, want ? "on" : "off", "ms=" + (kv.HOLD_MS || ""));
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: want ? "Prevent short dropouts on (experimental). If a device plays noise or nothing, turn it off again."
          : "Prevent short dropouts off." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setRxPlaysDtshd: {enabled:boolean}. webOS 25 only: the watcher that follows the receiver is there. */
service.register("setRxPlaysDtshd", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: false, profile: d.profile, supported: false,
        errorText: "This switch is only available on the webOS 25 profile (found '" + d.profile + "')." });
      return;
    }
    return rootExec(w25RxPlaysDtshdSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR || kv.RX_PLAYS_DTSHD !== (want ? "1" : "0")) {
        message.respond({ returnValue: false, errorText: kv.ERROR || "The setting could not be changed." });
        return;
      }
      logActionResult("rx-plays-dtshd", d.profile, want ? "on" : "off", "");
      message.respond({ returnValue: true, profile: d.profile, enabled: want,
        summary: want ? "On: DTS-HD goes to the receiver whatever its list says, from the next video."
          : "Off: a receiver that lists no DTS-HD gets no DTS-HD, from the next video." });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setAppDts: {enabled:boolean}. webOS 25 only -- the C2/G2 payload has no
 * TrueHD decoder and its own gate is a different mechanism entirely. */
service.register("setAppDts", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({
        returnValue: false, profile: d.profile, supported: false,
        errorText: "Showing DTS tracks in apps is only available on the webOS 25 profile (found '" + d.profile + "')."
      });
      return;
    }
    return rootExec(w25AppDtsSteps(want)).then(function (r) {
      var kv = parseKv(r.stdout);
      var edid = kv.EDIDTYPE || "";
      // The value apps read decides it, not the marker.
      var live = (edid.toLowerCase().indexOf("dts") !== -1) === want;
      var last = /^\d+ \S+ (.*)$/.exec(kv.APPDTS_LAST || "");
      logActionResult("app-dts", d.profile, live ? "live" : "failed",
                      "want=" + (want ? "on" : "off") + "\nedidType=" + (edid || "unread"));
      message.respond({
        returnValue: live,
        profile: d.profile,
        enabled: want,
        edidType: edid,
        summary: !live ? undefined
          : want ? "Apps will now be offered DTS tracks. Reopen Stremio if it was open. Plex needs a TV restart. Kodi 22 can't play DTS while this is on."
          : "Back to stock: apps hide DTS tracks again.",
        errorText: live ? undefined
          : want ? (last ? last[1] : "Could not turn it on.")
          : "Could not turn it off. Press Turn off again."
      });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setDtsx: {enabled:boolean}. Any profile; the shell refuses where arccontroller
 * reads no env file. */
service.register("setDtsx", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  rootExec(dtsxSteps(want)).then(function (r) {
    var kv = parseKv(r.stdout);
    var ok = !kv.ERROR && (kv.DTSX_ENV === "ours") === want && (kv.DTSX_HOOKED === "1") === want;
    logActionResult("dtsx", "", ok ? "ok" : "failed", r.stdout);
    message.respond(addDtsxFields({ returnValue: ok, enabled: want, summary: dtsxSummary(want, kv) }, kv));
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* setEarcMat: {enabled:boolean}. Wherever the DTS:X hook is loaded: it sets the bit. */
service.register("setEarcMat", function (message) {
  var want = !!(message.payload && message.payload.enabled);
  rootExec(earcMatSteps(want)).then(function (r) {
    var kv = parseKv(r.stdout);
    var ok = !kv.ERROR && (kv.EARC_MAT === "1") === want;
    logActionResult("earc-mat", "", ok ? "ok" : "failed", r.stdout);
    message.respond(addDtsxFields({ returnValue: ok, enabled: want, summary: earcMatSummary(want, kv) }, kv));
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});
