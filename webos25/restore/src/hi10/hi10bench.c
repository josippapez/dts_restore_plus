/* SPDX-License-Identifier: LGPL-2.1-or-later
 * hi10bench.c -- how fast a TV decodes 10-bit H.264, without a player or a screen.
 *
 * hi10bench FILE [-t threads] [-r rate] [-b pictures] [-n pictures] [-m]
 *   without -r   flat out
 *   -r 23.976    at the film's pace: a picture is late when it isn't ready at its time.
 *                -b says how many finished pictures wait for the screen (default 6)
 *   -m           prints the MD5 of all 10-bit pictures, for comparing with FFmpeg
 * The file is read into memory first. Every picture is dithered to 8 bit as in the player.
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/md5.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>

#include "hi10pic.h"

static double
now (void)
{
  struct timespec t;

  clock_gettime (CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

static int
by_size (const void *a, const void *b)
{
  double x = *(const double *) a, y = *(const double *) b;

  return (x > y) - (x < y);
}

static int
cpus_possible (void)
{
  int first = 0, last = 0;
  FILE *f = fopen ("/sys/devices/system/cpu/possible", "r");

  if (f != NULL) {
    if (fscanf (f, "%d-%d", &first, &last) != 2)
      last = 0;
    fclose (f);
  }
  return last + 1;
}

static void
print_line (const char *path)
{
  char line[200] = "?";
  FILE *f = fopen (path, "r");

  if (f != NULL) {
    if (fgets (line, sizeof line, f) != NULL)
      line[strcspn (line, "\n")] = 0;
    fclose (f);
  }
  printf ("  %s: %s\n", path, line);
}

int
main (int argc, char **argv)
{
  int threads = cpus_possible (), opt, max = 1 << 30, ahead = 6, md5_wanted = 0;
  double rate = 0;

  while ((opt = getopt (argc, argv, "t:r:b:n:m")) != -1) {
    if (opt == 't') threads = atoi (optarg);
    else if (opt == 'r') rate = atof (optarg);
    else if (opt == 'b') ahead = atoi (optarg);
    else if (opt == 'n') max = atoi (optarg);
    else if (opt == 'm') md5_wanted = 1;
    else return 2;
  }
  if (optind >= argc) {
    fprintf (stderr, "usage: hi10bench FILE [-t threads] [-r rate] [-b pictures] [-n pictures] [-m]\n");
    return 2;
  }

  AVFormatContext *in = NULL;
  if (avformat_open_input (&in, argv[optind], NULL, NULL) < 0
      || avformat_find_stream_info (in, NULL) < 0) {
    fprintf (stderr, "can't read %s\n", argv[optind]);
    return 1;
  }
  int stream = av_find_best_stream (in, AVMEDIA_TYPE_VIDEO, -1, -1, NULL, 0);
  if (stream < 0)
    return 1;

  AVPacket **packets = NULL, *packet = av_packet_alloc ();
  int count = 0;
  size_t bytes = 0;
  while (count < max && av_read_frame (in, packet) >= 0) {
    if (packet->stream_index == stream) {
      packets = realloc (packets, (count + 1) * sizeof *packets);
      packets[count++] = av_packet_clone (packet);
      bytes += packet->size;
    }
    av_packet_unref (packet);
  }

  AVCodecContext *dec = avcodec_alloc_context3 (avcodec_find_decoder (AV_CODEC_ID_H264));
  avcodec_parameters_to_context (dec, in->streams[stream]->codecpar);
  dec->thread_count = threads;
  dec->thread_type = FF_THREAD_FRAME;
  if (avcodec_open2 (dec, NULL, NULL) < 0)
    return 1;

  size_t stride = (dec->width + 15) & ~15, rows = (dec->height + 15) & ~15;
  uint8_t *out = av_malloc (stride * rows * 3 / 2);
  double *took = calloc (count + 1, sizeof *took), *cpu_gap = calloc (count + 1, sizeof *cpu_gap);
  struct AVMD5 *md5 = av_md5_alloc ();
  AVFrame *frame = av_frame_alloc ();
  int shown = 0, sent = 0, late = 0, ended = 0;
  double worst_late = 0, dither = 0, start, last, first = 0;

  av_md5_init (md5);
  print_line ("/sys/devices/system/cpu/online");
  start = last = now ();
  for (;;) {
    int got = avcodec_receive_frame (dec, frame);

    if (got == AVERROR (EAGAIN)) {
      if (sent < count)
        avcodec_send_packet (dec, packets[sent++]);
      else if (!ended++)
        avcodec_send_packet (dec, NULL);
      continue;
    }
    if (got < 0)
      break;

    const AVPixFmtDescriptor *format = av_pix_fmt_desc_get (frame->format);
    double t0 = now (), t1;
    if (format->comp[0].depth == 8 || format->comp[0].depth > 10 || format->log2_chroma_h != 1) {
      fprintf (stderr, "%s is not what this is for\n", format->name);
      return 1;
    }
    hi10_to_nv12 (out, out + stride * rows, stride, (const uint8_t * const *) frame->data,
        frame->linesize, frame->width, frame->height, format->comp[0].depth);
    t1 = now ();
    dither += t1 - t0;
    if (md5_wanted)
      for (int p = 0; p < 3; p++)
        for (int y = 0; y < (p ? (frame->height + 1) / 2 : frame->height); y++)
          av_md5_update (md5, frame->data[p] + y * frame->linesize[p],
              2 * (p ? (frame->width + 1) / 2 : frame->width));
    took[shown] = t1 - last;
    last = t1;
    if (shown == 0)
      first = t1 - start;
    if (rate > 0) {
      /* The screen starts once `ahead` pictures wait and then takes one at each tick. */
      static double base;

      if (shown == ahead - 1)
        base = t1;
      if (shown >= ahead) {
        double due = base + shown / rate, free_at = base + (shown + 1 - ahead) / rate;

        if (t1 > due) {
          late++;
          if (t1 - due > worst_late)
            worst_late = t1 - due;
        }
        if (free_at > t1) {
          struct timespec t = { (time_t) (free_at - t1), (free_at - t1 - (time_t) (free_at - t1)) * 1e9 };

          nanosleep (&t, NULL);
        }
      }
    }
    shown++;
    av_frame_unref (frame);
  }

  double all = now () - start;
  struct rusage use;
  getrusage (RUSAGE_SELF, &use);
  double cpu = use.ru_utime.tv_sec + use.ru_utime.tv_usec / 1e6 + use.ru_stime.tv_sec + use.ru_stime.tv_usec / 1e6;
  double film = count / (av_q2d (in->streams[stream]->avg_frame_rate) ?: 24);

  qsort (took, shown, sizeof *took, by_size);
  print_line ("/sys/devices/system/cpu/online");
  print_line ("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq");
  printf ("%s %zu-bit, %d threads, %dx%d, %.1f Mbit/s\n", argv[optind], 8 * sizeof (void *),
      threads, dec->width, dec->height, bytes * 8 / film / 1e6);
  printf ("%d pictures in %.2f s: %.1f a second, processor time %.2f s (%.1f ms a picture), first after %.0f ms\n",
      shown, all, shown / all, cpu, cpu * 1000 / shown, first * 1000);
  if (rate > 0)
    printf ("at %.3f a second with %d waiting: %d late, the worst by %.0f ms\n", rate, ahead, late, worst_late * 1000);
  else if (shown)
    printf ("gap between pictures: median %.1f ms, p99 %.1f, longest %.1f\n", took[shown / 2] * 1000,
        took[shown * 99 / 100] * 1000, took[shown - 1] * 1000);
  printf ("dither %.2f ms a picture, memory at most %ld MB\n", dither * 1000 / (shown ? shown : 1), use.ru_maxrss / 1024);
  if (md5_wanted) {
    uint8_t sum[16];

    av_md5_final (md5, sum);
    printf ("md5 ");
    for (int i = 0; i < 16; i++)
      printf ("%02x", sum[i]);
    printf ("\n");
  }
  return 0;
}
