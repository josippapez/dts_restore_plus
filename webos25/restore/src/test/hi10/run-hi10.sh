#!/usr/bin/env bash
# run-hi10.sh -- tests hi10-out/libgsthi10dec.so in qemu with stand-ins for LG's parts.
# The films are made here, and the pictures are compared with another FFmpeg (Debian's).
#
# Usage:  bash src/test/hi10/run-hi10.sh [folder with libgsthi10dec.so]
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SO=$(cd "${1:-$HERE/../../../hi10-out}" && pwd)
if command -v docker >/dev/null 2>&1; then OCI=docker; else OCI=podman; fi
$OCI run --rm -i -m 3g -v "$HERE":/t:ro -v "$SO":/so:ro debian:12-slim /bin/bash -euo pipefail -s <<'CONTAINER_EOF'
export DEBIAN_FRONTEND=noninteractive
# The snapshot of the build scripts.
rm -f /etc/apt/sources.list.d/debian.sources
printf 'deb [check-valid-until=no] http://snapshot.debian.org/archive/debian/20250601T000000Z bookworm main\n' > /etc/apt/sources.list
printf 'Package: *\nPin: origin "snapshot.debian.org"\nPin-Priority: 1001\n' > /etc/apt/preferences.d/snapshot
dpkg --add-architecture armel
apt-get -o Acquire::Retries=5 update -qq
apt-get -o Acquire::Retries=5 -y -qq --allow-downgrades dist-upgrade >/dev/null
apt-get -o Acquire::Retries=5 install -y -qq --no-install-recommends gcc-arm-linux-gnueabi pkg-config python3 ffmpeg \
  qemu-user libgstreamer1.0-dev:armel libgstreamer-plugins-base1.0-dev:armel gstreamer1.0-plugins-base:armel \
  gstreamer1.0-plugins-good:armel gstreamer1.0-plugins-bad:armel >/dev/null
bash /t/inside.sh
CONTAINER_EOF
