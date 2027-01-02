/* Runs ../gstdovifel.c in a pipeline against a stand-in for LG's decoder, and compares every
 * buffer the decoder gets with what felshvc makes of the same access units.
 *
 * usage: test-dovifel film.hevc refused.hevc    (single-track profile 7, Annex B, with AUDs) */

#define _GNU_SOURCE             /* memmem */

#include <gst/gst.h>
static gboolean full_frame;     /* the opt-in of Full-frame Dolby Vision, a file on the TV */
#define g_file_test(path, test) (full_frame)
static gint realtek_buffers = 11;       /* the film needs all of them */
#define DOVIFEL_REALTEK_BUFFERS realtek_buffers

#include "../gstdovifel.c"

#include <gst/app/gstappsrc.h>

static gint failed;

#define CHECK(ok, ...) G_STMT_START { gboolean good_ = (ok); \
    g_print ("%s ", good_ ? "ok  " : "FAIL"); g_print (__VA_ARGS__); g_print ("\n"); \
    failed += !good_; } G_STMT_END

/* --- the stand-in for LG's decoder ------------------------------------------------------ */

/* How many more buffers the decoder was asked for last, -1 if it wasn't asked. */
static gint
buffers_asked (void)
{
  gchar *text = NULL;
  gint more = -1, end = 0;

  if (g_file_get_contents (DOVIFEL_DECODER_COMMAND, &text, NULL, NULL)
      && sscanf (text, "param:ed_delay_count=%d:module/vpu/parameters/vx_user_param\n%n", &more, &end) == 1)
    g_assert (end > 0 && text[end] == '\0');
  g_free (text);
  return more;
}

typedef struct { GstElement parent; GstPad *sink; gchar *layer; GPtrArray *buffers; GstCaps *caps; gint ncaps, more, largest[2]; gboolean eos; } Decoder;
typedef struct { GstElementClass parent; } DecoderClass;
static GType decoder_get_type (void);
G_DEFINE_TYPE (Decoder, decoder, GST_TYPE_ELEMENT)
static GstStaticPadTemplate decoder_template = GST_STATIC_PAD_TEMPLATE ("sink", GST_PAD_SINK,
    GST_PAD_ALWAYS, GST_STATIC_CAPS ("video/x-h265"));
static GMutex lock;
static GCond cond;

static GstFlowReturn
decoder_chain (GstPad * pad, GstObject * parent, GstBuffer * buffer)
{
  g_mutex_lock (&lock);
  g_ptr_array_add (((Decoder *) parent)->buffers, buffer);
  g_mutex_unlock (&lock);
  return GST_FLOW_OK;
}

static gboolean
decoder_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  Decoder *self = (Decoder *) parent;
  GstCaps *caps;

  g_mutex_lock (&lock);
  if (GST_EVENT_TYPE (event) == GST_EVENT_CAPS) {
    gst_event_parse_caps (event, &caps);
    gst_caps_replace (&self->caps, caps);
    if (self->ncaps++ == 0)     /* it opens now */
      self->more = buffers_asked ();
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_EOS) {
    self->eos = TRUE;
    g_cond_signal (&cond);
  }
  g_mutex_unlock (&lock);
  gst_event_unref (event);
  return TRUE;
}

static void
decoder_set (GObject * object, guint id, const GValue * value, GParamSpec * spec)
{
  Decoder *self = (Decoder *) object;

  if (G_VALUE_HOLDS (value, GST_TYPE_STRUCTURE)) {      /* only what is in it, as Realtek's */
    gst_structure_get_int (gst_value_get_structure (value), "max-width", &self->largest[0]);
    gst_structure_get_int (gst_value_get_structure (value), "max-height", &self->largest[1]);
    return;
  }
  g_free (self->layer);
  self->layer = g_value_dup_string (value);
}

/* Realtek's reads the largest picture when it opens, and has no property for the layers. */
static GstStateChangeReturn
decoder_change_state (GstElement * element, GstStateChange transition)
{
  Decoder *self = (Decoder *) element;

  if (transition == GST_STATE_CHANGE_NULL_TO_READY && dovifel_realtek ()) {
    g_free (self->layer);
    self->layer = g_strdup (self->largest[0] == 26368 && self->largest[1] == 512 ? "el" :
        self->largest[0] == 3840 && self->largest[1] == 2160 ? "none" : "wrong size");
  }
  return GST_ELEMENT_CLASS (decoder_parent_class)->change_state (element, transition);
}

static void
decoder_get (GObject * object, guint id, GValue * value, GParamSpec * spec)
{
  if (G_VALUE_HOLDS_STRING (value))     /* Realtek's gives nothing back */
    g_value_set_string (value, ((Decoder *) object)->layer);
}

static void
decoder_init (Decoder * self)
{
  self->sink = gst_pad_new_from_static_template (&decoder_template, "sink");
  self->layer = g_strdup ("none");
  self->buffers = g_ptr_array_new_with_free_func ((GDestroyNotify) gst_buffer_unref);
  gst_pad_set_chain_function (self->sink, decoder_chain);
  gst_pad_set_event_function (self->sink, decoder_event);
  gst_element_add_pad (GST_ELEMENT (self), self->sink);
  GST_OBJECT_FLAG_SET (self, GST_ELEMENT_FLAG_SINK);
}

static void
decoder_class_init (DecoderClass * klass)
{
  G_OBJECT_CLASS (klass)->set_property = decoder_set;
  G_OBJECT_CLASS (klass)->get_property = decoder_get;
  GST_ELEMENT_CLASS (klass)->change_state = decoder_change_state;
  g_object_class_install_property (G_OBJECT_CLASS (klass), 1, dovifel_realtek () ?
      g_param_spec_boxed ("resource-info", "", "", GST_TYPE_STRUCTURE, G_PARAM_READWRITE) :
      g_param_spec_string ("shvc-layer", "", "", "none", G_PARAM_READWRITE));
  gst_element_class_add_static_pad_template (GST_ELEMENT_CLASS (klass), &decoder_template);
  gst_element_class_set_static_metadata (GST_ELEMENT_CLASS (klass), "LG", "Codec/Decoder/Video/Hardware", "LG", "LG");
}

/* --- the film --------------------------------------------------------------------------- */

typedef struct { guint8 *data; gsize size; gboolean key; GstClockTime pts; } Unit;

static GArray *
film_load (const gchar * path)
{
  static const guint8 aud[] = { 0, 0, 0, 1, 0x46, 1 };
  GArray *units = g_array_new (FALSE, TRUE, sizeof (Unit));
  gchar *text;
  gsize size;

  if (!g_file_get_contents (path, &text, &size, NULL))
    g_error ("cannot read %s", path);
  for (guint8 * at = (guint8 *) text, *end = at + size; at < end;) {
    guint8 *next = memmem (at + 6, end - at - 6, aud, 6);
    Unit unit = { at, (next ? next : end) - at, FALSE, units->len * GST_SECOND / 24 };

    for (guint8 * nal = at; (nal = memmem (nal, at + unit.size - nal, aud + 1, 3)) != NULL; nal += 3) {
      guint type = nal[3] >> 1 & 63;

      if (type >= 16 && type <= 23)
        unit.key = TRUE;
    }
    g_array_append_val (units, unit);
    at += unit.size;
  }
  return units;
}

/* --- one playback ----------------------------------------------------------------------- */

/* When the decoder is made, and whether it is open before our plugin sees it. */
typedef enum { WITH_CAPS, BEFORE_THE_FILM, OPEN_WITH_CAPS, AFTER_PICTURES } Order;

typedef struct { GstElement *pipeline, *source, *queue; Decoder *decoder; Order order; gulong block; } Player;

static void
player_add_decoder (Player * player, gboolean open)
{
  player->decoder = gst_object_ref_sink (g_object_new (decoder_get_type (), "name", "dvbin0", NULL));
  if (!open)
    gst_bin_add (GST_BIN (player->pipeline), gst_object_ref (player->decoder));
  if (dovifel_realtek ()) {     /* LG's player, before it opens the decoder */
    GstStructure *info = gst_structure_new ("resource-info", "core-type", G_TYPE_STRING, "IP1",
        "max-width", G_TYPE_INT, 3840, "max-height", G_TYPE_INT, 2160, NULL);

    g_object_set (player->decoder, "resource-info", info, NULL);
    gst_structure_free (info);
  }
  if (open) {
    gst_element_set_state (GST_ELEMENT (player->decoder), GST_STATE_READY);
    gst_bin_add (GST_BIN (player->pipeline), gst_object_ref (player->decoder));
  }
  gst_element_sync_state_with_parent (GST_ELEMENT (player->decoder));
}

static GstPadProbeReturn
hold_pictures (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  return GST_PAD_PROBE_OK;      /* a blocking probe: nothing goes on */
}

/* As decodebin3 does it: the decoder is made once the caps are there. */
static void
caps_known (GstPad * pad, GParamSpec * spec, gpointer user_data)
{
  Player *player = user_data;
  GstCaps *caps = gst_pad_get_current_caps (pad);
  GstPad *sink;

  if (caps == NULL)
    return;
  gst_caps_unref (caps);
  if (gst_pad_is_linked (pad))
    return;
  if (player->order == AFTER_PICTURES) {
    sink = gst_element_get_static_pad (player->queue, "sink");
  } else {
    if (player->decoder == NULL)
      player_add_decoder (player, player->order == OPEN_WITH_CAPS);
    sink = gst_element_get_static_pad (GST_ELEMENT (player->decoder), "sink");
  }
  if (gst_pad_link (pad, sink) != GST_PAD_LINK_OK)
    g_error ("cannot link the decoder");
  gst_object_unref (sink);
}

static Player *
player_with_rate (gint num, gint denom, Order order)
{
  Player *player = g_new0 (Player, 1);
  GstElement *parse = gst_element_factory_make ("dovifelparse", NULL);
  GstCaps *caps = gst_caps_from_string ("video/x-h265, stream-format=byte-stream, alignment=au, "
      "width=3840, height=2160, dolby-vision=(boolean)true, dolby-vision-profile=7");
  GstPad *pad;

  gst_caps_set_simple (caps, "framerate", GST_TYPE_FRACTION, num, denom, NULL);

  player->pipeline = gst_pipeline_new (NULL);
  player->source = gst_element_factory_make ("appsrc", NULL);
  g_object_set (player->source, "caps", caps, "format", GST_FORMAT_TIME, "max-bytes", (guint64) 0, NULL);
  gst_caps_unref (caps);
  gst_bin_add_many (GST_BIN (player->pipeline), player->source, parse, NULL);
  gst_element_link (player->source, parse);
  pad = gst_element_get_static_pad (parse, "src");
  g_signal_connect (pad, "notify::caps", G_CALLBACK (caps_known), player);
  gst_object_unref (pad);
  player->order = order;
  if (order == BEFORE_THE_FILM)
    player_add_decoder (player, TRUE);
  if (order == AFTER_PICTURES) {
    player->queue = gst_element_factory_make ("queue", NULL);
    g_object_set (player->queue, "max-size-buffers", 0, "max-size-bytes", 0, "max-size-time", (guint64) 0, NULL);
    gst_bin_add (GST_BIN (player->pipeline), player->queue);
    pad = gst_element_get_static_pad (player->queue, "src");
    player->block = gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BLOCK_DOWNSTREAM, hold_pictures, NULL, NULL);
    gst_object_unref (pad);
  }
  gst_element_set_state (player->pipeline, GST_STATE_PLAYING);
  return player;
}

static Player *
player_new (void)
{
  return player_with_rate (24000, 1001, WITH_CAPS);
}

static void
player_push (Player * player, GArray * film, guint from, guint to)
{
  for (guint i = from; i < to && i < film->len; i++) {
    Unit *unit = &g_array_index (film, Unit, i);
    GstBuffer *buffer = gst_buffer_new_allocate (NULL, unit->size, NULL);

    gst_buffer_fill (buffer, 0, unit->data, unit->size);
    GST_BUFFER_PTS (buffer) = unit->pts;
    GST_BUFFER_DURATION (buffer) = GST_SECOND / 24;
    gst_app_src_push_buffer (GST_APP_SRC (player->source), buffer);
  }
}

static void
player_wait (Player * player)
{
  gint64 end = g_get_monotonic_time () + 20 * G_TIME_SPAN_SECOND;

  gst_app_src_end_of_stream (GST_APP_SRC (player->source));
  g_mutex_lock (&lock);
  while (player->decoder == NULL || !player->decoder->eos)
    if (!g_cond_wait_until (&cond, &lock, end))
      break;
  g_mutex_unlock (&lock);
}

static void
player_free (Player * player)
{
  gst_element_set_state (player->pipeline, GST_STATE_NULL);
  gst_object_unref (player->pipeline);
  if (player->decoder)
    gst_object_unref (player->decoder);
  g_free (player);
}

/* What felshvc makes of the same units: Units, and where @flush says so a seek. */
static GArray *
expected (GArray * film, guint from, guint to, FelShvc ** shvc, gboolean end)
{
  GArray *out = g_array_new (FALSE, TRUE, sizeof (FelShvcUnit));
  FelShvcUnit unit;

  if (*shvc == NULL) {
    *shvc = felshvc_new (0);
    felshvc_set_buffers (*shvc, DOVIFEL_BUFFERS);
    if (dovifel_realtek ())
      felshvc_set_realtek (*shvc, realtek_buffers);
    else
      felshvc_set_webos26 (*shvc, dovifel_webos26 ());
    felshvc_set_rate (*shvc, 24000, 1001);
  }
  for (guint i = from; i < to && i < film->len; i++) {
    Unit *u = &g_array_index (film, Unit, i);

    felshvc_push (*shvc, FELSHVC_BL, u->data, u->size, u->pts);
    while (felshvc_pull (*shvc, &unit))
      g_array_append_val (out, unit);
  }
  if (end) {
    felshvc_drain (*shvc);
    while (felshvc_pull (*shvc, &unit))
      g_array_append_val (out, unit);
  }
  return out;
}

static gboolean
same (Decoder * decoder, guint from, GArray * want)
{
  gboolean ok = decoder->buffers->len - from == want->len;

  for (guint i = 0; ok && i < want->len; i++) {
    GstBuffer *buffer = g_ptr_array_index (decoder->buffers, from + i);
    FelShvcUnit *unit = &g_array_index (want, FelShvcUnit, i);

    ok = gst_buffer_get_size (buffer) == unit->size
        && gst_buffer_memcmp (buffer, 0, unit->data, unit->size) == 0
        && GST_BUFFER_PTS (buffer) == (GstClockTime) unit->pts
        && !GST_BUFFER_FLAG_IS_SET (buffer, GST_BUFFER_FLAG_DELTA_UNIT) == unit->key;
    if (!ok)
      g_print ("     unit %u of %u: %u bytes for %u\n", i, want->len,
          (guint) gst_buffer_get_size (buffer), (guint) unit->size);
  }
  if (decoder->buffers->len - from != want->len)
    g_print ("     %u units for %u\n", decoder->buffers->len - from, want->len);
  return ok;
}

/* How many pictures are shown in display order from the start on. LG's decoder has 10
 * buffers for them: with any other order the finished ones wait in there, and it stops. */
static guint
in_order (GArray * units)
{
  static const guint8 start[] = { 0, 0, 0, 1 };
  guint n = 0;

  for (guint i = 0; i < units->len; i++) {
    FelShvcUnit *unit = &g_array_index (units, FelShvcUnit, i);
    const guint8 *nal = NULL, *last = unit->data, *next;

    while ((next = memmem (last + 4, unit->data + unit->size - last - 4, start, 4)) != NULL) {
      nal = last + 4;
      last = next;
    }
    if (last[4] >> 1 != 62)     /* only a shown picture has an RPU behind it */
      continue;
    if (unit->key && dovifel_realtek ())        /* and there a keyframe, test-felshvc-realtek.c */
      continue;
    /* first_slice flag, PPS 41, type B, then 16 bits of the number */
    if (((nal[3] << 16 | nal[4] << 8 | nal[5]) >> 3 & 0xffff) != 1024 + n)
      break;
    n++;
  }
  return n;
}

/* How many pictures LG's decoder shows of the second layer, or doesn't show of ours. It
 * shows layer 1, but after 5 pictures of layer 0 in a row it is the other way round. It
 * decides that when the next picture comes. After a flush the count goes on. */
static guint
wrongly_shown (GArray * units)
{
  guint n = 0, run = 4;
  gboolean show[2], ours = FALSE;
  gint last = -1;

  for (guint i = 0; i < units->len; i++) {
    FelShvcUnit *unit = &g_array_index (units, FelShvcUnit, i);
    const guint8 *end = unit->data + unit->size, *p = unit->data;

    while ((p = memmem (p, end - p, "\0\0\0\1", 4)) != NULL) {
      gint layer = (p[4] & 1) << 5 | p[5] >> 3, type = p[4] >> 1;

      p += 4;
      if (type == 62)           /* only a shown picture has an RPU behind it */
        ours = TRUE;
      if (type > 31 || !(p[2] & 0x80))
        continue;
      show[layer] = (run < 5) == (layer == 1);
      run = layer ? 0 : run + 1;
      if (last == 0 ? show[0] : last == 1 && ours && !show[1])
        n++;
      last = layer;
      ours = FALSE;
    }
  }
  return n;
}

static guint
next_key (GArray * film, guint i)
{
  while (i < film->len && !g_array_index (film, Unit, i).key)
    i++;
  return i;
}

static void
seek (Player * player, guint wait_for)
{
  GstPad *pad = gst_element_get_static_pad (player->source, "src");
  GstSegment segment;

  /* everything pushed so far has arrived */
  for (guint i = 0; i < 2000; i++) {
    gboolean there;

    g_mutex_lock (&lock);
    there = player->decoder && player->decoder->buffers->len >= wait_for;
    g_mutex_unlock (&lock);
    if (there)
      break;
    g_usleep (5000);
  }
  gst_segment_init (&segment, GST_FORMAT_TIME);
  gst_pad_push_event (pad, gst_event_new_flush_start ());
  gst_pad_push_event (pad, gst_event_new_flush_stop (TRUE));
  gst_pad_push_event (pad, gst_event_new_segment (&segment));
  gst_object_unref (pad);
  g_mutex_lock (&lock);
  g_ptr_array_set_size (player->decoder->buffers, 0);
  g_mutex_unlock (&lock);
}

static Player *
player_play (GArray * film, gint num, gint denom)
{
  Player *player = player_with_rate (num, denom, WITH_CAPS);

  player_push (player, film, 0, film->len);
  player_wait (player);
  return player;
}

static gboolean
asks_for_buffers (void)
{
  return dovifel_webos26 () && !dovifel_realtek ();
}

/* Two layers in a Realtek decoder without room for them go over other memory. */
static void
decoder_orders (GArray * film, GArray * two_layers)
{
  static const gchar *const name[] = { NULL, "before the film", "with the caps, and opened first", "after some pictures, and opened first" };

  for (Order order = BEFORE_THE_FILM; order <= AFTER_PICTURES; order++) {
    Player *player = player_with_rate (24000, 1001, order);
    guint from = 0, half = film->len / 2, upper = 0;
    gint profile = 0;

    if (order == AFTER_PICTURES) {
      GstPad *src = gst_element_get_static_pad (player->queue, "src"), *sink;
      guint level = 0;

      player_push (player, film, 0, half);
      for (guint i = 0; i < 2000 && level < half; i++) {
        g_usleep (5000);
        g_object_get (player->queue, "current-level-buffers", &level, NULL);
      }
      g_usleep (100000);
      player_add_decoder (player, TRUE);
      sink = gst_element_get_static_pad (GST_ELEMENT (player->decoder), "sink");
      g_assert (gst_pad_link (src, sink) == GST_PAD_LINK_OK);
      gst_pad_remove_probe (src, player->block);
      gst_object_unref (sink);
      gst_object_unref (src);
      player_push (player, film, half, film->len);
      from = next_key (film, half);
    } else {
      player_push (player, film, 0, film->len);
    }
    player_wait (player);

    if (!dovifel_realtek ()) {
      CHECK (same (player->decoder, 0, two_layers), "a decoder made %s: LG's gets both layers", name[order]);
      player_free (player);
      continue;
    }
    for (guint i = 0; i < player->decoder->buffers->len; i++) {
      GstMapInfo map;

      gst_buffer_map (g_ptr_array_index (player->decoder->buffers, i), &map, GST_MAP_READ);
      for (gsize at = 0; at + 5 < map.size; at++)
        upper += !map.data[at] && !map.data[at + 1] && map.data[at + 2] == 1 && (map.data[at + 3] & 1 || map.data[at + 4] >> 3);
      gst_buffer_unmap (g_ptr_array_index (player->decoder->buffers, i), &map);
    }
    gst_structure_get_int (gst_caps_get_structure (player->decoder->caps, 0), "dolby-vision-profile", &profile);
    CHECK (upper == 0 && profile == 8 && player->decoder->largest[1] == 2160
        && player->decoder->buffers->len == film->len - from
        && !GST_BUFFER_FLAG_IS_SET (g_ptr_array_index (player->decoder->buffers, 0), GST_BUFFER_FLAG_DELTA_UNIT),
        "a decoder made %s: no room for two layers, so %u frames with one and %u with two", name[order],
        player->decoder->buffers->len, upper);
    player_free (player);
  }
}

/* Both layers share the 12 picture buffers of a Realtek decoder, which stops for good when they
 * run out. So a film is looked at before the decoder gets two layers. */
static void
too_few_buffers (GArray * film)
{
  GstStructure *caps;
  Player *player;
  GArray *want;
  FelShvc *shvc = NULL;
  gchar *log = NULL;
  gint profile = 0;
  guint key = next_key (film, 11);

  realtek_buffers = 10;
  remove (DOVIFEL_LOG);
  player = player_play (film, 24000, 1001);
  caps = gst_caps_get_structure (player->decoder->caps, 0);
  CHECK (player->decoder->ncaps == 1 && gst_structure_get_int (caps, "dolby-vision-profile", &profile)
      && profile == 8 && player->decoder->buffers->len == film->len && player->decoder->largest[1] == 2160,
      "a film that needs too many picture buffers: all of it with one layer");
  player_free (player);
  CHECK (g_file_get_contents (DOVIFEL_LOG, &log, NULL, NULL)
      && strstr (log, "the enhancement layer can't be used: it needs 11 picture buffers, 10 at most: "),
      "and the log has the numbers");
  g_free (log);
  realtek_buffers = 11;

  player = player_new ();
  player_push (player, film, 0, 10);
  g_usleep (300000);
  CHECK (player->decoder == NULL, "after 10 pictures nothing is decided");
  {
    GstPad *pad = gst_element_get_static_pad (player->source, "src");
    GstSegment segment;

    gst_segment_init (&segment, GST_FORMAT_TIME);
    gst_pad_push_event (pad, gst_event_new_flush_start ());
    gst_pad_push_event (pad, gst_event_new_flush_stop (TRUE));
    gst_pad_push_event (pad, gst_event_new_segment (&segment));
    gst_object_unref (pad);
  }
  player_push (player, film, key, film->len);
  player_wait (player);
  want = expected (film, key, film->len, &shvc, TRUE);
  CHECK (want->len > 0 && same (player->decoder, 0, want), "a jump before that: like a start from frame %u", key);
  player_free (player);
  felshvc_free (shvc);
}

static void
more_buffers (GArray * film, GArray * refused)
{
  static const struct { const gchar *pools; gint more; } tv[] = {
    { "0x0000000056c00000\t0x12c00000\tVDEC_VPB0_hma\n0x0000000056c00000\t0x12c00000\tvpb\n0x0000000069800000\t0x9400000\tvpb8k\n", 2 },
    { "0x0000000056c00000\t0x10200000\tvpb\n", 2 },     /* 258 MB */
    { "0x0000000056c00000\t0x10100000\tvpb\n", 1 },
    { "0x0000000056c00000\t0xf000000\tvpb\n", 1 },      /* 240 MB */
    { "0x0000000056c00000\t0xef00000\tvpb\n", -1 },
    { "0x0000000056c00000\t0x8000000\tvpb\n", -1 },
    { "0x0000000069800000\t0x12c00000\tvpb8k\n", -1 },
    { NULL, -1 },
  };
  gint two = asks_for_buffers () ? 2 : -1, none = asks_for_buffers () ? 0 : -1;
  Player *player, *next;

  for (guint i = 0; i < G_N_ELEMENTS (tv); i++) {
    gint want = asks_for_buffers () ? tv[i].more : -1;

    remove (DOVIFEL_DECODER_COMMAND);
    remove (DOVIFEL_MEMORY_POOLS);
    if (tv[i].pools)
      g_file_set_contents (DOVIFEL_MEMORY_POOLS, tv[i].pools, -1, NULL);
    player = player_play (film, 24000, 1001);
    CHECK (player->decoder->more == want, "TV %u: the decoder opens with %d more buffers", i, player->decoder->more);
    player_free (player);
    CHECK (buffers_asked () == (want > 0 ? 0 : -1), "and after the film it is %d", buffers_asked ());
  }

  g_file_set_contents (DOVIFEL_MEMORY_POOLS, tv[0].pools, -1, NULL);
  remove (DOVIFEL_DECODER_COMMAND);
  player_free (player_play (refused, 24000, 1001));
  player_free (player_play (film, 50, 1));
  player = player_new ();
  CHECK (buffers_asked () == -1, "none for films with one layer, or before the decoder opens");
  player_free (player);

  player = player_play (film, 24000, 1001);
  next = player_play (film, 24000, 1001);
  player_free (player);
  CHECK (next->decoder->more == two && buffers_asked () == two, "the next film keeps them when the last one goes");
  player_free (next);
  CHECK (buffers_asked () == none, "and gives them back");
}

static void
buffer_pressure (void)
{
  DoviFelConv *self = g_object_new (dovi_fel_conv_get_type (), NULL);
  FelShvcUnit unit = { 0 };
  gchar *log = NULL;

  if (asks_for_buffers ()) {
    static const gchar *const pools[] = {
      "0x56c00000\t0xef00000\tvpb\n",
      "0x56c00000\t0xf000000\tvpb\n",
      "0x56c00000\t0x12c00000\tvpb\n"
    };

    for (guint i = 0; i < G_N_ELEMENTS (pools); i++) {
      g_file_set_contents (DOVIFEL_MEMORY_POOLS, pools[i], -1, NULL);
      conv_want_more_buffers (self, TRUE);
      CHECK (self->pressure_limit == 8 + i, "configured capacity follows the %u extra buffers requested", i);
      conv_want_more_buffers (self, FALSE);
      CHECK (self->pressure_limit == 0, "no capacity after releasing the decoder");
    }
  }
  remove (DOVIFEL_LOG);
  unit.picture_buffer_demand = 10;
  conv_buffer_pressure (self, &unit);
  CHECK (self->pressure_frames == 0, "no buffer demand tracking without a configured limit");

  self->pressure_limit = 10;
  unit.picture_buffer_demand = 0;
  conv_buffer_pressure (self, &unit);
  unit.picture_buffer_demand = 8;
  conv_buffer_pressure (self, &unit);
  unit.picture_buffer_demand = 9;
  unit.pts = 123;
  conv_buffer_pressure (self, &unit);
  unit.pts = 124;
  conv_buffer_pressure (self, &unit);
  unit.picture_buffer_demand = 10;
  unit.pts = 125;
  conv_buffer_pressure (self, &unit);
  unit.picture_buffer_demand = 11;
  unit.pts = 126;
  conv_buffer_pressure (self, &unit);
  CHECK (self->pressure_frames == 5 && self->pressure_peak == 11 && self->pressure_near == 2
      && self->pressure_at == 1 && self->pressure_over == 1, "pressure counts made pictures only");
  /* Flush as on a seek: rearm the warning without losing playback totals. */
  conv_event (self->sink, GST_OBJECT (self), gst_event_new_flush_stop (TRUE));
  CHECK (self->pressure_frames == 5 && self->pressure_peak == 11
      && self->pressure_seek_peak == 0 && self->pressure_limit == 10
      && self->pressure_near == 2 && self->pressure_at == 1 && self->pressure_over == 1,
      "a seek resets the warning peak but not the playback statistics");
  unit.picture_buffer_demand = 9;
  unit.pts = 127;
  conv_buffer_pressure (self, &unit);
  unit.pts = 128;
  conv_buffer_pressure (self, &unit);
  unit.picture_buffer_demand = 10;
  unit.pts = 129;
  conv_buffer_pressure (self, &unit);
  conv_event (self->sink, GST_OBJECT (self), gst_event_new_flush_stop (TRUE));
  unit.picture_buffer_demand = 9;
  unit.pts = 130;
  conv_buffer_pressure (self, &unit);
  conv_pressure_summary (self);
  conv_pressure_summary (self);
  CHECK (self->pressure_frames == 0 && self->pressure_peak == 0
      && self->pressure_seek_peak == 0 && self->pressure_limit == 10,
      "summary resets counts and both peaks but keeps the decoder's configured limit");
  if (g_file_get_contents (DOVIFEL_LOG, &log, NULL, NULL)) {
    const gchar *summary = strstr (log, "FEL picture buffers:");

    CHECK (strstr (log, "FEL picture buffer demand: new peak 9/10 (near the limit) at 0:00:00.000000123")
        && !strstr (log, "0:00:00.000000124")
        && strstr (log, "FEL picture buffer demand: new peak 10/10 (at the limit) at 0:00:00.000000125")
        && strstr (log, "FEL picture buffer demand: new peak 11/10 (over the limit) at 0:00:00.000000126")
        && strstr (log, "FEL picture buffer demand: new peak 9/10 (near the limit) at 0:00:00.000000127")
        && !strstr (log, "0:00:00.000000128")
        && strstr (log, "FEL picture buffer demand: new peak 10/10 (at the limit) at 0:00:00.000000129")
        && strstr (log, "FEL picture buffer demand: new peak 9/10 (near the limit) at 0:00:00.000000130")
        && strstr (log, "peak demand 11/10, 9 pictures, 5 near the limit, 2 at the limit, 1 over")
        && summary && !strstr (summary + 1, "FEL picture buffers:"),
        "only a new high-water mark near the limit is logged per seek, with one playback summary");
  } else {
    CHECK (FALSE, "pressure log is readable");
  }
  g_free (log);

  for (guint limit = 8; limit <= 10; limit++) {
    self->pressure_limit = limit;
    unit.picture_buffer_demand = limit - 1;
    conv_buffer_pressure (self, &unit);
    unit.picture_buffer_demand = limit;
    conv_buffer_pressure (self, &unit);
    unit.picture_buffer_demand = limit + 1;
    conv_buffer_pressure (self, &unit);
    CHECK (self->pressure_frames == 3 && self->pressure_near == 1 && self->pressure_at == 1
        && self->pressure_over == 1, "capacity %u: near, at and over", limit);
    conv_pressure_summary (self);
  }
  gst_object_unref (self);
}

int
main (int argc, char **argv)
{
  GArray *film, *refused, *want;
  FelShvc *shvc = NULL;
  GstStructure *caps;
  Player *player;
  guint key, half;
  gint num, denom, profile;

  if (argc < 3)
    return 2;
  gst_init (NULL, NULL);
  plugin_init (NULL);
#ifdef DECODER_REALTEK
  CHECK (dovifel_realtek (), "the TV has Realtek's decoder");
#endif
#ifdef DECODER_NEW               /* the form follows the TV's decoder, not its webOS version */
  CHECK (dovifel_decoder_is_new () == DECODER_NEW && dovifel_webos26 () == DECODER_NEW,
      "the TV has the %s decoder", DECODER_NEW ? "new" : "old");
#endif
  film = film_load (argv[1]);
  refused = film_load (argv[2]);
  g_print ("     %u and %u film frames\n", film->len, refused->len);

  player = player_new ();
  player_push (player, film, 0, film->len);
  player_wait (player);
  want = expected (film, 0, film->len, &shvc, TRUE);
  CHECK (player->decoder && !g_strcmp0 (player->decoder->layer, "el"), "the decoder is told about two layers before it opens");
  CHECK (same (player->decoder, 0, want), "the whole film: %u units, bit for bit", want->len);
  CHECK (in_order (want) == film->len, "%u of %u pictures come out in display order", in_order (want), film->len);
  if (!dovifel_webos26 () && !dovifel_realtek ())
    CHECK (wrongly_shown (want) == 0, "LG's decoder shows our pictures and nothing else");
  caps = gst_caps_get_structure (player->decoder->caps, 0);
  CHECK (player->decoder->ncaps == 1 && gst_structure_get_int (caps, "dolby-vision-profile", &profile)
      && profile == 8 && !gst_structure_has_field (caps, "codec_data")
      && !g_strcmp0 (gst_structure_get_string (caps, "stream-format"), "byte-stream")
      && gst_structure_get_fraction (caps, "framerate", &num, &denom) && num == 24000 && denom == 1001,
      "one caps: profile 8, Annex B, the film's rate");
  player_free (player);
  felshvc_free (shvc);
  shvc = NULL;
  decoder_orders (film, want);

  /* The clip has no active area to change: test-felshvc-area.c does that part. */
  full_frame = TRUE;
  player = player_new ();
  player_push (player, film, 0, film->len);
  player_wait (player);
  CHECK (player->decoder && !g_strcmp0 (player->decoder->layer, "el") && same (player->decoder, 0, want),
      "the same with Full-frame Dolby Vision on");
  player_free (player);
  full_frame = FALSE;

  half = film->len / 2;
  key = next_key (film, half + 3);
  player = player_new ();
  player_push (player, film, 0, half);
  want = expected (film, 0, half, &shvc, FALSE);
  seek (player, want->len);
  felshvc_flush (shvc);
  player_push (player, film, key, film->len);
  player_wait (player);
  want = expected (film, key, film->len, &shvc, TRUE);
  CHECK (want->len > 0 && same (player->decoder, 0, want), "a jump from frame %u to %u: %u units, bit for bit", half, key, want->len);
  player_free (player);
  felshvc_free (shvc);

  player = player_new ();
  player_push (player, refused, 0, refused->len);
  player_wait (player);
  caps = gst_caps_get_structure (player->decoder->caps, 0);
  CHECK (!g_strcmp0 (player->decoder->layer, "none") && player->decoder->buffers->len == refused->len
      && gst_structure_get_int (caps, "dolby-vision-profile", &profile) && profile == (dovifel_realtek () ? 8 : 7),
      "a film felshvc refuses: all %u of %u frames as they are, one layer", player->decoder->buffers->len, refused->len);
  player_free (player);

  for (guint i = 0; i < 3; i++) {
    static const gint rate[][2] = { { 30, 1 }, { 50, 1 }, { 60000, 1001 } };
    gboolean fel;

    player = player_play (film, rate[i][0], rate[i][1]);
    fel = !g_strcmp0 (player->decoder->layer, "el");
    CHECK (fel == (i == 0) && (fel || player->decoder->buffers->len == film->len),
        "a film with %d/%d pictures a second: %s", rate[i][0], rate[i][1], fel ? "both layers" : "all of it with one layer");
    player_free (player);
  }

  player = player_new ();
  gst_element_set_state (player->pipeline, GST_STATE_NULL);
  CHECK (TRUE, "stopped before the first frame");
  player_free (player);

  more_buffers (film, refused);
  if (dovifel_realtek ())
    too_few_buffers (film);
  buffer_pressure ();

  g_print ("%s\n", failed ? "FAILED" : "all good");
  return failed != 0;
}
