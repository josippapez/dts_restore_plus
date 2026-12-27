/* Calls luna-send for the plugins.
 *
 * A process started from the media player first gets a copy of every file the
 * player has open, LG's sound devices included, and closes them a moment later.
 * If LG closes and reopens its sound output in that moment, the first close no
 * longer releases it. LG's driver then says "can not open audio renderer.
 * already opened" and deadlocks when the copy is closed: no sound on the TV
 * until a restart (seen on a C5, 33.31.68).
 *
 * So one thread starts them all. It has its own file table with nothing but
 * stdin, stdout and stderr, and a process gets a copy of the table of the thread
 * that starts it.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once

#include <dirent.h>
#include <glib.h>
#include <linux/sched.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#ifndef LUNA_SEND
#define LUNA_SEND "/usr/bin/luna-send"
#endif

typedef struct {
  const gchar *uri, *payload;
  gchar *reply;
  gboolean ok, done;
} LunaCall;

static GMutex luna_call_lock;
static GCond luna_call_done;

static gpointer luna_call_thread (gpointer data)
{
  GAsyncQueue *calls = data;
  DIR *files;

  /* Without a table of its own this thread would close the player's files. */
  if (syscall (SYS_unshare, CLONE_FILES) == 0
      && (files = opendir ("/proc/thread-self/fd")) != NULL) {
    struct dirent *entry;
    while ((entry = readdir (files)) != NULL) {
      int fd = atoi (entry->d_name);
      if (fd > STDERR_FILENO && fd != dirfd (files))
        close (fd);
    }
    closedir (files);
  }

  for (;;) {
    LunaCall *call = g_async_queue_pop (calls);
    const gchar *argv[] = { LUNA_SEND, "-n", "1", "-w", "2000", call->uri, call->payload, NULL };
    /* LG's LD_PRELOAD in the media pipeline breaks luna-send. */
    gchar **env = g_environ_unsetenv (g_get_environ (), "LD_PRELOAD");
    gboolean ok = g_spawn_sync (NULL, (gchar **) argv, env, G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, &call->reply, NULL, NULL, NULL) && call->reply != NULL
        && strstr (call->reply, "\"returnValue\":true") != NULL;

    g_strfreev (env);
    g_mutex_lock (&luna_call_lock);
    call->ok = ok;
    call->done = TRUE;
    g_cond_broadcast (&luna_call_done);
    g_mutex_unlock (&luna_call_lock);
  }
  return NULL;
}

/* Starts the thread. A plugin calls this when it is loaded, before LG opens its
 * sound output, because the thread has the player's files until it closes them. */
static GAsyncQueue *luna_call_start (void)
{
  static gsize calls;

  if (g_once_init_enter (&calls)) {
    GAsyncQueue *queue = g_async_queue_new ();
    g_thread_unref (g_thread_new ("luna-send", luna_call_thread, queue));
    g_once_init_leave (&calls, (gsize) queue);
  }
  return (GAsyncQueue *) calls;
}

/* One call, up to 2 s: never on a streaming thread. TRUE when LG replies
 * returnValue:true. */
static gboolean luna_call (const gchar *uri, const gchar *payload, gchar **reply)
{
  LunaCall call = { uri, payload, NULL, FALSE, FALSE };

  g_async_queue_push (luna_call_start (), &call);
  g_mutex_lock (&luna_call_lock);
  while (!call.done)
    g_cond_wait (&luna_call_done, &luna_call_lock);
  g_mutex_unlock (&luna_call_lock);
  if (reply != NULL)
    *reply = call.reply;
  else
    g_free (call.reply);
  return call.ok;
}
