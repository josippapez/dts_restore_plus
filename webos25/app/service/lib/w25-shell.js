/* webOS 25 shell builders: enable, disable and uninstall. Split out of service.js; the
 * code is moved as it was. */
"use strict";

var W25_COMPAT_SH = require("./boot-script").W25_COMPAT_SH;
var w25InitScriptBody = require("./boot-script").w25InitScriptBody;
var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var LOG = require("./constants").LOG;
var NEW_HOME = require("./constants").NEW_HOME;
var OLD_HOME = require("./constants").OLD_HOME;
var PAYLOAD_W25 = require("./constants").PAYLOAD_W25;
var PAYLOAD_W25_DMX = require("./constants").PAYLOAD_W25_DMX;
var PAYLOAD_W25_KMOD = require("./constants").PAYLOAD_W25_KMOD;
var PAYLOAD_W25_THD = require("./constants").PAYLOAD_W25_THD;
var DTSX_LIB = require("./constants").DTSX_LIB;
var W25_CAP_AWK = require("./constants").W25_CAP_AWK;
var W25_CFG_LIVE = require("./constants").W25_CFG_LIVE;
var W25_CFG_OVR = require("./constants").W25_CFG_OVR;
var W25_DEST = require("./constants").W25_DEST;
var W25_DMX_DEST = require("./constants").W25_DMX_DEST;
var W25_GC_AWK = require("./constants").W25_GC_AWK;
var W25_GC_LIVE = require("./constants").W25_GC_LIVE;
var W25_GC_OVR = require("./constants").W25_GC_OVR;
var W25_HOOK = require("./constants").W25_HOOK;
var W25_INIT_SCRIPT = require("./constants").W25_INIT_SCRIPT;
var W25_KMOD_DEST = require("./constants").W25_KMOD_DEST;
var W25_STOCK_FP = require("./constants").W25_STOCK_FP;
var W25_THD_DEST = require("./constants").W25_THD_DEST;
var W25_THD_LIBS = require("./constants").W25_THD_LIBS;
var dtsxOffLines = require("./dtsx").dtsxOffLines;
var DTS_GAIN_CONF = require("./makeup-gain").DTS_GAIN_CONF;
var THD_GAIN_CONF = require("./makeup-gain").THD_GAIN_CONF;
var w25GainConfSeedScript = require("./makeup-gain").w25GainConfSeedScript;
var md5hex = require("./runtime").md5hex;
var W25_APPDTS_FLAG = require("./w25-optin").W25_APPDTS_FLAG;
var W25_HDMI_DTS_FLAG = require("./w25-optin").W25_HDMI_DTS_FLAG;
var W25_SINK_TRY_FLAG = require("./w25-optin").W25_SINK_TRY_FLAG;
var W25_PLAIN_TRY_FLAG = require("./w25-optin").W25_PLAIN_TRY_FLAG;

/* =======================================================================
 * webOS 25 mechanism shell builders  (mirror webos25/install.sh)
 * ===================================================================== */


/** md5 of exactly the bytes Enable would write to the TV, for the hook-staleness
 *  cross-check. Computed once; null when no crypto module is available. */
var _expectedInitMd5;
function w25ExpectedInitMd5() {
  if (_expectedInitMd5 === undefined) {
    _expectedInitMd5 = md5hex ? md5hex(w25InitScriptBody()) : null;
  }
  return _expectedInitMd5;
}

/** The folders of one install, for rm. fel25 and hi10dec only exist while their switch is on. */
function homeDirs(home) {
  return ["dts25", "truehd", "demux25", "fel25", "hi10dec"].map(function (d) { return '"' + home + "/" + d + '"'; }).join(" ");
}

/** enable (webOS 25): stage BOTH payloads, generate BOTH /etc overrides by
 *  editing the TV's own live files, install the canonical init script, run its
 *  read-only compatibility preflight, and only then link the boot hook, apply
 *  and restart. Mirrors webos25/install.sh.
 *
 *  `force` is a JS boolean the caller can only set via `enable {force: true}`
 *  (checked with `=== true` in runMechanism). It never reaches the shell: it
 *  picks one of exactly two author-constant lines, FORCE=1 or FORCE=0. Nothing
 *  is bound and the boot hook is not linked until the gate passes, so a refusal
 *  never APPLIES anything -- the staged files are inert without the bind-mounts, and
 *  are kept on purpose so stock.fp stays available as the drift baseline (Uninstall
 *  removes them).
 *
 *  It is not a no-op on a TV that was already enabled, though: step 3 has already
 *  detached the binds. Both refusal branches therefore stand the TV down and report
 *  STOOD_DOWN, so the outcome is "reverted to stock", not "half-way".
 *
 *  Everything goes into the app's own folder (NEW_HOME). When the live install is
 *  elsewhere, from a release up to 2.113 or from install.sh, this moves it: the settings
 *  are copied first, and the old folders go only after the new apply worked. Any other
 *  way out runs w25_move_back, which deletes the copy and runs the old install again. */
function w25Enable(force) {
  // Gzipped: the luna hub drops any message over 128 KiB, and the reply is just
  // "Message not processed". With the boot script as plain base64 this whole
  // script crossed that at 2.7.45 (133,818 bytes) and Enable failed on every TV.
  var b64init = require("zlib").gzipSync(Buffer.from(w25InitScriptBody(), "utf8")).toString("base64");
  var b64cap  = Buffer.from(W25_CAP_AWK, "utf8").toString("base64");
  var b64gc   = Buffer.from(W25_GC_AWK, "utf8").toString("base64");
  return [
    "set -u",
    APPBASE_PRELUDE,
    'LOG=' + LOG,
    'W25_LOG=' + LOG,
    'log() { echo "[dts25-install $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    // Same as install.sh replace_file: a temp file and a rename, never a write into
    // a library a running process has mapped (a C5's eim crashed after `cp -f`).
    'replace_file() { cp -Pf "$1" "$2.new" && mv -f "$2.new" "$2" && return 0; rm -f "$2.new"; return 1; }',
    // Author constant either way -- see the note on `force` above.
    (force ? "FORCE=1" : "FORCE=0"),
    'log "=== enable (webos25 DTS+TrueHD) start ==="',
    'log "app base: $APPBASE"',
    'log "force: $FORCE"',
    'OLD_HOME=$W25_HOME; export W25_HOME="' + NEW_HOME + '"',
    'MOVING=0; [ "$OLD_HOME" = "$W25_HOME" ] || [ ! -d "$OLD_HOME/dts25" ] || MOVING=1'
    // Without its comments, a quarter of the message the hub limits. The rows of the
    // verified sets skip theirs anyway.
  ].concat(W25_COMPAT_SH.filter(function (l) { return !/^\s*#/.test(l); }), [
    'if w25_reg_is_ours; then WAS_OURS=1; else WAS_OURS=0; fi',
    'w25_refuse_stand_down() {',
    '  w25_stand_down',
    '  log "refusal stand-down (a registry of ours was live: $WAS_OURS)"',
    '  echo "STOOD_DOWN=$WAS_OURS"',
    '}',
    'w25_move_back() {',
    '  [ "$MOVING" = 1 ] || return 0',
    '  rm -rf ' + homeDirs(NEW_HOME),
    // A boot script up to 2.113 doesn't set this link.
    '  rm -f /run/dts25/home',
    '  [ -n "$OLD_HOOK" ] || return 0',
    '  ln -sfn "$OLD_HOOK" "$HOOK"',
    '  BACK=$(W25_HOME="$OLD_HOME" W25_REFRESH_MEDIA=1 W25_NO_APPDTS=1 sh "$OLD_HOOK" 2>/dev/null)',
    '  log "back to the install in $OLD_HOME: $(printf "%s" "$BACK" | tr "\\n" " ")"',
    '  case $BACK in *APPLIED=*) echo RESTORED=1 ;; esac',
    '}',
    'if [ "$MOVING" = 1 ]; then',
    '  log "moving the install in $OLD_HOME to $W25_HOME"',
    '  OLD_HOOK=$(readlink "$HOOK" 2>/dev/null)',
    '  trap w25_move_back EXIT',
    '  rm -rf ' + homeDirs(NEW_HOME),
    'fi',
    'mkdir -p "' + W25_DEST + '" || { echo "ERROR=The folder ' + W25_DEST + ' could not be created."; exit 1; }',
    // 0. The canonical boot script (gzip + base64 heredoc), which copies the settings of
    //    an install that moves before anything else goes in.
    'base64 -d <<\'B64EOF\' | gzip -dc > "' + W25_INIT_SCRIPT + '"',
    b64init,
    "B64EOF",
    'chmod 0755 "' + W25_INIT_SCRIPT + '" && log "wrote ' + W25_INIT_SCRIPT + '"',
    'if [ "$MOVING" = 1 ]; then W25_TAKE_FROM="$OLD_HOME" sh "' + W25_INIT_SCRIPT + '" || exit 1; fi',
    // The library of the DTS:X switch, which is on when it is there.
    'if [ -f "$OLD_HOME/dts25/libearcdtsx.so" ]; then replace_file "' + PAYLOAD_W25 + '/libearcdtsx.so" "' + DTSX_LIB + '" && log "installed libearcdtsx.so" || log "WARN: copy libearcdtsx.so failed"; fi',
    // 1. Stage the DTS payload. dtsdec links its decoder statically, so nothing
    //    goes into dts25/libs/; a libdca.so.0 an older build left there is inert
    //    and goes with the rest of dts25/ on Uninstall. Mirrors install.sh step 1.
    'if [ -f "' + PAYLOAD_W25 + '/libgstdtsdec.so" ]; then',
    '  replace_file "' + PAYLOAD_W25 + '/libgstdtsdec.so" "' + W25_DEST + '/libgstdtsdec.so" && log "installed libgstdtsdec.so" || log "WARN: copy libgstdtsdec.so failed"',
    'else log "WARN: ' + PAYLOAD_W25 + '/libgstdtsdec.so not found (populate payload before packaging)"; fi',
    // 1b. Stage the adecswitch payload (track A: same-family stream-switch bin,
    //     compiled rank 320) -- CORE, like dtsdec/libav (init_dts25.sh
    //     w25_core_staged). Mirrors install.sh step 1b.
    'if [ -f "' + PAYLOAD_W25 + '/libgstadecswitch.so" ]; then',
    '  replace_file "' + PAYLOAD_W25 + '/libgstadecswitch.so" "' + W25_DEST + '/libgstadecswitch.so" && log "installed libgstadecswitch.so" || log "WARN: copy libgstadecswitch.so failed"',
    'else log "WARN: ' + PAYLOAD_W25 + '/libgstadecswitch.so not found (populate payload before packaging)"; fi',
    // The eim hook for "Show DTS tracks in apps". Optional. Mirrors install.sh step 1b.
    'if [ -f "' + PAYLOAD_W25 + '/libedidaudio.so" ]; then',
    '  replace_file "' + PAYLOAD_W25 + '/libedidaudio.so" "' + W25_DEST + '/libedidaudio.so" && log "installed libedidaudio.so" || log "WARN: copy libedidaudio.so failed"',
    'fi',
    // 1c. Stage the eARC ALSA check/recovery helper. Mirrors install.sh step 1c.
    'if [ -f "' + PAYLOAD_W25 + '/lgroute-control" ]; then',
    '  replace_file "' + PAYLOAD_W25 + '/lgroute-control" "' + W25_DEST + '/lgroute-control" && chmod 0755 "' + W25_DEST + '/lgroute-control" && log "installed lgroute-control" || log "WARN: staging lgroute-control failed"',
    'else log "note: lgroute-control payload absent; DTS-HD passthrough unavailable"; fi',
    // 1d. Stage earc_route for DTS-HD passthrough. Mirrors install.sh step 1d.
    'mkdir -p "' + W25_KMOD_DEST + '" || log "WARN: cannot create ' + W25_KMOD_DEST + '"',
    'for f in earc_route-5.4.ko earc_route-6.12.ko earc-route-load.sh; do',
    '  if [ -f "' + PAYLOAD_W25_KMOD + '/$f" ]; then replace_file "' + PAYLOAD_W25_KMOD + '/$f" "' + W25_KMOD_DEST + '/$f" && log "installed $f" || log "WARN: copy $f failed"; else log "note: ' + PAYLOAD_W25_KMOD + '/$f absent; DTS-HD passthrough unavailable"; fi',
    'done',
    // 2. Stage the TrueHD payload (preserve the .so version symlinks).
    'mkdir -p "' + W25_THD_LIBS + '" || { echo "ERROR=The folder ' + W25_THD_LIBS + ' could not be created."; exit 1; }',
    'if [ -f "' + PAYLOAD_W25_THD + '/libgstlibav.so" ]; then',
    '  replace_file "' + PAYLOAD_W25_THD + '/libgstlibav.so" "' + W25_THD_DEST + '/libgstlibav.so" && log "installed libgstlibav.so" || log "WARN: copy libgstlibav.so failed"',
    'else log "WARN: ' + PAYLOAD_W25_THD + '/libgstlibav.so not found (populate payload before packaging)"; fi',
    'n=0; for f in "' + PAYLOAD_W25_THD + '"/libav*.so* "' + PAYLOAD_W25_THD + '"/libsw*.so*; do [ -e "$f" ] && replace_file "$f" "' + W25_THD_LIBS + '/${f##*/}" && n=$((n+1)); done',
    'log "staged $n ffmpeg lib entries -> ' + W25_THD_LIBS + '"',
    // 2c. Stage the container-demuxer payload (optional; skipped if absent).
    'mkdir -p "' + W25_DMX_DEST + '" || log "WARN: cannot create ' + W25_DMX_DEST + '"',
    'for so in libgstisomp4.so libgstmpegtsdemux.so libgstmatroska.so libgstmpegpsdemux.so; do',
    '  if [ -f "' + PAYLOAD_W25_DMX + '/$so" ]; then replace_file "' + PAYLOAD_W25_DMX + '/$so" "' + W25_DMX_DEST + '/$so" && log "installed $so"; else log "note: ' + PAYLOAD_W25_DMX + '/$so absent; its demuxer override skipped"; fi',
    'done',
    // Stage the parser by rename so an existing mapping keeps its previous bytes.
    'P7_SOURCE="' + PAYLOAD_W25_DMX + '/libgstvideoparsersbad.so"',
    'if [ -f "$P7_SOURCE" ]; then',
    '  replace_file "$P7_SOURCE" "$MYPARSE" && log "installed libgstvideoparsersbad.so" || log "WARN: staging the Profile 7 parser failed"',
    'else',
    '  rm -f "$MYPARSE" || log "WARN: could not remove the previously staged Profile 7 parser"',
    'fi',
    // Full Dolby Vision's plugin, optional. Mirrors install.sh step 2c.
    'FEL_SOURCE="' + PAYLOAD_W25_DMX + '/libgstdovifel.so"',
    'if [ -f "$FEL_SOURCE" ]; then',
    '  replace_file "$FEL_SOURCE" "$MYFEL" && log "installed libgstdovifel.so" || log "WARN: staging the Full Dolby Vision plugin failed"',
    'else',
    '  rm -f "$MYFEL" || log "WARN: could not remove the previously staged Full Dolby Vision plugin"',
    'fi',
    // The 10-bit H.264 decoder, optional. Mirrors install.sh step 2c.
    'HI10_SOURCE="' + PAYLOAD_W25_DMX + '/libgsthi10dec.so"',
    'if [ -f "$HI10_SOURCE" ]; then',
    '  replace_file "$HI10_SOURCE" "$MYHI10" && log "installed libgsthi10dec.so" || log "WARN: staging the 10-bit H.264 plugin failed"',
    'else',
    '  rm -f "$MYHI10" || log "WARN: could not remove the previously staged 10-bit H.264 plugin"',
    'fi',
    // 2d. Seed first-run audio defaults (only when no config exists yet).
    w25GainConfSeedScript(DTS_GAIN_CONF),
    w25GainConfSeedScript(THD_GAIN_CONF),
    // 3. Unmount any stale binds so overrides are generated from PRISTINE /etc
    //    -- and so the preflight below fingerprints the PRISTINE stock plugins.
    //    w25_drop_binds falls back to a lazy detach (plain umount of
    //    libgstlibav.so fails with "target is busy" while WebAppMgr has it
    //    mapped) and prints WARN_UNMOUNT= for anything that survives even that.
    'w25_pt_stop || exit 1',
    "w25_drop_binds",
    // 3a. Generate the codec-capability override (insert TRUEHD+MLP after DTSE).
    'base64 -d > /tmp/dts25_cap.awk <<\'B64CAP\'',
    b64cap,
    "B64CAP",
    'if [ -f "' + W25_CFG_LIVE + '" ]; then',
    '  if grep -q \'"TRUEHD"\' "' + W25_CFG_LIVE + '"; then cp -f "' + W25_CFG_LIVE + '" "' + W25_CFG_OVR + '"; log "capability already has TRUEHD; copied as-is";',
    '  else awk -f /tmp/dts25_cap.awk "' + W25_CFG_LIVE + '" > "' + W25_CFG_OVR + '" && log "generated capability override (TRUEHD+MLP after DTSE)" || log "WARN: capability override failed"; fi',
    'else log "WARN: ' + W25_CFG_LIVE + ' not present"; fi',
    // 3b. Generate the gstcool.conf override (avdec_truehd/mlp=310 rank lever).
    'base64 -d > /tmp/dts25_gc.awk <<\'B64GC\'',
    b64gc,
    "B64GC",
    'if [ -f "' + W25_GC_LIVE + '" ]; then',
    '  if grep -q \'^avdec_truehd=\' "' + W25_GC_LIVE + '"; then cp -f "' + W25_GC_LIVE + '" "' + W25_GC_OVR + '"; log "gstcool already has avdec_truehd; copied as-is";',
    '  else awk -f /tmp/dts25_gc.awk "' + W25_GC_LIVE + '" > "' + W25_GC_OVR + '" && log "generated gstcool override (avdec_truehd/mlp=310, adecswitch=320 for playbin3 only)" || log "WARN: gstcool override failed"; fi',
    'else log "WARN: ' + W25_GC_LIVE + ' not present"; fi',
    'rm -f /tmp/dts25_cap.awk /tmp/dts25_gc.awk 2>/dev/null',
    // 4b. Compatibility preflight, READ-ONLY. Ask the script we just installed to
    //     run its own gate (W25_CHECK=1): fingerprint the three stock plugins we
    //     shadow, match them against the verified-sets table, and confirm every
    //     staged payload object's dynamic dependencies resolve on THIS TV. Asking
    //     the installed script keeps one authored copy of the gate instead of a
    //     second one here that could drift from it.
    'CHECK=$(W25_CHECK=1 FORCE="$FORCE" sh "' + W25_INIT_SCRIPT + '" 2>/dev/null)',
    'GATE_VERDICT=$(printf "%s\\n" "$CHECK" | sed -n "s/^VERDICT=//p" | head -n1)',
    'GATE_REASON=$(printf "%s\\n" "$CHECK" | sed -n "s/^REASON=//p" | head -n1)',
    'GATE_LABEL=$(printf "%s\\n" "$CHECK" | sed -n "s/^LABEL=//p" | head -n1)',
    'GATE_CANFORCE=$(printf "%s\\n" "$CHECK" | sed -n "s/^CANFORCE=//p" | head -n1)',
    'GATE_LOADER=$(printf "%s\\n" "$CHECK" | sed -n "s/^LOADER=//p" | head -n1)',
    'GATE_STAGED=$(printf "%s\\n" "$CHECK" | sed -n "s/^LOADER_STAGED=//p" | head -n1)',
    'log "preflight: verdict=$GATE_VERDICT canforce=$GATE_CANFORCE loader=$GATE_LOADER staged=$GATE_STAGED reason=$GATE_REASON"',
    // Refuse BEFORE the boot hook exists, so a refused TV is left with nothing
    // that runs at boot -- not even a hook that would re-refuse and re-toast.
    // LOADER_STAGED=0 means a CORE object never made it out of the app payload --
    // a packaging fault, reported as REFUSED=payload so it reads differently from
    // "this TV cannot load our libraries". A demux-less payload is NOT this case:
    // the demuxers are optional and the gate skips them when absent.
    'if [ "$GATE_LOADER" != "ok" ]; then',
    '  if [ "$GATE_STAGED" = 0 ]; then',
    '    log "REFUSED: core payload incomplete -- $GATE_LOADER"',
    '    echo "REFUSED=payload"',
    '  else',
    '    log "REFUSED: loader gate -- $GATE_LOADER"',
    '    echo "REFUSED=loader"',
    '  fi',
    '  echo "REASON=$GATE_LOADER"',
    '  w25_refuse_stand_down',
    '  exit 0',
    'fi',
    'case "$GATE_VERDICT" in',
    '  verified|forced) log "gate: $GATE_VERDICT -- $GATE_REASON${GATE_LABEL:+ [$GATE_LABEL]}" ;;',
    '  *)',
    '    log "REFUSED: $GATE_VERDICT -- $GATE_REASON"',
    '    echo "REFUSED=$GATE_VERDICT"',
    '    echo "REASON=$GATE_REASON"',
    '    echo "CANFORCE=$GATE_CANFORCE"',
    '    w25_refuse_stand_down',
    '    exit 0 ;;',
    'esac',
    // 4c. Link the boot hook (only now that the gate has passed).
    'mkdir -p "$(dirname "' + W25_HOOK + '")"',
    'if [ -L "' + W25_HOOK + '" ] || [ -e "' + W25_HOOK + '" ]; then rm -f "' + W25_HOOK + '"; fi',
    'ln -s "' + W25_INIT_SCRIPT + '" "' + W25_HOOK + '" && log "linked boot hook ' + W25_HOOK + '"',
    // 5. Apply now + restart the media pipeline. The init script re-runs the same
    //    gate, records the pristine fingerprints in stock.fp, binds, and commits
    //    the registry only if all five elements survive -- so it can still refuse
    //    here, on the post-bind pipeline proof, after standing itself down.
    'APPLY=$(W25_NO_APPDTS=1 FORCE="$FORCE" sh "' + W25_INIT_SCRIPT + '" 2>/dev/null)',
    'log "apply: $(printf "%s" "$APPLY" | tr "\\n" " ")"',
    'case "$APPLY" in',
    '  *ERROR=*) printf "%s\\n" "$APPLY"; exit 1 ;;',
    '  *REFUSED=*)',
    '    printf "%s\\n" "$APPLY" | grep -e "^REFUSED=" -e "^REASON=" -e "^WARN_UNMOUNT="',
    '    log "=== enable (webos25 DTS+TrueHD) refused on apply ==="',
    '    exit 0 ;;',
    '  *APPLIED=*) ;;',
    '  *) echo "ERROR=The boot script did not finish. Restart the TV, then try again."; exit 1 ;;',
    'esac',
    // 6. What an older release or install.sh left outside the app's folder.
    'MOVING=0',
    'rm -rf ' + homeDirs(OLD_HOME),
    'log "=== enable (webos25 DTS+TrueHD) done ==="',
    'echo "VERDICT=$GATE_VERDICT"',
    'echo "LABEL=$GATE_LABEL"',
    'echo OK',
    "exit 0"
  ]).join("\n");
}

/** The shared disable body, WITHOUT the terminating `echo OK` / `exit 0`, so
 *  uninstall can extend it by appending steps. It used to be built by regexing
 *  those two lines back off the finished disable script, which would have
 *  silently become a no-op the day that tail changed -- and a no-op there means
 *  uninstall quietly stops removing state.
 *
 *  Drops the boot hook, then every bind (lazily when a live mapping holds one
 *  busy), then puts a clean STOCK registry back. Both routines come from
 *  W25_COMPAT_SH, i.e. the same authored text the boot script uses. */
function w25DisableSteps() {
  return [
    "set -u",
    'LOG=' + LOG,
    'W25_LOG=' + LOG,
    'log() { echo "[dts25-disable $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    'log "=== disable (webos25) start ==="'
  ].concat(W25_COMPAT_SH, [
    'w25_pt_stop_soft',
    'w25_kmod_stop_soft',
    'w25_guard_stop',
    'if [ -L "' + W25_HOOK + '" ] || [ -e "' + W25_HOOK + '" ]; then rm -f "' + W25_HOOK + '" && log "removed boot hook"; else log "boot hook not present"; fi',
    // Prints WARN_UNMOUNT=<targets> and returns non-zero if a target survived even
    // a lazy detach, i.e. the revert did not actually happen. Surfaced to the
    // caller below rather than swallowed.
    'w25_drop_binds',
    // Our registry goes with its bind. Releases up to 2.113 copied it over LG's instead,
    // and one that names removed plugins breaks other apps' audio (a real C5, 2026-07-23),
    // so that one is rebuilt from LG's own plugins.
    //
    // The RESULT is captured, not discarded: uninstall must not delete plugins that are
    // still bound or registered, and Disable must not report a clean revert then either.
    'if { ! w25_plugin_binds_present && ! w25_reg_is_ours; } || w25_stock_registry; then REG_REVERTED=1; else REG_REVERTED=0; fi',
    'echo "REG_REVERTED=$REG_REVERTED"',
    // The opt-in plugins' copies go once no registry names them. The choices stay.
    'rm -f "$FEL_LIVE" "$HI10_LIVE"',
    '[ "$REG_REVERTED" != 1 ] || { w25_fel_drop; w25_hi10_drop; }',
    'if killall starfish-media-pipeline 2>>"$LOG"; then log "restarted media pipeline"; else log "note: media pipeline not running"; fi',
    // Show DTS tracks in apps: with the TV unable to decode DTS, apps must not keep
    // being offered DTS tracks. configd keeps the value as an override and applies
    // it at every boot, so put the factory value back, and drop the marker so the
    // switch says Off and the next Enable does not apply it again. An installed
    // script older than gate 47 has no such mode and would apply.
    //
    // If configd did not answer, edidType keeps listing dts and Remove would still go
    // on to delete everything: say so instead of reporting a clean revert.
    // The HDMI hook stays while either switch wants it.
    'rm -f "' + W25_HDMI_DTS_FLAG + '"',
    'if grep -q "W25_APPDTS=on|off" "' + W25_INIT_SCRIPT + '" 2>/dev/null; then',
    '  EDID_NOW=$(W25_APPDTS=off sh "' + W25_INIT_SCRIPT + '" 2>/dev/null | sed -n "s/^EDIDTYPE=//p")',
    // The factory value, read as the boot script's w25_edid_stock does: that function is not in this script.
    "  EDID_STOCK=$(grep -o '\"edidType\":\"[^\"]*\"' \"$LLS\" 2>/dev/null | head -n1 | sed 's/.*:\"//; s/\"$//')",
    '  case $EDID_NOW in *dts*) [ "$EDID_NOW" = "$EDID_STOCK" ] || echo "WARN_EDID=$EDID_NOW" ;; esac',
    'fi',
    'rm -f "' + W25_APPDTS_FLAG + '"',
    'log "=== disable (webos25) done ==="'
  ]);
}

/** disable (webOS 25). Keeps the staged libs AND stock.fp: Disable is meant to be
 *  reversed by Enable, and dropping stock.fp would also discard a recorded
 *  `forced=1` opt-in and the baseline that lets a later boot tell a firmware
 *  change apart from an unverified TV. */
function w25Disable() {
  return w25DisableSteps().concat([
    'echo OK',
    "exit 0"
  ]).join("\n");
}

/** uninstall (webOS 25): disable + remove our folders, the app's and the old ones outside
 *  it, and the recorded stock fingerprints. stock.fp lives inside dts25 so the rm -rf already covers
 *  it; removing it explicitly keeps the intent visible and still holds if that
 *  directory removal fails. Addressed by its own JS constant, never through the
 *  shell's $FP. */
function w25Uninstall() {
  return w25DisableSteps().concat(dtsxOffLines(), [
    // A Try anyway must not outlive Remove, even when the deferral below keeps W25_DEST.
    'rm -f "' + W25_SINK_TRY_FLAG + '" "' + W25_PLAIN_TRY_FLAG + '"',
    // DELETION IS GATED ON THE REGEN, exactly as uninstall.sh gates step 3 on
    // REG_OK. Deleting the plugins while the live registry still names them is the
    // failure that broke other apps' audio on a real C5 (2026-07-23) and that LG's
    // stack does not recover from -- so on failure keep everything and report a
    // deferral instead of "OK".
    'if [ "$REG_REVERTED" = 1 ]; then',
    '  rm -f "' + W25_STOCK_FP + '" 2>/dev/null',
    '  rm -rf ' + homeDirs(NEW_HOME) + " " + homeDirs(OLD_HOME) + ' && log "removed our folders in ' + NEW_HOME + ' and ' + OLD_HOME + '"',
    '  rm -f /run/dts25/home',
    'else',
    '  log "DEFERRED: kept our folders because LG registry rebuild failed"',
    '  echo "UNINSTALL_DEFERRED=1"',
    'fi',
    'echo OK',
    "exit 0"
  ]).join("\n");
}

module.exports = {
  w25ExpectedInitMd5: w25ExpectedInitMd5,
  w25Enable: w25Enable,
  w25Disable: w25Disable,
  w25Uninstall: w25Uninstall
};
