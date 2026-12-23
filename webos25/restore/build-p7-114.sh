#!/usr/bin/env bash
#
# build-p7-114.sh -- Reproducible cross-build of Dolby Vision Profile 7 support
# for webOS 6 (LG OLED C1/G1, GStreamer 1.16.2, glibc 2.28) and any webOS TV
# running GStreamer 1.14 through 1.24+:
#
#   1. libgstdovip7.so   -- thin GstBin wrapper around stock h265parse
#                           (src/gstdovip7.c + src/dovi-rpu-normalize.h) that
#                           strips EL (NAL 63) and normalizes P7 RPU (NAL 62)
#                           via LG's native /usr/lib/librpu_m.so.
#   2. libgstmatroska.so -- LG's public GStreamer 1.14.4 matroskademux built
#                           with -DDOLBYHDR_SUPPORT and the two DV Profile 7
#                           patches from build-demux.sh (dv_profile <= 7 gated
#                           on /run/dts25/p7-dv, and BlockAddIDExtraData gated
#                           on dvcC/dvvC so hvcE never overwrites dv_profile),
#                           and fewer gap events for subtitle tracks.
#
# Built on pinned debian:11-slim (armel cross-toolchain, meson 0.56.2) against
# pinned LG GStreamer 1.14.4 commits so both binaries rebuild byte for byte.
#
# Output: ${OUT:-webos25/restore/p7-114-out}/{libgstdovip7.so,libgstmatroska.so}
# Usage:  bash build-p7-114.sh [src-cache-dir] [out-dir]
# Env:    OUT=<dir>, CLEAN=0 to keep the container image for faster re-runs.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SRCDIR=${1:-${TMPDIR:-/tmp}/p7-114-src}
OUT=${2:-${OUT:-$HERE/p7-114-out}}
SNAPSHOT=20250601T000000Z   # last debian snapshot with armel in bullseye/main
GLIBC_CEILING=2.17
IMAGE=dts25-p7-114-armel
CLEAN=${CLEAN:-1}

# Pinned commits of LG's public GStreamer 1.14.4 (`lg` branch) for reproducibility.
GST_CORE_REF=a735eacc4f13404703749aa8cbf6585fa9f4f7e7
GST_BASE_REF=db76a9b49709ef30bd399037d5c3cab1bb66325e
GST_GOOD_REF=68ab3cad1ed82abb2e67359f2bbe501c0c58ab65

if command -v docker >/dev/null 2>&1; then
  OCI=docker
elif command -v podman >/dev/null 2>&1; then
  OCI=podman
else
  echo "need docker or podman on PATH" >&2; exit 1
fi

CTX=$(mktemp -d)
trap 'rm -rf "$CTX"' EXIT
mkdir -p "$OUT" "$CTX/src" "$SRCDIR"

clone_pinned() {
  local repo=$1 ref=$2
  if [ ! -d "$SRCDIR/$repo/.git" ]; then
    git init -q "$SRCDIR/$repo"
    git -C "$SRCDIR/$repo" remote add origin "https://github.com/lgstreamer/$repo.git"
  fi
  if [ "$(git -C "$SRCDIR/$repo" rev-parse HEAD 2>/dev/null || true)" != "$ref" ]; then
    git -C "$SRCDIR/$repo" fetch -q --depth 1 origin "$ref"
    git -C "$SRCDIR/$repo" checkout -q --detach "$ref"
  fi
  local ver
  ver=$(sed -n 's/^AC_INIT(\[[^]]*\],\[\([0-9.]*\)\].*/\1/p' "$SRCDIR/$repo/configure.ac" | head -1)
  [ "$ver" = "1.14.4" ] || { echo "$repo is $ver, expected 1.14.4" >&2; exit 1; }
  echo "$repo: $ver @ $ref"
  rsync -a --exclude .git "$SRCDIR/$repo" "$CTX/src/"
}

clone_pinned gstreamer        "$GST_CORE_REF"
clone_pinned gst-plugins-base "$GST_BASE_REF"
clone_pinned gst-plugins-good "$GST_GOOD_REF"

# ---------------------------------------------------------------------------
# DOLBY VISION PROFILE 7 (MKV) PATCHES -- identical to build-demux.sh:
#   1. Gate P7 Dolby Vision signalling on /run/dts25/p7-dv (falls back to HDR10
#      whenever the P7 RPU parser is not active).
#   2. Gate BlockAddIDExtraData parsing on BlockAddIDType dvcC (1685480259) or
#      dvvC (1685485123) so hvcE never overwrites dv_profile.
# ---------------------------------------------------------------------------
MKVDEMUX="$CTX/src/gst-plugins-good/gst/matroska/matroska-demux.c"

perl - "$MKVDEMUX" <<'DV7GATE_PL'
use strict; use warnings;
local $/; my $f = shift; open my $fh, '<', $f or die "$f: $!"; my $s = <$fh>; close $fh;
my $n = ($s =~ s{(\n#define GST_CAT_DEFAULT [a-z_]+\n)}{$1\n/* dts_restore_plus: P7 as Dolby Vision only while our RPU parser is bound */\nstatic gboolean\ndts_restore_p7_dv (void)\n{\n  return g_file_test ("/run/dts25/p7-dv", G_FILE_TEST_EXISTS);\n}\n}g);
die "DV7 GATE PATCH FAILED: expected 1 GST_CAT_DEFAULT anchor in $f, got $n\n" if $n != 1;
open my $out, '>', $f or die "$f: $!"; print $out $s; close $out;
DV7GATE_PL

perl - "$MKVDEMUX" <<'DV7_PL'
use strict; use warnings;
local $/; my $f = shift; open my $fh, '<', $f or die "$f: $!"; my $s = <$fh>; close $fh;
my $n;
$n = $s =~ s~if \(demux->dv_profile == 7\) \{(\n\s*GST_DEBUG_OBJECT \(demux,\n\s*)"Dolby Vision profile 7 is not supported, but can play as HDR10\."(\);\n\s*return TRUE;\n\s*\} else if \(demux->dv_profile )< 7\) \{~if (demux->dv_profile == 7 && !dts_restore_p7_dv ()) {$1"Dolby Vision profile 7 without our RPU parser plays as HDR10."$2<= 7) {~g;
die "DV7 PATCH FAILED: P7 HDR10 gate matched ${\($n||0)} times in $f\n" unless $n && $n == 1;
$n = $s =~ s~(      case GST_MATROSKA_ID_BLOCKADDITIONMAPPING:\{\n)~$1        guint64 map_type = 0;\n~g;
die "DV7 PATCH FAILED: BlockAdditionMapping case matched ${\($n||0)} times in $f\n" unless $n && $n == 1;
$n = $s =~ s~("BlockAdditionMapping BlockAddIDType: %" G_GUINT64_FORMAT,\n\s*num\);\n)~$1              map_type = num;\n~g;
die "DV7 PATCH FAILED: BlockAddIDType debug matched ${\($n||0)} times in $f\n" unless $n && $n == 1;
$n = $s =~ s~(&size\)\) != GST_FLOW_OK\)\n\s*break;\n\n)( *)(demux->dv_profile = \(data\[2\] >> 1\) & 0x7f;)~$1$2/* dts_restore_plus: only dvcC/dvvC carry a DOVI config (hvcE is the EL's HEVC config) */\n$2if (map_type != 1685480259 && map_type != 1685485123) {\n$2  g_free (data);\n$2  break;\n$2}\n\n$2$3~g;
die "DV7 PATCH FAILED: DOVI extradata parse matched ${\($n||0)} times in $f\n" unless $n && $n == 1;
open my $out, '>', $f or die "$f: $!"; print $out $s; close $out;
DV7_PL

echo "=== DV7 matroska patch verification ==="
grep -n 'demux->dv_profile <= 7' "$MKVDEMUX" \
  || { echo "PATCH FAILED: no dv_profile <= 7 in $MKVDEMUX"; exit 1; }
grep -n 'map_type != 1685480259 && map_type != 1685485123' "$MKVDEMUX" \
  || { echo "PATCH FAILED: extradata not gated on dvcC/dvvC in $MKVDEMUX"; exit 1; }
echo "=== DV7 matroska patch OK ==="

# ---------------------------------------------------------------------------
# SUBTITLE GAP PATCH: once a subtitle track is 0.5 s behind, the demuxer sends it
# a gap event that leaves it exactly 0.5 s behind, so it needs another on almost
# every packet. With 30+ subtitle tracks that takes most of the C1's CPU. Wait
# until the track is 1 s behind instead; the gap still ends at the same place.
# Audio and video tracks keep their 3 s limit.
# ---------------------------------------------------------------------------
perl - "$MKVDEMUX" <<'SUBGAP_PL'
use strict; use warnings;
local $/; my $f = shift; open my $fh, '<', $f or die "$f: $!"; my $s = <$fh>; close $fh;
my $n = ($s =~ s~(        )context->pos \+ gap_threshold < demux->common\.segment\.position\) \{~$1/* dts_restore_plus: subtitle tracks wait for twice the limit, or they get a gap per packet */\n$1context->pos + (context->type == GST_MATROSKA_TRACK_TYPE_SUBTITLE ?\n$1    2 * gap_threshold : gap_threshold) < demux->common.segment.position) {~g);
die "SUBTITLE GAP PATCH FAILED: gap condition matched ${\($n||0)} times in $f\n" unless $n && $n == 1;
open my $out, '>', $f or die "$f: $!"; print $out $s; close $out;
SUBGAP_PL
echo "=== subtitle gap patch OK ==="

# ---------------------------------------------------------------------------
# LG meson bug (build-system only -- NOT a source patch): gst/isomp4_1_8
# requires LG's out-of-tree gstreamer-subtitle-1.0 library which is not built
# by gst-plugins-base's meson.build. We only build gst/matroska.
# ---------------------------------------------------------------------------
perl -0pi -e "s/^subdir\('isomp4_1_8'\)\n//m" "$CTX/src/gst-plugins-good/gst/meson.build"

cat > "$CTX/cross-armel.txt" <<'EOF'
[binaries]
c = 'arm-linux-gnueabi-gcc'
cpp = 'arm-linux-gnueabi-g++'
ar = 'arm-linux-gnueabi-ar'
strip = 'arm-linux-gnueabi-strip'
objcopy = 'arm-linux-gnueabi-objcopy'
ld = 'arm-linux-gnueabi-ld'
pkgconfig = 'pkg-config'

[properties]
pkg_config_libdir = '/opt/gst/lib/pkgconfig:/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig'
c_args = ['-DDOLBYHDR_SUPPORT', '-ffile-prefix-map=/src=.', '-ffile-prefix-map=/work=.']

[host_machine]
system = 'linux'
cpu_family = 'arm'
cpu = 'armv7'
endian = 'little'
EOF

cat > "$CTX/build-inside.sh" <<EOF
#!/bin/bash
set -euo pipefail
SRC=/src; WORK=/work; PREFIX=/opt/gst; CROSS=/cross-armel.txt; OUT=/out
GLIBC_CEILING=$GLIBC_CEILING
mkdir -p "\$WORK" "\$OUT"
export PATH="\$PREFIX/bin:\$PATH"
export PKG_CONFIG_LIBDIR="\$PREFIX/lib/pkgconfig:/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig"

COMMON="--cross-file \$CROSS --prefix \$PREFIX --libdir lib --buildtype release
  -Ddisable_introspection=true -Ddisable_examples=true -Ddisable_gtkdoc=true"

meson setup "\$WORK/core" "\$SRC/gstreamer" \$COMMON \
  -Dbuild_tools=false -Ddisable_libunwind=true \
  -Dwith-ptp-helper-permissions=setuid-root
ninja -C "\$WORK/core" install

meson setup "\$WORK/base" "\$SRC/gst-plugins-base" \$COMMON
ninja -C "\$WORK/base" install

meson setup "\$WORK/good" "\$SRC/gst-plugins-good" \$COMMON
ninja -C "\$WORK/good" gst/matroska/libgstmatroska.so

cp "\$WORK/good/gst/matroska/libgstmatroska.so" "\$OUT/"
arm-linux-gnueabi-strip --strip-unneeded "\$OUT/libgstmatroska.so"
# Debian's bz2 soname is libbz2.so.1.0; webOS only ships libbz2.so.1.
patchelf --replace-needed libbz2.so.1.0 libbz2.so.1 "\$OUT/libgstmatroska.so"

# Build libgstdovip7.so against the same 1.14.4 headers so one binary loads on 1.14..1.24+.
CF=\$(pkg-config --cflags gstreamer-1.0)
LB=\$(pkg-config --libs   gstreamer-1.0)
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -shared -fPIC -O2 \
  -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -Werror \
  -ffile-prefix-map=/dovi=. \
  -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_40 \
  -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_40 \
  -DVERSION='"1.14.4-webosdovip7"' -DPACKAGE='"gst-plugins-bad"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  \$CF -o "\$OUT/libgstdovip7.so" /dovi/gstdovip7.c \$LB -ldl \
  -Wl,--no-undefined -Wl,--as-needed
arm-linux-gnueabi-strip --strip-unneeded "\$OUT/libgstdovip7.so"

verify() {
  local name=\$1 so="\$OUT/libgst\$1.so"
  echo; echo "===== libgst\$name.so ====="
  arm-linux-gnueabi-readelf -h "\$so" | grep -E "Class|Machine|Flags"
  local flags
  flags=\$(arm-linux-gnueabi-readelf -h "\$so" | sed -n 's/.*Flags: *\(0x[0-9a-f]*\).*/\1/p')
  [ "\$flags" = 0x5000200 ] || { echo "ERROR: e_flags \$flags"; exit 1; }
  arm-linux-gnueabi-readelf -d "\$so" | grep -E "NEEDED|RPATH|RUNPATH" || true
  if arm-linux-gnueabi-readelf -d "\$so" | grep -qE "RPATH|RUNPATH"; then echo "ERROR: rpath"; exit 1; fi
  local max
  max=\$(arm-linux-gnueabi-objdump -T "\$so" | grep -oE 'GLIBC_[0-9.]+' | sed 's/GLIBC_//' | sort -uV | tail -1)
  echo "max GLIBC_\$max (ceiling \$GLIBC_CEILING)"
  [ "\$(printf '%s\n%s\n' "\$max" "\$GLIBC_CEILING" | sort -V | tail -1)" = "\$GLIBC_CEILING" ] \
    || { echo "ERROR: needs GLIBC_\$max > \$GLIBC_CEILING"; exit 1; }
  arm-linux-gnueabi-nm -D --defined-only "\$so" | grep -q " gst_plugin_\${name}_get_desc\$" \
    || { echo "ERROR: gst_plugin_\${name}_get_desc not exported"; exit 1; }
  sha256sum "\$so"; ls -l "\$so"
}

verify matroska
verify dovip7
arm-linux-gnueabi-readelf -d "\$OUT/libgstmatroska.so" | grep -Fq '[libbz2.so.1]' \
  || { echo "ERROR: libbz2.so.1 not linked in libgstmatroska.so"; exit 1; }
grep -aFq 'without our RPU parser' "\$OUT/libgstmatroska.so" \
  || { echo "ERROR: DV7 gate string missing in libgstmatroska.so"; exit 1; }
grep -aFq '/run/dts25/p7-dv' "\$OUT/libgstmatroska.so" \
  || { echo "ERROR: DV7 gate path missing in libgstmatroska.so"; exit 1; }
echo "BUILD OK"
EOF
chmod +x "$CTX/build-inside.sh"

cat > "$CTX/Dockerfile" <<EOF
FROM debian:11-slim
ARG SNAPSHOT=$SNAPSHOT
RUN dpkg --add-architecture armel && \\
    printf 'deb http://snapshot.debian.org/archive/debian/%s bullseye main\\n' "\$SNAPSHOT" > /etc/apt/sources.list && \\
    rm -f /etc/apt/sources.list.d/*.list && \\
    printf 'Package: *\\nPin: origin "snapshot.debian.org"\\nPin-Priority: 1001\\n' > /etc/apt/preferences.d/snapshot && \\
    apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 -o Acquire::Check-Valid-Until=false update && \\
    DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 -y --allow-downgrades dist-upgrade && \\
    DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 install -y --no-install-recommends \\
      build-essential gcc-arm-linux-gnueabi g++-arm-linux-gnueabi \\
      meson ninja-build pkg-config flex bison python3 \\
      libglib2.0-dev-bin libglib2.0-dev:armel zlib1g-dev:armel libbz2-dev:armel \\
      file binutils patchelf && \\
    rm -rf /var/lib/apt/lists/*
COPY cross-armel.txt /cross-armel.txt
COPY build-inside.sh /build-inside.sh
RUN chmod +x /build-inside.sh
EOF

$OCI build --build-arg SNAPSHOT=$SNAPSHOT -t "$IMAGE" "$CTX"
$OCI run --rm -v "$CTX/src":/src:ro -v "$HERE/src":/dovi:ro -v "$OUT":/out "$IMAGE" /build-inside.sh

if [ "$CLEAN" = "1" ]; then
  $OCI rmi -f "$IMAGE" >/dev/null 2>&1 || true
fi
echo "Artifacts in $OUT"
