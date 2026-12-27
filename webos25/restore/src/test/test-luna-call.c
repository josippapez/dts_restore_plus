/* test-luna-call.c: a process started for luna-send must never hold a copy of the
 * player's open files. LG's sound driver deadlocks when the copy of its sound output
 * is closed while the player opens a new one. The fork handler looks at the new
 * process before it has closed or started anything. */
#include <fcntl.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>

static gchar path[128];
#define LUNA_SEND path
#include "../luna-call.h"

static struct { int forks, copies; } *seen;
static int sound;      /* stands in for /dev/lg/aren0 */
static struct stat device;

/* The thread's own pipes can have the same number, so look at the file itself. */
static void in_child (void)
{
  struct stat file;

  seen->forks++;
  for (int fd = 3; fd < 64; fd++)
    if (fstat (fd, &file) == 0 && file.st_dev == device.st_dev && file.st_ino == device.st_ino)
      seen->copies++;
}

static void open_sound (const gchar *name)
{
  g_assert_cmpint ((sound = open (name, O_RDONLY)), >, 2);
  g_assert_cmpint (fstat (sound, &device), ==, 0);
}

static gpointer many (gpointer data)
{
  for (int i = 0; i < 5; i++) {
    gchar *reply = NULL, *payload = g_strdup_printf ("{\"n\":%d}", GPOINTER_TO_INT (data) * 10 + i);
    g_assert_true (luna_call ("luna://ok", payload, &reply));
    g_assert_nonnull (strstr (reply, payload));
    g_free (payload);
    g_free (reply);
  }
  return NULL;
}

int main (void)
{
  gchar dir[] = "/tmp/luna-call-XXXXXX", *reply = NULL;
  GThread *threads[4];

  g_assert_nonnull (mkdtemp (dir));
  g_snprintf (path, sizeof path, "%s/luna-send", dir);
  g_assert_true (g_file_set_contents (path, "#!/bin/sh\n"
          "[ -z \"$LD_PRELOAD\" ] || exit 3\n"
          "[ \"$5\" = luna://ok ] && echo \"$6 \\\"returnValue\\\":true\" || echo '\"returnValue\":false'\n",
          -1, NULL));
  g_assert_cmpint (g_chmod (path, 0700), ==, 0);
  seen = mmap (NULL, sizeof *seen, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  g_assert_true (seen != MAP_FAILED);
  g_assert_cmpint (pthread_atfork (NULL, NULL, in_child), ==, 0);

  /* Open before the thread starts, so the thread has to close its copy. */
  open_sound (path);
  g_assert_true (luna_call ("luna://ok", "{}", NULL));
  g_assert_cmpint (seen->forks, ==, 1);
  g_assert_cmpint (seen->copies, ==, 0);
  g_assert_cmpint (fcntl (sound, F_GETFD), >=, 0);      /* the player keeps it */

  /* LG opens it again later. */
  close (sound);
  open_sound (path);
  g_assert_false (luna_call ("luna://no", "{}", &reply));
  g_assert_nonnull (strstr (reply, "false"));
  g_free (reply);

  for (int i = 0; i < 4; i++)
    threads[i] = g_thread_new ("caller", many, GINT_TO_POINTER (i));
  for (int i = 0; i < 4; i++)
    g_thread_join (threads[i]);
  g_assert_cmpint (seen->forks, ==, 22);
  g_assert_cmpint (seen->copies, ==, 0);

  g_unlink (path);
  g_assert_false (luna_call ("luna://ok", "{}", &reply));
  g_rmdir (dir);
  g_print ("ok    luna-send never gets the player's open files\n");
  return 0;
}
