/* CX / C1 / C2 mechanism constants and the C2 verified-sets table. Split out of
 * service.js; the code is moved as it was. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var ARC_ENV = require("./constants").ARC_ENV;

/* =======================================================================
 * Where the files live. Everything is in the app's own folder, so removing the app removes it.
 * The names below hold shell variables, so every script starts with one of these blocks:
 *   CX_DIRS      the app's folder
 *   CX_DIRS_NOW  the same, or the folders under /var/lib/webosbrew while 2.113 or
 *                older still has its files there. Enable, Turn off and Remove clear those.
 * ===================================================================== */
var OLD_HOME = "/var/lib/webosbrew";
var OLD_CX   = OLD_HOME + "/dtsenabler/cx";
var CX_DIRS = [
  APPBASE_PRELUDE,
  'DTS_HOME="$APPBASE/installed"; CX_DIR="$DTS_HOME/cx"; HD44_LOG="$DTS_HOME/log/hd-4.4.log"'
].join("\n");
var CX_DIRS_NOW = [
  CX_DIRS,
  'OLD_LAYOUT=0; if [ -d ' + OLD_CX + ' ]; then OLD_LAYOUT=1',
  '  DTS_HOME=' + OLD_HOME + '; CX_DIR=' + OLD_CX + '; HD44_LOG=' + OLD_HOME + '/dtsenabler/hd-4.4.log; fi'
].join("\n");
/* The compiled decoders read their settings through this link, whatever folder holds them. */
var DTS_HOME_LINK = "/run/dts25/home";
function linkHomeLines(home, link) {
  link = link || DTS_HOME_LINK;
  return [
    'if [ "$(readlink "' + link + '" 2>/dev/null)" != "' + home + '" ]; then',
    '  mkdir -p "$(dirname "' + link + '")"; rm -f "' + link + '.new"; ln -s "' + home + '" "' + link + '.new"',
    '  # The C1\'s mv has no -T, and would move the new link into the folder the old one names.',
    '  mv -fT "' + link + '.new" "' + link + '" 2>/dev/null || { ln -sfn "' + home + '" "' + link + '"; rm -f "' + link + '.new"; }',
    'fi'
  ];
}

/* webOS 5 to 24: removing the app breaks nothing that runs (the binds keep their files), but
 * our boot hooks and the DTS:X env link stay, pointing nowhere. The scripts that make them
 * start this loop, one per boot, which takes those links away while the TV is still on. It
 * waits while an app is being installed, and removes only links into installed/ (home). */
function linksGuardLines(home, pidFile, hooks) {
  return [
    'LINKS_HOME="' + home + '"; LINKS_PID="' + pidFile + '"',
    'P=$(cat "$LINKS_PID" 2>/dev/null)',
    'if [ -z "$P" ] || ! kill -0 "$P" 2>/dev/null; then',
    '  (',
    '    trap "" HUP; n=0',
    '    while sleep 60; do',
    '      if [ -d "$LINKS_HOME" ]; then n=0; continue; fi',
    '      [ -d "${LINKS_HOME%/*/*}" ] || break   # the whole partition goes at shutdown',
    '      ! pidof ApplicationInstallerUtility opkg >/dev/null 2>&1 || continue',
    '      n=$((n + 1)); [ "$n" -ge 2 ] || continue',
    '      for l in ' + hooks.concat(ARC_ENV).join(" ") + '; do',
    '        case $(readlink "$l" 2>/dev/null) in "$LINKS_HOME"/*) [ -e "$l" ] || rm -f "$l" ;; esac',
    '      done',
    '      break',
    '    done',
    '  ) </dev/null >/dev/null 2>&1 &',
    '  mkdir -p "${LINKS_PID%/*}" && echo "$!" > "$LINKS_PID"',
    'fi'
  ];
}

/* =======================================================================
 * CX mechanism constants  (mirror repo-root install.sh / init_dts.sh)
 * ===================================================================== */
var CX_STATE       = "$CX_DIR";
var CX_GST         = CX_STATE + "/gst";
var CX_INIT_SCRIPT = CX_STATE + "/init_dts.sh";
var CX_ENV_CONF    = CX_STATE + "/env.conf";
var CX_HOOK        = "/var/lib/webosbrew/init.d/restore_dts";
var CX_GST_TARGET  = "/usr/lib/gstreamer-1.0";
var GSTCOOL        = "/etc/gst/gstcool.conf";
var GSTCOOL_TMP    = "/tmp/gstcool.conf";
// The demuxer/libav .so set we bind-mount over LG's nerfed originals.
// libgstmpegtsdemux.so is optional (not shipped in every release); the loop
// silently skips any that are absent.
var CX_GST_LIBS = [
  "libgstisomp4.so",
  "libgstisomp4_1_8.so",
  "libgstmatroska.so",
  "libgstlibav.so",
  "libgstmpegtsdemux.so"
];
// Fixed stereo downmix coefficients (upstream dts_restore defaults). Author
// constants only -- never caller-supplied.
var CX_DOWNMIX = { front: "1.25", center: "0.75", lfe: "0.75", rear: "0.75", rear2: "0.70" };
var CX_DCA_RANK = "290";
/* Try anyway on a TV that isn't on the tested list below, or DTS already on from a version that
 * did not ask. Stays after Turn off, goes with Remove. */
var CX_OPTED_IN    = "$DTS_HOME/dtsc1/opted-in";
/* The webOS 5 and 6 sets DTS has played on, by model, firmware and GStreamer. Every other one
 * gets the two-step Try anyway: GStreamer 1.14 and 1.16 are on LCD sets nobody has tried. Where
 * each comes from is in webos25/app/README.md. The A1's firmware number was never reported, so
 * that one goes by its webOS version. */
var CX_TESTED = [
  { model: /^OLED\d\dCX/, firmware: ["04.64.00"], gst: "1.14.4", label: "LG CX (firmware 04.64.00)" },
  { model: /^OLED\d\dBX/, firmware: ["04.64.00"], gst: "1.14.4", label: "LG BX (firmware 04.64.00)" },
  { model: /^\d\dNANO91/, firmware: ["04.63.25"], gst: "1.14.4", label: "LG NANO91 (firmware 04.63.25)" },
  { model: /^\d\dNANO79/, firmware: ["04.64.00"], gst: "1.14.4", label: "LG NANO79 (firmware 04.64.00)" },
  { model: /^\d\dUN73/, firmware: ["04.50.56"], gst: "1.14.4", label: "LG UN73 (firmware 04.50.56)" },
  { model: /^OLED\d\dC1/, firmware: ["03.53.45", "03.41.05", "03.40.87", "03.36.50"], gst: "1.16.2", label: "LG C1 (firmware 03.53.45, 03.41.05, 03.40.87 or 03.36.50)" },
  { model: /^OLED\d\dG1/, firmware: ["03.53.45"], gst: "1.16.2", label: "LG G1 (firmware 03.53.45)" },
  { model: /^OLED\d\dA1/, webos: ["6.5.3"], gst: "1.16.2", label: "LG A1 (webOS 6.5.3)" }
];
function cxTested(kv) {
  return CX_TESTED.filter(function (t) {
    return t.model.test(kv.PRODUCT_ID || "") && t.gst === kv.GST_VERSION &&
      (t.firmware ? t.firmware.indexOf(kv.WEBOS_MANUFACTURING_VERSION) >= 0 : t.webos.indexOf(kv.WEBOS_RELEASE) >= 0);
  })[0] || null;
}
/* C1/G1 (GStreamer 1.16) only: a dtsdec built for 1.16, staged beside the CX
 * payload. It is compiled at rank 256, so gstcool.conf puts it above avdec_dca.
 * The passthrough opt-in and the sound-output watcher's paths are compiled in. */
var C1_GST          = CX_STATE + "/gst116";
var C1_DTSDEC_RANK  = "300";
/* A Realtek webOS 5 TV (sound card Mars, #129) gets a 1.14 dtsdec in that folder while its passthrough
 * switch is on, with this marker: LG's gains change the bitstream there, so the boot script's watcher
 * holds them at 0 dB while DTS goes out. */
var C1_GAINS        = C1_GST + "/gains";
/* C1/G1 only, an experimental opt-in: webOS 6 has no TrueHD decoder, so truehddec
 * decodes TrueHD and MLP to stereo. Staged only while the marker is there. A directory
 * of its own: init_4.4.sh adds it to its registry scan, which leaves gst116's dtsdec out. */
var C1_THD          = CX_STATE + "/truehd116";
var C1_THD_RANK     = "300";
var C1_THD_FLAG     = "$DTS_HOME/dtsc1/truehd";
/* webOS 5 only, an experimental opt-in: dtseac3parse turns DTS into Dolby Digital Plus 5.1
 * ahead of LG's Dolby decoder. Staged only while the marker is there. init_4.4.sh doesn't
 * scan its directory, so DTS-HD to the receiver takes its place. */
var CX_EAC3         = CX_STATE + "/eac3";
var CX_EAC3_FLAG    = "$DTS_HOME/dtsc1/eac3";
var C1_PT_FLAG      = "$DTS_HOME/dtsc1/passthrough";
/* webOS 6 TVs with the LM21U chip (a B1, #130, and a QNED91): DTS packed as PCM is noise at the receiver
 * there. They get a dtsdec of their own, which hands LG's sink DTS frames, or with the second marker
 * Dolby Digital 5.1 made from them. LM21U_SH is true on such a TV. */
var LM21U_SH        = 'nyx-cmd DeviceInfo query hardware_id 2>/dev/null | grep -q _W21U_';
var C1_PT_DD_FLAG   = "$DTS_HOME/dtsc1/passthrough-dd";
/* The sound-output watcher's loop: while $PT_FLAG is there, LG's sound output and Digital Sound Output go
 * to $PT_RUN/sound-output, after the watcher's own pid in $MY. The C1's boot script and a UR73's run it. */
var PT_WATCH_LOOP = [
    '    while [ -f "$PT_FLAG" ]; do',
    '      out= digital=',
    '      luna-send -i luna://com.webos.settingsservice/getSystemSettings \\',
    '        \'{"category":"sound","keys":["soundOutput","soundOutputDigital"],"subscribe":true}\' \\',
    '        </dev/null | while read -r line; do',
    '          v=$(echo "$line" | sed -n \'s/.*"soundOutput" *: *"\\([^"]*\\)".*/\\1/p\'); [ -n "$v" ] && out=$v',
    '          v=$(echo "$line" | sed -n \'s/.*"soundOutputDigital" *: *"\\([^"]*\\)".*/\\1/p\'); [ -n "$v" ] && digital=$v',
    '          [ -n "$out" ] && [ -n "$digital" ] || continue',
    '          echo "$MY $out $digital" > "$PT_RUN/sound-output.tmp" && mv -f "$PT_RUN/sound-output.tmp" "$PT_RUN/sound-output"',
    '        done',
    '      rm -f "$PT_RUN/sound-output"   # subscription ended: decode until it is back',
    '      sleep 5',
    '    done'
];

var C1_PT_RUN       = "/run/dtsc1";
/* Dolby Vision Profile 7 on a C1, G1, CX or GX: thin GstBin wrapper around stock h265parse, which
 * converts the metadata itself, so LG's librpu_m.so can be any build. Registered at GST_RANK_NONE;
 * ranked in gstcool.conf above h265parse (128), and /run/dts25/p7-dv created only after the
 * registry check passes. In its own dir so init_4.4.sh can scan it without gst116.
 * On a C1 it is always staged. On a CX only with the switch on: it also takes the C1's MKV reader
 * (the same LG source, GStreamer 1.14.4) in place of the CX one, and no CX has run that yet. */
var C1_DOVIP7       = CX_STATE + "/dovip7";
var C1_LITE_MODEL   = "/sys/module/fwload_vdec/parameters/vdec_lite_model";
var C1_DOVIP7_RANK  = "130";
// A shell case pattern: webOS 6.4.0, then 6.5.3 (03.53.45, #107). Any webOS 6 TV with one of these
// has the wrapper since before it converted by itself, whatever its chip, and keeps it.
var C1_RPU_LIB      = "/usr/lib/librpu_m.so";
var C1_RPU_SHA256   = "2c1217c42728590168f3a29a3e9f95ed382d482423827552f1b6401bb8a738b3|" +
                      "cab0dde09816ce2f7d77b8a141b843460d63aa6ea29b3c6682f8d948fc4280e2";
/* The switch "Dolby Vision for profile 7 films" of a CX or GX, and of a webOS 6 TV with the LM21U chip. The same
 * name as on webOS 25, in this folder. */
var P7_OWN_FLAG     = "$DTS_HOME/dtsc1/p7-own";
var C1_VDEC         = "/lib/firmware/vdec.bin";
/* True with the video decoder of these four, LG's chip o20. Others run webOS 5 and 6 too: LM21U
 * has a way of its own (below), and nobody has looked at Dolby Vision on the Realtek ones. The name is in the firmware's header. */
var O20_SH          = '[ "$(dd if="' + C1_VDEC + '" bs=1 skip=12 count=3 2>/dev/null)" = o20 ]';
/* Profile 7 on webOS 6 TVs with the LM21U chip, two experimental opt-ins. They have no librpu_m.so, and LG's
 * video driver gives the chip the whole stream. Their own dovip7parse (the payload of the dtsdec above) reads a
 * word from LM21U_P7_WORD at the start of each film: "base" (P7_OWN_FLAG) for one layer, "full"
 * (C1_FEL_FLAG) for both. LM21U_FEL_DRIVER_SH: LG's driver has the calls that pair the two layers. */
var LM21U_P7_WORD   = "/run/dts25/p7-own-rpu";
var LM21U_FEL_DRIVER_SH = '{ grep -q " MDrv_HVD_GetDvFelStreamInfo" /proc/kallsyms && grep -q " mbrg_DMS_SetFELMode" /proc/kallsyms; } 2>/dev/null';
/* C1/G1 and CX/GX Full Dolby Vision (FEL), an experimental opt-in: a webOS 5 and 6 build of webOS 25's
 * dovifelparse. Staged only while the marker is there, in a directory of its own that both
 * boot scripts add to their scans. It needs what the P7 wrapper needs, and a video decoder
 * firmware it was checked with: how that one hands out its picture buffers decides whether a
 * film plays or stands still. Real C1s played with that of 03.53.45. The code of the others ran in a
 * simulator with the same films (webos25/restore/src/test/dovifel/README.md). */
var C1_FEL          = CX_STATE + "/fel";
var C1_FEL_FLAG     = "$DTS_HOME/dtsc1/dv-fel";
var FEL_VDECS       = [
  "712d657d77428c65b8f1a73f1fa38a1092c588e07adf4c60d78ccf51c7ebe7bd",   // C1 03.15.95
  "253fc09e6300b576dd63e81cab91bdbf817824f8b0ce4f53cfa4b2fdc8cd8d6b",   // C1 03.21.20
  "96eab299ad427fd976ed471c6d465b11647e997f6f7014218e5d425c696a2db6",   // C1 03.36.50 (#178)
  "a1742bc38e964175442fbc396200a6e43f39c0f67b923156a245ca684e5bcb69",   // C1 03.40.87
  "25564df13b361250283c123934c08dcc1f300c9d2774b73d8bd0b6e5e246cc3b",   // C1 03.51.15, 03.53.31 and 03.53.45
  "9e8b4677d5a8acd1b53638b30ff63b595fa1aff49e9a3d42dc57e4981f30ca55",   // CX 03.21.22
  "162c661e7d267f678cb637fc1dbec22d678d59c6658db72aedefa127ad06acb2",   // CX 04.30.61
  "d97182028424e84489184747a1f2ab120d246f2ed9d3fd8c3a0b44977d828447",   // CX 04.40.76
  "3631590200e41173c336c1e25fa1ffa1a6d0f50fe5e8c68bfa3ed7c398ede6e2",   // CX 04.50.56
  "dc79ac91cb7f95874d51ae5cdf1f29a285bedf17749aa45a8aece6536957ece8"    // CX 04.63.25 and 04.64.00 (#86)
];
var C1_VDEC_SHA256  = FEL_VDECS.join("|");      // a shell case pattern
/* C1/G1 and CX faster HTTPS films, an experimental opt-in: LG's player decrypts https:// with a libnettle
 * that does AES in software. Staged only while the marker is there. The boot script copies both
 * files to C1_HTTPS_RUN and scans that before LG's plugins, so the player loads our libgstsoup.so,
 * which loads the faster libnettle and then LG's own plugin. In /run, because a registry that
 * names a deleted plugin would leave every app without http until a restart. */
var C1_HTTPS        = CX_STATE + "/https";
var C1_HTTPS_FLAG   = "$DTS_HOME/dtsc1/https";
var C1_HTTPS_RUN    = "/run/dts25/https";
var C1_HTTPS_LIVE   = "/run/dts25/https-on";
var C1_NETTLE       = "/usr/lib/libnettle.so.4";
var C1_NETTLE_SHA256 = "66ca0f290efb265c22765543506703722fe08115fcb02f882b592969793f2943";   // C1 03.53.45
// CX 04.64.00. The same code as the C1's, only the build id differs, so both get the same files.
var CX_NETTLE_SHA256 = "5dcf098dae2d26adfe8c5d351863904039e70f1e5ddf9b993104607369639e60";
var C2_STATE       = "$APPBASE/installed/c2";
// Where 2.113 and older kept it. c2-shell.js uses it until the next Enable moves it.
var C2_OLD_STATE   = OLD_HOME + "/dtsenabler/c2";
var C2_GST         = C2_STATE + "/gst";
var C2_OWNER       = C2_STATE + "/owner";
var C2_BASELINE    = C2_STATE + "/baseline";
var C2_RECOVERY    = C2_STATE + "/recovery";
var C2_INIT_SCRIPT = C2_STATE + "/init_dts_c2.sh";
var C2_ENV_CONF    = C2_STATE + "/env.conf";
var C2_HOOK_SOURCE = C2_STATE + "/hook.sh";
var C2_GSTCOOL_SRC = C2_STATE + "/gstcool.conf";
var C2_REGISTRY_SRC = C2_STATE + "/registry.arm.bin";
/* Our own decoders on a C2, G2 or CS: the markers of the switches that turn them on (Decode
 * TrueHD, and 5.1 when the TV decodes), and a folder that holds only them, because the registry
 * scan reads that folder whole. */
var C2_DEC         = C2_STATE + "/decoders";
var C2_THD_FLAG    = C2_STATE + "/truehd.on";
var C2_MC_FLAG     = C2_STATE + "/multich.on";
var C2_DTS_FLAG    = C2_STATE + "/dts-send.on";   // Send DTS to the receiver
var C2_RUN         = "/run/dtsc2";   // where the 5.1 decoders write 51.log, and the DTS watcher's pid and log
var C2_HOOK        = "/var/lib/webosbrew/init.d/restore_dts_c2";
var MKV_HOOK       = "/var/lib/webosbrew/init.d/restore_dts_mkv";
var WIFI_HOOK      = "/var/lib/webosbrew/init.d/restore_dts_wifi";
/* Accepted C2/G2 stock artifact SETS. Each entry is one exact firmware -- the gate
 * stays exact-match; this is a list of known sets, NOT a loosened check.
 *
 * Set 1: the originally analyzed global 04.40.93 / webOS 7.4.0 image.
 * Set 2: 23.25.55 / webOS 9.2.2 (GStreamer 1.18.5), extracted from
 *   23.25.55.01-HE_DTV_W22O_AFABATPU after an OLED55CS6LA owner reported the app
 *   refusing their TV. Both "23.25.55" and "23.25.55.01" are accepted as the
 *   reported version string (as for 04.40.93) because the OTA image name carries
 *   the sub-revision and DeviceInfo may report either; the exact hash triple below
 *   is the real gate, so accepting both spellings widens nothing. DTS plays on that
 *   CS from MP4, TS and M2TS (issue #1). No C2 or G2 owner has reported on sets 1 and 2.
 *   The 23.25.55 set is also what a 75UR91006LA (HE_DTV_W23M_AFADATAA, issue #78) reports;
 *   that board is admitted through the identity gate, still unverified.
 * Set 3 (native): 13.30.56 / webOS 8.3.0 (GStreamer 1.18.5) on an OLED55CS9LA
 *   (issue #37). An OLED77CSPSA on 13.30.50 reported the same three hashes (#61), and so did
 *   an OLED48C24LA on 13.30.85 (#139), where DTS plays. Its libgstlibav and libgstmatroska are LG's webOS 23 C3 build, which
 *   registers LG's own dts_audiodec but never hands it DTS. The owner got DTS playing
 *   by binding only the demuxers, so this set takes DESIGN-C3-PROFILE.md's mechanism:
 *   no libgstlibav, no gstcool.conf, no rank change. Which set matched is the only
 *   record of that; no baseline key is added.
 * Set 4 (own): 13.40.90 / webOS 8.4.0 on a 65UR73006LA (issue #166), chip LM21A. That chip
 *   plays 32-bit PCM as stereo only, and the legacy libgstlibav hands LG's sink six channels of
 *   it, which comes out garbled. So LG's libgstlibav and gstcool.conf stay, and the LM21U dtsdec
 *   decodes DTS to 16-bit stereo. Tried with LG's own files in an emulator, no TV has run it.
 *
 * Adding a set does NOT promote the profile to verified. It only makes the exact
 * gate recognise one more firmware as opt-in-eligible. */
var C2_EXPECTED_SETS = [
  { libav: "6957fb676c11b3d6937b9c20cb8fb499167c233519b1881d03631c85fdedd2da",
    iso:   "163007136c14e5373f8b47c6bef530a6730b61d68a28213bf01feccb6d5dbff7",
    mkv:   "83d2cd366abf264469406f4e5bc94d0f2544335c13ab9238ad7d6b9134ef4a18",
    label: "global C2/G2 04.40.93 (webOS 7.4.0, GStreamer 1.18.2)" },
  { libav: "499d56a598bd800a4116c93c179074015c46191fecbf58c39dc831cce172ad5c",
    iso:   "f84fd5b7af3e84aae28262ab57b606b8a8d1bfb42287ff7d62c79a61496bbbc3",
    mkv:   "07cfe1ee022bc2b1521b0f57139d896724394dd6d19d2e2ef1a85173f51c19fc",
    label: "global C2/G2 23.25.55 (webOS 9.2.2, GStreamer 1.18.5)" },
  { libav: "99156a09fec83e869533f3e1359732fed8f83b4f70dcca44871fd5facadea2df",
    iso:   "ddd4ee8af9181f74dc93c2bc5de9c053fd114bcf387f742ae153f56024ac023d",
    mkv:   "d07223a1cf35739690df9cc35f1a3303e3251b303085550816fbe67e8e879f6c",
    label: "CS9 13.30.56 (webOS 8.3.0, GStreamer 1.18.5, LG dts_audiodec)", native: true },
  { libav: "789666f6a00d809151bd9657876c61f8b78dffc9e5e338e2aee527fc9e2b8941",
    iso:   "9f4e3fda483645ec5484ba37f3bf775961d233066b2f434fb0e61ddead20eb95",
    mkv:   "14b8a32b96c82df9a64b805ce6887f278772e8a3ee39129be789b072093f2e53",
    label: "UR73 13.40.90 (webOS 8.4.0, GStreamer 1.18.5, chip LM21A)", own: true }
];
var C2_NATIVE_SETS = C2_EXPECTED_SETS.filter(function (t) { return t.native; });
/* The hardware ID that goes with the own sets, and only with those: the other sets put the legacy
 * decoder on a TV, which is wrong for this chip. */
var C2_OWN_SETS = C2_EXPECTED_SETS.filter(function (t) { return t.own; });
var C2_OWN_HW = "HE_DTV_W23A_AFADATAA";
/* Does this measured triple match ONE accepted set exactly? Returns the set (so the
 * label is available) or null. Deliberately all-three-from-one-set: comparing each
 * hash against "any set" independently would let a chimera of two firmwares pass. */
function c2MatchSet(libav, iso, mkv, hw) {
  for (var i = 0; i < C2_EXPECTED_SETS.length; i++) {
    var t = C2_EXPECTED_SETS[i];
    if (!t.own === (hw === C2_OWN_HW)) continue;
    if (libav === t.libav && iso === t.iso && mkv === t.mkv) return t;
  }
  return null;
}
/* A native or own install leaves the stock libgstlibav in place, so its baseline libav hash
 * alone names the mode once installed. */
function c2KeepsLibav(libav) {
  return C2_NATIVE_SETS.concat(C2_OWN_SETS).some(function (t) { return libav === t.libav; });
}

module.exports = {
  OLD_HOME: OLD_HOME,
  OLD_CX: OLD_CX,
  CX_DIRS: CX_DIRS,
  CX_DIRS_NOW: CX_DIRS_NOW,
  DTS_HOME_LINK: DTS_HOME_LINK,
  linkHomeLines: linkHomeLines,
  linksGuardLines: linksGuardLines,
  CX_OPTED_IN: CX_OPTED_IN,
  cxTested: cxTested,
  C2_OLD_STATE: C2_OLD_STATE,
  CX_STATE: CX_STATE,
  CX_GST: CX_GST,
  CX_INIT_SCRIPT: CX_INIT_SCRIPT,
  CX_ENV_CONF: CX_ENV_CONF,
  CX_HOOK: CX_HOOK,
  CX_GST_TARGET: CX_GST_TARGET,
  GSTCOOL: GSTCOOL,
  GSTCOOL_TMP: GSTCOOL_TMP,
  CX_GST_LIBS: CX_GST_LIBS,
  CX_DOWNMIX: CX_DOWNMIX,
  CX_DCA_RANK: CX_DCA_RANK,
  C1_GST: C1_GST,
  C1_GAINS: C1_GAINS,
  C1_DTSDEC_RANK: C1_DTSDEC_RANK,
  C1_THD: C1_THD,
  C1_THD_RANK: C1_THD_RANK,
  C1_THD_FLAG: C1_THD_FLAG,
  CX_EAC3: CX_EAC3,
  CX_EAC3_FLAG: CX_EAC3_FLAG,
  C1_PT_FLAG: C1_PT_FLAG,
  C1_PT_DD_FLAG: C1_PT_DD_FLAG,
  LM21U_SH: LM21U_SH,
  LM21U_P7_WORD: LM21U_P7_WORD,
  LM21U_FEL_DRIVER_SH: LM21U_FEL_DRIVER_SH,
  PT_WATCH_LOOP: PT_WATCH_LOOP,
  C1_PT_RUN: C1_PT_RUN,
  C1_DOVIP7: C1_DOVIP7,
  C1_DOVIP7_RANK: C1_DOVIP7_RANK,
  C1_LITE_MODEL: C1_LITE_MODEL,
  C1_RPU_LIB: C1_RPU_LIB,
  C1_RPU_SHA256: C1_RPU_SHA256,
  P7_OWN_FLAG: P7_OWN_FLAG,
  O20_SH: O20_SH,
  C1_FEL: C1_FEL,
  C1_FEL_FLAG: C1_FEL_FLAG,
  C1_VDEC: C1_VDEC,
  C1_VDEC_SHA256: C1_VDEC_SHA256,
  C1_HTTPS: C1_HTTPS,
  C1_HTTPS_FLAG: C1_HTTPS_FLAG,
  C1_HTTPS_RUN: C1_HTTPS_RUN,
  C1_HTTPS_LIVE: C1_HTTPS_LIVE,
  C1_NETTLE: C1_NETTLE,
  C1_NETTLE_SHA256: C1_NETTLE_SHA256,
  CX_NETTLE_SHA256: CX_NETTLE_SHA256,
  C2_STATE: C2_STATE,
  C2_GST: C2_GST,
  C2_OWNER: C2_OWNER,
  C2_BASELINE: C2_BASELINE,
  C2_RECOVERY: C2_RECOVERY,
  C2_INIT_SCRIPT: C2_INIT_SCRIPT,
  C2_ENV_CONF: C2_ENV_CONF,
  C2_HOOK_SOURCE: C2_HOOK_SOURCE,
  C2_GSTCOOL_SRC: C2_GSTCOOL_SRC,
  C2_REGISTRY_SRC: C2_REGISTRY_SRC,
  C2_DEC: C2_DEC,
  C2_THD_FLAG: C2_THD_FLAG,
  C2_MC_FLAG: C2_MC_FLAG,
  C2_DTS_FLAG: C2_DTS_FLAG,
  C2_RUN: C2_RUN,
  C2_HOOK: C2_HOOK,
  MKV_HOOK: MKV_HOOK,
  WIFI_HOOK: WIFI_HOOK,
  C2_EXPECTED_SETS: C2_EXPECTED_SETS,
  C2_NATIVE_SETS: C2_NATIVE_SETS,
  C2_OWN_SETS: C2_OWN_SETS,
  C2_OWN_HW: C2_OWN_HW,
  c2MatchSet: c2MatchSet,
  c2KeepsLibav: c2KeepsLibav
};
