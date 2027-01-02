/* Per-profile active-state probes used by status. Split out of service.js; the code is
 * moved as it was. */
"use strict";

var W25_COMPAT_SH = require("./boot-script").W25_COMPAT_SH;
var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var HD44_C1_KERNEL = require("./constants").HD44_C1_KERNEL;
var HD44_CX_KERNEL = require("./constants").HD44_CX_KERNEL;
var HD44_DIR = require("./constants").HD44_DIR;
var HD44_TRY_FLAG = require("./constants").HD44_TRY_FLAG;
var PAYLOAD_44 = require("./constants").PAYLOAD_44;
var READ_SOUND_OUTPUT = require("./constants").READ_SOUND_OUTPUT;
var W25_CFG_LIVE = require("./constants").W25_CFG_LIVE;
var W25_DEST = require("./constants").W25_DEST;
var W25_FEL_LIVE = require("./constants").W25_FEL_LIVE;
var W25_HI10_LIVE = require("./constants").W25_HI10_LIVE;
var PAYLOAD_W25_DMX = require("./constants").PAYLOAD_W25_DMX;
var W25_DMX_DEST = require("./constants").W25_DMX_DEST;
var W25_GC_LIVE = require("./constants").W25_GC_LIVE;
var W25_HOOK = require("./constants").W25_HOOK;
var W25_ISO_LIVE = require("./constants").W25_ISO_LIVE;
var W25_LGLIBAV = require("./constants").W25_LGLIBAV;
var W25_MKV_LIVE = require("./constants").W25_MKV_LIVE;
var W25_P7_DV = require("./constants").W25_P7_DV;
var W25_P7_STATE = require("./constants").W25_P7_STATE;
var W25_REG_TARGET = require("./constants").W25_REG_TARGET;
var W25_STOCK_FP = require("./constants").W25_STOCK_FP;
var W25_THD_DEST = require("./constants").W25_THD_DEST;
var W25_TSD_LIVE = require("./constants").W25_TSD_LIVE;
var hd44HdmiPrereq = require("./hd44").hd44HdmiPrereq;
var hd44HdmiProbe = require("./hd44").hd44HdmiProbe;
var hd44HoldPrereq = require("./hd44").hd44HoldPrereq;
var hd44HoldProbe = require("./hd44").hd44HoldProbe;
var hd44OutputNow = require("./hd44").hd44OutputNow;
var C1_GAINS = require("./cx-constants").C1_GAINS;
var C1_PT_FLAG = require("./cx-constants").C1_PT_FLAG;
var C1_PT_DD_FLAG = require("./cx-constants").C1_PT_DD_FLAG;
var C1_PT_RUN = require("./cx-constants").C1_PT_RUN;
var C1_THD_FLAG = require("./cx-constants").C1_THD_FLAG;
var CX_EAC3_FLAG = require("./cx-constants").CX_EAC3_FLAG;
var CX_DIRS_NOW = require("./cx-constants").CX_DIRS_NOW;
var CX_GST = require("./cx-constants").CX_GST;
var CX_HOOK = require("./cx-constants").CX_HOOK;
var GSTCOOL = require("./cx-constants").GSTCOOL;
var c1DvFelProbe = require("./cx-shell").c1DvFelProbe;
var c1FelPrereq = require("./cx-shell").c1FelPrereq;
var c1HttpsProbe = require("./cx-shell").c1HttpsProbe;
var c1HttpsPrereq = require("./cx-shell").c1HttpsPrereq;
var c1TrueHdProbe = require("./cx-shell").c1TrueHdProbe;
var cxEac3Prereq = require("./cx-shell").cxEac3Prereq;
var cxEac3Probe = require("./cx-shell").cxEac3Probe;
var cxTrueHdPrereq = require("./cx-shell").cxTrueHdPrereq;
var marsPrereq = require("./cx-shell").marsPrereq;
var W25_APPDTS_FLAG = require("./w25-optin").W25_APPDTS_FLAG;
var W25_DECODE_DTS_FLAG = require("./w25-optin").W25_DECODE_DTS_FLAG;
var W25_HD_FLAG = require("./w25-optin").W25_HD_FLAG;
var W25_MULTICH_FLAG = require("./w25-optin").W25_MULTICH_FLAG;
var W25_DV_L5_FULL_FLAG = require("./w25-optin").W25_DV_L5_FULL_FLAG;
var W25_DV_HDR10_FLAG = require("./w25-optin").W25_DV_HDR10_FLAG;
var W25_P7_OWN_FLAG = require("./w25-optin").W25_P7_OWN_FLAG;
var W25_TRUEHD_NATIVE_FLAG = require("./w25-optin").W25_TRUEHD_NATIVE_FLAG;
var W25_THD_ATMOS_FLAG = require("./w25-optin").W25_THD_ATMOS_FLAG;
var w25ThdAtmosKnownSh = require("./w25-optin").w25ThdAtmosKnownSh;
var W25_PT_FLAG = require("./w25-optin").W25_PT_FLAG;
var W25_PT_RUN = require("./w25-optin").W25_PT_RUN;
var W25_RX_PLAYS_DTSHD_FLAG = require("./w25-optin").W25_RX_PLAYS_DTSHD_FLAG;
var W25_RX_NO_DTS_FLAG = require("./w25-optin").W25_RX_NO_DTS_FLAG;
var W25_SINK_TRY_FLAG = require("./w25-optin").W25_SINK_TRY_FLAG;
var W25_PLAIN_TRY_FLAG = require("./w25-optin").W25_PLAIN_TRY_FLAG;
var w25HdReadinessSteps = require("./w25-optin").w25HdReadinessSteps;
var w25FelWantedSh = require("./w25-optin").w25FelWantedSh;
var W25_HI10_FLAG = require("./w25-optin").W25_HI10_FLAG;
var w25Hi10FitsSh = require("./w25-optin").w25Hi10FitsSh;
var w25EdidStockSh = require("./w25-optin").w25EdidStockSh;
var w25HdmiDtsState = require("./w25-optin").w25HdmiDtsState;

/* =======================================================================
 * Per-profile active-state probe (used by status)
 * ===================================================================== */
/* The compat block's own w25_pt_sink_verified, so the probe and the boot watcher share one table. */
function w25SinkVerifiedSh() {
  var from = W25_COMPAT_SH.indexOf("w25_pt_sink_verified() {");
  return W25_COMPAT_SH.slice(from, W25_COMPAT_SH.indexOf("}", from) + 1).join("\n");
}
function w25StatusProbe() {
  return [
    w25SinkVerifiedSh(),
    'echo "HOOK=$([ -e ' + W25_HOOK + ' ] && echo 1 || echo 0)"',
    'echo "REGBIND=$(grep -c " $(realpath ' + W25_REG_TARGET + ' 2>/dev/null) " /proc/mounts 2>/dev/null)"',
    'echo "CFGBIND=$(grep -c " ' + W25_CFG_LIVE + ' " /proc/mounts 2>/dev/null)"',
    'echo "GCBIND=$(grep -c " ' + W25_GC_LIVE + ' " /proc/mounts 2>/dev/null)"',
    'echo "LIBAVBIND=$(grep -c " ' + W25_LGLIBAV + ' " /proc/mounts 2>/dev/null)"',
    'echo "DTSDEC=$(GST_REGISTRY_FORK=no gst-inspect-1.0 dtsdec >/dev/null 2>&1 && echo 1 || echo 0)"',
    'echo "TRUEHD=$(GST_REGISTRY_FORK=no gst-inspect-1.0 avdec_truehd >/dev/null 2>&1 && echo 1 || echo 0)"',
    'echo "DTSLIBSTAGED=$([ -f ' + W25_DEST + '/libgstdtsdec.so ] && echo 1 || echo 0)"',
    'echo "THDLIBSTAGED=$([ -f ' + W25_THD_DEST + '/libgstlibav.so ] && echo 1 || echo 0)"',
    'echo "ISOBIND=$(grep -c " ' + W25_ISO_LIVE + ' " /proc/mounts 2>/dev/null)"',
    'echo "TSDBIND=$(grep -c " ' + W25_TSD_LIVE + ' " /proc/mounts 2>/dev/null)"',
    'echo "MKVBIND=$(grep -c " ' + W25_MKV_LIVE + ' " /proc/mounts 2>/dev/null)"',
    'echo "P7DV=$([ -f ' + W25_P7_DV + ' ] && echo 1 || echo 0)"',
    'P7_STATE=$(cat ' + W25_P7_STATE + ' 2>/dev/null); echo "P7_STATE=$P7_STATE"',
    'echo "P7_FLAG=$(cat ' + W25_P7_OWN_FLAG + ' 2>/dev/null)"',
    // The firmware is the same on TVs with and without Dolby Vision. LG's config says which this is.
    'case "$P7_STATE" in base*) echo "DV_TV=$(script -q -e -c "luna-send -n 1 luna://com.webos.service.config/getConfigs \'{\\"configNames\\":[\\"tv.config.supportDolbyHDRContents\\"]}\'" /dev/null 2>/dev/null | sed -n \'s/.*"tv.config.supportDolbyHDRContents": *\\([a-z]*\\).*/\\1/p\' | head -n1)" ;; esac',
    'echo "DMXSTAGED=$([ -f ' + W25_DMX_DEST + '/libgstisomp4.so ] && [ -f ' + W25_DMX_DEST + '/libgstmpegtsdemux.so ] && echo 1 || echo 0)"',
    // The boot hook rewrites stock.fp on EVERY run, so "mtime older than boot"
    // means the hook has not run yet this boot. Read all three clocks in one
    // probe so they share one moment; the service does the comparison.
    'echo "STOCKFP_MTIME=$(stat -c %Y ' + W25_STOCK_FP + ' 2>/dev/null || echo 0)"',
    'echo "NOW_EPOCH=$(date +%s)"',
    'echo "UPTIME_S=$(cut -d. -f1 /proc/uptime)"',
    // App-DTS opt-in: the marker is the intent, the live edidType is the effect.
    // Report both so the UI can tell "asked for, not applied yet" from "on".
    'echo "APPDTS_FLAG=$([ -f ' + W25_APPDTS_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "PT_FLAG=$([ -f ' + W25_PT_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "HD_FLAG=$([ -f ' + W25_HD_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "DECODE_DTS=$([ -f ' + W25_DECODE_DTS_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "RX_NO_DTS=$([ -f ' + W25_RX_NO_DTS_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "MULTICH=$([ -f ' + W25_MULTICH_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "RX_PLAYS_DTSHD=$([ -f ' + W25_RX_PLAYS_DTSHD_FLAG + ' ] && echo 1 || echo 0)"',
    w25HdmiDtsState(),
    w25EdidStockSh(),
    'echo "EDID_STOCK=$(w25_edid_stock)"',
    'echo "DV_L5_FULL=$([ -f ' + W25_DV_L5_FULL_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "DV_HDR10=$([ -f ' + W25_DV_HDR10_FLAG + ' ] && echo 1 || echo 0)"',
    // Full Dolby Vision: the choice, whether it is live, and its two prerequisites of its own.
    w25FelWantedSh(),
    'echo "DV_FEL=$(w25_fel_wanted && echo 1 || echo 0)"',
    'echo "DV_FEL_LIVE=$([ -e ' + W25_FEL_LIVE + ' ] && echo 1 || echo 0)"',
    APPBASE_PRELUDE,
    'echo "FEL_PAYLOAD=$({ [ -s ' + W25_DMX_DEST + '/libgstdovifel.so ] || [ -s "' + PAYLOAD_W25_DMX + '/libgstdovifel.so" ]; } && echo 1 || echo 0)"',
    'echo "FEL_DECODER=$({ [ "${P7_STATE%% *}" = base ] || grep -q shvc-layer /usr/lib/gstreamer-1.0/libgstlxvideodec.so 2>/dev/null; } && echo 1 || echo 0)"',
    // 10-bit H.264: the same, and whether its plugin fits this TV.
    'echo "HI10=$([ "$(cat ' + W25_HI10_FLAG + ' 2>/dev/null)" = on ] && echo 1 || echo 0)"',
    'echo "HI10_LIVE=$([ -e ' + W25_HI10_LIVE + ' ] && echo 1 || echo 0)"',
    w25Hi10FitsSh(),
    'echo "TRUEHD_NATIVE=$([ -f ' + W25_TRUEHD_NATIVE_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "THD_ATMOS=$([ -f ' + W25_THD_ATMOS_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "THD_ATMOS_KNOWN=$(' + w25ThdAtmosKnownSh() + ' && echo 1 || echo 0)"',
    w25HdReadinessSteps(),
    // Only while the watcher is alive: dtsdec ignores the file otherwise too.
    'P=$(cat ' + W25_PT_RUN + '/watcher.pid 2>/dev/null); echo "PT_OUT=$([ -n "$P" ] && [ -d /proc/$P ] && cut -d" " -f2- ' + W25_PT_RUN + '/sound-output 2>/dev/null)"',
    // PT_OUT is empty while the watcher is off: read the output once, as the watcher does but without subscribing.
    'P=$(cat ' + W25_PT_RUN + '/watcher.pid 2>/dev/null); S=; [ -n "$P" ] && [ -d /proc/$P ] && S=$(cut -d" " -f2- ' + W25_PT_RUN + '/sound-output 2>/dev/null)',
    'if [ -z "$S" ]; then ' + READ_SOUND_OUTPUT + '; fi; echo "SOUND_OUT=$S"',
    // The same hash the watcher checks at start, which only runs while passthrough is on.
    'SINK_SHA=$(sha256sum /usr/lib/gstreamer-1.0/libgstlgaudiosink.so 2>/dev/null || busybox sha256sum /usr/lib/gstreamer-1.0/libgstlgaudiosink.so 2>/dev/null)',
    'echo "PT_SINK_OK=$(w25_pt_sink_verified "${SINK_SHA%% *}" && echo 1 || echo 0)"',
    'echo "PT_SINK_TRY=$([ -f ' + W25_SINK_TRY_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "PT_PLAIN_TRY=$([ -f ' + W25_PLAIN_TRY_FLAG + ' ] && echo 1 || echo 0)"',
    // The boot hook's last apply outcome: "<epoch> <on|skipped|failed> <message>".
    'echo "APPDTS_LAST=$(head -n1 ' + W25_DEST + '/appdts.last 2>/dev/null)"',
    'echo "EDIDTYPE=$(script -q -e -c "luna-send -n 1 luna://com.webos.service.config/getConfigs \'{\\"configNames\\":[\\"tv.model.edidType\\"]}\'" /dev/null 2>/dev/null | sed -n \'s/.*"tv.model.edidType":"\\([^"]*\\)".*/\\1/p\' | head -n1)"'
  ].join("\n");
}
function c1Hd44MatchSh() {
  return [
    'HD44_MATCH=0',
    APPBASE_PRELUDE,
    'K=$(uname -r)',
    'if { [ "$K" = ' + HD44_C1_KERNEL + ' ] || [ "$K" = ' + HD44_CX_KERNEL + ' ]; } && [ -f "' + PAYLOAD_44 + '/init_4.4.sh" ]; then',
    '  eval "$(grep -E \'^(SINK|ADEC|LXA)(_SHA256)?=\' "' + PAYLOAD_44 + '/init_4.4.sh")"',
    '  hd44_sha() { h=$(sha256sum "$1" 2>/dev/null); h=${h%% *}; [ -n "$h" ] && case " $2 " in *" $h "*) return 0 ;; esac; return 1; }',
    '  hd44_sha "$SINK" "$SINK_SHA256" && hd44_sha "$ADEC" "$ADEC_SHA256" && hd44_sha "$LXA" "$LXA_SHA256" && HD44_MATCH=1',
    'fi',
    'echo "HD44_MATCH=$HD44_MATCH"'
  ].join("\n");
}
/** cx: the TV is a CX, not a C1. Only the reason for faster HTTPS differs. */
function cxStatusProbe(cx) {
  return [
    CX_DIRS_NOW,
    'echo "HOOK=$([ -e ' + CX_HOOK + ' ] && echo 1 || echo 0)"',
    'echo "MOUNTS=$(grep -c gstreamer-1.0 /proc/mounts 2>/dev/null)"',
    'echo "RANK=$(grep -oE \'avdec_dca=[0-9]+\' ' + GSTCOOL + ' 2>/dev/null | head -1 | cut -d= -f2)"',
    'echo "LIBSTAGED=$([ -d "' + CX_GST + '" ] && echo 1 || echo 0)"',
    // C1 passthrough, same contract as webOS 25: the output only while the watcher is alive.
    'echo "PT_FLAG=$([ -f "' + C1_PT_FLAG + '" ] && echo 1 || echo 0)"',
    'echo "PT_DD=$([ -f "' + C1_PT_DD_FLAG + '" ] && echo 1 || echo 0)"',
    'P=$(cat ' + C1_PT_RUN + '/watcher.pid 2>/dev/null); echo "PT_OUT=$([ -n "$P" ] && [ -d /proc/$P ] && cut -d" " -f2- ' + C1_PT_RUN + '/sound-output 2>/dev/null)"',
    'echo "THD_FLAG=$([ -f "' + C1_THD_FLAG + '" ] && echo 1 || echo 0)"',
    c1TrueHdProbe(),
    // The CX switch is offered only where its prerequisites hold on this TV.
    cxTrueHdPrereq(),
    'echo "THD_CX_OK=$CXTHD_OK"',
    // Passthrough on a Realtek webOS 5 TV: can it work here, or is it on already.
    cx ? marsPrereq() + '\necho "MARS_OK=$MARS_OK"; echo "MARS_ON=$([ -f "' + C1_GAINS + '" ] && echo 1 || echo 0)"' : ':',
    // DTS as Dolby Digital Plus, on a Realtek webOS 5 TV only: it needs the MARS_OK above.
    cx ? [
      'echo "EAC3_FLAG=$([ -f "' + CX_EAC3_FLAG + '" ] && echo 1 || echo 0)"',
      cxEac3Probe(),
      cxEac3Prereq(),
      'echo "EAC3_OK=$EAC3_OK"'
    ].join("\n") : ":",
    // Full Dolby Vision on a C1: the choice, whether it is live, and why it can't be turned on.
    c1DvFelProbe(),
    c1FelPrereq(),
    'echo "FEL_NO=$FEL_NO"',
    c1HttpsProbe(),
    c1HttpsPrereq(cx),
    'echo "HTTPS_NO=$HTTPS_NO"',
    'echo "HD44_KERNEL=$(uname -r)"',
    'echo "HD44_ENABLED=$([ -f "' + HD44_DIR + '/enabled" ] && echo 1 || echo 0)"',
    'echo "HD44_KMOD=$([ -d /sys/module/earc_route ] && echo 1 || echo 0)"',
    'P=$(cat /run/dts25/watcher.pid 2>/dev/null); S=; [ -n "$P" ] && [ -d /proc/$P ] && S=$(cut -d" " -f2- /run/dts25/sound-output 2>/dev/null); echo "HD44_OUT=$S"',
    // While DTS-HD is off no watcher of its own runs: a one-off reading says whether it can go anywhere.
    '[ -n "$S" ] || { ' + hd44OutputNow() + '; }; echo "SOUND_OUT=$S"',
    'echo "HD44_LAST=$(tail -n1 "$HD44_LOG" 2>/dev/null | cut -c1-200)"',
    'echo "HD44_HBR=$([ -f "' + HD44_DIR + '/hbr" ] && echo 1 || echo 0)"',
    'echo "HD44_HBR_SET=$(cat /sys/module/earc_route/parameters/es_out 2>/dev/null)"',
    'echo "HD44_DDP=$([ -f /run/dts25/ddp-ok ] && echo 1 || echo 0)"',
    'echo "HD44_TRY=$([ -f "' + HD44_TRY_FLAG + '" ] && echo 1 || echo 0)"',
    // DTS from HDMI devices, C1 only: the input, whether it is set up, and why it can't be turned on.
    cx ? ':' : hd44HdmiProbe() + '\n' + hd44HdmiPrereq() + '\necho "HDMI_NO=$HDMI_NO"\n' +
      hd44HoldProbe() + '\n' + hd44HoldPrereq() + '\necho "HOLD_NO=$HOLD_NO"',
    // Are LG's sink, decoder and liblxa the builds init_4.4.sh analysed? Its own lists decide, as at boot.
    c1Hd44MatchSh()
  ].join("\n");
}

module.exports = {
  w25StatusProbe: w25StatusProbe,
  cxStatusProbe: cxStatusProbe
};
