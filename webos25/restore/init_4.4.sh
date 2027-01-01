#!/bin/sh
# init_4.4.sh -- kernel 4.4 (C1 on webOS 6, CX on webOS 5) DTS-HD passthrough, EXPERIMENTAL.
#
# Runs only while the opt-in marker exists ($HD44_DIR/enabled); the app writes it. DTS from HDMI
# devices to a receiver on optical works without it: then this loads the module and does the HDMI
# part only, and LG's player, its registry and dtsdec stay as the other boot script left them.
#   sh init_4.4.sh          boot or apply: take the app's newer 4.4 files, bind dtsdec, start
#                          the sound-output watcher, load earc_route-4.4.ko (a CX loads
#                          earc_route-4.4-cx.ko, and only with Full-rate). It stays until
#                          reboot: the 4.4 build has no exit
#   HD44=stop sh init_4.4.sh   stop the watcher, unbind dtsdec and put Full-rate's earc_route
#                          settings back to 0; the module stays loaded but holds nothing
#                          without the lease, so LG's audio is stock. Also turns DTS from HDMI
#                          devices off
#   HD44=hdmi HD44_INPUT=0..4 sh init_4.4.sh   DTS from HDMI devices from that input, 0 = off. Loads
#                          the module too while DTS-HD is off
#   HD44=hdmi-hold HD44_HOLD=0|1 sh init_4.4.sh   Prevent short dropouts on that input
# Always exits 0 at boot: a non-zero webosbrew init script disables root customisations.
set -u
# This file is in $BASE/dts25/4.4, and the other files of the app are in $BASE too: its own
# folder, or /var/lib/webosbrew until Apply moves what 2.113 or older put there. That app's boot
# script runs the new version of this file from the old folder.
HERE=$(cd "$(dirname "$0")" && pwd)
BASE=${HERE%/dts25/4.4}
case "$HERE" in
  */payload/4.4) # cx-dts-test.sh runs the app's own copy
    BASE=${HERE%/payload/4.4}/installed; [ -d "$BASE/cx" ] || BASE=/var/lib/webosbrew ;;
esac
HD44_DIR=$BASE/dts25/4.4
CX_DIR=$BASE/cx LOG=$BASE/log/hd-4.4.log
if [ -d "$BASE/dtsenabler/cx" ]; then CX_DIR=$BASE/dtsenabler/cx LOG=$BASE/dtsenabler/hd-4.4.log; fi
RUN=/run/dts25
PARAMS=/sys/module/earc_route/parameters
# The C1 and the CX each have their own earc_route build. Both share one vermagic.
case "$(uname -r)" in
  4.4.84-219.jcl4tvmr.6) KO=earc_route-4.4-cx.ko OTHER_KO=earc_route-4.4.ko CX=1 ;;
  *) KO=earc_route-4.4.ko OTHER_KO=earc_route-4.4-cx.ko CX= ;;
esac
MYDTS=$HD44_DIR/libgstdtsdec.so
# The analysed LG builds, one per firmware: 03.53.45, then webOS 6.4.0 (a C1 tester's,
# kernel built 20 Nov 2024), which behaves the same, then a CX's 04.64.00, where a
# tester's Denon showed DTS-HD (#86), then a C1's 03.40.87, where a tester's Denon showed
# DTS-HD MSTR, DTS:X and TrueHD Atmos (#142, not analysed).
SINK=/usr/lib/gstreamer-1.0/libgstlxaudiosink.so
SINK_SHA256="a3e8dc6ad3ed584c29008ca48579eed94ac7b27284982648f9d65d2a32d26f8d 9b1e153f36dcca8d5cb6630a479c6be2ee48deaa319f18b29c5920cde26d929d d2eb5895a546a7fd91149fc219c51b61d1e04f7eb36752ffc045aa1e6220d213 139743c074c37c2e7749b38b0d8cf0041b97d8f03f9fee1695b7b2060138e08e"
# dtsddp also depends on how these two treat E-AC-3.
ADEC=/usr/lib/gstreamer-1.0/libgstlxaudiodec.so
ADEC_SHA256="e1f1e251ccfdb7317c29d18ff967bb9c4a645feb91c962c0e84bec5893c15b4c d52533b5457d4e815e84ed13eb65e9862a9da81212a9b55230b35e8d7c64f02e ae11095d4496f65037ce9a36dae913e09f3249519e201f7cfb4a3905434c2c6f a4ba47fd9b7c169093261e5a31265b7765979832167aec3661838dc360b211a9"
LXA=/usr/lib/liblxa.so.2.0.0
LXA_SHA256="873a3784306be7ae206f447265a96fe038f75d3b897ee86de994b78315edd8ed 356c47d1567d3c0ebd7eabd9e9d6a8dcb4ba9c4679085d3cfc69c2f412ac737e 2a4c910631c84070956746961aeac605700feed9f446832285b62919e624bb1f 774eaf36114c3fde32af09076d3653ce2383a220d2374bc78e30ebe72ef54420"
# Our files go in $RUN, which only root can write: /tmp is open to every user.
REG_TMP=$RUN/registry.bin
# LG's registry path, which the CX boot hook has already bound its own registry over. Not
# GST_REGISTRY_1_0 first: that hook exports it as its own copy in /tmp, and a bind over the
# copy never reaches LG's player (a C1 tester got the plain DTS decoder after every restart).
[ -f "$CX_DIR/env.conf" ] && . "$CX_DIR/env.conf"
REG_LIVE=${BAKED_GST_REGISTRY:-${GST_REGISTRY_1_0:-}}
# The C1's TrueHD decoder, which the CX hook stages. The scan below names its own
# directories, so it is named too, or turning DTS-HD on would take TrueHD away.
THD116=$CX_DIR/truehd116
[ -f "$THD116/libgsttruehddec.so" ] || THD116=
# The C1's Dolby Vision P7 wrapper, gated on verified librpu_m.so SHA-256: webOS 6.4.0 and
# 6.5.3 (03.53.45, #107).
DOVIP7=$CX_DIR/dovip7
RPU_SHA=$(sha256sum /usr/lib/librpu_m.so 2>/dev/null)
case "${RPU_SHA%% *}" in
  2c1217c42728590168f3a29a3e9f95ed382d482423827552f1b6401bb8a738b3|cab0dde09816ce2f7d77b8a141b843460d63aa6ea29b3c6682f8d948fc4280e2) [ -f "$DOVIP7/libgstdovip7.so" ] || DOVIP7= ;;
  *) DOVIP7= ;;
esac
# The C1's Full Dolby Vision plugin. The CX hook runs first, and this file says it found the
# plugin and the TV good.
FEL=$CX_DIR/fel
[ -n "$DOVIP7" ] && [ -f "$RUN/fel" ] && [ -f "$FEL/libgstdovifel.so" ] || FEL=
# Faster HTTPS films on a C1 or CX, the same way.
HTTPS=$RUN/https
[ -f "$RUN/https-on" ] && [ -f "$HTTPS/libgstsoup.so" ] || HTTPS=

# hd44_known SHA LIST: SHA is one of the space-separated LIST.
hd44_known() { [ -n "$1" ] && case " $2 " in *" $1 "*) true ;; *) false ;; esac; }
# The app's Try anyway (a second press on DTS-HD): any build of these LG libraries that is
# there passes the lists below. The kernel check stays.
TRY=$HD44_DIR/try-untested-libs
hd44_lib_ok() { hd44_known "$1" "$2" || { [ -n "$1" ] && [ -f "$TRY" ]; }; }
hd44_log() { mkdir -p "$(dirname "$LOG")" && echo "$(date '+%F %T') $*" >> "$LOG" 2>/dev/null; }
# Link count 0: the file a bind shows was replaced after it was bound.
# shellcheck disable=SC2046 # split ls -ld into its fields
hd44_unlinked() { set -- $(ls -ld "$1" 2>/dev/null); [ "${2:-}" = 0 ]; }

# The input of DTS from HDMI devices.
HDMI_FLAG=$HD44_DIR/hdmi-dts
hd44_wanted() { [ -f "$HD44_DIR/enabled" ] || [ -f "$HDMI_FLAG" ]; }
# That input's DTS may go to a receiver on optical only while LG sends everything there on Pass Through.
# The TV's speakers would play it as noise. $1: "<soundOutput> <digital>", empty while it isn't known.
hd44_optical() {
  [ -w "$PARAMS/hdmi_optical" ] || return 0
  OPTICAL=0
  [ "$1" != "external_optical passThrough" ] || [ ! -f "$HDMI_FLAG" ] || OPTICAL=1
  [ "$(cat "$PARAMS/hdmi_optical" 2>/dev/null)" = "$OPTICAL" ] || echo "$OPTICAL" > "$PARAMS/hdmi_optical"
}

# Same file and format as webOS 25 (lgroute-control.c reads it): "<pid> <soundOutput> <digital>".
hd44_watch() {
  read -r WPID _ < /proc/self/stat
  echo "$WPID" > "$RUN/watcher.pid"
  trap 'hd44_optical ""; rm -f "$RUN/sound-output" "$RUN/watcher.pid"' EXIT
  trap 'exit 0' INT TERM HUP
  while hd44_wanted && [ ! -e "$RUN/stopping" ]; do
    luna-send -i luna://com.webos.settingsservice/getSystemSettings \
      '{"category":"sound","keys":["soundOutput","soundOutputDigital"],"subscribe":true}' \
      </dev/null 2>/dev/null | {
      out='' digital=''
      while read -r line; do
        hd44_wanted && [ ! -e "$RUN/stopping" ] || break
        v=$(echo "$line" | sed -n 's/.*"soundOutput" *: *"\([^"]*\)".*/\1/p'); [ -n "$v" ] && out=$v
        v=$(echo "$line" | sed -n 's/.*"soundOutputDigital" *: *"\([^"]*\)".*/\1/p'); [ -n "$v" ] && digital=$v
        [ -n "$out" ] && [ -n "$digital" ] || continue
        hd44_optical "$out $digital"
        echo "$WPID $out $digital" > "$RUN/sound-output.tmp" && mv -f "$RUN/sound-output.tmp" "$RUN/sound-output"
      done
    }
    hd44_optical ""
    rm -f "$RUN/sound-output"
    sleep 5
  done
}

# With Full-rate set, earc_route acts on every eARC connection while a lease is held, not only
# LG's main audio. On a C1 it forced the other decoder's connection onto eARC and eARC then
# underflowed. All three at 0 removes those hooks. Only with our marker: Native Jelly sets the
# same parameters.
hd44_hbr_reset() {
  [ -f "$HD44_DIR/hbr" ] && [ -d /sys/module/earc_route ] || return 0
  for p in es_out es_rate es_ch; do echo 0 > /sys/module/earc_route/parameters/$p; done
  hd44_log "earc_route: high bitrate reset (es_out 0, es_rate 0, es_ch 0)"
}

# LG's umediaserver keeps one media player started ahead of use (pool_size = 1), and that
# player read the registry and the ranks when it started. One from before the bind below gave
# a CX tester "This video does not support audio" on the first DTS-HD play after every restart
# (#86). An idle one is ended; LG starts the next a second later. It is idle when LG lists no
# pipeline of type "media", the only type that runs in this player (bin in
# umediaserver_resource_config.txt): webOS 25 answers an empty list, a CX's umediaserver
# (04.64.00) an object whose data is "pipeline empty", or, as on the tester's after every
# restart, a list with only the TV input's "avconnector" entry. One is left running when a
# "media" entry is listed, when no entry names a type, or when LG does not answer: the same
# player process is the one that plays.
hd44_retire_idle_players() {
  if timeout -t 1 true 2>/dev/null; then T3='timeout -t 3'; else T3='timeout 3'; fi
  for PLAYER in $(pidof starfish-media-pipeline 2>/dev/null); do
    for _ in 1 2; do
      # shellcheck disable=SC2086 # T3 is the command and its options
      ACTIVE=$($T3 luna-send -n 1 luna://com.webos.media/getActivePipelines '{}' </dev/null 2>/dev/null | tr -d '\r\n')
      case "$(printf '%s' "$ACTIVE" | tr -d ' \t')" in
        '[]'|'{'*'"data":"pipelineempty"'*) ;;
        '['*'"type":"media"'*) hd44_log "media player $PLAYER left running, LG lists a media pipeline: $(printf '%s' "$ACTIVE" | cut -c1-160)"
           return 0 ;;
        '['*'"type":"'*']') ;;
        *) hd44_log "media player $PLAYER left running, LG did not say it is idle: $(printf '%s' "${ACTIVE:-no answer}" | cut -c1-160)"
           return 0 ;;
      esac
    done
    kill -TERM "$PLAYER" 2>/dev/null && hd44_log "ended idle media player $PLAYER, started before this registry was bound"
  done
}

# Full-rate on a CX: plays reached a tester's Denon as noise, silence or Dolby Surround until a
# fast-forward or a second start (#86). The likely cause is in LG's audio DSP: it lines up its
# four eARC lanes only when it starts from a full stop. LG stops and starts it back to back when
# its stereo gives way to our 8 channels, so the start comes during the stop's fade and skips
# that. So once a play runs, eARC is disconnected, left alone until the fade is over, and
# connected again, with the controls LG's audio service uses. Disconnected and not connected
# again would mean no sound until a restart, so nothing ends this halfway.
# The receiver changes mode at every such start. With a quiet parameter, earc_route stops eARC
# before the play instead and LG's player starts it, so this is only for a play it did not start.
hd44_restart_earc() { # $1=the decoder that plays
  # 1,N is decoder N, and 32 the ARC output.
  MAIN=$(amixer -c0 cget name='Sndout MainAudio Output' 2>/dev/null | sed -n 's/.*: values=//p')
  [ "$MAIN" = "1,$1" ] || { hd44_route_log "eARC not restarted: LG's main audio is ${MAIN:-unknown}"; return 0; }
  trap '' INT TERM HUP
  if amixer -c0 cset name='Sndout Disconnect' "32,1,$1" >/dev/null 2>&1; then
    DONE="LG did not connect eARC again"
    for _ in 1 2 3; do
      sleep 0.5 2>/dev/null || sleep 1
      if amixer -c0 cset name='Sndout Connect' "32,1,$1" >/dev/null 2>&1; then DONE="eARC restarted"; break; fi
    done
    hd44_route_log "$DONE"
  else
    hd44_route_log "eARC not restarted: LG did not disconnect it"
  fi
  trap 'exit 0' INT TERM HUP
}
hd44_route_log() {
  { tail -n 79 "$RUN/earc-route.log" 2>/dev/null; echo "$(date +%T) $1"; } > "$RUN/earc-route.tmp" &&
    mv -f "$RUN/earc-route.tmp" "$RUN/earc-route.log"
}
# The newest armed line once that play has started, until it stops.
hd44_playing() {
  case "$(grep -E ' ddp: (armed on|stopped after) |\(PLAYING\)$' "$RUN/lgroute.log" 2>/dev/null | tail -n 1)" in
    *"(PLAYING)") grep ' ddp: armed on ' "$RUN/lgroute.log" | tail -n 1 ;;
  esac
}
# While a lease is held, each change of earc_route's counters is kept for the report: a jump or
# a track switch makes LG connect eARC again.
hd44_route_tick() {
  ROUTE=$(for p in "$PARAMS"/*; do [ -f "$p" ] && printf '%s=%s ' "${p##*/}" "$(cat "$p" 2>/dev/null)"; done)
  case "$ROUTE" in *lease=[1-9]*) ;; *) return 0 ;; esac
  [ "$ROUTE" = "$ROUTE_SEEN" ] || { ROUTE_SEEN=$ROUTE; hd44_route_log "$ROUTE"; }
  case "$ROUTE" in *es_ch=8*) ;; *) return 0 ;; esac
  ARMED=$(hd44_playing)
  [ -n "$ARMED" ] && [ "$ARMED" != "$PLAY_SEEN" ] || return 0
  # dtsddp logs PLAYING just before LG's sink starts its renderers.
  sleep 1
  [ "$(hd44_playing)" = "$ARMED" ] || return 0
  PLAY_SEEN=$ARMED
  [ "$(cat "$PARAMS/quiet" 2>/dev/null)" != 2 ] || { hd44_route_log "eARC started once, by LG's player"; return 0; }
  INDEX=${ARMED#*armed on ADEC}
  hd44_restart_earc "${INDEX%%,*}"
}
hd44_record_route() {
  read -r RPID _ < /proc/self/stat
  echo "$RPID" > "$RUN/recorder.pid"
  trap 'rm -f "$RUN/recorder.pid"' EXIT
  trap 'exit 0' INT TERM HUP
  ROUTE_SEEN='' PLAY_SEEN=''
  while [ -f "$HD44_DIR/enabled" ] && [ ! -e "$RUN/stopping" ]; do
    sleep 2
    hd44_route_tick
  done
}

# LG's PCM renderer scales the samples while its metadata type is above 1, and LG leaves it at 3
# or 4 on a C1: a DTS core sent as PCM turns into noise (#48). A CX's audio DSP (04.64.00) has the
# same renderer. The CX boot script's watcher sets it to 0, but it follows the GStreamer 1.16
# dtsdec's last-decision, which this dtsdec does not write. This one follows lgroute.log: dtsdec
# names each stream it wants to send as a core and waits, the type is set to 0 here, as root, and
# the stream's name goes into renderer-ok. Without that answer dtsdec decodes. Nothing is put back:
# LG sets the type itself for each stream it decodes.
# Never read a status, lstatus or prop file below /proc/aaudio: that makes the audio DSP print,
# which has crashed one.
hd44_ren_zero() {
  # Any LG decoder that is open sets a type above 1, except AC-3, E-AC-3 and AAC.
  for d in /proc/aaudio/processors/*/[Dd][Ee][Cc]_*/*/; do
    case "$d" in *"*"*|*/dec_ddp/*|*/dec_heaac/*) ;; *) WHY="LG's decoder ${d#*/processors/} is open"; return 1 ;; esac
  done
  WHY="LG's PCM renderer was not found"
  for d in /proc/aaudio/processors/dsp1/PCMREN_P0/*/; do
    [ -d "$d" ] || return 1
    echo "0x64040004 0" > "${d}cmd" || { WHY="LG's PCM renderer did not take the order"; return 1; }
  done
}
hd44_watch_renderer() {
  read -r NPID _ < /proc/self/stat
  echo "$NPID" > "$RUN/renderer.pid"
  trap 'rm -f "$RUN/renderer.pid"' EXIT
  trap 'exit 0' INT TERM HUP
  : >> "$RUN/lgroute.log"
  SIZE=$(wc -c < "$RUN/lgroute.log")
  exec 3< "$RUN/lgroute.log"
  while read -r line <&3; do :; done   # plays from before this start
  ASK='' SAID=''
  while [ -f "$HD44_DIR/enabled" ] && [ ! -e "$RUN/stopping" ]; do
    # lgroute_log empties the file at 64 KB: read it from the start again.
    WAS=$SIZE SIZE=$(wc -c < "$RUN/lgroute.log")
    [ "${SIZE:-0}" -ge "${WAS:-0}" ] || { : >> "$RUN/lgroute.log"; exec 3< "$RUN/lgroute.log"; }
    while read -r line <&3; do
      case "$line" in
        *" dts: "*"core only"|*" dts: "*" #"*) ASK=${line##*#} SAID='' ;;
        *" dts: "*"decoding"*) ASK='' ;;
      esac
    done
    if [ -n "$ASK" ]; then
      if hd44_ren_zero; then
        echo "$ASK" > "$RUN/renderer-ok.tmp" && mv -f "$RUN/renderer-ok.tmp" "$RUN/renderer-ok"
        hd44_log "PCM renderer at metadata type 0 for DTS"; ASK=''
      elif [ "$WHY" != "$SAID" ]; then SAID=$WHY; hd44_log "WARN $WHY, so DTS is decoded"; fi
    fi
    usleep 200000 || sleep 1
  done
}

hd44_start_watcher() {
  P=$(cat "$RUN/watcher.pid" 2>/dev/null)
  if [ -z "$P" ] || [ ! -d "/proc/$P" ]; then ( hd44_watch ) </dev/null >/dev/null 2>&1 & fi
}
hd44_load() {
  [ ! -d /sys/module/earc_route ] || return 0
  OUT=$(sh "$HD44_DIR/earc-route-load.sh" --dts-hd 2>&1 </dev/null)
  hd44_log "earc_route: $OUT"
}

# DTS from HDMI devices (C1/G1 on 03.53.45, experimental): the marker holds the input, 1 to 4.
# earc_route sends that input's DTS on to an eARC receiver (its parameter hdmi), or its DTS core to one
# on optical (hdmi_optical, which the watcher sets). A device only sends DTS that its input lists, so
# LG's eim, which writes those lists, gets libedidhdmi.so. The drop-in is in /run, so eim starts as LG
# made it at each boot and gets the library once the module is ready.
HDMI_TRYING=$HD44_DIR/hdmi-dts.trying
HDMI_HOLD=$HD44_DIR/hdmi-hold
HDMI_LIB=$HD44_DIR/libedidhdmi.so
HDMI_ON=$RUN/hdmi-dts
EIM_DROP=/run/systemd/system/eim.service.d/dtsenabler.conf
hd44_eim_hooked() { grep -q libedidhdmi "/proc/$(pidof eim | cut -d' ' -f1)/maps" 2>/dev/null; }
hd44_film_plays() {
  if timeout -t 1 true 2>/dev/null; then T3='timeout -t 3'; else T3='timeout 3'; fi
  # shellcheck disable=SC2086 # T3 is the command and its options
  case "$($T3 luna-send -n 1 luna://com.webos.media/getActivePipelines '{}' </dev/null 2>/dev/null | tr -d ' \t\r\n')" in
    *'"type":"media"'*) true ;; *) false ;;
  esac
}
# LG's arccontroller requires eim, so systemd restarts it too. extinput-integration hands eim the
# receiver's list only when it starts or when the list changes: without its restart every input
# keeps LG's basic list. After a few crashes systemd refuses a start until reset-failed.
hd44_eim_restart() {
  rm -f "$RUN/edidhdmi"
  systemctl daemon-reload
  systemctl reset-failed eim 2>/dev/null
  systemctl restart eim
  systemctl restart extinput-integration
}
hd44_hdmi_off() {
  [ -f "$HDMI_FLAG" ] || [ -f "$HDMI_ON" ] || [ -f "$EIM_DROP" ] || return 0
  rm -f "$HDMI_FLAG" "$HDMI_ON" "$HDMI_TRYING"
  hd44_optical ""
  [ ! -w "$PARAMS/hdmi" ] || echo 0 > "$PARAMS/hdmi"
  if [ -f "$EIM_DROP" ] || hd44_eim_hooked; then rm -f "$EIM_DROP"; hd44_eim_restart; fi
  hd44_log "HDMI DTS off"
}
# Prevent short dropouts: the module ignores false format changes shorter than this, in ms.
hd44_hdmi_hold() {
  [ -w "$PARAMS/hdmi_hold_ms" ] || return 0
  if [ -f "$HDMI_HOLD" ]; then echo 150; else echo 0; fi > "$PARAMS/hdmi_hold_ms"
}
hd44_hdmi_on() { # $1=the input; WHY says what went wrong
  hd44_hdmi_hold
  WHY="the kernel module did not load"
  [ -d "${PARAMS%/*}" ] || return 1
  WHY="the kernel module does not take it on this TV"
  echo "$1" > "$PARAMS/hdmi" || return 1
  # Before eim: its library reads it too. The watcher may have seen the output before the module was there.
  i=0; while [ ! -s "$RUN/sound-output" ] && [ "$i" -lt 5 ]; do sleep 1; i=$((i + 1)); done
  hd44_optical "$(cut -d' ' -f2- "$RUN/sound-output" 2>/dev/null)"
  [ "$(cat "$HDMI_ON" 2>/dev/null)" != "$1" ] || ! hd44_eim_hooked || return 0
  WHY="the settings could not be written"
  # Still there at the next boot: the TV went down here.
  cat /proc/sys/kernel/random/boot_id > "$HDMI_TRYING" || return 1
  sync
  LGPRE=$(sed -n 's/^Environment=LD_PRELOAD=\$LD_PRELOAD://p' /etc/systemd/system/eim.service 2>/dev/null | head -n1)
  mkdir -p "${EIM_DROP%/*}" &&
    printf '[Service]\nEnvironment=LD_PRELOAD=%s\n' "$HDMI_LIB${LGPRE:+:$LGPRE}" > "$EIM_DROP" || return 1
  hd44_eim_restart
  i=0; while ! hd44_eim_hooked && [ "$i" -lt 10 ]; do sleep 1; i=$((i + 1)); done
  # A crash comes back with another pid.
  EIM=$(pidof eim)
  sleep 3
  WHY="LG's HDMI service did not start with it"
  hd44_eim_hooked && [ "$(pidof eim)" = "$EIM" ] || return 1
  echo "$1" > "$HDMI_ON"; rm -f "$HDMI_TRYING"
  hd44_log "HDMI DTS on for HDMI $1"
}
# Does what the marker says. ERROR= on stdout is for the app's switch. A failure puts all of it back.
# One at a time: the boot's own run may still wait when the app's comes.
hd44_hdmi_apply() {
  i=0; until mkdir "$RUN/hdmi.lock" 2>/dev/null || [ "$i" -ge 40 ]; do sleep 1; i=$((i + 1)); done
  INPUT=$(head -c 1 "$HDMI_FLAG" 2>/dev/null)
  case "$INPUT" in
    [1-4]) hd44_hdmi_on "$INPUT" || { hd44_log "HDMI DTS failed: $WHY"; echo "ERROR=It was turned off again: $WHY."; hd44_hdmi_off; } ;;
    *) hd44_hdmi_off ;;
  esac
  rmdir "$RUN/hdmi.lock" 2>/dev/null
}
# The boot script runs before boot is over, and LG's services are still starting then.
hd44_hdmi_boot() {
  i=0
  until systemctl is-active bootmode-normal-boot-done.service >/dev/null 2>&1 || [ "$i" -ge 180 ]; do sleep 1; i=$((i + 1)); done
  if hd44_film_plays; then hd44_log "HDMI DTS waits until the film is over"; fi
  while [ -f "$HDMI_FLAG" ] && hd44_film_plays; do sleep 5; done
  [ ! -f "$HDMI_FLAG" ] || hd44_hdmi_apply
}

# DTS from HDMI devices. Until the module of this version is loaded the choice waits for a restart.
hd44_hdmi_start() {
  [ -f "$HDMI_FLAG" ] || return 0
  if [ -f "$HDMI_TRYING" ] && [ "$(cat "$HDMI_TRYING")" != "$(cat /proc/sys/kernel/random/boot_id)" ]; then
    hd44_log "HDMI DTS off: the TV went down while it was being turned on"
    hd44_hdmi_off
  elif [ ! -w "$PARAMS/hdmi" ]; then hd44_log "HDMI DTS waits: earc_route is not loaded, or from an older version"
  else ( hd44_hdmi_boot ) </dev/null >/dev/null 2>&1 & fi
}

hd44_stop() {
  : > "$RUN/stopping" 2>/dev/null
  for f in watcher.pid recorder.pid renderer.pid; do
    P=$(cat "$RUN/$f" 2>/dev/null)
    [ -n "$P" ] && kill "$P" 2>/dev/null
  done
  rm -f "$RUN/sound-output" "$RUN/watcher.pid" "$RUN/recorder.pid" "$RUN/renderer-ok" "$RUN/sink-ok" "$RUN/ddp-ok" "${BASE:?}/dts25/passthrough" \
    "${BASE:?}/dts25/passthrough-hd"
  [ -f /tmp/gstcool.conf ] && sed '/^dtsdec=/d;/^dtsddp=/d;/^truehdddp=/d' /tmp/gstcool.conf > "$RUN/gstcool.conf" \
    && cat "$RUN/gstcool.conf" > /tmp/gstcool.conf; rm -f "$RUN/gstcool.conf"
  hd44_hbr_reset
  if [ -f "$HDMI_FLAG" ] || [ -f "$EIM_DROP" ]; then rm -f "$HDMI_FLAG"; hd44_hdmi_apply; fi
  rm -f "$HDMI_HOLD"; hd44_hdmi_hold
  # dtsdec stays registered until the next boot but decodes again: its markers are gone.
  hd44_log "stopped; dtsdec decodes again, earc_route stays loaded until reboot, idle without the lease"
}

if [ "${HD44:-}" = stop ]; then hd44_stop; exit 0; fi
[ "${HD44:-}" = hdmi ] || hd44_wanted || exit 0
# The loader refuses when both builds are beside it, and the app's switches copy both.
rm -f "$HD44_DIR/$OTHER_KO"
if [ "${HD44:-}" = hdmi-hold ]; then
  if [ "${HD44_HOLD:-}" = 1 ]; then : > "$HDMI_HOLD"; else rm -f "$HDMI_HOLD"; fi
  hd44_hdmi_hold
  hd44_log "HDMI short dropouts: hdmi_hold_ms=$(cat "$PARAMS/hdmi_hold_ms" 2>/dev/null)"
  exit 0
fi
if [ "${HD44:-}" = hdmi ]; then
  if hd44_film_plays; then echo "ERROR=A video is playing. Stop it, then try again."; exit 0; fi
  mkdir -p "$RUN"
  case "${HD44_INPUT:-}" in
    [1-4]) echo "$HD44_INPUT" > "$HDMI_FLAG"
      if [ ! -f "$HD44_DIR/enabled" ]; then rm -f "$RUN/stopping"; hd44_load; hd44_start_watcher; fi ;;
    *) rm -f "$HDMI_FLAG" ;;
  esac
  hd44_hdmi_apply
  # Without DTS-HD nothing else needs the watcher. Its luna-send goes too, or it would wait for a line.
  if ! hd44_wanted && P=$(cat "$RUN/watcher.pid" 2>/dev/null); then kill "$P" 2>/dev/null; pkill -P "$P" 2>/dev/null; fi
  # The library's word on the list comes once LG hands over the receiver's.
  i=0; while [ -f "$HDMI_FLAG" ] && [ ! -s "$RUN/edidhdmi" ] && [ "$i" -lt 10 ]; do sleep 1; i=$((i + 1)); done
  exit 0
fi

# An app update changes the app's payload, not these staged copies, and a tester restarted
# without pressing Enable (which copies them) and kept the old init_4.4.sh. Each goes in as a
# new inode, so a process that maps the old .so keeps it, and so does this shell's script.
if [ -z "${HD44_REFRESHED:-}" ]; then
  APPBASE=/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler
  [ -d "$APPBASE" ] || APPBASE=/usr/palm/applications/io.github.josippapez.dtsenabler
  NEW=''
  # init_4.4.sh last: the new one starts with the other new files in place.
  for f in libgstdtsdec.so $KO libedidhdmi.so earc-route-load.sh init_4.4.sh; do
    [ -f "$APPBASE/payload/4.4/$f" ] || continue
    cmp -s "$APPBASE/payload/4.4/$f" "$HD44_DIR/$f" 2>/dev/null && continue
    if cp -f "$APPBASE/payload/4.4/$f" "$HD44_DIR/$f.new" && mv -f "$HD44_DIR/$f.new" "$HD44_DIR/$f"; then
      NEW="$NEW $f"
    else
      rm -f "$HD44_DIR/$f.new"; NEW="$NEW $f(failed)"
    fi
  done
  if [ -n "$NEW" ]; then
    chmod 0755 "$HD44_DIR/init_4.4.sh"
    hd44_log "refreshed from the app:$NEW"
  fi
  # Once: the guard keeps the new script from refreshing, so a copy that never compares
  # equal cannot loop.
  case "$NEW" in *" init_4.4.sh")
    HD44_REFRESHED=1; export HD44_REFRESHED; exec sh "$HD44_DIR/init_4.4.sh" ;;
  esac
fi
# A CX loads its build only for Full-rate; plain DTS-HD plays there without it.
case "$(uname -r)" in
  4.4.84-229.kcl4tv.6) HD44_KMOD=1 ;;
  4.4.84-219.jcl4tvmr.6) HD44_KMOD=; [ -f "$HD44_DIR/hbr" ] && HD44_KMOD=1 ;;
  *) hd44_log "refused: kernel $(uname -r) is not 4.4.84-229.kcl4tv.6 (C1) or 4.4.84-219.jcl4tvmr.6 (CX)"; exit 0 ;;
esac
mkdir -p "$RUN" && rm -f "$RUN/stopping"
if [ ! -f "$HD44_DIR/enabled" ]; then hd44_load; hd44_start_watcher; hd44_hdmi_start; exit 0; fi
[ -f "$MYDTS" ] || { hd44_log "refused: $MYDTS missing"; exit 0; }

# dtsdec passes the DTS core with the first marker; dtsddp also needs the second one, and
# LG's libraries to be the analysed builds. Both read them through this link.
if [ "$(readlink "$RUN/home" 2>/dev/null)" != "$BASE" ]; then
  rm -f "$RUN/home.new"; ln -s "$BASE" "$RUN/home.new"
  # The C1's mv has no -T, and would move the new link into the folder the old one names.
  mv -fT "$RUN/home.new" "$RUN/home" 2>/dev/null || { ln -sfn "$BASE" "$RUN/home"; rm -f "$RUN/home.new"; }
fi
: > "$BASE/dts25/passthrough"
: > "$BASE/dts25/passthrough-hd"
SHA=$(sha256sum "$SINK" 2>/dev/null)
if hd44_lib_ok "${SHA%% *}" "$SINK_SHA256"; then : > "$RUN/sink-ok"
else hd44_log "HD refused: untested LG sink build (${SHA%% *})"; rm -f "$RUN/sink-ok"; fi
SHA_ADEC=$(sha256sum "$ADEC" 2>/dev/null); SHA_LXA=$(sha256sum "$LXA" 2>/dev/null)
if [ -f "$RUN/sink-ok" ] && hd44_lib_ok "${SHA_ADEC%% *}" "$ADEC_SHA256" && hd44_lib_ok "${SHA_LXA%% *}" "$LXA_SHA256"; then : > "$RUN/ddp-ok"
else hd44_log "DTS-HD refused, plain DTS instead: untested LG decoder or liblxa build (${SHA_ADEC%% *} ${SHA_LXA%% *})"; rm -f "$RUN/ddp-ok"; fi
if [ -f "$RUN/ddp-ok" ] && ! { hd44_known "${SHA%% *}" "$SINK_SHA256" && hd44_known "${SHA_ADEC%% *}" "$ADEC_SHA256" && hd44_known "${SHA_LXA%% *}" "$LXA_SHA256"; }; then
  hd44_log "DTS-HD tried anyway on untested LG libraries (${SHA%% *} ${SHA_ADEC%% *} ${SHA_LXA%% *}), the user pressed Try anyway"
fi

# LG ships no dtsdec on webOS 6. As on webOS 25, the registry is rescanned with our directory
# added and bound over LG's, so the read-only /usr is never written.
REBOUND=
if [ -n "$REG_LIVE" ] && [ -f "$REG_LIVE" ]; then
  # The C1's busybox predates 1.30: its timeout takes the seconds as -t SECS.
  if timeout -t 1 true 2>/dev/null; then T60='timeout -t 60'; else T60='timeout 60'; fi
  hd44_listed() { GST_REGISTRY_1_0=$REG_TMP.c1 GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 "$1" >/dev/null 2>&1; }
  while :; do
    # shellcheck disable=SC2086 # T60 is the command and its options
    GST_REGISTRY_1_0=$REG_TMP.c1 GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=yes \
      GST_PLUGIN_PATH_1_0=${HTTPS:+$HTTPS:}/usr/lib/gstreamer-1.0:/mnt/lg/res/lglib/gstreamer-1.0:$HD44_DIR${THD116:+:$THD116}${DOVIP7:+:$DOVIP7}${FEL:+:$FEL} \
      $T60 /usr/bin/gst-inspect-1.0 dtsdec >/dev/null 2>>"$LOG"
    # Every app's http playback needs souphttpsrc.
    if [ -n "$HTTPS" ] && { [ ! -s "$REG_TMP.c1" ] || ! hd44_listed souphttpsrc; }; then
      HTTPS=
      hd44_log "HTTPS off: the registry failed with it; rescanning without it"
      rm -f "$REG_TMP.c1" "$RUN/https-on"
      continue
    fi
    # FEL is the most optional part: DTS and Profile 7 never depend on it.
    [ -n "$FEL" ] || break
    [ -s "$REG_TMP.c1" ] && hd44_listed dtsdec && hd44_listed dovip7parse && hd44_listed dovifelparse && break
    FEL=
    hd44_log "FEL off: the registry failed with it; rescanning without it"
    rm -f "$REG_TMP.c1"
  done
  if hd44_listed dtsdec; then
    # The mv replaces the file an earlier run bound, and nothing can be bound over a bind of a
    # replaced file (ENOENT: a C1 tester's Enable failed twice and LG's player kept the
    # registry from the last restart). So take off the earlier binds first: our own, or any
    # whose file was replaced since. The CX hook's live bind below stays.
    while { [ "$REG_LIVE" -ef "$REG_TMP" ] || hd44_unlinked "$REG_LIVE"; } && umount "$REG_LIVE" 2>/dev/null; do :; done
    # Our file cannot be replaced while it is bound under another bind (EBUSY). A CX boot script
    # that does not take our bind off before it binds leaves its own on top of ours at Enable:
    # a CX tester's TV kept the registry from the last restart (#86), and such a script stays
    # staged after an app update until Enable is pressed. Then the stack comes off down to LG's
    # file, the hook's binds too: this scan lists all theirs do but the C1's own dtsdec, which
    # ours replaces.
    # A C1 tester's swap failed without a word: the log said registered and the old file was bound.
    if MVERR=$(mv -f "$REG_TMP.c1" "$REG_TMP" 2>&1) || { [ -e "$REG_TMP" ] && {
         while { [ "$REG_LIVE" -ef "$REG_TMP" ] || [ "$REG_LIVE" -ef /tmp/gst_1_0_registry.arm.bin ] || hd44_unlinked "$REG_LIVE"; } &&
           umount "$REG_LIVE" 2>/dev/null; do :; done
         MVERR=$(mv -f "$REG_TMP.c1" "$REG_TMP" 2>&1); }; }; then
      chmod 644 "$REG_TMP" && chown :compositor "$REG_TMP" 2>/dev/null
    else
      hd44_log "WARN the new registry could not replace the old one, which stays: $MVERR"
    fi
    if mount -n --bind "$REG_TMP" "$REG_LIVE"; then
      hd44_log "registered dtsdec in $REG_LIVE"
      REBOUND=1
      if [ -n "$DOVIP7" ] && grep -q '^dovip7parse=' /tmp/gstcool.conf 2>/dev/null &&
         GST_REGISTRY_1_0="$REG_LIVE" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 dovip7parse >/dev/null 2>&1; then
        : > "$RUN/p7-dv"
      else
        rm -f "$RUN/p7-dv"
        FEL=
      fi
      [ -n "$FEL" ] || rm -f "$RUN/fel"
    else
      hd44_log "WARN could not bind the registry over $REG_LIVE; LG's player keeps the one from the last restart"
    fi
  else
    rm -f "$REG_TMP.c1"
    hd44_log "WARN dtsdec did not register; DTS stays on the CX decoder"
  fi
else
  hd44_log "WARN no GStreamer registry path (enable DTS first); DTS stays on the CX decoder"
fi

# LG's libgstcool applies gstcool.conf ranks; the CX hook raised avdec_dca to 290, above
# dtsdec's own 256. The hook binds /tmp/gstcool.conf, so it is rewritten in place (sed -i
# would swap the inode out from under the bind).
GC_TMP=/tmp/gstcool.conf
if [ -f "$GC_TMP" ] && ! grep -q '^dtsdec=' "$GC_TMP"; then
  sed 's/^\[rank\]$/[rank]\ndtsdec=300/' "$GC_TMP" > "$RUN/gstcool.conf" && cat "$RUN/gstcool.conf" > "$GC_TMP"
  rm -f "$RUN/gstcool.conf"
  grep -q '^dtsdec=300$' "$GC_TMP" && hd44_log "dtsdec ranked 300, above avdec_dca" \
    || hd44_log "WARN could not rank dtsdec in $GC_TMP"
fi
# dtsddp reads its mode here: 2 sends DTS-HD, 1 only measures, 0 is plain dtsdec. A C1 tester's
# DTS-HD played in mode 2, so it is the default; a tester's own choice stays.
[ -f "$HD44_DIR/ddp-test" ] || echo 2 > "$HD44_DIR/ddp-test"
# Without the analysed LG builds it would be dtsdec in a bin, so dtsdec itself plays.
if [ -f "$RUN/ddp-ok" ] && [ "$(head -c 1 "$HD44_DIR/ddp-test")" != 0 ] && [ -f "$GC_TMP" ] && ! grep -q '^dtsddp=' "$GC_TMP"; then
  sed 's/^\[rank\]$/[rank]\ndtsddp=310/' "$GC_TMP" > "$RUN/gstcool.conf" && cat "$RUN/gstcool.conf" > "$GC_TMP"
  rm -f "$RUN/gstcool.conf"
  grep -q '^dtsddp=310$' "$GC_TMP" && hd44_log "dtsddp ranked 310, above dtsdec" \
    || hd44_log "WARN could not rank dtsddp in $GC_TMP"
fi
# TrueHD MAT requires HBR (768 kHz) from earc_route, so truehdddp is ranked only with HD44_KMOD and the hbr marker.
if [ -n "$HD44_KMOD" ] && [ -f "$RUN/ddp-ok" ] && [ -f "$HD44_DIR/hbr" ] && [ "$(head -c 1 "$HD44_DIR/ddp-test")" != 0 ] && [ -f "$GC_TMP" ] && ! grep -q '^truehdddp=' "$GC_TMP"; then
  sed 's/^\[rank\]$/[rank]\ntruehdddp=310/' "$GC_TMP" > "$RUN/gstcool.conf" && cat "$RUN/gstcool.conf" > "$GC_TMP"
  rm -f "$RUN/gstcool.conf"
  grep -q '^truehdddp=310$' "$GC_TMP" && hd44_log "truehdddp ranked 310, above truehddec" \
    || hd44_log "WARN could not rank truehdddp in $GC_TMP"
fi
# After the ranks: the next player reads them as it starts.
[ -z "$REBOUND" ] || hd44_retire_idle_players

hd44_start_watcher
P=$(cat "$RUN/recorder.pid" 2>/dev/null)
if [ -n "$CX" ] && { [ -z "$P" ] || [ ! -d "/proc/$P" ]; }; then ( hd44_record_route ) </dev/null >/dev/null 2>&1 & fi
P=$(cat "$RUN/renderer.pid" 2>/dev/null)
# One from before renderer-ok never answers dtsdec, and on a plain kill it puts the old metadata
# type back, which is noise once DTS plays.
if [ -n "$P" ] && [ ! -f "$RUN/renderer-ok" ]; then kill -9 "$P" 2>/dev/null; P=; fi
if [ -z "$P" ] || [ ! -d "/proc/$P" ]; then
  : > "$RUN/renderer-ok"
  ( hd44_watch_renderer ) </dev/null >/dev/null 2>&1 &
fi

[ -z "$HD44_KMOD" ] || hd44_load
# High bitrate, opt-in: eARC as 8 channels at 192 kHz for dtsddp's lease, from LG's next
# eARC connect. Left as is without the marker: Native Jelly sets the same parameters.
if [ -n "$HD44_KMOD" ] && [ -f "$HD44_DIR/hbr" ] && [ -d /sys/module/earc_route ]; then
  if echo 8 > $PARAMS/es_ch && echo 192000 > $PARAMS/es_rate && echo 1 > $PARAMS/es_out; then
    hd44_log "earc_route: high bitrate set (es_ch 8, es_rate 192000, es_out 1)"
  else
    hd44_log "earc_route: high bitrate refused: $(cat $PARAMS/es_ch $PARAMS/es_rate $PARAMS/es_out 2>&1 | tr '\n' ' ')"
  fi
fi
hd44_hdmi_start
exit 0
