#!/bin/sh
# cx-dts-test.sh -- can a CX (webOS 5, firmware 04.64.00) send plain DTS to a receiver on ARC or optical?
#
# DTS Enabler's DTS-HD parts send a track without DTS-HD as its DTS core, packed in stereo PCM.
# No CX has played that yet, and a TV that changes those samples makes the receiver play LOUD
# NOISE. A C1 did after Dolby Atmos (#48), until LG's PCM renderer was told to leave them alone.
# So this first checks that the CX's renderer takes that order, and turns nothing on if not.
#
#   sh cx-dts-test.sh        check, turn it on for five minutes, turn it off again
#   sh cx-dts-test.sh stop   turn it off after a run that was cut short (DTS-HD goes off too)
#
# Run as root in a terminal, with DTS turned on in DTS Enabler, DTS-HD off, no video playing and
# the receiver at its lowest volume.
set -u

APP=/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler
[ -d "$APP" ] || APP=/usr/palm/applications/io.github.josippapez.dtsenabler
INIT=$APP/payload/4.4/init_4.4.sh
DIR=$APP/installed/dts25/4.4; [ -d "$APP/installed/cx" ] || DIR=/var/lib/webosbrew/dts25/4.4
RUN=/run/dts25
REN=/proc/aaudio/module/PCMREN_P0/status
SECONDS_TO_WATCH=${SECONDS_TO_WATCH:-300}

# An old busybox takes the seconds as -t SECS.
if timeout -t 1 true 2>/dev/null; then T='timeout -t'; else T='timeout'; fi
bounded() { # shellcheck disable=SC2086 # T is the command and its option
  $T "$@"; }
stop() { echo "STOPPED: $*"; echo "Nothing is turned on."; exit 1; }
off() {
  rm -f "$DIR/enabled" "$DIR/ddp-test"
  [ ! -f "$DIR/init_4.4.sh" ] || HD44=stop sh "$DIR/init_4.4.sh" </dev/null
}
ren_type() { bounded 2 sed -n 's/.*Param *: *metadata type *: *\([0-9]*\).*/\1/p' "$REN" 2>/dev/null | head -n 1; }
# Sets the type and reads it back.
ren_set() {
  echo "0x64040004 $1" > "$INST/cmd" || return 1
  for _ in 1 2 3; do [ "$(ren_type)" = "$1" ] && return 0; sleep 1; done
  return 1
}

[ "${1:-}" != stop ] || { off; echo "Turned off."; exit 0; }

[ "$(uname -r)" = 4.4.84-219.jcl4tvmr.6 ] || stop "this test is for a CX on firmware 04.64.00, this kernel is $(uname -r)"
[ -e /var/lib/webosbrew/init.d/restore_dts ] && [ -f "$INIT" ] || stop "turn on DTS in DTS Enabler first"
[ ! -e "$DIR/enabled" ] || stop "turn DTS-HD off in DTS Enabler first. If a run of this test was cut short: sh $0 stop"
SOUND=$(bounded 5 luna-send -n 1 luna://com.webos.settingsservice/getSystemSettings \
  '{"category":"sound","keys":["soundOutput","soundOutputDigital"]}' </dev/null 2>/dev/null | tr -d ' \t\r\n')
case "$SOUND" in *'"soundOutput":"external_arc"'*|*'"soundOutput":"external_optical"'*) ;;
  *) stop "the sound output is not HDMI ARC or optical" ;; esac
case "$SOUND" in *'"soundOutputDigital":"passThrough"'*) ;; *) stop "set Digital Sound Output to Pass Through first" ;; esac

# The renderer's instance is the one whose prop has the id its status shows.
WAS=$(ren_type)
ID=$(bounded 2 sed -n 's/.*](\([0-9]*\)).*/\1/p' "$REN" 2>/dev/null | head -n 1)
INST=
[ -z "$ID" ] || for d in /proc/aaudio/instances/*; do
  bounded 2 grep -qx "id=(int)$ID" "$d/prop" 2>/dev/null && { INST=$d; break; }
done
[ -n "$WAS" ] && [ -n "$INST" ] || stop "LG's PCM renderer was not found, so noise can't be ruled out"
# Types 0 and 1 both leave the samples alone, so a renderer already at 0 is tried with 1 first.
{ [ "$WAS" != 0 ] || ren_set 1; } && ren_set 0 ||
  stop "LG's PCM renderer did not take the order (type $WAS, now $(ren_type)), so noise can't be ruled out"
echo "LG's PCM renderer takes the order (type $WAS -> 0)."

echo "Turn the receiver to its LOWEST volume now and stop any video. Then press Enter."
read -r _ || { ren_set "$WAS"; stop "run this in a terminal"; }

finish() {
  trap - EXIT INT TERM HUP
  off
  # dtsdec may send for up to a second more.
  sleep 2
  [ "$(ren_type)" != 0 ] || ren_set "$WAS"
  echo "Turned off."
}
trap 'finish; exit 1' INT TERM HUP
trap finish EXIT

mkdir -p "$DIR" && echo 0 > "$DIR/ddp-test" && : > "$DIR/enabled" || exit 1
sh "$INIT" </dev/null
for _ in 1 2 3 4 5; do
  P=$(cat "$RUN/renderer.pid" 2>/dev/null) && [ -d "/proc/$P" ] && [ -f "$RUN/sound-output" ] && break
  P=; sleep 1
done
[ -f "$RUN/ddp-ok" ] || { echo "STOPPED: LG's audio libraries are not the ones of firmware 04.64.00."; exit 1; }
[ -n "$P" ] || { echo "STOPPED: the noise guard did not start. Update DTS Enabler first."; exit 1; }

echo
echo "NOW PLAY A FILM WITH PLAIN DTS (not DTS-HD) and raise the volume slowly."
echo "Noise: stop the film and press Ctrl+C. Otherwise note what the receiver shows: DTS, PCM or Dolby."
echo "Watching for $SECONDS_TO_WATCH seconds."
N=$(wc -l < "$RUN/lgroute.log" 2>/dev/null || echo 0)
LAST=; S=0
while [ "$S" -lt "$SECONDS_TO_WATCH" ]; do
  NOW=$(wc -l < "$RUN/lgroute.log" 2>/dev/null || echo 0)
  [ "$NOW" -ge "$N" ] || N=0
  [ "$NOW" -eq "$N" ] || { tail -n "$((NOW - N))" "$RUN/lgroute.log"; N=$NOW; }
  TYPE=$(ren_type)
  [ "$TYPE" = "$LAST" ] || { echo "$(date +%T) PCM renderer type ${TYPE:-unread}"; LAST=$TYPE; }
  sleep 1; S=$((S + 1))
done
