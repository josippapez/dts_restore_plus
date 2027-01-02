/* Detection probe and the verdicts derived from it (compatibility, hook and payload
 * staleness). Split out of service.js; the code is moved as it was. */
"use strict";

var W25_COMPAT_SH = require("./boot-script").W25_COMPAT_SH;
var c2Config = require("./c2-shell").c2Config;
var c2InspectorLines = require("./c2-shell").c2InspectorLines;
var OLD_HOME = require("./constants").OLD_HOME;
var PAYLOAD_C1 = require("./constants").PAYLOAD_C1;
var PAYLOAD_LM21U = require("./constants").PAYLOAD_LM21U;
var PAYLOAD_CX = require("./constants").PAYLOAD_CX;
var PAYLOAD_CX_P7 = require("./constants").PAYLOAD_CX_P7;
var PAYLOAD_W25 = require("./constants").PAYLOAD_W25;
var PAYLOAD_W25_DMX = require("./constants").PAYLOAD_W25_DMX;
var PAYLOAD_W25_THD = require("./constants").PAYLOAD_W25_THD;
var PROFILE_B2 = require("./constants").PROFILE_B2;
var PROFILE_B3 = require("./constants").PROFILE_B3;
var PROFILE_C1 = require("./constants").PROFILE_C1;
var PROFILE_C2 = require("./constants").PROFILE_C2;
var PROFILE_C3 = require("./constants").PROFILE_C3;
var PROFILE_CX = require("./constants").PROFILE_CX;
var PROFILE_NATIVE = require("./constants").PROFILE_NATIVE;
var PROFILE_NATIVE_GATED = require("./constants").PROFILE_NATIVE_GATED;
var PROFILE_W25 = require("./constants").PROFILE_W25;
var W25_DEST = require("./constants").W25_DEST;
var W25_DMX_DEST = require("./constants").W25_DMX_DEST;
var W25_THD_DEST = require("./constants").W25_THD_DEST;
var W25_THD_LIBS = require("./constants").W25_THD_LIBS;
var C2_HOOK = require("./cx-constants").C2_HOOK;
var C2_OLD_STATE = require("./cx-constants").C2_OLD_STATE;
var C1_FEL = require("./cx-constants").C1_FEL;
var C1_FEL_FLAG = require("./cx-constants").C1_FEL_FLAG;
var C1_DOVIP7 = require("./cx-constants").C1_DOVIP7;
var P7_OWN_FLAG = require("./cx-constants").P7_OWN_FLAG;
var CX_DIRS = require("./cx-constants").CX_DIRS;
var CX_GST = require("./cx-constants").CX_GST;
var C1_GST = require("./cx-constants").C1_GST;
var CX_HOOK = require("./cx-constants").CX_HOOK;
var CX_OPTED_IN = require("./cx-constants").CX_OPTED_IN;
var OLD_CX = require("./cx-constants").OLD_CX;
var C2_EXPECTED_SETS = require("./cx-constants").C2_EXPECTED_SETS;
var c2KeepsLibav = require("./cx-constants").c2KeepsLibav;
var c2MatchSet = require("./cx-constants").c2MatchSet;
var cxTested = require("./cx-constants").cxTested;
var dtsxProbeLines = require("./dtsx").dtsxProbeLines;
var rootExec = require("./root-exec").rootExec;
var wifiProbeLines = require("./wifi-check").wifiProbeLines;

/* =======================================================================
 * Detection probe (embeds webos25/detect-target.sh logic, read-only)
 * ---------------------------------------------------------------------
 * Prints KEY=VALUE lines and a final PROFILE=. Reproduces the three axes
 * from MULTI-MODEL.md: (1) loader + ELF e_flags float ABI, (2) GStreamer
 * version, (3) how LG disabled DTS. It never mounts, copies or modifies
 * anything. This whole string is an author constant.
 * ===================================================================== */
var DETECT_PROBE = [
  'set -u',
  'first_glob() { for f in $1; do [ -e "$f" ] && { printf "%s\\n" "$f"; return 0; }; done; return 1; }',
  '',
  // PROBE 1a: which loader matches the GStreamer plugins we bind alongside.
  // NOT "whichever loader filename sorts first": a G5 on firmware 43.21.73 ships
  // BOTH /lib/ld-linux.so.3 and /lib/ld-linux-aarch64.so.1, glob results are
  // sorted, and "-" sorts before ".", so the 64-bit one won and the TV was told
  // it was unsupported while its media stack is plain 32-bit ARM (issue #5; the
  // owner's plugin reads class=01 machine=2800, identical to a verified C5).
  // The plugin's own ELF identity is the thing that decides payload ABI, so read
  // that first and pick the loader to match.
  '# --- PROBE 1a: gstreamer plugin ELF identity -> loader that matches it ---',
  'GSTSO=$(first_glob "/usr/lib/gstreamer-1.0/libgstcoreelements.so /usr/lib/gstreamer-1.0/libgsttypefindfunctions.so /usr/lib/gstreamer-1.0/*.so" 2>/dev/null)',
  'ELF_CLASS=unknown; ELF_MACHINE=unknown; PLUGIN_ARCH=unknown',
  'if [ -n "${GSTSO:-}" ] && command -v od >/dev/null 2>&1; then',
  '  ELF_CLASS=$(od -An -t x1 -j 4 -N 1 "$GSTSO" 2>/dev/null | tr -d " \\n")',
  '  ELF_MACHINE=$(od -An -t x1 -j 18 -N 2 "$GSTSO" 2>/dev/null | tr -d " \\n")',
  '  case "${ELF_CLASS}/${ELF_MACHINE}" in',
  '    01/2800) PLUGIN_ARCH=arm32 ;;',
  '    02/b700) PLUGIN_ARCH=arm64 ;;',
  '  esac',
  'fi',
  'echo "ELF_CLASS=$ELF_CLASS"',
  'echo "ELF_MACHINE=$ELF_MACHINE"',
  'echo "PLUGIN_ARCH=$PLUGIN_ARCH"',
  'case "$PLUGIN_ARCH" in',
  '  arm32) LD=$(first_glob "/lib/ld-linux.so.3 /lib/ld-linux-armhf.so.3" 2>/dev/null) ;;',
  '  arm64) LD=$(first_glob "/lib/ld-linux-aarch64.so.1 /lib64/ld-linux-aarch64.so.1" 2>/dev/null) ;;',
  '  *)     LD= ;;',
  'esac',
  // Fall back to the old wildcard only when the ELF identity could not be read at
  // all, so a TV without `od` behaves exactly as it did before this change.
  '[ -n "${LD:-}" ] || LD=$(first_glob "/lib/ld-linux*.so.* /lib/ld-linux-*.so.* /lib/ld-*.so.*" 2>/dev/null)',
  'LOADER=unknown',
  '[ -n "${LD:-}" ] && LOADER=$(basename "$LD")',
  'echo "LOADER=$LOADER"',
  '',
  '# --- PROBE 1b: ELF e_flags of a real gstreamer .so -> definitive float ABI ---',
  'EFLAGS=unknown; FLOAT_ABI=unknown',
  'if [ -n "${GSTSO:-}" ] && command -v od >/dev/null 2>&1; then',
  '  bytes=$(od -An -t x1 -j 36 -N 4 "$GSTSO" 2>/dev/null | tr -d " \\n")',
  '  if [ -n "$bytes" ] && [ "${#bytes}" -eq 8 ]; then',
  '    b0=$(printf "%s" "$bytes" | cut -c1-2); b1=$(printf "%s" "$bytes" | cut -c3-4)',
  '    b2=$(printf "%s" "$bytes" | cut -c5-6); b3=$(printf "%s" "$bytes" | cut -c7-8)',
  '    EFLAGS="0x${b3}${b2}${b1}${b0}"',
  '    val=$(printf "%d" "$EFLAGS" 2>/dev/null || echo 0)',
  '    if [ "$((val & 0x400))" -ne 0 ]; then FLOAT_ABI=hard',
  '    elif [ "$((val & 0x200))" -ne 0 ]; then FLOAT_ABI=soft',
  '    else FLOAT_ABI=unspecified; fi',
  '  fi',
  'fi',
  'echo "ELF_EFLAGS=$EFLAGS"',
  'echo "FLOAT_ABI=$FLOAT_ABI"',
  'echo "UNAME_M=$(uname -m 2>/dev/null || echo unknown)"',
  '',
  '# --- PROBE 2: GStreamer version -> plugin ABI + build system ---',
  'GST_VERSION=unknown',
  'if command -v gst-inspect-1.0 >/dev/null 2>&1; then',
  '  GST_VERSION=$(GST_REGISTRY_FORK=no gst-inspect-1.0 --version 2>/dev/null | grep -i GStreamer | head -n1 | awk "{print \\$2}")',
  '  [ -n "$GST_VERSION" ] || GST_VERSION=unknown',
  'fi',
  'echo "GST_VERSION=$GST_VERSION"',
  'GST_MM=$(printf "%s" "$GST_VERSION" | cut -d. -f1-2)',
  'echo "GST_MAJMIN=${GST_MM:-unknown}"',
  '',
  '# --- PROBE 3: webOS release + exact firmware identity ---',
  'WEBOS_RELEASE=unknown; PRODUCT_ID=unknown; HARDWARE_ID=unknown; BOARD_TYPE=unknown; WEBOS_MANUFACTURING_VERSION=unknown',
  'if command -v nyx-cmd >/dev/null 2>&1; then',
  '  WEBOS_RELEASE=$(nyx-cmd OSInfo query webos_release 2>/dev/null | head -n1)',
  '  PRODUCT_ID=$(nyx-cmd DeviceInfo query product_id 2>/dev/null | head -n1)',
  '  HARDWARE_ID=$(nyx-cmd DeviceInfo query hardware_id 2>/dev/null | head -n1)',
  '  BOARD_TYPE=$(nyx-cmd DeviceInfo query board_type 2>/dev/null | head -n1)',
  '  WEBOS_MANUFACTURING_VERSION=$(nyx-cmd OSInfo query webos_manufacturing_version 2>/dev/null | head -n1)',
  '  [ -n "$WEBOS_RELEASE" ] || WEBOS_RELEASE=unknown',
  '  [ -n "$PRODUCT_ID" ] || PRODUCT_ID=unknown',
  '  [ -n "$HARDWARE_ID" ] || HARDWARE_ID=unknown',
  '  [ -n "$BOARD_TYPE" ] || BOARD_TYPE=unknown',
  '  [ -n "$WEBOS_MANUFACTURING_VERSION" ] || WEBOS_MANUFACTURING_VERSION=unknown',
  'fi',
  'echo "WEBOS_RELEASE=$WEBOS_RELEASE"',
  'echo "PRODUCT_ID=$PRODUCT_ID"',
  'echo "HARDWARE_ID=$HARDWARE_ID"',
  'echo "BOARD_TYPE=$BOARD_TYPE"',
  'echo "WEBOS_MANUFACTURING_VERSION=$WEBOS_MANUFACTURING_VERSION"',
  '',
  '# --- PROBE 4: which DTS decoders, if any, are registered ---',
  'HAS_AVDEC_DCA=no; HAS_DTSDEC=no; HAS_DTS_AUDIODEC=no',
  'if command -v gst-inspect-1.0 >/dev/null 2>&1; then',
  '  GST_REGISTRY_FORK=no gst-inspect-1.0 avdec_dca    >/dev/null 2>&1 && HAS_AVDEC_DCA=yes',
  '  GST_REGISTRY_FORK=no gst-inspect-1.0 dtsdec       >/dev/null 2>&1 && HAS_DTSDEC=yes',
  '  GST_REGISTRY_FORK=no gst-inspect-1.0 dts_audiodec >/dev/null 2>&1 && HAS_DTS_AUDIODEC=yes',
  'fi',
  'echo "HAS_AVDEC_DCA=$HAS_AVDEC_DCA"',
  'echo "HAS_DTSDEC=$HAS_DTSDEC"',
  'echo "HAS_DTS_AUDIODEC=$HAS_DTS_AUDIODEC"',
  '',
  '# --- PROBE 4b: is a present DTS decoder disabled by RANK? ---',
  '# A registered decoder is NOT sufficient to conclude "nothing to do". This is the',
  '# gate upstream lgstreamer/dts_restore actually fixes: its init_dts.sh does',
  '#   sed "s/avdec_dca=0/avdec_dca=290/" /etc/gst/gstcool.conf',
  '# alongside bind-mounting un-nerfed demuxers. So "DTS is built in but disabled"',
  '# means the decoder ships at rank 0 and never autoplugs -- owner-confirmed on a',
  '# real C3, where upstream was needed to get DTS working despite a native decoder.',
  '# Reading gstcool.conf is exact and cheap: it is the same string upstream rewrites.',
  'DCA_RANK=unknown',
  'if [ -r /etc/gst/gstcool.conf ]; then',
  '  DCA_RANK=$(sed -n "s/^[[:space:]]*avdec_dca[[:space:]]*=[[:space:]]*\\([0-9][0-9]*\\).*/\\1/p" /etc/gst/gstcool.conf | head -n1)',
  '  [ -n "$DCA_RANK" ] || DCA_RANK=absent',
  'fi',
  'echo "DCA_RANK=$DCA_RANK"',
  '',
  '# --- PROBE 5: static matroskademux DTS-caps heuristic ---',
  'MKV_SO=$(first_glob "/usr/lib/gstreamer-1.0/libgstmatroska.so" 2>/dev/null)',
  'MKV_HAS_ADTS=unknown; MKV_HAS_XDTS=unknown',
  'if [ -n "${MKV_SO:-}" ] && command -v strings >/dev/null 2>&1; then',
  '  if strings "$MKV_SO" 2>/dev/null | grep -q "A_DTS"; then MKV_HAS_ADTS=yes; else MKV_HAS_ADTS=no; fi',
  '  if strings "$MKV_SO" 2>/dev/null | grep -q "audio/x-dts"; then MKV_HAS_XDTS=yes; else MKV_HAS_XDTS=no; fi',
  'fi',
  'echo "MKV_HAS_A_DTS_STRING=$MKV_HAS_ADTS"',
  'echo "MKV_HAS_XDTS_CAPS_STRING=$MKV_HAS_XDTS"',
  'MECH=unknown',
  'if [ "$MKV_HAS_ADTS" = "no" ]; then MECH=cx-demuxer-nerf',
  'elif [ "$MKV_HAS_ADTS" = "yes" ] && [ "$HAS_AVDEC_DCA" = "no" ] && [ "$HAS_DTSDEC" = "no" ] && [ "$HAS_DTS_AUDIODEC" = "no" ]; then MECH=webos25-retag-no-decoder',
  'elif [ "$MKV_HAS_ADTS" = "yes" ]; then MECH=demuxer-emits-dts; fi',
  'echo "DTS_DISABLE_MECHANISM_GUESS=$MECH"',
  '',
  '# --- PROFILE SELECTION ---',
  'PROFILE=unknown',
  'case "$GST_MM" in',
  '  1.14) PROFILE=cx-armv7-gst114 ;;',
  '  1.16)',
  '    if [ "$LOADER" = "ld-linux.so.3" ] && [ "$FLOAT_ABI" = "soft" ]; then PROFILE=webos6-armel-gst116',
  '    else PROFILE="unknown-gst${GST_MM}-${LOADER}"; fi ;;',
  '  1.24)',
  '    if [ "$LOADER" = "ld-linux.so.3" ] && [ "$FLOAT_ABI" = "soft" ]; then PROFILE=webos25-armel-gst124',
  '    else PROFILE="webos25-${LOADER}-${FLOAT_ABI}"; fi ;;',
  '  1.18)',
  '    case "$HARDWARE_ID" in',
  '      HE_DTV_W22O_AFABATAA|HE_DTV_W22O_AFABATPU|HE_DTV_W23M_AFADATAA|HE_DTV_W23A_AFADATAA)',
  '        case "$PRODUCT_ID" in OLED*C2*|OLED*G2*|OLED*CS*|[0-9][0-9]UR91*) C2_MODEL=1 ;; *) C2_MODEL=0 ;; esac',
  // This board has models and plugin hashes of its own (C2_OWN_SETS).
  '        if [ "$HARDWARE_ID" = HE_DTV_W23A_AFADATAA ]; then case "$PRODUCT_ID" in [0-9][0-9]UR7[35]*|[0-9][0-9]UR8[01]*) C2_MODEL=1 ;; *) C2_MODEL=0 ;; esac; fi',
  // The firmware number itself is not checked: LG ships the same plugins under several (#139).
  // compatVerdict() and the boot script accept only the plugin hashes of a known set.
  '        case "$WEBOS_RELEASE:$GST_VERSION" in 7.*:1.18.2|8.*:1.18.5|9.*:1.18.5) C2_FWOK=1 ;; *) C2_FWOK=0 ;; esac',
  '        [ "$WEBOS_MANUFACTURING_VERSION" != unknown ] || C2_FWOK=0',
  // Name the gate(s) that actually failed. "one or more of these seven mismatched"
  // is unactionable for an owner -- they cannot tell a wrong firmware from a wrong
  // ABI, and the opt-in button is simply absent with no explanation. Report the
  // specific failures so a report is diagnosable from one screenshot.
  '        C2_GATE_FAIL=',
  '        [ "$C2_MODEL" = 1 ] || C2_GATE_FAIL="$C2_GATE_FAIL model($PRODUCT_ID)"',
  '        [ "$BOARD_TYPE" != unknown ] || C2_GATE_FAIL="$C2_GATE_FAIL board-type"',
  '        [ "$C2_FWOK" = 1 ] || C2_GATE_FAIL="$C2_GATE_FAIL firmware($WEBOS_MANUFACTURING_VERSION/$WEBOS_RELEASE/$GST_VERSION)"',
  '        [ "$LOADER" = "ld-linux.so.3" ] || C2_GATE_FAIL="$C2_GATE_FAIL loader($LOADER)"',
  '        [ "$FLOAT_ABI" = "soft" ] || C2_GATE_FAIL="$C2_GATE_FAIL float-abi($FLOAT_ABI)"',
  '        C2_GATE_FAIL=${C2_GATE_FAIL# }',
  '        echo "C2_GATE_FAIL=$C2_GATE_FAIL"',
  '        if [ -z "$C2_GATE_FAIL" ]; then PROFILE=webos22-o22-gst118; else PROFILE=webos22-o22-c2-diagnostic; fi ;;',
  '      *W22H*) PROFILE=webos22-w22h-diagnostic ;;',
  '      *W23O*) PROFILE=webos23-w23o-diagnostic ;;',
  '      *W23H*) PROFILE=webos23-w23h-diagnostic ;;',
  '      *) PROFILE="unknown-gst${GST_MM}-${LOADER}" ;;',
  '    esac ;;',
  '  *)',
  '    arch_tag="$LOADER"; [ "$arch_tag" = "unknown" ] && arch_tag=$(uname -m 2>/dev/null || echo arch)',
  '    PROFILE="unknown-gst${GST_MM}-${arch_tag}" ;;',
  'esac',
  // Use the native DTS heuristic as a fallback. The G3 on GStreamer 1.24
  // still registers dts_audiodec with avdec_dca at rank 0. Relabelling it as
  // native-dts-gated hides Enable before the webOS 25 compatibility check can
  // evaluate the stock plugin hashes and model ID, so the webOS 25 case is decided
  // after that check (NATIVE DTS ON WEBOS 25, below).
  // Keep the C2 restore and diagnostic profiles too. On that family, registration
  // can coexist with a libgstlibav.so without avdec_dca, and relabelling hides the failed C2
  // checks that the diagnostic profile reports (issue #1).
  // On profiles that fall through, the measured rank still distinguishes native
  // DTS from the gated case seen on older C3 firmware. Keep report-tv.sh in sync.
  'case "$PROFILE" in',
  '  webos22-o22-gst118|webos22-o22-c2-diagnostic|webos25-armel-gst124) ;;',
  '  *)',
  '    if [ "$HAS_DTS_AUDIODEC" = "yes" ]; then',
  '      if [ "$DCA_RANK" = "0" ]; then PROFILE=native-dts-gated',
  '      else PROFILE=native-dts; fi',
  // A 2019 TV: avdec_dca=0 only says that LG does not use that decoder. Its own dts_audiodec is
  // ranked 290 and plays DTS.
  '      case "$GST_MM:$WEBOS_RELEASE" in 1.14:4.*) PROFILE=native-dts ;; esac',
  '    fi ;;',
  'esac',
  'echo "PROFILE=$PROFILE"',
  ''
].concat([
  '# --- webOS 5, 6 and 22-24: opted in, and files still where 2.113 and older kept them ---',
  CX_DIRS,
  // The versions that wrote that boot script turned DTS on without asking.
  'echo "CX_OPTED_IN=$({ [ -f "' + CX_OPTED_IN + '" ] || [ -f ' + OLD_CX + '/init_dts.sh ]; } && echo 1 || echo 0)"',
  'echo "OLD_FOLDERS=$({ { [ -e ' + CX_HOOK + ' ] && [ -d ' + OLD_CX + ' ]; } || { [ -f ' + C2_HOOK + ' ] && [ ! -L ' + C2_HOOK + ' ] && [ -d ' + C2_OLD_STATE + ' ]; }; } && echo 1 || echo 0)"'
], c2InspectorLines(c2Config()), [
  '# --- C2 compatibility/ownership measurements (read-only, fail closed) ---',
  'c2_sha256() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$1" 2>/dev/null | awk "{print \\$1}"; elif command -v busybox >/dev/null 2>&1; then busybox sha256sum "$1" 2>/dev/null | awk "{print \\$1}"; fi; }',
  'C2_HASH_TOOL=0; command -v sha256sum >/dev/null 2>&1 && C2_HASH_TOOL=1; [ "$C2_HASH_TOOL" = 1 ] || { command -v busybox >/dev/null 2>&1 && busybox sha256sum /dev/null >/dev/null 2>&1 && C2_HASH_TOOL=1; }',
  'C2_LIBAV_SHA256=$(c2_sha256 /usr/lib/gstreamer-1.0/libgstlibav.so); C2_ISOMP4_SHA256=$(c2_sha256 /usr/lib/gstreamer-1.0/libgstisomp4.so); C2_MATROSKA_SHA256=$(c2_sha256 /usr/lib/gstreamer-1.0/libgstmatroska.so); C2_GSTCOOL_SHA256=$(c2_sha256 /etc/gst/gstcool.conf)',
  'echo "C2_HASH_TOOL=$C2_HASH_TOOL"; echo "C2_LIBAV_SHA256=$C2_LIBAV_SHA256"; echo "C2_ISOMP4_SHA256=$C2_ISOMP4_SHA256"; echo "C2_MATROSKA_SHA256=$C2_MATROSKA_SHA256"; echo "C2_GSTCOOL_SHA256=$C2_GSTCOOL_SHA256"',
  'C2_OWNED=0; [ -f "$C2_OWNER" ] && C2_OWNED=1; C2_BASELINE_VALID=0; c2_baseline_complete && C2_BASELINE_VALID=1; C2_RECOVERY_PRESENT=0; [ -f "$C2_RECOVERY" ] && C2_RECOVERY_PRESENT=1; C2_INSPECT_OK=1; c2_inspect || C2_INSPECT_OK=0',
  'echo "C2_OWNED=$C2_OWNED"; echo "C2_BASELINE_VALID=$C2_BASELINE_VALID"; echo "C2_RECOVERY_PRESENT=$C2_RECOVERY_PRESENT"; echo "C2_INSPECT_OK=$C2_INSPECT_OK"; echo "C2_INIT_KIND=$C2_INIT_KIND"; echo "C2_HOOK_KIND=$C2_HOOK_KIND"',
  'echo "C2_MOUNT_LIBAV=$C2_MOUNT_LIBAV"; echo "C2_MOUNT_ISO=$C2_MOUNT_ISO"; echo "C2_MOUNT_MKV=$C2_MOUNT_MKV"; echo "C2_MOUNT_ISO18=$C2_MOUNT_ISO18"; echo "C2_MOUNT_TS=$C2_MOUNT_TS"; echo "C2_MOUNT_CONFIG=$C2_MOUNT_CONFIG"; echo "C2_MOUNT_REGISTRY=$C2_MOUNT_REGISTRY"; echo "C2_INSPECT_REASON=$C2_INSPECT_REASON"; echo "C2_MOUNT_DEBUG=$C2_MOUNT_DEBUG"',
  'c2_fp_probe() { sed -n "s/^$1=//p" "$C2_BASELINE" 2>/dev/null | head -n1; }',
  'for k in hardware_id product_id board_type firmware webos gstreamer libgstlibav libgstisomp4 libgstmatroska gstcool; do v=$(c2_fp_probe "$k"); key=$(printf "%s" "$k" | tr "[:lower:]" "[:upper:]"); echo "C2_FP_${key}=$v"; done',
  'C2_FOREIGN=0; [ "$C2_INSPECT_OK" = 1 ] || C2_FOREIGN=1; if [ "$C2_OWNED" = 0 ]; then { [ ! -e "$C2_LEGACYHOOK" ] && [ ! -L "$C2_LEGACYHOOK" ] && [ "$C2_HOOK_KIND" = absent ]; } || C2_FOREIGN=1; c2_any_mount && C2_FOREIGN=1; fi; echo "C2_FOREIGN=$C2_FOREIGN"'
]).concat(W25_COMPAT_SH, [
  "",
  "# --- PROBE 6: webOS 25 compatibility gate (read-only) ---",
  "# The W25-COMPAT block above is the boot script's gate verbatim. Only its",
  "# measurement + verdict functions are called here, so this stays read-only:",
  "# nothing is mounted, written or toasted.",
  "# While an override of OURS is bound, the plugin's live hash is ours and the",
  "# STOCK hash is unmeasurable -- hence <NAME>_BOUND alongside a <NAME>_MD5 that",
  "# is empty in that case, and a verdict derived from stock.fp rather than from a",
  "# live measurement.",
  "w25_measure",
  "echo \"LIBAV_BOUND=$B_LIBAV\"",
  "echo \"LIBAV_MD5=$S_LIBAV\"",
  "echo \"ISOMP4_BOUND=$B_ISOMP4\"",
  "echo \"ISOMP4_MD5=$S_ISOMP4\"",
  "echo \"MPEGTS_BOUND=$B_MPEGTS\"",
  "echo \"MPEGTS_MD5=$S_MPEGTS\"",
  "if [ -f \"$FP\" ]; then echo \"FP_PRESENT=1\"; else echo \"FP_PRESENT=0\"; fi",
  "echo \"FP_GST_MM=$(w25_fp_get gst_mm)\"",
  "echo \"FP_PRODUCT_ID=$(w25_fp_get product_id)\"",
  "echo \"FP_WEBOS_RELEASE=$(w25_fp_get webos_release)\"",
  "echo \"FP_LIBAV=$(w25_fp_get libgstlibav)\"",
  "echo \"FP_ISOMP4=$(w25_fp_get libgstisomp4)\"",
  "echo \"FP_MPEGTS=$(w25_fp_get libgstmpegtsdemux)\"",
  "echo \"FP_VERIFIED=$(w25_fp_get verified)\"",
  "echo \"FP_FORCED=$(w25_fp_get forced)\"",
  "echo \"FP_WRITTEN=$(w25_fp_get written)\"",
  "w25_gate",
  "# --- NATIVE DTS ON WEBOS 25 ---",
  "# A webOS 25 set that registers LG's dts_audiodec keeps the restore profile only",
  "# when the gate knows it: a verified row, the same stock plugins as one, or our",
  "# own install (forced, drift). Any other one has LG's own DTS decoder, unless",
  "# avdec_dca sits at rank 0: then LG's DTS is off and our payload is the decoder",
  "# it needs, so Try anyway stays (a G3 on 43.22.04 lost it, issue #70).",
  "if [ \"$PROFILE\" = webos25-armel-gst124 ] && [ \"$HAS_DTS_AUDIODEC\" = yes ] && [ \"$DCA_RANK\" != 0 ] && [ \"$VERDICT\" = unverified ] && [ \"${TABLE_NEAR_MATCH:-0}\" = 0 ]; then",
  "  PROFILE=native-dts",
  "  echo \"PROFILE=$PROFILE\"",
  "fi",
  "# --- END NATIVE DTS ON WEBOS 25 ---",
  "echo \"COMPAT_VERDICT=$VERDICT\"",
  "echo \"COMPAT_REASON=$REASON\"",
  "echo \"COMPAT_LABEL=$LABEL\"",
  "echo \"COMPAT_CANFORCE=$CANFORCE\"",
  "if w25_loader_ok; then echo \"COMPAT_LOADER=ok\"; else echo \"COMPAT_LOADER=$LOADER_MISS\"; fi",
  "echo \"COMPAT_LOADER_STAGED=${LOADER_STAGED:-1}\"",
  "",
  "# --- PROBE 7: does the INSTALLED boot script enforce THIS app build's gate? ---",
  "# The on-TV script is only ever rewritten by Enable / install.sh, so a TV enabled",
  "# under an older app keeps running that older gate while this probe judges with",
  "# the freshly-embedded one. Report the mismatch; never silently rewrite a",
  "# privileged file just because someone opened the app.",
  "# $W25_GATE_VERSION here comes from the compat block spliced in above, i.e. it IS",
  "# this app build's value -- no second constant to keep in sync.",
  "HOOK_VER=",
  "HOOK_MD5=",
  "HOOK_PRESENT=0",
  "if [ -f \"$INIT_SELF\" ]; then",
  "  HOOK_PRESENT=1",
  "  HOOK_VER=$(sed -n \"s/^W25_GATE_VERSION=//p\" \"$INIT_SELF\" | head -n1)",
  "  HOOK_MD5=$(w25_md5 \"$INIT_SELF\")",
  "fi",
  "echo \"APP_GATE_VERSION=$W25_GATE_VERSION\"",
  "echo \"HOOK_SCRIPT_PRESENT=$HOOK_PRESENT\"",
  // The app was removed and installed again, and the guard of the removed one (w25_guard) has
  // not put LG's files back yet. Until then LG's own files can't be read.
  "GP=$(cat \"$GUARD_PID\" 2>/dev/null)",
  "if [ \"$HOOK_PRESENT\" = 0 ] && w25_alive \"$GP\" && grep -q dts25 \"/proc/$GP/cmdline\" 2>/dev/null; then echo \"CLEANING_UP=1\"; else echo \"CLEANING_UP=0\"; fi",
  "echo \"HOOK_GATE_VERSION=$HOOK_VER\"",
  "echo \"HOOK_SCRIPT_MD5=$HOOK_MD5\"",
  "if [ -e \"$HOOK\" ]; then echo \"HOOK_LINKED=1\"; else echo \"HOOK_LINKED=0\"; fi",
  // Set up by a release that kept its files outside the app's folder; a CLI install stays there.
  "if [ \"$W25_HOME\" = " + OLD_HOME + " ] && [ -e \"$HOOK\" ] && [ ! -f \"$W25_HOME/dts25/.cli-install\" ]; then echo \"HOOK_OLD_PLACE=1\"; else echo \"HOOK_OLD_PLACE=0\"; fi",
  "echo \"CFG_BOUND=$B_CFG\"",
  "echo \"CFG_MD5=$S_CFG\"",
  "echo \"GC_BOUND=$B_GC\"",
  "echo \"GC_MD5=$S_GC\"",
  "echo \"FP_CFG=$(w25_fp_get device_codec_capability_config)\"",
  "echo \"FP_GC=$(w25_fp_get gstcool)\"",
  "",
  "# --- PROBE 8: does the STAGED payload match the one THIS app build ships? ---",
  "# App updates replace the bundled payload/** but never re-run Enable, so a TV",
  "# keeps running the .so it was last enabled with. PROBE 7 catches that for the",
  "# boot SCRIPT (via its version stamp); this catches it for the BINARIES, which",
  "# carry no version stamp at all -- hence md5. Both sides are on this TV (the",
  "# bundle under the app dir, the staged copy under $W25_HOME), so the",
  "# comparison is a local md5 of two files: no hash has to be embedded in the app.",
  "#",
  "# Read-only by construction: it measures and reports. Re-staging is Enable's job,",
  "# and finishUpdate runs that only while DTS is on, so nothing a user disabled",
  "# comes back.",
  "PD_DRIFT=",
  "PD_MISSING=",
  "PD_PRESENT=0",
  "PD_HASHABLE=1",
  "[ -n \"$(command -v md5sum 2>/dev/null)\" ] || PD_HASHABLE=0",
  "w25_pd_cmp() {",
  "  # $1=bundled file, $2=staged file, $3=short label",
  "  [ -f \"$1\" ] || return 0            # this build ships no such file -> nothing to compare",
  "  if [ ! -f \"$2\" ]; then PD_MISSING=\"$PD_MISSING $3\"; return 0; fi",
  "  PD_PRESENT=1",
  "  [ \"$PD_HASHABLE\" = \"1\" ] || return 0",
  "  pd_a=$(w25_md5 \"$1\"); pd_b=$(w25_md5 \"$2\")",
  "  [ -n \"$pd_a\" ] && [ -n \"$pd_b\" ] || return 0",
  "  [ \"$pd_a\" = \"$pd_b\" ] || PD_DRIFT=\"$PD_DRIFT $3\"",
  "}",
  "w25_pd_cmp \"" + PAYLOAD_W25 + "/libgstdtsdec.so\" \"" + W25_DEST + "/libgstdtsdec.so\" libgstdtsdec.so",
  "w25_pd_cmp \"" + PAYLOAD_W25 + "/libgstadecswitch.so\" \"" + W25_DEST + "/libgstadecswitch.so\" libgstadecswitch.so",
  "w25_pd_cmp \"" + PAYLOAD_W25 + "/libedidaudio.so\" \"" + W25_DEST + "/libedidaudio.so\" libedidaudio.so",
  "w25_pd_cmp \"" + PAYLOAD_W25 + "/lgroute-control\" \"" + W25_DEST + "/lgroute-control\" lgroute-control",
  "w25_pd_cmp \"" + PAYLOAD_W25_THD + "/libgstlibav.so\" \"" + W25_THD_DEST + "/libgstlibav.so\" libgstlibav.so",
  "w25_pd_cmp \"" + PAYLOAD_W25_DMX + "/libgstisomp4.so\" \"" + W25_DMX_DEST + "/libgstisomp4.so\" libgstisomp4.so",
  "w25_pd_cmp \"" + PAYLOAD_W25_DMX + "/libgstmpegtsdemux.so\" \"" + W25_DMX_DEST + "/libgstmpegtsdemux.so\" libgstmpegtsdemux.so",
  "w25_pd_cmp \"" + PAYLOAD_W25_DMX + "/libgstmatroska.so\" \"" + W25_DMX_DEST + "/libgstmatroska.so\" libgstmatroska.so",
  "w25_pd_cmp \"" + PAYLOAD_W25_DMX + "/libgstmpegpsdemux.so\" \"" + W25_DMX_DEST + "/libgstmpegpsdemux.so\" libgstmpegpsdemux.so",
  "w25_pd_cmp \"" + PAYLOAD_W25_DMX + "/libgstvideoparsersbad.so\" \"" + W25_DMX_DEST + "/libgstvideoparsersbad.so\" libgstvideoparsersbad.so",
  "w25_pd_cmp \"" + PAYLOAD_W25_DMX + "/libgstdovifel.so\" \"" + W25_DMX_DEST + "/libgstdovifel.so\" libgstdovifel.so",
  "# The ffmpeg libs move as a set with libgstlibav.so, so one representative is",
  "# enough to detect a TrueHD payload swap without hashing a dozen files.",
  "w25_pd_cmp \"" + PAYLOAD_W25_THD + "/libavcodec.so.58\" \"" + W25_THD_LIBS + "/libavcodec.so.58\" libavcodec.so.58",
  "# webOS 5, 6 and 22-24: the MKV reader, while DTS is on. Some also a plugin of their own.",
  "MKV=libgstmatroska.so",
  "case \"$PROFILE\" in",
  // With profile 7 on, a CX has another MKV reader and our two plugins.
  "  " + PROFILE_CX + ") if [ -e " + CX_HOOK + " ]; then",
  "    if [ ! -f \"" + P7_OWN_FLAG + "\" ]; then w25_pd_cmp \"" + PAYLOAD_CX + "/$MKV\" \"" + CX_GST + "/$MKV\" $MKV; else",
  "      w25_pd_cmp \"" + PAYLOAD_CX_P7 + "/$MKV\" \"" + CX_GST + "/$MKV\" $MKV",
  "      w25_pd_cmp \"" + PAYLOAD_CX_P7 + "/libgstdovip7.so\" \"" + C1_DOVIP7 + "/libgstdovip7.so\" libgstdovip7.so",
  "      [ ! -f \"" + C1_FEL_FLAG + "\" ] || w25_pd_cmp \"" + PAYLOAD_CX_P7 + "/libgstdovifel.so\" \"" + C1_FEL + "/libgstdovifel.so\" libgstdovifel.so",
  "    fi; fi ;;",
  "  " + PROFILE_C1 + ") [ ! -e " + CX_HOOK + " ] || w25_pd_cmp \"" + PAYLOAD_C1 + "/$MKV\" \"" + CX_GST + "/$MKV\" $MKV",
  "    # An LM21U TV that got the C1 dtsdec from an older version needs Apply for its own.",
  "    case \"$HARDWARE_ID\" in *_W21U_*) [ ! -e " + CX_HOOK + " ] || w25_pd_cmp \"" + PAYLOAD_LM21U + "/libgstdtsdec.so\" \"" + C1_GST + "/libgstdtsdec.so\" libgstdtsdec.so",
  "      [ ! -e " + CX_HOOK + " ] || w25_pd_cmp \"" + PAYLOAD_LM21U + "/libgstdovip7.so\" \"" + C1_DOVIP7 + "/libgstdovip7.so\" libgstdovip7.so ;;",
  "      *) [ ! -e " + CX_HOOK + " ] || w25_pd_cmp \"" + PAYLOAD_C1 + "/libgstdovip7.so\" \"" + C1_DOVIP7 + "/libgstdovip7.so\" libgstdovip7.so",
  "      [ ! -e " + CX_HOOK + " ] || [ ! -f \"" + C1_FEL_FLAG + "\" ] || w25_pd_cmp \"" + PAYLOAD_C1 + "/libgstdovifel.so\" \"" + C1_FEL + "/libgstdovifel.so\" libgstdovifel.so ;;",
  "    esac ;;",
  "  " + PROFILE_C2 + ") [ ! -e " + C2_HOOK + " ] || w25_pd_cmp \"" + PAYLOAD_CX + "/$MKV\" \"$C2_GST/$MKV\" $MKV",
  "    # The own sets' DTS decoder. No other TV has this file.",
  "    [ ! -e " + C2_HOOK + " ] || [ ! -f \"$C2_DEC/libgstdtsdec.so\" ] || w25_pd_cmp \"" + PAYLOAD_LM21U + "/libgstdtsdec.so\" \"$C2_DEC/libgstdtsdec.so\" libgstdtsdec.so ;;",
  "esac",
  "echo \"PAYLOAD_STAGED_PRESENT=$PD_PRESENT\"",
  "echo \"PAYLOAD_HASHABLE=$PD_HASHABLE\"",
  "echo \"PAYLOAD_DRIFT_FILES=$(echo $PD_DRIFT)\"",
  "echo \"PAYLOAD_MISSING_FILES=$(echo $PD_MISSING)\"",
  "",
  "# --- PROBE 9: DTS-HD passthrough's kernel module (read-only) ---",
  "echo \"KMOD_KERNEL=$(uname -r)\"",
  "echo \"KMOD_REFUSAL=$(w25_kmod_refusal)\"",
  "echo \"KMOD_LOADED=$([ -d \"$KMOD_MODULE\" ] && echo 1 || echo 0)\"",
  "echo \"KMOD_LOADER=$(grep -m1 '^earc-route: ' \"$KMOD_OUT\" 2>/dev/null | tail -c 300)\"",
  "",
  "# --- PROBE 10: DTS:X opt-in, arccontroller's env file (read-only) ---",
  dtsxProbeLines().join("\n"),
  "",
  "# --- PROBE 11: the Wi-Fi check and its last result (read-only) ---",
  wifiProbeLines().join("\n")
]).join("\n");

/**
 * Run the read-only detection probe and parse its KEY=VALUE output.
 * @returns {Promise<{profile:string, probes:Object}>}
 */
function detectProfile() {
  return rootExec(DETECT_PROBE).then(function (r) {
    var kv = {};
    (r.stdout || "").split("\n").forEach(function (line) {
      var i = line.indexOf("=");
      if (i > 0) kv[line.slice(0, i).trim()] = line.slice(i + 1).trim();
    });
    return { profile: kv.PROFILE || "unknown", probes: kv };
  });
}

/** True for a profile we have a real, matched mechanism for. */
function isKnownProfile(profile) {
  return profile === PROFILE_W25 || isCxPayloadProfile(profile) || profile === PROFILE_C2;
}

/** Profiles that run the CX demuxer-override mechanism and payload. */
function isCxPayloadProfile(profile) {
  return profile === PROFILE_CX || profile === PROFILE_C1;
}

/**
 * Copy a compatVerdict() result onto a response, or leave the response untouched
 * when the gate does not apply (null). Keeping the keys ABSENT rather than null
 * is the point -- see the note in compatVerdict().
 */
function addCompatFields(res, c) {
  if (!c) return res;
  res.verdict = c.verdict;
  res.verdictReason = c.verdictReason;
  res.verifiedLabel = c.verifiedLabel;
  res.canForce = c.canForce;
  res.loaderResolves = c.loaderResolves;
  res.loaderDetail = c.loaderDetail;
  res.measured = c.measured;
  return res;
}

/**
 * Is the boot script installed on this TV the one THIS app build would write?
 *
 * It is only rewritten by Enable / install.sh, so after an app update a TV that
 * is already enabled keeps enforcing the OLD gate -- including its old
 * verified-sets table -- while the app's embedded probe judges with the new one.
 * In that window the two genuinely disagree, so it is reported rather than
 * papered over. Refreshing it is Enable's job, which finishUpdate runs after an
 * app update while DTS is on.
 *
 * The stamp is the primary signal. The md5 is a cross-check that catches the case
 * the stamp cannot: a script whose behaviour changed without the stamp being
 * bumped. Both degrade to "not stale" rather than erroring when unavailable (no
 * crypto module, or no md5sum on the TV).
 *
 * A script that is not installed at all is NOT stale -- there is no older gate
 * running to disagree with. Neither is one whose hook symlink is gone (Disable
 * leaves the file behind, and Enable rewrites it anyway). A script present with NO
 * stamp is stale: that is exactly what an older build wrote. A script NEWER than
 * this app is reported as `hookNewer`, never as stale, because the remedy there is
 * to update the app -- advising Enable would downgrade the gate.
 *
 * The other profiles have no gate version in their boot script. Theirs is only old while it is
 * still the one 2.113 or older left under /var/lib/webosbrew; else this returns null, and the
 * caller omits the fields.
 */
function hookStaleness(profile, kv, expectedMd5) {
  if (profile !== PROFILE_W25) {
    return kv.OLD_FOLDERS !== "1" ? null : { hookStale: true, hookNewer: false,
      hookStaleReason: "The app's files are still in the folder an older version used. Press Apply to move them into the app." };
  }
  var appVer = kv.APP_GATE_VERSION || "";
  var hookVer = kv.HOOK_GATE_VERSION || "";
  var out = {
    appGateVersion: appVer || "unknown",
    hookGateVersion: hookVer || null,
    hookScriptInstalled: kv.HOOK_SCRIPT_PRESENT === "1",
    hookLinked: kv.HOOK_LINKED === "1",
    hookStale: false,
    hookNewer: false,
    hookStaleReason: ""
  };
  if (!out.hookScriptInstalled) {
    out.hookStaleReason = "No boot script is installed on this TV, so nothing is enforcing an older gate.";
    return out;
  }
  // Disabled on purpose: the script FILE survives Disable (only the hook symlink
  // goes), so nothing of it runs at boot and its version cannot matter yet. Enable
  // rewrites it anyway, so nagging here would offer a remedy whose real effect is
  // to re-enable a TV the user deliberately turned off.
  if (!out.hookLinked) {
    out.hookStaleReason = "DTS is disabled on this TV, so the installed boot script does not run. Turn on refreshes it.";
    return out;
  }
  if (!hookVer) {
    out.hookStale = true;
    out.hookStaleReason = "The installed boot script carries no gate stamp, so an older build of this app wrote it. Press Apply to update it.";
    return out;
  }
  // NUMERIC, not string, and direction matters. The CLI tarball and the app ship
  // on independent tracks (HBC lag is normal), so a TV installed from a newer
  // tarball legitimately runs a gate AHEAD of this app. Calling that "stale" and
  // advising Enable would rewrite the newer script with this build's older gate --
  // a silent downgrade of the very guard being reported on.
  var hookN = /^[0-9]+$/.test(hookVer) ? parseInt(hookVer, 10) : null;
  var appN = /^[0-9]+$/.test(appVer) ? parseInt(appVer, 10) : null;
  if (hookN !== null && appN !== null && hookN > appN) {
    out.hookNewer = true;
    out.hookStaleReason = "The installed boot script enforces gate version " + hookVer +
      ", which is NEWER than this app build's gate version " + appVer +
      ". Update the app; do not press Apply, which would replace it with the older gate.";
    return out;
  }
  if (hookN !== null && appN !== null ? hookN < appN : hookVer !== appVer) {
    out.hookStale = true;
    out.hookStaleReason = "The installed boot script enforces gate version " + hookVer +
      ", but this app build ships gate version " + appVer + ". Press Apply to update it.";
    return out;
  }
  // A switch writes this build's boot script, also in the old place.
  if (kv.HOOK_OLD_PLACE === "1") {
    out.hookStale = true;
    out.hookStaleReason = "Its files are still outside the app's folder, so they would stay on the TV after the app is removed. Press Apply to move them.";
    return out;
  }
  if (expectedMd5 && kv.HOOK_SCRIPT_MD5 && kv.HOOK_SCRIPT_MD5 !== expectedMd5) {
    out.hookStale = true;
    out.hookStaleReason = "The installed boot script reports gate version " + appVer +
      " but its contents differ from what this app build would write. Press Apply to update it.";
    return out;
  }
  out.hookStaleReason = "The installed boot script matches this app build.";
  return out;
}

/** Copy a hookStaleness() result onto a response; no-op when it does not apply. */
function addHookFields(res, h) {
  if (!h) return res;
  res.hookStale = h.hookStale;
  res.hookNewer = h.hookNewer;
  res.hookStaleReason = h.hookStaleReason;
  res.hookGateVersion = h.hookGateVersion;
  res.appGateVersion = h.appGateVersion;
  res.hookScriptInstalled = h.hookScriptInstalled;
  res.hookLinked = h.hookLinked;
  return res;
}

/**
 * Is the payload STAGED on this TV the one this app build ships?
 *
 * The companion to hookStaleness(). An app update replaces the bundled
 * payload/** but never re-runs Enable, so the TV keeps decoding with the .so it
 * was last enabled with -- silently, because unlike the boot script the binaries
 * carry no version stamp to compare. PROBE 8 md5s the bundled and staged copies
 * (both are on the TV) and reports which differ; this maps that onto the
 * detect/status contract.
 *
 * Reports only. Re-staging is Enable's job: doing it here would re-apply a
 * mechanism the user may have deliberately Disabled. finishUpdate runs it while DTS is on.
 *
 * On the other profiles only the MKV reader is compared (and a C1's Full Dolby Vision plugin, or
 * the DTS decoder of an LM21U or LM21A TV), and the missing files are webOS 25's. While it matches this returns null, and the caller omits the fields.
 */
function payloadStaleness(profile, kv) {
  var drift = (kv.PAYLOAD_DRIFT_FILES || "").split(/\s+/).filter(Boolean);
  var missing = (kv.PAYLOAD_MISSING_FILES || "").split(/\s+/).filter(Boolean);
  if (profile !== PROFILE_W25) {
    if (!drift.length) return null;
    missing = [];
  }
  var out = {
    payloadStale: false,
    payloadStaleFiles: drift,
    payloadStaleReason: ""
  };
  // Nothing staged at all => this TV was never enabled (or was uninstalled).
  // That is not drift, and telling someone their payload is stale when they have
  // not installed one would be nonsense. Enable is already the obvious next step.
  if (kv.PAYLOAD_STAGED_PRESENT !== "1") {
    out.payloadStaleReason = "No payload is staged on this TV yet, so there is nothing to compare.";
    return out;
  }
  if (kv.PAYLOAD_HASHABLE === "0") {
    out.payloadStaleReason = "No md5sum on this TV, so the staged payload could not be compared.";
    return out;
  }
  // A file this build ships that is absent from the staged set is a partial stage
  // (e.g. enabled by an older build that shipped no demuxers), which Enable fixes
  // the same way drift does -- so report it, but name it accurately.
  if (drift.length && missing.length) {
    out.payloadStale = true;
    out.payloadStaleReason = "The staged payload differs from this app build (" + drift.join(", ") +
      ") and is missing " + missing.join(", ") + ". Press Apply to update it.";
    return out;
  }
  if (drift.length) {
    out.payloadStale = true;
    out.payloadStaleReason = "This app build ships newer " + drift.join(", ") +
      " than the copy staged on this TV. Press Apply to update it.";
    return out;
  }
  if (missing.length) {
    out.payloadStale = true;
    out.payloadStaleReason = "This app build ships " + missing.join(", ") +
      (missing.length > 1 ? ", which are not staged on this TV. Press Apply to install them."
                          : ", which is not staged on this TV. Press Apply to install it.");
    return out;
  }
  out.payloadStaleReason = "The staged payload matches this app build.";
  return out;
}

/** Copy a payloadStaleness() result onto a response; no-op when it does not apply. */
function addPayloadFields(res, p) {
  if (!p) return res;
  res.payloadStale = p.payloadStale;
  res.payloadStaleReason = p.payloadStaleReason;
  res.payloadStaleFiles = p.payloadStaleFiles;
  return res;
}

/**
 * Map the probe's COMPAT_ and FP_ output onto the detect/status contract.
 *
 * `supported` (elsewhere) still means only "a mechanism exists for this
 * profile", so app.js keeps working; `verdict` is the separate question of
 * whether we are willing to apply that mechanism to THIS TV:
 *
 *   verified   stock plugin fingerprints are in the verified-sets table
 *   forced     no table match, but the user opted in and nothing changed since
 *   drift      the stock plugins changed since the install (firmware update);
 *              refused unconditionally, canForce is 0
 *   unverified no table match and no opt-in -- the one forceable verdict
 *   refused    no mechanism matches this TV's profile at all
 *
 * The CX and C1 profiles run on any TV with their GStreamer, LCD sets nobody has tried
 * included, so there `verified` means a model and firmware on the CX_TESTED list. Every other
 * one is `unverified` until the user opts in.
 *
 * `canForce` deliberately folds in the loader gate: offering "Try anyway" when
 * the payload's own dependencies cannot resolve on this TV would just produce a
 * second refusal. The gate shell keeps the two layers separate; only the
 * user-facing affordance combines them.
 *
 * The exception is the state before the first Enable, where the core payload is
 * not staged and the loader question is not answerable (COMPAT_LOADER_STAGED=0).
 * Treating that as "cannot load" would hide the opt-in behind an Enable the
 * verdict has already refused -- so it does not veto canForce. Enable stages the
 * payload and only then runs the real loader gate, before binding anything, so a
 * TV that genuinely cannot load the payload is still refused, with the reason.
 */
function compatVerdict(profile, kv) {
  var measured = {
    libgstlibav: kv.LIBAV_MD5 || null,
    libgstisomp4: kv.ISOMP4_MD5 || null,
    libgstmpegtsdemux: kv.MPEGTS_MD5 || null
  };
  if (kv.C2_OWNED === "1" && profile !== PROFILE_C2) {
    return {
      verdict: "drift",
      verdictReason: "An app-owned C2/G2 install exists, but the exact target identity no longer matches; Enable and boot apply are refused while Disable/Uninstall remain available.",
      verifiedLabel: "EXPERIMENTAL C2/G2/CS opt-in",
      canForce: false, loaderResolves: null, loaderDetail: "",
      measured: { libgstlibav: kv.C2_LIBAV_SHA256 || null, libgstisomp4: kv.C2_ISOMP4_SHA256 || null, libgstmatroska: kv.C2_MATROSKA_SHA256 || null }
    };
  }
  if (profile === PROFILE_W25) {
    var loaderOk = kv.COMPAT_LOADER === "ok";
    var notStagedYet = !loaderOk && kv.COMPAT_LOADER_STAGED === "0";
    return {
      verdict: kv.COMPAT_VERDICT || "unverified",
      verdictReason: kv.COMPAT_REASON || "the compatibility probe returned no verdict",
      verifiedLabel: kv.COMPAT_LABEL || "",
      canForce: kv.COMPAT_CANFORCE === "1" && (loaderOk || notStagedYet),
      loaderResolves: loaderOk ? true : (notStagedYet ? null : false),
      loaderDetail: loaderOk ? "" : (kv.COMPAT_LOADER || "unknown"),
      measured: measured
    };
  }
  if (profile === PROFILE_C2) {
    var hashable = kv.C2_HASH_TOOL === "1" && /^[0-9a-f]{64}$/.test(kv.C2_GSTCOOL_SHA256 || "");
    // Match the triple against EACH accepted set, never field-by-field across sets:
    // mixing set 1's libav with set 2's isomp4 must not pass. Mirrors the shell
    // c2_expected() exactly, and both are generated from C2_EXPECTED_SETS.
    var matchedSet = c2MatchSet(kv.C2_LIBAV_SHA256, kv.C2_ISOMP4_SHA256, kv.C2_MATROSKA_SHA256, kv.HARDWARE_ID);
    var exactHashes = matchedSet !== null;
    var ownerPresent = kv.C2_OWNED === "1";
    var owned = ownerPresent && kv.C2_BASELINE_VALID === "1";
    // A native or own install never binds libgstlibav, so its first bind stands in.
    var bound = (c2KeepsLibav(kv.C2_FP_LIBGSTLIBAV) ? kv.C2_MOUNT_ISO : kv.C2_MOUNT_LIBAV) === "owned";
    var foreign = kv.C2_FOREIGN === "1";
    var baselineIdentity = kv.C2_FP_HARDWARE_ID === (kv.HARDWARE_ID || "") &&
      kv.C2_FP_PRODUCT_ID === (kv.PRODUCT_ID || "") && kv.C2_FP_BOARD_TYPE === (kv.BOARD_TYPE || "") &&
      kv.C2_FP_FIRMWARE === (kv.WEBOS_MANUFACTURING_VERSION || "") && kv.C2_FP_WEBOS === (kv.WEBOS_RELEASE || "") &&
      kv.C2_FP_GSTREAMER === (kv.GST_VERSION || "") &&
      c2MatchSet(kv.C2_FP_LIBGSTLIBAV, kv.C2_FP_LIBGSTISOMP4, kv.C2_FP_LIBGSTMATROSKA, kv.C2_FP_HARDWARE_ID) !== null &&
      /^[0-9a-f]{64}$/.test(kv.C2_FP_GSTCOOL || "");
    var measurableBaseline = (kv.C2_MOUNT_LIBAV === "owned" || kv.C2_FP_LIBGSTLIBAV === kv.C2_LIBAV_SHA256) &&
      (kv.C2_MOUNT_ISO === "owned" || kv.C2_FP_LIBGSTISOMP4 === kv.C2_ISOMP4_SHA256) &&
      (kv.C2_MOUNT_MKV === "owned" || kv.C2_FP_LIBGSTMATROSKA === kv.C2_MATROSKA_SHA256) &&
      (kv.C2_MOUNT_CONFIG === "owned" || kv.C2_FP_GSTCOOL === kv.C2_GSTCOOL_SHA256);
    var reason = matchedSet && matchedSet.native
      ? "LG's files on this TV are the same as on " + matchedSet.label + ", with LG's own DTS decoder; the experimental fix binds DTS-capable demuxers only, with no decoder and no rank change. It requires an explicit two-step opt-in."
      : matchedSet && matchedSet.own
      ? "LG's files on this TV are the same as on the " + matchedSet.label + ". The experimental fix adds a DTS decoder, which plays DTS in stereo, and file readers that show DTS tracks. It worked in a test with LG's own files, but no TV has run it. It requires an explicit two-step opt-in."
      : "C2/G2 support is experimental and requires an explicit two-step opt-in.";
    var verdict = "unverified";
    var canForce = hashable && exactHashes && !foreign && !ownerPresent;
    if (!hashable) {
      verdict = "refused";
      // "SHA-256 is unavailable" was unattributable: a missing sha256sum and an
      // unreadable target read the same, and because this is checked BEFORE the
      // foreign-bind case it also masks a leftover bind. Name what failed.
      var unhashed = [];
      if (!kv.C2_LIBAV_SHA256) unhashed.push("libgstlibav.so");
      if (!kv.C2_ISOMP4_SHA256) unhashed.push("libgstisomp4.so");
      if (!kv.C2_MATROSKA_SHA256) unhashed.push("libgstmatroska.so");
      // Empty means unreadable; non-empty but malformed is a different fault.
      if (!kv.C2_GSTCOOL_SHA256) unhashed.push("gstcool.conf");
      if (kv.C2_HASH_TOOL !== "1") {
        reason = "No working sha256sum on this TV, so the exact-match gate cannot be " +
          "evaluated; refusing fail-closed.";
      } else if (unhashed.length) {
        reason = "Could not read these stock files to hash them: " + unhashed.join(", ") +
          ". A leftover bind-mount from an interrupted attempt is the usual cause -- " +
          "reboot the TV to clear it and try again. Refusing fail-closed until then.";
      } else {
        reason = "SHA-256 returned an invalid digest; refusing fail-closed.";
      }
      canForce = false;
    }
    else if (ownerPresent && !owned) { verdict = "drift"; reason = "C2 owner exists without a complete valid baseline; recovery is never forceable."; canForce = false; }
    else if (kv.C2_RECOVERY_PRESENT === "1") { verdict = "drift"; reason = "C2 recovery state is active; Enable is refused until owned teardown succeeds."; canForce = false; }
    else if (foreign) { verdict = "refused"; reason = "A legacy hook or plugin bind exists without the DTS Enabler C2 owner marker; refusing to adopt or modify foreign state."; canForce = false; }
    else if (owned && (kv.C2_INIT_KIND === "foreign" || kv.C2_HOOK_KIND === "foreign")) { verdict = "drift"; reason = "The dedicated C2 init or hook content is foreign; refusing unconditionally."; canForce = false; }
    else if (owned && baselineIdentity && measurableBaseline && bound) { verdict = "forced"; reason = "App-owned experimental C2/G2 baseline is active; boot revalidates pristine hashes before every apply."; }
    else if (owned && baselineIdentity && measurableBaseline && exactHashes) { verdict = "forced"; reason = "App-owned experimental C2/G2 baseline is unchanged."; }
    else if (owned) { verdict = "drift"; reason = "C2/G2 firmware, plugin, or gstcool.conf identity differs from the persisted baseline; refusing unconditionally."; canForce = false; }
    else if (!exactHashes) { verdict = "refused"; reason = "LG's files on firmware " + (kv.WEBOS_MANUFACTURING_VERSION || "unknown") + " aren't the same as on any C2, G2 or CS firmware the app knows. Send a report and this one can be looked at."; canForce = false; }
    return {
      verdict: verdict, verdictReason: reason,
      verifiedLabel: "EXPERIMENTAL C2/G2/CS opt-in — LG's files matched",
      canForce: canForce, loaderResolves: null, loaderDetail: "validated after inert staging",
      measured: { libgstlibav: kv.C2_LIBAV_SHA256 || null, libgstisomp4: kv.C2_ISOMP4_SHA256 || null, libgstmatroska: kv.C2_MATROSKA_SHA256 || null }
    };
  }
  if (isCxPayloadProfile(profile)) {
    var tested = cxTested(kv), optedIn = kv.CX_OPTED_IN === "1";
    return {
      verdict: tested ? "verified" : optedIn ? "forced" : "unverified",
      verdictReason: tested ? "DTS has played on this model and firmware."
        : optedIn ? "This model and firmware aren't on the tested list. DTS was turned on here before."
        : "Nobody has tried DTS on this model and firmware yet.",
      verifiedLabel: tested ? tested.label : "",
      canForce: !tested && !optedIn,
      loaderResolves: null, loaderDetail: "",
      // Under a bind of ours the live hash is not LG's file.
      measured: {
        libgstlibav: kv.C2_MOUNT_LIBAV === "none" && kv.C2_LIBAV_SHA256 || null,
        libgstisomp4: kv.C2_MOUNT_ISO === "none" && kv.C2_ISOMP4_SHA256 || null,
        libgstmatroska: kv.C2_MOUNT_MKV === "none" && kv.C2_MATROSKA_SHA256 || null
      }
    };
  }
  /* Native DTS is good news, not a refusal. Reporting "refused" here was actively
   * misleading: it told C3/G3/M3 and C4/G4/M4/T4 owners their TV was unsupported
   * when in fact LG never took DTS away from them. There is nothing to enable, so
   * canForce stays false -- but the wording must not imply a missing capability. */
  /* Decoder present but rank-disabled. The opposite message to PROFILE_NATIVE: this
   * TV DOES need a fix. The mechanism is known and small -- raise avdec_dca's rank
   * and override the nerfed demuxers, exactly what upstream dts_restore does -- but
   * this project has no 2023-generation hardware, so it is reported rather than
   * offered. Saying "unsupported" would be as wrong as saying "nothing to do". */
  if (profile === PROFILE_NATIVE_GATED) {
    return {
      verdict: "gated",
      verdictReason: "This TV's audio configuration mentions a DTS decoder (avdec_dca at rank 0 in gstcool.conf) but that is a leftover entry — on the builds checked so far the decoder is not actually present in the firmware, so there is nothing a rank change could switch on. Restoring DTS here needs a decoder supplied, which is a bigger job than this app does for your generation, and no such profile is shipped. Nothing has been changed on your TV. Please open an issue with your model and firmware version so this generation can be looked at properly.",
      verifiedLabel: "DTS not available — needs a decoder supplied, no profile for this generation",
      canForce: false,
      loaderResolves: null,
      loaderDetail: "",
      measured: measured
    };
  }
  if (profile === PROFILE_NATIVE) {
    return {
      verdict: "native",
      verdictReason: "This TV already decodes DTS natively — LG's own dts_audiodec is registered, so there is nothing for this app to restore. Enabling is neither needed nor offered. If a DTS file still fails to play here, it is a container issue rather than a missing decoder (on some 2023 sets local MKV is gated separately).",
      verifiedLabel: "native DTS — no action needed",
      canForce: false,
      loaderResolves: null,
      loaderDetail: "",
      measured: measured
    };
  }
  var diagnosticReason = "no supported DTS-restore mechanism matches this diagnostic profile.";
  if (profile === "webos22-o22-c2-diagnostic") {
    diagnosticReason = kv.C2_GATE_FAIL
      ? "C2-family evidence was found, but these exact C2 gates mismatched: " + kv.C2_GATE_FAIL +
        ". Report those values if you want this firmware added."
      : "C2-family evidence was found, but one or more exact C2 gates (OTA ID, model family, firmware, webOS, GStreamer, loader, or soft-float ABI) mismatched.";
  }
  else if (profile === PROFILE_B2) diagnosticReason = "B2/W22H firmware has no registered DTS decoder and its sink path is unverified; no safe mechanism exists.";
  /* Reached only if a W23O set somehow does NOT register dts_audiodec (the native-dts
   * override above catches the normal case). LG restored DTS for 2023, so that would
   * be an unexpected build rather than the family lacking a decoder -- say so, and do
   * not offer the C2 payload, which is a different GStreamer generation. */
  else if (profile === PROFILE_C3) diagnosticReason = "C3/W23O sets normally have native DTS (LG restored it in 2023), but no dts_audiodec was found on this build. Nothing is offered: the C2 payload targets a different GStreamer generation and is not compatible here. Please report this TV's firmware version.";
  else if (profile === PROFILE_B3) diagnosticReason = "B3/W23H firmware has a distinct proprietary decoder/sink path; no restore mechanism is verified.";
  return {
    verdict: "refused",
    verdictReason: diagnosticReason,
    verifiedLabel: "",
    canForce: false,
    loaderResolves: null,
    loaderDetail: "",
    measured: measured
  };
}

module.exports = {
  detectProfile: detectProfile,
  isKnownProfile: isKnownProfile,
  isCxPayloadProfile: isCxPayloadProfile,
  addCompatFields: addCompatFields,
  hookStaleness: hookStaleness,
  addHookFields: addHookFields,
  payloadStaleness: payloadStaleness,
  addPayloadFields: addPayloadFields,
  compatVerdict: compatVerdict
};
