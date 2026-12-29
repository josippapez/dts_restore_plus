/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef DTSDEC_TRACK_H
#define DTSDEC_TRACK_H
#include <string.h>
#include <unistd.h>

/* On a new upstream track (stream id changed), dtsdec decides passthrough
 * again unless it is on a working HD route: adecswitch keeps the same decoder
 * across DTS tracks, so a core-only or failed choice would otherwise stick. */
static inline int
dtsdec_redecide_on_track (const char *old_id, const char *new_id, int decided,
    int hd, int failed)
{
  if (!old_id || (new_id && !strcmp (old_id, new_id)) || !decided)
    return 0;
  return !hd || failed;
}

/* "TrueHD only" for receivers that take Dolby but not DTS: with the HD opt-in
 * on, DTS is decoded. Without it the marker means nothing, so turning HD off
 * brings the DTS core passthrough back. */
static inline int
dtsdec_decode_dts (const char *hd_marker, const char *decode_marker)
{
  return !access (hd_marker, F_OK) && !access (decode_marker, F_OK);
}

/* A receiver that lists no DTS at all (the boot watcher's rx-no-dts marker)
 * gets DTS decoded with only "DTS" on too, while TrueHD still goes out. */
static inline int
dtsdec_decode_dts_rx (const char *hd_marker, const char *decode_marker,
    const char *nodts_marker)
{
  return dtsdec_decode_dts (hd_marker, decode_marker)
      || !access (nodts_marker, F_OK);
}

/* With the HD opt-in on, a DTS track goes out as DTS-HD, which a receiver that lists only
 * plain DTS can't play (a Sonos Arc, decode-dts without rx-no-dts). It gets the core
 * instead, as with only "DTS" on. With the 5.1 PCM opt-in on the TV keeps decoding:
 * that is lossless, the core isn't. */
static inline int
dtsdec_core_for_rx (const char *hd_marker, const char *decode_marker,
    const char *nodts_marker, const char *multich_marker)
{
  return dtsdec_decode_dts (hd_marker, decode_marker)
      && access (nodts_marker, F_OK) && access (multich_marker, F_OK);
}

/* The DTS core packed as plain PCM is loud noise at the receiver on webOS 26 (a C5,
 * a G5, a G3 and a C2, over eARC, ARC and optical), so it is decoded there unless the
 * user's marker says to try it. webOS 25 has GStreamer 1.24.0, webOS 26 has 1.24.10. */
static inline int
dtsdec_core_is_noise (unsigned major, unsigned minor, unsigned micro,
    const char *try_marker)
{
  return (major > 1 || (major == 1 && (minor > 24 || (minor == 24 && micro > 0))))
      && access (try_marker, F_OK);
}
#endif
