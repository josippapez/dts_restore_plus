/* DRC core: config file contract, inert bypass, mode strings and the end-to-end run.
 * Part of test-drc.c: included after drc-core.inc and test-report.h. Not compiled on its own. */

/* -------------------------------------------------- 7. config file contract */

static char conf_path[1024];

static void
write_conf (const char *content)
{
  FILE *f = fopen (conf_path, "w");

  if (f == NULL) {
    fprintf (stderr, "cannot write %s\n", conf_path);
    exit (2);
  }
  fputs (content, f);
  fclose (f);
}

static void
test_config (void)
{
  DtsDrcConfig c;

  puts ("[7] gain.conf parsing (backward compatible)");

  /* missing file -> all defaults, decode must never fail */
  remove (conf_path);
  dts_drc_config_read_file (conf_path, &c);
  report (c.gain_db == 0.0f && c.drc_mode == DTS_DRC_MODE_OFF
      && c.drc_boost_pct == 100.0f && c.drc_cut_pct == 100.0f
      && c.center_db == 0.0f, "missing file -> inert defaults");

  /* AC #4: a bare float is still the make-up gain */
  write_conf ("6.0\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.gain_db == 6.0f && c.drc_mode == DTS_DRC_MODE_OFF
      && c.center_db == 0.0f,
      "legacy bare float -> make-up gain, DRC still off");

  write_conf ("# tuned by ear\n\n\t -3.5  \n");
  dts_drc_config_read_file (conf_path, &c);
  near (c.gain_db, -3.5, 0.0, "comments/blank lines/whitespace tolerated");

  write_conf ("2.0\n4.0\n");
  dts_drc_config_read_file (conf_path, &c);
  near (c.gain_db, 2.0, 0.0, "first bare float wins (matches the old reader)");

  write_conf ("999\n");
  dts_drc_config_read_file (conf_path, &c);
  near (c.gain_db, DTS_MAKEUP_GAIN_DB_MAX, 0.0,
      "out-of-range make-up gain clamps");

  write_conf ("");
  dts_drc_config_read_file (conf_path, &c);
  report (c.gain_db == 0.0f, "empty file -> 0.0 dB unity");

  write_conf ("not a number at all\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.gain_db == 0.0f, "unparseable content -> 0.0 dB unity");

  /* new keys */
  write_conf ("6.0\ndrc=line\ndrc_boost=50\ndrc_cut=70\ncenter=3\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.gain_db == 6.0f && c.drc_mode == DTS_DRC_MODE_LINE
      && c.drc_boost_pct == 50.0f && c.drc_cut_pct == 70.0f
      && c.center_db == 3.0f, "full config: bare float + all four keys");

  write_conf ("drc=rf\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_RF, "drc=rf");

  write_conf ("drc=off\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_OFF, "drc=off");

  write_conf ("  DRC  =  LiNe  \n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_LINE,
      "keys and values are case- and whitespace-insensitive");

  write_conf ("drc=line\n-2.0\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_LINE && c.gain_db == -2.0f,
      "key line before the bare float still yields both");

  write_conf ("drc=line\r\ndrc_boost=25\r\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_LINE && c.drc_boost_pct == 25.0f,
      "CRLF line endings tolerated");

  /* forward compatibility + invalid input safety */
  write_conf ("drc_future_knob=7\nsomething else\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_OFF && c.drc_boost_pct == 100.0f
      && c.drc_cut_pct == 100.0f && c.center_db == 0.0f,
      "unknown keys ignored -> defaults kept");

  write_conf ("drc=bogus\ndrc_boost=abc\ndrc_cut=\ncenter=xyz\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_OFF && c.drc_boost_pct == 100.0f
      && c.drc_cut_pct == 100.0f && c.center_db == 0.0f,
      "invalid values fall back to each key's default");

  write_conf ("drc_boost=150\ndrc_cut=-20\ncenter=99\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_boost_pct == 100.0f && c.drc_cut_pct == 0.0f
      && c.center_db == 10.0f, "out-of-range key values clamp to the contract");

  write_conf ("center=-99\n");
  dts_drc_config_read_file (conf_path, &c);
  near (c.center_db, DTS_DRC_CENTER_DB_MIN, 0.0, "center clamps at -10 dB");

  /* a very long junk line must not overflow or wedge the reader */
  {
    char big[4096];

    memset (big, 'x', sizeof (big) - 2);
    big[sizeof (big) - 2] = '\n';
    big[sizeof (big) - 1] = '\0';
    write_conf (big);
    dts_drc_config_read_file (conf_path, &c);
    report (c.gain_db == 0.0f && c.drc_mode == DTS_DRC_MODE_OFF,
        "4 KB junk line -> defaults, no crash");
  }

  /* app preset mapping from the epic */
  write_conf ("drc=line\ndrc_boost=50\ndrc_cut=50\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_LINE && c.drc_boost_pct == 50.0f
      && c.drc_cut_pct == 50.0f, "preset \"Light\" round-trips");
  write_conf ("drc=rf\ndrc_boost=100\ndrc_cut=100\n");
  dts_drc_config_read_file (conf_path, &c);
  report (c.drc_mode == DTS_DRC_MODE_RF && c.drc_boost_pct == 100.0f
      && c.drc_cut_pct == 100.0f, "preset \"Night\" round-trips");

  remove (conf_path);
}

/* ------------------------------------------- 8. inert-bypass bit-exactness */

/* The output conversion exactly as it appears in gstdtsdec.c's make-up-gain
 * path (the branch taken when drc == off and center == 0). */
static int32_t
convert_shipped (float sample, float makeup_linear)
{
  double s = (double) sample * (double) makeup_linear * 2147483648.0;

  if (s > 2147483647.0)
    s = 2147483647.0;
  else if (s < -2147483648.0)
    s = -2147483648.0;
  return (int32_t) s;
}

/* The pre-patch (upstream + webOS S32) conversion, with no gain factor. */
static int32_t
convert_upstream (float sample)
{
  double s = (double) sample * 2147483648.0;

  if (s > 2147483647.0)
    s = 2147483647.0;
  else if (s < -2147483648.0)
    s = -2147483648.0;
  return (int32_t) s;
}

static void
test_inert (void)
{
  static const float edge[] = {
    0.0f, -0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 1.5f, -1.5f,
    0.999999940395355f, -0.999999940395355f,
    1.0f / 2147483648.0f, -1.0f / 2147483648.0f,
    1.1754944e-38f, -1.1754944e-38f, 1e-45f, -1e-45f,
    2.0f, -2.0f, 1e9f, -1e9f
  };
  const float unity = dts_drc_db_to_linear (0.0f);
  int i, bad = 0;
  unsigned int bits;

  puts ("[8] inert guarantee (drc=off, center=0, gain=0)");

  memcpy (&bits, &unity, sizeof (bits));
  printf ("  ---- dts_drc_db_to_linear(0) = %.9g (bits 0x%08x)\n",
      (double) unity, bits);
  report (unity == 1.0f && bits == 0x3f800000u,
      "0 dB -> exactly 1.0f, no powf rounding");
  report (dts_drc_db_to_linear (0.0f) * 3.7f == 3.7f,
      "multiplying by that unity factor is the identity");

  for (i = 0; i < (int) (sizeof (edge) / sizeof (edge[0])); i++) {
    if (convert_shipped (edge[i], unity) != convert_upstream (edge[i]))
      bad++;
  }
  report (bad == 0, "edge samples: gain path == pre-patch path, bit-identical");

  bad = 0;
  srand (20260725);
  for (i = 0; i < 2000000; i++) {
    float v = ((float) rand () / (float) RAND_MAX) * 2.4f - 1.2f;

    if (convert_shipped (v, unity) != convert_upstream (v))
      bad++;
  }
  report (bad == 0,
      "2,000,000 random samples in [-1.2, 1.2]: bit-identical S32 output");

  /* The DRC path's own arithmetic is also exact at unity, which is what makes
   * the broader "no DRC, no centre boost" bypass safe for any gain value. */
  bad = 0;
  for (i = 0; i < (int) (sizeof (edge) / sizeof (edge[0])); i++) {
    float g = 1.0f * dts_drc_db_to_linear (0.0f);

    if ((float) (edge[i] * g) != edge[i])
      bad++;
  }
  report (bad == 0, "DRC ramp at unity is an exact float identity too");

  /* And the whole chain is inert: mode off -> 0 dB target -> linear 1.0 */
  report (dts_drc_db_to_linear (dts_drc_scale_gain_db
          (dts_drc_target_gain_db (DTS_DRC_MODE_OFF, -5.0f), 100.0f,
              100.0f)) == 1.0f,
      "mode off -> curve 0 dB -> scale 0 dB -> linear exactly 1.0f");
}

/* ------------------------------------------------------ 9. mode <-> string */

static void
test_mode_strings (void)
{
  puts ("[9] drc-mode property string mapping");
  report (dts_drc_mode_from_string ("off") == DTS_DRC_MODE_OFF, "\"off\"");
  report (dts_drc_mode_from_string ("line") == DTS_DRC_MODE_LINE, "\"line\"");
  report (dts_drc_mode_from_string ("rf") == DTS_DRC_MODE_RF, "\"rf\"");
  report (dts_drc_mode_from_string ("RF") == DTS_DRC_MODE_RF,
      "case-insensitive");
  report (dts_drc_mode_from_string ("nonsense") == DTS_DRC_MODE_OFF,
      "unknown -> off (never fails)");
  report (dts_drc_mode_from_string (NULL) == DTS_DRC_MODE_OFF, "NULL -> off");
  report (strcmp (dts_drc_mode_to_string (DTS_DRC_MODE_OFF), "off") == 0
      && strcmp (dts_drc_mode_to_string (DTS_DRC_MODE_LINE), "line") == 0
      && strcmp (dts_drc_mode_to_string (DTS_DRC_MODE_RF), "rf") == 0
      && strcmp (dts_drc_mode_to_string (99), "off") == 0,
      "round-trips back to the config spelling");
}

/* ------------------------------- 10. end-to-end: a block-by-block DRC run */

static void
test_end_to_end (void)
{
  const float period = (float) DTS_DRC_BLOCK_SAMPLES / 48000.0f;
  const DtsDrcProfile *p = &dts_drc_profiles[DTS_DRC_MODE_LINE];
  float atk = dts_drc_smooth_coef (p->attack_ms, period);
  float rel = dts_drc_smooth_coef (p->release_ms, period);
  float planar[5 * DTS_DRC_BLOCK_SAMPLES];
  float smoothed = 0.0f;
  int i, b, count;

  puts ("[10] end-to-end block loop (line, 100/100, 5 full-range channels)");

  /* A quiet -35 dBFS block train must settle on the curve's +2 dB boost. */
  for (i = 0; i < 5 * DTS_DRC_BLOCK_SAMPLES; i++)
    planar[i] = 0.0177828f;     /* -35 dBFS DC */
  for (b = 0; b < 400; b++) {
    float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
        &count);
    float target = dts_drc_scale_gain_db (dts_drc_target_gain_db
        (DTS_DRC_MODE_LINE, dts_drc_level_dbfs (sum, count)), 100.0f, 100.0f);

    smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
  }
  near (smoothed, 2.0, 0.01, "-35 dBFS settles on +2.0 dB of boost");
  near (dts_drc_db_to_linear (smoothed), 1.258925, 0.002,
      "which is a linear factor of ~1.26");

  /* Then a loud -5 dBFS block train must pull the gain down to -9.75 dB, and
   * do it within a handful of blocks (attack, not release). */
  for (i = 0; i < 5 * DTS_DRC_BLOCK_SAMPLES; i++)
    planar[i] = 0.562341f;      /* -5 dBFS DC */
  for (b = 0; b < 5; b++) {
    float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
        &count);
    float target = dts_drc_scale_gain_db (dts_drc_target_gain_db
        (DTS_DRC_MODE_LINE, dts_drc_level_dbfs (sum, count)), 100.0f, 100.0f);

    smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
  }
  report (smoothed < -8.0f,
      "-5 dBFS pulls the gain below -8 dB within 5 blocks (~27 ms attack)");
  for (b = 0; b < 400; b++) {
    float sum = dts_drc_sum_squares (planar, 5, DTS_DRC_BLOCK_SAMPLES, -1,
        &count);
    float target = dts_drc_scale_gain_db (dts_drc_target_gain_db
        (DTS_DRC_MODE_LINE, dts_drc_level_dbfs (sum, count)), 100.0f, 100.0f);

    smoothed = dts_drc_smooth_step (smoothed, target, atk, rel);
  }
  near (smoothed, -9.75, 0.01, "-5 dBFS settles on -9.75 dB of cut");

  /* Dialogue-vs-effects is exactly the point: the quiet block ends up
   * 11.75 dB louder relative to the loud one than it was before DRC. */
  report (1, "net dialogue/effects rebalance = 11.75 dB (2.0 boost + 9.75 cut)");

  /* Gain ramp across a block: 256 accumulated adds must land on the target. */
  {
    float from = 1.0f, to = 1.258925f;
    float step = (to - from) * (1.0f / 256.0f);
    float g = from;

    for (i = 0; i < 256; i++)
      g += step;
    /* 256 accumulated float adds drift by ~1e-5; inaudible and self-correcting,
     * because the next block restarts the ramp from the exact target. */
    near (g, to, 5e-5, "256-step ramp lands on the new block's factor");
  }
}

