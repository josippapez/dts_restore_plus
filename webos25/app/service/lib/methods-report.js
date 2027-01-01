/* Luna methods for the route log and the Report screen, and the shell they run. Split
 * out of service.js; the code is moved as it was. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var CX_DIRS_NOW = require("./cx-constants").CX_DIRS_NOW;
var HD44_DIR = require("./constants").HD44_DIR;
var PROFILE_C1 = require("./constants").PROFILE_C1;
var PROFILE_W25 = require("./constants").PROFILE_W25;
var SERVICE_DIR = require("./constants").SERVICE_DIR;
var APP_LOG = require("./logging").APP_LOG;
var parseKv = require("./parse-kv").parseKv;
var rootExec = require("./root-exec").rootExec;
var service = require("./runtime").service;
var W25_PT_RUN = require("./w25-optin").W25_PT_RUN;
var w25RouteLogSteps = require("./w25-optin").w25RouteLogSteps;

/* getMakeupGain: read both gain.conf files back so the UI can reflect the
 * current gain, DRC preset and center boost. Missing/empty/unparseable ->
 * the contract defaults (drc=off, boost/cut=100, center=0), mirroring the
 * decoders' own fault-tolerant parsing; never fails on a bad/missing file.
 * The preset is derived from (drc, drc_boost, drc_cut) via presetFromConfig
 * since the config contract has no separate "preset" key. */
service.register("routeLog", function (message) {
  rootExec(w25RouteLogSteps()).then(function (r) {
    message.respond({ returnValue: true, log: r.stdout || "" });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* The Report screen: what status does not carry. Read-only. The newest lines come from
 * the first log that has any: the receiver route log, the webOS 6 DTS-HD log while that
 * or DTS from HDMI devices is on, then this app's own log. */
function reportSteps(profile) {
  var logs = profile === PROFILE_W25 ? '"' + W25_PT_RUN + '/lgroute.log" "' + APP_LOG + '"'
    : profile === PROFILE_C1 ? '$({ [ -f "' + HD44_DIR + '/enabled" ] || [ -f "' + HD44_DIR + '/hdmi-dts" ]; } && echo "$HD44_LOG") "' + APP_LOG + '"'
    : '"' + APP_LOG + '"';
  return [
    CX_DIRS_NOW,
    'echo "KERNEL=$(uname -r)"',
    'for f in ' + logs + '; do [ -s "$f" ] || continue; tail -n 4 "$f" | cut -c1-160 | sed "s/^/LOG=/"; break; done',
    'exit 0'
  ].join("\n");
}

/* report: {profile} only picks which log to read; it never reaches the shell. */
service.register("report", function (message) {
  var profile = message.payload && message.payload.profile;
  var version = JSON.parse(require("fs").readFileSync(SERVICE_DIR + "/package.json", "utf8")).version;
  rootExec(reportSteps(profile)).then(function (r) {
    var lines = (r.stdout || "").split("\n");
    message.respond({
      returnValue: true,
      kernel: parseKv(r.stdout).KERNEL || "",
      appVersion: version,
      log: lines.filter(function (l) { return l.indexOf("LOG=") === 0; })
        .map(function (l) { return l.slice(4); }).join("\n")
    });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

/* The full report on a phone: report-tv.sh runs here as root, under the app's own summary,
 * and report-server.js serves the result on the local network for 10 minutes behind a
 * random token. Nothing is sent anywhere: the phone fetches it. A new report stops the old
 * server first. token is hex, headerB64 is base64, and the paths are checked by the caller,
 * so nothing in this script comes from the page as shell text. */
var REPORT_PORT = 8799;
var REPORT_MINUTES = 10;
var REPORT_DIR = "/tmp/dts25-share";
function shareReportSteps(token, headerB64, node, server) {
  var D = REPORT_DIR;
  return [
    APPBASE_PRELUDE,
    'OLD=$(cat "' + D + '/server.pid" 2>/dev/null)',
    '[ -n "$OLD" ] && grep -q report-server "/proc/$OLD/cmdline" 2>/dev/null && kill "$OLD" 2>/dev/null',
    'rm -rf "' + D + '"; mkdir -m 700 "' + D + '" || { echo "ERR=Could not make a folder in /tmp"; exit 0; }',
    '{ echo "' + headerB64 + '" | base64 -d',
    '  printf "\\n\\n==== report-tv.sh ====\\n"',
    '  sh "$APPBASE/payload/report/report-tv.sh" </dev/null 2>&1',
    '} > "' + D + '/report.txt"',
    'IP=$(ip route get 1.1.1.1 2>/dev/null | sed -n "s/.* src \\([0-9.]*\\).*/\\1/p")',
    '[ -n "$IP" ] || IP=$(ip -4 -o addr show 2>/dev/null | awk \'$2 != "lo" { sub("/.*", "", $4); print $4; exit }\')',
    '[ -n "$IP" ] || { echo "ERR=This TV has no network address"; exit 0; }',
    'S=; command -v setsid >/dev/null 2>&1 && S=setsid',
    '$S "' + node + '" "' + server + '" "' + D + '" ' + token + ' ' + REPORT_PORT + ' ' + REPORT_MINUTES * 60000 +
      ' </dev/null >"' + D + '/server.log" 2>&1 &',
    'n=0; while [ ! -s "' + D + '/server.pid" ] && [ $n -lt 50 ]; do sleep 0.1 2>/dev/null || sleep 1; n=$((n + 1)); done',
    'if [ -s "' + D + '/server.pid" ]; then echo "URL=http://$IP:' + REPORT_PORT + '/' + token + '";',
    'else echo "ERR=The report server did not start: $(head -c 200 "' + D + '/server.log" | tr "\\n" " ")"; fi',
    'exit 0'
  ].join("\n");
}

/* shareReport: {header} is the Report screen as text. It reaches the shell only as base64. */
service.register("shareReport", function (message) {
  var header = message.payload && typeof message.payload.header === "string" ? message.payload.header.slice(0, 4000) : "";
  var safe = /^\/[\w\/.+-]+$/;
  var node = process.execPath, server = SERVICE_DIR + "/report-server.js";
  if (!safe.test(node) || !safe.test(server)) {
    message.respond({ returnValue: false, errorText: "Unexpected install path: " + node + " " + server });
    return;
  }
  var token = require("crypto").randomBytes(16).toString("hex");
  rootExec(shareReportSteps(token, Buffer.from(header, "utf8").toString("base64"), node, server)).then(function (r) {
    var kv = parseKv(r.stdout);
    if (kv.URL) message.respond({ returnValue: true, url: kv.URL, minutes: REPORT_MINUTES });
    else message.respond({ returnValue: false, errorText: kv.ERR || "The report server did not start" });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});
