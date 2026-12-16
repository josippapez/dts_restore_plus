/* Luna methods for make-up gain and the A/B preview. Split out of service.js; the code
 * is moved as it was. */
"use strict";

var AB_PREFIX = require("./ab-preview").AB_PREFIX;
var AB_SAMPLE = require("./ab-preview").AB_SAMPLE;
var abVariant = require("./ab-preview").abVariant;
var w25AbCleanupScript = require("./ab-preview").w25AbCleanupScript;
var w25AbScript = require("./ab-preview").w25AbScript;
var PROFILE_W25 = require("./constants").PROFILE_W25;
var detectProfile = require("./detect").detectProfile;
var PRESET_ORDER = require("./makeup-gain").PRESET_ORDER;
var clampCenterDb = require("./makeup-gain").clampCenterDb;
var clampGainDb = require("./makeup-gain").clampGainDb;
var normalizePreset = require("./makeup-gain").normalizePreset;
var parseSavedConfig = require("./makeup-gain").parseSavedConfig;
var w25GetGainScript = require("./makeup-gain").w25GetGainScript;
var w25SetGainScript = require("./makeup-gain").w25SetGainScript;
var parseKv = require("./parse-kv").parseKv;
var rootExec = require("./root-exec").rootExec;
var service = require("./runtime").service;

service.register("setMakeupGain", function (message) {
  var p = message.payload || {};
  var dts = clampGainDb(p.dts);
  var thd = clampGainDb(p.truehd);
  if (dts === null || thd === null) {
    message.respond({
      returnValue: false,
      errorText: "Gain must be a finite number in [-20, 20] dB (got dts=" + p.dts + ", truehd=" + p.truehd + ")."
    });
    return;
  }
  var presetDts = (p.presetDts === undefined) ? "off" : normalizePreset(p.presetDts);
  var presetThd = (p.presetThd === undefined) ? "off" : normalizePreset(p.presetThd);
  if (presetDts === null || presetThd === null) {
    message.respond({
      returnValue: false,
      errorText: "DRC preset must be one of " + PRESET_ORDER.join("/") + " (got presetDts=" + p.presetDts + ", presetThd=" + p.presetThd + ")."
    });
    return;
  }
  var centerDts = (p.centerDts === undefined) ? 0 : clampCenterDb(p.centerDts);
  var centerThd = (p.centerThd === undefined) ? 0 : clampCenterDb(p.centerThd);
  if (centerDts === null || centerThd === null) {
    message.respond({
      returnValue: false,
      errorText: "Center boost must be a finite number in [-10, 10] dB (got centerDts=" + p.centerDts + ", centerThd=" + p.centerThd + ")."
    });
    return;
  }
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({
        returnValue: false, profile: d.profile,
        errorText: "Make-up gain is only available on the webOS 25 profile (found '" + d.profile + "')."
      });
      return;
    }
    return rootExec(w25SetGainScript(dts, presetDts, centerDts, thd, presetThd, centerThd)).then(function (r) {
      if ((r.stdout || "").indexOf("OK") === -1) {
        message.respond({ returnValue: false, errorText: "Failed to write gain config: " + (r.stdout || r.stderr || "unknown error") });
        return;
      }
      message.respond({
        returnValue: true,
        dts: dts, truehd: thd,
        presetDts: presetDts, presetThd: presetThd,
        centerDts: centerDts, centerThd: centerThd
      });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

service.register("getMakeupGain", function (message) {
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({
        returnValue: true, profile: d.profile,
        dts: 0, truehd: 0, presetDts: "off", presetThd: "off", centerDts: 0, centerThd: 0
      });
      return;
    }
    return rootExec(w25GetGainScript()).then(function (r) {
      var saved = parseSavedConfig(parseKv(r.stdout));
      message.respond({
        returnValue: true,
        profile: d.profile,
        dts: saved.dts.gain,
        truehd: saved.truehd.gain,
        presetDts: saved.dts.preset,
        presetThd: saved.truehd.preset,
        centerDts: saved.dts.center,
        centerThd: saved.truehd.center
      });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* abPreview: render the bundled DTS sample twice -- A with the DRC/gain
 * path fully inert, B with the user's SAVED settings -- measure both, and
 * return the paths the UI can play plus the measured dB delta. Takes no
 * parameters: B is read from the on-disk config, never from the caller,
 * so this method cannot be used to push arbitrary values at the decoder.
 * webOS 25 only (the only profile with a DRC-aware dtsdec). */
service.register("abPreview", function (message) {
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({
        returnValue: false, profile: d.profile,
        errorText: "A/B compare is only available on the webOS 25 profile (found '" + d.profile + "')."
      });
      return;
    }
    return rootExec(w25GetGainScript()).then(function (g) {
      var saved = parseSavedConfig(parseKv(g.stdout)).dts;
      // Fresh basenames per render: the UI can then point the player at a
      // distinct URL without a query string (which the platform pipeline
      // would treat as part of the filename -- see AB_PREFIX above).
      var stamp = Date.now().toString(36);
      var nameA = AB_PREFIX + "a_" + stamp + ".wav";
      var nameB = AB_PREFIX + "b_" + stamp + ".wav";
      return rootExec(w25AbScript(saved, nameA, nameB)).then(function (r) {
        var kv = parseKv(r.stdout);
        if (kv.ERR === "sample-missing") {
          message.respond({
            returnValue: false,
            errorText: "Bundled DTS sample " + AB_SAMPLE + " not found in " + (kv.DIR || "the app's payload") + "."
          });
          return;
        }
        if (kv.ERR === "render-dir-readonly") {
          message.respond({
            returnValue: false,
            errorText: "Cannot write the rendered clips to " + (kv.DIR || "the app directory") +
              " (read-only install). A/B compare needs a writable app directory."
          });
          return;
        }
        if (kv.ERR) {
          message.respond({ returnValue: false, errorText: "A/B render failed: " + kv.ERR });
          return;
        }

        var a = abVariant(kv, "A", nameA, "A - DRC off, 0 dB gain, 0 dB dialogue");
        var b = abVariant(kv, "B", nameB, "B - your saved settings");
        var measured = a.meanDb !== null && b.meanDb !== null;
        var confUnchanged =
          kv.DTS_CONF_BEFORE === kv.DTS_CONF_AFTER && kv.THD_CONF_BEFORE === kv.THD_CONF_AFTER;
        var hashUsable = kv.DTS_CONF_BEFORE !== "nohash" && kv.THD_CONF_BEFORE !== "nohash";

        function delta(x, y) { return (x === null || y === null) ? null : Math.round((y - x) * 10) / 10; }

        message.respond({
          returnValue: true,
          profile: d.profile,
          codec: "DTS",
          sample: AB_SAMPLE,
          saved: saved,
          a: a,
          b: b,
          measured: measured,
          measureNote: measured ? null
            : (kv.LEVEL === "1"
                ? "level ran but reported no usable values"
                : "GStreamer's `level` element is not registered on this TV, so no dB numbers could be taken"),
          deltaMeanDb: delta(a.meanDb, b.meanDb),
          deltaPeakDb: delta(a.peakDb, b.peakDb),
          // Proof, not a claim: hashes of both gain.conf files taken before the
          // first render and after the last one. The A/B only ever passes dtsdec
          // properties, so these must match.
          configUnchanged: hashUsable && confUnchanged,
          configProof: hashUsable
            ? ("dts " + kv.DTS_CONF_BEFORE + " -> " + kv.DTS_CONF_AFTER +
               ", truehd " + kv.THD_CONF_BEFORE + " -> " + kv.THD_CONF_AFTER)
            : "no md5sum on this TV, could not fingerprint gain.conf"
        });
      });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* abCleanup: remove the rendered A/B wavs. Called by the UI when the app
 * goes away; abPreview also clears stale renders before it starts, so a
 * missed cleanup can never leave more than one pair behind. */
service.register("abCleanup", function (message) {
  detectProfile().then(function (d) {
    if (d.profile !== PROFILE_W25) {
      message.respond({ returnValue: true, profile: d.profile, removed: false });
      return;
    }
    return rootExec(w25AbCleanupScript()).then(function (r) {
      message.respond({ returnValue: true, profile: d.profile, removed: (r.stdout || "").indexOf("OK") !== -1 });
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});
