/* SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef NATIVE_CMV40_POLICY_H
#define NATIVE_CMV40_POLICY_H
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

typedef enum {
  CMV40_OFF = 0,
  CMV40_ALL = 1,
  CMV40_NO_L2 = 2
} Cmv40Mode;

#ifndef CMV40_POLICY_PATH
#define CMV40_POLICY_PATH "/var/lib/webosbrew/dts25/dv-cmv40"
#endif

/* Fail closed on missing/invalid/insecure settings. Only read a tiny regular
 * root-owned file; no file is ever created or modified by the parser. */
static Cmv40Mode cmv40_read_policy(const char *path, uid_t owner) {
  char buf[16];
  size_t used = 0;
  struct stat st;
  Cmv40Mode result = CMV40_OFF;
  int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
  if (fd < 0) return CMV40_OFF;
  if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_uid != owner ||
      (st.st_mode & 022) != 0) goto done;
  while (used < sizeof buf) {
    ssize_t n = read(fd, buf + used, sizeof buf - used);
    if (n < 0 && errno == EINTR) continue;
    if (n < 0) goto done;
    if (!n) break;
    used += (size_t)n;
  }
  if ((used == 3 && !memcmp(buf, "all", 3)) ||
      (used == 4 && !memcmp(buf, "all\n", 4))) result = CMV40_ALL;
  else if ((used == 5 && !memcmp(buf, "no-l2", 5)) ||
           (used == 6 && !memcmp(buf, "no-l2\n", 6))) result = CMV40_NO_L2;
done:
  close(fd);
  return result;
}
#endif
