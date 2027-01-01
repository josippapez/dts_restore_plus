/* SPDX-License-Identifier: LGPL-2.1-or-later */
/*
 * edidhdmi.c - lists DTS and DTS-HD on the C1's HDMI input that earc_route plays.
 *
 * With Pass Through to an eARC receiver, LG gives every HDMI input the
 * receiver's own list of formats, but its arccontroller leaves DTS out of it on
 * webOS 6. earc_route's parameter "hdmi" names the one input whose DTS it sends
 * on (webos25/kmod/target/legacy-audio/hdmi.h). A device sends DTS only if that
 * input's EDID lists it.
 *
 * eim loads this library through LD_PRELOAD. libhdmi-conn-protocol builds an
 * input's EDID in _EDID_CTRL_GetEDIDTable(input, ...) and takes the audio list
 * from _EDID_CTRL_GetAudioBlockbyType(), both through its PLT, so the
 * definitions below run instead. LG's other lists (Digital Sound Output on Auto
 * or PCM, or no eARC), the other inputs, and every input while "hdmi" is 0 or
 * the module is not loaded, get LG's bytes unchanged. No LG file changes.
 *
 * While the module's "hdmi_optical" is 1, which the boot script sets for Pass
 * Through to a receiver on optical, LG uses a list of its own, and any of them
 * with AC-3 gets DTS alone: optical has no room for DTS-HD.
 *
 * An EDID is 256 bytes, and LG's 4K ones have as few as 1 to 3 left. LG's
 * builder returns an error when its blocks do not fit; the input then gets DTS
 * alone, or LG's own list.
 *
 * edidaudio.c is the webOS 25 and 26 library; it is not loaded on webOS 6.
 */
#define _GNU_SOURCE
#include <string.h>

#include "edidhdmi.h"

/* CTA-861 audio format codes. */
enum { FMT_AC3 = 2, FMT_DTS = 7, FMT_DTS_HD = 11, FMT_MAT = 12 };

int
edidhdmi_add (const unsigned char *in, int formats, unsigned char out[EDIDHDMI_BLOCK_MAX])
{
  /* What earc_route sends on: DTS 5.1 at 48 kHz, 1536 kbit/s, and DTS-HD MA and
   * DTS:X, 8 channels at 48, 96 and 192 kHz. */
  static const unsigned char dts[6] = { FMT_DTS << 3 | 5, 0x04, 0xc0, FMT_DTS_HD << 3 | 7, 0x54, 0x03 };
  int len = in[0] & 0x1f, at = len, ac3 = 0, more = 3 * formats;

  if (in[0] >> 5 != 1 || len % 3 != 0 || 1 + len + more > EDIDHDMI_BLOCK_MAX)
    return 0;
  for (int i = 0; i < len; i += 3) {
    int fmt = in[1 + i] >> 3 & 0xf;
    if (fmt == FMT_DTS || fmt == FMT_DTS_HD)
      return 0;
    if (fmt == FMT_AC3)
      ac3 = 1;
    /* LG lists MAT last, after DTS. */
    if (fmt == FMT_MAT && at == len)
      at = i;
  }
  if (!ac3)
    return 0;
  out[0] = 1 << 5 | (len + more);
  memcpy (out + 1, in + 1, at);
  memcpy (out + 1 + at, dts, more);
  memcpy (out + 1 + at + more, in + 1 + at, len - at);
  return 1;
}

#ifndef EDIDHDMI_NO_HOOK
#include <dlfcn.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

#define TABLE_SYM "_Z23_EDID_CTRL_GetEDIDTablehP16EDID_CTRL_PARAMSPhPi"
#define BLOCK_SYM "_Z30_EDID_CTRL_GetAudioBlockbyType17EDID_AUDIO_TYPE_T"

typedef int (*get_table_fn) (unsigned char, void *, unsigned char *, int *);
typedef const unsigned char *(*get_block_fn) (int);

static get_table_fn real_table;
static get_block_fn real_block;
/* LG's buffer for the receiver's list. */
static const unsigned char *earc_list;
static pthread_once_t once = PTHREAD_ONCE_INIT;
/* What this thread's EDID is to list besides LG's formats (edidhdmi_add), whether
 * the receiver is on optical, and whether the list took them. */
static __thread int formats, optical, added;

static void
init (void)
{
  real_table = (get_table_fn) dlsym (RTLD_NEXT, TABLE_SYM);
  real_block = (get_block_fn) dlsym (RTLD_NEXT, BLOCK_SYM);
  earc_list = (const unsigned char *) dlsym (RTLD_NEXT, "edid_audio_earc_dynamic");
}

/* A parameter of earc_route, 1 to 4, or 0. */
static int
parameter (const char *path)
{
  char c = '0';
  int fd = open (path, O_RDONLY | O_CLOEXEC);

  if (fd < 0)
    return 0;
  if (read (fd, &c, 1) != 1)
    c = '0';
  close (fd);
  return c >= '1' && c <= '4' ? c - '0' : 0;
}

/* For the boot script and report-tv.sh: what the routed input's list last came to. */
static void
report (int input, int listed)
{
  static const char *const what[] = { "no room for DTS\n", "DTS\n", "DTS and DTS-HD\n" };
  char line[32] = "hdmi0: ";

  line[4] += input;
  strcat (line, what[listed]);
  mkdir (EDIDHDMI_DIR, 0755);
  int fd = open (EDIDHDMI_STATE, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0644);
  if (fd < 0)
    return;
  if (write (fd, line, strlen (line)) < 0) {
    /* Only a report. */
  }
  close (fd);
}

/* input is the socket's number: LG makes it the EDID's CEC address, input.0.0.0. */
int
_Z23_EDID_CTRL_GetEDIDTablehP16EDID_CTRL_PARAMSPhPi (unsigned char input, void *params,
    unsigned char *out, int *size)
{
  pthread_once (&once, init);
  if (!input || parameter (EDIDHDMI_INPUT) != input)
    return real_table (input, params, out, size);
  int result;
  optical = parameter (EDIDHDMI_OPTICAL) == 1;
  for (formats = optical ? 1 : 2;; formats--) {
    added = 0;
    result = real_table (input, params, out, size);
    if (result == 0 || !added)
      break;
  }
  /* formats is 0 here only after no longer list did fit. */
  if (added || formats == 0)
    report (input, formats);
  formats = 0;
  return result;
}

/* The caller copies the block before it asks for another one. */
const unsigned char *
_Z30_EDID_CTRL_GetAudioBlockbyType17EDID_AUDIO_TYPE_T (int type)
{
  static __thread unsigned char longer[EDIDHDMI_BLOCK_MAX];

  pthread_once (&once, init);
  const unsigned char *block = real_block (type);
  if (!block || (block != earc_list && !optical) || !formats || !edidhdmi_add (block, formats, longer))
    return block;
  added = 1;
  return longer;
}
#endif
