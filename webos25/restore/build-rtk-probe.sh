#!/usr/bin/env bash
#
# build-rtk-probe.sh — Cross-build probe-out/rtk-mat-probe (src/rtk-mat-probe.c), a test
# program a tester runs once on a Realtek TV. It isn't part of the app. 32-bit ARM, EABI5
# soft-float, glibc 2.35, like build-edid.sh. Requires Docker.
#
# Its two clips are 2 seconds of 5.1 tones (300, 500, 700, 60, 900 and 1100 Hz), made once:
#   G='aevalsrc=0.25*sin(300*2*PI*t)|0.25*sin(500*2*PI*t)|...:c=5.1:s=48000:d=2'
#   ffmpeg -f lavfi -i "$G" -sample_fmt s16 -c:a truehd -strict -2 src/rtk-probe/tones.thd
#   ffmpeg -f lavfi -i "$G" -c:a ac3 -b:a 448k src/rtk-probe/tones.ac3
#
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${OUT:-$HERE/probe-out}"
mkdir -p "$OUT"

docker run --rm -i \
  -v "$HERE/src":/work:ro \
  -v "$OUT":/out \
  -e GLIBC_CEILING=2.35 \
  debian:12-slim /bin/bash -euo pipefail -s <<'CONTAINER_EOF'
    export DEBIAN_FRONTEND=noninteractive
    SNAPSHOT=20250601T000000Z
    rm -f /etc/apt/sources.list.d/debian.sources
    printf 'deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/%s bookworm main\n' "$SNAPSHOT" > /etc/apt/sources.list
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends \
      gcc-arm-linux-gnueabi libc6-dev-armel-cross binutils file >/dev/null 2>&1

    BIN=/out/rtk-mat-probe
    cd /work
    # DeliverData has to be visible to LG's library: see the comment on it.
    arm-linux-gnueabi-gcc -O2 -Wall -Wextra -Werror -std=gnu11 -o "$BIN" rtk-mat-probe.c \
      -Wl,--export-dynamic-symbol=DeliverData -ldl -lm -lpthread
    arm-linux-gnueabi-strip --strip-unneeded "$BIN"
    file -b "$BIN" | cut -d, -f1-4
    arm-linux-gnueabi-readelf -h "$BIN" | grep -q "soft-float ABI" || { echo "ERROR: not a soft-float build"; exit 1; }
    arm-linux-gnueabi-readelf -Ws --dyn-syms "$BIN" | grep -q " FUNC .* GLOBAL .* DeliverData$" || { echo "ERROR: DeliverData is not exported"; exit 1; }
    MAXG=$(arm-linux-gnueabi-readelf -Ws "$BIN" | grep -oE "GLIBC_[0-9.]+" | sed 's/GLIBC_//' | sort -uV | tail -1)
    HIGH=$(printf '%s\n%s\n' "$MAXG" "$GLIBC_CEILING" | sort -V | tail -1)
    [ "$HIGH" = "$GLIBC_CEILING" ] || { echo "ERROR: needs GLIBC_$MAXG > ceiling $GLIBC_CEILING"; exit 1; }
    echo "max GLIBC: $MAXG"
    sha256sum "$BIN"
CONTAINER_EOF
