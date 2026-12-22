#!/bin/sh
# Host test of ../gst118/gstpcm51dec.c (Linux, GStreamer, FFmpeg). run-tests.sh runs it.
set -eu
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
CC="${CC:-cc}"
FLAGS="$(pkg-config --cflags --libs gstreamer-audio-1.0 gstreamer-base-1.0 libavformat libavcodec libavutil)"
tone="sine=f=300:d=4,aformat=sample_rates=48000:channel_layouts=stereo"
one() {
  mkdir "$WORK/$1"
  # shellcheck disable=SC2086
  $CC -std=gnu11 -g -O1 -fsanitize=address,undefined -Wall -Wextra -Werror -Wno-unused-parameter \
    -Wno-deprecated-declarations -Wno-sign-compare \
    -DPCM51_"$2" -DVERSION='"test"' -DPACKAGE='"test"' -DGST_PACKAGE_NAME='"test"' \
    -DGST_PACKAGE_ORIGIN='"test"' -DPCM51_LOG="\"$WORK/$1/log\"" -DPCM51_TEST="\"$WORK/$1/earc\"" \
    -DLUNA_SEND="\"$WORK/$1/luna-send\"" -DPCM51_POLL_US=30000 -DPCM51_SETTLE_US=300000 \
    -I"$HERE/.." -o "$WORK/$1/test" "$HERE/test-pcm51dec.c" "$HERE/../lgroute-control.c" $FLAGS -lm
  ffmpeg -v error -y -f lavfi -i "$tone" -c:a "$4" -strict -2 "$WORK/$1/stereo.mkv"
  export G_DEBUG=fatal-criticals ASAN_OPTIONS=detect_leaks=0
  "$WORK/$1/test" "$WORK/$1" "$3" "$WORK/$1/stereo.mkv" -scom.webos.pipeline._test
  "$WORK/$1/test" "$WORK/$1" "$3" "$WORK/$1/stereo.mkv"
  OLD_SINK=1 "$WORK/$1/test" "$WORK/$1" "$3" "$WORK/$1/stereo.mkv" -scom.webos.pipeline._test
}
one dts DTS "$HERE/../../testfiles/DTS-in-mp4.mp4" dca > "$WORK/dts.log" 2>&1 & dts=$!
one truehd TRUEHD "$HERE/../../testfiles/TrueHD-5.1.mkv" truehd > "$WORK/truehd.log" 2>&1 & thd=$!
r=0
wait $dts || r=1
echo "--- DTS"; cat "$WORK/dts.log"
wait $thd || r=1
echo "--- TrueHD"; cat "$WORK/truehd.log"
exit $r
