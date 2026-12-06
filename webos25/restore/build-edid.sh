#!/usr/bin/env bash
#
# build-edid.sh — Cross-build the LD_PRELOAD hooks for LG's HDMI and eARC
# services: libedidaudio.so keeps "Show DTS tracks in apps" out of the
# HDMI-input EDID (src/edidaudio.c, loaded into /usr/sbin/eim), and
# libearcdtsx.so lists DTS:X for a receiver that lists DTS-HD without it
# (src/earcdtsx.c, loaded into /usr/sbin/arccontroller). Same target ABI and
# container recipe as build-switch.sh: 32-bit ARM, EABI5 soft-float
# (ld-linux.so.3), glibc 2.35.
#
# Produces webos25/restore/edid-out/{libedidaudio.so,libearcdtsx.so}. Requires Docker.
#
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${OUT:-$HERE/edid-out}"
GLIBC_CEILING=2.35
mkdir -p "$OUT"

docker run --rm -i \
  -v "$HERE/src":/work:ro \
  -v "$OUT":/out \
  -e GLIBC_CEILING="$GLIBC_CEILING" \
  debian:12-slim /bin/bash -euo pipefail -s <<'CONTAINER_EOF'
    export DEBIAN_FRONTEND=noninteractive
    SNAPSHOT=20250601T000000Z
    rm -f /etc/apt/sources.list.d/debian.sources
    printf 'deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/%s bookworm main\n' "$SNAPSHOT" > /etc/apt/sources.list
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends \
      gcc-arm-linux-gnueabi libc6-dev-armel-cross binutils file >/dev/null 2>&1

    build() {
      SO=/out/$1
      arm-linux-gnueabi-gcc -shared -fPIC -O2 -Wall -Wextra -Werror -std=gnu11 \
        -o "$SO" "/work/$2" -Wl,--no-undefined
      arm-linux-gnueabi-strip --strip-unneeded "$SO"

      echo "=== BUILT $1 ==="
      file -b "$SO" | cut -d, -f1-4
      FLAGS=$(arm-linux-gnueabi-readelf -h "$SO" | grep -E '^\s*Flags:')
      echo "$FLAGS" | grep -q "soft-float ABI" || { echo "ERROR: not a soft-float build: $FLAGS"; exit 1; }
      echo "$FLAGS" | grep -q "Version5 EABI" || { echo "ERROR: not EABI5: $FLAGS"; exit 1; }
      # The hook only works if it exports the exact name the host process calls.
      arm-linux-gnueabi-readelf -Ws --dyn-syms "$SO" \
        | grep -q " FUNC .* GLOBAL .* $3$" \
        || { echo "ERROR: $3 is not exported"; exit 1; }

      echo "=== NEEDED ==="
      arm-linux-gnueabi-readelf -d "$SO" | grep -E "NEEDED" | grep -oE "\[.*\]"
      MAXG=$(arm-linux-gnueabi-readelf -Ws "$SO" | grep -oE "GLIBC_[0-9.]+" | sed 's/GLIBC_//' | sort -uV | tail -1)
      echo "max GLIBC: ${MAXG:-none}"
      if [ -n "${MAXG:-}" ]; then
        HIGH=$(printf '%s\n%s\n' "$MAXG" "$GLIBC_CEILING" | sort -V | tail -1)
        [ "$HIGH" = "$GLIBC_CEILING" ] || { echo "ERROR: needs GLIBC_$MAXG > ceiling $GLIBC_CEILING"; exit 1; }
      fi
      echo "md5: $(md5sum "$SO" | cut -d' ' -f1)"
    }
    build libedidaudio.so edidaudio.c _Z23_EDID_CTRL_GetAudioType23EDID_AUDIO_INPUT_TYPE_Tb23EDID_AUDIO_CAPABILITY_Tbbbb
    build libearcdtsx.so earcdtsx.c ioctl
CONTAINER_EOF
