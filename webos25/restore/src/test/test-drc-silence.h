/* DRC core: silence / quiet passages (no gate) and boost decay.
 * Part of test-drc.c: included after drc-core.inc and test-report.h. Not compiled on its own. */

/* ------------------- 11. silence / quiet passages (no gate, amendment F) */

/* NEGATIVE CONTROL ONLY — the PRE-amendment-D boost region: a plateau that
 * holds the cap all the way down to the detector floor, with rf capped at +20.
 * Amendment D changed nothing at or above -43 dBFS, so that part delegates to
 * the real curve; only the max-boost region is reproduced here. Used by both
 * section 11 and section 12 to prove their assertions are non-vacuous. */
static float
legacy_plateau_gain_db (int mode, float level_dbfs)
{
  const DtsDrcProfile *p = &dts_drc_profiles[mode];
  float legacy_cap = (mode == DTS_DRC_MODE_RF) ? 20.0f : 12.0f;
  float knee_boost, g;

  if (level_dbfs >= p->maxboost_knee_db)
    return dts_drc_target_gain_db (mode, level_dbfs);

  knee_boost = (p->boost_knee_db - p->maxboost_knee_db)
      * (1.0f - 1.0f / p->boost_ratio);
  g = knee_boost + (p->maxboost_knee_db - level_dbfs)
      * (1.0f - 1.0f / p->maxboost_ratio);
  return (g > legacy_cap) ? legacy_cap : g;
}

/* NEGATIVE CONTROL ONLY — the silence gate that amendment F retired. The
 * shipped decoder has NO gate; this local replica exists purely to reproduce,
 * below, the near-clipping cue peak that motivated removing it. Do not mistake
 * it for shipped behaviour. */
static int
retired_gate_holds (float level_dbfs)
{
  return !(level_dbfs > -70.0f);
}

/* NEGATIVE CONTROL ONLY — the naive detector bound, `level < FLOOR ? FLOOR :
 * level`. It passes NaN straight through, which is exactly what the shipped
 * inverted comparison in dts_drc_level_dbfs() prevents.
 *
 * Restated for the NaN-hardening chunk: this control used to assert that the
 * naive bound poisons the smoother PERMANENTLY. That is no longer true of
 * either path, because dts_drc_smooth_step() is now self-recovering (it snaps
 * to the next finite target rather than tracking towards it from a NaN). The
 * separation the control still makes — and the one that matters — is that the
 * naive bound corrupts the gain for at least one block, i.e. real samples get
 * multiplied by NaN, while the shipped inverted comparison never lets a single
 * block go bad. The inversion is still load-bearing; it is now the FIRST line
 * of defence rather than the only one. */
static float
naive_level_dbfs (float sum_sq, int count)
{
  float mean_sq, level_db;

  if (count <= 0 || sum_sq <= 0.0f)
    return DTS_DRC_LEVEL_FLOOR_DB;
  mean_sq = sum_sq / (float) count;
  level_db = 10.0f * log10f (mean_sq);
  return (level_db < DTS_DRC_LEVEL_FLOOR_DB) ? DTS_DRC_LEVEL_FLOOR_DB : level_db;
}

static float
amp_from_dbfs (float dbfs)
{
  return powf (10.0f, dbfs / 20.0f);
}

/* Run `blocks` blocks of a constant level through detector -> curve -> scale ->
 * smooth and return the resulting smoothed gain in dB. `curve` is a parameter
 * so any scenario can be replayed against the legacy plateau as a control. */
static float
run_level_curve (int mode, float (*curve) (int, float), float sample_value,
    int blocks, float start_db)
{
  const float period = (float) DTS_DRC_BLOCK_SAMPLES / 48000.0f;
  const DtsDrcProfile *p = &dts_drc_profiles[mode];
  float atk = dts_drc_smooth_coef (p->attack_ms, period);
  float rel = dts_drc_smooth_coef (p->release_ms, period);
  static float planar[5 * DTS_DRC_BLOCK_SAMPLES];
  float g = start_db;
  int i, b, count;

  for (i = 0; i < 5 * DTS_DRC_BLOCK_SAMPLES; i++)
    planar[i] = sample_value;

  for (b = 0; b < blocks; b++) {
    float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
        &count);
    float level = dts_drc_level_dbfs (sum, count);
    float target = dts_drc_scale_gain_db (curve (mode, level), 100.0f, 100.0f);

    g = dts_drc_smooth_step (g, target, atk, rel);
  }
  return g;
}

static float
run_level (int mode, float sample_value, int blocks, float start_db)
{
  return run_level_curve (mode, dts_drc_target_gain_db, sample_value, blocks,
      start_db);
}

/* Establish a gain on `estab_dbfs` content, HARD CUT to digital silence for
 * `silence_s`, then play one `cue_dbfs` block. Models the whole per-block
 * chain including the ramp and the S32 scale/clamp, so it reports the cue's
 * real peak (dBFS, pre-clamp) and counts samples that hit the rails.
 * `use_retired_gate` replays the amendment-C behaviour for the control. */
static float
run_cut_then_cue (int mode, float estab_dbfs, float silence_s, float cue_dbfs,
    int use_retired_gate, int *clipped, float *pre_cue_db)
{
  const float period = (float) DTS_DRC_BLOCK_SAMPLES / 48000.0f;
  const DtsDrcProfile *p = &dts_drc_profiles[mode];
  float atk = dts_drc_smooth_coef (p->attack_ms, period);
  float rel = dts_drc_smooth_coef (p->release_ms, period);
  const int silence_blocks = (int) (silence_s / period);
  static float planar[5 * DTS_DRC_BLOCK_SAMPLES];
  float smoothed = 0.0f, prev_linear, cue_amp, peak = 0.0f;
  float drc_linear, from, to, step, g;
  int b, i, n, count;

  /* 1. establish a gain on real content */
  for (i = 0; i < 5 * DTS_DRC_BLOCK_SAMPLES; i++)
    planar[i] = amp_from_dbfs (estab_dbfs);
  for (b = 0; b < 600; b++) {
    float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
        &count);
    float level = dts_drc_level_dbfs (sum, count);
    float target = dts_drc_scale_gain_db (dts_drc_target_gain_db (mode, level),
        100.0f, 100.0f);

    smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
  }

  /* 2. hard cut to digital silence */
  memset (planar, 0, sizeof (planar));
  for (b = 0; b < silence_blocks; b++) {
    float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
        &count);
    float level = dts_drc_level_dbfs (sum, count);
    float target;

    if (use_retired_gate && retired_gate_holds (level))
      continue;
    target = dts_drc_scale_gain_db (dts_drc_target_gain_db (mode, level),
        100.0f, 100.0f);
    smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
  }
  *pre_cue_db = smoothed;
  prev_linear = dts_drc_db_to_linear (smoothed);

  /* 3. the cue, ramped from whatever gain the silence left behind */
  cue_amp = amp_from_dbfs (cue_dbfs);
  for (i = 0; i < 5 * DTS_DRC_BLOCK_SAMPLES; i++)
    planar[i] = cue_amp;
  {
    float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
        &count);
    float level = dts_drc_level_dbfs (sum, count);

    if (!(use_retired_gate && retired_gate_holds (level))) {
      float target = dts_drc_scale_gain_db (dts_drc_target_gain_db (mode,
              level), 100.0f, 100.0f);

      smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
    }
  }
  drc_linear = dts_drc_db_to_linear (smoothed);
  from = prev_linear;
  to = drc_linear;
  step = (to - from) * (1.0f / 256.0f);

  *clipped = 0;
  g = from;
  for (n = 0; n < 256; n++) {
    float out;
    double s;

    g += step;
    out = (float) cue_amp * g;
    s = (double) out * 2147483648.0;
    if (s > 2147483647.0 || s < -2147483648.0)
      (*clipped)++;
    if (fabsf (out) > peak)
      peak = fabsf (out);
  }
  return 20.0f * log10f (peak);
}

static void
test_silence_no_gate (void)
{
  float g, ctl, peak_new, peak_old, pre_new, pre_old;
  int clip_new, clip_old;

  puts ("[11] silence / quiet passages — no gate (amendment F retired it)");

  /* (b) digital silence must drive the target toward 0 dB via the amendment-D
   * decay, NOT toward max boost. The detector floors silence at -90 dBFS and
   * the decayed curve maps that to exactly 0 dB. */
  near (dts_drc_level_dbfs (0.0f, 1280), DTS_DRC_LEVEL_FLOOR_DB, 0.0,
      "digital silence reads the -90 dBFS floor");
  report (dts_drc_target_gain_db (DTS_DRC_MODE_LINE,
          DTS_DRC_LEVEL_FLOOR_DB) == 0.0f
      && dts_drc_target_gain_db (DTS_DRC_MODE_RF,
          DTS_DRC_LEVEL_FLOOR_DB) == 0.0f,
      "the floor maps to exactly 0 dB of gain in both modes");

  g = run_level (DTS_DRC_MODE_LINE, 0.0f, 2000, 2.0f);
  report (fabsf (g) < 0.01f,
      "line: 10.7 s of silence releases an established +2 dB back to 0 dB");
  g = run_level (DTS_DRC_MODE_RF, 0.0f, 2000, -13.55f);
  report (fabsf (g) < 0.01f,
      "rf:   10.7 s of silence releases an established -13.55 dB back to 0 dB");
  report (dts_drc_db_to_linear (run_level (DTS_DRC_MODE_RF, 0.0f, 2000, 0.0f))
      == 1.0f, "rf: silence from unity stays at exactly 1.0 linear");

  /* NEGATIVE CONTROL: without amendment D's decay the very same silence winds
   * UP to the cap. This is what proves the decay -- not something else -- is
   * what makes silence safe now that the gate is gone. */
  ctl = run_level_curve (DTS_DRC_MODE_LINE, legacy_plateau_gain_db, 0.0f, 2000,
      0.0f);
  near (ctl, 11.998, 0.01,
      "negative control: legacy plateau winds line silence up to +12 dB");
  ctl = run_level_curve (DTS_DRC_MODE_RF, legacy_plateau_gain_db, 0.0f, 2000,
      0.0f);
  near (ctl, 20.0, 0.01,
      "negative control: legacy plateau winds rf silence up to +20 dB");

  /* (a) THE CASE THAT RETIRED THE GATE: a gain established on quiet content,
   * a hard cut to silence, then a loud cue. With no gate the compressor
   * releases during the silence and the cue lands where it should. */
  peak_new = run_cut_then_cue (DTS_DRC_MODE_LINE, -50.0f, 3.0f, -12.0f, 0,
      &clip_new, &pre_new);
  peak_old = run_cut_then_cue (DTS_DRC_MODE_LINE, -50.0f, 3.0f, -12.0f, 1,
      &clip_old, &pre_old);
  printf ("  ---- hard cut from -50 dBFS -> 3 s silence -> -12 dBFS cue:\n"
      "       no gate      pre-cue %+8.4f dB, cue peak %8.4f dBFS, %d clipped\n"
      "       retired gate pre-cue %+8.4f dB, cue peak %8.4f dBFS, %d clipped\n",
      (double) pre_new, (double) peak_new, clip_new,
      (double) pre_old, (double) peak_old, clip_old);
  report (clip_new == 0, "no gate: the post-cut cue clips ZERO samples");
  report (fabsf (peak_new - (-12.0f)) < 1.0f,
      "no gate: the cue peaks near -12 dBFS, i.e. where it was authored");
  /* NEGATIVE CONTROL: the retired gate froze the pre-cut gain, leaving the cue
   * a fraction of a dB from the clamp. This is the regression amendment F
   * removed, and it must stay visible. */
  report (peak_old > -1.0f,
      "negative control: the retired gate put that cue within 1 dB of clipping");
  report (peak_new < peak_old - 10.0f,
      "removing the gate bought more than 10 dB of headroom on this case");

  /* the compressor must still respond promptly once real content returns */
  g = run_level (DTS_DRC_MODE_LINE, 0.562341f, 400, 0.0f);
  near (g, -9.75, 0.01, "settles onto -9.75 dB when -5 dBFS content returns");
  g = run_level (DTS_DRC_MODE_LINE, 0.562341f, 5, 0.0f);
  report (g < -4.0f, "attack is prompt: past -4 dB within 5 blocks");

  /* (c) NaN / non-finite input. With the gate retired the detector's inverted
   * comparison is the ONLY line of defence, so pin it hard. */
  report (dts_drc_level_dbfs ((float) (0.0 / 0.0), 1280)
      == DTS_DRC_LEVEL_FLOOR_DB, "a NaN block floors to -90 dBFS");
  report (dts_drc_target_gain_db (DTS_DRC_MODE_LINE,
          dts_drc_level_dbfs ((float) (0.0 / 0.0), 1280)) == 0.0f,
      "...and therefore resolves to exactly 0 dB of gain");
  {
    const float period = (float) DTS_DRC_BLOCK_SAMPLES / 48000.0f;
    float atk = dts_drc_smooth_coef (10.0f, period);
    float rel = dts_drc_smooth_coef (250.0f, period);
    float shipped = 0.0f, naive = 0.0f;
    int i, shipped_finite = 1;
    int naive_bad_blocks = 0, naive_recovered = 0;

    for (i = 0; i < 200; i++) {
      float sum = (i == 50) ? (float) (0.0 / 0.0)
          : (i == 100) ? (float) (1.0 / 0.0) : 0.32f;
      float ls = dts_drc_level_dbfs (sum, 1280);
      float ln = naive_level_dbfs (sum, 1280);

      shipped = dts_drc_smooth_step (shipped,
          dts_drc_scale_gain_db (dts_drc_target_gain_db (DTS_DRC_MODE_LINE,
                  ls), 100.0f, 100.0f), atk, rel);
      naive = dts_drc_smooth_step (naive,
          dts_drc_scale_gain_db (dts_drc_target_gain_db (DTS_DRC_MODE_LINE,
                  ln), 100.0f, 100.0f), atk, rel);
      if (!(shipped > -1e6f && shipped < 1e6f))
        shipped_finite = 0;
      if (!(naive > -1e6f && naive < 1e6f))
        naive_bad_blocks++;
    }
    naive_recovered = (naive > -1e6f && naive < 1e6f);
    report (shipped_finite,
        "NaN and +inf blocks cannot poison the smoother across 200 blocks");
    /* NEGATIVE CONTROL: the naive bound still corrupts the gain for real
     * blocks — it just no longer does so forever. If this ever reads 0 the
     * assertion above has become vacuous. */
    printf ("  ---- naive bound corrupted %d of 200 blocks; shipped bound "
        "corrupted 0\n", naive_bad_blocks);
    report (naive_bad_blocks > 0,
        "negative control: the naive `level < FLOOR` bound does corrupt blocks");
    /* Self-recovery (the second line of defence): even the naive path is back
     * to a finite gain by the end of the run, so a single bad block can no
     * longer poison the rest of the stream. */
    report (naive_recovered,
        "the smoother recovers to a finite gain after a non-finite block");
  }

  /* Steady state must still be zipper-free: once converged, from == to and the
   * per-sample ramp step is exactly zero. (Pre-amendment-F this property was
   * asserted on gate-held blocks; the scenario survives, the reason changed.) */
  {
    const float period = (float) DTS_DRC_BLOCK_SAMPLES / 48000.0f;
    const DtsDrcProfile *p = &dts_drc_profiles[DTS_DRC_MODE_LINE];
    float atk = dts_drc_smooth_coef (p->attack_ms, period);
    float rel = dts_drc_smooth_coef (p->release_ms, period);
    static float planar[5 * DTS_DRC_BLOCK_SAMPLES];
    float smoothed = 0.0f, prev_linear = 1.0f;
    int b, count, flat = 1;

    memset (planar, 0, sizeof (planar));        /* digital silence */
    for (b = 0; b < 4000; b++) {
      float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
          &count);
      float level = dts_drc_level_dbfs (sum, count);
      float target = dts_drc_scale_gain_db (dts_drc_target_gain_db
          (DTS_DRC_MODE_LINE, level), 100.0f, 100.0f);
      float drc_linear, from, to, step;

      smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
      drc_linear = dts_drc_db_to_linear (smoothed);
      from = prev_linear;
      to = drc_linear;
      step = (to - from) * (1.0f / 256.0f);
      prev_linear = drc_linear;
      if (b > 2000 && (to != from || step != 0.0f))
        flat = 0;
    }
    report (flat,
        "converged silence gives a perfectly flat ramp (to == from, step == 0)");
  }
}

/* --------------------------------------- 12. boost decay (amendment D) */

/* The reviewer's scenario: a `fade_s` fade from -20 dBFS down to -85 dBFS,
 * then one loud cue block. Models the whole per-block chain including the ramp
 * and the S32 scale/clamp, so it counts REAL clipped output samples.
 * Returns the gain (dB) held going into the cue; *clipped gets the count. */
static float
run_fade_then_cue (int mode, float (*curve) (int, float), float cue_dbfs,
    int *clipped)
{
  const float period = (float) DTS_DRC_BLOCK_SAMPLES / 48000.0f;
  const DtsDrcProfile *p = &dts_drc_profiles[mode];
  float atk = dts_drc_smooth_coef (p->attack_ms, period);
  float rel = dts_drc_smooth_coef (p->release_ms, period);
  const int blocks = (int) (3.2f / period);      /* 3.2 s fade */
  static float planar[5 * DTS_DRC_BLOCK_SAMPLES];
  float smoothed = 0.0f, prev_linear = 1.0f, pre_cue_db;
  float drc_linear, from, to, step, g, cue_amp;
  int b, i, count, n;

  for (b = 0; b < blocks; b++) {
    float lvl_db = -20.0f + (-85.0f + 20.0f) * ((float) b / (float) blocks);
    float amp = amp_from_dbfs (lvl_db);
    float sum, level, target;

    for (i = 0; i < 5 * DTS_DRC_BLOCK_SAMPLES; i++)
      planar[i] = amp;
    sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1, &count);
    level = dts_drc_level_dbfs (sum, count);
    target = dts_drc_scale_gain_db (curve (mode, level), 100.0f, 100.0f);
    smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
    prev_linear = dts_drc_db_to_linear (smoothed);
  }
  pre_cue_db = smoothed;

  /* the cue block: its ramp STARTS from the gain the fade left behind */
  cue_amp = amp_from_dbfs (cue_dbfs);
  for (i = 0; i < 5 * DTS_DRC_BLOCK_SAMPLES; i++)
    planar[i] = cue_amp;
  {
    float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
        &count);
    float level = dts_drc_level_dbfs (sum, count);

    float target = dts_drc_scale_gain_db (curve (mode, level), 100.0f, 100.0f);

    smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
  }
  drc_linear = dts_drc_db_to_linear (smoothed);
  from = prev_linear;
  to = drc_linear;
  step = (to - from) * (1.0f / 256.0f);

  *clipped = 0;
  g = from;
  for (n = 0; n < 256; n++) {
    double s;

    g += step;
    s = (double) ((float) cue_amp * g) * 2147483648.0;
    if (s > 2147483647.0 || s < -2147483648.0)
      (*clipped)++;
  }
  return pre_cue_db;
}

static void
test_boost_decay (void)
{
  float l, peak_l = 0.0f, peak_rf = 0.0f;
  float pre_new, pre_old;
  int clip_new, clip_old;

  puts ("[12] boost decay (amendment D) — peaks, zero return, fade behaviour");

  /* peak values and where they occur */
  for (l = -90.0f; l <= -30.0f; l += 0.01f) {
    float gl = dts_drc_target_gain_db (DTS_DRC_MODE_LINE, l);
    float gr = dts_drc_target_gain_db (DTS_DRC_MODE_RF, l);

    if (gl > peak_l)
      peak_l = gl;
    if (gr > peak_rf)
      peak_rf = gr;
  }
  near (peak_l, 12.0, 0.01, "line peak boost is +12 dB");
  near (peak_rf, 16.0, 0.01, "rf peak boost is +16 dB (reduced from +20)");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -50.5f), 12.0, 1e-3,
      "line peaks at -50.5 dBFS");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -55.5f), 16.0, 1e-3,
      "rf peaks at -55.5 dBFS");

  /* return to 0 dB at -85 and below, for both modes */
  near (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -85.0f), 0.0, 1e-4,
      "line returns to 0 dB at -85 dBFS");
  near (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -85.0f), 0.0, 1e-4,
      "rf returns to 0 dB at -85 dBFS");
  report (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -86.0f) == 0.0f
      && dts_drc_target_gain_db (DTS_DRC_MODE_RF, -100.0f) == 0.0f,
      "below -85 dBFS the boost stays exactly 0 dB (never negative)");

  /* Pin boost_zero_db itself. The "returns to 0 dB at -85" checks above do NOT
   * catch it moving DOWN (0 is still correct below a lowered zero point), so
   * assert the constant and the fact that -84 dBFS is still boosted. */
  report (dts_drc_profiles[DTS_DRC_MODE_LINE].boost_zero_db == -85.0f
      && dts_drc_profiles[DTS_DRC_MODE_RF].boost_zero_db == -85.0f,
      "boost_zero_db is -85 dBFS in both modes");
  report (dts_drc_target_gain_db (DTS_DRC_MODE_LINE, -84.0f) > 0.0f
      && dts_drc_target_gain_db (DTS_DRC_MODE_RF, -84.0f) > 0.0f,
      "-84 dBFS is still boosted (the zero point has not crept upward)");

  /* Pin the derived peak levels too — this is what makes 5:1 (amendment A)
   * and the peak locations mutually consistent, and it is the assertion that
   * would fail if a port used 6:1 and moved the rf peak to -55.0 dBFS. */
  report (dts_drc_target_gain_db (DTS_DRC_MODE_RF, -55.0f) < 16.0f,
      "rf at -55.0 dBFS is BELOW the peak (peak is -55.5, i.e. 5:1 not 6:1)");

  /* the decay leg must be strictly increasing in level, no kinks */
  {
    int ok = 1;
    float prev = dts_drc_target_gain_db (DTS_DRC_MODE_RF, -85.0f);

    for (l = -84.9f; l <= -55.5f; l += 0.1f) {
      float g = dts_drc_target_gain_db (DTS_DRC_MODE_RF, l);

      if (g < prev - 1e-4f)
        ok = 0;
      prev = g;
    }
    report (ok, "rf decay leg rises monotonically from -85 up to the peak");
  }

  /* THE SCENARIO amendment D exists for: a 3.2 s fade to -85 dBFS followed by
   * a -12 dBFS cue. Pre-D this reached +11.92 dB (line) / +19.89 dB (rf) and
   * clipped; it must now be far lower and clip nothing. */
  pre_new = run_fade_then_cue (DTS_DRC_MODE_RF, dts_drc_target_gain_db,
      -12.0f, &clip_new);
  pre_old = run_fade_then_cue (DTS_DRC_MODE_RF, legacy_plateau_gain_db,
      -12.0f, &clip_old);
  printf ("  ---- rf   fade->cue: gain before cue %+.4f dB (was %+.4f dB), "
      "clipped samples %d (was %d)\n", (double) pre_new, (double) pre_old,
      clip_new, clip_old);
  report (clip_new == 0, "rf: the post-fade cue clips ZERO samples");
  report (pre_new < 10.0f, "rf: pre-cue gain is well below the old +19.89 dB");
  /* NEGATIVE CONTROL: the legacy plateau curve must reproduce the old damage */
  report (pre_old > 19.0f,
      "negative control: legacy plateau still winds rf up past +19 dB");
  report (clip_old > 0,
      "negative control: legacy plateau still clips the post-fade cue");

  pre_new = run_fade_then_cue (DTS_DRC_MODE_LINE, dts_drc_target_gain_db,
      -12.0f, &clip_new);
  pre_old = run_fade_then_cue (DTS_DRC_MODE_LINE, legacy_plateau_gain_db,
      -12.0f, &clip_old);
  printf ("  ---- line fade->cue: gain before cue %+.4f dB (was %+.4f dB), "
      "clipped samples %d (was %d)\n", (double) pre_new, (double) pre_old,
      clip_new, clip_old);
  report (clip_new == 0, "line: the post-fade cue clips ZERO samples");
  report (pre_new < 8.0f, "line: pre-cue gain is well below the old +11.92 dB");
  report (pre_old > 11.0f,
      "negative control: legacy plateau still winds line up past +11 dB");
  report (pre_new < pre_old - 3.0f,
      "the decay cuts the post-fade wind-up by more than 3 dB");

  /* The decay now runs to completion: with no gate to freeze it partway, a
   * fade ends at effectively unity rather than the +8.20 dB (rf) / +5.29 dB
   * (line) the retired gate used to hold. */
  report (fabsf (pre_new) < 0.5f,
      "the fade now decays essentially all the way back to unity");
}

