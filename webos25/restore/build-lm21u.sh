#!/usr/bin/env bash
#
# build-lm21u.sh — Cross-build the `dtsdec` plugin for LG webOS 6 TVs with the
# LM21U chip (MediaTek MT5889: B1, QNED91 and their kin of 2021), and test it
# under qemu.
#
# On these TVs the C1/G1 plugin's IEC 61937 bursts in PCM are noise at the
# receiver. This plugin (src/gst116/gstdtsdeclm21u.c, which includes the C1
# source gstdtsdec116.c unchanged) hands LG's own sink a bitstream instead: the
# DTS frame itself, or the DTS core encoded again as Dolby Digital. See that
# file for the form.
#
# Target ABI: the C1's. ELF32 ARM, EABI5 soft-float (e_flags 0x05000200),
# GStreamer 1.16.2. The toolchain, the sysroot and their pins are those of
# build-gst116.sh, and the image is built from the same steps up to its first
# FFmpeg, so a container engine that caches layers shares them.
#
# FFmpeg n4.4.4, static and --exclude-libs (no exported av_* symbols): the dca
# decoder and the fixed-point AC-3 encoder. Dolby Digital is made without any
# floating point: the dca decoder's fixed-point core filters feed 32-bit planes
# to ac3_fixed.
#
# The tests (src/test/lm21u-tests.sh) need a host ffmpeg to make reference
# streams and to decode the Dolby Digital back. The image builds one from the
# same FFmpeg tree. It is never shipped.
#
# Output in webos25/restore/lm21u-out/:
#   libgstdtsdec.so     the plugin
#   BUILD-REPORT.txt    ELF header, NEEDED, max GLIBC, exports, qemu results,
#                       the proof that the tests fail on broken code, CPU cost
#
# Usage: ./build-lm21u.sh            build + checks + qemu tests
#        SKIP_TESTS=1 ./build-lm21u.sh
#        SKIP_MUTANTS=1 ./build-lm21u.sh   tests, without the broken builds
#
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${OUT:-$HERE/lm21u-out}"
CACHE="${CACHE:-$HERE/.gst116-src}"
IMAGE=dts-lm21u-build
# A plugin must not need a newer glibc than this. The TV has 2.28.
GLIBC_CEILING="${GLIBC_CEILING:-2.17}"
mkdir -p "$OUT" "$CACHE"

# --- 1. sources at pinned commits (host side) ---------------------------------
# name  repository                                tag        commit
PINS='
glib              https://github.com/GNOME/glib.git                 2.58.3  f2d1128ffae0de87680e411fb62ccfccafed6b1c
gstreamer         https://github.com/GStreamer/gstreamer.git        1.16.2  129493687793cbc109d6211bb0e465218e383e9d
gst-plugins-base  https://github.com/GStreamer/gst-plugins-base.git 1.16.2  9d3581b2e6f12f0b7e790d1ebb63b90cf5b1ef4e
gst-plugins-good  https://github.com/GStreamer/gst-plugins-good.git 1.16.2  ce0723527aa37d5f4d19ef8021c0b2eb8f83b08d
FFmpeg            https://github.com/FFmpeg/FFmpeg.git              n4.4.4  71fb6132637a2a430375c24afc381fff8b854fe7
zlib              https://github.com/madler/zlib.git                v1.3.1  51b7f2abdade71cd9bb0e7a373ef2610ec6f9daf
libffi            https://github.com/libffi/libffi.git              v3.3    5dcb741f1544c5e18c9dbf96aeb8b61cc556a616
meson             https://github.com/mesonbuild/meson.git           0.53.2  156e066199bcc44523edec43b4f98a56a5de3a29
'
echo "$PINS" | while read -r name url tag commit; do
  [ -n "$name" ] || continue
  if [ ! -d "$CACHE/$name/.git" ]; then
    echo "--- fetching $name $tag"
    git -c advice.detachedHead=false clone -q --depth 1 -b "$tag" "$url" "$CACHE/$name"
  fi
  got=$(git -C "$CACHE/$name" rev-parse HEAD)
  if [ "$got" != "$commit" ]; then
    echo "ERROR: $name $tag is $got, expected $commit" >&2
    exit 1
  fi
done

# --- 2. toolchain + 1.16.2 sysroot + static FFmpeg (cached image) -------------
docker build -t "$IMAGE" -f - "$CACHE" <<'DOCKERFILE_EOF'
FROM ubuntu:18.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update -qq \
 && apt-get install -y -qq --no-install-recommends \
      gcc g++ gcc-arm-linux-gnueabi g++-arm-linux-gnueabi libc6-dev-armel-cross \
      binutils-arm-linux-gnueabi python3 python3-setuptools ninja-build pkg-config make \
      autoconf automake libtool libltdl-dev texinfo bison flex gettext qemu-user file \
 && rm -rf /var/lib/apt/lists/*

ENV P=/opt/sr
ENV PKG_CONFIG_LIBDIR=/opt/sr/lib/pkgconfig
ENV ARMFLAGS="-march=armv7-a -mfloat-abi=soft -O2"
RUN printf '%s\n' "[binaries]" "c = 'arm-linux-gnueabi-gcc'" \
      "cpp = 'arm-linux-gnueabi-g++'" "ar = 'arm-linux-gnueabi-ar'" \
      "strip = 'arm-linux-gnueabi-strip'" "pkgconfig = 'pkg-config'" \
      "exe_wrapper = ['qemu-arm', '-L', '/usr/arm-linux-gnueabi']" \
      "[properties]" "needs_exe_wrapper = true" \
      "c_args = ['-march=armv7-a', '-mfloat-abi=soft', '-O2']" \
      "[host_machine]" "system = 'linux'" "cpu_family = 'arm'" \
      "cpu = 'armv7'" "endian = 'little'" > /opt/armel.cross
ENV MESON="python3 /src/meson/meson.py"
# q: run a build step quietly, but show the tail of its log if it fails.
RUN printf '%s\n' '#!/bin/sh' 'L=$(mktemp)' '"$@" >"$L" 2>&1 && exit 0' \
      'r=$?; tail -n 40 "$L"; exit $r' > /usr/local/bin/q && chmod +x /usr/local/bin/q

COPY zlib /src/zlib
RUN cd /src/zlib && CC=arm-linux-gnueabi-gcc AR=arm-linux-gnueabi-ar \
      RANLIB=arm-linux-gnueabi-ranlib CFLAGS="$ARMFLAGS -fPIC" \
      ./configure --prefix=$P >/dev/null && make -j"$(nproc)" install >/dev/null

COPY libffi /src/libffi
RUN cd /src/libffi && ./autogen.sh >/dev/null 2>&1 \
 && ./configure --host=arm-linux-gnueabi --prefix=$P --libdir=$P/lib \
      --disable-docs CFLAGS="$ARMFLAGS" >/dev/null \
 && make -j"$(nproc)" >/dev/null 2>&1 && make install >/dev/null 2>&1 \
 && test -f $P/lib/libffi.so

COPY meson /src/meson
COPY glib /src/glib
RUN cd /src/glib && rm -rf subprojects/libffi \
 && q $MESON b --cross-file /opt/armel.cross --prefix=$P --libdir=lib \
      --buildtype=release -Dlibmount=false -Dselinux=false -Dxattr=false \
      -Dinternal_pcre=true -Dman=false -Dgtk_doc=false -Dfam=false \
      -Diconv=libc \
 && q ninja -C b install

# glib-mkenums/glib-genmarshal are arch-independent Python scripts.
ENV PATH=/opt/sr/bin:$PATH
COPY gstreamer /src/gstreamer
RUN cd /src/gstreamer && q $MESON b --cross-file /opt/armel.cross --prefix=$P \
      --libdir=lib --buildtype=release -Dtests=disabled -Dexamples=disabled \
      -Dbenchmarks=disabled -Dgtk_doc=disabled -Dintrospection=disabled \
      -Dlibunwind=disabled -Dlibdw=disabled -Dbash-completion=disabled \
      -Dcheck=disabled -Dnls=disabled \
 && q ninja -C b install

COPY gst-plugins-base /src/gst-plugins-base
RUN cd /src/gst-plugins-base && q $MESON b --cross-file /opt/armel.cross \
      --prefix=$P --libdir=lib --buildtype=release -Dauto_features=disabled \
      -Dtests=disabled -Dexamples=disabled -Dgl=disabled \
      -Dintrospection=disabled -Dorc=disabled -Dnls=disabled -Dtools=disabled \
      -Dgtk_doc=disabled -Daudioconvert=enabled -Dplayback=enabled \
      -Dtypefind=enabled \
 && q ninja -C b install

# Test-only: qtdemux + matroskademux 1.16.2, to feed the plugin under qemu
# exactly as LG's upstream-derived demuxers would.
COPY gst-plugins-good /src/gst-plugins-good
RUN cd /src/gst-plugins-good && q $MESON b --cross-file /opt/armel.cross \
      --prefix=$P --libdir=lib --buildtype=release -Dauto_features=disabled \
      -Disomp4=enabled -Dmatroska=enabled -Daudioparsers=enabled -Dtests=disabled -Dexamples=disabled \
      -Dorc=disabled -Dnls=disabled -Dgtk_doc=disabled \
 && q ninja -C b install

# Static FFmpeg: dca decoder only. The configure line, prefix included, is
# embedded in the binary: keep /opt/ffdca.
COPY FFmpeg /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --cross-prefix=arm-linux-gnueabi- \
      --enable-cross-compile --arch=arm --cpu=armv7-a --target-os=linux \
      --prefix=/opt/ffdca --extra-cflags="-mfloat-abi=soft" \
      --disable-everything --enable-decoder=dca --disable-avformat \
      --disable-avfilter --disable-swresample --disable-swscale \
      --disable-avdevice --disable-postproc --disable-network \
      --disable-programs --disable-doc --disable-autodetect \
      --disable-pthreads --disable-asm \
      --enable-static --disable-shared --enable-pic >/dev/null \
 && { grep -q "CONFIG_DCA_DECODER 1" config.h \
      || { echo "ERROR: FFmpeg configured without the dca decoder"; exit 1; }; } \
 && make -j"$(nproc)" install >/dev/null \
 && rm -rf /src/FFmpeg

# The plugin's FFmpeg: the dca decoder and the fixed-point AC-3 encoder. The
# configure line, prefix included, is embedded in the binary: keep /opt/fflm.
COPY FFmpeg /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --cross-prefix=arm-linux-gnueabi- \
      --enable-cross-compile --arch=arm --cpu=armv7-a --target-os=linux \
      --prefix=/opt/fflm --extra-cflags="-mfloat-abi=soft" \
      --disable-everything --enable-decoder=dca --enable-encoder=ac3_fixed \
      --disable-avformat \
      --disable-avfilter --disable-swresample --disable-swscale \
      --disable-avdevice --disable-postproc --disable-network \
      --disable-programs --disable-doc --disable-autodetect \
      --disable-pthreads --disable-asm \
      --enable-static --disable-shared --enable-pic >/dev/null \
 && { grep -q "CONFIG_DCA_DECODER 1" config.h && grep -q "CONFIG_AC3_FIXED_ENCODER 1" config.h \
      || { echo "ERROR: FFmpeg configured without the dca decoder and the ac3_fixed encoder"; exit 1; }; } \
 && make -j"$(nproc)" install >/dev/null \
 && rm -rf /src/FFmpeg

# Test-only: a host ffmpeg, for reference streams and to decode the plugin's
# Dolby Digital back.
COPY FFmpeg /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --prefix=/opt/ffhost \
      --disable-everything --disable-autodetect --disable-doc --disable-asm \
      --disable-avdevice --disable-swscale --disable-postproc --disable-network \
      --disable-ffplay --disable-ffprobe \
      --enable-decoder=dca,ac3,pcm_s16le --enable-encoder=dca,pcm_s16le \
      --enable-demuxer=mov,dts,dtshd,ac3,pcm_s16le --enable-muxer=dts,pcm_s16le \
      --enable-parser=dca,ac3 --enable-bsf=dca_core --enable-protocol=file \
      --enable-filter=aresample,aformat,anull >/dev/null \
 && make -j"$(nproc)" install >/dev/null \
 && rm -rf /src/FFmpeg
DOCKERFILE_EOF

# --- 3. compile + ELF checks + qemu tests -------------------------------------
docker run --rm -i \
  -e GLIBC_CEILING="$GLIBC_CEILING" -e SKIP_TESTS="${SKIP_TESTS:-}" \
  -e SKIP_MUTANTS="${SKIP_MUTANTS:-}" \
  -v "$HERE/src/gst116":/work:ro \
  -v "$HERE/src/test":/test:ro \
  -v "$HERE/testfiles":/testfiles:ro \
  -v "$OUT":/out \
  "$IMAGE" /bin/bash -euo pipefail -s <<'CONTAINER_EOF'
R=/out/BUILD-REPORT.txt
exec > >(tee "$R") 2>&1
# Let tee finish the report before the container exits, or its last lines are lost.
TEE=$!
trap 'exec >&- 2>&-; wait $TEE' EXIT
echo "=== webOS 6 LM21U (GStreamer 1.16) dtsdec build ==="
echo "toolchain: $(arm-linux-gnueabi-gcc --version | head -1)"
echo "sysroot glibc: $(ls /usr/arm-linux-gnueabi/lib/libc-*.so | sed 's/.*libc-//; s/\.so//')"
echo "gstreamer headers: $(pkg-config --modversion gstreamer-1.0) / base $(pkg-config --modversion gstreamer-audio-1.0)"
echo "glib headers: $(pkg-config --modversion glib-2.0)"

CF=$(pkg-config --cflags gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
LB=$(pkg-config --libs gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
# plugin SRC OUT: the flags of build-gst116.sh, against the dca + ac3_fixed FFmpeg.
plugin() {
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -shared -fPIC -O2 \
  -Wall -Wextra -Wno-unused-parameter -Werror \
  -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_40 \
  -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_40 -DGST_DISABLE_DEPRECATED \
  -DVERSION='"1.16.2-webos6lm21u"' -DPACKAGE='"gst-plugins-bad"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore (webOS 6, LM21U)"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/opt/fflm/include $CF \
  -o "$2" "$1" \
  /opt/fflm/lib/libavcodec.a /opt/fflm/lib/libavutil.a $LB -lm \
  -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,--as-needed
}
plugin /work/gstdtsdeclm21u.c /out/libgstdtsdec.so
arm-linux-gnueabi-strip --strip-unneeded /out/libgstdtsdec.so

so=/out/libgstdtsdec.so
echo; echo "===== libgstdtsdec.so ====="
echo; echo "=== ELF header (must be ARM, 0x5000200 soft-float) ==="
arm-linux-gnueabi-readelf -h $so | grep -E "Class|Machine|Flags"
flags=$(arm-linux-gnueabi-readelf -h $so | sed -n 's/.*Flags: *\(0x[0-9a-f]*\).*/\1/p')
[ "$flags" = 0x5000200 ] || { echo "ERROR: e_flags $flags"; exit 1; }
echo; echo "=== dynamic section (no RPATH/RUNPATH) ==="
arm-linux-gnueabi-readelf -d $so | grep -E "NEEDED|RPATH|RUNPATH|SONAME" || true
if arm-linux-gnueabi-readelf -d $so | grep -qE "RPATH|RUNPATH"; then echo "ERROR: rpath"; exit 1; fi
echo; echo "=== GLIBC symbol versions (max must be <= $GLIBC_CEILING) ==="
arm-linux-gnueabi-objdump -T $so | grep -oE "GLIBC_[0-9.]+" | sort -V | uniq -c
max=$(arm-linux-gnueabi-objdump -T $so | grep -oE "GLIBC_[0-9.]+" | sed 's/GLIBC_//' | sort -V | tail -1)
echo "max GLIBC_$max"
[ "$(printf '%s\n%s\n' "$max" "$GLIBC_CEILING" | sort -V | tail -1)" = "$GLIBC_CEILING" ] \
  || { echo "ERROR: needs GLIBC_$max > $GLIBC_CEILING"; exit 1; }
echo; echo "=== exported symbols (plugin entry points only; 0 FFmpeg) ==="
arm-linux-gnueabi-nm -D --defined-only $so | awk '{print $3}' | sort
n=$(arm-linux-gnueabi-nm -D --defined-only $so | grep -cE " (av|ff|avpriv|avcodec|swr)_" || true)
[ "$n" = 0 ] || { echo "ERROR: $n FFmpeg symbols exported"; exit 1; }
arm-linux-gnueabi-nm -D --defined-only $so | grep -q " gst_plugin_dtsdec_get_desc$" \
  || { echo "ERROR: gst_plugin_dtsdec_get_desc not exported"; exit 1; }
echo; echo "=== GStreamer/glib imports (all must exist in 1.16.2 / glib 2.40+) ==="
arm-linux-gnueabi-nm -D --undefined-only $so | awk '{print $2}' | grep -E "^(gst|g)_" | sort | tr '\n' ' '; echo
echo; sha256sum $so; ls -l $so

[ -z "$SKIP_TESTS" ] || exit 0

# --- qemu tests on the real 1.16.2 core ---------------------------------------
echo; echo "=== qemu-arm tests (GStreamer $(pkg-config --modversion gstreamer-1.0), soft-float) ==="
mkdir -p /tmp/testplugins
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -shared -fPIC -O2 -Wall -Wextra \
  -Wno-unused-parameter -Werror $CF -o /tmp/testplugins/libgstlmfakesink.so \
  /test/gstlmfakesink.c $LB
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -O2 -Wall -Wextra -Werror $CF \
  -o /tmp/test-lm21u-seek /test/test-lm21u-seek.c $LB -Wl,-rpath-link,/opt/sr/lib
export QEMU_LD_PREFIX=/usr/arm-linux-gnueabi
export LD_LIBRARY_PATH=/opt/sr/lib
export GST_PLUGIN_SYSTEM_PATH=/opt/sr/lib/gstreamer-1.0
export GST_REGISTRY_FORK=no
# Any GLib/GStreamer CRITICAL or WARNING is a test failure, not noise.
export G_DEBUG=fatal-criticals
export GST_LAUNCH="qemu-arm /opt/sr/bin/gst-launch-1.0"
export GST_INSPECT="qemu-arm /opt/sr/bin/gst-inspect-1.0"
export SEEK="qemu-arm /tmp/test-lm21u-seek"
export FFMPEG=/opt/ffhost/bin/ffmpeg TESTFILES=/testfiles T=/tmp/lm21u
# tests DIR [TESTS]: the suite on the plugin in DIR.
tests() { GST_PLUGIN_PATH=$1:/tmp/testplugins GST_REGISTRY=$1/registry.bin TESTS=${2:-} \
            bash /test/lm21u-tests.sh; }
mkdir -p /tmp/plugin && cp $so /tmp/plugin/
tests /tmp/plugin

if [ -z "$SKIP_MUTANTS" ]; then
echo; echo "=== the tests fail on broken code ==="
# mutant TEST 'sed expression' WHAT: break one thing in a copy of the source,
# build it, and require that TEST fails on it.
mutant() {
  rm -rf /tmp/mut && mkdir -p /tmp/mut/src /tmp/mut/plugin
  cp /work/gstdtsdec116.c /work/gstdtsdeclm21u.c /tmp/mut/src/
  sed -i "$2" /tmp/mut/src/gstdtsdeclm21u.c
  ! cmp -s /work/gstdtsdeclm21u.c /tmp/mut/src/gstdtsdeclm21u.c \
    || { echo "ERROR: mutant '$3' changed nothing"; exit 1; }
  plugin /tmp/mut/src/gstdtsdeclm21u.c /tmp/mut/plugin/libgstdtsdec.so
  if tests /tmp/mut/plugin "$1" > /tmp/mut/log 2>&1; then
    echo "ERROR: $1 passes although $3"; tail -n 5 /tmp/mut/log; exit 1
  fi
  grep -q "^FAIL: $1:" /tmp/mut/log || { echo "ERROR: $1 did not fail by itself when $3"; tail -n 8 /tmp/mut/log; exit 1; }
  echo "$3 -> $(grep "^FAIL: $1:" /tmp/mut/log)"
}
mutant t2 's/(guint32) size);/(guint32) size + 1);/' \
  "the header gives a wrong frame size"
mutant t3 's/self->core_only ? (gsize) core :/FALSE ? (gsize) core :/' \
  "the core-only switch is ignored"
mutant t4 's/f->extended_data\[i\],/f->extended_data[i ^ 1],/' \
  "neighbouring channels are swapped on the way to the encoder"
mutant t6 's/if (ret != GST_FLOW_NOT_NEGOTIATED)/if (TRUE)/' \
  "a sink that refuses the caps is not answered with the decode"
mutant t7 's/dts->decided = TRUE;/dts->decided = FALSE;/; s/^  dts->passthrough = FALSE;$//' \
  "the C1 code is left to decide (its IEC 61937 bursts)"
mutant t9 's/>= G_USEC_PER_SEC) {/>= 3600 * (gint64) G_USEC_PER_SEC) {/' \
  "the watcher is not checked again"
fi

echo; echo "=== CPU cost under qemu (user+system seconds for the 3.71 s clip) ==="
# The same clip through the stereo decode a C1 runs in real time (FFmpeg's
# floating-point dca decoder on soft-float) and through each bitstream form.
# qemu's seconds are not the TV's: the ratio between the rows is what counts.
export GST_PLUGIN_PATH=/tmp/plugin:/tmp/testplugins GST_REGISTRY=/tmp/plugin/registry.bin
cost() { local t TIMEFORMAT='%U %S'
         t=$( { time $GST_LAUNCH -q filesrc location=/testfiles/DTS-in-mp4.mp4 ! qtdemux "$@" ! fakesink >/dev/null 2>&1; } 2>&1 )
         echo "$t" | awk '{printf "%.2f", $1+$2}'; }
rm -f /run/dts25/home/dtsc1/passthrough*
base=$(cost)
dec=$(cost ! dtsdec output=decode)
nat=$(DTSDEC_OUTPUT=passthrough cost ! dtsdec)
touch /run/dts25/home/dtsc1/passthrough-dd
dd=$(DTSDEC_OUTPUT=passthrough cost ! dtsdec)
rm -f /run/dts25/home/dtsc1/passthrough-dd
echo "no decoder (qemu and GStreamer start)  $base s"
echo "stereo decode, as on a C1              $dec s"
echo "dts-native                             $nat s"
echo "dolby-digital                          $dd s"
awk -v b="$base" -v d="$dec" -v n="$nat" -v a="$dd" 'BEGIN {
  if (d - b <= 0) { print "ERROR: no decode cost measured"; exit 1 }
  printf "without the start: decode %.2f s, dts-native %.2f s, dolby-digital %.2f s = %.2f x the decode\n", d-b, n-b, a-b, (a-b)/(d-b) }'

echo; echo "ALL QEMU TESTS PASSED"
CONTAINER_EOF

ls -la "$OUT"
