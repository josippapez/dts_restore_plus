#!/usr/bin/env bash
#
# build-p7-lm21u.sh -- Reproducible cross-build of the `dovip7parse` GStreamer plugin for
# webOS 6 TVs with the LM21U chip (MediaTek MT5889: B1, QNED91): Dolby Vision profile 7 with
# one layer, or with both for the TV's own decoder. The C1's (build-p7-114.sh) only makes one,
# and its FEL plugin needs the C1's video decoder.
#
# Target ABI (firmware 03.53.45 and 03.60.96, from LG's own libraries): ELF32 ARM, EABI5
# soft-float (e_flags 0x05000200), glibc 2.28, GStreamer 1.16.2. debian:10 has glibc 2.28 and
# GStreamer 1.14.4.
#
# Output in webos25/restore/p7-lm21u-out/:
#   libgstdovip7.so     src/gst116/gstdovip7lm21u.c with src/dovi-rpu-own.h and dovi-rpu-p81.h
#   BUILD-REPORT.txt    ELF header, NEEDED, max GLIBC, exports, registration in qemu
#
# Usage:  bash build-p7-lm21u.sh [out-dir]
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT=${1:-${OUT:-$HERE/p7-lm21u-out}}
GLIBC_CEILING=2.28
mkdir -p "$OUT"

if command -v docker >/dev/null 2>&1; then
  OCI=docker
elif command -v podman >/dev/null 2>&1; then
  OCI=podman
else
  echo "need docker or podman on PATH" >&2; exit 1
fi

$OCI run --rm -i -v "$HERE/src":/plugin:ro -v "$OUT":/out -e GLIBC_CEILING="$GLIBC_CEILING" \
  debian:10-slim /bin/bash -euo pipefail -s <<'CONTAINER_EOF'
export DEBIAN_FRONTEND=noninteractive
# The snapshot of build-4.4.sh and build-fel-114.sh: the same toolchain for webOS 6.
SNAPSHOT=20240101T000000Z
rm -f /etc/apt/sources.list.d/*
printf 'deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/%s buster main\n' "$SNAPSHOT" > /etc/apt/sources.list
printf 'Package: *\nPin: origin "snapshot.debian.org"\nPin-Priority: 1001\n' > /etc/apt/preferences.d/snapshot
dpkg --add-architecture armel
APT="apt-get -o Acquire::Retries=5 -o Acquire::Check-Valid-Until=false"
$APT update -qq
$APT -y -qq --allow-downgrades dist-upgrade >/dev/null
$APT install -y -qq --no-install-recommends gcc-arm-linux-gnueabi binutils \
  pkg-config qemu-user libgstreamer1.0-dev:armel libglib2.0-dev:armel gstreamer1.0-plugins-bad:armel >/dev/null
cd /tmp
$APT download -qq gstreamer1.0-tools:armel >/dev/null 2>&1
dpkg-deb -x gstreamer1.0-tools_*_armel.deb /tmp/tools

R=/out/BUILD-REPORT.txt
exec > >(tee "$R") 2>&1
TEE=$!
trap 'exec >&- 2>&-; wait $TEE' EXIT
export PKG_CONFIG_LIBDIR=/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig
so=/out/libgstdovip7.so
echo "=== dovip7parse for webOS 6 with the LM21U chip (GStreamer 1.16) ==="
echo "toolchain: $(arm-linux-gnueabi-gcc --version | head -1)"
echo "gstreamer headers: $(pkg-config --modversion gstreamer-1.0), glib $(pkg-config --modversion glib-2.0)"
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -shared -fPIC -O2 -std=gnu11 \
  -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Werror -fvisibility=hidden \
  -ffile-prefix-map=/plugin=. \
  -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_40 -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_40 \
  -DVERSION='"1.14.4-webosdovip7"' -DPACKAGE='"dts_restore_plus"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore (webOS 6, LM21U)"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -o "$so" /plugin/gst116/gstdovip7lm21u.c \
  $(pkg-config --cflags --libs gstreamer-1.0) -ldl -Wl,--no-undefined -Wl,--as-needed
arm-linux-gnueabi-strip --strip-unneeded "$so"

echo; echo "=== ELF header (must be ARM, 0x5000200 soft-float calls) ==="
arm-linux-gnueabi-readelf -h "$so" | grep -E "Class|Machine|Flags"
flags=$(arm-linux-gnueabi-readelf -h "$so" | sed -n 's/.*Flags: *\(0x[0-9a-f]*\).*/\1/p')
[ "$flags" = 0x5000200 ] || { echo "ERROR: e_flags $flags"; exit 1; }
echo; echo "=== dynamic section (no RPATH/RUNPATH) ==="
arm-linux-gnueabi-readelf -d "$so" | grep -E "NEEDED|RPATH|RUNPATH" || true
if arm-linux-gnueabi-readelf -d "$so" | grep -qE "RPATH|RUNPATH"; then echo "ERROR: rpath"; exit 1; fi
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

echo; echo "=== registration (armel gst-inspect in qemu) ==="
L=/usr/lib/arm-linux-gnueabi
mkdir -p /tmp/core && cp "$L"/gstreamer-1.0/libgstcoreelements.so "$L"/gstreamer-1.0/libgstvideoparsersbad.so /tmp/core/
export QEMU_LD_PREFIX=/usr/arm-linux-gnueabi LD_LIBRARY_PATH=$L:/lib/arm-linux-gnueabi
export GST_PLUGIN_SYSTEM_PATH=/tmp/core GST_PLUGIN_PATH=/out GST_REGISTRY=/tmp/r.bin GST_REGISTRY_FORK=no G_DEBUG=fatal-criticals
qemu-arm /tmp/tools/usr/bin/gst-inspect-1.0 dovip7parse > /tmp/i.txt || { echo "ERROR: dovip7parse does not register"; exit 1; }
grep -E "Rank|Long-name|Klass|Version" /tmp/i.txt
# The boot script ranks it, and tells this build from the C1's by the chip's name in it.
grep -q "none (0)" /tmp/i.txt || { echo "ERROR: rank"; exit 1; }
grep -aq LM21U "$so" && grep -aFq /run/dts25/p7-own-rpu "$so" || { echo "ERROR: LM21U or the word's path is missing"; exit 1; }

echo; echo "OK"
CONTAINER_EOF
echo "Artifacts in $OUT"
