/* DTS:X opt-in shell builders. Split out of service.js; the code is moved as it was. */
"use strict";

var APPBASE_PRELUDE = require("./constants").APPBASE_PRELUDE;
var ARC_ENV = require("./constants").ARC_ENV;
var DTSX_LIB = require("./constants").DTSX_LIB;
var DTSX_STATE = require("./constants").DTSX_STATE;
var EARC_MAT_FLAG = require("./constants").EARC_MAT_FLAG;
var PAYLOAD_W25 = require("./constants").PAYLOAD_W25;
var W25_DEST = require("./constants").W25_DEST;
var W25_RX_PLAYS_DTSHD_FLAG = require("./w25-optin").W25_RX_PLAYS_DTSHD_FLAG;

/* DTS:X opt-in state, for any profile: does arccontroller read the env file, is the
 * file ours, is the hook loaded, and the hook's verdict. */
function dtsxProbeLines() {
  return [
    'echo "DTSX_UNIT=$(systemctl show -p EnvironmentFiles arccontroller 2>/dev/null | grep -qF ' + ARC_ENV + ' && echo 1 || echo 0)"',
    'echo "DTSX_ENV=$(if [ ! -e ' + ARC_ENV + ' ]; then echo none; elif grep -q libearcdtsx ' + ARC_ENV + '; then echo ours; else echo other; fi)"',
    'echo "DTSX_HOOKED=$(grep -q libearcdtsx /proc/$(pidof arccontroller | cut -d" " -f1)/maps 2>/dev/null && echo 1 || echo 0)"',
    'echo "DTSX_STATE=$(head -n1 ' + DTSX_STATE + ' 2>/dev/null)"',
    'echo "RX_PLAYS_DTSHD=$([ -f ' + W25_RX_PLAYS_DTSHD_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "EARC_MAT=$([ -f ' + EARC_MAT_FLAG + ' ] && echo 1 || echo 0)"',
    'echo "EARC_MAT_STATE=$(sed -n 2p ' + DTSX_STATE + ' 2>/dev/null)"'
  ];
}
function addDtsxFields(res, kv) {
  res.dtsxAvailable = kv.DTSX_UNIT === "1";
  res.dtsxRequested = kv.DTSX_ENV === "ours";
  res.dtsxForeign = kv.DTSX_ENV === "other";
  res.dtsxActive = kv.DTSX_HOOKED === "1";
  res.dtsxState = kv.DTSX_STATE || "";
  res.rxPlaysDtshd = kv.RX_PLAYS_DTSHD === "1";
  res.earcMatRequested = kv.EARC_MAT === "1";
  res.earcMatState = kv.EARC_MAT_STATE || "";
  return res;
}

/* $ARC_ENV is a link to a file next to the library, so arccontroller has the hook from
 * boot and loses it with our folder: its unit ignores a missing file. A change needs an
 * arccontroller restart. The library goes in through a rename because arccontroller
 * may have the old one mapped. Off removes only our env file. */
var DTSX_ENV_FILE = W25_DEST + "/arccontroller.env";
var DTSX_HOOKED_FN = 'dtsx_hooked() { grep -q libearcdtsx "/proc/$(pidof arccontroller | cut -d" " -f1)/maps" 2>/dev/null; }';
function dtsxOffLines() {
  return [DTSX_HOOKED_FN,
    'case $(readlink ' + ARC_ENV + ' 2>/dev/null) in */dts25/arccontroller.env) rm -f ' + ARC_ENV + ' ;; esac',
    // Releases up to 2.113 wrote a plain file.
    'if grep -q libearcdtsx ' + ARC_ENV + ' 2>/dev/null; then rm -f ' + ARC_ENV + '; fi',
    'if dtsx_hooked; then systemctl restart arccontroller; fi',
    // The MAT bit needs the hook, so it goes off with it.
    'rm -f ' + EARC_MAT_FLAG,
    // rmdir: a TV with LG's own DTS has nothing else of ours in there.
    'dtsx_hooked || { rm -f ' + DTSX_LIB + ' ' + DTSX_ENV_FILE + ' ' + DTSX_STATE + '; rmdir ' + W25_DEST + ' 2>/dev/null; }'];
}
/* On webOS 5 to 24 Apply and Turn off move the hook that 2.113 or older put outside the app's
 * folder, where it would load at every start without the app. webOS 25 has its own way. All the
 * switches look in installed/dts25 once that exists, so nothing may stay behind. A failed
 * copy leaves it where it is. */
var DTSX_OLD_DIR = "/var/lib/webosbrew/dts25";
function dtsxMoveLines() {
  var dir = "$APPBASE/installed/dts25", old = DTSX_OLD_DIR;
  return [
    'if [ -f ' + old + '/rx-plays-dtshd ]; then mkdir -p "' + dir + '" && : > "' + dir + '/rx-plays-dtshd" && rm -f ' + old + '/rx-plays-dtshd; fi',
    'DTSX_KEEP=0; if grep -q ' + old + '/libearcdtsx.so ' + ARC_ENV + ' 2>/dev/null; then',
    '  if mkdir -p "' + dir + '" && cp -f "' + PAYLOAD_W25 + '/libearcdtsx.so" "' + dir + '/libearcdtsx.so.new" && mv -f "' + dir + '/libearcdtsx.so.new" "' + dir + '/libearcdtsx.so" &&',
    '     { [ ! -f ' + old + '/earc-mat ] || : > "' + dir + '/earc-mat"; } && echo "LD_PRELOAD=' + dir + '/libearcdtsx.so" > "' + dir + '/arccontroller.env" &&',
    '     rm -f ' + ARC_ENV + '.new && ln -s "' + dir + '/arccontroller.env" ' + ARC_ENV + '.new && mv -f ' + ARC_ENV + '.new ' + ARC_ENV + '; then',
    '    systemctl restart arccontroller',
    '  else DTSX_KEEP=1; rm -f ' + ARC_ENV + '.new; fi',
    'fi',
    '[ "$DTSX_KEEP" = 1 ] || rm -f ' + old + '/libearcdtsx.so ' + old + '/earc-mat ' + old + '/arccontroller.env',
    'rmdir ' + old + ' 2>/dev/null'
  ];
}
function dtsxSteps(on) {
  var lines = ["set -u", APPBASE_PRELUDE];
  if (on) {
    lines.push(DTSX_HOOKED_FN,
      'if ! systemctl show -p EnvironmentFiles arccontroller 2>/dev/null | grep -qF ' + ARC_ENV + '; then echo ERROR=unit',
      'elif [ -f ' + ARC_ENV + ' ] && ! grep -q libearcdtsx ' + ARC_ENV + '; then echo ERROR=other',
      'elif ! { mkdir -p ' + W25_DEST + ' ' + ARC_ENV.replace(/\/[^/]*$/, "") + ' && cp -f "' + PAYLOAD_W25 + '/libearcdtsx.so" ' + DTSX_LIB + '.new && mv -f ' + DTSX_LIB + '.new ' + DTSX_LIB +
        ' && echo LD_PRELOAD=' + DTSX_LIB + ' > ' + DTSX_ENV_FILE + ' && ln -sfn ' + DTSX_ENV_FILE + ' ' + ARC_ENV + '; }; then rm -f ' + DTSX_LIB + '.new; echo ERROR=write',
      'else',
      '  if ! dtsx_hooked; then rm -f ' + DTSX_STATE + '; systemctl restart arccontroller; fi',
      // The verdict says "waiting" until the receiver's capability data comes in.
      '  i=0; while [ "$i" -lt 10 ]; do case $(cat ' + DTSX_STATE + ' 2>/dev/null) in dtsx*|off:*) break ;; esac; i=$((i + 1)); sleep 1; done',
      '  if ! dtsx_hooked; then rm -f ' + ARC_ENV + '; systemctl restart arccontroller; echo ERROR=load; fi',
      'fi');
  } else {
    lines = lines.concat(dtsxOffLines());
  }
  return lines.concat(dtsxProbeLines(), ["exit 0"]).join("\n");
}

/* The MAT switch rides on the DTS:X hook, which checks the flag whenever arccontroller
 * reads the receiver's capability data. A restart makes it read that again. */
function earcMatSteps(on) {
  var lines = ["set -u", DTSX_HOOKED_FN];
  if (on) {
    lines.push('if ! dtsx_hooked; then echo ERROR=dtsx',
      'elif ! { mkdir -p ' + W25_DEST + ' && : > ' + EARC_MAT_FLAG + '; }; then echo ERROR=write');
  } else {
    lines.push('if ! rm -f ' + EARC_MAT_FLAG + '; then echo ERROR=write',
      'elif ! dtsx_hooked; then :');
  }
  lines.push('else',
    '  rm -f ' + DTSX_STATE + '; systemctl restart arccontroller',
    '  i=0; while [ "$i" -lt 10 ]; do case $(cat ' + DTSX_STATE + ' 2>/dev/null) in dtsx*|off:*) break ;; esac; i=$((i + 1)); sleep 1; done',
    'fi');
  return lines.concat(dtsxProbeLines(), ["exit 0"]).join("\n");
}

function earcMatSummary(want, kv) {
  if (kv.ERROR === "dtsx") return "Turn on DTS:X to the receiver first. This works through it.";
  if (kv.ERROR === "write") return "Could not write the setting on the TV.";
  if (!want) return "Off: HDMI devices get the receiver's own TrueHD entry again.";
  var state = kv.EARC_MAT_STATE || "";
  if (state.indexOf("mat ") === 0) return "On: HDMI devices can pick Dolby Atmos now. Restart the console if its menu doesn't change.";
  if (state.indexOf("mat:") === 0) return "On, but the receiver lists no TrueHD, so there is nothing to change.";
  return "On. It applies once an eARC receiver sends its capabilities.";
}

function dtsxSummary(want, kv) {
  switch (kv.ERROR) {
    case "unit": return "This TV's arccontroller reads no env file, so DTS:X can't be listed here.";
    case "other": return ARC_ENV + " on this TV isn't the app's, so it was left alone. Remove it, then turn this on.";
    case "write": return "Could not copy the library or write " + ARC_ENV + ".";
    case "load": return "arccontroller did not load the library, so it was turned back off.";
  }
  if (!want) return kv.DTSX_HOOKED === "1" ? "Could not turn it off. Press Turn off again." : "Off: the receiver's own list is used again.";
  var state = kv.DTSX_STATE || "";
  if (state.indexOf("dtsx") === 0) return "On: the receiver lists DTS:X now, so DTS:X goes to it unmixed.";
  if (state.indexOf("off:") === 0) {
    return kv.RX_PLAYS_DTSHD === "1"
      ? "On, but the receiver lists no DTS-HD, so there is no DTS:X bit to set. DTS-HD still goes to it because \"My receiver plays DTS-HD anyway\" is on."
      : "On, but the receiver lists no DTS-HD, so this adds no DTS:X bit. If it plays DTS-HD anyway, turn on \"My receiver plays DTS-HD anyway\" under Sound to your receiver.";
  }
  return "On. It applies once an eARC receiver sends its capabilities.";
}

module.exports = {
  dtsxProbeLines: dtsxProbeLines,
  addDtsxFields: addDtsxFields,
  dtsxOffLines: dtsxOffLines,
  dtsxMoveLines: dtsxMoveLines,
  dtsxSteps: dtsxSteps,
  dtsxSummary: dtsxSummary,
  earcMatSteps: earcMatSteps,
  earcMatSummary: earcMatSummary
};
