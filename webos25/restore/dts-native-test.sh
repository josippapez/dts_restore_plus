#!/bin/sh
# dts-native-test.sh -- can this webOS 23 OLED C2, G2 or CS send DTS itself to an eARC receiver?
#
# These TVs decode DTS with LG's own decoder, which also hands the untouched DTS to LG's eARC
# output. LG picks PCM there because its short list of what the receiver takes leaves DTS out
# (arccontroller drops it unless tv.model.edidType names dts). This adds the DTS types from LG's
# long list to the short one, shows what LG sends for three minutes, then puts the list back.
#
# Nothing is written to the TV, and a restart also undoes it. Run as root with a DTS file ready
# and the volume low.
set -u

AUDIO=luna://com.webos.service.audiooutput/quality/setSettings
STATE=luna://com.webos.service.arccontroller/getARCState
SECONDS_TO_WATCH=${SECONDS_TO_WATCH:-180}
STEP=${STEP:-3}

stop() { echo "STOPPED: $*"; echo "Nothing was changed."; exit 1; }
luna() { timeout 5 luna-send -n 1 -w 3000 "$1" "$2" </dev/null 2>/dev/null | tr -d '\r\n\t'; }
control() { timeout 5 amixer -c0 cget name="$1" 2>/dev/null </dev/null | sed -n 's/.*: values=//p'; }
list() { printf '%s' "$2" | sed -n 's/.*"'"$1"'" *: *\(\[[^]]*\]\).*/\1/p'; }
send() { luna "$AUDIO" "{\"category\":\"external_arc\",\"value\":$1}"; }

WEBOS=$(nyx-cmd OSInfo query webos_release 2>/dev/null | head -n1)
echo "webOS $WEBOS, firmware $(nyx-cmd OSInfo query webos_manufacturing_version 2>/dev/null | head -n1), $(nyx-cmd DeviceInfo query product_id 2>/dev/null | head -n1)"
case "$WEBOS" in 8.*) ;; *) stop "this test is for webOS 23 (8.x) only" ;; esac
APP=/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler
{ [ ! -e "$APP/installed/c2/multich.on" ] && [ ! -e /var/lib/webosbrew/dtsenabler/c2/multich.on ]; } ||
  stop "turn off '5.1 when the TV decodes' in DTS Enabler and restart the TV first"

SOUND=$(luna luna://com.webos.settingsservice/getSystemSettings '{"category":"sound","keys":["soundOutput","soundOutputDigital"]}')
case "$SOUND" in *external_arc*) ;; *) stop "the sound output is not HDMI ARC or eARC" ;; esac
case "$SOUND" in *passThrough*) ;; *) stop "set Digital Sound Output to Pass Through first" ;; esac
[ "$(control 'Sndout EARC OnOff')" = 1 ] || stop "eARC is not on"

NOW=$(luna "$STATE" '{}')
SHORT=$(list earcCapability "$NOW")
LONG=$(list advancedEarcCapability "$NOW")
[ -n "$SHORT" ] && [ -n "$LONG" ] || stop "LG's eARC state could not be read: $(printf '%s' "$NOW" | cut -c1-200)"
echo "LG lets the receiver have: $SHORT"
ADD=
for t in DTS DTSHD DTSHD_MA DTSX_P1; do
  case "$SHORT" in *"\"$t\""*) continue ;; esac
  case "$LONG" in *"\"$t\""*) ADD="$ADD\"$t\"," ;; esac
done
[ -n "$ADD" ] || stop "there is no DTS type to add. The receiver says it takes: $LONG"

# What LG's own service passes on is this reply without the two fields that belong to the call.
OLD=$(printf '%s' "$NOW" | sed 's/"returnValue" *: *[a-z]* *,*//; s/"subscribed" *: *[a-z]* *,*//; s/, *}$/}/')
NEW=$(printf '%s' "$OLD" | sed "s/\"earcCapability\" *: *\[ */&$ADD/; s/, *\]/]/g")

restore() {
  trap - EXIT INT TERM HUP
  echo "Putting LG's list back: $(send "$OLD")"
}
trap 'restore; exit 1' INT TERM HUP
trap restore EXIT

echo "Adding: ${ADD%,}"
ANSWER=$(send "$NEW")
echo "LG answered: $ANSWER"
case "$ANSWER" in *'"returnValue":true'*|*'"returnValue": true'*) ;; *) echo "LG refused it, so this route does not work on this TV."; exit 1 ;; esac

echo
echo "NOW PLAY A DTS FILE, volume low. Look at the receiver's display. Then try a DTS-HD MA file."
echo "Watching for $SECONDS_TO_WATCH seconds. Second number: 1 = PCM, 4 = DTS, 8 = DTS-HD, 10 = DTS-HD MA, 11 = DTS:X."
LAST= T=0
while [ "$T" -lt "$SECONDS_TO_WATCH" ]; do
  OUT="$(control 'Sndout EARC Outputtype')  $(grep -o -E '(OutputCodec|Mix_option|Underflow)=[^ ]*' /proc/lgtv-driver/audio/sndout 2>/dev/null | tr '\n' ' ')"
  # Underflow counts up by itself.
  KEY=$(printf '%s' "$OUT" | sed 's/Underflow=[0-9]*//g')
  [ "$KEY" = "$LAST" ] || { echo "$(date +%T)  $OUT"; LAST=$KEY; }
  sleep "$STEP"; T=$((T + STEP))
done
echo "LG lets the receiver have: $(list earcCapability "$(luna "$STATE" '{}')")"
