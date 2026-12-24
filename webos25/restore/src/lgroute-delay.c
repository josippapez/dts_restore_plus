/* LG's "Delay InputOutput" ALSA control, the one its AV sync setting ends in.
 * A read gives {port, ms} for ADEC0 to ADEC3 first; a write takes {input, port,
 * ms, output, ms}. Both are the same in every webOS 22 to 26 kernel read so far;
 * only the length of the read differs (37 to 42).
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#define _GNU_SOURCE
#include "lgroute-delay.h"
#include <errno.h>
#include <fcntl.h>
#include <sound/asound.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define PORTS 4
#define MAX_MS 250          /* LG's driver refuses more */
#define INPUT_ADEC 1
#define NO_OUTPUT 0         /* leaves every output's own delay alone */

static int control (int fd, struct snd_ctl_elem_id *id)
{
  struct snd_ctl_elem_info info;
  memset (&info, 0, sizeof info);
  info.id.iface = SNDRV_CTL_ELEM_IFACE_MIXER;
  snprintf ((char *) info.id.name, sizeof info.id.name, "Delay InputOutput");
  if (ioctl (fd, SNDRV_CTL_IOCTL_ELEM_INFO, &info) < 0)
    return -1;
  if (info.type != SNDRV_CTL_ELEM_TYPE_INTEGER || info.count < 2 * PORTS || info.count > 128
      || (info.access & SNDRV_CTL_ELEM_ACCESS_READWRITE) != SNDRV_CTL_ELEM_ACCESS_READWRITE) {
    errno = ENOTSUP;
    return -1;
  }
  *id = info.id;
  return 0;
}

int lgroute_delay_get (int port)
{
  struct snd_ctl_elem_value value;
  const long *read = value.value.integer.value;
  int fd = open ("/dev/snd/controlC0", O_RDONLY | O_CLOEXEC), ms = -1;
  memset (&value, 0, sizeof value);
  if (fd >= 0 && port >= 0 && port < PORTS && control (fd, &value.id) == 0
      && ioctl (fd, SNDRV_CTL_IOCTL_ELEM_READ, &value) >= 0
      && read[0] == 0 && read[2] == 1 && read[4] == 2 && read[6] == 3
      && read[2 * port + 1] >= 0 && read[2 * port + 1] <= MAX_MS)
    ms = (int) read[2 * port + 1];
  if (fd >= 0)
    close (fd);
  return ms;
}

int lgroute_delay_set (int port, int ms)
{
  struct snd_ctl_elem_value value;
  int fd = open ("/dev/snd/controlC0", O_RDWR | O_CLOEXEC), ok = -1;
  memset (&value, 0, sizeof value);
  if (fd >= 0 && port >= 0 && port < PORTS && ms >= 0 && ms <= MAX_MS && control (fd, &value.id) == 0) {
    value.value.integer.value[0] = INPUT_ADEC;
    value.value.integer.value[1] = port;
    value.value.integer.value[2] = ms;
    value.value.integer.value[3] = NO_OUTPUT;
    ok = ioctl (fd, SNDRV_CTL_IOCTL_ELEM_WRITE, &value) < 0 ? -1 : 0;
  }
  if (fd >= 0)
    close (fd);
  return ok;
}
