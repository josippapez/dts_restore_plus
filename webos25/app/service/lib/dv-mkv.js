/* Dolby Vision in MKV films on webOS 22 to 24 (C2/G2/CS, C3/G3, C4/G4), experimental and off by
 * default. LG's MKV reader there has no Dolby Vision at all. This puts two plugins in front of
 * LG's in the list LG's player reads: the C1's MKV reader, and dovifelparse for profile 7
 * (../../../restore/build-fel-118.sh). Full Dolby Vision (FEL) is a second switch on top of it.
 *
 * Both plugins run from a copy in /run: a list that names a deleted plugin leaves the TV without
 * MKV until a restart, so they have to outlive the app's own folder.
 *
 * On the C2 profile the list is c2-shell.js's, which puts our folder into its scan (dvPrepare to
 * dvLive below). Any other TV keeps LG's DTS and has no list of ours, so dvSteps makes one, with a
 * boot hook of its own. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var LOG = require("./constants").LOG;
var PAYLOAD_C1 = require("./constants").PAYLOAD_C1;
var PAYLOAD_DV = require("./constants").PAYLOAD_DV;
var PROFILE_C2 = require("./constants").PROFILE_C2;
var W25_FEL_LIVE = require("./constants").W25_FEL_LIVE;
var W25_P7_DV = require("./constants").W25_P7_DV;
var W25_REG_TARGET = require("./constants").W25_REG_TARGET;
var RETIRE_LINES = require("./cx-shell").RETIRE_LINES;
var cxc = require("./cx-constants");
var mkvEligible = require("./mkv-fix").mkvEligible;

/* LG's Dolby Vision library (librpu_m.so): the ones our RPU rewriting was tried with. With any
 * other the plugin converts the metadata itself (../../../restore/src/dovi-rpu-p81.h). */
var DV_RPU = [
  "15669a15b95818225b9360d4fe28889069e5ae70e8e642fe7ae69484b502022b",   // webOS 22: C2/G2/CS 04.40.93
  "e712b5bd55326548c11f22d7274e861f26bea35c97204bfbf8d128d52d9626e3",   // webOS 23: C2/G2/CS 13.30.50 and 13.30.85
  "718fdcb14dedc8a5ec3ac999f33f47980db773a7b3fd082187272adeb5b3de37",   // webOS 23: C3/G3 13.40.76
  "ceafbc078256dfee580e5ef61bc19ad63c50f2bd3ce84e785adb0f9ea7ac6658"    // webOS 24: C2/C3/G3 23.25.55, C4/G4 23.23.30
];
/* The firmware of LG's video decoder, each tried with two-layer streams in LG's own code. What the
 * plugin is told about it is explained in restore/src/compat-fel-118.h. "lite": 3 or 2, by the
 * driver's setting, as on a C1. */
var DV_VDEC = [
  ["7c805bf5214ed45b31f85c5aace9975e5e779b88570a464d2ba3d0b3a5385c0d", "lite"],   // webOS 22: C2/G2/CS 04.40.93
  ["592edcecca6596b776952c4d53249693041994ab28fe7f2f520ed43787dd9bb4", "3"],      // webOS 23: C2/G2/CS 13.30.85
  ["8c7ff65034836cbb2ee616ac995e965bb6f952b1bb57cab9f41ab38dec3b4c1d", "3"],      // webOS 23: C3/G3 13.40.76
  ["ef32d10c6a1501b9091b8467ac858abf95312f941808f0035646d4aa8ef5b502", "3"],      // webOS 24: C2/C3/G3 23.25.55, C4 23.23.30
  ["8c7af8bed9c00c6d163d23c15e198fe665a3e8296cb5b24e775272bfe6fe2b33", "n"]       // webOS 24: G4 23.23.30
];

/* Where things are, as DV_<KEY> in the shell. The C2 engine takes the same ones as C2_DV<KEY>. */
var DV_PATHS = {
  home: "$APPBASE/installed/dv",       // the two switches: the files mkv and fel
  run: "/run/dts25/dv",
  plugin: PAYLOAD_DV + "/libgstdovifel.so",
  reader: PAYLOAD_C1 + "/libgstmatroska.so",
  rpu: cxc.C1_RPU_LIB,
  lxvdec: "/usr/lib/gstreamer-1.0/libgstlxvideodec.so",
  vdec: cxc.C1_VDEC,
  lite: cxc.C1_LITE_MODEL,
  p7: W25_P7_DV,
  own: "/run/dts25/p7-own-rpu",        // "base" in it: convert the metadata itself (dovi-rpu-own.h)
  live: W25_FEL_LIVE
};

/* The functions both mechanisms use. Nothing here runs by itself. */
var DV_FUNCTIONS = [
  'dv_sha() { h=$(sha256sum "$1" 2>/dev/null); [ -n "$h" ] || h=$(busybox sha256sum "$1" 2>/dev/null); echo "${h%% *}"; }',
  // DV_NO: why MKV films can't play in Dolby Vision here, or nothing. Nothing either if LG's config doesn't answer.
  // The firmware is the same on TVs with and without Dolby Vision.
  'dv_check() {',
  '  DV_NO=',
  '  if [ ! -s "$DV_PLUGIN" ] || [ ! -s "$DV_READER" ]; then DV_NO="The app is incomplete. Install it again."; return 0; fi',
  '  [ -s "$DV_RPU" ] && [ -s "$DV_LXVDEC" ] || DV_NO="This TV\'s video decoder isn\'t one this works with."',
  '}',
  'dv_tv() {',
  '  case $(script -q -e -c "luna-send -n 1 luna://com.webos.service.config/getConfigs \'{\\"configNames\\":[\\"tv.config.supportDolbyHDRContents\\"]}\'" /dev/null 2>/dev/null | tr -d " ") in',
  '    *\'supportDolbyHDRContents":false\'*) DV_NO="This TV has no Dolby Vision." ;;',
  '  esac',
  '}',
  // FEL_NO: the same for the second layer. FEL_DEC: what LG's video decoder is.
  'dv_fel_check() {',
  '  FEL_NO= FEL_DEC=',
  '  if ! grep -q shvc-layer "$DV_LXVDEC" 2>/dev/null; then FEL_NO="This TV\'s video decoder takes no second layer."; return 0; fi',
  '  case $(dv_sha "$DV_VDEC") in'
].concat(DV_VDEC.map(function (v) { return '    ' + v[0] + ') FEL_DEC=' + v[1] + ' ;;'; }), [
  '    *) FEL_NO="This TV\'s video decoder isn\'t one the app knows yet. Send a report and it can be added." ;;',
  '  esac',
  '  [ "$FEL_DEC" != lite ] || { FEL_DEC=2; [ "$(cat "$DV_LITE" 2>/dev/null)" != N ] || FEL_DEC=3; }',
  '}',
  // DV: the folder for the scan while the switch is on, or nothing and DV_WHY. New files, as a player may map the old ones.
  'dv_prepare() {',
  '  DV= DV_WHY=',
  '  [ -f "$DV_HOME/mkv" ] || return 0',
  '  dv_check; [ -z "$DV_NO" ] || { DV_WHY=$DV_NO; return 0; }',
  '  mkdir -p "$DV_RUN" && cp -f "$DV_READER" "$DV_RUN/reader.new" && cp -f "$DV_PLUGIN" "$DV_RUN/plugin.new" &&',
  '    chmod 644 "$DV_RUN/reader.new" "$DV_RUN/plugin.new" && mv -f "$DV_RUN/reader.new" "$DV_RUN/libgstmatroska.so" &&',
  '    mv -f "$DV_RUN/plugin.new" "$DV_RUN/libgstdovifel.so" || { DV_WHY="The plugins could not be copied."; return 0; }',
  '  DV=$DV_RUN',
  '}',
  // That list has both plugins, and no other MKV reader.
  'dv_listed() { grep -q "$DV_RUN/libgstdovifel.so" "$1" 2>/dev/null && grep -q "$DV_RUN/libgstmatroska.so" "$1"; }',
  // Once the player reads that list: the reader checks the one file, the plugin the other. LG\'s player isn\'t root.
  'dv_live() {',
  '  mkdir -p "${DV_P7%/*}" && : > "$DV_P7" && : >> "$DV_LIVE.log" && chmod 666 "$DV_LIVE.log"',
  '  case $(dv_sha "$DV_RPU") in ' + DV_RPU.join("|") + ') rm -f "$DV_OWN" ;; *) echo base > "$DV_OWN" && chmod 644 "$DV_OWN" ;; esac',
  '  FEL_DEC=; [ ! -f "$DV_HOME/fel" ] || dv_fel_check',
  '  if [ -n "$FEL_DEC" ]; then echo "$FEL_DEC" > "$DV_LIVE.new" && chmod 644 "$DV_LIVE.new" && mv -f "$DV_LIVE.new" "$DV_LIVE"; else rm -f "$DV_LIVE"; fi',
  '}',
  'dv_gone() { rm -f "$DV_P7" "$DV_LIVE" "$DV_OWN"; }'
]);

/* A TV without a list of ours: its own, over LG's. */
var NATIVE_FUNCTIONS = [
  'DV_HOOK=' + cxc.DV_HOOK,
  'DV_LIST="$DV_RUN/registry.bin"',
  'log() { echo "[dts-dv $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> ' + LOG + ' 2>/dev/null; }',
  // LG's list and plugin folders come from systemd's default environment, which the player starts with and only root can
  // write. Never from a running process or the list itself: another user could pick what root loads (as w25_gst_path).
  'dv_env() { cat /etc/systemd/system.conf /etc/systemd/system.conf.d/*.conf 2>/dev/null | sed -n "s/^DefaultEnvironment=$1=\\([^ \\"]*\\).*/\\1/p" | tail -n 1; }',
  'REG=$(dv_env GST_REGISTRY_1_0); REG=${REG:-' + W25_REG_TARGET + '}',
  'dv_ours() { [ "$REG" -ef "$DV_LIST" ]; }',
  'dv_list_off() { if dv_ours; then umount "$REG" 2>/dev/null || umount -l "$REG" 2>/dev/null; fi; ! dv_ours; }',
  'dv_names() { tr "\\000" "\\n" < "$1" | sed -n "s#^\\(/.*\\.so\\)\\$#\\1#p" | sort -u; }',
  // dv_list_on sets DV_WHY when it didn't work. LG's folders go behind ours: GStreamer keeps the first plugin of a name.
  'dv_list_on() {',
  '  dv_list_off || { DV_WHY="The plugin list from before could not be taken away."; return 1; }',
  '  dv_prepare; [ -n "$DV" ] || return 1',
  '  [ -s "$REG" ] || { DV_WHY="LG\'s list of plugins isn\'t where it is expected."; return 1; }',
  '  if grep -q " $(readlink -f "$REG") " /proc/mounts; then DV_WHY="Something else on this TV has already replaced LG\'s list of plugins."; return 1; fi',
  '  cp -f "$REG" "$DV_LIST.new" && dv_names "$REG" > "$DV_RUN/before" || { DV_WHY="The plugin list could not be copied."; return 1; }',
  '  dirs=$(dv_env GST_PLUGIN_PATH_1_0); dirs=${dirs:-/usr/lib/gstreamer-1.0:/mnt/lg/res/lglib/gstreamer-1.0}',
  '  GST_REGISTRY_1_0="$DV_LIST.new" GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=yes GST_PLUGIN_PATH_1_0="$DV:$dirs" /usr/bin/gst-inspect-1.0 >/dev/null 2>&1',
  '  for e in dovifelparse matroskademux qtdemux; do',
  '    GST_REGISTRY_1_0="$DV_LIST.new" GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=no /usr/bin/gst-inspect-1.0 "$e" >/dev/null 2>&1 || { DV_WHY="This TV can\'t load the plugins ($e)."; return 1; }',
  '  done',
  // Nothing of LG's may be missing but the reader that ours replaces.
  '  grep -v "/libgstmatroska\\.so\\$" "$DV_RUN/before" > "$DV_RUN/lg"; dv_names "$DV_LIST.new" | grep -v "^$DV_RUN/" > "$DV_RUN/after"',
  '  dv_listed "$DV_LIST.new" && cmp -s "$DV_RUN/lg" "$DV_RUN/after" || { DV_WHY="The new plugin list differs in more than the new plugins."; return 1; }',
  '  chmod 644 "$DV_LIST.new" && mv -f "$DV_LIST.new" "$DV_LIST" && mount -n --bind -o ro "$DV_LIST" "$REG" && dv_ours || { DV_WHY="The TV didn\'t take the plugin list."; return 1; }',
  '  dv_live',
  '}',
  // Off, and nothing left but the copies in /run, which a player may still have open.
  'dv_off() {',
  '  dv_list_off || echo "WARN_UNMOUNT=gst_1_0_registry"',
  '  dv_gone; rm -f "$DV_HOOK" "$DV_HOOK.new"; rm -rf "${DV_HOME:?}"',
  '}'
];

function dvVars(prefix) {
  return Object.keys(DV_PATHS).map(function (k) {
    return "DV_" + k.toUpperCase() + '="' + (prefix ? "$" + prefix + k.toUpperCase() : DV_PATHS[k]) + '"';
  });
}

/** dv_* for the C2 engine, whose own variables name the paths. */
function dvC2Lines() { return dvVars("C2_DV").concat(DV_FUNCTIONS); }
function dvC2Paths() {
  var out = {};
  Object.keys(DV_PATHS).forEach(function (k) { out["dv" + k] = DV_PATHS[k]; });
  return out;
}

function nativeLines() { return [APPBASE_PRELUDE].concat(dvVars(), DV_FUNCTIONS, NATIVE_FUNCTIONS); }

/* With the app removed while the TV is on, takes our links away. */
var LINKS_GUARD = cxc.linksGuardLines("$APPBASE/installed", "/run/dtsc1/dv-links.pid", [cxc.DV_HOOK]);

function dvBootScript() {
  return ["#!/bin/sh",
    "# Dolby Vision in MKV films, run at boot through " + cxc.DV_HOOK + ".",
    "# Generated by DTS Enabler (io.github.josippapez.dtsenabler). Do not edit by hand.",
    "# Always exits 0: a failing hook turns off every root hook on the TV."
  ].concat(nativeLines(), LINKS_GUARD, RETIRE_LINES, [
    'if dv_list_on; then log "on"; retire_idle_players; else log "off: ${DV_WHY:-not switched on}"; dv_gone; fi',
    'exit 0'
  ]).join("\n") + "\n";
}

/** Dolby Vision in MKV films on or off, on a TV that keeps LG's own DTS. */
function dvSteps(on) {
  var lines = ["set -u"].concat(nativeLines());
  if (!on) return lines.concat(["dv_off", "killall starfish-media-pipeline 2>/dev/null || :", "echo OK", "exit 0"]).join("\n");
  return lines.concat([
    'DV_NO=; dv_tv; [ -z "$DV_NO" ] || { echo "ERROR=$DV_NO"; exit 0; }',
    'dv_fail() { echo "ERROR=$1"; dv_off; exit 0; }',
    'mkdir -p "$DV_HOME" "${DV_HOOK%/*}" && : > "$DV_HOME/mkv" || dv_fail "The switch could not be saved."',
    'dv_list_on || dv_fail "$DV_WHY"',
    'echo ' + Buffer.from(dvBootScript(), "utf8").toString("base64") + ' | base64 -d > "$DV_HOME/boot.sh.new" && chmod 755 "$DV_HOME/boot.sh.new" && mv -f "$DV_HOME/boot.sh.new" "$DV_HOME/boot.sh" &&',
    '  rm -f "$DV_HOOK.new" && ln -s "$DV_HOME/boot.sh" "$DV_HOOK.new" && mv -f "$DV_HOOK.new" "$DV_HOOK" || dv_fail "The boot script could not be saved."',
    // The next player reads the new list.
    'killall starfish-media-pipeline 2>/dev/null || :'
  ], LINKS_GUARD, ['echo OK', 'exit 0']).join("\n");
}

/** Full Dolby Vision on or off. The plugin looks for the file at the start of each film, so the
 *  list stays as it is. */
function dvFelSteps(on) {
  return ["set -u", APPBASE_PRELUDE].concat(dvVars(), DV_FUNCTIONS, on ? [
    '[ -f "$DV_HOME/mkv" ] || { echo "ERROR=Turn on Dolby Vision in MKV films first."; exit 0; }',
    'dv_fel_check; [ -z "$FEL_NO" ] || { echo "ERROR=$FEL_NO"; exit 0; }',
    ': > "$DV_HOME/fel" || { echo "ERROR=The switch could not be saved."; exit 0; }'
  ] : ['rm -f "$DV_HOME/fel"'], [
    '[ ! -f "$DV_P7" ] || dv_live',
    DV_FEL_STATE,
    'exit 0'
  ]).join("\n");
}

var DV_FEL_STATE = 'echo "DV_FEL=$([ -f "$DV_HOME/fel" ] && echo 1 || echo 0)"; echo "DV_FEL_LIVE=$([ -e "$DV_LIVE" ] && echo 1 || echo 0)"';

/** Read-only. DV_P7 is only there while the player reads a list with our plugins. */
function dvStatusProbe() {
  return [APPBASE_PRELUDE].concat(dvVars(), DV_FUNCTIONS, [
    'dv_check; [ -n "$DV_NO" ] || dv_tv; dv_fel_check',
    'echo "DV_LIB=$([ -e "$DV_RPU" ] && [ -e "$DV_LXVDEC" ] && echo 1 || echo 0)"',
    'echo "DV_MKV=$([ -f "$DV_HOME/mkv" ] && echo 1 || echo 0)"',
    'echo "DV_MKV_LIVE=$([ -e "$DV_P7" ] && echo 1 || echo 0)"',
    'echo "DV_NO=$DV_NO"; echo "DV_FEL_NO=$FEL_NO"',
    DV_FEL_STATE
  ]).join("\n");
}

/** For Enable, Turn off and Remove on a TV with a list of ours: takes the other mechanism's away,
 *  from before an update changed the TV's profile. The switches stay, unless the app's things are
 *  to be removed. A subshell, as mkvCleanup. */
function dvCleanup(remove) {
  return ["("].concat(nativeLines(), [
    'if [ -L "$DV_HOOK" ] || dv_ours; then dv_list_off; dv_gone; rm -f "$DV_HOOK"; fi',
    remove ? 'rm -rf "${DV_HOME:?}"' : ':',
    ")"]).join("\n");
}

/** A TV this can work on: GStreamer 1.18, with the C2 profile's list or LG's own. */
function dvEligible(profile, kv) {
  return /^1\.18\./.test(kv.GST_VERSION || "") && (profile === PROFILE_C2 || mkvEligible(profile, kv));
}

/** refusal: why the C2 profile's list can't take the plugins now, or nothing. */
function addDvFields(res, kv, refusal) {
  res.dvMkvRequested = kv.DV_MKV === "1";
  res.dvMkvShow = kv.DV_LIB === "1" || res.dvMkvRequested;
  res.dvMkvReady = kv.DV_MKV_LIVE === "1";
  res.dvMkvRefusal = refusal || kv.DV_NO || "";
  res.dvFelRequested = kv.DV_FEL === "1";
  res.dvFelReady = kv.DV_FEL_LIVE === "1";
  res.dvFelRefusal = res.dvMkvRefusal || kv.DV_FEL_NO || (res.dvMkvRequested ? "" : "Turn on Dolby Vision in MKV films first.");
  res.dvFelAvailable = !res.dvFelRefusal;
  return res;
}

module.exports = {
  DV_RPU: DV_RPU,
  DV_VDEC: DV_VDEC,
  dvC2Lines: dvC2Lines,
  dvC2Paths: dvC2Paths,
  dvBootScript: dvBootScript,
  dvSteps: dvSteps,
  dvFelSteps: dvFelSteps,
  dvStatusProbe: dvStatusProbe,
  dvCleanup: dvCleanup,
  dvEligible: dvEligible,
  addDvFields: addDvFields
};
