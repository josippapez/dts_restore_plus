/* Kernel 4.4 (webOS 6) DTS-HD opt-in steps. Split out of service.js; the code is moved
 * as it was. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var HD44_C1_KERNEL = require("./constants").HD44_C1_KERNEL;
var HD44_CX_KERNEL = require("./constants").HD44_CX_KERNEL;
var HD44_DIR = require("./constants").HD44_DIR;
var HD44_FILES = require("./constants").HD44_FILES;
var HD44_INIT_SCRIPT = require("./constants").HD44_INIT_SCRIPT;
var HD44_TRY_FLAG = require("./constants").HD44_TRY_FLAG;
var PAYLOAD_44 = require("./constants").PAYLOAD_44;
var CX_HOOK = require("./cx-constants").CX_HOOK;
var CX_INIT_SCRIPT = require("./cx-constants").CX_INIT_SCRIPT;

/* Full-rate DTS-HD, experimental: init_4.4.sh sets earc_route up for it while the marker is
 * there, and dtsddp then sends 768 kHz bursts. Off puts the three settings back to 0, as
 * init_4.4.sh's hd44_hbr_reset does: left set, earc_route acts on every eARC connection while
 * an old pipeline holds the lease, not only LG's main audio. */
function hd44HbrSteps(on) {
  if (!on) return [
    '[ -f "' + HD44_DIR + '/hbr" ] && [ -d /sys/module/earc_route ] && for p in es_out es_rate es_ch; do echo 0 > /sys/module/earc_route/parameters/$p; done',
    'rm -f "' + HD44_DIR + '/hbr"',
    'echo OK'
  ].join("\n");
  return [
    '[ -f "' + HD44_DIR + '/enabled" ] || { echo "ERROR=Turn DTS-HD on first."; exit 1; }',
    ': > "' + HD44_DIR + '/hbr" || exit 1',
    'sh "' + HD44_INIT_SCRIPT + '" </dev/null',
    'echo "HBR_SET=$(cat /sys/module/earc_route/parameters/es_out 2>/dev/null)"',
    'echo OK'
  ].join("\n");
}

/* Enable with the 4.4 opt-in on refreshes the files its boot chain runs. Only Turn on
 * staged them, so after an app update Enable kept running the old init_4.4.sh. */
function hd44RefreshSteps() {
  return [
    'if [ -f "' + HD44_DIR + '/enabled" ]; then',
    '  for f in ' + HD44_FILES + '; do [ -f "' + PAYLOAD_44 + '/$f" ] && cp -f "' + PAYLOAD_44 + '/$f" "' + HD44_DIR + '/$f"; done',
    '  chmod 0755 "' + HD44_INIT_SCRIPT + '"; log "refreshed the 4.4 DTS-HD files"',
    'fi'
  ].join("\n");
}

/* 4.4 DTS-HD opt-in: stage the 4.4 payload, chain init_4.4.sh after the CX boot hook, apply.
 * Off stops the watcher; earc_route-4.4.ko has no exit and stays loaded until reboot. */
function hd44Steps(on, tryUntested) {
  if (!on) {
    return [
      'rm -f "' + HD44_DIR + '/enabled" "' + HD44_TRY_FLAG + '"',
      '[ -f "' + HD44_INIT_SCRIPT + '" ] && HD44=stop sh "' + HD44_INIT_SCRIPT + '" </dev/null',
      // The Full-rate switch is hidden while DTS-HD is off, so a marker left here would
      // silently apply Full-rate again at the next turn-on (init_4.4.sh).
      'rm -f "' + HD44_DIR + '/hbr"',
      'echo OK'
    ].join("\n");
  }
  return [
    "set -u",
    APPBASE_PRELUDE,
    'case "$(uname -r)" in ' + HD44_C1_KERNEL + '|' + HD44_CX_KERNEL + ') ;; *) echo "ERROR=DTS-HD needs kernel ' + HD44_C1_KERNEL + ' (C1) or ' + HD44_CX_KERNEL + ' (CX); this TV runs $(uname -r)."; exit 1 ;; esac',
    '[ -e "' + CX_HOOK + '" ] || { echo "ERROR=Press Enable first: DTS-HD builds on the DTS restore it installs."; exit 1; }',
    'case "$(cut -d" " -f2- /run/dts25/sound-output 2>/dev/null)" in "external_arc passThrough"|"") ;; *) echo "ERROR=DTS-HD needs an eARC receiver with Digital Sound Output on Pass Through."; exit 1 ;; esac',
    'mkdir -p "' + HD44_DIR + '" || exit 1',
    'for f in ' + HD44_FILES + '; do',
    '  [ -f "' + PAYLOAD_44 + '/$f" ] || { echo "ERROR=The 4.4 payload is incomplete ($f)."; exit 1; }',
    '  cp -f "' + PAYLOAD_44 + '/$f" "' + HD44_DIR + '/$f" || exit 1',
    'done',
    'chmod 0755 "' + HD44_INIT_SCRIPT + '"',
    // The CX boot hook runs init_4.4.sh after init_dts.sh; it does nothing without the marker.
    // Only a bare "exit 0" matches, so a chained script stays as it is. No grep for the name
    // first: the boot script's comments name init_4.4.sh, and 2.109.2 never chained it.
    'sed -i "s|^exit 0$|sh ' + HD44_INIT_SCRIPT + ' </dev/null; exit 0|" "' + CX_INIT_SCRIPT + '"',
    // The press that turns DTS-HD on decides it.
    tryUntested ? ': > "' + HD44_TRY_FLAG + '"' : 'rm -f "' + HD44_TRY_FLAG + '"',
    ': > "' + HD44_DIR + '/enabled"',
    'sh "' + HD44_INIT_SCRIPT + '" </dev/null',
    'echo "DDP=$([ -f /run/dts25/ddp-ok ] && echo 1 || echo 0)"',
    'echo "LAST=$(tail -n1 /var/lib/webosbrew/dtsenabler/hd-4.4.log 2>/dev/null | cut -c1-200)"',
    'echo OK'
  ].join("\n");
}

module.exports = {
  hd44HbrSteps: hd44HbrSteps,
  hd44RefreshSteps: hd44RefreshSteps,
  hd44Steps: hd44Steps
};
