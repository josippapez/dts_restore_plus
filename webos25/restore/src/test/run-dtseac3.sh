#!/bin/sh
# Host test of ../gst114/gstdtseac3.c (Linux, GStreamer, FFmpeg). run-tests.sh runs it.
set -eu
exec </dev/null # ffmpeg reads stdin, which in Docker is the script that runs the tests
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT
CC="${CC:-cc}"
noise() { echo "anoisesrc=d=30:r=48000:c=pink:a=0.4:s=$1,volume='0.05+0.95*lt(mod(t*t*0.37+t\\,1.0)\\,0.25)':eval=frame[n$1];"; }
join="$(noise 1)$(noise 2)$(noise 3)$(noise 4)$(noise 5)$(noise 6)[n4]lowpass=f=80,volume=3[l4];"
ffmpeg -v error -y -filter_complex "${join}[n1][n2][n3][l4][n5][n6]join=inputs=6:channel_layout=5.1(side)[o]" \
  -map '[o]' -c:a dca -strict -2 -b:a 1509k -f dts "$WORK/noise.dts"
ffmpeg -v error -y -f lavfi -i "sine=f=300:d=4:r=44100[l];sine=f=700:d=4:r=44100[r];[l][r]join=channel_layout=stereo" \
  -c:a dca -strict -2 -b:a 755k -f dts "$WORK/stereo.dts"
ffmpeg -v error -y -f lavfi -i "sine=f=300:d=4:r=48000" -c:a dca -strict -2 -b:a 755k -f dts "$WORK/mono.dts"
ffmpeg -v error -y -i "$HERE/../../testfiles/DTS-HD-MA-5.1.ts" -map 0:a:0 -c copy -f dts "$WORK/hdma.dts"
# shellcheck disable=SC2046
$CC -std=gnu11 -g -O1 ${SANITIZE--fsanitize=address,undefined} -Wall -Wextra -Werror -Wno-unused-parameter \
  -Wno-deprecated-declarations -DVERSION='"test"' -DPACKAGE='"test"' -DGST_PACKAGE_NAME='"test"' \
  -DGST_PACKAGE_ORIGIN='"test"' -o "$WORK/test" "$HERE/test-dtseac3.c" \
  $(pkg-config --cflags --libs gstreamer-1.0 libavcodec libavutil libswresample) -lm
export G_DEBUG=fatal-criticals ASAN_OPTIONS=detect_leaks=0 GST_REGISTRY="$WORK/registry.bin"
"$WORK/test" "$WORK/noise.dts" "$WORK/stereo.dts" "$WORK/mono.dts" "$WORK/hdma.dts" "$@"
