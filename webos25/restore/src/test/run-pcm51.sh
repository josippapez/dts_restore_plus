#!/bin/sh
# Host tests of ../gst118/ (Linux, GStreamer, FFmpeg). run-tests.sh runs it.
# usage: run-pcm51.sh [dts] [truehd] [send]
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
CC="${CC:-cc}"
FLAGS="$(pkg-config --cflags --libs gstreamer-audio-1.0 gstreamer-base-1.0 libavformat libavcodec libavutil)"
tone="sine=f=300:d=4,aformat=sample_rates=48000:channel_layouts=stereo"
# truehddec51 has the route to the receiver in it, with webOS 23's settings in every file.
SEND="-include $HERE/../gst118/lgroute-webos23.h"
one() {
  mkdir "$WORK/$1"
  route=
  [ "$2" = DTS ] || route="$SEND $HERE/../gst118/lgroute-webos23.c $HERE/../lgroute-delay.c"
  # shellcheck disable=SC2086
  $CC -std=gnu11 -g -O1 -fsanitize=address,undefined -Wall -Wextra -Werror -Wno-unused-parameter \
    -Wno-deprecated-declarations -Wno-sign-compare \
    -DPCM51_"$2" -DVERSION='"test"' -DPACKAGE='"test"' -DGST_PACKAGE_NAME='"test"' \
    -DGST_PACKAGE_ORIGIN='"test"' -DPCM51_LOG="\"$WORK/$1/log\"" -DPCM51_TEST="\"$WORK/$1/earc\"" \
    -DLUNA_SEND="\"$WORK/$1/luna-send\"" -DPCM51_POLL_US=30000 -DPCM51_SETTLE_US=300000 \
    -DPCM51_STALL_US=1000000 -I"$HERE/.." -o "$WORK/$1/test" "$HERE/test-pcm51dec.c" "$HERE/../lgroute-control.c" $route $FLAGS -lm
  ffmpeg -v error -y -f lavfi -i "$tone" -c:a "$4" -strict -2 "$WORK/$1/stereo.mkv"
  export G_DEBUG=fatal-criticals ASAN_OPTIONS=detect_leaks=0
  "$WORK/$1/test" "$WORK/$1" "$3" "$WORK/$1/stereo.mkv" -scom.webos.pipeline._test
  "$WORK/$1/test" "$WORK/$1" "$3" "$WORK/$1/stereo.mkv"
  OLD_SINK=1 "$WORK/$1/test" "$WORK/$1" "$3" "$WORK/$1/stereo.mkv" -scom.webos.pipeline._test
}
# Send TrueHD to the receiver, against a stand-in for a CS. One scenario, with paths of its own.
scenario() {
  dir="$WORK/send/$1"
  mkdir "$dir"
  test_flags="-std=gnu11 -g -O1 -fsanitize=address,undefined -Wall -Wextra -Werror -Wno-unused-parameter
      -Wno-deprecated-declarations -Wno-sign-compare $SEND"
  n="$1"
  set -- -DVERSION='"test"' -DPACKAGE='"test"' -DGST_PACKAGE_NAME='"test"' -DGST_PACKAGE_ORIGIN='"test"' \
    -DPCM51_TRUEHD -DLUNA_SEND="\"$dir/luna-send\"" -DPCM51_LOG="\"$dir/log\"" \
    -DPCM51_TEST="\"$dir/earc\"" -DPCM51_POLL_US=30000 -DPCM51_SETTLE_US=300000 \
    -DLGROUTE_RUN="\"$dir/run\"" -DLGROUTE_INSTANCES="\"$dir/run/instances\"" \
    -DLGROUTE_AREN="\"$dir/run/aren0\"" -DLGROUTE_SNDOUT="\"$dir/run/sndout\""
  # shellcheck disable=SC2086
  $CC $test_flags "$@" -Dioctl=test_ioctl -Dgst_plugin_feature_get_plugin=test_feature_plugin \
    -Dgst_plugin_get_filename=test_plugin_filename -I"$HERE/.." -c -o "$dir/route.o" \
    "$HERE/../gst118/lgroute-webos23.c" $FLAGS
  # shellcheck disable=SC2086
  $CC $test_flags "$@" -I"$HERE/.." -o "$dir/test" "$HERE/test-truehd-send.c" "$dir/route.o" $FLAGS -lm
  G_DEBUG=fatal-criticals ASAN_OPTIONS=detect_leaks=0 \
    "$dir/test" "$dir" "$WORK/send/clip.thd" "$n" -scom.webos.pipeline._test
}
send() {
  mkdir "$WORK/send"
  ffmpeg -v error -y -f lavfi -i "aevalsrc=0.2*sin(440*2*PI*t)|0.2*sin(550*2*PI*t)|0.1*random(0)|0.2*sin(60*2*PI*t)|0.1*random(1)|0.2*sin(660*2*PI*t):c=5.1:s=48000:d=6" \
    -c:a truehd -strict -2 -f truehd "$WORK/send/clip.thd" </dev/null
  all scenario "$WORK/send" 1 2 3 4 5
}
# all FUNCTION LOG_DIR ARG...: the function with each argument, at the same time.
all() {
  what="$1" logs="$2" bad=0
  shift 2
  for x in "$@"; do
    ( set -e; "$what" "$x" ) > "$logs/$x.log" 2>&1 &
    echo $! > "$logs/$x.pid"
  done
  for x in "$@"; do
    wait "$(cat "$logs/$x.pid")" || bad=1
    echo "--- $x"; cat "$logs/$x.log"
  done
  return "$bad"
}
part() {
  case "$1" in
    dts) one dts DTS "$HERE/../../testfiles/DTS-in-mp4.mp4" dca ;;
    truehd) one truehd TRUEHD "$HERE/../../testfiles/TrueHD-5.1.mkv" truehd ;;
    send) send ;;
    *) echo "no such part: $1" >&2; return 2 ;;
  esac
}
# All parts at once, or the ones named.
[ "$#" -gt 0 ] || set -- dts truehd send
all part "$WORK" "$@"
