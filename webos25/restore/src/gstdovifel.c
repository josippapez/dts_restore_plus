/* SPDX-License-Identifier: LGPL-2.1-or-later
 * gstdovifel.c -- Dolby Vision profile 7 with its full enhancement layer (FEL).
 *
 * dovifelparse takes the place of h265parse for profile 7 streams only. It is a
 * bin: LG's h265parse, then dovifelconv, which turns the film into two-layer
 * HEVC that the TV's decoder adds up itself (felshvc.h).
 *
 * A film it can't do goes on exactly as without this plugin: the main video with
 * the RPU rewritten by dovi-rpu-own.h. So the caps are held back until felshvc
 * has made its first picture or has refused, which takes a few frames.
 *
 * LG's decoder has to be told about the two layers before it opens, and only a
 * property does that. decodebin3 makes the decoder after it has seen our caps, so
 * it is set as the element is added to the pipeline. From then on it stays: a C5
 * freezes when it changes. Where such a film has no usable enhancement layer,
 * felshvc goes on with the main video in two-layer form.
 */
#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#ifndef _GNU_SOURCE
#define _GNU_SOURCE             /* memmem () */
#endif
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <gst/gst.h>

#include "felshvc.h"
#include "dovi-rpu-own.h"

GST_DEBUG_CATEGORY_STATIC (dovifel_debug);
#define GST_CAT_DEFAULT (dovifel_debug)

#ifndef DOVIFEL_LOG
#define DOVIFEL_LOG "/run/dts25/fel.log"
#endif

/* Picture buffers for the 4K layer: the 9 of LG's decoder and one for the picture that
 * is always there, see park () in felshvc.c. Not one more, see felshvc.h. */
#define DOVIFEL_BUFFERS 10

/* Realtek's decoder has 12 4K buffers for both layers, the screen's included. One stays spare:
 * how many pictures its output holds back was read in the firmware, not seen on a TV. */
#ifndef DOVIFEL_REALTEK_BUFFERS
#define DOVIFEL_REALTEK_BUFFERS 11
#endif

/* LG's new video decoder, which needs the other form of the stream, names itself vx_codec in its
 * firmware. Every webOS 26 TV has it, and so do the G4 and G5 on webOS 25. */
#ifndef DOVIFEL_DECODERS
#define DOVIFEL_DECODERS "/lib/firmware/vdec.bin", "/usr/lib/firmware/vdec.bin"
#endif

/* 1 for the new decoder, 0 for the old one, -1 when no file can be read. */
static gint
dovifel_decoder_is_new (void)
{
  static const gchar *const paths[] = { DOVIFEL_DECODERS };

  for (guint i = 0; i < G_N_ELEMENTS (paths); i++) {
    GMappedFile *file = g_mapped_file_new (paths[i], FALSE, NULL);
    gsize size = file ? g_mapped_file_get_length (file) : 0;
    gint found = size ? memmem (g_mapped_file_get_contents (file), size, "vx_codec", 8) != NULL : -1;

    if (file != NULL)
      g_mapped_file_unref (file);
    if (found >= 0)
      return found;
  }
  return -1;
}

static gboolean
dovifel_webos26 (void)
{
#ifdef DOVIFEL_WEBOS26          /* the tests */
  return DOVIFEL_WEBOS26;
#else
  static gsize form;

  if (g_once_init_enter (&form)) {
    gint is_new = dovifel_decoder_is_new ();

    if (is_new < 0) {           /* webOS 25 has GStreamer 1.24.0, webOS 26 has 1.24.10 */
      guint major, minor, micro, nano;

      gst_version (&major, &minor, &micro, &nano);
      is_new = major > 1 || minor > 24 || (minor == 24 && micro > 0);
    }
    g_once_init_leave (&form, is_new ? 2 : 1);
  }
  return form == 2;
#endif
}

/* Realtek's decoder. The boot script knows it, see dovi-rpu-own.h. */
static gboolean
dovifel_realtek (void)
{
#ifdef DOVI_OWN_RPU
  return dovi_own_rpu_choice () == DOVI_OWN_BASE;
#else
  return FALSE;
#endif
}

/* The new decoder has 8 buffers for the 4K layer. A film that keeps 6 pictures takes 9: the
 * made one is on top of them, and the screen holds two. This setting of LG's gives every film
 * opened after it more buffers, which are taken when they are needed. */
#define DOVIFEL_BASE_BUFFERS 8
#define DOVIFEL_MORE_BUFFERS 2
#ifndef DOVIFEL_DECODER_COMMAND
#define DOVIFEL_DECODER_COMMAND "/proc/lxipc/vdec/user_command"
#endif

/* In a pool that is too small the 4K layer takes the last of it and the other layer stands
 * still. The decoder and a film take up to 222 MB, and each buffer more is 18 MB. */
#ifndef DOVIFEL_MEMORY_POOLS
#define DOVIFEL_MEMORY_POOLS "/proc/hma/status"
#endif

/* The size of the pool that holds the pictures, 0 if it isn't known. */
static guint
dovifel_memory_mb (void)
{
  gchar *text = NULL, *name, *size;
  guint64 bytes = 0;

  if (!g_file_get_contents (DOVIFEL_MEMORY_POOLS, &text, NULL, NULL))
    return 0;
  if ((name = strstr (text, "\tvpb\n")) != NULL     /* address, size, name */
      && (size = g_strrstr_len (text, name - text, "\t")) != NULL)
    bytes = g_ascii_strtoull (size + 1, NULL, 0);
  g_free (text);
  return bytes >> 20;
}

static gboolean
dovifel_set_more_buffers (guint more)
{
  FILE *command = fopen (DOVIFEL_DECODER_COMMAND, "w");

  if (command == NULL)
    return FALSE;
  fprintf (command, "param:ed_delay_count=%u:module/vpu/parameters/vx_user_param\n", more);
  return fclose (command) == 0;
}

/* The decoder draws four pictures for each of the film's. A C5 dropped 12 % of a film with 50
 * a second and 11 % of one with 60. */
#define DOVIFEL_MAX_RATE 30

/* felshvc needs the first keyframe and the pictures shown before it. */
#define DOVIFEL_HOLD_MAX 32

/* Realtek: so many are looked at before the decoder gets two layers. A film that needs too many
 * picture buffers shows that in its first groups of pictures. Its headers often say more than it
 * uses: 8 for an enhancement layer that never has more than 4. */
#define DOVIFEL_LOOK_AT 24

/* ---------------------------------------------------------------- dovifelconv */

typedef enum {
  CONV_PROBE,                   /* everything is held until felshvc has decided */
  CONV_FEL,
  CONV_PLAIN,                   /* as without this plugin */
} ConvMode;

typedef struct {
  GstElement parent;
  GstPad *sink, *src;

  ConvMode mode;                /* streaming thread */
  FelShvc *fel;
  const gchar *no_fel;          /* why there is none */
  FelShvcUnit first;            /* the unit that decided for the FEL, if data is set */
  GstCaps *caps;                /* from h265parse */
  GstStructure *dolby;          /* the Dolby Vision fields it doesn't see */
  gboolean caps_sent;
  GQueue held;                  /* buffers and events */
  guint held_buffers;
  guint length_size;            /* 0: Annex B */
  gboolean discont;
  gboolean end_sequence;        /* the decoder still has pictures of another place */
  gboolean wait_key;            /* plain from the next keyframe on */
  gint shown_fel;               /* for the log: -1 nothing yet, else FelShvcUnit.fel */
  gboolean l5_full;             /* Full-frame Dolby Vision was on when the film started */
  gboolean more_buffers;        /* this film asked for them */
  guint pressure_limit;         /* configured capacity: base + accepted extra buffer request */
  guint pressure_peak, pressure_seek_peak;
  guint64 pressure_frames, pressure_near, pressure_at, pressure_over;

  GMutex lock;
  gint two_layers;              /* atomic: the decoder is open for two layers */
  gint no_room;                 /* atomic: but not this one, see conv_make_room () */
  GstBin *top;
  gulong added_id;
  GList *decoders;              /* GWeakRef, under lock */
} DoviFelConv;

typedef struct {
  GstElementClass parent;
} DoviFelConvClass;

static GType dovi_fel_conv_get_type (void);
G_DEFINE_TYPE (DoviFelConv, dovi_fel_conv, GST_TYPE_ELEMENT)
#define DOVI_FEL_CONV(obj) ((DoviFelConv *) (obj))

static GstStaticPadTemplate conv_sink_template = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS ("video/x-h265"));
static GstStaticPadTemplate conv_src_template = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-h265, parsed = (boolean) true"));

/* One line per change, for the report. */
static void G_GNUC_PRINTF (1, 2)
conv_note (const gchar * format, ...)
{
  FILE *log = fopen (DOVIFEL_LOG, "a");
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

/* Count the made pictures submitted, not those discarded on a seek. Only log a
 * new high-water mark at or near the configured capacity since the last seek. */
static void
conv_buffer_pressure (DoviFelConv * self, const FelShvcUnit * unit)
{
  guint buffers = unit->picture_buffer_demand, limit = self->pressure_limit;
  const gchar *level;

  if (!buffers || !limit)
    return;
  self->pressure_frames++;
  if (buffers > limit)
    self->pressure_over++;
  else if (buffers == limit)
    self->pressure_at++;
  else if (buffers == limit - 1)
    self->pressure_near++;
  self->pressure_peak = MAX (self->pressure_peak, buffers);
  if (buffers <= self->pressure_seek_peak)
    return;
  self->pressure_seek_peak = buffers;
  if (buffers < limit - 1 && !dovifel_realtek ())
    return;
  if (buffers > limit)
    level = "over the limit";
  else if (buffers == limit)
    level = "at the limit";
  else if (buffers == limit - 1)
    level = "near the limit";
  else
    level = "fits";
  if (unit->pts >= 0)
    conv_note ("FEL picture buffer demand: new peak %u/%u (%s) at %" GST_TIME_FORMAT,
        buffers, limit, level, GST_TIME_ARGS ((GstClockTime) unit->pts));
  else
    conv_note ("FEL picture buffer demand: new peak %u/%u (%s) at unknown time",
        buffers, limit, level);
}

/* A playback may contain several seeks. Report once at EOS or when it stops. */
static void
conv_pressure_summary (DoviFelConv * self)
{
  if (self->pressure_frames)
    conv_note ("FEL picture buffers: peak demand %u/%u, %" G_GUINT64_FORMAT
        " pictures, %" G_GUINT64_FORMAT " near the limit, %" G_GUINT64_FORMAT
        " at the limit, %" G_GUINT64_FORMAT " over",
        self->pressure_peak, self->pressure_limit, self->pressure_frames,
        self->pressure_near, self->pressure_at, self->pressure_over);
  self->pressure_peak = self->pressure_seek_peak = 0;
  self->pressure_frames = self->pressure_near = self->pressure_at = self->pressure_over = 0;
}

static void
conv_note_caps (const gchar * what, GstCaps * caps)
{
  GstCaps *copy = gst_caps_copy (caps);
  gchar *text;

  gst_structure_remove_field (gst_caps_get_structure (copy, 0), "codec_data");
  text = gst_caps_to_string (copy);
  conv_note ("%s %s", what, text);
  g_free (text);
  gst_caps_unref (copy);
}

/* ------------------------------------------------------- the decoder behind us */

/* Has to be there when the decoder opens, but not long before: the last film can still be
 * closing in another player and giving its own back. In this one it can close even later. */
static void
conv_want_more_buffers (DoviFelConv * self, gboolean want)
{
  static GMutex films_lock;
  static guint films, more;

  if (self->more_buffers == want || dovifel_realtek () || !dovifel_webos26 ())
    return;
  self->more_buffers = want;
  g_mutex_lock (&films_lock);
  if (want && films++ == 0) {
    guint mb = dovifel_memory_mb ();

    more = mb < 222 ? 0 : MIN ((mb - 222) / 18, DOVIFEL_MORE_BUFFERS);
    if (more > 0 && !dovifel_set_more_buffers (more)) {
      conv_note ("%u more picture buffers refused: %s", more, g_strerror (errno));
      more = 0;
    } else {
      conv_note ("%u more picture buffers (video memory: %u MB)", more, mb);
    }
  } else if (!want && --films == 0 && more > 0) {
    dovifel_set_more_buffers (0);
  }
  self->pressure_limit = want ? DOVIFEL_BASE_BUFFERS + more : 0;
  g_mutex_unlock (&films_lock);
}

/* Realtek's decoder gets one block for the motion of its pictures, with room for the largest
 * picture that LG's player names times the number of picture buffers. With two layers each
 * gets half of it. Half isn't enough for a 4K layer, whose pictures then write past the end
 * of the block. The names are from LG's resource manager, and the decoder reads them when it
 * opens. Fields that aren't there keep their value. A decoder that opened without it must
 * never get two layers.
 *
 * The same names size the 12 picture buffers, and a B4 (43.22.79) has 202 MB for those. Twice
 * the height (3840x4320) asks for 215 MB, so no film would start. The motion block goes by the
 * width times (height + 128) and the buffers by the width times the height, so a wide and low
 * picture with more pixels than 4K gives room for all 12 pictures with buffers of 174 MB.
 * We found no place in the firmware that uses the two for more than sizes. */
#define DOVIFEL_LARGEST_WIDTH 26368
#define DOVIFEL_LARGEST_HEIGHT 512

static void
conv_name_largest (GstElement * decoder, GParamSpec * spec, gpointer user_data)
{
  GstStructure *info = gst_structure_new ("resource-info",
      "max-width", G_TYPE_INT, DOVIFEL_LARGEST_WIDTH,
      "max-height", G_TYPE_INT, DOVIFEL_LARGEST_HEIGHT, NULL);

  (void) spec;
  (void) user_data;
  g_signal_handlers_block_by_func (decoder, conv_name_largest, NULL);
  g_object_set (decoder, "resource-info", info, NULL);
  g_signal_handlers_unblock_by_func (decoder, conv_name_largest, NULL);
  gst_structure_free (info);
  conv_note ("%s: room for two layers, pictures up to %dx%d (state %s)", GST_OBJECT_NAME (decoder),
      DOVIFEL_LARGEST_WIDTH, DOVIFEL_LARGEST_HEIGHT,
      gst_element_state_get_name (GST_STATE (decoder)));
}

static gboolean
conv_is_closed (GstElement * decoder)
{
  gboolean closed;

  GST_OBJECT_LOCK (decoder);
  closed = GST_STATE (decoder) == GST_STATE_NULL
      && GST_STATE_PENDING (decoder) == GST_STATE_VOID_PENDING;
  GST_OBJECT_UNLOCK (decoder);
  return closed;
}

/* FALSE if this decoder had opened, or was about to, before it could be told. */
static gboolean
conv_make_room (GstElement * decoder)
{
  static GQuark has_room;

  if (has_room == 0)
    has_room = g_quark_from_static_string ("dovifel-room");
  if (g_object_get_qdata (G_OBJECT (decoder), has_room) != NULL)
    return TRUE;
  if (conv_is_closed (decoder)) {
    /* again when LG's player names its own after us */
    g_signal_connect (decoder, "notify::resource-info", G_CALLBACK (conv_name_largest), NULL);
    conv_name_largest (decoder, NULL, NULL);
    if (conv_is_closed (decoder)) {     /* still, so it will read it */
      g_object_set_qdata (G_OBJECT (decoder), has_room, GINT_TO_POINTER (TRUE));
      return TRUE;
    }
    g_signal_handlers_disconnect_by_func (decoder, conv_name_largest, NULL);
  }
  conv_note ("%s: open already, so no room for two layers", GST_OBJECT_NAME (decoder));
  return FALSE;
}

static gboolean
conv_has_property (GstElement * element, const gchar * name)
{
  return g_object_class_find_property (G_OBJECT_GET_CLASS (element), name) != NULL;
}

/* LG's video decoder, or Realtek's. Its audio decoder has a resource-info as well. */
static gboolean
conv_is_decoder (GstElement * element)
{
  const gchar *klass = gst_element_get_metadata (element, GST_ELEMENT_METADATA_KLASS);

  if (!dovifel_realtek ())
    return conv_has_property (element, "shvc-layer");
  return conv_has_property (element, "resource-info")
      && klass != NULL && strstr (klass, "Decoder/Video") != NULL;
}

/* FALSE if this decoder can't take two layers. */
static gboolean
conv_set_decoder (GstElement * decoder)
{
  if (dovifel_realtek ())
    return conv_make_room (decoder);
  g_object_set (decoder, "shvc-layer", "el", NULL);
  conv_note ("%s: two layers (state %s)", GST_OBJECT_NAME (decoder),
      gst_element_state_get_name (GST_STATE (decoder)));
  return TRUE;
}

/* Our buffers with two layers, on Realtek. */
static GQuark
conv_two_layers_key (void)
{
  static GQuark key;

  if (key == 0)
    key = g_quark_from_static_string ("dovifel-two-layers");
  return key;
}

static GstPadProbeReturn
conv_drop_two_layers (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  (void) pad;
  (void) user_data;
  return gst_mini_object_get_qdata (GST_MINI_OBJECT_CAST (GST_PAD_PROBE_INFO_BUFFER (info)),
      conv_two_layers_key ()) ? GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
}

/* A decoder that comes too late for its room: what is on its way to it with two layers stops
 * at its door, and the streaming thread goes on with one. */
static void
conv_shut_out (DoviFelConv * self, GstElement * decoder)
{
  GstPad *pad = gst_element_get_static_pad (decoder, "sink");

  if (pad != NULL) {
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, conv_drop_two_layers, NULL, NULL);
    gst_object_unref (pad);
  }
  g_atomic_int_set (&self->no_room, TRUE);
}

static void
conv_free_ref (gpointer data)
{
  g_weak_ref_clear (data);
  g_free (data);
}

static void
conv_look_at (DoviFelConv * self, GstElement * element)
{
  GWeakRef *ref;

  if (!conv_is_decoder (element))
    return;
  ref = g_new0 (GWeakRef, 1);
  g_weak_ref_init (ref, element);
  g_mutex_lock (&self->lock);
  self->decoders = g_list_prepend (self->decoders, ref);
  g_mutex_unlock (&self->lock);
  if (g_atomic_int_get (&self->two_layers) && !conv_set_decoder (element))
    conv_shut_out (self, element);
}

static void
conv_element_added (GstBin * bin, GstBin * sub, GstElement * element, gpointer self)
{
  (void) bin;
  (void) sub;
  conv_look_at (self, element);
}

/* FALSE if one of them can't take two layers. The film must stay plain then. */
static gboolean
conv_set_decoders (DoviFelConv * self)
{
  GList *elements = NULL;
  gboolean all = TRUE;

  conv_want_more_buffers (self, TRUE);
  g_atomic_int_set (&self->two_layers, TRUE);
  g_mutex_lock (&self->lock);
  for (GList * at = self->decoders; at != NULL; at = at->next) {
    GstElement *element = g_weak_ref_get (at->data);

    if (element != NULL)
      elements = g_list_prepend (elements, element);
  }
  g_mutex_unlock (&self->lock);
  for (GList * at = elements; at != NULL; at = at->next)
    all &= conv_set_decoder (at->data);
  g_list_free_full (elements, gst_object_unref);
  if (!all)
    g_atomic_int_set (&self->two_layers, FALSE);
  return all;
}

static void
conv_find_decoders (DoviFelConv * self)
{
  GstObject *top = gst_object_ref (GST_OBJECT_CAST (self)), *parent;
  GstIterator *iterator;
  GValue value = G_VALUE_INIT;
  gboolean done = FALSE;

  while ((parent = gst_object_get_parent (top)) != NULL) {
    gst_object_unref (top);
    top = parent;
  }
  if (!GST_IS_BIN (top)) {
    gst_object_unref (top);
    return;
  }
  self->top = GST_BIN (top);
  self->added_id = g_signal_connect (top, "deep-element-added",
      G_CALLBACK (conv_element_added), self);
  iterator = gst_bin_iterate_recurse (self->top);
  while (!done) {
    switch (gst_iterator_next (iterator, &value)) {
      case GST_ITERATOR_OK:
        conv_look_at (self, g_value_get_object (&value));
        g_value_reset (&value);
        break;
      case GST_ITERATOR_RESYNC:
        gst_iterator_resync (iterator);
        break;
      default:
        done = TRUE;
    }
  }
  g_value_unset (&value);
  gst_iterator_free (iterator);
}

static void
conv_forget_decoders (DoviFelConv * self)
{
  if (self->top != NULL) {
    g_signal_handler_disconnect (self->top, self->added_id);
    gst_object_unref (self->top);
    self->top = NULL;
  }
  g_mutex_lock (&self->lock);
  g_list_free_full (self->decoders, conv_free_ref);
  self->decoders = NULL;
  g_mutex_unlock (&self->lock);
}

/* ---------------------------------------------------------------- the stream */

static void
conv_drop_held (DoviFelConv * self)
{
  GstMiniObject *item;

  while ((item = g_queue_pop_head (&self->held)) != NULL)
    gst_mini_object_unref (item);
  self->held_buffers = 0;
}

static void
conv_drop_first (DoviFelConv * self)
{
  free (self->first.data);
  self->first.data = NULL;
}

/* A new stream. The decoder stays as it is. */
static void
conv_reset (DoviFelConv * self)
{
  conv_pressure_summary (self);
  conv_drop_held (self);
  conv_drop_first (self);
  felshvc_free (self->fel);
  self->fel = NULL;
  gst_clear_caps (&self->caps);
  self->caps_sent = FALSE;
  self->mode = CONV_PROBE;
  self->discont = TRUE;
  self->end_sequence = FALSE;
  self->wait_key = FALSE;
  g_object_set_qdata (G_OBJECT (self), dovi_state_key (), NULL);
}

static gboolean
conv_add_dolby (GQuark field, const GValue * value, gpointer structure)
{
  gst_structure_id_set_value (structure, field, value);
  return TRUE;
}

static void
conv_send_caps (DoviFelConv * self)
{
  GstCaps *caps = gst_caps_copy (self->caps);
  GstStructure *s = gst_caps_get_structure (caps, 0);
  gboolean two_layers = g_atomic_int_get (&self->two_layers);

  if (self->dolby != NULL)
    gst_structure_foreach (self->dolby, conv_add_dolby, s);
  if (two_layers) {
    gst_structure_remove_field (s, "codec_data");
    gst_structure_set (s, "stream-format", G_TYPE_STRING, "byte-stream",
        "alignment", G_TYPE_STRING, "au", "dolby-vision-profile", G_TYPE_INT, 8, NULL);
  } else if (dovifel_realtek ()) {      /* as our h265parse does */
    gst_structure_set (s, "dolby-vision-profile", G_TYPE_INT, 8, NULL);
  }
  conv_note_caps (two_layers ? "FEL:" : "no FEL:", caps);
  gst_pad_push_event (self->src, gst_event_new_caps (caps));
  gst_caps_unref (caps);
  self->caps_sent = TRUE;
}

/* The decoder turned out to have no room for two layers, after the caps said so. */
static void
conv_leave_two_layers (DoviFelConv * self)
{
  conv_note ("no FEL: the decoder has no room for two layers");
  g_atomic_int_set (&self->two_layers, FALSE);
  g_atomic_int_set (&self->no_room, FALSE);
  conv_drop_first (self);
  self->mode = CONV_PLAIN;
  self->discont = self->wait_key = TRUE;
  conv_send_caps (self);
}

static GstFlowReturn
conv_push_plain (DoviFelConv * self, GstBuffer * buffer)
{
  GstBuffer *out;

  if (self->wait_key && GST_BUFFER_FLAG_IS_SET (buffer, GST_BUFFER_FLAG_DELTA_UNIT)) {
    gst_buffer_unref (buffer);
    return GST_FLOW_OK;
  }
  out = dovi_convert_buffer (GST_ELEMENT (self), buffer, self->length_size == 0,
      self->length_size);
  gst_buffer_unref (buffer);
  if (self->wait_key) {
    self->wait_key = FALSE;
    out = gst_buffer_make_writable (out);
    GST_BUFFER_FLAG_SET (out, GST_BUFFER_FLAG_DISCONT);
  }
  return gst_pad_push (self->src, out);
}

/* felshvc has units only when it can go on, so the first one decides. */
static gboolean
conv_has_unit (DoviFelConv * self)
{
  return self->first.data != NULL || felshvc_pull (self->fel, &self->first);
}

/* A decoder that has two layers already can't go back, and the main video alone always fits. */
static gboolean
conv_fits (DoviFelConv * self)
{
  return g_atomic_int_get (&self->two_layers) || felshvc_fits (self->fel);
}

static GstFlowReturn
conv_push_units (DoviFelConv * self, GstClockTime duration)
{
  static const guint8 end_sequence[] = {        /* both layers */
    0, 0, 0, 1, 36 << 1, 1, 0, 0, 0, 1, 36 << 1, 1 << 3 | 1
  };
  GstFlowReturn ret = GST_FLOW_OK;

  while (conv_has_unit (self)) {
    FelShvcUnit unit = self->first;
    GstBuffer *buffer;

    self->first.data = NULL;
    if (ret != GST_FLOW_OK) {
      free (unit.data);
      continue;
    }
    if (self->shown_fel != unit.fel) {
      if (unit.fel)
        conv_note ("FEL from %" GST_TIME_FORMAT " (%s decoder)",
            GST_TIME_ARGS (unit.pts < 0 ? 0 : unit.pts),
            dovifel_realtek () ? "Realtek" : dovifel_webos26 () ? "new" : "old");
      else
        conv_note ("no FEL from %" GST_TIME_FORMAT ": %s",
            GST_TIME_ARGS (unit.pts < 0 ? 0 : unit.pts), felshvc_reason (self->fel));
      self->shown_fel = unit.fel;
    }
    buffer = gst_buffer_new_wrapped_full (0, unit.data, unit.size, 0, unit.size,
        unit.data, free);
    if (self->end_sequence)
      gst_buffer_prepend_memory (buffer, gst_memory_new_wrapped
          (GST_MEMORY_FLAG_READONLY, (gpointer) end_sequence, sizeof end_sequence,
              0, sizeof end_sequence, NULL, NULL));
    GST_BUFFER_PTS (buffer) = unit.pts < 0 ? GST_CLOCK_TIME_NONE : (guint64) unit.pts;
    GST_BUFFER_DURATION (buffer) = duration;
    if (!unit.key)
      GST_BUFFER_FLAG_SET (buffer, GST_BUFFER_FLAG_DELTA_UNIT);
    if (self->discont)
      GST_BUFFER_FLAG_SET (buffer, GST_BUFFER_FLAG_DISCONT);
    self->discont = self->end_sequence = FALSE;
    if (dovifel_realtek ())
      gst_mini_object_set_qdata (GST_MINI_OBJECT_CAST (buffer), conv_two_layers_key (),
          GINT_TO_POINTER (TRUE), NULL);
    conv_buffer_pressure (self, &unit);
    ret = gst_pad_push (self->src, buffer);
  }
  return ret;
}

/* Sends the caps, the first time, and everything that was held. */
static GstFlowReturn
conv_decide (DoviFelConv * self, ConvMode mode)
{
  GstFlowReturn ret = GST_FLOW_OK;
  GstMiniObject *item;

  if (!self->caps_sent) {
    if (mode == CONV_FEL && !conv_set_decoders (self)) {
      conv_note ("no FEL: the decoder has no room for two layers");
      mode = CONV_PLAIN;
    }
    self->mode = mode;
    conv_send_caps (self);
    if (g_atomic_int_get (&self->no_room)) {    /* a decoder that came with the caps */
      conv_leave_two_layers (self);
      mode = CONV_PLAIN;
    }
  }
  self->mode = mode;
  while ((item = g_queue_pop_head (&self->held)) != NULL) {
    if (GST_IS_EVENT (item))
      gst_pad_push_event (self->src, GST_EVENT_CAST (item));
    else if (mode == CONV_PLAIN && ret == GST_FLOW_OK)
      ret = conv_push_plain (self, GST_BUFFER_CAST (item));
    else
      gst_mini_object_unref (item);
  }
  self->held_buffers = 0;
  return ret;
}

/* felshvc won't start with this film. */
static GstFlowReturn
conv_refuse (DoviFelConv * self, const gchar * reason)
{
  conv_note ("the enhancement layer can't be used: %s", reason);
  if (!g_atomic_int_get (&self->two_layers))
    return conv_decide (self, CONV_PLAIN);
  GST_ELEMENT_ERROR (self, STREAM, DECODE, (NULL),
      ("this film can't follow one with two layers: %s", reason));
  return GST_FLOW_ERROR;
}

/* The parameter sets of an MKV or MP4 are in codec_data only. */
static void
conv_push_codec_data (DoviFelConv * self)
{
  const GValue *value = gst_structure_get_value (gst_caps_get_structure (self->caps,
          0), "codec_data");
  GstBuffer *buffer = value ? gst_value_get_buffer (value) : NULL;
  GByteArray *nals;
  GstMapInfo map;
  gsize at = 23;

  if (self->length_size == 0 || buffer == NULL || !gst_buffer_map (buffer, &map, GST_MAP_READ))
    return;
  nals = g_byte_array_new ();
  if (map.size > at)
    for (guint arrays = map.data[22]; arrays > 0 && at + 3 <= map.size; arrays--) {
      guint count = GST_READ_UINT16_BE (map.data + at + 1);

      for (at += 3; count > 0 && at + 2 <= map.size; count--) {
        guint size = GST_READ_UINT16_BE (map.data + at);
        guint8 prefix[4];

        at += 2;
        if (size > map.size - at)
          break;
        GST_WRITE_UINT32_BE (prefix, size);
        g_byte_array_append (nals, prefix + 4 - self->length_size, self->length_size);
        g_byte_array_append (nals, map.data + at, size);
        at += size;
      }
    }
  gst_buffer_unmap (buffer, &map);
  if (nals->len > 0)
    felshvc_push (self->fel, FELSHVC_BL, nals->data, nals->len, -1);
  g_byte_array_unref (nals);
}

static void
conv_probe (DoviFelConv * self)
{
  gint num = 0, denom = 1;

  conv_drop_first (self);
  felshvc_free (self->fel);
  self->fel = NULL;
  self->mode = CONV_PROBE;
  self->shown_fel = -1;
  gst_structure_get_fraction (gst_caps_get_structure (self->caps, 0), "framerate", &num, &denom);
  if (num > DOVIFEL_MAX_RATE * (gint64) denom && !g_atomic_int_get (&self->two_layers)) {
    self->no_fel = "more than 30 pictures a second";
    return;
  }
  self->no_fel = "no memory";
  if ((self->fel = felshvc_new (self->length_size)) == NULL)
    return;
  felshvc_set_buffers (self->fel, DOVIFEL_BUFFERS);
  if (dovifel_realtek ()) {
    felshvc_set_realtek (self->fel, DOVIFEL_REALTEK_BUFFERS);
    self->pressure_limit = DOVIFEL_REALTEK_BUFFERS;
  } else {
    felshvc_set_webos26 (self->fel, dovifel_webos26 ());
  }
  felshvc_set_full_area (self->fel, self->l5_full);
  if (num > 0 && denom > 0)
    felshvc_set_rate (self->fel, num, denom);
  conv_push_codec_data (self);
}

static void
conv_read_caps (DoviFelConv * self)
{
  GstStructure *s = gst_caps_get_structure (self->caps, 0);
  const gchar *format = gst_structure_get_string (s, "stream-format");

  self->length_size = 0;
  if (format != NULL && (!strcmp (format, "hvc1") || !strcmp (format, "hev1"))) {
    const GValue *value = gst_structure_get_value (s, "codec_data");
    GstBuffer *codec_data = value ? gst_value_get_buffer (value) : NULL;
    guint8 byte = 3;

    if (codec_data != NULL)
      gst_buffer_extract (codec_data, 21, &byte, 1);
    self->length_size = (byte & 3) + 1;
  }
}

static GstFlowReturn
conv_chain (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  DoviFelConv *self = DOVI_FEL_CONV (parent);
  GstClockTime duration = GST_BUFFER_DURATION (buffer);
  FelShvcResult result = FELSHVC_NO_MEMORY;
  GstFlowReturn ret;
  GstMapInfo map;

  (void) pad;
  if (self->mode == CONV_FEL && g_atomic_int_get (&self->no_room))
    conv_leave_two_layers (self);
  if (self->mode == CONV_PLAIN)
    return conv_push_plain (self, buffer);
  if (self->caps == NULL) {
    gst_buffer_unref (buffer);
    return GST_FLOW_NOT_NEGOTIATED;
  }
  if (self->fel != NULL && gst_buffer_map (buffer, &map, GST_MAP_READ)) {
    /* Pictures from before the start of the film have no time. */
    result = felshvc_push (self->fel, FELSHVC_BL, map.data, map.size,
        GST_BUFFER_PTS_IS_VALID (buffer) ? (gint64) GST_BUFFER_PTS (buffer) : -1);
    gst_buffer_unmap (buffer, &map);
  }

  if (self->mode == CONV_PROBE) {
    g_queue_push_tail (&self->held, buffer);
    if (result != FELSHVC_OK)
      return conv_refuse (self, self->fel ? felshvc_reason (self->fel) : self->no_fel);
    if (++self->held_buffers > DOVIFEL_HOLD_MAX)
      return conv_refuse (self, "no picture of both layers");
    if (!conv_fits (self))
      return conv_refuse (self, felshvc_reason (self->fel));
    if (!conv_has_unit (self) || (dovifel_realtek () && self->held_buffers < DOVIFEL_LOOK_AT
            && !g_atomic_int_get (&self->two_layers)))
      return GST_FLOW_OK;
    ret = conv_decide (self, CONV_FEL);
    return self->mode == CONV_FEL ? conv_push_units (self, duration) : ret;
  }

  gst_buffer_unref (buffer);
  ret = conv_push_units (self, duration);
  if (result == FELSHVC_OK || ret != GST_FLOW_OK)
    return ret;
  /* Only the main video itself gets here: on from its next keyframe. */
  conv_note ("the main video stopped: %s", felshvc_reason (self->fel));
  if (result == FELSHVC_BAD_DATA) {
    felshvc_flush (self->fel);
  } else {
    felshvc_drain (self->fel);
    ret = conv_push_units (self, duration);
    conv_probe (self);
  }
  self->end_sequence = self->discont = TRUE;
  return ret;
}

static gboolean
conv_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  DoviFelConv *self = DOVI_FEL_CONV (parent);

  switch (GST_EVENT_TYPE (event)) {
    case GST_EVENT_STREAM_START:
      if (self->mode == CONV_FEL && felshvc_drain (self->fel) == FELSHVC_OK)
        conv_push_units (self, GST_CLOCK_TIME_NONE);
      conv_reset (self);
      break;
    case GST_EVENT_CAPS:{
      gboolean first = self->caps == NULL;
      GstCaps *caps;

      gst_event_parse_caps (event, &caps);
      gst_caps_replace (&self->caps, caps);
      conv_read_caps (self);
      if (first) {
        conv_note_caps ("profile 7:", caps);
        self->l5_full = dovi_l5_full_wanted ();
        g_object_set_data (G_OBJECT (self), DOVI_L5_FULL_KEY, GINT_TO_POINTER (self->l5_full));
        conv_probe (self);
      } else if (self->mode == CONV_PLAIN && !g_atomic_int_get (&self->two_layers)) {
        conv_send_caps (self);
      }
      gst_event_unref (event);
      return TRUE;
    }
    case GST_EVENT_FLUSH_STOP:
      self->pressure_seek_peak = 0;
      conv_drop_held (self);
      conv_drop_first (self);
      if (self->mode == CONV_PROBE && self->caps != NULL) {
        conv_probe (self);      /* the decoder has nothing of what came out so far */
      } else if (self->fel != NULL) {
        felshvc_flush (self->fel);
        conv_push_codec_data (self);
      }
      self->discont = TRUE;
      self->end_sequence = FALSE;
      break;
    case GST_EVENT_EOS:
      if (self->mode == CONV_PROBE && self->caps != NULL) {
        if (self->fel == NULL || felshvc_drain (self->fel) != FELSHVC_OK || !conv_has_unit (self))
          conv_refuse (self, "the film is too short");
        else if (!conv_fits (self))
          conv_refuse (self, felshvc_reason (self->fel));
        else
          conv_decide (self, CONV_FEL);
      } else if (self->mode == CONV_FEL) {
        felshvc_drain (self->fel);
      }
      if (self->mode == CONV_FEL)
        conv_push_units (self, GST_CLOCK_TIME_NONE);
      conv_pressure_summary (self);
      break;
    default:
      break;
  }
  /* Nothing but the stream start goes in front of the caps. */
  if (self->mode == CONV_PROBE && GST_EVENT_IS_SERIALIZED (event)
      && GST_EVENT_TYPE (event) != GST_EVENT_STREAM_START
      && GST_EVENT_TYPE (event) != GST_EVENT_FLUSH_STOP
      && GST_EVENT_TYPE (event) != GST_EVENT_EOS) {
    g_queue_push_tail (&self->held, event);
    return TRUE;
  }
  return gst_pad_event_default (pad, parent, event);
}

static GstStateChangeReturn
conv_change_state (GstElement * element, GstStateChange transition)
{
  DoviFelConv *self = DOVI_FEL_CONV (element);
  GstStateChangeReturn ret;

  if (transition == GST_STATE_CHANGE_READY_TO_PAUSED) {
    conv_reset (self);
    conv_find_decoders (self);
  }
  ret = GST_ELEMENT_CLASS (dovi_fel_conv_parent_class)->change_state (element, transition);
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY
      || (transition == GST_STATE_CHANGE_READY_TO_PAUSED && ret == GST_STATE_CHANGE_FAILURE)) {
    conv_forget_decoders (self);
    conv_reset (self);
    conv_want_more_buffers (self, FALSE);
    g_atomic_int_set (&self->two_layers, FALSE);
    g_atomic_int_set (&self->no_room, FALSE);
  }
  return ret;
}

static void
conv_finalize (GObject * object)
{
  DoviFelConv *self = DOVI_FEL_CONV (object);

  g_clear_pointer (&self->dolby, gst_structure_free);
  g_mutex_clear (&self->lock);
  G_OBJECT_CLASS (dovi_fel_conv_parent_class)->finalize (object);
}

static void
dovi_fel_conv_init (DoviFelConv * self)
{
  g_mutex_init (&self->lock);
  g_queue_init (&self->held);
  self->sink = gst_pad_new_from_static_template (&conv_sink_template, "sink");
  self->src = gst_pad_new_from_static_template (&conv_src_template, "src");
  gst_pad_set_chain_function (self->sink, conv_chain);
  gst_pad_set_event_function (self->sink, conv_event);
  gst_pad_use_fixed_caps (self->src);
  gst_element_add_pad (GST_ELEMENT (self), self->sink);
  gst_element_add_pad (GST_ELEMENT (self), self->src);
}

static void
dovi_fel_conv_class_init (DoviFelConvClass * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  G_OBJECT_CLASS (klass)->finalize = conv_finalize;
  element->change_state = conv_change_state;
  gst_element_class_add_static_pad_template (element, &conv_sink_template);
  gst_element_class_add_static_pad_template (element, &conv_src_template);
  gst_element_class_set_static_metadata (element, "Dolby Vision FEL converter",
      "Codec/Converter/Video", "Dolby Vision profile 7 as two-layer HEVC",
      "dts_restore_plus contributors");
}

/* --------------------------------------------------------------- dovifelparse */

typedef struct {
  GstBin parent;
  DoviFelConv *conv;
} DoviFelParse;

typedef struct {
  GstBinClass parent;
} DoviFelParseClass;

static GType dovi_fel_parse_get_type (void);
G_DEFINE_TYPE (DoviFelParse, dovi_fel_parse, GST_TYPE_BIN)

static GstStaticPadTemplate parse_sink_template = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-h265, dolby-vision = (boolean) true, "
        "dolby-vision-profile = (int) 7"));
static GstStaticPadTemplate parse_src_template = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC, GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("video/x-h265, parsed = (boolean) true"));

static gboolean
parse_take_dolby (GQuark field, GValue * value, gpointer dolby)
{
  if (!g_str_has_prefix (g_quark_to_string (field), "dolby-vision"))
    return TRUE;
  gst_structure_id_set_value (dolby, field, value);
  return FALSE;
}

/* Our own h265parse rewrites the RPU of a profile 7 stream, and the converter
 * needs the original: h265parse doesn't get to see what the stream is. */
static GstPadProbeReturn
parse_hide_dolby (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  DoviFelConv *conv = user_data;
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
  GstStructure *dolby;
  GstCaps *caps;

  (void) pad;
  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  gst_event_parse_caps (event, &caps);
  caps = gst_caps_copy (caps);
  dolby = gst_structure_new_empty ("dolby");
  gst_structure_filter_and_map_in_place (gst_caps_get_structure (caps, 0),
      parse_take_dolby, dolby);
  g_clear_pointer (&conv->dolby, gst_structure_free);
  conv->dolby = dolby;
  gst_event_unref (event);
  GST_PAD_PROBE_INFO_DATA (info) = gst_event_new_caps (caps);
  gst_caps_unref (caps);
  return GST_PAD_PROBE_OK;
}

static void
dovi_fel_parse_init (DoviFelParse * self)
{
  GstElement *parser = gst_element_factory_make ("h265parse", NULL);
  GstPad *pad;

  self->conv = g_object_new (dovi_fel_conv_get_type (), NULL);
  gst_bin_add (GST_BIN (self), GST_ELEMENT (self->conv));
  if (parser == NULL)
    return;
  gst_bin_add (GST_BIN (self), parser);
  gst_element_link (parser, GST_ELEMENT (self->conv));

  pad = gst_element_get_static_pad (parser, "sink");
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM, parse_hide_dolby,
      self->conv, NULL);
  gst_element_add_pad (GST_ELEMENT (self), gst_ghost_pad_new_from_template ("sink", pad,
          gst_static_pad_template_get (&parse_sink_template)));
  gst_object_unref (pad);
  gst_element_add_pad (GST_ELEMENT (self), gst_ghost_pad_new_from_template ("src",
          self->conv->src, gst_static_pad_template_get (&parse_src_template)));
}

static void
dovi_fel_parse_class_init (DoviFelParseClass * klass)
{
  GstElementClass *element = GST_ELEMENT_CLASS (klass);

  gst_element_class_add_static_pad_template (element, &parse_sink_template);
  gst_element_class_add_static_pad_template (element, &parse_src_template);
  gst_element_class_set_static_metadata (element, "Dolby Vision FEL parser",
      "Codec/Parser/Converter/Video",
      "h265parse for Dolby Vision profile 7 with its full enhancement layer",
      "dts_restore_plus contributors");
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (dovifel_debug, "dovifel", 0, "Dolby Vision FEL");
  /* Above h265parse (128), and its caps are profile 7 only. */
  return gst_element_register (plugin, "dovifelparse", GST_RANK_SECONDARY + 12,
      dovi_fel_parse_get_type ());
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR, GST_VERSION_MINOR, dovifel,
    "Dolby Vision profile 7 with its full enhancement layer", plugin_init, VERSION,
    "LGPL", GST_PACKAGE_NAME, GST_PACKAGE_ORIGIN)
