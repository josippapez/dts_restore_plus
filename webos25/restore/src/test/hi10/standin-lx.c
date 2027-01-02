/* SPDX-License-Identifier: LGPL-2.1-or-later
 * standin-lx.c -- what hi10dec needs of LG's libhma.so.2 and libgstlxbase.so.0 (webOS 25),
 * written from what those do. Built as both libraries.
 * With LX_WEBOS26 the fields sit four bytes further on, as on webOS 26.
 */
#include <string.h>
#include <gst/gst.h>

#ifdef HMA
#include <stdlib.h>

static struct { guint32 paddr; int size; } live[64];
int standin_hma_live, standin_hma_fail;

/* The "physical" address is the one the process sees. */
guint32
libhma_alloc (const char *pool, int size, int align, void **vaddr)
{
  void *p = NULL;

  if (strcmp (pool, "photofb") != 0 || align != 0x8000 || standin_hma_fail
      || posix_memalign (&p, align, size) != 0)
    return 0;
  memset (p, 0xee, size);
  for (int i = 0; i < 64; i++) {
    if (live[i].paddr == 0) {
      live[i].paddr = (guint32) p;
      live[i].size = size;
      standin_hma_live++;
      *vaddr = p;
      return live[i].paddr;
    }
  }
  abort ();
}

void
libhma_free (guint32 paddr)
{
  for (int i = 0; i < 64; i++) {
    if (live[i].paddr == paddr) {
      memset ((void *) paddr, 0xdd, live[i].size);      /* a screen that still reads it shows */
      free ((void *) paddr);
      live[i].paddr = 0;
      standin_hma_live--;
      return;
    }
  }
  abort ();                     /* freed twice */
}

void
libhma_cache_ctl (void)
{
}
#else
/* As LG's: used from libhma, which this library doesn't name as needed. */
void libhma_cache_ctl (void);
void (*standin_uses_hma) (void) = libhma_cache_ctl;

#ifdef LX_WEBOS26
#define MOVED 4
#else
#define MOVED 0
#endif
#define FREE_FUNC (0xa0 + MOVED)
#define PRIV (0xa4 + MOVED)
#define DISPOSE (0xa8 + MOVED)
#define OWNER (0xac + MOVED)
#define VDEC (0xb0 + MOVED)
#define WORD(p, at) (*(guint32 *) ((guint8 *) (p) + (at)))

static gboolean
dispose (GstMiniObject * object)
{
  GstBuffer *buffer = (GstBuffer *) object;
  GstMiniObjectDisposeFunction next;
  GstMapInfo map;
  GstObject *owner;

  gst_buffer_map (buffer, &map, GST_MAP_READ);
  owner = (GstObject *) WORD (map.data, OWNER);
  if (WORD (map.data, FREE_FUNC))
    ((void (*)(gpointer, GstBuffer *)) WORD (map.data, FREE_FUNC))
        ((gpointer) WORD (map.data, PRIV), buffer);
  gst_object_unref (owner);
  next = (GstMiniObjectDisposeFunction) WORD (map.data, DISPOSE);
  gst_buffer_unmap (buffer, &map);
  return next ? next (object) : TRUE;
}

GstBuffer *
gst_lx_buffer_new_and_alloc (GstObject * owner, gsize size)
{
  GstBuffer *buffer = gst_buffer_new_allocate (NULL, size, NULL);

  gst_buffer_memset (buffer, 0, 0, size);
  gst_object_ref (owner);
  return buffer;
}

void
gst_lx_buffer_set_dec_priv (GstObject * owner, gpointer vdec, GstBuffer * buffer)
{
  GstMapInfo map;

  gst_buffer_map (buffer, &map, GST_MAP_WRITE);
  WORD (map.data, DISPOSE) = (guint32) GST_MINI_OBJECT_CAST (buffer)->dispose;
  GST_MINI_OBJECT_CAST (buffer)->dispose = dispose;
  WORD (map.data, OWNER) = (guint32) owner;
  WORD (map.data, VDEC) = (guint32) vdec;
  gst_buffer_unmap (buffer, &map);
}

void
gst_lx_buffer_set_priv (GstObject * owner, GstBuffer * buffer)
{
  gst_lx_buffer_set_dec_priv (owner, NULL, buffer);
}
#endif
