/* Luna method for the Live view, and the shell that starts and stops its server. */
"use strict";

var SERVICE_DIR = require("./constants").SERVICE_DIR;
var parseKv = require("./parse-kv").parseKv;
var rootExec = require("./root-exec").rootExec;
var service = require("./runtime").service;

var LIVE_PORT = 8798;           // the full report's page has 8799
var LIVE_DIR = "/tmp/dts25-live";

/* Ends a server that runs, and its link. Turn off and Remove from TV put it before their own steps. */
function liveStopSteps() {
  return [
    '(',
    'P=$(cat "' + LIVE_DIR + '/server.pid" 2>/dev/null)',
    'if [ -n "$P" ] && grep -q live-server "/proc/$P/cmdline" 2>/dev/null; then kill "$P" 2>/dev/null; n=0',
    '  while [ -d "/proc/$P" ] && [ $n -lt 20 ]; do sleep 0.1 2>/dev/null || sleep 1; n=$((n + 1)); done; fi',
    'rm -rf "' + LIVE_DIR + '"',
    ')'
  ].join("\n");
}

/* A phone that has the page open keeps it: a new server takes over the old one's token as long as
 * its folder is there, which is until the TV restarts, DTS is turned off or the app is removed.
 * token is hex and the paths are checked by the caller, so nothing here comes from the page. */
function shareLiveSteps(token, node, server) {
  var D = LIVE_DIR;
  return [
    'T=; [ -O "' + D + '" ] && [ ! -L "' + D + '" ] && T=$(head -c 32 "' + D + '/token" 2>/dev/null)',
    'case $T in *[!0-9a-f]*) T= ;; esac; [ ${#T} -eq 32 ] || T=' + token,
    liveStopSteps(),
    'mkdir -m 700 "' + D + '" || { echo "ERR=Could not make a folder in /tmp"; exit 0; }',
    'echo "$T" > "' + D + '/token"',
    // For the copied text: model, webOS and firmware, no serial number.
    'V=$(sed -n \'s/.*"version"[^"]*"\\([^"]*\\)".*/\\1/p\' "$APPBASE/appinfo.json" 2>/dev/null | head -n1)',
    'echo "$(nyx-cmd DeviceInfo query product_id 2>/dev/null | head -n1), webOS $(nyx-cmd OSInfo query webos_release 2>/dev/null | head -n1),' +
      ' firmware $(nyx-cmd OSInfo query webos_manufacturing_version 2>/dev/null | head -n1), app $V" > "' + D + '/tv"',
    'IP=$(ip route get 1.1.1.1 2>/dev/null | sed -n "s/.* src \\([0-9.]*\\).*/\\1/p")',
    '[ -n "$IP" ] || IP=$(ip -4 -o addr show 2>/dev/null | awk \'$2 != "lo" { sub("/.*", "", $4); print $4; exit }\')',
    '[ -n "$IP" ] || { echo "ERR=This TV has no network address"; exit 0; }',
    'S=; command -v setsid >/dev/null 2>&1 && S=setsid',
    // The film comes first: the server and what it starts give way to it.
    'N=; command -v nice >/dev/null 2>&1 && N="nice -n 10"',
    '$S $N "' + node + '" "' + server + '" "' + D + '" ' + LIVE_PORT + ' </dev/null >"' + D + '/server.log" 2>&1 &',
    'n=0; while [ ! -s "' + D + '/server.pid" ] && [ $n -lt 50 ]; do sleep 0.1 2>/dev/null || sleep 1; n=$((n + 1)); done',
    'if [ -s "' + D + '/server.pid" ]; then echo "URL=http://$IP:' + LIVE_PORT + '/$T";',
    'else echo "ERR=The live view did not start: $(head -c 200 "' + D + '/server.log" | tr "\\n" " ")"; fi',
    'exit 0'
  ].join("\n");
}

service.register("shareLive", function (message) {
  var safe = /^\/[\w\/.+-]+$/;
  var node = process.execPath, server = SERVICE_DIR + "/live-server.js";
  if (!safe.test(node) || !safe.test(server)) {
    message.respond({ returnValue: false, errorText: "Unexpected install path: " + node + " " + server });
    return;
  }
  var token = require("crypto").randomBytes(16).toString("hex");
  rootExec(shareLiveSteps(token, node, server)).then(function (r) {
    var kv = parseKv(r.stdout);
    if (kv.URL) message.respond({ returnValue: true, url: kv.URL });
    else message.respond({ returnValue: false, errorText: kv.ERR || "The live view did not start" });
  }).catch(function (e) {
    message.respond({ returnValue: false, errorText: e.errorText || e.message || String(e) });
  });
});

module.exports = {
  liveStopSteps: liveStopSteps
};
