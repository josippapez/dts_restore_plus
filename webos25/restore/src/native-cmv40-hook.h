/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Experimental separate post-normalization RPU splice.
 * Include after dovi-rpu-normalize.h for dovi_annex_b_end.
 * Read-only policy with a default-off state. No installation or boot hook.
 */
#include <dlfcn.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <gst/gst.h>
#include "native-cmv40-policy.h"
#ifndef CMV40_HELPER_PATH
#define CMV40_HELPER_PATH "/var/lib/webosbrew/demux25/libnative_cmv40.so"
#endif
#ifndef CMV40_READY_PATH
#define CMV40_READY_PATH "/run/dts25/cmv40-ready"
#endif
#define CMV40_KEY "native-cmv40-enabled"
#define CMV40_POLICY_KEY "native-cmv40-policy-latched"
#define CMV40_STATE "native-cmv40-state"
#define CMV40_NAL_MAX 65536u

typedef struct {
  void *handle;
  gssize (*append)(const guint8 *, gsize, guint8 *, gsize, guint32);
  Cmv40Mode mode;
  guint8 *src, *dst;
  gboolean failed, live;
  guint64 changed, unchanged;
} NativeCmv40;

/* The persistent policy is read once per Dolby Vision stream. */
static void native_cmv40_log(const gchar *event, guint64 changed, guint64 unchanged) {
  GST_DEBUG("CMv4.0 %s appended=%" G_GUINT64_FORMAT " unchanged=%" G_GUINT64_FORMAT,
      event, changed, unchanged);
}
static void native_cmv40_free(gpointer ptr) {
  NativeCmv40 *s = ptr;
  if (!s) return;
  if (s->live) native_cmv40_log("stream-end",s->changed,s->unchanged);
  if (s->handle) dlclose(s->handle);
  g_free(s->src); g_free(s->dst); g_free(s);
}
static Cmv40Mode native_cmv40_wanted(GstElement *element, const GstStructure *caps) {
  gint profile = 0;
  gboolean dv = FALSE;
  gpointer latched;
  Cmv40Mode mode;
  if (!gst_structure_get_boolean(caps, "dolby-vision", &dv) || !dv ||
      !gst_structure_get_int(caps, "dolby-vision-profile", &profile) ||
      !(profile == 5 || profile == 7 || profile == 8)) return CMV40_OFF;
  latched = g_object_get_data(G_OBJECT(element), CMV40_POLICY_KEY);
  if (latched) return (Cmv40Mode)(GPOINTER_TO_INT(latched) - 1);
  mode = g_file_test(CMV40_READY_PATH, G_FILE_TEST_IS_REGULAR) ?
      cmv40_read_policy(CMV40_POLICY_PATH, 0) : CMV40_OFF;
  g_object_set_data(G_OBJECT(element), CMV40_POLICY_KEY, GINT_TO_POINTER((gint)mode + 1));
  return mode;
}
static NativeCmv40 *native_cmv40_state(GstElement *element) {
  NativeCmv40 *s = g_object_get_data(G_OBJECT(element), CMV40_STATE);
  if (s) return s;
  s = g_try_new0(NativeCmv40, 1);
  if (!s) return NULL;
  s->mode = (Cmv40Mode)GPOINTER_TO_INT(g_object_get_data(G_OBJECT(element), CMV40_KEY));
  s->live = TRUE;
  if (s->mode != CMV40_OFF)
    s->handle = dlopen(CMV40_HELPER_PATH, RTLD_NOW | RTLD_LOCAL);
  if (s->handle) *(void **)(&s->append) = dlsym(s->handle, "native_cmv40_append_mode");
  s->src = g_try_malloc(CMV40_NAL_MAX);
  s->dst = g_try_malloc(CMV40_NAL_MAX);
  s->failed = !s->append || !s->src || !s->dst;
  g_object_set_data_full(G_OBJECT(element), CMV40_STATE, s, native_cmv40_free);
  if (s->live) native_cmv40_log(s->failed?"helper-unavailable":"stream-start",0,0);
  if (s->failed) GST_WARNING_OBJECT(element, "native CMv4.0 unavailable; using existing stream");
  return s;
}
/* Returns a full ref to either an unchanged input buffer or a new AU with
 * shared unrelated GstMemory spans. All RPU rewrites in this AU commit or
 * none do. On failure, disable this experiment for the current stream only.
 * P7 is passed here after the independent Restore Plus normalizer. */
static GstBuffer *native_cmv40_buffer(GstElement *element, GstBuffer *input,
                                     gboolean byte_stream, guint length_size) {
  NativeCmv40 *s = native_cmv40_state(element);
  GstBuffer *result = NULL;
  gsize size = gst_buffer_get_size(input), offset = 0, last = 0;
  guint changed = 0;
  if (!s || s->failed) return gst_buffer_ref(input);
  while (offset < size) {
    guint8 h[6];
    guint prefix = length_size;
    gsize avail = MIN(sizeof h, size-offset), nal, end, i;
    if (gst_buffer_extract(input, offset, h, avail) != avail) goto fail;
    if (byte_stream) {
      if (avail >= 4 && !memcmp(h, "\0\0\0\1", 4)) prefix = 4;
      else if (avail >= 3 && !memcmp(h, "\0\0\1", 3)) prefix = 3;
      else goto fail;
      nal = offset + prefix;
      if (!dovi_annex_b_end(input, nal, size, &end)) goto fail;
    } else {
      guint32 len = 0;
      if (prefix < 1 || prefix > 4 || avail < prefix) goto fail;
      for (i = 0; i < prefix; ++i) len = (len << 8) | h[i];
      nal = offset + prefix;
      if (len > size-nal) goto fail;
      end = nal + len;
    }
    if (end < nal || end-nal < 2 || avail < prefix+2) goto fail;
    if (h[prefix] == 0x7c && h[prefix+1] == 1) {
      gssize n;
      guint8 *replacement;
      gsize rpu_end = end;
      /* Annex B trailing zero padding is part of framing, not the RPU.
       * Leave those bytes in the original shared span. */
      if (byte_stream) {
        guint8 tail;
        while (rpu_end > nal+2) {
          if (gst_buffer_extract(input, rpu_end-1, &tail, 1) != 1) goto fail;
          if (tail) break;
          --rpu_end;
        }
      }
      if (rpu_end-nal > CMV40_NAL_MAX || rpu_end-nal < 27) goto fail;
      if (gst_buffer_extract(input, nal, s->src, rpu_end-nal) != rpu_end-nal) goto fail;
      n = s->append(s->src, rpu_end-nal, s->dst, CMV40_NAL_MAX, (guint32)s->mode);
      if (n < 0 || (gsize)n > CMV40_NAL_MAX) goto fail;
      if (n == 0) {
        if (s->live && !s->unchanged) native_cmv40_log("first-RPU-unchanged",s->changed,1);
        ++s->unchanged;
      }
      if (n > 0) {
        if (!byte_stream && prefix < 4 && (guint64)n >= (1ULL << (8*prefix))) goto fail;
        if (!result) result = gst_buffer_new();
        if (!result) goto fail;
        if (offset > last && !gst_buffer_copy_into(result,input,GST_BUFFER_COPY_MEMORY,last,offset-last)) goto fail;
        replacement = g_try_malloc(prefix+(gsize)n);
        if (!replacement) goto fail;
        if (byte_stream) memcpy(replacement,h,prefix);
        else for (i=0;i<prefix;++i) replacement[prefix-1-i]=(guint64)n >> (8*i);
        memcpy(replacement+prefix,s->dst,n);
        gst_buffer_append_memory(result, gst_memory_new_wrapped(0,replacement,prefix+n,0,prefix+n,replacement,g_free));
        last = rpu_end;
        ++changed;
      }
    }
    offset = end;
  }
  if (!result) return gst_buffer_ref(input);
  if ((size > last && !gst_buffer_copy_into(result,input,GST_BUFFER_COPY_MEMORY,last,size-last)) ||
      !gst_buffer_copy_into(result,input,GST_BUFFER_COPY_METADATA,0,-1)) goto fail;
  if (!s->changed) {
    GST_INFO_OBJECT(element,"native CMv4.0 append: first successful RPU");
    if (s->live) native_cmv40_log("first-RPU-appended",changed,s->unchanged);
  }
  s->changed += changed;
  return result;
fail:
  if (result) gst_buffer_unref(result);
  s->failed = TRUE;
  if (s->live) native_cmv40_log("failed-open",s->changed,s->unchanged);
  GST_WARNING_OBJECT(element,"native CMv4.0 failed open; unchanged AU; disabled for this stream");
  return gst_buffer_ref(input);
}
