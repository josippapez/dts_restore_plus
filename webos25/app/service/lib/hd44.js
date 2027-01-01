/* Kernel 4.4 (webOS 6) DTS-HD opt-in steps. Split out of service.js; the code is moved
 * as it was. */
"use strict";

var HD44_C1_KERNEL = require("./constants").HD44_C1_KERNEL;
var HD44_CX_KERNEL = require("./constants").HD44_CX_KERNEL;
var HD44_DIR = require("./constants").HD44_DIR;
var HD44_FILES = require("./constants").HD44_FILES;
var HD44_HDMI_BUILD = require("./constants").HD44_HDMI_BUILD;
var HD44_INIT_SCRIPT = require("./constants").HD44_INIT_SCRIPT;
var HD44_TRY_FLAG = require("./constants").HD44_TRY_FLAG;
var LOG = require("./constants").LOG;
var PAYLOAD_44 = require("./constants").PAYLOAD_44;
var READ_SOUND_OUTPUT = require("./constants").READ_SOUND_OUTPUT;
var C1_PT_FLAG = require("./cx-constants").C1_PT_FLAG;
var CX_EAC3_FLAG = require("./cx-constants").CX_EAC3_FLAG;
var CX_HOOK = require("./cx-constants").CX_HOOK;
var CX_INIT_SCRIPT = require("./cx-constants").CX_INIT_SCRIPT;
var LM21U_SH = require("./cx-constants").LM21U_SH;
var cxMoveFirst = require("./cx-shell").cxMoveFirst;
var hd44RefreshSteps = require("./cx-shell").hd44RefreshSteps;

/* Full-rate DTS-HD, experimental: init_4.4.sh sets earc_route up for it while the marker is
 * there, and dtsddp then sends 768 kHz bursts. Off puts the three settings back to 0, as
 * init_4.4.sh's hd44_hbr_reset does: left set, earc_route acts on every eARC connection while
 * an old pipeline holds the lease, not only LG's main audio. */
function hd44HbrSteps(on, cx) {
  if (!on) return [
    cxMoveFirst(!cx),
    '[ -f "' + HD44_DIR + '/hbr" ] && [ -d /sys/module/earc_route ] && for p in es_out es_rate es_ch; do echo 0 > /sys/module/earc_route/parameters/$p; done',
    'rm -f "' + HD44_DIR + '/hbr"',
    'echo OK'
  ].join("\n");
  return [
    cxMoveFirst(!cx),
    '[ -f "' + HD44_DIR + '/enabled" ] || { echo "ERROR=Turn DTS-HD on first."; exit 1; }',
    ': > "' + HD44_DIR + '/hbr" || exit 1',
    'sh "' + HD44_INIT_SCRIPT + '" </dev/null',
    'echo "HBR_SET=$(cat /sys/module/earc_route/parameters/es_out 2>/dev/null)"',
    'echo OK'
  ].join("\n");
}

/** Reads LG's sound output into $S, for example "external_arc passThrough"; empty when LG doesn't answer.
 *  An older busybox wants timeout's seconds after -t. */
function hd44OutputNow() {
  return 'S=; if timeout -t 1 true 2>/dev/null; then T="timeout -t 3"; else T="timeout 3"; fi; ' +
    READ_SOUND_OUTPUT.replace("timeout 3 ", "$T ");
}

/* 4.4 DTS-HD opt-in: stage the 4.4 payload, chain init_4.4.sh after the CX boot hook, apply.
 * Off stops the watcher; earc_route-4.4.ko has no exit and stays loaded until reboot. */
function hd44Steps(on, tryUntested, cx) {
  if (!on) {
    return [
      cxMoveFirst(!cx),
      'rm -f "' + HD44_DIR + '/enabled" "' + HD44_TRY_FLAG + '"',
      '[ -f "' + HD44_INIT_SCRIPT + '" ] && HD44=stop sh "' + HD44_INIT_SCRIPT + '" </dev/null',
      // The Full-rate switch is hidden while DTS-HD is off, so a marker left here would
      // silently apply Full-rate again at the next turn-on (init_4.4.sh).
      'rm -f "' + HD44_DIR + '/hbr"'
    ].concat(cx ? [
      // init_4.4.sh's registry stays bound, and it has no converter to Dolby Digital Plus: with
      // that switch on, the boot script puts it back.
      '[ -f "' + CX_EAC3_FLAG + '" ] && [ -f "' + CX_INIT_SCRIPT + '" ] && sh "' + CX_INIT_SCRIPT + '" </dev/null'
    ] : [], 'echo OK').join("\n");
  }
  return [
    "set -u",
    cxMoveFirst(!cx),
    'case "$(uname -r)" in ' + HD44_C1_KERNEL + '|' + HD44_CX_KERNEL + ') ;; *) echo "ERROR=DTS-HD needs kernel ' + HD44_C1_KERNEL + ' (C1) or ' + HD44_CX_KERNEL + ' (CX); this TV runs $(uname -r)."; exit 1 ;; esac',
    '[ -e "' + CX_HOOK + '" ] || { echo "ERROR=Turn on DTS first: DTS-HD builds on the DTS restore it installs."; exit 1; }',
    // DTS-HD's own watcher doesn't run yet, so LG is asked. Digital Sound Output isn't: LG saves it for each input.
    hd44OutputNow(),
    'case "$S" in "external_arc "*|"") ;; "external_optical "*) echo "ERROR=DTS-HD needs eARC. Optical carries only the DTS core."; exit 1 ;; *) echo "ERROR=DTS-HD needs an eARC receiver as the sound output."; exit 1 ;; esac',
    'mkdir -p "' + HD44_DIR + '" || exit 1',
    'for f in ' + HD44_FILES + '; do',
    '  [ -f "' + PAYLOAD_44 + '/$f" ] || { echo "ERROR=The 4.4 payload is incomplete ($f)."; exit 1; }',
    '  cp -f "' + PAYLOAD_44 + '/$f" "' + HD44_DIR + '/$f" || exit 1',
    'done',
    'chmod 0755 "' + HD44_INIT_SCRIPT + '"',
    // The press that turns DTS-HD on decides it.
    tryUntested ? ': > "' + HD44_TRY_FLAG + '"' : 'rm -f "' + HD44_TRY_FLAG + '"',
    ': > "' + HD44_DIR + '/enabled"',
    'sh "' + HD44_INIT_SCRIPT + '" </dev/null',
    'echo "DDP=$([ -f /run/dts25/ddp-ok ] && echo 1 || echo 0)"',
    'echo "LAST=$(tail -n1 "$HD44_LOG" 2>/dev/null | cut -c1-200)"',
    'echo OK'
  ].join("\n");
}

/** Sets HDMI_NO to why DTS from HDMI devices can't work on this C1, or to nothing. Asked before the
 *  switch is offered and again when it is pressed, each time with hd44OutputNow's $S. The module needs
 *  none of Full-rate's settings, only to be loaded, which DTS-HD does. On optical DTS is enough:
 *  init_4.4.sh loads the module for the switch itself. */
function hd44HdmiPrereq() {
  return [
    'HDMI_NO=""; HDMI_P=/sys/module/earc_route/parameters/hdmi; case "$S" in "external_optical "*) HDMI_P=${HDMI_P}_optical ;; esac',
    'if [ ! -s "' + PAYLOAD_44 + '/libedidhdmi.so" ]; then HDMI_NO="The app is incomplete. Install it again."',
    'elif ' + LM21U_SH + '; then HDMI_NO="Not available on this TV."',
    'elif [ "$(uname -v)" != "' + HD44_HDMI_BUILD + '" ]; then HDMI_NO="Only works with TV firmware 03.53.45 so far."',
    'elif [ ! -f "' + HD44_DIR + '/enabled" ] && [ "$HDMI_P" = "${HDMI_P%_optical}" ]; then HDMI_NO="Pick DTS-HD on the Sound screen first."',
    'elif [ ! -f "' + HD44_DIR + '/enabled" ] && [ ! -f "' + C1_PT_FLAG + '" ]; then HDMI_NO="Pick DTS on the Sound screen first."',
    'elif case "$S" in "external_arc "*|"external_optical "*|"") false ;; esac; then HDMI_NO="Needs a receiver on eARC or optical as the sound output."',
    'elif [ ! -d /sys/module/earc_route ]; then',
    '  [ ! -f "' + HD44_DIR + '/enabled" ] || HDMI_NO="Needs the kernel module, which isn\'t loaded. Use Restart TV in More settings."',
    'elif [ ! -w "$HDMI_P" ]; then HDMI_NO="The TV still runs the last version\'s kernel module. Use Restart TV in More settings."; fi'
  ].join("\n");
}

/** DTS from HDMI devices on a C1 or G1, experimental. input: 1 to 4, or 0 for off. init_4.4.sh does the
 *  work, at once and at each boot, and keeps the choice. */
function hd44HdmiSteps(input) {
  return [
    cxMoveFirst(true),
    'LOG=' + LOG,
    'log() { echo "[dts_restore-hdmi-dts $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }'
  ].concat(input ? [
    hd44OutputNow(),
    hd44HdmiPrereq(),
    '[ -z "$HDMI_NO" ] || { echo "ERROR=$HDMI_NO"; exit 1; }',
    hd44RefreshSteps(true) + ' || { echo "ERROR=The files could not be copied."; exit 1; }'
  ] : []).concat([
    '[ ! -f "' + HD44_INIT_SCRIPT + '" ] || HD44=hdmi HD44_INPUT=' + input + ' sh "' + HD44_INIT_SCRIPT + '" </dev/null',
    hd44HdmiProbe(),
    'echo OK'
  ]).join("\n");
}

/** HDMI_SET: the input that is set up now, in the module and in LG's HDMI service. HDMI_LIST: what the
 *  library could list there, for example "hdmi1: DTS and DTS-HD", once LG handed over a receiver's list. */
function hd44HdmiProbe() {
  return [
    'echo "HDMI_INPUT=$(head -c 1 "' + HD44_DIR + '/hdmi-dts" 2>/dev/null)"',
    'echo "HDMI_SET=$(grep -q libedidhdmi "/proc/$(pidof eim | cut -d" " -f1)/maps" 2>/dev/null && cat /sys/module/earc_route/parameters/hdmi 2>/dev/null)"',
    'echo "HDMI_LIST=$(head -n1 /run/dts25/edidhdmi 2>/dev/null)"'
  ].join("\n");
}

/** Sets HOLD_NO to why Prevent short dropouts can't be turned on, or to nothing. After hd44HdmiPrereq. */
function hd44HoldPrereq() {
  return [
    'HOLD_NO="$HDMI_NO"',
    'if [ -n "$HOLD_NO" ]; then :',
    'elif [ ! -f "' + HD44_DIR + '/hdmi-dts" ]; then HOLD_NO="Turn on DTS from HDMI devices first."',
    'elif [ ! -w /sys/module/earc_route/parameters/hdmi_hold_ms ]; then HOLD_NO="The TV still runs the last version\'s kernel module. Use Restart TV in More settings."; fi'
  ].join("\n");
}

/** Prevent short dropouts, experimental: earc_route ignores false format changes on the input of DTS from
 *  HDMI devices. LG's services stay as they are, so it works while something plays. */
function hd44HoldSteps(on) {
  return [
    cxMoveFirst(true),
    'LOG=' + LOG,
    'log() { echo "[dts_restore-hdmi-hold $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }'
  ].concat(on ? [
    hd44OutputNow(),
    hd44HdmiPrereq(),
    hd44HoldPrereq(),
    '[ -z "$HOLD_NO" ] || { echo "ERROR=$HOLD_NO"; exit 1; }',
    hd44RefreshSteps() + ' || { echo "ERROR=The files could not be copied."; exit 1; }',
    'HD44=hdmi-hold HD44_HOLD=1 sh "' + HD44_INIT_SCRIPT + '" </dev/null'
  ] : [
    '[ ! -f "' + HD44_DIR + '/hdmi-hold" ] || HD44=hdmi-hold HD44_HOLD=0 sh "' + HD44_INIT_SCRIPT + '" </dev/null'
  ]).concat([
    hd44HoldProbe(),
    'echo OK'
  ]).join("\n");
}

function hd44HoldProbe() {
  return [
    'echo "HOLD=$([ -f "' + HD44_DIR + '/hdmi-hold" ] && echo 1 || echo 0)"',
    'echo "HOLD_MS=$(cat /sys/module/earc_route/parameters/hdmi_hold_ms 2>/dev/null)"'
  ].join("\n");
}

module.exports = {
  hd44HdmiPrereq: hd44HdmiPrereq,
  hd44HdmiProbe: hd44HdmiProbe,
  hd44HdmiSteps: hd44HdmiSteps,
  hd44HoldPrereq: hd44HoldPrereq,
  hd44HoldProbe: hd44HoldProbe,
  hd44HoldSteps: hd44HoldSteps,
  hd44HbrSteps: hd44HbrSteps,
  hd44OutputNow: hd44OutputNow,
  hd44Steps: hd44Steps
};
