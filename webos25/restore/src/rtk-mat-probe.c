/* rtk-mat-probe: can the audio chip of a Realtek TV decode TrueHD that comes from memory?
 *
 * LG's player never asks for it. The chip has a decoder for Dolby MAT, the wrapper TrueHD
 * has on HDMI, but only the HDMI input uses it. This hands it 2 seconds of TrueHD test tones
 * through LG's own librpccore.so, in the mode where the decoded sound comes back to the
 * program, so nothing reaches the speakers or a receiver. The same path is tried first with
 * Dolby Digital, which LG's player uses all the time. When that fails, the probe is at
 * fault and its answer about TrueHD means nothing.
 *
 * It writes no file and changes no setting. It does start a decoder on the audio chip, and
 * if that hangs, the TV has no sound until it is restarted.
 *
 * The decoder object has no public header. Its layout was read in the build whose id is in
 * `builds`, so any other build is refused.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <link.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include "truehd-mat.h"

#ifndef PROBE_LIB
#define PROBE_LIB "/usr/lib/librpccore.so"
#endif

/* B4 (W24H) 43.22.79 */
static const char *const builds[] = { "90d367d05e049c1da191cf62ea5e5c204d99452a" };

#define CODING_AC3 0x7f000001
#define FORMAT_AC3 0x15
#define CODING_DTS 0x7f000002   /* for its input buffer, the only size a MAT frame fits in */
#define FORMAT_DTS 0x18
#define DECODER_MAT 47
#define MSG_FORMAT 2
#define OK 0x10000000

/* The decoder object: its functions first, then the values read here. */
enum { FN_DESTROY = 0, FN_PROCESS = 1, FN_GET = 3, FN_ABORT = 6 };
#define DEC_CHANNELS 0x247
#define DEC_RATE 0x248

typedef struct { const uint8_t *data; uint32_t size; int64_t pts_us; uint32_t none[6]; } Input;
typedef struct { void *data; uint32_t room; uint32_t filled; uint32_t eos; int64_t pts; uint32_t none[2]; } Output;
typedef int *(*Create) (uint32_t coding, int rate, uint8_t channels, int format, int settings[14]);
typedef int (*Process) (void *dec, Input * in, int eos);
typedef int (*Get) (void *dec, Output * out);
typedef void (*Abort) (void *dec, int on);
typedef int (*Destroy) (void *dec);
typedef int (*Deliver) (int kind, void *ring, const void *data, size_t size, void *dec);

#define CLIP(name, file) \
  __asm__ (".section .rodata\n.balign 4\n" #name ":\n.incbin \"" file "\"\n" #name "_end:\n.previous\n"); \
  extern const uint8_t name[], name##_end[]
CLIP (tones_ac3, "rtk-probe/tones.ac3");
CLIP (tones_thd, "rtk-probe/tones.thd");

static Deliver lg_deliver;
static int as_mat, formats_sent;

/* librpccore sends the decoder's type to the chip through its own exported DeliverData, so
 * this one is called instead (the program comes first when names are looked up). */
int
DeliverData (int kind, void *ring, const void *data, size_t size, void *dec)
{
  uint32_t message[12];

  if (as_mat && kind == 1 && size == sizeof message) {
    memcpy (message, data, sizeof message);
    if (message[0] == MSG_FORMAT) {
      message[3] = DECODER_MAT;
      formats_sent++;
      /* 4 to 9 and 11 describe the DTS track. 10 has the flags, with the mode in them. */
      memset (message + 4, 0, 6 * sizeof message[0]);
      message[11] = 0;
      return lg_deliver (kind, ring, message, size, dec);
    }
  }
  return lg_deliver (kind, ring, data, size, dec);
}

typedef struct
{
  int *dec;
  int failed, frames;
  volatile int done;
} Feed;

static int
feed (Feed * f, const uint8_t * data, uint32_t size, int64_t pts_us, int eos)
{
  Input in = { data, size, pts_us, { 0 } };
  int ret = ((Process) f->dec[FN_PROCESS]) (f->dec, &in, eos);

  if (ret < 0)
    f->failed = ret;
  f->frames += size != 0;
  return ret;
}

static void *
feed_ac3 (void *data)
{
  Feed *f = data;
  uint32_t frame = 1792, total = tones_ac3_end - tones_ac3;

  for (uint32_t at = 0; at + frame <= total && !f->failed; at += frame)
    feed (f, tones_ac3 + at, frame, at / frame * 32000LL, at + 2 * frame > total);
  f->done = 1;
  return NULL;
}

/* The IEC 61937 header a MAT frame has on HDMI, big-endian like the frame. */
static int
feed_mat_frame (void *data, const uint8_t * frame, uint64_t pts)
{
  static uint8_t burst[TRUEHD_MAT_PERIOD] = { 0xf8, 0x72, 0x4e, 0x1f, 0x00, 0x16, 0xef, 0xf0 };
  Feed *f = data;

  (void) pts;
  memcpy (burst + 8, frame, TRUEHD_MAT_SIZE);
  return feed (f, burst, sizeof burst, f->frames * 20000LL, 0);
}

static void *
feed_truehd (void *data)
{
  Feed *f = data;
  static TruehdMat mat;
  uint32_t total = tones_thd_end - tones_thd, at = 0, size;

  truehd_mat_reset (&mat);
  while (!f->failed && (size = truehd_mat_unit_size (tones_thd + at, total - at)) != 0) {
    truehd_mat_add (&mat, tones_thd + at, size, 0, feed_mat_frame, f);
    at += size;
  }
  if (!f->failed)
    feed (f, tones_thd, 0, f->frames * 20000LL, 1);
  f->done = 1;
  return NULL;
}

static void
stuck (int signal)
{
  static const char text[] = "\nSTUCK: the audio chip did not answer. Restart the TV if it has no sound.\n"
      "RESULT: no answer\n";

  (void) signal;
  if (write (STDOUT_FILENO, text, sizeof text - 1) < 0)
    _exit (4);
  _exit (3);
}

static double
seconds (void)
{
  struct timespec t;

  clock_gettime (CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

/* Decodes one clip. Returns 1 when sound came back. */
static int
run (Create create, const char *name, uint32_t coding, int format, void *(*feeder) (void *))
{
  static int16_t pcm[256 * 1024 / 2];
  int settings[14] = { 0 }, channels = 0, rate = 0, last[8] = { 0 }, cross[8] = { 0 }, ret = 0;
  double sum[8] = { 0 }, start, heard, best = 0;
  uint32_t samples = 0;
  Feed f = { 0 };
  pthread_t thread;

  printf ("\n%s\n", name);
  formats_sent = 0;
  f.dec = create (coding, 48000, 2, format, settings);
  if (f.dec == NULL) {
    printf ("  the audio chip gave no decoder\n");
    return 0;
  }
  pthread_create (&thread, NULL, feeder, &f);
  for (start = heard = seconds (); seconds () - start < 10 && seconds () - heard < 3 && ret != 5;) {
    Output out = { pcm, sizeof pcm, 0, 0, 0, { 0 } };

    ret = ((Get) f.dec[FN_GET]) (f.dec, &out);
    if (ret == 2 || (ret == 1 && !channels)) {
      channels = ((uint8_t *) f.dec)[DEC_CHANNELS];
      rate = f.dec[DEC_RATE / 4];
      printf ("  the chip says: %d channels, %d Hz\n", channels, rate);
      heard = seconds ();
    }
    if (ret == 1 && out.filled && channels > 0 && channels <= 8) {
      for (uint32_t i = 0; i < out.filled / 2; i++) {
        int c = i % channels, v = pcm[i];

        sum[c] += (double) v * v;
        cross[c] += last[c] < 0 && v > 0;
        if (v)
          last[c] = v;
      }
      samples += out.filled / 2 / channels;
      heard = seconds ();
    } else {
      usleep (5000);
    }
  }
  /* A feeder that waits for room gives up on this. */
  ((Abort) f.dec[FN_ABORT]) (f.dec, 1);
  pthread_join (thread, NULL);
  ((Destroy) f.dec[FN_DESTROY]) (f.dec);

  printf ("  sent %d frames%s, got %u samples back\n", f.frames, f.failed ? " (LG's library refused one)" : "", samples);
  if (as_mat && !formats_sent)
    printf ("  the decoder type could not be changed\n");
  for (int c = 0; c < channels && c < 8 && samples; c++) {
    double level = sqrt (sum[c] / samples);

    printf ("  channel %d: level %5.0f, %4.0f Hz\n", c + 1, level, cross[c] * 48000.0 / samples);
    if (level > best)
      best = level;
  }
  /* The tones are at 5793. Half a second of them, in whatever mix the chip makes, is sound. */
  return samples > 24000 && best > 300;
}

static int
find_build (struct dl_phdr_info *info, size_t size, void *data)
{
  char *id = data;

  (void) size;
  if (!strstr (info->dlpi_name, "librpccore.so"))
    return 0;
  for (int i = 0; i < info->dlpi_phnum; i++) {
    const uint8_t *note = (const uint8_t *) info->dlpi_addr + info->dlpi_phdr[i].p_vaddr;
    const uint8_t *end = note + info->dlpi_phdr[i].p_memsz;

    if (info->dlpi_phdr[i].p_type != PT_NOTE)
      continue;
    while (note + 12 <= end) {
      const ElfW (Nhdr) * n = (const void *) note;
      const uint8_t *desc = note + 12 + ((n->n_namesz + 3) & ~3u);

      if (n->n_type == NT_GNU_BUILD_ID && n->n_descsz == 20)
        for (int b = 0; b < 20; b++)
          sprintf (id + 2 * b, "%02x", desc[b]);
      note = desc + ((n->n_descsz + 3) & ~3u);
    }
  }
  return 1;
}

int
main (void)
{
  struct utsname kernel;
  char id[41] = "unknown";
  int known = 0, truehd;
  Create create;
  void *lib;

  setvbuf (stdout, NULL, _IOLBF, 0);
  uname (&kernel);
  printf ("rtk-mat-probe 1, kernel %s\n", kernel.release);
  lib = dlopen (PROBE_LIB, RTLD_NOW);
  if (lib == NULL) {
    printf ("STOPPED: %s\nRESULT: this TV has no Realtek decoder library\n", dlerror ());
    return 2;
  }
  dl_iterate_phdr (find_build, id);
  for (size_t i = 0; i < sizeof builds / sizeof builds[0]; i++)
    known |= !strcmp (id, builds[i]);
  printf ("librpccore build %s\n", id);
  if (!known) {
    printf ("STOPPED: this build isn't known yet, nothing was tried.\nRESULT: unknown firmware\n");
    return 2;
  }
  create = (Create) dlsym (lib, "RTK_Audio_decoder_create");
  lg_deliver = (Deliver) dlsym (lib, "DeliverData");
  if (create == NULL || lg_deliver == NULL) {
    printf ("STOPPED: the library lacks a function\nRESULT: unknown firmware\n");
    return 2;
  }

  signal (SIGALRM, stuck);
  alarm (40);
  if (!run (create, "1. Dolby Digital, to check the probe itself", CODING_AC3, FORMAT_AC3, feed_ac3)) {
    printf ("RESULT: the probe doesn't work on this TV, so TrueHD wasn't tried\n");
    return 1;
  }
  as_mat = 1;
  truehd = run (create, "2. TrueHD", CODING_DTS, FORMAT_DTS, feed_truehd);
  printf (truehd ? "RESULT: YES, the audio chip decodes TrueHD from memory\n"
      : "RESULT: NO, the audio chip gave no sound for TrueHD\n");
  return truehd ? 0 : 1;
}
