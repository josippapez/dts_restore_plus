#!/usr/bin/env bash
#
# run-lm21u-host.sh -- the LM21U dtsdec tests (lm21u-tests.sh) on a host build
# with AddressSanitizer and UndefinedBehaviorSanitizer: an invalid access, a
# leak or undefined behaviour in the plugin fails the run.
#
# build-lm21u.sh runs the same tests under qemu on the ARM binary that ships.
# This run is for what qemu cannot see. It uses the distribution's GStreamer
# (Debian 12: 1.22) and FFmpeg n4.4.4 built from the pin of build-lm21u.sh, in
# a container. Nothing is written outside it.
#
# Usage: sh run-lm21u-host.sh
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
RESTORE="$(cd "$HERE/.." && cd .. && pwd)"
CACHE="${CACHE:-$RESTORE/.gst116-src}"
IMAGE=dts-lm21u-host
FFMPEG_COMMIT=71fb6132637a2a430375c24afc381fff8b854fe7   # n4.4.4

if [ ! -d "$CACHE/FFmpeg/.git" ]; then
  mkdir -p "$CACHE"
  git -c advice.detachedHead=false clone -q --depth 1 -b n4.4.4 \
    https://github.com/FFmpeg/FFmpeg.git "$CACHE/FFmpeg"
fi
[ "$(git -C "$CACHE/FFmpeg" rev-parse HEAD)" = "$FFMPEG_COMMIT" ] \
  || { echo "ERROR: $CACHE/FFmpeg is not n4.4.4" >&2; exit 1; }

docker build -t "$IMAGE" -f - "$CACHE/FFmpeg" <<'DOCKERFILE_EOF'
FROM debian:12
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends \
      build-essential pkg-config python3 libgstreamer1.0-dev \
      libgstreamer-plugins-base1.0-dev gstreamer1.0-tools \
      gstreamer1.0-plugins-base gstreamer1.0-plugins-good \
 && rm -rf /var/lib/apt/lists/*
# One FFmpeg for the plugin (dca decoder, ac3_fixed encoder) and for the ffmpeg
# program the tests call.
COPY . /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --prefix=/opt/ffhost \
      --disable-everything --disable-autodetect --disable-doc --disable-asm \
      --disable-avdevice --disable-swscale --disable-postproc --disable-network \
      --disable-ffplay --disable-ffprobe --disable-pthreads \
      --enable-static --disable-shared --enable-pic \
      --enable-decoder=dca,ac3,pcm_s16le --enable-encoder=dca,ac3_fixed,pcm_s16le \
      --enable-demuxer=mov,dts,dtshd,ac3,pcm_s16le --enable-muxer=dts,pcm_s16le \
      --enable-parser=dca,ac3 --enable-bsf=dca_core --enable-protocol=file \
      --enable-filter=aresample,aformat,anull >/dev/null \
 && make -j"$(nproc)" install >/dev/null \
 && rm -rf /src/FFmpeg
DOCKERFILE_EOF

docker run --rm -i \
  -v "$RESTORE/src/gst116":/work:ro \
  -v "$HERE":/test:ro \
  -v "$RESTORE/testfiles":/testfiles:ro \
  "$IMAGE" /bin/bash -euo pipefail -s <<'CONTAINER_EOF'
echo "=== LM21U dtsdec, host build with ASan and UBSan ==="
echo "GStreamer $(pkg-config --modversion gstreamer-1.0), $(gcc --version | head -1)"
CF=$(pkg-config --cflags gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
LB=$(pkg-config --libs gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
SAN="-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined"
mkdir -p /tmp/plugins
gcc -shared -fPIC $SAN -Wall -Wextra -Wno-unused-parameter \
  -DVERSION='"host"' -DPACKAGE='"gst-plugins-bad"' -DGST_PACKAGE_NAME='"host test"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/opt/ffhost/include $CF -o /tmp/plugins/libgstdtsdec.so /work/gstdtsdeclm21u.c \
  /opt/ffhost/lib/libavcodec.a /opt/ffhost/lib/libavutil.a $LB -lm \
  -Wl,--exclude-libs,ALL -Wl,--no-undefined
gcc -shared -fPIC $SAN -Wall -Wextra -Wno-unused-parameter $CF \
  -o /tmp/plugins/libgstlmfakesink.so /test/gstlmfakesink.c $LB
gcc $SAN -Wall -Wextra $CF -o /tmp/test-lm21u-seek /test/test-lm21u-seek.c $LB

# gst-launch is not built with ASan: its runtime has to come first.
ASAN=$(gcc -print-file-name=libasan.so)
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=0:exitcode=97
# Only leaks with the plugin or its FFmpeg on the stack count: GLib and
# GStreamer keep their type system and their registry for the life of the
# process, and gst-launch does not free all it made.
printf 'leak:libglib\nleak:libgobject\nleak:libgstreamer\nleak:libgstbase\nleak:libgio\nleak:gst-launch\nleak:gst-inspect\nleak:libgstcoreelements\nleak:libgstisomp4\n' > /tmp/lsan.supp
export LSAN_OPTIONS=suppressions=/tmp/lsan.supp:print_suppressions=0
export G_SLICE=always-malloc G_DEBUG=fatal-criticals
export GST_PLUGIN_PATH=/tmp/plugins GST_REGISTRY=/tmp/registry.bin GST_REGISTRY_FORK=no
export GST_LAUNCH="env LD_PRELOAD=$ASAN gst-launch-1.0"
export GST_INSPECT="env LD_PRELOAD=$ASAN gst-inspect-1.0"
export SEEK=/tmp/test-lm21u-seek
export FFMPEG=/opt/ffhost/bin/ffmpeg TESTFILES=/testfiles T=/tmp/lm21u
bash /test/lm21u-tests.sh

# The sanitizer is live in this setup: a plugin built to read past its frame
# must fail the first bitstream test.
mkdir -p /tmp/bad/src /tmp/bad/plugins
cp /work/gstdtsdec116.c /work/gstdtsdeclm21u.c /tmp/bad/src/
sed -i 's/memcpy (map.data + LM_HEADER, payload, size);/memcpy (map.data + LM_HEADER, payload, size + 64);/' /tmp/bad/src/gstdtsdeclm21u.c
! cmp -s /work/gstdtsdeclm21u.c /tmp/bad/src/gstdtsdeclm21u.c || { echo "ERROR: the overrun was not planted"; exit 1; }
gcc -shared -fPIC $SAN -Wno-unused-parameter \
  -DVERSION='"host"' -DPACKAGE='"gst-plugins-bad"' -DGST_PACKAGE_NAME='"host test"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/opt/ffhost/include $CF -o /tmp/bad/plugins/libgstdtsdec.so /tmp/bad/src/gstdtsdeclm21u.c \
  /opt/ffhost/lib/libavcodec.a /opt/ffhost/lib/libavutil.a $LB -lm -Wl,--exclude-libs,ALL
cp /tmp/plugins/libgstlmfakesink.so /tmp/bad/plugins/
if GST_PLUGIN_PATH=/tmp/bad/plugins GST_REGISTRY=/tmp/bad/registry.bin TESTS=t2 \
     bash /test/lm21u-tests.sh > /tmp/bad/log 2>&1; then
  echo "ERROR: a 64-byte overrun passed"; exit 1
fi
grep -q "AddressSanitizer" /tmp/bad/log || { echo "ERROR: the overrun failed for another reason"; tail -n 8 /tmp/bad/log; exit 1; }
echo "a planted 64-byte overrun -> $(grep -m1 -o 'AddressSanitizer: [a-z-]*' /tmp/bad/log), t2 fails"
echo; echo "HOST TESTS PASSED (ASan + UBSan)"
CONTAINER_EOF
