/* webOS 25 opt-in shell builders: App-DTS (edidType), passthrough, multichannel and
 * receiver switches, and their state flags. Split out of service.js; the code is moved
 * as it was. */
"use strict";

var W25_COMPAT_SH = require("./boot-script").W25_COMPAT_SH;
var w25InitScriptBody = require("./boot-script").w25InitScriptBody;
var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var PAYLOAD_W25 = require("./constants").PAYLOAD_W25;
var PAYLOAD_W25_DMX = require("./constants").PAYLOAD_W25_DMX;
var W25_DEST = require("./constants").W25_DEST;
var W25_DMX_DEST = require("./constants").W25_DMX_DEST;
var W25_FEL_LIVE = require("./constants").W25_FEL_LIVE;
var W25_HI10_LIVE = require("./constants").W25_HI10_LIVE;
var W25_HOOK = require("./constants").W25_HOOK;
var W25_INIT_SCRIPT = require("./constants").W25_INIT_SCRIPT;
var W25_KMOD_DEST = require("./constants").W25_KMOD_DEST;
var W25_MKV_LIVE = require("./constants").W25_MKV_LIVE;
var W25_P7_DV = require("./constants").W25_P7_DV;
var W25_P7_STATE = require("./constants").W25_P7_STATE;

/* setMakeupGain: write BOTH gain.conf files (DTS + TrueHD/MLP) via rootExec --
 * now the full per-codec config: the bare-float gain line PLUS the DRC
 * preset (drc/drc_boost/drc_cut) and center-boost, per the EPIC config
 * contract. Only meaningful on the webOS 25 profile (the only profile with
 * a make-up-gain-aware decoder); refuse cleanly elsewhere. Clamps gain and
 * center to their contract ranges and validates the preset against the
 * fixed enum before ANY of it touches rootExec -- so only our own
 * server-clamped numbers and one of the fixed PRESET_MAP mode strings ever
 * reach the shell. presetDts/presetThd/centerDts/centerThd default to
 * "off"/0 when omitted (older callers sending only {dts,truehd} still
 * work); when present they must be valid or the whole call is rejected,
 * same as the existing gain check. No registry re-init needed -- applies
 * on the next playback. */
/* =======================================================================
 * App-DTS opt-in (tv.model.edidType)
 * ---------------------------------------------------------------------
 * Apps that gate on the TV's declared capability -- Stremio and Kodi both
 * read `tv.model.edidType` -- hide DTS tracks outright when it does not
 * mention dts. This flips it to "TrueHD+dts" (or "ac3+dts") so those tracks are offered.
 *
 * Deliberately NOT part of Enable. edidType also feeds the EDID SADs the TV
 * advertises over eARC (arccontroller) and gates HDMI-input DTS (extinput),
 * so it changes what a connected AVR is told about this TV. That is a
 * broader claim than "decode DTS in our own pipeline" and gets its own
 * consent. The boot script sets the value live as root (W25_APPDTS=on|off,
 * see "App DTS opt-in" there) and configd keeps it over a restart. The marker
 * makes the boot hook check it each time.
 * ===================================================================== */
var W25_APPDTS_FLAG = W25_DEST + "/appdts.enabled";

/* Its HDMI EDID hook, which an app update ships before the next Enable. Through a
 * rename: eim may have the old one mapped, and `cp -f` over it crashed eim on a C5. */
var W25_EDID_HOOK_INSTALL = '[ -f "' + PAYLOAD_W25 + '/libedidaudio.so" ] && { cp -f "' + PAYLOAD_W25 + '/libedidaudio.so" "' + W25_DEST + '/libedidaudio.so.new" && mv -f "' + W25_DEST + '/libedidaudio.so.new" "' + W25_DEST + '/libedidaudio.so" || rm -f "' + W25_DEST + '/libedidaudio.so.new"; }';

function w25AppDtsSteps(on) {
  var lines = ["set -u", APPBASE_PRELUDE, 'FLAG=' + W25_APPDTS_FLAG, 'mkdir -p "$(dirname "$FLAG")" 2>/dev/null'];
  lines.push(on ? ': > "$FLAG"' : 'rm -f "$FLAG"');
  // The mode lives in the boot script, so install the CURRENT one first: a TV
  // enabled by an older app still runs that app's script, which would not know
  // the mode and would run its whole apply instead.
  lines.push(w25InitInstall());
  if (on) lines.push(W25_EDID_HOOK_INSTALL);
  lines.push('W25_APPDTS=' + (on ? "on" : "off") + ' sh "' + W25_INIT_SCRIPT + '"');
  lines.push('echo "APPDTS_LAST=$(head -n1 ' + W25_DEST + '/appdts.last 2>/dev/null)"');
  lines.push('echo OK');
  lines.push("exit 0");
  return lines.join("\n");
}

/* Passthrough opt-in. The boot watcher tracks receiver selection; HD also
 * requires a verified LG sink and eARC controls. Speakers use software decode. */
var W25_PT_FLAG = W25_DEST + "/passthrough";
var W25_PT_RUN = "/run/dts25";
var W25_HD_FLAG = W25_DEST + "/passthrough-hd";
/* DTS-HD's Try anyway on an LG sink build that is not on the tested list: the boot script
 * writes sink-ok for it (init_dts25.sh, w25_pt_start). DTS-HD off and Remove drop it. */
var W25_SINK_TRY_FLAG = W25_DEST + "/try-untested-sink";
/* Plain DTS on webOS 26 is loud noise at the receiver, so dtsdec decodes it there unless this
 * exists. Only the DTS tile's second press writes it, any other choice and Remove drop it. */
var W25_PLAIN_TRY_FLAG = W25_DEST + "/try-plain-dts";
/* Basic DTS from HDMI devices for a receiver on optical or normal ARC (init_dts25.sh,
 * w25_hdmi_dts_sync). It needs passthrough on, and earc_route like DTS-HD. */
var W25_HDMI_DTS_FLAG = W25_DEST + "/hdmi-dts";
/* dtsdec sends no DTS-HD while this and W25_HD_FLAG exist, only plain DTS on webOS 25 or none;
 * TrueHD still goes out. The boot watcher writes it when the eARC receiver lists no DTS-HD, and
 * the second one when it lists no DTS at all (init_dts25.sh, w25_rx_follow). */
var W25_DECODE_DTS_FLAG = W25_DEST + "/decode-dts";
var W25_RX_NO_DTS_FLAG = W25_DEST + "/rx-no-dts";
/* "My receiver plays DTS-HD anyway" (issue #71): while this exists the watcher never writes
 * decode-dts and removes it (init_dts25.sh, w25_rx_apply). */
var W25_RX_PLAYS_DTSHD_FLAG = W25_DEST + "/rx-plays-dtshd";
/* adecswitch sends decoded 5.1/7.1 to an ARC/eARC receiver as multichannel PCM while this exists. */
var W25_MULTICH_FLAG = W25_DEST + "/multich";
/* The Dolby Vision parser rewrites every L5 active area to the full frame, and also takes
 * profile 8, for streams that start while this exists (dovi-rpu-normalize.h). */
var W25_DV_L5_FULL_FLAG = W25_DEST + "/dv-l5-full";
/* Our MKV reader leaves the Dolby Vision caps fields off profile 7 and 8.1 tracks that
 * start while this exists, so LG plays their HDR10 base layer (build-demux.sh, issue #104). */
var W25_DV_HDR10_FLAG = W25_DEST + "/dv-hdr10";

/* Full Dolby Vision. The marker says "on" or "off"; the boot script reads it (w25_fel_wanted). */
var W25_DV_FEL_FLAG = W25_DEST + "/dv-fel";

/* Profile 7 on a TV without the RPU library of LG that we know. The file holds "on" or "off". */
var W25_P7_OWN_FLAG = W25_DEST + "/p7-own";

/* The boot script's own answer to "is it wanted", so the app never decides the default. */
function w25FelWantedSh() {
  var from = W25_COMPAT_SH.indexOf("w25_fel_wanted() {");
  return W25_COMPAT_SH.filter(function (l) { return /^FEL_(FLAG|DEFAULT)=/.test(l); })
    .concat(W25_COMPAT_SH.slice(from, W25_COMPAT_SH.indexOf("}", from) + 1)).join("\n");
}

/* 10-bit H.264 films on the processor. The marker says "on" or "off", as above. */
var W25_HI10_FLAG = W25_DEST + "/hi10";

/* HI10_FITS=1 where the plugin registers its decoder, asked as the boot script asks it. */
function w25Hi10FitsSh() {
  var from = W25_COMPAT_SH.indexOf("w25_hi10_fits() {");
  return W25_COMPAT_SH.slice(from, W25_COMPAT_SH.indexOf("}", from) + 1).concat([
    'F="' + PAYLOAD_W25_DMX + '/libgsthi10dec.so"; [ -s "$F" ] || F="' + W25_DMX_DEST + '/libgsthi10dec.so"',
    'echo "HI10_PAYLOAD=$([ -s "$F" ] && echo 1 || echo 0)"',
    'echo "HI10_FITS=$({ [ -e ' + W25_HI10_LIVE + ' ] || w25_hi10_fits "$F"; } && echo 1 || echo 0)"'
  ]).join("\n");
}

/* truehdmat hands TrueHD to LG's sink on the native ES route, for streams that start while
 * this exists (gstdtsdec.c). DTS keeps its route. */
var W25_TRUEHD_NATIVE_FLAG = W25_DEST + "/truehd-native-es";

/* adecswitch gives TrueHD to LG's own Dolby decoder on the TV speakers, for streams that start
 * while this exists (gstadecswitch.c). The watcher tells it which output is in use. */
var W25_THD_ATMOS_FLAG = W25_DEST + "/truehd-atmos";
/* The build ids of LG's decoder element that adecswitch knows, the same list as its lg_decoders. */
var W25_THD_ATMOS_DECODERS = [
  "643a536fb3a24892c4e0cad547492831c3ae243e",
  "dc3c58c746aec9887c87cf74ae71641c53172884",
  "427c751d40eb69b641741eefa7eed51689245e97",
  "2193f2863f61a63adc3a12f35b1ab97cde1b9546",
  "20e4527784998a18b8e23385654600188bafa666",
  "e227dd20e371bba26d5997cd68a7ccd0c6a0ecd5"
];
function w25ThdAtmosKnownSh() {
  return 'od -An -v -tx1 -N 1024 /usr/lib/gstreamer-1.0/libgstlgaudiodec.so 2>/dev/null | tr -d " \\n" | grep -qE "040000001400000003000000474e5500(' + W25_THD_ATMOS_DECODERS.join("|") + ')"';
}

/* What the boot script's w25_pt_wanted says: who needs the sound-output watcher. */
var W25_PT_WANTED = "[ -f " + W25_PT_FLAG + " ] || [ -f " + W25_MULTICH_FLAG + " ] || [ -f " + W25_THD_ATMOS_FLAG + " ]";
var W25_PT_STOP_UNWANTED = W25_PT_WANTED + ' || W25_PT=stop sh "' + W25_INIT_SCRIPT + '" </dev/null || exit 1';

/* The newest route log lines, for testers without SSH to photograph. */
function w25RouteLogSteps() {
  return 'tail -n 80 ' + W25_PT_RUN + '/lgroute.log 2>/dev/null; exit 0';
}

/* The check runs in the background: once LG's sound driver hangs, nothing can stop a program that
 * asks it something, not even timeout, and the whole status would wait with it. */
function w25HdReadinessSteps() {
  return [
    'HD_REASON=ready',
    'if [ ! -e ' + W25_PT_RUN + '/sink-ok ]; then HD_REASON=untested-sink',
    'elif [ ! -x ' + W25_DEST + '/lgroute-control ]; then HD_REASON=missing-helper',
    'else',
    '  CK=' + W25_PT_RUN + '/hd-check.$$; rm -f "$CK"',
    '  ( timeout 5 ' + W25_DEST + '/lgroute-control --check; echo $? > "$CK" ) </dev/null >/dev/null 2>&1 &',
    '  n=0; while [ ! -s "$CK" ] && [ $n -lt 60 ]; do sleep 0.1 2>/dev/null || sleep 1; n=$((n + 1)); done',
    '  CKRC=$(cat "$CK" 2>/dev/null); rm -f "$CK"',
    '  if [ -z "$CKRC" ] && grep -qs "(lgroute-control) D" /proc/[0-9]*/stat; then HD_REASON=sound-stuck',
    '  elif [ "$CKRC" != 0 ]; then HD_REASON=earc-unavailable',
    '  elif [ ! -d /sys/module/earc_route ]; then HD_REASON=no-module; fi',
    'fi',
    'echo "HD_REASON=$HD_REASON"',
    'echo "HD_READY=$([ "$HD_REASON" = ready ] && echo 1 || echo 0)"'
  ].join("\n");
}

function w25HdReason(reason, output) {
  if (reason === "sound-stuck") return "The TV's sound has stopped responding. Unplug the TV for a minute.";
  // Optical can never carry HD, so say that before any eARC readiness detail.
  if (/^external_optical /.test(output || "")) return "DTS-HD needs eARC. Optical carries only the DTS core.";
  if (reason === "untested-sink") return "This TV's LG audio sink build is not on the tested list.";
  if (reason === "missing-helper") return "The eARC helper is missing. Press Apply to install it.";
  if (reason === "earc-unavailable") return "eARC is unavailable or its audio controls could not be verified.";
  if (reason === "no-module") return "The DTS-HD kernel module is not loaded. Open the receiver log.";
  if (!w25HdOutput(output)) return "Waiting for Digital Sound Output on Pass Through. LG saves it for each input, so set it while a film plays.";
  return reason === "ready" ? "" : "HD readiness could not be verified.";
}

/** Only Pass Through keeps LG from mixing TV sounds into the HD carrier. */
function w25HdOutput(out) {
  return out === "external_arc passThrough";
}

/* The current boot script carries the W25_PT mode; an older installed one
 * would ignore W25_PT and run a full apply instead. */
function w25InitInstall() {
  // Gzipped like Enable's copy: as plain base64 the toggles crossed the tests' margin
  // under the hub's 128 KiB limit.
  return ['base64 -d <<\'B64EOF\' | gzip -dc > "' + W25_INIT_SCRIPT + '"',
    require("zlib").gzipSync(Buffer.from(w25InitScriptBody(), "utf8")).toString("base64"),
    'B64EOF',
    'chmod 0755 "' + W25_INIT_SCRIPT + '"'].join("\n");
}

/* setsid + no stdio: the watcher outlives this exec call, and the bridge must not
 * wait on its pipes. No &: the module start returns once it loaded or failed. */
var W25_PT_START = [
  'setsid sh -c \'W25_PT=start sh "' + W25_INIT_SCRIPT + '"\' </dev/null >/dev/null 2>&1',
  'i=0; while [ "$i" -lt 10 ]; do [ -s ' + W25_PT_RUN + '/sound-output ] && break; sleep 1; i=$((i + 1)); done'
].join("\n");

/* Prints KMOD_REFUSED and stops when earc_route can't run here. Turning on what needs
 * it is the user's explicit retry after a crashed load. */
function w25KmodCheckSteps(tryUnverified) {
  var fn = W25_COMPAT_SH.indexOf("w25_kmod_refusal() {");
  return ['KMOD_DIR=' + W25_KMOD_DEST, 'rm -f "$KMOD_DIR/loading"'].concat(
    tryUnverified ? [': > "$KMOD_DIR/try-unverified"'] : [],
    W25_COMPAT_SH.slice(fn, W25_COMPAT_SH.indexOf("}", fn) + 1),
    'R=$(w25_kmod_refusal); [ -z "$R" ] || { echo "KMOD_REFUSED=$R"; echo "KMOD_KERNEL=$(uname -r)"; exit 1; }');
}

function w25PassthroughSteps(on, hd, tryUnverified, tryUntestedSink, tryPlainDts) {
  var lines = ["set -u", 'FLAG=' + W25_PT_FLAG];
  if (hd === true) {
    lines.push('[ -x ' + W25_DEST + '/lgroute-control ] || { echo "ERROR=The eARC helper is not installed. Press Apply to install it."; exit 1; }');
    lines.push('case "$(cut -d" " -f2- ' + W25_PT_RUN + '/sound-output 2>/dev/null)" in "external_arc "*) ;; "external_optical "*) echo "ERROR=DTS-HD needs eARC. Optical carries only the DTS core."; exit 1 ;; *) echo "ERROR=DTS-HD needs an eARC receiver as the sound output."; exit 1 ;; esac');
  }
  if (hd === true) lines = lines.concat(w25KmodCheckSteps(tryUnverified));
  lines.push(w25InitInstall());
  lines.push('W25_PT=stop sh "' + W25_INIT_SCRIPT + '" </dev/null || exit 1');
  lines.push(on && tryPlainDts ? ': > "' + W25_PLAIN_TRY_FLAG + '"' : 'rm -f "' + W25_PLAIN_TRY_FLAG + '"');
  if (typeof hd === "boolean") {
    lines.push(hd ? ': > "' + W25_HD_FLAG + '"' : 'rm -f "' + W25_HD_FLAG + '" "' + W25_SINK_TRY_FLAG + '"');
    // Basic DTS from HDMI devices uses the module too.
    if (!hd) lines.push('[ -f "' + W25_HDMI_DTS_FLAG + '" ] || rm -f "' + W25_KMOD_DEST + '/try-unverified"');
    // The press that turns DTS-HD on decides it, before the watcher starts below and reads it.
    if (hd) lines.push(tryUntestedSink ? ': > "' + W25_SINK_TRY_FLAG + '"' : 'rm -f "' + W25_SINK_TRY_FLAG + '"');
    // "My receiver plays DTS-HD anyway" and "TrueHD on LG's own route" are hidden while DTS-HD
    // is off, so a marker left here would come back on, unasked, the next time DTS-HD is picked.
    if (!hd) lines.push('rm -f "' + W25_RX_PLAYS_DTSHD_FLAG + '" "' + W25_TRUEHD_NATIVE_FLAG + '"');
  }
  if (on) {
    lines.push('mkdir -p "$(dirname "$FLAG")" 2>/dev/null');
    lines.push(': > "$FLAG"');
    lines.push(W25_PT_START);
  } else {
    lines.push('rm -f "$FLAG"');
    lines.push('[ ! -f "' + W25_HDMI_DTS_FLAG + '" ] || W25_HDMI_DTS=off sh "' + W25_INIT_SCRIPT + '" </dev/null');
    lines.push('if ' + W25_PT_WANTED + '; then ' + W25_PT_START.replace(/\n/g, "; ") + '; fi');
  }
  lines.push(w25HdReadinessSteps());
  lines.push('echo "PT_OUT=$(cut -d" " -f2- ' + W25_PT_RUN + '/sound-output 2>/dev/null)"');
  lines.push('echo OK');
  lines.push("exit 0");
  return lines.join("\n");
}

/* Prints HDMI_DTS=1 while it is on, HDMI_DTS_LISTED=1 once HDMI devices are offered DTS.
 * The restart of the watcher and the module is the same as DTS-HD's. The HDMI hook and the
 * module come with Turn on or Apply, which the app asks for first. */
function w25HdmiDtsSteps(on, tryUnverified) {
  var lines = ["set -u"];
  if (on) {
    lines.push('[ -f "' + W25_PT_FLAG + '" ] || { echo "ERROR=Turn on Send DTS to a receiver first."; exit 1; }');
    lines = lines.concat(w25KmodCheckSteps(tryUnverified));
  }
  lines.push(w25InitInstall());
  lines.push('W25_PT=stop sh "' + W25_INIT_SCRIPT + '" </dev/null || exit 1');
  if (on) {
    lines.push(': > "' + W25_HDMI_DTS_FLAG + '"');
    lines.push('E=$(W25_HDMI_DTS=on sh "' + W25_INIT_SCRIPT + '" </dev/null)');
    lines.push('[ -z "$E" ] || { W25_HDMI_DTS=off sh "' + W25_INIT_SCRIPT + '" </dev/null; ' + W25_PT_START.replace(/\n/g, "; ") + '; echo "$E"; exit 1; }');
  } else {
    lines.push('W25_HDMI_DTS=off sh "' + W25_INIT_SCRIPT + '" </dev/null');
    lines.push('[ -f "' + W25_HD_FLAG + '" ] || rm -f "' + W25_KMOD_DEST + '/try-unverified"');
  }
  lines.push('if ' + W25_PT_WANTED + '; then\n' + W25_PT_START + '\nfi');
  // The watcher follows the module within 5 s, and an input with a device up to 10 s later.
  // On any other output, such as the TV speakers, nothing gets listed.
  if (on) lines.push('case "$(cut -d" " -f2- ' + W25_PT_RUN + '/sound-output 2>/dev/null)" in "external_optical passThrough"|"external_arc passThrough"|"tv_speaker_external_arc passThrough")\n' +
    'i=0; while [ "$i" -lt 15 ] && ! grep -q listed ' + W25_PT_RUN + '/hdmi-dts-core 2>/dev/null; do sleep 1; i=$((i + 1)); done ;; esac');
  lines.push(w25HdmiDtsState());
  lines.push('echo "PT_OUT=$(cut -d" " -f2- ' + W25_PT_RUN + '/sound-output 2>/dev/null)"');
  lines.push("exit 0");
  return lines.join("\n");
}
/* The boot script's own w25_edid_stock, for the status. */
function w25EdidStockSh() {
  return w25InitScriptBody().match(/^(LLS=.*|w25_edid_stock\(\) .*)$/mg).join("\n");
}
function w25HdmiDtsState() {
  return 'echo "HDMI_DTS=$([ -f ' + W25_HDMI_DTS_FLAG + ' ] && echo 1 || echo 0)"\n' +
    'echo "HDMI_DTS_LISTED=$(grep -c listed ' + W25_PT_RUN + '/hdmi-dts-core 2>/dev/null || true)"';
}

/* The watcher runs for these two markers as well. Off stops it only when nothing else needs it. */
function w25MultichSteps(on) {
  return ["set -u", w25InitInstall(),
    on ? ': > ' + W25_MULTICH_FLAG + '\n' + W25_PT_START
      : 'rm -f ' + W25_MULTICH_FLAG + '\n' + W25_PT_STOP_UNWANTED,
    'echo "MULTICH=$([ -f ' + W25_MULTICH_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "PT_OUT=$(cut -d" " -f2- ' + W25_PT_RUN + '/sound-output 2>/dev/null)"',
    "exit 0"
  ].join("\n");
}

function w25ThdAtmosSteps(on) {
  return ["set -u"].concat(on ? [
    w25ThdAtmosKnownSh() + ' || { echo "ERROR=This TV\'s Dolby decoder is a version the app doesn\'t know yet."; exit 0; }',
    w25InitInstall(), ': > ' + W25_THD_ATMOS_FLAG, W25_PT_START
  ] : ['rm -f ' + W25_THD_ATMOS_FLAG, w25InitInstall(), W25_PT_STOP_UNWANTED]).concat([
    'echo "THD_ATMOS=$([ -f ' + W25_THD_ATMOS_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "PT_OUT=$(cut -d" " -f2- ' + W25_PT_RUN + '/sound-output 2>/dev/null)"',
    "exit 0"
  ]).join("\n");
}

/* Read by the parser when a stream starts, so no watcher or restart is involved. */
function w25DvL5FullSteps(on) {
  return ["set -u",
    on ? 'mkdir -p ' + W25_DEST + ' && : > ' + W25_DV_L5_FULL_FLAG : 'rm -f ' + W25_DV_L5_FULL_FLAG,
    'echo "DV_L5_FULL=$([ -f ' + W25_DV_L5_FULL_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "P7DV=$([ -f ' + W25_P7_DV + ' ] && echo 1 || echo 0)"',
    "exit 0"
  ].join("\n");
}

/* Read by our MKV reader when a stream starts, like dv-l5-full by the parser. */
function w25DvHdr10Steps(on) {
  return ["set -u",
    on ? 'mkdir -p ' + W25_DEST + ' && : > ' + W25_DV_HDR10_FLAG : 'rm -f ' + W25_DV_HDR10_FLAG,
    'echo "DV_HDR10=$([ -f ' + W25_DV_HDR10_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "MKVBIND=$(grep -c " ' + W25_MKV_LIVE + ' " /proc/mounts 2>/dev/null)"',
    "exit 0"
  ].join("\n");
}

/* An opt-in plugin is in the registry only after the boot script's rescan, and LG's idle player
 * keeps the registry it started with: run the installed script, which retires it. Never
 * while DTS is off (that would apply it), nor with a script from before this switch. */
function w25RescanSh(wantedFn, ran) {
  return ['if [ -e ' + W25_HOOK + ' ] && grep -q "^' + wantedFn + '()" "' + W25_INIT_SCRIPT + '" 2>/dev/null; then',
    // W25_REFRESH_MEDIA is for a boot script from before gate 90.
    '  APPLY=$(W25_REFRESH_MEDIA=1 W25_NO_APPDTS=1 sh "' + W25_INIT_SCRIPT + '" </dev/null 2>/dev/null)',
    '  printf "%s\\n" "$APPLY" | grep -e "^REFUSED=" -e "^REASON=" -e "^ERROR="',
    '  echo "' + ran + '=1"',
    'fi'].join("\n");
}

/* Profile 7 through our own conversion. The boot script binds the parser for it, or not. */
function w25P7OwnSteps(on) {
  return ["set -u",
    'mkdir -p ' + W25_DEST + ' && echo ' + (on ? "on" : "off") + ' > ' + W25_P7_OWN_FLAG,
    'echo "P7_FLAG=$(cat ' + W25_P7_OWN_FLAG + ' 2>/dev/null)"',
    w25RescanSh("w25_p7_wanted", "P7_RAN"),
    'echo "P7DV=$([ -f ' + W25_P7_DV + ' ] && echo 1 || echo 0)"',
    'echo "P7_STATE=$(cat ' + W25_P7_STATE + ' 2>/dev/null)"',
    "exit 0"
  ].join("\n");
}

function w25DvFelSteps(on) {
  return ["set -u",
    'mkdir -p ' + W25_DEST + ' && echo ' + (on ? "on" : "off") + ' > ' + W25_DV_FEL_FLAG,
    w25FelWantedSh(),
    'echo "DV_FEL=$(w25_fel_wanted && echo 1 || echo 0)"',
    w25RescanSh("w25_fel_wanted", "FEL_RAN"),
    'echo "FEL_STAGED=$([ -s ' + W25_DMX_DEST + '/libgstdovifel.so ] && echo 1 || echo 0)"',
    'echo "DV_FEL_LIVE=$([ -e ' + W25_FEL_LIVE + ' ] && echo 1 || echo 0)"',
    "exit 0"
  ].join("\n");
}

function w25Hi10Steps(on) {
  return ["set -u",
    'mkdir -p ' + W25_DEST + ' && echo ' + (on ? "on" : "off") + ' > ' + W25_HI10_FLAG,
    'echo "HI10=$([ "$(cat ' + W25_HI10_FLAG + ' 2>/dev/null)" = on ] && echo 1 || echo 0)"',
    w25RescanSh("w25_hi10_wanted", "HI10_RAN"),
    'echo "HI10_STAGED=$([ -s ' + W25_DMX_DEST + '/libgsthi10dec.so ] && echo 1 || echo 0)"',
    'echo "HI10_LIVE=$([ -e ' + W25_HI10_LIVE + ' ] && echo 1 || echo 0)"',
    "exit 0"
  ].join("\n");
}

/* Read by truehdmat when a TrueHD stream starts, so no watcher or restart is involved. */
function w25TruehdNativeSteps(on) {
  return ["set -u",
    on ? 'mkdir -p ' + W25_DEST + ' && : > ' + W25_TRUEHD_NATIVE_FLAG : 'rm -f ' + W25_TRUEHD_NATIVE_FLAG,
    'echo "TRUEHD_NATIVE=$([ -f ' + W25_TRUEHD_NATIVE_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "PT_HD=$([ -f ' + W25_PT_FLAG + ' ] && [ -f ' + W25_HD_FLAG + ' ] && echo 1 || echo 0)"',
    "exit 0"
  ].join("\n");
}

/* On: the marker goes in and decode-dts goes out now. Off: the marker goes and a running
 * watcher restarts, so its follower reads the receiver's list again and applies it. */
function w25RxPlaysDtshdSteps(on) {
  return ["set -u", w25InitInstall(),
    on ? ': > ' + W25_RX_PLAYS_DTSHD_FLAG + '\nrm -f ' + W25_DECODE_DTS_FLAG
      : 'rm -f ' + W25_RX_PLAYS_DTSHD_FLAG + '\nif ' + W25_PT_WANTED + '; then\nW25_PT=stop sh "' + W25_INIT_SCRIPT + '" </dev/null || exit 1\n' + W25_PT_START + '\nfi',
    'echo "RX_PLAYS_DTSHD=$([ -f ' + W25_RX_PLAYS_DTSHD_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "DECODE_DTS=$([ -f ' + W25_DECODE_DTS_FLAG + ' ] && echo 1 || echo 0)"',
    "exit 0"
  ].join("\n");
}

/** Mirrors gst_adecswitch_multich_receiver(): ARC/eARC, and not forced to stereo PCM. */
function w25MultichOutput(out) {
  return /^external_arc (passThrough|auto)$/.test(out || "");
}

/** Mirrors gst_adecswitch_multich_shared(): the TV speakers and a soundbar together, where LG sends the soundbar Dolby. */
function w25MultichShared(out) {
  return /^tv_speaker_external_arc (passThrough|auto)$/.test(out || "");
}

/** Mirrors gst_adecswitch_lg_output(): the TV's own speakers, alone, with optical or with a soundbar, or a receiver on Auto. */
function w25ThdAtmosOutput(out) {
  return /^((tv_speaker|tv_external_speaker|tv_speaker_external_arc)( |$)|external_arc auto$)/.test(out || "");
}

/** "external_arc auto" -> true: an output dtsdec passes the DTS core through to.
 * Mirrors lgroute_core_output(): ARC/eARC or optical. HD stays eARC-only (w25HdOutput). */
function w25PtReceiver(out) {
  return /^external_(arc|optical) (passThrough|auto)$/.test(out || "");
}

/** Why earc_route cannot run here (w25_kmod_refusal), as a sentence; DTS-HD needs it. */
function w25KmodReason(code, kernel) {
  switch (code) {
    case "unverified": return "The DTS-HD kernel module fits this TV's kernel (" + (kernel || "unknown") + ") but has not been tested on it yet, so it stays off until you try it: on the Sound screen, press DTS-HD and TrueHD twice.";
    case "signed": return "This TV only loads kernel modules signed by LG, so the DTS-HD kernel module cannot run here. Receivers get the DTS core.";
    case "kernel": return "The DTS-HD kernel module does not fit this TV's kernel (" + (kernel || "unknown") + ").";
    case "crashed": return "The TV restarted while the DTS-HD kernel module was loading, so it is not loaded again. Turn DTS-HD off and on to retry.";
    case "lg-dts-core": return "lg-dts-core is enabled on this TV. Disable it first: its kernel hooks would collide.";
    case "glasshouse": return "Glasshouse DTS forwarding is enabled on this TV. Disable it first: its kernel hooks would collide.";
    case "payload": return "The DTS-HD kernel module is not installed. Turn DTS off and on again to install it.";
  }
  return "";
}

module.exports = {
  W25_APPDTS_FLAG: W25_APPDTS_FLAG,
  w25AppDtsSteps: w25AppDtsSteps,
  W25_PT_FLAG: W25_PT_FLAG,
  W25_PT_RUN: W25_PT_RUN,
  W25_HD_FLAG: W25_HD_FLAG,
  W25_HDMI_DTS_FLAG: W25_HDMI_DTS_FLAG,
  w25HdmiDtsSteps: w25HdmiDtsSteps,
  w25HdmiDtsState: w25HdmiDtsState,
  w25EdidStockSh: w25EdidStockSh,
  W25_SINK_TRY_FLAG: W25_SINK_TRY_FLAG,
  W25_PLAIN_TRY_FLAG: W25_PLAIN_TRY_FLAG,
  W25_DECODE_DTS_FLAG: W25_DECODE_DTS_FLAG,
  W25_RX_NO_DTS_FLAG: W25_RX_NO_DTS_FLAG,
  W25_RX_PLAYS_DTSHD_FLAG: W25_RX_PLAYS_DTSHD_FLAG,
  W25_MULTICH_FLAG: W25_MULTICH_FLAG,
  W25_DV_L5_FULL_FLAG: W25_DV_L5_FULL_FLAG,
  W25_DV_HDR10_FLAG: W25_DV_HDR10_FLAG,
  W25_DV_FEL_FLAG: W25_DV_FEL_FLAG,
  w25FelWantedSh: w25FelWantedSh,
  w25DvFelSteps: w25DvFelSteps,
  W25_P7_OWN_FLAG: W25_P7_OWN_FLAG,
  w25P7OwnSteps: w25P7OwnSteps,
  W25_HI10_FLAG: W25_HI10_FLAG,
  w25Hi10Steps: w25Hi10Steps,
  w25Hi10FitsSh: w25Hi10FitsSh,
  W25_TRUEHD_NATIVE_FLAG: W25_TRUEHD_NATIVE_FLAG,
  w25RouteLogSteps: w25RouteLogSteps,
  w25HdReadinessSteps: w25HdReadinessSteps,
  w25HdReason: w25HdReason,
  w25HdOutput: w25HdOutput,
  w25PassthroughSteps: w25PassthroughSteps,
  w25MultichSteps: w25MultichSteps,
  W25_THD_ATMOS_FLAG: W25_THD_ATMOS_FLAG,
  W25_THD_ATMOS_DECODERS: W25_THD_ATMOS_DECODERS,
  w25ThdAtmosKnownSh: w25ThdAtmosKnownSh,
  w25ThdAtmosSteps: w25ThdAtmosSteps,
  w25ThdAtmosOutput: w25ThdAtmosOutput,
  w25DvL5FullSteps: w25DvL5FullSteps,
  w25DvHdr10Steps: w25DvHdr10Steps,
  w25TruehdNativeSteps: w25TruehdNativeSteps,
  w25RxPlaysDtshdSteps: w25RxPlaysDtshdSteps,
  w25MultichOutput: w25MultichOutput,
  w25MultichShared: w25MultichShared,
  w25PtReceiver: w25PtReceiver,
  w25KmodReason: w25KmodReason
};
