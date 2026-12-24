/* gstsoupfast.c -- libgstsoup.so for webOS 6 (LG C1) and webOS 5 (LG CX): LG's own HTTP plugin,
 * with a faster libnettle loaded first.
 *
 * LG's player reads https:// films through souphttpsrc -> libsoup -> GnuTLS -> libnettle.so.4,
 * whose AES-GCM runs in software: 134 Mbit/s on a C1. The boot script puts this file in front of
 * LG's plugin directory, and GStreamer keeps the first plugin of a name. When the player asks for
 * souphttpsrc, this loads libnettle.so.4 from its own directory and then hands out LG's plugin.
 * The loader matches libraries by soname, so the GnuTLS that LG's code loads later gets that
 * libnettle. No LG file is replaced: connmand and everything else keep LG's libnettle.
 *
 * Anything that goes wrong leaves LG's plugin working with LG's libnettle.
 *
 * License: LGPL-2.1-or-later
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#ifndef LG_SOUP
#define LG_SOUP "/usr/lib/gstreamer-1.0/libgstsoup.so"
#endif
#ifndef HTTPS_LOG
#define HTTPS_LOG "/run/dts25/https.log"        /* the boot script creates it for the player's user */
#endif
#define NETTLE "libnettle.so.4"

/* GstPluginDesc of gst/gstplugin.h, the same in every GStreamer 1.x. */
struct plugin_desc
{
  int major_version, minor_version;
  const char *name, *description;
  int (*plugin_init) (void *plugin);
  const char *version, *license, *source, *package, *origin, *release_datetime;
  void *reserved[4];
};

static void note (const char *what, const char *why)
{
  char line[256];
  int n = snprintf (line, sizeof line, "%d %s%s%s\n", (int) getpid (), what, why ? ": " : "", why ? why : "");
  int fd = open (HTTPS_LOG, O_WRONLY | O_APPEND | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0)
    return;
  if (n >= (int) sizeof line)
    n = sizeof line - 1;
  if (write (fd, line, n) < 0) { }
  close (fd);
}

static void load_nettle (void)
{
  char path[256];
  Dl_info me;
  const char *slash;
  void *loaded = dlopen (NETTLE, RTLD_NOW | RTLD_NOLOAD);

  /* Two copies in one process would be used side by side, by whatever loaded each. */
  if (loaded)
    {
      dlclose (loaded);
      note ("LG's libnettle stays, it was loaded first", NULL);
      return;
    }
  if (!dladdr ((void *) load_nettle, &me) || !me.dli_fname || !(slash = strrchr (me.dli_fname, '/')) ||
      snprintf (path, sizeof path, "%.*s/" NETTLE, (int) (slash - me.dli_fname), me.dli_fname) >= (int) sizeof path)
    return;
  /* Never closed: GnuTLS uses it until the player ends. */
  if (dlopen (path, RTLD_NOW | RTLD_LOCAL))
    note ("fast libnettle loaded", NULL);
  else
    note ("LG's libnettle stays", dlerror ());
}

/* Called once per process, by GStreamer, under its plugin loading lock. */
__attribute__ ((visibility ("default")))
const void *gst_plugin_soup_get_desc (void)
{
  /* GStreamer refuses a plugin for another major version, so a missing LG plugin is an error in
   * its log and not a crash. */
  static const struct plugin_desc none = { 0, 0, "soup", "LG's plugin could not be loaded", NULL,
    "0", "LGPL", "soup", "dts_restore_plus", "https://github.com/josippapez/dts_restore_plus", NULL, { NULL } };
  const void *(*get_desc) (void);
  const void *desc;
  void *lg;

  load_nettle ();
  if (!(lg = dlopen (LG_SOUP, RTLD_NOW | RTLD_LOCAL)))
    note ("LG's plugin could not be loaded", dlerror ());
  else if ((get_desc = (const void *(*) (void)) dlsym (lg, "gst_plugin_soup_get_desc")) && (desc = get_desc ()))
    return desc;
  else if ((desc = dlsym (lg, "gst_plugin_desc")))
    return desc;
  return &none;
}
