#!/usr/bin/env bash
#
# build-gst114.sh -- Reproducible cross-build of the TrueHD decoder for LG OLED
# CX (webOS 5, GStreamer 1.14.4) and test it under qemu on a 1.14.4 core.
#
# It is the same plugin as the C1/G1 one: src/gst116/gsttruehddec116.c, compiled
# against GStreamer 1.14.4 headers instead of 1.16.2. gst_plugin_check_version
# rejects a plugin whose GST_PLUGIN_DEFINE minor is newer than the core's (see
# build-ts114.sh), so the 1.16 build in gst116-out/ cannot load on a CX.
#
# Target ABI (OLED55CX6LA, firmware 04.64.00, from LG's own audio libraries):
#   ELF32 ARM, EABI5 soft-float (e_flags 0x05000200), glibc 2.28, GStreamer 1.14.4.
#
# Toolchain and sources, all pinned: debian:11-slim from a dated snapshot
# (arm-linux-gnueabi gcc 10, meson 0.56.2), LG's public GStreamer 1.14.4 trees
# at the commits build-p7-114.sh uses, and FFmpeg n4.4.4 with the truehd and mlp
# decoders only (static, --exclude-libs: no exported av_* symbols).
#
# Output in webos25/restore/gst114-out/:
#   libgsttruehddec.so  Dolby TrueHD and MLP decoded to stereo PCM
#   BUILD-REPORT.txt    ELF header, NEEDED, max GLIBC, exports, qemu results
#
# Usage:  bash build-gst114.sh [src-cache-dir] [out-dir]
# Env:    OUT=<dir>, CLEAN=0 keeps the container image, SKIP_TESTS=1.
#         build-c9.sh sets GLIBC_CEILING, IMAGE and EXTRA_SYMVER for its own build.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SRCDIR=${1:-${TMPDIR:-/tmp}/gst114-src}
OUT=${2:-${OUT:-$HERE/gst114-out}}
SNAPSHOT=20250601T000000Z   # last debian snapshot with armel in bullseye/main
# The CX's glibc is 2.28 (lib/libc-2.28.so in LG's rootfs). debian:11 has 2.31,
# whose libm exports exp, exp2, log and pow as GLIBC_2.29: a plugin linked
# against them does not load on a CX. symver.h pins those four to the version
# every glibc has, in the plugin and in FFmpeg.
GLIBC_CEILING=${GLIBC_CEILING:-2.28}
IMAGE=${IMAGE:-dts25-gst114-armel}
CLEAN=${CLEAN:-1}

# repository                tag     commit
PINS='
gstreamer         lg   a735eacc4f13404703749aa8cbf6585fa9f4f7e7  https://github.com/lgstreamer/gstreamer.git
gst-plugins-base  lg   db76a9b49709ef30bd399037d5c3cab1bb66325e  https://github.com/lgstreamer/gst-plugins-base.git
gst-plugins-good  lg   68ab3cad1ed82abb2e67359f2bbe501c0c58ab65  https://github.com/lgstreamer/gst-plugins-good.git
FFmpeg            n4.4.4 71fb6132637a2a430375c24afc381fff8b854fe7 https://github.com/FFmpeg/FFmpeg.git
'

if command -v docker >/dev/null 2>&1; then
  OCI=docker
elif command -v podman >/dev/null 2>&1; then
  OCI=podman
else
  echo "need docker or podman on PATH" >&2; exit 1
fi

CTX=$(mktemp -d)
trap 'rm -rf "$CTX"' EXIT
mkdir -p "$OUT" "$CTX/src" "$CTX/ffctx/src" "$SRCDIR"

echo "$PINS" | while read -r name tag commit url; do
  [ -n "$name" ] || continue
  if [ ! -d "$SRCDIR/$name/.git" ]; then
    git init -q "$SRCDIR/$name"
    git -C "$SRCDIR/$name" remote add origin "$url"
  fi
  if [ "$(git -C "$SRCDIR/$name" rev-parse HEAD 2>/dev/null || true)" != "$commit" ]; then
    git -C "$SRCDIR/$name" fetch -q --depth 1 origin "$commit"
    git -C "$SRCDIR/$name" checkout -q --detach "$commit"
  fi
  echo "$name @ $(git -C "$SRCDIR/$name" rev-parse HEAD)"
done
for p in gstreamer gst-plugins-base gst-plugins-good; do
  ver=$(sed -n 's/^AC_INIT(\[[^]]*\],\[\([0-9.]*\)\].*/\1/p' "$SRCDIR/$p/configure.ac" | head -1)
  [ "$ver" = "1.14.4" ] || { echo "$p is $ver, expected 1.14.4" >&2; exit 1; }
done
# The gst trees are mounted at run time; the image build context holds FFmpeg.
for p in gstreamer gst-plugins-base gst-plugins-good; do
  rsync -a --exclude .git "$SRCDIR/$p" "$CTX/src/"
done
rsync -a --exclude .git "$SRCDIR/FFmpeg" "$CTX/ffctx/src/"

# LG's gst/meson.build lists isomp4_1_8, which needs LG's out-of-tree
# gstreamer-subtitle-1.0 library. The test only needs gst/matroska.
perl -0pi -e "s/^subdir\('isomp4_1_8'\)\n//m" "$CTX/src/gst-plugins-good/gst/meson.build"

cat > "$CTX/ffctx/symver.h" <<'EOF'
__asm__(".symver exp,exp@GLIBC_2.4");
__asm__(".symver exp2,exp2@GLIBC_2.4");
__asm__(".symver log,log@GLIBC_2.4");
__asm__(".symver pow,pow@GLIBC_2.4");
EOF
[ -z "${EXTRA_SYMVER:-}" ] || printf '%s\n' "$EXTRA_SYMVER" >> "$CTX/ffctx/symver.h"   # build-c9.sh

cat > "$CTX/ffctx/cross-armel.txt" <<'EOF'
[binaries]
c = 'arm-linux-gnueabi-gcc'
cpp = 'arm-linux-gnueabi-g++'
ar = 'arm-linux-gnueabi-ar'
strip = 'arm-linux-gnueabi-strip'
objcopy = 'arm-linux-gnueabi-objcopy'
ld = 'arm-linux-gnueabi-ld'
pkgconfig = 'pkg-config'

[properties]
pkg_config_libdir = '/opt/gst/lib/pkgconfig:/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig'
c_args = ['-ffile-prefix-map=/src=.', '-ffile-prefix-map=/work=.']

[host_machine]
system = 'linux'
cpu_family = 'arm'
cpu = 'armv7'
endian = 'little'
EOF

cat > "$CTX/ffctx/build-inside.sh" <<'EOF'
#!/bin/bash
set -euo pipefail
SRC=/src; WORK=/work; PREFIX=/opt/gst; CROSS=/cross-armel.txt; OUT=/out
mkdir -p "$WORK" "$OUT"
export PATH="$PREFIX/bin:$PATH"
export PKG_CONFIG_LIBDIR="$PREFIX/lib/pkgconfig:/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig"
R=$OUT/BUILD-REPORT.txt
q() { local L; L=$(mktemp); "$@" >"$L" 2>&1 && return 0; local r=$?; tail -n 40 "$L"; return $r; }

# The test core: LG's 1.14.4 gstreamer + gst-plugins-base + matroska. 1.14 has
# meson booleans, not feature options (see build-ts114.sh for why orc is left).
COMMON="--cross-file $CROSS --prefix $PREFIX --libdir lib --buildtype release
  -Ddisable_introspection=true -Ddisable_examples=true -Ddisable_gtkdoc=true"
q meson setup "$WORK/core" "$SRC/gstreamer" $COMMON \
  -Dbuild_tools=true -Ddisable_libunwind=true -Dwith-ptp-helper-permissions=setuid-root
q ninja -C "$WORK/core" install
q meson setup "$WORK/base" "$SRC/gst-plugins-base" $COMMON
q ninja -C "$WORK/base" install
q meson setup "$WORK/good" "$SRC/gst-plugins-good" $COMMON
q ninja -C "$WORK/good" gst/matroska/libgstmatroska.so
mkdir -p /opt/gstplugins && cp "$WORK/good/gst/matroska/libgstmatroska.so" /opt/gstplugins/

exec > >(tee "$R") 2>&1
TEE=$!
trap 'exec >&- 2>&-; wait $TEE' EXIT
echo "=== webOS 5 CX (GStreamer 1.14.4) truehddec build ==="
echo "toolchain: $(arm-linux-gnueabi-gcc --version | head -1)"
echo "gstreamer headers: $(pkg-config --modversion gstreamer-1.0) / base $(pkg-config --modversion gstreamer-audio-1.0)"
echo "glib headers: $(pkg-config --modversion glib-2.0)"

CF=$(pkg-config --cflags gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
LB=$(pkg-config --libs gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -shared -fPIC -O2 \
  -Wall -Wextra -Wno-unused-parameter -Werror \
  -ffile-prefix-map=/plugin=. -include /symver.h \
  -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_40 \
  -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_40 -DGST_DISABLE_DEPRECATED \
  -DVERSION='"1.14.4-webos5truehd"' -DPACKAGE='"gst-plugins-bad"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore (webOS 5)"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/opt/ffthd/include $CF \
  -o /out/libgsttruehddec.so /plugin/gsttruehddec116.c \
  /opt/ffthd/lib/libavcodec.a /opt/ffthd/lib/libavutil.a $LB -lm \
  -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,--as-needed
arm-linux-gnueabi-strip --strip-unneeded /out/libgsttruehddec.so

so=/out/libgsttruehddec.so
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
arm-linux-gnueabi-nm -D --defined-only $so | grep -q " gst_plugin_truehddec_get_desc$" \
  || { echo "ERROR: gst_plugin_truehddec_get_desc not exported"; exit 1; }
echo; echo "=== GStreamer/glib imports ==="
arm-linux-gnueabi-nm -D --undefined-only $so | awk '{print $2}' | grep -E "^(gst|g)_" | sort | tr '\n' ' '; echo
echo; sha256sum $so; ls -l $so

[ -z "${SKIP_TESTS:-}" ] || exit 0

echo; echo "=== qemu-arm tests (GStreamer $(pkg-config --modversion gstreamer-1.0), soft-float) ==="
export QEMU_LD_PREFIX=/usr/arm-linux-gnueabi
export LD_LIBRARY_PATH=$PREFIX/lib:/usr/lib/arm-linux-gnueabi:/lib/arm-linux-gnueabi
export GST_PLUGIN_SYSTEM_PATH=$PREFIX/lib/gstreamer-1.0
export GST_PLUGIN_PATH=/out:/opt/gstplugins
export GST_REGISTRY=/tmp/registry.bin GST_REGISTRY_FORK=no
# Any GLib/GStreamer CRITICAL or WARNING is a test failure, not noise.
export G_DEBUG=fatal-criticals
# qemu-user sometimes aborts a short-buffer pipeline with "The futex facility
# returned an unexpected error code", also with none of our plugins in it.
# Only that abort is retried.
GL() { local n
       for n in 1 2 3 4 5 6; do
         qemu-arm $PREFIX/bin/gst-launch-1.0 -q "$@" 2>/tmp/gl.err && break
         grep -q "futex facility" /tmp/gl.err && [ $n -lt 6 ] && { echo "(qemu futex abort, run again)"; continue; }
         tail -n 5 /tmp/gl.err; return 1
       done
       ! grep -qE "CRITICAL|WARNING" /tmp/gl.err || { head -n 5 /tmp/gl.err; return 1; }; }
INSP() { qemu-arm $PREFIX/bin/gst-inspect-1.0 "$@"; }
fail() { echo "FAIL: $*"; exit 1; }

MKV=/testfiles/TrueHD-5.1.mkv
# The track decoded by a desktop FFmpeg 9.0.2 to S32 5.1(side), then mixed to stereo
# S16 with truehddec's weights by a separate Python script: 191488 frames, hash
# fea0eff3... (what build-gst116.sh checks). LG's 1.14.4 matroskademux, the one a
# CX runs, drops audio blocks that come before the first video key frame (its
# "align the new segment to video key-frame" branch in matroska-demux.c), and
# TrueHD cannot be decoded before the next major sync: the first 640 frames (16
# access units, 13 ms) never reach the decoder. This file's first audio block is
# in front of its video key frame. Every frame after them is bit-exact: the hash
# below is that reference mix without its first 640 frames.
THD_REF=c1b6223b0751bdca55357c6dd4953e43c3a3a9291e9d7fcc8063bcc813267a65

echo "--- 1. truehddec loads in the 1.14.4 core"
INSP truehddec > /tmp/inspect.txt || fail "gst-inspect could not load the plugin"
grep -E "Version|Rank|Long-name|Klass" /tmp/inspect.txt
grep -q "audio/x-true-hd" /tmp/inspect.txt && grep -q "audio/x-mlp" /tmp/inspect.txt || fail "sink caps"

echo "--- 2. matroskademux (1.14.4) -> truehddec: stereo S16LE 48 kHz, bit-exact against the reference mix"
GL filesrc location=$MKV ! matroskademux ! truehddec \
  ! "audio/x-raw,format=S16LE,rate=48000,channels=2" ! filesink location=/tmp/thd.raw
got=$(sha256sum /tmp/thd.raw | cut -d' ' -f1); echo "$(stat -c%s /tmp/thd.raw) bytes $got"
[ "$got" = "$THD_REF" ] || fail "decoded TrueHD differs from the reference mix"
od -An -v -td2 -w2 /tmp/thd.raw | awk '{v=$1<0?-$1:$1; if(v>m)m=v} END{print "peak", m; exit !(m>1000)}' \
  || fail "decoded TrueHD is silent"

echo "--- 3. elementary TrueHD in 1000-byte pieces through the plugin's own parser"
GL filesrc location=$MKV ! matroskademux ! filesink location=/tmp/es.thd
GL filesrc location=/tmp/es.thd blocksize=1000 ! "audio/x-true-hd" ! truehddec \
  ! filesink location=/tmp/thd2.raw
[ "$(sha256sum /tmp/thd2.raw | cut -d' ' -f1)" = "$THD_REF" ] || fail "parser path differs"
echo "identical"

echo "--- 4. decodebin autoplugs truehddec by rank"
GL filesrc location=$MKV ! decodebin ! filesink location=/tmp/thd3.raw
[ "$(sha256sum /tmp/thd3.raw | cut -d' ' -f1)" = "$THD_REF" ] || fail "decodebin did not use truehddec"
echo "identical"

echo; echo "ALL QEMU TESTS PASSED"
EOF
chmod +x "$CTX/ffctx/build-inside.sh"

cat > "$CTX/ffctx/Dockerfile" <<EOF
FROM debian:11-slim
ARG SNAPSHOT=$SNAPSHOT
RUN dpkg --add-architecture armel && \\
    printf 'deb http://snapshot.debian.org/archive/debian/%s bullseye main\\n' "\$SNAPSHOT" > /etc/apt/sources.list && \\
    rm -f /etc/apt/sources.list.d/*.list && \\
    printf 'Package: *\\nPin: origin "snapshot.debian.org"\\nPin-Priority: 1001\\n' > /etc/apt/preferences.d/snapshot && \\
    apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 -o Acquire::Check-Valid-Until=false update && \\
    DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 -y --allow-downgrades dist-upgrade && \\
    DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 install -y --no-install-recommends \\
      build-essential gcc-arm-linux-gnueabi g++-arm-linux-gnueabi \\
      meson ninja-build pkg-config flex bison python3 \\
      libglib2.0-dev-bin libglib2.0-dev:armel zlib1g-dev:armel libbz2-dev:armel \\
      file binutils binutils-arm-linux-gnueabi qemu-user make && \\
    rm -rf /var/lib/apt/lists/*
COPY symver.h /symver.h
# Static FFmpeg: the truehd and mlp decoders only. The configure line, prefix
# included, is embedded in the binary: keep /opt/ffthd.
COPY src/FFmpeg /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --cross-prefix=arm-linux-gnueabi- \\
      --enable-cross-compile --arch=arm --cpu=armv7-a --target-os=linux \\
      --prefix=/opt/ffthd --extra-cflags="-mfloat-abi=soft -include /symver.h" \\
      --disable-everything --enable-decoder=truehd --enable-decoder=mlp \\
      --disable-avformat --disable-avfilter --disable-swresample --disable-swscale \\
      --disable-avdevice --disable-postproc --disable-network \\
      --disable-programs --disable-doc --disable-autodetect \\
      --disable-pthreads --disable-asm \\
      --enable-static --disable-shared --enable-pic >/dev/null \\
 && { grep -q "CONFIG_TRUEHD_DECODER 1" config.h && grep -q "CONFIG_MLP_DECODER 1" config.h \\
      || { echo "ERROR: FFmpeg configured without the truehd and mlp decoders"; exit 1; }; } \\
 && make -j"\$(nproc)" install >/dev/null \\
 && rm -rf /src/FFmpeg
COPY cross-armel.txt /cross-armel.txt
COPY build-inside.sh /build-inside.sh
RUN chmod +x /build-inside.sh
EOF
$OCI build --build-arg SNAPSHOT=$SNAPSHOT -t "$IMAGE" "$CTX/ffctx"
$OCI run --rm -e GLIBC_CEILING="$GLIBC_CEILING" -e SKIP_TESTS="${SKIP_TESTS:-}" \
  -v "$CTX/src":/src:ro -v "$HERE/src/gst116":/plugin:ro -v "$HERE/testfiles":/testfiles:ro \
  -v "$OUT":/out "$IMAGE" /build-inside.sh

if [ "$CLEAN" = "1" ]; then
  $OCI rmi -f "$IMAGE" >/dev/null 2>&1 || true
fi
echo "Artifacts in $OUT"
