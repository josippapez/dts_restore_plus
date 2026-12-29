/* Host test for lgroute.c's route logic. One translation unit: the harness header
 * #includes lgroute.c with its I/O replaced, and each area header adds its cases. */
#include "test-lgroute-harness.h"
#include "test-lgroute-resume.h"
#include "test-lgroute-ownership.h"
#include "test-lgroute-lease.h"
#include "test-lgroute-native-es.h"
#include "test-lgroute-carrier.h"
#include "test-lgroute-delay.h"
#include "test-lgroute-nomodule.h"

int main (int argc, char **argv)
{
  gst_init (&argc, &argv);
  g_assert_cmpint (g_mkdir_with_parents (LGROUTE_INSTANCES "/04260026", 0700), ==, 0);
  g_assert_true (g_file_set_contents (LGROUTE_LEASE, "", -1, NULL));
  g_unlink (ROUTE_LOG);
  g_assert_nonnull (g_mkdtemp (luna_dir));
  g_snprintf (luna_send, sizeof luna_send, "%s/luna-send", luna_dir);
  /* The fake LG remembers the codec it was last given for _p1 (default dts), and with a
   * no-report file there it lists no pipelines. */
  gchar *script = g_strdup_printf ("#!/bin/sh\necho \"$5 $6\" >> %s/log\n"
      "case $5 in *getAudioInputProperty) sleep 0.3; c=$(cat %s/state 2>/dev/null || echo dts);"
      " [ -e %s/no-report ] && echo '{\"returnValue\":true,\"audioInputProperty\":[]}' && exit;"
      " echo '{\"returnValue\":true,\"audioInputProperty\":["
      "{\"codec\":\"ac3\",\"pipelineId\":\"_other\",\"immersive\":\"none\"},"
      "{\"codec\":\"'$c'\",\"pipelineId\":\"_p1\",\"immersive\":\"none\"}]}' ;;"
      " *) echo \"$6\" | sed 's/.*\"codec\":\"\\([a-z0-9]*\\)\".*/\\1/' > %s/state;"
      " echo '{\"returnValue\":true}' ;; esac\n", luna_dir, luna_dir, luna_dir, luna_dir);
  g_assert_true (g_file_set_contents (luna_send, script, -1, NULL));
  g_free (script);
  g_assert_cmpint (g_chmod (luna_send, 0700), ==, 0);
  graph_tests ();
  carrier_tests ();
  resume_tests ();
  restart_tests ();
  slow_start_tests ();
  early_switch_tests ();
  stale_buffer_tests ();
  ownership_tests ();
  mix_state_tests ();
  arm_tests ();
  handoff_tests ();
  lease_tests ();
  race_tests ();
  native_es_tests ();
  delay_tests ();
  no_module_tests ();
  g_print ("LG route: PCM/native ES transport, carrier flags, CAPS changes and failure refusal pass\n");
  return 0;
}
