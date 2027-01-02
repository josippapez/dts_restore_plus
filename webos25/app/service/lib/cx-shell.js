/* CX shell builders, and the C1 TrueHD and passthrough steps that share the CX init
 * script. Split out of service.js; the code is moved as it was. */
"use strict";

var HD44_DIR = require("./constants").HD44_DIR;
var HD44_FILES = require("./constants").HD44_FILES;
var HD44_INIT_SCRIPT = require("./constants").HD44_INIT_SCRIPT;
var HD44_TRY_FLAG = require("./constants").HD44_TRY_FLAG;
var LOG = require("./constants").LOG;
var PAYLOAD_44 = require("./constants").PAYLOAD_44;
var PAYLOAD_C1 = require("./constants").PAYLOAD_C1;
var PAYLOAD_LM21U = require("./constants").PAYLOAD_LM21U;
var PAYLOAD_CX = require("./constants").PAYLOAD_CX;
var PAYLOAD_CX_DTS = require("./constants").PAYLOAD_CX_DTS;
var PAYLOAD_CX_THD = require("./constants").PAYLOAD_CX_THD;
var PAYLOAD_CX_EAC3 = require("./constants").PAYLOAD_CX_EAC3;
var PAYLOAD_CX_P7 = require("./constants").PAYLOAD_CX_P7;
var W25_FEL_LIVE = require("./constants").W25_FEL_LIVE;
var W25_P7_DV = require("./constants").W25_P7_DV;
var C1_DOVIP7 = require("./cx-constants").C1_DOVIP7;
var C1_LITE_MODEL = require("./cx-constants").C1_LITE_MODEL;
var C1_DOVIP7_RANK = require("./cx-constants").C1_DOVIP7_RANK;
var C1_DTSDEC_RANK = require("./cx-constants").C1_DTSDEC_RANK;
var C1_FEL = require("./cx-constants").C1_FEL;
var C1_FEL_FLAG = require("./cx-constants").C1_FEL_FLAG;
var C1_HTTPS = require("./cx-constants").C1_HTTPS;
var C1_HTTPS_FLAG = require("./cx-constants").C1_HTTPS_FLAG;
var C1_HTTPS_RUN = require("./cx-constants").C1_HTTPS_RUN;
var C1_HTTPS_LIVE = require("./cx-constants").C1_HTTPS_LIVE;
var C1_NETTLE = require("./cx-constants").C1_NETTLE;
var C1_NETTLE_SHA256 = require("./cx-constants").C1_NETTLE_SHA256;
var CX_NETTLE_SHA256 = require("./cx-constants").CX_NETTLE_SHA256;
var C1_GAINS = require("./cx-constants").C1_GAINS;
var C1_GST = require("./cx-constants").C1_GST;
var C1_PT_FLAG = require("./cx-constants").C1_PT_FLAG;
var C1_PT_DD_FLAG = require("./cx-constants").C1_PT_DD_FLAG;
var LM21U_SH = require("./cx-constants").LM21U_SH;
var LM21U_P7_WORD = require("./cx-constants").LM21U_P7_WORD;
var LM21U_FEL_DRIVER_SH = require("./cx-constants").LM21U_FEL_DRIVER_SH;
var PT_WATCH_LOOP = require("./cx-constants").PT_WATCH_LOOP;
var C1_PT_RUN = require("./cx-constants").C1_PT_RUN;
var C1_RPU_LIB = require("./cx-constants").C1_RPU_LIB;
var C1_RPU_SHA256 = require("./cx-constants").C1_RPU_SHA256;
var P7_OWN_FLAG = require("./cx-constants").P7_OWN_FLAG;
var O20_SH = require("./cx-constants").O20_SH;
var C1_THD = require("./cx-constants").C1_THD;
var C1_THD_FLAG = require("./cx-constants").C1_THD_FLAG;
var C1_THD_RANK = require("./cx-constants").C1_THD_RANK;
var CX_EAC3 = require("./cx-constants").CX_EAC3;
var CX_EAC3_FLAG = require("./cx-constants").CX_EAC3_FLAG;
var C1_VDEC = require("./cx-constants").C1_VDEC;
var C1_VDEC_SHA256 = require("./cx-constants").C1_VDEC_SHA256;
var CX_DCA_RANK = require("./cx-constants").CX_DCA_RANK;
var CX_DOWNMIX = require("./cx-constants").CX_DOWNMIX;
var CX_DIRS = require("./cx-constants").CX_DIRS;
var CX_DIRS_NOW = require("./cx-constants").CX_DIRS_NOW;
var CX_ENV_CONF = require("./cx-constants").CX_ENV_CONF;
var CX_GST = require("./cx-constants").CX_GST;
var CX_GST_LIBS = require("./cx-constants").CX_GST_LIBS;
var CX_GST_TARGET = require("./cx-constants").CX_GST_TARGET;
var CX_HOOK = require("./cx-constants").CX_HOOK;
var CX_INIT_SCRIPT = require("./cx-constants").CX_INIT_SCRIPT;
var CX_OPTED_IN = require("./cx-constants").CX_OPTED_IN;
var OLD_CX = require("./cx-constants").OLD_CX;
var OLD_HOME = require("./cx-constants").OLD_HOME;
var linkHomeLines = require("./cx-constants").linkHomeLines;
var linksGuardLines = require("./cx-constants").linksGuardLines;
var C2_HOOK = require("./cx-constants").C2_HOOK;
var MKV_HOOK = require("./cx-constants").MKV_HOOK;
var GSTCOOL = require("./cx-constants").GSTCOOL;
var GSTCOOL_TMP = require("./cx-constants").GSTCOOL_TMP;
var dtsxMoveLines = require("./dtsx").dtsxMoveLines;
var dtsxOffLines = require("./dtsx").dtsxOffLines;

/* True for a bind of ours on LG's registry path: the boot script's, init_4.4.sh's, or one
 * whose file was since replaced. Needs unlinked(). */
var OUR_REGISTRY_BIND = 'our_registry_bind() { [ "$1" -ef /tmp/gst_1_0_registry.arm.bin ] || [ "$1" -ef /run/dts25/registry.bin ] || unlinked "$1"; }';
var UNLINKED = 'unlinked() { set -- $(ls -ld "$1" 2>/dev/null); [ "${2:-}" = 0 ]; }';

/* =======================================================================
 * CX mechanism shell builders  (mirror repo-root install.sh / init_dts.sh)
 * ===================================================================== */

/** The boot-time CX init script (mirrors init_dts.sh; constants baked in). */
function cxInitScriptBody() {
  var libLoop = [
    'for lib in ' + CX_GST_LIBS.join(" ") + '; do',
    '  src="' + CX_GST + '/$lib"',
    '  target="' + CX_GST_TARGET + '/$lib"',
    '  [ -f "$src" ] || continue',
    '  if grep -q " $target " /proc/mounts 2>/dev/null; then log "$lib already overridden";',
    '  else log "overriding $target"; mount -n --bind -o ro "$src" "$target" || log "WARN: bind mount failed for $lib"; fi',
    'done'
  ].join("\n");

  return [
    "#!/bin/sh",
    "# CX DTS-restore boot init (mirrors repo-root init_dts.sh).",
    "# Generated by DTS Enabler (io.github.josippapez.dtsenabler). Do not edit by hand.",
    "# Original library set never modified -> fully reversible. Always exits 0.",
    "set -u",
    CX_DIRS,
    "LOG=" + LOG,
    'log() { echo "[dts_restore-cx $*]" >> "$LOG" 2>/dev/null; }',
    "# A bind of a file that has since been removed shows a link count of 0.",
    "# shellcheck disable=SC2046 # split ls -ld into its fields",
    UNLINKED,
    "# A bind of ours on LG's registry path: this script's, init_4.4.sh's (DTS-HD), or one",
    "# whose file was since replaced.",
    OUR_REGISTRY_BIND,
    "# LG keeps one media player started ahead of use, and it read the registry and the ranks",
    "# when it started. The one from boot did that before the binds below and has no DTS",
    '# decoder: the first play after a restart said "This video does not support audio" (#86).',
    "# An idle one is ended, and LG starts the next. It is idle when LG lists no pipeline of",
    '# type "media", the only type that runs in this player: webOS 25 answers an empty list, a',
    '# CX (04.64.00) an object whose data is "pipeline empty", or, as on a tester\'s after every',
    '# restart, a list with only the TV input\'s "avconnector" entry. One is left running when a',
    '# "media" entry is listed, when no entry names a type, or when LG does not answer.',
    'retire_idle_players() {',
    "  # The C1's busybox predates 1.30: its timeout takes the seconds as -t SECS.",
    "  if timeout -t 1 true 2>/dev/null; then t3='timeout -t 3'; else t3='timeout 3'; fi",
    '  for player in $(pidof starfish-media-pipeline 2>/dev/null); do',
    '    for _ in 1 2; do',
    "      active=$($t3 luna-send -n 1 luna://com.webos.media/getActivePipelines '{}' </dev/null 2>/dev/null | tr -d '\\r\\n')",
    "      case \"$(printf '%s' \"$active\" | tr -d ' \\t')\" in",
    "        '[]'|'{'*'\"data\":\"pipelineempty\"'*) ;;",
    "        '['*'\"type\":\"media\"'*) log \"media player $player left running, LG lists a media pipeline: $(printf '%s' \"$active\" | cut -c1-160)\"; return 0 ;;",
    "        '['*'\"type\":\"'*']') ;;",
    "        *) log \"media player $player left running, LG did not say it is idle: $(printf '%s' \"${active:-no answer}\" | cut -c1-160)\"; return 0 ;;",
    '      esac',
    '    done',
    '    kill -TERM "$player" 2>/dev/null && log "ended idle media player $player, started before the registry was bound"',
    '  done',
    '}',
    "# The compiled decoders read their settings through this link.",
    linkHomeLines("$DTS_HOME").join("\n"),
    "BAKED_GST_REGISTRY=\"\"",
    '[ -f "' + CX_ENV_CONF + '" ] && . "' + CX_ENV_CONF + '"',
    "# C1/G1 (GStreamer 1.16): Enable stages a dtsdec there. It decodes DTS, or passes",
    "# it to an optical/ARC receiver when passthrough is on. A Realtek webOS 5 TV has a",
    "# 1.14 build there only while passthrough is on, with a marker: see GAINS in step 4.",
    'GST116="" GAINS=""',
    '[ -f "' + C1_GST + '/libgstdtsdec.so" ] && GST116="' + C1_GST + '"',
    '[ -n "$GST116" ] && [ -f "' + C1_GAINS + '" ] && GAINS=1',
    'PT_FLAG=' + C1_PT_FLAG,
    'PT_RUN=' + C1_PT_RUN,
    "# webOS 6 has no TrueHD decoder: the app stages one while its switch is on",
    "# (experimental). In a directory of its own, so it is scanned with or without",
    "# the dtsdec above.",
    'THD116=""',
    '[ -f "' + C1_THD + '/libgsttruehddec.so" ] && THD116="' + C1_THD + '"',
    "# webOS 5: DTS as Dolby Digital Plus 5.1 (experimental), staged while its switch is on. A",
    "# parser, so GStreamer picks it before any decoder and it needs no rank. That holds for the",
    "# dtsdec of a Realtek TV too, so while DTS goes to the receiver this one stays out.",
    'EAC3=""',
    '[ -z "$GAINS" ] && [ -f "' + CX_EAC3_FLAG + '" ] && [ -f "' + CX_EAC3 + '/libgstdtseac3.so" ] && EAC3="' + CX_EAC3 + '"',
    "# Dolby Vision Profile 7 wrapper: for the video decoder of a C1, G1, CX or GX, and for the two",
    "# builds of librpu_m.so it was first made for. It no longer uses that library.",
    'P7_DV=' + W25_P7_DV,
    'DOVIP7=""',
    "# A TV with the LM21U chip has no librpu_m.so and a parser of its own, with the chip's name in it.",
    "# It is used while one of the two experimental switches is on.",
    'P7_WORD="" P7_WORD_FILE=' + LM21U_P7_WORD,
    'if grep -q LM21U "' + C1_DOVIP7 + '/libgstdovip7.so" 2>/dev/null; then',
    '  [ ! -f "' + P7_OWN_FLAG + '" ] || P7_WORD=base',
    '  if [ -f "' + C1_FEL_FLAG + '" ]; then',
    '    if ' + LM21U_FEL_DRIVER_SH + '; then P7_WORD=full; else log "FEL off: the video driver has no calls for the second layer"; fi',
    '  fi',
    '  [ -z "$P7_WORD" ] || DOVIP7="' + C1_DOVIP7 + '"',
    'elif [ -f "' + C1_DOVIP7 + '/libgstdovip7.so" ]; then',
    '  rpu_sha=$(sha256sum "' + C1_RPU_LIB + '" 2>/dev/null)',
    '  case "${rpu_sha%% *}" in',
    '    ' + C1_RPU_SHA256 + ') DOVIP7="' + C1_DOVIP7 + '" ;;',
    '    *) if ' + O20_SH + '; then DOVIP7="' + C1_DOVIP7 + '"',
    '       else log "P7 parser skipped: this is not the video decoder of a C1 or CX"; fi ;;',
    '  esac',
    'fi',
    "# Full Dolby Vision (FEL), experimental: the app stages the plugin while its switch",
    "# is on. It takes the P7 wrapper's place (its rank is built in), so it needs that one, and",
    "# a video decoder firmware it was checked with.",
    'FEL_LIVE=' + W25_FEL_LIVE,
    'FEL="" FEL_WHY=""',
    'if [ -f "' + C1_FEL + '/libgstdovifel.so" ]; then',
    '  vdec_sha=$(sha256sum "' + C1_VDEC + '" 2>/dev/null)',
    '  if [ -z "$DOVIP7" ]; then FEL_WHY="the P7 parser is not in use"',
    '  else case "${vdec_sha%% *}" in',
    '    ' + C1_VDEC_SHA256 + ') FEL="' + C1_FEL + '" ;;',
    '    *) FEL_WHY="unrecognized vdec.bin (${vdec_sha%% *})" ;;',
    '  esac; fi',
    'fi',
    "# C1/G1 and CX faster HTTPS films, experimental: the app stages both files while its switch",
    "# is on, and they are used only over the libnettle of 03.53.45 (C1) or 04.64.00 (CX).",
    "# They run from /run: a registry that names a deleted plugin leaves every app without http.",
    "# An older copy is replaced, never written over, as a player may have it loaded.",
    'HTTPS_RUN=' + C1_HTTPS_RUN,
    'HTTPS="" HTTPS_WHY=""',
    'if [ -f "' + C1_HTTPS + '/libgstsoup.so" ]; then',
    '  nettle_sha=$(sha256sum "' + C1_NETTLE + '" 2>/dev/null)',
    '  if [ "${nettle_sha%% *}" != ' + C1_NETTLE_SHA256 + ' ] && [ "${nettle_sha%% *}" != ' + CX_NETTLE_SHA256 + ' ]; then HTTPS_WHY="unrecognized libnettle.so.4 (${nettle_sha%% *})"',
    '  elif mkdir -p "$HTTPS_RUN" && cp -f "' + C1_HTTPS + '/libnettle-fast.so" "$HTTPS_RUN/nettle.new" && chmod 644 "$HTTPS_RUN/nettle.new" &&',
    '       mv -f "$HTTPS_RUN/nettle.new" "$HTTPS_RUN/libnettle.so.4" && cp -f "' + C1_HTTPS + '/libgstsoup.so" "$HTTPS_RUN/soup.new" &&',
    '       chmod 644 "$HTTPS_RUN/soup.new" && mv -f "$HTTPS_RUN/soup.new" "$HTTPS_RUN/libgstsoup.so"; then HTTPS=$HTTPS_RUN',
    '  else HTTPS_WHY="the files could not be copied to $HTTPS_RUN"; fi',
    'fi',
    "# listed FILE FACTORY: that registry has it. Without the file GStreamer would scan.",
    'listed() { [ -s "$1" ] && GST_REGISTRY_1_0="$1" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 "$2" >/dev/null 2>&1; }',
    "# 1) Override the GStreamer plugins LG nerfed (guarded against double-mount).",
    libLoop,
    "# 2) Refresh the GStreamer registry (regenerated in /tmp, bound over the real path).",
    "#    A bound registry is rebuilt when it lists dtsdec, truehddec, dtseac3, dovip7, dovifel or",
    "#    our libgstsoup and it is not staged now, or the other way round.",
    'REG="${GST_REGISTRY_1_0:-$BAKED_GST_REGISTRY}"',
    'REBOUND=""',
    'if [ -n "$REG" ] && [ -f "$REG" ]; then',
    '  THD_REG=""',
    '  grep -q "/truehd116/libgsttruehddec.so" "$REG" && THD_REG=1',
    '  EAC3_REG=""',
    '  grep -q "/eac3/libgstdtseac3.so" "$REG" && EAC3_REG=1',
    '  P7_REG=""',
    '  grep -q "/dovip7/libgstdovip7.so" "$REG" && P7_REG=1',
    '  FEL_REG=""',
    '  grep -q "/fel/libgstdovifel.so" "$REG" && FEL_REG=1',
    '  HTTPS_REG=""',
    '  grep -q "$HTTPS_RUN/libgstsoup.so" "$REG" && HTTPS_REG=1',
    '  if grep -q " $REG " /proc/mounts 2>/dev/null &&',
    '     { if [ -n "$GST116" ]; then grep -q "$GST116/libgstdtsdec.so" "$REG"; else ! grep -q "/gst116/libgstdtsdec.so" "$REG"; fi; } &&',
    '     [ "$THD_REG" = "${THD116:+1}" ] && [ "$EAC3_REG" = "${EAC3:+1}" ] && [ "$P7_REG" = "${DOVIP7:+1}" ] && [ "$FEL_REG" = "${FEL:+1}" ] && [ "$HTTPS_REG" = "${HTTPS:+1}" ]; then log "registry already overridden";',
    '  else',
    '    log "refreshing GStreamer registry"',
    '    export GST_REGISTRY_1_0=/tmp/gst_1_0_registry.arm.bin',
    '    # GST_PLUGIN_PATH_1_0 replaces GST_PLUGIN_PATH, so keep the one in use.',
    '    P=${GST_PLUGIN_PATH_1_0-${GST_PLUGIN_PATH-}}',
    "    # Our binds come off first, down to LG's file. A file bound under another bind can be",
    "    # neither removed nor replaced (EBUSY), and init_4.4.sh binds its registry over this",
    "    # one's: on a CX tester's TV with DTS-HD on, Enable kept the registry from the last",
    "    # restart (#86). And nothing can be bound over a bind of a file since removed (ENOENT).",
    "    # The top bind is looked at, not /proc/mounts: that lists the real path, and LG's",
    "    # /mnt/flash/data is a symlink on a CX. init_4.4.sh runs after this script and binds",
    "    # its own again.",
    '    while our_registry_bind "$REG" && umount "$REG" 2>/dev/null; do :; done',
    '    while :; do',
    "      # GStreamer keeps the first plugin of a name, so our libgstsoup.so goes before LG's.",
    '      D=""',
    '      for d in "$HTTPS" "$GST116" "$THD116" "$EAC3" "$DOVIP7" "$FEL"; do [ -n "$d" ] && D="${D:+$D:}$d"; done',
    '      [ -z "$D$HTTPS_WHY" ] || export GST_PLUGIN_PATH_1_0="$D${D:+${P:+:}}$P"',
    "      # LG runs its services with GST_REGISTRY_UPDATE=no, and GStreamer then keeps a registry",
    "      # file it finds: a decoder a switch staged after boot was only picked up at the next",
    "      # restart. Without the file it scans, as at boot.",
    '      rm -f "$GST_REGISTRY_1_0"',
    '      GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 > /dev/null 2>&1',
    "      # Every app's http playback needs souphttpsrc.",
    '      if [ -n "$HTTPS" ] && ! listed "$GST_REGISTRY_1_0" souphttpsrc; then',
    '        HTTPS="" HTTPS_WHY="the registry failed with it"',
    '        log "HTTPS removed: $HTTPS_WHY; rescanning without it"',
    '        continue',
    '      fi',
    "      # FEL is the most optional part: DTS and Profile 7 never depend on it.",
    '      [ -n "$FEL" ] || break',
    '      listed "$GST_REGISTRY_1_0" dovifelparse && listed "$GST_REGISTRY_1_0" dovip7parse && break',
    '      FEL="" FEL_WHY="the registry failed with it"',
    '      log "FEL removed: $FEL_WHY; rescanning without it"',
    '    done',
    '    chmod 644 "$GST_REGISTRY_1_0" 2>/dev/null',
    '    chown :compositor "$GST_REGISTRY_1_0" 2>/dev/null',
    '    if mount -n --bind "$GST_REGISTRY_1_0" "$REG"; then REBOUND=1; else log "WARN: registry bind failed"; fi',
    '  fi',
    'fi',
    "#    Check whether dovip7parse is confirmed in the live registry; /run/dts25/p7-dv",
    "#    is only created below once its rank is also present in /tmp/gstcool.conf.",
    'P7_READY=0',
    'REG_REAL=$(realpath "$REG" 2>/dev/null || echo "$REG")',
    'if [ -n "$DOVIP7" ] && [ -n "$REG" ] && grep -q " $REG_REAL " /proc/mounts 2>/dev/null &&',
    '   GST_REGISTRY_1_0="$REG" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 dovip7parse >/dev/null 2>&1; then',
    '  P7_READY=1',
    'fi',
    "# 3) Raise avdec_dca priority + apply the stereo downmix coefficients.",
    "#    A rank file written by an install without dtsdec is rebuilt from LG's.",
    'if [ -n "$GST116" ] && [ -f "' + GSTCOOL_TMP + '" ] && ! grep -q "^dtsdec=" "' + GSTCOOL_TMP + '"; then',
    '  umount "' + GSTCOOL + '" 2>/dev/null',
    '  rm -f "' + GSTCOOL_TMP + '"',
    'fi',
    'if [ ! -f "' + GSTCOOL_TMP + '" ] && [ -f "' + GSTCOOL + '" ]; then',
    '  log "overriding ' + GSTCOOL + '"',
    '  if [ -n "$GST116" ]; then',
    '    # dtsdec is compiled at rank 256: put it above avdec_dca, in the same section.',
    '    sed -e "s/avdec_dca=0/avdec_dca=' + CX_DCA_RANK + '/" -e \'/avdec_dca=/a\\',
    "dtsdec=" + C1_DTSDEC_RANK + "' \"" + GSTCOOL + '" > "' + GSTCOOL_TMP + '"',
    '  else',
    '    sed "s/avdec_dca=0/avdec_dca=' + CX_DCA_RANK + '/" "' + GSTCOOL + '" > "' + GSTCOOL_TMP + '"',
    '  fi',
    '  {',
    '    echo ""',
    '    echo "[downmix]"',
    '    echo "front=' + CX_DOWNMIX.front + '"',
    '    echo "center=' + CX_DOWNMIX.center + '"',
    '    echo "lfe=' + CX_DOWNMIX.lfe + '"',
    '    echo "rear=' + CX_DOWNMIX.rear + '"',
    '    echo "rear2=' + CX_DOWNMIX.rear2 + '"',
    '  } >> "' + GSTCOOL_TMP + '"',
    '  mount -n --bind "' + GSTCOOL_TMP + '" "' + GSTCOOL + '" || log "WARN: gstcool bind failed"',
    'fi',
    "#    truehddec gets its rank in the same file while it is staged, and loses it",
    "#    when it is not. Written in place: the file is bound, and a new one would",
    "#    leave the bind on the old.",
    'if [ -n "$THD116" ] && [ -f "' + GSTCOOL_TMP + '" ] && ! grep -q "^truehddec=" "' + GSTCOOL_TMP + '"; then',
    '  new=$(sed \'/avdec_dca=/a\\',
    "truehddec=" + C1_THD_RANK + "' \"" + GSTCOOL_TMP + '") && printf \'%s\\n\' "$new" > "' + GSTCOOL_TMP + '"',
    '  if grep -q "^truehddec=" "' + GSTCOOL_TMP + '"; then log "truehddec ranked ' + C1_THD_RANK + '"; else log "WARN: could not rank truehddec"; fi',
    'elif [ -z "$THD116" ] && grep -q "^truehddec=" "' + GSTCOOL_TMP + '" 2>/dev/null; then',
    '  new=$(sed \'/^truehddec=/d\' "' + GSTCOOL_TMP + '") && printf \'%s\\n\' "$new" > "' + GSTCOOL_TMP + '"',
    '  log "truehddec\'s rank removed"',
    'fi',
    'if [ "$P7_READY" = 1 ] && [ -f "' + GSTCOOL_TMP + '" ] && ! grep -q "^dovip7parse=" "' + GSTCOOL_TMP + '"; then',
    '  new=$(sed \'/avdec_dca=/a\\',
    "dovip7parse=" + C1_DOVIP7_RANK + "' \"" + GSTCOOL_TMP + '") && printf \'%s\\n\' "$new" > "' + GSTCOOL_TMP + '"',
    '  if grep -q "^dovip7parse=" "' + GSTCOOL_TMP + '"; then log "dovip7parse ranked ' + C1_DOVIP7_RANK + '"; else log "WARN: could not rank dovip7parse"; fi',
    'elif [ "$P7_READY" != 1 ] && grep -q "^dovip7parse=" "' + GSTCOOL_TMP + '" 2>/dev/null; then',
    '  new=$(sed \'/^dovip7parse=/d\' "' + GSTCOOL_TMP + '") && printf \'%s\\n\' "$new" > "' + GSTCOOL_TMP + '"',
    '  log "dovip7parse\'s rank removed"',
    'fi',
    "#    The word first: a film that starts in between must not find the marker without it.",
    'if [ "$P7_READY" = 1 ] && [ -n "$P7_WORD" ]; then mkdir -p "$(dirname "$P7_WORD_FILE")" && echo "$P7_WORD" > "$P7_WORD_FILE"; else rm -f "$P7_WORD_FILE"; fi',
    'if [ "$P7_READY" = 1 ] && grep -q "^dovip7parse=" "' + GSTCOOL_TMP + '" 2>/dev/null; then',
    '  mkdir -p "$(dirname "$P7_DV")" && : > "$P7_DV"',
    "  # Each film notes there how many of its RPUs were converted, from LG's player, which isn't root.",
    '  : >> "$FEL_LIVE.log"; chmod 666 "$FEL_LIVE.log" 2>/dev/null',
    'else',
    '  rm -f "$P7_DV"',
    'fi',
    "#    LG's player isn't root. dovifelparse writes its log from there, and reads how many",
    "#    picture buffers LG's video decoder adds: 4, or 2 with the driver's lite model.",
    'if [ -n "$FEL" ] && [ -f "$P7_DV" ] && listed "$REG" dovifelparse; then',
    '  FEL_SPARE=2; [ "$(cat "' + C1_LITE_MODEL + '" 2>/dev/null)" != N ] || FEL_SPARE=4',
    '  echo "$FEL_SPARE" > "$FEL_LIVE"; : >> "$FEL_LIVE.log"; chmod 666 "$FEL_LIVE.log" 2>/dev/null',
    '  log "FEL on: profile 7 films use their enhancement layer ($FEL_SPARE spare buffers)"',
    'else',
    '  rm -f "$FEL_LIVE"',
    '  [ -z "$FEL" ] || FEL_WHY="it is not in LG\'s registry, or Profile 7 is off"',
    '  [ -z "$FEL_WHY" ] || log "FEL off: $FEL_WHY"',
    'fi',
    "#    On an LM21U TV there is no FEL plugin: the word tells the parser, and the chip gets both layers.",
    'if [ -n "$P7_WORD" ] && [ -f "$P7_DV" ]; then',
    '  [ "$P7_WORD" != full ] || : > "$FEL_LIVE"',
    '  log "P7 plays as Dolby Vision, LM21U parser: $P7_WORD"',
    'fi',
    "#    Our libgstsoup.so notes there, from LG's player, which libnettle it got.",
    'if [ -n "$HTTPS" ] && listed "$REG" souphttpsrc && grep -q "$HTTPS_RUN/libgstsoup.so" "$REG"; then',
    '  : >> "$HTTPS_RUN.log"; chmod 666 "$HTTPS_RUN.log" 2>/dev/null; : > "' + C1_HTTPS_LIVE + '"',
    '  log "HTTPS on: LG\'s player loads the faster libnettle"',
    'else',
    '  rm -f "' + C1_HTTPS_LIVE + '"',
    '  [ -z "$HTTPS" ] || HTTPS_WHY="it is not in LG\'s registry"',
    '  [ -z "$HTTPS_WHY" ] || log "HTTPS off: $HTTPS_WHY"',
    'fi',
    "#    After the ranks: the next player reads them as it starts.",
    '[ -z "$REBOUND" ] || retire_idle_players',
    "# 4) Passthrough opt-in (C1 dtsdec only): a watcher writes",
    '#    "<its pid> <soundOutput> <soundOutputDigital>" on every sound settings',
    "#    change. dtsdec passes DTS through only while that pid is alive and the",
    "#    output is an optical/ARC receiver on Pass Through.",
    '#    The C1\'s kill -0 "" succeeds, so a missing pid is checked on its own.',
    'pid=$(cat "$PT_RUN/watcher.pid" 2>/dev/null)',
    '# A watcher from before renderer-ok never answers dtsdec, and on a plain kill its guard puts the old',
    '# metadata type back, which is noise once DTS plays.',
    'if [ -n "$pid" ] && [ -z "$GAINS" ] && [ ! -f "$PT_RUN/renderer-ok" ]; then',
    '  pkill -9 -P "$pid"; kill -9 "$pid" 2>/dev/null',
    '  rm -f "$PT_RUN/sound-output" "$PT_RUN/watcher.pid"; pid=',
    'fi',
    'if [ -n "$GST116" ] && [ -f "$PT_FLAG" ] && { [ -z "$pid" ] || ! kill -0 "$pid" 2>/dev/null; }; then',
    '  mkdir -p "$PT_RUN"',
    '  : > "$PT_RUN/renderer-ok"',
    '  (',
    '    read -r MY _ < /proc/self/stat',
    '    echo "$MY" > "$PT_RUN/watcher.pid"',
    '    trap \'rm -f "$PT_RUN/sound-output" "$PT_RUN/watcher.pid" "$PT_RUN/renderer-ok"\' EXIT',
    "    trap 'exit 0' INT TERM HUP",
  ].concat(marsGuardLines(), [
    '    # LG\'s PCM renderer scales the samples while its metadata type is above 1, and Dolby MAT leaves',
    '    # it at 3: the bitstream turns into noise. dtsdec names each stream it wants to pass through and',
    '    # waits. The type is set to 0 here, as root, and the stream\'s name goes into renderer-ok.',
    '    # Without that answer dtsdec decodes. Nothing is put back: LG sets the type itself for each',
    '    # stream it decodes.',
    '    # Never read a status, lstatus or prop file below /proc/aaudio: that makes the audio DSP print,',
    '    # which has crashed one.',
    '    # A Realtek TV has no such renderer.',
    '    if [ -z "$GAINS" ]; then (',
    '      # Any LG decoder that is open sets a type above 1, except AC-3, E-AC-3 and AAC.',
    '      ren_zero() {',
    '        for d in /proc/aaudio/processors/*/[Dd][Ee][Cc]_*/*/; do',
    '          case "$d" in *"*"*|*/dec_ddp/*|*/dec_heaac/*) ;; *) why="LG\'s decoder ${d#*/processors/} is open"; return 1 ;; esac',
    '        done',
    '        why="LG\'s PCM renderer was not found"',
    '        for d in /proc/aaudio/processors/dsp1/PCMREN_P0/*/; do',
    '          [ -d "$d" ] || return 1',
    '          echo "0x64040004 0" > "${d}cmd" || { why="LG\'s PCM renderer did not take the order"; return 1; }',
    '        done',
    '      }',
    '      last= ask=',
    '      read -r last < "$PT_RUN/last-decision"',
    '      while w= && read -r w < "$PT_RUN/watcher.pid" && [ "$w" = "$MY" ]; do',
    '        line=',
    '        read -r line < "$PT_RUN/last-decision"',
    '        if [ -n "$line" ] && [ "$line" != "$last" ]; then',
    '          last=$line ask= said=',
    '          case "${line#* }" in "passthrough "*) ask=${line##*#} ;; esac',
    '        fi',
    '        if [ -n "$ask" ]; then',
    '          if ren_zero; then',
    '            echo "$ask" > "$PT_RUN/renderer-ok.tmp" && mv -f "$PT_RUN/renderer-ok.tmp" "$PT_RUN/renderer-ok"',
    '            log "PCM renderer at metadata type 0 for DTS"; ask=',
    '          elif [ "$why" != "$said" ]; then said=$why; log "WARN: $why, so DTS is decoded"; fi',
    '        fi',
    '        usleep 200000 || sleep 1',
    '      done',
    '    ) & fi',
  ], PT_WATCH_LOOP, [
    '  ) </dev/null >/dev/null 2>&1 &',
    '  log "sound-output watcher started"',
    'fi',
    "# With the app removed while the TV is on, take our links away."
  ], linksGuardLines("$DTS_HOME", "/run/dtsc1/links.pid", [CX_HOOK, C2_HOOK, MKV_HOOK]), [
    "# A non-zero webosbrew init script trips the failsafe that disables ALL root",
    "# customisations on the next boot, so always succeed.",
    "# DTS-HD runs last, over this script's binds. It does nothing without its marker, so the",
    "# switch never edits this file. One line, so an older app's DTS-HD switch finds no bare",
    "# exit 0 to add its own run to.",
    '[ -f "' + HD44_INIT_SCRIPT + '" ] && sh "' + HD44_INIT_SCRIPT + '" </dev/null; exit 0'
  ]).join("\n");
}

/** The boot script's part that holds LG's gains at 0 dB on a Realtek webOS 5 TV (#129), run by the
 *  sound-output watcher. gstdtsdec114.c has the other side. */
function marsGuardLines() {
  return [
    "    # Realtek (sound card Mars): on each film LG's audio service sets a gain on the decoder",
    "    # input and on the ARC output (-3 dB and +3 dB on a 55NANO916NA), and the bitstream turns",
    "    # into loud noise. dtsdec names each stream that may go out and sends silence. Both gains",
    "    # go to 0 dB here, as root, and once they stayed there for five looks (a second) the",
    "    # stream's name goes into gains-ok, and dtsdec sends the bitstream. LG may set them again",
    "    # mid-film, so they are looked at all the time. LG's values go back once the stream ends.",
    "    # With a film from USB on a 55NANO916NA, the player has dtsdec loaded and DTS goes out, but its",
    "    # word never gets into last-decision. Nobody knows why. So a player that has dtsdec loaded",
    "    # counts too, once a second, unless its own word is there.",
    '    if [ -n "$GAINS" ]; then',
    "      # The player can't create files here, so it gets this one to write to.",
    '      : >> "$PT_RUN/last-decision"; chmod 666 "$PT_RUN/last-decision"',
    '      (',
    "        if timeout -t 1 true; then T='timeout -t 2'; else T='timeout 2'; fi",
    '        GI="iface=MIXER,name=\'Gain Input\'" GO="iface=MIXER,name=\'Gain Output\'" U=8388608',
    '        read -r ME _ < /proc/self/stat',
    '        id= end= good=0 bad=0 last= old0= old1= olda= quiet= n=0',
    '        arc() { read -r _ o m < "$PT_RUN/sound-output"; } 2>/dev/null',
    '        quiet_player() {',
    '          o= m=; arc; [ "$o $m" = "external_arc passThrough" ] || return 1',
    '          for p in $(pidof starfish-media-pipeline); do',
    '            case "$last" in *"#$p."*) continue ;; esac',
    '            grep -q libgstdtsdec "/proc/$p/maps" && return 0',
    '          done',
    '          return 1',
    '        }',
    '        vals() { $T amixer -c 0 cget "$1" | sed -n \'s/^ *: values=//p\'; }',
    '        put() { $T amixer -q -c 0 cset "$1" "$2"; }',
    "        # g0 and g1: the two decoder inputs, ga: ARC. By place, so any other layout is refused.",
    '        gains() {',
    '          i=$(vals "$GI") o=$(vals "$GO")',
    '          IFS=,; set -- $i $o; unset IFS',
    '          [ "$#" = 33 ] && [ "$1" = 0 ] && [ "$3" = 1 ] || return 1',
    '          g0=$2 g1=$4 ga=${30}',
    '        }',
    "        # 0 is mute: silence, and LG's to lift.",
    '        off() { [ "$1" != "$U" ] && [ "$1" != 0 ]; }',
    '        level() { ! off "$g0" && ! off "$g1" && ! off "$ga"; }',
    '        # 0: at 0 dB already, 1: put there now, 2: it did not work.',
    '        hold() {',
    '          gains || return 2',
    '          level && return 0',
    '          was="$g0 $g1 $ga"',
    '          if off "$g0"; then old0=$g0; put "$GI" "1,0,$U"; fi',
    '          if off "$g1"; then old1=$g1; put "$GI" "1,1,$U"; fi',
    '          if off "$ga"; then olda=$ga; put "$GO" "32,$U,0"; fi',
    '          gains && level || return 2',
    '          log "LG gains $was -> 0 dB"; return 1',
    '        }',
    "        # Only a gain that is still at 0 dB: LG may have set the next film's already.",
    '        restore() {',
    '          if [ -n "$old0$old1$olda" ] && gains; then',
    '            [ -z "$old0" ] || [ "$g0" != "$U" ] || put "$GI" "1,0,$old0"',
    '            [ -z "$old1" ] || [ "$g1" != "$U" ] || put "$GI" "1,1,$old1"',
    '            [ -z "$olda" ] || [ "$ga" != "$U" ] || put "$GO" "32,$olda,0"',
    '            gains; log "LG gains back to $g0 $g1 $ga"',
    '          fi',
    '          id= end= old0= old1= olda= quiet=',
    '        }',
    '        # On Turn off: dtsdec may pass DTS through for up to a second more.',
    '        trap \'rm -f "$PT_RUN/gains-ok"; [ -z "$id" ] || { sleep 2; restore; }\' EXIT',
    "        trap 'exit 0' INT TERM HUP",
    '        rm -f "$PT_RUN/gains-ok"',
    '        read -r last < "$PT_RUN/last-decision"',
    '        while w= && read -r w < "$PT_RUN/watcher.pid" && [ "$w" = "$MY" ]; do',
    '          line=',
    '          read -r line < "$PT_RUN/last-decision"',
    '          if [ -n "$line" ] && [ "$line" != "$last" ]; then',
    '            last=$line',
    '            rm -f "$PT_RUN/gains-ok"',
    '            case "${line#* }" in',
    '              "passthrough "*"#"*) id=${line##*#} end= good=0 bad=0 quiet= ;;',
    '              *) end=10 ;;   # what the sound buffer still holds plays for a moment',
    '            esac',
    '          fi',
    '          n=$((n + 1))',
    '          if [ "$n" -ge 5 ]; then',
    '            n=0',
    '            if [ -n "$quiet" ]; then quiet_player || end=0',
    '            elif [ -z "$id" ] && quiet_player; then',
    '              id=$p.0 quiet=1 end= good=0 bad=0; log "player $p has dtsdec loaded and left no word: holding the LG gains"',
    '            fi',
    '          fi',
    '          if [ -n "$id" ]; then',
    '            [ -d "/proc/${id%%.*}" ] || end=0',
    '            if [ "$end" = 0 ]; then rm -f "$PT_RUN/gains-ok"; restore',
    '            else',
    '              hold',
    '              case $? in',
    '                0) good=$((good + 1)) bad=0 ;;',
    '                1) good=0 bad=0 ;;',
    '                *) good=0 bad=$((bad + 1))',
    '                   [ "$bad" != 3 ] || { rm -f "$PT_RUN/gains-ok"; log "WARN: LG gains stay at ${g0-?} ${g1-?} ${ga-?}, so DTS is decoded"; } ;;',
    '              esac',
    '              [ "$good" != 5 ] || [ -n "$end" ] || { echo "$ME $id" > "$PT_RUN/gains-ok.tmp" && mv -f "$PT_RUN/gains-ok.tmp" "$PT_RUN/gains-ok"; }',
    '              [ -z "$end" ] || end=$((end - 1))',
    '            fi',
    '          fi',
    '          usleep 200000 || sleep 1',
    '        done',
    '      ) &',
    '    fi'
  ];
}

/** Write the CX boot script from this app version. Its last line runs the 4.4 DTS-HD
 *  opt-in's boot script. */
function cxInitScriptWrite() {
  return [
    'base64 -d > "' + CX_INIT_SCRIPT + '" <<\'B64EOF\'',
    Buffer.from(cxInitScriptBody(), "utf8").toString("base64"),
    "B64EOF",
    'chmod 0755 "' + CX_INIT_SCRIPT + '" && log "wrote ' + CX_INIT_SCRIPT + '"'
  ];
}

/* Moves what 2.113 and older kept under /var/lib/webosbrew: cx_carry copies the settings,
 * cx_drop_old deletes the old folders once nothing uses them. The SSH installer's folder
 * (dts_restore) is not ours. Its passthrough choice is in dtsc1 too, and Enable has always
 * taken that over. */
var CX_SETTINGS = "dtsc1/passthrough dtsc1/passthrough-dd dtsc1/truehd dtsc1/dv-fel dts25/4.4/enabled dts25/4.4/hbr dts25/4.4/ddp-test dts25/4.4/try-untested-libs dts25/passthrough dts25/passthrough-hd";
var CX_MOVE_FNS = [
  'cx_carry() {',
  '  mkdir -p "$DTS_HOME/dtsc1" "$DTS_HOME/log" || return 1',
  '  [ -d ' + OLD_CX + ' ] || [ -d ' + OLD_HOME + '/dtsc1 ] || return 0',
  '  for f in ' + CX_SETTINGS + '; do',
  '    if [ -f "' + OLD_HOME + '/$f" ]; then mkdir -p "$(dirname "$DTS_HOME/$f")" && cp -f "' + OLD_HOME + '/$f" "$DTS_HOME/$f" || return 1',
  '    elif [ -d ' + OLD_CX + ' ]; then rm -f "${DTS_HOME:?}/${f:?}"; fi',
  '  done',
  // Enable wrote it, so DTS was turned on here before the app asked on an untested TV.
  '  [ ! -f ' + OLD_CX + '/init_dts.sh ] || : > "' + CX_OPTED_IN + '"',
  '}',
  'cx_drop_old() {',
  '  [ ! -f ' + OLD_HOME + '/dtsenabler/hd-4.4.log ] || cat ' + OLD_HOME + '/dtsenabler/hd-4.4.log >> "$HD44_LOG"',
  '  rm -rf ' + OLD_CX + ' ' + OLD_HOME + '/dtsc1 ' + OLD_HOME + '/dts25/4.4',
  '  rm -f ' + OLD_HOME + '/dtsenabler/hd-4.4.log ' + OLD_HOME + '/dts25/passthrough ' + OLD_HOME + '/dts25/passthrough-hd /var/tmp/gst-inspect.log',
  '  rmdir ' + OLD_HOME + '/dts25 ' + OLD_HOME + '/dtsenabler 2>/dev/null',
  '  return 0',
  '}'
].join("\n");

/* Enable with the 4.4 opt-in on refreshes the files its boot chain runs. Only Turn on
 * staged them, so after an app update Enable kept running the old init_4.4.sh. */
function hd44RefreshSteps() {
  return [
    'if [ -f "' + HD44_DIR + '/enabled" ]; then (',
    '  for f in ' + HD44_FILES + '; do',
    '    [ -f "' + PAYLOAD_44 + '/$f" ] || continue',
    '    cp -f "' + PAYLOAD_44 + '/$f" "' + HD44_DIR + '/$f.new" && mv -f "' + HD44_DIR + '/$f.new" "' + HD44_DIR + '/$f" || exit 1',
    '  done',
    '  chmod 0755 "' + HD44_INIT_SCRIPT + '"; log "refreshed the 4.4 DTS-HD files"',
    ') fi'
  ].join("\n");
}

/** enable (CX): stage the payload and the boot script beside the live ones, then swap, link the
 *  boot hook and apply. Up to the swap a failure leaves the TV as it was; after it, stock.
 *  c1: also stage the GStreamer 1.16 dtsdec, which only the C1 profile may load.
 *  forced: the user pressed Try anyway on a TV that isn't on the tested list. */
function cxEnable(c1, forced) {
  return [
    "set -u",
    "umask 022",
    CX_DIRS,
    'LOG=' + LOG,
    'log() { echo "[dts_restore-cx-install $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    'log "=== enable (cx) start ==="',
    'cx_fail() { log "FAILED: $1"; rm -rf "${DTS_HOME:?}/cx.new"',
    // The DTS:X switch looks in installed/dts25 as soon as that exists, and its files have not moved.
    '  [ ! -d ' + OLD_CX + ' ] || { rm -rf "${DTS_HOME:?}/dts25/4.4"; rm -f "${DTS_HOME:?}/dts25/passthrough" "${DTS_HOME:?}/dts25/passthrough-hd"; rmdir "${DTS_HOME:?}/dts25" 2>/dev/null; }',
    '  echo "ERROR=$1"; exit 0; }',
    'NO_ROOM="The files could not be copied to the app\'s folder. Is the TV\'s storage full?"',
    CX_MOVE_FNS,
    UNLINKED,
    OUR_REGISTRY_BIND,
    'rm -rf "${DTS_HOME:?}/cx.new"',
    'cx_carry || cx_fail "$NO_ROOM"',
    // 1. Stage the .so payload from the app. Never in place: players map the live files.
    'CX_DIR="$DTS_HOME/cx.new"',
    'mkdir -p "' + CX_GST + '" || cx_fail "$NO_ROOM"',
    'n=0; for f in "' + PAYLOAD_CX + '"/*.so; do [ -f "$f" ] || continue; cp -f "$f" "' + CX_GST + '/" || cx_fail "$NO_ROOM"; n=$((n+1)); done',
    '[ "$n" -gt 0 ] || cx_fail "The app is incomplete. Install it again."',
    'log "staged $n .so from ' + PAYLOAD_CX + '"'
  ].concat(c1 ? [
    // Optional: without it, DTS decodes through the CX payload as before.
    'DTSDEC="' + PAYLOAD_C1 + '"; if ' + LM21U_SH + '; then DTSDEC="' + PAYLOAD_LM21U + '"; fi',
    'if mkdir -p "' + C1_GST + '" && cp -f "$DTSDEC/libgstdtsdec.so" "' + C1_GST + '/"; then log "staged the GStreamer 1.16 dtsdec from ${DTSDEC##*/}";',
    'else rm -rf "' + C1_GST + '"; log "WARN: GStreamer 1.16 dtsdec not staged; DTS decodes with the CX payload only"; fi',
    // C1 Dolby Vision Profile 7: matroska gated on /run/dts25/p7-dv + dovip7parse wrapper.
    'if [ -f "' + PAYLOAD_C1 + '/libgstmatroska.so" ]; then cp -f "' + PAYLOAD_C1 + '/libgstmatroska.so" "' + CX_GST + '/libgstmatroska.so" || cx_fail "$NO_ROOM"; log "staged the P7 matroskademux"; fi',
    'if [ -f "$DTSDEC/libgstdovip7.so" ] && mkdir -p "' + C1_DOVIP7 + '" && cp -f "$DTSDEC/libgstdovip7.so" "' + C1_DOVIP7 + '/"; then log "staged the P7 HEVC wrapper";',
    'else rm -rf "' + C1_DOVIP7 + '"; fi',
    // Only with the experimental Full Dolby Vision switch on. The boot script checks the TV.
    'if [ -f "' + C1_FEL_FLAG + '" ] && [ "$DTSDEC" = "' + PAYLOAD_C1 + '" ]; then ' + c1FelStage() + ' || log "WARN: Full Dolby Vision plugin not staged"; fi',
  ] : [
    // Only with the experimental profile 7 switch on, and Full Dolby Vision on top of it. The boot script checks the TV.
    'if [ -f "' + P7_OWN_FLAG + '" ]; then',
    '  ' + cxP7Stage() + ' || log "WARN: the Dolby Vision profile 7 files were not staged"',
    '  [ ! -f "' + C1_FEL_FLAG + '" ] || ' + c1FelStage(true) + ' || log "WARN: Full Dolby Vision plugin not staged"',
    'fi',
    // A Realtek TV with the passthrough switch on. Checked again: a firmware update may have come in between.
    'if [ -f "' + C1_PT_FLAG + '" ]; then',
    marsPrereq(),
    '  [ "$MARS_OK" != 1 ] || ' + marsStage() + ' || log "WARN: the DTS decoder was not staged; DTS is decoded"',
    'fi'
  ]).concat([
    // Only with the experimental faster HTTPS switch on. The boot script checks the TV.
    'if [ -f "' + C1_HTTPS_FLAG + '" ]; then ' + c1HttpsStage() + ' || log "WARN: faster HTTPS not staged"; fi',
    // Only with the experimental TrueHD switch on. Without it TrueHD is silent, as on a stock TV.
    'if [ -f "' + C1_THD_FLAG + '" ]; then',
    '  ' + c1TrueHdStage(!c1) + ' || log "WARN: TrueHD decoder not staged; TrueHD stays silent"',
    'fi',
    // Only with DTS as Dolby Digital Plus on, which is offered on webOS 5 alone.
    (c1 ? ':' : 'if [ -f "' + CX_EAC3_FLAG + '" ]; then ' + cxEac3Stage() + ' || log "WARN: Dolby Digital Plus converter not staged"; fi'),

    // 2. Bake the GStreamer registry path from THIS exec session (boot has none).
    'if [ -n "${GST_REGISTRY_1_0:-}" ] && [ -f "${GST_REGISTRY_1_0:-}" ]; then',
    '  printf "BAKED_GST_REGISTRY=\\"%s\\"\\n" "$GST_REGISTRY_1_0" > "' + CX_ENV_CONF + '" && log "baked registry $GST_REGISTRY_1_0"',
    'else log "WARN: GST_REGISTRY_1_0 not in exec env; boot will rely on init-time refresh only"; : > "' + CX_ENV_CONF + '"; fi',
    // 3. Write the init script.
  ]).concat(cxInitScriptWrite(), [
    '[ -s "' + CX_INIT_SCRIPT + '" ] && [ -f "' + CX_ENV_CONF + '" ] || cx_fail "$NO_ROOM"',
    'CX_DIR="$DTS_HOME/cx"',
    hd44RefreshSteps() + ' || cx_fail "$NO_ROOM"',
    // 4. Swap it in and make the boot hook a link to it: with the app gone it points nowhere.
    'rm -rf "${DTS_HOME:?}/cx.old"; [ ! -d "$CX_DIR" ] || mv "$CX_DIR" "$DTS_HOME/cx.old" || cx_fail "$NO_ROOM"',
    'if ! { mv "$DTS_HOME/cx.new" "$CX_DIR" && mkdir -p "$(dirname "' + CX_HOOK + '")" && rm -f "' + CX_HOOK + '.new" &&',
    '     ln -s "' + CX_INIT_SCRIPT + '" "' + CX_HOOK + '.new" && mv -f "' + CX_HOOK + '.new" "' + CX_HOOK + '"; }; then',
    '  rm -rf "${CX_DIR:?}"; rm -f "' + CX_HOOK + '.new"; [ ! -d "$DTS_HOME/cx.old" ] || mv "$DTS_HOME/cx.old" "$CX_DIR"',
    '  cx_fail "The boot script could not be installed."',
    'fi',
    'log "installed boot hook ' + CX_HOOK + '"',
    // 5. What runs from the old folders stops, or it would run on after they are deleted.
    'if [ -d ' + OLD_CX + ' ]; then',
    '  [ ! -f ' + OLD_HOME + '/dts25/4.4/init_4.4.sh ] || HD44=stop sh ' + OLD_HOME + '/dts25/4.4/init_4.4.sh </dev/null',
    '  ' + c1WatcherStop(),
    // A registry of the old folders names plugins that are about to go.
    '  while our_registry_bind "${GST_REGISTRY_1_0:-}" && umount "$GST_REGISTRY_1_0" 2>/dev/null; do :; done',
    '  rm -f /tmp/gst_1_0_registry.arm.bin',
    'fi',
    // A bind of the files just replaced comes off, so that the boot script binds the new ones.
    'for lib in ' + CX_GST_LIBS.join(" ") + '; do',
    '  t="' + CX_GST_TARGET + '/$lib"',
    '  while grep -q " $t " /proc/mounts 2>/dev/null && ! [ "$t" -ef "' + CX_GST + '/$lib" ]; do umount "$t" 2>/dev/null || umount -l "$t" 2>/dev/null || break; done',
    'done',
    'sh "' + CX_INIT_SCRIPT + '" </dev/null',
    // 6. Not one plugin over LG's own: back to stock rather than half on.
    'BOUND=0; for f in "' + CX_GST + '"/*.so; do [ ! "' + CX_GST_TARGET + '/${f##*/}" -ef "$f" ] || BOUND=1; done',
    'if [ "$BOUND" = 0 ]; then',
    '  ( ' + cxOffLines().join("\n") + ' )',
    '  cx_fail "LG\'s media plugins could not be replaced, so DTS stays off."',
    'fi',
    (forced ? ': > "' + CX_OPTED_IN + '"; echo VERDICT=forced' : ':'),
    dtsxMoveLines().join("\n"),
    'rm -rf "${DTS_HOME:?}/cx.old"; cx_drop_old',
    'log "=== enable (cx) done ==="',
    'echo OK',
    "exit 0"
  ]).join("\n");
}

/* While the files are still in the old folders, a switch moves them first, as Apply does: a new
 * boot script or decoder must not end up beside old ones. */
function cxMoveFirst(c1) {
  return [
    CX_DIRS_NOW,
    'if [ "$OLD_LAYOUT" = 1 ] && [ -e "' + CX_HOOK + '" ]; then',
    '  MOVED=$(',
    cxEnable(c1),
    '  )',
    '  case "$MOVED" in *ERROR=*) echo "$MOVED"; exit 1 ;; esac',
    'fi',
    CX_DIRS_NOW
  ].join("\n");
}

/** disable (CX): remove boot hook + best-effort unmount. Original libs untouched. */
function cxDisable() {
  return ["set +e", CX_DIRS_NOW, CX_MOVE_FNS].concat(cxOffLines(), [
    dtsxMoveLines().join("\n"),
    'if [ "$OLD_LAYOUT" = 1 ]; then',
    CX_DIRS,
    '  if cx_carry; then cx_drop_old; else log "WARN could not move the settings; they stay in the old folders"; fi',
    'fi',
    'log "=== disable (cx) done ==="',
    'echo OK'
  ]).join("\n");
}
function cxOffLines() {
  var lines = [
    'LOG=' + LOG,
    'log() { echo "[dts_restore-cx-disable $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    // Same umount -> umount -l fallback the webOS 25 path uses. The "target is
    // busy because WebAppMgr has the .so mapped" evidence was measured on a C5,
    // not on CX hardware, so this is consistency rather than a proven CX bug --
    // but a plain umount that fails here would leave the override applied while
    // Disable reported success, which is the hazard either way.
    'cx_umount() {',
    '  grep -q " $1 " /proc/mounts 2>/dev/null || return 0',
    '  if umount "$1" 2>/dev/null; then log "unmounted $1"; return 0; fi',
    '  if umount -l "$1" 2>/dev/null; then log "lazy-detached busy bind $1 (a live mapping held it)"; return 0; fi',
    '  log "WARN could not unmount $1, even lazily"',
    '  return 1',
    '}',
    'log "=== disable (cx) start ==="',
    // 4.4 DTS-HD first: its watcher goes before the registry bind it relies on. The choice stays for
    // the next Turn on, as on webOS 25 (#151), but not one tried on LG libraries nobody has tested.
    'if [ -f "' + HD44_INIT_SCRIPT + '" ]; then [ ! -f "' + HD44_TRY_FLAG + '" ] || rm -f "' + HD44_DIR + '/enabled" "' + HD44_TRY_FLAG + '"; HD44=stop sh "' + HD44_INIT_SCRIPT + '" </dev/null; log "stopped 4.4 DTS-HD"; fi',
    'if [ -e "' + CX_HOOK + '" ] || [ -L "' + CX_HOOK + '" ]; then rm -f "' + CX_HOOK + '" "' + CX_HOOK + '.new" && log "removed boot hook"; else log "boot hook not present"; fi',
    c1WatcherStop()
  ];
  CX_GST_LIBS.forEach(function (lib) {
    var dst = CX_GST_TARGET + "/" + lib;
    lines.push('cx_umount "' + dst + '"');
  });
  lines.push('cx_umount "' + GSTCOOL + '"');
  lines.push('rm -f "' + GSTCOOL_TMP + '" "' + W25_P7_DV + '" "' + LM21U_P7_WORD + '" "' + W25_FEL_LIVE + '" "' + C1_HTTPS_LIVE + '" 2>/dev/null');
  // Every registry bind of ours on the baked path: init_4.4.sh's is bound over the boot
  // script's. The top bind is looked at, not /proc/mounts as cx_umount does: on a CX the
  // baked path goes through a symlink, the mounts list the real one, and both binds stayed.
  lines.push(UNLINKED);
  lines.push(OUR_REGISTRY_BIND);
  lines.push('if [ -f "' + CX_ENV_CONF + '" ]; then . "' + CX_ENV_CONF + '"; fi');
  lines.push('while our_registry_bind "${BAKED_GST_REGISTRY:-}"; do');
  lines.push('  if umount "$BAKED_GST_REGISTRY" 2>/dev/null; then log "unmounted $BAKED_GST_REGISTRY"');
  lines.push('  elif umount -l "$BAKED_GST_REGISTRY" 2>/dev/null; then log "lazy-detached busy bind $BAKED_GST_REGISTRY (a live mapping held it)"');
  lines.push('  else log "WARN could not unmount $BAKED_GST_REGISTRY, even lazily"; break; fi');
  lines.push('done');
  return lines;
}

/** uninstall (CX): disable + remove our folders. */
function cxUninstall() {
  return [
    // The DTS:X switch is offered on any profile whose arccontroller reads the env file.
    // Before Turn off, which would move it.
    CX_DIRS,
    dtsxOffLines().join("\n"),
    cxDisable().replace(/\necho OK$/, ""),
    CX_DIRS,
    'rm -rf "${CX_DIR:?}" "${DTS_HOME:?}/cx.new" "${DTS_HOME:?}/cx.old" "${DTS_HOME:?}/dtsc1" "${DTS_HOME:?}/dts25/4.4" && log "removed the files in $DTS_HOME"',
    'rm -f "${DTS_HOME:?}/dts25/passthrough" "${DTS_HOME:?}/dts25/passthrough-hd" "${DTS_HOME:?}/dts25/rx-plays-dtshd"',
    'rmdir "${DTS_HOME:?}/dts25" 2>/dev/null',
    // Also when Turn off could not move the settings out of them.
    'cx_drop_old',
    'echo OK'
  ].join("\n");
}

/** Stage the TrueHD decoder, the 1.14.4 build on a CX and the 1.16.2 build on a C1; a failed
 *  copy leaves none behind. The directory keeps the C1's name: both boot scripts and
 *  init_4.4.sh look for it there. */
function c1TrueHdStage(cx) {
  return '{ mkdir -p "' + C1_THD + '" && cp -f "' + (cx ? PAYLOAD_CX_THD : PAYLOAD_C1) + '/libgsttruehddec.so" "' + C1_THD + '/" && log "staged the TrueHD decoder" || { rm -rf "' + C1_THD + '"; false; }; }';
}

/** C1 TrueHD decoding on/off, experimental. The boot script does the rest both ways: it
 *  rescans the registry and adds or removes truehddec's rank to match what is staged. It is
 *  rewritten first: a tester updated the app without pressing Enable and kept one from
 *  before the switch existed. */
function c1TrueHdSteps(on, cx) {
  return [
    cxMoveFirst(!cx),
    'LOG=' + LOG,
    'log() { echo "[dts_restore-cx-truehd $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    '[ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ] || { echo "ERROR=Turn on DTS first."; exit 1; }'
  ].concat(on && cx ? [
    cxTrueHdPrereq(),
    '[ "$CXTHD_OK" = 1 ] || { echo "ERROR=TrueHD decoding is not available on this TV."; exit 1; }'
  ] : []).concat(on ? [
    c1TrueHdStage(cx) + ' || { echo "ERROR=The TrueHD decoder could not be copied."; exit 1; }',
    'mkdir -p "$(dirname "' + C1_THD_FLAG + '")" && : > "' + C1_THD_FLAG + '"'
  ] : [
    'rm -f "' + C1_THD_FLAG + '"',
    'rm -rf "' + C1_THD + '"'
  ]).concat(cxInitScriptWrite(), [
    'sh "' + CX_INIT_SCRIPT + '" </dev/null',
    c1TrueHdProbe(),
    'echo OK'
  ]).join("\n");
}

/** Stage the DTS to Dolby Digital Plus converter as a new file: a player may still map the old one. */
function cxEac3Stage() {
  return '{ rm -rf "' + CX_EAC3 + '"; mkdir -p "' + CX_EAC3 + '" && cp -f "' + PAYLOAD_CX_EAC3 + '/libgstdtseac3.so" "' + CX_EAC3 + '/" && log "staged the Dolby Digital Plus converter" || { rm -rf "' + CX_EAC3 + '"; false; }; }';
}

/** DTS as Dolby Digital Plus 5.1 on/off on webOS 5, experimental. The boot script does the
 *  rest, as for TrueHD. */
function cxEac3Steps(on) {
  return [
    cxMoveFirst(false),
    'LOG=' + LOG,
    'log() { echo "[dts_restore-cx-eac3 $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    '[ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ] || { echo "ERROR=Turn on DTS first."; exit 1; }'
  ].concat(on ? [
    marsPrereq(),
    cxEac3Prereq(),
    '[ "$EAC3_OK" = 1 ] || { echo "ERROR=This TV can\'t turn DTS into Dolby Digital Plus."; exit 1; }',
    cxEac3Stage() + ' || { echo "ERROR=The converter could not be copied."; exit 1; }',
    // Not ": >": where that can't write, the shell ends there.
    '{ mkdir -p "$(dirname "' + CX_EAC3_FLAG + '")" && echo on > "' + CX_EAC3_FLAG + '"; } || { rm -rf "' + CX_EAC3 + '"; echo "ERROR=The switch could not be saved."; exit 1; }'
  ] : [
    'rm -f "' + CX_EAC3_FLAG + '"',
    'rm -rf "' + CX_EAC3 + '"'
  ]).concat(cxInitScriptWrite(), [
    'sh "' + CX_INIT_SCRIPT + '" </dev/null',
    cxEac3Probe(),
    'echo OK'
  ]).join("\n");
}

/** Sets EAC3_OK=1 on a Realtek TV (marsPrereq, which has to run first) whose own GStreamer loads the
 *  converter, from a scan of that one file into a registry nobody else reads (cxTrueHdPrereq says why).
 *  A CX has another chip and LG decoder, and nobody has tried the converter there. */
function cxEac3Prereq() {
  return [
    'EAC3_OK=0',
    'if [ "$MARS_OK" = 1 ] && [ -f "' + PAYLOAD_CX_EAC3 + '/libgstdtseac3.so" ] && THD_PROBE=$(mktemp -d 2>/dev/null) && [ -d "$THD_PROBE" ]; then',
    privateScan(PAYLOAD_CX_EAC3, "dtseac3parse") + '; then EAC3_OK=1; fi',
    '  rm -rf "$THD_PROBE"',
    'fi'
  ].join("\n");
}

/** EAC3_REG: 1 when the registry LG's player reads lists dtseac3parse. */
function cxEac3Probe() {
  return 'echo "EAC3_REG=$(. "' + CX_ENV_CONF + '" 2>/dev/null; grep -q "/eac3/libgstdtseac3.so" "${BAKED_GST_REGISTRY:-/nonexistent}" 2>/dev/null && echo 1 || echo 0)"';
}

/** CX, for cxEnable: the MKV reader that hands profile 7 on, over the one just staged, and the wrapper. */
function cxP7Stage() {
  return '{ mkdir -p "' + C1_DOVIP7 + '" && cp -f "' + PAYLOAD_CX_P7 + '/libgstdovip7.so" "' + C1_DOVIP7 + '/" && cp -f "' + PAYLOAD_CX_P7 + '/libgstmatroska.so" "' + CX_GST + '/" && log "staged the Dolby Vision profile 7 files" || { rm -rf "' + C1_DOVIP7 + '"; cp -f "' + PAYLOAD_CX + '/libgstmatroska.so" "' + CX_GST + '/"; false; }; }';
}

/** Sets P7_NO to why Dolby Vision for profile 7 films can't work on this CX, or to nothing. P7_OFFER
 *  is 0 on a webOS 5 TV with another chip, which doesn't see the switch. Needs $APPBASE. */
function cxP7Prereq() {
  return [
    'P7_NO="" P7_OFFER=1',
    'if ! ' + O20_SH + '; then P7_OFFER=0 P7_NO="Only for the CX and GX."',
    'elif [ ! -s "' + PAYLOAD_CX_P7 + '/libgstdovip7.so" ] || [ ! -s "' + PAYLOAD_CX_P7 + '/libgstmatroska.so" ]; then P7_NO="The app is incomplete. Install it again."; fi'
  ].join("\n");
}

/** The same for a webOS 6 TV, where only the LM21U chip has the switch: LM21U=1 there. LG has
 *  sold TVs with and without Dolby Vision on the same firmware: its own config says which this is. */
function lm21uP7Prereq() {
  return [
    'LM21U="" P7_NO="" P7_OFFER=0',
    'if ' + LM21U_SH + '; then',
    '  LM21U=1 P7_OFFER=1',
    '  P7_TV=$(luna-send -n 1 luna://com.webos.service.config/getConfigs \'{"configNames":["tv.config.supportDolbyHDRContents"]}\' </dev/null 2>/dev/null)',
    '  if [ ! -s "' + PAYLOAD_LM21U + '/libgstdovip7.so" ]; then P7_NO="The app is incomplete. Install it again."',
    '  elif printf "%s" "$P7_TV" | grep -q \'supportDolbyHDRContents" *: *false\'; then P7_NO="This TV has no Dolby Vision."; fi',
    'fi'
  ].join("\n");
}

/** Stage the LM21U parser as a new file: a player may still map the old one. */
function lm21uP7Stage() {
  return '{ mkdir -p "' + C1_DOVIP7 + '" && cp -f "' + PAYLOAD_LM21U + '/libgstdovip7.so" "' + C1_DOVIP7 + '/new" && mv -f "' + C1_DOVIP7 + '/new" "' + C1_DOVIP7 + '/libgstdovip7.so"; }';
}

/** Profile 7 as Dolby Vision on an LM21U TV, experimental. The boot script does the rest, as for TrueHD.
 *  Off also works while DTS is off: then there is only the choice to take back. */
function lm21uP7Steps(on) {
  return [
    cxMoveFirst(true),
    'LOG=' + LOG,
    'log() { echo "[dts_restore-cx-p7 $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    'HOOKED=; [ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ] && HOOKED=1'
  ].concat(on ? [
    '[ -n "$HOOKED" ] || { echo "ERROR=Turn on DTS first."; exit 1; }',
    lm21uP7Prereq(),
    '[ -n "$LM21U" ] || P7_NO="This is only for TVs with the LM21U chip."',
    '[ -z "$P7_NO" ] || { echo "ERROR=$P7_NO"; exit 1; }',
    lm21uP7Stage() + ' || { echo "ERROR=The parser could not be copied."; exit 1; }',
    'mkdir -p "$(dirname "' + P7_OWN_FLAG + '")" && echo on > "' + P7_OWN_FLAG + '"'
  ] : [
    'rm -f "' + P7_OWN_FLAG + '"'
  ]).concat([
    'if [ -n "$HOOKED" ]; then'
  ], cxInitScriptWrite(), [
    '  sh "' + CX_INIT_SCRIPT + '" </dev/null',
    'fi',
    cxP7Probe(),
    'exit 0'
  ]).join("\n");
}

/** CX: profile 7 films as Dolby Vision on/off, experimental. It changes the MKV reader, which is
 *  bound over LG's, so it is Enable that stages it: it takes the old bind off and checks the new one.
 *  Off takes Full Dolby Vision with it, and also works while DTS is off. */
function cxP7Steps(on) {
  return [
    cxMoveFirst(false),
    'HOOKED=; [ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ] && HOOKED=1'
  ].concat(on ? [
    '[ -n "$HOOKED" ] || { echo "ERROR=Turn on DTS first."; exit 1; }',
    cxP7Prereq(),
    '[ -z "$P7_NO" ] || { echo "ERROR=$P7_NO"; exit 1; }',
    'mkdir -p "$(dirname "' + P7_OWN_FLAG + '")" && echo on > "' + P7_OWN_FLAG + '" || { echo "ERROR=The switch could not be saved."; exit 1; }'
  ] : [
    'rm -f "' + P7_OWN_FLAG + '" "' + C1_FEL_FLAG + '"'
  ]).concat([
    'if [ -n "$HOOKED" ]; then',
    '  RAN=$(',
    cxEnable(false),
    '  )',
    '  case "$RAN" in *ERROR=*) ' + (on ? 'rm -f "' + P7_OWN_FLAG + '"; ' : '') + 'echo "$RAN"; exit 1 ;; esac',
    'fi',
    cxP7Probe(),
    'exit 0'
  ]).join("\n");
}

function cxP7Probe() {
  return 'echo "P7_FLAG=$([ -f "' + P7_OWN_FLAG + '" ] && echo on || echo off)"; echo "P7DV=$([ -f ' + W25_P7_DV + ' ] && echo 1 || echo 0)"';
}

/** Stage the Full Dolby Vision plugin as a new file: a player may still map the old one. */
function c1FelStage(cx) {
  return '{ rm -rf "' + C1_FEL + '"; mkdir -p "' + C1_FEL + '" && cp -f "' + (cx ? PAYLOAD_CX_P7 : PAYLOAD_C1) + '/libgstdovifel.so" "' + C1_FEL + '/" && log "staged the Full Dolby Vision plugin" || { rm -rf "' + C1_FEL + '"; false; }; }';
}

/** Sets FEL_NO to why Full Dolby Vision can't work on this TV, or to nothing. Asked before the switch is
 *  offered and again when it is pressed. FEL_OFFER is 0 on a chip that can't have it, which doesn't see the
 *  switch. An LM21U TV needs none of the other files: there the chip gets both layers itself. */
function c1FelPrereq(cx) {
  return [
    CX_DIRS_NOW,
    (cx ? null : lm21uP7Prereq()),
    'VDEC_SHA=$(sha256sum "' + C1_VDEC + '" 2>/dev/null)',
    'FEL_OFFER=1',
    'case "${VDEC_SHA%% *}" in ' + C1_VDEC_SHA256 + ') FEL_NO="" ;; *) FEL_NO="Not checked with this TV firmware yet. Send the report and it can be added." ;; esac',
    O20_SH + ' || FEL_OFFER=0 FEL_NO="Only for the C1, G1, CX and GX."',
    (cx ? null : 'if [ -n "$LM21U" ]; then FEL_OFFER=1 FEL_NO=$P7_NO; [ -n "$FEL_NO" ] || ' + LM21U_FEL_DRIVER_SH + ' || FEL_NO="The video driver in this firmware can\'t take the second layer."'),
    (cx ? 'if' : 'elif') + ' [ -n "$FEL_NO" ]; then :',
    'elif [ ! -s "' + (cx ? PAYLOAD_CX_P7 : PAYLOAD_C1) + '/libgstdovifel.so" ]; then FEL_NO="The app is incomplete. Install it again."',
    (cx ? 'elif [ ! -f "' + P7_OWN_FLAG + '" ]; then FEL_NO="Turn on Dolby Vision for profile 7 films first."' : null),
    'elif [ ! -f "' + W25_P7_DV + '" ]; then FEL_NO="Profile 7 films don\'t play as Dolby Vision right now. Turn DTS off and on again first."; fi'
  ].filter(Boolean).join("\n");
}

/** C1 and CX Full Dolby Vision on/off, experimental. The boot script does the rest, as for TrueHD.
 *  Off also works while DTS is off: then there is only the choice to take back. */
function c1DvFelSteps(on, cx) {
  return [
    cxMoveFirst(!cx),
    'LOG=' + LOG,
    'log() { echo "[dts_restore-cx-fel $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    'HOOKED=; [ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ] && HOOKED=1'
  ].concat(on ? [
    '[ -n "$HOOKED" ] || { echo "ERROR=Turn on DTS first."; exit 1; }',
    c1FelPrereq(cx),
    '[ -z "$FEL_NO" ] || { echo "ERROR=$FEL_NO"; exit 1; }',
    (cx ? c1FelStage(true) : 'if [ -n "$LM21U" ]; then ' + lm21uP7Stage() + '; else ' + c1FelStage() + '; fi') + ' || { echo "ERROR=The Full Dolby Vision plugin could not be copied."; exit 1; }',
    'mkdir -p "$(dirname "' + C1_FEL_FLAG + '")" && : > "' + C1_FEL_FLAG + '"'
  ] : [
    'rm -f "' + C1_FEL_FLAG + '"',
    'rm -rf "' + C1_FEL + '"'
  ]).concat([
    'if [ -n "$HOOKED" ]; then'
  ], cxInitScriptWrite(), [
    '  sh "' + CX_INIT_SCRIPT + '" </dev/null',
    '  echo "FEL_RAN=1"',
    'fi',
    c1DvFelProbe(),
    'exit 0'
  ]).join("\n");
}

/** Stage the faster HTTPS files as new ones, like the Full Dolby Vision plugin. */
function c1HttpsStage() {
  return '{ rm -rf "' + C1_HTTPS + '"; mkdir -p "' + C1_HTTPS + '" && cp -f "' + PAYLOAD_C1 + '/libnettle-fast.so" "' + PAYLOAD_C1 + '/libgstsoup.so" "' + C1_HTTPS + '/" && log "staged faster HTTPS" || { rm -rf "' + C1_HTTPS + '"; false; }; }';
}

/** Sets HTTPS_NO to why faster HTTPS can't work on this C1 or CX, or to nothing. Only LG's file it
 *  was compared with is replaced for the player, so a firmware update with another one turns it off. */
function c1HttpsPrereq(cx) {
  return [
    'NETTLE_SHA=$(sha256sum "' + C1_NETTLE + '" 2>/dev/null)',
    'HTTPS_NO=""',
    'if [ ! -s "' + PAYLOAD_C1 + '/libnettle-fast.so" ] || [ ! -s "' + PAYLOAD_C1 + '/libgstsoup.so" ]; then HTTPS_NO="The app is incomplete. Install it again."',
    'elif [ "${NETTLE_SHA%% *}" != ' + (cx ? CX_NETTLE_SHA256 : C1_NETTLE_SHA256) + ' ]; then HTTPS_NO="Only works with TV firmware ' + (cx ? "04.64.00" : "03.53.45") + ' so far."',
    // A tester's own faster build, mounted over LG's file at boot. The mounts list the real name, libnettle.so.4.7.
    '  ! grep -q " ' + C1_NETTLE + '" /proc/mounts || HTTPS_NO="Something else already replaces LG\'s libnettle. Remove it, then restart the TV."; fi'
  ].join("\n");
}

/** C1 and CX faster HTTPS films on/off, experimental. The boot script does the rest, as for Full
 *  Dolby Vision. */
function c1HttpsSteps(on, cx) {
  return [
    cxMoveFirst(!cx),
    'LOG=' + LOG,
    'log() { echo "[dts_restore-cx-https $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }',
    'HOOKED=; [ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ] && HOOKED=1'
  ].concat(on ? [
    '[ -n "$HOOKED" ] || { echo "ERROR=Turn on DTS first."; exit 1; }',
    c1HttpsPrereq(cx),
    '[ -z "$HTTPS_NO" ] || { echo "ERROR=$HTTPS_NO"; exit 1; }',
    c1HttpsStage() + ' || { echo "ERROR=The files could not be copied."; exit 1; }',
    'mkdir -p "$(dirname "' + C1_HTTPS_FLAG + '")" && : > "' + C1_HTTPS_FLAG + '"'
  ] : [
    'rm -f "' + C1_HTTPS_FLAG + '"',
    'rm -rf "' + C1_HTTPS + '"'
  ]).concat([
    'if [ -n "$HOOKED" ]; then'
  ], cxInitScriptWrite(), [
    '  sh "' + CX_INIT_SCRIPT + '" </dev/null',
    'fi',
    c1HttpsProbe(),
    'exit 0'
  ]).join("\n");
}

function c1HttpsProbe() {
  return [
    'echo "HTTPS_FAST=$([ -f "' + C1_HTTPS_FLAG + '" ] && echo 1 || echo 0)"',
    'echo "HTTPS_LIVE=$([ -e ' + C1_HTTPS_LIVE + ' ] && echo 1 || echo 0)"'
  ].join("\n");
}

/** The same keys as on webOS 25. */
function c1DvFelProbe() {
  return [
    'echo "DV_FEL=$([ -f "' + C1_FEL_FLAG + '" ] && echo 1 || echo 0)"',
    'echo "DV_FEL_LIVE=$([ -e ' + W25_FEL_LIVE + ' ] && echo 1 || echo 0)"',
    'echo "FEL_STAGED=$({ [ -s "' + C1_FEL + '/libgstdovifel.so" ] || grep -q LM21U "' + C1_DOVIP7 + '/libgstdovip7.so" 2>/dev/null; } && echo 1 || echo 0)"'
  ].join("\n");
}

/** Sets CXTHD_OK=1 when the CX TrueHD switch can work on this TV, before it is offered or
 *  turned on: the app carries the 1.14.4 decoder and a matroska demuxer that names a
 *  TrueHD track audio/x-true-hd, the rank file has the line the decoder is ranked after, and
 *  the TV's own GStreamer loads the decoder (ELF ABI, plugin version and glibc symbols all
 *  have to fit) from a scan of that one file into a registry nobody else reads. */
function cxTrueHdPrereq() {
  // A private mktemp -d directory: /tmp is open to every user, and a fixed name there
  // would let another user plant a plugin this root scan then loads.
  return [
    CX_DIRS_NOW,
    'CXTHD_OK=0',
    'if [ -f "' + PAYLOAD_CX_THD + '/libgsttruehddec.so" ] && [ -f "' + PAYLOAD_CX + '/libgstmatroska.so" ] &&',
    '   grep -q "audio/x-true-hd" "' + PAYLOAD_CX + '/libgstmatroska.so" && grep -q "^avdec_dca=" "' + GSTCOOL + '" 2>/dev/null &&',
    '   THD_PROBE=$(mktemp -d 2>/dev/null) && [ -d "$THD_PROBE" ]; then',
    privateScan(PAYLOAD_CX_THD, "truehddec") + '; then CXTHD_OK=1; fi',
    '  rm -rf "$THD_PROBE"',
    'fi'
  ].join("\n");
}

function privateScan(dir, factory) {
  return '  if GST_REGISTRY_1_0="$THD_PROBE/registry.bin" GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=yes GST_PLUGIN_SYSTEM_PATH_1_0="$THD_PROBE" \\\n' +
    '     GST_PLUGIN_SYSTEM_PATH="$THD_PROBE" GST_PLUGIN_PATH_1_0="' + dir + '" /usr/bin/gst-inspect-1.0 ' + factory + ' >/dev/null 2>&1';
}

/** Sets MARS_OK=1 on a Realtek webOS 5 TV where DTS passthrough can work: LG's sound card is Mars, it has
 *  both gains with the layout the boot script knows, the rank file has the line the decoder is ranked
 *  after, and the TV's GStreamer loads the decoder (as for TrueHD on a CX). Needs $APPBASE. */
function marsPrereq() {
  return [
    'MARS_OK=0',
    "if grep -q '^ *0 \\[.*Mars' /proc/asound/cards 2>/dev/null && grep -q \"^avdec_dca=\" \"" + GSTCOOL + '" 2>/dev/null; then',
    "  if timeout -t 1 true 2>/dev/null; then T='timeout -t 3'; else T='timeout 3'; fi",
    '  mars_values() { $T amixer -c 0 cget "iface=MIXER,name=\'$1\'" 2>/dev/null </dev/null | sed -n \'s/^ *: values=//p\' | tr , \'\\n\' | grep -c .; }',
    '  if [ "$(mars_values "Gain Input")" = 24 ] && [ "$(mars_values "Gain Output")" = 9 ] &&',
    '     THD_PROBE=$(mktemp -d 2>/dev/null) && [ -d "$THD_PROBE" ]; then',
    privateScan(PAYLOAD_CX_DTS, "dtsdec") + '; then MARS_OK=1; fi',
    '  rm -rf "$THD_PROBE"',
    '  fi',
    'fi'
  ].join("\n");
}

/** Stage the 1.14 dtsdec as a new file: a player may still map the old one. */
function marsStage() {
  return '{ rm -rf "' + C1_GST + '"; mkdir -p "' + C1_GST + '" && cp -f "' + PAYLOAD_CX_DTS + '/libgstdtsdec.so" "' + C1_GST + '/" && : > "' + C1_GAINS + '" && log "staged the GStreamer 1.14 dtsdec" || { rm -rf "' + C1_GST + '"; false; }; }';
}

/** THD_REG: 1 when the registry LG's player reads lists truehddec. */
function c1TrueHdProbe() {
  return 'echo "THD_REG=$(. "' + CX_ENV_CONF + '" 2>/dev/null; grep -q "/truehd116/libgsttruehddec.so" "${BAKED_GST_REGISTRY:-/nonexistent}" 2>/dev/null && echo 1 || echo 0)"';
}

/** The C1 dtsdec passes DTS through only to these outputs (gstdtsdec116.c), the Realtek one (cx) only
 *  over ARC or eARC (gstdtsdec114.c). */
function c1PtReceiver(out, cx) {
  return (cx ? /^external_arc passThrough$/ : /^external_(arc|optical) passThrough$/).test(out || "");
}

/** Stop the C1 sound-output watcher with its luna-send, reader and noise guard. On a plain kill an
 *  older version's guard makes the audio DSP print and puts the renderer's old type back. A Realtek
 *  TV's guard needs the plain kill, to put LG's gains back. */
function c1WatcherStop() {
  return 'W=$(cat ' + C1_PT_RUN + '/watcher.pid 2>/dev/null); if [ -n "$W" ]; then if [ -f "' + C1_GAINS + '" ]; then kill "$W"; pkill -P "$W"; else pkill -9 -P "$W"; kill -9 "$W"; fi 2>/dev/null; fi; rm -rf ' + C1_PT_RUN;
}

/** C1 passthrough on/off. On re-runs the boot script, which starts the watcher. On a Realtek webOS 5 TV
 *  (cx) the decoder is there only while this is on, so both ways stage it or take it out first.
 *  dd: send Dolby Digital 5.1 made from DTS, which only the LM21U decoder can. */
function c1PassthroughSteps(on, cx, dd) {
  var lines = ["set -u", cxMoveFirst(!cx)];
  if (cx) {
    lines.push('LOG=' + LOG);
    lines.push('log() { echo "[dts_restore-cx-passthrough $(date \'+%Y-%m-%d %H:%M:%S\')] $*" >> "$LOG" 2>&1; }');
  }
  if (on && cx) {
    lines.push(marsPrereq());
    lines.push('[ "$MARS_OK" = 1 ] || { echo "ERROR=Sending DTS to a receiver is not available on this TV."; exit 1; }');
    lines.push('[ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ] || { echo "ERROR=Turn on DTS first."; exit 1; }');
    lines.push(marsStage() + ' || { echo "ERROR=The DTS decoder could not be copied."; exit 1; }');
    lines = lines.concat(cxInitScriptWrite());
  }
  if (on && dd) {
    lines.push(LM21U_SH + ' || { echo "ERROR=Dolby Digital 5.1 from DTS is not available on this TV."; exit 1; }');
  }
  if (on) {
    lines.push('[ -f "' + C1_GST + '/libgstdtsdec.so" ] && [ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ] || { echo "ERROR=Turn on DTS first."; exit 1; }');
    lines.push('mkdir -p "$(dirname "' + C1_PT_FLAG + '")" && ' + (dd ? ': > "' : 'rm -f "') + C1_PT_DD_FLAG + '" && : > "' + C1_PT_FLAG + '"');
    lines.push('sh "' + CX_INIT_SCRIPT + '" </dev/null >/dev/null 2>&1');
    lines.push('i=0; while [ "$i" -lt 10 ]; do [ -s ' + C1_PT_RUN + '/sound-output ] && break; sleep 1; i=$((i + 1)); done');
  } else {
    lines.push('rm -f "' + C1_PT_FLAG + '" "' + C1_PT_DD_FLAG + '"');
    lines.push(c1WatcherStop());
    if (cx) {
      lines.push('rm -rf "' + C1_GST + '"');
      lines.push('if [ -f "' + CX_INIT_SCRIPT + '" ] && [ -e "' + CX_HOOK + '" ]; then');
      lines = lines.concat(cxInitScriptWrite());
      lines.push('  sh "' + CX_INIT_SCRIPT + '" </dev/null >/dev/null 2>&1');
      lines.push('fi');
    }
  }
  lines.push('echo "PT_OUT=$(cut -d" " -f2- ' + C1_PT_RUN + '/sound-output 2>/dev/null)"');
  lines.push('echo OK');
  lines.push("exit 0");
  return lines.join("\n");
}

module.exports = {
  cxMoveFirst: cxMoveFirst,
  hd44RefreshSteps: hd44RefreshSteps,
  cxEnable: cxEnable,
  cxDisable: cxDisable,
  cxUninstall: cxUninstall,
  c1TrueHdSteps: c1TrueHdSteps,
  c1TrueHdProbe: c1TrueHdProbe,
  cxP7Steps: cxP7Steps,
  lm21uP7Steps: lm21uP7Steps,
  cxP7Prereq: cxP7Prereq,
  cxP7Probe: cxP7Probe,
  c1DvFelSteps: c1DvFelSteps,
  c1DvFelProbe: c1DvFelProbe,
  c1FelPrereq: c1FelPrereq,
  c1HttpsSteps: c1HttpsSteps,
  c1HttpsProbe: c1HttpsProbe,
  c1HttpsPrereq: c1HttpsPrereq,
  cxTrueHdPrereq: cxTrueHdPrereq,
  marsPrereq: marsPrereq,
  cxEac3Steps: cxEac3Steps,
  cxEac3Prereq: cxEac3Prereq,
  cxEac3Probe: cxEac3Probe,
  c1PtReceiver: c1PtReceiver,
  c1PassthroughSteps: c1PassthroughSteps
};
