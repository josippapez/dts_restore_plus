#!/bin/sh
# webOS25 DTS + TrueHD restore. Runs at boot via /var/lib/webosbrew/init.d/restore_dts25.
#
# THREE BYTE-IDENTICAL COPIES (CLAUDE.md rule 3): this file, the base64 INIT_B64
# blob in restore/install.sh, and w25InitScriptBody() in app/service/service.js.
# The block between the W25-COMPAT markers is additionally shared verbatim with
# the app's read-only DETECT_PROBE, so the verdict the UI shows is the verdict
# this script enforces. Change one copy -> change all three.
#
# MODES
#   (default)     apply: self-heal check (unowned -> revert+unlink; owned but the
#                 core payload is incomplete -> refuse, delete nothing) -> version
#                 guard -> identity gate -> loader gate -> binds -> post-bind
#                 proof -> registry commit.
#   W25_CHECK=1   read-only preflight for install.sh / the app's Enable: prints
#                 VERDICT/REASON/LABEL/CANFORCE/LOADER and exits. Binds nothing,
#                 writes nothing, toasts nothing.
#   W25_STAND_DOWN=1
#                 put this TV back on stock and exit: drop our binds and rebuild
#                 LG's registry if one of ours is live. No gate, no binds, no
#                 toast, and it can never apply anything. This is what the two
#                 installers call when their preflight refuses AFTER they have
#                 already detached the binds, so "nothing is applied" is true
#                 rather than merely intended.
#   W25_PT=start|stop
#                 only start or stop the DTS passthrough sound-output watcher
#                 (the app's toggle), then exit.
#   W25_APPDTS=on|off
#                 only set or restore tv.model.edidType live (the app's "Show
#                 DTS tracks in apps" toggle), print EDIDTYPE=<value> and exit.
#   W25_KMOD=run  internal: holds earc_route loaded while DTS-HD passthrough is on.
#   W25_TAKE_FROM=<folder>
#                 copy the user's settings from another folder of ours ($W25_HOME of
#                 an older install) into this one, and exit. Applies nothing.
#   FORCE=1       explicit opt-in on a TV that is not in the verified table.
#
# Always exits 0: a non-zero webosbrew init script trips the failsafe that
# disables ALL root customisations on the next boot. Every refusal path binds
# nothing -- the overrides are system-wide (they propagate into every app jail),
# so "not sure" must mean "do not touch this TV". The container demuxers are
# OPTIONAL: without them DTS still works in MKV, which is how this shipped before
# the gate existed, so each is bound only when staged.
#
# WHERE THINGS ARE: W25_HOME holds dts25/, truehd/, demux25/, fel25/ and hi10dec/. The app keeps
# it in its own folder ("installed"), so removing the app removes everything; install.sh
# keeps it in /var/lib/webosbrew. The binaries find it through /run/dts25/home.
#
# NOTHING OUTSIDE W25_HOME MAY OUTLIVE A RESTART WITHOUT IT: once the app is gone its
# boot hook is a dangling link and no code of ours runs. So our media registry is bind-
# mounted from /run and never written to disk, eim.env and arccontroller.env are links
# into W25_HOME, and edidType is set again at each boot instead of being saved.
#
# A refusal also REPAIRS: it drops the binds, the registry's too, and rebuilds LG's
# registry when the one on disk is ours (releases up to 2.113 copied it there).
#
# STAGED FILES ARE LEFT IN PLACE ON A REFUSAL, DELIBERATELY. A refused install
# links no boot hook, so nothing of ours ever runs again on that TV; the files
# in W25_HOME are inert without the binds. They are kept because
# stock.fp is among them, and that recorded baseline is the only way a later boot
# can tell "the firmware changed" from "this TV was never verified" -- deleting it
# would downgrade every future drift into a bare "unverified". The app's Uninstall
# removes them on demand.
set -u
LOG=/tmp/dts25.log
W25_LOG=$LOG
toast() { luna-send -n 1 luna://com.webos.notification/createToast "{\"sourceId\":\"io.github.josippapez.dtsenabler\",\"message\":\"$1\"}" >/dev/null 2>&1; }
echo "--- dts25+truehd $(date) ---" >> $LOG 2>&1
if [ -z "${W25_HOME:-}" ]; then
  W25_HOME=$(realpath "$0" 2>/dev/null)
  case $W25_HOME in
    */dts25/init_dts25.sh) W25_HOME=${W25_HOME%/dts25/init_dts25.sh} ;;
    *) W25_HOME=/var/lib/webosbrew ;;
  esac
fi
# >>> W25-COMPAT-BEGIN
# Compatibility gate + reversibility helpers -- the SINGLE AUTHORED COPY.
# Everything here is either a pure measurement or an explicitly-called action;
# merely sourcing this block mounts, deletes and writes nothing, which is what
# lets the app's read-only probe reuse it as-is.
EXPECT_GST=1.24
# Stamp identifying the GATE this script enforces. The installed copy on a TV is
# only rewritten by Enable / install.sh, so a TV enabled under an older app keeps
# running that older script -- while the app's own probe judges with the compat
# block embedded in the NEW build. The app compares this value (which it reads
# from its own embedded copy of this block) against the one it finds in the
# installed script, and reports the hook as stale instead of silently rewriting a
# privileged file behind the user's back.
#
# BUMP THIS whenever the behaviour of this script changes. It is deliberately
# independent of the app version: a cosmetic app release must not invalidate a
# perfectly current hook, and a gate change must not hide behind an unchanged app
# version. check-init-sync.sh proves the three IN-REPO copies match; this proves
# the ON-TV copy matches the app that is asking, and sync-init.sh refuses to
# regenerate the derived copies if the body moved while this did not.
#   1  first gate: verified-sets table, loader gate, post-bind proof, self-heal,
#      stand-down on every refusal, /etc fingerprints, hook stamp.
#   2  w25_stock_registry refuses while a plugin bind of ours survives; the two
#      installers stand the TV down on a refusal instead of leaving it half-way.
#   3  the verified-sets table also keys on a product-id glob. Plugin hashes are
#      not model-unique -- a G5/M5 ships byte-identical copies of all three -- so
#      a hash-only match used to report `verified` with the C5's label on hardware
#      nobody had tested. A hash match on a different model is now `unverified`
#      with CANFORCE=1 and a reason that says the artifacts are identical but the
#      model is untested, which routes it through the existing explicit opt-in
#      instead of auto-applying.
#   4  fixes a regression in 3: the near-match early-return skipped the FORCE=1
#      handling, so "Try anyway" reported the same refusal as Enable -- the message
#      told the user to opt in and then ignored them. Reported by a G5 owner. Also
#      adds the G5 row, which is now owner-verified on firmware 33.30.97.
#   5  adds adecswitch (GstBin, compiled rank 320) to the CORE payload: it fronts
#      Dolby (AC-3/E-AC-3) caps ahead of decproxy (rank 300) so a decodebin3 stream
#      switch on the same bin does not tear down and rebuild the HW decoder mid-
#      switch, while still handing Dolby off to decproxy for the actual decode.
#      Required like dtsdec/libav (w25_core_staged/w25_loader_ok) and added to the
#      post-bind registry proof (w25_reg_has_all), which now checks SIX elements.
#      A `[sw_decoder] adecswitch=320` line in the generated gstcool.conf remains a
#      config-level kill switch (rank 0 reverts to stock decodebin3 behaviour).
#   27 shadows libgstmatroska.so too (optional demuxer, Dolby Vision profile 7):
#      bound in APPLY 2c, unbound by w25_drop_binds, fingerprinted in stock.fp and
#      drift-checked like the /etc keys, so an older stock.fp without it is not drift.
#   41 opt-in DTS-HD/TrueHD over eARC Pass Through; LG's mixer is only read.
#   42 self-heal, stand-down and the boot apply continue when passthrough stop fails.
#   45 libgstmpegpsdemux.so (optional, DTS in .vob / MPEG-PS) is bound in APPLY 2c,
#      unbound by w25_drop_binds and counted by w25_plugin_binds_present. It is NOT
#      fingerprinted (no stock.fp key, no drift check), and the registry proof
#      requires mpegpsdemux only when our bind is live.
#   46 verified set for the G2 on firmware 33.22.95.
#   47 the app-DTS opt-in sets tv.model.edidType live through configd's setConfigs
#      (no bind, no configd restart); W25_APPDTS=on|off is the app's toggle.
#   48 with the app-DTS opt-in on, eim preloads libedidaudio.so so the HDMI-input
#      EDIDs keep LG's stock audio list (no DTS).
#   49 ...but not on a TV whose factory edidType already lists dts.
#   50 DTS-HD/TrueHD over eARC allowed on the G3's LG sink build (33.31.68).
#   51 webos25/kmod earc_route, held loaded by a supervisor; stand-down,
#      self-heal and Disable stop it.
#   52 verified stock plugin set for the G3 on firmware 33.31.68.
#   53 the HDMI opt-in loads earc_route itself, which keeps the HDMI input on DTS;
#      hdmi-watch.sh is gone.
#   54 earc_route is also held loaded while app DTS-HD passthrough is on (its app
#      lease replaces dtsdec's PCM relabel), and on 6.12 kernels too.
#   55 the HDMI passthrough opt-in is gone: earc_route is held for DTS-HD only.
#   57 earc_route is loaded by a transient systemd unit; the toggle waits for it.
#   58 adds an optional HEVC parser for Profile 7 BL+RPU playback.
#   59 earc_route only on ptl4tv.5 unless the user opts in (try-unverified);
#      stopping it also stops 2.78's hdmi-watch.sh.
#   60 refreshes idle media workers after registry commit for MP4 TrueHD activation.
#   61 earc_route is refused as "signed" where the kernel enforces module signatures.
#   62 DTS-HD/TrueHD over eARC allowed on the C3's LG sink build (43.21.71).
#   63 ... and on the G5's (43.21.77, webOS 26), which the C5, C2 and G2 share.
#   64 the HDMI EDID hook creates eim's env folder where the TV has none.
#   65 the sound-output watcher also runs for the 5.1 PCM opt-in (multich).
#   66 DTS is decoded on the TV by itself when the eARC receiver lists no DTS-HD.
#   67 verified row for the UT81 (LCD, W24P) on webOS 10.2.2 (33.22.86).
#   68 verified set for the G5 OLED65G56LS on firmware 43.21.96 (issue #53).
#   69 registry rebuilds scan the media pipeline's own plugin folders (issue #60).
#   70 ...from systemd's default environment only, never a running process.
#   71 ...and with only "DTS" on, when it lists no DTS at all, while TrueHD goes out.
#   72 verified set for the C6 OLED77C62LA on firmware 43.21.79.
#   73 /run/dts25/p7-dv marks the P7 parser bound; without it P7 plays as HDR10.
#   74 verified set for the B5 OLED48B5PUA on firmware 43.22.72.
#   75 the generated gstcool.conf has adecswitch=320 in [rank] and adecswitch=0 in
#      [sw_decoder], so it is ranked in LG's playbin3 pipelines only. Enable writes
#      that file, so this stamp asks for one Enable after the update.
#   76 rx-plays-dtshd: the watcher writes no decode-dts (issue #71).
#   77 turning "Show DTS tracks in apps" off writes an "off" line for the app, and
#      self-heal reverts edidType, the eim hook and our DTS:X file when the app is gone.
#   78 the DTS-HD module loads on 6.12.44-352 (webOS 26) without Try anyway.
#   79 verified sets for the C4, G3 and C2 on webOS 26 (43.21.96, 43.22.04, 43.22.27) and
#      the B3 OLED55B33LA on 33.31.75; the P7 parser accepts their librpu_m.so.
#   80 verified set for the C4 OLED77C4PUA on 33.31.69.
#   81 w25_pt_sink_verified moved into the compat block, so the app can tell an untested
#      LG audio sink before DTS-HD is pressed.
#   82 try-untested-sink: the user's Try anyway writes sink-ok for an LG sink build
#      that is not on the tested list.
#   83 the sound-output watcher reads the setting again while it is not Pass Through.
#   84 verified set for the B6 OLED55B62LA on firmware 43.22.31 (issue #94).
#   85 rx-no-dts holds on HDMI ARC only: the ARC receiver's list no longer makes
#      DTS decode on optical (issue #94).
#   86 opt-in Full Dolby Vision (FEL): libgstdovifel.so is registered from fel25/ while
#      dv-fel is on; /run/dts25/fel marks it live.
#   87 hdmi-dts: basic DTS from HDMI devices for a receiver on optical or normal ARC.
#      earc_route also loads for it, and eim restarts when it has a replaced hook mapped.
#   88 verified sets for the C3 on 33.31.68 (issue #68) and 43.21.71 (issue #109).
#   89 Profile 7 parser on the C6 and G6 (librpu_m.so of 43.21.79 and 43.21.63).
#   90 verified set for the B4 OLED55B46LA on firmware 43.22.79 (issue #114).
#   91 the files are in W25_HOME, the app's own folder or /var/lib/webosbrew; nothing of
#      ours outside it outlives a restart without it (registry, edidType, env files).
#   92 verified set for the C6 OLED77C6HUP on firmware 43.21.98 (issue #124).
#   93 vc1parse is asked for only where LG's codec parser library has it (issue #124).
#   94 the sound-output watcher also runs for Dolby Atmos in TrueHD (truehd-atmos).
#   95 stopping the sound-output watcher takes one look at the process list, not hundreds.
#   96 verified set for the G3 on 43.21.71 (issue #140).
#   97 with FEL on, the MP4 reader joins the two video tracks of a profile 7 file.
#   98 verified set for the A2 OLED55A29LA on firmware 33.31.75 (issue #144).
#   99 the guard sees a removed app within 10 s instead of 30, and waits while an
#      install runs.
#   104 the log says that a receiver without DTS-HD gets plain DTS on webOS 25 (dtsdec decides).
#   108 apps that ask the web engine, such as Plex, see DTS from the TV's start again.
#   109 HDMI inputs keep an eARC receiver's sound list when eim restarts, and a short eARC
#      drop no longer reconnects the HDMI devices.
#   115 verified sets for the G4 on 43.21.73 (issue #160) and 43.21.96 (issue #157).
#   116 hdmi-dts also with the TV speakers and a soundbar together (WOW Orchestra), and
#      rx-no-dts holds there too (issue #134).
#   120 verified set for the C5 on firmware 33.30.80 (issue #174).
#   121 verified set for the C3 on firmware 43.21.96 (issue #177).
#   122 verified set for the G2 on firmware 43.22.27 (issue #182).
#   124 verified set for the C6 on firmware 43.11.71 (issue #187).
#   125 verified set for the C2 on firmware 43.21.74 (issue #188).
#   126 verified set for the G6 on firmware 43.22.54 (issue #191).
#   129 opt-in 10-bit H.264 films: libgsthi10dec.so is registered from hi10dec/ while
#      dts25/hi10 is on; /run/dts25/hi10 marks it live.
#   133 profile 7 also where LG's RPU library is another build or missing: our own conversion
#      (/run/dts25/p7-own-rpu), by itself with LG's video decoder, behind dts25/p7-own on Realtek.
#      With that one on, dv-fel works on Realtek too.
W25_GATE_VERSION=133
FP=$W25_HOME/dts25/stock.fp
# Where the installed copy of THIS script lives, and the boot hook that symlinks
# to it. Named here, in the shared block, so the read-only probe can fingerprint
# the script and see whether the hook is linked without duplicating either path.
INIT_SELF=$W25_HOME/dts25/init_dts25.sh
HOOK=/var/lib/webosbrew/init.d/restore_dts25
REG=/mnt/flash/data/gst_1_0_registry.arm.bin
# Ours, bind-mounted over $REG.
REG_LIVE=/run/dts25/registry.bin
REG_NEW=/run/dts25/registry.new
CFG=/etc/umediaserver/device_codec_capability_config.json
GC=/etc/gst/gstcool.conf
LGLIBAV=/usr/lib/gstreamer-1.0/libgstlibav.so
LGISO=/usr/lib/gstreamer-1.0/libgstisomp4.so
LGTSD=/usr/lib/gstreamer-1.0/libgstmpegtsdemux.so
LGMKV=/usr/lib/gstreamer-1.0/libgstmatroska.so
LGPSD=/usr/lib/gstreamer-1.0/libgstmpegpsdemux.so
LGPARSE=/usr/lib/gstreamer-1.0/libgstvideoparsersbad.so
# Our demuxers signal Dolby Vision profile 7 only while this file exists.
P7_DV=/run/dts25/p7-dv
# CORE payload -- without any of these there is no DTS, no TrueHD, and no
# switching bin, so a missing one means "do not bind anything".
MYDTS=$W25_HOME/dts25/libgstdtsdec.so
MYLIBAV=$W25_HOME/truehd/libgstlibav.so
# adecswitch (track A): a GstBin (compiled rank 320) fronting Dolby/TrueHD/DTS
# caps so decodebin3 keeps one bin across a same-family stream switch instead of
# tearing the HW decoder down mid-switch, while still handing Dolby off to
# decproxy (rank 300) for the actual decode. Staged alongside dtsdec -- the
# plugin path at APPLY 3 below already includes $W25_HOME/dts25.
MYSWITCH=$W25_HOME/dts25/libgstadecswitch.so
# OPTIONAL payload: the patched container demuxers and HEVC parser. DTS still
# works in MKV without these overrides.
MYISO=$W25_HOME/demux25/libgstisomp4.so
MYTSD=$W25_HOME/demux25/libgstmpegtsdemux.so
MYMKV=$W25_HOME/demux25/libgstmatroska.so
MYPSD=$W25_HOME/demux25/libgstmpegpsdemux.so
MYPARSE=$W25_HOME/demux25/libgstvideoparsersbad.so
# OPT-IN: Full Dolby Vision (FEL), a plugin of its own that does nothing unless registered.
# Its folder is outside dts25/ on purpose: the registry scan descends into subfolders.
MYFEL=$W25_HOME/demux25/libgstdovifel.so
FEL_DIR=$W25_HOME/fel25
FEL_FLAG=$W25_HOME/dts25/dv-fel
FEL_LIVE=/run/dts25/fel
LXVDEC=/usr/lib/gstreamer-1.0/libgstlxvideodec.so
# The switch records "on" or "off"; this is what a TV without a record gets.
FEL_DEFAULT=off
# Profile 7 without LG's RPU library (src/dovi-rpu-own.h). The plugins read P7_OWN, and the
# app reads P7_STATE: one of these words, then why profile 7 isn't in use.
#   lg    a build of that library we know, so the plugins use it
#   own   another build, and LG's video decoder: what the plugins make is the same, byte for byte
#   base  Realtek's video decoder: one layer, or both with FEL on. Hardly tested, so it needs the switch
#   none  another video decoder
P7_OWN=/run/dts25/p7-own-rpu
P7_STATE=/run/dts25/p7-state
P7_FLAG=$W25_HOME/dts25/p7-own
LGOMX=/usr/lib/gstreamer-1.0/libgstomx.so
w25_p7_wanted() {
  p7_flag=$(cat "$P7_FLAG" 2>/dev/null)
  [ "${p7_flag:-$([ "$1" = own ] && echo on)}" = on ]
}
w25_fel_wanted() {
  [ "$(cat "$FEL_FLAG" 2>/dev/null || echo "$FEL_DEFAULT")" != off ]
}
w25_fel_drop() {
  rm -f "${FEL_DIR:?}/libgstdovifel.so" "${FEL_DIR:?}/libgstdovifel.so.new" "$FEL_LIVE"
  rmdir "${FEL_DIR:?}" 2>/dev/null
  return 0
}
# OPT-IN: 10-bit H.264 films, decoded on the processor. A folder of its own, as above.
MYHI10=$W25_HOME/demux25/libgsthi10dec.so
HI10_DIR=$W25_HOME/hi10dec
HI10_FLAG=$W25_HOME/dts25/hi10
HI10_LIVE=/run/dts25/hi10
w25_hi10_wanted() { [ "$(cat "$HI10_FLAG" 2>/dev/null)" = on ]; }
# The plugin registers its decoder only where LG's video sink is the one it was written for.
# This loads that one file ($1) and no other plugin.
w25_hi10_fits() {
  GST_PLUGIN_SYSTEM_PATH_1_0='' GST_PLUGIN_PATH_1_0='' GST_REGISTRY_1_0=/run/dts25/hi10.reg GST_REGISTRY_FORK=no \
    timeout 5 /usr/bin/gst-inspect-1.0 --no-colors "$1" 2>/dev/null | grep -q '^ *hi10dec: '
  HI10_FITS=$?
  rm -f /run/dts25/hi10.reg
  return $HI10_FITS
}
w25_hi10_drop() {
  rm -f "${HI10_DIR:?}/libgsthi10dec.so" "${HI10_DIR:?}/libgsthi10dec.so.new" "$HI10_LIVE"
  rmdir "${HI10_DIR:?}" 2>/dev/null
  return 0
}
MYCFG=$W25_HOME/truehd/codec_capability.json
MYGC=$W25_HOME/truehd/gstcool.conf
MYLIBS=$W25_HOME/truehd/libs:$W25_HOME/dts25/libs
# APP-DTS opt-in: makes apps that gate on the TV's declared capability (Stremio
# and Kodi both read tv.model.edidType) stop hiding DTS tracks. Off unless the
# marker exists -- see "App DTS opt-in" below.
APPDTS_FLAG=$W25_HOME/dts25/appdts.enabled
# Outcome of every apply attempt. Kept out of /tmp: the boot log there is gone
# by the next boot, which left no record of the boots where this did not apply.
# appdts.last is one line, "<epoch> <on|off|skipped|failed> <message>", for the app.
APPDTS_LAST=$W25_HOME/dts25/appdts.last
APPDTS_HIST=$W25_HOME/dts25/appdts.log
# NOTE the /tmp path, not /var/run: /var/run is a symlink to /tmp/var/run, so a
# bind made here is recorded in /proc/mounts under the RESOLVED path. Writing
# /var/run/... would make every "is it already mounted" guard miss -- stacking a
# fresh mount on every run and never unmounting on Disable.
LLS=/tmp/var/run/tvconfig/lls/factorydb.json
MYLLS=$W25_HOME/dts25/factorydb.override.json
# configd keeps values set through setConfigs here and applies them again at boot.
CFG_USER=/var/preferences/configd_factory_db.json
w25_log() { [ -n "${W25_LOG:-}" ] || return 0; echo "[dts25-gate $(date '+%Y-%m-%d %H:%M:%S')] $*" >> "${W25_LOG:-}" 2>&1; }
# Unmount ONE bind target, falling back to a LAZY detach when it is busy.
# Measured on a real C5: umount of /usr/lib/gstreamer-1.0/libgstlibav.so fails
# with "target is busy" because WebAppMgr has the .so mapped, while `umount -l`
# succeeds. Without this fallback Disable only logs a WARN and silently leaves
# the override applied.
w25_umount() {
  [ "$(w25_bound "$1")" = 1 ] || { w25_log "no bind over $1"; return 0; }
  if umount "$1" 2>/dev/null; then w25_log "unmounted bind over $1"; return 0; fi
  if umount -l "$1" 2>/dev/null; then w25_log "lazy-detached busy bind over $1 (a live mapping held it)"; return 0; fi
  w25_log "WARN could not unmount $1, even lazily"
  return 1
}
# Drop every override WE applied -- rootfs paths only. The same binds propagate
# into each app jail (27 jail-side copies per library on a real C5); those are
# left alone deliberately, because detaching a jail's own view would break that
# jail.
#
# A target that survives even a lazy detach is REPORTED, not swallowed: it means
# the revert did not actually happen, and silently claiming success is precisely
# the class of failure this whole change exists to remove. Returns 1 and prints
# WARN_UNMOUNT=<targets> so every caller -- boot script and app alike -- carries
# the warning up.
w25_drop_binds() {
  UNMOUNT_FAILED=
  for t in "$CFG" "$GC" "$LGLIBAV" "$LGISO" "$LGTSD" "$LGMKV" "$LGPSD" "$LGPARSE" "$REG" "$LLS"; do
    w25_umount "$t" || UNMOUNT_FAILED="${UNMOUNT_FAILED:+$UNMOUNT_FAILED }$t"
  done
  rm -f "$REG_LIVE" "$REG_NEW"
  [ -z "$UNMOUNT_FAILED" ] && return 0
  w25_log "WARN revert incomplete -- still mounted: $UNMOUNT_FAILED"
  echo "WARN_UNMOUNT=$UNMOUNT_FAILED"
  return 1
}
# THE refusal action. Standing down is not "skip the binds" -- it is "leave this
# TV stock". Releases up to 2.113 copied our registry over LG's on disk, so once the
# binds are off, one that names our plugins is replaced. w25_stock_registry scans LG's
# plugin directories ONLY, so that happens once, and it works without our libraries.
w25_luna() { script -q -e -c "luna-send -n 1 $1 '$2'" /dev/null 2>/dev/null; }
# --- Basic DTS from HDMI devices (the app's switch) for a receiver on optical or ARC.
# earc_route carries it, and libedidaudio.so adds it to what the HDMI inputs list while
# $HDMI_DTS_LIST exists. On ARC the TV's speakers may play along (WOW Orchestra): a G5
# played an Onn's DTS-HD clean on an LG soundbar and its speakers (#134). The module can't
# tell optical alone from optical with the TV's speakers on, where raw DTS could come out
# as noise, so its "optical" parameter is 1 only for external_optical.
HDMI_DTS_FLAG=$W25_HOME/dts25/hdmi-dts
HDMI_DTS_LIST=/run/dts25/hdmi-dts-core
EARC_OPTICAL=/sys/module/earc_route/parameters/optical
# Announcing a new list is a hotplug pulse. A Google TV Streamer misses it while it sleeps,
# and stays at 720p if it comes while it wakes. So an input with a device waits as
# $HDMI_DTS_PENDING/<HDMI number> ("<port folder> <picture>") until its picture was the same
# twice, 5 s apart.
HDMI_DTS_PENDING=/run/dts25/hdmi-dts-pending
# What the last 5 s look wanted on the list (1/0).
HDMI_DTS_HELD=/run/dts25/hdmi-dts-held
HDMI_PORTS=/proc/lg/hdmi20
# Prints off (nothing connected), asleep (no picture) or the picture's clock and start time.
# The clock is measured and wobbles (594000, 594040), so it is rounded to 10 MHz.
w25_hdmi_picture() {
  hdmi_st=$(grep -E '\[7\]|is5Vconnected|Stable Time Updated' "$1/status" 2>/dev/null)
  case $hdmi_st in *'is5Vconnected[1]'*) ;; *) echo off; return 0 ;; esac
  hdmi_clk=$(echo "$hdmi_st" | sed -n 's/.*\[7\].*Pixel Clk\[\([0-9]*\)\].*/\1/p')
  case $hdmi_clk in
    '') echo off ;;
    *[1-9]*) echo "$(((${hdmi_clk#"${hdmi_clk%%[1-9]*}"} + 5000) / 10000)) $(echo "$hdmi_st" | sed -n 's/.*Stable Time Updated\[\([0-9]*\)\].*/\1/p')" ;;
    *) echo asleep ;;
  esac
}
# LG numbers the ports differently (port0 is HDMI 4 on a C5), so the number comes from the
# address in the port's own list.
w25_hdmi_number() {
  tr -s ' \t\r,' '\n' < "$1/edid_file_rw" 2>/dev/null | sed -n 's/^0x\([0-9a-fA-F][0-9a-fA-F]\)$/\1/p' |
    tr -d '\n' | tr A-F a-f | sed -n 's/.*[67][0-9a-f]030c00\([1-4]\)0.*/\1/p'
}
# eim builds the input's list again, and announces it only if it changed.
w25_hdmi_refresh() {
  rm -f "$HDMI_DTS_PENDING/$1"
  w25_luna luna://com.webos.service.eim/updateEdid "{\"id\":\"HDMI_$1\",\"values\":\"{\\\"hpd_reset\\\":true}\"}" >/dev/null </dev/null
}
w25_hdmi_pending() {
  for hdmi_f in "$HDMI_DTS_PENDING"/[1-4]; do
    [ -f "$hdmi_f" ] || continue
    read -r hdmi_p hdmi_was < "$hdmi_f"
    hdmi_now=$(w25_hdmi_picture "$HDMI_PORTS/$hdmi_p")
    if [ "$hdmi_now" = off ] || { [ "$hdmi_now" != asleep ] && [ "$hdmi_now" = "$hdmi_was" ]; }; then
      w25_hdmi_refresh "${hdmi_f##*/}"
    else
      echo "$hdmi_p $hdmi_now" > "$hdmi_f"
    fi
  done
}
# $1: list DTS (1/0). $2: let it through to optical (1/0), which goes first both ways.
# $3: "now" when no watcher is left to announce it later, also for what the last one left.
w25_hdmi_dts_set() {
  [ ! -e "$EARC_OPTICAL" ] || [ "$(cat "$EARC_OPTICAL" 2>/dev/null)" = "$2" ] || echo "$2" > "$EARC_OPTICAL"
  hdmi_todo=
  [ "${3:-}" != now ] || rm -f "$HDMI_DTS_HELD"
  if [ "$1" = 1 ] && [ ! -e "$HDMI_DTS_LIST" ]; then
    : > "$HDMI_DTS_LIST" || return 1
    hdmi_todo=1
  elif [ "$1" != 1 ] && [ -e "$HDMI_DTS_LIST" ]; then
    rm -f "$HDMI_DTS_LIST"
    hdmi_todo=1
  elif [ "${3:-}" = now ]; then
    for hdmi_f in "$HDMI_DTS_PENDING"/[1-4]; do [ ! -f "$hdmi_f" ] || hdmi_todo=1; done
  fi
  [ -n "$hdmi_todo" ] || return 0
  rm -f "$HDMI_DTS_PENDING"/[1-4]
  if [ "${3:-}" != now ] && mkdir -p "$HDMI_DTS_PENDING"; then
    for hdmi_p in "$HDMI_PORTS"/port[0-9]; do
      [ "$(w25_hdmi_picture "$hdmi_p")" != off ] || continue
      hdmi_n=$(w25_hdmi_number "$hdmi_p")
      [ -z "$hdmi_n" ] || echo "${hdmi_p##*/}" > "$HDMI_DTS_PENDING/$hdmi_n"
    done
  fi
  for hdmi_n in 1 2 3 4; do [ -f "$HDMI_DTS_PENDING/$hdmi_n" ] || w25_hdmi_refresh "$hdmi_n"; done
  w25_log "HDMI devices are offered basic DTS: $([ "$1" = 1 ] && echo yes || echo no)"
}
# The watcher calls this when the sound output changes and, with "look", every 5 s, so it also
# follows the module and the receiver's list. No PT_OUT (no watcher, no subscription) means off.
# The list changes only once two looks in a row want it. An HDMI hotplug can make eARC drop to
# the TV's speakers for 1.5 s, and each change is a new hotplug: on a G5 a PC lost its picture
# about once a minute. What may go to optical follows at once.
w25_hdmi_dts_sync() {
  hdmi_list=0
  hdmi_optical=0
  hdmi_have=0
  [ ! -e "$HDMI_DTS_LIST" ] || hdmi_have=1
  if [ -f "$HDMI_DTS_FLAG" ] && [ -e "$EARC_OPTICAL" ]; then
    case $(cut -d' ' -f2- "$PT_OUT" 2>/dev/null) in
      'external_optical passThrough') hdmi_list=1; hdmi_optical=1 ;;
      'external_arc passThrough'|'tv_speaker_external_arc passThrough') [ -f "$RX_NODTS" ] || hdmi_list=1 ;;
    esac
    hdmi_held=$(cat "$HDMI_DTS_HELD" 2>/dev/null)
    if [ "$hdmi_list" = "$hdmi_have" ] || [ -z "$hdmi_held" ] || [ "${1:-}" = look ]; then
      echo "$hdmi_list" > "$HDMI_DTS_HELD"
    fi
    if [ -n "$hdmi_held" ] && { [ "${1:-}" != look ] || [ "$hdmi_held" != "$hdmi_list" ]; }; then
      hdmi_list=$hdmi_have
    fi
  else
    rm -f "$HDMI_DTS_HELD"
  fi
  w25_hdmi_dts_set "$hdmi_list" "$hdmi_optical"
}
w25_pt_stop() {
  PT_RUN=/run/dts25
  PT_OUT=$PT_RUN/sound-output
  PT_PID=$PT_RUN/watcher.pid
  # Withdraw permission first; a live HD stream then falls back by itself.
  mkdir -p "$PT_RUN" || return 1
  : > "$PT_RUN/stopping" || return 1
  rm -f "$PT_OUT" || return 1
  P=$(cat "$PT_PID" 2>/dev/null)
  if [ -n "$P" ] && [ -d "/proc/$P" ]; then
    # Children and their children: the receiver follower's luna-send is one level down.
    # One sed for the whole list of "pid parent": a cut per process took 4 to 9 s on a C5.
    procs=$(sed -n 's/^\([0-9]*\) (.*) [A-Za-z] \([0-9]*\) .*/\1 \2/p' /proc/[0-9]*/stat 2>/dev/null)
    for child in $(echo "$procs" | sed -n "s/ $P\$//p"); do
      for grand in $(echo "$procs" | sed -n "s/ $child\$//p"); do
        kill "$grand" 2>/dev/null
      done
      kill "$child" 2>/dev/null
    done
    kill "$P" 2>/dev/null
    attempts=0
    while [ "$(cat "$PT_PID" 2>/dev/null)" = "$P" ] && [ -r "/proc/$P/stat" ] && [ "$(cut -d' ' -f3 "/proc/$P/stat")" != Z ] && [ "$attempts" -lt 10 ]; do
      sleep 1
      attempts=$((attempts + 1))
    done
    if [ "$(cat "$PT_PID" 2>/dev/null)" = "$P" ] && [ -r "/proc/$P/stat" ] && [ "$(cut -d' ' -f3 "/proc/$P/stat")" != Z ]; then
      echo 'ERROR=The passthrough watcher did not stop; settings were kept.'
      return 1
    fi
  fi
  rm -f "$PT_OUT" "$PT_PID" "$PT_RUN/native-es" "$PT_RUN/sink-ok"
  w25_hdmi_dts_set 0 0 now
}
# Recovery paths must not stall on a watcher that will not stop.
w25_pt_stop_soft() {
  PT_STOP_OUT=$(w25_pt_stop) && return 0
  PT_STOP_OUT=$(printf '%s\n' "$PT_STOP_OUT" | sed -n 's/^ERROR=//p' | head -n1)
  w25_log "WARN passthrough stop failed; continuing: $PT_STOP_OUT"
  echo "WARN_PT_STOP=${PT_STOP_OUT:-passthrough did not stop cleanly}"
}
# webos25/kmod's earc_route, managed by systemd while
# DTS-HD passthrough is on: dtsdec's HD route needs its app_route lease. Here
# because stand-down, self-heal, Disable and the app's probe stop it or report on it.
PT_FLAG=$W25_HOME/dts25/passthrough
# 5.1 PCM: adecswitch reads the watcher's file too, with or without passthrough.
MC_FLAG=$W25_HOME/dts25/multich
# Dolby Atmos in TrueHD: adecswitch does it only on the outputs that gst_adecswitch_lg_output lists.
AT_FLAG=$W25_HOME/dts25/truehd-atmos
w25_pt_wanted() { [ -f "$PT_FLAG" ] || [ -f "$MC_FLAG" ] || [ -f "$AT_FLAG" ]; }
HD_FLAG=$W25_HOME/dts25/passthrough-hd
# The app's Try anyway for DTS-HD on an LG sink build that is not on the tested list.
# It lifts only that list, in w25_pt_start. The kernel module keeps its own checks.
PT_SINK_TRY=$W25_HOME/dts25/try-untested-sink
KMOD_DIR=$W25_HOME/dts25/hdmi
KMOD_OUT=/run/dts25/hdmi-watch.out
KMOD_MODULE=/sys/module/earc_route
KMOD_UNIT=dts25-earc.service
# Why the module cannot run on this TV, or nothing. The loader's own check
# decides whether a build fits this kernel; the release list only marks the
# kernels the module has been run on.
w25_kmod_refusal() {
  if [ ! -f "$KMOD_DIR/earc-route-load.sh" ]; then echo payload; return 0; fi
  [ "$(cat /sys/module/module/parameters/sig_enforce 2>/dev/null)" != Y ] || { echo signed; return 0; }
  sh "$KMOD_DIR/earc-route-load.sh" --check >/dev/null 2>&1 || { echo kernel; return 0; }
  case $(uname -r) in
    5.4.268-329.ptl4tv.5|6.12.44-352) ;;
    *) [ -f "$KMOD_DIR/try-unverified" ] || { echo unverified; return 0; } ;;
  esac
  if [ -f "$KMOD_DIR/loading" ]; then echo crashed
  elif [ -f /var/lib/lg-dts-core/enabled ]; then echo lg-dts-core
  elif [ -f /var/lib/lg-dts-native/enabled ]; then echo glasshouse
  fi
  return 0
}
w25_module_wanted() { [ -f "$PT_FLAG" ] && { [ -f "$HD_FLAG" ] || [ -f "$HDMI_DTS_FLAG" ]; }; }
w25_alive() { [ -n "$1" ] && [ -r "/proc/$1/stat" ] && [ "$(cut -d' ' -f3 "/proc/$1/stat" 2>/dev/null)" != Z ]; }
# 2.78's HDMI opt-in supervisor survives an upgrade until reboot; on TERM it
# reverts its mixer writes and unloads earc_route.
# ponytail: drop once no 2.78 installs remain
LEGACY_HDMI_PID=/run/dts25/hdmi.pid
LEGACY_HDMI_FLAG=$W25_HOME/dts25/hdmi-passthrough
w25_legacy_hdmi_stop() {
  P=$(cat "$LEGACY_HDMI_PID" 2>/dev/null)
  if w25_alive "$P"; then
    kill "$P" 2>/dev/null
    i=0
    while w25_alive "$P" && [ "$i" -lt 40 ]; do sleep 1; i=$((i + 1)); done
    if w25_alive "$P"; then
      echo 'ERROR=The old HDMI passthrough did not stop; it is still on.'
      return 1
    fi
    [ "$(cat /run/dts25/hdmi-watch.exit 2>/dev/null)" != 20 ] ||
      echo 'WARN_KMOD=The old HDMI passthrough could not undo all of its changes. Restart the TV.'
  fi
  rm -f "$LEGACY_HDMI_PID" "$LEGACY_HDMI_FLAG" /run/dts25/hdmi-watch.exit
}
w25_kmod_stop() {
  w25_legacy_hdmi_stop || return 1
  systemctl stop "$KMOD_UNIT" 2>/dev/null
  # A module loaded by hand or by a pre-56 holder has no unit.
  [ ! -d "$KMOD_MODULE" ] || rmmod earc_route 2>>"$KMOD_OUT"
  [ ! -d "$KMOD_MODULE" ] && return 0
  echo 'ERROR=The DTS-HD kernel module did not stop; it is still loaded.'
  return 1
}
w25_kmod_stop_soft() {
  KMOD_STOP_MSG=$(w25_kmod_stop | sed -n 's/^ERROR=//p; s/^WARN_KMOD=//p' | head -n1)
  [ -n "$KMOD_STOP_MSG" ] || return 0
  w25_log "WARN DTS-HD module stop: $KMOD_STOP_MSG"
  echo "WARN_KMOD=$KMOD_STOP_MSG"
}
# The app's folder can go while the TV runs. This is the loop that then puts the TV back
# to stock at once (w25_guard).
GUARD_PID=/run/dts25/guard.pid
w25_guard_stop() {
  P=$(cat "$GUARD_PID" 2>/dev/null)
  if w25_alive "$P" && grep -q dts25 "/proc/$P/cmdline" 2>/dev/null; then kill "$P" 2>/dev/null; fi
  rm -f "$GUARD_PID"
}
w25_stand_down() {
  w25_pt_stop_soft
  w25_kmod_stop_soft
  w25_guard_stop
  w25_drop_binds
  if w25_reg_is_ours; then
    w25_log "the registry on disk is ours; putting LG's back"
    # A registry we could not replace still names the opt-in plugins, so their files stay.
    w25_stock_registry || return 0
  fi
  w25_fel_drop
  w25_hi10_drop
  return 0
}
w25_md5() { [ -f "$1" ] || return 0; md5sum "$1" 2>/dev/null | cut -d" " -f1; }
# LG keeps an idle player ready, and it has already read the registry of the moment it
# started. So after ours goes up, at boot too, idle players are retired.
w25_refresh_media_workers() (
  w25_pool_proc=${1:-/proc}
  for w25_pool_pid in $(pidof starfish-media-pipeline 2>/dev/null); do
    case "$w25_pool_pid" in *[!0-9]*|'') continue;; esac
    w25_pool_dir=$w25_pool_proc/$w25_pool_pid
    w25_pool_start=$(awk '{ sub(/^.*\) /, ""); print $20 }' "$w25_pool_dir/stat" 2>/dev/null)
    [ -n "$w25_pool_start" ] || continue
    w25_pool_cmd=$(tr '\000' ' ' 2>/dev/null < "$w25_pool_dir/cmdline")
    case "$w25_pool_cmd" in '/usr/sbin/starfish-media-pipeline pipeline_process '*) ;; *) continue;; esac
    # LG's list names the player ("pid") of every video. This one is idle when two lists
    # in a row, to reduce the chance of racing a new load, don't name it: TV inputs and
    # leftover entries of closed apps stay listed without one. An unknown reply, or a
    # video without a player, leaves the pool alone.
    for w25_pool_check in 1 2; do
      w25_pool_active=$(timeout 3 luna-send -n 1 luna://com.webos.media/getActivePipelines '{}' 2>/dev/null) || exit 0
      w25_pool_active=$(printf '%s' "$w25_pool_active" | tr -d '[:space:]')
      case "$w25_pool_active" in
        '[]') continue;;
        *"\"pid\":$w25_pool_pid"[,}]*) continue 2;;
        '[{'*'"type":"'*'}]') ;;
        *) exit 0;;
      esac
      [ "$(printf '%s' "$w25_pool_active" | grep -o '"mediaState":' | wc -l)" -le "$(printf '%s' "$w25_pool_active" | grep -o '"pid":' | wc -l)" ] || exit 0
    done
    [ "$(awk '{ sub(/^.*\) /, ""); print $20 }' "$w25_pool_dir/stat" 2>/dev/null)" = "$w25_pool_start" ] || continue
    if kill -TERM "$w25_pool_pid" 2>/dev/null; then
      w25_log "media pool: retired idle worker $w25_pool_pid"
    fi
  done
)
# /mnt/flash is a link, and /proc/mounts lists the registry's bind under its real path.
w25_bound() { if grep -q " $(realpath "$1" 2>/dev/null || echo "$1") " /proc/mounts 2>/dev/null; then echo 1; else echo 0; fi; }
w25_fp_get() { [ -f "$FP" ] || return 0; sed -n "s/^$1=//p" "$FP" 2>/dev/null | head -n1; }
w25_gst_mm() { /usr/bin/gst-inspect-1.0 --version 2>/dev/null | sed -n 's/^GStreamer \([0-9]*\.[0-9]*\).*/\1/p' | head -n1; }
w25_product_id() { command -v nyx-cmd >/dev/null 2>&1 || { echo unknown; return 0; }; v=$(nyx-cmd DeviceInfo query product_id 2>/dev/null | head -n1); [ -n "$v" ] || v=unknown; echo "$v"; }
w25_webos_release() { command -v nyx-cmd >/dev/null 2>&1 || { echo unknown; return 0; }; v=$(nyx-cmd OSInfo query webos_release 2>/dev/null | head -n1); [ -n "$v" ] || v=unknown; echo "$v"; }
# Measure the STOCK fingerprints of everything we shadow, plus the live GStreamer
# version. While we are ENABLED a bind of ours shadows the target, so its live
# hash is OURS and the stock hash is unmeasurable -- fall back to what stock.fp
# recorded when it still was pristine. S_* = measured live (empty when bound),
# M_* = effective stock fingerprint, B_* = 1 when our bind is present.
#
# The two /etc files matter as much as the plugins. $MYCFG and $MYGC are
# SNAPSHOTS, awk-derived at install time from the TV's own live
# device_codec_capability_config.json and gstcool.conf, and we bind them over the
# originals indefinitely. Those originals only ever change via an OTA -- exactly
# the event this gate exists to catch -- so an update that rewrites either one
# while leaving the three plugins alone must not read as "verified": the hook
# would silently revert LG's own config change, system-wide, forever.
#
# libgstmatroska.so (shadowed since gate 27, for Dolby Vision profile 7) is
# fingerprinted too, but it is NOT a verified-sets table key: the table predates
# it and its rows carry no matroska hash. Its drift check therefore goes through
# w25_fp_differs like the /etc keys, so a stock.fp written before gate 27 is not
# drift; protection engages from the first unbound measurement that records it.
w25_measure() {
  B_LIBAV=$(w25_bound "$LGLIBAV")
  B_ISOMP4=$(w25_bound "$LGISO")
  B_MPEGTS=$(w25_bound "$LGTSD")
  B_MKV=$(w25_bound "$LGMKV")
  B_CFG=$(w25_bound "$CFG")
  B_GC=$(w25_bound "$GC")
  S_LIBAV=
  S_ISOMP4=
  S_MPEGTS=
  S_MKV=
  S_CFG=
  S_GC=
  [ "$B_LIBAV" = 0 ] && S_LIBAV=$(w25_md5 "$LGLIBAV")
  [ "$B_ISOMP4" = 0 ] && S_ISOMP4=$(w25_md5 "$LGISO")
  [ "$B_MPEGTS" = 0 ] && S_MPEGTS=$(w25_md5 "$LGTSD")
  [ "$B_MKV" = 0 ] && S_MKV=$(w25_md5 "$LGMKV")
  [ "$B_CFG" = 0 ] && S_CFG=$(w25_md5 "$CFG")
  [ "$B_GC" = 0 ] && S_GC=$(w25_md5 "$GC")
  M_LIBAV=$S_LIBAV
  M_ISOMP4=$S_ISOMP4
  M_MPEGTS=$S_MPEGTS
  M_MKV=$S_MKV
  M_CFG=$S_CFG
  M_GC=$S_GC
  [ -n "$M_LIBAV" ] || M_LIBAV=$(w25_fp_get libgstlibav)
  [ -n "$M_ISOMP4" ] || M_ISOMP4=$(w25_fp_get libgstisomp4)
  [ -n "$M_MPEGTS" ] || M_MPEGTS=$(w25_fp_get libgstmpegtsdemux)
  [ -n "$M_MKV" ] || M_MKV=$(w25_fp_get libgstmatroska)
  [ -n "$M_CFG" ] || M_CFG=$(w25_fp_get device_codec_capability_config)
  [ -n "$M_GC" ] || M_GC=$(w25_fp_get gstcool)
  GST_MM_NOW=$(w25_gst_mm)
  [ -n "$GST_MM_NOW" ] || GST_MM_NOW=unknown
  return 0
}
# Recorded-vs-measured comparison that treats "we have no recorded value" as
# absence of evidence rather than as drift. Needed for the two /etc keys, which a
# stock.fp written by an earlier build simply does not contain -- comparing an
# empty recording against a real hash would report drift on every upgrade.
w25_fp_differs() { [ -n "$1" ] && [ -n "$2" ] && [ "$1" != "$2" ]; }
# Guard layer 0: our bind-over libs are armel GStreamer-1.24 builds. Binding
# them over a different-ABI LG lib after an OTA would break ALL mp4/ts/mkv
# playback, and no opt-in may override that.
w25_gst_ok() { [ "$GST_MM_NOW" = "$EXPECT_GST" ]; }
# Gate layer 1 -- identity. Sets VERDICT REASON LABEL CANFORCE from the measured
# stock fingerprints:
#   verified   the md5s are in the verified-sets table below
#   forced     no table match, but the user opted in and nothing changed since
#   drift      stock.fp recorded DIFFERENT md5s -> firmware update, stand down
#              UNCONDITIONALLY (FORCE cannot override it, and neither can the
#              ABI-change drift w25_gate reports)
#   unverified no match and no opt-in -> bind nothing
# The md5 of the stock libs is the key, not the model name: identical hashes
# mean these are literally the libraries the payload was verified against.
w25_verdict() {
  VERDICT=unverified
  REASON=
  LABEL=
  CANFORCE=0
  if [ -z "$M_LIBAV" ] || [ -z "$M_ISOMP4" ] || [ -z "$M_MPEGTS" ]; then
    REASON="the stock GStreamer plugin fingerprints could not be read on this TV"
    return 0
  fi
  # DRIFT IS CHECKED BEFORE THE TABLE, and that ordering is load-bearing. The
  # table can only key on gst_mm + the three plugin md5s, so it cannot express the
  # state of the two /etc files -- which means a table match would return
  # `verified` and mask an OTA that rewrote only gstcool.conf or the codec
  # capability JSON. "Has this TV changed since we recorded it" therefore outranks
  # "does this TV look like a known-good one".
  FP_AV=$(w25_fp_get libgstlibav)
  FP_ISO=$(w25_fp_get libgstisomp4)
  FP_TSD=$(w25_fp_get libgstmpegtsdemux)
  FP_MKV=$(w25_fp_get libgstmatroska)
  FP_CFG=$(w25_fp_get device_codec_capability_config)
  FP_GC=$(w25_fp_get gstcool)
  # The three plugin hashes compare strictly (they have always been recorded).
  # The two /etc hashes and libgstmatroska go through w25_fp_differs so an older
  # stock.fp that never recorded them does not read as drift.
  DRIFT_WHAT=
  DRIFT_PLUGINS=0
  DRIFT_CONFIG=0
  [ "$FP_AV" != "$M_LIBAV" ] && { DRIFT_WHAT="${DRIFT_WHAT:+$DRIFT_WHAT }libgstlibav.so"; DRIFT_PLUGINS=1; }
  [ "$FP_ISO" != "$M_ISOMP4" ] && { DRIFT_WHAT="${DRIFT_WHAT:+$DRIFT_WHAT }libgstisomp4.so"; DRIFT_PLUGINS=1; }
  [ "$FP_TSD" != "$M_MPEGTS" ] && { DRIFT_WHAT="${DRIFT_WHAT:+$DRIFT_WHAT }libgstmpegtsdemux.so"; DRIFT_PLUGINS=1; }
  w25_fp_differs "$FP_MKV" "$M_MKV" && { DRIFT_WHAT="${DRIFT_WHAT:+$DRIFT_WHAT }libgstmatroska.so"; DRIFT_PLUGINS=1; }
  w25_fp_differs "$FP_CFG" "$M_CFG" && { DRIFT_WHAT="${DRIFT_WHAT:+$DRIFT_WHAT }device_codec_capability_config.json"; DRIFT_CONFIG=1; }
  w25_fp_differs "$FP_GC" "$M_GC" && { DRIFT_WHAT="${DRIFT_WHAT:+$DRIFT_WHAT }gstcool.conf"; DRIFT_CONFIG=1; }
  if [ -n "$FP_AV$FP_ISO$FP_TSD" ] && [ -n "$DRIFT_WHAT" ]; then
    # UNCONDITIONAL refusal -- FORCE is deliberately not consulted here, and
    # CANFORCE=0 so nothing advertises an escape hatch that does not exist.
    # A drift-specific override would be redundant: uninstall removes stock.fp,
    # so uninstall-then-enable puts this TV back into the "unverified" flow, which
    # already has an explicit, consented opt-in. Refusing outright keeps the state
    # machine smaller and the rule absolute: a firmware change that touches the
    # plugins we shadow stands us down, full stop.
    VERDICT=drift
    CANFORCE=0
    # The remedy depends on WHAT drifted. A plugin change is something a verified
    # set can describe, so the fingerprints are worth reporting. A change to the
    # two /etc files is NOT: no table row can ever clear it, because the table
    # keys on plugins only -- the snapshots simply have to be retaken from the
    # TV's new config, which is what Enable does.
    if [ "$DRIFT_PLUGINS" = 1 ] && [ "$DRIFT_CONFIG" = 1 ]; then
      DRIFT_FIX="uninstall then enable again to re-snapshot this TV's configuration, and report the new plugin fingerprints so this TV can be added to the verified table"
    elif [ "$DRIFT_PLUGINS" = 1 ]; then
      DRIFT_FIX="report the new fingerprints so this TV can be added to the verified table, or uninstall then enable again to opt in explicitly"
    else
      DRIFT_FIX="uninstall then enable again to re-snapshot this TV's configuration (no verified-set entry can cover a config change)"
    fi
    REASON="this TV changed since it was last verified ($DRIFT_WHAT), so nothing was applied; $DRIFT_FIX"
    return 0
  fi
  # The table keys on plugin hashes, which are NOT model-unique: a G5/M5 ships
  # byte-identical copies of all three, so a hash-only match reported `verified`
  # with the C5's label on hardware nobody had ever tested. That is a false
  # hardware-verification claim, so the row now also carries a product-id glob and
  # the two cases are kept apart:
  #   hashes match AND product matches -> verified   (this model really was tested)
  #   hashes match, product does not   -> unverified + CANFORCE (binary-set match
  #                                      only; strongest possible non-hardware
  #                                      evidence, so the existing explicit opt-in
  #                                      is the right gate rather than auto-apply)
  PRODUCT_NOW=$(w25_product_id)
  while IFS='|' read -r t_mm t_av t_iso t_tsd t_product t_label; do
    case "$t_mm" in ''|\#*) continue ;; esac
    if [ "$t_mm" = "$GST_MM_NOW" ] && [ "$t_av" = "$M_LIBAV" ] && [ "$t_iso" = "$M_ISOMP4" ] && [ "$t_tsd" = "$M_MPEGTS" ]; then
      # Rows can share hashes -- a C5 and a G5 are byte-identical on all three -- so
      # do NOT stop at the first hash match. Keep scanning for a row whose product
      # glob also matches, and only remember the hash-only match as a fallback.
      # Breaking early here made the first matching row win, so a G5 could never
      # reach its own row and was reported untested despite being listed.
      case "$PRODUCT_NOW" in
        $t_product)
          LABEL=$t_label
          VERDICT=verified
          REASON="stock plugin fingerprints match a TV this payload was verified on"
          break
          ;;
        *)
          if [ "$VERDICT" != unverified ] || [ "$CANFORCE" != 1 ]; then
            LABEL=$t_label
            VERDICT=unverified
            CANFORCE=1
            REASON="this TV's stock plugins are byte-identical to $t_label, so the payload is very likely compatible -- but THIS model ($PRODUCT_NOW) has never been tested on hardware, so it is not reported as verified. Opt in explicitly to try it, and please report the result so it can be added properly"
          fi
          ;;
      esac
    fi
  done <<'W25_SETS'
# gst_mm|libgstlibav|libgstisomp4|libgstmpegtsdemux|product_id_glob|label
# product_id_glob must be a shell glob matched against nyx-cmd product_id. Only add
# a row with a real product glob after DTS and TrueHD have actually played on that
# model -- a byte-identical artifact set is NOT hardware verification.
1.24|0fd6d65ac9e3a78b393a615eaff8ac0b|57fe57060774f248c05af5a411fc9a8f|9b84a95cf29bc025553c7dee829b7cc1|OLED*C5*|LG C5 OLED77C51LA (webOS 10.3.1, GStreamer 1.24.0)
# C5 on firmware 33.30.80 (webOS 10.3.0), older than the row above, with its own three stock
# plugins. An OLED65C5PUA played after opting in (owner report, #174).
1.24|cda26d25d5f5ea2dac269b79f50bf2b6|393fafc4eab7bfc7e84166cff8778115|7e8dd94b0b3659b5eb9f0f7735b14cb3|OLED*C5*|LG C5 OLED65C5PUA (webOS 10.3.0, GStreamer 1.24.0)
# G5: owner-reported working on firmware 33.30.97 -- DTS played in MKV, MP4 and TS
# after enabling. Its 33.31.68 plugin hashes are byte-identical to the C5 row above,
# so the same row now covers both models. TrueHD on the G5 was reported as playing
# with interruptions; DTS was clean.
1.24|0fd6d65ac9e3a78b393a615eaff8ac0b|57fe57060774f248c05af5a411fc9a8f|9b84a95cf29bc025553c7dee829b7cc1|OLED*G5*|LG G5 OLED77G55LW (webOS 10.3.1, GStreamer 1.24.0)
# G2 on webOS 25: a 2022 o22 panel upgraded to 10.3.1, so it lands on this same
# profile. Its libav is byte-identical to the C5/G5 build while BOTH demuxers
# differ, which is why it needs its own row rather than the one above. The three
# md5s were read from the 33.31.68 o22 image and match two independent owner
# reports. DTS played in MP4, TS and M2TS; TrueHD played from a TrueHD-only remux
# without stutter. The C2 shares this exact binary set but has no TrueHD report
# yet, so it stays on the opt-in path until one arrives.
1.24|0fd6d65ac9e3a78b393a615eaff8ac0b|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|OLED*G2*|LG G2 OLED77G26LA/OLED77G29LA (webOS 10.3.1, GStreamer 1.24.0)
# C2: the same o22 binary set as the G2 row above, so it was already matching by
# hashes only and forcing on every enable. TrueHD confirmed on an OLED55C21LA
# against two TrueHD-only Matroska samples -- single audio track, no AC-3
# alongside, so no compatibility track could decode in its place. DTS came from
# all three self-test containers.
1.24|0fd6d65ac9e3a78b393a615eaff8ac0b|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|OLED*C2*|LG C2 OLED55C21LA (webOS 10.3.1, GStreamer 1.24.0)
# CS: the same o22 binary set as the C2/G2 rows (firmware 33.31.68). An OLED55CS6LA
# passed all four self-tests and played the DTS and TrueHD test files with sound.
1.24|0fd6d65ac9e3a78b393a615eaff8ac0b|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|OLED*CS*|LG CS OLED55CS6LA (webOS 10.3.1, GStreamer 1.24.0)
# G3 on firmware 33.31.68: the same stock plugin hashes as the C2/G2 rows above.
# The owner of an OLED77G36LA passed all four self-tests and confirmed audio
# playback with the bundled DTS and TrueHD test files.
1.24|0fd6d65ac9e3a78b393a615eaff8ac0b|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|OLED*G3*|LG G3 OLED77G36LA (webOS 10.3.1, GStreamer 1.24.0)
# C4 on firmware 33.31.69: the same stock plugin hashes as the C2/G2/G3 rows above.
# An OLED77C4PUA passed the DTS-HD and TrueHD tests every time and played TrueHD
# Atmos as bitstream to a Denon AVR-X3500H over eARC.
1.24|0fd6d65ac9e3a78b393a615eaff8ac0b|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|OLED*C4*|LG C4 OLED77C4PUA (webOS 10.3.1, GStreamer 1.24.0)
# G2 on webOS 10.2.2 (firmware 33.22.95): its own builds of all three plugins
# (owner report). An OLED55G26LA played DTS-HD MA 5.1 and TrueHD 7.1 decoded and
# as bitstream to a Denon AVR-S770H after opting in.
1.24|ff330d3578ce83da402d686f4b5ad5c4|09d6385016be02c4552e719f3a01ef52|b0380d3c66d382c15504b81b09ff94bd|OLED*G2*|LG G2 OLED55G26LA (webOS 10.2.2, GStreamer 1.24.0)
# UR7500: owner-reported DTS and TrueHD playing (TrueHD with Plex direct play forced).
# Hashes read from the 33.31.61 K8LPN/W23P image: the demuxers match the o22 set,
# libav is its own build.
1.24|73e01f3d1ed9d9feb95f1260bfdda2f9|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|*UR75*|LG UR7500 43UR7500PSC (webOS 10.3.1, GStreamer 1.24.0)
# G5 on webOS 11.2 (firmware 43.21.7x, GStreamer 1.24.10): new builds of all three
# plugins. An OLED77G54LW on 43.21.77 played DTS in Plex and TrueHD 7.1 through a
# soundbar after opting in, and passed all four self-tests. An OLED55G5WUA on 43.21.71
# reports the same three md5s.
1.24|cb40b8b3bcda13d2c5a662762f8ff1b2|8fa3f7b96a045765a28a62011ff02a66|fc717f70284deebecd4a1ea1254617e7|OLED*G5*|LG G5 OLED77G54LW (webOS 11.2.0, GStreamer 1.24.10)
# G5 on webOS 10.3.0 (firmware 33.31.28): its own builds of all three plugins
# (owner report). An OLED65G56LS passed the self-tests after opting in, and played
# DTS-HD MA and TrueHD in Plex with Direct Play forced.
1.24|3c8efc3a8af078f64d18fd2ce4f3ef71|18172fc834da68c7f31f36e46afbc5bd|2c7a44bc37a01a9f22adf93444467655|OLED*G5*|LG G5 OLED65G56LS (webOS 10.3.0, GStreamer 1.24.0)
# G5 OLED65G56LS on webOS 11.2 (firmware 43.21.96, GStreamer 1.24.10): its own builds of
# all three plugins. The owner who opened #53 reports the four self-tests passing, a DTS
# 5.1 core decoded on the TV, and TrueHD sent to a Sonos Beam Gen 2 over eARC.
1.24|b6bd548d7ce362613fff6674a4556b85|eb2eb413e1c7eb79e5b2410e8874c42b|a5faf1715dd48b1545bfdb2df8368925|OLED*G5*|LG G5 OLED65G56LS (webOS 11.2.0, firmware 43.21.96, GStreamer 1.24.10)
# C5 on webOS 11.2: byte-identical to the 43.21.7x G5 row above (read from the 43.21.77 image).
# An OLED65C5PUA on 43.21.77 played DTS and TrueHD audibly over eARC.
1.24|cb40b8b3bcda13d2c5a662762f8ff1b2|8fa3f7b96a045765a28a62011ff02a66|fc717f70284deebecd4a1ea1254617e7|OLED*C5*|LG C5 OLED65C5PUA (webOS 11.2.0, GStreamer 1.24.10)
# G2 on webOS 11.2 (43.21.74): same libav as the rows above, its own demuxer builds
# (read from the 43.21.74 image). An OLED77G23LA played a DTS:X MKV and a TrueHD 5.1
# MKV after opting in, and passed the self-tests.
1.24|cb40b8b3bcda13d2c5a662762f8ff1b2|d4e37523bcd2b00c16fc8792d75e1ae4|66ac51a0c81efbb8a705d0c60ab62cfa|OLED*G2*|LG G2 OLED77G23LA (webOS 11.2.0, GStreamer 1.24.10)
# UA73 (LCD, W25P) on webOS 10.3.2 (firmware 33.31.80): its own libav and isomp4
# builds, the TS demuxer matches the o22 set (owner report). A 55UA73006LA passed
# the self-tests after opting in, and played a DTS-HD MA M2TS and a TrueHD MKV.
1.24|3697edfd5fbb50309c54d28f76b6fc6b|d79a311c3783a7498576b7a88c0c8a97|772fb3b29e224423035eec9e93615b23|*UA73*|LG UA73 55UA73006LA (webOS 10.3.2, GStreamer 1.24.0)
# UT81 (LCD, W24P) on webOS 10.2.2 (firmware 33.22.86): its own libav build, both
# demuxers match the G2's 33.22.95 set (owner report). A 75UT81006LA passed all four
# self-tests after opting in, and played DTS and TrueHD from USB and Jellyfin.
1.24|5cf50dcb495ff34ced38a6ed3798d87e|09d6385016be02c4552e719f3a01ef52|b0380d3c66d382c15504b81b09ff94bd|*UT81*|LG UT81 75UT81006LA (webOS 10.2.2, GStreamer 1.24.0)
# C6 (2026, O26) on firmware 43.21.79 (GStreamer 1.24.10): its own builds of all three
# plugins (owner report). An OLED77C62LA played DTS in MP4, DTS-HD MA in TS and M2TS and
# TrueHD in MKV with sound, Jellyfin direct play, after opting in. Decoding only: the C6
# loads only LG-signed kernel modules, so the DTS-HD/TrueHD receiver route stays off.
1.24|6f65d9b227544502e89031d3f1fc7288|24a41b3fb814b8df8d87b4748d57541d|4c0ba70033691ff1c665f8c8356fd46f|OLED*C6*|LG C6 OLED77C62LA (firmware 43.21.79, GStreamer 1.24.10)
# C6 on firmware 43.11.71 (webOS 11.1.0): older builds of all three plugins. An OLED77C6ELB
# passed the app's DTS and TrueHD tests every time after opting in, and sent plain DTS to a
# JBL Bar 9.1 (#187). It loads only LG-signed kernel modules too.
1.24|ef654f3c0a6d55000e261967e1a13ca3|b1e1c1de5cc96b24511710c5a9566dd5|a99bb8693c4694d491e7a6d0217b4ae3|OLED*C6*|LG C6 OLED77C6ELB (firmware 43.11.71, GStreamer 1.24.10)
# B5 (2025, Realtek K24N) on firmware 43.22.72 (GStreamer 1.24.10): its own builds of all
# three plugins (owner report, #58). An OLED48B5PUA passed all four self-tests after opting
# in and played DTS in MP4, TS and M2TS, and DTS-HD MA and TrueHD MKVs from USB in LG's Media
# Player. The bundled TrueHD MKV gave noise and no picture from the app's Play button.
# Decoding only: the eARC module does not load on this Realtek kernel.
1.24|4626c50fefd51be7df5ecef78241eab3|61cd58e420b151d168d8a53ac0a71c0e|ab6f349937c03ba95d0ebcfcb0d625e1|OLED*B5*|LG B5 OLED48B5PUA (firmware 43.22.72, GStreamer 1.24.10)
# B4 (2024, Realtek K24, W24H) on firmware 43.22.79 (GStreamer 1.24.10): the B5's libav, its
# own demuxers (owner report, #114). An OLED55B46LA passed the app's DTS and TrueHD tests on
# the TV every time after opting in, and still did after a restart. Decoding only: the eARC
# module does not know this Realtek kernel (6.12.44-67.18.qilian.6).
1.24|4626c50fefd51be7df5ecef78241eab3|4ecaf3c54aeeb62549eab2b1e24876b9|f1eb4c9aa6989487493ac58eb9543afa|OLED*B4*|LG B4 OLED55B46LA (firmware 43.22.79, GStreamer 1.24.10)
# B6 (2026, Realtek K26, W26H) on firmware 43.22.31 (GStreamer 1.24.10): its own builds of
# all three plugins (owner report, #94). An OLED55B62LA passed the app's DTS and TrueHD
# tests every time after opting in, decoded on the TV, and still did after a reboot.
# Decoding only: the B6 loads only LG-signed kernel modules, and the eARC module does not
# know this Realtek kernel (6.12.44-67.18.qilian.5).
1.24|c476594b0c6a0316e6b2027458547508|49aba4f6213ad4e7399e16f4a9b8f63a|510a75379cd8d22e56728c246326a1cb|OLED*B6*|LG B6 OLED55B62LA (firmware 43.22.31, GStreamer 1.24.10)
# C6H on firmware 43.21.98: the same stock builds as the B6 (owner report, #124). An OLED77C6HUP
# passed the app's DTS and TrueHD tests on the TV every time after opting in. Decoding only:
# it loads only LG-signed kernel modules.
1.24|c476594b0c6a0316e6b2027458547508|49aba4f6213ad4e7399e16f4a9b8f63a|510a75379cd8d22e56728c246326a1cb|OLED*C6*|LG C6 OLED77C6HUP (firmware 43.21.98, GStreamer 1.24.10)
# G6 (2026, W26O) on firmware 43.22.54: the same stock builds as the two above. An OLED65G66LS
# passed the app's DTS and TrueHD tests every time after opting in, with 5.1 PCM at its
# soundbar (#191). It loads only LG-signed kernel modules.
1.24|c476594b0c6a0316e6b2027458547508|49aba4f6213ad4e7399e16f4a9b8f63a|510a75379cd8d22e56728c246326a1cb|OLED*G6*|LG G6 OLED65G66LS (firmware 43.22.54, GStreamer 1.24.10)
# C4, G3 and C2 on webOS 26: the same stock builds of all three plugins on each (owner
# reports). An OLED77C47LA on 43.21.96 played DTS and TrueHD decoded and to a receiver (#73).
# An OLED77G36LA on 43.22.04 sent DTS-HD and TrueHD Atmos to a Denon (#70). An OLED48C24LA
# on 43.22.27 sent DTS and TrueHD to a soundbar and played DTS in Moonfin (#74).
1.24|b6bd548d7ce362613fff6674a4556b85|fc669a9c2b03581fcb2f88654129989d|45eade4fe51301b9b736fe6789669018|OLED*C4*|LG C4 OLED77C47LA (firmware 43.21.96, GStreamer 1.24.10)
1.24|b6bd548d7ce362613fff6674a4556b85|fc669a9c2b03581fcb2f88654129989d|45eade4fe51301b9b736fe6789669018|OLED*G3*|LG G3 OLED77G36LA (firmware 43.22.04, GStreamer 1.24.10)
1.24|b6bd548d7ce362613fff6674a4556b85|fc669a9c2b03581fcb2f88654129989d|45eade4fe51301b9b736fe6789669018|OLED*C2*|LG C2 OLED48C24LA (firmware 43.22.27, GStreamer 1.24.10)
# C3 on 43.21.96: the same three again. An OLED65C38LA sent DTS-HD and TrueHD to a Sony
# STR-DN1080 after opting in (#177).
1.24|b6bd548d7ce362613fff6674a4556b85|fc669a9c2b03581fcb2f88654129989d|45eade4fe51301b9b736fe6789669018|OLED*C3*|LG C3 OLED65C38LA (firmware 43.21.96, GStreamer 1.24.10)
# G2 on 43.22.27: the same three again. An OLED65G23LA sent DTS:X and TrueHD Atmos to a
# Samsung HW-Q800C after opting in (#182).
1.24|b6bd548d7ce362613fff6674a4556b85|fc669a9c2b03581fcb2f88654129989d|45eade4fe51301b9b736fe6789669018|OLED*G2*|LG G2 OLED65G23LA (firmware 43.22.27, GStreamer 1.24.10)
# B3 on webOS 10.3.2 (firmware 33.31.75): the same stock plugins as the UR7500 row. An
# OLED55B33LA passed the self-tests after opting in, played DTS-HD and TrueHD, and sent DTS
# to a receiver over optical (#85).
1.24|73e01f3d1ed9d9feb95f1260bfdda2f9|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|OLED*B3*|LG B3 OLED55B33LA (webOS 10.3.2, GStreamer 1.24.0)
# A2 on webOS 10.3.2 (firmware 33.31.75): the same stock plugins again. An OLED55A29LA played
# DTS and sent it to a receiver after opting in (#144).
1.24|73e01f3d1ed9d9feb95f1260bfdda2f9|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|OLED*A2*|LG A2 OLED55A29LA (webOS 10.3.2, GStreamer 1.24.0)
# C3 on firmware 33.31.68: the same stock plugins as the C2/G2/G3 rows. An OLED55C35LA sent
# DTS-HD and TrueHD to a Denon AVR-X1700H after opting in (#68).
1.24|0fd6d65ac9e3a78b393a615eaff8ac0b|cf4d9bb9e3c3ad83f1a75a399d2f0b93|772fb3b29e224423035eec9e93615b23|OLED*C3*|LG C3 OLED55C35LA (webOS 10.3.1, GStreamer 1.24.0)
# C3 on webOS 11.2 (43.21.71): the same stock plugins as the G2's 43.21.74 row (read from an
# OLED65C39LC's report, #109). An OLED65C31LA on this firmware sent DTS:X and TrueHD Atmos to a
# Denon after opting in.
1.24|cb40b8b3bcda13d2c5a662762f8ff1b2|d4e37523bcd2b00c16fc8792d75e1ae4|66ac51a0c81efbb8a705d0c60ab62cfa|OLED*C3*|LG C3 OLED65C31LA (webOS 11.2.0, GStreamer 1.24.10)
# G3 on webOS 11.2 (43.21.71): the same stock plugins again. An OLED65G33LA sent TrueHD Atmos
# to a Sonos Arc and played a profile 7 FEL film after opting in (#140).
1.24|cb40b8b3bcda13d2c5a662762f8ff1b2|d4e37523bcd2b00c16fc8792d75e1ae4|66ac51a0c81efbb8a705d0c60ab62cfa|OLED*G3*|LG G3 OLED65G33LA (webOS 11.2.0, GStreamer 1.24.10)
# G4 on webOS 26: on 43.21.73 the same stock plugins as the C3 and G3 on 43.21.71, on 43.21.96 as
# the C4 (owner reports). After opting in, an OLED55G42LW on 43.21.73 sent DTS-HD and TrueHD to a
# Samsung HW-Q930D (#160), and an OLED77G45LW on 43.21.96 TrueHD to a Denon AVR-X6700H (#157).
1.24|cb40b8b3bcda13d2c5a662762f8ff1b2|d4e37523bcd2b00c16fc8792d75e1ae4|66ac51a0c81efbb8a705d0c60ab62cfa|OLED*G4*|LG G4 OLED55G42LW (webOS 11.2.0, GStreamer 1.24.10)
# C2 on 43.21.74: the same three again. An OLED65C22LB sent TrueHD Atmos to an eARC receiver
# after opting in (#188).
1.24|cb40b8b3bcda13d2c5a662762f8ff1b2|d4e37523bcd2b00c16fc8792d75e1ae4|66ac51a0c81efbb8a705d0c60ab62cfa|OLED*C2*|LG C2 OLED65C22LB (firmware 43.21.74, GStreamer 1.24.10)
1.24|b6bd548d7ce362613fff6674a4556b85|fc669a9c2b03581fcb2f88654129989d|45eade4fe51301b9b736fe6789669018|OLED*G4*|LG G4 OLED77G45LW (firmware 43.21.96, GStreamer 1.24.10)
W25_SETS
  [ "$VERDICT" = verified ] && return 0
  # A hash match on an untested model leaves VERDICT=unverified + CANFORCE=1 and must
  # still fall through to the opt-in handling below. Returning here instead made
  # FORCE=1 unreachable, so "Try anyway" reported the same refusal as Enable -- the
  # message told the user to opt in and then ignored them. Keep the reason/label from
  # the table (they are more specific than the generic no-match text) and only skip
  # the closing generic assignment.
  TABLE_NEAR_MATCH=0
  [ "$VERDICT" = unverified ] && [ "$CANFORCE" = 1 ] && TABLE_NEAR_MATCH=1
  if [ "$(w25_fp_get forced)" = 1 ] && [ -n "$FP_AV" ]; then
    VERDICT=forced
    CANFORCE=1
    REASON="not a verified TV, but you opted in and nothing has changed since"
    return 0
  fi
  if [ "${FORCE:-0}" = 1 ]; then
    VERDICT=forced
    CANFORCE=1
    REASON="not a verified TV; applying because you explicitly opted in"
    return 0
  fi
  CANFORCE=1
  [ "$TABLE_NEAR_MATCH" = 1 ] || REASON="this TV's stock GStreamer plugins match no TV this payload was verified on"
  return 0
}
# Version guard + identity gate as one call, for the read-only callers (the
# app's probe and W25_CHECK=1). The apply path below runs the two as separate
# ordered steps so each gets its own log line and toast.
w25_gate() {
  w25_gst_ok && { w25_verdict; return 0; }
  VERDICT=drift
  CANFORCE=0
  LABEL=
  REASON="GStreamer $GST_MM_NOW is not the $EXPECT_GST this payload was built for; a firmware update changed the plugin ABI"
  return 0
}
w25_loader() {
  for f in /lib/ld-linux.so.3 /lib/ld-linux-armhf.so.3 /lib/ld-linux.so.2 /lib/ld-linux*.so.* /lib/ld-*.so.*; do
    [ -x "$f" ] && { printf '%s\n' "$f"; return 0; }
  done
  return 1
}
# Gate layer 2a -- loader resolution. Every payload object we are about to bind
# or register must have ALL its dynamic dependencies resolvable on THIS TV.
# The assertion is that OUR deps resolve, NOT that our sonames match LG's:
# stock libav on the verified C5 is ffmpeg 5.x (libavcodec.so.59,
# libavformat.so.59, libavutil.so.57, libavfilter.so.8) while ours is ffmpeg 4.4
# (.58/.58/.56/.7), so a soname-equality check against stock would refuse a TV
# where the payload demonstrably works. Our objects carry
# RUNPATH=/run/dts25/home/truehd/libs; $MYLIBS works before that link is made, and
# covers dts25/libs.
# LOADER_STAGED distinguishes "these libraries cannot load on this TV" (a real
# refusal, and forcing would not help) from "the core payload is not staged" (the
# state before the first Enable, where the answer is simply not known). The app
# uses that to decide whether offering "Try anyway" would be honest.
#
# Only the CORE objects are required. The optional demuxers are checked when they
# are staged and skipped when they are not, so a core-only install is a first
# class configuration rather than a failure.
w25_core_staged() { [ -f "$MYDTS" ] && [ -f "$MYLIBAV" ] && [ -f "$MYSWITCH" ]; }
w25_loader_ok() {
  LOADER_MISS=
  LOADER_STAGED=1
  LD_SO=$(w25_loader)
  if [ -z "${LD_SO:-}" ]; then LOADER_MISS="no dynamic loader found on this TV"; return 1; fi
  if ! w25_core_staged; then
    LOADER_STAGED=0
    LOADER_MISS="the core payload is not staged ($MYDTS / $MYLIBAV / $MYSWITCH)"
    return 1
  fi
  for so in "$MYDTS" "$MYLIBAV" "$MYSWITCH" "$MYISO" "$MYTSD" "$MYMKV" "$MYPSD"; do
    [ -f "$so" ] || continue
    n=$(LD_LIBRARY_PATH="$MYLIBS" LD_TRACE_LOADED_OBJECTS=1 "$LD_SO" "$so" 2>&1 | grep -c "not found")
    if [ "$n" != 0 ]; then LOADER_MISS="$so has $n unresolved dependencies on this TV"; return 1; fi
  done
  return 0
}
# The parser calls LG's RPU library only where that is a build we know: its ABI is private,
# and a GStreamer version match says nothing about it. Everywhere else it converts the RPU
# itself. The loader trace leaves the stock parser in use when ours can't load.
w25_p7_parser_ready() {
  rm -f "$P7_OWN"
  P7_KIND=none P7_WHY='the app has no parser for this TV'
  [ -s "$MYPARSE" ] && [ -f "$LGPARSE" ] || return 1
  p7_hash=$(sha256sum /usr/lib/librpu_m.so 2>/dev/null)
  case "${p7_hash%% *}" in
    a7434cf3b77c46be2d806e17bf38bfaeacfa51decec6fc64ee75089707827c83) P7_KIND=lg ;;
    # C2 43.22.27, G3 43.22.04 and C4 43.21.96: same ABI and parser size, P7 shown as
    # Dolby Vision on the C2 (#83).
    0b9a2d14c354a4219eac35520270b7713bf1450e402adaa1007c60e0737cf39a) P7_KIND=lg ;;
    # C6 43.21.79 and G6 43.21.63: same output as the two above for 3503 RPUs.
    # A C6 on 43.21.98 has no VC-1 in its codec parser library (#124).
    172be3da94259af739b582bd2f95928a44fe6bb30c98796104cd0cb1338f4194) P7_KIND=lg ;;
    *) if [ -f "$LXVDEC" ]; then P7_KIND=own; elif [ -f "$LGOMX" ]; then P7_KIND=base; fi ;;
  esac
  case "$P7_KIND" in
    none) P7_WHY="this TV's video decoder is not one we know" ;;
    own|base)
      P7_WHY='not switched on'
      # A parser from before this exists would look for LG's library.
      if w25_p7_wanted "$P7_KIND"; then P7_WHY='the installed parser is an old one'; grep -q "$P7_OWN" "$MYPARSE" && P7_WHY=; fi ;;
    *) P7_WHY= ;;
  esac
  if [ -n "$P7_WHY" ]; then w25_log "P7 parser skipped: $P7_WHY"; return 1; fi
  if ! p7_deps=$(LD_LIBRARY_PATH="$MYLIBS" LD_TRACE_LOADED_OBJECTS=1 "$LD_SO" "$MYPARSE" 2>&1) ||
      printf '%s\n' "$p7_deps" | grep -q 'not found'; then
    P7_WHY='loader could not resolve the parser dependencies'
    w25_log "P7 parser skipped: $P7_WHY"
    return 1
  fi
  P7_WHY='our parser is not bound'
  case "$P7_KIND" in own) p7_word=rpu ;; base) p7_word=base ;; *) return 0 ;; esac
  mkdir -p "${P7_OWN%/*}" && echo "$p7_word" > "$P7_OWN"
  # The parser notes each film there, and LG's player may run as another user.
  : >> "${P7_OWN%/*}/fel.log"; chmod 666 "${P7_OWN%/*}/fel.log" 2>/dev/null
  return 0
}
# Is this registry one WE wrote? It names our plugin folder, and a stock one never does.
# With our bind up this reads ours, otherwise the file on disk.
w25_reg_is_ours() { [ -f "$REG" ] && grep -q -e /var/lib/webosbrew/ -e /dts25/libgst "$REG" 2>/dev/null; }
# Gate layer 2b -- post-bind pipeline proof. The regenerated registry must carry
# ALL SIX elements the DTS/TrueHD/switch path needs: our three decoders (dtsdec,
# avdec_truehd, adecswitch) AND the three demuxers we shadow (all three are
# present in the media registry today).
# A missing demuxer means our override produced a plugin the registry cannot
# use, i.e. a broken mp4/ts/mkv pipeline -- so the caller refuses the commit and
# drops the binds, which turns "the override didn't match" into a plain no-op.
w25_reg_has_all() {
  REG_MISS=
  REG_P7_MISS=0
  for e in dtsdec avdec_truehd adecswitch qtdemux tsdemux matroskademux; do
    GST_REGISTRY_1_0="$1" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 "$e" >/dev/null 2>&1 || { REG_MISS=$e; return 1; }
  done
  # The .vob demuxer is optional: held to the same proof only while our bind is live.
  if grep -q " $LGPSD " /proc/mounts 2>/dev/null; then
    GST_REGISTRY_1_0="$1" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 mpegpsdemux >/dev/null 2>&1 || { REG_MISS=mpegpsdemux; return 1; }
  fi
  if [ "$(w25_bound "$LGPARSE")" = 1 ]; then
    # The replacement carries all eleven factories from LG's videoparsersbad
    # plugin. Check they load from the mounted plugin. No vc1parse on a C6 (#124).
    p7_vc1=vc1parse
    grep -q gst_vc1_parse_sequence_header /usr/lib/libgstcodecparsers-1.0.so.0 2>/dev/null || p7_vc1=
    for e in h263parse h264parse diracparse mpegvideoparse mpeg4videoparse pngparse jpeg2000parse h265parse $p7_vc1 vp9parse av1parse; do
      if ! parser_info=$(GST_REGISTRY_1_0="$1" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no \
          timeout 5 /usr/bin/gst-inspect-1.0 --no-colors "$e" 2>/dev/null) ||
          ! printf '%s\n' "$parser_info" | awk -v filename="$LGPARSE" '$1 == "Filename" && $2 == filename { found=1 } END { exit !found }'; then
        REG_MISS=$e
        REG_P7_MISS=1
        return 1
      fi
    done
  fi
  if [ "${FEL_ON:-0}" = 1 ]; then
    GST_REGISTRY_1_0="$1" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 dovifelparse >/dev/null 2>&1 || { REG_MISS=dovifelparse; return 1; }
  fi
  # --exists: the plugin has the same name, and is listed also where it registers no decoder.
  if [ "${HI10_ON:-0}" = 1 ]; then
    GST_REGISTRY_1_0="$1" GST_REGISTRY_UPDATE=no GST_REGISTRY_FORK=no /usr/bin/gst-inspect-1.0 --exists hi10dec >/dev/null 2>&1 || { REG_MISS=hi10dec; return 1; }
  fi
  return 0
}
# Are any of the plugin binds we manage still mounted? w25_stock_registry has to
# refuse while one is: the scan would load OUR libgstlibav.so from the stock path and
# call the result stock, and a caller would then delete the files under that bind.
w25_plugin_binds_present() {
  grep -q " $LGLIBAV " /proc/mounts 2>/dev/null && return 0
  grep -q " $LGISO " /proc/mounts 2>/dev/null && return 0
  grep -q " $LGTSD " /proc/mounts 2>/dev/null && return 0
  grep -q " $LGMKV " /proc/mounts 2>/dev/null && return 0
  grep -q " $LGPSD " /proc/mounts 2>/dev/null && return 0
  grep -q " $LGPARSE " /proc/mounts 2>/dev/null && return 0
  return 1
}
# The folders LG's media pipeline loads plugins from. A G6 has a third one
# (hlsdemux2, dashdemux2), so a rebuilt registry takes them from systemd's
# default environment the pipeline starts with, a root-owned file, and only
# falls back to the two every webOS 25 TV has. Never from a running process:
# any user can start one with that name and pick the folders root scans.
w25_gst_path() {
  v=$(cat /etc/systemd/system.conf /etc/systemd/system.conf.d/*.conf 2>/dev/null |
    sed -n 's/^DefaultEnvironment=GST_PLUGIN_PATH_1_0=\([^ "]*\).*/\1/p' | tail -n 1)
  echo "${v:-/usr/lib/gstreamer-1.0:/mnt/lg/res/lglib/gstreamer-1.0}"
}
# Put a registry on disk that names nothing of ours. Call it with the binds dropped.
# LG's own service rebuilds it at boot when the file or its .done stamp is missing, and
# GStreamer scans by itself when the file is empty. So when our scan fails (it is slow at
# boot), an empty file without the stamp is safe, and a file naming our plugins is not:
# that broke other apps' sound on a C5. Returns 1 only when nothing could be changed.
w25_stock_registry() {
  if w25_plugin_binds_present; then
    w25_log "WARN refusing to rebuild the stock registry: a plugin bind of ours is still mounted, so the scan would not be reading stock plugins"
    return 1
  fi
  CLEAN_REG=/tmp/gst_clean_reg.bin
  rm -f "$CLEAN_REG" 2>/dev/null
  if GST_REGISTRY_1_0="$CLEAN_REG" GST_PLUGIN_PATH_1_0="$(w25_gst_path)" GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=yes timeout 60 /usr/bin/gst-inspect-1.0 >/dev/null 2>&1 && [ -s "$CLEAN_REG" ] &&
      cp -f "$CLEAN_REG" "$REG" 2>/dev/null; then
    w25_log "regenerated clean stock registry over $REG"
    rm -f "$CLEAN_REG" 2>/dev/null
    # As LG's gst-registry.sh leaves it: WebAppMgr isn't root.
    chmod 666 "$REG" 2>/dev/null; chown :compositor "$REG" 2>/dev/null
    return 0
  fi
  rm -f "$CLEAN_REG" "$REG".done.* 2>/dev/null
  if : > "$REG"; then
    w25_log "WARN clean stock registry scan failed; emptied $REG, so the TV rebuilds it at the next restart"
    return 0
  fi
  w25_log "WARN could not write $REG"
  return 1
}
# Ours goes over the file, so what is under it has to be LG's before that. Once our bind
# is up this has been done.
w25_disk_registry() {
  [ "$(w25_bound "$REG")" = 0 ] || return 0
  if [ -s "$REG" ] && ! w25_reg_is_ours; then return 0; fi
  w25_log "the registry on disk is missing, empty or ours; putting LG's there first"
  w25_drop_binds
  w25_stock_registry
}
# Record the PRISTINE stock fingerprints + TV identity. $1=verified, $2=forced.
# Written only when the gate allows applying, and only from hashes taken while
# no bind of ours shadowed the plugins -- that is what later lets a boot tell
# "the firmware changed" apart from "we are simply enabled".
w25_fp_write() {
  mkdir -p "$W25_HOME/dts25" 2>/dev/null
  { echo "gst_mm=$GST_MM_NOW"
    echo "product_id=$(w25_product_id)"
    echo "webos_release=$(w25_webos_release)"
    echo "libgstlibav=$M_LIBAV"
    echo "libgstisomp4=$M_ISOMP4"
    echo "libgstmpegtsdemux=$M_MPEGTS"
    echo "libgstmatroska=$M_MKV"
    echo "device_codec_capability_config=$M_CFG"
    echo "gstcool=$M_GC"
    echo "verified=$1"
    echo "forced=$2"
    echo "written=$(date -u +%Y-%m-%dT%H:%M:%SZ)"
  } > "$FP.tmp" 2>/dev/null && mv -f "$FP.tmp" "$FP" 2>/dev/null \
    && w25_log "wrote $FP (verified=$1 forced=$2)" || w25_log "WARN could not write $FP"
  return 0
}
# The LG audio sinks verified for DTS-HD passthrough; the app's status probe asks it too.
w25_pt_sink_verified() {
  case "$1" in
    90dba3ef32704ce4096bf1e6045d2879d0c2192d507bc04d1e8e98437f420a43) return 0 ;;
    # G2 OLED55G26LA, firmware 33.22.95 (webOS 10.2.2), Denon AVR-S770H: tester
    # confirmed DTS-HD and TrueHD 7.1 bitstream on the receiver (discussion #17).
    792caa7e048a8550ec3c67e0fd4c9d94684d0633e0ff250a2bcbd0e29d538fe9) return 0 ;;
    # G3 OLED77G36LA, firmware 33.31.68 (webOS 10.3.1), Marantz receiver: the
    # tester's route log shows the carrier passing on every fresh play and the
    # tester reported TrueHD Atmos on the receiver (Discord, 2026-11-10).
    21ad477c010fc6cb2e6989ff263892981b9d26d28cd83d1736edc3331bf80745) return 0 ;;
    # C3 OLED55C32LA, firmware 43.21.71 (webOS 26), Denon DHT-S517: TrueHD Atmos
    # bitstream on the soundbar in LG's USB player, seeking included (Discord,
    # 2026-11-27).
    0180ba9fc389b7a9cf9a417adf1f2a576144d24b5b7aeefdf81adae53d83cbf2) return 0 ;;
    # G5 OLED65G56LS, firmware 43.21.77 (webOS 26), Sonos Beam Gen 2: TrueHD 5.1, 7.1 and
    # Atmos bitstream on the soundbar (Discord, 2026-11-30). Firmware 43.21.7x of the C5,
    # C2 and G2 ships the same build.
    8dff6d1b17f0d451e9965247ee1741fbb9f7081e1c4e818db05db9f30d225d35) return 0 ;;
  esac
  return 1
}
# <<< W25-COMPAT-END
# W25_CHECK=1: read-only preflight used by install.sh and the app's Enable to
# refuse with a readable reason BEFORE they link the boot hook. Prints only.
if [ "${W25_CHECK:-0}" = 1 ]; then
  w25_measure
  w25_gate
  echo "GST_MM=$GST_MM_NOW"
  echo "VERDICT=$VERDICT"
  echo "REASON=$REASON"
  echo "LABEL=$LABEL"
  echo "CANFORCE=$CANFORCE"
  if w25_loader_ok; then echo "LOADER=ok"; else echo "LOADER=$LOADER_MISS"; fi
  echo "LOADER_STAGED=${LOADER_STAGED:-1}"
  # The six values a maintainer needs to add this TV to the verified-sets table.
  # Empty md5s mean the plugin is currently shadowed by one of our binds, so the
  # STOCK hash is unmeasurable right now -- run this with the overrides dropped.
  echo "PRODUCT_ID=$(w25_product_id)"
  echo "WEBOS_RELEASE=$(w25_webos_release)"
  echo "MD5_LIBGSTLIBAV=$S_LIBAV"
  echo "MD5_LIBGSTISOMP4=$S_ISOMP4"
  echo "MD5_LIBGSTMPEGTSDEMUX=$S_MPEGTS"
  echo "MD5_LIBGSTMATROSKA=$S_MKV"
  echo "MD5_DEVICE_CODEC_CAPABILITY_CONFIG=$S_CFG"
  echo "MD5_GSTCOOL=$S_GC"
  # Which gate this script enforces, and its own fingerprint. "$0" is the
  # installed path, so a caller can tell whether the script it just wrote is the
  # one that ran.
  SELF_MD5=$(w25_md5 "$0")
  echo "GATE_VERSION=$W25_GATE_VERSION"
  echo "SCRIPT_MD5=$SELF_MD5"
  exit 0
fi
# W25_TAKE_FROM=<folder>: copy the settings of an older install. Everything in dts25/ but
# the binaries, this script and the env files, which are written for one folder.
if [ -n "${W25_TAKE_FROM:-}" ]; then
  for f in "$W25_TAKE_FROM"/dts25/* "$W25_TAKE_FROM"/dts25/hdmi/try-unverified "$W25_TAKE_FROM"/dts25/hdmi/loading "$W25_TAKE_FROM"/truehd/gain.conf; do
    [ -f "$f" ] || continue
    case ${f##*/} in *.so|*.env|*.tmp|*.new|lgroute-control|init_dts25.sh) continue ;; esac
    t=$W25_HOME${f#"$W25_TAKE_FROM"}
    mkdir -p "${t%/*}" && cp -fp "$f" "$t" || { echo "ERROR=Your settings could not be copied to $W25_HOME."; exit 1; }
  done
  exit 0
fi
mkdir -p /run/dts25 && ln -sfn "$W25_HOME" /run/dts25/home
# --- DTS passthrough opt-in: keep the sound output where dtsdec can read it.
# dtsdec sends the DTS core to an ARC/eARC receiver as IEC 61937 only while
# PT_OUT says so ("<watcher pid> <soundOutput> <soundOutputDigital>") and that
# pid is alive; on speakers the bitstream would be loud noise, so a missing
# file or a dead watcher means decode. The pid is read from /proc/self/stat
# because $$ in a subshell is the parent's, and the parent (this hook) exits.
# /run, not /tmp: only root can write there, so nothing else can plant a
# symlink for these root writes or a file that claims a receiver is attached.
PT_RUN=/run/dts25
PT_OUT=$PT_RUN/sound-output
PT_PID=$PT_RUN/watcher.pid
# --- Receivers without DTS-HD. With Full DTS-HD on, plain DTS goes out as DTS-HD
# too, so a receiver that lists only plain DTS (a Sonos Beam Gen 2) shows
# "unsupported" for every DTS track. arccontroller passes on the receiver's own
# short audio descriptors; format code 11 (first byte 0x58-0x5f) is DTS-HD or
# DTS:X. A list without it means dtsdec sends no DTS-HD (its decode-dts marker,
# read when a DTS track starts) while TrueHD still goes out: on webOS 25 the
# receiver gets plain DTS if it lists that, otherwise the TV decodes DTS. An empty
# list (no receiver yet, eARC not up) leaves the last decision as it is.
# rx-plays-dtshd (the app's "My receiver plays DTS-HD anyway", issue #71): a Samsung
# HW-Q70T plays DTS-HD without listing it, so the watcher leaves decode-dts alone.
RX_DECODE=$W25_HOME/dts25/decode-dts
RX_PLAYS_HD=$W25_HOME/dts25/rx-plays-dtshd
# Prints yes, no or unknown for one getARCState reply.
w25_rx_dtshd() {
  sads=$(printf '%s\n' "$1" | sed -n 's/.*"advancedEarcCapability" *: *\[\([^]]*\)\].*/\1/p')
  case $sads in
    *'"audioCodingType"'*) ;;
    *) echo unknown; return 0 ;;
  esac
  if printf '%s\n' "$sads" | grep -q -E '"audioCodingType" *: *"DTS(HD|X)|"hexSAD" *: *"[5dD][89a-fA-F]'; then
    echo yes
  else
    echo no
  fi
}
w25_rx_apply() {
  if [ -f "$RX_PLAYS_HD" ]; then
    [ -f "$RX_DECODE" ] || return 0
    rm -f "$RX_DECODE" && w25_log "DTS-HD override on: DTS goes to the receiver"
    return 0
  fi
  case $1 in
    no)
      [ -f "$RX_DECODE" ] && return 0
      : > "$RX_DECODE" && w25_log "receiver lists no DTS-HD: with Full DTS-HD on, it gets plain DTS on webOS 25, or the TV decodes DTS" ;;
    yes)
      [ -f "$RX_DECODE" ] || return 0
      rm -f "$RX_DECODE" && w25_log "receiver lists DTS-HD: DTS goes to it" ;;
  esac
  return 0
}
# Receivers without any DTS (a Klipsch Flexus Core 200 lists DD, DD+, MAT, TrueHD
# and PCM): with only "DTS" on, the core went out and played as hiss. A list with
# no format code 7 (0x38-0x3f) or 11 sets rx-no-dts, which makes dtsdec decode DTS
# whatever the HD opt-in; TrueHD still goes out. Prints yes, no or unknown.
RX_NODTS=$W25_HOME/dts25/rx-no-dts
w25_rx_anydts() {
  sads=$(printf '%s\n' "$1" | sed -n 's/.*"advancedEarcCapability" *: *\[\([^]]*\)\].*/\1/p')
  case $sads in
    *'"audioCodingType"'*) ;;
    *) echo unknown; return 0 ;;
  esac
  if printf '%s\n' "$sads" | grep -q -E '"audioCodingType" *: *"DTS|"hexSAD" *: *"[35bBdD][89a-fA-F]'; then
    echo yes
  else
    echo no
  fi
}
# The list is the HDMI ARC receiver's, so it counts on ARC only, with or without the TV's
# speakers. A soundbar moved from ARC to optical kept the marker, and an empty list never
# cleared it (#94).
w25_rx_nodts() {
  rx_v=$1
  rx_out=
  read -r _ rx_out _ < "$PT_OUT" 2>/dev/null || rx_out=
  case $rx_out in ''|external_arc|tv_speaker_external_arc) ;; *) rx_v=other ;; esac
  case $rx_v in
    no)
      [ -f "$RX_NODTS" ] && return 0
      : > "$RX_NODTS" && w25_log "receiver lists no DTS: DTS is decoded on the TV, TrueHD still goes to it" ;;
    yes)
      [ -f "$RX_NODTS" ] || return 0
      rm -f "$RX_NODTS" && w25_log "receiver lists DTS: DTS goes to it" ;;
    other)
      [ -f "$RX_NODTS" ] || return 0
      rm -f "$RX_NODTS" && w25_log "sound output is $rx_out, not HDMI ARC: the ARC receiver's list does not apply" ;;
  esac
  return 0
}
# The watcher calls this when the sound output changes. Back on HDMI ARC the list
# is read once, because arccontroller may send nothing new.
w25_rx_output() {
  case $1 in
    external_arc|tv_speaker_external_arc)
      rx_line=$(timeout 3 luna-send -n 1 luna://com.webos.service.arccontroller/getARCState '{}' </dev/null 2>/dev/null) || return 0
      w25_rx_nodts "$(w25_rx_anydts "$rx_line")" ;;
    *) w25_rx_nodts unknown ;;
  esac
  return 0
}
w25_rx_follow() {
  while w25_pt_wanted && [ ! -e "$PT_RUN/stopping" ]; do
    luna-send -i luna://com.webos.service.arccontroller/getARCState '{"subscribe":true}' \
      </dev/null 2>/dev/null | while read -r line; do
        [ ! -e "$PT_RUN/stopping" ] || break
        w25_rx_apply "$(w25_rx_dtshd "$line")"
        w25_rx_nodts "$(w25_rx_anydts "$line")"
      done
    sleep 5
  done
}
# The settings subscription can keep a stale first answer: on a C2 (33.31.68) it
# said Auto from boot while a fresh read already said Pass Through, so the first
# DTS-HD play fell back to the core, loud noise (#76). While the watcher's value
# is not passThrough, read the setting again. One read per call; $1 is the
# watcher's pid, which dtsdec checks is alive.
w25_pt_reread() {
  read -r _ cur_out cur_digital < "$PT_OUT" 2>/dev/null || return 0
  [ "$cur_digital" = passThrough ] && return 0
  line=$(timeout 3 luna-send -n 1 luna://com.webos.settingsservice/getSystemSettings \
    '{"category":"sound","keys":["soundOutput","soundOutputDigital"]}' </dev/null 2>/dev/null) || return 0
  out=$(echo "$line" | sed -n 's/.*"soundOutput" *: *"\([^"]*\)".*/\1/p')
  digital=$(echo "$line" | sed -n 's/.*"soundOutputDigital" *: *"\([^"]*\)".*/\1/p')
  [ -n "$out" ] && [ -n "$digital" ] || return 0
  [ "$out $digital" = "$cur_out $cur_digital" ] && return 0
  [ ! -e "$PT_RUN/stopping" ] || return 0
  echo "$1 $out $digital" > "$PT_OUT.reread" && mv -f "$PT_OUT.reread" "$PT_OUT" &&
    w25_log "sound output read again: $out $digital (the subscription said $cur_out $cur_digital)"
  [ "$out" = "$cur_out" ] || w25_rx_output "$out"
  return 0
}
w25_pt_reread_loop() {
  while w25_pt_wanted && [ ! -e "$PT_RUN/stopping" ]; do
    sleep 5
    w25_pt_reread "$1"
    w25_hdmi_dts_sync look
    w25_hdmi_pending
  done
}
w25_pt_watch() {
  read -r WPID _ < /proc/self/stat
  echo "$WPID" > "$PT_PID"
  trap 'rm -f "$PT_OUT" "$PT_PID"' EXIT
  trap 'exit 0' INT TERM HUP
  # w25_pt_stop kills these followers and their luna-send with the watcher.
  w25_rx_follow &
  w25_pt_reread_loop "$WPID" &
  while w25_pt_wanted && [ ! -e "$PT_RUN/stopping" ]; do
    luna-send -i luna://com.webos.settingsservice/getSystemSettings \
      '{"category":"sound","keys":["soundOutput","soundOutputDigital"],"subscribe":true}' \
      </dev/null 2>/dev/null | {
      out=
      digital=
      rx_last=
      while read -r line; do
        w25_pt_wanted && [ ! -e "$PT_RUN/stopping" ] || break
        v=$(echo "$line" | sed -n 's/.*"soundOutput" *: *"\([^"]*\)".*/\1/p')
        [ -n "$v" ] && out=$v
        v=$(echo "$line" | sed -n 's/.*"soundOutputDigital" *: *"\([^"]*\)".*/\1/p')
        [ -n "$v" ] && digital=$v
        [ -n "$out" ] && [ -n "$digital" ] || continue
        echo "$WPID $out $digital" > "$PT_OUT.tmp" && mv -f "$PT_OUT.tmp" "$PT_OUT"
        w25_hdmi_dts_sync
        [ "$out" = "$rx_last" ] || { rx_last=$out; w25_rx_output "$out"; }
        [ ! -e "$PT_RUN/stopping" ] || { rm -f "$PT_OUT"; break; }
      done
    }
    # the subscription ended: decode until it is back
    rm -f "$PT_OUT"
    sleep 5
  done
  rm -f "$PT_OUT" "$PT_PID"
}
w25_native_es() {
  [ "$1" = 90dba3ef32704ce4096bf1e6045d2879d0c2192d507bc04d1e8e98437f420a43 ] &&
    [ "$(uname -r)" = 5.4.268-329.ptl4tv.5 ] &&
    [ "$(w25_product_id)" = OLED42C27LA ] &&
    [ "$(cat /etc/starfish-release)" = 'Rockhopper release 10.3.1-3006 (ponytail-papikonda)' ]
}
w25_pt_start() {
  w25_pt_wanted || return 0
  mkdir -p "$PT_RUN"
  # dtsdec reads this marker instead of hashing LG's sink on every stream.
  rm -f "$PT_RUN/sink-ok" "$PT_RUN/native-es"
  SINK=/usr/lib/gstreamer-1.0/libgstlgaudiosink.so
  SINK_SHA=$(sha256sum "$SINK" 2>/dev/null || busybox sha256sum "$SINK" 2>/dev/null)
  if w25_pt_sink_verified "${SINK_SHA%% *}"; then
    : > "$PT_RUN/sink-ok"
    if w25_native_es "${SINK_SHA%% *}"; then : > "$PT_RUN/native-es"; fi
  elif [ -n "${SINK_SHA%% *}" ] && [ -f "$PT_SINK_TRY" ]; then
    : > "$PT_RUN/sink-ok"
    w25_log "HD tried anyway: untested LG sink build (${SINK_SHA%% *}), the user pressed Try anyway"
  else
    w25_log "HD refused: untested LG sink build (${SINK_SHA%% *}); DTS core/decode remains available"
  fi
  P=$(cat "$PT_PID" 2>/dev/null)
  [ -n "$P" ] && [ -d "/proc/$P" ] && return 0
  rm -f "$PT_RUN/stopping"
  ( w25_pt_watch ) </dev/null >/dev/null 2>&1 &
}
# --- App DTS opt-in (tv.model.edidType) -----------------------------------------
# Stremio and Kodi read tv.model.edidType and hide DTS tracks unless it mentions
# dts. It is a separate opt-in from Enable because edidType also feeds the EDID
# the TV advertises over eARC and gates DTS on its HDMI inputs.
#
# configd's setConfigs changes the live value. Root may call it (the app's own
# service identity may not) and nothing restarts: measured on a C5, configd,
# audiooutputd, arccontroller and audiod kept their pids. configd records the
# value as a user override in $CFG_USER and applies it again at every boot. Apps up to 2.7.64
# restarted configd instead, which could leave the TV without sound, volume or
# Home keys until the next restart.
#
# It has to stay saved while the switch is on: LG's web app manager reads it once, as it
# starts, so an app that asks the web engine (Plex) never sees a value set later in the boot
# (gates 90 to 104, issue #134). Off, Remove, a refused start and the guard put the factory
# value back.
#
# luna-send prints its reply only to a terminal; script(1) gives it one.
w25_edid_get() {
  w25_luna luna://com.webos.service.config/getConfigs '{"configNames":["tv.model.edidType"]}' |
    sed -n 's/.*"tv.model.edidType":"\([^"]*\)".*/\1/p' | head -n1
}
# Success is the value reading back, not the call's own returnValue.
w25_edid_set() {
  w25_luna luna://com.webos.service.config/setConfigs "{\"configs\":{\"tv.model.edidType\":\"$1\"}}" >/dev/null
  [ "$(w25_edid_get)" = "$1" ]
}
# The factory value, which Off restores.
w25_edid_stock() { grep -o '"edidType":"[^"]*"' "$LLS" 2>/dev/null | head -n1 | sed 's/.*:"//; s/"$//'; }
# configd reads $CFG_USER only at boot.
w25_edid_saved() {
  case $(w25_edid_stock) in ''|*dts*) return 1 ;; esac
  grep -q '"edidType" *: *"[^"]*dts' "$CFG_USER" 2>/dev/null
}
# $1: the live value, which gates 90 to 104 took out of the file. Setting it again would
# make every HDMI input reconnect. In a file that doesn't name it, the next boot saves it.
w25_edid_save() {
  w25_edid_saved && return 0
  if [ ! -s "$CFG_USER" ]; then
    ( umask 077; echo "{\"com.webos.service.config\":{\"usrDefined\":[\"tv.model.edidType\"]},\"tv.model\":{\"edidType\":\"$1\"}}" > "$CFG_USER" )
  else
    w25_edid_write "$1"
  fi
  sync
}
w25_edid_write() {
  sed "s/\(\"edidType\" *: *\)\"[^\"]*\"/\1\"$1\"/" "$CFG_USER" > "$CFG_USER.dts25" && cat "$CFG_USER.dts25" > "$CFG_USER"
  rm -f "$CFG_USER.dts25"
}
# Dropped when edidType is all it holds; next to other values it gets the factory value.
w25_edid_unsave() {
  STOCK=$(w25_edid_stock)
  [ -n "$STOCK" ] || return 0
  if tr -d ' \t\n' < "$CFG_USER" 2>/dev/null | grep -q '^{"com.webos.service.config":{"usrDefined":\["tv.model.edidType"\]},"tv.model":{"edidType":"[^"]*"}}$'; then
    rm -f "$CFG_USER"
  elif grep -q '"edidType" *: *"[^"]*dts' "$CFG_USER" 2>/dev/null; then
    w25_edid_write "$STOCK"
  fi
  sync
}
# Every outcome ends here, so none of them is silent: the boot log, a history
# that survives reboots (last 50 lines), the line the app shows, and a toast.
# $2 goes into the toast's JSON, so it must not contain a double quote.
w25_appdts_report() {
  w25_log "app-dts: $1: $2"
  echo "$(date +%s) $1 $2" > "$APPDTS_LAST" 2>/dev/null
  { tail -n 49 "$APPDTS_HIST" 2>/dev/null; echo "$(date '+%Y-%m-%d %H:%M:%S') $1 $2"; } > "$APPDTS_HIST.tmp" 2>/dev/null &&
    mv -f "$APPDTS_HIST.tmp" "$APPDTS_HIST" 2>/dev/null
  [ -n "${APPDTS_QUIET:-}" ] || toast "DTS Enabler: $2"
}

# eim builds every HDMI input's EDID from edidType too, so with the opt-in on,
# devices on those inputs were told the TV takes DTS, which it cannot play from
# HDMI (measured on a C5: a streamer sent DTS 5.1 and the TV stayed silent).
# libedidaudio.so makes eim build them from the edidType without "+dts". eim's
# unit reads $EIM_ENV, whose LD_PRELOAD replaces the unit's own, so LG's preload
# is listed again. $EIM_ENV links to a file in W25_HOME, so eim has the hook from boot
# and loses it with the app (the unit ignores a missing file). Changing it
# needs an eim restart (w25_eim_restart), which restarts arccontroller too on webOS 25.
EIM_ENV=/var/systemd/system/env/eim.env
EIM_UNIT=/etc/systemd/system/eim.service
MYEDID=$W25_HOME/dts25/libedidaudio.so
EDID_STATE=/run/dts25/edidaudio
ARC_ENV=/var/systemd/system/env/arccontroller.env
# $1: the env file LG's unit reads, $2: its line.
w25_env_on() {
  echo "$2" > "$W25_HOME/dts25/${1##*/}" && mkdir -p "${1%/*}" && ln -sfn "$W25_HOME/dts25/${1##*/}" "$1"
}
# Ours: a link into a folder of ours, dangling or not, or from releases up to 2.113 a
# plain file that names our library ($2).
w25_env_ours() {
  case $(readlink "$1" 2>/dev/null) in */dts25/"${1##*/}") return 0 ;; esac
  grep -q "$2" "$1" 2>/dev/null
}
w25_eim_hooked() { grep -q libedidaudio "/proc/$(pidof eim | cut -d' ' -f1)/maps" 2>/dev/null; }
# An update replaced the library under a running eim, which still has the old one.
w25_eim_stale() { grep -q 'libedidaudio.so (deleted)' "/proc/$(pidof eim | cut -d' ' -f1)/maps" 2>/dev/null; }
w25_eim_env() {
  LGPRE=$(sed -n 's/^Environment=LD_PRELOAD=\$LD_PRELOAD://p' "$EIM_UNIT" 2>/dev/null | head -n1)
  # A G5 on webOS 26 (43.21.77) has LG's unit but not its env folder.
  w25_env_on "$EIM_ENV" "LD_PRELOAD=$MYEDID${LGPRE:+:$LGPRE}"
}
# A new eim doesn't know the eARC receiver's sound list. LG's HDMI service
# (extinput-integration) gave it to the old one and doesn't send the same list twice, so
# devices were offered stereo PCM until the TV restarted (seen on a C5 on 33.31.68). That
# service still tells what it gave each input: ctrlType 2 is an eARC receiver's list. Those
# inputs get it again with LG's own call, once eim is back on the bus.
w25_eim_restart() {
  systemctl restart eim
  i=0
  while [ "$i" -lt 20 ]; do
    hdmi_lists=$(w25_luna luna://com.webos.service.extinputs.hdmi/getProperties '{"property":"edidInfo"}' </dev/null |
      tr '{' '\n' | grep '"ctrlType" *: *2 *[,}]' | grep '"sads" *: *"[0-9a-fA-F]')
    [ -n "$hdmi_lists" ] || return 0
    if echo "$hdmi_lists" | while read -r hdmi_l; do
      hdmi_n=$(echo "$hdmi_l" | sed -n 's/.*"inputPort" *: *\([1-4]\).*/\1/p')
      hdmi_sads=$(echo "$hdmi_l" | sed -n 's/.*"sads" *: *"\([0-9a-fA-F]*\)".*/\1/p')
      hdmi_sadb=$(echo "$hdmi_l" | sed -n 's/.*"sadb" *: *"\([0-9a-fA-F]*\)".*/\1/p')
      hdmi_has=true
      [ -n "$hdmi_sadb" ] || hdmi_has=false
      w25_luna luna://com.webos.service.eim/updateEdid "{\"id\":\"HDMI_$hdmi_n\",\"values\":\"{\\\"hpd_reset\\\":true,\\\"is_earc\\\":true,\\\"earc_audio\\\":\\\"$hdmi_sads\\\",\\\"earc_speaker_allocation\\\":\\\"$hdmi_sadb\\\",\\\"is_earc_speaker_allocation\\\":$hdmi_has}\"}" </dev/null |
        grep -q '"returnValue" *: *true' || exit 1
    done; then
      w25_log "app-dts: HDMI inputs have the eARC receiver's sound list again"
      return 0
    fi
    i=$((i + 1))
    sleep 1
  done
  w25_log "app-dts: WARN the HDMI inputs did not get the eARC receiver's sound list back"
}
w25_hdmi_hook_on() {
  [ -f "$MYEDID" ] || return 1
  if [ -e "$EIM_ENV" ] && ! w25_env_ours "$EIM_ENV" libedidaudio; then
    w25_log "app-dts: $EIM_ENV is not ours, left alone"
    return 1
  fi
  w25_eim_env || return 1
  if ! w25_eim_hooked || w25_eim_stale; then
    rm -f "$EDID_STATE"
    w25_eim_restart
  fi
  # The hook writes its verdict the first time eim builds an EDID.
  i=0
  while [ ! -s "$EDID_STATE" ] && [ "$i" -lt 15 ]; do i=$((i + 1)); sleep 1; done
  w25_log "app-dts: HDMI EDID hook: $(cat "$EDID_STATE" 2>/dev/null || echo 'no verdict')"
  grep -q '^remap' "$EDID_STATE" 2>/dev/null
}
# Both switches need the hook, so each caller has turned its own off first.
w25_hdmi_hook_off() {
  [ ! -f "$HDMI_DTS_FLAG" ] || return 0
  w25_env_ours "$EIM_ENV" libedidaudio || return 0
  rm -f "$EIM_ENV" "$W25_HOME/dts25/eim.env"
  if w25_eim_hooked; then w25_eim_restart; fi
  return 0
}
# Appended to the "on" message when the HDMI inputs could not be kept DTS-free.
HDMI_NOTE=" HDMI devices are still told the TV takes DTS: if one goes silent, set its audio output to Dolby Digital Plus or PCM."

# The value to advertise for a stock edidType, or nothing when there is no safe one.
# Only strings LG's own code knows are used: libextinput-service lists TrueHD,
# TrueHD+dts and ac3+dts. A UR7500 reports ac3, not TrueHD.
w25_appdts_target() {
  case "$1" in
    TrueHD) echo "TrueHD+dts" ;;
    ac3) echo "ac3+dts" ;;
  esac
}
w25_appdts_apply() {
  [ -n "${W25_NO_APPDTS:-}" ] && return 0
  [ -f "$APPDTS_FLAG" ] || return 0
  CUR=$(w25_edid_get)
  case $CUR in
    *dts*)
      NOTE=
      # A factory value with dts means LG says this TV plays DTS from HDMI, so
      # its inputs keep listing it. Only DTS we added is kept off them.
      case $(w25_edid_stock) in
        *dts*) w25_edid_unsave ;;
        *) w25_hdmi_hook_on || NOTE=$HDMI_NOTE; w25_edid_save "$CUR" ;;
      esac
      w25_appdts_report on "DTS tracks are on for apps.$NOTE"; return 0 ;;
  esac
  T=$(w25_appdts_target "$CUR")
  if [ -z "$T" ]; then
    w25_appdts_report failed "DTS tracks are off: this TV reports '${CUR:-nothing}', which has no known DTS form, so there was nothing to change."
    return 0
  fi
  # The hook goes in first, so the EDID eim rebuilds for "+dts" never lists DTS.
  NOTE=; w25_hdmi_hook_on || NOTE=$HDMI_NOTE
  if w25_edid_set "$T"; then
    if [ -n "${APPDTS_QUIET:-}" ]; then
      w25_appdts_report on "DTS tracks are on for apps. Reopen Stremio if it was already open. Plex needs a TV restart. Kodi 22 can't play DTS while this is on.$NOTE"
    else
      w25_appdts_report on "DTS tracks are on for apps.$NOTE"
    fi
  else
    w25_hdmi_hook_off
    w25_appdts_report failed "DTS tracks are off: the TV's settings service did not take the change."
  fi
}
w25_appdts_off() {
  # Apps up to 2.7.64 bound a patched copy over the factory file.
  w25_umount "$LLS"
  rm -f "$MYLLS" 2>/dev/null
  STOCK=$(w25_edid_stock)
  [ -n "$STOCK" ] || return 0
  [ "$(w25_edid_get)" = "$STOCK" ] || w25_edid_set "$STOCK" || return 0
  # Only once edidType is back, so the eim restart never builds a "+dts" EDID.
  w25_hdmi_hook_off
  # Setting it back leaves the factory value saved.
  w25_edid_unsave
  return 0
}
# The toggle's own report. w25_appdts_off has several quiet exits, so the outcome is
# read back from configd: without a line here the app kept showing the last "on".
w25_appdts_off_report() {
  CUR=$(w25_edid_get)
  if case $CUR in *dts*) [ "$CUR" = "$(w25_edid_stock)" ] ;; *) true ;; esac; then
    w25_appdts_report off "DTS tracks are off for apps."
  else
    w25_appdts_report failed "DTS tracks are still on: the TV's settings service did not take the change."
  fi
}
# What an install in another folder left outside it. Runs once ours is up, so an apply
# that fails leaves that install whole. Gates 90 to 104 didn't keep edidType saved.
w25_take_over() {
  if [ -n "${W25_NO_APPDTS:-}" ] && [ -f "$APPDTS_FLAG" ]; then
    case $(w25_edid_stock) in
      ''|*dts*) ;;
      *) CUR=$(w25_edid_get); case $CUR in *dts*) w25_edid_save "$CUR" ;; esac ;;
    esac
  fi
  if [ -f "$MYEDID" ] && w25_env_ours "$EIM_ENV" libedidaudio; then w25_eim_env; fi
  [ -f "$W25_HOME/dts25/libearcdtsx.so" ] && w25_env_ours "$ARC_ENV" libearcdtsx || return 0
  [ "$(readlink "$ARC_ENV")" != "$W25_HOME/dts25/arccontroller.env" ] || return 0
  w25_env_on "$ARC_ENV" "LD_PRELOAD=$W25_HOME/dts25/libearcdtsx.so" && systemctl restart arccontroller
}
w25_dtsx_off() {
  w25_env_ours "$ARC_ENV" libearcdtsx || return 0
  rm -f "$ARC_ENV"
  grep -q libearcdtsx "/proc/$(pidof arccontroller | cut -d' ' -f1)/maps" 2>/dev/null &&
    systemctl restart arccontroller
  return 0
}
# --- earc_route for DTS-HD passthrough (webos25/kmod/README.md) -----------------
# Loaded while the DTS-HD opt-in is on.
w25_kmod_hold() {
  : > "$KMOD_DIR/loading" || return 1
  sync
  sh "$KMOD_DIR/earc-route-load.sh" --dts-hd </dev/null >"$KMOD_OUT" 2>&1
  loaded=$?
  rm -f "$KMOD_DIR/loading" && sync
  return "$loaded"
}
# This hook runs before boot finishes (~30 s vs ~45 s on a C5); bounded at 180 s.
w25_wait_boot() {
  i=0
  while [ "$i" -lt 180 ]; do
    systemctl is-active bootmode-normal-boot-done.service >/dev/null 2>&1 && return 0
    i=$((i + 1)); sleep 1
  done
}
w25_kmod_start() {
  w25_module_wanted || return 0
  systemctl is-active --quiet "$KMOD_UNIT" && return 0
  WHY=$(w25_kmod_refusal)
  if [ -n "$WHY" ]; then
    w25_log "earc_route: not loaded ($WHY)"
    [ "$WHY" != crashed ] || ( w25_wait_boot
      toast "DTS Enabler: $([ -f "$HD_FLAG" ] && echo DTS-HD || echo "DTS from HDMI devices") is paused, the TV restarted while its kernel module was loading. Receivers get the DTS core. To retry, turn $([ -f "$HD_FLAG" ] && echo "Full DTS-HD" || echo it) off and on in the app."
    ) </dev/null >/dev/null 2>&1 &
    return 0
  fi
  mkdir -p /run/dts25 || return 1
  rm -f "$KMOD_OUT"
  # $1 is --no-block at boot, where waiting on a start job could deadlock.
  systemd-run -q --collect ${1:-} -u "$KMOD_UNIT" -p Type=oneshot -p RemainAfterExit=yes \
    -p TimeoutStartSec=30 -p TimeoutStopSec=15 -p "ExecStop=$(command -v rmmod) earc_route" \
    -E W25_KMOD=run /bin/sh "$INIT_SELF" </dev/null >/dev/null 2>&1
}
# W25_PT=start|stop: only start or stop the watcher, for the app's toggle, so
# turning passthrough on or off takes effect without a restart.
if [ -n "${W25_PT:-}" ]; then
  case $W25_PT in
    start) w25_pt_start; w25_kmod_start ;;
    stop) w25_pt_stop || exit 1; w25_kmod_stop || exit 1 ;;
  esac
  exit 0
fi
# W25_APPDTS=on|off: the app's "Show DTS tracks in apps" toggle, applied at once.
# On needs the marker the app has just written.
if [ -n "${W25_APPDTS:-}" ]; then
  APPDTS_QUIET=1
  case $W25_APPDTS in
    on) w25_appdts_apply ;;
    off) w25_appdts_off; w25_appdts_off_report ;;
  esac
  echo "EDIDTYPE=$(w25_edid_get)"
  exit 0
fi
# W25_HDMI_DTS=on|off: the app's switch for basic DTS from HDMI devices. On needs the
# marker the app has just written; the watcher does the rest once the module is loaded.
if [ -n "${W25_HDMI_DTS:-}" ]; then
  case $W25_HDMI_DTS in
    on)
      # The hook would take LG's own DTS off the inputs of a TV that lists it.
      case $(w25_edid_stock) in
        *dts*) echo "ERROR=This TV already tells HDMI devices that it takes DTS, so there is nothing to turn on." ;;
        *) w25_hdmi_hook_on || echo "ERROR=The TV's list of HDMI sound formats could not be changed." ;;
      esac ;;
    off)
      rm -f "$HDMI_DTS_FLAG"
      w25_hdmi_dts_set 0 0 now
      [ -f "$APPDTS_FLAG" ] || w25_hdmi_hook_off ;;
  esac
  exit 0
fi
if [ "${W25_KMOD:-}" = run ]; then
  w25_kmod_hold
  exit $?
fi
# W25_STAND_DOWN=1: revert to stock and exit. Deliberately a mode of its own
# rather than "just run the script and let it refuse": a mode cannot accidentally
# APPLY if the gate's inputs changed between the caller's preflight and this call.
if [ "${W25_STAND_DOWN:-0}" = 1 ]; then
  if w25_reg_is_ours; then WAS_OURS=1; else WAS_OURS=0; fi
  w25_stand_down || exit 1
  w25_log "stand-down requested by the installer (a registry of ours was live: $WAS_OURS)"
  echo "STOOD_DOWN=$WAS_OURS"
  exit 0
fi
# --- G) self-heal / self-unlink, evaluated FIRST -----------------------------
# TWO DIFFERENT FAULTS, TWO DIFFERENT ANSWERS. Deleting is only ever right when
# nobody owns this install any more; a merely incomplete install is recoverable,
# and destroying it would be worse than the hazard the guard exists for.
#
#   UNOWNED  the app dir is gone from BOTH install trees AND there is no CLI
#            marker -> nobody can manage these system-wide overrides any more.
#            Full heal: drop the binds, put a clean stock registry back, remove
#            our state, unlink ourselves.
#   INCOMPLETE (handled in the next block, not here) the install is still owned
#            but a CORE object is missing -> bind nothing, delete nothing, keep
#            the hook, and repair the registry if a stale one of ours is live.
#
# This is for files in /var/lib/webosbrew, from a release up to 2.113. In the app's own
# folder they go with the app, and w25_guard does this while the TV is still on.
APPDIR_DEV=/media/developer/apps/usr/palm/applications/io.github.josippapez.dtsenabler
APPDIR_SYS=/usr/palm/applications/io.github.josippapez.dtsenabler
CLI_MARKER=$W25_HOME/dts25/.cli-install
w25_unowned() {
  HEAL_WHY=
  if [ ! -d "$APPDIR_DEV" ] && [ ! -d "$APPDIR_SYS" ] && [ ! -f "$CLI_MARKER" ]; then
    HEAL_WHY="the DTS Enabler app is gone and this was not a CLI install"
    return 0
  fi
  return 1
}
# LG's registry goes back FIRST, and our plugins are deleted only once that worked: a
# registry that names missing plugins broke other apps' audio on a real C5 (2026-07-23).
# On failure keep the files and the hook, and let the next boot try again.
w25_self_heal() {
  w25_log "SELF-HEAL: $HEAL_WHY -- reverting every override"
  w25_pt_stop_soft
  w25_kmod_stop_soft
  w25_drop_binds
  if { w25_plugin_binds_present || w25_reg_is_ours; } && ! w25_stock_registry; then
    w25_log "SELF-HEAL DEFERRED: LG's registry could not be rebuilt, so our plugins and the boot hook are KEPT (deleting them now would leave the live registry pointing at missing plugins). Retrying at the next boot."
    toast "DTS Enabler cleanup deferred: the TV was too busy to rebuild its plugin list. It will finish at the next restart."
    return 1
  fi
  w25_refresh_media_workers
  # What the app's switches changed outside our folders, which nothing else undoes
  # once the app is gone. Detached like the apply: this runs before configd is up.
  if [ -f "$APPDTS_FLAG" ] || w25_env_ours "$EIM_ENV" libedidaudio || w25_edid_saved; then
    rm -f "$HDMI_DTS_FLAG"
    ( w25_wait_boot; w25_appdts_off ) </dev/null >/dev/null 2>&1 &
  fi
  w25_dtsx_off
  for d in "$W25_HOME/dts25" "$W25_HOME/truehd" "$W25_HOME/demux25" "$W25_HOME/fel25" "$W25_HOME/hi10dec"; do
    [ -d "$d" ] && rm -rf "$d"
  done
  rm -f "$FEL_LIVE" "$HI10_LIVE" "$P7_DV" "$P7_OWN" "$P7_STATE" "$HOOK" /run/dts25/home
  toast "DTS Enabler is gone: DTS/TrueHD overrides reverted and the boot hook removed."
  return 0
}
# Every refused start: apps aren't told about DTS that can't play. The switch stays on, so
# the next good start tells them again.
w25_refuse() {
  w25_stand_down
  [ -z "${W25_NO_APPDTS:-}" ] && w25_edid_saved || return 0
  ( w25_wait_boot; w25_appdts_off ) </dev/null >/dev/null 2>&1 &
}
# One compound command on purpose: the shell has finished parsing the whole
# `if` (and both function bodies) before w25_self_heal deletes the directory
# this very script is running from, so there is nothing left to read afterwards.
if w25_unowned; then
  if w25_self_heal; then echo "HEALED=$HEAL_WHY"; else echo "HEAL_DEFERRED=$HEAL_WHY"; fi
  exit 0
fi
# The app was removed while the TV is on: our binds still work, but the libraries they load
# are gone, so other apps would lose their sound until a restart. The applications folder
# is checked too, because at shutdown the whole partition goes. An update keeps installed/;
# the installer check covers one that moves the folder aside for longer than two looks.
w25_guard() {
  read -r P _ < /proc/self/stat
  echo "$P" > "$GUARD_PID"
  while sleep 5; do
    if [ -e "$INIT_SELF" ] || [ ! -d "${W25_HOME%/*/installed}" ]; then GUARD_GONE=0; continue; fi
    ! pidof ApplicationInstallerUtility opkg >/dev/null 2>&1 || continue
    GUARD_GONE=$((GUARD_GONE + 1))
    [ "$GUARD_GONE" -ge 2 ] || continue
    HEAL_WHY="the DTS Enabler app was removed"
    w25_self_heal
    break
  done
  rm -f "$GUARD_PID"
}
w25_guard_start() {
  w25_guard_stop
  case $W25_HOME in */installed) ;; *) return 0 ;; esac
  GUARD_GONE=0
  ( w25_guard ) </dev/null >/dev/null 2>&1 &
}
# --- G1) let the app's service call the Homebrew Channel ---------------------
# webOS 11 only lets a client call luna://org.webosbrew.hbchannel.service/exec
# with the org.webosbrew.hbchannel.service.group group; "public" no longer covers
# it (it still does on 10.3.1). The app installer writes our service's client
# permissions with "public" only, whatever the package asks for, and writes them
# again on every app install or update -- so every app call fails with "Message
# not processed" until the group is added back. Re-checked on every run for that
# reason. Only the one shape the installer is known to write is edited.
HB_GROUP=org.webosbrew.hbchannel.service.group
HB_PERM=/var/luna-service2-dev/client-permissions.d/io.github.josippapez.dtsenabler.service.service.json
w25_hb_permission() {
  [ -f "$HB_PERM" ] || return 0
  grep -q "$HB_GROUP" "$HB_PERM" 2>/dev/null && return 0
  if ! grep -Eqx '\{"io\.github\.josippapez\.dtsenabler\.service\*":\[[^]]*\]\}' "$HB_PERM" 2>/dev/null; then
    w25_log "hb-permission: unexpected format in $HB_PERM; left as is"
    return 0
  fi
  sed -i "s/\]}\$/,\"$HB_GROUP\"]}/" "$HB_PERM" 2>/dev/null
  if grep -q "$HB_GROUP" "$HB_PERM" 2>/dev/null; then
    /usr/sbin/ls-control scan-services >/dev/null 2>&1
    w25_log "hb-permission: added $HB_GROUP to the app service's client permissions"
  else
    w25_log "hb-permission: could not add $HB_GROUP to $HB_PERM"
  fi
}
w25_hb_permission
# --- G2) owned, but the CORE payload is incomplete ---------------------------
# Recoverable, so nothing is deleted and the hook stays: re-opening the app or
# re-running install.sh restages the payload and the next boot applies normally.
# What DOES need repairing is the media registry: one that names our plugins while they
# are gone broke media-pipeline app audio on a real C5 (2026-07-23). Only the demuxers are
# optional; missing those is a normal MKV-only install, not a fault.
if ! w25_core_staged; then
  w25_log "REFUSED: core payload incomplete (dtsdec present=$([ -f "$MYDTS" ] && echo 1 || echo 0), libav present=$([ -f "$MYLIBAV" ] && echo 1 || echo 0), adecswitch present=$([ -f "$MYSWITCH" ] && echo 1 || echo 0)); binding nothing, install left intact"
  w25_refuse
  toast "DTS Enabler: the installed files are incomplete, so nothing was applied. Re-open DTS Enabler (or re-run install.sh) to repair."
  echo "REFUSED=payload"
  echo "REASON=the staged DTS/TrueHD core payload is incomplete; nothing was bound and nothing was removed"
  exit 0
fi
# --- measure the pristine stock fingerprints (read-only) --------------------
w25_measure
# --- GATE 0) firmware-update / ABI guard ------------------------------------
if ! w25_gst_ok; then
  w25_log "ABORT: GStreamer '$GST_MM_NOW' != expected $EXPECT_GST (firmware update?); standing down"
  # The likeliest refusal in the wild, and the one where leaving a registry of
  # ours live would be worst: our plugins may not even exist any more after a
  # major firmware change. w25_stand_down handles that -- it rebuilds from LG's
  # plugin directories only.
  w25_refuse
  toast "DTS/TrueHD paused: TV firmware changed (GStreamer $GST_MM_NOW). Re-open DTS Enabler to update."
  echo "REFUSED=drift"
  echo "REASON=GStreamer $GST_MM_NOW is not the $EXPECT_GST this payload was built for; a firmware update changed the plugin ABI"
  exit 0
fi
# --- GATE 1) identity -------------------------------------------------------
w25_verdict
case "$VERDICT" in
  verified|forced) w25_log "gate: $VERDICT -- $REASON${LABEL:+ [$LABEL]}" ;;
  drift)
    w25_log "REFUSED: drift -- $REASON"
    w25_refuse
    toast "DTS/TrueHD stopped: this TV changed since it was last verified, so nothing was applied. In DTS Enabler, press Remove from TV, then Turn on."
    echo "REFUSED=drift"
    echo "REASON=$REASON"
    exit 0 ;;
  *)
    w25_log "REFUSED: $VERDICT -- $REASON"
    w25_refuse
    toast "DTS Enabler: this TV is not on the verified list, so nothing was changed. Open DTS Enabler to try anyway."
    echo "REFUSED=$VERDICT"
    echo "REASON=$REASON"
    exit 0 ;;
esac
# --- GATE 2a) loader resolution ---------------------------------------------
if ! w25_loader_ok; then
  w25_log "REFUSED: loader -- $LOADER_MISS"
  w25_refuse
  toast "DTS Enabler: the payload cannot load on this TV ($LOADER_MISS); nothing was changed."
  echo "REFUSED=loader"
  echo "REASON=$LOADER_MISS"
  exit 0
fi
# --- LG's registry on disk first --------------------------------------------
if ! w25_disk_registry; then
  w25_log "REFUSED: LG's plugin registry could not be put back on disk"
  w25_refuse
  toast "DTS Enabler could not put LG's plugin list back, so nothing was applied. Restart the TV, then open the app and press Apply or Turn on."
  echo "REFUSED=pipeline"
  echo "REASON=LG's plugin registry could not be put back on disk. Restart the TV, then try again"
  exit 0
fi
# --- record the pristine fingerprints before anything of ours is bound ------
case "$VERDICT" in
  verified) FP_FORCED=$(w25_fp_get forced); [ -n "$FP_FORCED" ] || FP_FORCED=0; w25_fp_write 1 "$FP_FORCED" ;;
  *)        w25_fp_write 0 1 ;;
esac
# --- APPLY 1) codec-capability override (adds TRUEHD/MLP so umediaserver allocates a decoder resource)
[ -f "$MYCFG" ] && ! grep -q " $CFG " /proc/mounts 2>/dev/null && mount -n --bind "$MYCFG" "$CFG" 2>>$LOG
# --- APPLY 2) replace LG.s truehd-less libav with ours (has avdec_truehd/avdec_mlp)
[ -f "$MYLIBAV" ] && ! grep -q " $LGLIBAV " /proc/mounts 2>/dev/null && mount -n --bind -o ro "$MYLIBAV" "$LGLIBAV" 2>>$LOG
# --- APPLY 2b) gstcool.conf: give avdec_truehd a high SW rank so LG autoplugs it (not the HW path)
[ -f "$MYGC" ] && ! grep -q " $GC " /proc/mounts 2>/dev/null && mount -n --bind "$MYGC" "$GC" 2>>$LOG
# --- APPLY 2d) OPT-IN: tell apps this TV accepts DTS (tv.model.edidType) -------
#     Detached, after boot has finished: this hook runs ~30s in, while
#     bootmode-normal-boot-done only goes active at ~45s (measured on a C5).
#     Bounded, and it applies anyway if the signal never arrives. Started once the
#     rest is up: a refused apply can't play DTS, so apps are not told it can.
w25_appdts_start() {
  [ -z "${W25_NO_APPDTS:-}" ] && [ -f "$APPDTS_FLAG" ] || return 0
  ( w25_wait_boot; w25_appdts_apply ) </dev/null >/dev/null 2>&1 &
}
w25_pt_stop_soft
w25_pt_start
w25_kmod_start --no-block
# --- APPLY 2c) container demuxers with DTS re-enabled (mp4/ts/m2ts DTS -> audio/x-dts).
#         Patched isomp4/mpegtsdemux/mpegpsdemux default dts_support=TRUE; patched matroska
#         signals Dolby Vision profile 7. Bound BEFORE the regen below so the
#         registry picks them up at their normal path.
rm -f "$P7_DV"
[ -f "$MYISO" ] && ! grep -q " $LGISO " /proc/mounts 2>/dev/null && mount -n --bind -o ro "$MYISO" "$LGISO" 2>>$LOG
[ -f "$MYTSD" ] && ! grep -q " $LGTSD " /proc/mounts 2>/dev/null && mount -n --bind -o ro "$MYTSD" "$LGTSD" 2>>$LOG
[ -f "$MYMKV" ] && ! grep -q " $LGMKV " /proc/mounts 2>/dev/null && mount -n --bind -o ro "$MYMKV" "$LGMKV" 2>>$LOG
[ -f "$MYPSD" ] && [ -f "$LGPSD" ] && ! grep -q " $LGPSD " /proc/mounts 2>/dev/null && mount -n --bind -o ro "$MYPSD" "$LGPSD" 2>>$LOG
# Bind the optional parser before the registry scan so it is available on the
# first playback. Normalize the metadata in the parser as each stream starts.
if w25_p7_parser_ready; then
  if [ "$(w25_bound "$LGPARSE")" = 0 ]; then
    mount -n --bind -o ro "$MYPARSE" "$LGPARSE" 2>>$LOG || w25_log "P7 parser bind failed; using the stock parser"
  fi
elif [ "$(w25_bound "$LGPARSE")" = 1 ] && ! w25_umount "$LGPARSE"; then
  w25_refuse
  echo "REFUSED=pipeline"
  echo "REASON=could not detach the inactive P7 parser override"
  exit 0
fi
# Full Dolby Vision needs our profile 7 parser and a decoder that takes the second layer.
# Sets FEL_ON and, when off, FEL_WHY. A rename, so a player keeps the bytes it mapped.
w25_fel_prepare() {
  FEL_ON=0
  FEL_WHY='not switched on'
  w25_fel_drop
  w25_fel_wanted || return 0
  FEL_BOARD=
  [ "$P7_KIND" != base ] || FEL_BOARD=$(nyx-cmd DeviceInfo query hardware_id 2>/dev/null | head -n1)
  if [ "$(w25_bound "$LGPARSE")" != 1 ]; then FEL_WHY='our Profile 7 parser is not bound'
  elif [ ! -s "$MYFEL" ]; then FEL_WHY="$MYFEL is not installed"
  # Realtek: only the boards whose chip can be told to make room for a second layer in 4K, read in the
  # firmware of the B4 (W24H) and B5 (W25H). The B6's (W26H) can't be read. On the A2, B2 and B3 (W22H,
  # W23H) the room is fixed and too small, and the decoder writes over other memory.
  elif [ "$P7_KIND" = base ] && ! case "$FEL_BOARD" in *_W2[456]H_*) true ;; *) false ;; esac; then
    FEL_WHY="a second layer in 4K isn't known to fit this TV's video chip (${FEL_BOARD:-board unknown})"
  # Realtek's decoder finds the second layer by itself (felshvc_set_realtek () in src/felshvc.h).
  elif [ "$P7_KIND" != base ] && ! grep -q shvc-layer "$LXVDEC" 2>/dev/null; then FEL_WHY="this TV's video decoder takes no second layer"
  elif mkdir -p "$FEL_DIR" && cp -f "$MYFEL" "$FEL_DIR/libgstdovifel.so.new" && mv -f "$FEL_DIR/libgstdovifel.so.new" "$FEL_DIR/libgstdovifel.so"; then FEL_ON=1
  else w25_fel_drop; FEL_WHY="$MYFEL could not be copied"
  fi
  return 0
}
w25_fel_prepare
# The same for 10-bit H.264: HI10_ON, or HI10_WHY.
w25_hi10_prepare() {
  HI10_ON=0
  HI10_WHY='not switched on'
  w25_hi10_drop
  w25_hi10_wanted || return 0
  if [ ! -s "$MYHI10" ]; then HI10_WHY="$MYHI10 is not installed"
  elif ! w25_hi10_fits "$MYHI10"; then HI10_WHY="this TV's video sink is not the one it was made for"
  elif mkdir -p "$HI10_DIR" && cp -f "$MYHI10" "$HI10_DIR/libgsthi10dec.so.new" && mv -f "$HI10_DIR/libgsthi10dec.so.new" "$HI10_DIR/libgsthi10dec.so"; then HI10_ON=1
  else w25_hi10_drop; HI10_WHY="$MYHI10 could not be copied"
  fi
  return 0
}
w25_hi10_prepare
# --- APPLY 3) generate a media registry (fresh) with dtsdec + our libav, then bind it over LG's.
#    Bounded by `timeout` and scanned in-process (GST_REGISTRY_FORK=no) so a hang can't trip HBC
#    failsafe and no gst-plugin-scanner child lingers past the timeout.
w25_scan_registry() {
  rm -f "$REG_NEW" 2>>"$LOG" || { REG_MISS='could not clear the temporary registry cache'; return 1; }
  LD_LIBRARY_PATH="$W25_HOME/truehd/libs" \
  GST_REGISTRY_1_0="$REG_NEW" \
  GST_PLUGIN_PATH_1_0="$(w25_gst_path):$W25_HOME/dts25$([ "${FEL_ON:-0}" != 1 ] || echo ":$FEL_DIR")$([ "${HI10_ON:-0}" != 1 ] || echo ":$HI10_DIR")" \
  GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=yes timeout 30 /usr/bin/gst-inspect-1.0 >/dev/null 2>>"$LOG" ||
    { REG_MISS='fresh registry scan failed'; return 1; }
  # Without a valid cache, GStreamer can rescan despite GST_REGISTRY_UPDATE=no.
  [ -s "$REG_NEW" ] || { REG_MISS='fresh registry scan produced no cache'; return 1; }
}
# --- GATE 2b) post-bind pipeline proof, then commit: ours goes over the media
#         registry only if the regen survived the binds with all required
#         elements intact. Otherwise drop our own binds -- that is what turns "the
#         override did not match" from a broken media pipeline into a no-op.
w25_prove_registry() {
  REG_P7_MISS=0
  w25_scan_registry && w25_reg_has_all "$REG_NEW" && return 0
  # The opt-in plugins are the most optional parts: any failure with one in the scan is retried
  # without it first, so DTS, TrueHD and profile 7 never depend on them.
  if [ "${HI10_ON:-0}" = 1 ]; then
    HI10_ON=0
    HI10_WHY="the registry failed with it ($REG_MISS)"
    w25_log "10-bit H.264 removed: $HI10_WHY; rescanning without it"
    w25_hi10_drop
    REG_P7_MISS=0
    w25_scan_registry && w25_reg_has_all "$REG_NEW" && return 0
  fi
  if [ "${FEL_ON:-0}" = 1 ]; then
    FEL_ON=0
    FEL_WHY="the registry failed with it ($REG_MISS)"
    w25_log "FEL removed: $FEL_WHY; rescanning without it"
    w25_fel_drop
    REG_P7_MISS=0
    w25_scan_registry && w25_reg_has_all "$REG_NEW" && return 0
  fi
  # Only a failed factory from the optional parser can trigger a stock rescan.
  [ "$REG_P7_MISS" = 1 ] && w25_umount "$LGPARSE" && [ "$(w25_bound "$LGPARSE")" = 0 ] || return 1
  P7_WHY="the registry failed with our parser ($REG_MISS)"
  w25_log "P7 parser removed after registry proof failed ($REG_MISS); rescanning with the stock parser"
  w25_scan_registry && w25_reg_has_all "$REG_NEW"
}
# LG's players run as other users, so it must be readable. A rename, because a player may
# still be reading the old one.
w25_bind_registry() {
  chmod 644 "$REG_NEW" && w25_umount "$REG" && mv -f "$REG_NEW" "$REG_LIVE" && mount -n --bind "$REG_LIVE" "$REG"
}
if w25_prove_registry; then
  if w25_bind_registry 2>>"$LOG"; then
    echo "registry updated (dtsdec+avdec_truehd+adecswitch+qtdemux+tsdemux+matroskademux)" >>"$LOG"
    w25_refresh_media_workers
    if [ "$(w25_bound "$LGPARSE")" = 1 ] && mkdir -p "${P7_DV%/*}" && : > "$P7_DV"; then
      P7_WHY=
      w25_log "P7 plays as Dolby Vision through our parser$([ ! -s "$P7_OWN" ] || echo ", RPU converted without LG's library ($(cat "$P7_OWN"))")"
    else
      w25_log "P7 plays as HDR10: our parser is not bound"
    fi
    echo "$P7_KIND $P7_WHY" > "$P7_STATE"
    if [ "${FEL_ON:-0}" = 1 ] && mkdir -p "${FEL_LIVE%/*}" && : > "$FEL_LIVE"; then
      w25_log "FEL on: profile 7 films use their enhancement layer"
    else
      w25_log "FEL off: ${FEL_WHY:-not switched on}"
    fi
    if [ "${HI10_ON:-0}" = 1 ] && mkdir -p "${HI10_LIVE%/*}" && : > "$HI10_LIVE"; then
      w25_log "10-bit H.264 on: the processor decodes it"
    else
      w25_log "10-bit H.264 off: ${HI10_WHY:-not switched on}"
    fi
    w25_take_over
    w25_appdts_start
    if [ -f "$HDMI_DTS_FLAG" ]; then ( w25_wait_boot; w25_hdmi_hook_on ) </dev/null >/dev/null 2>&1 & fi
    w25_guard_start
    echo "APPLIED=$VERDICT"
    exit 0
  fi
  REG_FAILURE="could not mount the regenerated plugin registry"
else
  REG_FAILURE="the regenerated plugin registry failed validation ($REG_MISS)"
fi
w25_log "REFUSED: $REG_FAILURE. Standing down."
w25_refuse
toast "DTS Enabler could not apply the overrides ($REG_FAILURE)."
echo "REFUSED=pipeline"
echo "REASON=$REG_FAILURE"
exit 0
