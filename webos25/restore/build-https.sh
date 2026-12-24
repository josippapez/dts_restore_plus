#!/usr/bin/env bash
#
# build-https.sh -- Reproducible cross-build of the faster HTTPS decryption for webOS 6 (LG C1)
# and webOS 5 (LG CX).
#
# LG's player decrypts https:// films with GnuTLS and GNU Nettle 2.7.1, whose AES-GCM runs in
# software there. This builds the same Nettle with src/https/nettle-2.7.1-armv8.patch (by altheus,
# discussion 117), which uses the CPU's AES and PMULL instructions when the kernel reports them,
# and the plugin that loads it in LG's player only (src/https/gstsoupfast.c).
#
# Target ABI (OLED C1 03.53.45 and OLED CX 04.64.00, whose libnettle has the same code): ELF32 ARM,
# EABI5 soft-float calls, glibc 2.28.
#
# Output in webos25/restore/https-out/:
#   libnettle-fast.so   soname libnettle.so.4; the boot script copies it under that name
#   libgstsoup.so       src/https/gstsoupfast.c
#   BUILD-REPORT.txt    ELF headers, NEEDED, max GLIBC, exports, the comparison in qemu
#
# The comparison runs random AES-GCM jobs through this build and an unpatched one, on a CPU with
# the instructions and on one without. With LG_NETTLE=<LG's own libnettle.so.4.7> it runs them
# against that file too. The report leaves that part out, as LG's file is not in the repository.
#
# Usage:  [LG_NETTLE=file] bash build-https.sh [out-dir]
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT=${1:-${OUT:-$HERE/https-out}}
mkdir -p "$OUT"
LG=()
[ -z "${LG_NETTLE:-}" ] || LG=(-v "$(cd "$(dirname "$LG_NETTLE")" && pwd)":/lg:ro -e LG_NETTLE="/lg/$(basename "$LG_NETTLE")")

if command -v docker >/dev/null 2>&1; then
  OCI=docker
elif command -v podman >/dev/null 2>&1; then
  OCI=podman
else
  echo "need docker or podman on PATH" >&2; exit 1
fi

$OCI run --rm -i -v "$HERE/src":/src:ro -v "$OUT":/out ${LG[@]+"${LG[@]}"} \
  debian:11-slim /bin/bash -euo pipefail -s <<'CONTAINER_EOF'
export DEBIAN_FRONTEND=noninteractive
echo 'deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/20250601T000000Z bullseye main' > /etc/apt/sources.list
rm -rf /etc/apt/sources.list.d/*
printf 'Package: *\nPin: origin "snapshot.debian.org"\nPin-Priority: 1001\n' > /etc/apt/preferences.d/snapshot
apt-get -qq -o Acquire::Retries=5 update
apt-get -qq -o Acquire::Retries=5 install -y --allow-downgrades --no-install-recommends \
  ca-certificates curl patch make m4 autotools-dev gcc libc6-dev gcc-arm-linux-gnueabi libc6-dev-armel-cross qemu-user-static > /tmp/apt.log 2>&1

cd /tmp
curl -fsSL --retry 5 -O https://ftp.gnu.org/gnu/nettle/nettle-2.7.1.tar.gz
echo 'bc71ebd43435537d767799e414fce88e521b7278d48c860651216e1fc6555b40  nettle-2.7.1.tar.gz' | sha256sum -c >/dev/null

build() { # directory, patch or nothing
  mkdir "$1"; tar xzf nettle-2.7.1.tar.gz -C "$1" --strip-components=1; cd "$1"
  [ -z "${2:-}" ] || patch -s -p1 < "$2"
  cp /usr/share/misc/config.* .   # 2013's copies don't know newer build machines
  ./configure --build="$(./config.guess)" --host=armv7l-linux-gnueabi CC=arm-linux-gnueabi-gcc \
    CFLAGS="-O2 -march=armv7-a -mfloat-abi=soft" --disable-openssl --disable-documentation --disable-public-key > configure.log 2>&1
  make -j"$(nproc)" libnettle.so > make.log 2>&1 || { tail -20 make.log; exit 1; }
  mkdir -p inc/nettle; cp *.h inc/nettle/; cd ..
}
build stock
build fast /src/https/nettle-2.7.1-armv8.patch
arm-linux-gnueabi-strip --strip-unneeded -o /out/libnettle-fast.so fast/libnettle.so
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -shared -fPIC -O2 -std=gnu11 -Wall -Wextra -Werror \
  -fvisibility=hidden -ffile-prefix-map=/src=. -o /out/libgstsoup.so /src/https/gstsoupfast.c -ldl \
  -Wl,--no-undefined -Wl,-soname,libgstsoup.so
arm-linux-gnueabi-strip --strip-unneeded /out/libgstsoup.so
arm-linux-gnueabi-gcc -O2 -march=armv7-a -Ifast -o /tmp/gcm-compare /src/test/https/gcm-compare.c -ldl

names() { arm-linux-gnueabi-nm -D --defined-only "$1" | awk '{print $3}' | sort; }
compare() { # name, file. Two CPUs at once: max has the AES instructions, cortex-a15 runs the old code.
  diff <(names "$2") <(names /out/libnettle-fast.so) && echo "$1: same exported names"
  for cpu in max cortex-a15; do
    qemu-arm-static -L /usr/arm-linux-gnueabi -cpu $cpu /tmp/gcm-compare "$2" /out/libnettle-fast.so 6000 > "/tmp/$cpu.txt" & eval "p_${cpu%%-*}=$!"
  done
  wait "$p_max" && wait "$p_cortex" || { cat /tmp/max.txt /tmp/cortex-a15.txt; exit 1; }
  for cpu in max cortex-a15; do echo "$1, cpu $cpu: $(cat "/tmp/$cpu.txt")"; done
}
{
  echo "=== faster HTTPS decryption for webOS 6 (GNU Nettle 2.7.1) ==="
  echo "toolchain: $(arm-linux-gnueabi-gcc --version | head -1)"
  for so in libnettle-fast.so libgstsoup.so; do
    f=/out/$so
    echo; echo "=== $so ==="
    arm-linux-gnueabi-readelf -h "$f" | grep -E "Class|Machine|Flags"
    arm-linux-gnueabi-readelf -h "$f" | grep -q "Flags: *0x5000200" || { echo "ERROR: ABI"; exit 1; }
    arm-linux-gnueabi-readelf -d "$f" | grep -E "NEEDED|SONAME|RPATH|RUNPATH"
    ! arm-linux-gnueabi-readelf -d "$f" | grep -qE "RPATH|RUNPATH" || { echo "ERROR: rpath"; exit 1; }
    max=$(arm-linux-gnueabi-objdump -T "$f" | grep -oE "GLIBC_[0-9.]+" | sed 's/GLIBC_//' | sort -uV | tail -1)
    echo "max GLIBC: $max"
    [ "$(printf '%s\n2.28\n' "$max" | sort -V | tail -1)" = 2.28 ] || { echo "ERROR: needs glibc $max"; exit 1; }
    sha256sum "$f"; stat -c '%s bytes' "$f"
  done
  echo; echo "=== exports of libgstsoup.so ==="
  names /out/libgstsoup.so
  [ "$(names /out/libgstsoup.so)" = gst_plugin_soup_get_desc ] || { echo "ERROR: exports"; exit 1; }
  echo; echo "=== random AES-GCM jobs against the unpatched build ==="
  compare "unpatched Nettle 2.7.1" stock/libnettle.so
} > /out/BUILD-REPORT.txt || { cat /out/BUILD-REPORT.txt; exit 1; }
cat /out/BUILD-REPORT.txt
[ -z "${LG_NETTLE:-}" ] || compare "LG's own file" "$LG_NETTLE"
CONTAINER_EOF
echo "Artifacts in $OUT"
