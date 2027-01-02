#!/usr/bin/env bash
#
# build-p7-cx.sh -- Reproducible cross-build of Dolby Vision profile 7 for webOS 5 (LG OLED
# CX/GX): the same two plugins as on webOS 6, with src/compat-p7-cx.h, which says what LG's
# player there needs more. The MKV reader is that of build-p7-114.sh.
#
# Target ABI (OLED CX, firmware 04.64.00, from LG's own libraries): ELF32 ARM, EABI5
# soft-float calls (e_flags 0x05000200) with VFPv3 and NEON inside, GStreamer 1.14.4 and glibc
# 2.28, the versions debian:10 has too.
#
# Output in webos25/restore/p7-cx-out/:
#   libgstdovip7.so     src/gstdovip7.c: the main video as Dolby Vision
#   libgstdovifel.so    src/gstdovifel.c and src/felshvc.c: with its full enhancement layer
#   BUILD-REPORT.txt    ELF header, NEEDED, max GLIBC, exports, registration in qemu
#
# Usage:  bash build-p7-cx.sh [out-dir]
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT=${1:-${OUT:-$HERE/p7-cx-out}}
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
# The snapshot of build-fel-114.sh.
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
echo "=== dovip7parse and dovifelparse for webOS 5 (GStreamer 1.14) ==="
echo "toolchain: $(arm-linux-gnueabi-gcc --version | head -1)"
echo "gstreamer headers: $(pkg-config --modversion gstreamer-1.0), glib $(pkg-config --modversion glib-2.0)"
for plugin in dovip7 dovifel; do
so=/out/libgst$plugin.so
if [ "$plugin" = dovip7 ]; then
  cflags="-include /plugin/compat-p7-cx.h" sources="/plugin/gstdovip7.c"
else
  cflags="-DP7_CX_FEL -include /plugin/compat-fel-114.h -include /plugin/compat-p7-cx.h" sources="/plugin/gstdovifel.c /plugin/felshvc.c"
fi
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=softfp -mfpu=neon -shared -fPIC -O2 -std=gnu11 \
  -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Wno-main -Werror -fvisibility=hidden \
  -ffile-prefix-map=/plugin=. -D_GNU_SOURCE= $cflags \
  -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_40 -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_40 \
  -DVERSION='"1.14.4-webosdts"' -DPACKAGE='"dts_restore_plus"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/plugin -o "$so" $sources \
  $(pkg-config --cflags --libs gstreamer-1.0) -ldl -Wl,--no-undefined -Wl,--as-needed
arm-linux-gnueabi-strip --strip-unneeded "$so"

echo; echo "######## ${so##*/}"; echo "=== ELF header (must be ARM, 0x5000200 soft-float calls) ==="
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
done

echo; echo "=== registration (armel gst-inspect in qemu) ==="
L=/usr/lib/arm-linux-gnueabi
mkdir -p /tmp/core && cp "$L"/gstreamer-1.0/libgstcoreelements.so "$L"/gstreamer-1.0/libgstvideoparsersbad.so /tmp/core/
export QEMU_LD_PREFIX=/usr/arm-linux-gnueabi LD_LIBRARY_PATH=$L:/lib/arm-linux-gnueabi
export GST_PLUGIN_SYSTEM_PATH=/tmp/core GST_PLUGIN_PATH=/out GST_REGISTRY=/tmp/r.bin GST_REGISTRY_FORK=no G_DEBUG=fatal-criticals
qemu-arm /tmp/tools/usr/bin/gst-inspect-1.0 dovifelparse > /tmp/i.txt || { echo "ERROR: dovifelparse does not register"; exit 1; }
grep -E "Rank|Long-name|Klass|Version|dolby-vision" /tmp/i.txt
grep -q "secondary + 12" /tmp/i.txt && grep -q "dolby-vision-profile: 7" /tmp/i.txt || { echo "ERROR: rank or caps"; exit 1; }
qemu-arm /tmp/tools/usr/bin/gst-inspect-1.0 dovip7parse > /tmp/i.txt || { echo "ERROR: dovip7parse does not register"; exit 1; }
grep -E "Rank|Long-name" /tmp/i.txt
echo; echo "OK"
CONTAINER_EOF
echo "Artifacts in $OUT"
