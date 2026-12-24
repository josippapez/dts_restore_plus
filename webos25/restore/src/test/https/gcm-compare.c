/* Runs the same random AES-GCM jobs through two builds of nettle 2.7.1 and stops at the first difference.
 *   gcm-compare <one.so> <other.so> <jobs> [16 KB blocks for a speed test, AES-256] */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "aes.h"
#include "gcm.h"

#define MAX 20000

typedef void crypt_fn (struct gcm_ctx *, const struct gcm_key *, void *, nettle_crypt_func *, unsigned, uint8_t *, const uint8_t *);
typedef void data_fn (struct gcm_ctx *, const struct gcm_key *, unsigned, const uint8_t *);
struct lib
{
  void (*set_aes_key) (struct aes_ctx *, unsigned, const uint8_t *);
  nettle_crypt_func *aes_encrypt;
  void (*set_key) (struct gcm_key *, void *, nettle_crypt_func *);
  data_fn *set_iv, *update;
  crypt_fn *encrypt, *decrypt;
  void (*digest) (struct gcm_ctx *, const struct gcm_key *, void *, nettle_crypt_func *, unsigned, uint8_t *);
};

static void *sym (void *h, const char *name)
{
  void *p = dlsym (h, name);
  if (!p) { fprintf (stderr, "missing %s\n", name); exit (2); }
  return p;
}

static struct lib load (const char *path)
{
  struct lib l;
  void *h = dlopen (path, RTLD_NOW | RTLD_LOCAL);
  if (!h) { fprintf (stderr, "%s\n", dlerror ()); exit (2); }
  l.set_aes_key = sym (h, "nettle_aes_set_encrypt_key");
  l.aes_encrypt = sym (h, "nettle_aes_encrypt");
  l.set_key = sym (h, "nettle_gcm_set_key");
  l.set_iv = sym (h, "nettle_gcm_set_iv");
  l.update = sym (h, "nettle_gcm_update");
  l.encrypt = sym (h, "nettle_gcm_encrypt");
  l.decrypt = sym (h, "nettle_gcm_decrypt");
  l.digest = sym (h, "nettle_gcm_digest");
  return l;
}

static void fill (uint8_t *p, int n) { while (n--) *p++ = rand () >> 7; }

int main (int argc, char **argv)
{
  static uint8_t in[MAX + 16], out[2][MAX + 16], aad[600], key[32], iv[64];
  struct lib l[2];
  int t, i, jobs;
  if (argc < 4) { fprintf (stderr, "usage: gcm-compare <one.so> <other.so> <jobs> [speed blocks]\n"); return 2; }
  l[0] = load (argv[1]); l[1] = load (argv[2]); jobs = atoi (argv[3]);
  srand (12345);

  for (t = 0; t < jobs; t++)
    {
      int key_len = 16 + 8 * (rand () % 3), iv_len = rand () % 3 ? 12 : 1 + rand () % 60;
      int aad_len = rand () % 4 ? rand () % 40 : rand () % 600;
      int len = rand () % 8 ? rand () % 700 : rand () % (MAX - 32);
      int decrypt = rand () & 1, in_place = rand () & 1, wrap = rand () % 4 == 0;
      int src_off = rand () % 16, dst_off = rand () % 16;
      unsigned seed = rand ();
      struct gcm_ctx g[2];
      uint8_t tag[2][16];
      fill (key, 32); fill (iv, 64); fill (aad, 600); fill (in, sizeof in);
      memset (g, 0, sizeof g); memset (out, 0, sizeof out);

      for (i = 0; i < 2; i++)
        {
          struct aes_ctx a;
          struct gcm_key k;
          uint8_t *dst = out[i] + dst_off;
          const uint8_t *src = in + src_off;
          int pos = 0;
          memset (&a, 0, sizeof a);
          l[i].set_aes_key (&a, key_len, key);
          l[i].set_key (&k, &a, l[i].aes_encrypt);
          l[i].set_iv (&g[i], &k, iv_len, iv);
          l[i].update (&g[i], &k, aad_len, aad);
          if (wrap) memset (g[i].ctr.b + 12, 255, 4);        /* the 32-bit counter wraps in this job */
          if (in_place) { memcpy (dst, src, len); src = dst; }
          srand (seed);                                      /* the same pieces for both */
          while (pos < len)
            {
              int n = 16 * (1 + rand () % 80);
              if (rand () % 3 == 0 || n > len - pos) n = len - pos;
              (decrypt ? l[i].decrypt : l[i].encrypt) (&g[i], &k, &a, l[i].aes_encrypt, n, dst + pos, src + pos);
              pos += n;
            }
          l[i].digest (&g[i], &k, &a, l[i].aes_encrypt, 16, tag[i]);
        }
      srand (seed + t);
      if (memcmp (out[0], out[1], sizeof out[0]) || memcmp (tag[0], tag[1], 16) || memcmp (&g[0], &g[1], sizeof g[0]))
        { printf ("DIFFERENT at job %d: key %d, length %d, decrypt %d, in place %d\n", t, key_len, len, decrypt, in_place); return 1; }
    }
  printf ("%d random jobs identical\n", jobs);

  for (t = 0; argc > 4 && t < 2; t++)
    {
      struct aes_ctx a;
      struct gcm_key k;
      struct gcm_ctx g;
      struct timespec x, y;
      int blocks = atoi (argv[4]);
      double s;
      l[t].set_aes_key (&a, 32, key); l[t].set_key (&k, &a, l[t].aes_encrypt); l[t].set_iv (&g, &k, 12, iv);
      clock_gettime (CLOCK_MONOTONIC, &x);
      for (i = 0; i < blocks; i++) l[t].decrypt (&g, &k, &a, l[t].aes_encrypt, 16384, out[0], out[0]);
      clock_gettime (CLOCK_MONOTONIC, &y);
      s = (y.tv_sec - x.tv_sec) + (y.tv_nsec - x.tv_nsec) / 1e9;
      printf ("%s: %.0f Mbit/s\n", argv[t + 1], blocks * 16384.0 * 8 / 1e6 / s);
    }
  return 0;
}
