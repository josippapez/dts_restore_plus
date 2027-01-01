/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Host test for edidhdmi.c: edidhdmi_add() adds DTS, or DTS and DTS-HD, to the
 * list LG gives an HDMI input for a receiver, and leaves other lists alone. The
 * hooks run over stand-ins for LG's two functions and earc_route's parameters. */
#define _GNU_SOURCE
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../edidhdmi.h"
#undef EDIDHDMI_INPUT
#undef EDIDHDMI_OPTICAL
#undef EDIDHDMI_DIR
#undef EDIDHDMI_STATE
static char dir[] = "/tmp/test-edidhdmi.XXXXXX", input_path[64], optical_path[64], state_path[64];
#define EDIDHDMI_INPUT input_path
#define EDIDHDMI_OPTICAL optical_path
#define EDIDHDMI_DIR dir
#define EDIDHDMI_STATE state_path
#define dlsym lg_symbol
#include "../edidhdmi.c"
#undef dlsym

/* LG's lists: the receiver's, and two of its own, with and without AC-3. */
unsigned char edid_audio_earc_dynamic[] = "\x29\x09\x57\x07\x15\x07\x50\x57\x07\x01";
static const unsigned char lg_ac3[] = "\x26\x09\x57\x07\x15\x07\x50", lg_pcm[] = "\x23\x09\x57\x07";
static int list, room;

static const unsigned char *
lg_block (int type)
{
  return type == 0 ? edid_audio_earc_dynamic : type == 1 ? lg_ac3 : lg_pcm;
}

/* As LG's builder: an error when the list does not fit. */
static int
lg_table (unsigned char input, void *params, unsigned char *out, int *size)
{
  const unsigned char *block = _Z30_EDID_CTRL_GetAudioBlockbyType17EDID_AUDIO_TYPE_T (list);
  (void) input;
  (void) params;
  *size = 1 + (block[0] & 0x1f);
  if (*size > room)
    return -1;
  memcpy (out, block, *size);
  return 0;
}

void *
lg_symbol (void *handle, const char *name)
{
  (void) handle;
  return strcmp (name, TABLE_SYM) == 0 ? (void *) lg_table : strcmp (name, BLOCK_SYM) == 0 ? (void *) lg_block
         : (void *) edid_audio_earc_dynamic;
}

static void
put (const char *path, const char *text)
{
  FILE *f = fopen (path, "w");
  assert (f && fputs (text, f) >= 0 && fclose (f) == 0);
}

/* The list input 1 gets, and what the library says about it. */
static void
table (int type, int space, const char *want, int length, const char *said)
{
  unsigned char out[256];
  char line[32] = "";
  int size = 0;
  remove (state_path);
  list = type;
  room = space;
  assert (_Z23_EDID_CTRL_GetEDIDTablehP16EDID_CTRL_PARAMSPhPi (1, NULL, out, &size) == 0);
  assert (size == length && memcmp (out, want, length) == 0);
  FILE *f = fopen (state_path, "r");
  if (f) {
    assert (fgets (line, sizeof line, f));
    fclose (f);
  }
  assert (strcmp (line, said) == 0);
}
#define TABLE(type, space, want, said) table (type, space, want, sizeof (want) - 1, said)

static void
test_hooks (void)
{
  assert (mkdtemp (dir));
  snprintf (input_path, sizeof input_path, "%s/hdmi", dir);
  snprintf (optical_path, sizeof optical_path, "%s/hdmi_optical", dir);
  snprintf (state_path, sizeof state_path, "%s/state", dir);
#define EARC "\x29\x09\x57\x07\x15\x07\x50\x57\x07\x01"
#define AC3 "\x26\x09\x57\x07\x15\x07\x50"
#define PCM "\x23\x09\x57\x07"
#define DTS "\x3d\x04\xc0"
  put (optical_path, "0\n");
  put (input_path, "2\n");
  TABLE (0, 99, EARC, "");
  put (input_path, "1\n");
  /* eARC: LG's own lists stay as they are. */
  TABLE (0, 99, "\x2f\x09\x57\x07\x15\x07\x50\x57\x07\x01" DTS "\x5f\x54\x03", "hdmi1: DTS and DTS-HD\n");
  TABLE (0, 13, "\x2c\x09\x57\x07\x15\x07\x50\x57\x07\x01" DTS, "hdmi1: DTS\n");
  TABLE (0, 10, EARC, "hdmi1: no room for DTS\n");
  TABLE (1, 99, AC3, "");
  /* A module without the parameter. */
  remove (optical_path);
  TABLE (1, 99, AC3, "");
  /* Optical: DTS alone, in any list with AC-3. */
  put (optical_path, "1\n");
  TABLE (1, 99, "\x29\x09\x57\x07\x15\x07\x50" DTS, "hdmi1: DTS\n");
  TABLE (0, 99, "\x2c\x09\x57\x07\x15\x07\x50\x57\x07\x01" DTS, "hdmi1: DTS\n");
  TABLE (1, 7, AC3, "hdmi1: no room for DTS\n");
  TABLE (2, 99, PCM, "");
  put (input_path, "2\n");
  TABLE (1, 99, AC3, "");
  remove (input_path);
  remove (optical_path);
  remove (state_path);
  rmdir (dir);
}

#define ADD(in, formats, want) \
  do { \
    unsigned char out[EDIDHDMI_BLOCK_MAX]; \
    memset (out, 0xee, sizeof out); \
    assert (edidhdmi_add ((const unsigned char *) (in), formats, out) == 1); \
    assert (memcmp (out, want, sizeof (want) - 1) == 0); \
    for (size_t i = sizeof (want) - 1; i < sizeof out; i++) \
      assert (out[i] == 0xee); \
  } while (0)
#define KEEP(in) \
  do { \
    unsigned char out[EDIDHDMI_BLOCK_MAX]; \
    assert (edidhdmi_add ((const unsigned char *) (in), 1, out) == 0); \
    assert (edidhdmi_add ((const unsigned char *) (in), 2, out) == 0); \
  } while (0)

int
main (void)
{
  /* PCM, AC-3 and E-AC-3. */
  ADD ("\x29\x09\x57\x07\x15\x07\x50\x57\x07\x01", 2,
       "\x2f\x09\x57\x07\x15\x07\x50\x57\x07\x01\x3d\x04\xc0\x5f\x54\x03");
  ADD ("\x29\x09\x57\x07\x15\x07\x50\x57\x07\x01", 1,
       "\x2c\x09\x57\x07\x15\x07\x50\x57\x07\x01\x3d\x04\xc0");
  /* With MAT, DTS goes before it, where LG puts it. */
  ADD ("\x2c\x09\x7f\x07\x15\x07\x50\x57\x07\x03\x67\x7e\x03", 2,
       "\x32\x09\x7f\x07\x15\x07\x50\x57\x07\x03\x3d\x04\xc0\x5f\x54\x03\x67\x7e\x03");
  /* Six formats, the most LG keeps of a receiver's list. */
  ADD ("\x32\x0f\x7f\x07\x09\x7f\x07\x15\x07\x50\x35\x06\x3c\x57\x07\x03\x67\x7e\x03", 2,
       "\x38\x0f\x7f\x07\x09\x7f\x07\x15\x07\x50\x35\x06\x3c\x57\x07\x03\x3d\x04\xc0\x5f\x54\x03\x67\x7e\x03");

  /* PCM only: the input was not to get Dolby either. */
  KEEP ("\x23\x09\x57\x07");
  /* DTS, or DTS-HD alone, is there already. */
  KEEP ("\x2c\x09\x57\x07\x15\x07\x50\x3d\x1e\xc0\x57\x07\x03");
  KEEP ("\x2c\x09\x57\x07\x15\x07\x50\x5f\x7e\x03\x57\x07\x03");
  /* The list before a receiver filled it in, a video block, and a length that is
   * not whole descriptors. */
  KEEP ("\x00");
  KEEP ("\x43\x15\x07\x50");
  KEEP ("\x24\x15\x07\x50\x55");
  /* 27 bytes has room for one more, 30 for none. */
  unsigned char full[EDIDHDMI_BLOCK_MAX] = { 0x3b }, out[EDIDHDMI_BLOCK_MAX];
  for (int i = 0; i < 30; i += 3)
    memcpy (full + 1 + i, "\x15\x07\x50", 3);
  assert (edidhdmi_add (full, 2, out) == 0);
  assert (edidhdmi_add (full, 1, out) == 1 && out[0] == 0x3e);
  full[0] = 0x3e;
  KEEP (full);

  test_hooks ();

  puts ("test-edidhdmi: ok");
  return 0;
}
