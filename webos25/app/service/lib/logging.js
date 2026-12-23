/* The service's own diagnostic log (what status and each action saw). Split out of
 * service.js; the code is moved as it was. */
"use strict";

var c2Q = require("./c2-shell").c2Q;
var NEW_HOME = require("./constants").NEW_HOME;
var OLD_HOME = require("./constants").OLD_HOME;
var PROFILE_C2 = require("./constants").PROFILE_C2;
var rootExec = require("./root-exec").rootExec;

/* =======================================================================
 * Luna methods
 * ===================================================================== */

/* detect: run the read-only probe, return profile + compatibility verdict + raw
 * probes. `supported` keeps its old meaning ("a mechanism exists for this
 * profile"); `verdict` is the new, separate answer to "may we apply it HERE?". */
/* Persistent diagnostic log.
 *
 * The CLI logs to /tmp/dts25.log, but /tmp is cleared on these TVs, so an owner
 * asked for "the log" after a refusal finds nothing -- which is exactly what
 * happened on issue #1. Keep the app's log in the app's folder so it survives a restart
 * and goes away with the app, and cap it so it cannot grow without bound.
 *
 * DETECT_PROBE itself stays strictly read-only (README documents that it mounts,
 * copies and writes nothing). This writes from the service AFTER the probe has
 * returned, so that contract is unchanged.
 *
 * Consecutive identical entries are collapsed: status is re-rendered on focus and
 * after every action, and an unchanged verdict logged 40 times buries the one line
 * that matters. */
var APP_LOG = NEW_HOME + "/log/dtsenabler.log";
// Where releases up to 2.113 kept it.
var OLD_LOG = OLD_HOME + "/dtsenabler/dtsenabler.log";
var APP_LOG_MAX_LINES = 400;
var lastLogSignature = null;

function logDiagnostic(tag, res, kv) {
  var fields = [
    "profile=" + (res.profile || "unknown"),
    "verdict=" + (res.verdict || "n/a"),
    "canForce=" + (res.canForce === true ? "1" : "0"),
    "reason=" + (res.verdictReason || "n/a"),
    "PRODUCT_ID=" + (kv.PRODUCT_ID || "unknown"),
    "HARDWARE_ID=" + (kv.HARDWARE_ID || "unknown"),
    "FIRMWARE=" + (kv.WEBOS_MANUFACTURING_VERSION || "unknown"),
    "WEBOS_RELEASE=" + (kv.WEBOS_RELEASE || "unknown"),
    "GST_VERSION=" + (kv.GST_VERSION || "unknown"),
    "LOADER=" + (kv.LOADER || "unknown"),
    "FLOAT_ABI=" + (kv.FLOAT_ABI || "unknown"),
    "C2_GATE_FAIL=" + (kv.C2_GATE_FAIL || ""),
    "libgstlibav=" + (kv.C2_LIBAV_SHA256 || ""),
    "libgstisomp4=" + (kv.C2_ISOMP4_SHA256 || ""),
    "libgstmatroska=" + (kv.C2_MATROSKA_SHA256 || ""),
    // The inputs that actually drive a `refused` verdict. Without these an empty
    // hash is unattributable: a missing sha256sum, an unreadable target, and a
    // stale bind over the target all look identical (issue #1 hit exactly this).
    "C2_HASH_TOOL=" + (kv.C2_HASH_TOOL || ""),
    "gstcool_sha256=" + (kv.C2_GSTCOOL_SHA256 || "")
  ];
  // The C2 installer's mount inspection reads any other profile's binds as foreign,
  // which a webOS 25 owner took for the fault (#55). Log it where a C2 install applies.
  if (res.profile !== PROFILE_C2 && kv.C2_OWNED !== "1") return logEvent(tag, fields, true);
  fields.push(
    "C2_OWNED=" + (kv.C2_OWNED || ""),
    "C2_FOREIGN=" + (kv.C2_FOREIGN || ""),
    "C2_INSPECT_OK=" + (kv.C2_INSPECT_OK || ""),
    "C2_RECOVERY_PRESENT=" + (kv.C2_RECOVERY_PRESENT || ""),
    // The reason names WHICH target failed and how; the debug line carries the raw
    // records it matched. Both already existed in the shell and were never surfaced.
    "inspectReason=" + (kv.C2_INSPECT_REASON || ""),
    "mountDebug=" + (kv.C2_MOUNT_DEBUG || ""),
    "mounts=libav:" + (kv.C2_MOUNT_LIBAV || "?") +
      " iso:" + (kv.C2_MOUNT_ISO || "?") +
      " mkv:" + (kv.C2_MOUNT_MKV || "?") +
      " iso18:" + (kv.C2_MOUNT_ISO18 || "?") +
      " ts:" + (kv.C2_MOUNT_TS || "?") +
      " config:" + (kv.C2_MOUNT_CONFIG || "?") +
      " registry:" + (kv.C2_MOUNT_REGISTRY || "?")
  );
  return logEvent(tag, fields, true);
}

/* Append one entry. dedupe=true collapses an unchanged repeat (status re-renders
 * constantly); actions never dedupe, because each attempt is its own event and two
 * identical failures in a row are exactly what you need to see. */
function logEvent(tag, fields, dedupe) {
  var signature = tag + "|" + fields.join("|");
  if (dedupe) {
    if (signature === lastLogSignature) return Promise.resolve(null);
    lastLogSignature = signature;
  }
  var body = fields.map(function (f) { return "  " + f; }).join("\n");
  var dir = APP_LOG.replace(/\/[^/]*$/, "");
  var cmd = "d=\"" + dir + "\"; f=\"" + APP_LOG + "\"; " +
    "mkdir -p \"$d\" 2>/dev/null; " +
    "[ -f \"$f\" ] || [ ! -f " + OLD_LOG + " ] || { mv " + OLD_LOG + " \"$f\" && rmdir " + OLD_LOG.replace(/\/[^/]*$/, "") + "; } 2>/dev/null; " +
    "printf '%s [%s]\\n%s\\n' \"$(date 2>/dev/null)\" " + c2Q(tag) + " " + c2Q(body) +
    " >> \"$f\" 2>/dev/null; " +
    "n=$(wc -l < \"$f\" 2>/dev/null || echo 0); " +
    "if [ \"$n\" -gt " + APP_LOG_MAX_LINES + " ]; then " +
    "tail -n " + APP_LOG_MAX_LINES + " \"$f\" > \"$f.tmp\" 2>/dev/null && " +
    "mv -f \"$f.tmp\" \"$f\" 2>/dev/null; fi; exit 0";
  // Logging must never turn a working detect into an error.
  return rootExec(cmd).catch(function () { return null; });
}

/* Log the outcome of enable/disable/uninstall.
 *
 * The refusal response carries the gate's own REFUSED=/REASON= lines, but the app
 * shows them in a toast that auto-hides after ~5s, so a user hits "it fails" with
 * nothing readable and nothing to attach. Keep the raw output: it is the only place
 * the apply-time reason exists. */
function logActionResult(action, profile, outcome, raw) {
  var fields = ["action=" + action, "profile=" + (profile || "unknown"), "outcome=" + outcome];
  var text = String(raw == null ? "" : raw).replace(/\s+$/, "");
  if (text) {
    if (text.length > 2000) text = text.slice(0, 2000) + " ...[truncated]";
    fields.push("output:");
    text.split("\n").forEach(function (l) { fields.push("  | " + l); });
  }
  return logEvent("action", fields, false);
}

module.exports = {
  APP_LOG: APP_LOG,
  logDiagnostic: logDiagnostic,
  logActionResult: logActionResult
};
