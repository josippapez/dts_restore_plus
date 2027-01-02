#!/bin/bash
# dts_restore boot-time init script.
# Installed to /var/lib/webosbrew/dts_restore/ and run on every boot via
# /var/lib/webosbrew/init.d/restore_dts (webosbrew's run-parts). Re-applies the
# DTS/DV GStreamer overrides. Safe to run repeatedly - every step is idempotent.
# Copyright (c) 2022-2025 Pete Batard <pete@akeo.ie>
# See https://github.com/RootMyTV/RootMyTV.github.io/issues/72
set -u

PAYLOAD_DIR=$(dirname "$(realpath "$0" 2>/dev/null || echo "$0")")
GST_SRC="$PAYLOAD_DIR/gst"
LOG=/tmp/dts_restore.log

log() { echo "[dts_restore] $*" >> "$LOG" 2>/dev/null; }
# A bind of a file that has since been removed shows a link count of 0.
# shellcheck disable=SC2046 # split ls -ld into its fields
unlinked() { set -- $(ls -ld "$1" 2>/dev/null); [ "${2:-}" = 0 ]; }
# A bind of ours on LG's registry path: this script's, init_4.4.sh's (the app's DTS-HD), or
# one whose file was since replaced.
our_registry_bind() { [ "$1" -ef /tmp/gst_1_0_registry.arm.bin ] || [ "$1" -ef /run/dts25/registry.bin ] || unlinked "$1"; }
# LG keeps one media player started ahead of use, and it read the registry and the ranks
# when it started. The one from boot did that before the binds below and has no DTS
# decoder: the first play after a restart said "This video does not support audio" (#86).
# An idle one is ended, and LG starts the next. It is idle when LG lists no pipeline of
# type "media", the only type that runs in this player: webOS 25 answers an empty list, a
# CX (04.64.00) an object whose data is "pipeline empty", or, as on a tester's after every
# restart, a list with only the TV input's "avconnector" entry. One is left running when a
# "media" entry is listed, when no entry names a type, or when LG does not answer.
retire_idle_players() {
  # The C1's busybox predates 1.30: its timeout takes the seconds as -t SECS.
  if timeout -t 1 true 2>/dev/null; then t3='timeout -t 3'; else t3='timeout 3'; fi
  for player in $(pidof starfish-media-pipeline 2>/dev/null); do
    for _ in 1 2; do
      active=$($t3 luna-send -n 1 luna://com.webos.media/getActivePipelines '{}' </dev/null 2>/dev/null | tr -d '\r\n')
      case "$(printf '%s' "$active" | tr -d ' \t')" in
        '[]'|'{'*'"data":"pipelineempty"'*) ;;
        '['*'"type":"media"'*) log "media player $player left running, LG lists a media pipeline: $(printf '%s' "$active" | cut -c1-160)"; return 0 ;;
        '['*'"type":"'*']') ;;
        *) log "media player $player left running, LG did not say it is idle: $(printf '%s' "${active:-no answer}" | cut -c1-160)"; return 0 ;;
      esac
    done
    kill -TERM "$player" 2>/dev/null && log "ended idle media player $player, started before the registry was bound"
  done
}

# GStreamer registry path captured at install time (boot has no GST env of its own).
BAKED_GST_REGISTRY=""
[ -f "$PAYLOAD_DIR/env.conf" ] && . "$PAYLOAD_DIR/env.conf"

# Kill switch: `touch .../disabled` to skip everything without uninstalling.
if [ -f "$PAYLOAD_DIR/disabled" ]; then
  rm -f /run/dts25/p7-dv /run/dts25/fel
  log "disabled flag present - skipping"
  exit 0
fi

# The compiled decoders read their settings through this link.
if [ "$(readlink "/run/dts25/home" 2>/dev/null)" != "/var/lib/webosbrew" ]; then
  mkdir -p "$(dirname "/run/dts25/home")"; rm -f "/run/dts25/home.new"; ln -s "/var/lib/webosbrew" "/run/dts25/home.new"
  # The C1's mv has no -T, and would move the new link into the folder the old one names.
  mv -fT "/run/dts25/home.new" "/run/dts25/home" 2>/dev/null || { ln -sfn "/var/lib/webosbrew" "/run/dts25/home"; rm -f "/run/dts25/home.new"; }
fi
# webOS 6 (OLED C1/G1, GStreamer 1.16): install.sh stages a dtsdec there and
# nowhere else. It decodes DTS, or passes it to an optical/ARC receiver when
# passthrough is on. Both paths below are compiled into that dtsdec.
GST116=""
[ -f "$PAYLOAD_DIR/gst116/libgstdtsdec.so" ] && GST116="$PAYLOAD_DIR/gst116"
PT_FLAG=/var/lib/webosbrew/dtsc1/passthrough
PT_RUN=/run/dtsc1
# webOS 6 has no TrueHD decoder: install.sh --truehd stages one (experimental).
# In a directory of its own, so it is scanned with or without the dtsdec above.
THD116=""
[ -f "$PAYLOAD_DIR/truehd116/libgsttruehddec.so" ] && THD116="$PAYLOAD_DIR/truehd116"
# Dolby Vision Profile 7 wrapper: for the video decoder of a C1, G1, CX or GX, and for the two
# builds of librpu_m.so it was first made for (webOS 6.4.0 and 6.5.3, #107). It no longer uses
# that library. install.sh stages it on webOS 6, and on webOS 5 with --p7.
P7_DV=/run/dts25/p7-dv
DOVIP7=""
if [ -f "$PAYLOAD_DIR/dovip7/libgstdovip7.so" ]; then
  rpu_sha=$(sha256sum /usr/lib/librpu_m.so 2>/dev/null)
  case "${rpu_sha%% *}" in
    2c1217c42728590168f3a29a3e9f95ed382d482423827552f1b6401bb8a738b3|cab0dde09816ce2f7d77b8a141b843460d63aa6ea29b3c6682f8d948fc4280e2) DOVIP7="$PAYLOAD_DIR/dovip7" ;;
    *) if [ "$(dd if=/lib/firmware/vdec.bin bs=1 skip=12 count=3 2>/dev/null)" = o20 ]; then DOVIP7="$PAYLOAD_DIR/dovip7"
       else log "P7 parser skipped: this is not the video decoder of a C1 or CX"; fi ;;
  esac
fi
# Full Dolby Vision (FEL): install.sh --fel stages the plugin (experimental). It takes
# the P7 wrapper's place (its rank is built in), so it needs that one, and a video decoder
# firmware it was checked with.
FEL_LIVE=/run/dts25/fel
FEL="" FEL_WHY=""
if [ -f "$PAYLOAD_DIR/fel/libgstdovifel.so" ]; then
  vdec_sha=$(sha256sum /lib/firmware/vdec.bin 2>/dev/null)
  if [ -z "$DOVIP7" ]; then FEL_WHY="the P7 parser is not in use"
  else case "${vdec_sha%% *}" in
    712d657d77428c65b8f1a73f1fa38a1092c588e07adf4c60d78ccf51c7ebe7bd|253fc09e6300b576dd63e81cab91bdbf817824f8b0ce4f53cfa4b2fdc8cd8d6b|96eab299ad427fd976ed471c6d465b11647e997f6f7014218e5d425c696a2db6|a1742bc38e964175442fbc396200a6e43f39c0f67b923156a245ca684e5bcb69|25564df13b361250283c123934c08dcc1f300c9d2774b73d8bd0b6e5e246cc3b|9e8b4677d5a8acd1b53638b30ff63b595fa1aff49e9a3d42dc57e4981f30ca55|162c661e7d267f678cb637fc1dbec22d678d59c6658db72aedefa127ad06acb2|d97182028424e84489184747a1f2ab120d246f2ed9d3fd8c3a0b44977d828447|3631590200e41173c336c1e25fa1ffa1a6d0f50fe5e8c68bfa3ed7c398ede6e2|dc79ac91cb7f95874d51ae5cdf1f29a285bedf17749aa45a8aece6536957ece8) FEL="$PAYLOAD_DIR/fel" ;;
    *) FEL_WHY="unrecognized vdec.bin (${vdec_sha%% *})" ;;
  esac; fi
fi
# Faster HTTPS films: install.sh --https stages both files (experimental), and they are used only
# over the libnettle of webOS 6 03.53.45 or of the CX's 04.64.00. They run
# from /run: a registry that names a deleted plugin leaves every app without http. An older
# copy is replaced, never written over, as a player may have it loaded.
HTTPS_RUN=/run/dts25/https
HTTPS="" HTTPS_WHY=""
if [ -f "$PAYLOAD_DIR/https/libgstsoup.so" ]; then
  nettle_sha=$(sha256sum /usr/lib/libnettle.so.4 2>/dev/null)
  if [ "${nettle_sha%% *}" != 66ca0f290efb265c22765543506703722fe08115fcb02f882b592969793f2943 ] && [ "${nettle_sha%% *}" != 5dcf098dae2d26adfe8c5d351863904039e70f1e5ddf9b993104607369639e60 ]; then HTTPS_WHY="unrecognized libnettle.so.4 (${nettle_sha%% *})"
  elif mkdir -p "$HTTPS_RUN" && cp -f "$PAYLOAD_DIR/https/libnettle-fast.so" "$HTTPS_RUN/nettle.new" && chmod 644 "$HTTPS_RUN/nettle.new" &&
       mv -f "$HTTPS_RUN/nettle.new" "$HTTPS_RUN/libnettle.so.4" && cp -f "$PAYLOAD_DIR/https/libgstsoup.so" "$HTTPS_RUN/soup.new" &&
       chmod 644 "$HTTPS_RUN/soup.new" && mv -f "$HTTPS_RUN/soup.new" "$HTTPS_RUN/libgstsoup.so"; then HTTPS=$HTTPS_RUN
  else HTTPS_WHY="the files could not be copied to $HTTPS_RUN"; fi
fi
# listed FILE FACTORY: that registry has it. Without the file GStreamer would scan.
listed() { [ -s "$1" ] && GST_REGISTRY_1_0="$1" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 "$2" >/dev/null 2>&1; }

# 1. Override the GStreamer plugins LG nerfed (guarded against double-mounting).
#    libgstmpegtsdemux.so is included for future m2ts/BD DTS support; the loop
#    silently skips it when the file is absent (it is not in every release).
for lib in libgstisomp4.so libgstisomp4_1_8.so libgstmatroska.so libgstlibav.so libgstmpegtsdemux.so; do
  src="$GST_SRC/$lib"
  target="/usr/lib/gstreamer-1.0/$lib"
  [ -f "$src" ] || continue
  if grep -q " $target " /proc/mounts 2>/dev/null; then
    log "$lib already overridden"
  else
    log "overriding $target"
    mount -n --bind -o ro "$src" "$target" || log "WARN: bind mount failed for $lib"
  fi
done

# 2. Refresh the GStreamer registry (regenerated in /tmp, bound over the real path).
REG="${GST_REGISTRY_1_0:-$BAKED_GST_REGISTRY}"
REBOUND=""
if [ -n "$REG" ] && [ -f "$REG" ]; then
  # A registry bound by an install without dtsdec is rebuilt, and so is one that
  # lists truehddec, dovip7, dovifel or our libgstsoup when it is not staged now, or the
  # other way round.
  THD_REG=""
  grep -q "/truehd116/libgsttruehddec.so" "$REG" && THD_REG=1
  P7_REG=""
  grep -q "/dovip7/libgstdovip7.so" "$REG" && P7_REG=1
  FEL_REG=""
  grep -q "/fel/libgstdovifel.so" "$REG" && FEL_REG=1
  HTTPS_REG=""
  grep -q "$HTTPS_RUN/libgstsoup.so" "$REG" && HTTPS_REG=1
  if grep -q " $REG " /proc/mounts 2>/dev/null && { [ -z "$GST116" ] || grep -q "$GST116/libgstdtsdec.so" "$REG"; } &&
     [ "$THD_REG" = "${THD116:+1}" ] && [ "$P7_REG" = "${DOVIP7:+1}" ] && [ "$FEL_REG" = "${FEL:+1}" ] && [ "$HTTPS_REG" = "${HTTPS:+1}" ]; then
    log "registry already overridden"
  else
    log "refreshing GStreamer registry"
    export GST_REGISTRY_1_0=/tmp/gst_1_0_registry.arm.bin
    # GST_PLUGIN_PATH_1_0 replaces GST_PLUGIN_PATH, so keep the one in use.
    P=${GST_PLUGIN_PATH_1_0-${GST_PLUGIN_PATH-}}
    # Our binds come off first, down to LG's file. A file bound under another bind can be
    # neither removed nor replaced (EBUSY), and init_4.4.sh binds its registry over this
    # one's: on a CX tester's TV with DTS-HD on, Enable kept the registry from the last
    # restart (#86). And nothing can be bound over a bind of a file since removed (ENOENT).
    # The top bind is looked at, not /proc/mounts: that lists the real path, and LG's
    # /mnt/flash/data is a symlink on a CX. init_4.4.sh runs after this script and binds
    # its own again.
    while our_registry_bind "$REG" && umount "$REG" 2>/dev/null; do :; done
    while :; do
      # GStreamer keeps the first plugin of a name, so our libgstsoup.so goes before LG's.
      D=""
      for d in "$HTTPS" "$GST116" "$THD116" "$DOVIP7" "$FEL"; do [ -n "$d" ] && D="${D:+$D:}$d"; done
      [ -z "$D$HTTPS_WHY" ] || export GST_PLUGIN_PATH_1_0="$D${D:+${P:+:}}$P"
      # LG runs its services with GST_REGISTRY_UPDATE=no, and GStreamer then keeps a registry
      # file it finds: a decoder a switch staged after boot was only picked up at the next
      # restart. Without the file it scans, as at boot.
      rm -f "$GST_REGISTRY_1_0"
      GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 > /dev/null 2>&1
      # Every app's http playback needs souphttpsrc.
      if [ -n "$HTTPS" ] && ! listed "$GST_REGISTRY_1_0" souphttpsrc; then
        HTTPS="" HTTPS_WHY="the registry failed with it"
        log "HTTPS removed: $HTTPS_WHY; rescanning without it"
        continue
      fi
      # FEL is the most optional part: DTS and Profile 7 never depend on it.
      [ -n "$FEL" ] || break
      listed "$GST_REGISTRY_1_0" dovifelparse && listed "$GST_REGISTRY_1_0" dovip7parse && break
      FEL="" FEL_WHY="the registry failed with it"
      log "FEL removed: $FEL_WHY; rescanning without it"
    done
    chmod 644 "$GST_REGISTRY_1_0" 2>/dev/null
    chown :compositor "$GST_REGISTRY_1_0" 2>/dev/null
    if mount -n --bind "$GST_REGISTRY_1_0" "$REG"; then REBOUND=1; else log "WARN: registry bind failed"; fi
  fi
fi
#    Check whether dovip7parse is confirmed in the live registry; /run/dts25/p7-dv
#    is only created below once its rank is also present in /tmp/gstcool.conf.
P7_READY=0
REG_REAL=$(realpath "$REG" 2>/dev/null || echo "$REG")
if [ -n "$DOVIP7" ] && [ -n "$REG" ] && grep -q " $REG_REAL " /proc/mounts 2>/dev/null &&
   GST_REGISTRY_1_0="$REG" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 dovip7parse >/dev/null 2>&1; then
  P7_READY=1
fi

# 3. Raise avdec_dca priority and apply the stereo downmix coefficients.
#    A rank file written by an install without dtsdec is rebuilt from LG's.
if [ -n "$GST116" ] && [ -f /tmp/gstcool.conf ] && ! grep -q "^dtsdec=" /tmp/gstcool.conf; then
  umount /etc/gst/gstcool.conf 2>/dev/null
  rm -f /tmp/gstcool.conf
fi
if [ ! -f /tmp/gstcool.conf ] && [ -f /etc/gst/gstcool.conf ]; then
  log "overriding /etc/gst/gstcool.conf"
  front=1.25; center=0.75; lfe=0.75; rear=0.75; rear2=0.70
  [ -f "$PAYLOAD_DIR/downmix.conf" ] && . "$PAYLOAD_DIR/downmix.conf"
  if [ -n "$GST116" ]; then
    # dtsdec is compiled at rank 256: put it above avdec_dca, in the same section.
    sed -e "s/avdec_dca=0/avdec_dca=290/" -e '/avdec_dca=/a\
dtsdec=300' /etc/gst/gstcool.conf > /tmp/gstcool.conf
  else
    sed "s/avdec_dca=0/avdec_dca=290/" /etc/gst/gstcool.conf > /tmp/gstcool.conf
  fi
  {
    echo ""
    echo "[downmix]"
    echo "front=$front"
    echo "center=$center"
    echo "lfe=$lfe"
    echo "rear=$rear"
    echo "rear2=$rear2"
  } >> /tmp/gstcool.conf
  mount -n --bind /tmp/gstcool.conf /etc/gst/gstcool.conf || log "WARN: gstcool bind failed"
fi
#    truehddec gets its rank in the same file while it is staged, and loses it
#    when it is not. Written in place: the file is bound, and a new one would
#    leave the bind on the old.
if [ -n "$THD116" ] && [ -f /tmp/gstcool.conf ] && ! grep -q "^truehddec=" /tmp/gstcool.conf; then
  new=$(sed '/avdec_dca=/a\
truehddec=300' /tmp/gstcool.conf) && printf '%s\n' "$new" > /tmp/gstcool.conf
  if grep -q "^truehddec=" /tmp/gstcool.conf; then log "truehddec ranked 300"; else log "WARN: could not rank truehddec"; fi
elif [ -z "$THD116" ] && grep -q "^truehddec=" /tmp/gstcool.conf 2>/dev/null; then
  new=$(sed '/^truehddec=/d' /tmp/gstcool.conf) && printf '%s\n' "$new" > /tmp/gstcool.conf
  log "truehddec's rank removed"
fi
if [ "$P7_READY" = 1 ] && [ -f /tmp/gstcool.conf ] && ! grep -q "^dovip7parse=" /tmp/gstcool.conf; then
  new=$(sed '/avdec_dca=/a\
dovip7parse=130' /tmp/gstcool.conf) && printf '%s\n' "$new" > /tmp/gstcool.conf
  if grep -q "^dovip7parse=" /tmp/gstcool.conf; then log "dovip7parse ranked 130"; else log "WARN: could not rank dovip7parse"; fi
elif [ "$P7_READY" != 1 ] && grep -q "^dovip7parse=" /tmp/gstcool.conf 2>/dev/null; then
  new=$(sed '/^dovip7parse=/d' /tmp/gstcool.conf) && printf '%s\n' "$new" > /tmp/gstcool.conf
  log "dovip7parse's rank removed"
fi
if [ "$P7_READY" = 1 ] && grep -q "^dovip7parse=" /tmp/gstcool.conf 2>/dev/null; then
  mkdir -p "$(dirname "$P7_DV")" && : > "$P7_DV"
  # Each film notes there how many of its RPUs were converted, from LG's player, which isn't root.
  : >> "$FEL_LIVE.log"; chmod 666 "$FEL_LIVE.log" 2>/dev/null
else
  rm -f "$P7_DV"
fi
#    LG's player isn't root. dovifelparse writes its log from there, and reads how many
#    picture buffers LG's video decoder adds: 4, or 2 with the driver's lite model.
if [ -n "$FEL" ] && [ -f "$P7_DV" ] && listed "$REG" dovifelparse; then
  FEL_SPARE=2; [ "$(cat /sys/module/fwload_vdec/parameters/vdec_lite_model 2>/dev/null)" != N ] || FEL_SPARE=4
  echo "$FEL_SPARE" > "$FEL_LIVE"; : >> "$FEL_LIVE.log"; chmod 666 "$FEL_LIVE.log" 2>/dev/null
  log "FEL on: profile 7 films use their enhancement layer ($FEL_SPARE spare buffers)"
else
  rm -f "$FEL_LIVE"
  [ -z "$FEL" ] || FEL_WHY="it is not in LG's registry, or Profile 7 is off"
  [ -z "$FEL_WHY" ] || log "FEL off: $FEL_WHY"
fi

#    Our libgstsoup.so notes there, from LG's player, which libnettle it got.
if [ -n "$HTTPS" ] && listed "$REG" souphttpsrc && grep -q "$HTTPS_RUN/libgstsoup.so" "$REG"; then
  : >> "$HTTPS_RUN.log"; chmod 666 "$HTTPS_RUN.log" 2>/dev/null; : > /run/dts25/https-on
  log "HTTPS on: LG's player loads the faster libnettle"
else
  rm -f /run/dts25/https-on
  [ -z "$HTTPS" ] || HTTPS_WHY="it is not in LG's registry"
  [ -z "$HTTPS_WHY" ] || log "HTTPS off: $HTTPS_WHY"
fi
#    After the ranks: the next player reads them as it starts.
[ -z "$REBOUND" ] || retire_idle_players

# 4. Passthrough opt-in (webOS 6 dtsdec only): a watcher writes
#    "<its pid> <soundOutput> <soundOutputDigital>" on every sound settings
#    change. dtsdec passes DTS through only while that pid is alive and the
#    output is an optical/ARC receiver on Pass Through.
#    The C1's kill -0 "" succeeds, so a missing pid is checked on its own.
pid=$(cat "$PT_RUN/watcher.pid" 2>/dev/null)
# A watcher from before renderer-ok never answers dtsdec, and on a plain kill its guard puts the old
# metadata type back, which is noise once DTS plays.
if [ -n "$pid" ] && [ ! -f "$PT_RUN/renderer-ok" ]; then
  pkill -9 -P "$pid"; kill -9 "$pid" 2>/dev/null
  rm -f "$PT_RUN/sound-output" "$PT_RUN/watcher.pid"; pid=
fi
if [ -n "$GST116" ] && [ -f "$PT_FLAG" ] && { [ -z "$pid" ] || ! kill -0 "$pid" 2>/dev/null; }; then
  mkdir -p "$PT_RUN"
  : > "$PT_RUN/renderer-ok"
  (
    read -r MY _ < /proc/self/stat
    echo "$MY" > "$PT_RUN/watcher.pid"
    trap 'rm -f "$PT_RUN/sound-output" "$PT_RUN/watcher.pid" "$PT_RUN/renderer-ok"' EXIT
    trap 'exit 0' INT TERM HUP
    # LG's PCM renderer scales the samples while its metadata type is above 1, and Dolby MAT leaves
    # it at 3: the bitstream turns into noise. dtsdec names each stream it wants to pass through and
    # waits. The type is set to 0 here, as root, and the stream's name goes into renderer-ok.
    # Without that answer dtsdec decodes. Nothing is put back: LG sets the type itself for each
    # stream it decodes.
    # Never read a status, lstatus or prop file below /proc/aaudio: that makes the audio DSP print,
    # which has crashed one.
    (
      # Any LG decoder that is open sets a type above 1, except AC-3, E-AC-3 and AAC.
      ren_zero() {
        for d in /proc/aaudio/processors/*/[Dd][Ee][Cc]_*/*/; do
          case "$d" in *"*"*|*/dec_ddp/*|*/dec_heaac/*) ;; *) why="LG's decoder ${d#*/processors/} is open"; return 1 ;; esac
        done
        why="LG's PCM renderer was not found"
        for d in /proc/aaudio/processors/dsp1/PCMREN_P0/*/; do
          [ -d "$d" ] || return 1
          echo "0x64040004 0" > "${d}cmd" || { why="LG's PCM renderer did not take the order"; return 1; }
        done
      }
      last= ask=
      read -r last < "$PT_RUN/last-decision"
      while w= && read -r w < "$PT_RUN/watcher.pid" && [ "$w" = "$MY" ]; do
        line=
        read -r line < "$PT_RUN/last-decision"
        if [ -n "$line" ] && [ "$line" != "$last" ]; then
          last=$line ask= said=
          case "${line#* }" in "passthrough "*) ask=${line##*#} ;; esac
        fi
        if [ -n "$ask" ]; then
          if ren_zero; then
            echo "$ask" > "$PT_RUN/renderer-ok.tmp" && mv -f "$PT_RUN/renderer-ok.tmp" "$PT_RUN/renderer-ok"
            log "PCM renderer at metadata type 0 for DTS"; ask=
          elif [ "$why" != "$said" ]; then said=$why; log "WARN: $why, so DTS is decoded"; fi
        fi
        usleep 200000 || sleep 1
      done
    ) &
    while [ -f "$PT_FLAG" ]; do
      out= digital=
      luna-send -i luna://com.webos.settingsservice/getSystemSettings \
        '{"category":"sound","keys":["soundOutput","soundOutputDigital"],"subscribe":true}' \
        </dev/null | while read -r line; do
          v=$(echo "$line" | sed -n 's/.*"soundOutput" *: *"\([^"]*\)".*/\1/p'); [ -n "$v" ] && out=$v
          v=$(echo "$line" | sed -n 's/.*"soundOutputDigital" *: *"\([^"]*\)".*/\1/p'); [ -n "$v" ] && digital=$v
          [ -n "$out" ] && [ -n "$digital" ] || continue
          echo "$MY $out $digital" > "$PT_RUN/sound-output.tmp" && mv -f "$PT_RUN/sound-output.tmp" "$PT_RUN/sound-output"
        done
      rm -f "$PT_RUN/sound-output"   # subscription ended: decode until it is back
      sleep 5
    done
  ) </dev/null >/dev/null 2>&1 &
  log "sound-output watcher started"
fi

# Always succeed: a non-zero webosbrew init script trips the failsafe that
# disables ALL root customisations on the next boot.
exit 0
