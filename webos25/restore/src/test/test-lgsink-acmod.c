/* lgsink-acmod.c against a library built like LG's sink: imports through the PLT,
 * bound at load time, the table read-only afterwards. */
#define _GNU_SOURCE
#include "../lgsink-acmod.h"
#include <assert.h>
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

static int seven_one;
static int wanted (void) { return seven_one; }

/* Bytes of LG's sink mapped writable. */
static unsigned long writable_pages (void)
{
  unsigned long from, to, bytes = 0;
  char line[512], flags[8];
  FILE *maps = fopen ("/proc/self/maps", "r");
  while (fgets (line, sizeof line, maps))
    if (strstr (line, "/libgstlgaudiosink.so") && sscanf (line, "%lx-%lx %7s", &from, &to, flags) == 3
        && flags[1] == 'w')
      bytes += to - from;
  fclose (maps);
  return bytes;
}

int main (int argc, char **argv)
{
  assert (argc == 3);
  assert (!lgsink_acmod_hook (wanted));         /* LG's sink isn't loaded */
  /* GStreamer opens its plugins locally too */
  void *aa = dlopen (argv[1], RTLD_NOW | RTLD_GLOBAL), *sink = dlopen (argv[2], RTLD_NOW | RTLD_LOCAL);
  if (!sink) { fprintf (stderr, "%s\n", dlerror ()); return 1; }
  void (*start) (void) = (void (*) (void)) dlsym (sink, "lgsink_start");
  void (*flush) (void) = (void (*) (void)) dlsym (sink, "lgsink_flush");
  int (*seen)[8] = dlsym (aa, "seen"), *pushes = dlsym (aa, "pushes");

  unsigned long before = writable_pages ();

  start ();
  assert (seen[0][0] == 7 && seen[1][0] == 7);
  assert (lgsink_acmod_hook (wanted) && lgsink_acmod_hook (wanted));
  start ();                                     /* not ours, or not 7.1 */
  assert (seen[0][1] == 7 && seen[1][1] == 7);
  seven_one = 1;
  start ();
  assert (seen[0][2] == 21 && seen[1][2] == 21);
  flush ();
  assert (seen[0][3] == 7 && seen[1][3] == 7);
  seven_one = 0;
  start ();
  assert (seen[0][4] == 7 && seen[1][4] == 7 && pushes[0] == 5 && pushes[1] == 5);
  /* Nothing of the library stays writable that wasn't before. */
  assert (writable_pages () == before);
  puts ("LG's sink: 7.1 in both start events, off again, flushes untouched pass");
  return 0;
}
