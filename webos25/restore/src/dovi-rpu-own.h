/* SPDX-License-Identifier: LGPL-2.1-or-later
 * Dolby Vision profile 7 on TVs whose librpu_m.so isn't one that dovi-rpu-normalize.h knows,
 * or that have none (Realtek): dovi_convert_buffer () takes dovi-rpu-p81.h there instead.
 * The boot script decides and leaves a file with one word:
 *   no file  LG's library, as before
 *   rpu      our conversion, and nothing else changes in the stream
 *   base     also without the enhancement layer, and the caps say profile 8: what a Realtek
 *            TV gets from a real profile 8.1 film. It decodes one layer only.
 *
 * Only for builds with DOVI_OWN_RPU. In the others this is dovi_normalize_buffer ().
 */
#include "dovi-rpu-normalize.h"
#pragma once
#ifndef DOVI_OWN_RPU
#define dovi_convert_buffer dovi_normalize_buffer
#else
#include <stdio.h>
#include "dovi-rpu-p81.h"

#ifndef DOVI_OWN_RPU_MARKER
#define DOVI_OWN_RPU_MARKER "/run/dts25/p7-own-rpu"
#endif
/* One line per film, for the report. The FEL plugin writes there too. */
#ifndef DOVI_OWN_RPU_LOG
#define DOVI_OWN_RPU_LOG "/run/dts25/fel.log"
#endif
/* Object data: the choice for this stream. */
#define DOVI_OWN_RPU_KEY "dts-restore-own-rpu"

typedef enum { DOVI_OWN_NO, DOVI_OWN_YES, DOVI_OWN_BASE } DoviOwnChoice;

typedef struct {
  DoviP81 p81;
  guint64 converted, refused;
  gboolean base_only;
} DoviOwn;

static DoviOwnChoice
dovi_own_rpu_choice (void)
{
  DoviOwnChoice choice = DOVI_OWN_NO;
  gchar *word = NULL;

  if (g_file_get_contents (DOVI_OWN_RPU_MARKER, &word, NULL, NULL))
    choice = g_str_has_prefix (word, "base") ? DOVI_OWN_BASE : DOVI_OWN_YES;
  g_free (word);
  return choice;
}

static void G_GNUC_PRINTF (1, 2)
dovi_own_note (const gchar * format, ...)
{
  FILE *log = fopen (DOVI_OWN_RPU_LOG, "a");
  GDateTime *now;
  gchar *when;
  va_list args;

  if (log == NULL)
    return;
  now = g_date_time_new_now_local ();
  when = g_date_time_format (now, "%F %T");
  fprintf (log, "%s ", when);
  va_start (args, format);
  vfprintf (log, format, args);
  va_end (args);
  fputc ('\n', log);
  g_free (when);
  g_date_time_unref (now);
  fclose (log);
}

static void
dovi_own_free (gpointer opaque)
{
  DoviOwn *s = opaque;

  dovi_own_note ("Dolby Vision without LG's RPU library: %" G_GUINT64_FORMAT " RPUs converted, %"
      G_GUINT64_FORMAT " not", s->converted, s->refused);
  dovi_p81_clear (&s->p81);
  g_free (s);
}

/* Memory that isn't touched is shared, as in dovi_normalize_buffer (). An RPU that can't be
 * converted stays as it is, and the next one is tried again. */
static GstBuffer *
dovi_own_buffer (GstElement * element, DoviOwn * s, GstBuffer * input,
    guint length_size)
{
  GstBuffer *result = NULL;
  GstMapInfo map;
  gsize at = 0, done = 0;

  if (!gst_buffer_map (input, &map, GST_MAP_READ))
    return gst_buffer_ref (input);
  while (at < map.size) {
    const guint8 *data = map.data + at;
    gsize left = map.size - at, prefix = length_size, end, i;

    if (length_size == 0) {
      if (left >= 4 && !memcmp (data, "\0\0\0\1", 4))
        prefix = 4;
      else if (left >= 3 && !memcmp (data, "\0\0\1", 3))
        prefix = 3;
      else
        goto untouched;
      if (!dovi_annex_b_end (input, at + prefix, map.size, &end))
        goto untouched;
    } else {
      gsize size = 0;

      if (left < prefix)
        goto untouched;
      for (i = 0; i < prefix; i++)
        size = size << 8 | data[i];
      if (size > left - prefix)
        goto untouched;
      end = at + prefix + size;
    }
    if (end - at - prefix < 2)
      goto untouched;
    data += prefix;
    if (data[0] == 0x7c && data[1] == 1) {
      if (!dovi_p81_convert (&s->p81, data, end - at - prefix)) {
        if (!s->refused++) {
          GST_WARNING_OBJECT (element, "P7 RPU passed on as it is: %s", s->p81.reason);
          dovi_own_note ("P7: an RPU can't be converted: %s", s->p81.reason);
        }
      } else if (length_size == 0 || length_size == 4 ||
          s->p81.output_size < (gsize) 1 << 8 * length_size) {
        gsize size = prefix + s->p81.output_size;
        guint8 *unit = g_malloc (size);

        for (i = 0; i < prefix; i++)
          unit[prefix - 1 - i] = length_size ? s->p81.output_size >> 8 * i : i == 0;
        memcpy (unit + prefix, s->p81.output, s->p81.output_size);
        if (!result)
          result = gst_buffer_new ();
        if (at > done)
          gst_buffer_copy_into (result, input, GST_BUFFER_COPY_MEMORY, done, at - done);
        gst_buffer_append_memory (result,
            gst_memory_new_wrapped (0, unit, size, 0, size, unit, g_free));
        done = end;
        s->converted++;
      }
    } else if (s->base_only && (data[0] >> 1 & 0x3f) == 63) {
      if (!result)
        result = gst_buffer_new ();
      if (at > done)
        gst_buffer_copy_into (result, input, GST_BUFFER_COPY_MEMORY, done, at - done);
      done = end;
    }
    at = end;
  }
  if (result) {
    if (map.size > done)
      gst_buffer_copy_into (result, input, GST_BUFFER_COPY_MEMORY, done, map.size - done);
    gst_buffer_copy_into (result, input, GST_BUFFER_COPY_METADATA, 0, -1);
  }
  gst_buffer_unmap (input, &map);
  return result ? result : gst_buffer_ref (input);

untouched:
  GST_WARNING_OBJECT (element, "P7: invalid NAL framing, passing on the original");
  gst_buffer_unmap (input, &map);
  gst_clear_buffer (&result);
  return gst_buffer_ref (input);
}

static GstBuffer *
dovi_convert_buffer (GstElement * element, GstBuffer * input,
    gboolean byte_stream, guint length_size)
{
  GObject *object = G_OBJECT (element);

  /* Nothing there yet: the first buffer of a stream. */
  if (!g_object_get_qdata (object, dovi_state_key ())) {
    DoviOwnChoice choice = dovi_own_rpu_choice ();

    g_object_set_data (object, DOVI_OWN_RPU_KEY, GINT_TO_POINTER (choice));
    if (choice != DOVI_OWN_NO) {
      DoviOwn *s = g_new0 (DoviOwn, 1);

      dovi_p81_init (&s->p81);
      s->p81.full_area = GPOINTER_TO_INT (g_object_get_data (object, DOVI_L5_FULL_KEY));
      s->base_only = s->p81.clear_el_flag = choice == DOVI_OWN_BASE;
      g_object_set_qdata_full (object, dovi_state_key (), s, dovi_own_free);
    }
  }
  if (!g_object_get_data (object, DOVI_OWN_RPU_KEY))
    return dovi_normalize_buffer (element, input, byte_stream, length_size);
  return dovi_own_buffer (element, g_object_get_qdata (object, dovi_state_key ()),
      input, byte_stream ? 0 : length_size);
}
#endif
