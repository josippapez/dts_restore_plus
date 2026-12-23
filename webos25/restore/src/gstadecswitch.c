/* gstadecswitch.c — audio decoder-switching bin for webOS 25 (LG C5)
 *
 * WHY THIS EXISTS
 * ---------------
 * On the C5, Stremio issues two `selectTrack` calls ~50 ms apart at startup
 * (saved Dolby track, then a revert to track 0) and follows them with a resume
 * seek. decodebin3 reacts to the second select by REMOVING the AC-3 decoder it
 * had just created — see reconfigure_output_stream() in LG's
 * gst-plugins-base/gst/playback/gstdecodebin3.c:5246-5279, which posts
 * `changing-decoder`, unlinks, sets the decoder to NULL and drops it. The
 * removed decoder is `decproxy`, and its DSP set-up is still in flight; the
 * seek's FLUSH-START then lands on a DSP decoderbin that is "not connected
 * yet" and audio DSP0 null-derefs in eform_flush(). Measured on the TV: the
 * DSP dies when the flush arrives within ~10 ms of that teardown, and does not
 * when it arrives ~27 ms later.
 *
 * decodebin3 keeps an existing decoder instead of removing it iff that
 * decoder's sink pad answers accept-caps TRUE for the new stream's caps
 * (gstdecodebin3.c:5194-5205). So this element is a decoder, from decodebin3's
 * point of view, that accepts EVERY family we care about — Dolby, TrueHD/MLP
 * and DTS — and therefore is never removed across an audio-track switch. It
 * swaps its *inner* decoder instead, on its own terms, and holds back the
 * upstream SEEK until a hardware teardown has settled.
 *
 * INNER DECODERS are created by explicit factory name only:
 *   Dolby (x-ac3 / x-eac3 / x-private1-ac3) -> `decproxy`  (stays on the DSP)
 *   TrueHD (x-true-hd) -> `avdec_truehd`,  MLP (x-mlp) -> `avdec_mlp`
 *   DTS (x-dts / x-private1-dts / x-unknown,codec-id=A_DTS) -> `dtsdec`
 * Never by a rank search: this element outranks all of them (320), so a rank
 * search would select itself.
 *
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */

#ifdef HAVE_CONFIG_H
#include "config.h"
#endif

#include "gstadecswitch.h"
#include "audio-label.h"
#include "lgroute-control.h"
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

GST_DEBUG_CATEGORY_STATIC (adecswitch_debug);
#define GST_CAT_DEFAULT adecswitch_debug

/* > avdec_truehd (310) > decproxy (300, set by LG's gstcool.conf), so
 * decodebin3 picks us first for every family in the sink template. */
#define ADECSWITCH_RANK 320

#define DEFAULT_HW_TEARDOWN_GRACE_MS 100
#define DEFAULT_POST_CHANGING_DECODER TRUE

/* Hard ceiling on how long a SEEK may be held, so a teardown that never
 * completes cannot wedge the seeking thread (uMS' main loop) forever. */
#define ADECSWITCH_MAX_SEEK_HOLD_US (500 * G_TIME_SPAN_MILLISECOND)

#define DECPROXY_FACTORY "decproxy"

enum
{
  PROP_0,
  PROP_HW_TEARDOWN_GRACE_MS,
  PROP_POST_CHANGING_DECODER
};

/* Every family we can host, so decodebin3's accept-caps probe on our sink pad
 * says TRUE across a Dolby <-> TrueHD <-> DTS track switch. The DTS entries
 * mirror the patched dtsdec's sink caps (src/gstdtsdec.c:739), including LG's
 * matroskademux retag of raw DTS. */
static GstStaticPadTemplate sink_template = GST_STATIC_PAD_TEMPLATE ("sink",
    GST_PAD_SINK,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-ac3; audio/x-eac3; audio/x-private1-ac3; "
        "audio/x-true-hd; audio/x-mlp; "
        "audio/x-dts; audio/x-private1-dts; "
        "audio/x-unknown, codec-id = (string) A_DTS"));

/* audio/x-media is what decproxy emits while its actual decoder is still a
 * puppet (gstdecproxy2.c:2085-2090); audio/x-raw is what our software decoders
 * emit. Both must be in the template or the bin cannot be linked downstream. */
static GstStaticPadTemplate src_template = GST_STATIC_PAD_TEMPLATE ("src",
    GST_PAD_SRC,
    GST_PAD_ALWAYS,
    GST_STATIC_CAPS ("audio/x-raw; audio/x-media"));

G_DEFINE_TYPE (GstAdecSwitch, gst_adecswitch, GST_TYPE_BIN);

/* ---------------------------------------------------------------------------
 * Our own factory rank while an inner decproxy is alive.
 *
 * decproxy picks its inner decoder from a FRESH rank-sorted DECODER factory
 * list filtered by caps, skipping only its own factory
 * (gstdecproxy2.c:1413-1481). At rank 320 we would be the top match for
 * audio/x-ac3 and decproxy would instantiate an adecswitch inside itself,
 * which would instantiate another decproxy, and so on. So demote our factory
 * to GST_RANK_NONE for as long as any inner decproxy exists.
 *
 * CONFIRMED IN THE 1.24 CORE SOURCE (the monorepo this payload is built
 * against): gst_plugin_feature_set_rank() only writes feature->rank —
 * gstreamer/gst/gstpluginfeature.c:162-169 — and never touches the registry.
 * The registry's feature-list cookie returned by
 * gst_registry_get_feature_list_cookie() (gstreamer/gst/gstregistry.c:2036-2041)
 * is registry->priv->cookie, bumped ONLY when a feature is added or removed
 * (gstregistry.c:524, :607, :638). decodebin3 rebuilds and re-sorts its cached
 * factory list only when that cookie changes
 * (gst_decode_bin_update_factories_list, gstdecodebin3.c:2865-2897), so an
 * already-running decodebin3 keeps the list it built while we were at 320 and
 * still prefers us. A decodebin3 created *while* we are demoted would not see
 * us at all (its list is built with minrank GST_RANK_MARGINAL), which is why
 * the demotion is reference-counted and lifted again as soon as the last inner
 * decproxy reaches NULL, instead of being permanent.
 *
 * Process-global state: the rank lives in the registry, shared by every
 * adecswitch instance in this process. A static GMutex needs no initialiser.
 * ------------------------------------------------------------------------- */
static GMutex adecswitch_rank_lock;
static guint adecswitch_hw_users;

static void
gst_adecswitch_rank_hold (GstAdecSwitch * self)
{
  GstElementFactory *factory = gst_element_get_factory (GST_ELEMENT_CAST (self));

  g_mutex_lock (&adecswitch_rank_lock);
  if (adecswitch_hw_users++ == 0 && factory != NULL) {
    GST_INFO_OBJECT (self, "demoting adecswitch factory to GST_RANK_NONE "
        "while an inner decproxy exists");
    gst_plugin_feature_set_rank (GST_PLUGIN_FEATURE (factory), GST_RANK_NONE);
  }
  g_mutex_unlock (&adecswitch_rank_lock);
}

static void
gst_adecswitch_rank_release (GstAdecSwitch * self)
{
  GstElementFactory *factory = gst_element_get_factory (GST_ELEMENT_CAST (self));

  g_mutex_lock (&adecswitch_rank_lock);
  if (--adecswitch_hw_users == 0 && factory != NULL) {
    GST_INFO_OBJECT (self, "restoring adecswitch factory rank %d",
        ADECSWITCH_RANK);
    gst_plugin_feature_set_rank (GST_PLUGIN_FEATURE (factory), ADECSWITCH_RANK);
  }
  g_mutex_unlock (&adecswitch_rank_lock);
}

/* ------------------------------------------------------------------------ */

/* The factory that decodes @caps, or NULL. Returned strings are static, and a
 * family switch is exactly "the factory name changed" — which also makes
 * TrueHD -> MLP a switch (different factory) and AC-3 -> E-AC-3 not one
 * (decproxy swaps its own inner decoder for that). */
static gboolean
gst_adecswitch_truehd_passthrough (const GstStructure * caps)
{
  gint rate = 0;
  return (!gst_structure_has_field (caps, "rate")
      || (gst_structure_get_int (caps, "rate", &rate)
          && (rate == 48000 || rate == 96000 || rate == 192000)))
      && lgroute_control_receiver () && lgroute_control_unmixed () >= 0;
}

static const gchar *
gst_adecswitch_factory_for_caps (GstCaps * caps)
{
  const GstStructure *s;
  const gchar *name;

  if (caps == NULL || gst_caps_is_empty (caps) || gst_caps_is_any (caps))
    return NULL;

  s = gst_caps_get_structure (caps, 0);
  name = gst_structure_get_name (s);

  if (!g_strcmp0 (name, "audio/x-ac3") || !g_strcmp0 (name, "audio/x-eac3")
      || !g_strcmp0 (name, "audio/x-private1-ac3"))
    return DECPROXY_FACTORY;
  if (!g_strcmp0 (name, "audio/x-true-hd"))
    return gst_adecswitch_truehd_passthrough (s) ? "truehdmat" : "avdec_truehd";
  if (!g_strcmp0 (name, "audio/x-mlp"))
    return "avdec_mlp";
  if (!g_strcmp0 (name, "audio/x-dts")
      || !g_strcmp0 (name, "audio/x-private1-dts"))
    return "dtsdec";
  if (!g_strcmp0 (name, "audio/x-unknown")
      && !g_strcmp0 (gst_structure_get_string (s, "codec-id"), "A_DTS"))
    return "dtsdec";

  return NULL;
}

static gboolean
gst_adecswitch_is_decproxy (GstElement * element)
{
  GstElementFactory *factory = gst_element_get_factory (element);

  return factory != NULL
      && !g_strcmp0 (GST_OBJECT_NAME (factory), DECPROXY_FACTORY);
}

/* ---------------------------------------------------------------------------
 * LG's label for a Blu-ray style Dolby Digital Plus track.
 *
 * Such a track is an AC-3 core frame plus an E-AC-3 dependent substream
 * (MakeMKV writes it as A_EAC3, MediaInfo calls it "Blu-ray Disc" profile).
 * Upstream ac3parse names a stream by its first frame's bsid and skips
 * dependent frames (gstac3parse.c:469-477, :628), so the caps here are most
 * likely audio/x-ac3 (a check keyed on audio/x-eac3 never fired for a tester).
 * LG's audio service has the track as "ac3", while LG's decoder still finds
 * the Atmos objects: a tester's CS reported codec "ac3", immersive "atmos"
 * for the 2016 Dolby Atmos demo disc's E-AC-3 JOC track, with this payload on
 * and off. LG then asks eARC for plain Dolby Digital, cannot bypass an E-AC-3
 * decoder that way, and the receiver gets stereo PCM. Writing "eac3" for the
 * pipeline gave Atmos on the tester's soundbar.
 *
 * Plain AC-3 cannot carry Atmos, so "ac3" with "atmos" is that case. LG writes
 * its label at every track selection and again when its decoder reports
 * (starfish-media-pipeline resubmits on a changed codec-name or immersive
 * value), so each Dolby track start is watched for a few seconds and corrected
 * as often as LG writes that pair. The call is the one lgroute.c makes for its
 * carrier.
 *
 * TrueHD Atmos is advertised by the MAT carrier caps instead. Keep the
 * original AC-3 / E-AC-3 correction, but do not poll or rewrite TrueHD labels.
 * ------------------------------------------------------------------------- */
#ifndef LUNA_SEND
#define LUNA_SEND "/usr/bin/luna-send"
#endif
#define LABEL_POLLS 16
#define LABEL_POLL_US (300 * G_TIME_SPAN_MILLISECOND)

/* @pipeline's object in a getAudioInputProperty @reply and its length, or NULL. */
static const gchar *
gst_adecswitch_label_object (const gchar * reply, const gchar * pipeline, gsize * length)
{
  gchar *key = g_strdup_printf ("\"pipelineId\":\"%s\"", pipeline);
  const gchar *match = strstr (reply, key), *start = match, *end;

  g_free (key);
  while (start != NULL && start > reply && *start != '{')
    start--;
  end = match != NULL ? strchr (match, '}') : NULL;
  if (end == NULL)
    return NULL;
  *length = end - start;
  return start;
}

/* TRUE when @pipeline has both of the given audio input properties. */
static gboolean
gst_adecswitch_label_matches (const gchar * reply, const gchar * pipeline,
    AudioLabel label)
{
  gsize length = 0;
  const gchar *object = gst_adecswitch_label_object (reply, pipeline, &length);
  const gchar *codec = audio_codec_to_string (label.codec);
  const gchar *immersive = atmos_state_to_string (label.atmos);

  if (object == NULL || codec == NULL || immersive == NULL)
    return FALSE;

  gchar *codec_key = g_strdup_printf ("\"codec\":\"%s\"", codec);
  gchar *immersive_key = g_strdup_printf ("\"immersive\":\"%s\"", immersive);
  gboolean matches = g_strstr_len (object, length, codec_key) != NULL
      && g_strstr_len (object, length, immersive_key) != NULL;

  g_free (codec_key);
  g_free (immersive_key);
  return matches;
}

/* @pipeline's codec in a getAudioInputProperty @reply. */
static gboolean
gst_adecswitch_label_codec (const gchar * reply, const gchar * pipeline, gchar codec[32])
{
  static const gchar key[] = "\"codec\":\"";
  gsize length = 0;
  const gchar *object = gst_adecswitch_label_object (reply, pipeline, &length), *value, *end;

  value = object != NULL ? g_strstr_len (object, length, key) : NULL;
  end = value != NULL ? strchr (value + sizeof key - 1, '"') : NULL;
  if (end == NULL || end - value - (sizeof key - 1) >= 32)
    return FALSE;
  g_strlcpy (codec, value + sizeof key - 1, end - value - (sizeof key - 1) + 1);
  return codec[0] != 0;
}

static gboolean
gst_adecswitch_luna (const gchar * uri, const gchar * payload, gchar ** reply)
{
  const gchar *argv[] = { LUNA_SEND, "-n", "1", "-w", "2000", uri, payload, NULL };
  /* LG's LD_PRELOAD in the media pipeline breaks luna-send. */
  gchar **env = g_environ_unsetenv (g_get_environ (), "LD_PRELOAD"), *out = NULL;
  gboolean ok = g_spawn_sync (NULL, (gchar **) argv, env, G_SPAWN_STDERR_TO_DEV_NULL,
      NULL, NULL, &out, NULL, NULL, NULL) && out != NULL
      && strstr (out, "\"returnValue\":true") != NULL;

  g_strfreev (env);
  if (reply != NULL)
    *reply = out;
  else
    g_free (out);
  return ok;
}

/* This process's pipeline id, from -scom.webos.pipeline.<id>. */
static gboolean
gst_adecswitch_pipeline_id (gchar id[64])
{
  static const gchar prefix[] = "-scom.webos.pipeline.";
  gchar *args = NULL;
  gsize length = 0;

  id[0] = 0;
  if (!g_file_get_contents ("/proc/self/cmdline", &args, &length, NULL))
    return FALSE;
  for (gchar * arg = args; arg < args + length; arg += strlen (arg) + 1)
    if (g_str_has_prefix (arg, prefix))
      g_strlcpy (id, arg + sizeof prefix - 1, 64);
  g_free (args);
  return id[0] != 0 && id[strspn (id,
          "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-")] == 0;
}

/* LG's audio sink in the pipeline we are in, or NULL. Returns a ref. */
static GstElement *
gst_adecswitch_find_sink (GstAdecSwitch * self)
{
  GstObject *top = gst_object_ref (GST_OBJECT_CAST (self)), *parent;
  GstIterator *iterator;
  GValue value = G_VALUE_INIT;
  GstElement *found = NULL;

  while ((parent = gst_object_get_parent (top)) != NULL) {
    gst_object_unref (top);
    top = parent;
  }
  iterator = GST_IS_BIN (top)
      ? gst_bin_iterate_all_by_element_factory_name (GST_BIN (top), "audiosink") : NULL;
  while (iterator != NULL && found == NULL) {
    GstIteratorResult result = gst_iterator_next (iterator, &value);

    if (result == GST_ITERATOR_RESYNC) {
      gst_iterator_resync (iterator);
      continue;
    }
    if (result != GST_ITERATOR_OK)
      break;
    GObject *sink = g_value_get_object (&value);
    GObjectClass *klass = G_OBJECT_GET_CLASS (sink);
    if (g_object_class_find_property (klass, "index")
        && g_object_class_find_property (klass, "mixer"))
      found = gst_object_ref (GST_ELEMENT (sink));
    g_value_reset (&value);
  }
  g_value_unset (&value);
  if (iterator != NULL)
    gst_iterator_free (iterator);
  gst_object_unref (top);
  return found;
}

/* LG keys its reports by the audio sink's resource: ADEC<n> or AMIXER<n>. */
static gboolean
gst_adecswitch_resource (GstAdecSwitch * self, gchar resource[16])
{
  GstElement *sink = gst_adecswitch_find_sink (self);
  guint index = 0;
  gboolean mixer = FALSE;

  if (sink == NULL)
    return FALSE;
  g_object_get (sink, "index", &index, "mixer", &mixer, NULL);
  g_snprintf (resource, 16, "%s%u", mixer ? "AMIXER" : "ADEC", index);
  gst_object_unref (sink);
  return TRUE;
}

/* One line in the receiver log testers send (lgroute.c writes the rest). */
static void
gst_adecswitch_note (const gchar * text)
{
  FILE *log = fopen (LGROUTE_RUN "/lgroute.log", "a");
  GDateTime *now;
  gchar *when;

  if (log == NULL)
    return;
  now = g_date_time_new_now_local ();
  when = g_date_time_format (now, "%T.%f");
  fprintf (log, "%.12s %s\n", when, text);
  g_free (when);
  g_date_time_unref (now);
  fclose (log);
}

typedef struct
{
  GstAdecSwitch *self;
  gint serial;
  AudioLabel match;
  AudioLabel replacement;
} LabelCheck;

/* Its own thread: LG lists a pipeline up to a few seconds after it starts,
 * and its decoder's report can change the label after that. */
static gpointer
gst_adecswitch_label_thread (gpointer data)
{
  LabelCheck *check = data;
  GstAdecSwitch *self = check->self;
  gchar pipeline[64], resource[16];

  for (guint i = 0; i < LABEL_POLLS && gst_adecswitch_pipeline_id (pipeline); i++) {
    gchar *reply = NULL;
    gboolean wrong;

    g_usleep (LABEL_POLL_US);
    if (g_atomic_int_get (&self->label_serial) != check->serial)
      break;
    wrong = gst_adecswitch_luna
        ("luna://com.webos.service.audio/tv/getAudioInputProperty", "{}", &reply)
        && gst_adecswitch_label_matches (reply, pipeline,
            check->match);
    g_free (reply);
    if (wrong && gst_adecswitch_resource (self, resource)
        && g_atomic_int_get (&self->label_serial) == check->serial) {
      gchar *payload = g_strdup_printf ("{\"categoryType\":\"audioInputInfo\","
          "\"requestType\":\"setAudioInputInfo\",\"pipelineInfo\":{\"pipelineId\":\"%s\","
          "\"resource\":\"%s\",\"sourceType\":\"MEDIA\"},\"categoryInfo\":{\"codec\":\"%s\","
          "\"immersive\":\"%s\"}}", pipeline, resource,
          audio_codec_to_string (check->replacement.codec),
          atmos_state_to_string (check->replacement.atmos));
      gboolean ok = gst_adecswitch_luna
          ("luna://com.webos.service.audio/tv/setQualityAttribute", payload, NULL);
      gchar *text = g_strdup_printf ("audio label: LG reported codec=%s, immersive=%s, "
          "requested codec=%s, immersive=%s on %s: %s",
          audio_codec_to_string (check->match.codec),
          atmos_state_to_string (check->match.atmos),
          audio_codec_to_string (check->replacement.codec),
          atmos_state_to_string (check->replacement.atmos),
          resource, ok ? "accepted" : "refused");

      GST_INFO_OBJECT (self, "%s", text);
      gst_adecswitch_note (text);
      g_free (text);
      g_free (payload);
    }
  }
  gst_object_unref (self);
  g_free (check);
  return NULL;
}

static void
gst_adecswitch_check_label (GstAdecSwitch * self, gint serial,
    AudioLabel match, AudioLabel replacement)
{
  g_return_if_fail (audio_label_is_valid (match));
  g_return_if_fail (audio_label_is_valid (replacement));

  LabelCheck *check = g_new (LabelCheck, 1);

  check->self = gst_object_ref (self);
  check->serial = serial;
  check->match = match;
  check->replacement = replacement;
  g_thread_unref (g_thread_new ("adecswitch-label", gst_adecswitch_label_thread, check));
}

/* ---------------------------------------------------------------------------
 * Decoded DTS/TrueHD to an eARC receiver as multichannel PCM (opt-in marker).
 *
 * LG sends non-Dolby PCM to a receiver as a 2-channel 16-bit copy, so decoded
 * 5.1 arrives as stereo. Two things change that: LG's own sink property
 * pcm-multi-ch, which skips the copy (measured on a C5), and LG's audio label
 * for the pipeline reading codec "pcm" with the channel count instead of the
 * source codec. The property alone left a G5 tester's soundbar at stereo
 * (GitHub #16); with both it showed multichannel PCM, as did a Sonos Beam on a
 * C2 running File48/webos-lghd, which makes the same two changes.
 *
 * LG rewrites its label at track starts, seeks and resumes, and then mixes
 * eARC again, so the label is written whenever eARC reads mixed.
 * ------------------------------------------------------------------------- */
#ifndef MULTICH_MARKER
#define MULTICH_MARKER "/var/lib/webosbrew/dts25/multich"
#endif
#define MULTICH_SINK_WAIT_US (2 * G_TIME_SPAN_SECOND)
#define MULTICH_TRIES 10
#ifndef MULTICH_SETTLE_US
#define MULTICH_SETTLE_US (700 * G_TIME_SPAN_MILLISECOND)
#endif

/* The channels to ask LG for: 6, 8, or 0 for anything else, such as the HD
 * carrier (it has an "es" field) and the stereo DTS core. An 8-channel stream
 * is only taken in the layout gst_adecswitch_fold_sides knows. */
static guint
gst_adecswitch_multich_wanted (GstCaps * caps, guint * fold)
{
  const GstStructure *s = gst_caps_get_structure (caps, 0);
  const gchar *format = gst_structure_get_string (s, "format");
  guint64 mask = 0;
  gint channels = 0;

  *fold = 0;
  if (!gst_structure_has_name (s, "audio/x-raw") || gst_structure_has_field (s, "es")
      || !gst_structure_get_int (s, "channels", &channels))
    return 0;
  if (channels == 6)
    return 6;
  if (channels != 8 || !gst_structure_get (s, "channel-mask", GST_TYPE_BITMASK, &mask, NULL)
      || mask != 0xc3f)
    return 0;
  *fold = !g_strcmp0 (format, "S32LE") ? 4 : !g_strcmp0 (format, "S16LE") ? 2 : 0;
  return *fold != 0 ? 8 : 0;
}

/* LG plays 8 channels as 3/2.1: a tester's side surrounds were silent in every
 * 7.1 file. FL FR FC LFE RL RR SL SR: the sides go into the rears, both at -3 dB. */
static void
gst_adecswitch_fold_sides (guint8 * data, gsize size, guint width)
{
  for (gsize frame = 0; frame + 8 * width <= size; frame += 8 * width) {
    for (guint c = 4; c < 6; c++) {
      if (width == 4) {
        gint32 *x = (gint32 *) (data + frame);
        gint64 sum = (((gint64) x[c] + x[c + 2]) * 46341) >> 16;

        x[c] = CLAMP (sum, G_MININT32, G_MAXINT32);
        x[c + 2] = 0;
      } else {
        gint16 *x = (gint16 *) (data + frame);
        gint sum = (gint) ((((gint64) x[c] + x[c + 2]) * 46341) >> 16);

        x[c] = CLAMP (sum, G_MININT16, G_MAXINT16);
        x[c + 2] = 0;
      }
    }
  }
}

static gboolean
gst_adecswitch_set_label (const gchar * pipeline, const gchar * resource,
    const gchar * codec, guint channels)
{
  gchar *channel = channels ? g_strdup_printf (",\"channel\":\"%u\"", channels) : g_strdup ("");
  gchar *payload = g_strdup_printf ("{\"categoryType\":\"audioInputInfo\","
      "\"requestType\":\"setAudioInputInfo\",\"pipelineInfo\":{\"pipelineId\":\"%s\","
      "\"resource\":\"%s\",\"sourceType\":\"MEDIA\"},\"categoryInfo\":{\"codec\":\"%s\"%s,"
      "\"immersive\":\"none\"}}", pipeline, resource, codec, channel);
  gboolean ok = gst_adecswitch_luna
      ("luna://com.webos.service.audio/tv/setQualityAttribute", payload, NULL);

  g_free (payload);
  g_free (channel);
  return ok;
}

typedef struct
{
  GstAdecSwitch *self;
  gint serial;
  guint channels;
} MultichLabel;

static gpointer
gst_adecswitch_multich_thread (gpointer data)
{
  MultichLabel *label = data;
  GstAdecSwitch *self = label->self;
  gchar pipeline[64], resource[16], codec[32], saved[32] = "", *reply, *text;
  gboolean known = gst_adecswitch_pipeline_id (pipeline), sent_ok = FALSE, reported = FALSE;
  guint tries = 0;

  while (known && g_atomic_int_get (&self->multich_serial) == label->serial) {
    gint unmixed;

    g_usleep (LABEL_POLL_US);
    unmixed = lgroute_control_unmixed ();
    if (unmixed > 0 && tries > 0 && !reported) {
      gst_adecswitch_note ("pcm: LG sends multichannel PCM to the receiver");
      reported = TRUE;
    }
    if (unmixed > 0)
      tries = MIN (tries, 1);
    if (unmixed != 0 || tries >= MULTICH_TRIES)
      continue;
    reply = NULL;
    if (gst_adecswitch_luna
        ("luna://com.webos.service.audio/tv/getAudioInputProperty", "{}", &reply)
        && gst_adecswitch_label_codec (reply, pipeline, codec)
        && gst_adecswitch_resource (self, resource)
        && g_atomic_int_get (&self->multich_serial) == label->serial) {
      if (strcmp (codec, "pcm"))
        g_strlcpy (saved, codec, sizeof saved);
      sent_ok = gst_adecswitch_set_label (pipeline, resource, "pcm", label->channels);
      if (tries++ == 0 && !reported) {
        text = g_strdup_printf ("pcm: described %s (was %s) to LG as %u-channel PCM: %s",
            resource, codec, label->channels, sent_ok ? "accepted" : "refused");
        gst_adecswitch_note (text);
        g_free (text);
      }
      if (tries == MULTICH_TRIES)
        gst_adecswitch_note ("pcm: LG keeps mixing eARC, the receiver gets stereo");
      g_usleep (MULTICH_SETTLE_US);
    }
    g_free (reply);
  }

  /* The next track's label is LG's to write; only our own is taken back. */
  reply = NULL;
  if (saved[0] && gst_adecswitch_luna
      ("luna://com.webos.service.audio/tv/getAudioInputProperty", "{}", &reply)
      && gst_adecswitch_label_codec (reply, pipeline, codec) && !strcmp (codec, "pcm"))
    gst_adecswitch_set_label (pipeline, resource, saved, 0);
  g_free (reply);
  gst_object_unref (self);
  g_free (label);
  return NULL;
}

/* Takes @sink's reference; NULL turns multichannel PCM off. */
static void
gst_adecswitch_multich_set (GstAdecSwitch * self, GstElement * sink, guint channels, guint fold)
{
  GstElement *old;
  gint serial;

  g_mutex_lock (&self->lock);
  old = self->multich_sink;
  self->multich_sink = sink;
  self->multich_channels = channels;
  serial = g_atomic_int_add (&self->multich_serial, 1) + 1;
  g_mutex_unlock (&self->lock);
  g_atomic_int_set (&self->multich_fold, fold);

  if (old != NULL && old != sink)
    g_object_set (old, "pcm-multi-ch", FALSE, NULL);
  if (sink != NULL) {
    MultichLabel *label = g_new (MultichLabel, 1);

    g_object_set (sink, "pcm-multi-ch", TRUE, NULL);
    gst_adecswitch_note (channels == 8 ? "pcm: 8 channels to the receiver, sides mixed into the rears"
        : "pcm: 6 channels to the receiver");
    label->self = gst_object_ref (self);
    label->serial = serial;
    label->channels = channels;
    g_thread_unref (g_thread_new ("adecswitch-pcm", gst_adecswitch_multich_thread, label));
  }
  gst_clear_object (&old);
}

static gboolean
gst_adecswitch_multich_receiver (void)
{
  gchar mode[64];

  return g_file_test (MULTICH_MARKER, G_FILE_TEST_EXISTS)
      && lgroute_sound_output (mode) && strcmp (mode, "pcm");
}

/* CAPS on our way to LG's sink, which builds its renderer from them, and the
 * buffers of a 7.1 stream. */
static GstPadProbeReturn
gst_adecswitch_multich_probe (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (user_data);
  GstElement *sink = NULL;
  GstCaps *caps;
  guint channels, fold, now;

  if (GST_PAD_PROBE_INFO_TYPE (info) & GST_PAD_PROBE_TYPE_BUFFER) {
    guint width = g_atomic_int_get (&self->multich_fold);
    GstMapInfo map;

    if (width != 0) {
      GstBuffer *buffer = gst_buffer_make_writable (GST_PAD_PROBE_INFO_BUFFER (info));

      GST_PAD_PROBE_INFO_DATA (info) = buffer;
      if (gst_buffer_map (buffer, &map, GST_MAP_READWRITE)) {
        gst_adecswitch_fold_sides (map.data, map.size, width);
        gst_buffer_unmap (buffer, &map);
      }
    }
    return GST_PAD_PROBE_OK;
  }
  if (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;

  gst_event_parse_caps (GST_PAD_PROBE_INFO_EVENT (info), &caps);
  channels = gst_adecswitch_multich_wanted (caps, &fold);
  if (self->decoder == NULL || gst_adecswitch_is_decproxy (self->decoder)
      || !gst_adecswitch_multich_receiver ())
    channels = fold = 0;
  g_mutex_lock (&self->lock);
  now = self->multich_channels;
  g_mutex_unlock (&self->lock);
  if (channels == now) {
    g_atomic_int_set (&self->multich_fold, fold);
    return GST_PAD_PROBE_OK;
  }

  if (channels != 0) {
    /* On a G5, LG's sink came 100-300 ms after a first frame (see lgroute_arm). */
    gint64 deadline = g_get_monotonic_time () + MULTICH_SINK_WAIT_US;

    while ((sink = gst_adecswitch_find_sink (self)) == NULL
        && g_get_monotonic_time () < deadline && !GST_PAD_IS_FLUSHING (pad))
      g_usleep (50 * G_TIME_SPAN_MILLISECOND);
    if (sink != NULL && !g_object_class_find_property (G_OBJECT_GET_CLASS (sink), "pcm-multi-ch"))
      gst_clear_object (&sink);
    if (sink == NULL)
      channels = fold = 0;
  }
  GST_INFO_OBJECT (self, "multichannel PCM: %u channels from %s", channels,
      self->decoder_factory ? self->decoder_factory : "(none)");
  gst_adecswitch_multich_set (self, sink, channels, fold);
  return GST_PAD_PROBE_OK;
}

/* CAPS and ACCEPT_CAPS are answered from the static template, NEVER from the
 * current inner decoder. That is the whole mechanism: decodebin3 keeps this
 * bin across a track switch because this query says TRUE for the new family
 * (gstdecodebin3.c:5194-5205). Everything else goes to gst_pad_query_default,
 * which is what a ghost pad uses anyway (gstpad.c gst_pad_init) — ghost pads
 * proxy caps queries through their internal links, and that is exactly the
 * forwarding we must not do here. */
static gboolean
gst_adecswitch_sink_query (GstPad * pad, GstObject * parent, GstQuery * query)
{
  GstAdecSwitch *self = GST_ADECSWITCH (parent);
  GstCaps *tmpl;

  switch (GST_QUERY_TYPE (query)) {
    case GST_QUERY_CAPS:
    {
      GstCaps *filter, *res;

      gst_query_parse_caps (query, &filter);
      tmpl = gst_pad_get_pad_template_caps (pad);
      if (filter != NULL) {
        res = gst_caps_intersect_full (filter, tmpl, GST_CAPS_INTERSECT_FIRST);
        gst_caps_unref (tmpl);
      } else {
        res = tmpl;
      }
      gst_query_set_caps_result (query, res);
      gst_caps_unref (res);
      return TRUE;
    }
    case GST_QUERY_ACCEPT_CAPS:
    {
      GstCaps *caps;
      gboolean ok;

      gst_query_parse_accept_caps (query, &caps);
      tmpl = gst_pad_get_pad_template_caps (pad);
      /* Subset, matching how decodebin3 filters decoder factories in the
       * first place (gst_element_factory_list_filter(..., subsetonly=TRUE),
       * gstdecodebin3.c:5033). */
      ok = gst_caps_is_subset (caps, tmpl);
      gst_caps_unref (tmpl);
      GST_LOG_OBJECT (self, "accept-caps %" GST_PTR_FORMAT " -> %d", caps, ok);
      gst_query_set_accept_caps_result (query, ok);
      return TRUE;
    }
    default:
      return gst_pad_query_default (pad, parent, query);
  }
}

/* Runs on a GStreamer thread-pool thread, never on the streaming thread: a
 * decproxy going to NULL tears down the DSP decoder, which is exactly the
 * operation whose timing we are trying to control. */
static void
gst_adecswitch_teardown_decoder (GstElement * element, gpointer user_data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (element);
  GstElement *decoder = GST_ELEMENT_CAST (user_data);
  gboolean was_hw = gst_adecswitch_is_decproxy (decoder);

  GST_INFO_OBJECT (self, "tearing down %" GST_PTR_FORMAT " (hardware: %d)",
      decoder, was_hw);
  gst_element_set_state (decoder, GST_STATE_NULL);
  gst_bin_remove (GST_BIN_CAST (self), decoder);

  g_mutex_lock (&self->lock);
  if (was_hw) {
    self->hw_teardown_done_at = g_get_monotonic_time ();
    self->hw_teardown_pending--;
  } else {
    self->sw_teardown_pending--;
  }
  g_cond_broadcast (&self->cond);
  g_mutex_unlock (&self->lock);
  if (was_hw)
    gst_adecswitch_rank_release (self);

  GST_DEBUG_OBJECT (self, "teardown of %s done", GST_OBJECT_NAME (decoder));
}

/* Realtek TVs: LG's Dolby decoder plays on the audio DSP ("tunnel mode"), and
 * while it does, LG's sink overwrites every PCM buffer with zeros
 * (libgstrtkalsa.so 7618-762e, UT81 33.22.86). The sink leaves that mode only
 * once the decoder is gone and its ring buffer has run dry, which a track
 * switch never lets happen, so DTS and TrueHD after an AC-3 start were silent.
 * A parked decproxy keeps the TV in that mode. So take it down here, as LG's
 * decodebin3 does, and clear the mode in the audio info LG's elements share.
 *
 * FALSE, with nothing done, on LG's own chips: they have no such library. */
#define RTK_AUDIO_LIBRARY "libgstrtkaudio-1.0.so.0"
#define RTK_AUDIO_INFO "gst.rtk.audio.info"

static gboolean
gst_adecswitch_rtk_leave_tunnel (GstAdecSwitch * self, GstElement * decoder)
{
  void (*set_tunnel_mode) (gpointer info, gint mode);
  void *library = dlopen (RTK_AUDIO_LIBRARY, RTLD_NOW | RTLD_NOLOAD);
  const GValue *info = NULL;
  GstContext *context = NULL;
  GstQuery *query;

  if (library == NULL)
    return FALSE;
  set_tunnel_mode = dlsym (library, "gst_rtk_audio_info_set_audio_tunnel_mode");

  g_mutex_lock (&self->lock);
  self->hw_teardown_pending++;
  g_mutex_unlock (&self->lock);
  gst_object_ref (decoder);
  gst_adecswitch_teardown_decoder (GST_ELEMENT_CAST (self), decoder);
  gst_object_unref (decoder);

  query = gst_query_new_context (RTK_AUDIO_INFO);
  if (gst_pad_peer_query (self->srcpad, query))
    gst_query_parse_context (query, &context);
  if (context != NULL)
    info = gst_structure_get_value (gst_context_get_structure (context), RTK_AUDIO_INFO);
  if (info != NULL && set_tunnel_mode != NULL) {
    GST_INFO_OBJECT (self, "Realtek: leaving tunnel mode for our PCM");
    set_tunnel_mode (g_value_get_object (info), 0);
  } else {
    GST_WARNING_OBJECT (self, "Realtek: no shared audio info, the sink stays muted until a seek");
  }
  gst_query_unref (query);
  dlclose (library);
  return TRUE;
}

/* Block until no decproxy teardown is in flight and @grace_us has elapsed
 * since the last one reached NULL, capped at @cap_us in total. */
static void
gst_adecswitch_wait_hw_teardown (GstAdecSwitch * self, gint64 grace_us,
    gint64 cap_us)
{
  gint64 started = g_get_monotonic_time ();
  gint64 cap = started + cap_us;

  g_mutex_lock (&self->lock);
  while (TRUE) {
    gint64 now = g_get_monotonic_time ();
    gint64 until;

    if (self->hw_teardown_pending > 0) {
      until = cap;
    } else if (self->hw_teardown_done_at != 0
        && now < self->hw_teardown_done_at + grace_us) {
      until = MIN (self->hw_teardown_done_at + grace_us, cap);
    } else {
      break;
    }

    if (now >= cap) {
      GST_WARNING_OBJECT (self, "SEEK held for the %" G_GINT64_FORMAT " ms cap "
          "(teardowns pending: %u), proceeding anyway",
          cap_us / G_TIME_SPAN_MILLISECOND, self->hw_teardown_pending);
      break;
    }
    g_cond_wait_until (&self->cond, &self->lock, until);
  }
  g_mutex_unlock (&self->lock);

  GST_DEBUG_OBJECT (self, "held for %" G_GINT64_FORMAT " us",
      g_get_monotonic_time () - started);
}

/* Block until our own old decoders are at NULL, 2 s at most. */
static void
gst_adecswitch_wait_sw_teardown (GstAdecSwitch * self)
{
  gint64 cap = g_get_monotonic_time () + 2 * G_TIME_SPAN_SECOND;

  g_mutex_lock (&self->lock);
  while (self->sw_teardown_pending > 0) {
    if (!g_cond_wait_until (&self->cond, &self->lock, cap)) {
      GST_WARNING_OBJECT (self, "%u old decoders still not at NULL, closing anyway",
          self->sw_teardown_pending);
      break;
    }
  }
  g_mutex_unlock (&self->lock);
}

/* Upstream events on the src ghost pad. A SEEK is what produces the FLUSH-START
 * that killed the DSP, so it waits until the decproxy teardown it would race
 * has completed plus the grace period. `acquired-resource` is additionally
 * cached here, because uMS sends it once per pipeline and a decproxy plugged
 * after it passed would otherwise never get one. Everything else — including
 * the CUSTOM_UPSTREAM `set-dts-seamless` and `set-dual-mono` events that
 * decproxy handles in gst_decproxy_src_event() (gstdecproxy2.c:1317-1412) — is
 * forwarded unchanged. Nothing is consumed: the probe always returns OK. */
static GstPadProbeReturn
gst_adecswitch_src_event_probe (GstPad * pad, GstPadProbeInfo * info,
    gpointer user_data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (user_data);
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);

  /* uMS grants the audio decoder resource exactly once per pipeline, long
   * before any track switch. decproxy needs it to leave the puppet state and
   * build the real DSP decoder (gstdecproxy2.c:1360-1400), so keep the last
   * one and replay it into every decproxy we plug after this point. */
  if (GST_EVENT_TYPE (event) == GST_EVENT_CUSTOM_UPSTREAM
      && gst_event_has_name (event, "acquired-resource")) {
    g_mutex_lock (&self->lock);
    gst_event_replace (&self->resource_event, event);
    g_mutex_unlock (&self->lock);
    GST_INFO_OBJECT (self, "cached acquired-resource for later decproxies");
  }

  if (GST_EVENT_TYPE (event) == GST_EVENT_SEEK)
    gst_adecswitch_wait_hw_teardown (self,
        (gint64) self->grace_ms * G_TIME_SPAN_MILLISECOND,
        ADECSWITCH_MAX_SEEK_HOLD_US);

  return GST_PAD_PROBE_OK;
}

/* We are named decproxy-*, so LG's decodebin3 treats this output as not ready
 * until we post "configured-decoder" ourselves (gstdecodebin3.c:3780-3803):
 * before that it holds back its resource request (:1458-1471) and skips track
 * switches (:5164-5176). decproxy posts it once its puppet is set up; a child's
 * message does not count, because decodebin3 compares the message's source
 * with its own decoder. Once is enough: decodebin3 resets that state only when
 * it creates a decoder (:5313-5317). */
static void
gst_adecswitch_post_configured (GstAdecSwitch * self)
{
  if (!g_atomic_int_compare_and_exchange (&self->configured, FALSE, TRUE))
    return;
  GST_INFO_OBJECT (self, "posting configured-decoder");
  gst_element_post_message (GST_ELEMENT_CAST (self),
      gst_message_new_application (GST_OBJECT_CAST (self),
          gst_structure_new_empty ("configured-decoder")));
}

static GstPadProbeReturn
gst_adecswitch_plug (GstAdecSwitch * self, const gchar *factory_name, GstCaps *caps)
{
  GstElement *old_decoder, *decoder;
  gboolean is_hw, reused = FALSE;
  GstPad *target;

  old_decoder = self->decoder;
  is_hw = !g_strcmp0 (factory_name, DECPROXY_FACTORY);
  GST_INFO_OBJECT (self, "switching inner decoder %s -> %s for %" GST_PTR_FORMAT,
      self->decoder_factory ? self->decoder_factory : "(none)", factory_name,
      caps);

  if (is_hw && self->parked_hw != NULL) {
    /* Reuse the decproxy we parked on the way out: its DSP decoder is already
     * built and still holds the grant, so nothing has to be created or
     * replayed and no NULL transition ever happened. */
    decoder = self->parked_hw;
    self->parked_hw = NULL;
    reused = TRUE;
    gst_element_set_locked_state (decoder, FALSE);
    GST_INFO_OBJECT (self, "reusing parked %s", GST_OBJECT_NAME (decoder));
    goto have_decoder;
  }

  /* Held across the creation only: decproxy builds its own inner-decoder list
   * from the registry and would otherwise pick us (gstdecproxy2.c:1413-1481).
   * Released when the decproxy is finally destroyed, parked or not. */
  if (is_hw)
    gst_adecswitch_rank_hold (self);

  decoder = gst_element_factory_make (factory_name, NULL);
  if (decoder == NULL) {
    if (is_hw)
      gst_adecswitch_rank_release (self);
    GST_ELEMENT_ERROR (self, STREAM, CODEC_NOT_FOUND, (NULL),
        ("no '%s' element to decode %" GST_PTR_FORMAT, factory_name, caps));
    return GST_PAD_PROBE_DROP;
  }

  if (is_hw
      && g_object_class_find_property (G_OBJECT_GET_CLASS (decoder),
          "propagate-sticky-event")) {
    /* decodebin3 sets this on every decproxy it creates itself
     * (gstdecodebin3.c:5300-5305); keep the decproxy configured exactly as it
     * is on the TV today, since it is now our child rather than its. */
    g_object_set (decoder, "propagate-sticky-event", FALSE, NULL);
  }

  /* uMS re-grants decoder resources on this message, which is how it reacts to
   * decodebin3's own decoder removals (gstdecodebin3.c:5249-5255). */
  if (old_decoder != NULL && self->post_changing_decoder)
    gst_element_post_message (GST_ELEMENT_CAST (self),
        gst_message_new_element (GST_OBJECT_CAST (self),
            gst_structure_new ("changing-decoder", "caps", GST_TYPE_CAPS, caps,
                NULL)));

  if (old_decoder != NULL)
    gst_element_set_locked_state (old_decoder, TRUE);

  gst_bin_add (GST_BIN_CAST (self), decoder);

have_decoder:
  /* Retargeting unlinks the old decoder and links the new one. gst_pad_link()
   * calls schedule_events() (gstreamer/gst/gstpad.c:2574), which marks the
   * ghost pad's sticky events unreceived; the CAPS event we are letting
   * through then re-pushes stream-start ahead of itself
   * (gstpad.c:5573-5581) and the first buffer flushes the rest
   * (check_sticky, gstpad.c:4138). So the new decoder gets stream-start,
   * caps, segment and tags in the right order without us replaying them. */
  target = gst_element_get_static_pad (decoder, "sink");
  gst_ghost_pad_set_target (GST_GHOST_PAD (self->sinkpad), target);
  gst_object_unref (target);

  target = gst_element_get_static_pad (decoder, "src");
  gst_ghost_pad_set_target (GST_GHOST_PAD (self->srcpad), target);
  gst_object_unref (target);

  self->decoder = decoder;
  self->decoder_factory = factory_name;

  /* The fallback may be requested from the old decoder's streaming call;
   * never take that decoder to NULL synchronously on its own thread. */

  if (!gst_element_sync_state_with_parent (decoder))
    GST_WARNING_OBJECT (self, "could not sync %s state with parent",
        factory_name);

  /* Our software decoders have no puppet stage: ready once linked. */
  if (!is_hw)
    gst_adecswitch_post_configured (self);

  /* Replay the cached grant, otherwise this decproxy keeps its fakeadec puppet,
   * produces no buffers and stalls the whole pipeline. Observed on the C5:
   * switching TrueHD -> Dolby a second time froze video and killed audio. */
  if (is_hw && !reused) {
    GstEvent *resource;

    g_mutex_lock (&self->lock);
    resource = self->resource_event ? gst_event_ref (self->resource_event) : NULL;
    g_mutex_unlock (&self->lock);

    if (resource != NULL) {
      GST_INFO_OBJECT (self, "replaying acquired-resource into %s",
          GST_OBJECT_NAME (decoder));
      if (!gst_element_send_event (decoder, resource))
        GST_WARNING_OBJECT (self, "%s did not handle acquired-resource",
            GST_OBJECT_NAME (decoder));
    } else {
      /* Normal at start-up when the first track is Dolby: the grant has not
       * travelled yet and reaches this decproxy by itself moments later. */
      GST_INFO_OBJECT (self, "no acquired-resource cached yet; %s will get the"
          " grant directly when uMS sends it", GST_OBJECT_NAME (decoder));
    }
  }

  if (old_decoder != NULL) {
    if (!gst_adecswitch_is_decproxy (old_decoder)) {
      g_mutex_lock (&self->lock);
      self->sw_teardown_pending++;
      g_mutex_unlock (&self->lock);
      gst_element_call_async (GST_ELEMENT_CAST (self),
          gst_adecswitch_teardown_decoder, gst_object_ref (old_decoder),
          (GDestroyNotify) gst_object_unref);
    } else if (!gst_adecswitch_rtk_leave_tunnel (self, old_decoder)) {
      /* Park it: unlinked and locked, but still PLAYING and still owning its
       * DSP decoder, so the flush that would have raced its destruction just
       * finds a live decoder. Destroyed when the bin leaves PAUSED. */
      self->parked_hw = old_decoder;
      GST_INFO_OBJECT (self, "parking %s instead of tearing it down",
          GST_OBJECT_NAME (old_decoder));
    }
  }

  return GST_PAD_PROBE_OK;
}

static GstPadProbeReturn
gst_adecswitch_sink_event_probe (GstPad *pad, GstPadProbeInfo *info, gpointer data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (data);
  GstCaps *caps = NULL;
  const gchar *factory;
  (void) pad;
  if (GST_PAD_PROBE_INFO_TYPE (info) & GST_PAD_PROBE_TYPE_BUFFER) {
    if (self->truehd_fallback && self->caps) {
      self->truehd_fallback = FALSE;
      return gst_adecswitch_plug (self, "avdec_truehd", self->caps);
    }
    return GST_PAD_PROBE_OK;
  }
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START)
    g_atomic_int_inc (&self->label_serial);
  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  gst_event_parse_caps (event, &caps);
  factory = gst_adecswitch_factory_for_caps (caps);
  gint serial = g_atomic_int_add (&self->label_serial, 1) + 1;

  if (!g_strcmp0 (factory, DECPROXY_FACTORY))
    gst_adecswitch_check_label (self, serial,
        (AudioLabel) { AUDIO_CODEC_AC3, ATMOS_PRESENT },
        (AudioLabel) { AUDIO_CODEC_EAC3, ATMOS_PRESENT });
  if (self->caps && gst_caps_is_equal (self->caps, caps)
      && !g_strcmp0 (factory, "truehdmat")
      && !g_strcmp0 (self->decoder_factory, "avdec_truehd"))
    factory = "avdec_truehd";
  self->truehd_fallback = FALSE;
  gst_caps_replace (&self->caps, caps);
  if (!factory || (self->decoder && !g_strcmp0 (self->decoder_factory, factory)))
    return GST_PAD_PROBE_OK;
  return gst_adecswitch_plug (self, factory, caps);
}

static void
gst_adecswitch_handle_message (GstBin *bin, GstMessage *message)
{
  GstAdecSwitch *self = GST_ADECSWITCH (bin);
  if (GST_MESSAGE_TYPE (message) == GST_MESSAGE_ELEMENT
      && gst_message_has_name (message, "truehdmat-fallback")
      && self->decoder && GST_MESSAGE_SRC (message) == GST_OBJECT (self->decoder)
      && self->caps) {
    /* Switch before dispatching the next input, after handle_frame returned. */
    self->truehd_fallback = TRUE;
    /* Cancel any outstanding label correction on fallback. */
    g_atomic_int_inc (&self->label_serial);
    gst_message_unref (message);
    return;
  }
  gboolean configured = GST_MESSAGE_TYPE (message) == GST_MESSAGE_APPLICATION
      && gst_message_has_name (message, "configured-decoder")
      && self->decoder && GST_MESSAGE_SRC (message) == GST_OBJECT (self->decoder);
  GST_BIN_CLASS (gst_adecswitch_parent_class)->handle_message (bin, message);
  if (configured)
    gst_adecswitch_post_configured (self);
}

static GstStateChangeReturn
gst_adecswitch_change_state (GstElement * element, GstStateChange transition)
{
  GstAdecSwitch *self = GST_ADECSWITCH (element);
  GstStateChangeReturn ret;

  /* Leaving PAUSED is the one moment a decproxy can safely be taken to NULL:
   * playback is over, so nothing is going to flush. */
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY) {
    g_atomic_int_inc (&self->label_serial);
    gst_adecswitch_multich_set (self, NULL, 0, 0);
    gst_adecswitch_wait_hw_teardown (self, 0, 2 * G_TIME_SPAN_SECOND);

    if (self->parked_hw != NULL) {
      GstElement *parked = self->parked_hw;

      self->parked_hw = NULL;
      GST_INFO_OBJECT (self, "destroying parked %s", GST_OBJECT_NAME (parked));
      gst_element_set_state (parked, GST_STATE_NULL);
      gst_bin_remove (GST_BIN_CAST (self), parked);
      gst_adecswitch_rank_release (self);
    }
  }

  ret = GST_ELEMENT_CLASS (gst_adecswitch_parent_class)->change_state (element,
      transition);

  /* A software decoder we switched away from goes to NULL on another thread and
   * posts that to the bins above us, and a bus holds no ref on its bin while it
   * calls it (bin_bus_handler, gstbin.c). So the player must not be freed before
   * that is done. After the chain-up: with the pads down, no track switch can start
   * another one. */
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY)
    gst_adecswitch_wait_sw_teardown (self);
  return ret;
}

static void
gst_adecswitch_set_property (GObject * object, guint prop_id,
    const GValue * value, GParamSpec * pspec)
{
  GstAdecSwitch *self = GST_ADECSWITCH (object);

  switch (prop_id) {
    case PROP_HW_TEARDOWN_GRACE_MS:
      self->grace_ms = g_value_get_uint (value);
      break;
    case PROP_POST_CHANGING_DECODER:
      self->post_changing_decoder = g_value_get_boolean (value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
  }
}

static void
gst_adecswitch_get_property (GObject * object, guint prop_id, GValue * value,
    GParamSpec * pspec)
{
  GstAdecSwitch *self = GST_ADECSWITCH (object);

  switch (prop_id) {
    case PROP_HW_TEARDOWN_GRACE_MS:
      g_value_set_uint (value, self->grace_ms);
      break;
    case PROP_POST_CHANGING_DECODER:
      g_value_set_boolean (value, self->post_changing_decoder);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID (object, prop_id, pspec);
      break;
  }
}

static void
gst_adecswitch_finalize (GObject * object)
{
  GstAdecSwitch *self = GST_ADECSWITCH (object);

  g_mutex_clear (&self->lock);
  g_cond_clear (&self->cond);

  G_OBJECT_CLASS (gst_adecswitch_parent_class)->finalize (object);
}

static void
gst_adecswitch_dispose (GObject * object)
{
  GstAdecSwitch *self = GST_ADECSWITCH (object);

  /* The current inner decoder is never torn down by
   * gst_adecswitch_teardown_decoder() — that only runs on a family switch —
   * so a decproxy still installed when the bin goes away would leave our
   * factory demoted to GST_RANK_NONE for the rest of the process, and
   * decodebin3 builds its factory list with minrank GST_RANK_MARGINAL
   * (gstdecodebin3.c:2879-2881), so we would never be plugged again. */
  if ((self->decoder != NULL && gst_adecswitch_is_decproxy (self->decoder))
      || self->parked_hw != NULL)
    gst_adecswitch_rank_release (self);
  self->parked_hw = NULL;
  self->decoder = NULL;
  self->decoder_factory = NULL;
  gst_caps_replace (&self->caps, NULL);
  gst_event_replace (&self->resource_event, NULL);
  gst_adecswitch_multich_set (self, NULL, 0, 0);

  G_OBJECT_CLASS (gst_adecswitch_parent_class)->dispose (object);
}

/* LG's decodebin3 hands the audio resource grant it keeps (uMS sends it once,
 * at start) to a decoder it creates later only when that decoder's name
 * starts with "decproxy" (gstdecodebin3.c:5413-5420). As "adecswitch0" we got
 * none when an AC-3 track was picked while an AAC one played: our decproxy
 * stayed a puppet, and the video went on with no sound. So take the default
 * name decproxy-adecswitch<N>, and leave a name the caller chose alone. */
static void
gst_adecswitch_constructed (GObject * object)
{
  static gint serial;
  gchar *name;

  G_OBJECT_CLASS (gst_adecswitch_parent_class)->constructed (object);
  name = gst_object_get_name (GST_OBJECT_CAST (object));
  if (name && g_str_has_prefix (name, "adecswitch")
      && strspn (name + 10, "0123456789") == strlen (name + 10)) {
    gchar *ours = g_strdup_printf ("decproxy-adecswitch%d",
        g_atomic_int_add (&serial, 1));
    gst_object_set_name (GST_OBJECT_CAST (object), ours);
    g_free (ours);
  }
  g_free (name);
}

static void
gst_adecswitch_class_init (GstAdecSwitchClass * klass)
{
  GObjectClass *gobject_class = G_OBJECT_CLASS (klass);
  GstElementClass *element_class = GST_ELEMENT_CLASS (klass);

  gobject_class->set_property = gst_adecswitch_set_property;
  gobject_class->get_property = gst_adecswitch_get_property;
  gobject_class->constructed = gst_adecswitch_constructed;
  gobject_class->dispose = gst_adecswitch_dispose;
  gobject_class->finalize = gst_adecswitch_finalize;

  element_class->change_state = GST_DEBUG_FUNCPTR (gst_adecswitch_change_state);
  GST_BIN_CLASS (klass)->handle_message = gst_adecswitch_handle_message;

  g_object_class_install_property (gobject_class, PROP_HW_TEARDOWN_GRACE_MS,
      g_param_spec_uint ("hw-teardown-grace-ms", "HW teardown grace (ms)",
          "How far a decproxy teardown is kept from any flush, and how long after "
          "one an upstream SEEK is held back, so a flush cannot reach a "
          "half-torn-down audio DSP. Each hold is capped at 500 ms.",
          0, 500, DEFAULT_HW_TEARDOWN_GRACE_MS,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  g_object_class_install_property (gobject_class, PROP_POST_CHANGING_DECODER,
      g_param_spec_boolean ("post-changing-decoder", "Post changing-decoder",
          "Post a 'changing-decoder' element message when the inner decoder "
          "family changes, as decodebin3 does when it removes a decoder",
          DEFAULT_POST_CHANGING_DECODER,
          G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS));

  gst_element_class_add_static_pad_template (element_class, &sink_template);
  gst_element_class_add_static_pad_template (element_class, &src_template);

  gst_element_class_set_static_metadata (element_class,
      "Audio decoder switch", "Codec/Decoder/Audio",
      "Hosts decproxy for Dolby and avdec_truehd/avdec_mlp/dtsdec otherwise, "
      "so decodebin3 never removes a decoder across an audio-track switch",
      "dts_restore_plus");
}

static void
gst_adecswitch_init (GstAdecSwitch * self)
{
  GstPadTemplate *tmpl;

  g_mutex_init (&self->lock);
  g_cond_init (&self->cond);
  self->grace_ms = DEFAULT_HW_TEARDOWN_GRACE_MS;
  self->post_changing_decoder = DEFAULT_POST_CHANGING_DECODER;

  /* Both ghost pads start without a target: the inner decoder cannot be chosen
   * before the first CAPS event names a family. decodebin3 only queries
   * accept-caps and links these pads before then, and the query function below
   * answers from the template, so no target is needed yet. */
  tmpl = gst_static_pad_template_get (&sink_template);
  self->sinkpad = gst_ghost_pad_new_no_target_from_template ("sink", tmpl);
  gst_object_unref (tmpl);
  gst_pad_set_query_function (self->sinkpad, gst_adecswitch_sink_query);
  gst_pad_add_probe (self->sinkpad,
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_BUFFER,
      gst_adecswitch_sink_event_probe, self, NULL);
  gst_element_add_pad (GST_ELEMENT_CAST (self), self->sinkpad);

  tmpl = gst_static_pad_template_get (&src_template);
  self->srcpad = gst_ghost_pad_new_no_target_from_template ("src", tmpl);
  gst_object_unref (tmpl);
  gst_pad_add_probe (self->srcpad, GST_PAD_PROBE_TYPE_EVENT_UPSTREAM,
      gst_adecswitch_src_event_probe, self, NULL);
  gst_pad_add_probe (self->srcpad,
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_BUFFER,
      gst_adecswitch_multich_probe, self, NULL);
  gst_element_add_pad (GST_ELEMENT_CAST (self), self->srcpad);
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (adecswitch_debug, "adecswitch", 0,
      "audio decoder-switching bin");

  return gst_element_register (plugin, "adecswitch", ADECSWITCH_RANK,
      GST_TYPE_ADECSWITCH);
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    adecswitch,
    "Audio decoder-switching bin (keeps Dolby on the DSP across track switches)",
    plugin_init, VERSION, "LGPL", GST_PACKAGE_NAME, GST_PACKAGE_ORIGIN)
