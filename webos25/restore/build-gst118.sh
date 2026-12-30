#!/usr/bin/env bash
#
# build-gst118.sh -- Reproducible cross-build of dtsdec51 and truehddec51, the
# decoders behind "5.1 when the TV decodes" on LG OLED C2, G2 and CS (webOS 22-24,
# GStreamer 1.18), and test them under qemu on a 1.18.4 core.
#
# One source, src/gst118/gstpcm51dec.c, compiled twice. truehddec51 can also send
# TrueHD to the receiver as it is: src/lgroute.c with webOS 23's settings
# (src/gst118/lgroute-webos23.h).
#
# Target ABI (OLED55CS6LA, firmware 23.25.55, from LG's own libraries): ELF32 ARM,
# EABI5 soft-float calls (e_flags 0x05000200) with VFPv3 and NEON inside, like
# every library there, GStreamer 1.18.5, glibc 2.35. A 04.40.93 has GStreamer
# 1.18.2. GStreamer checks a plugin's major and minor version only, so the 1.18.4
# headers fit both.
#
# Toolchain and sources, all pinned: debian:11-slim from a dated snapshot
# (arm-linux-gnueabi gcc 10, GStreamer 1.18.4 for armel) and FFmpeg n4.4.4 with the
# dca, truehd and mlp decoders and the spdif muxer only (static, --exclude-libs: no
# exported av_* symbols).
#
# Output in webos25/restore/gst118-out/:
#   libgstdtsdec51.so     DTS to 5.1 PCM for an eARC receiver, or to stereo
#   libgsttruehddec51.so  Dolby TrueHD and MLP, the same
#   BUILD-REPORT.txt      ELF header, NEEDED, max GLIBC, exports, qemu results
#
# Usage:  bash build-gst118.sh [src-cache-dir] [out-dir]
# Env:    OUT=<dir>, CLEAN=0 keeps the container image, SKIP_TESTS=1.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SRCDIR=${1:-${TMPDIR:-/tmp}/gst118-src}
OUT=${2:-${OUT:-$HERE/gst118-out}}
SNAPSHOT=20250601T000000Z   # last debian snapshot with armel in bullseye/main
# debian:11 has glibc 2.31. symver.h pins the four libm functions that got a newer
# version in 2.29, so the ceiling is what every TV of this generation has.
GLIBC_CEILING=2.28
IMAGE=dts25-gst118-armel
CLEAN=${CLEAN:-1}
FFMPEG_TAG=n4.4.4
FFMPEG_COMMIT=71fb6132637a2a430375c24afc381fff8b854fe7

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

if [ ! -d "$SRCDIR/FFmpeg/.git" ]; then
  git init -q "$SRCDIR/FFmpeg"
  git -C "$SRCDIR/FFmpeg" remote add origin https://github.com/FFmpeg/FFmpeg.git
fi
if [ "$(git -C "$SRCDIR/FFmpeg" rev-parse HEAD 2>/dev/null || true)" != "$FFMPEG_COMMIT" ]; then
  git -C "$SRCDIR/FFmpeg" fetch -q --depth 1 origin "$FFMPEG_COMMIT"
  git -C "$SRCDIR/FFmpeg" checkout -q --detach "$FFMPEG_COMMIT"
fi
echo "FFmpeg $FFMPEG_TAG @ $(git -C "$SRCDIR/FFmpeg" rev-parse HEAD)"
rsync -a --exclude .git "$SRCDIR/FFmpeg" "$CTX/src/"

cat > "$CTX/symver.h" <<'EOS'
__asm__(".symver exp,exp@GLIBC_2.4");
__asm__(".symver exp2,exp2@GLIBC_2.4");
__asm__(".symver log,log@GLIBC_2.4");
__asm__(".symver pow,pow@GLIBC_2.4");
EOS

# What the decoders have to put out: FFmpeg's own decode (S32, FL FR FC LFE SL SR),
# mixed to stereo with integers the way gstpcm51dec.c does.
cat > "$CTX/mix.py" <<'EOS'
import array, sys
ONE, HALF = 65536, 46341
left, right = [ONE, 0, HALF, 0, HALF, 0], [0, ONE, HALF, 0, 0, HALF]
norm = sum(left)
left, right = ([(w << 16) // norm for w in side] for side in (left, right))
pcm = array.array("i", open(sys.argv[1], "rb").read())
out = array.array("h")
for n in range(0, len(pcm), 6):
    frame = pcm[n:n + 6]
    out.append(sum(a * b for a, b in zip(frame, left)) >> 32)
    out.append(sum(a * b for a, b in zip(frame, right)) >> 32)
if len(sys.argv) == 3:
    open(sys.argv[2], "wb").write(out.tobytes())
else:
    got = array.array("h", open(sys.argv[3], "rb").read())
    worst = max(abs(a - b) for a, b in zip(out, got))
    print(len(got) // 2, "samples, peak", max(map(abs, got)), "worst difference", worst)
    sys.exit(len(got) != len(out) or worst > 2 or max(map(abs, got)) < 1000)
EOS

cat > "$CTX/build-inside.sh" <<'EOS'
#!/bin/bash
set -euo pipefail
R=/out/BUILD-REPORT.txt
exec > >(tee "$R") 2>&1
TEE=$!
trap 'exec >&- 2>&-; wait $TEE' EXIT
export PKG_CONFIG_LIBDIR=/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig
echo "=== webOS 22-24 C2, G2 and CS (GStreamer 1.18) dtsdec51 and truehddec51 build ==="
echo "toolchain: $(arm-linux-gnueabi-gcc --version | head -1)"
echo "gstreamer headers: $(pkg-config --modversion gstreamer-1.0) / base $(pkg-config --modversion gstreamer-audio-1.0)"
echo "glib headers: $(pkg-config --modversion glib-2.0)"

CF=$(pkg-config --cflags gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
LB=$(pkg-config --libs gstreamer-1.0 gstreamer-audio-1.0 gstreamer-base-1.0)
# build NAME DEFINE [MORE SOURCES AND FLAGS]
build() {
  local name=$1 define=$2
  shift 2
  arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=softfp -mfpu=neon -shared -fPIC -O2 \
    -fvisibility=hidden -ffunction-sections \
    -Wall -Wextra -Wno-unused-parameter -Werror \
    -ffile-prefix-map=/plugin=. -include /symver.h -D"$define" \
    -DGLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_56 \
    -DGLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_56 -DGST_DISABLE_DEPRECATED \
    -DVERSION='"1.18.4-webos22"' -DPACKAGE='"gst-plugins-bad"' \
    -DGST_PACKAGE_NAME='"WebOS DTS restore (webOS 22-24)"' \
    -DGST_PACKAGE_ORIGIN='"https://github.com/josippapez/dts_restore_plus"' \
    -DLGROUTE_CONTROL_OUTPUT -I/plugin -I/opt/ff51/include $CF \
    -o "/out/libgst$name.so" "$@" /plugin/gst118/gstpcm51dec.c /plugin/lgroute-control.c \
    /opt/ff51/lib/libavformat.a /opt/ff51/lib/libavcodec.a /opt/ff51/lib/libavutil.a $LB -lm \
    -Wl,--exclude-libs,ALL -Wl,--no-undefined -Wl,--as-needed -Wl,--gc-sections
  arm-linux-gnueabi-strip --strip-unneeded "/out/libgst$name.so"
}
build dtsdec51 PCM51_DTS
build truehddec51 PCM51_TRUEHD -include /plugin/gst118/lgroute-webos23.h \
  /plugin/gst118/lgroute-webos23.c /plugin/lgroute-delay.c

report() {
local name=$1 so=/out/libgst$1.so flags max n
echo; echo "===== libgst$name.so ====="
echo "=== ELF header (must be ARM, 0x5000200 soft-float calls) ==="
arm-linux-gnueabi-readelf -h $so | grep -E "Class|Machine|Flags"
flags=$(arm-linux-gnueabi-readelf -h $so | sed -n 's/.*Flags: *\(0x[0-9a-f]*\).*/\1/p')
[ "$flags" = 0x5000200 ] || { echo "ERROR: e_flags $flags"; exit 1; }
arm-linux-gnueabi-readelf -A $so | grep -E "FP_arch|SIMD|VFP_args" || true
echo; echo "=== dynamic section (no RPATH/RUNPATH) ==="
arm-linux-gnueabi-readelf -d $so | grep -E "NEEDED|RPATH|RUNPATH|SONAME" || true
if arm-linux-gnueabi-readelf -d $so | grep -qE "RPATH|RUNPATH"; then echo "ERROR: rpath"; exit 1; fi
echo; echo "=== GLIBC symbol versions (max must be <= $GLIBC_CEILING) ==="
arm-linux-gnueabi-objdump -T $so | grep -oE "GLIBC_[0-9.]+" | sort -V | uniq -c
max=$(arm-linux-gnueabi-objdump -T $so | grep -oE "GLIBC_[0-9.]+" | sed 's/GLIBC_//' | sort -V | tail -1)
[ "$(printf '%s\n%s\n' "$max" "$GLIBC_CEILING" | sort -V | tail -1)" = "$GLIBC_CEILING" ] \
  || { echo "ERROR: needs GLIBC_$max > $GLIBC_CEILING"; exit 1; }
echo; echo "=== exported symbols (0 FFmpeg) ==="
arm-linux-gnueabi-nm -D --defined-only $so | awk '{print $3}' | sort
n=$(arm-linux-gnueabi-nm -D --defined-only $so | grep -cE " (av|ff|avpriv|avcodec|swr)_" || true)
[ "$n" = 0 ] || { echo "ERROR: $n FFmpeg symbols exported"; exit 1; }
arm-linux-gnueabi-nm -D --defined-only $so | grep -q " gst_plugin_${name}_get_desc$" \
  || { echo "ERROR: gst_plugin_${name}_get_desc not exported"; exit 1; }
echo; echo "=== GStreamer/glib imports ==="
arm-linux-gnueabi-nm -D --undefined-only $so | awk '{print $2}' | grep -E "^(gst|g)_" | sort | tr '\n' ' '; echo
echo; sha256sum $so; stat -c '%s bytes' $so
}
report dtsdec51
report truehddec51

[ -z "${SKIP_TESTS:-}" ] || exit 0

echo; echo "=== qemu-arm tests (GStreamer $(pkg-config --modversion gstreamer-1.0)) ==="
L=/usr/lib/arm-linux-gnueabi
export QEMU_LD_PREFIX=/usr/arm-linux-gnueabi
export LD_LIBRARY_PATH=$L:/lib/arm-linux-gnueabi
mkdir -p /tmp/core
for p in coreelements playback typefindfunctions isomp4 matroska audioconvert app; do
  cp "$L/gstreamer-1.0/libgst$p.so" /tmp/core/ 2>/dev/null || true
done
export GST_PLUGIN_SYSTEM_PATH=/tmp/core GST_PLUGIN_PATH=/out
export GST_REGISTRY=/tmp/registry.bin GST_REGISTRY_FORK=no
# Any GLib/GStreamer CRITICAL or WARNING is a test failure, not noise.
export G_DEBUG=fatal-criticals
# qemu-user sometimes aborts a short-buffer pipeline with "The futex facility
# returned an unexpected error code", also with none of our plugins in it.
# Only that abort is retried.
GL() { local n
       for n in 1 2 3 4 5 6; do
         qemu-arm /opt/armel/gst-launch-1.0 ${QUIET--q} "$@" 2>/tmp/gl.err && break
         grep -q "futex facility" /tmp/gl.err && [ $n -lt 6 ] && { echo "(qemu futex abort, run again)"; continue; }
         tail -n 5 /tmp/gl.err; return 1
       done
       ! grep -qE "CRITICAL|WARNING" /tmp/gl.err || { head -n 5 /tmp/gl.err; return 1; }; }
fail() { echo "FAIL: $*"; exit 1; }
sum() { sha256sum "$1" | cut -d' ' -f1; }

for e in dtsdec51 truehddec51; do
  echo "--- $e loads in the 1.18 core"
  qemu-arm /opt/armel/gst-inspect-1.0 $e > /tmp/inspect.txt || fail "gst-inspect could not load $e"
  grep -E "Version|Rank|Long-name|Klass" /tmp/inspect.txt
done

# LG's decodebin3 starts a decoder under the lock it takes for a latency message: one that posts
# such a message then waits for itself, and the film never opens (#61). Debian's does not.
echo "--- neither posts a latency message when it starts"
no_latency() {
  QUIET= GL -m filesrc "location=/testfiles/$1" ! "$2" ! "$3" ! fakesink > /tmp/messages.txt \
    || fail "$3 did not play"
  grep -q "\"$3-0\" (state-changed)" /tmp/messages.txt || fail "no messages from $3"
  ! grep "\"$3-0\" (latency)" /tmp/messages.txt || fail "$3 posts a latency message"
  echo "$3: none"
}
no_latency TrueHD-5.1.mkv matroskademux truehddec51
no_latency DTS-in-mp4.mp4 qtdemux dtsdec51

# There is no eARC receiver here, so both decoders mix to stereo. The 5.1 output, its
# timing and the switch between the two are tested by src/test/run-pcm51.sh.
echo "--- TrueHD in MKV: bit for bit the stereo that truehddec gives (build-gst116.sh)"
GL filesrc location=/testfiles/TrueHD-5.1.mkv ! matroskademux ! truehddec51 \
  ! "audio/x-raw,format=S16LE,rate=48000,channels=2" ! filesink location=/tmp/thd.raw
echo "$(stat -c%s /tmp/thd.raw) bytes $(sum /tmp/thd.raw)"
[ "$(sum /tmp/thd.raw)" = "$THD_REF" ] || fail "decoded TrueHD differs from the reference mix"

echo "--- DTS-HD MA elementary stream in 1000-byte pieces: bit for bit FFmpeg's decode, mixed"
ffmpeg -v error -y -i /testfiles/DTS-HD-MA-5.1.m2ts -map 0:a:0 -c copy -f dts /tmp/ma.dts
ffmpeg -v error -y -i /tmp/ma.dts -f s32le /tmp/ma.s32
python3 /mix.py /tmp/ma.s32 /tmp/ma.want
GL filesrc location=/tmp/ma.dts blocksize=1000 ! "audio/x-dts" ! dtsdec51 ! filesink location=/tmp/ma.raw
echo "$(stat -c%s /tmp/ma.raw) bytes"
cmp /tmp/ma.want /tmp/ma.raw || fail "decoded DTS-HD MA differs"

echo "--- DTS core in MP4, picked by decodebin: FFmpeg's decode, mixed"
ffmpeg -v error -y -i /testfiles/DTS-in-mp4.mp4 -map 0:a:0 -f s32le /tmp/core.s32
GL filesrc location=/testfiles/DTS-in-mp4.mp4 ! decodebin ! filesink location=/tmp/core.raw
python3 /mix.py /tmp/core.s32 - /tmp/core.raw || fail "decoded DTS core differs"

echo "--- stereo TrueHD: bit for bit FFmpeg's decode"
ffmpeg -v error -y -f lavfi -i "sine=f=300:d=2,aformat=sample_rates=48000:channel_layouts=stereo" \
  -c:a truehd -strict -2 -f truehd /tmp/st.thd
ffmpeg -v error -y -f truehd -i /tmp/st.thd -f s16le /tmp/st.want
GL filesrc location=/tmp/st.thd ! "audio/x-true-hd" ! truehddec51 ! filesink location=/tmp/st.raw
echo "$(stat -c%s /tmp/st.raw) bytes"
[ -s /tmp/st.raw ] && cmp /tmp/st.want /tmp/st.raw || fail "decoded stereo TrueHD differs"

echo "--- TrueHD in MKV, picked by decodebin"
GL filesrc location=/testfiles/TrueHD-5.1.mkv ! decodebin ! filesink location=/tmp/thd2.raw
[ "$(sum /tmp/thd2.raw)" = "$THD_REF" ] || fail "decodebin did not use truehddec51"
echo "identical"

echo; echo "ALL QEMU TESTS PASSED"
EOS
sed -i.bak "s/^R=\/out\/BUILD-REPORT.txt/THD_REF=@THD_REF@\n&/" "$CTX/build-inside.sh"
sed -i.bak "s/@THD_REF@/$(sed -n 's/^THD_REF=\([0-9a-f]\{64\}\)$/\1/p' "$HERE/build-gst116.sh" | head -n1)/" "$CTX/build-inside.sh"

cat > "$CTX/Dockerfile" <<EOS
FROM debian:11-slim
ARG SNAPSHOT=$SNAPSHOT
RUN dpkg --add-architecture armel && \\
    printf 'deb http://snapshot.debian.org/archive/debian/%s bullseye main\\n' "\$SNAPSHOT" > /etc/apt/sources.list && \\
    rm -f /etc/apt/sources.list.d/*.list && \\
    printf 'Package: *\\nPin: origin "snapshot.debian.org"\\nPin-Priority: 1001\\n' > /etc/apt/preferences.d/snapshot && \\
    apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 -o Acquire::Check-Valid-Until=false update && \\
    DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 -y --allow-downgrades dist-upgrade && \\
    DEBIAN_FRONTEND=noninteractive apt-get -o Acquire::Retries=5 -o Acquire::http::Timeout=120 -o Acquire::http::Pipeline-Depth=0 install -y --no-install-recommends \\
      build-essential gcc-arm-linux-gnueabi pkg-config python3 ffmpeg \\
      libgstreamer1.0-dev:armel libgstreamer-plugins-base1.0-dev:armel \\
      gstreamer1.0-plugins-base:armel gstreamer1.0-plugins-good:armel \\
      file binutils-arm-linux-gnueabi qemu-user make && \\
    cd /tmp && apt-get -o Acquire::Retries=5 -o Acquire::Check-Valid-Until=false download gstreamer1.0-tools:armel && \\
    dpkg-deb -x gstreamer1.0-tools_*_armel.deb /tmp/tools && mkdir -p /opt/armel && \\
    cp /tmp/tools/usr/bin/gst-launch-1.0 /tmp/tools/usr/bin/gst-inspect-1.0 /opt/armel/ && \\
    rm -rf /tmp/tools /tmp/*.deb /var/lib/apt/lists/*
COPY symver.h /symver.h
# Static FFmpeg. The configure line, prefix included, is embedded in the binary:
# keep /opt/ff51.
COPY src/FFmpeg /src/FFmpeg
RUN cd /src/FFmpeg && ./configure --cross-prefix=arm-linux-gnueabi- \\
      --enable-cross-compile --arch=arm --cpu=armv7-a --target-os=linux \\
      --prefix=/opt/ff51 --extra-cflags="-mfloat-abi=softfp -mfpu=neon -include /symver.h" \\
      --disable-everything --enable-decoder=dca --enable-decoder=truehd --enable-decoder=mlp \\
      --enable-muxer=spdif --enable-avformat --disable-avfilter --disable-swresample --disable-swscale \\
      --disable-avdevice --disable-postproc --disable-network \\
      --disable-programs --disable-doc --disable-autodetect \\
      --disable-pthreads --disable-asm \\
      --enable-static --disable-shared --enable-pic >/dev/null \\
 && for d in DCA TRUEHD MLP; do grep -q "CONFIG_\${d}_DECODER 1" config.h \\
      || { echo "ERROR: FFmpeg configured without the \$d decoder"; exit 1; }; done \\
 && { grep -q "CONFIG_SPDIF_MUXER 1" config.h \\
      || { echo "ERROR: FFmpeg configured without the spdif muxer"; exit 1; }; } \\
 && make -j"\$(nproc)" install >/dev/null \\
 && rm -rf /src/FFmpeg
COPY mix.py /mix.py
COPY build-inside.sh /build-inside.sh
RUN chmod +x /build-inside.sh
EOS
$OCI build --build-arg SNAPSHOT=$SNAPSHOT -t "$IMAGE" "$CTX"
$OCI run --rm -e GLIBC_CEILING="$GLIBC_CEILING" -e SKIP_TESTS="${SKIP_TESTS:-}" \
  -v "$HERE/src":/plugin:ro -v "$HERE/testfiles":/testfiles:ro \
  -v "$OUT":/out "$IMAGE" /build-inside.sh

if [ "$CLEAN" = "1" ]; then
  $OCI rmi -f "$IMAGE" >/dev/null 2>&1 || true
fi
echo "Artifacts in $OUT"
