/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * earcdtsx.c - lists DTS:X for an eARC receiver that lists DTS-HD without it.
 *
 * An LG SN8Y decodes DTS:X but its DTS-HD SAD (5f 54 01) lacks the DTS:X bit,
 * so LG mixes DTS:X from an HDMI input on its way to eARC (Sndout EARC
 * Outputtype 2,10,0,0,1) and the soundbar gets no DTS:X. With the bit set
 * (5f 54 03), LG picks DTS:X itself (2,11,0,0,0). Measured on a C4, 33.31.68
 * (issue #51).
 *
 * arccontroller loads this library through LD_PRELOAD, only while the opt-in
 * is on. It reads the receiver's capability data with one VIDIOC_G_EXT_CTRLS
 * call, and the definition of ioctl() below sets the bit in the reply before
 * arccontroller parses it. No LG file changes, and no address of one build.
 */
#define _GNU_SOURCE
#include <string.h>

#include "earcdtsx.h"

#define DTS_HD 11
#define DTSX_BIT 0x02

int
earcdtsx_patch (unsigned char *cds, size_t n, unsigned char sad[3])
{
  if (n > EARCDTSX_CDS_SIZE)
    n = EARCDTSX_CDS_SIZE;
  if (n < 2 || cds[0] != 1)
    return -1;
  int found = 0;
  size_t pos = 1;
  /* LG's walk: blocks of [id][length][payload]; only block 1 holds CTA data
   * blocks, and LG steps over any other block by 1 + length. */
  for (int guard = 0; guard < 300 && pos + 1 < n; guard++) {
    unsigned id = cds[pos] & 0x1f;
    if (id == 0)
      break;
    if (id != 1) {
      pos += 1 + cds[pos + 1];
      continue;
    }
    size_t end = pos + 2 + cds[pos + 1];
    if (end > n)
      end = n;
    size_t p = pos + 2;
    while (p < end) {
      unsigned tag = cds[p] >> 5, len = cds[p] & 0x1f;
      if (p + 1 + len > end)
        break;
      if (tag == 1) {
        for (size_t s = p + 1; s + 3 <= p + 1 + len; s += 3) {
          if (((cds[s] >> 3) & 0x0f) != DTS_HD)
            continue;
          if (!found++ && sad)
            memcpy (sad, cds + s, 3);
          cds[s + 2] |= DTSX_BIT;
        }
      }
      p += 1 + len;
    }
    pos = end;
  }
  return found;
}

#ifndef EARCDTSX_NO_HOOK
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

typedef int (*ioctl_fn) (int, unsigned long, ...);

static ioctl_fn real;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static char said[96];

static void
init (void)
{
  real = (ioctl_fn) dlsym (RTLD_NEXT, "ioctl");
}

/* For the boot script and report-tv.sh, written when the verdict changes. */
static void
report (int found, const unsigned char *sad)
{
  char line[sizeof said];
  if (found < 0)
    snprintf (line, sizeof line, "waiting: no capability data from the receiver\n");
  else if (found == 0)
    snprintf (line, sizeof line, "off: the receiver lists no DTS-HD\n");
  else
    snprintf (line, sizeof line, "dtsx %02x%02x%02x->%02x%02x%02x\n", sad[0], sad[1], sad[2],
        sad[0], sad[1], sad[2] | DTSX_BIT);
  pthread_mutex_lock (&lock);
  if (strcmp (line, said) != 0) {
    strcpy (said, line);
    mkdir (EARCDTSX_DIR, 0755);
    int fd = open (EARCDTSX_STATE, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd >= 0) {
      if (write (fd, line, strlen (line)) < 0) {
        /* Nothing to do: the verdict is only informative. */
      }
      close (fd);
    }
  }
  pthread_mutex_unlock (&lock);
}

int
ioctl (int fd, unsigned long request, ...)
{
  va_list ap;
  va_start (ap, request);
  void *arg = va_arg (ap, void *);
  va_end (ap);
  pthread_once (&once, init);
  int ret = real (fd, request, arg);
  if (ret < 0 || request != VIDIOC_G_EXT_CTRLS || !arg)
    return ret;
  struct v4l2_ext_controls *c = arg;
  for (unsigned i = 0; c->controls && i < c->count; i++) {
    struct v4l2_ext_control *x = &c->controls[i];
    if (x->id != EARCDTSX_CTRL || !x->ptr || x->size < EARCDTSX_CDS_OFFSET + 2)
      continue;
    unsigned char sad[3];
    int found = earcdtsx_patch ((unsigned char *) x->ptr + EARCDTSX_CDS_OFFSET,
        x->size - EARCDTSX_CDS_OFFSET, sad);
    report (found, sad);
  }
  return ret;
}
#endif
