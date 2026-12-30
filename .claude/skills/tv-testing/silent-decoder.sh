#!/bin/sh
# Compare dtsdec builds on a TV without a receiver and without sound.
#
#   unshare -m sh silent-decoder.sh OLD.so NEW.so     (on the TV, as root)
#
# In its own mount namespace: the opt-in markers and the sound output are faked there only, so
# LG's player and the watcher never see them. Audio goes to fakesink: a bitstream on the TV
# speakers is loud noise. Each line is the case, dtsdec's output caps and the route log.
# Bitstream (DTS core): S16LE, 2 channels. Decoded: S32LE, the track's channels.
# Without the kernel module the HD route never arms: HD stops at "not armed" and TrueHD,
# run through adecswitch as LG's player does, falls back to decoding. "exit 124" is a timeout.
T=$(mktemp -d /tmp/silent-decoder.XXXXXX) || exit 1
H=$(readlink /run/dts25/home) || H=/var/lib/webosbrew   # up to 2.113
D=$H/dts25
APP=/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler/payload/testfiles
for f in DTS-in-mp4.mp4 DTS-HD-MA-5.1.ts DTS-HD-MA-5.1.m2ts TrueHD-5.1.mkv; do
  [ -f "$APP/$f" ] || { echo "$f is not on the TV: press Run self-test in the app once"; rmdir "$T"; exit 1; }
done
cp "$1" "$T/old.so" && cp "$2" "$T/new.so" || exit 1
mount --make-rprivate / || exit 1
mkdir "$T/dts25" "$T/run" && ln -s "$H" "$T/run/home" && cp -a $D/. "$T/dts25/" || exit 1
mount --bind "$T/dts25" $D && mount --bind "$T/run" /run/dts25 || exit 1
sleep 900 & W=$!
trap 'kill $W 2>/dev/null; cd /; umount $D /run/dts25; rm -rf "$T"' EXIT
export LD_LIBRARY_PATH=$H/truehd/libs GST_REGISTRY_1_0=/mnt/flash/data/gst_1_0_registry.arm.bin
export GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no
flags() { rm -f $D/passthrough $D/passthrough-hd $D/decode-dts; for f in "$@"; do : > $D/$f; done; }
out() { echo "$W $1" > /run/dts25/sound-output; }
play() { # label demuxer file decoder
  : > /run/dts25/lgroute.log
  timeout 60 gst-launch-1.0 -v filesrc location="$APP/$3" ! $2 name=d d. ! queue ! $4 name=dec ! fakesink sync=false > "$T/gst.log" 2>&1 </dev/null
  rc=$?
  caps=$(sed -n 's/.*dec\.Gst[A-Za-z]*Pad:src: caps = //p' "$T/gst.log" | head -n 1 | sed 's/ *([a-z]*)//g' | cut -c1-75)
  echo "$1 | exit $rc | $caps | $(sed 's/^[0-9:.]* //' /run/dts25/lgroute.log | head -n 2 | tr '\n' ';')"
}
exact() {
  sum=$( { timeout 60 gst-launch-1.0 -q filesrc location="$APP/$2" ! $1 name=d d. ! queue ! dtsdec ! fdsink fd=1 2>/dev/null </dev/null; echo $? > "$T/rc"; } | md5sum | cut -c1-12)
  echo "$sum/exit $(cat "$T/rc")"
}
for so in old new; do
  cp -f "$T/$so.so" $D/libgstdtsdec.so
  echo "== $so $(sha256sum $D/libgstdtsdec.so | cut -c1-12)"
  out "external_arc passThrough"
  flags passthrough;                           play "core           " tsdemux DTS-HD-MA-5.1.ts dtsdec
  flags passthrough passthrough-hd;            play "HD on          " tsdemux DTS-HD-MA-5.1.ts dtsdec
  flags passthrough passthrough-hd decode-dts; play "TrueHD only    " tsdemux DTS-HD-MA-5.1.ts dtsdec
  flags passthrough passthrough-hd decode-dts; play "TrueHD only MP4" qtdemux DTS-in-mp4.mp4 dtsdec
  flags passthrough passthrough-hd;            play "TrueHD         " matroskademux TrueHD-5.1.mkv adecswitch
  out "tv_speaker auto"
  flags passthrough passthrough-hd;            play "speakers       " tsdemux DTS-HD-MA-5.1.ts dtsdec
  flags; echo "decoded md5: $(exact tsdemux DTS-HD-MA-5.1.ts) $(exact tsdemux DTS-HD-MA-5.1.m2ts) $(exact qtdemux DTS-in-mp4.mp4)"
done
