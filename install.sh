#!/bin/bash
# DTS playback restoration installer for LG webOS TVs (OLED CX and compatible).
# Copyright (c) 2022-2025 Pete Batard <pete@akeo.ie>
# See https://github.com/RootMyTV/RootMyTV.github.io/issues/72#issuecomment-1343204028
set -u

# --- Locate this script's directory (works on busybox ash and webOS bash) ---
LAST_COMMAND="${_:-}"  # IMPORTANT: this must be the first command in the script
ps_output="$(ps -o pid,comm | grep -Fw $$)"
for cs in $ps_output; do
  CURRENT_SHELL=$cs
done
if [ -n "${BASH_SOURCE:-}" ]; then
  SCRIPT="${BASH_SOURCE[0]}"
elif [ "$0" != "$CURRENT_SHELL" ] && [ "$0" != "-$CURRENT_SHELL" ]; then
  SCRIPT="$0"
elif [ -n "$LAST_COMMAND" ]; then
  SCRIPT="$LAST_COMMAND"
else
  echo "Could not get script path - Aborting"
  exit 1
fi
SCRIPT=$(realpath "$SCRIPT" 2>&-)
SCRIPT_DIR=$(dirname "$SCRIPT")
GST_SRC=$SCRIPT_DIR/gst

PAYLOAD_DIR=/var/lib/webosbrew/dts_restore
INIT_DIR=/var/lib/webosbrew/init.d
INIT_STUB=$INIT_DIR/restore_dts   # must NOT end in .sh (run-parts skips dotted names)

# webOS 6 (OLED C1/G1, GStreamer 1.16) only: a dtsdec that decodes DTS or, with
# --passthrough, sends it to an optical/ARC receiver. The flag path is compiled in.
GST116_SO=$SCRIPT_DIR/webos25/restore/gst116-out/libgstdtsdec.so
# webOS 6 TVs with the LM21U chip (B1, QNED91) play DTS packed as PCM as noise at the receiver. Their own
# dtsdec sends it LG's way or, with --dolby-digital, as Dolby Digital 5.1, which works on both.
LM21U=0
case "$(nyx-cmd DeviceInfo query hardware_id 2>/dev/null)" in
  *_W21U_*) LM21U=1; GST116_SO=$SCRIPT_DIR/webos25/restore/lm21u-out/libgstdtsdec.so ;;
esac
# webOS 6 has no TrueHD decoder either: with --truehd this one decodes TrueHD and
# MLP to stereo. Experimental: no C1 has run it yet.
THD116_SO=$SCRIPT_DIR/webos25/restore/gst116-out/libgsttruehddec.so
# The CX (webOS 5, GStreamer 1.14.4) has none either: --truehd stages this build of the same decoder.
THD114_SO=$SCRIPT_DIR/webos25/restore/gst114-out/libgsttruehddec.so
P7_MKV_SO=$SCRIPT_DIR/webos25/restore/p7-114-out/libgstmatroska.so
P7_DOVI_SO=$SCRIPT_DIR/webos25/restore/p7-114-out/libgstdovip7.so
# Full Dolby Vision (FEL) for Profile 7, with --fel. Experimental. init_dts.sh checks the TV.
FEL_SO=$SCRIPT_DIR/webos25/restore/fel-114-out/libgstdovifel.so
# The CX and GX builds of the wrapper and of FEL, with --p7. Experimental.
P7_CX_SRC=$SCRIPT_DIR/webos25/restore/p7-cx-out
# Faster decryption of https:// films, with --https. Experimental. init_dts.sh checks the TV.
HTTPS_OUT=$SCRIPT_DIR/webos25/restore/https-out
PT_FLAG=/var/lib/webosbrew/dtsc1/passthrough
PT_DD_FLAG=/var/lib/webosbrew/dtsc1/passthrough-dd

# --- Options ---
ASSUME_YES=0
PASSTHROUGH=0
DOLBY_DIGITAL=0
TRUEHD=0
P7=0
FEL=0
HTTPS=0
for arg in "$@"; do
  case "$arg" in
    -y|--yes) ASSUME_YES=1 ;;
    --passthrough) PASSTHROUGH=1 ;;
    --dolby-digital) PASSTHROUGH=1; DOLBY_DIGITAL=1 ;;
    --truehd) TRUEHD=1 ;;
    --p7) P7=1 ;;
    --fel) FEL=1 ;;
    --https) HTTPS=1 ;;
    -h|--help) echo "Usage: install.sh [-y|--yes] [--passthrough] [--dolby-digital] [--truehd] [--p7] [--fel] [--https]"; exit 0 ;;
    *) echo "Unknown option: $arg"; exit 1 ;;
  esac
done

# --- Preflight ---
if [ "$(id -u)" != "0" ]; then
  echo "This installer must be run as root - Aborting"
  exit 1
fi
for tool in gst-inspect-1.0 nyx-cmd mount realpath; do
  if ! command -v "$tool" >/dev/null 2>&1; then
    echo "Required tool '$tool' not found - Aborting"
    exit 1
  fi
done
if [ ! -d "$INIT_DIR" ]; then
  echo "$INIT_DIR/ is missing - is webosbrew installed? - Aborting"
  exit 1
fi
if [ -z "${GST_REGISTRY_1_0:-}" ] || [ ! -f "$GST_REGISTRY_1_0" ]; then
  echo "Could not locate the GStreamer registry on this environment - Aborting"
  echo
  echo "Please use an ssh session (not telnet) to run this installer: telnet is"
  echo "missing the required environment variables and is known to cause this."
  exit 1
fi
# The media player must be closed. The [s]tarfish trick stops grep matching itself,
# so ANY count greater than zero means a real media-player instance is running.
# GStreamer 1.16 (C1/G1) keeps an idle one from boot, so install and reboot there.
GST_VERSION=$(gst-inspect-1.0 --version | grep GStreamer | cut -d " " -f 2)
NEED_REBOOT=0
if [ "$(ps -ef | grep -c '[s]tarfish-media')" -gt 0 ]; then
  case "$GST_VERSION" in
    1.16.*) NEED_REBOOT=1 ;;
    *)
      echo "Cannot install while the media player is running - close any video and retry - Aborting"
      exit 1
      ;;
  esac
fi
for lib in libgstmatroska.so libgstlibav.so; do
  if [ ! -f "$GST_SRC/$lib" ]; then
    echo "$GST_SRC/$lib is missing - Aborting"
    exit 1
  fi
done

# --- Platform check (community-confirmed allowlist) ---
# The shipped binaries are GStreamer 1.14.4 / OLED CX builds. They are field-confirmed
# on other 1.14-class LG sets (issue #72): BX, C1/G1, C2/G2 and 2020-2022 NanoCell/LCD,
# and with the GStreamer 1.16 dtsdec on webOS 6: C1/G1 and A1.
# There is only ONE library set - the allowlist just suppresses the off-target warning;
# it never selects different binaries.
WEBOS_VERSION=$(nyx-cmd OSInfo query webos_release)
MODEL_NAME=$(nyx-cmd DeviceInfo query product_id)
SUPPORTED=0
case "$GST_VERSION:$MODEL_NAME" in
  1.14.4:OLED*CX*|1.14.4:OLED*BX*|1.14.4:OLED*C1*|1.14.4:OLED*G1*) SUPPORTED=1 ;;
  1.14.4:OLED*C2*|1.14.4:OLED*G2*|1.14.4:*UN7*|1.14.4:*NANO7*) SUPPORTED=1 ;;
  1.16.*:OLED*A1*|1.16.*:OLED*C1*|1.16.*:OLED*G1*) SUPPORTED=1 ;;
esac
if [ "$SUPPORTED" -ne 1 ]; then
  echo
  echo "This installer targets LG OLED CX (webOS 5.x, GStreamer 1.14.4) and is"
  echo "community-confirmed on BX, A1/C1/G1, C2/G2 and 2020-2022 NanoCell/LCD sets."
  echo "You are on a(n) $MODEL_NAME TV with webOS $WEBOS_VERSION and GStreamer $GST_VERSION,"
  echo "which is not on that list. The SAME CX libraries will be used regardless."
  echo
  echo "Installing on an unlisted platform should not cause irreversible damage, but:"
  echo "1. The software may not work as expected, if at all."
  echo "2. You may lose existing features and/or functionality."
  echo "3. The entire responsibility lies with you."
  echo
  if [ "$ASSUME_YES" -ne 1 ]; then
    if [ ! -t 0 ]; then
      echo "Non-interactive run on an unlisted platform without --yes - Aborting"
      exit 1
    fi
    read -r -p "Do you wish to proceed? [y/N] " response
    case "$response" in
      [yY][eE][sS]|[yY]) ;;
      *) exit 1 ;;
    esac
  fi
fi

# --- Install the payload into a self-owned dir ---
# (robust: the overrides no longer depend on where the tarball was extracted, so
# deleting or moving the download does not silently break DTS at the next boot).
echo "Installing payload to $PAYLOAD_DIR"
mkdir -p "$PAYLOAD_DIR/gst" || { echo "Could not create $PAYLOAD_DIR - Aborting"; exit 1; }
cp -f "$GST_SRC"/*.so "$PAYLOAD_DIR/gst/" || { echo "Could not copy libraries - Aborting"; exit 1; }
cp -f "$SCRIPT_DIR/init_dts.sh" "$PAYLOAD_DIR/init_dts.sh" || { echo "Could not copy init_dts.sh - Aborting"; exit 1; }
chmod 755 "$PAYLOAD_DIR/init_dts.sh"

rm -rf "$PAYLOAD_DIR/gst116" "$PAYLOAD_DIR/truehd116" "$PAYLOAD_DIR/dovip7" "$PAYLOAD_DIR/fel" "$PAYLOAD_DIR/https"
GST116=0
case "$GST_VERSION" in
  1.16.*)
    if [ -f "$GST116_SO" ]; then
      mkdir -p "$PAYLOAD_DIR/gst116" && cp -f "$GST116_SO" "$PAYLOAD_DIR/gst116/" && GST116=1
    fi
    [ "$GST116" -eq 1 ] || echo "WARNING: $GST116_SO is missing - DTS decodes with the CX libraries only"
    if [ -f "$P7_MKV_SO" ]; then
      cp -f "$P7_MKV_SO" "$PAYLOAD_DIR/gst/libgstmatroska.so"
    fi
    if [ -f "$P7_DOVI_SO" ]; then
      mkdir -p "$PAYLOAD_DIR/dovip7" && cp -f "$P7_DOVI_SO" "$PAYLOAD_DIR/dovip7/" || rm -rf "$PAYLOAD_DIR/dovip7"
    fi
    if [ "$TRUEHD" -eq 1 ]; then
      if [ -f "$THD116_SO" ] && mkdir -p "$PAYLOAD_DIR/truehd116" && cp -f "$THD116_SO" "$PAYLOAD_DIR/truehd116/"; then
        echo "TrueHD decoding is on (experimental)"
      else rm -rf "$PAYLOAD_DIR/truehd116"; echo "WARNING: $THD116_SO is missing - TrueHD stays silent"; fi
    fi
    if [ "$FEL" -eq 1 ]; then
      { [ -f "$FEL_SO" ] && mkdir -p "$PAYLOAD_DIR/fel" && cp -f "$FEL_SO" "$PAYLOAD_DIR/fel/"; } || {
        rm -rf "$PAYLOAD_DIR/fel"; echo "WARNING: $FEL_SO is missing - no Full Dolby Vision"; }
    fi
    ;;
  1.14.*)
    if [ "$TRUEHD" -eq 1 ]; then
      # Stage it only where it works: a matroska demuxer that names a TrueHD track
      # audio/x-true-hd, the rank line to put it after, and a decoder this TV's own
      # GStreamer loads (a scan of that one file into a registry nobody else reads).
      # A private mktemp -d directory: /tmp is open to every user, and a fixed name
      # there would let another user plant a plugin this root scan then loads.
      THD_PROBE=$(mktemp -d 2>/dev/null) && mkdir "$THD_PROBE/plugin" || THD_PROBE=
      if [ -n "$THD_PROBE" ] && [ -f "$THD114_SO" ] && cp -f "$THD114_SO" "$THD_PROBE/plugin/" &&
         grep -q "audio/x-true-hd" "$GST_SRC/libgstmatroska.so" && grep -q "^avdec_dca=" /etc/gst/gstcool.conf &&
         GST_REGISTRY_1_0="$THD_PROBE/registry.bin" GST_REGISTRY_FORK=no GST_REGISTRY_UPDATE=yes \
         GST_PLUGIN_SYSTEM_PATH_1_0="$THD_PROBE" GST_PLUGIN_SYSTEM_PATH="$THD_PROBE" \
         GST_PLUGIN_PATH_1_0="$THD_PROBE/plugin" /usr/bin/gst-inspect-1.0 truehddec >/dev/null 2>&1 &&
         mkdir -p "$PAYLOAD_DIR/truehd116" && cp -f "$THD114_SO" "$PAYLOAD_DIR/truehd116/"; then
        echo "TrueHD decoding is on (experimental)"
      else rm -rf "$PAYLOAD_DIR/truehd116"; echo "WARNING: TrueHD decoding is not available on this TV - TrueHD stays silent"; fi
      [ -z "$THD_PROBE" ] || rm -rf "$THD_PROBE"
    fi
    # Profile 7 films as Dolby Vision on a CX or GX, with the C1's MKV reader, and --fel on top.
    if [ "$P7" -eq 1 ] || [ "$FEL" -eq 1 ]; then
      if [ "$(dd if=/lib/firmware/vdec.bin bs=1 skip=12 count=3 2>/dev/null)" = o20 ] &&
         [ -f "$P7_MKV_SO" ] && mkdir -p "$PAYLOAD_DIR/dovip7" && cp -f "$P7_CX_SRC/libgstdovip7.so" "$PAYLOAD_DIR/dovip7/" &&
         cp -f "$P7_MKV_SO" "$PAYLOAD_DIR/gst/libgstmatroska.so"; then
        if [ "$FEL" -eq 1 ]; then
          mkdir -p "$PAYLOAD_DIR/fel" && cp -f "$P7_CX_SRC/libgstdovifel.so" "$PAYLOAD_DIR/fel/" || {
            rm -rf "$PAYLOAD_DIR/fel"; echo "WARNING: $P7_CX_SRC/libgstdovifel.so is missing - no Full Dolby Vision"; }
        fi
      else
        rm -rf "$PAYLOAD_DIR/dovip7"; cp -f "$GST_SRC/libgstmatroska.so" "$PAYLOAD_DIR/gst/"
        echo "WARNING: --p7 and --fel need a CX or GX on webOS 5 - ignored"
      fi
    fi
    ;;
  *) [ "$TRUEHD" -eq 1 ] && echo "WARNING: --truehd needs webOS 5 or 6 (GStreamer 1.14 or 1.16) - ignored" ;;
esac
case "$FEL:$GST_VERSION" in 0:*|1:1.16.*|1:1.14.*) ;; *) echo "WARNING: --fel needs webOS 5 or 6 (GStreamer 1.14 or 1.16) - ignored" ;; esac
case "$P7:$FEL:$LM21U:$GST_VERSION" in
  1:*:1:*|*:1:1:*) echo "WARNING: --p7 and --fel do nothing on this TV. The DTS Enabler app has switches for it" ;;
  1:*:0:1.16.*) echo "Profile 7 plays as Dolby Vision on a C1 or G1 without --p7" ;;
esac
case "$HTTPS:$GST_VERSION" in
  0:*) ;;
  1:1.14.*|1:1.16.*)
    { mkdir -p "$PAYLOAD_DIR/https" && cp -f "$HTTPS_OUT/libnettle-fast.so" "$HTTPS_OUT/libgstsoup.so" "$PAYLOAD_DIR/https/"; } || {
      rm -rf "$PAYLOAD_DIR/https"; echo "WARNING: $HTTPS_OUT is not complete - HTTPS films play as before"; } ;;
  *) echo "WARNING: --https needs webOS 5 or 6 (GStreamer 1.14 or 1.16) - ignored" ;;
esac
if [ "$PASSTHROUGH" -eq 1 ] && [ "$GST116" -eq 1 ]; then
  mkdir -p "$(dirname "$PT_FLAG")" && : > "$PT_FLAG"
else
  [ "$PASSTHROUGH" -eq 1 ] && echo "WARNING: --passthrough needs webOS 6 (GStreamer 1.16) - ignored"
  rm -f "$PT_FLAG"
fi
if [ -f "$PT_FLAG" ] && [ "$DOLBY_DIGITAL:$LM21U" = 1:1 ]; then : > "$PT_DD_FLAG"
else
  [ "$DOLBY_DIGITAL:$LM21U" != 1:0 ] || echo "WARNING: --dolby-digital needs a webOS 6 TV with the LM21U chip - ignored"
  rm -f "$PT_DD_FLAG"
fi

# User-editable downmix coefficients, preserved across reinstalls.
if [ ! -f "$PAYLOAD_DIR/downmix.conf" ]; then
  cp -f "$SCRIPT_DIR/downmix.conf" "$PAYLOAD_DIR/downmix.conf" 2>/dev/null || {
    printf 'front=1.25\ncenter=0.75\nlfe=0.75\nrear=0.75\nrear2=0.70\n' > "$PAYLOAD_DIR/downmix.conf"
  }
fi

# Bake the GStreamer registry path captured from this (ssh) session.
cat > "$PAYLOAD_DIR/env.conf" <<EOT
# Captured by install.sh at install time - boot has no GST env of its own.
BAKED_GST_REGISTRY="$GST_REGISTRY_1_0"
EOT

# Clear any stale kill-switch left by a previous "disable".
rm -f "$PAYLOAD_DIR/disabled"

# --- Install the boot stub (idempotent) ---
echo "Installing $INIT_STUB"
rm -f "$INIT_STUB"   # DTS Enabler's hook is a link, and cat would write into the app's file
cat > "$INIT_STUB" <<EOT
#!/bin/sh
exec $PAYLOAD_DIR/init_dts.sh
EOT
chmod 755 "$INIT_STUB"

# --- Apply immediately (no reboot required) ---
echo "Applying overrides now..."
"$PAYLOAD_DIR/init_dts.sh"
echo
echo "DTS and MKV DV playback have been enabled - Enjoy!"
echo "  log:     /tmp/dts_restore.log"
echo "  downmix: $PAYLOAD_DIR/downmix.conf"
if [ -f "$PT_FLAG" ]; then
  echo "  passthrough: on (optical/ARC receiver with Digital Sound Output on Pass Through)"
fi
if [ -d "$PAYLOAD_DIR/fel" ]; then
  if [ -f /run/dts25/fel ]; then echo "  Full Dolby Vision: on (experimental)"
  else echo "  Full Dolby Vision: not used. $(grep 'FEL off' /tmp/dts_restore.log | tail -n 1)"; fi
fi
if [ -d "$PAYLOAD_DIR/https" ]; then
  if [ -f /run/dts25/https-on ]; then echo "  Faster HTTPS films: on (experimental)"
  else echo "  Faster HTTPS films: not used. $(grep 'HTTPS off' /tmp/dts_restore.log | tail -n 1)"; fi
fi
if [ "$NEED_REBOOT" -eq 1 ]; then
  echo
  echo "The media player was already running: reboot the TV for DTS to take effect."
fi
