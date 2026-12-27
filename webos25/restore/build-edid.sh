#!/usr/bin/env bash
#
# build-edid.sh — Cross-build the LD_PRELOAD hooks for LG's HDMI and eARC
# services: libedidaudio.so keeps "Show DTS tracks in apps" out of the
# HDMI-input EDID (src/edidaudio.c, loaded into /usr/sbin/eim), and
# libearcdtsx.so lists DTS:X for a receiver that lists DTS-HD without it
# (src/earcdtsx.c, loaded into /usr/sbin/arccontroller), and libedidhdmi.so lists
# DTS on a C1's HDMI input (src/edidhdmi.c, loaded into eim). All are 32-bit ARM,
# EABI5 soft-float (ld-linux.so.3). libedidaudio.so uses the same container
# recipe as build-switch.sh (glibc 2.35). libearcdtsx.so and libedidhdmi.so
# run on webOS 6, where the C1 has glibc 2.28, so they are built against Ubuntu 18.04's
# glibc 2.27 with the C1 builds' ceiling of 2.17, like build-gst116.sh. Before
# glibc 2.34, dlsym and pthread_once live in libdl and libpthread.
#
# Produces webos25/restore/edid-out/{libedidaudio,libearcdtsx,libedidhdmi}.so. Requires Docker.
#
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
OUT="${OUT:-$HERE/edid-out}"
mkdir -p "$OUT"

# Runs in the container after the toolchain is installed.
BUILD_FN=$(cat <<'BUILD_EOF'
    build() {
      SO=/out/$1
      arm-linux-gnueabi-gcc -shared -fPIC -O2 -Wall -Wextra -Werror -std=gnu11 \
        -o "$SO" "/work/$2" ${LDLIBS:-} -Wl,--no-undefined
      arm-linux-gnueabi-strip --strip-unneeded "$SO"

      echo "=== BUILT $1 ==="
      file -b "$SO" | cut -d, -f1-4
      FLAGS=$(arm-linux-gnueabi-readelf -h "$SO" | grep -E '^\s*Flags:')
      echo "$FLAGS" | grep -q "soft-float ABI" || { echo "ERROR: not a soft-float build: $FLAGS"; exit 1; }
      echo "$FLAGS" | grep -q "Version5 EABI" || { echo "ERROR: not EABI5: $FLAGS"; exit 1; }
      # The hook only works if it exports the exact names the host process calls.
      for SYM in "${@:3}"; do
        arm-linux-gnueabi-readelf -Ws --dyn-syms "$SO" \
          | grep -q " FUNC .* GLOBAL .* $SYM$" \
          || { echo "ERROR: $SYM is not exported"; exit 1; }
      done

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
BUILD_EOF
)

{
  cat <<'CONTAINER_EOF'
    export DEBIAN_FRONTEND=noninteractive
    SNAPSHOT=20250601T000000Z
    rm -f /etc/apt/sources.list.d/debian.sources
    printf 'deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/%s bookworm main\n' "$SNAPSHOT" > /etc/apt/sources.list
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends \
      gcc-arm-linux-gnueabi libc6-dev-armel-cross binutils file >/dev/null 2>&1
CONTAINER_EOF
  echo "$BUILD_FN"
  echo "build libedidaudio.so edidaudio.c _Z23_EDID_CTRL_GetAudioType23EDID_AUDIO_INPUT_TYPE_Tb23EDID_AUDIO_CAPABILITY_Tbbbb _Z30_EDID_CTRL_GetAudioBlockbyType17EDID_AUDIO_TYPE_T"
} | docker run --rm -i \
  -v "$HERE/src":/work:ro \
  -v "$OUT":/out \
  -e GLIBC_CEILING=2.35 \
  debian:12-slim /bin/bash -euo pipefail -s

{
  cat <<'CONTAINER_EOF'
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    apt-get install -y -qq --no-install-recommends \
      gcc-arm-linux-gnueabi libc6-dev-armel-cross binutils-arm-linux-gnueabi file >/dev/null 2>&1
CONTAINER_EOF
  echo "$BUILD_FN"
  echo "build libearcdtsx.so earcdtsx.c ioctl"
  echo "build libedidhdmi.so edidhdmi.c _Z23_EDID_CTRL_GetEDIDTablehP16EDID_CTRL_PARAMSPhPi _Z30_EDID_CTRL_GetAudioBlockbyType17EDID_AUDIO_TYPE_T"
} | docker run --rm -i \
  -v "$HERE/src":/work:ro \
  -v "$OUT":/out \
  -e GLIBC_CEILING=2.17 \
  -e LDLIBS="-ldl -lpthread" \
  ubuntu:18.04 /bin/bash -euo pipefail -s
