/* Shared assertion helpers for the DRC host tests (test-drc.c, test-mlp-drc.c).
 * Define NEAR_LABEL_WIDTH before including it: the width of near()'s label column.
 * Needs <stdio.h> and <math.h>. */
#ifndef TEST_REPORT_H
#define TEST_REPORT_H

static int checks = 0;
static int failures = 0;

static void
report (int ok, const char *label)
{
  checks++;
  if (!ok)
    failures++;
  printf ("  %-4s %s\n", ok ? "ok" : "FAIL", label);
}

static void
near (double got, double want, double tol, const char *label)
{
  int ok = fabs (got - want) <= tol;

  checks++;
  if (!ok)
    failures++;
  printf ("  %-4s %-*s got %12.6f  want %12.6f\n", ok ? "ok" : "FAIL",
      NEAR_LABEL_WIDTH, label, got, want);
}

#endif
