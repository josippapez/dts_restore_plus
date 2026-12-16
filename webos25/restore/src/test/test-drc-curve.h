/* DRC core: static curves, boost/cut scaling, smoothing and the detector.
 * Part of test-drc.c: included after drc-core.inc and test-report.h. Not compiled on its own. */

/* ---------------------------------------------- 1. static curve breakpoints */

static void
test_curve_line (void)
{
  puts ("[1] static curve — line mode (boost/cut 100%)");
  /* -50: max-boost region, 6.0 (2:1 over -43..-31) + 5.6 (5:1 over -50..-43) */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -50.0f), 11.6, 1e-4,
      "-50 dBFS -> max-boost region");
  /* -35: 2:1 boost region, (-31 - -35) * 0.5 */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -35.0f), 2.0, 1e-4,
      "-35 dBFS -> 2:1 boost region");
  /* -25: inside the -31..-20 null band */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -25.0f), 0.0, 0.0,
      "-25 dBFS -> null band, exactly 0 dB");
  /* -15: 2:1 early cut, -((-15 - -20) * 0.5) */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -15.0f), -2.5, 1e-4,
      "-15 dBFS -> 2:1 cut region");
  /* -5: full early cut (-5.0) + 20:1 limiting over -10..-5 (-4.75) */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -5.0f), -9.75, 1e-4,
      "-5 dBFS -> 20:1 limiting region");

  /* breakpoints + cap */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -31.0f), 0.0, 0.0,
      "-31 dBFS -> null band lower edge");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -20.0f), 0.0, 0.0,
      "-20 dBFS -> null band upper edge");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -43.0f), 6.0, 1e-4,
      "-43 dBFS -> boost/max-boost junction");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -50.5f), 12.0, 1e-4,
      "-50.5 dBFS -> peaks at +12 dB");
  /* amendment D: past the peak the boost DECAYS back to 0 dB at -85 dBFS */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -60.0f), 8.695652, 1e-4,
      "-60 dBFS -> on the decay leg, not the old plateau");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -85.0f), 0.0, 1e-4,
      "-85 dBFS -> boost has decayed to 0 dB");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -90.0f), 0.0, 0.0,
      "-90 dBFS (detector floor) -> 0 dB, no boost at all");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, 0.0f), -14.5, 1e-4,
      "0 dBFS -> full-scale cut");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_OFF, -5.0f), 0.0, 0.0,
      "mode off -> exactly 0 dB at any level");
}

static void
test_curve_rf (void)
{
  puts ("[2] static curve — rf mode (boost/cut 100%)");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -50.0f), 11.6, 1e-4,
      "-50 dBFS -> max-boost region (same boost side as line)");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -35.0f), 2.0, 1e-4,
      "-35 dBFS -> 2:1 boost region");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -25.0f), 0.0, 0.0,
      "-25 dBFS -> inside the narrower -31..-24 null band");
  /* -15: 2:1 early cut from -24, -((-15 - -24) * 0.5) */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -15.0f), -4.5, 1e-4,
      "-15 dBFS -> 2:1 cut region (heavier than line)");
  /* -5: early cut over -24..-14 (-5.0) + 20:1 over -14..-5 (-8.55) */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -5.0f), -13.55, 1e-4,
      "-5 dBFS -> 20:1 limiting above -14 dBFS");

  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -24.0f), 0.0, 0.0,
      "-24 dBFS -> null band upper edge");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -55.5f), 16.0, 1e-4,
      "-55.5 dBFS -> peaks at +16 dB (amendment D reduced this from +20)");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -60.5f), 13.288136, 1e-4,
      "-60.5 dBFS -> on the decay leg (used to be the +20 dB cap)");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -85.0f), 0.0, 1e-4,
      "-85 dBFS -> boost has decayed to 0 dB");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -90.0f), 0.0, 0.0,
      "-90 dBFS (detector floor) -> 0 dB, no boost at all");

  /* rf must never manage less than line on the cut side */
  {
    int ok = 1;
    float l;

    for (l = -24.0f; l <= 0.0f; l += 0.25f) {
      if (dts_drc_target_gain_db (DTS_DRC_MODE_RF, l) >
          dts_drc_target_gain_db (DTS_DRC_MODE_LINE, l) + 1e-5f)
        ok = 0;
    }
    report (ok, "rf cuts at least as hard as line over -24..0 dBFS");
  }
}

static void
test_curve_shape (void)
{
  int mode;

  puts ("[3] static curve — single peak, monotonic either side, continuous");
  for (mode = DTS_DRC_MODE_LINE; mode <= DTS_DRC_MODE_RF; mode++) {
    /* Amendment D made the curve unimodal rather than monotonic: it rises from
     * 0 dB at -85 up to the peak, then falls all the way to the full-scale cut.
     * So the invariants are: non-decreasing below the peak, non-increasing
     * above it, the peak equal to max_boost_db, and still continuous. */
    const float peak_db = dts_drc_profiles[mode].max_boost_db;
    int up_ok = 1, down_ok = 1, cont = 1;
    float l, prev, worst = 0.0f, peak_at = -100.0f;
    float peak_seen = dts_drc_target_gain_db (mode, -100.0f);

    /* pass 1: locate the peak */
    for (l = -100.0f; l <= 0.0f; l += 0.05f) {
      float g = dts_drc_target_gain_db (mode, l);

      if (g > peak_seen) {
        peak_seen = g;
        peak_at = l;
      }
    }

    /* pass 2: below the peak must be non-decreasing, above it non-increasing.
     * Checking each leg against the located peak is what makes this a real
     * assertion -- a single "turning point" counter can be satisfied by a
     * curve that wanders, and cannot fail on the rising leg at all. */
    prev = dts_drc_target_gain_db (mode, -100.0f);
    for (l = -100.0f + 0.05f; l <= 0.0f; l += 0.05f) {
      float g = dts_drc_target_gain_db (mode, l);
      float d = g - prev;

      if (l <= peak_at) {
        if (d < -1e-4f)
          up_ok = 0;
      } else if (d > 1e-4f) {
        down_ok = 0;
      }
      if (fabsf (d) > 0.05f)
        cont = 0;                    /* max documented slope is 0.95 dB/dB */
      if (fabsf (d) > worst)
        worst = fabsf (d);
      prev = g;
    }
    printf ("  ---- mode %s: peak %+.4f dB at %.2f dBFS,"
        " worst 0.05 dB step %.5f dB\n", dts_drc_mode_to_string (mode),
        (double) peak_seen, (double) peak_at, (double) worst);
    report (up_ok, "non-decreasing on the rising leg (below the peak)");
    report (down_ok, "non-increasing on the falling leg (above the peak)");
    report (fabsf (peak_seen - peak_db) < 0.01f,
        "the peak equals the profile's max_boost_db");
    report (cont, "no discontinuity at any breakpoint");
  }
}

/* -------------------------------------------------- 4. boost / cut scaling */

static void
test_scaling (void)
{
  float boost = dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -35.0f);  /* +2.0  */
  float cut = dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -5.0f);     /* -9.75 */

  puts ("[4] boost%/cut% scaling (LG drc_boost/cut_scl_factor)");
  near (dts_drc_scale_gain_db (boost, 100.0f, 100.0f), 2.0, 1e-4,
      "boost 100% -> unscaled");
  near (dts_drc_scale_gain_db (boost, 50.0f, 100.0f), 1.0, 1e-4,
      "boost 50% -> halved");
  near (dts_drc_scale_gain_db (boost, 0.0f, 100.0f), 0.0, 0.0,
      "boost 0% -> no boost at all");
  near (dts_drc_scale_gain_db (cut, 100.0f, 100.0f), -9.75, 1e-4,
      "cut 100% -> unscaled");
  near (dts_drc_scale_gain_db (cut, 100.0f, 50.0f), -4.875, 1e-4,
      "cut 50% -> halved");
  near (dts_drc_scale_gain_db (cut, 100.0f, 0.0f), 0.0, 0.0,
      "cut 0% -> no cut at all");
  near (dts_drc_scale_gain_db (cut, 0.0f, 100.0f), -9.75, 1e-4,
      "boost% does not touch a cut");
  near (dts_drc_scale_gain_db (boost, 100.0f, 0.0f), 2.0, 1e-4,
      "cut% does not touch a boost");
  near (dts_drc_scale_gain_db (0.0f, 0.0f, 0.0f), 0.0, 0.0,
      "null-band 0 dB stays 0 dB");
  /* Light preset (line, 50/50) must sit strictly between Off and Medium. */
  report (dts_drc_scale_gain_db (cut, 50.0f, 50.0f) > cut
      && dts_drc_scale_gain_db (cut, 50.0f, 50.0f) < 0.0f,
      "\"Light\" preset (50/50) lands between Off and Medium");
}

/* --------------------------------------------------------- 5. smoothing */

static void
test_smoothing (void)
{
  const float period48 = (float) DTS_DRC_BLOCK_SAMPLES / 48000.0f;
  const float period441 = (float) DTS_DRC_BLOCK_SAMPLES / 44100.0f;
  int mode;

  puts ("[5] one-pole smoothing (dB domain, one step per 256-sample block)");
  printf ("  ---- block period @48 kHz = %.6f s\n", (double) period48);

  near (dts_drc_smooth_coef (dts_drc_profiles[DTS_DRC_MODE_LINE].attack_ms,
          period48), 0.413366, 1e-4, "line attack coef @48 kHz (tau 10 ms)");
  near (dts_drc_smooth_coef (dts_drc_profiles[DTS_DRC_MODE_LINE].release_ms,
          period48), 0.021107, 1e-4, "line release coef @48 kHz (tau 250 ms)");
  near (dts_drc_smooth_coef (dts_drc_profiles[DTS_DRC_MODE_RF].attack_ms,
          period48), 0.655819, 1e-4, "rf attack coef @48 kHz (tau 5 ms)");
  near (dts_drc_smooth_coef (dts_drc_profiles[DTS_DRC_MODE_RF].release_ms,
          period48), 0.034931, 1e-4, "rf release coef @48 kHz (tau 150 ms)");
  /* 44.1 kHz means a longer 256-sample block, so more of the same wall-clock
   * time constant elapses per step -> a larger coefficient. */
  report (dts_drc_smooth_coef (10.0f, period441) >
      dts_drc_smooth_coef (10.0f, period48),
      "coefficient tracks sample rate (44.1 kHz block is longer than 48 kHz)");

  for (mode = DTS_DRC_MODE_LINE; mode <= DTS_DRC_MODE_RF; mode++) {
    const DtsDrcProfile *p = &dts_drc_profiles[mode];
    float atk = dts_drc_smooth_coef (p->attack_ms, period48);
    float rel = dts_drc_smooth_coef (p->release_ms, period48);
    float target = -9.75f;
    float g = 0.0f;
    int i, n_tau;
    char label[96];

    report (atk > rel, "attack is faster than release");

    /* convergence: a constant target must be reached */
    for (i = 0; i < 4000; i++)
      g = dts_drc_smooth_step (g, target, atk, rel);
    sprintf (label, "mode %s: converges onto a constant target",
        dts_drc_mode_to_string (mode));
    near (g, target, 1e-3, label);

    /* one time constant must cover roughly 63% of the distance (attack) */
    n_tau = (int) (p->attack_ms * 0.001f / period48 + 0.5f);
    if (n_tau < 1)
      n_tau = 1;
    g = 0.0f;
    for (i = 0; i < n_tau; i++)
      g = dts_drc_smooth_step (g, target, atk, rel);
    sprintf (label, "mode %s: attack reaches ~63%% after one tau (%d blocks)",
        dts_drc_mode_to_string (mode), n_tau);
    report (g / target > 0.55f && g / target < 0.80f, label);

    /* and release must be the slow direction back to unity */
    n_tau = (int) (p->release_ms * 0.001f / period48 + 0.5f);
    g = target;
    for (i = 0; i < n_tau; i++)
      g = dts_drc_smooth_step (g, 0.0f, atk, rel);
    sprintf (label, "mode %s: release reaches ~63%% after one tau (%d blocks)",
        dts_drc_mode_to_string (mode), n_tau);
    report ((target - g) / target > 0.55f && (target - g) / target < 0.72f,
        label);
  }

  /* A rising level must attack (gain drops), a falling level must release. */
  {
    float g = 0.0f;
    float atk = dts_drc_smooth_coef (10.0f, period48);
    float rel = dts_drc_smooth_coef (250.0f, period48);
    float after_attack, after_release;

    g = dts_drc_smooth_step (g, -6.0f, atk, rel);
    after_attack = g;
    g = dts_drc_smooth_step (-6.0f, 0.0f, atk, rel);
    after_release = -6.0f - g;
    report (fabsf (after_attack) > fabsf (after_release),
        "one block moves further on attack than on release");
  }
}

/* ------------------------------------------------- 6. detector (excl. LFE) */

static void
test_detector (void)
{
  /* 3 planes x 4 samples: L, R at 0.5, "LFE" at plane 2 pinned to full scale */
  float planar[3 * 4];
  int i, count = 0;
  float sum;

  puts ("[6] level detector — per block, LFE excluded");
  for (i = 0; i < 4; i++) {
    planar[0 * 4 + i] = 0.5f;
    planar[1 * 4 + i] = -0.5f;
    planar[2 * 4 + i] = 1.0f;
  }

  sum = dts_drc_sum_squares (planar, 3, 4, 2, &count);
  report (count == 8, "LFE plane contributes no samples to the count");
  near (sum, 2.0, 1e-6, "sum of squares excludes the LFE plane");
  near (dts_drc_level_dbfs (sum, count), -6.020600, 1e-4,
      "0.5 FS on all full-range channels -> -6.02 dBFS");

  sum = dts_drc_sum_squares (planar, 3, 4, -1, &count);
  report (count == 12, "skip_ch = -1 includes every plane");
  near (dts_drc_level_dbfs (sum, count), -3.010300, 1e-4,
      "a hot LFE would read 3.0 dB hotter if it were not excluded");

  /* silence and degenerate inputs must not produce -inf or NaN */
  memset (planar, 0, sizeof (planar));
  sum = dts_drc_sum_squares (planar, 3, 4, 2, &count);
  near (dts_drc_level_dbfs (sum, count), DTS_DRC_LEVEL_FLOOR_DB, 0.0,
      "digital silence floors at DTS_DRC_LEVEL_FLOOR_DB");
  near (dts_drc_level_dbfs (0.0f, 0), DTS_DRC_LEVEL_FLOOR_DB, 0.0,
      "zero-count block floors instead of dividing by zero");
  report (dts_drc_level_dbfs (1e-30f, 256) >= DTS_DRC_LEVEL_FLOOR_DB,
      "denormal-level energy still floors, never -inf");

  /* The smoother is stateful and only cleared in _start(), so a single
   * non-finite level would poison every later block. The detector must be the
   * place that stops it. */
  {
    float nan_lvl = dts_drc_level_dbfs ((float) (0.0 / 0.0), 256);
    float inf_lvl = dts_drc_level_dbfs ((float) (1.0 / 0.0), 256);
    float g = 0.0f;
    int i, finite = 1;

    report (nan_lvl == DTS_DRC_LEVEL_FLOOR_DB,
        "a NaN block floors instead of returning NaN");
    report (inf_lvl <= DTS_DRC_LEVEL_CEIL_DB && inf_lvl == inf_lvl,
        "a +inf block is bounded by DTS_DRC_LEVEL_CEIL_DB");

    /* drive the whole chain with both and prove the state stays finite */
    for (i = 0; i < 50; i++) {
      float lvl = (i == 10) ? nan_lvl : (i == 20) ? inf_lvl : -35.0f;
      float t = dts_drc_scale_gain_db (dts_drc_target_gain_db
          (DTS_DRC_MODE_LINE, lvl), 100.0f, 100.0f);

      g = dts_drc_smooth_step (g, t, 0.413366f, 0.021107f);
      if (!(g > -1e6f && g < 1e6f))
        finite = 0;
    }
    report (finite,
        "NaN/inf blocks cannot poison the smoothed gain for the stream");
  }

  /* full scale on every channel */
  for (i = 0; i < 4; i++) {
    planar[0 * 4 + i] = 1.0f;
    planar[1 * 4 + i] = 1.0f;
  }
  sum = dts_drc_sum_squares (planar, 2, 4, -1, &count);
  near (dts_drc_level_dbfs (sum, count), 0.0, 1e-5,
      "full-scale DC reads 0 dBFS");
}

