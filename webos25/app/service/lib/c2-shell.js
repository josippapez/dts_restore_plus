/* C2 shell builders: config, init script, enable, disable, status probe and self-test.
 * Split out of service.js; the code is moved as it was. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var PAYLOAD_C2_51 = require("./constants").PAYLOAD_C2_51;
var PAYLOAD_C2_TS = require("./constants").PAYLOAD_C2_TS;
var PAYLOAD_CX = require("./constants").PAYLOAD_CX;
var PAYLOAD_CX_THD = require("./constants").PAYLOAD_CX_THD;
var PAYLOAD_LM21U = require("./constants").PAYLOAD_LM21U;
var PAYLOAD_TESTS = require("./constants").PAYLOAD_TESTS;
var READ_SOUND_OUTPUT = require("./constants").READ_SOUND_OUTPUT;
var C1_PT_RUN = require("./cx-constants").C1_PT_RUN;
var C2_BASELINE = require("./cx-constants").C2_BASELINE;
var C2_DEC = require("./cx-constants").C2_DEC;
var C2_DTS_FLAG = require("./cx-constants").C2_DTS_FLAG;
var C2_ENV_CONF = require("./cx-constants").C2_ENV_CONF;
var C2_EXPECTED_SETS = require("./cx-constants").C2_EXPECTED_SETS;
var C2_GST = require("./cx-constants").C2_GST;
var C2_GSTCOOL_SRC = require("./cx-constants").C2_GSTCOOL_SRC;
var C2_HOOK = require("./cx-constants").C2_HOOK;
var MKV_HOOK = require("./cx-constants").MKV_HOOK;
var PT_WATCH_LOOP = require("./cx-constants").PT_WATCH_LOOP;
var linksGuardLines = require("./cx-constants").linksGuardLines;
var C2_HOOK_SOURCE = require("./cx-constants").C2_HOOK_SOURCE;
var C2_INIT_SCRIPT = require("./cx-constants").C2_INIT_SCRIPT;
var C2_MC_FLAG = require("./cx-constants").C2_MC_FLAG;
var C2_NATIVE_SETS = require("./cx-constants").C2_NATIVE_SETS;
var C2_OLD_STATE = require("./cx-constants").C2_OLD_STATE;
var C2_OWNER = require("./cx-constants").C2_OWNER;
var C2_OWN_HW = require("./cx-constants").C2_OWN_HW;
var C2_OWN_SETS = require("./cx-constants").C2_OWN_SETS;
var C2_RECOVERY = require("./cx-constants").C2_RECOVERY;
var C2_REGISTRY_SRC = require("./cx-constants").C2_REGISTRY_SRC;
var C2_RUN = require("./cx-constants").C2_RUN;
var C2_STATE = require("./cx-constants").C2_STATE;
var C2_THD_FLAG = require("./cx-constants").C2_THD_FLAG;
var CX_DCA_RANK = require("./cx-constants").CX_DCA_RANK;
var CX_GST_TARGET = require("./cx-constants").CX_GST_TARGET;
var CX_HOOK = require("./cx-constants").CX_HOOK;
var DTS_HOME_LINK = require("./cx-constants").DTS_HOME_LINK;
var GSTCOOL = require("./cx-constants").GSTCOOL;
var linkHomeLines = require("./cx-constants").linkHomeLines;
var dtsxMoveLines = require("./dtsx").dtsxMoveLines;
var dtsxOffLines = require("./dtsx").dtsxOffLines;
var dvC2Lines = require("./dv-mkv").dvC2Lines;
var dvC2Paths = require("./dv-mkv").dvC2Paths;
var sha256hex = require("./runtime").sha256hex;
var TEST_WAV_MIN = require("./self-test").TEST_WAV_MIN;

/* Dedicated C2 ownership and transaction engine. Production callers always use
 * the closed author table below; tests may inject temporary paths/commands by
 * calling the exported internal builder, never through a Luna payload. */
function c2Config(testOverrides) {
  var c = {
    state: C2_STATE, oldState: C2_OLD_STATE, homeLink: DTS_HOME_LINK, gst: C2_GST, owner: C2_OWNER, baseline: C2_BASELINE,
    recovery: C2_RECOVERY, init: C2_INIT_SCRIPT, env: C2_ENV_CONF,
    hookSource: C2_HOOK_SOURCE,
    configSource: C2_GSTCOOL_SRC, registrySource: C2_REGISTRY_SRC,
    hook: C2_HOOK, legacyHook: CX_HOOK, payload: PAYLOAD_CX, payloadts: PAYLOAD_C2_TS,
    dec: C2_DEC, thdon: C2_THD_FLAG, payloadthd: PAYLOAD_CX_THD,
    dtson: C2_DTS_FLAG, mcon: C2_MC_FLAG, payload51: PAYLOAD_C2_51, run: C2_RUN,
    payloadlm: PAYLOAD_LM21U, lmrun: C1_PT_RUN,
    mountinfo: "/proc/self/mountinfo", gstTarget: CX_GST_TARGET,
    gstcool: GSTCOOL, core: CX_GST_TARGET + "/libgstcoreelements.so",
    loader: "/lib/ld-linux.so.3", inspect: "/usr/bin/gst-inspect-1.0",
    mount: "mount", umount: "umount", cp: "cp", rm: "rm", rmdir: "rmdir", mkdir: "mkdir",
    mv: "mv", chmod: "chmod", ln: "ln", readlink: "readlink", sed: "sed"
  };
  var dv = dvC2Paths();   // Dolby Vision in MKV films
  Object.keys(dv).forEach(function (k) { c[k] = dv[k]; });
  if (testOverrides) Object.keys(testOverrides).forEach(function (k) { c[k] = testOverrides[k]; });
  return c;
}

/* What the decoder folder may hold, as shell words. A power cut can leave a .new file. */
var C2_DECODERS = ["truehddec.so", "dtsdec51.so", "truehddec51.so", "dtsdec.so"].reduce(function (all, f) { return all.concat(f, f + ".new"); }, [])
  .map(function (f) { return '"$C2_DEC/libgst' + f + '"'; });

function c2Q(value) { return "'" + String(value).replace(/'/g, "'\\''") + "'"; }
// Our own paths hold $APPBASE, which the shell has to expand; everything else is quoted whole.
function c2QPath(v) {
  return typeof v === "string" && v.indexOf("$APPBASE") === 0 && !/['"`\\$;|&<>()]/.test(v.slice(8)) ? '"' + v + '"' : c2Q(v);
}
function c2Vars(c) {
  var lines = [];
  // Define $APPBASE here rather than trusting each caller to prepend the prelude.
  // Only two of the six scripts that embed these vars actually did, and every C2
  // script runs under `set -u` -- so the moment C2_PAYLOAD started expanding
  // $APPBASE (2.7.7), the probe and the BOOT HOOK both died on the assignment line
  // and everything after it silently never ran. Emitting it with the vars makes the
  // block self-contained; a duplicate definition in the callers that already have
  // one is harmless.
  if (Object.keys(c).some(function (k) {
    return typeof c[k] === "string" && c[k].indexOf("$APPBASE") === 0;
  })) {
    lines.push(APPBASE_PRELUDE);
  }
  Object.keys(c).forEach(function (k) {
    // c2Q() single-quotes everything, which is right for every value EXCEPT our own
    // paths: they deliberately contain a shell variable ($APPBASE, resolved by
    // APPBASE_PRELUDE at the top of the script). Single-quoting the payload one emitted C2_PAYLOAD='$APPBASE/payload/cx' literally, so the
    // existence check tested a path containing a dollar sign, always failed, and
    // every C2 enable died as "payload file absent" then rolled back -- which is
    // why no C2/G2 TV had ever completed one (issue #1). Double-quote just this
    // shape so $APPBASE expands; the suffix is our own literal, never user input.
    lines.push("C2_" + k.toUpperCase() + "=" + c2QPath(c[k]));
  });
  // An install of 2.113 or older keeps its state under /var/lib/webosbrew, and its boot hook is a
  // file. Until Enable, Turn off or Remove moves it, every script here works on that one.
  lines.push(
    'C2_NEWSTATE=$C2_STATE',
    'c2_paths() { for v in GST OWNER BASELINE RECOVERY INIT ENV HOOKSOURCE CONFIGSOURCE REGISTRYSOURCE DEC THDON MCON DTSON; do eval "C2_$v=\\$1\\${C2_$v#\"\\$C2_STATE\"}"; done; C2_STATE=$1; }',
    'if [ -f "$C2_OLDSTATE/owner" ] && [ "$(readlink "$C2_HOOK" 2>/dev/null)" != "$C2_HOOKSOURCE" ]; then c2_paths "$C2_OLDSTATE"; fi'
  );
  return lines;
}

/* Send DTS to the receiver, on the native set with webOS 23. LG's eARC output already takes the
 * untouched DTS from LG's own decoder, but arccontroller leaves DTS out of earcCapability, the list
 * the sound service picks from (advancedEarcCapability keeps it). The watcher sends the receiver's
 * state back with the missing DTS types added. LG's audiod forwards its own copy on the same event
 * and wipes ours, so ours goes about 1 s after the event and once more 4 s later. The list editing
 * is that of restore/dts-native-test.sh, which a CS owner ran. */
var C2_DTS_LINES = [
  'c2_dts_tv() { c2_baseline_native && case "$(c2_fp webos)" in 8.*) :;; *) return 1;; esac; }',
  'c2_dts_list() { printf \'%s\' "$2" | sed -n \'s/.*"\'"$1"\'" *: *\\(\\[[^]]*\\]\\).*/\\1/p\'; }',
  'c2_dts_luna() { timeout 5 luna-send -n 1 -w 3000 "$1" "$2" </dev/null 2>/dev/null | tr -d \'\\r\\n\\t\'; }',
  'c2_dts_send() { c2_dts_luna luna://com.webos.service.audiooutput/quality/setSettings "{\\"category\\":\\"external_arc\\",\\"value\\":$1}"; }',
  // SHORT and LONG are LG's two lists, OLD the reply as LG's own service passes it on.
  'c2_dts_read() { NOW=$(c2_dts_luna luna://com.webos.service.arccontroller/getARCState "{}"); SHORT=$(c2_dts_list earcCapability "$NOW"); LONG=$(c2_dts_list advancedEarcCapability "$NOW"); [ -n "$SHORT" ] && [ -n "$LONG" ] || return 1; OLD=$(printf \'%s\' "$NOW" | sed \'s/"returnValue" *: *[a-z]* *,*//; s/"subscribed" *: *[a-z]* *,*//; s/, *}$/}/\'); }',
  'c2_dts_complete() { [ -f "$C2_DTSON" ] || return 0; [ "$(timeout 5 amixer -c0 cget name=\'Sndout EARC OnOff\' 2>/dev/null </dev/null | sed -n \'s/.*: values=//p\')" = 1 ] || return 0; c2_dts_read || return 0; ADD=; for t in DTS DTSHD DTSHD_MA DTSX_P1; do case "$SHORT" in *"\\"$t\\""*) continue;; esac; case "$LONG" in *"\\"$t\\""*) ADD="$ADD\\"$t\\",";; esac; done; [ -n "$ADD" ] || return 0; NEW=$(printf \'%s\' "$OLD" | sed "s/\\"earcCapability\\" *: *\\[ */&$ADD/; s/, *\\]/]/g"); ANSWER=$(c2_dts_send "$NEW"); echo "$(date +%T) added ${ADD%,}: $ANSWER" >> "$C2_RUN/dts-send.log"; }',
  // The subscription only says that something changed. The state is read again at each send.
  'c2_dts_follow() { while [ -f "$C2_DTSON" ]; do luna-send -i luna://com.webos.service.arccontroller/getARCState \'{"subscribe":true}\' </dev/null 2>/dev/null | while read -r _; do [ -f "$C2_DTSON" ] || break; sleep 1; c2_dts_complete; sleep 4; c2_dts_complete; done; sleep 5; done; }',
  'c2_dts_running() { P=$(cat "$C2_RUN/dts-send.pid" 2>/dev/null); [ -n "$P" ] && kill -0 "$P" 2>/dev/null; }',
  // Its children first: they are the subscription and the loop that sends.
  'c2_dts_stop() { [ -f "$C2_RUN/dts-send.pid" ] || return 0; if c2_dts_running; then pkill -P "$P" 2>/dev/null; kill "$P" 2>/dev/null; fi; "$C2_RM" -f "$C2_RUN/dts-send.pid"; return 0; }',
  'c2_dts_start() { c2_dts_stop; [ -f "$C2_DTSON" ] && [ ! -f "$C2_MCON" ] && c2_dts_tv || return 0; "$C2_MKDIR" -p "$C2_RUN" 2>/dev/null || return 0; ( trap "" HUP; c2_dts_follow ) </dev/null >/dev/null 2>&1 & echo "$!" > "$C2_RUN/dts-send.pid"; }',
  // Stops it and gives LG's sound service LG's own list again, so no restart is needed.
  'c2_dts_off() { [ -f "$C2_DTSON" ] || [ -f "$C2_RUN/dts-send.pid" ] || return 0; c2_dts_stop; if c2_dts_tv && c2_dts_read; then c2_dts_send "$OLD" >/dev/null; fi; return 0; }'
];

/* A UR73's switch, DTS to the receiver as Dolby Digital 5.1: our dtsdec's two markers. `passthrough`
 * alone would send DTS itself, which this chip does not take, so passthrough-dd is written first and
 * removed last. The decoder needs to know the sound output, so the C1's watcher loop runs while both
 * are there. Nothing here touches the sound chip's files. */
var C2_DD_LINES = [
  'c2_dd_on() { [ -f "${C2_STATE%/*}/dtsc1/passthrough" ] && [ -f "${C2_STATE%/*}/dtsc1/passthrough-dd" ]; }',
  'c2_dd_clear() { for f in passthrough passthrough-dd passthrough-core; do "$C2_RM" -f "${C2_STATE%/*}/dtsc1/$f" || return 1; done; }',
  'c2_dd_set() { "$C2_MKDIR" -p "${C2_STATE%/*}/dtsc1" && "$C2_RM" -f "${C2_STATE%/*}/dtsc1/passthrough-core" && true > "${C2_STATE%/*}/dtsc1/passthrough-dd" && true > "${C2_STATE%/*}/dtsc1/passthrough"; }',
  // Its children first: luna-send and its reader. Killed outright, so nothing of an old one runs later.
  'c2_dd_stop() { P=$(cat "$C2_LMRUN/watcher.pid" 2>/dev/null); if [ -n "$P" ]; then pkill -9 -P "$P"; kill -9 "$P"; fi 2>/dev/null; "$C2_RM" -f "$C2_LMRUN/watcher.pid" "$C2_LMRUN/sound-output"; return 0; }',
  // $$ is the parent's pid in a subshell, so the watcher asks a child for its own.
  'c2_dd_follow() {',
  '  PT_RUN=$C2_LMRUN; PT_FLAG=${C2_STATE%/*}/dtsc1/passthrough; MY=$(exec sh -c \'echo "$PPID"\')'
].concat(PT_WATCH_LOOP, [
  '}',
  'c2_dd_start() { c2_dd_stop; c2_dd_on || return 0; "$C2_MKDIR" -p "$C2_LMRUN" 2>/dev/null || return 0; ( trap "" HUP; c2_dd_follow ) </dev/null >/dev/null 2>&1 & echo "$!" > "$C2_LMRUN/watcher.pid"; }'
]);

function c2InspectorLines(c) {
  var targets = [
    ["LIBAV", "$C2_GSTTARGET/libgstlibav.so", "$C2_GST/libgstlibav.so"],
    ["ISO", "$C2_GSTTARGET/libgstisomp4.so", "$C2_GST/libgstisomp4.so"],
    ["MKV", "$C2_GSTTARGET/libgstmatroska.so", "$C2_GST/libgstmatroska.so"],
    ["ISO18", "$C2_GSTTARGET/libgstisomp4_1_8.so", "$C2_GST/libgstisomp4_1_8.so"],
    // Optional, like ISO18: `none` is a valid state when the TS demuxer was not
    // shipped, could not stage, or failed its loader trace on this TV.
    ["TS", "$C2_GSTTARGET/libgstmpegtsdemux.so", "$C2_GST/libgstmpegtsdemux.so"],
    ["CONFIG", "$C2_GSTCOOL", "$C2_CONFIGSOURCE"]
  ];
  var lines = c2Vars(c).concat([
    'c2_fp() { sed -n "s/^$1=//p" "$C2_BASELINE" 2>/dev/null | head -n1; }',
    'c2_file_hash() { h=$(sha256sum "$1" 2>/dev/null | awk \'{print $1}\'); [ -n "$h" ] || h=$(busybox sha256sum "$1" 2>/dev/null | awk \'{print $1}\'); [ "${#h}" -eq 64 ] && case "$h" in *[!0-9a-f]*) return 1;; *) printf "%s" "$h";; esac; }',
    'c2_registry_valid() { case "$1" in /*) case "$1" in *[!A-Za-z0-9_./-]*) return 1;; esac; [ -f "$1" ];; *) return 1;; esac; }',
    'c2_init_kind() { if [ -f "$C2_INIT" ] && [ ! -L "$C2_INIT" ]; then expected=$(c2_fp init_sha256); actual=$(c2_file_hash "$C2_INIT"); [ -n "$expected" ] && [ "$actual" = "$expected" ] && echo exact || echo foreign; elif [ -e "$C2_INIT" ] || [ -L "$C2_INIT" ]; then echo foreign; else echo absent; fi; }',
    // Ours is a link to hook.sh in the state folder. With the app removed it points nowhere, and
    // the app can be installed again over it.
    'c2_hook_kind() { if [ -L "$C2_HOOK" ] && [ "$(readlink "$C2_HOOK")" = "$C2_HOOKSOURCE" ] && [ ! -e "$C2_HOOK" ]; then echo absent; elif [ -f "$C2_HOOK" ] && { [ ! -L "$C2_HOOK" ] || [ "$(readlink "$C2_HOOK")" = "$C2_HOOKSOURCE" ]; }; then expected=$(c2_fp hook_sha256); actual=$(c2_file_hash "$C2_HOOK"); [ -n "$expected" ] && [ "$actual" = "$expected" ] && echo exact || echo foreign; elif [ -e "$C2_HOOK" ] || [ -L "$C2_HOOK" ]; then echo foreign; else echo absent; fi; }',
    // Every plausible (dev|root) for this source, longest mountpoint first -- not
    // just the longest. Taking only the longest assumes the file lives on the
    // filesystem mounted there, which is false when the path crosses further
    // mounts: on the C2/CS in issue #1 /var is its own tmpfs (0:49), so the source
    // under /var/lib/webosbrew resolved to 0:49|/lib/webosbrew/... while the real
    // bind reported 179:55|/var/lib/webosbrew/..., and our own mount read foreign.
    // Every plausible (dev|root) for this source, longest mountpoint first -- not just
    // the longest. Taking only the longest assumes the file lives on the filesystem
    // mounted there, which is false when the path crosses further mounts: on the C2/CS
    // in issue #1 /var is its own tmpfs (0:49), so the source under /var/lib/webosbrew
    // derived 0:49|/lib/webosbrew/... while the real bind reported
    // 179:55|/var/lib/webosbrew/..., and the app read its own mount as foreign.
    "c2_expected_sources() { awk -v s=\"$1\" '{ mp=$5; if (s == mp || index(s, mp \"/\") == 1 || mp == \"/\") { rel=(mp == \"/\" ? s : substr(s, length(mp)+1)); e=$4 rel; gsub(\"//+\", \"/\", e); print length(mp) \"\\t\" $3 \"|\" e } }' \"$C2_MOUNTINFO\" 2>/dev/null | sort -rn | cut -f2-; }",
    // `mount` resolves symlinks, so a bind is recorded under the real path. On the
    // C2/CS in issue #1 the registry bind landed on /mnt/lg/flash/data/... while this
    // compared the configured /mnt/flash/data/..., read `none`, and could not see its
    // own mount. Canonicalise both sides before matching.
    // The TV's own GStreamer has to load the TrueHD decoder, and the demuxer has to name a
    // TrueHD track. The scan reads that one folder into a private registry; the mktemp -d
    // folder is private too, because /tmp is open to every user.
    'c2_dec_loads() { td=$(mktemp -d 2>/dev/null) && [ -d "$td" ] || return 1; GST_REGISTRY_1_0="$td/registry.bin" GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=yes GST_PLUGIN_SYSTEM_PATH_1_0="$td" GST_PLUGIN_SYSTEM_PATH="$td" GST_PLUGIN_PATH_1_0="$1" "$C2_INSPECT" "$2" >/dev/null 2>&1; trc=$?; rm -f "${td:?}"/*; rmdir "$td"; return "$trc"; }',
    'c2_thd_usable() { [ -f "$C2_PAYLOADTHD/libgsttruehddec.so" ] && grep -q "audio/x-true-hd" "$C2_PAYLOAD/libgstmatroska.so" 2>/dev/null && c2_dec_loads "$C2_PAYLOADTHD" truehddec; }',
    // LG's sink sends 5.1 PCM only where it has this property.
    'c2_mc_usable() { [ -f "$C2_PAYLOAD51/libgstdtsdec51.so" ] && grep -q "pcm-multi-ch" "$C2_GSTTARGET/libgstlgaudiosink.so" 2>/dev/null && c2_dec_loads "$C2_PAYLOAD51" dtsdec51; }',
    'c2_canon() { p=$(readlink -f "$1" 2>/dev/null); [ -n "$p" ] && printf "%s" "$p" || printf "%s" "$1"; }',
    // C2_MOUNT_DEBUG carries the raw records for anything not `owned`: the classifier
    // is correct against that TV's root-namespace mountinfo, so a `foreign` verdict
    // means the service's namespace differs, and only the records it matched can show how.
    'c2_mount_one() { id=$1; target=$2; source=$3; ct=$(c2_canon "$2"); cs=$(c2_canon "$3"); records=$(awk -v t="$target" -v c="$ct" \'$5 == t || $5 == c { print $3 "|" $4 }\' "$C2_MOUNTINFO" 2>/dev/null); count=$(printf "%s\\n" "$records" | sed \'/^$/d\' | wc -l | tr -d " "); state=none; if [ "$count" -eq 1 ]; then state=foreign; for e in $(c2_expected_sources "$source"; c2_expected_sources "$cs"); do [ "$records" = "$e" ] && { state=owned; break; }; done; elif [ "$count" -gt 1 ]; then state=foreign; fi; eval "C2_MOUNT_${id}=\\$state"; [ "$state" = owned ] || C2_MOUNT_DEBUG="$C2_MOUNT_DEBUG ${id}[$state,n=$count,t=$target,got=$(echo $records)|want=$(c2_expected_sources "$source" | tr \'\\n\' \' \')]"; [ "$state" != foreign ] || { [ -n "$C2_INSPECT_REASON" ] || C2_INSPECT_REASON="foreign, stacked, duplicate, or ambiguous mount at $target"; return 1; }; }',
    'c2_baseline_complete() { [ -f "$C2_BASELINE" ] || return 1; for k in hardware_id product_id board_type firmware webos gstreamer libgstlibav libgstisomp4 libgstmatroska gstcool registry init_sha256 hook_sha256; do v=$(c2_fp "$k"); [ -n "$v" ] || return 1; done; reg=$(c2_fp registry); c2_registry_valid "$reg"; }',
    'c2_baseline_native() { ' + C2_NATIVE_SETS.map(function (t) {
      return '[ "$(c2_fp libgstlibav)" = "' + t.libav + '" ]';
    }).join(' || ') + '; }',
    'c2_baseline_own() { ' + C2_OWN_SETS.map(function (t) {
      return '[ "$(c2_fp libgstlibav)" = "' + t.libav + '" ]';
    }).join(' || ') + '; }',
    'c2_inspect() { C2_INSPECT_REASON=; C2_MOUNT_DEBUG=; rc=0; C2_INIT_KIND=$(c2_init_kind); C2_HOOK_KIND=$(c2_hook_kind); C2_REGISTRY=$(c2_fp registry); [ -n "$C2_REGISTRY" ] || C2_REGISTRY=${GST_REGISTRY_1_0:-};'
  ]);
  targets.forEach(function (t) { lines.push('  c2_mount_one ' + t.map(function (v) { return '"' + v + '"'; }).join(" ") + ' || rc=1;'); });
  lines.push('  if [ -n "$C2_REGISTRY" ]; then c2_registry_valid "$C2_REGISTRY" || { [ -n "$C2_INSPECT_REASON" ] || C2_INSPECT_REASON="invalid persisted registry target"; rc=1; }; if c2_registry_valid "$C2_REGISTRY"; then c2_mount_one REGISTRY "$C2_REGISTRY" "$C2_REGISTRYSOURCE" || rc=1; else C2_MOUNT_REGISTRY=none; fi; else C2_MOUNT_REGISTRY=none; fi');
  lines.push('  return "$rc"; }');
  lines.push.apply(lines, C2_DTS_LINES);
  lines.push.apply(lines, C2_DD_LINES);
  lines.push('c2_any_mount() { for s in "$C2_MOUNT_LIBAV" "$C2_MOUNT_ISO" "$C2_MOUNT_MKV" "$C2_MOUNT_ISO18" "$C2_MOUNT_CONFIG" "$C2_MOUNT_REGISTRY"; do [ "$s" = none ] || return 0; done; return 1; }');
  return lines;
}

function c2SetTest(t) {
  return '{ [ "$H_LIBAV" = "' + t.libav + '" ] && [ "$H_ISO" = "' + t.iso + '" ] && [ "$H_MKV" = "' + t.mkv + '" ]; }';
}

function c2EngineLines(c) {
  var lines = c2InspectorLines(c).concat(dvC2Lines(), [
    'c2_refuse() { echo "REFUSED=$1"; echo "REASON=$2"; exit 0; }',
    'c2_hash() { h=$(sha256sum "$1" 2>/dev/null | awk \'{print $1}\'); [ -n "$h" ] || h=$(busybox sha256sum "$1" 2>/dev/null | awk \'{print $1}\'); [ "${#h}" -eq 64 ] && case "$h" in *[!0-9a-f]*) return 1;; *) printf "%s" "$h";; esac; }',
    'c2_value() { nyx-cmd "$1" query "$2" 2>/dev/null | head -n1; }',
    'c2_identity() { HW=$(c2_value DeviceInfo hardware_id); PID=$(c2_value DeviceInfo product_id); BT=$(c2_value DeviceInfo board_type); FW=$(c2_value OSInfo webos_manufacturing_version); WOS=$(c2_value OSInfo webos_release); GST=$(GST_REGISTRY_FORK=no "$C2_INSPECT" --version 2>/dev/null | grep -i GStreamer | head -n1 | awk \'{print $2}\'); { [ "$HW" = HE_DTV_W22O_AFABATAA ] || [ "$HW" = HE_DTV_W22O_AFABATPU ] || [ "$HW" = HE_DTV_W23M_AFADATAA ] || [ "$HW" = ' + C2_OWN_HW + ' ]; } || return 1; if [ "$HW" = ' + C2_OWN_HW + ' ]; then case "$PID" in [0-9][0-9]UR7[35]*|[0-9][0-9]UR8[01]*) :;; *) return 1;; esac; else case "$PID" in OLED*C2*|OLED*G2*|OLED*CS*|[0-9][0-9]UR91*) :;; *) return 1;; esac; fi; case "$WOS:$GST" in 7.*:1.18.2|8.*:1.18.5|9.*:1.18.5) :;; *) return 1;; esac; [ -n "$FW" ] && [ -n "$BT" ] && [ "$BT" != unknown ] && [ -x "$C2_LOADER" ] || return 1; bytes=$(od -An -t x1 -j 36 -N 4 "$C2_CORE" 2>/dev/null | tr -d " \\n"); [ "${#bytes}" -eq 8 ] || return 1; b0=$(printf "%s" "$bytes"|cut -c1-2); b1=$(printf "%s" "$bytes"|cut -c3-4); b2=$(printf "%s" "$bytes"|cut -c5-6); b3=$(printf "%s" "$bytes"|cut -c7-8); val=$(printf "%d" "0x$b3$b2$b1$b0" 2>/dev/null || echo 0); [ "$((val & 0x200))" -ne 0 ] && [ "$((val & 0x400))" -eq 0 ]; }',
    'c2_stock_hashes() { H_LIBAV=$(c2_hash "$C2_GSTTARGET/libgstlibav.so") && H_ISO=$(c2_hash "$C2_GSTTARGET/libgstisomp4.so") && H_MKV=$(c2_hash "$C2_GSTTARGET/libgstmatroska.so") && H_GC=$(c2_hash "$C2_GSTCOOL"); }',
    // One clause per accepted set; still an exact triple match, just more than one
    // known firmware. Generated from C2_EXPECTED_SETS so the JS and shell sides
    // cannot drift.
    // C2_OWN_HW goes with its own sets, and the others with every other TV.
    'c2_expected() { if [ "$HW" = ' + C2_OWN_HW + ' ]; then c2_expected_own; else ' + C2_EXPECTED_SETS.filter(function (t) { return !t.own; }).map(c2SetTest).join(' || ') + '; fi; }',
    'c2_expected_own() { ' + C2_OWN_SETS.map(c2SetTest).join(' || ') + '; }',
    'c2_expected_native() { ' + C2_NATIVE_SETS.map(c2SetTest).join(' || ') + '; }',
    'c2_baseline_matches() { c2_baseline_complete && [ "$(c2_fp hardware_id)" = "$HW" ] && [ "$(c2_fp product_id)" = "$PID" ] && [ "$(c2_fp board_type)" = "$BT" ] && [ "$(c2_fp firmware)" = "$FW" ] && [ "$(c2_fp webos)" = "$WOS" ] && [ "$(c2_fp gstreamer)" = "$GST" ] && [ "$(c2_fp libgstlibav)" = "$H_LIBAV" ] && [ "$(c2_fp libgstisomp4)" = "$H_ISO" ] && [ "$(c2_fp libgstmatroska)" = "$H_MKV" ] && [ "$(c2_fp gstcool)" = "$H_GC" ]; }',
    // Report WHICH file failed and WHICH library is missing. "one of four payload
    // copies or loader traces failed" is unactionable: it cannot distinguish a
    // missing payload from an unresolved dependency, and the trace files it wrote
    // are deleted by the rollback that follows. The owner in issue #1 hit exactly
    // this and the reason told us nothing. C2_PAYLOAD_FAIL is a global on purpose
    // (no subshell), so the caller can append it to its own reason.
    'c2_payload() { C2_PAYLOAD_FAIL=; C2_TS_OK=0; C2_TS_SKIP=; "$C2_MKDIR" -p "$C2_GST" || { C2_PAYLOAD_FAIL="cannot create $C2_GST"; return 1; }; for f in libgstlibav.so libgstisomp4.so libgstmatroska.so libgstisomp4_1_8.so; do [ "$f" != libgstlibav.so ] || [ "$C2_NATIVE$C2_OWN" = 00 ] || continue; [ -f "$C2_PAYLOAD/$f" ] || { C2_PAYLOAD_FAIL="payload file absent: $f"; return 1; }; { "$C2_CP" -f "$C2_PAYLOAD/$f" "$C2_GST/$f.new" && "$C2_MV" -f "$C2_GST/$f.new" "$C2_GST/$f"; } || { "$C2_RM" -f "$C2_GST/$f.new"; C2_PAYLOAD_FAIL="cannot copy $f"; return 1; }; [ -s "$C2_GST/$f" ] || { C2_PAYLOAD_FAIL="empty after copy: $f"; return 1; }; LD_TRACE_LOADED_OBJECTS=1 "$C2_LOADER" "$C2_GST/$f" > "$C2_STATE/trace.$f" 2>&1 || { C2_PAYLOAD_FAIL="loader could not trace $f"; return 1; }; miss=$(grep "not found" "$C2_STATE/trace.$f" | sed "s/^[[:space:]]*//;s/[[:space:]]*=>.*//" | tr "\n" " "); [ -z "$miss" ] || { C2_PAYLOAD_FAIL="$f is missing dependencies on this TV: $miss"; return 1; }; done; C2_TS_OK=0; tsf=libgstmpegtsdemux.so; if [ -f "$C2_PAYLOADTS/$tsf" ]; then if "$C2_CP" -f "$C2_PAYLOADTS/$tsf" "$C2_GST/$tsf.new" && "$C2_MV" -f "$C2_GST/$tsf.new" "$C2_GST/$tsf" && [ -s "$C2_GST/$tsf" ]; then if LD_TRACE_LOADED_OBJECTS=1 "$C2_LOADER" "$C2_GST/$tsf" > "$C2_STATE/trace.$tsf" 2>&1 && ! grep -q "not found" "$C2_STATE/trace.$tsf"; then C2_TS_OK=1; else C2_TS_SKIP="unresolved dependencies on this TV"; "$C2_RM" -f "$C2_GST/$tsf"; fi; else C2_TS_SKIP="could not stage"; "$C2_RM" -f "$C2_GST/$tsf" "$C2_GST/$tsf.new"; fi; else C2_TS_SKIP="not shipped in this app build"; fi; c2_dec_stage; }',
    'c2_regular_or_absent() { { [ ! -e "$1" ] && [ ! -L "$1" ]; } || { [ -f "$1" ] && [ ! -L "$1" ]; }; }',
    // Optional like the TS demuxer, and only while its switch is on: a decoder this TV cannot
    // load is dropped with a reason, and DTS carries on.
    'c2_dec_remove() { c2_remove_files ' + C2_DECODERS.join(" ") + ' || return 1; [ ! -d "$C2_DEC" ] || "$C2_RMDIR" "$C2_DEC"; }',
    'c2_dec_one() { C2_DEC_WHY=; if ! { "$C2_MKDIR" -p "$C2_DEC" && "$C2_CP" -f "$1/libgst$2.so" "$C2_DEC/libgst$2.so.new" && "$C2_MV" -f "$C2_DEC/libgst$2.so.new" "$C2_DEC/libgst$2.so" && [ -s "$C2_DEC/libgst$2.so" ]; }; then C2_DEC_WHY="the decoder could not be copied"; elif ! c2_dec_loads "$C2_DEC" "$2"; then C2_DEC_WHY="this TV cannot load the decoder"; else C2_DEC_ON="$C2_DEC_ON $2"; return 0; fi; "$C2_RM" -f "$C2_DEC/libgst$2.so" "$C2_DEC/libgst$2.so.new"; return 1; }',
    // The own sets' DTS decoder is not optional: without it there is nothing that decodes DTS.
    'c2_own_dec() { [ "$C2_OWN" != 1 ] || c2_dec_one "$C2_PAYLOADLM" dtsdec; }',
    // It sends to a receiver only with the Dolby Digital switch's two markers; anything else is
    // removed, so that it decodes. It writes what it did to last-decision.
    'c2_own_decode_only() { [ "$C2_OWN" = 1 ] || return 0; if c2_dd_on; then "$C2_RM" -f "${C2_STATE%/*}/dtsc1/passthrough-core" || return 1; else c2_dd_clear || return 1; fi; "$C2_MKDIR" -p "$C2_LMRUN" 2>/dev/null || :; }',
    'c2_dec_stage() { C2_DEC_ON=; C2_THD_SKIP=; C2_MC_SKIP=; c2_dec_remove || { C2_PAYLOAD_FAIL="cannot replace our decoders"; return 1; }; c2_own_dec || { C2_PAYLOAD_FAIL="our DTS decoder: $C2_DEC_WHY"; return 1; }; if [ -f "$C2_THDON" ]; then c2_dec_one "$C2_PAYLOADTHD" truehddec || C2_THD_SKIP=$C2_DEC_WHY; fi; if [ -f "$C2_MCON" ]; then c2_dec_one "$C2_PAYLOAD51" dtsdec51 || C2_MC_SKIP=$C2_DEC_WHY; if [ -f "$C2_THDON" ]; then c2_dec_one "$C2_PAYLOAD51" truehddec51 || C2_MC_SKIP=$C2_DEC_WHY; fi; fi; return 0; }',
    'c2_dec_skip() { [ ! -f "$C2_THDON" ] || C2_THD_SKIP=$1; [ ! -f "$C2_MCON" ] || C2_MC_SKIP=$1; }',
    'c2_state_known() { [ -d "$C2_STATE" ] && [ ! -L "$C2_STATE" ] || return 1; for p in "$C2_OWNER" "$C2_BASELINE" "$C2_BASELINE.tmp" "$C2_RECOVERY" "$C2_INIT" "$C2_INIT.tmp" "$C2_ENV" "$C2_HOOKSOURCE" "$C2_HOOKSOURCE.tmp" "$C2_CONFIGSOURCE" "$C2_REGISTRYSOURCE" "$C2_THDON" "$C2_MCON" "$C2_DTSON" "$C2_STATE/trace.libgstlibav.so" "$C2_STATE/trace.libgstisomp4.so" "$C2_STATE/trace.libgstmatroska.so" "$C2_STATE/trace.libgstisomp4_1_8.so" "$C2_STATE/trace.libgstmpegtsdemux.so"; do c2_regular_or_absent "$p" || return 1; done; if [ -e "$C2_DEC" ] || [ -L "$C2_DEC" ]; then [ -d "$C2_DEC" ] && [ ! -L "$C2_DEC" ] || return 1; for p in "$C2_DEC"/* "$C2_DEC"/.[!.]* "$C2_DEC"/..?*; do { [ -e "$p" ] || [ -L "$p" ]; } || continue; case "$p" in ' + C2_DECODERS.join("|") + ') c2_regular_or_absent "$p" || return 1;; *) return 1;; esac; done; fi; if [ -e "$C2_GST" ] || [ -L "$C2_GST" ]; then [ -d "$C2_GST" ] && [ ! -L "$C2_GST" ] || return 1; for p in "$C2_GST"/* "$C2_GST"/.[!.]* "$C2_GST"/..?*; do { [ -e "$p" ] || [ -L "$p" ]; } || continue; case "$p" in "$C2_GST/libgstlibav.so"|"$C2_GST/libgstisomp4.so"|"$C2_GST/libgstmatroska.so"|"$C2_GST/libgstisomp4_1_8.so"|"$C2_GST/libgstmpegtsdemux.so") c2_regular_or_absent "$p" || return 1;; *) return 1;; esac; done; fi; for p in "$C2_STATE"/* "$C2_STATE"/.[!.]* "$C2_STATE"/..?*; do { [ -e "$p" ] || [ -L "$p" ]; } || continue; case "$p" in "$C2_GST"|"$C2_DEC"|"$C2_THDON"|"$C2_MCON"|"$C2_DTSON"|"$C2_OWNER"|"$C2_BASELINE"|"$C2_BASELINE.tmp"|"$C2_RECOVERY"|"$C2_INIT"|"$C2_INIT.tmp"|"$C2_ENV"|"$C2_HOOKSOURCE"|"$C2_HOOKSOURCE.tmp"|"$C2_CONFIGSOURCE"|"$C2_REGISTRYSOURCE"|"$C2_STATE/trace.libgstlibav.so"|"$C2_STATE/trace.libgstisomp4.so"|"$C2_STATE/trace.libgstmatroska.so"|"$C2_STATE/trace.libgstisomp4_1_8.so"|"$C2_STATE/trace.libgstmpegtsdemux.so") :;; *) return 1;; esac; done; }',
    'c2_snapshot_state() { c2_state_known && c2_baseline_complete && [ -f "$C2_OWNER" ] && [ -f "$C2_INIT" ] && [ ! -L "$C2_INIT" ] && [ -f "$C2_ENV" ] && [ ! -L "$C2_ENV" ] || return 1; C2_KEEP_BASELINE=$(cat "$C2_BASELINE") || return 1; C2_KEEP_INIT=$(cat "$C2_INIT") || return 1; C2_KEEP_ENV=$(cat "$C2_ENV") || return 1; C2_KEEP_HOOK_KIND=$(c2_hook_kind); [ "$C2_KEEP_HOOK_KIND" != foreign ] || return 1; C2_KEEP_HOOK=; C2_KEEP_LINK=; [ ! -L "$C2_HOOK" ] || C2_KEEP_LINK=$C2_HOOKSOURCE; if [ "$C2_KEEP_HOOK_KIND" = exact ]; then C2_KEEP_HOOK=$(cat "$C2_HOOK") || return 1; fi; }',
    'c2_restore_snapshot() { "$C2_MKDIR" -p "$C2_STATE" || return 1; printf "%s\n" "$C2_KEEP_BASELINE" > "$C2_BASELINE" || return 1; printf "%s\n" "$C2_KEEP_INIT" > "$C2_INIT" || return 1; "$C2_CHMOD" 0755 "$C2_INIT" || return 1; printf "%s\n" "$C2_KEEP_ENV" > "$C2_ENV" || return 1; true > "$C2_OWNER" || return 1; true > "$C2_RECOVERY" || return 1; if [ "$C2_KEEP_HOOK_KIND" = exact ]; then printf "%s\n" "$C2_KEEP_HOOK" > "${C2_KEEP_LINK:-$C2_HOOK}" && "$C2_CHMOD" 0755 "${C2_KEEP_LINK:-$C2_HOOK}" || return 1; [ -z "$C2_KEEP_LINK" ] || [ -L "$C2_HOOK" ] || "$C2_LN" -s "$C2_KEEP_LINK" "$C2_HOOK" || return 1; else [ ! -e "$C2_HOOK" ] && [ ! -L "$C2_HOOK" ] || return 1; fi; c2_state_known && c2_baseline_complete && [ "$(c2_init_kind)" = exact ] && { [ "$C2_KEEP_HOOK_KIND" != exact ] || [ "$(c2_hook_kind)" = exact ]; }; }',
    'c2_remove_files() { "$C2_RM" -f "$@" || return 1; for p in "$@"; do [ ! -e "$p" ] && [ ! -L "$p" ] || return 1; done; }',
    'c2_cleanup_state() { c2_state_known && c2_dec_remove || return 1; c2_remove_files "$C2_GST/libgstlibav.so" "$C2_GST/libgstisomp4.so" "$C2_GST/libgstmatroska.so" "$C2_GST/libgstisomp4_1_8.so" "$C2_GST/libgstmpegtsdemux.so" || return 1; if [ -d "$C2_GST" ]; then "$C2_RMDIR" "$C2_GST" || return 1; fi; c2_remove_files "$C2_STATE/trace.libgstlibav.so" "$C2_STATE/trace.libgstisomp4.so" "$C2_STATE/trace.libgstmatroska.so" "$C2_STATE/trace.libgstisomp4_1_8.so" "$C2_STATE/trace.libgstmpegtsdemux.so" "$C2_BASELINE.tmp" "$C2_INIT.tmp" "$C2_HOOKSOURCE" "$C2_HOOKSOURCE.tmp" "$C2_CONFIGSOURCE" "$C2_REGISTRYSOURCE" || return 1; c2_remove_files "$C2_THDON" "$C2_MCON" "$C2_DTSON" "$C2_INIT" "$C2_ENV" "$C2_BASELINE" "$C2_RECOVERY" "$C2_OWNER" || return 1; "$C2_RMDIR" "$C2_STATE" && [ ! -e "$C2_STATE" ] && [ ! -L "$C2_STATE" ]; }',
    'c2_detach_one() { state=$1; target=$2; [ "$state" = owned ] || return 0; "$C2_UMOUNT" "$target" 2>/dev/null || "$C2_UMOUNT" -l "$target" 2>/dev/null; }',
    'c2_detach() { c2_inspect || return 1; c2_detach_one "$C2_MOUNT_REGISTRY" "$C2_REGISTRY" && c2_detach_one "$C2_MOUNT_CONFIG" "$C2_GSTCOOL" && c2_detach_one "$C2_MOUNT_TS" "$C2_GSTTARGET/libgstmpegtsdemux.so" && c2_detach_one "$C2_MOUNT_ISO18" "$C2_GSTTARGET/libgstisomp4_1_8.so" && c2_detach_one "$C2_MOUNT_MKV" "$C2_GSTTARGET/libgstmatroska.so" && c2_detach_one "$C2_MOUNT_ISO" "$C2_GSTTARGET/libgstisomp4.so" && c2_detach_one "$C2_MOUNT_LIBAV" "$C2_GSTTARGET/libgstlibav.so"; }',
    // Out of the old folder: the install's record, its settings and its boot script. Everything else
    // is made anew. c2_unmove is for an Apply that failed before the boot hook was switched over.
    'c2_move_state() { "$C2_RM" -rf "${C2_NEWSTATE:?}" && "$C2_MKDIR" -p "$C2_NEWSTATE" || return 1; for p in "$C2_OWNER" "$C2_BASELINE" "$C2_ENV" "$C2_INIT" "$C2_THDON" "$C2_MCON" "$C2_DTSON"; do [ ! -f "$p" ] || "$C2_CP" -f "$p" "$C2_NEWSTATE${p#"$C2_STATE"}" || return 1; done; c2_paths "$C2_NEWSTATE"; }',
    'c2_unmove() { c2_paths "$C2_OLDSTATE"; "$C2_RM" -rf "${C2_NEWSTATE:?}"; "$C2_RM" -f "$C2_RECOVERY"; echo "REFUSED=rollback"; echo "REASON=$1; the earlier install was left as it was, and DTS is back after a restart"; exit 0; }',
    'c2_drop_old() { [ ! -d "$C2_OLDSTATE" ] || ( c2_paths "$C2_OLDSTATE"; c2_cleanup_state ); "$C2_RMDIR" "${C2_OLDSTATE%/*}" 2>/dev/null; return 0; }',
    'c2_link_home() { home=${C2_STATE%/*}',
  ], linkHomeLines("$home", "$C2_HOMELINK"), [
    '}',
    'c2_recovery_fail() { why=$1; [ "${C2_MOVING:-0}" = 0 ] || c2_unmove "$why"; if [ ! -f "$C2_RECOVERY" ]; then true > "$C2_RECOVERY" 2>/dev/null || { echo "REFUSED=recovery"; echo "REASON=$why; recovery marker could not be written, so no further cleanup mutation was attempted"; exit 0; }; fi; c2_state_known || { echo "REFUSED=recovery"; echo "REASON=$why; unexpected C2 state was retained before detach"; exit 0; }; C2_SNAPSHOT=0; if [ "${WAS_OWNED:-1}" = 0 ] && c2_snapshot_state; then C2_SNAPSHOT=1; fi; c2_inspect && c2_detach || { echo "REFUSED=recovery"; echo "REASON=$why; detach incomplete, so C2 ownership, baseline, hook, and recovery state were retained"; exit 0; }; if [ "${WAS_OWNED:-1}" = 0 ]; then hook_kind=$(c2_hook_kind); [ "$hook_kind" != foreign ] || { echo "REFUSED=recovery"; echo "REASON=$why; hook ownership is ambiguous, so recovery state was retained"; exit 0; }; [ "$hook_kind" != exact ] || { echo "REFUSED=recovery"; echo "REASON=$why; exact hook and dedicated state were retained together for guarded Disable or Uninstall"; exit 0; }; if c2_cleanup_state; then echo "REFUSED=rollback"; echo "REASON=$why; first-install rollback completed"; exit 0; fi; if [ "$C2_SNAPSHOT" = 1 ]; then c2_restore_snapshot || { echo "REFUSED=recovery"; echo "REASON=$why; checked rollback failed and recovery snapshot restoration failed"; exit 0; }; fi; fi; echo "REFUSED=recovery"; echo "REASON=$why; C2 ownership, baseline, exact hook when installed, and recovery marker retained"; exit 0; }',
    'c2_bind() { "$C2_MOUNT" -n --bind -o ro "$1" "$2" || c2_recovery_fail "bind failed for $2"; }',
    'c2_registered() { GST_REGISTRY_1_0="$C2_REGISTRYSOURCE" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no "$C2_INSPECT" "$1" >/dev/null 2>&1; }',
    // Built with our decoders and the Dolby Vision plugins first. If that fails, c2_apply builds it
    // once more without them.
    'c2_registry() { C2_REG_WHY="registry generation failed"; pp=${GST_PLUGIN_PATH_1_0:-${GST_PLUGIN_PATH:-}}; [ -z "$C2_DEC_ON" ] || pp="$C2_DEC${pp:+:$pp}"; [ -z "$DV" ] || pp="$DV${pp:+:$pp}"; GST_PLUGIN_PATH_1_0="$pp" GST_REGISTRY_1_0="$C2_REGISTRYSOURCE" GST_REGISTRY_UPDATE=yes GST_REGISTRY_FORK=no "$C2_INSPECT" >/dev/null 2>&1 || return 1; C2_PROVE="avdec_dca qtdemux matroskademux"; [ "$C2_NATIVE" = 1 ] && C2_PROVE="dts_audiodec qtdemux matroskademux"; [ "$C2_OWN" = 1 ] && C2_PROVE="dtsdec qtdemux matroskademux"; [ "$C2_TS_BOUND" = 1 ] && C2_PROVE="$C2_PROVE tsdemux"; for e in $C2_PROVE; do c2_registered "$e" || { C2_REG_WHY="registry proof missing $e"; return 1; }; done; return 0; }',
    // C2_NATIVE=1 (a native set): LG's dts_audiodec must stay the only DTS decoder,
    // so libgstlibav and the avdec_dca rank stay stock and the proof names LG's.
    // C2_OWN=1 (an own set): the same two stay stock, and the proof names our dtsdec.
    'c2_apply() { c2_own_decode_only || c2_recovery_fail "cannot clear the decoder settings"; [ "$C2_NATIVE$C2_OWN" != 00 ] || c2_bind "$C2_GST/libgstlibav.so" "$C2_GSTTARGET/libgstlibav.so"; c2_bind "$C2_GST/libgstisomp4.so" "$C2_GSTTARGET/libgstisomp4.so"; c2_bind "$C2_GST/libgstmatroska.so" "$C2_GSTTARGET/libgstmatroska.so"; if [ -f "$C2_GSTTARGET/libgstisomp4_1_8.so" ]; then c2_bind "$C2_GST/libgstisomp4_1_8.so" "$C2_GSTTARGET/libgstisomp4_1_8.so"; fi; C2_TS_BOUND=0; if [ "$C2_TS_OK" = 1 ] && [ -f "$C2_GSTTARGET/libgstmpegtsdemux.so" ]; then c2_bind "$C2_GST/libgstmpegtsdemux.so" "$C2_GSTTARGET/libgstmpegtsdemux.so"; C2_TS_BOUND=1; fi; if [ "$C2_NATIVE$C2_OWN" = 00 ]; then "$C2_SED" "s/avdec_dca=0/avdec_dca=' + CX_DCA_RANK + '/" "$C2_GSTCOOL" > "$C2_CONFIGSOURCE" || c2_recovery_fail "config generation failed"; c2_bind "$C2_CONFIGSOURCE" "$C2_GSTCOOL"; fi; dv_prepare; DV_REG=0; if [ -n "$DV" ]; then if c2_registry && c2_registered dovifelparse && dv_listed "$C2_REGISTRYSOURCE"; then DV_REG=1; else DV=; DV_WHY="The media registry could not be built with it."; "$C2_RM" -f "$C2_REGISTRYSOURCE"; fi; fi; if [ "$DV_REG" = 0 ] && ! c2_registry; then { [ -n "$C2_DEC_ON" ] && [ "$C2_DEC_ON" != " dtsdec" ]; } || c2_recovery_fail "$C2_REG_WHY"; C2_DEC_ON=; c2_dec_skip "the media registry could not be built with the decoder"; c2_dec_remove && c2_own_dec && "$C2_RM" -f "$C2_REGISTRYSOURCE" && c2_registry || c2_recovery_fail "$C2_REG_WHY"; fi; [ ! -f "$C2_MCON" ] || "$C2_MKDIR" -p "$C2_RUN" 2>/dev/null || :; THD_REG=0; MC_REG=0; for e in $C2_DEC_ON; do if c2_registered "$e"; then case "$e" in truehd*) THD_REG=1;; dtsdec) :;; *) MC_REG=1;; esac; else "$C2_RM" -f "$C2_DEC/libgst$e.so"; case "$e" in truehddec) C2_THD_SKIP="the decoder did not register";; *) C2_MC_SKIP="the decoder did not register";; esac; fi; done; c2_bind "$C2_REGISTRYSOURCE" "$C2_REGISTRY"; if [ "$DV_REG" = 1 ]; then dv_live; else dv_gone; fi; "$C2_RM" -f "$C2_RECOVERY" || c2_recovery_fail "cannot clear recovery marker"; echo "TS_BOUND=$C2_TS_BOUND"; [ "$C2_TS_BOUND" = 1 ] || echo "TS_SKIP=${C2_TS_SKIP:-stock target absent}"; echo "THD_REG=$THD_REG"; [ -z "$C2_THD_SKIP" ] || echo "THD_SKIP=$C2_THD_SKIP"; echo "MC_REG=$MC_REG"; [ -z "$C2_MC_SKIP" ] || echo "MC_SKIP=$C2_MC_SKIP"; echo "DV_REG=$DV_REG"; [ -z "$DV_WHY" ] || echo "DV_SKIP=$DV_WHY"; c2_dts_start; [ "$C2_OWN" != 1 ] || c2_dd_start; echo VERDICT=forced; echo OK; }'
  ]);
  return lines;
}

function c2HookScriptBody(testOverrides, initHash) {
  var c = c2Config(testOverrides);
  return [
    "#!/bin/sh",
    c.init.indexOf("$APPBASE") === 0 ? APPBASE_PRELUDE : ":",
    'c2_hash() { h=$(sha256sum ' + c2QPath(c.init) + ' 2>/dev/null | awk \'{print $1}\'); [ -n "$h" ] || h=$(busybox sha256sum ' + c2QPath(c.init) + ' 2>/dev/null | awk \'{print $1}\'); printf "%s" "$h"; }',
    '[ "$(c2_hash)" = ' + c2Q(initHash) + ' ] || exit 0',
    'exec ' + c2QPath(c.init)
  ].join("\n") + "\n";
}

function c2LinksGuard(c) {
  return linksGuardLines("${C2_NEWSTATE%/*}", c.run + "/links.pid", [c.hook, CX_HOOK, MKV_HOOK]);
}

function c2InitScriptBody(testOverrides) {
  var c = c2Config(testOverrides);
  return ['#!/bin/sh', 'set -u'].concat(c2EngineLines(c), [
    '[ -f "$C2_OWNER" ] || c2_refuse drift "owner marker missing"',
    'c2_baseline_complete || c2_refuse drift "owner exists without complete baseline"',
    '[ "$(c2_init_kind)" = exact ] || c2_refuse drift "C2 init content is not exact"',
    '[ "$(c2_hook_kind)" = exact ] || c2_refuse drift "C2 hook content is not exact"',
    'c2_inspect || c2_refuse foreign "$C2_INSPECT_REASON"',
    'if [ -f "$C2_RECOVERY" ]; then c2_detach || c2_refuse recovery "recovery detach incomplete"; echo "REFUSED=recovery"; echo "REASON=recovery mode detached owned mounts and retained coherent state"; exit 0; fi',
    'true > "$C2_RECOVERY" || c2_refuse recovery "cannot write recovery marker"',
    'c2_detach || c2_recovery_fail "pre-apply detach incomplete"',
    'c2_identity && c2_stock_hashes && c2_baseline_matches || c2_recovery_fail "persisted identity or hashes drifted"',
    'C2_NATIVE=0; c2_baseline_native && C2_NATIVE=1; C2_OWN=0; c2_baseline_own && C2_OWN=1',
    'c2_payload || c2_recovery_fail "payload or dynamic-loader trace failed: ${C2_PAYLOAD_FAIL:-no detail}"',
    'c2_link_home', 'c2_apply'
  ], c2LinksGuard(c), ['exit 0']).join("\n") + "\n";
}

/** switches: {truehd}, {multich}, {dtssend} or {dvmkv}, true or false, turns Decode TrueHD, 5.1 PCM,
 *  Send DTS to the receiver or Dolby Vision in MKV films on or off, and {dd: true} turns DTS as Dolby Digital 5.1 on (a UR73), in an
 *  install that is already ours, by refreshing it, so the registry and the boot script always
 *  match the markers. */
function c2Enable(firstForce, testOverrides, switches) {
  switches = switches || {};
  var changes = [["truehd", "$C2_THDON"], ["multich", "$C2_MCON"], ["dtssend", "$C2_DTSON"]].filter(function (m) {
    return typeof switches[m[0]] === "boolean";
  });
  var dd = switches.dd === true;
  var dv = typeof switches.dvmkv === "boolean";
  var c = c2Config(testOverrides);
  var initBody = c2InitScriptBody(testOverrides);
  var initHash = sha256hex ? sha256hex(initBody) : null;
  var hookBody = initHash ? c2HookScriptBody(testOverrides, initHash) : "";
  var hookHash = sha256hex ? sha256hex(hookBody) : null;
  if (!initHash || !hookHash) {
    return 'echo "REFUSED=state"\necho "REASON=SHA-256 support is unavailable in the app service"\nexit 0';
  }
  var b64 = Buffer.from(initBody, "utf8").toString("base64");
  var hookB64 = Buffer.from(hookBody, "utf8").toString("base64");
  return ['set -u', APPBASE_PRELUDE].concat(c2EngineLines(c), [
    'OWNED=0; [ -f "$C2_OWNER" ] && OWNED=1; WAS_OWNED=$OWNED',
    'c2_tx_fail() { why=$1; verdict=$2; if [ "$WAS_OWNED" = 1 ]; then c2_recovery_fail "$why"; fi; [ -d "$C2_STATE" ] && [ ! -L "$C2_STATE" ] || c2_refuse "$verdict" "$why; no transaction-owned state required cleanup"; true > "$C2_RECOVERY" 2>/dev/null || c2_refuse recovery "$why; recovery marker could not be written, so partial first-install state was retained"; c2_recovery_fail "$why"; }',
    '[ "$OWNED" = 0 ] || { c2_baseline_complete || c2_refuse drift "owner exists without complete baseline"; [ ! -f "$C2_RECOVERY" ] || c2_refuse recovery "recovery state is never forceable"; }',
    (switches.dvmkv === false ? '[ "$OWNED" = 1 ] && [ "$(c2_hook_kind)" = exact ] || { rm -rf "${DV_HOME:?}"; dv_gone; echo OK; exit 0; }' : ':'),
    (!changes.length && !dd && !dv ? ':' : '[ "$OWNED" = 1 ] && [ "$(c2_hook_kind)" = exact ] || { echo "ERROR=Turn on DTS first."; exit 0; }'),
    (firstForce ? ':' : '[ "$OWNED" = 1 ] || c2_refuse unverified "first C2/G2 enable requires literal force:true after canForce"'),
    'c2_inspect || c2_refuse foreign "$C2_INSPECT_REASON"',
    (switches.truehd ? 'c2_thd_usable || { echo "ERROR=TrueHD decoding is not available on this TV."; exit 0; }' : ':'),
    (switches.multich ? 'c2_mc_usable || { echo "ERROR=5.1 PCM is not available on this TV."; exit 0; }' : ':'),
    // Our 5.1 decoder replaces LG's, and with it the DTS stream.
    (switches.multich ? '[ ! -f "$C2_DTSON" ] || { echo "ERROR=Turn off Send DTS to the receiver first."; exit 0; }' : ':'),
    (switches.dtssend ? '[ ! -f "$C2_MCON" ] || { echo "ERROR=Turn off 5.1 when the TV decodes first."; exit 0; }; c2_dts_tv || { echo "ERROR=Sending DTS is not available on this TV."; exit 0; }' : ':'),
    (switches.dtssend === false ? 'c2_dts_off' : ':'),
    (switches.dvmkv ? 'dv_check; dv_tv; [ -z "$DV_NO" ] || { echo "ERROR=$DV_NO"; exit 0; }' : ':'),
    (dd ? 'c2_baseline_own || { echo "ERROR=Dolby Digital 5.1 from DTS is not available on this TV."; exit 0; }' : ':'),
    'if [ "$OWNED" = 0 ]; then [ "$C2_HOOK_KIND" = absent ] || c2_refuse foreign "C2 hook already exists"; { [ ! -e "$C2_LEGACYHOOK" ] && [ ! -L "$C2_LEGACYHOOK" ]; } || c2_refuse foreign "legacy hook exists"; c2_any_mount && c2_refuse foreign "managed target is already mounted"; { [ ! -e "$C2_STATE" ] && [ ! -L "$C2_STATE" ]; } || c2_refuse foreign "unowned C2 state exists"; else [ "$C2_INIT_KIND" = exact ] || c2_refuse drift "C2 init content is foreign"; [ "$C2_HOOK_KIND" != foreign ] || c2_refuse drift "C2 hook is foreign"; fi',
    'if [ "$OWNED" = 1 ]; then true > "$C2_RECOVERY" || c2_refuse recovery "cannot write recovery marker"; c2_detach || c2_recovery_fail "refresh detach incomplete"; fi',
    'C2_MOVING=0; if [ "$OWNED" = 1 ] && [ "$C2_STATE" = "$C2_OLDSTATE" ]; then C2_MOVING=1; c2_move_state || c2_recovery_fail "cannot copy the install into the app folder"; fi',
    'c2_identity && c2_stock_hashes && c2_expected || c2_refuse drift "exact C2 identity or hashes do not match"',
    'C2_NATIVE=0; c2_expected_native && C2_NATIVE=1; C2_OWN=0; c2_expected_own && C2_OWN=1',
    'if [ "$OWNED" = 1 ]; then c2_baseline_matches || c2_recovery_fail "persisted baseline drifted"; fi',
    'if [ "$OWNED" = 1 ]; then reg=$(c2_fp registry); else reg=${GST_REGISTRY_1_0:-}; fi; c2_registry_valid "$reg" || c2_refuse registry "GST_REGISTRY_1_0 must be an existing safe absolute path"; C2_REGISTRY=$reg',
    changes.map(function (m) {
      return (switches[m[0]] ? 'true > "' + m[1] + '"' : '"$C2_RM" -f "' + m[1] + '"') + ' || c2_recovery_fail "cannot save the switch"';
    }).join("\n") || ':',
    (dd ? 'c2_dd_set || c2_recovery_fail "cannot save the switch"' : ':'),
    (!dv ? ':' : switches.dvmkv ? '"$C2_MKDIR" -p "$DV_HOME" && true > "$DV_HOME/mkv" || c2_recovery_fail "cannot save the switch"' : 'rm -rf "${DV_HOME:?}"'),
    'c2_payload || c2_tx_fail "payload: ${C2_PAYLOAD_FAIL:-one of four copies or loader traces failed}" payload',
    'if [ "$OWNED" = 0 ]; then { echo "hardware_id=$HW"; echo "product_id=$PID"; echo "board_type=$BT"; echo "firmware=$FW"; echo "webos=$WOS"; echo "gstreamer=$GST"; echo "libgstlibav=$H_LIBAV"; echo "libgstisomp4=$H_ISO"; echo "libgstmatroska=$H_MKV"; echo "gstcool=$H_GC"; echo "registry=$reg"; echo "init_sha256=' + initHash + '"; echo "hook_sha256=' + hookHash + '"; } > "$C2_BASELINE.tmp" || c2_tx_fail "cannot write baseline" state; else "$C2_SED" "s/^init_sha256=.*/init_sha256=' + initHash + '/;s/^hook_sha256=.*/hook_sha256=' + hookHash + '/" "$C2_BASELINE" > "$C2_BASELINE.tmp" || c2_recovery_fail "cannot refresh generated-file baseline"; fi',
    'base64 -d > "$C2_INIT.tmp" <<\'C2INIT\'', b64, 'C2INIT',
    '[ "$?" -eq 0 ] && "$C2_CHMOD" 0755 "$C2_INIT.tmp" && [ "$(c2_file_hash "$C2_INIT.tmp")" = ' + c2Q(initHash) + ' ] || c2_tx_fail "cannot write exact init script" state',
    'base64 -d > "$C2_HOOKSOURCE.tmp" <<\'C2HOOK\'', hookB64, 'C2HOOK',
    '[ "$?" -eq 0 ] && "$C2_CHMOD" 0755 "$C2_HOOKSOURCE.tmp" && [ "$(c2_file_hash "$C2_HOOKSOURCE.tmp")" = ' + c2Q(hookHash) + ' ] || c2_tx_fail "cannot write exact hook guard" state',
    '"$C2_MV" -f "$C2_INIT.tmp" "$C2_INIT" && "$C2_MV" -f "$C2_HOOKSOURCE.tmp" "$C2_HOOKSOURCE" && "$C2_MV" -f "$C2_BASELINE.tmp" "$C2_BASELINE" || c2_tx_fail "cannot commit init or baseline" state',
    'if [ "$OWNED" = 0 ]; then true > "$C2_OWNER" || c2_tx_fail "cannot write owner" state; printf "GST_REGISTRY_1_0=%s\\n" "$reg" > "$C2_ENV" || c2_tx_fail "cannot write registry config" state; fi',
    '"$C2_RM" -f "$C2_HOOK.new" && "$C2_LN" -s "$C2_HOOKSOURCE" "$C2_HOOK.new" && "$C2_MV" -f "$C2_HOOK.new" "$C2_HOOK" || { "$C2_RM" -f "$C2_HOOK.new"; c2_recovery_fail "cannot link the boot hook"; }',
    'C2_MOVING=0; [ "$(c2_hook_kind)" = exact ] || c2_recovery_fail "the boot hook is not exact"',
    'true > "$C2_RECOVERY" || c2_recovery_fail "cannot write recovery marker"',
    'c2_link_home', 'c2_apply', 'c2_drop_old', dtsxMoveLines().join("\n")
  ], c2LinksGuard(c), ['killall starfish-media-pipeline 2>/dev/null || :'].concat(dd ? [
    // The watcher's first answer, for the reply.
    'i=0; while [ "$i" -lt 10 ]; do [ -s "$C2_LMRUN/sound-output" ] && break; sleep 1; i=$((i + 1)); done',
    'echo "PT_OUT=$(cut -d" " -f2- "$C2_LMRUN/sound-output" 2>/dev/null)"'
  ] : [], ['exit 0'])).join("\n");
}

/** DTS as Dolby Digital 5.1 off (a UR73). It needs no refresh, so it works while DTS is off too. */
function c2DdOff(testOverrides) {
  var c = c2Config(testOverrides);
  return ['set -u'].concat(c2InspectorLines(c), [
    'c2_baseline_own || { echo "ERROR=Dolby Digital 5.1 from DTS is not available on this TV."; exit 0; }',
    'c2_dd_clear || { echo "ERROR=The setting could not be changed."; exit 0; }',
    'c2_dd_stop', 'echo OK', 'exit 0'
  ]).join("\n");
}

function c2Disable(removeState, testOverrides) {
  var c = c2Config(testOverrides);
  return ['set -u'].concat(c2EngineLines(c), [
    '[ -f "$C2_OWNER" ] || c2_refuse foreign "no app-owned C2 install"',
    'c2_baseline_complete || c2_refuse drift "owner exists without complete baseline"',
    'INIT_KIND=$(c2_init_kind); [ "$INIT_KIND" = exact ] || c2_refuse drift "C2 init content is foreign"',
    'HOOK_KIND=$(c2_hook_kind); [ "$HOOK_KIND" != foreign ] || c2_refuse drift "C2 hook is foreign"',
    'c2_inspect || c2_refuse foreign "$C2_INSPECT_REASON"',
    (removeState ? 'c2_snapshot_state || c2_refuse foreign "dedicated C2 state is incomplete or contains unexpected entries or symlinks"' : ':'),
    'c2_dts_off',
    'true > "$C2_RECOVERY" || c2_refuse recovery "cannot write recovery marker"',
    'c2_detach || c2_recovery_fail "detach incomplete"', 'dv_gone',
    // A UR73's watcher stops with either; Remove forgets the switch too.
    '! c2_baseline_own || { c2_dd_stop; ' + (removeState ? 'c2_dd_clear && { "$C2_RMDIR" "${C2_STATE%/*}/dtsc1" 2>/dev/null || :; } || c2_recovery_fail "cannot clear the decoder settings"; ' : '') + '}',
    (removeState ? ':' : 'if [ "$HOOK_KIND" = exact ]; then "$C2_RM" -f "$C2_HOOK" && { [ ! -e "$C2_HOOK" ] && [ ! -L "$C2_HOOK" ]; } || c2_recovery_fail "cannot remove exact hook"; fi'),
    (removeState ? 'if ! c2_cleanup_state; then if c2_restore_snapshot; then c2_refuse recovery "checked C2 cleanup failed; exact ownership snapshot and hook were retained"; else c2_refuse recovery "checked C2 cleanup failed and ownership snapshot restoration failed"; fi; fi; if [ "$HOOK_KIND" = exact ]; then if ! { "$C2_RM" -f "$C2_HOOK" && [ ! -e "$C2_HOOK" ] && [ ! -L "$C2_HOOK" ]; }; then if c2_restore_snapshot; then c2_refuse recovery "exact hook removal failed; ownership snapshot and hook were restored"; else c2_refuse recovery "exact hook removal and ownership snapshot restoration failed"; fi; fi; fi' : '"$C2_RM" -f "$C2_RECOVERY" || c2_refuse cleanup "cannot clear recovery marker"'),
    (removeState ? '[ "$C2_STATE" = "$C2_NEWSTATE" ] || "$C2_RM" -rf "${C2_NEWSTATE:?}"' : '[ "$C2_STATE" = "$C2_NEWSTATE" ] || c2_move_state'),
    'c2_drop_old',
    // Remove takes the DTS:X switch's env file and library with it; Disable keeps them.
    (removeState ? dtsxOffLines() : dtsxMoveLines()).join("\n"),
    'killall starfish-media-pipeline 2>/dev/null || :', 'echo OK', 'exit 0'
  ]).join("\n");
}

function c2StatusProbe(testOverrides) {
  var c = c2Config(testOverrides);
  return ['set -u'].concat(c2InspectorLines(c), [
    'OWNER=0; [ -f "$C2_OWNER" ] && OWNER=1; BASELINE=0; c2_baseline_complete && BASELINE=1; RECOVERY=0; [ -f "$C2_RECOVERY" ] && RECOVERY=1',
    'INSPECT=1; c2_inspect || INSPECT=0',
    'ISO18_TARGET=0; [ -f "$C2_GSTTARGET/libgstisomp4_1_8.so" ] && ISO18_TARGET=1',
    'NATIVE=0; c2_baseline_native && NATIVE=1; OWN=0; c2_baseline_own && OWN=1',
    'echo "OWNER=$OWNER"; echo "BASELINE=$BASELINE"; echo "RECOVERY=$RECOVERY"; echo "INIT=$C2_INIT_KIND"; echo "HOOK=$C2_HOOK_KIND"; echo "INSPECT=$INSPECT"; echo "REASON=$C2_INSPECT_REASON"; echo "NATIVE=$NATIVE"; echo "OWN=$OWN"',
    'echo "LIBAV=$C2_MOUNT_LIBAV"; echo "ISO=$C2_MOUNT_ISO"; echo "MKV=$C2_MOUNT_MKV"; echo "ISO18=$C2_MOUNT_ISO18"; echo "ISO18_TARGET=$ISO18_TARGET"; echo "TS=$C2_MOUNT_TS"; echo "CONFIG=$C2_MOUNT_CONFIG"; echo "REGISTRY=$C2_MOUNT_REGISTRY"',
    // Both switches: on, listed in the registry LG's player reads, and (while off) usable here.
    'c2_live() { [ -f "$C2_DEC/libgst$1.so" ] && [ "$C2_MOUNT_REGISTRY" = owned ] && grep -q "$C2_DEC/libgst$1.so" "$C2_REGISTRYSOURCE" 2>/dev/null; }',
    'READY=0; [ "$OWNER" = 1 ] && [ "$RECOVERY" = 0 ] && [ "$C2_HOOK_KIND" = exact ] && READY=1',
    'THD_FLAG=0; [ -f "$C2_THDON" ] && THD_FLAG=1; THD_REG=0; { c2_live truehddec || c2_live truehddec51; } && THD_REG=1',
    'THD_OK=0; [ "$THD_FLAG" = 0 ] && [ "$READY" = 1 ] && c2_thd_usable && THD_OK=1',
    'MC_FLAG=0; [ -f "$C2_MCON" ] && MC_FLAG=1; MC_REG=0; c2_live dtsdec51 && MC_REG=1',
    'MC_OK=0; [ "$MC_FLAG" = 0 ] && [ "$READY" = 1 ] && c2_mc_usable && MC_OK=1',
    'echo "THD_FLAG=$THD_FLAG"; echo "THD_REG=$THD_REG"; echo "THD_OK=$THD_OK"',
    // A UR73: the switch, and the sound output, from the watcher only while it is alive.
    'if [ "$OWN" = 1 ]; then DD=0; c2_dd_on && DD=1; echo "DD=$DD"; P=$(cat "$C2_LMRUN/watcher.pid" 2>/dev/null); W=; [ -n "$P" ] && kill -0 "$P" 2>/dev/null && W=$(cut -d" " -f2- "$C2_LMRUN/sound-output" 2>/dev/null); echo "PT_OUT=$W"; fi',
    'DTS_FLAG=0; [ -f "$C2_DTSON" ] && DTS_FLAG=1; DTS_OK=0; [ "$READY" = 1 ] && c2_dts_tv && DTS_OK=1; DTS_RUN=0; c2_dts_running && DTS_RUN=1',
    'echo "DTS_FLAG=$DTS_FLAG"; echo "DTS_OK=$DTS_OK"; echo "DTS_RUN=$DTS_RUN"',
    'S=; if [ "$MC_FLAG" = 1 ] || [ "$MC_OK" = 1 ] || [ "$DTS_FLAG" = 1 ] || [ "$DTS_OK" = 1 ] || [ "$OWN" = 1 ]; then ' + READ_SOUND_OUTPUT + '; fi',
    'echo "MC_FLAG=$MC_FLAG"; echo "MC_REG=$MC_REG"; echo "MC_OK=$MC_OK"; echo "SOUND_OUT=$S"'
  ]).join("\n");
}

function c2StatusBindsComplete(kv) {
  var iso18Complete = kv.ISO18_TARGET === "0" ? kv.ISO18 === "none" :
    kv.ISO18_TARGET === "1" && kv.ISO18 === "owned";
  var libavConfig = kv.NATIVE === "1" || kv.OWN === "1" ? "none" : "owned";
  return kv.LIBAV === libavConfig && kv.ISO === "owned" && kv.MKV === "owned" &&
    iso18Complete && kv.CONFIG === libavConfig && kv.REGISTRY === "owned";
}

function c2SelfTest(testOverrides) {
  var c = c2Config(testOverrides);
  return ['set -u', APPBASE_PRELUDE].concat(c2InspectorLines(c), [
    '[ -f "$C2_OWNER" ] && c2_baseline_complete || { echo "REFUSED=state"; echo "REASON=C2 self-test requires a complete app-owned baseline"; exit 0; }',
    '[ ! -f "$C2_RECOVERY" ] || { echo "REFUSED=recovery"; echo "REASON=C2 recovery state is active"; exit 0; }',
    '[ "$(c2_init_kind)" = exact ] && [ "$(c2_hook_kind)" = exact ] || { echo "REFUSED=drift"; echo "REASON=C2 init or hook content is not exact"; exit 0; }',
    'c2_inspect || { echo "REFUSED=foreign"; echo "REASON=$C2_INSPECT_REASON"; exit 0; }',
    'C2_WANT=owned; { c2_baseline_native || c2_baseline_own; } && C2_WANT=none',
    '[ "$C2_MOUNT_LIBAV" = "$C2_WANT" ] && [ "$C2_MOUNT_ISO" = owned ] && [ "$C2_MOUNT_MKV" = owned ] && { [ ! -f "$C2_GSTTARGET/libgstisomp4_1_8.so" ] || [ "$C2_MOUNT_ISO18" = owned ]; } && [ "$C2_MOUNT_CONFIG" = "$C2_WANT" ] && [ "$C2_MOUNT_REGISTRY" = owned ] || { echo "REFUSED=inactive"; echo "REASON=C2 app-owned overrides are not fully active"; exit 0; }',
    'OUT=/tmp/dtsenabler_c2.wav; CLIPS="' + (c.clips || PAYLOAD_TESTS) + '"; F="$CLIPS/DTS-in-mp4.mp4"',
    // A clip that isn't on the TV yet (get-clip.js) is skipped. The app always gets this one first.
    '[ -f "$F" ] || { echo "mp4=MISSING:0"; exit 0; }',
    'export GST_REGISTRY_1_0="$C2_REGISTRY" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no',
    // The decoders LG's player picks: ours where they are registered.
    'c2_live() { [ -f "$C2_DEC/libgst$1.so" ] && grep -q "$C2_DEC/libgst$1.so" "$C2_REGISTRYSOURCE" 2>/dev/null; }',
    'TD=; c2_live truehddec && TD=truehddec; c2_live truehddec51 && TD=truehddec51; DD=avdec_dca; c2_baseline_own && DD=dtsdec; c2_live dtsdec51 && DD=dtsdec51',
    // Only while Decode TrueHD is registered, for the same reason as TS below.
    'if [ -n "$TD" ] && [ -f "$CLIPS/TrueHD-5.1.mkv" ]; then',
    '  rm -f "$OUT"; timeout 60 gst-launch-1.0 -q filesrc location="$CLIPS/TrueHD-5.1.mkv" ! matroskademux name=d d. ! queue ! "$TD" ! audioconvert ! wavenc ! filesink location="$OUT" >/dev/null 2>&1',
    '  SZ=$(stat -c%s "$OUT" 2>/dev/null || echo 0); rm -f "$OUT"',
    '  if [ "$SZ" -ge ' + TEST_WAV_MIN + ' ]; then echo "truehd=PASS:$SZ"; else echo "truehd=FAIL:$SZ"; fi',
    'fi',
    // Native: LG's DSP decoders hang in a plain gst-launch pipeline (measured on a C5),
    // so this proves only that the bound demuxers hand out DTS. "demux" in place of a
    // byte count, because no audio was decoded.
    'if [ "$C2_WANT" = none ] && [ "$DD" = avdec_dca ]; then',
    '  if timeout 60 gst-launch-1.0 -q filesrc location="$F" ! qtdemux ! audio/x-dts ! fakesink >/dev/null 2>&1; then echo "mp4=PASS:demux"; else echo "mp4=FAIL:demux"; fi',
    '  if [ "$C2_MOUNT_TS" = owned ]; then',
    '    for c in ts m2ts; do',
    '      F="$CLIPS/DTS-HD-MA-5.1.$c"; [ -f "$F" ] || continue',
    '      if timeout 60 gst-launch-1.0 -q filesrc location="$F" ! tsdemux ! audio/x-dts ! fakesink >/dev/null 2>&1; then echo "$c=PASS:demux"; else echo "$c=FAIL:demux"; fi',
    '    done',
    '  fi',
    '  exit 0',
    'fi',
    'rm -f "$OUT"',
    'timeout 60 gst-launch-1.0 -q filesrc location="$F" ! qtdemux name=d d. ! queue ! "$DD" ! audioconvert ! wavenc ! filesink location="$OUT" >/dev/null 2>&1',
    'SZ=$(stat -c%s "$OUT" 2>/dev/null || echo 0); rm -f "$OUT"; if [ "$SZ" -ge ' + TEST_WAV_MIN + ' ]; then echo "mp4=PASS:$SZ"; else echo "mp4=FAIL:$SZ"; fi',
    // TS/M2TS only when our TS demuxer is actually bound; otherwise stay silent so
    // the UI keeps showing "-" rather than a FAIL for a container this TV was never
    // given. Same 5.1 DTS-HD MA samples the webOS-25 self-test uses.
    'if [ "$C2_MOUNT_TS" = owned ]; then',
    '  for c in ts m2ts; do',
    '    F="$CLIPS/DTS-HD-MA-5.1.$c"; [ -f "$F" ] || continue',
    '    rm -f "$OUT"',
    '    timeout 60 gst-launch-1.0 -q filesrc location="$F" ! tsdemux name=d d. ! queue ! "$DD" ! audioconvert ! wavenc ! filesink location="$OUT" >/dev/null 2>&1',
    '    SZ=$(stat -c%s "$OUT" 2>/dev/null || echo 0); rm -f "$OUT"',
    '    if [ "$SZ" -ge ' + TEST_WAV_MIN + ' ]; then echo "$c=PASS:$SZ"; else echo "$c=FAIL:$SZ"; fi',
    '  done',
    'fi',
    'exit 0'
  ]).join("\n");
}

module.exports = {
  c2DdOff: c2DdOff,
  c2Config: c2Config,
  c2Q: c2Q,
  c2InspectorLines: c2InspectorLines,
  c2Enable: c2Enable,
  c2Disable: c2Disable,
  c2StatusProbe: c2StatusProbe,
  c2StatusBindsComplete: c2StatusBindsComplete,
  c2SelfTest: c2SelfTest
};
