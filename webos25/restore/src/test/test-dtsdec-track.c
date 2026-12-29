/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* When dtsdec decides passthrough again on a track switch. */
#define _DEFAULT_SOURCE /* mkdtemp */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "../dtsdec-track.h"

int
main (void)
{
  /* A tester's DTS:X -> DTS -> DTS:X stayed core DTS: core-only decides again. */
  assert (dtsdec_redecide_on_track ("t1", "t2", 1, 0, 0));
  /* A failed HD route decides again on the next track. */
  assert (dtsdec_redecide_on_track ("t1", "t2", 1, 1, 1));
  /* A working HD route is kept; the sink side redoes its setup. */
  assert (!dtsdec_redecide_on_track ("t1", "t2", 1, 1, 0));
  /* The same track, the first track, or nothing decided yet: no change. */
  assert (!dtsdec_redecide_on_track ("t1", "t1", 1, 0, 0));
  assert (!dtsdec_redecide_on_track (NULL, "t1", 1, 0, 0));
  assert (!dtsdec_redecide_on_track ("t1", "t2", 0, 0, 0));
  /* A stream without an id after one with an id is a new track. */
  assert (dtsdec_redecide_on_track ("t1", NULL, 1, 0, 0));

  /* "TrueHD only" counts only while Full DTS-HD / TrueHD is on. */
  char dir[] = "/tmp/dtsdec-track.XXXXXX", hd[64], decode[64];
  assert (mkdtemp (dir));
  snprintf (hd, sizeof hd, "%s/passthrough-hd", dir);
  snprintf (decode, sizeof decode, "%s/decode-dts", dir);
  assert (!dtsdec_decode_dts (hd, decode));
  fclose (fopen (decode, "w"));
  assert (!dtsdec_decode_dts (hd, decode));
  fclose (fopen (hd, "w"));
  assert (dtsdec_decode_dts (hd, decode));
  remove (decode);
  assert (!dtsdec_decode_dts (hd, decode));
  remove (hd);

  /* #59: a receiver listing no DTS gets DTS decoded without the HD opt-in. */
  char nodts[64];
  snprintf (nodts, sizeof nodts, "%s/rx-no-dts", dir);
  assert (!dtsdec_decode_dts_rx (hd, decode, nodts));
  fclose (fopen (nodts, "w"));
  assert (dtsdec_decode_dts_rx (hd, decode, nodts));
  remove (nodts);
  assert (!dtsdec_decode_dts_rx (hd, decode, nodts));

  /* Discussion 155, a Sonos Arc: no DTS-HD on its list but plain DTS, so it gets the core.
   * Not without the HD opt-in, on a list without DTS, or with the 5.1 PCM opt-in. */
  char multich[64];
  snprintf (multich, sizeof multich, "%s/multich", dir);
  fclose (fopen (decode, "w"));
  assert (!dtsdec_core_for_rx (hd, decode, nodts, multich));
  fclose (fopen (hd, "w"));
  assert (dtsdec_core_for_rx (hd, decode, nodts, multich));
  fclose (fopen (nodts, "w"));
  assert (!dtsdec_core_for_rx (hd, decode, nodts, multich));
  remove (nodts);
  fclose (fopen (multich, "w"));
  assert (!dtsdec_core_for_rx (hd, decode, nodts, multich));
  remove (multich);
  remove (decode);
  assert (!dtsdec_core_for_rx (hd, decode, nodts, multich));
  remove (hd);

  /* #75: the plain core is noise on webOS 26 (1.24.10), not on webOS 25 (1.24.0) or the
   * webOS 6 build (1.16.2). The user's marker lets it through. */
  char plain[64];
  snprintf (plain, sizeof plain, "%s/try-plain-dts", dir);
  assert (dtsdec_core_is_noise (1, 24, 10, plain));
  assert (dtsdec_core_is_noise (1, 26, 0, plain));
  assert (dtsdec_core_is_noise (2, 0, 0, plain));
  assert (!dtsdec_core_is_noise (1, 24, 0, plain));
  assert (!dtsdec_core_is_noise (1, 16, 2, plain));
  fclose (fopen (plain, "w"));
  assert (!dtsdec_core_is_noise (1, 24, 10, plain));
  remove (plain);
  remove (dir);
  puts ("test-dtsdec-track: ok");
  return 0;
}
