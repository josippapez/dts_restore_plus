#!/usr/bin/env bash
#
# build-c9.sh -- The two plugins of the LG C9 (webOS 4, GStreamer 1.14.1, glibc 2.24) that differ
# from the CX's and the C1's. Its MKV reader is the C1's p7-114-out/libgstmatroska.so as it is.
#
#   libgsttruehddec.so  build-gst114.sh again, for an older glibc: the CX's file needs
#                       fcntl64@GLIBC_2.28.
#   libgstdovip7.so     build-p7-114.sh again, for the C9's librpu_m.so (05.50.00). Its parser
#                       reports 17082010 bytes where the C1's reports 17082016, and it stores the
#                       active area (L5) at the same offset as the C1's, +6. The size is changed in
#                       a copy of the source, so the other TVs' plugins stay byte for byte the same.
#
# No C9 has run either file. They were tried in QEMU with the C9's own firmware.
#
# Output: ${OUT:-webos25/restore/c9-out}/{libgsttruehddec.so,libgstdovip7.so,BUILD-REPORT.txt}
# Usage:  bash build-c9.sh [src-cache-dir] [out-dir]
# Env:    OUT=<dir>, CLEAN=0 keeps the container images, SKIP_TESTS=1.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SRCDIR=${1:-${TMPDIR:-/tmp}/c9-src}
OUT=${2:-${OUT:-$HERE/c9-out}}
mkdir -p "$OUT" "$SRCDIR"

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

GLIBC_CEILING=2.24 IMAGE=dts25-c9-armel \
EXTRA_SYMVER='__asm__(".symver fcntl64,fcntl@GLIBC_2.4");' \
  bash "$HERE/build-gst114.sh" "$SRCDIR/gst114" "$OUT"

mkdir -p "$TMP/dovi" "$TMP/out"
cp "$HERE/src/gstdovip7.c" "$TMP/dovi/"
sed 's/17082016/17082010/g' "$HERE/src/dovi-rpu-normalize.h" > "$TMP/dovi/dovi-rpu-normalize.h"
n=$(grep -c 'size [!=]= 17082010' "$TMP/dovi/dovi-rpu-normalize.h")
[ "$n" = 2 ] || { echo "PATCH FAILED: the parser size is checked on $n lines, expected 2" >&2; exit 1; }
DOVI_SRC="$TMP/dovi" bash "$HERE/build-p7-114.sh" "$SRCDIR/p7-114" "$TMP/out"
cp "$TMP/out/libgstdovip7.so" "$OUT/"
# What the switch pairs it with: the reader this build made has to be the committed one.
cmp "$TMP/out/libgstmatroska.so" "$HERE/p7-114-out/libgstmatroska.so"

echo "Artifacts in $OUT"
