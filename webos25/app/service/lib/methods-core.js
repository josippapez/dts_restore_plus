/* Luna methods: detect, status, enable, disable, uninstall, test and testfiles, and
 * the mechanism dispatcher behind enable/disable/uninstall. Split out of service.js;
 * the code is moved as it was. */
"use strict";

var c2Disable = require("./c2-shell").c2Disable;
var c2Enable = require("./c2-shell").c2Enable;
var c2SelfTest = require("./c2-shell").c2SelfTest;
var c2StatusBindsComplete = require("./c2-shell").c2StatusBindsComplete;
var c2StatusProbe = require("./c2-shell").c2StatusProbe;
var HD44_C1_KERNEL = require("./constants").HD44_C1_KERNEL;
var HD44_CX_KERNEL = require("./constants").HD44_CX_KERNEL;
var PAYLOAD_TESTS = require("./constants").PAYLOAD_TESTS;
var PROFILE_C1 = require("./constants").PROFILE_C1;
var PROFILE_C2 = require("./constants").PROFILE_C2;
var PROFILE_CX = require("./constants").PROFILE_CX;
var PROFILE_W25 = require("./constants").PROFILE_W25;
var CX_DCA_RANK = require("./cx-constants").CX_DCA_RANK;
var c2MatchSet = require("./cx-constants").c2MatchSet;
var c1PtReceiver = require("./cx-shell").c1PtReceiver;
var cxDisable = require("./cx-shell").cxDisable;
var cxEnable = require("./cx-shell").cxEnable;
var cxUninstall = require("./cx-shell").cxUninstall;
var addCompatFields = require("./detect").addCompatFields;
var addHookFields = require("./detect").addHookFields;
var addPayloadFields = require("./detect").addPayloadFields;
var compatVerdict = require("./detect").compatVerdict;
var detectProfile = require("./detect").detectProfile;
var hookStaleness = require("./detect").hookStaleness;
var isCxPayloadProfile = require("./detect").isCxPayloadProfile;
var isKnownProfile = require("./detect").isKnownProfile;
var payloadStaleness = require("./detect").payloadStaleness;
var addDtsxFields = require("./dtsx").addDtsxFields;
var logActionResult = require("./logging").logActionResult;
var logDiagnostic = require("./logging").logDiagnostic;
var addMkvFields = require("./mkv-fix").addMkvFields;
var mkvCleanup = require("./mkv-fix").mkvCleanup;
var mkvEligible = require("./mkv-fix").mkvEligible;
var mkvStatusProbe = require("./mkv-fix").mkvStatusProbe;
var mkvSteps = require("./mkv-fix").mkvSteps;
var parseKv = require("./parse-kv").parseKv;
var rootExec = require("./root-exec").rootExec;
var service = require("./runtime").service;
var TEST_CASES = require("./self-test").TEST_CASES;
var w25SelfTest = require("./self-test").w25SelfTest;
var cxStatusProbe = require("./state-probe").cxStatusProbe;
var w25StatusProbe = require("./state-probe").w25StatusProbe;
var addWifiFields = require("./wifi-check").addWifiFields;
var wifiCleanup = require("./wifi-check").wifiCleanup;
var w25HdOutput = require("./w25-optin").w25HdOutput;
var w25HdReason = require("./w25-optin").w25HdReason;
var w25KmodReason = require("./w25-optin").w25KmodReason;
var w25MultichOutput = require("./w25-optin").w25MultichOutput;
var w25MultichShared = require("./w25-optin").w25MultichShared;
var w25ThdAtmosOutput = require("./w25-optin").w25ThdAtmosOutput;
var w25PtReceiver = require("./w25-optin").w25PtReceiver;
var w25Disable = require("./w25-shell").w25Disable;
var w25Enable = require("./w25-shell").w25Enable;
var w25ExpectedInitMd5 = require("./w25-shell").w25ExpectedInitMd5;
var w25Uninstall = require("./w25-shell").w25Uninstall;

service.register("detect", function (message) {
  detectProfile().then(function (d) {
    var res = {
      returnValue: true,
      profile: d.profile,
      supported: isKnownProfile(d.profile) || d.probes.C2_OWNED === "1",
      probes: d.probes
    };
    addCompatFields(res, compatVerdict(d.profile, d.probes || {}));
    addHookFields(res, hookStaleness(d.profile, d.probes || {}, w25ExpectedInitMd5()));
    addPayloadFields(res, payloadStaleness(d.profile, d.probes || {}));
    message.respond(res);
    logDiagnostic("detect", res, d.probes || {});
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* After an app update the TV keeps the files Enable last put in place. True when Enable can swap them
 * without a question: DTS is on, and the TV is one it accepts (a refusal would turn DTS off). */
function updateWaiting(s) {
  return !!s.active && !!(s.hookStale || s.payloadStale) && !s.hookNewer && !s.soundStuck && !s.cleaningUp &&
    (!s.verdict || s.verdict === "verified" || s.verdict === "forced");
}

/* status: detect, then check whether the matched mechanism is currently active. */
function status(message) {
  var respond = function (base) {
    base.updateWaiting = updateWaiting(base);
    message.respond(base);
  };
  detectProfile().then(function (d) {
    var profile = d.profile;
    var p = d.probes || {};
    var c = compatVerdict(profile, p);
    var base = {
      returnValue: true,
      profile: profile,
      supported: isKnownProfile(profile) || p.C2_OWNED === "1",
      model: p.PRODUCT_ID || "unknown",
      webosVersion: p.WEBOS_RELEASE || "unknown",
      otaId: p.HARDWARE_ID || "unknown",
      firmwareVersion: p.WEBOS_MANUFACTURING_VERSION || "unknown",
      gstVersion: p.GST_VERSION || "unknown",
      floatAbi: p.FLOAT_ABI || "unknown",
      loader: p.LOADER || "unknown",
      disableMechanism: p.DTS_DISABLE_MECHANISM_GUESS || "unknown",
      probes: p
    };
    addCompatFields(base, c);
    addHookFields(base, hookStaleness(profile, p, w25ExpectedInitMd5()));
    addPayloadFields(base, payloadStaleness(profile, p));
    addDtsxFields(base, p);
    addWifiFields(base, p);
    base.cleaningUp = p.CLEANING_UP === "1";
    logDiagnostic("status", base, p);

    if (profile === PROFILE_W25 && p.C2_OWNED !== "1") {
      return rootExec(w25StatusProbe()).then(function (r) {
        var kv = parseKv(r.stdout);
        var hook = kv.HOOK === "1";
        var regbind = parseInt(kv.REGBIND, 10) > 0;
        var cfgbind = parseInt(kv.CFGBIND, 10) > 0;
        var gcbind = parseInt(kv.GCBIND, 10) > 0;
        var libavbind = parseInt(kv.LIBAVBIND, 10) > 0;
        var dtsdec = kv.DTSDEC === "1";
        var truehd = kv.TRUEHD === "1";
        base.mechanism = "decoder-inject (DTS + TrueHD/MLP)";
        base.hookInstalled = hook;
        base.registryBound = regbind;
        base.capabilityBound = cfgbind;
        base.gstcoolBound = gcbind;
        base.libavBound = libavbind;
        base.dtsdecPresent = dtsdec;
        base.truehdPresent = truehd;
        base.dtsPayloadStaged = kv.DTSLIBSTAGED === "1";
        base.truehdPayloadStaged = kv.THDLIBSTAGED === "1";
        var isobind = parseInt(kv.ISOBIND, 10) > 0;
        var tsdbind = parseInt(kv.TSDBIND, 10) > 0;
        base.isomp4Bound = isobind;
        base.mpegtsBound = tsdbind;
        base.matroskaBound = parseInt(kv.MKVBIND, 10) > 0;   // Dolby Vision profile 7 MKV
        base.p7DolbyVision = kv.P7DV === "1";
        // "<kind> <why it isn't in use>", from the boot script.
        base.p7Kind = (kv.P7_STATE || "").split(" ")[0];
        base.p7Why = (kv.P7_STATE || "").split(" ").slice(1).join(" ");
        base.p7OwnRequested = (kv.P7_FLAG || (base.p7Kind === "own" ? "on" : "off")) === "on";
        if (kv.DV_TV === "false") {
          base.p7Kind = "none";
          base.p7Why = "this TV has no Dolby Vision";
        }
        base.demuxPayloadStaged = kv.DMXSTAGED === "1";
        base.containersActive = hook && isobind && tsdbind;   // mp4/ts/m2ts DTS
        // `dtsdecPresent` (gst-inspect finds dtsdec) is the authoritative signal that the
        // live registry carries the DTS decoder: releases up to 2.113 copied it over LG's
        // instead of mounting it.
        base.dtsActive = hook && dtsdec;
        base.truehdActive = hook && libavbind && cfgbind && gcbind && truehd;
        base.active = base.dtsActive && base.truehdActive;
        // Boot race (observed on-device: app opened at 08:36:50, hook applied at
        // 08:37:31): right after power-on the hook is installed but has not run
        // yet, so "inactive" is transient, not "disabled". stock.fp is rewritten
        // on every hook run; mtime older than boot time (with 10s slack for the
        // clock settling during boot) means the run is still pending.
        var fpMtime = parseInt(kv.STOCKFP_MTIME, 10) || 0;
        var bootEpoch = (parseInt(kv.NOW_EPOCH, 10) || 0) - (parseInt(kv.UPTIME_S, 10) || 0);
        base.bootPending = hook && !base.active &&
          bootEpoch > 0 && fpMtime > 0 && fpMtime < (bootEpoch - 10);
        // "verified" now means THIS TV, not the mechanism: both codecs are proven
        // on a real C5 (decode + autoplug), but that only transfers to a TV whose
        // stock plugin fingerprints match the verified-sets table. Saying "yes"
        // on a forced/unverified TV would contradict the verdict beside it.
        base.passthroughRequested = kv.PT_FLAG === "1";
        base.passthroughOutput = kv.PT_OUT || "";
        base.soundOutputNow = kv.SOUND_OUT || "";
        base.passthroughSinkOk = kv.PT_SINK_OK === "1";
        // Try anyway is in effect only where the tested list does not already take the sink.
        base.passthroughSinkForced = kv.PT_SINK_TRY === "1" && !base.passthroughSinkOk;
        base.plainDtsForced = kv.PT_PLAIN_TRY === "1";
        base.passthroughToReceiver = base.passthroughRequested && w25PtReceiver(kv.PT_OUT);
        base.passthroughHdRequested = kv.HD_FLAG === "1";
        base.decodeDtsRequested = kv.DECODE_DTS === "1";
        base.rxNoDts = kv.RX_NO_DTS === "1";
        base.multichRequested = kv.MULTICH === "1";
        base.rxPlaysDtshd = kv.RX_PLAYS_DTSHD === "1";
        base.hdmiDtsRequested = kv.HDMI_DTS === "1";
        base.hdmiDtsListed = parseInt(kv.HDMI_DTS_LISTED, 10) > 0;
        // A TV that lists DTS from the factory keeps LG's own list. Unread counts as that.
        base.hdmiDtsAvailable = !!kv.EDID_STOCK && !/dts/i.test(kv.EDID_STOCK);
        base.multichToReceiver = base.multichRequested && (w25MultichOutput(kv.PT_OUT) || w25MultichShared(kv.PT_OUT));
        base.dvL5FullRequested = kv.DV_L5_FULL === "1";
        base.dvHdr10Requested = kv.DV_HDR10 === "1";
        base.dvFelRequested = kv.DV_FEL === "1";
        base.dvFelReady = kv.DV_FEL_LIVE === "1";
        base.dvFelAvailable = base.dtsActive && base.p7DolbyVision && kv.FEL_PAYLOAD === "1" && kv.FEL_DECODER === "1";
        base.hi10Requested = kv.HI10 === "1";
        base.hi10Ready = kv.HI10_LIVE === "1";
        base.hi10Refusal = !base.dtsActive ? "Turn on DTS first."
          : kv.HI10_PAYLOAD !== "1" ? "The app is incomplete. Install it again."
          : kv.HI10_FITS !== "1" ? "Doesn't work on this TV yet. It needs the video player of webOS 25." : "";
        base.truehdNativeRequested = kv.TRUEHD_NATIVE === "1";
        base.truehdAtmosRequested = kv.THD_ATMOS === "1";
        base.truehdAtmosAvailable = kv.THD_ATMOS_KNOWN === "1";
        base.truehdAtmosOutputOk = base.truehdAtmosRequested && w25ThdAtmosOutput(kv.PT_OUT);
        base.passthroughHdReady = base.passthroughRequested && w25HdOutput(kv.PT_OUT) && kv.HD_READY === "1";
        base.passthroughHdReason = w25HdReason(kv.HD_REASON, base.passthroughOutput);
        base.soundStuck = kv.HD_REASON === "sound-stuck";
        base.kmodKernel = p.KMOD_KERNEL || "";
        base.kmodRefusal = w25KmodReason(p.KMOD_REFUSAL, p.KMOD_KERNEL);
        base.kmodCanTry = p.KMOD_REFUSAL === "unverified";
        base.kmodCrashed = p.KMOD_REFUSAL === "crashed";
        base.kmodLoaded = p.KMOD_LOADED === "1";
        base.kmodLoader = p.KMOD_LOADER || "";
        base.appDtsRequested = kv.APPDTS_FLAG === "1";
        base.edidType = kv.EDIDTYPE || "";
        // The effect, not the intent: apps read this string, so it is what decides
        // whether they will offer DTS tracks.
        // Then there is nothing to turn on, and Off could not take it away.
        base.appDtsFactory = /dts/i.test(kv.EDID_STOCK || "");
        base.appDtsActive = (kv.EDIDTYPE || "").toLowerCase().indexOf("dts") !== -1;
        var last = /^(\d+) (\S+) (.*)$/.exec(kv.APPDTS_LAST || "");
        base.appDtsLast = last ? { at: +last[1], result: last[2], message: last[3] } : null;
        base.verified = c.verdict === "verified";
        respond(base);
      });
    }

    if (isCxPayloadProfile(profile) && p.C2_OWNED !== "1") {
      return rootExec(cxStatusProbe(profile === PROFILE_CX)).then(function (r) {
        var kv = parseKv(r.stdout);
        var hook = kv.HOOK === "1";
        var mounts = parseInt(kv.MOUNTS, 10);
        var rank = kv.RANK ? parseInt(kv.RANK, 10) : null;
        base.mechanism = "demuxer-override";
        base.hookInstalled = hook;
        base.overridesMounted = isFinite(mounts) && mounts > 0;
        base.mountCount = isFinite(mounts) ? mounts : 0;
        base.avdecDcaRank = (rank != null && isFinite(rank)) ? rank : null;
        base.payloadStaged = kv.LIBSTAGED === "1";
        base.passthroughRequested = kv.PT_FLAG === "1";
        base.passthroughDdRequested = kv.PT_DD === "1";
        base.passthroughOutput = kv.PT_OUT || "";
        base.passthroughToReceiver = base.passthroughRequested && c1PtReceiver(kv.PT_OUT, profile === PROFILE_CX);
        // On webOS 5 only a Realtek TV has it: where the probe found it usable, or once it is on (to turn it off).
        base.passthroughAvailable = profile === PROFILE_C1 || kv.MARS_OK === "1" || kv.MARS_ON === "1";
        base.active = hook && base.overridesMounted && rank === parseInt(CX_DCA_RANK, 10);
        base.verified = c.verdict === "verified";
        base.hd44Available = (profile === PROFILE_C1 && kv.HD44_KERNEL === HD44_C1_KERNEL)
          || (profile === PROFILE_CX && kv.HD44_KERNEL === HD44_CX_KERNEL);
        base.hd44Requested = kv.HD44_ENABLED === "1";
        base.hd44Output = kv.HD44_OUT || "";
        base.soundOutputNow = kv.SOUND_OUT || "";
        base.kmodLoaded = kv.HD44_KMOD === "1";
        base.hd44Last = kv.HD44_LAST || "";
        base.hd44HbrRequested = kv.HD44_HBR === "1";
        // A CX gets the switch only where the probe found the decoder usable, or once it is on (to turn it off).
        base.c1TrueHdAvailable = profile === PROFILE_C1 || (profile === PROFILE_CX && (kv.THD_CX_OK === "1" || kv.THD_FLAG === "1"));
        base.c1TrueHdRequested = kv.THD_FLAG === "1";
        base.c1TrueHdReady = kv.THD_REG === "1";
        base.dtsEac3Available = profile === PROFILE_CX && (kv.EAC3_OK === "1" || kv.EAC3_FLAG === "1");
        base.dtsEac3Requested = kv.EAC3_FLAG === "1";
        base.dtsEac3Ready = kv.EAC3_REG === "1";
        if (profile === PROFILE_C1) {
          base.dvFelRequested = kv.DV_FEL === "1";
          base.dvFelReady = kv.DV_FEL_LIVE === "1";
          base.dvFelRefusal = !hook ? "Turn on DTS first." : kv.FEL_NO || "";
          base.dvFelAvailable = !base.dvFelRefusal;
          base.hdmiDtsInput = parseInt(kv.HDMI_INPUT, 10) || 0;
          base.hdmiDtsRequested = base.hdmiDtsInput > 0;
          base.hdmiDtsReady = base.hdmiDtsRequested && kv.HDMI_SET === kv.HDMI_INPUT;
          base.hdmiDtsList = kv.HDMI_LIST || "";
          base.hdmiDtsRefusal = !hook ? "Turn on DTS first." : kv.HDMI_NO || "";
          base.hdmiHoldRequested = kv.HOLD === "1";
          base.hdmiHoldReady = base.hdmiHoldRequested && base.hdmiDtsReady && parseInt(kv.HOLD_MS, 10) > 0;
          base.hdmiHoldRefusal = !hook ? "Turn on DTS first." : kv.HOLD_NO || "";
        }
        base.httpsFastRequested = kv.HTTPS_FAST === "1";
        base.httpsFastReady = kv.HTTPS_LIVE === "1";
        base.httpsFastRefusal = !hook ? "Turn on DTS first." : kv.HTTPS_NO || "";
        base.hd44HbrReady = kv.HD44_HBR_SET === "1";
        base.hd44Ddp = kv.HD44_DDP === "1";
        base.hd44Match = kv.HD44_MATCH === "1";
        // Try anyway is in effect only where the analysed lists do not already take the libraries.
        base.hd44Forced = kv.HD44_TRY === "1" && !base.hd44Match;
        respond(base);
      });
    }

    if (profile === PROFILE_C2 || p.C2_OWNED === "1") {
      return rootExec(c2StatusProbe()).then(function (r) {
        var kv = parseKv(r.stdout);
        var hook = kv.HOOK === "exact";
        var owned = kv.OWNER === "1";
        var allBinds = kv.INSPECT === "1" && c2StatusBindsComplete(kv);
        // Before an install there is no baseline, so name what Enable would apply.
        var set = c2MatchSet(p.C2_LIBAV_SHA256, p.C2_ISOMP4_SHA256, p.C2_MATROSKA_SHA256, p.HARDWARE_ID) || {};
        base.c2Native = owned ? kv.NATIVE === "1" : !!set.native;
        base.c2Own = owned ? kv.OWN === "1" : !!set.own;
        base.tsBound = kv.TS === "owned";
        base.mechanism = base.c2Native
          ? "experimental demuxers for LG's own DTS decoder (" + (kv.TS === "owned" ? "MKV/MP4 + TS/M2TS)" : "MKV/MP4)")
          : base.c2Own
          ? "experimental DTS decoder and demuxers (" + (kv.TS === "owned" ? "MKV/MP4 + TS/M2TS)" : "MKV/MP4)")
          : kv.TS === "owned"
          ? "experimental legacy payload (C2/G2, MP4 + TS/M2TS)"
          : "experimental legacy payload (C2/G2, MP4 only)";
        base.hookInstalled = hook;
        base.ownerMarker = owned;
        base.containersActive = hook && allBinds;
        base.active = hook && kv.INIT === "exact" && owned && kv.BASELINE === "1" && kv.RECOVERY !== "1" && allBinds;
        base.recovery = kv.RECOVERY === "1";
        // The switches refresh the install, which only this verdict allows (c2Switch).
        var canRefresh = !!c && c.verdict === "forced";
        base.c1TrueHdAvailable = canRefresh && (kv.THD_OK === "1" || kv.THD_FLAG === "1");
        base.c1TrueHdRequested = kv.THD_FLAG === "1";
        base.c1TrueHdReady = kv.THD_REG === "1";
        base.multichAvailable = canRefresh && (kv.MC_OK === "1" || kv.MC_FLAG === "1");
        base.multichRequested = kv.MC_FLAG === "1";
        base.multichReady = kv.MC_REG === "1";
        base.multichToReceiver = base.multichReady && w25MultichOutput(kv.SOUND_OUT);
        base.dtsSendAvailable = canRefresh && (kv.DTS_OK === "1" || kv.DTS_FLAG === "1");
        base.dtsSendRequested = kv.DTS_FLAG === "1";
        base.dtsSendRunning = kv.DTS_RUN === "1";
        base.soundOutputNow = kv.SOUND_OUT || "";
        if (base.c2Own) {
          base.passthroughRequested = base.passthroughDdRequested = kv.DD === "1";
          base.passthroughOutput = kv.PT_OUT || "";
          base.passthroughToReceiver = base.passthroughRequested && c1PtReceiver(kv.PT_OUT, false);
        }
        base.ownershipRefusal = kv.INSPECT !== "1" ? (kv.REASON || "ambiguous C2 ownership") : "";
        base.verified = false;
        respond(base);
      });
    }

    // Unknown / unsupported profile: report, never claim active.
    base.mechanism = "none";
    base.active = false;
    base.verified = false;
    if (mkvEligible(profile, p)) {
      return rootExec(mkvStatusProbe()).then(function (r) {
        respond(addMkvFields(base, parseKv(r.stdout)));
      });
    }
    respond(base);
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
}
service.register("status", status);

/* enable: detect, branch to the matched mechanism, refuse on unknown. */
service.register("enable", function (message) {
  runMechanism(message, "enable");
});

/* finishUpdate: Enable, if an app update still waits for it. The app calls it when it opens, and
 * finishAfterInstall as soon as the new version is there. The later of two calls finds nothing left to do. */
var lastFinish = Promise.resolve();
service.register("finishUpdate", function (message) {
  lastFinish = lastFinish.then(function () {
    return new Promise(function (done) {
      function answer(res) { message.respond(res); done(); }
      status({ respond: function (s) {
        if (s.returnValue === false) answer(s);
        else if (!s.updateWaiting) answer({ returnValue: true, finished: false });
        else runMechanism({ respond: function (r) { answer(Object.assign(r, { finished: r.returnValue })); } }, "enable");
      } });
    });
  });
});

/* disable: detect, branch, refuse on unknown. */
service.register("disable", function (message) {
  runMechanism(message, "disable");
});

/* uninstall: detect, branch, refuse on unknown. */
service.register("uninstall", function (message) {
  runMechanism(message, "uninstall");
});

/* test: decode the test clips that are on the TV through the app-owned media registry.
 * The page gets the ones it wants first (getClip); one that isn't there counts neither way. */
var NO_CLIPS = "The test clips aren't on the TV yet.";
service.register("test", function (message) {
  detectProfile().then(function (d) {
    if (d.profile === PROFILE_C2) {
      return rootExec(c2SelfTest()).then(function (r) {
        var kv = parseKv(r.stdout);
        if (kv.REFUSED) {
          message.respond({ returnValue: false, profile: d.profile, supported: true,
            verdict: kv.REFUSED, errorText: "C2 self-test refused: " + (kv.REASON || "the app-owned C2 mechanism is not active") });
          return;
        }
        // Report every case the shell emitted. It runs ts/m2ts only when our TS
        // demuxer is bound, so an unbound TV yields just mp4 and the UI keeps
        // showing "-" for the containers it was never given.
        var results = {};
        var files = {mp4: "DTS-in-mp4.mp4", ts: "DTS-HD-MA-5.1.ts", m2ts: "DTS-HD-MA-5.1.m2ts", truehd: "TrueHD-5.1.mkv"};
        Object.keys(files).forEach(function (k) {
          if (!kv[k]) return;
          var parts = String(kv[k]).split(":");
          results[k] = { verdict: parts[0], bytes: parseInt(parts[1] || "0", 10) || 0, file: files[k] };
          if (parts[1] === "demux") results[k].demuxOnly = true;
        });
        var raw = kv.mp4 || "FAIL:0";
        var verdict = raw.split(":")[0];
        var bytes = parseInt(raw.split(":")[1] || "0", 10) || 0;
        if (!results.mp4) results.mp4 = { verdict: verdict, bytes: bytes, file: files.mp4 };
        var allPass = Object.keys(results).every(function (k) { return results[k].verdict === "PASS"; });
                message.respond({ returnValue: true, profile: d.profile, results: results, pass: allPass,
                  summary: verdict === "MISSING" ? NO_CLIPS : Object.keys(results).map(function (k) { return k + "=" + results[k].verdict; }).join(" ") });
      });
    }
    if (d.profile !== PROFILE_W25) {
      message.respond({
        returnValue: false, profile: d.profile, supported: false,
        errorText: "Self-test is only available on the webOS 25 profile (found '" + d.profile + "')."
      });
      return;
    }
    return rootExec(w25SelfTest()).then(function (r) {
      var kv = parseKv(r.stdout);
      var results = {};
      var allPass = true, anyRun = false;
      TEST_CASES.forEach(function (t) {
        var raw = kv[t.key] || "MISSING:0";
        var verdict = raw.split(":")[0];
        var bytes = parseInt((raw.split(":")[1] || "0"), 10) || 0;
        results[t.key] = { verdict: verdict, bytes: bytes, file: t.file };
        if (verdict === "PASS") anyRun = true; else if (verdict === "FAIL") { anyRun = true; allPass = false; }
      });
      message.respond({
        returnValue: true,
        profile: d.profile,
        dtsdecPresent: kv.DTSDEC === "1",
        truehdDecPresent: kv.TRUEHDDEC === "1",
        results: results,
        pass: anyRun && allPass,
        summary: anyRun ? (allPass ? "Every sample decoded — DTS and TrueHD are both working."
                                   : "Some samples failed to decode — patch not fully active.")
                        : NO_CLIPS
      });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* testfiles: return the on-device paths of the test clips so the UI can
 * play them by ear in an in-app <video>. Read-only, no privilege needed. */
service.register("testfiles", function (message) {
  var files = TEST_CASES.map(function (t) {
    return { key: t.key, file: t.file, path: PAYLOAD_TESTS + "/" + t.file };
  });
  message.respond({ returnValue: true, dir: PAYLOAD_TESTS, files: files });
});

/**
 * Shared enable/disable/uninstall dispatcher. Detects the profile fresh
 * (never trusts the caller), maps profile+action to a hardcoded command
 * builder, and refuses cleanly on an unknown/unsupported profile.
 *
 * The only caller-settable input is `enable {force: true}`. It is compared with
 * `=== true`, is honoured only when the read-only probe already reported
 * COMPAT_CANFORCE=1 (and the loader gate passed), and never reaches the shell --
 * it selects between two author-constant script texts inside w25Enable. So the
 * "no caller-controlled shell input" property in the header still holds exactly.
 */
function c2OwnerRoute(action, profile, compat) {
  if (action === "enable") return profile === PROFILE_C2 && compat && compat.verdict === "forced" ? "enable" : "refuse";
  return action === "disable" ? "disable" : "uninstall";
}

function runMechanism(message, action) {
  var forceRequested = (message.payload || {}).force === true;
  detectProfile().then(function (d) {
    var profile = d.profile;
    var compat = compatVerdict(profile, d.probes || {});
    var builder = null;

    if ((d.probes || {}).C2_OWNED === "1") {
      var c2Route = c2OwnerRoute(action, profile, compat);
      if (c2Route === "enable") {
        builder = function () { return c2Enable(false); };
      } else if (c2Route === "refuse") {
          message.respond({ returnValue: false, profile: profile, supported: true, verdict: compat && compat.verdict || "drift", canForce: false, errorText: "An app-owned C2 install exists; non-C2 Enable and drift/recovery refresh are refused." });
          return;
      } else {
        builder = c2Route === "disable" ? function () { return c2Disable(false); } : function () { return c2Disable(true); };
      }
    } else if (profile === PROFILE_W25) {
      if (action === "enable") {
        var forced = forceRequested && compat.canForce;
        builder = function () { return w25Enable(forced); };
      } else {
        builder = { disable: w25Disable, uninstall: w25Uninstall }[action];
      }
    } else if (isCxPayloadProfile(profile)) {
      var tryAnyway = forceRequested && compat.canForce;
      if (action === "enable" && compat.verdict === "unverified" && !tryAnyway) {
        message.respond({ returnValue: false, profile: profile, supported: true, verdict: compat.verdict, verdictReason: compat.verdictReason, canForce: compat.canForce, errorText: compat.verdictReason + " Choose Turn on and try it on the home screen." });
        return logActionResult(action, profile, "refused:unverified", compat.verdictReason);
      }
      builder = { enable: function () { return cxEnable(profile === PROFILE_C1, tryAnyway); },
        disable: cxDisable, uninstall: cxUninstall }[action];
    } else if (profile === PROFILE_C2) {
      if (action === "enable") {
        var alreadyOwned = false;
        if (!alreadyOwned && !(forceRequested && compat.canForce)) {
          message.respond({ returnValue: false, profile: profile, supported: true, verdict: compat.verdict, verdictReason: compat.verdictReason, canForce: compat.canForce, errorText: "First C2/G2 enable is experimental and requires literal {force:true} after the exact compatibility gate passes." });
          return;
          logActionResult(action, profile, "pre-refused:" + (compat && compat.verdict || "unknown"), compat && compat.verdictReason);
        }
        if (compat.verdict === "drift" || compat.verdict === "refused") {
          message.respond({ returnValue: false, profile: profile, supported: true, verdict: compat.verdict, verdictReason: compat.verdictReason, canForce: false, errorText: "Refusing C2/G2 enable: " + compat.verdictReason });
          return;
          logActionResult(action, profile, "pre-refused:" + (compat && compat.verdict || "unknown"), compat && compat.verdictReason);
        }
        builder = function () { return c2Enable(!alreadyOwned && forceRequested); };
      } else {
        builder = action === "disable" ? function () { return c2Disable(false); } : function () { return c2Disable(true); };
      }
    }

    // Remove is all these TVs have to undo: the MKV reader switch.
    var mkvRemove = !builder && action === "uninstall" && mkvEligible(profile, d.probes || {});
    if (mkvRemove) builder = function () { return mkvSteps(false); };

    if (!builder) {
      message.respond({
        returnValue: false,
        profile: profile,
        supported: false,
        errorText: "Refusing to " + action + " on unsupported profile '" + profile +
          "'. This TV does not match a verified DTS-restore mechanism (see MULTI-MODEL.md). " +
          "Applying a mismatched mechanism could break MKV/MP4 playback."
      });
      return;
    }

    // A TV that gets the app's own reader drops what the MKV switch left before an update.
    var cleanup = mkvEligible(profile, d.probes || {}) ? "" : mkvCleanup() + "\n";
    if (action === "uninstall") cleanup += wifiCleanup() + "\n";
    return rootExec(cleanup + builder()).then(function (r) {
      var kv = parseKv(r.stdout);
      if (kv.ERROR) {
        message.respond({ returnValue: false, profile: profile, action: action, errorText: kv.ERROR });
        return;
      }
      // The webOS 25 builders print REFUSED=<verdict> + REASON=<text> instead of
      // OK when the compatibility gate stood them down. Nothing was bound in that
      // case, so report it as a failed call with the gate's own reason rather
      // than a success whose stdout happens to say otherwise.
      if (kv.REFUSED) {
        var why = kv.REASON || (compat ? compat.verdictReason : "the mechanism refused to apply on this TV");
        var refusal = {
          returnValue: false,
          profile: profile,
          supported: true,
          action: action,
          verdict: kv.REFUSED,
          verdictReason: why,
          canForce: kv.CANFORCE === "1",
          errorText: "Refusing to " + action + " on this TV: " + why,
          stdout: r.stdout,
          stderr: r.stderr
        };
        // Nothing was applied, but on a TV that WAS enabled the refusal also
        // reverted it (binds detached before the preflight, registry rebuilt), and
        // saying "nothing changed" there would be false.
        if (kv.STOOD_DOWN !== undefined || kv.RESTORED === "1") {
          refusal.stoodDown = kv.STOOD_DOWN === "1" && kv.RESTORED !== "1";
          // The gate's reasons are sentence fragments without trailing punctuation.
          if (!/[.!?]$/.test(refusal.errorText)) refusal.errorText += ".";
          refusal.errorText += kv.RESTORED === "1"
            ? " The version you had before is on again."
            : refusal.stoodDown
            ? " This TV was previously enabled, so the overrides have been reverted to stock."
            : " Nothing of ours was applied on this TV, and nothing was changed.";
        }
        message.respond(refusal);
        logActionResult(action, profile, "refused:" + kv.REFUSED, r.stdout + (r.stderr ? "\n" + r.stderr : ""));
        return;
      }
      var res = {
        returnValue: true,
        profile: profile,
        action: action,
        stdout: r.stdout,
        stderr: r.stderr
      };
      // Anything that did not actually happen has to show up here. None of these
      // is fatal on its own -- the call did run -- but reporting a clean result
      // when the revert is incomplete is the exact silence this change removes.
      // The apply reports whether the optional TS demuxer bound. Surface it on the
      // response so the UI knows immediately instead of waiting for the next status,
      // and so the value is consumed rather than only appearing in the raw log.
      if (kv.TS_BOUND !== undefined) {
        res.tsBound = kv.TS_BOUND === "1";
        if (!res.tsBound && kv.TS_SKIP) res.tsSkipReason = kv.TS_SKIP;
      }
      var warnings = [];
      if (kv.WARN_UNMOUNT) {
        res.unmountWarning = kv.WARN_UNMOUNT;
        warnings.push("Some overrides could not be detached and are still active: " +
          kv.WARN_UNMOUNT + ". Reboot the TV to clear them.");
      }
      if (kv.WARN_PT_STOP) {
        warnings.push("Passthrough did not stop cleanly (" + kv.WARN_PT_STOP +
          "). If TV sounds stay silent over eARC, reboot the TV.");
      }
      if (kv.WARN_KMOD) warnings.push(kv.WARN_KMOD);
      if (kv.WARN_EDID) {
        res.edidType = kv.WARN_EDID;
        warnings.push("The TV's settings service did not answer, so \"Show DTS tracks in apps\" is " +
          "still on (audio format " + kv.WARN_EDID + "). Restart the TV; if apps still list DTS, " +
          "press Turn on, turn the switch off, then Remove from TV.");
      }
      if (kv.REG_REVERTED !== undefined) {
        res.registryReverted = kv.REG_REVERTED === "1";
        if (!res.registryReverted) {
          warnings.push("LG's plugin registry could NOT be rebuilt, so our decoder may still be " +
            "registered and DTS may keep decoding until it is. Try again, or reboot the TV.");
        }
      }
      if (kv.UNINSTALL_DEFERRED === "1") {
        res.uninstallDeferred = true;
        warnings.push("The staged files were kept on purpose: deleting them while the live " +
          "registry still references them would break audio in other apps. Run Uninstall again.");
      }
      if (warnings.length) res.warning = warnings.join(" ");
      if (compat) {
        res.forced = (action === "enable") ? (forceRequested && compat.canForce) : false;
        res.verdict = kv.VERDICT || compat.verdict;
        res.verifiedLabel = kv.LABEL || compat.verifiedLabel;
      }
      message.respond(res);
      logActionResult(action, profile, warnings.length ? "ok-with-warnings" : "ok",
        r.stdout + (r.stderr ? "\n" + r.stderr : ""));
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
    logActionResult(action, "unknown", "error", e.errorText || e.message || String(e));
  });
}
