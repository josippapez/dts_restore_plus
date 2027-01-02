/* Fixed paths, payload locations, profile names and the webOS 25 mechanism constants
 * shared by every other module. Split out of service.js; the code is moved as it was. */
"use strict";

var PKG_ID = "io.github.josippapez.dtsenabler.service";

var HBC_EXEC = "luna://org.webosbrew.hbchannel.service/exec";
var HBC_REBOOT = "luna://org.webosbrew.hbchannel.service/reboot";

// Every download starts at github.com, which sends it on to its file hosts.
var GITHUB_HOSTS = /(^|\.)(github\.com|githubusercontent\.com)$/;

/* ---- App install tree (payload ships under the APP, not the service) ---- */
// On webOS the app and its JS service install into SEPARATE trees, so the
// service cannot reach the payload via a path relative to __dirname. Address
// the application install dir explicitly.
var APP_ID       = "io.github.josippapez.dtsenabler";
// The app dir differs by install type: homebrew/dev apps live under
// /media/developer/apps/..., production apps under /usr/palm/applications/...
// Resolve it at runtime in the shell via $APPBASE (defined by APPBASE_PRELUDE,
// which every payload-using builder prepends). PAYLOAD_* therefore carry a shell
// variable reference, expanded inside the double-quoted command strings.
var APPBASE_PRELUDE =
  'APPBASE=/media/developer/apps/usr/palm/applications/' + APP_ID + '; ' +
  '[ -d "$APPBASE" ] || APPBASE=/usr/palm/applications/' + APP_ID;
var APP_INSTALL  = "$APPBASE";
/* What the app stages on the TV and its state live in the app's own folder, so removing the
 * app removes them. $W25_HOME holds dts25/, truehd/, demux25/, fel25/ and hi10dec/. It is still the
 * old /var/lib/webosbrew after an update until Apply moves it, and always for install.sh.
 * rootExec puts this before every command. */
var OLD_HOME = "/var/lib/webosbrew";
var NEW_HOME = "$APPBASE/installed";
var HOME_PRELUDE = [
  APPBASE_PRELUDE,
  'W25_HOME=$(readlink /var/lib/webosbrew/init.d/restore_dts25 2>/dev/null)',
  'case $W25_HOME in',
  '  */dts25/init_dts25.sh) W25_HOME=${W25_HOME%/dts25/init_dts25.sh} ;;',
  '  *) W25_HOME=' + NEW_HOME + '; [ -d "$W25_HOME/dts25" ] || [ ! -d ' + OLD_HOME + '/dts25 ] || W25_HOME=' + OLD_HOME + ' ;;',
  'esac',
  'export W25_HOME'
].join("\n");
var PAYLOAD_W25     = APP_INSTALL + "/payload/webos25";          // libgstdtsdec.so + libgstadecswitch.so
var PAYLOAD_W25_THD = APP_INSTALL + "/payload/webos25-truehd";   // libgstlibav.so + ffmpeg libs
var PAYLOAD_W25_DMX = APP_INSTALL + "/payload/webos25-demux";    // patched isomp4 + mpegtsdemux + matroska
var PAYLOAD_W25_KMOD = APP_INSTALL + "/payload/webos25-hdmi";    // earc_route-5.4.ko, earc_route-6.12.ko + their loader
var W25_KMOD_DEST = "$W25_HOME/dts25/hdmi";
var PAYLOAD_CX      = APP_INSTALL + "/payload/cx";               // CX demuxer/libav .so set
var PAYLOAD_C1      = APP_INSTALL + "/payload/c1";               // GStreamer 1.16 dtsdec (C1 only)
var PAYLOAD_LM21U   = APP_INSTALL + "/payload/c1-lm21u";         // the dtsdec for webOS 6 TVs with the LM21U chip
var PAYLOAD_C2_51   = APP_INSTALL + "/payload/c2-51";             // GStreamer 1.18 dtsdec51 and truehddec51 (C2/G2/CS)
var PAYLOAD_CX_THD  = APP_INSTALL + "/payload/cx-truehd";        // GStreamer 1.14.4 truehddec (CX, and C2/G2/CS)
var PAYLOAD_CX_DTS  = APP_INSTALL + "/payload/cx-dts";           // GStreamer 1.14.4 dtsdec (Realtek webOS 5 TVs)
var PAYLOAD_CX_EAC3 = APP_INSTALL + "/payload/cx-eac3";         // GStreamer 1.14.4 dtseac3parse (webOS 5)
// C2-only, deliberately NOT in payload/cx: that directory is shared with the
// cx-armv7-gst114 profile, and adding a TS demuxer there would change CX behaviour.
var PAYLOAD_C2_TS   = APP_INSTALL + "/payload/c2-ts";            // LG 1.14.4 TS demuxer (C2 only)
var PAYLOAD_TESTS   = APP_INSTALL + "/payload/testfiles";        // the test clips, once get-clip.js got them
// Kernel 4.4 (webOS 6) DTS-HD opt-in, EXPERIMENTAL: dtsdec built for GStreamer 1.16,
// earc_route-4.4.ko and its loader, libedidhdmi.so and init_4.4.sh. Staged only when the user opts in.
var PAYLOAD_44      = APP_INSTALL + "/payload/4.4";
// In $DTS_HOME: the scripts that use these begin with one of the DIRS blocks in cx-constants.js.
var HD44_DIR          = "$DTS_HOME/dts25/4.4";
var HD44_INIT_SCRIPT  = HD44_DIR + "/init_4.4.sh";
/* DTS-HD's Try anyway on LG libraries that are not the analysed builds (init_4.4.sh, TRY). */
var HD44_TRY_FLAG     = HD44_DIR + "/try-untested-libs";
var HD44_FILES        = "libgstdtsdec.so earc_route-4.4.ko earc_route-4.4-cx.ko libedidhdmi.so earc-route-load.sh init_4.4.sh";
/* The kernels init_4.4.sh runs on. A CX has its own module, earc_route-4.4-cx.ko, loaded only for Full-rate. */
var HD44_C1_KERNEL    = "4.4.84-229.kcl4tv.6";
var HD44_CX_KERNEL    = "4.4.84-219.jcl4tvmr.6";
/* uname -v of the kernel earc_route's HDMI hooks were tested on: firmware 03.53.45 of a C1 and a G1.
 * The module refuses other code, so a TV with another kernel is not offered the switch. */
var HD44_HDMI_BUILD   = "#1 SMP PREEMPT Sat Sep 13 08:10:48 UTC 2025";

var LOG = "/tmp/dtsenabler.log";

/* ---- Profile names (fixed allowlist) ---------------------------------- */
var PROFILE_W25 = "webos25-armel-gst124";
var PROFILE_CX  = "cx-armv7-gst114";
var PROFILE_C1  = "webos6-armel-gst116";
var PROFILE_C2  = "webos22-o22-gst118";
var PROFILE_B2  = "webos22-w22h-diagnostic";
var PROFILE_C3  = "webos23-w23o-diagnostic";
/* Any set whose own LG decoder still registers dts_audiodec needs NO mechanism from
 * this app. LG removed DTS for 2021-22, restored it for 2023 (C3/G3/M3), kept it for
 * 2024 (C4/G4/M4/T4), and dropped it again for 2025. Detecting that behaviorally
 * rather than by model list covers regional variants and future sets for free, and
 * cannot go stale the way an OTA-ID allowlist does. */
var PROFILE_NATIVE = "native-dts";
/* Decoder present but DISABLED -- shipped at rank 0 in gstcool.conf, plus nerfed
 * demuxers. This is the case upstream lgstreamer/dts_restore fixes, and it is what
 * a 2023 C3 owner actually hits: DTS is built in but unreachable, so the app IS
 * needed here. Kept distinct from PROFILE_NATIVE so neither gets the other's
 * message. */
var PROFILE_NATIVE_GATED = "native-dts-gated";
var PROFILE_B3  = "webos23-w23h-diagnostic";

/* =======================================================================
 * webOS 25 unified DTS + TrueHD/MLP mechanism constants
 * (mirror webos25/install.sh + the canonical webos25/init_dts25.sh)
 * ===================================================================== */
var W25_DEST        = "$W25_HOME/dts25";
var W25_INIT_SCRIPT = W25_DEST + "/init_dts25.sh";
/* DTS:X opt-in (issue #51): arccontroller preloads libearcdtsx.so through its own env
 * file, which sets the DTS:X bit on a receiver's DTS-HD SAD. Any profile, not only
 * webOS 25: it was verified on a C4 that keeps LG's own DTS decoder. */
var DTSX_LIB   = W25_DEST + "/libearcdtsx.so";
var ARC_ENV    = "/var/systemd/system/env/arccontroller.env";
var DTSX_STATE = "/run/dts25/earcdtsx";
/* While this exists, the same hook also sets the MAT bit on the receiver's TrueHD SAD,
 * so an Xbox on an HDMI input offers Dolby Atmos on Pass Through (issue #104). Spelled
 * as EARCDTSX_MAT_FLAG in restore/src/earcdtsx.h, which looks beside itself. */
var EARC_MAT_FLAG = W25_DEST + "/earc-mat";
/* State files the boot script owns. Spelled out here rather than reached for
 * through the shell variables W25_COMPAT_SH happens to define ($FP,
 * $CLI_MARKER): a builder that splices that block is doing so for its helper
 * FUNCTIONS, and depending on its variables would mean an unrelated rename over
 * there silently turns these two lines into no-ops. */
var W25_STOCK_FP    = W25_DEST + "/stock.fp";
var W25_CLI_MARKER  = W25_DEST + "/.cli-install";
var W25_HOOK        = "/var/lib/webosbrew/init.d/restore_dts25";
var W25_REG_TARGET  = "/mnt/flash/data/gst_1_0_registry.arm.bin";
/* TrueHD side: our gst-libav + ffmpeg libs, plus the two /etc config overrides
 * we generate by editing the TV's own live files and bind-mount over them. */
var W25_THD_DEST    = "$W25_HOME/truehd";
var W25_THD_LIBS    = W25_THD_DEST + "/libs";
var W25_CFG_LIVE    = "/etc/umediaserver/device_codec_capability_config.json";
var W25_CFG_OVR     = W25_THD_DEST + "/codec_capability.json";
var W25_GC_LIVE     = "/etc/gst/gstcool.conf";
var W25_GC_OVR      = W25_THD_DEST + "/gstcool.conf";
var W25_LGLIBAV     = "/usr/lib/gstreamer-1.0/libgstlibav.so";
/* Container-demuxer side: patched isomp4/mpegtsdemux (dts_support default TRUE)
 * so DTS works in mp4/ts/m2ts, not just MKV, and patched matroska so Dolby Vision
 * profile 7 MKVs play as DV. Staged then bind-mounted over LG's demuxers BEFORE
 * the registry regen (fully reversible). */
var W25_DMX_DEST    = "$W25_HOME/demux25";
var W25_ISO_LIVE    = "/usr/lib/gstreamer-1.0/libgstisomp4.so";
var W25_TSD_LIVE    = "/usr/lib/gstreamer-1.0/libgstmpegtsdemux.so";
var W25_MKV_LIVE    = "/usr/lib/gstreamer-1.0/libgstmatroska.so";
// The boot script writes this once our P7 parser is bound; without it P7 plays as HDR10.
var W25_P7_DV       = "/run/dts25/p7-dv";
// "<kind> <why profile 7 isn't in use>", the kinds are in init_dts25.sh.
var W25_P7_STATE    = "/run/dts25/p7-state";
// And this once the Full Dolby Vision plugin is in the registry.
var W25_FEL_LIVE    = "/run/dts25/fel";
var W25_HI10_LIVE   = "/run/dts25/hi10";
/* awk programs that generate the two overrides (same logic as install.sh;
 * written to the TV via base64 heredoc + run with `awk -f` to avoid any
 * shell quoting hazard). Author constants only -- nothing caller-supplied. */
var W25_CAP_AWK = [
  '/"name" : "DTSE"/ { indts=1 }',
  '{ print }',
  'indts && /^ *},/ {',
  '  print "    {";',
  '  print "      \\"name\\" : \\"TRUEHD\\",";',
  '  print "      \\"channels\\" : 8";',
  '  print "    },";',
  '  print "";',
  '  print "    {";',
  '  print "      \\"name\\" : \\"MLP\\",";',
  '  print "      \\"channels\\" : 8";',
  '  print "    },";',
  '  indts=0',
  '}'
].join("\n");
/* adecswitch is 320 in LG's playbin3 pipelines only: LG applies [rank], then
 * [sw_decoder], and only its playbin3 player applies [rank] again. See install.sh 3b. */
var W25_GC_AWK = [
  '{ print }',
  '/^\\[rank\\]/ { print "adecswitch=320" }',
  '/^\\[sw_decoder\\]/ { print "avdec_truehd=310"; print "avdec_mlp=310"; print "adecswitch=0" }'
].join("\n");

/* The service directory (package.json and report-server.js live there); this file is one level down. */
var SERVICE_DIR = require("path").join(__dirname, "..");

/* Reads LG's sound output once into $S, for example "external_arc passThrough". */
var READ_SOUND_OUTPUT = 'R=$(timeout 3 luna-send -n 1 -w 3000 luna://com.webos.settingsservice/getSystemSettings \'{"category":"sound","keys":["soundOutput","soundOutputDigital"]}\' </dev/null 2>/dev/null); O=$(echo "$R" | sed -n \'s/.*"soundOutput" *: *"\\([^"]*\\)".*/\\1/p\'); D=$(echo "$R" | sed -n \'s/.*"soundOutputDigital" *: *"\\([^"]*\\)".*/\\1/p\'); [ -n "$O" ] && [ -n "$D" ] && S="$O $D"';

module.exports = {
  PKG_ID: PKG_ID,
  HBC_EXEC: HBC_EXEC,
  HBC_REBOOT: HBC_REBOOT,
  GITHUB_HOSTS: GITHUB_HOSTS,
  APP_ID: APP_ID,
  APPBASE_PRELUDE: APPBASE_PRELUDE,
  HOME_PRELUDE: HOME_PRELUDE,
  OLD_HOME: OLD_HOME,
  NEW_HOME: NEW_HOME,
  PAYLOAD_W25: PAYLOAD_W25,
  PAYLOAD_W25_THD: PAYLOAD_W25_THD,
  PAYLOAD_W25_DMX: PAYLOAD_W25_DMX,
  PAYLOAD_W25_KMOD: PAYLOAD_W25_KMOD,
  W25_KMOD_DEST: W25_KMOD_DEST,
  PAYLOAD_CX: PAYLOAD_CX,
  PAYLOAD_C1: PAYLOAD_C1,
  PAYLOAD_LM21U: PAYLOAD_LM21U,
  PAYLOAD_C2_51: PAYLOAD_C2_51,
  READ_SOUND_OUTPUT: READ_SOUND_OUTPUT,
  PAYLOAD_CX_THD: PAYLOAD_CX_THD,
  PAYLOAD_CX_DTS: PAYLOAD_CX_DTS,
  PAYLOAD_CX_EAC3: PAYLOAD_CX_EAC3,
  PAYLOAD_C2_TS: PAYLOAD_C2_TS,
  PAYLOAD_TESTS: PAYLOAD_TESTS,
  PAYLOAD_44: PAYLOAD_44,
  HD44_DIR: HD44_DIR,
  HD44_INIT_SCRIPT: HD44_INIT_SCRIPT,
  HD44_TRY_FLAG: HD44_TRY_FLAG,
  HD44_FILES: HD44_FILES,
  HD44_C1_KERNEL: HD44_C1_KERNEL,
  HD44_CX_KERNEL: HD44_CX_KERNEL,
  HD44_HDMI_BUILD: HD44_HDMI_BUILD,
  LOG: LOG,
  PROFILE_W25: PROFILE_W25,
  PROFILE_CX: PROFILE_CX,
  PROFILE_C1: PROFILE_C1,
  PROFILE_C2: PROFILE_C2,
  PROFILE_B2: PROFILE_B2,
  PROFILE_C3: PROFILE_C3,
  PROFILE_NATIVE: PROFILE_NATIVE,
  PROFILE_NATIVE_GATED: PROFILE_NATIVE_GATED,
  PROFILE_B3: PROFILE_B3,
  W25_DEST: W25_DEST,
  W25_INIT_SCRIPT: W25_INIT_SCRIPT,
  DTSX_LIB: DTSX_LIB,
  ARC_ENV: ARC_ENV,
  DTSX_STATE: DTSX_STATE,
  EARC_MAT_FLAG: EARC_MAT_FLAG,
  W25_STOCK_FP: W25_STOCK_FP,
  W25_CLI_MARKER: W25_CLI_MARKER,
  W25_HOOK: W25_HOOK,
  W25_REG_TARGET: W25_REG_TARGET,
  W25_THD_DEST: W25_THD_DEST,
  W25_THD_LIBS: W25_THD_LIBS,
  W25_CFG_LIVE: W25_CFG_LIVE,
  W25_CFG_OVR: W25_CFG_OVR,
  W25_GC_LIVE: W25_GC_LIVE,
  W25_GC_OVR: W25_GC_OVR,
  W25_LGLIBAV: W25_LGLIBAV,
  W25_DMX_DEST: W25_DMX_DEST,
  W25_ISO_LIVE: W25_ISO_LIVE,
  W25_TSD_LIVE: W25_TSD_LIVE,
  W25_MKV_LIVE: W25_MKV_LIVE,
  W25_P7_DV: W25_P7_DV,
  W25_P7_STATE: W25_P7_STATE,
  W25_FEL_LIVE: W25_FEL_LIVE,
  W25_HI10_LIVE: W25_HI10_LIVE,
  W25_CAP_AWK: W25_CAP_AWK,
  W25_GC_AWK: W25_GC_AWK,
  SERVICE_DIR: SERVICE_DIR
};
