#!/bin/bash
# Cross-build the pinned Rust helper using the same armel webOS SDK validated on C2.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=${1:-$HERE/demux-out}
: "${CARGO_TARGET_ARMV7_UNKNOWN_LINUX_GNUEABI_LINKER:?Set to the relocated ARM webOS SDK gcc}"
mkdir -p "$OUT"
cd "$HERE/native-cmv40"
cargo test --locked
cargo build --release --locked --target armv7-unknown-linux-gnueabi
SO=${CARGO_TARGET_DIR:-target}/armv7-unknown-linux-gnueabi/release/libnative_cmv40.so
readelf -h "$SO" | grep -q 'ARM'
readelf -h "$SO" | grep -q 'soft-float ABI'
readelf -Ws "$SO" | grep 'native_cmv40_append_mode' >/dev/null
VERS=$(readelf -V "$SO" | grep -oE 'GLIBC_[0-9.]+' | sort -Vu | tail -n1)
[ "$VERS" = GLIBC_2.4 ] || { echo "Unexpected libc ABI: $VERS" >&2; exit 1; }
rm -f "$OUT/cmv40.sha256"
cp "$SO" "$OUT/libnative_cmv40.so"
echo "Helper built; run build-demux.sh to rebuild parser and fingerprint both."
