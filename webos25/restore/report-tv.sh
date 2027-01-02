#!/bin/sh
# report-tv.sh -- collect everything needed to answer "why was my TV refused?"
#
# READ-ONLY. Mounts nothing, copies nothing, writes nothing but a scratch file in
# /tmp that it removes (see bounded() below). Run as root and paste
# the whole output into a GitHub issue.
#
# Every value here is measured the SAME way the app's DETECT_PROBE measures it, so
# the PROFILE this prints is the profile the app will pick. If they ever disagree,
# that disagreement is itself the bug.
set -u

first_glob() { for f in $1; do [ -e "$f" ] && { printf "%s\n" "$f"; return 0; }; done; return 1; }
hash_of() { # $1=algo(md5|sha256) $2=file
  case "$1" in
    md5)    h=$(md5sum    "$2" 2>/dev/null | awk '{print $1}');;
    sha256) h=$(sha256sum "$2" 2>/dev/null | awk '{print $1}');;
  esac
  [ -n "${h:-}" ] || h=$(busybox "$1sum" "$2" 2>/dev/null | awk '{print $1}')
  printf "%s" "${h:-unavailable}"
}

# LG's audio driver can lock up, and a tester's report then stopped dead at the
# first amixer read with everything after it lost. A task stuck inside the kernel
# ignores even SIGKILL, and busybox `timeout` runs the program in its own pid, so
# waiting on `timeout` would hang just the same. Instead run each read that talks
# to LG's driver or a service in the background, into a scratch file in /tmp (the
# only thing this script writes, removed at once), and stop waiting after LIMIT
# seconds. The scratch file keeps a stuck read from holding our stdout open.
LIMIT=5
if sleep 0.1 2>/dev/null; then TICK=0.1 TICKS=$((LIMIT * 10)); else TICK=1 TICKS=$LIMIT; fi
alive() { # $1=pid; an exited child is a zombie until reaped, and kill -0 still finds it
  kill -0 "$1" 2>/dev/null || return 1
  st=; { read -r st < "/proc/$1/stat"; } 2>/dev/null
  case "$st" in *") Z "*) return 1 ;; esac
}
bounded() { # $@=command or function; prints its output, or what it printed plus a marker
  o=$(mktemp /tmp/dts25-report.XXXXXX) || { echo "(no scratch file in /tmp)"; return 1; }
  "$@" >"$o" 2>/dev/null </dev/null &
  p=$! n=0
  while alive "$p"; do
    if [ "$n" -ge "$TICKS" ]; then
      pkill -KILL -P "$p" 2>/dev/null; kill -KILL "$p" 2>/dev/null
      cat "$o" 2>/dev/null; rm -f "$o"
      echo "(timed out after $LIMIT s)"
      return 1
    fi
    sleep "$TICK"; n=$((n + 1))
  done
  wait "$p"
  cat "$o" 2>/dev/null; rm -f "$o"
}

echo "=== dts_restore_plus TV report ==="
echo "report_version=21"

echo
echo "--- loader / ABI ---"
echo "od_present=$(command -v od >/dev/null 2>&1 && echo yes || echo no)"
# The loader we report must follow the ABI of the GStreamer plugins we bind
# alongside, NOT whichever loader filename happens to sort first. A G5 on
# firmware 43.21.73 ships BOTH /lib/ld-linux.so.3 and /lib/ld-linux-aarch64.so.1;
# glob results are sorted and "-" sorts before ".", so the 64-bit one won and the
# TV was reported unsupported while its media stack is plain 32-bit ARM
# (issue #5 -- the owner's plugin reads class=01 machine=2800, same as a C5).
# So read the plugin's ELF identity first and pick the matching loader.
GSTSO=$(first_glob "/usr/lib/gstreamer-1.0/libgstcoreelements.so /usr/lib/gstreamer-1.0/libgsttypefindfunctions.so /usr/lib/gstreamer-1.0/*.so" 2>/dev/null)
echo "eflag_probe_file=${GSTSO:-none}"
ELF_CLASS=unknown; ELF_MACHINE=unknown; PLUGIN_ARCH=unknown
if [ -n "${GSTSO:-}" ] && command -v od >/dev/null 2>&1; then
  ELF_CLASS=$(od -An -t x1 -j 4 -N 1 "$GSTSO" 2>/dev/null | tr -d " \n")
  ELF_MACHINE=$(od -An -t x1 -j 18 -N 2 "$GSTSO" 2>/dev/null | tr -d " \n")
  case "${ELF_CLASS}/${ELF_MACHINE}" in
    01/2800) PLUGIN_ARCH=arm32 ;;
    02/b700) PLUGIN_ARCH=arm64 ;;
  esac
fi
echo "ELF_CLASS=$ELF_CLASS"
echo "ELF_MACHINE=$ELF_MACHINE"
echo "PLUGIN_ARCH=$PLUGIN_ARCH"
case "$PLUGIN_ARCH" in
  arm32) LD=$(first_glob "/lib/ld-linux.so.3 /lib/ld-linux-armhf.so.3" 2>/dev/null) ;;
  arm64) LD=$(first_glob "/lib/ld-linux-aarch64.so.1 /lib64/ld-linux-aarch64.so.1" 2>/dev/null) ;;
  *)     LD= ;;
esac
# Fall back to the old wildcard only when the plugin's ELF identity could not be
# read at all, so a TV without `od` behaves exactly as it did before.
[ -n "${LD:-}" ] || LD=$(first_glob "/lib/ld-linux*.so.* /lib/ld-linux-*.so.* /lib/ld-*.so.*" 2>/dev/null)
LOADER=unknown
[ -n "${LD:-}" ] && LOADER=$(basename "$LD")
echo "LOADER=$LOADER"
echo "LOADER_PATH=${LD:-none}"
EFLAGS=unknown; FLOAT_ABI=unknown
if [ -n "${GSTSO:-}" ] && command -v od >/dev/null 2>&1; then
  bytes=$(od -An -t x1 -j 36 -N 4 "$GSTSO" 2>/dev/null | tr -d " \n")
  echo "eflag_bytes=${bytes:-none}"
  if [ -n "$bytes" ] && [ "${#bytes}" -eq 8 ]; then
    b0=$(printf "%s" "$bytes" | cut -c1-2); b1=$(printf "%s" "$bytes" | cut -c3-4)
    b2=$(printf "%s" "$bytes" | cut -c5-6); b3=$(printf "%s" "$bytes" | cut -c7-8)
    EFLAGS="0x${b3}${b2}${b1}${b0}"
    val=$(printf "%d" "$EFLAGS" 2>/dev/null || echo 0)
    if   [ "$((val & 0x400))" -ne 0 ]; then FLOAT_ABI=hard
    elif [ "$((val & 0x200))" -ne 0 ]; then FLOAT_ABI=soft
    else FLOAT_ABI=unspecified; fi
  fi
fi
echo "ELF_EFLAGS=$EFLAGS"
echo "FLOAT_ABI=$FLOAT_ABI"
echo "UNAME_M=$(uname -m 2>/dev/null || echo unknown)"

echo
echo "--- GStreamer ---"
GST_VERSION=unknown
if command -v gst-inspect-1.0 >/dev/null 2>&1; then
  GST_VERSION=$(GST_REGISTRY_FORK=no gst-inspect-1.0 --version 2>/dev/null | grep -i GStreamer | head -n1 | awk '{print $2}')
  [ -n "$GST_VERSION" ] || GST_VERSION=unknown
fi
echo "GST_VERSION=$GST_VERSION"
GST_MM=$(printf "%s" "$GST_VERSION" | cut -d. -f1-2)
echo "GST_MM=$GST_MM"

echo
echo "--- identity ---"
WEBOS_RELEASE=unknown; PRODUCT_ID=unknown; HARDWARE_ID=unknown
BOARD_TYPE=unknown; WEBOS_MANUFACTURING_VERSION=unknown
if command -v nyx-cmd >/dev/null 2>&1; then
  WEBOS_RELEASE=$(nyx-cmd OSInfo query webos_release 2>/dev/null | head -n1)
  WEBOS_MANUFACTURING_VERSION=$(nyx-cmd OSInfo query webos_manufacturing_version 2>/dev/null | head -n1)
  PRODUCT_ID=$(nyx-cmd DeviceInfo query product_id 2>/dev/null | head -n1)
  HARDWARE_ID=$(nyx-cmd DeviceInfo query hardware_id 2>/dev/null | head -n1)
  BOARD_TYPE=$(nyx-cmd DeviceInfo query board_type 2>/dev/null | head -n1)
fi
for v in WEBOS_RELEASE WEBOS_MANUFACTURING_VERSION PRODUCT_ID HARDWARE_ID BOARD_TYPE; do
  eval "cur=\$$v"; [ -n "${cur:-}" ] || eval "$v=unknown"
  eval "echo \"$v=\$$v\""
done
# The DTS-HD kernel module is built per kernel release, not per firmware.
echo "KERNEL_RELEASE=$(uname -r 2>/dev/null || echo unknown)"
echo "KERNEL_BUILD=$(uname -v 2>/dev/null || echo unknown)"

echo
echo "--- stock plugin hashes ---"
G=/usr/lib/gstreamer-1.0
# Where the installed files are: the app's own folder, or /var/lib/webosbrew for install.sh and
# for an install from a release up to 2.113 that hasn't been applied again.
APPBASE=/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler
[ -d "$APPBASE" ] || APPBASE=/usr/palm/applications/io.github.josippapez.dtsenabler
H=$(readlink /var/lib/webosbrew/init.d/restore_dts25 2>/dev/null)
case $H in
  */dts25/init_dts25.sh) H=${H%/dts25/init_dts25.sh} ;;
  *) H=$APPBASE/installed; [ -d "$H/dts25" ] || [ ! -d /var/lib/webosbrew/dts25 ] || H=/var/lib/webosbrew ;;
esac
D=$H/dts25
FP=$D/stock.fp
for f in libgstlibav libgstisomp4 libgstmatroska libgstmpegtsdemux; do
  if grep -q " $G/$f.so " /proc/mounts 2>/dev/null; then
    # A bind mount means this file is ours, so the stock hash comes from the
    # fingerprint recorded before the patch was applied.
    echo "$f.so=patched"
    echo "$f.so.stock_md5=$(sed -n "s/^$f=//p" "$FP" 2>/dev/null | head -n1)"
  elif [ -e "$G/$f.so" ]; then
    echo "$f.so.md5=$(hash_of md5 "$G/$f.so")"
    echo "$f.so.sha256=$(hash_of sha256 "$G/$f.so")"
  else
    echo "$f.so=absent"
  fi
done
[ -e /etc/gst/gstcool.conf ] && echo "gstcool.conf.sha256=$(hash_of sha256 /etc/gst/gstcool.conf)"
# LG's own sink; DTS-HD/TrueHD to eARC only arms for builds on the boot script's list.
[ -e "$G/libgstlgaudiosink.so" ] && echo "libgstlgaudiosink.so.sha256=$(hash_of sha256 "$G/libgstlgaudiosink.so")"
# webOS 6 (C1/G1): the same list, for LG's older sink.
[ -e "$G/libgstlxaudiosink.so" ] && echo "libgstlxaudiosink.so.sha256=$(hash_of sha256 "$G/libgstlxaudiosink.so")"
# Dolby Vision profile 7 FEL decoding depends on LG's build of this library.
[ -e /usr/lib/librpu_m.so ] && echo "librpu_m.so.sha256=$(hash_of sha256 /usr/lib/librpu_m.so)"
# LG's media stack offers only the codecs named here.
C=/etc/umediaserver/device_codec_capability_config.json
[ -e "$C" ] && echo "codec_capability_names=$(grep -o '"name"[[:space:]]*:[[:space:]]*"[^"]*"' "$C" 2>/dev/null | sed 's/.*"\([^"]*\)"$/\1/' | sort -u | tr '\n' ' ')"

echo
echo "--- existing state (is something already installed?) ---"
for h in /var/lib/webosbrew/init.d/restore_dts25 \
         /var/lib/webosbrew/init.d/restore_dts \
         /var/lib/webosbrew/init.d/restore_dts_c2 \
         /var/lib/webosbrew/init.d/restore_dts_mkv \
         /var/lib/webosbrew/init.d/restore_dts_wifi; do
  [ -e "$h" ] && echo "hook_present=$h" || echo "hook_absent=$h"
  [ -L "$h" ] && echo "hook_target=$(readlink "$h")"
done
echo "install_folder=$H"
echo "folders=$(cd /var/lib/webosbrew && ls -d "$APPBASE"/installed/* dts25 truehd demux25 fel25 dts* 2>/dev/null | sort -u | tr '\n' ' ')"
echo "running_folder=$(readlink /run/dts25/home 2>/dev/null || echo none)"
# The "Smoother MKV films" switch: LG's reader above reads as patched while it is on.
[ -L /var/lib/webosbrew/init.d/restore_dts_mkv ] && echo "optin_mkv-fix=on" || echo "optin_mkv-fix=off"
# "Fix slow Wi-Fi": result, time, KB/s before, KB/s after. Then the Wi-Fi chip's counters before the last reconnect.
[ -f "$APPBASE/installed/wifi/log" ] && tail -n 8 "$APPBASE/installed/wifi/log" | sed 's/^/wifi-check: /'
[ -f "$APPBASE/installed/wifi/stat" ] && sed 's/^/wifi-stat: /' "$APPBASE/installed/wifi/stat"
[ -f "$APPBASE/installed/mkv/stock" ] && echo "mkv-fix.lg_sha256=$(cat "$APPBASE/installed/mkv/stock")"
echo "our_mounts=$(grep -c 'gstreamer-1.0\|gst_1_0_registry\|gstcool.conf\|device_codec_capability' /proc/self/mountinfo 2>/dev/null || echo 0)"
# Mount point, source root and propagation: a CS on the C2 profile needed all three.
# Each one repeats in every app sandbox (/var/palm/jail), so those are only counted.
grep 'gstreamer-1.0\|gst_1_0_registry\|gstcool.conf\|device_codec_capability' /proc/self/mountinfo 2>/dev/null |
  awk '$5 ~ /\/var\/palm\/jail\// { jail++; next } { print "mount " $5 " <- " $4 " " $7 }
       END { print "mounts in app sandboxes: " jail + 0 }'
# What the media pipeline will load: the live registry, read without updating it.
REG=/mnt/flash/data/gst_1_0_registry.arm.bin
live_registry() {
  for e in dtsdec adecswitch truehdmat avdec_truehd truehddec dtseac3parse; do
    r=$(GST_REGISTRY_1_0=$REG GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no gst-inspect-1.0 "$e" 2>/dev/null |
      grep -E '^  (Filename|Rank)' | tr -s ' ' | tr '\n' ' ')
    echo "registry $e: ${r:-absent}"
  done
}
[ -e "$REG" ] && command -v gst-inspect-1.0 >/dev/null 2>&1 && bounded live_registry
HAS_DTS_AUDIODEC=no
command -v gst-inspect-1.0 >/dev/null 2>&1 && GST_REGISTRY_FORK=no gst-inspect-1.0 dts_audiodec >/dev/null 2>&1 && HAS_DTS_AUDIODEC=yes
echo "HAS_DTS_AUDIODEC=$HAS_DTS_AUDIODEC"
echo "avdec_dca=$(GST_REGISTRY_FORK=no gst-inspect-1.0 avdec_dca >/dev/null 2>&1 && echo present || echo absent)"
DCA_RANK=unknown
if [ -r /etc/gst/gstcool.conf ]; then
  DCA_RANK=$(sed -n "s/^[[:space:]]*avdec_dca[[:space:]]*=[[:space:]]*\([0-9][0-9]*\).*/\1/p" /etc/gst/gstcool.conf | head -n1)
  [ -n "$DCA_RANK" ] || DCA_RANK=absent
fi
echo "DCA_RANK=$DCA_RANK"

# How LG disabled DTS on this set. This is the value that decides which mechanism
# applies on a generation we do not cover yet, and it was the one missing from the
# first reports off unsupported TVs (issue #3, a 55C11 on GStreamer 1.16).
HAS_AVDEC_DCA=no; HAS_DTSDEC=no
if command -v gst-inspect-1.0 >/dev/null 2>&1; then
  GST_REGISTRY_FORK=no gst-inspect-1.0 avdec_dca >/dev/null 2>&1 && HAS_AVDEC_DCA=yes
  GST_REGISTRY_FORK=no gst-inspect-1.0 dtsdec    >/dev/null 2>&1 && HAS_DTSDEC=yes
fi
MKV_SO=/usr/lib/gstreamer-1.0/libgstmatroska.so
MKV_HAS_ADTS=unknown; MKV_HAS_XDTS=unknown
if [ -e "$MKV_SO" ] && command -v strings >/dev/null 2>&1; then
  if strings "$MKV_SO" 2>/dev/null | grep -q "A_DTS"; then MKV_HAS_ADTS=yes; else MKV_HAS_ADTS=no; fi
  if strings "$MKV_SO" 2>/dev/null | grep -q "audio/x-dts"; then MKV_HAS_XDTS=yes; else MKV_HAS_XDTS=no; fi
fi
echo "MKV_HAS_A_DTS_STRING=$MKV_HAS_ADTS"
echo "MKV_HAS_XDTS_CAPS_STRING=$MKV_HAS_XDTS"
MECH=unknown
if [ "$MKV_HAS_ADTS" = "no" ]; then MECH=cx-demuxer-nerf
elif [ "$MKV_HAS_ADTS" = "yes" ] && [ "$HAS_AVDEC_DCA" = "no" ] && [ "$HAS_DTSDEC" = "no" ] && [ "$HAS_DTS_AUDIODEC" = "no" ]; then MECH=webos25-retag-no-decoder
elif [ "$MKV_HAS_ADTS" = "yes" ]; then MECH=demuxer-emits-dts; fi
echo "DTS_DISABLE_MECHANISM_GUESS=$MECH"


# What is installed and switched on: issues kept needing a follow-up for these.
A=$APPBASE/appinfo.json
echo "app_version=$(sed -n 's/.*"version"[^"]*"\([^"]*\)".*/\1/p' "$A" 2>/dev/null | head -n1)"
# On webOS 5, 6 and 22 to 24 the app keeps its files in its own folder. A version up to 2.113
# had them in /var/lib/webosbrew, and they stay there until Apply.
I=$APPBASE/installed
ours() { [ -e "$I/$1" ] && echo "$I/$1" || echo "/var/lib/webosbrew/$2"; }
CX=$(ours cx dtsenabler/cx) C1=$(ours dtsc1 dtsc1) C2=$(ours c2 dtsenabler/c2) HD=$(ours dts25/4.4 dts25/4.4)
echo "hook_gate_version=$(sed -n 's/^W25_GATE_VERSION=//p' "$D/init_dts25.sh" 2>/dev/null | head -n1)"
for f in init_dts25.sh libgstadecswitch.so libgstdtsdec.so; do
  [ -f "$D/$f" ] && echo "$f.md5=$(md5sum < "$D/$f" | cut -d' ' -f1)"
done
# The file readers, the FEL plugin and faster HTTPS: a tester's own build looks like a release otherwise.
for f in "$H"/demux25/*.so "$CX"/dovip7/*.so "$CX"/fel/*.so "$CX"/https/*.so "$CX"/eac3/*.so /var/lib/webosbrew/dts_restore/fel/*.so /var/lib/webosbrew/dts_restore/https/*.so; do
  [ -f "$f" ] && { d=${f%/*}; echo "${d##*/}/${f##*/}.md5=$(hash_of md5 "$f")"; }
done
grep -hE '^(verified|forced)=' "$D/stock.fp" 2>/dev/null
for f in passthrough passthrough-hd try-plain-dts try-untested-sink multich rx-plays-dtshd hdmi-dts appdts.enabled dv-l5-full dv-hdr10 earc-mat truehd-native-es truehd-atmos; do
  [ -e "$D/$f" ] && echo "optin_$f=on" || echo "optin_$f=off"
done
echo "hdmi_dts_list=$(cat /run/dts25/hdmi-dts-core 2>/dev/null || echo absent)"
# DTS as Dolby Digital Plus 5.1 (webOS 5).
[ "$GST_MM" != 1.14 ] || { [ -e "$C1/eac3" ] && echo "optin_cx_eac3=on" || echo "optin_cx_eac3=off"; }
# Full Dolby Vision records "off" too, so the file alone does not mean on.
[ -e "$D/dv-fel" ] && [ "$(cat "$D/dv-fel" 2>/dev/null)" != off ] && echo "optin_dv-fel=on" || echo "optin_dv-fel=off"
echo "fel_live=$([ -e /run/dts25/fel ] && echo yes || echo no)"
# A C1, G1, CX or GX has its own switch, and only runs with a video decoder firmware it was checked
# with. The driver's lite model decides how many picture buffers that decoder adds, and
# fel_buffers is what the plugin was told.
if [ "$GST_MM" = 1.16 ] || [ "$GST_MM" = 1.14 ]; then
  [ "$GST_MM" = 1.16 ] || { [ -e "$C1/p7-own" ] && echo "optin_c1_p7-own=on" || echo "optin_c1_p7-own=off"; }
  [ -e "$C1/dv-fel" ] && echo "optin_c1_dv-fel=on" || echo "optin_c1_dv-fel=off"
  echo "p7_live=$([ -e /run/dts25/p7-dv ] && echo yes || echo no)"
  echo "fel_buffers=$(cat /run/dts25/fel 2>/dev/null || echo absent)"
  echo "vdec_lite_model=$(cat /sys/module/fwload_vdec/parameters/vdec_lite_model 2>/dev/null || echo unreadable)"
  echo "vdec_bin_sha256=$(hash_of sha256 /lib/firmware/vdec.bin)"
fi
# Faster HTTPS films, on a C1 or CX. Without aes and pmull in cpu_crypto the faster libnettle is as
# slow as LG's. The player lines say which libnettle LG's player has loaded right now, so a film from
# an https:// address has to be playing.
if [ "$GST_MM" = 1.16 ] || [ "$GST_MM" = 1.14 ]; then
  echo "nettle_sha256=$(hash_of sha256 /usr/lib/libnettle.so.4)"
  [ -e "$C1/https" ] && echo "optin_c1_https=on" || echo "optin_c1_https=off"
  echo "https_live=$([ -e /run/dts25/https-on ] && echo yes || echo no)"
  echo "HTTPS log:"
  tail -n 10 /run/dts25/https.log 2>/dev/null
  for p in $(pidof starfish-media-pipeline 2>/dev/null); do
    echo "player $p: $(sed -n 's|.* \(/.*libnettle[^ ]*\)$|\1|p' "/proc/$p/maps" 2>/dev/null | sort -u | tr '\n' ' ')"
  done
  echo "cpu_crypto=$(grep -m1 -i '^features' /proc/cpuinfo 2>/dev/null | tr ' ' '\n' | grep -E '^(aes|pmull)$' | tr '\n' ' ')"
  echo "FEL, Profile 7 and HTTPS at boot:"
  grep -hE "FEL |P7 |HTTPS " /tmp/dts_restore.log /tmp/dtsenabler.log 2>/dev/null | tail -n 20
fi
if [ "$GST_MM" = 1.16 ] || [ "$GST_MM" = 1.14 ]; then
  echo "Video decoder and output (a film has to be playing):"
  bounded cat /proc/lxvdec/last_created/status | head -n 60
  bounded cat /proc/lxvo/last_created/status | head -n 60
fi
echo "FEL log:"
tail -n 200 /run/dts25/fel.log 2>/dev/null
# A broken picture leaves nothing in the FEL log (a C2, #111). LG's decoder says in the kernel
# log what it was given, the size it shows after each start and skip (1920x1080 there is the
# wrong layer), its errors, and the pictures it dropped.
# "overread" is left out: a good FEL play on a C5 gives over a hundred of them.
# On a C1 it comes so often that only the last seconds are left in the kernel log: there the
# decoder status above and the FEL log say more.
video_log() {
  dmesg | grep -a "vmcu:" | grep -a -E "init_codec|_PodiOpen|display_picture|monitor .*VDISP|close vdisp|ed_delay_count|vx_user_param| ERR | WAR " |
    grep -a -v "\] overread" | cut -c1-240 | awk '/ ERR / { if (++e > 12) next } / WAR / { if (++w > 12) next } { print } END { print "decoder errors: " e + 0 ", warnings: " w + 0 }' | tail -n 80
}
echo "Video decoder log (last plays):"
bounded video_log
# The LM21U chip's driver: u8DVProfile is the profile the film was opened with (135 or 7 is profile 7, 136 or 8
# is 8, 0 is HDR10), and it names each enhancement picture it shows together with a base picture. Both come from the
# kernel log, which holds about a minute of a playing film.
lm21u_log() {
  dmesg | grep -a -E "u8DVProfile|[BE]L pts" | cut -c1-240 |
    awk '/3BL pts/ { if (++m > 3) next } !/3BL/ && /BL pts/ { if (++b > 3) next } !/3BL/ && /EL pts/ { if (++e > 3) next } { print } END { print "base pictures: " b + 0 ", enhancement pictures: " e + 0 ", not matched: " m + 0 }' | tail -n 30
}
dolby_tv() { luna-send -n 1 luna://com.webos.service.config/getConfigs '{"configNames":["tv.config.supportDolbyHDRContents"]}' </dev/null 2>/dev/null | grep -o 'supportDolbyHDRContents" *: *[a-z]*' | sed 's/.* *: *//' | head -n1; }
if nyx-cmd DeviceInfo query hardware_id 2>/dev/null | grep -q _W21U_; then
  # TVs with the LM21U chip convert profile 7 with our code ("base"), or give the chip both layers ("full").
  [ -e "$C1/p7-own" ] && echo "optin_c1_p7-own=on" || echo "optin_c1_p7-own=off"
  echo "p7_own_rpu=$(cat /run/dts25/p7-own-rpu 2>/dev/null || echo absent)"
  echo "dolby_vision_tv=$(bounded dolby_tv)"
  echo "second_layer_calls=$(grep -cE ' (MDrv_HVD_GetDvFelStreamInfo|mbrg_DMS_SetFELMode)' /proc/kallsyms 2>/dev/null)"
  echo "LM21U video driver log:"
  bounded lm21u_log
fi
for f in truehd multich dts-send; do
  [ -e "$C2/$f.on" ] && echo "optin_c2_$f=on" || echo "optin_c2_$f=off"
done
# Send DTS to the receiver: whether its watcher runs, and LG's lists as arccontroller has them.
# earcCapability is what the sound service picks from; DTS is missing from it here also while the
# watcher has added it, and the log has what it added.
if [ -e "$C2/owner" ]; then
  W=$(cat /run/dtsc2/dts-send.pid 2>/dev/null)
  [ -n "$W" ] && [ -d "/proc/$W" ] && echo "c2_dts_watcher=running" || echo "c2_dts_watcher=stopped"
  arc_state() { luna-send -n 1 -w 3000 luna://com.webos.service.arccontroller/getARCState '{}' </dev/null 2>/dev/null | tr -d '\r\n\t'; }
  echo "arc_state=$(bounded arc_state)"
  echo "C2 DTS log:"
  tail -n 10 /run/dtsc2/dts-send.log 2>/dev/null
fi
echo "C2 decoders: $(ls "$C2/decoders" 2>/dev/null | tr '\n' ' ')"
echo "C2 5.1 log:"
tail -n 40 /run/dtsc2/51.log 2>/dev/null
sound_output() {
  luna-send -n 1 -w 3000 luna://com.webos.settingsservice/getSystemSettings \
    '{"category":"sound","keys":["soundOutput","soundOutputDigital"]}' </dev/null 2>/dev/null \
    | grep -o '"soundOutput[A-Za-z]*" *: *"[^"]*"' | tr -d ' "' | tr '\n' ' '
}
echo "sound_output=$(bounded sound_output)"
echo "watcher_sound_output=$(cat /run/dts25/sound-output 2>/dev/null)"
# Apps and HDMI inputs offer DTS only if this mentions dts (Show DTS tracks).
# The live value. The app sets it at each boot and takes what configd saves off again.
edid_type() {
  script -q -e -c "luna-send -n 1 luna://com.webos.service.config/getConfigs '{\"configNames\":[\"tv.model.edidType\"]}'" /dev/null </dev/null 2>/dev/null | sed -n 's/.*"tv.model.edidType":"\([^"]*\)".*/\1/p' | head -n1
}
echo "edidType=$(bounded edid_type)"
echo "appdts_last=$(head -n1 "$D/appdts.last" 2>/dev/null)"
echo "Show DTS tracks, one line per boot:"
tail -n 10 "$D/appdts.log" 2>/dev/null
echo "eim_env=$(cat /var/systemd/system/env/eim.env 2>/dev/null)"
# pidof and maps take the target's memory lock, which a stuck task can hold.
eim_hooked() { grep -c libedidaudio "/proc/$(pidof eim | cut -d' ' -f1)/maps" 2>/dev/null; }
echo "eim_hooked=$(bounded eim_hooked)"
# A late start means something restarted LG's HDMI input service after boot.
eim_age() { awk -v up="$(cut -d' ' -f1 /proc/uptime)" '{ printf "started %.0f s after boot, %.0f s ago\n", $22 / 100, up - $22 / 100 }' "/proc/$(pidof eim | cut -d' ' -f1)/stat"; }
echo "eim: $(bounded eim_age)"
# The app reaches Homebrew Channel's exec service only through this group.
P=/var/luna-service2-dev/client-permissions.d/io.github.josippapez.dtsenabler.service.service.json
echo "hb_permission=$(grep -c org.webosbrew.hbchannel.service.group "$P" 2>/dev/null || echo missing)"
echo "edid_hook=$(cat /run/dts25/edidaudio 2>/dev/null)"
# The DTS:X switch: arccontroller preloads libearcdtsx.so through this file.
echo "arccontroller_env=$(cat /var/systemd/system/env/arccontroller.env 2>/dev/null)"
arc_hooked() { grep -c libearcdtsx "/proc/$(pidof arccontroller | cut -d' ' -f1)/maps" 2>/dev/null; }
echo "arc_hooked=$(bounded arc_hooked)"
echo "dtsx_hook=$(cat /run/dts25/earcdtsx 2>/dev/null)"

echo
echo "--- computed profile (what the app will pick) ---"
PROFILE=unknown
C2_GATE_FAIL=
case "$GST_MM" in
  1.14) PROFILE=cx-armv7-gst114 ;;
  1.16)
    if [ "$LOADER" = "ld-linux.so.3" ] && [ "$FLOAT_ABI" = "soft" ]; then PROFILE=webos6-armel-gst116
    else PROFILE="unknown-gst${GST_MM}-${LOADER}"; fi ;;
  1.24)
    if [ "$LOADER" = "ld-linux.so.3" ] && [ "$FLOAT_ABI" = "soft" ]; then PROFILE=webos25-armel-gst124
    else PROFILE="webos25-${LOADER}-${FLOAT_ABI}"; fi ;;
  1.18)
    case "$HARDWARE_ID" in
      HE_DTV_W22O_AFABATAA|HE_DTV_W22O_AFABATPU|HE_DTV_W23M_AFADATAA|HE_DTV_W23A_AFADATAA)
        case "$PRODUCT_ID" in OLED*C2*|OLED*G2*|OLED*CS*|[0-9][0-9]UR91*) C2_MODEL=1 ;; *) C2_MODEL=0 ;; esac
        if [ "$HARDWARE_ID" = HE_DTV_W23A_AFADATAA ]; then case "$PRODUCT_ID" in [0-9][0-9]UR7[35]*|[0-9][0-9]UR8[01]*) C2_MODEL=1 ;; *) C2_MODEL=0 ;; esac; fi
        case "$WEBOS_RELEASE:$GST_VERSION" in 7.*:1.18.2|8.*:1.18.5|9.*:1.18.5) C2_FWOK=1 ;; *) C2_FWOK=0 ;; esac
        [ "$WEBOS_MANUFACTURING_VERSION" != unknown ] || C2_FWOK=0
        [ "$C2_MODEL" = 1 ] || C2_GATE_FAIL="$C2_GATE_FAIL model($PRODUCT_ID)"
        [ "$BOARD_TYPE" != unknown ] || C2_GATE_FAIL="$C2_GATE_FAIL board-type"
        [ "$C2_FWOK" = 1 ] || C2_GATE_FAIL="$C2_GATE_FAIL firmware($WEBOS_MANUFACTURING_VERSION/$WEBOS_RELEASE/$GST_VERSION)"
        [ "$LOADER" = "ld-linux.so.3" ] || C2_GATE_FAIL="$C2_GATE_FAIL loader($LOADER)"
        [ "$FLOAT_ABI" = "soft" ] || C2_GATE_FAIL="$C2_GATE_FAIL float-abi($FLOAT_ABI)"
        C2_GATE_FAIL=${C2_GATE_FAIL# }
        if [ -z "$C2_GATE_FAIL" ]; then PROFILE=webos22-o22-gst118; else PROFILE=webos22-o22-c2-diagnostic; fi ;;
      *W22H*) PROFILE=webos22-w22h-diagnostic ;;
      *W23O*) PROFILE=webos23-w23o-diagnostic ;;
      *W23H*) PROFILE=webos23-w23h-diagnostic ;;
      *) PROFILE="unknown-gst${GST_MM}-${LOADER}" ;;
    esac ;;
  *) PROFILE="unknown-gst${GST_MM}-${LOADER}" ;;
esac
# Preserve the webOS 25 restore and C2 profiles even when the stock DTS element
# is registered. Use the native DTS heuristic for the remaining profiles.
# Keep this fallback in sync with the app's DETECT_PROBE. The app then reports a
# webOS 25 set with dts_audiodec as native DTS unless its compatibility check
# matches the TV or avdec_dca is at rank 0; this report has no verified table, so
# it stops here.
case "$PROFILE" in
  webos22-o22-gst118|webos22-o22-c2-diagnostic|webos25-armel-gst124) ;;
  *)
    if [ "$HAS_DTS_AUDIODEC" = "yes" ]; then
      if [ "$DCA_RANK" = "0" ]; then PROFILE=native-dts-gated
      else PROFILE=native-dts; fi
      # A 2019 TV: avdec_dca=0 only says that LG does not use that decoder. Its own dts_audiodec plays DTS.
      case "$GST_MM:$WEBOS_RELEASE" in 1.14:4.*) PROFILE=native-dts ;; esac
    fi ;;
esac
echo "PROFILE=$PROFILE"
echo "C2_GATE_FAIL=$C2_GATE_FAIL"

echo
echo "--- app log (if the app has run) ---"
L=$APPBASE/installed/log/dtsenabler.log
[ -f "$L" ] || L=/var/lib/webosbrew/dtsenabler/dtsenabler.log
if [ -f "$L" ]; then
  # Status entries are long, so a plain tail pushed Enable's outcome out of the
  # report (#18). Show what each button press did, then the latest status.
  echo "last actions:"
  awk '/^[^ ]/ { keep = /\[action\]/; if (keep) n++ }
       keep { b[n] = b[n] $0 "\n" }
       END { for (i = (n > 8 ? n - 7 : 1); i <= n; i++) printf "%s", b[i] }' "$L"
  echo "latest status:"
  awk '/^[^ ]/ { keep = !/\[action\]/; if (keep) cur = "" }
       keep { cur = cur $0 "\n"; last = cur }
       END { printf "%s", last }' "$L"
else
  echo "no app log at $L"
fi
# The service's own log, cleared at restart: what each shell step printed.
echo "service log (last 40):"
tail -n 40 /tmp/dtsenabler.log 2>/dev/null

echo
echo "--- boot hook log (since the last restart) ---"
if [ -f /tmp/dts25.log ]; then tail -n 30 /tmp/dts25.log; else echo "no boot hook log"; fi
# Tagged lines from earlier in the log, which the tail misses.
echo "tagged lines:"
grep -E "app-dts|multich:|hb-permission:|earc_route|FEL |P7 " /tmp/dts25.log 2>/dev/null | tail -n 30
# webOS 3-6 (CX, C1) boot hook.
[ -f /tmp/dts_restore.log ] && { echo "CX/webOS 6 boot hook log:"; tail -n 30 /tmp/dts_restore.log; }

echo
echo "--- DTS-HD/TrueHD eARC route log (since the last restart) ---"
if [ -f /run/dts25/lgroute.log ]; then tail -n 200 /run/dts25/lgroute.log; else echo "no route log"; fi
# Markers and watcher state; a .pid file says whether its watcher still runs.
for f in /run/dts25/* /run/dtsc1/*; do
  [ -f "$f" ] || continue
  case "$f" in
    *.log|*.out) ;;
    *.pid) p=$(cat "$f" 2>/dev/null); [ -n "$p" ] && [ -d "/proc/$p" ] && echo "$f: $p alive" || echo "$f: $p gone" ;;
    *) echo "$f: $(head -c 200 "$f" 2>/dev/null | tr '\n' ' ')" ;;
  esac
done
# Kept by init_4.4.sh on a CX: earc_route's counters each time they moved during a play, and
# whether LG's eARC output was restarted (#86).
[ -f /run/dts25/earc-route.log ] && { echo "earc_route during plays:"; cat /run/dts25/earc-route.log; }

# DTS-HD needs this module, and every refusal so far needed these by hand.
echo
echo "--- DTS-HD kernel module (earc_route) ---"
K=$D/hdmi
echo "sig_enforce=$(cat /sys/module/module/parameters/sig_enforce 2>/dev/null || echo absent)"
echo "modules_disabled=$(cat /proc/sys/kernel/modules_disabled 2>/dev/null || echo absent)"
for f in try-unverified loading; do [ -e "$K/$f" ] && echo "kmod_$f=yes" || echo "kmod_$f=no"; done
loader_check() { sh "$K/earc-route-load.sh" --check 2>&1 | tail -n 1; }
if [ -f "$K/earc-route-load.sh" ]; then echo "loader_check=$(bounded loader_check)"; else echo "loader_check=no loader installed"; fi
echo "unit=$(systemctl is-active dts25-earc.service 2>/dev/null)"
if [ -d /sys/module/earc_route ]; then
  echo "loaded, parameters:"
  for p in /sys/module/earc_route/parameters/*; do printf '%s=%s ' "${p##*/}" "$(cat "$p" 2>/dev/null)"; done
  echo
else
  echo "not loaded"
fi
echo "last load output:"
tail -n 20 /run/dts25/hdmi-watch.out 2>/dev/null
# Also the kernel's own refusals: signing, missing symbols, and LG's audio
# driver turning down DTS from HDMI ("suppported" is LG's spelling).
echo "kernel log:"
dmesg 2>/dev/null | grep -a -E "earc_route|Key was rejected|Unknown symbol|module verification|[Ll]ockdown|is not suppported" | tail -n 40
# LG's audio functions the module needs; a new kernel generation can lack them.
echo "kernel audio symbols: $(grep -E "_earc|earc_|bm_connect_block|aud_clock_update_output|output_set_earc_on|renderer_get_pcm_bypass|_cb_output_status|aud_hal_dts_supported" /proc/kallsyms 2>/dev/null | awk '{ print $3 }' | sort -u | head -n 60 | tr '\n' ' ')"

# webOS 6 (C1/G1) DTS-HD keeps its own log and files.
L=$(ours log/hd-4.4.log dtsenabler/hd-4.4.log)
if [ -d "$HD" ] || [ -f "$L" ]; then
  echo
  echo "--- webOS 6 DTS-HD ---"
  echo "files: $(ls "$HD" 2>/dev/null | tr '\n' ' ')"
  [ -e "$HD/try-untested-libs" ] && echo "optin_try-untested-libs=on" || echo "optin_try-untested-libs=off"
  # DTS from HDMI devices on a C1 or G1: the input picked, what the module makes of it (hdmi_route 1 is
  # DTS-HD, 2 DTS), whether LG's HDMI service has our library, and what that could list for the input.
  if [ "$GST_MM" = 1.16 ]; then
    echo "c1_hdmi_dts_input=$(cat "$HD/hdmi-dts" 2>/dev/null || echo off)"
    echo "c1_hdmi_dts_module: $(for p in hdmi hdmi_route hdmi_commands hdmi_restarts hdmi_hold_ms hdmi_holds hdmi_pcm_holds hdmi_hold_passed; do printf '%s=%s ' "$p" "$(cat "/sys/module/earc_route/parameters/$p" 2>/dev/null || echo absent)"; done)"
    eim_has_hdmi_lib() { grep -q libedidhdmi "/proc/$(pidof eim | cut -d' ' -f1)/maps" 2>/dev/null && echo yes || echo no; }
    echo "c1_hdmi_dts_eim_library=$(bounded eim_has_hdmi_lib)"
    echo "c1_hdmi_dts_eim_dropin=$(grep LD_PRELOAD /run/systemd/system/eim.service.d/dtsenabler.conf 2>/dev/null || echo none)"
    echo "c1_hdmi_dts_list=$(cat /run/dts25/edidhdmi 2>/dev/null || echo none)"
  fi
  tail -n 40 "$L" 2>/dev/null
fi

# What LG's side did with the route. Every receiver report so far needed a
# follow-up asking for these by hand.
echo
echo "--- LG audio sink: renderer restarts and what it told the DSP (last 40) ---"
grep -a -E "lgao_push_first_event|Caps is first or updated|same caps for normal|Connect ES Renderer|Restart renderer|Set pcm" \
  /var/log/legacy-log 2>/dev/null | sed 's/^[^T]*T\([0-9:.]*\)Z.*) /\1 /' | cut -c1-600 | tail -n 40

# How LG set up its outputs and what it reported to the sound settings. Testers
# were asked for these after silence, noise or a freeze on resume and seek.
echo
echo "--- LG output setup and errors (last 60) ---"
echo "legacy-log starts: $(head -n 1 /var/log/legacy-log 2>/dev/null | cut -c1-40)"
grep -a -E "gst_lg_audio_render_set_caps|BYPASS|setArcOnOff|setEArcOutputType|outputType Error|CONTROL_ELEMENT_SET_ERROR|sndout_connect|sndout_disconnect|NL_SOUND|NL_SETTING_CHANGE|is not suppported" \
  /var/log/legacy-log 2>/dev/null | sed 's/^[^T]*T\([0-9:.]*\)Z.*) /\1 /' | cut -c1-400 | tail -n 60

# HDMI picture drops: LG restarts hot-plug itself at boot, and the source changes
# mode on its own. Uptimes line up with earc_route's kernel log lines above.
echo
echo "--- HDMI input link events (uptime, last 30) ---"
grep -a -E "Set_RestartHPD|__HDMI21_HAL_Rx_Set_HPD|Set_EDID|SCDC TMDS Config Change|ResetLink" /var/log/legacy-log 2>/dev/null |
  sed 's/^[^[]*\(\[[0-9.]*\]\).*hdmi20 */\1 /' | cut -c1-160 | tail -n 30

echo
echo "--- audio DSP crashes ---"
# LG saves the kernel log of a crash per sound chip, and legacy-log rotates within minutes. A CS's report
# said that chip 2 was dead, but this read only chip 0's log, so not why (#61). For each crash: what LG's
# eARC output was set to from a second before the first sign of trouble on, where the chip failed if it
# says so, and its end.
dsp_crashes() {
  for f in /var/log/audio_dspdump_dmesg*.gz /var/log/legacy-log /var/log/legacy-log.*; do
    [ -f "$f" ] || continue
    case "$f" in *.gz) zcat < "$f" ;; *) cat "$f" ;; esac 2>/dev/null |
      grep -a -E "Earc Output Type|heartbeat count not changed|Exception: cause|\] pc [0-9a-f]+ |back trace:|Backtrace: sp|\] +[0-9]+: 0x|is DEAD" |
      awk -v file="${f##*/}" '
        function text(s, i) { while ((i = index(s, "] "))) s = substr(s, i + 2); return s }
        function line(s) { return substr(sprintf("%s[%.3f] %s", clock, t, s), 1, 200) "\n" }
        function crash(end, from, i, out) {
          from = failed ? failed_at : t
          if (stuck && stuck_at < from) from = stuck_at
          for (i = words > 12 ? words - 11 : 1; i <= words; i++)
            if (at[i % 12] >= from - 1 && at[i % 12] <= t) out = out word[i % 12]
          found[++crashes % 2] = out failed stuck end
          failed = stuck = ""
        }
        { t = 0; clock = "" }
        match($0, /\[ *[0-9]+\.[0-9]+\]/) { t = substr($0, RSTART + 1, RLENGTH - 2) + 0 }
        match($0, /^[^T ]*T[0-9:.]+Z/) { clock = substr($0, 1, RLENGTH) " " }
        failed && t - failed_at > 5 { crash("") }
        stuck && t - stuck_at > 5 { stuck = "" }
        /Earc Output Type/ { sub(/.*[0-9]+: /, ""); words++; at[words % 12] = t; word[words % 12] = line($0); next }
        /heartbeat count not changed/ { if (!stuck) { sub(/.*[0-9]+: dsp/, "dsp"); stuck = line($0); stuck_at = t } next }
        /Exception: cause/ {
          if (failed) crash("")
          chip = match($0, /aud[0-9]+ /) ? substr($0, RSTART, RLENGTH) : ""
          failed = line(chip text($0)); failed_at = t; tasks = frames = 0
          next
        }
        /is DEAD/ { sub(/.*[0-9]+: dsp/, "dsp"); crash(line($0)); next }
        !failed { next }
        /Backtrace: sp/ { tasks++; next }
        /\] +[0-9]+: 0x/ { if (tasks == 1 && ++frames <= 12) failed = failed "  " substr(text($0), 1, 120) "\n"; next }
        /back trace:|\] pc [0-9a-f]+ / { if (tasks == 0) failed = failed "  " substr(text($0), 1, 160) "\n" }
        END {
          if (failed) crash("")
          if (crashes) print file ", " crashes " in it, the last " (crashes > 1 ? 2 : 1) ":"
          for (i = crashes > 1 ? crashes - 1 : 1; i <= crashes; i++) printf "%s", found[i % 2]
        }'
  done
}
bounded dsp_crashes | head -n 150

# Printed before the driver reads below, so it survives one of them hanging: the
# kernel stacks name the lock a stuck task waits for. LG's kernel threads idle in
# state D by design (twelve on a healthy C5), so stacks are for user processes.
echo
echo "--- tasks stuck in uninterruptible sleep (state D) ---"
stuck_tasks() {
  n=0 u=0
  for s in /proc/[0-9]*/status; do
    nm= st= pp=
    while read -r k v; do
      case "$k" in Name:) nm=$v ;; State:) st=$v ;; PPid:) pp=$v; break ;; esac
    done 2>/dev/null < "$s"
    case "$st" in D*) ;; *) continue ;; esac
    n=$((n + 1)); [ "$n" -le 40 ] || continue
    d=${s%/status}; w=; { read -r w < "$d/wchan"; } 2>/dev/null
    if [ "$pp" = 2 ]; then echo "${d#/proc/} $nm wchan=${w:-?} (kernel thread)"; continue; fi
    echo "${d#/proc/} $nm wchan=${w:-?}"
    u=$((u + 1)); [ "$u" -le 10 ] && head -n 16 "$d/stack" 2>/dev/null | sed 's/^/  /'
  done
  [ "$n" -gt 0 ] || echo "no task is in state D"
  [ "$n" -le 40 ] || echo "($((n - 40)) more not shown)"
}
bounded stuck_tasks

echo
echo "--- eARC state ---"
earc_ctl() { amixer -c0 cget name="$1" 2>/dev/null | sed -n 's/.*: values=//p'; }
for c in "Sndout EARC OnOff" "Sndout EARC Outputtype"; do
  echo "$c=$(bounded earc_ctl "$c")"
done
# LG's own account of the output: PCM or bitstream mode, channels, underflows.
sndout() { sed -n '/^\[ARC\]/,/^$/p; /^\[EARC\]/,/^$/p' /proc/lgtv-driver/audio/sndout 2>/dev/null | tr '\n' ' '; }
echo "$(bounded sndout)"
# LG picks the eARC output from this. A tester's DD+ Atmos track played as stereo
# PCM while LG's output word asked for plain Dolby Digital.
input_property() { luna-send -n 1 -w 3000 luna://com.webos.service.audio/tv/getAudioInputProperty '{}' </dev/null 2>/dev/null | grep -o '"audioInputProperty":.*' | cut -c1-400; }
echo "LG says is playing: $(bounded input_property)"
# A soundbar on eARC that lacks DTS-HD or TrueHD cannot play the lossless carrier.
echo "receiver says it takes:"
arc_state() {
  luna-send -n 1 -w 3000 luna://com.webos.service.arccontroller/getARCState '{}' </dev/null 2>/dev/null \
    | grep -o -E '"(arcActivation|audioDeviceType|earcMatProfile|earcATMOS)":[^,}]*|"(earcCapability|advancedEarcCapability)":\[[^]]*\]'
}
bounded arc_state
# LG makes its PCM bypass last, as one rts, one srcbin and one lipsync. Names only. Reading a
# module's status, lstatus or prop under /proc/aaudio makes LG's driver send the audio DSP a
# print command, which during a play has crashed a C5's DSP and hung a G1's report, with no
# sound until a restart. Printing LG's graph (dot_module_connection) can lock its sound driver.
bypass_modules() {
  for kind in rts srcbin queue lipsync; do
    for d in /proc/aaudio/processors/*/"$kind"/*; do
      [ -d "$d" ] && printf '%s_%s ' "$kind" "${d##*/}"
    done
  done
  echo
}
echo "bypass modules: $(bounded bypass_modules)"
# On a CX or C1 (kernel 4.4) LG's module list leaves out the modules that feed eARC (a CX
# tester's reports, #86), so LG's output state is printed as well.
output_state() {
  case "$(uname -r)" in 4.4.*) ;; *) return 0 ;; esac
  echo "LG's output state:"
  head -n 80 /proc/lgtv-driver/audio/sndout 2>/dev/null
}
bounded output_state
echo "media players (another app holding audio can block the route; one from before the registry bind has no DTS decoder):"
# Not ps w: a CX's ps is procps, which lists only its own terminal's processes that way,
# and the count read 0 in every report (#86). The start time tells a player LG started at
# boot from one started after our registry was bound; the 4.4 log above has that time.
# pidof and cmdline take the process's memory lock, hence bounded.
media_players() {
  up=$(cut -d' ' -f1 /proc/uptime)
  echo "now $(date '+%F %T'), up ${up%.*} s"
  for p in $(pidof starfish-media-pipeline 2>/dev/null); do
    args=$(tr '\000' ' ' < "/proc/$p/cmdline" | cut -c1-120)
    awk -v up="$up" -v pid="$p" -v args="$args" '{ sub(/^.*\) /, ""); printf "%s started %.0f s after boot, %.0f s ago: %s\n", pid, $20 / 100, up - $20 / 100, args }' "/proc/$p/stat"
  done
}
bounded media_players
# What an HDMI source sends and which decoder took it, for "audio not supported"
# banners. Each read of LG's hdmi file adds lines to the kernel log, so it comes
# after the kernel log above.
echo "HDMI input:"
hdmi_input() {
  head -n 4 /proc/lgtv-driver/audio/hdmi 2>/dev/null | tr '\n' ' '; echo
  grep -H -E '^(Connect|Start|UserCodec)=' /proc/lgtv-driver/audio/adec.p0 /proc/lgtv-driver/audio/adec.p1 2>/dev/null | tr '\n' ' '; echo
}
bounded hdmi_input
# Failed system services: a tester's dead Home and remote keys showed up here.
echo "failed services: $(bounded systemctl --failed --no-legend --plain 2>/dev/null | awk '{ print $1 }' | tr '\n' ' ')"

# A tester's TV had Glasshouse's DTS forwarding switched on next to this tool:
# it re-ranks the decoders and takes the eARC output itself.
echo
echo "--- other audio tools on this TV ---"
echo "boot hooks: $(ls /var/lib/webosbrew/init.d/ 2>/dev/null | tr '\n' ' ')"
for p in /var/lib/lg-dts-native /var/lib/lg-dts-core /sys/module/gh_dts_native /sys/module/dts_core_route /sys/module/dts_gate \
    /run/systemd/system/umediaserver.service.d; do
  [ -e "$p" ] && echo "present=$p $(ls "$p" 2>/dev/null | tr '\n' ' ')"
done
# A tester's helper bind-mounts another model's DSP firmware over LG's and reloads it.
fw=$(grep -o ' /lib/firmware/audio_[^ ]*' /proc/mounts 2>/dev/null | tr -d '\n')
[ -n "$fw" ] && echo "audio DSP firmware replaced:$fw" || echo "audio DSP firmware: LG's own"
dsp_decoders() { ls /proc/aaudio/processors/dsp0/ 2>/dev/null | grep '^dec_' | tr '\n' ' '; }
echo "DSP decoders: $(bounded dsp_decoders)"
echo "=== end of report ==="
