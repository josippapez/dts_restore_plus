#!/bin/bash
# The part of run-hi10.sh that runs in the container. /t has this folder, /so the plugin.
set -euo pipefail
export PKG_CONFIG_LIBDIR=/usr/lib/arm-linux-gnueabi/pkgconfig:/usr/share/pkgconfig
W=/tmp/hi10; rm -rf $W; mkdir -p $W/w25 $W/w26 $W/plugins; cd $W
CC="arm-linux-gnueabi-gcc -march=armv7-a -mfloat-abi=softfp -O2 -Wall -Werror"
GST=$(pkg-config --cflags --libs gstreamer-base-1.0)
for w in w25 w26; do
  more=; [ $w = w26 ] && more=-DLX_WEBOS26
  # shellcheck disable=SC2086
  $CC -shared -fPIC -DHMA -o $w/libhma.so.2 -Wl,-soname,libhma.so.2 /t/standin-lx.c $GST
  # shellcheck disable=SC2086
  $CC -shared -fPIC $more -o $w/libgstlxbase.so.0 -Wl,-soname,libgstlxbase.so.0 /t/standin-lx.c $GST
done
# shellcheck disable=SC2086
$CC -o test /t/test-hi10dec.c $GST w25/libhma.so.2
# A program that has none of LG's libraries loaded, as gst-inspect-1.0.
cat > alone.c <<'C'
#include <gst/gst.h>
int main (int c, char **v) { gst_init (&c, &v);
  GstElementFactory *f = gst_element_factory_find ("hi10dec");
  return !f || !gst_plugin_feature_load (GST_PLUGIN_FEATURE (f)); }
C
# shellcheck disable=SC2086
$CC -o alone alone.c $GST
cp /so/libgsthi10dec.so plugins/
L=/usr/lib/arm-linux-gnueabi
for p in coreelements typefindfunctions matroska videoparsersbad playback; do cp $L/gstreamer-1.0/libgst$p.so plugins/; done

enc() { # file size pixel-format x264 options
  ffmpeg -v error -y -f lavfi -i "testsrc2=s=$2:r=24:d=5,noise=alls=12:allf=t,format=$3" -c:v libx264 -threads 2 \
    -g 24 -color_primaries bt709 -color_trc bt709 -colorspace bt709 -color_range tv "${@:4}" "$1"
}
enc a.mkv 636x358 yuv420p10le -preset slow -crf 20            # 8x8 transform, B pictures, weights
enc cavlc.mkv 320x180 yuv420p10le -preset medium -crf 12 -coder 0 -bf 0 -slices 4
enc fine.mkv 320x180 yuv420p10le -preset medium -qp 2         # below the lowest 8-bit quantiser
enc field.mkv 320x192 yuv420p10le -preset fast -crf 20 -flags +ildct+ilme
enc eight.mkv 320x180 yuv420p -preset fast -crf 20
enc one.h264 320x180 yuv420p10le -preset fast -crf 20 -bf 0
enc two.h264 480x272 yuv420p10le -preset fast -crf 20 -bf 0
cat one.h264 two.h264 > sizes.h264
ref() { ffmpeg -v error -y -i "$1" -pix_fmt yuv420p10le -fps_mode passthrough -f rawvideo "$2"; }
for f in a cavlc fine field; do ref $f.mkv $f.yuv; done
ref one.h264 one.yuv; ref two.h264 two.yuv; cat one.yuv two.yuv > sizes.yuv
# High 10 that is only 8 bits deep: LG's decoder plays it, so it has to stay there.
ffmpeg -v error -y -i eight.mkv -c copy -bsf:v h264_mp4toannexb eight.h264
python3 - <<'PY'
d = open("eight.h264", "rb").read()
assert d.count(b"\0\0\1\x67\x64")
open("eight110.h264", "wb").write(d.replace(b"\0\0\1\x67\x64", b"\0\0\1\x67\x6e"))
# Damage: 40 bytes in every 30000 behind the headers.
m = bytearray(open("a.mkv", "rb").read())
for at in range(40000, len(m) - 100, 30000):
    for i in range(40):
        m[at + i] ^= 0x5A
open("damaged.mkv", "wb").write(m)
PY

# The loader of the same C library as GStreamer's: threads crash with the cross compiler's.
export QEMU_LD_PREFIX=/ GST_PLUGIN_SYSTEM_PATH=$W/plugins \
  GST_REGISTRY_FORK=no G_DEBUG=fatal-criticals GST_DEBUG_NO_COLOR=1
in_qemu() { LD_LIBRARY_PATH=$W/$1:/lib/arm-linux-gnueabi:$L GST_REGISTRY=$W/$1.reg timeout 300 qemu-arm "${@:2}"; }
run() { # LG's libraries of which webOS, case, file...
  in_qemu "$1" ./test "${@:2}" || { echo "FAILED: $*"; FAILED=1; }
}
FAILED=
A="a.yuv 120 636 358"
# shellcheck disable=SC2086
{
if in_qemu w25 ./alone; then echo "ok: alone"; else echo "FAILED: alone"; FAILED=1; fi
run w25 all a.mkv $A
run w25 all cavlc.mkv cavlc.yuv 120 320 180
run w25 all fine.mkv fine.yuv 120 320 180
run w25 all field.mkv field.yuv 120 320 192
run w25 sizes sizes.h264 sizes.yuv 120 320 180 120 480 272
run w25 seek a.mkv $A
run w25 pause a.mkv $A
run w25 exact a.mkv $A
run w25 stop a.mkv $A
run w25 memory a.mkv $A
run w25 damaged damaged.mkv
run w25 ours a.mkv $A
run w25 lg eight.mkv
run w25 lg eight110.h264
run w26 absent a.mkv
run w26 lg a.mkv
}
[ -z "$FAILED" ] || exit 1
echo "ALL OK"
