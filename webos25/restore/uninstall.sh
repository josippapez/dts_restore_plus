#!/bin/sh
#
# uninstall.sh - Remove the unified webOS 25 DTS + TrueHD/MLP restore.
#
# Run as root ON THE TV: sh uninstall.sh
#
# Reverses install.sh:
#   1. Removes the boot hook symlink.
#   2. Unmounts all bind-mounts (lazy detach as a fallback when a live mapping
#      such as WebAppMgr holds one busy), restoring LG's originals:
#        - /etc/umediaserver/device_codec_capability_config.json
#        - /etc/gst/gstcool.conf
#        - /usr/lib/gstreamer-1.0/libgstlibav.so
#        - /usr/lib/gstreamer-1.0/libgstisomp4.so       (container DTS)
#        - /usr/lib/gstreamer-1.0/libgstmpegtsdemux.so  (container DTS)
#        - /usr/lib/gstreamer-1.0/libgstmatroska.so     (Dolby Vision profile 7)
#        - /usr/lib/gstreamer-1.0/libgstvideoparsersbad.so (Profile 7 RPU normalization)
#        - /usr/lib/gstreamer-1.0/libgstmpegpsdemux.so  (DTS in .vob)
#        - /mnt/flash/data/gst_1_0_registry.arm.bin
#   2c. Regenerates a clean STOCK registry -- and this gates step 3.
#   3. Removes dts25/stock.fp and /var/lib/webosbrew/{dts25,truehd,demux25,fel25},
#      and the same folders the app keeps in its own folder (installed/),
#      but ONLY if 2c succeeded. If the registry could not be rebuilt the staged
#      files are kept on purpose (deleting plugins the live registry still names
#      breaks other apps' audio) and the script says so loudly; re-run it.
#   4. Restarts the media pipeline.
#
# The bind-mounts are the only thing that alters live behaviour; unmounting
# them fully reverts the TV. A REBOOT is recommended to guarantee a clean
# state (drops any in-memory registry the media process already cached).
#
set -u

LOG=/tmp/dts25.log
DTS_DEST=/var/lib/webosbrew/dts25
THD_DEST=/var/lib/webosbrew/truehd
DMX_DEST=/var/lib/webosbrew/demux25
FEL_DIR=/var/lib/webosbrew/fel25
HOOK=/var/lib/webosbrew/init.d/restore_dts25

CFG_LIVE=/etc/umediaserver/device_codec_capability_config.json
GC_LIVE=/etc/gst/gstcool.conf
LGLIBAV=/usr/lib/gstreamer-1.0/libgstlibav.so
DMX_ISO=/usr/lib/gstreamer-1.0/libgstisomp4.so
DMX_TSD=/usr/lib/gstreamer-1.0/libgstmpegtsdemux.so
DMX_MKV=/usr/lib/gstreamer-1.0/libgstmatroska.so
DMX_PSD=/usr/lib/gstreamer-1.0/libgstmpegpsdemux.so
DMX_PARSE=/usr/lib/gstreamer-1.0/libgstvideoparsersbad.so
REG_TARGET=/mnt/flash/data/gst_1_0_registry.arm.bin
# Where the app keeps the same folders.
APP_HOME=/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler/installed
# The app-DTS opt-in bind (tv.model.edidType). Both it and configd's cache are
# rebuilt at boot, so this is belt and braces -- it just avoids leaving the TV
# claiming DTS on its inputs until the next power cycle.
# NOTE the /tmp path, not /var/run: /var/run is a symlink to /tmp/var/run, so a
# bind made here is recorded in /proc/mounts under the RESOLVED path. Writing
# /var/run/... would make every "is it already mounted" guard miss -- stacking a
# fresh mount on every run and never unmounting on Disable.
LLS_LIVE=/tmp/var/run/tvconfig/lls/factorydb.json
# The pristine stock fingerprints recorded by init_dts25.sh. It lives under
# $DTS_DEST, which step 3 removes wholesale; removing it explicitly keeps the
# intent visible and still holds if that directory removal fails.
STOCK_FP=$DTS_DEST/stock.fp

log() { echo "[dts25-uninstall $(date '+%Y-%m-%d %H:%M:%S')] $*" >> "$LOG" 2>&1; }

# Unmount one bind target, falling back to a LAZY detach when it is busy.
# Measured on a real C5: umount of /usr/lib/gstreamer-1.0/libgstlibav.so fails
# with "target is busy" because WebAppMgr (pid 3492) has the .so mapped, while
# `umount -l` succeeds. Without this fallback an uninstall only logged a WARN and
# silently left the libav override applied -- i.e. it was not reversible at all.
# Same semantics as w25_umount() in init_dts25.sh.
w25_umount() {
  grep -q " $(realpath "$1" 2>/dev/null || echo "$1") " /proc/mounts 2>/dev/null || { log "no bind-mount present over $1"; return 0; }
  if umount "$1" 2>>"$LOG"; then log "unmounted bind over $1 (reverted to LG original)"; return 0; fi
  if umount -l "$1" 2>>"$LOG"; then log "lazy-detached busy bind over $1 (a live mapping held it)"; return 0; fi
  log "WARN could not unmount $1, even lazily"
  return 1
}

log "=== unified DTS+TrueHD uninstall start ==="
EDID_LEFT=

STOP_SCRIPT=$(dirname "$0")/init_dts25.sh
[ -f "$STOP_SCRIPT" ] || STOP_SCRIPT=$DTS_DEST/init_dts25.sh
[ -f "$STOP_SCRIPT" ] || STOP_SCRIPT=$APP_HOME/dts25/init_dts25.sh
STOP_VERSION=$(sed -n 's/^W25_GATE_VERSION=//p' "$STOP_SCRIPT" 2>/dev/null | head -n1)
# W25_PT=stop exists since 35; an older script would run a full apply instead.
if [ "${STOP_VERSION:-0}" -ge 35 ] 2>/dev/null; then
  W25_PT=stop sh "$STOP_SCRIPT" || log "WARN passthrough stop failed; continuing (a reboot clears /run/dts25)"
fi
# The app's install watches for its own folder going away.
GUARD=$(cat /run/dts25/guard.pid 2>/dev/null)
if [ -n "$GUARD" ] && grep -q dts25 "/proc/$GUARD/cmdline" 2>/dev/null; then kill "$GUARD"; fi
rm -f /run/dts25/fel /run/dts25/guard.pid
# The app's Try anyway on an untested LG sink, or on plain DTS on webOS 26, must not
# outlive Remove, even when step 3 keeps $DTS_DEST.
rm -f "$DTS_DEST/try-untested-sink" "$DTS_DEST/try-plain-dts" "$APP_HOME/dts25/try-untested-sink" "$APP_HOME/dts25/try-plain-dts"

# --- 1. Remove boot hook ---------------------------------------------------
if [ -L "$HOOK" ] || [ -e "$HOOK" ]; then
  rm -f "$HOOK" && log "removed boot hook $HOOK"
else
  log "boot hook not present"
fi
# The app's "Smoother MKV films" switch. Its bind is over the MKV reader, which step 2 unmounts.
rm -f /var/lib/webosbrew/init.d/restore_dts_mkv
rm -rf /media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler/installed/mkv
# The app's "Dolby Vision in MKV films" switch, from before an update to webOS 25. Its list is
# over LG's, which step 2 unmounts.
rm -f /var/lib/webosbrew/init.d/restore_dts_dv /run/dts25/p7-dv
rm -rf /media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler/installed/dv
# The app's "Fix slow Wi-Fi" switch. Its loop ends once the hook is gone.
rm -f /var/lib/webosbrew/init.d/restore_dts_wifi
rm -rf /media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler/installed/wifi

# --- 2. Unmount all binds --------------------------------------------------
# Rootfs paths only. The same binds propagate into every app jail (27 jail-side
# copies per library on a real C5); those are left alone deliberately, because
# detaching a jail's own view of the library would break that jail.
for T in "$CFG_LIVE" "$GC_LIVE" "$LGLIBAV" "$DMX_ISO" "$DMX_TSD" "$DMX_MKV" "$DMX_PSD" "$DMX_PARSE" "$REG_TARGET" "$LLS_LIVE"; do
  w25_umount "$T"
done
# Show DTS tracks in apps: put the factory tv.model.edidType back and drop
# configd's override. W25_APPDTS exists since 47.
rm -f "$DTS_DEST/hdmi-dts" "$APP_HOME/dts25/hdmi-dts"  # the HDMI hook stays while either switch wants it
if [ "${STOP_VERSION:-0}" -ge 47 ] 2>/dev/null; then
  EDID_NOW=$(W25_APPDTS=off sh "$STOP_SCRIPT" 2>/dev/null | sed -n 's/^EDIDTYPE=//p')
  EDID_STOCK=$(grep -o '"edidType":"[^"]*"' "$LLS_LIVE" 2>/dev/null | head -n1 | sed 's/.*:"//; s/"$//')
  case $EDID_NOW in
    *dts*)
      if [ "$EDID_NOW" != "$EDID_STOCK" ]; then
        log "WARN app-dts: edidType is still $EDID_NOW (the TV's settings service did not take the factory value)"
        EDID_LEFT=$EDID_NOW
      fi ;;
  esac
  [ -n "$EDID_LEFT" ] || log "app-dts: factory edidType restored"
fi
# The app's DTS:X switch: arccontroller preloads a library from $DTS_DEST, which step 3 removes.
ARC_ENV=/var/systemd/system/env/arccontroller.env
case $(readlink "$ARC_ENV" 2>/dev/null) in */dts25/arccontroller.env) ARC_OURS=1 ;; *) ARC_OURS=0 ;; esac
if [ "$ARC_OURS" = 1 ] || grep -q libearcdtsx "$ARC_ENV" 2>/dev/null; then
  rm -f "$ARC_ENV" && systemctl restart arccontroller && log "dts:x: arccontroller back to stock"
fi
rm -f /run/dts25/registry.bin /run/dts25/registry.new /run/dts25/home

# --- 2b. A clean STOCK GStreamer registry on disk ---------------------------
# Ours is bind-mounted, so the umount above already put LG's back. Releases up to 2.113
# copied theirs over the file instead, so one that names our plugins is rebuilt here from
# LG's own. Left alone it breaks media-pipeline app audio (e.g. Spotify) once step 3 has
# removed those plugins (root-caused on a real C5, 2026-07-23). When the scan fails, an
# emptied file without its .done stamp makes LG's own service rebuild it at the next boot.
# Same as w25_stock_registry() in init_dts25.sh.
REG_OK=0
# Refuse while any plugin bind of ours is still mounted: the scan would read OUR library
# at the stock path, and step 3 would delete the files under that bind.
BINDS_LEFT=0
for T in "$LGLIBAV" "$DMX_ISO" "$DMX_TSD" "$DMX_MKV" "$DMX_PSD" "$DMX_PARSE"; do
  grep -q " $T " /proc/mounts 2>/dev/null && BINDS_LEFT=1
done
# The media pipeline's own plugin folders: a G6 has a third one. Same lookup as
# w25_gst_path() in init_dts25.sh, from systemd's root-owned default environment.
GST_PATH=$(cat /etc/systemd/system.conf /etc/systemd/system.conf.d/*.conf 2>/dev/null |
  sed -n 's/^DefaultEnvironment=GST_PLUGIN_PATH_1_0=\([^ "]*\).*/\1/p' | tail -n 1)
: "${GST_PATH:=/usr/lib/gstreamer-1.0:/mnt/lg/res/lglib/gstreamer-1.0}"
CLEAN_REG=/tmp/gst_clean_reg.bin
rm -f "$CLEAN_REG" 2>/dev/null
if [ "$BINDS_LEFT" = 0 ] && [ -s "$REG_TARGET" ] && ! grep -q -e /var/lib/webosbrew/ -e /dts25/libgst "$REG_TARGET"; then
  REG_OK=1
elif [ "$BINDS_LEFT" = 1 ]; then
  log "WARN refusing to rebuild the stock registry: a plugin bind of ours is still mounted, so the scan would not be reading stock plugins"
elif GST_REGISTRY_1_0="$CLEAN_REG" \
   GST_PLUGIN_PATH_1_0="$GST_PATH" \
   GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=yes \
   timeout 60 /usr/bin/gst-inspect-1.0 >/dev/null 2>>"$LOG" && [ -s "$CLEAN_REG" ] &&
   cp -f "$CLEAN_REG" "$REG_TARGET" 2>>"$LOG"; then
  REG_OK=1
  # As LG's gst-registry.sh leaves it: WebAppMgr isn't root.
  { chmod 666 "$REG_TARGET"; chown :compositor "$REG_TARGET"; } 2>/dev/null
  log "regenerated clean stock registry over the one an older release wrote"
else
  rm -f "$REG_TARGET".done.*
  if : > "$REG_TARGET"; then
    REG_OK=1
    log "WARN clean stock registry scan failed; emptied $REG_TARGET, so the TV rebuilds it at the next restart"
  else
    log "WARN could not write $REG_TARGET"
  fi
fi
rm -f "$CLEAN_REG" 2>/dev/null

# --- 3. Remove install dirs (ONLY once LG's registry is back) --------------
if [ "$REG_OK" = 1 ]; then
  if [ -f "$STOCK_FP" ]; then
    rm -f "$STOCK_FP" && log "removed $STOCK_FP"
  else
    log "$STOCK_FP not present"
  fi
  for D in "$DTS_DEST" "$THD_DEST" "$DMX_DEST" "$FEL_DIR" "$APP_HOME/dts25" "$APP_HOME/truehd" "$APP_HOME/demux25" "$APP_HOME/fel25"; do
    if [ -d "$D" ]; then
      rm -rf "$D" && log "removed $D"
    else
      log "$D not present"
    fi
  done
else
  log "DEFERRED: kept $DTS_DEST, $THD_DEST, $DMX_DEST and $FEL_DIR because LG's registry could not be rebuilt"
fi

# --- 4. Restart media pipeline ---------------------------------------------
if killall starfish-media-pipeline 2>>"$LOG"; then
  log "restarted starfish-media-pipeline"
else
  log "note: starfish-media-pipeline not running"
fi

log "=== unified DTS+TrueHD uninstall done ==="
if [ -n "$EDID_LEFT" ]; then
  echo "WARNING: the TV's settings service did not answer, so 'Show DTS tracks in apps' is"
  echo "still on (edidType is $EDID_LEFT). Restart the TV; if apps still list DTS, run"
  echo "install.sh, turn the switch off in the app, then run uninstall.sh again."
fi
if [ "$REG_OK" = 1 ]; then
  echo "DTS + TrueHD uninstall complete (reboot recommended). See $LOG for details."
else
  echo ""
  echo "*** DTS + TrueHD uninstall INCOMPLETE ***"
  echo ""
  echo "The bind-mounts are gone and the boot hook is removed, so nothing of ours"
  echo "will be applied again. But LG's plugin registry could NOT be put back, so the"
  echo "staged files were deliberately KEPT -- which also means the live registry"
  echo "still lists our dtsdec and it can still load, so DTS may keep decoding"
  echo "until that registry is rebuilt:"
  echo "    $DTS_DEST"
  echo "    $THD_DEST"
  echo "    $DMX_DEST"
  echo "Deleting them while the live registry still references them would break"
  echo "audio in other apps. Please re-run:  sh uninstall.sh"
  echo "See $LOG for details."
fi
# Always 0: a non-zero exit here would trip the webosbrew failsafe.
exit 0
