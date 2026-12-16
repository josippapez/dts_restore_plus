/* Host unit test for the webOS 25 dtsdec DRC core.
 *
 * This does NOT re-implement the DSP: run-tests.sh extracts the code between
 * the DRC-CORE-BEGIN / DRC-CORE-END markers in ../gstdtsdec.c into
 * drc-core.inc, which is #included below. The assertions therefore exercise
 * the exact arithmetic that ships in libgstdtsdec.so (and that chunk 02 ports
 * into ffmpeg's mlpdec.c), so the two can never silently drift.
 *
 * Build/run: sh run-tests.sh   (libc + libm only, no GStreamer/libdca needed)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdint.h>

/* The core parses ASCII floats through DTS_DRC_STRTOD. gstdtsdec.c binds it to
 * GLib's g_ascii_strtod(); here the core's own fallback (the C library's
 * strtod, in the default "C" locale) applies. */

#include "drc-core.inc"
#define NEAR_LABEL_WIDTH 52
#include "test-report.h"
#include "test-drc-curve.h"
#include "test-drc-config.h"
#include "test-drc-silence.h"
#include "test-drc-nan.h"

int
main (int argc, char **argv)
{
  const char *dir = (argc > 1) ? argv[1] : ".";

  snprintf (conf_path, sizeof (conf_path), "%s/dtsdec-drc-test-gain.conf",
      dir);

  puts ("=== webOS 25 dtsdec DRC core — host unit test ===");
  puts ("(DSP code extracted verbatim from ../gstdtsdec.c)\n");

  test_curve_line ();
  test_curve_rf ();
  test_curve_shape ();
  test_scaling ();
  test_smoothing ();
  test_detector ();
  test_config ();
  test_inert ();
  test_mode_strings ();
  test_end_to_end ();
  test_silence_no_gate ();
  test_boost_decay ();
  test_nan_hardening ();

  printf ("\n=== %d checks, %d failures ===\n", checks, failures);
  return (failures == 0) ? 0 : 1;
}
