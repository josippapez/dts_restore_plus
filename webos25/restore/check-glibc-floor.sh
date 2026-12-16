#!/bin/sh
# check-glibc-floor.sh -- the committed DTS:X hook must load on webOS 6.
#
# The DTS:X switch shows on any TV whose arccontroller reads its env file, the C1
# included, and a C1 on 03.53.45 has glibc 2.28. A libearcdtsx.so that needed
# GLIBC_2.34 never loaded there, and every press failed.
#
# Usage: sh webos25/restore/check-glibc-floor.sh
# Exit 0 = loads on glibc 2.28, 1 = needs a newer glibc.
set -u

here=$(dirname "$0")
so="$here/edid-out/libearcdtsx.so"
floor=2.28

[ -r "$so" ] || { echo "check-glibc-floor: cannot read $so" >&2; exit 1; }
max=$(readelf -V "$so" | grep -oE "GLIBC_[0-9.]+" | sed 's/GLIBC_//' | sort -uV | tail -n1)
[ -n "$max" ] || { echo "check-glibc-floor: no GLIBC versions in $so" >&2; exit 1; }
if [ "$(printf '%s\n%s\n' "$max" "$floor" | sort -V | tail -n1)" != "$floor" ]; then
  echo "check-glibc-floor: $so needs GLIBC_$max, newer than webOS 6's $floor. Rebuild it with build-edid.sh." >&2
  exit 1
fi
echo "check-glibc-floor: $so needs GLIBC_$max, OK for glibc $floor"
