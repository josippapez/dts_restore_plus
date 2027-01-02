#!/usr/bin/env bash
#
# build-hi10.sh -- Reproducible cross-build of the `hi10dec` GStreamer plugin for webOS 25:
# 10-bit H.264 (Hi10P), which LG's video chip refuses, decoded on the processor.
#
# Target ABI as in build-fel.sh: ELF32 ARM, EABI5 soft-float calls with VFPv3 and NEON inside,
# glibc 2.35, GStreamer 1.24.
#
# FFmpeg's H.264 decoder is linked in, LGPL only (--disable-gpl --disable-nonfree), with the
# 10-bit NEON functions of src/hi10/h264hi10_neon.c added by src/hi10/patch-ffmpeg-hi10.py.
# None of its symbols are visible outside, so LG's own libavcodec in the same process is not
# disturbed. LG's libgstlxbase and libhma are opened at run time.
#
# Output in webos25/restore/hi10-out/:
#   libgsthi10dec.so    src/hi10/
#   BUILD-REPORT.txt    FFmpeg version and flags, ELF header, NEEDED, max GLIBC, exports
#
# Usage:  bash build-hi10.sh [out-dir]
#   CHECKASM=1 also runs FFmpeg's own test of the NEON functions in qemu.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT=${1:-${OUT:-$HERE/hi10-out}}
GLIBC_CEILING=2.35
mkdir -p "$OUT"

if command -v docker >/dev/null 2>&1; then
  OCI=docker
elif command -v podman >/dev/null 2>&1; then
  OCI=podman
else
  echo "need docker or podman on PATH" >&2; exit 1
fi

$OCI run --rm -i -v "$HERE/src":/plugin:ro -v "$OUT":/out -e GLIBC_CEILING="$GLIBC_CEILING" \
  -e CHECKASM="${CHECKASM:-0}" debian:12-slim /bin/bash -euo pipefail -s <<'CONTAINER_EOF'
export DEBIAN_FRONTEND=noninteractive
FFMPEG_VERSION=9.0.2
FFMPEG_SHA256=8c3850283eb25fa026482078a04051e0be17347b09ef81a0849bec15a96e002e
# The snapshot of build-switch.sh, so that all plugins get the same toolchain.
SNAPSHOT=20250601T000000Z
rm -f /etc/apt/sources.list.d/debian.sources
printf 'deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/%s bookworm main\n' "$SNAPSHOT" > /etc/apt/sources.list
printf 'Package: *\nPin: origin "snapshot.debian.org"\nPin-Priority: 1001\n' > /etc/apt/preferences.d/snapshot
dpkg --add-architecture armel
apt-get -o Acquire::Retries=5 update -qq
apt-get -o Acquire::Retries=5 -y -qq --allow-downgrades dist-upgrade >/dev/null
apt-get -o Acquire::Retries=5 install -y -qq --no-install-recommends gcc libc6-dev gcc-arm-linux-gnueabi \
  binutils make pkg-config python3 curl ca-certificates xz-utils qemu-user \
  libgstreamer1.0-dev:armel libgstreamer-plugins-base1.0-dev:armel libglib2.0-dev:armel >/dev/null

R=/out/BUILD-REPORT.txt
exec > >(tee "$R") 2>&1
TEE=$!
trap 'exec >&- 2>&-; wait $TEE' EXIT
echo "=== hi10dec for webOS 25 (GStreamer 1.24) ==="
echo "toolchain: $(arm-linux-gnueabi-gcc --version | head -1)"
export PKG_CONFIG_LIBDIR=/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig
echo "gstreamer headers: $(pkg-config --modversion gstreamer-video-1.0)"

cd /tmp
curl -sSfLO "https://ffmpeg.org/releases/ffmpeg-$FFMPEG_VERSION.tar.xz"
echo "$FFMPEG_SHA256  ffmpeg-$FFMPEG_VERSION.tar.xz" | sha256sum -c --quiet
mkdir ffmpeg build
tar xJf "ffmpeg-$FFMPEG_VERSION.tar.xz" -C ffmpeg --strip-components=1
python3 /plugin/hi10/patch-ffmpeg-hi10.py ffmpeg
CPU="-march=armv7-a -mfloat-abi=softfp -mfpu=neon -mtune=cortex-a76"
FLAGS=(--disable-gpl --disable-nonfree --disable-everything --disable-autodetect --enable-pthreads
  --disable-doc --disable-programs --disable-network --disable-debug --disable-avdevice
  --disable-avformat --disable-avfilter --disable-swscale --disable-swresample
  --enable-decoder=h264 --enable-static --disable-shared --enable-pic
  --enable-cross-compile --cross-prefix=arm-linux-gnueabi- --arch=armv7-a --target-os=linux)
cd build
../ffmpeg/configure "${FLAGS[@]}" --extra-cflags="$CPU" > configure.log || { tail -5 configure.log; exit 1; }
grep -q "^License: LGPL version 2.1 or later" configure.log || { echo "ERROR: FFmpeg's license"; exit 1; }
echo "FFmpeg $FFMPEG_VERSION (sha256 $FFMPEG_SHA256)"
echo "  ${FLAGS[*]} --extra-cflags=\"$CPU\""
echo "  $(grep '^License' configure.log)"
make -j4 > make.log 2>&1 || { grep -n "error" make.log | head; exit 1; }
if [ "$CHECKASM" = 1 ]; then
  make -j4 tests/checkasm/checkasm > checkasm.log 2>&1
  for t in h264dsp h264qpel h264chroma; do
    qemu-arm -L /usr/arm-linux-gnueabi tests/checkasm/checkasm --test=$t 2>&1 | tail -1
  done
fi

so=/out/libgsthi10dec.so
# shellcheck disable=SC2046,SC2086
arm-linux-gnueabi-gcc $CPU -shared -fPIC -O2 -std=gnu11 \
  -Wall -Wextra -Wno-unused-parameter -Werror -fvisibility=hidden \
  -ffile-prefix-map=/plugin=. -DVERSION='"1.24.0-webosdts"' -DPACKAGE='"dts_restore_plus"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/plugin/hi10 -I/tmp/build -I/tmp/ffmpeg -o "$so" /plugin/hi10/gsthi10dec.c \
  libavcodec/libavcodec.a libavutil/libavutil.a \
  $(pkg-config --cflags --libs gstreamer-video-1.0) -ldl -lm -lpthread \
  -Wl,--exclude-libs,ALL -Wl,-Bsymbolic -Wl,--no-undefined -Wl,--as-needed
arm-linux-gnueabi-strip --strip-unneeded "$so"

echo; echo "=== ELF header (must be ARM, 0x5000200 soft-float calls) ==="
arm-linux-gnueabi-readelf -h "$so" | grep -E "Class|Machine|Flags"
flags=$(arm-linux-gnueabi-readelf -h "$so" | sed -n 's/.*Flags: *\(0x[0-9a-f]*\).*/\1/p')
[ "$flags" = 0x5000200 ] || { echo "ERROR: e_flags $flags"; exit 1; }
echo; echo "=== dynamic section (no RPATH/RUNPATH, no text relocations) ==="
arm-linux-gnueabi-readelf -d "$so" | grep -E "NEEDED|RPATH|RUNPATH|TEXTREL" || true
if arm-linux-gnueabi-readelf -d "$so" | grep -qE "RPATH|RUNPATH|TEXTREL"; then echo "ERROR: rpath or text relocations"; exit 1; fi
echo; echo "=== GLIBC symbol versions (max must be <= $GLIBC_CEILING) ==="
arm-linux-gnueabi-objdump -T "$so" | grep -oE "GLIBC_[0-9.]+" | sort -V | uniq -c
max=$(arm-linux-gnueabi-objdump -T "$so" | grep -oE "GLIBC_[0-9.]+" | sed 's/GLIBC_//' | sort -V | tail -1)
[ "$(printf '%s\n%s\n' "$max" "$GLIBC_CEILING" | sort -V | tail -1)" = "$GLIBC_CEILING" ] \
  || { echo "ERROR: needs GLIBC_$max > $GLIBC_CEILING"; exit 1; }
echo; echo "=== exported symbols ==="
arm-linux-gnueabi-nm -D --defined-only "$so" | awk '{print $3}' | sort
[ "$(arm-linux-gnueabi-nm -D --defined-only "$so" | wc -l)" = 2 ] || { echo "ERROR: unexpected exports"; exit 1; }
echo; echo "=== GStreamer/glib imports ==="
arm-linux-gnueabi-nm -D --undefined-only "$so" | awk '{print $2}' | sed 's/@.*//' | grep -E "^(gst|g)_" | sort | tr '\n' ' '; echo
echo; sha256sum "$so"; stat -c '%s bytes' "$so"
echo; echo "OK"
CONTAINER_EOF
echo "Artifacts in $OUT"
