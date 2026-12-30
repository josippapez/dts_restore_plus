#!/usr/bin/env bash
#
# build-gst114.sh -- Reproducible cross-build of the TrueHD decoder for LG OLED
# CX, of the DTS decoder for Realtek TVs and of the DTS to Dolby Digital Plus converter
# (webOS 5, GStreamer 1.14.4), and test them under qemu on a 1.14.4 core.
#
# truehddec is the same plugin as the C1/G1 one: src/gst116/gsttruehddec116.c,
# compiled against GStreamer 1.14.4 headers instead of 1.16.2.
# gst_plugin_check_version rejects a plugin whose GST_PLUGIN_DEFINE minor is newer
# than the core's (see build-ts114.sh), so the 1.16 build in gst116-out/ cannot
# load on a CX. dtsdec is the C1/G1 one behind a gate that waits for LG's gains:
# see src/gst116/gstdtsdec114.c. dtseac3parse is src/gst114/gstdtseac3.c.
#
# Target ABI (OLED55CX6LA, firmware 04.64.00, from LG's own audio libraries):
#   ELF32 ARM, EABI5 soft-float (e_flags 0x05000200), glibc 2.28, GStreamer 1.14.4.
#
# Toolchain and sources, all pinned: debian:11-slim from a dated snapshot
# (arm-linux-gnueabi gcc 10, meson 0.56.2), LG's public GStreamer 1.14.4 trees
# at the commits build-p7-114.sh uses, and FFmpeg n4.4.4 with the truehd and mlp
# decoders only, once more with the dca decoder only, and a third time with the dca
# decoder and the eac3 encoder (static, --exclude-libs: no exported av_* symbols). The
# third one is built with NEON, as LG's own libraries are: it decodes and encodes in
# floating point.
#
# Output in webos25/restore/gst114-out/:
#   libgsttruehddec.so  Dolby TrueHD and MLP decoded to stereo PCM
#   libgstdtsdec.so     DTS to an ARC receiver on a Realtek TV, or stereo decode
#   libgstdtseac3.so    DTS to Dolby Digital Plus 5.1, for LG's Dolby decoder
#   BUILD-REPORT.txt    ELF header, NEEDED, max GLIBC, exports, qemu results
#
# Usage:  bash build-gst114.sh [src-cache-dir] [out-dir]
# Env:    OUT=<dir>, CLEAN=0 keeps the container image, SKIP_TESTS=1.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SRCDIR=${1:-${TMPDIR:-/tmp}/gst114-src}
OUT=${2:-${OUT:-$HERE/gst114-out}}
SNAPSHOT=20250601T000000Z   # last debian snapshot with armel in bullseye/main
# The CX's glibc is 2.28 (lib/libc-2.28.so in LG's rootfs). debian:11 has 2.31,
# whose libm exports exp, exp2, log and pow as GLIBC_2.29: a plugin linked
# against them does not load on a CX. symver.h pins those four to the version
# every glibc has, in the plugin and in FFmpeg.
GLIBC_CEILING=2.28
IMAGE=dts25-gst114-armel
CLEAN=${CLEAN:-1}

# repository                tag     commit
PINS='
gstreamer         lg   a735eacc4f13404703749aa8cbf6585fa9f4f7e7  https://github.com/lgstreamer/gstreamer.git
gst-plugins-base  lg   db76a9b49709ef30bd399037d5c3cab1bb66325e  https://github.com/lgstreamer/gst-plugins-base.git
gst-plugins-good  lg   68ab3cad1ed82abb2e67359f2bbe501c0c58ab65  https://github.com/lgstreamer/gst-plugins-good.git
FFmpeg            n4.4.4 71fb6132637a2a430375c24afc381fff8b854fe7 https://github.com/FFmpeg/FFmpeg.git
'

if command -v docker >/dev/null 2>&1; then
  OCI=docker
elif command -v podman >/dev/null 2>&1; then
  OCI=podman
else
  echo "need docker or podman on PATH" >&2; exit 1
fi

CTX=$(mktemp -d)
trap 'rm -rf "$CTX"' EXIT
mkdir -p "$OUT" "$CTX/src" "$CTX/ffctx/src" "$SRCDIR"

echo "$PINS" | while read -r name tag commit url; do
  [ -n "$name" ] || continue
  if [ ! -d "$SRCDIR/$name/.git" ]; then
    git init -q "$SRCDIR/$name"
    git -C "$SRCDIR/$name" remote add origin "$url"
  fi
  if [ "$(git -C "$SRCDIR/$name" rev-parse HEAD 2>/dev/null || true)" != "$commit" ]; then
    git -C "$SRCDIR/$name" fetch -q --depth 1 origin "$commit"
    git -C "$SRCDIR/$name" checkout -q --detach "$commit"
  fi
  echo "$name @ $(git -C "$SRCDIR/$name" rev-parse HEAD)"
done
for p in gstreamer gst-plugins-base gst-plugins-good; do
  ver=$(sed -n 's/^AC_INIT(\[[^]]*\],\[\([0-9.]*\)\].*/\1/p' "$SRCDIR/$p/configure.ac" | head -1)
  [ "$ver" = "1.14.4" ] || { echo "$p is $ver, expected 1.14.4" >&2; exit 1; }
done
# The gst trees are mounted at run time; the image build context holds FFmpeg.
for p in gstreamer gst-plugins-base gst-plugins-good; do
  rsync -a --exclude .git "$SRCDIR/$p" "$CTX/src/"
done
rsync -a --exclude .git "$SRCDIR/FFmpeg" "$CTX/ffctx/src/"

# LG's gst/meson.build lists isomp4_1_8, which needs LG's out-of-tree
# gstreamer-subtitle-1.0 library. The tests only need gst/matroska and gst/isomp4.
perl -0pi -e "s/^subdir\('isomp4_1_8'\)\n//m" "$CTX/src/gst-plugins-good/gst/meson.build"
# And its isomp4 does not link libm, which qtdemux.c's ceil() needs on this toolchain.
perl -0pi -e 's/gstpbutils_dep, zlib_dep\]/gstpbutils_dep, zlib_dep, libm]/ or die' "$CTX/src/gst-plugins-good/gst/isomp4/meson.build"

cat > "$CTX/ffctx/symver.h" <<'EOF'
/* FFmpeg's flags reach its assembly files too, and those take no C. */
#ifndef __ASSEMBLER__
__asm__(".symver exp,exp@GLIBC_2.4");
__asm__(".symver exp2,exp2@GLIBC_2.4");
__asm__(".symver log,log@GLIBC_2.4");
__asm__(".symver pow,pow@GLIBC_2.4");
#endif
EOF

cat > "$CTX/ffctx/cross-armel.txt" <<'EOF'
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
c_args = ['-ffile-prefix-map=/src=.', '-ffile-prefix-map=/work=.']

[host_machine]
system = 'linux'
cpu_family = 'arm'
cpu = 'armv7'
endian = 'little'
EOF

cat > "$CTX/ffctx/build-inside.sh" <<'EOF'
#!/bin/bash
set -euo pipefail
SRC=/src; WORK=/work; PREFIX=/opt/gst; CROSS=/cross-armel.txt; OUT=/out
mkdir -p "$WORK" "$OUT"
export PATH="$PREFIX/bin:$PATH"
export PKG_CONFIG_LIBDIR="$PREFIX/lib/pkgconfig:/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig"
R=$OUT/BUILD-REPORT.txt
q() { local L; L=$(mktemp); "$@" >"$L" 2>&1 && return 0; local r=$?; tail -n 40 "$L"; return $r; }

# The test core: LG's 1.14.4 gstreamer + gst-plugins-base + matroska. 1.14 has
# meson booleans, not feature options (see build-ts114.sh for why orc is left).
COMMON="--cross-file $CROSS --prefix $PREFIX --libdir lib --buildtype release
  -Ddisable_introspection=true -Ddisable_examples=true -Ddisable_gtkdoc=true"
q meson setup "$WORK/core" "$SRC/gstreamer" $COMMON \
  -Dbuild_tools=true -Ddisable_libunwind=true -Dwith-ptp-helper-permissions=setuid-root
q ninja -C "$WORK/core" install
q meson setup "$WORK/base" "$SRC/gst-plugins-base" $COMMON
q ninja -C "$WORK/base" install
q meson setup "$WORK/good" "$SRC/gst-plugins-good" $COMMON
q ninja -C "$WORK/good" gst/matroska/libgstmatroska.so gst/isomp4/libgstisomp4.so
mkdir -p /opt/gstplugins && cp "$WORK/good/gst/matroska/libgstmatroska.so" "$WORK/good/gst/isomp4/libgstisomp4.so" /opt/gstplugins/

exec > >(tee "$R") 2>&1
TEE=$!
trap 'exec >&- 2>&-; wait $TEE' EXIT
echo "=== webOS 5 (GStreamer 1.14.4) truehddec, dtsdec and dtseac3parse build ==="
echo "toolchain: $(arm-linux-gnueabi-gcc --version | head -1)"
echo "gstreamer headers: $(pkg-config --modversion gstreamer-1.0) / base $(pkg-config --modversion gstreamer-audio-1.0)"
echo "glib headers: $(pkg-config --modversion glib-2.0)"

CF=$(pkg-config --cflags gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
LB=$(pkg-config --libs gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -shared -fPIC -O2 \
  -Wall -Wextra -Wno-unused-parameter -Werror \
  -ffile-prefix-map=/plugin=. -include /symver.h \
  -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_40 \
  -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_40 -DGST_DISABLE_DEPRECATED \
  -DVERSION='"1.14.4-webos5truehd"' -DPACKAGE='"gst-plugins-bad"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore (webOS 5)"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/opt/ffthd/include $CF \
  -o /out/libgsttruehddec.so /plugin/gsttruehddec116.c \
  /opt/ffthd/lib/libavcodec.a /opt/ffthd/lib/libavutil.a $LB -lm \
  -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,--as-needed
arm-linux-gnueabi-strip --strip-unneeded /out/libgsttruehddec.so

# dtsdec: the same flags, against the dca FFmpeg.
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=soft -shared -fPIC -O2 \
  -Wall -Wextra -Wno-unused-parameter -Werror \
  -ffile-prefix-map=/plugin=. -include /symver.h \
  -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_40 \
  -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_40 -DGST_DISABLE_DEPRECATED \
  -DVERSION='"1.14.4-webos5dts"' -DPACKAGE='"gst-plugins-bad"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore (webOS 5)"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/opt/ffdca/include $CF \
  -o /out/libgstdtsdec.so /plugin/gstdtsdec114.c \
  /opt/ffdca/lib/libavcodec.a /opt/ffdca/lib/libavutil.a $LB -lm \
  -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,--as-needed
arm-linux-gnueabi-strip --strip-unneeded /out/libgstdtsdec.so

# dtseac3parse: VFP and NEON inside, the same soft-float calls outside.
arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=softfp -mfpu=neon -shared -fPIC -O2 \
  -Wall -Wextra -Wno-unused-parameter -Werror \
  -ffile-prefix-map=/plugin114=. -include /symver.h \
  -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_40 \
  -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_40 -DGST_DISABLE_DEPRECATED \
  -DVERSION='"1.14.4-webos5eac3"' -DPACKAGE='"gst-plugins-bad"' \
  -DGST_PACKAGE_NAME='"WebOS DTS restore (webOS 5)"' \
  -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
  -I/opt/ffeac3/include $CF \
  -o /out/libgstdtseac3.so /plugin114/gstdtseac3.c \
  /opt/ffeac3/lib/libavcodec.a /opt/ffeac3/lib/libswresample.a /opt/ffeac3/lib/libavutil.a $LB -lm \
  -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,--as-needed
arm-linux-gnueabi-strip --strip-unneeded /out/libgstdtseac3.so

# report NAME: the ABI checks of /out/libgstNAME.so.
report() {
name=$1
so=/out/libgst$name.so
echo; echo "===== libgst$name.so ====="
echo; echo "=== ELF header (must be ARM, 0x5000200 soft-float) ==="
arm-linux-gnueabi-readelf -h $so | grep -E "Class|Machine|Flags"
flags=$(arm-linux-gnueabi-readelf -h $so | sed -n 's/.*Flags: *\(0x[0-9a-f]*\).*/\1/p')
[ "$flags" = 0x5000200 ] || { echo "ERROR: e_flags $flags"; exit 1; }
echo; echo "=== dynamic section (no RPATH/RUNPATH) ==="
arm-linux-gnueabi-readelf -d $so | grep -E "NEEDED|RPATH|RUNPATH|SONAME" || true
if arm-linux-gnueabi-readelf -d $so | grep -qE "RPATH|RUNPATH"; then echo "ERROR: rpath"; exit 1; fi
echo; echo "=== GLIBC symbol versions (max must be <= $GLIBC_CEILING) ==="
arm-linux-gnueabi-objdump -T $so | grep -oE "GLIBC_[0-9.]+" | sort -V | uniq -c
max=$(arm-linux-gnueabi-objdump -T $so | grep -oE "GLIBC_[0-9.]+" | sed 's/GLIBC_//' | sort -V | tail -1)
echo "max GLIBC_$max"
[ "$(printf '%s\n%s\n' "$max" "$GLIBC_CEILING" | sort -V | tail -1)" = "$GLIBC_CEILING" ] \
  || { echo "ERROR: needs GLIBC_$max > $GLIBC_CEILING"; exit 1; }
echo; echo "=== exported symbols (plugin entry points only; 0 FFmpeg) ==="
arm-linux-gnueabi-nm -D --defined-only $so | awk '{print $3}' | sort
n=$(arm-linux-gnueabi-nm -D --defined-only $so | grep -cE " (av|ff|avpriv|avcodec|swr)_" || true)
[ "$n" = 0 ] || { echo "ERROR: $n FFmpeg symbols exported"; exit 1; }
arm-linux-gnueabi-nm -D --defined-only $so | grep -q " gst_plugin_${name}_get_desc$" \
  || { echo "ERROR: gst_plugin_${name}_get_desc not exported"; exit 1; }
echo; echo "=== GStreamer/glib imports ==="
arm-linux-gnueabi-nm -D --undefined-only $so | awk '{print $2}' | grep -E "^(gst|g)_" | sort | tr '\n' ' '; echo
echo; sha256sum $so; ls -l $so
}
report truehddec
report dtsdec
report dtseac3

[ -z "${SKIP_TESTS:-}" ] || exit 0

echo; echo "=== qemu-arm tests (GStreamer $(pkg-config --modversion gstreamer-1.0), soft-float) ==="
export QEMU_LD_PREFIX=/usr/arm-linux-gnueabi
export LD_LIBRARY_PATH=$PREFIX/lib:/usr/lib/arm-linux-gnueabi:/lib/arm-linux-gnueabi
export GST_PLUGIN_SYSTEM_PATH=$PREFIX/lib/gstreamer-1.0
export GST_PLUGIN_PATH=/out:/opt/gstplugins
export GST_REGISTRY=/tmp/registry.bin GST_REGISTRY_FORK=no
# Any GLib/GStreamer CRITICAL or WARNING is a test failure, not noise.
export G_DEBUG=fatal-criticals
# qemu-user sometimes aborts a short-buffer pipeline with "The futex facility
# returned an unexpected error code", also with none of our plugins in it.
# Only that abort is retried.
GL() { local n
       for n in 1 2 3 4 5 6; do
         qemu-arm $PREFIX/bin/gst-launch-1.0 -q "$@" 2>/tmp/gl.err && break
         grep -q "futex facility" /tmp/gl.err && [ $n -lt 6 ] && { echo "(qemu futex abort, run again)"; continue; }
         tail -n 5 /tmp/gl.err; return 1
       done
       ! grep -qE "CRITICAL|WARNING" /tmp/gl.err || { head -n 5 /tmp/gl.err; return 1; }; }
INSP() { qemu-arm $PREFIX/bin/gst-inspect-1.0 "$@"; }
fail() { echo "FAIL: $*"; exit 1; }

MKV=/testfiles/TrueHD-5.1.mkv
# The track decoded by a desktop FFmpeg 9.0.2 to S32 5.1(side), then mixed to stereo
# S16 with truehddec's weights by a separate Python script: 191488 frames, hash
# fea0eff3... (what build-gst116.sh checks). LG's 1.14.4 matroskademux, the one a
# CX runs, drops audio blocks that come before the first video key frame (its
# "align the new segment to video key-frame" branch in matroska-demux.c), and
# TrueHD cannot be decoded before the next major sync: the first 640 frames (16
# access units, 13 ms) never reach the decoder. This file's first audio block is
# in front of its video key frame. Every frame after them is bit-exact: the hash
# below is that reference mix without its first 640 frames.
THD_REF=c1b6223b0751bdca55357c6dd4953e43c3a3a9291e9d7fcc8063bcc813267a65

echo "--- 1. truehddec loads in the 1.14.4 core"
INSP truehddec > /tmp/inspect.txt || fail "gst-inspect could not load the plugin"
grep -E "Version|Rank|Long-name|Klass" /tmp/inspect.txt
grep -q "audio/x-true-hd" /tmp/inspect.txt && grep -q "audio/x-mlp" /tmp/inspect.txt || fail "sink caps"

echo "--- 2. matroskademux (1.14.4) -> truehddec: stereo S16LE 48 kHz, bit-exact against the reference mix"
GL filesrc location=$MKV ! matroskademux ! truehddec \
  ! "audio/x-raw,format=S16LE,rate=48000,channels=2" ! filesink location=/tmp/thd.raw
got=$(sha256sum /tmp/thd.raw | cut -d' ' -f1); echo "$(stat -c%s /tmp/thd.raw) bytes $got"
[ "$got" = "$THD_REF" ] || fail "decoded TrueHD differs from the reference mix"
od -An -v -td2 -w2 /tmp/thd.raw | awk '{v=$1<0?-$1:$1; if(v>m)m=v} END{print "peak", m; exit !(m>1000)}' \
  || fail "decoded TrueHD is silent"

echo "--- 3. elementary TrueHD in 1000-byte pieces through the plugin's own parser"
GL filesrc location=$MKV ! matroskademux ! filesink location=/tmp/es.thd
GL filesrc location=/tmp/es.thd blocksize=1000 ! "audio/x-true-hd" ! truehddec \
  ! filesink location=/tmp/thd2.raw
[ "$(sha256sum /tmp/thd2.raw | cut -d' ' -f1)" = "$THD_REF" ] || fail "parser path differs"
echo "identical"

echo "--- 4. decodebin autoplugs truehddec by rank"
GL filesrc location=$MKV ! decodebin ! filesink location=/tmp/thd3.raw
[ "$(sha256sum /tmp/thd3.raw | cut -d' ' -f1)" = "$THD_REF" ] || fail "decodebin did not use truehddec"
echo "identical"

MP4=/testfiles/DTS-in-mp4.mp4
# FFmpeg n4.4.4 `-c copy -f spdif` output of the same track, as in build-gst116.sh:
# 348 bursts of 2048 bytes, 3.7 s.
PT_REF=5cdce24f2e4ca0cc72253786e40094e7cd9d5f23b6f6b2c42658d006bf4c3c33
sha() { sha256sum "$1" | cut -d' ' -f1; }
# The track in an MKV, the container these TVs play DTS from. LG's 1.14.4 qtdemux raises a
# gst_mini_object_unref CRITICAL of its own, also into a fakesink, so it runs once, outside GL.
DTS=/tmp/dts.mkv
G_DEBUG= qemu-arm $PREFIX/bin/gst-launch-1.0 -q filesrc location=$MP4 ! qtdemux name=d d.audio_0 \
  ! matroskamux ! filesink location=$DTS >/dev/null 2>&1 || fail "could not make the DTS MKV"

echo "--- 5. dtsdec loads in the 1.14.4 core"
INSP dtsdec > /tmp/inspect.txt || fail "gst-inspect could not load the plugin"
grep -E "Version|Rank|Long-name|Klass" /tmp/inspect.txt
grep -q "audio/x-dts" /tmp/inspect.txt || fail "sink caps"

echo "--- 6. matroskademux (1.14.4) -> dtsdec output=passthrough: bit-exact against FFmpeg spdif"
GL filesrc location=$DTS ! matroskademux ! dtsdec output=passthrough \
  ! "audio/x-raw,format=S16LE,rate=48000,channels=2" ! filesink location=/tmp/pt.raw
got=$(sha /tmp/pt.raw); echo "$(stat -c%s /tmp/pt.raw) bytes $got"
[ "$got" = "$PT_REF" ] || fail "passthrough output differs from FFmpeg's spdif muxer"

echo "--- 7. decode fallback: stereo S16LE, full length, not silent"
GL filesrc location=$DTS ! matroskademux ! dtsdec output=decode \
  ! "audio/x-raw,format=S16LE,channels=2" ! filesink location=/tmp/dec.raw
[ "$(stat -c%s /tmp/dec.raw)" = "$(stat -c%s /tmp/pt.raw)" ] || fail "decoded length != stream length"
od -An -v -td2 -w2 /tmp/dec.raw | awk '{v=$1<0?-$1:$1; if(v>m)m=v} END{print "peak", m; exit !(m>1000)}' \
  || fail "decoded output is silent"

echo "--- 8. auto mode decodes without the opt-in, a live watcher or an ARC receiver on Pass Through"
R=/run/dtsc1
mkdir -p /run/dts25/home/dtsc1 $R; touch /run/dts25/home/dtsc1/passthrough
last() { cut -d' ' -f2- $R/last-decision; }
decide() { rm -f $R/last-decision
  GL filesrc location=$DTS ! matroskademux ! dtsdec ! filesink location=/tmp/auto.raw >&2 || return 1
  [ "$(sha /tmp/auto.raw)" = "$(sha /tmp/dec.raw)" ] || { echo "FAIL: not the stereo decode" >&2; return 1; }
  last; }
sleep 3600 & W=$!
rm -f $R/sound-output
d=$(decide); echo "no watcher     -> $d"; case $d in "decode no sound-output watcher #"*) ;; *) fail "$d";; esac
echo "$W tv_speaker passThrough" > $R/sound-output
d=$(decide); echo "tv speakers    -> $d"; case $d in "decode sound output is tv_speaker #"*) ;; *) fail "$d";; esac
echo "$W external_arc auto" > $R/sound-output
d=$(decide); echo "ARC+Auto       -> $d"; case $d in "decode Digital Sound Output is auto #"*) ;; *) fail "$d";; esac
echo "$W external_optical passThrough" > $R/sound-output
d=$(decide); echo "optical+PT     -> $d"; case $d in "decode only ARC and eARC"*) ;; *) fail "$d";; esac
rm -f /run/dts25/home/dtsc1/passthrough; echo "$W external_arc passThrough" > $R/sound-output
d=$(decide); echo "no opt-in      -> $d"; case $d in "decode passthrough not enabled #"*) ;; *) fail "$d";; esac
touch /run/dts25/home/dtsc1/passthrough

# play SLEEP: the clip through dtsdec into /tmp/gate.raw, SLEEP us a frame, in the background.
play() { rm -f $R/last-decision $R/gains-ok /tmp/gate.raw
  qemu-arm $PREFIX/bin/gst-launch-1.0 -q filesrc location=$DTS ! matroskademux \
    ! identity sleep-time=$1 ! dtsdec ! filesink location=/tmp/gate.raw buffer-mode=unbuffered >/dev/null 2>&1 & P=$!; }
started() { i=0; until grep -q " passthrough .*#" $R/last-decision 2>/dev/null; do
  i=$((i + 1)); [ $i -lt 300 ] || fail "no passthrough decision"; sleep 0.1; done; id=$(sed 's/.*#//' $R/last-decision); }
# How many bursts at the start of /tmp/gate.raw are silence.
silent() { od -An -v -tx1 -w2048 /tmp/gate.raw | awk '/[1-9a-f]/{d=1} !d{n++} END{print n+0}'; }

echo "--- 9. the bitstream waits for the watcher's answer, then goes out bit-exact"
play 10667; started; echo "$W $id" > $R/gains-ok; wait $P || fail "pipeline"
n=$(silent); echo "$n silent bursts, then the bitstream: $(last)"
[ "$(stat -c%s /tmp/gate.raw)" = "$(stat -c%s /tmp/pt.raw)" ] || fail "length"
[ "$n" -ge 141 ] && [ "$n" -le 200 ] || fail "expected at least 1.5 s (141 bursts) of silence"
cmp <(tail -c +$((n * 2048 + 1)) /tmp/gate.raw) <(tail -c +$((n * 2048 + 1)) /tmp/pt.raw) || fail "not bit-exact after the silence"

echo "--- 10. an answer for another film does not open it, and without an answer it decodes"
play 10667; started; echo "$W 1.1" > $R/gains-ok; wait $P || fail "pipeline"
n=$(silent); echo "$n silent bursts of 348: $(last)"
[ "$n" = 348 ] || fail "something went out unasked"
# The clip three times over, as an elementary stream: 11 s.
GL filesrc location=$DTS ! matroskademux ! filesink location=/tmp/es.dts
cat /tmp/es.dts /tmp/es.dts /tmp/es.dts > /tmp/es3.dts
rm -f $R/last-decision $R/gains-ok
qemu-arm $PREFIX/bin/gst-launch-1.0 -q filesrc location=/tmp/es3.dts blocksize=1000 ! "audio/x-dts" \
  ! identity sleep-time=5000 ! dtsdec ! filesink location=/tmp/gate.raw >/dev/null 2>&1 || fail "pipeline"
n=$(silent); echo "no answer: $n silent bursts, then $(last)"
case $(last) in "decode LG's gains were not confirmed"*) ;; *) fail "$(last)";; esac
[ "$n" -ge 375 ] && [ "$n" -lt 1000 ] || fail "expected at least 4 s (375 bursts) of silence, then sound"
[ "$(od -An -v -tx1 -w2048 /tmp/gate.raw | grep -c "^ 72 f8 1f 4e" || true)" = 0 ] || fail "a DTS burst went out"

echo "--- 11. a withdrawn answer, a dead watcher and a move to optical each stop it within about a second"
for why in withdrawn dead optical; do
  sleep 3600 & G=$!
  play 30000; started; echo "$G $id" > $R/gains-ok
  # The size first: the file grows while it is read.
  i=0; until n=$(stat -c%s /tmp/gate.raw 2>/dev/null) && [ "$(silent)" -lt $((n / 2048)) ]; do
    i=$((i + 1)); [ $i -lt 200 ] || fail "never opened"; sleep 0.1; done
  case $why in
    withdrawn) rm -f $R/gains-ok ;;
    dead) kill $G; wait $G 2>/dev/null || true ;;
    optical) echo "$W external_optical passThrough" > $R/sound-output ;;
  esac
  sleep 2.5; d=$(last); echo "$why -> $d"
  kill $P $G 2>/dev/null || true; wait $P $G 2>/dev/null || true
  case $why:$d in
    optical:"decode only ARC and eARC"*|withdrawn:"decode LG's gains are no longer held"*|dead:"decode LG's gains are no longer held"*) ;;
    *) fail "$d" ;;
  esac
  echo "$W external_arc passThrough" > $R/sound-output
done
kill $W; wait $W 2>/dev/null || true

# The element itself is tested on the host by src/test/run-dtseac3.sh: seeks, gaps, damaged
# frames. This is the shipped binary, with its own FFmpeg.
echo "--- 12. dtseac3parse loads in the 1.14.4 core, as a parser"
INSP dtseac3parse > /tmp/inspect.txt || fail "gst-inspect could not load the plugin"
grep -E "Version|Rank|Long-name|Klass" /tmp/inspect.txt
grep -q "Codec/Parser/Audio" /tmp/inspect.txt && grep -q "audio/x-dts" /tmp/inspect.txt || fail "class or sink caps"

echo "--- 13. DTS 5.1 -> E-AC-3 5.1 at 960 kbit/s: every channel in its place"
noise() { echo "anoisesrc=d=6:r=48000:c=pink:a=0.4:s=$1[n$1];"; }
ffmpeg -v error -y -filter_complex "$(for i in 1 2 3 4 5 6; do noise $i; done)[n4]lowpass=f=80,volume=3[l4];[n1][n2][n3][l4][n5][n6]join=inputs=6:channel_layout=5.1(side)[o]" \
  -map '[o]' -c:a dca -strict -2 -b:a 1509k -f dts /tmp/noise.dts
GL filesrc location=/tmp/noise.dts blocksize=1000 ! "audio/x-dts" ! dtseac3parse ! filesink location=/tmp/noise.eac3
got=$(ffprobe -v error -f eac3 -show_entries stream=codec_name,channels,channel_layout,sample_rate,bit_rate -of csv=p=0 /tmp/noise.eac3)
echo "$got, $(stat -c%s /tmp/noise.eac3) bytes"
[ "$got" = "eac3,48000,6,5.1(side),960000" ] || fail "not E-AC-3 5.1 at 960 kbit/s"
ffmpeg -v error -y -i /tmp/noise.dts -f f32le /tmp/noise.want
ffmpeg -v error -y -drc_scale 0 -f eac3 -i /tmp/noise.eac3 -f f32le /tmp/noise.got
python3 /likeness.py /tmp/noise.want /tmp/noise.got || fail "the channels are not those of the DTS track"

echo "--- 14. stereo stays stereo, at 448 kbit/s"
ffmpeg -v error -y -f lavfi -i "sine=f=300:d=4:r=48000,aformat=channel_layouts=stereo" -c:a dca -strict -2 -b:a 755k -f dts /tmp/stereo.dts
GL filesrc location=/tmp/stereo.dts blocksize=1000 ! "audio/x-dts" ! dtseac3parse ! filesink location=/tmp/stereo.eac3
got=$(ffprobe -v error -f eac3 -show_entries stream=codec_name,channels,channel_layout,sample_rate,bit_rate -of csv=p=0 /tmp/stereo.eac3)
echo "$got, $(stat -c%s /tmp/stereo.eac3) bytes"
[ "$got" = "eac3,48000,2,stereo,448000" ] || fail "not E-AC-3 stereo at 448 kbit/s"

echo "--- 15. decodebin goes on with Dolby Digital Plus, as LG's player does"
GL filesrc location=/tmp/noise.dts ! "audio/x-dts" ! decodebin caps=audio/x-eac3 ! filesink location=/tmp/auto.eac3
cmp /tmp/noise.eac3 /tmp/auto.eac3 || fail "decodebin did not use dtseac3parse"
echo "identical"

echo; echo "ALL QEMU TESTS PASSED"
EOF
chmod +x "$CTX/ffctx/build-inside.sh"

# Each channel against the same one of the DTS track. An E-AC-3 decoder starts 256 samples
# late, and FFmpeg's encoder keeps about 0.95 of unrelated noises at this rate.
cat > "$CTX/ffctx/likeness.py" <<'EOF'
import array, sys
want, got = (array.array("f", open(p, "rb").read()) for p in sys.argv[1:3])
least = 1
for at in range(24000, min(len(want), len(got)) // 6 - 8192, 24000):
    for c in range(6):
        a = want[at * 6 + c:(at + 4096) * 6:6]
        b = got[(at + 256) * 6 + c:(at + 256 + 4096) * 6:6]
        ab, aa, bb = (sum(x * y for x, y in zip(p, q)) for p, q in ((a, b), (a, a), (b, b)))
        least = min(least, ab / ((aa * bb) ** 0.5 or 1))
print("%d samples for %d, likeness %.3f" % (len(got) // 6, len(want) // 6, least))
sys.exit(least < 0.93 or abs(len(got) - len(want)) > 6 * 2 * 1536)
EOF

cat > "$CTX/ffctx/Dockerfile" <<EOF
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
      meson ninja-build pkg-config flex bison python3 ffmpeg \\
      libglib2.0-dev-bin libglib2.0-dev:armel zlib1g-dev:armel libbz2-dev:armel \\
      file binutils binutils-arm-linux-gnueabi qemu-user make && \\
    rm -rf /var/lib/apt/lists/*
COPY symver.h /symver.h
# Static FFmpeg: the truehd and mlp decoders only. The configure line, prefix
# included, is embedded in the binary: keep /opt/ffthd.
COPY src/FFmpeg /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --cross-prefix=arm-linux-gnueabi- \\
      --enable-cross-compile --arch=arm --cpu=armv7-a --target-os=linux \\
      --prefix=/opt/ffthd --extra-cflags="-mfloat-abi=soft -include /symver.h" \\
      --disable-everything --enable-decoder=truehd --enable-decoder=mlp \\
      --disable-avformat --disable-avfilter --disable-swresample --disable-swscale \\
      --disable-avdevice --disable-postproc --disable-network \\
      --disable-programs --disable-doc --disable-autodetect \\
      --disable-pthreads --disable-asm \\
      --enable-static --disable-shared --enable-pic >/dev/null \\
 && { grep -q "CONFIG_TRUEHD_DECODER 1" config.h && grep -q "CONFIG_MLP_DECODER 1" config.h \\
      || { echo "ERROR: FFmpeg configured without the truehd and mlp decoders"; exit 1; }; } \\
 && make -j"\$(nproc)" install >/dev/null \\
 && rm -rf /src/FFmpeg
# A second one for dtsdec: the dca decoder only, in its own prefix and layer, so the
# build above stays what it was.
COPY src/FFmpeg /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --cross-prefix=arm-linux-gnueabi- \\
      --enable-cross-compile --arch=arm --cpu=armv7-a --target-os=linux \\
      --prefix=/opt/ffdca --extra-cflags="-mfloat-abi=soft -include /symver.h" \\
      --disable-everything --enable-decoder=dca \\
      --disable-avformat --disable-avfilter --disable-swresample --disable-swscale \\
      --disable-avdevice --disable-postproc --disable-network \\
      --disable-programs --disable-doc --disable-autodetect \\
      --disable-pthreads --disable-asm \\
      --enable-static --disable-shared --enable-pic >/dev/null \\
 && { grep -q "CONFIG_DCA_DECODER 1" config.h \\
      || { echo "ERROR: FFmpeg configured without the dca decoder"; exit 1; }; } \\
 && make -j"\$(nproc)" install >/dev/null \\
 && rm -rf /src/FFmpeg
# A third one for dtseac3parse, in its own prefix and layer: the two above are what they were.
COPY src/FFmpeg /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --cross-prefix=arm-linux-gnueabi- \\
      --enable-cross-compile --arch=arm --cpu=armv7-a --target-os=linux \\
      --prefix=/opt/ffeac3 --extra-cflags="-mfloat-abi=softfp -mfpu=neon -include /symver.h" \\
      --disable-everything --enable-decoder=dca --enable-parser=dca --enable-encoder=eac3 \\
      --disable-avformat --disable-avfilter --disable-swscale \\
      --disable-avdevice --disable-postproc --disable-network \\
      --disable-programs --disable-doc --disable-autodetect --disable-pthreads \\
      --enable-static --disable-shared --enable-pic >/dev/null \\
 && for d in DCA_DECODER DCA_PARSER EAC3_ENCODER SWRESAMPLE; do grep -q "CONFIG_\${d} 1" config.h \\
      || { echo "ERROR: FFmpeg configured without \$d"; exit 1; }; done \\
 && make -j"\$(nproc)" install >/dev/null \\
 && rm -rf /src/FFmpeg
COPY likeness.py /likeness.py
COPY cross-armel.txt /cross-armel.txt
COPY build-inside.sh /build-inside.sh
RUN chmod +x /build-inside.sh
EOF
$OCI build --build-arg SNAPSHOT=$SNAPSHOT -t "$IMAGE" "$CTX/ffctx"
$OCI run --rm -e GLIBC_CEILING="$GLIBC_CEILING" -e SKIP_TESTS="${SKIP_TESTS:-}" \
  -v "$CTX/src":/src:ro -v "$HERE/src/gst116":/plugin:ro -v "$HERE/src/gst114":/plugin114:ro -v "$HERE/testfiles":/testfiles:ro \
  -v "$OUT":/out "$IMAGE" /build-inside.sh

if [ "$CLEAN" = "1" ]; then
  $OCI rmi -f "$IMAGE" >/dev/null 2>&1 || true
fi
echo "Artifacts in $OUT"
