#!/bin/sh
# cx-dts-test.sh -- can a CX (webOS 5, firmware 04.64.00) send plain DTS to a receiver on ARC or optical?
#
# DTS Enabler's DTS-HD parts send a track without DTS-HD as its DTS core, packed in stereo PCM.
# No CX has played that yet, and a TV that changes those samples makes the receiver play LOUD
# NOISE. A C1 did after Dolby Atmos (#48), until LG's PCM renderer was told to leave them alone.
# The noise guard gives that order at every start, and without it the DTS is decoded. So this first
# checks that the CX has the renderer, and turns nothing on if not.
# Never read a status, lstatus or prop file below /proc/aaudio, here or by hand: that makes the
# audio DSP print, which has crashed one.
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

[ "${1:-}" != stop ] || { off; echo "Turned off."; exit 0; }

[ "$(uname -r)" = 4.4.84-219.jcl4tvmr.6 ] || stop "this test is for a CX on firmware 04.64.00, this kernel is $(uname -r)"
[ -e /var/lib/webosbrew/init.d/restore_dts ] && [ -f "$INIT" ] || stop "turn on DTS in DTS Enabler first"
[ ! -e "$DIR/enabled" ] || stop "turn DTS-HD off in DTS Enabler first. If a run of this test was cut short: sh $0 stop"
SOUND=$(bounded 5 luna-send -n 1 luna://com.webos.settingsservice/getSystemSettings \
  '{"category":"sound","keys":["soundOutput","soundOutputDigital"]}' </dev/null 2>/dev/null | tr -d ' \t\r\n')
case "$SOUND" in *'"soundOutput":"external_arc"'*|*'"soundOutput":"external_optical"'*) ;;
  *) stop "the sound output is not HDMI ARC or optical" ;; esac
case "$SOUND" in *'"soundOutputDigital":"passThrough"'*) ;; *) stop "set Digital Sound Output to Pass Through first" ;; esac

INST=
for d in /proc/aaudio/processors/dsp1/PCMREN_P0/*/; do [ -f "${d}cmd" ] && INST=$d; done
[ -n "$INST" ] || stop "LG's PCM renderer was not found, so noise can't be ruled out"
grep -q renderer-ok "$INIT" || stop "this app has an older noise guard. Update DTS Enabler first"
echo "LG's PCM renderer is there."

echo "Turn the receiver to its LOWEST volume now and stop any video. Then press Enter."
read -r _ || stop "run this in a terminal"

finish() {
  trap - EXIT INT TERM HUP
  off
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
S=0
while [ "$S" -lt "$SECONDS_TO_WATCH" ]; do
  NOW=$(wc -l < "$RUN/lgroute.log" 2>/dev/null || echo 0)
  [ "$NOW" -ge "$N" ] || N=0
  [ "$NOW" -eq "$N" ] || { tail -n "$((NOW - N))" "$RUN/lgroute.log"; N=$NOW; }
  sleep 1; S=$((S + 1))
done
