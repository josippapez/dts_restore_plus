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
 *     (or, opted in and where LG's decoder plays, `decproxy`: see "TrueHD on LG's
 *     own decoder")
 *   DTS (x-dts / x-private1-dts / x-unknown,codec-id=A_DTS) -> `dtsdec`
 *     (or, opted in on a TV with a Realtek chip, `decproxy`: see "DTS on LG's own
 *     decoder")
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
#include "eac3-silence.h"
#include "lgroute-control.h"
#include "luna-call.h"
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

/* ---------------------------------------------------------------------------
 * TrueHD on LG's own decoder, for Dolby Atmos without passthrough (opt-in).
 *
 * avdec_truehd decodes the 7.1 bed and drops the Atmos objects. LG's hardware
 * decoder renders them, but LG only offers it for TrueHD over HDMI: none of
 * its GStreamer elements takes the format. LG's Dolby element drives the same
 * decoder for Dolby Digital Plus, so we use that element for TrueHD too:
 *
 *   1. The track is packed into MAT frames, the form HDMI carries (truehd-mat.h),
 *      and handed to decproxy as audio/x-eac3.
 *   2. LG's element picks its E-AC-3 decoder, then pushes placeholder caps with
 *      a DUMMY field, then starts the decoder (gst_lg_adec_downstream_event).
 *      A probe on its src pad changes the decoder's codec to MAT in between.
 *
 * Everything after that is LG's: timing, seeks, the 10 channels (5.1.4) with
 * their metadata, and the atmos field that makes the TV show Dolby Atmos.
 *
 * Measured on a C5 (33.31.68) with Dolby's Helicopter demo: the same sound in
 * the height channels as LG's decode of its Dolby Digital Plus Atmos track.
 * TrueHD 5.1 comes out bit for bit as FFmpeg decodes it.
 *
 * Step 2 writes into LG's decoder object, so it only happens with a library
 * listed here, and only after the value there was seen to be the codec.
 * ------------------------------------------------------------------------- */
#ifndef TRUEHD_LG_MARKER
#define TRUEHD_LG_MARKER "/run/dts25/home/dts25/truehd-atmos"
#endif
#ifndef LG_AUDIODEC
#define LG_AUDIODEC "/usr/lib/gstreamer-1.0/libgstlgaudiodec.so"
#endif
#define LG_CODEC_AC3 2
#define LG_CODEC_EAC3 3
#define TRUEHD_MAT_TIME (20 * GST_MSECOND)
#define LG_BUFFER_METADATA 0x100000     /* its flags on what isn't sound: the Atmos metadata, */
#define LG_BUFFER_BITSTREAM 0x200000    /* a bitstream for a receiver, */
#define LG_BUFFER_METADATA_2 0x800000   /* more metadata, */
#define LG_BUFFER_RAW 0x1000000         /* and what went in, not decoded */
#define LG_RESTART_SETTLE_US (100 * G_TIME_SPAN_MILLISECOND)
#define LG_RESTART_MAX_HOLD_US G_TIME_SPAN_SECOND
/* What the decoder was started on, or is packing for by now (gst_adecswitch_lg_first_frame). */
enum
{
  LG_FRESH,                     /* nothing yet since its start or a flush */
  LG_ON_AC3,
  LG_ON_DDP,
  LG_ON_SILENCE                 /* DD+, a silent frame of ours */
};
enum
{
  LG_LOOK_NO,
  LG_LOOK_FIRST,
  LG_LOOK_NEXT                  /* the frame after a first AC-3 one */
};

typedef struct
{
  guint8 build_id[20];          /* of LG_AUDIODEC */
  guint object, codec;          /* the decoder object in LG's element, the codec in that */
  guint mat;                    /* the codec number of MAT, which differs between libraries */
} LgDecoder;

static const LgDecoder lg_decoders[] = {
  /* webOS 25: C5 33.31.68 and .69, C2 33.31.68, G5 33.31.69 */
  { { 0x64, 0x3a, 0x53, 0x6f, 0xb3, 0xa2, 0x48, 0x92, 0xc4, 0xe0,
      0xca, 0xd5, 0x47, 0x49, 0x28, 0x31, 0xc3, 0xae, 0x24, 0x3e }, 0x204, 0x18, 21 },
  /* webOS 25: C3 33.31.68, C4 and G4 33.31.69 */
  { { 0xdc, 0x3c, 0x58, 0xc7, 0x46, 0xae, 0xc9, 0x88, 0x7c, 0x87,
      0xcf, 0x74, 0xae, 0x71, 0x64, 0x1c, 0x53, 0x17, 0x28, 0x84 }, 0x204, 0x18, 22 },
  /* webOS 26: C5 43.21.96 and 43.22.04, G5 43.21.96 */
  { { 0x42, 0x7c, 0x75, 0x1d, 0x40, 0xeb, 0x69, 0xb6, 0x41, 0x74,
      0x1e, 0xef, 0xa7, 0xee, 0xd5, 0x16, 0x89, 0x24, 0x5e, 0x97 }, 0x204, 0x18, 21 },
  /* webOS 26: C3 43.21.96, C4 43.21.96 and 43.22.04 */
  { { 0x21, 0x93, 0xf2, 0x86, 0x3f, 0x61, 0xa6, 0x3a, 0xdc, 0x3a,
      0x12, 0xf3, 0x5b, 0x1a, 0xb9, 0x7c, 0xde, 0x1b, 0x95, 0x46 }, 0x204, 0x18, 22 },
  /* webOS 26: C2 43.21.94 */
  { { 0x20, 0xe4, 0x52, 0x77, 0x84, 0x99, 0x8a, 0x18, 0xb8, 0xe2,
      0x33, 0x85, 0x65, 0x46, 0x00, 0x18, 0x8b, 0xaf, 0xa6, 0x66 }, 0x204, 0x18, 21 },
  /* webOS 26: C6 43.21.98 and 43.22.38 */
  { { 0xe2, 0x27, 0xdd, 0x20, 0xe3, 0x71, 0xbb, 0xa2, 0x6d, 0x59,
      0x97, 0xcd, 0x68, 0xa7, 0xcc, 0xd0, 0xc6, 0xa0, 0xec, 0xd5 }, 0x204, 0x18, 20 },
};

/* The entry for this TV's library, or NULL. */
static const LgDecoder *
gst_adecswitch_lg_decoder (void)
{
  static const guint8 note[16] = { 4, 0, 0, 0, 20, 0, 0, 0, 3, 0, 0, 0, 'G', 'N', 'U', 0 };
  static gsize once;
  static const LgDecoder *found;

  if (g_once_init_enter (&once)) {
    guint8 head[1024];
    FILE *file = fopen (LG_AUDIODEC, "r");
    gsize size = file != NULL ? fread (head, 1, sizeof head, file) : 0;

    if (file != NULL)
      fclose (file);
    for (gsize i = 0; found == NULL && i + sizeof note + 20 <= size; i += 4)
      if (!memcmp (head + i, note, sizeof note))
        for (guint k = 0; k < G_N_ELEMENTS (lg_decoders); k++)
          if (!memcmp (head + i + sizeof note, lg_decoders[k].build_id, 20))
            found = &lg_decoders[k];
    g_once_init_leave (&once, 1);
  }
  return found;
}

/* What the sound-output watcher says: the output, and Digital Sound Output. */
static gboolean
gst_adecswitch_output (gchar output[64], gchar mode[64])
{
  FILE *file = fopen (LGROUTE_OUTPUT, "r");
  glong pid = 0;
  gint fields = file != NULL ? fscanf (file, "%ld %63s %63s", &pid, output, mode) : 0;

  if (file != NULL)
    fclose (file);
  if (fields < 3)
    mode[0] = 0;
  return fields >= 2;
}

/* TRUE when the sound-output watcher names an output LG's decoder can serve: the
 * TV's own speakers, alone, together with the optical output (tv_external_speaker)
 * or together with a soundbar, or a receiver on Auto,
 * for which LG encodes what the decoder plays (Dolby MAT when the receiver lists
 * it, else Dolby Digital Plus; read in LG's audio service, not tried on a TV yet).
 * On Pass Through LG wants the track itself, and the receiver would get stereo. */
static gboolean
gst_adecswitch_lg_output (void)
{
  gchar output[64], mode[64];

  return gst_adecswitch_output (output, mode)
      && (!strcmp (output, "tv_speaker") || !strcmp (output, "tv_external_speaker")
      || !strcmp (output, "tv_speaker_external_arc")
      || (!strcmp (output, "external_arc") && !strcmp (mode, "auto")));
}

/* A receiver on eARC gets what the pipeline sends. */
static gboolean
gst_adecswitch_pass_through (void)
{
  gchar mode[64];

  return lgroute_sound_output (mode) && !strcmp (mode, "passThrough");
}

/* LG names TrueHD on its own decoder "ac3" with Atmos too. With a receiver in
 * play that would ask for plain Dolby Digital, so it gets the correction below.
 * Optical can't carry more than Dolby Digital, so it stays as LG has it. */
static gboolean
gst_adecswitch_lg_receiver (void)
{
  gchar output[64], mode[64];

  return gst_adecswitch_output (output, mode) && strcmp (output, "tv_speaker")
      && strcmp (output, "tv_external_speaker");
}

static gboolean
gst_adecswitch_truehd_lg (const GstStructure * caps)
{
  gint rate = 48000;

  gst_structure_get_int (caps, "rate", &rate);
  return rate == 48000 && g_file_test (TRUEHD_LG_MARKER, G_FILE_TEST_EXISTS)
      && gst_adecswitch_lg_output () && gst_adecswitch_lg_decoder () != NULL;
}

/* ---------------------------------------------------------------------------
 * DTS on LG's own decoder, on a TV with a Realtek chip (opt-in).
 *
 * dtsdec can send no more than the DTS core there: Realtek's sink takes 48 kHz 16-bit
 * PCM only, and our kernel module is for LG's own chips. But LG ships a DTS decoder
 * element for these TVs, omxdtsdec. It hands the whole track to the chip, which sends
 * DTS-HD MA and DTS:X on to the receiver as they are (read in the audio firmware, libumi
 * and the kernel of the B4's 43.22.79; in QEMU LG's B4 libraries gave the chip a DTS-HD MA
 * 7.1 track unchanged). LG picks that element itself, by its rank, and we took the track
 * before that.
 *
 * Only for the B4 and B3 families: the chip's firmware has a DTS decoder there. On the A2,
 * B2, B5, UT81, UA73 and UR7500 it has none (read in their ACPU1.bin), though LG ships the
 * element there too, so the marker would mean silence. Even with a decoder the chip can be
 * set not to use it, and no TV has run this yet. Only with Pass Through: otherwise LG
 * doesn't send the track itself.
 * ------------------------------------------------------------------------- */
#ifndef DTS_LG_MARKER
#define DTS_LG_MARKER "/run/dts25/home/dts25/dts-lg"
#endif

static gboolean
gst_adecswitch_dts_lg (void)
{
  GstElementFactory *factory;

  if (!g_file_test (DTS_LG_MARKER, G_FILE_TEST_EXISTS) || !gst_adecswitch_pass_through ())
    return FALSE;
  factory = gst_element_factory_find ("omxdtsdec");
  if (factory == NULL)
    return FALSE;
  gst_object_unref (factory);
  return TRUE;
}

static gboolean
gst_adecswitch_is_dts (GstCaps * caps)
{
  const gchar *name = gst_structure_get_name (gst_caps_get_structure (caps, 0));

  return !strcmp (name, "audio/x-dts") || !strcmp (name, "audio/x-private1-dts");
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
    return gst_adecswitch_truehd_passthrough (s) ? "truehdmat"
        : gst_adecswitch_truehd_lg (s) ? DECPROXY_FACTORY : "avdec_truehd";
  if (!g_strcmp0 (name, "audio/x-mlp"))
    return "avdec_mlp";
  if (gst_adecswitch_is_dts (caps))
    return gst_adecswitch_dts_lg () ? DECPROXY_FACTORY : "dtsdec";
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

/* The sink of the TVs with a Realtek chip. */
#define RTK_SINK_FACTORY "rtkalsasink"

static gboolean
gst_adecswitch_is_rtk_sink (GstElement * element)
{
  GstElementFactory *factory = gst_element_get_factory (element);

  return factory != NULL && !strcmp (GST_OBJECT_NAME (factory), RTK_SINK_FACTORY);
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
#define LABEL_POLLS 16
#define LABEL_POLL_US (300 * G_TIME_SPAN_MILLISECOND)
/* A Blu-ray style track has a DD+ frame in its first two buffers. */
#define DDP_LOOK_BUFFERS 8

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

/* The audio sink in the pipeline we are in, or NULL: LG's own ("audiosink", which has
 * the properties index and mixer), or Realtek's. Returns a ref. */
static GstElement *
gst_adecswitch_find_sink (GstAdecSwitch * self, const gchar * factory)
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
      ? gst_bin_iterate_all_by_element_factory_name (GST_BIN (top), factory) : NULL;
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
    if (!strcmp (factory, RTK_SINK_FACTORY) || (g_object_class_find_property (klass, "index")
        && g_object_class_find_property (klass, "mixer")))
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
  GstElement *sink = gst_adecswitch_find_sink (self, "audiosink");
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

/* TRUE when @buffer has a Dolby Digital Plus frame. In a Blu-ray style track one
 * follows every AC-3 frame, in the same buffer or in its own. */
static gboolean
gst_adecswitch_has_ddp_frame (GstBuffer * buffer)
{
  static const guint16 kbps[] = { 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192,
    224, 256, 320, 384, 448, 512, 576, 640 };
  guint8 head[6];
  gsize at = 0;

  while (gst_buffer_extract (buffer, at, head, sizeof head) == sizeof head
      && head[0] == 0x0b && head[1] == 0x77) {
    guint rate = head[4] >> 6, code = head[4] & 0x3f;

    if (head[5] >> 3 > 10)      /* bsid: 11 to 16 is DD+ */
      return TRUE;
    if (rate == 3 || code / 2 >= G_N_ELEMENTS (kbps))
      break;
    /* 1536 samples at 48, 44.1 or 32 kHz. */
    at += rate == 0 ? kbps[code / 2] * 4
        : rate == 1 ? (kbps[code / 2] * 320 / 147 + code % 2) * 2 : kbps[code / 2] * 6;
  }
  return FALSE;
}

/* Its own thread: LG lists a pipeline up to a few seconds after it starts,
 * and its decoder's report can change the label after that. */
static gpointer
gst_adecswitch_label_thread (gpointer data)
{
  LabelCheck *check = data;
  GstAdecSwitch *self = check->self;
  gchar pipeline[64], resource[16];

  for (guint i = 0; i < LABEL_POLLS && gst_adecswitch_pipeline_id (pipeline); i++) {
    AudioLabel match = check->match, replacement = check->replacement;
    gchar *reply = NULL, codec[32];
    gboolean known, wrong;

    g_usleep (LABEL_POLL_US);
    if (g_atomic_int_get (&self->label_serial) != check->serial)
      break;
    known = luna_call
        ("luna://com.webos.service.audio/tv/getAudioInputProperty", "{}", &reply);
    wrong = known && gst_adecswitch_label_matches (reply, pipeline, match);
    /* Without Atmos the label is the same as for plain AC-3, so go by the frames in
     * the track. LG's own caps can't tell: its decoder doesn't send them again for a
     * track with the same channels, and they said eac3 for the AC-3 track after a
     * DD+ one (C5). */
    if (known && !wrong && g_atomic_int_get (&self->ddp_frames)
        && gst_adecswitch_label_codec (reply, pipeline, codec)
        && !strcmp (codec, audio_codec_to_string (match.codec))) {
      match.atmos = replacement.atmos = ATMOS_ABSENT;
      wrong = TRUE;
    }
    g_free (reply);
    if (wrong && gst_adecswitch_resource (self, resource)
        && g_atomic_int_get (&self->label_serial) == check->serial) {
      gchar *payload = g_strdup_printf ("{\"categoryType\":\"audioInputInfo\","
          "\"requestType\":\"setAudioInputInfo\",\"pipelineInfo\":{\"pipelineId\":\"%s\","
          "\"resource\":\"%s\",\"sourceType\":\"MEDIA\"},\"categoryInfo\":{\"codec\":\"%s\","
          "\"immersive\":\"%s\"}}", pipeline, resource,
          audio_codec_to_string (replacement.codec),
          atmos_state_to_string (replacement.atmos));
      gboolean ok = luna_call
          ("luna://com.webos.service.audio/tv/setQualityAttribute", payload, NULL);
      gchar *text = g_strdup_printf ("audio label: LG reported codec=%s, immersive=%s, "
          "requested codec=%s, immersive=%s on %s: %s",
          audio_codec_to_string (match.codec),
          atmos_state_to_string (match.atmos),
          audio_codec_to_string (replacement.codec),
          atmos_state_to_string (replacement.atmos),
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
 *
 * With the TV speakers and a soundbar together (WOW Orchestra) LG always mixes and
 * encodes the receiver's sound itself: Dolby for a Dolby or TrueHD label, stereo PCM
 * for a DTS one. A C6 showed Dolby MAT there with 8-channel sound that wasn't Dolby.
 * So the label reads "eac3" then, and LG's sink property stays off: it would send
 * our PCM past LG's encoder. No TV has run this yet.
 *
 * On a Realtek TV the sink is Realtek's. It has no such property and hands the audio
 * firmware all 6 or 8 channels, if GStreamer hasn't mixed them down before it. LG names our
 * track by its source, "true-hd", which its output rules don't know, so they ask for stereo
 * PCM ("Sndout EARC Outputtype" 2,1,0,0,1 on a B4, GitHub #148). With "pcm" and the channel
 * count it is 2,1,6,0,0, and the firmware then sends that many channels (read in libumi,
 * the kernel and ACPU1.bin of the B4's 43.22.79). Only with Pass Through: in Auto LG
 * encodes the receiver's sound itself. No TV has run this yet either. What that sink
 * takes is under gst_adecswitch_rtk_layout().
 * ------------------------------------------------------------------------- */
#ifndef MULTICH_MARKER
#define MULTICH_MARKER "/run/dts25/home/dts25/multich"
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

static void
gst_adecswitch_rtk_mix (RtkLayout * layout, guint channel, guint part, gint from, gint32 gain)
{
  if (from >= 0)
    layout->mix[channel][part] = (RtkMix) { from, gain };
}

/* Realtek's sink takes 2 or 6 channels, and on webOS 26 8 as well, each in one layout:
 * 5.1 with the surrounds called rear (decoders call them side), and 7.1. GStreamer mixed
 * every other track down to stereo for it: 5.0 and 6.1, and 7.1 on webOS 25 (run in QEMU
 * with the libraries of a B4 on 43.22.79 and an A2 on 33.31.75). So the track is laid out
 * for the sink here. Without @eight, or without a second pair of surrounds, that is 5.1.
 *
 * The firmware sends channels 5 to 8 to the receiver in the order they come. There the
 * sides go first (Linux: hdmi_chmap.c, surround71), and GStreamer has the rears first. */
static guint
gst_adecswitch_rtk_layout (GstCaps * caps, gboolean eight, RtkLayout * layout)
{
  const GstStructure *s = gst_caps_get_structure (caps, 0);
  const gchar *format = gst_structure_get_string (s, "format");
  const gint32 full = 65536, down = 46341;      /* as it is, and -3 dB */
  gboolean sides, rears, back;
  gint channels = 0, at[12], n = 0;
  guint64 mask = 0;

  memset (layout, 0, sizeof *layout);
  if (!gst_structure_has_name (s, "audio/x-raw") || gst_structure_has_field (s, "es")
      || !gst_structure_get_int (s, "channels", &channels) || channels < 3
      || !gst_structure_get (s, "channel-mask", GST_TYPE_BITMASK, &mask, NULL)
      || (mask & ~(guint64) 0xd3f) != 0 || (mask & 3) != 3)
    return 0;
  sides = (mask & 0xc00) == 0xc00;
  rears = (mask & 0x30) == 0x30;
  back = (mask & 0x100) != 0;
  for (guint bit = 0; bit < G_N_ELEMENTS (at); bit++)
    at[bit] = mask >> bit & 1 ? n++ : -1;
  if (n != channels || (sides && rears && back) || (!sides && (mask & 0xc00))
      || (!rears && (mask & 0x30)))
    return 0;
  if (mask != 0x3f && mask != 0xc0f) {
    layout->width = !g_strcmp0 (format, "S32LE") ? 4 : !g_strcmp0 (format, "S16LE") ? 2 : 0;
    if (layout->width == 0)
      return 0;
  }

  layout->channels = channels;
  layout->out = eight && sides + rears + back == 2 ? 8 : 6;
  for (guint c = 0; c < 4; c++)
    gst_adecswitch_rtk_mix (layout, c, 0, at[c], full);
  for (guint c = 0; c < 2; c++) {
    const gint pair = sides ? at[10 + c] : rears ? at[4 + c] : -1;
    const gint behind = back ? at[8] : sides && rears ? at[4 + c] : -1;

    if (layout->out == 8) {
      /* A single channel behind the listener plays from both sides, at -3 dB each. */
      gst_adecswitch_rtk_mix (layout, 4 + c, 0, pair, full);
      gst_adecswitch_rtk_mix (layout, 6 + c, 0, behind, back ? down : full);
    } else {
      /* Two pairs in one: both at -3 dB, as in gst_adecswitch_fold_sides. */
      gst_adecswitch_rtk_mix (layout, 4 + c, 0, pair, sides && rears ? down : full);
      gst_adecswitch_rtk_mix (layout, 4 + c, 1, behind, down);
    }
  }
  return layout->out;
}

/* @buffer's sound in @layout. Takes the reference and returns one. */
static GstBuffer *
gst_adecswitch_rtk_lay_out (GstBuffer * buffer, const RtkLayout * layout)
{
  const guint width = layout->width;
  GstMapInfo in, out;
  GstBuffer *laid;
  gsize frames;

  if (!gst_buffer_map (buffer, &in, GST_MAP_READ))
    return buffer;
  frames = in.size / (layout->channels * width);
  laid = gst_buffer_new_allocate (NULL, frames * layout->out * width, NULL);
  gst_buffer_copy_into (laid, buffer, GST_BUFFER_COPY_FLAGS | GST_BUFFER_COPY_TIMESTAMPS, 0, -1);
  gst_buffer_map (laid, &out, GST_MAP_WRITE);
  for (gsize frame = 0; frame < frames; frame++) {
    const guint8 *from = in.data + frame * layout->channels * width;
    guint8 *to = out.data + frame * layout->out * width;

    for (guint c = 0; c < layout->out; c++) {
      const RtkMix *mix = layout->mix[c];
      gint64 sum = 0;

      for (guint k = 0; k < 2; k++)
        sum += (gint64) mix[k].gain * (width == 4 ? ((const gint32 *) from)[mix[k].from]
            : ((const gint16 *) from)[mix[k].from]);
      sum >>= 16;
      if (width == 4)
        ((gint32 *) to)[c] = CLAMP (sum, G_MININT32, G_MAXINT32);
      else
        ((gint16 *) to)[c] = CLAMP (sum, G_MININT16, G_MAXINT16);
    }
  }
  gst_buffer_unmap (laid, &out);
  gst_buffer_unmap (buffer, &in);
  gst_buffer_unref (buffer);
  return laid;
}

/* TRUE on a TV with a Realtek chip. @eight: its sink takes 8 channels. */
static gboolean
gst_adecswitch_rtk_sink_takes (gboolean * eight)
{
  GstElementFactory *factory = gst_element_factory_find (RTK_SINK_FACTORY);
  GstCaps *caps;

  if (factory == NULL)
    return FALSE;
  caps = gst_caps_new_simple ("audio/x-raw", "channels", G_TYPE_INT, 8, NULL);
  *eight = gst_element_factory_can_sink_any_caps (factory, caps);
  gst_caps_unref (caps);
  gst_object_unref (factory);
  return TRUE;
}

/* An empty @resource is left out: LG's service then goes by the pipeline alone. */
static gboolean
gst_adecswitch_set_label (const gchar * pipeline, const gchar * resource,
    const gchar * codec, guint channels)
{
  gchar *channel = channels ? g_strdup_printf (",\"channel\":\"%u\"", channels) : g_strdup ("");
  gchar *key = resource[0] ? g_strdup_printf ("\"resource\":\"%s\",", resource) : g_strdup ("");
  gchar *payload = g_strdup_printf ("{\"categoryType\":\"audioInputInfo\","
      "\"requestType\":\"setAudioInputInfo\",\"pipelineInfo\":{\"pipelineId\":\"%s\","
      "%s\"sourceType\":\"MEDIA\"},\"categoryInfo\":{\"codec\":\"%s\"%s,"
      "\"immersive\":\"none\"}}", pipeline, key, codec, channel);
  gboolean ok = luna_call
      ("luna://com.webos.service.audio/tv/setQualityAttribute", payload, NULL);

  g_free (payload);
  g_free (key);
  g_free (channel);
  return ok;
}

/* The TV speakers and a soundbar play together, and Digital Sound Output isn't PCM. */
static gboolean
gst_adecswitch_multich_shared (void)
{
  gchar output[64], mode[64];

  return g_file_test (MULTICH_MARKER, G_FILE_TEST_EXISTS)
      && gst_adecswitch_output (output, mode)
      && !strcmp (output, "tv_speaker_external_arc") && mode[0] && strcmp (mode, "pcm");
}

typedef struct
{
  GstAdecSwitch *self;
  gint serial;
  guint channels;
  gboolean shared;
  gboolean rtk;
} MultichLabel;

/* As lgroute_control_unmixed(). On a Realtek TV "unmixed" alone isn't enough: LG's rules
 * also clear the mix word to pass a track through, and our PCM is stereo then as well. */
static gint
gst_adecswitch_multich_unmixed (gboolean rtk)
{
  gint unmixed = lgroute_control_unmixed ();

  return rtk && unmixed > 0 && lgroute_control_dolby () > 0 ? 0 : unmixed;
}

static gpointer
gst_adecswitch_multich_thread (gpointer data)
{
  MultichLabel *label = data;
  GstAdecSwitch *self = label->self;
  gchar pipeline[64], resource[16] = "", codec[32], saved[32] = "", *reply, *text;
  const gchar *ours = label->shared ? "eac3" : "pcm";
  gboolean known = gst_adecswitch_pipeline_id (pipeline), sent_ok = FALSE, reported = FALSE;
  guint tries = 0;

  while (known && g_atomic_int_get (&self->multich_serial) == label->serial) {
    gint unmixed;

    g_usleep (LABEL_POLL_US);
    /* The output changed under a playing film: "eac3" would now promise a track we don't send. */
    if (label->shared && !gst_adecswitch_multich_shared ())
      break;
    unmixed = label->shared ? lgroute_control_dolby ()
        : gst_adecswitch_multich_unmixed (label->rtk);
    if (unmixed > 0 && tries > 0 && !reported) {
      gst_adecswitch_note (label->shared ? "pcm: LG sends Dolby to the soundbar"
          : "pcm: LG sends multichannel PCM to the receiver");
      reported = TRUE;
    }
    if (unmixed > 0)
      tries = MIN (tries, 1);
    if (unmixed != 0 || tries >= MULTICH_TRIES)
      continue;
    reply = NULL;
    if (luna_call
        ("luna://com.webos.service.audio/tv/getAudioInputProperty", "{}", &reply)
        && gst_adecswitch_label_codec (reply, pipeline, codec)
        && (label->rtk || gst_adecswitch_resource (self, resource))
        && g_atomic_int_get (&self->multich_serial) == label->serial) {
      if (strcmp (codec, ours))
        g_strlcpy (saved, codec, sizeof saved);
      sent_ok = gst_adecswitch_set_label (pipeline, resource, ours,
          label->shared ? 0 : label->channels);
      if (tries++ == 0 && !reported) {
        text = label->shared
            ? g_strdup_printf ("pcm: described %s (was %s) to LG as eac3: %s", resource, codec,
                sent_ok ? "accepted" : "refused")
            : g_strdup_printf ("pcm: described %s (was %s) to LG as %u-channel PCM: %s",
                label->rtk ? "our track" : resource, codec, label->channels,
                sent_ok ? "accepted" : "refused");
        gst_adecswitch_note (text);
        g_free (text);
      }
      if (tries == MULTICH_TRIES)
        gst_adecswitch_note (label->shared ? "pcm: LG keeps sending PCM, the soundbar gets stereo"
            : "pcm: LG keeps mixing eARC, the receiver gets stereo");
      g_usleep (MULTICH_SETTLE_US);
    }
    g_free (reply);
  }

  /* The next track's label is LG's to write; only our own is taken back. "eac3" can be
   * LG's own for that track, so it is only taken back while ours still plays. */
  reply = NULL;
  if (saved[0] && (!label->shared || g_atomic_int_get (&self->multich_serial) == label->serial)
      && luna_call ("luna://com.webos.service.audio/tv/getAudioInputProperty", "{}", &reply)
      && gst_adecswitch_label_codec (reply, pipeline, codec) && !strcmp (codec, ours))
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
  gboolean rtk = sink != NULL && gst_adecswitch_is_rtk_sink (sink);
  gboolean shared = sink != NULL && !rtk && gst_adecswitch_multich_shared ();
  GstElement *old;
  gint serial;

  g_mutex_lock (&self->lock);
  old = self->multich_sink;
  self->multich_sink = sink;
  self->multich_channels = channels;
  serial = g_atomic_int_add (&self->multich_serial, 1) + 1;
  g_mutex_unlock (&self->lock);
  g_atomic_int_set (&self->multich_fold, fold);

  if (old != NULL && old != sink && !gst_adecswitch_is_rtk_sink (old))
    g_object_set (old, "pcm-multi-ch", FALSE, NULL);
  if (sink != NULL) {
    MultichLabel *label = g_new (MultichLabel, 1);

    if (!rtk)
      g_object_set (sink, "pcm-multi-ch", !shared, NULL);
    gst_adecswitch_note (shared ? "pcm: decoded sound for the TV speakers and the soundbar"
        : channels != 8 ? "pcm: 6 channels to the receiver"
        : rtk ? "pcm: 8 channels to the receiver"
        : "pcm: 8 channels to the receiver, sides mixed into the rears");
    label->self = gst_object_ref (self);
    label->serial = serial;
    label->channels = channels;
    label->shared = shared;
    label->rtk = rtk;
    g_thread_unref (g_thread_new ("adecswitch-pcm", gst_adecswitch_multich_thread, label));
  }
  gst_clear_object (&old);
}

static gboolean
gst_adecswitch_multich_receiver (void)
{
  gchar mode[64];

  return gst_adecswitch_multich_shared () || (g_file_test (MULTICH_MARKER, G_FILE_TEST_EXISTS)
      && lgroute_sound_output (mode) && strcmp (mode, "pcm"));
}

/* The CAPS in @info, for Realtek's sink, and @layout for the buffers after them. */
static void
gst_adecswitch_rtk_send_layout (GstAdecSwitch * self, GstPadProbeInfo * info,
    const RtkLayout * layout)
{
  GstCaps *caps;

  self->rtk_layout = *layout;
  if (layout->out == 0)
    return;
  gst_event_parse_caps (GST_PAD_PROBE_INFO_EVENT (info), &caps);
  caps = gst_caps_copy (caps);
  gst_caps_set_simple (caps, "channels", G_TYPE_INT, (gint) layout->out, "channel-mask",
      GST_TYPE_BITMASK, G_GUINT64_CONSTANT (0x3f) | (layout->out == 8 ? 0xc00 : 0), NULL);
  gst_event_unref (GST_PAD_PROBE_INFO_EVENT (info));
  GST_PAD_PROBE_INFO_DATA (info) = gst_event_new_caps (caps);
  gst_caps_unref (caps);
}

/* CAPS on our way to LG's sink, which builds its renderer from them, and the
 * buffers of a 7.1 stream. */
static GstPadProbeReturn
gst_adecswitch_multich_probe (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (user_data);
  GstElement *sink = NULL;
  GstCaps *caps;
  RtkLayout layout = { 0 };
  gboolean eight;
  guint channels = 0, fold = 0, now;

  if (GST_PAD_PROBE_INFO_TYPE (info) & GST_PAD_PROBE_TYPE_BUFFER) {
    guint width = g_atomic_int_get (&self->multich_fold);
    GstMapInfo map;

    if (self->rtk_layout.width != 0) {
      GST_PAD_PROBE_INFO_DATA (info) =
          gst_adecswitch_rtk_lay_out (GST_PAD_PROBE_INFO_BUFFER (info), &self->rtk_layout);
    } else if (width != 0) {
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
  if (self->decoder != NULL && !gst_adecswitch_is_decproxy (self->decoder)
      && gst_adecswitch_multich_receiver ())
    channels = gst_adecswitch_rtk_sink_takes (&eight)
        ? gst_adecswitch_rtk_layout (caps, eight, &layout)
        : gst_adecswitch_multich_wanted (caps, &fold);
  g_mutex_lock (&self->lock);
  now = self->multich_channels;
  g_mutex_unlock (&self->lock);
  if (channels == now) {
    g_atomic_int_set (&self->multich_fold, fold);
    gst_adecswitch_rtk_send_layout (self, info, &layout);
    return GST_PAD_PROBE_OK;
  }

  if (channels != 0) {
    /* On a G5, LG's sink came 100-300 ms after a first frame (see lgroute_arm). */
    gint64 deadline = g_get_monotonic_time () + MULTICH_SINK_WAIT_US;

    while ((sink = gst_adecswitch_find_sink (self, "audiosink")) == NULL
        && (sink = gst_adecswitch_find_sink (self, RTK_SINK_FACTORY)) == NULL
        && g_get_monotonic_time () < deadline && !GST_PAD_IS_FLUSHING (pad))
      g_usleep (50 * G_TIME_SPAN_MILLISECOND);
    if (sink != NULL && (gst_adecswitch_is_rtk_sink (sink) ? !gst_adecswitch_pass_through ()
            : !g_object_class_find_property (G_OBJECT_GET_CLASS (sink), "pcm-multi-ch")))
      gst_clear_object (&sink);
    if (sink == NULL) {
      channels = fold = 0;
      memset (&layout, 0, sizeof layout);
    }
  }
  GST_INFO_OBJECT (self, "multichannel PCM: %u channels from %s", channels,
      self->decoder_factory ? self->decoder_factory : "(none)");
  gst_adecswitch_multich_set (self, sink, channels, fold);
  gst_adecswitch_rtk_send_layout (self, info, &layout);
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

/* Makes the decoder in LG's Dolby @element, about to start, a MAT decoder. */
static gboolean
gst_adecswitch_lg_set_mat (GstElement * element)
{
  const LgDecoder *lg = gst_adecswitch_lg_decoder ();
  int (*get_codec_type) (gpointer decoder, guint * codec) = NULL;
  const gchar *(*get_codec_name) (guint codec) = NULL;
  void *library = dlopen (LG_AUDIODEC, RTLD_NOW | RTLD_NOLOAD);
  guint8 *decoder;
  guint codec = 0;
  gboolean ok = FALSE;

  if (library == NULL)
    return FALSE;
  *(void **) &get_codec_type = dlsym (library, "lgadec_get_codec_type");
  *(void **) &get_codec_name = dlsym (library, "lgadec_get_codec_name");
  /* Under a wrong number LG's decoder starts and stays silent. */
  if (lg != NULL && get_codec_type != NULL && get_codec_name != NULL
      && !g_strcmp0 (get_codec_name (lg->mat), "MAT")) {
    decoder = *(guint8 **) ((guint8 *) element + lg->object);
    if (decoder != NULL && get_codec_type (decoder, &codec) == 0
        && (codec == LG_CODEC_AC3 || codec == LG_CODEC_EAC3)
        && *(guint *) (decoder + lg->codec) == codec) {
      *(guint *) (decoder + lg->codec) = lg->mat;
      ok = get_codec_type (decoder, &codec) == 0 && codec == lg->mat;
    }
  }
  dlclose (library);
  return ok;
}

typedef struct
{
  guint64 sample;
  GstClockTime pts;
} LgMark;

#define LG_TIME(samples) gst_util_uint64_scale (samples, GST_SECOND, 48000)

/* The decoder starts over: at a new track, and after a flush. */
static void
gst_adecswitch_lg_clock_reset (GstAdecSwitch * self)
{
  g_mutex_lock (&self->lock);
  g_array_set_size (self->lg_marks, 0);
  self->lg_in = self->lg_sent = self->lg_out = 0;
  g_mutex_unlock (&self->lock);
}

/* One more access unit goes in. A new mark when @pts isn't where counting puts
 * it: at the start, and where the stream jumps. MKV time stamps are only right
 * to the millisecond, so a small difference isn't one. */
static void
gst_adecswitch_lg_clock_in (GstAdecSwitch * self, GstClockTime pts)
{
  g_mutex_lock (&self->lock);
  if (GST_CLOCK_TIME_IS_VALID (pts)) {
    LgMark mark = { self->lg_in, pts };
    LgMark *last = self->lg_marks->len == 0 ? NULL
        : &g_array_index (self->lg_marks, LgMark, self->lg_marks->len - 1);

    if (last == NULL || ABS (GST_CLOCK_DIFF (last->pts + LG_TIME (mark.sample - last->sample),
                pts)) > 5 * GST_MSECOND)
      g_array_append_val (self->lg_marks, mark);
  }
  self->lg_in += 40;
  g_mutex_unlock (&self->lock);
}

/* The time of the next decoded sample, before @samples more of them. */
static GstClockTime
gst_adecswitch_lg_clock_out (GstAdecSwitch * self, guint64 samples)
{
  GstClockTime pts = GST_CLOCK_TIME_NONE;
  LgMark *marks;

  g_mutex_lock (&self->lock);
  marks = (LgMark *) self->lg_marks->data;
  while (self->lg_marks->len > 1 && marks[1].sample <= self->lg_out)
    g_array_remove_index (self->lg_marks, 0);
  if (self->lg_marks->len != 0)
    pts = marks[0].pts + LG_TIME (self->lg_out - marks[0].sample);
  self->lg_out += samples;
  g_mutex_unlock (&self->lock);
  return pts;
}

/* The DUMMY caps: LG's element has a new decoder and is about to start it. */
static gboolean
gst_adecswitch_lg_starts (GstPadProbeInfo * info)
{
  GstCaps *caps;

  if (!(GST_PAD_PROBE_INFO_TYPE (info) & GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM)
      || GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) != GST_EVENT_CAPS)
    return FALSE;
  gst_event_parse_caps (GST_PAD_PROBE_INFO_EVENT (info), &caps);
  return gst_structure_has_field (gst_caps_get_structure (caps, 0), "DUMMY");
}

/* LG describes the decoded sound here, on its element's src pad. */
static GstPadProbeReturn
gst_adecswitch_lg_probe (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (user_data);
  GstEvent *event;
  const GstStructure *s;
  GstCaps *caps;

  if (gst_adecswitch_lg_starts (info)) {
    g_atomic_int_set (&self->lg_started, LG_FRESH);
    g_atomic_int_set (&self->lg_look, LG_LOOK_FIRST);
    g_mutex_lock (&self->lock);
    if (self->lg_restarting) {  /* not after a reset of the chip, on another thread */
      self->lg_fed_at = 0;
      self->lg_silent = TRUE;
    }
    g_mutex_unlock (&self->lock);
  }
  if (!(GST_PAD_PROBE_INFO_TYPE (info) & GST_PAD_PROBE_TYPE_BUFFER)
      && GST_EVENT_TYPE (event = GST_PAD_PROBE_INFO_EVENT (info)) == GST_EVENT_SEGMENT) {
    gboolean late;

    g_mutex_lock (&self->lock);
    if (self->lg_segment_thread == g_thread_self ())
      self->lg_segment_thread = NULL;
    late = event == self->lg_segment_kept && self->lg_segment_late;
    g_mutex_unlock (&self->lock);
    if (late) {                 /* the film would go on from where it was */
      gst_event_unref (event);
      return GST_PAD_PROBE_HANDLED;
    }
  }
  if (!g_atomic_int_get (&self->lg_truehd))
    return GST_PAD_PROBE_OK;
  if (GST_PAD_PROBE_INFO_TYPE (info) & GST_PAD_PROBE_TYPE_BUFFER) {
    GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER (info);
    guint flags = GST_BUFFER_FLAGS (buffer);
    /* Metadata has the time of the sound after it. */
    guint64 samples = flags & (LG_BUFFER_METADATA | LG_BUFFER_METADATA_2 | LG_BUFFER_BITSTREAM)
        || !self->lg_frame ? 0 : gst_buffer_get_size (buffer) / self->lg_frame;

    /* MAT frames as they went in: the sink takes them for Dolby Digital Plus. */
    if (flags & LG_BUFFER_RAW)
      return GST_PAD_PROBE_DROP;
    buffer = gst_buffer_make_writable (buffer);
    GST_BUFFER_PTS (buffer) = gst_adecswitch_lg_clock_out (self, samples);
    GST_PAD_PROBE_INFO_DATA (info) = buffer;
    return GST_PAD_PROBE_OK;
  }
  event = GST_PAD_PROBE_INFO_EVENT (info);
  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP)
    gst_adecswitch_lg_clock_reset (self);
  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  gst_event_parse_caps (event, &caps);
  s = gst_caps_get_structure (caps, 0);
  if (gst_structure_has_field (s, "DUMMY")) {
    GstElement *element = gst_pad_get_parent_element (pad);
    gboolean ok = element != NULL && gst_adecswitch_lg_set_mat (element);

    gst_adecswitch_lg_clock_reset (self);
    gst_adecswitch_note (ok ? "truehd: LG's own decoder takes it"
        : "truehd: LG's own decoder could not be set up, decoding instead");
    if (ok) {                   /* the chip can flush a MAT decoder at any time */
      g_mutex_lock (&self->lock);
      self->lg_silent = FALSE;
      g_mutex_unlock (&self->lock);
    } else {
      g_atomic_int_set (&self->lg_failed, TRUE);
    }
    gst_clear_object (&element);
  } else if (gst_structure_has_field (s, "es") || gst_structure_has_field (s, "codec")) {
    gint channels = 0;

    gst_structure_get_int (s, "channels", &channels);
    self->lg_frame = channels * (g_strcmp0 (gst_structure_get_string (s, "format"), "S32LE") ? 2 : 4);
    /* The bitstream these fields announce for a receiver never comes: LG's
     * decoder only makes one from Dolby Digital Plus. */
    caps = gst_caps_copy (caps);
    gst_structure_remove_fields (gst_caps_get_structure (caps, 0),
        "es", "codec-str", "data-rate", "data-channels", "data-bps",
        "sample-number", "au-length", NULL);
    gst_caps_set_simple (caps, "codec", G_TYPE_UINT, LG_CODEC_EAC3, NULL);
    GST_PAD_PROBE_INFO_DATA (info) = gst_event_new_caps (caps);
    gst_event_set_seqnum (GST_PAD_PROBE_INFO_EVENT (info), gst_event_get_seqnum (event));
    gst_event_unref (event);
    gst_caps_unref (caps);
  }
  return GST_PAD_PROBE_OK;
}

typedef struct
{
  GstAdecSwitch *self;
  GstPadEventFunction event;    /* LG's own */
} LgSink;

/* LG's element keeps a segment until after the next sound when it has sent any since
 * the last flush it knows of. It then sends it and drops one reference too many: its
 * src pad is left with a freed segment, and the next flush damages the player's memory
 * (C5, 33.31.68). So that reference is ours. It leaks if LG never sends the segment.
 * After a flush that LG's element didn't get the sink has no segment left: it would
 * play from 0, so the sound waits for as long as the film is in. We send it then.
 * LG's element doesn't drop the one it keeps at a flush, and sends it after the new
 * one. gst_adecswitch_lg_probe stops it then, and after we sent it. */
static gboolean
gst_adecswitch_lg_segment (LgSink * lg, GstPad * pad, GstObject * parent, GstEvent * segment)
{
  GstAdecSwitch *self = lg->self;
  GstEvent *ours = gst_event_ref (segment), *old;
  gboolean ok, kept, send;
  GstPad *src;

  g_mutex_lock (&self->lock);
  self->lg_segment_thread = g_thread_self ();
  g_mutex_unlock (&self->lock);
  gst_event_ref (segment);
  ok = lg->event (pad, parent, segment);
  g_mutex_lock (&self->lock);
  kept = self->lg_segment_thread != NULL;
  self->lg_segment_thread = NULL;
  send = kept && self->lg_flushed;
  self->lg_flushed = FALSE;
  if (kept) {
    old = self->lg_segment_kept;
    self->lg_segment_kept = ours;
    ours = old;
  }
  self->lg_segment_late = !kept;        /* a newer one is out */
  g_mutex_unlock (&self->lock);
  gst_clear_event (&ours);
  if (!kept)
    gst_event_unref (segment);
  if (send && (src = gst_element_get_static_pad (GST_ELEMENT (parent), "src")) != NULL) {
    gst_pad_push_event (src, gst_event_ref (segment));  /* lg_segment_kept has one too */
    gst_object_unref (src);
    g_mutex_lock (&self->lock);
    self->lg_segment_late = TRUE;
    g_mutex_unlock (&self->lock);
  }
  return ok;
}

/* Everything LG's element is told goes through here.
 *
 * It restarts its decoder inside the caps event, in 10 to 20 ms. The sound chip only
 * finishes setting it up at the first sound, and its firmware crashes when it has
 * to flush a decoder that never had any: no sound until the TV is restarted (C5,
 * 33.31.68). A track switch with a jump does that, because the flush closes every
 * pad above us and no sound gets through any more. Waiting alone doesn't help then.
 * So a flush waits for the restart, which needs an open src pad for the DUMMY caps,
 * and goes around a decoder that has had no sound: there is nothing in it. After
 * the first sound it waits a little for the chip.
 * LG's element waits for the last track to play out at stream-start, before the caps,
 * and a flush still ends that at once. */
static GstFlowReturn
gst_adecswitch_lg_event (GstPad * pad, GstObject * parent, GstEvent * event)
{
  LgSink *lg = pad->eventdata;
  GstAdecSwitch *self = lg->self;
  gboolean caps = GST_EVENT_TYPE (event) == GST_EVENT_CAPS, around = FALSE, ok;

  if (caps) {
    g_mutex_lock (&self->lock);
    if (GST_PAD_IS_FLUSHING (pad)) {    /* the flush was first: the caps come again after it */
      g_mutex_unlock (&self->lock);
      gst_event_unref (event);
      return GST_FLOW_FLUSHING;
    }
    self->lg_restarting = TRUE;
    g_mutex_unlock (&self->lock);
  } else if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START
      || GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP) {
    gint64 now = g_get_monotonic_time (), cap = now + LG_RESTART_MAX_HOLD_US;

    g_mutex_lock (&self->lock);
    while (now < cap && (self->lg_restarting
            || (self->lg_fed_at != 0 && now < self->lg_fed_at + LG_RESTART_SETTLE_US))) {
      g_cond_wait_until (&self->cond, &self->lock, self->lg_restarting ? cap
          : MIN (cap, self->lg_fed_at + LG_RESTART_SETTLE_US));
      now = g_get_monotonic_time ();
    }
    /* It gets the end of a flush if it got the start. */
    around = !self->lg_restarting && !self->lg_flushing && self->lg_fed_at == 0;
    self->lg_flushing = GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START && !around;
    self->lg_flushed = TRUE;
    g_mutex_unlock (&self->lock);
  }
  /* The rest of LG's function for a flush: on to the src pad. */
  ok = around ? gst_pad_event_default (pad, parent, event)
      : GST_EVENT_TYPE (event) == GST_EVENT_SEGMENT ? gst_adecswitch_lg_segment (lg, pad, parent, event)
      : lg->event (pad, parent, event);
  if (caps) {
    g_mutex_lock (&self->lock);
    self->lg_restarting = FALSE;
    g_cond_broadcast (&self->cond);
    g_mutex_unlock (&self->lock);
  }
  return ok ? GST_FLOW_OK : caps ? GST_FLOW_NOT_NEGOTIATED : GST_FLOW_ERROR;
}

/* Sound goes into LG's element. */
static GstPadProbeReturn
gst_adecswitch_lg_fed (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (user_data);
  (void) pad; (void) info;

  if (self->lg_fed_at == 0) {   /* only written on this thread */
    g_mutex_lock (&self->lock);
    self->lg_fed_at = g_get_monotonic_time ();
    self->lg_silent = FALSE;
    g_mutex_unlock (&self->lock);
  }
  return GST_PAD_PROBE_OK;
}

/* A film can start on its Dolby track and go to TrueHD or DTS a few ms later. LG's
 * decoder for the first then never gets any sound, and LG's element flushes it when the
 * film is closed, which crashes the sound chip (gst_adecswitch_lg_event). So @decoder,
 * which is unlinked by now, gets one silent frame. */
static void
gst_adecswitch_lg_silence (GstAdecSwitch * self, GstElement * decoder)
{
  gboolean silent;
  GstEvent *event;
  GstBuffer *frame;
  GstPad *sink;

  g_mutex_lock (&self->lock);
  silent = self->lg_silent;
  g_mutex_unlock (&self->lock);
  if (!silent || (sink = gst_element_get_static_pad (decoder, "sink")) == NULL)
    return;
  event = gst_pad_get_sticky_event (sink, GST_EVENT_SEGMENT, 0);
  if (event == NULL) {
    GstSegment segment;

    gst_segment_init (&segment, GST_FORMAT_TIME);
    gst_pad_send_event (sink, gst_event_new_segment (&segment));
  }
  gst_clear_event (&event);
  gst_adecswitch_note ("LG's Dolby decoder had no sound yet, it gets a silent frame");
  frame = gst_buffer_new_allocate (NULL, sizeof eac3_silence, NULL);
  gst_buffer_fill (frame, 0, eac3_silence, sizeof eac3_silence);
  GST_BUFFER_PTS (frame) = 0;
  gst_pad_chain (sink, frame);
  gst_object_unref (sink);
}

/* ---------------------------------------------------------------------------
 * DD+ for a receiver from a Blu-ray style track without Atmos.
 *
 * LG's sound chip also packs the track for the receiver. It picks AC-3 or DD+ bursts
 * once, by the first frame after its start or a flush, and such a track starts with an
 * AC-3 frame. So it sent whole DD+ units as AC-3 bursts, a quarter of the data eARC wants
 * for DD+, and the receiver played chopped clicks (GitHub #162). Atmos objects turn it to
 * DD+, so tracks with Atmos are right. Read in the C5's chip firmware (33.31.68, the same
 * code in 43.21.96), and the same when it runs on a PC. The C2, C3 and C4 get the frames one
 * by one and pick DD+ by themselves (read only). No TV has run the change below yet.
 *
 * With a receiver, the first AC-3 frame is swapped for a silent DD+ one. The dependent
 * frame after it stays, so the channels are the track's from the start. That frame also
 * tells what kind of track it is, so the AC-3 frame is held until the next one is here.
 *
 * LG's element restarts its decoder for a new track only when the rate, the channels or
 * the stream-format change. Where the bursts would be wrong for the new track, it gets
 * the caps with a stream-format of ours, as for TrueHD (gst_adecswitch_lg_caps).
 * ------------------------------------------------------------------------- */
/* A silent 5.1 frame of 1536 samples. Our own encode:
 *   ffmpeg -f lavfi -i anullsrc=r=48000:cl=5.1 -t 1 -c:a eac3 -b:a 96k -f eac3 silence51.eac3
 * Not in eac3-silence.h: a change there also renames symbols in 4.4-out/libgstdtsdec.so. */
static const guint8 eac3_silence_51[384] = {
  0x0b, 0x77, 0x00, 0xbf, 0x3f, 0x87, 0xc0, 0x00, 0x20, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00,
  0x03, 0xb0, 0x1f, 0x00, 0x04, 0x04, 0x04, 0x01, 0x01, 0x01, 0x00, 0x40, 0x40, 0x40, 0x10, 0x10,
  0x10, 0x04, 0x04, 0x04, 0x18, 0xf9, 0xf3, 0xe7, 0xcf, 0x9f, 0x3e, 0x7c, 0xf9, 0xf3, 0xe7, 0xdf,
  0xf3, 0xab, 0xe7, 0xcf, 0x9f, 0x3e, 0x7c, 0xf9, 0xf3, 0xe7, 0xc7, 0xfc, 0xea, 0xf9, 0xf3, 0xe7,
  0xcf, 0x9f, 0x3e, 0x7c, 0xf9, 0xf1, 0xff, 0x3a, 0xbe, 0x7c, 0xf9, 0xf3, 0xe7, 0xcf, 0x9f, 0x3e,
  0x7c, 0x7f, 0xce, 0xaf, 0x9f, 0x3e, 0x7c, 0xf9, 0xf3, 0xe7, 0xcf, 0x9f, 0x1f, 0xf3, 0xab, 0xe7,
  0xcf, 0x9f, 0x3e, 0x7c, 0xf9, 0xf3, 0xe7, 0xc7, 0xfc, 0xea, 0x00, 0x00, 0x00, 0x36, 0xb5, 0xad,
  0x6b, 0x5a, 0xd7, 0xc0, 0x00, 0x01, 0xb5, 0xad, 0x6b, 0x5a, 0xd7, 0xc0, 0x00, 0x01, 0xb5, 0xad,
  0x6b, 0x5a, 0xd7, 0xc0, 0x00, 0x01, 0xb5, 0xad, 0x6b, 0x5a, 0xd6, 0xbe, 0x00, 0x00, 0x0d, 0xad,
  0x6b, 0x5a, 0xd6, 0xbe, 0x00, 0x00, 0x0c, 0x00, 0x00, 0x00, 0x1b, 0x5a, 0xd6, 0xb5, 0xad, 0x6b,
  0xe0, 0x00, 0x00, 0xda, 0xd6, 0xb5, 0xad, 0x6b, 0xe0, 0x00, 0x00, 0xda, 0xd6, 0xb5, 0xad, 0x6b,
  0xe0, 0x00, 0x00, 0xda, 0xd6, 0xb5, 0xad, 0x6b, 0x5f, 0x00, 0x00, 0x06, 0xd6, 0xb5, 0xad, 0x6b,
  0x5f, 0x00, 0x00, 0x06, 0x00, 0x00, 0x00, 0x0d, 0xad, 0x6b, 0x5a, 0xd6, 0xb5, 0xf0, 0x00, 0x00,
  0x6d, 0x6b, 0x5a, 0xd6, 0xb5, 0xf0, 0x00, 0x00, 0x6d, 0x6b, 0x5a, 0xd6, 0xb5, 0xf0, 0x00, 0x00,
  0x6d, 0x6b, 0x5a, 0xd6, 0xb5, 0xaf, 0x80, 0x00, 0x03, 0x6b, 0x5a, 0xd6, 0xb5, 0xaf, 0x80, 0x00,
  0x03, 0x00, 0x00, 0x00, 0x06, 0xd6, 0xb5, 0xad, 0x6b, 0x5a, 0xf8, 0x00, 0x00, 0x36, 0xb5, 0xad,
  0x6b, 0x5a, 0xf8, 0x00, 0x00, 0x36, 0xb5, 0xad, 0x6b, 0x5a, 0xf8, 0x00, 0x00, 0x36, 0xb5, 0xad,
  0x6b, 0x5a, 0xd7, 0xc0, 0x00, 0x01, 0xb5, 0xad, 0x6b, 0x5a, 0xd7, 0xc0, 0x00, 0x01, 0x80, 0x00,
  0x00, 0x03, 0x6b, 0x5a, 0xd6, 0xb5, 0xad, 0x7c, 0x00, 0x00, 0x1b, 0x5a, 0xd6, 0xb5, 0xad, 0x7c,
  0x00, 0x00, 0x1b, 0x5a, 0xd6, 0xb5, 0xad, 0x7c, 0x00, 0x00, 0x1b, 0x5a, 0xd6, 0xb5, 0xad, 0x6b,
  0xe0, 0x00, 0x00, 0xda, 0xd6, 0xb5, 0xad, 0x6b, 0xe0, 0x00, 0x00, 0xc0, 0x00, 0x00, 0x01, 0xb5,
  0xad, 0x6b, 0x5a, 0xd6, 0xbe, 0x00, 0x00, 0x0d, 0xad, 0x6b, 0x5a, 0xd6, 0xbe, 0x00, 0x00, 0x0d,
  0xad, 0x6b, 0x5a, 0xd6, 0xbe, 0x00, 0x00, 0x0d, 0xad, 0x6b, 0x5a, 0xd6, 0xb5, 0xf0, 0x00, 0x00,
  0x6d, 0x6b, 0x5a, 0xd6, 0xb5, 0xf0, 0x00, 0x00, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00, 0x68, 0x92,
};

static guint
gst_adecswitch_bits (const guint8 * data, guint * at, guint count)
{
  guint value = 0;

  for (; count > 0; count--, ++*at)
    value = value << 1 | (data[*at / 8] >> (7 - *at % 8) & 1);
  return value;
}

/* TRUE when @buffer is the dependent frame of a DD+ track, and whether it says that it
 * has Atmos objects. The fields are the ones FFmpeg's ff_eac3_parse_header reads. */
static gboolean
gst_adecswitch_dependent_frame (GstBuffer * buffer, gboolean * atmos)
{
#define BITS(count) gst_adecswitch_bits (data, &at, count)
  guint8 data[24];              /* the fields end within 20 bytes */
  guint at = 32, rate, acmod, lfe;

  if (gst_buffer_extract (buffer, 0, data, sizeof data) < sizeof data
      || data[0] != 0x0b || data[1] != 0x77 || data[2] >> 6 != 1 || data[5] >> 3 <= 10)
    return FALSE;
  rate = BITS (2);
  BITS (2);
  acmod = BITS (3);
  lfe = BITS (1);
  BITS (5);
  for (guint i = 0; i < (acmod == 0 ? 2 : 1); i++) {
    BITS (5);
    if (BITS (1))
      BITS (8);
  }
  if (BITS (1))                 /* channel map */
    BITS (16);
  if (BITS (1)) {               /* mix levels */
    if (acmod > 2)
      BITS (acmod & 1 ? 8 : 2);
    if (acmod & 4)
      BITS (6);
    if (lfe && BITS (1))
      BITS (5);
  }
  if (BITS (1)) {               /* about the recording */
    BITS (5);
    if (acmod == 2)
      BITS (4);
    if (acmod >= 6)
      BITS (2);
    for (guint i = 0; i < (acmod == 0 ? 2 : 1); i++)
      if (BITS (1))
        BITS (8);
    if (rate != 3)
      BITS (1);
  }
  *atmos = BITS (1) && (BITS (6), BITS (7), BITS (1));  /* additional information */
  return TRUE;
#undef BITS
}

/* A receiver on HDMI, alone or with the TV's speakers. */
static gboolean
gst_adecswitch_arc (void)
{
  gchar output[64], mode[64];

  return gst_adecswitch_output (output, mode) && g_str_has_suffix (output, "external_arc");
}

/* LG sends the segment after the caps, so the restarted decoder gets it again. */
static void
gst_adecswitch_lg_restart (GstAdecSwitch * self, GstPad * pad)
{
  GstCaps *caps = gst_pad_get_current_caps (pad);
  GstEvent *segment = gst_pad_get_sticky_event (pad, GST_EVENT_SEGMENT, 0);
  gchar *format = g_strdup_printf ("ddp%d", self->lg_unit);

  caps = gst_caps_make_writable (caps);
  gst_caps_set_simple (caps, "stream-format", G_TYPE_STRING, format, NULL);
  gst_pad_send_event (pad, gst_event_new_caps (caps));
  if (segment != NULL)
    gst_pad_send_event (pad, segment);
  g_atomic_int_set (&self->lg_look, LG_LOOK_NO);        /* we are at it */
  gst_caps_unref (caps);
  g_free (format);
}

/* A track or what comes after a flush started with an AC-3 frame, which is in `lg_core`
 * with a receiver. @next is the frame after it, or NULL when there is none. */
static void
gst_adecswitch_lg_first_frame (GstAdecSwitch * self, GstPad * pad, GstBuffer * next)
{
  GstBuffer *core = g_steal_pointer (&self->lg_core);
  gboolean atmos = FALSE, ddp = next != NULL && gst_adecswitch_dependent_frame (next, &atmos);
  gint started = g_atomic_int_get (&self->lg_started);
  guint8 head[7] = { 0 };
  gboolean swap;

  g_atomic_int_set (&self->lg_look, LG_LOOK_NO);
  if (core != NULL)
    gst_buffer_extract (core, 0, head, sizeof head);
  /* Our silent frame is 48 kHz and 5.1, as the AC-3 of a Blu-ray. */
  swap = ddp && !atmos && head[0] != 0 && head[4] >> 6 == 0 && (head[6] & 0xe1) == 0xe1;
  if (core != NULL && ((swap && started == LG_ON_AC3) || (!ddp && started == LG_ON_SILENCE))) {
    gst_adecswitch_lg_restart (self, pad);
    started = g_atomic_int_get (&self->lg_started);
  }
  if (swap && started == LG_FRESH) {
    GstBuffer *silence = gst_buffer_new_allocate (NULL, sizeof eac3_silence_51, NULL);

    gst_buffer_fill (silence, 0, eac3_silence_51, sizeof eac3_silence_51);
    gst_buffer_copy_into (silence, core, GST_BUFFER_COPY_FLAGS | GST_BUFFER_COPY_TIMESTAMPS, 0, -1);
    gst_buffer_unref (core);
    core = silence;
    started = LG_ON_SILENCE;
    gst_adecswitch_note ("Dolby Digital Plus with an AC-3 core: LG's decoder starts on a silent DD+ frame");
  } else if (atmos && started != LG_ON_SILENCE) {
    started = LG_ON_DDP;
  } else if (started == LG_FRESH) {
    started = LG_ON_AC3;
  }
  /* AC-3 bursts with a DD+ label are the clicks. With LG's own label a receiver gets
   * stereo, so that one stays when there may be a receiver. */
  if (ddp && !atmos && started == LG_ON_AC3) {
    gchar output[64], mode[64];

    if (core != NULL || !gst_adecswitch_output (output, mode))
      g_atomic_int_set (&self->ddp_frames, FALSE);
  }
  g_atomic_int_set (&self->lg_started, started);
  if (core != NULL)
    gst_pad_chain (pad, core);
}

/* Everything on its way into LG's element. */
static GstPadProbeReturn
gst_adecswitch_lg_input (GstPad * pad, GstPadProbeInfo * info, gpointer user_data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (user_data);
  gint look = g_atomic_int_get (&self->lg_look);
  GstBuffer *buffer;
  guint8 head[6];

  if (!(GST_PAD_PROBE_INFO_TYPE (info) & GST_PAD_PROBE_TYPE_BUFFER)) {
    switch (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info))) {
      case GST_EVENT_FLUSH_STOP:
        gst_clear_buffer (&self->lg_core);
        g_atomic_int_set (&self->lg_started, LG_FRESH);
        g_atomic_int_set (&self->lg_look, LG_LOOK_FIRST);
        break;
      case GST_EVENT_STREAM_START:
      case GST_EVENT_CAPS:
      case GST_EVENT_SEGMENT:
      case GST_EVENT_GAP:
      case GST_EVENT_EOS:
        if (look == LG_LOOK_NEXT)
          gst_adecswitch_lg_first_frame (self, pad, NULL);
        if (GST_EVENT_TYPE (GST_PAD_PROBE_INFO_EVENT (info)) == GST_EVENT_STREAM_START)
          g_atomic_int_set (&self->lg_look, LG_LOOK_FIRST);
        break;
      default:
        break;
    }
    return GST_PAD_PROBE_OK;
  }
  buffer = GST_PAD_PROBE_INFO_BUFFER (info);
  if (look == LG_LOOK_NEXT)
    gst_adecswitch_lg_first_frame (self, pad, buffer);
  if (look != LG_LOOK_FIRST || g_atomic_int_get (&self->lg_truehd)
      || gst_buffer_extract (buffer, 0, head, sizeof head) < sizeof head
      || head[0] != 0x0b || head[1] != 0x77)
    return GST_PAD_PROBE_OK;
  if (head[5] >> 3 > 10) {
    if (head[2] >> 6 == 1)      /* the rest of a unit whose start is gone */
      return GST_PAD_PROBE_OK;
    g_atomic_int_compare_and_exchange (&self->lg_started, LG_FRESH, LG_ON_DDP);
    g_atomic_int_set (&self->lg_look, LG_LOOK_NO);
    return GST_PAD_PROBE_OK;
  }
  g_atomic_int_set (&self->lg_look, LG_LOOK_NEXT);
  if (!gst_adecswitch_arc ())
    return GST_PAD_PROBE_OK;
  self->lg_core = buffer;
  GST_PAD_PROBE_INFO_FLOW_RETURN (info) = GST_FLOW_OK;
  return GST_PAD_PROBE_HANDLED;
}

static void
gst_adecswitch_lg_element_added (GstBin * decproxy, GstElement * element, gpointer user_data)
{
  GstPad *pad;
  (void) decproxy;

  if (g_strcmp0 (G_OBJECT_TYPE_NAME (element), "GstLgAudioDecAc3")
      || (pad = gst_element_get_static_pad (element, "src")) == NULL)
    return;
  gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH
      | GST_PAD_PROBE_TYPE_BUFFER, gst_adecswitch_lg_probe, user_data, NULL);
  gst_object_unref (pad);
  pad = gst_element_get_static_pad (element, "sink");
  if (pad != NULL)
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH
        | GST_PAD_PROBE_TYPE_BUFFER, gst_adecswitch_lg_input, user_data, NULL);
  if (pad != NULL && gst_adecswitch_lg_decoder () != NULL && GST_PAD_EVENTFUNC (pad) != NULL
      && GST_PAD_EVENTFULLFUNC (pad) == NULL && pad->eventdata == NULL) {
    LgSink *lg = g_new (LgSink, 1);

    lg->self = GST_ADECSWITCH (user_data);
    lg->event = GST_PAD_EVENTFUNC (pad);
    gst_pad_set_event_full_function_full (pad, gst_adecswitch_lg_event, lg, g_free);
    gst_pad_add_probe (pad, GST_PAD_PROBE_TYPE_BUFFER, gst_adecswitch_lg_fed, user_data, NULL);
  }
  gst_clear_object (&pad);
}

/* What LG's decoder is told about the track: E-AC-3, with a stream-format that
 * no Dolby track has and that changes with every track, because LG's element
 * restarts its decoder only when that, the rate or the channels change. It
 * refuses more than 6 channels (lgadec_select_codec). */
static GstCaps *
gst_adecswitch_lg_caps (GstAdecSwitch * self)
{
  gchar *format = g_strdup_printf ("mat%d", self->lg_unit);
  GstCaps *caps = gst_caps_new_simple ("audio/x-eac3", "framed", G_TYPE_BOOLEAN, TRUE,
      "rate", G_TYPE_INT, 48000, "channels", G_TYPE_INT, 6,
      "stream-format", G_TYPE_STRING, format, NULL);

  g_free (format);
  return caps;
}

static GstEvent *
gst_adecswitch_lg_caps_event (GstAdecSwitch * self, GstEvent * event)
{
  GstCaps *caps = gst_adecswitch_lg_caps (self);
  GstEvent *ours = gst_event_new_caps (caps);

  gst_event_set_seqnum (ours, gst_event_get_seqnum (event));
  gst_caps_unref (caps);
  return ours;
}

/* The inner decoder asks what we send it. By default the question goes on to the
 * demuxer, which says TrueHD, and decproxy then can't link LG's Dolby decoder
 * when the player grants it after the track's caps: the film never starts. */
static gboolean
gst_adecswitch_inner_query (GstPad * pad, GstObject * parent, GstQuery * query)
{
  GstPad *ghost = GST_PAD (gst_proxy_pad_get_internal (GST_PROXY_PAD (pad)));
  GstElement *self = ghost != NULL ? gst_pad_get_parent_element (ghost) : NULL;
  gboolean ours = self != NULL && GST_QUERY_TYPE (query) == GST_QUERY_CAPS
      && g_atomic_int_get (&GST_ADECSWITCH (self)->lg_truehd);

  if (ours) {
    GstCaps *filter, *caps = gst_adecswitch_lg_caps (GST_ADECSWITCH (self)), *res;

    gst_query_parse_caps (query, &filter);
    res = filter != NULL ? gst_caps_intersect (filter, caps) : gst_caps_ref (caps);
    gst_query_set_caps_result (query, res);
    gst_caps_unref (res);
    gst_caps_unref (caps);
  }
  gst_clear_object (&self);
  gst_clear_object (&ghost);
  return ours || gst_pad_query_default (pad, parent, query);
}

static void
gst_adecswitch_lg_reset (GstAdecSwitch * self)
{
  if (self->mat == NULL)
    return;
  truehd_mat_reset (self->mat);
  g_byte_array_set_size (self->mat_rest, 0);
  g_mutex_lock (&self->lock);
  self->lg_in = self->lg_sent;  /* what an unfinished frame held is lost */
  g_mutex_unlock (&self->lock);
  self->mat_next = GST_CLOCK_TIME_NONE;
  self->mat_discont = TRUE;
}

/* One MAT frame to LG's decoder. */
static int
gst_adecswitch_lg_push (void *user, const uint8_t * frame, uint64_t pts)
{
  GstAdecSwitch *self = user;
  GstBuffer *buffer = gst_buffer_new_allocate (NULL, TRUEHD_MAT_SIZE, NULL);

  gst_buffer_fill (buffer, 0, frame, TRUEHD_MAT_SIZE);
  GST_BUFFER_PTS (buffer) = GST_CLOCK_TIME_IS_VALID (pts) ? pts : self->mat_next;
  GST_BUFFER_DURATION (buffer) = TRUEHD_MAT_TIME;
  if (GST_BUFFER_PTS_IS_VALID (buffer))
    self->mat_next = GST_BUFFER_PTS (buffer) + TRUEHD_MAT_TIME;
  if (self->mat_discont)
    GST_BUFFER_FLAG_SET (buffer, GST_BUFFER_FLAG_DISCONT);
  self->mat_discont = FALSE;
  g_mutex_lock (&self->lock);
  self->lg_sent = self->lg_in;
  g_mutex_unlock (&self->lock);
  return gst_pad_push (self->mat_pad, buffer);
}

/* Packs a TrueHD buffer. FALSE when the stream isn't one LG's decoder takes. */
static gboolean
gst_adecswitch_lg_feed (GstAdecSwitch * self, GstBuffer * buffer, GstFlowReturn * flow)
{
  GstClockTime pts = GST_BUFFER_PTS (buffer), unit_pts;
  const guint8 *data;
  gsize size, at = 0, joined;
  GstMapInfo map;
  gboolean ok = TRUE;

  if (GST_BUFFER_IS_DISCONT (buffer) && self->mat->synced)
    gst_adecswitch_lg_reset (self);
  if (!gst_buffer_map (buffer, &map, GST_MAP_READ)) {
    *flow = GST_FLOW_ERROR;
    return TRUE;
  }
  data = map.data;
  size = map.size;
  unit_pts = pts;
  joined = self->mat_rest->len;
  if (joined != 0) {
    unit_pts = self->mat_rest_pts;
    g_byte_array_append (self->mat_rest, map.data, map.size);
    data = self->mat_rest->data;
    size = self->mat_rest->len;
  }
  self->mat_pad = GST_PAD (gst_proxy_pad_get_internal (GST_PROXY_PAD (self->sinkpad)));
  *flow = GST_FLOW_OK;
  while (ok && *flow == GST_FLOW_OK && size - at >= 10) {
    guint32 n;
    gint samples;

    if (!self->mat->synced && truehd_mat_major_sync (data + at, size - at) == 0) {
      at++;                     /* before the first major sync, or lost */
      continue;
    }
    n = truehd_mat_unit_size (data + at, size - at);
    if (n == 0) {
      if (((data[at] & 0x0f) << 8 | data[at + 1]) >= 5)
        break;                  /* the end comes with the next buffer */
      self->mat->synced = FALSE;
      at++;
      continue;
    }
    samples = truehd_mat_major_sync (data + at, n);
    if (samples != 0 && samples != 40) {
      ok = FALSE;               /* 96 kHz, 192 kHz or the 44.1 kHz family */
      break;
    }
    *flow = truehd_mat_add (self->mat, data + at, n, unit_pts, gst_adecswitch_lg_push, self);
    gst_adecswitch_lg_clock_in (self, unit_pts);
    at += n;
    if (joined != 0 && at >= joined) {
      unit_pts = pts;
      joined = 0;
    } else if (GST_CLOCK_TIME_IS_VALID (unit_pts))
      unit_pts += GST_SECOND / 1200;
  }
  gst_clear_object (&self->mat_pad);
  if (self->mat_rest->len != 0) {
    g_byte_array_remove_range (self->mat_rest, 0, at);
  } else if (at < size) {
    g_byte_array_append (self->mat_rest, data + at, size - at);
  }
  self->mat_rest_pts = unit_pts;
  gst_buffer_unmap (buffer, &map);
  return ok;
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
    /* No flush reached it, so its LG element may keep the next segment. */
    g_mutex_lock (&self->lock);
    self->lg_flushed = TRUE;
    g_mutex_unlock (&self->lock);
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
  if (is_hw && GST_IS_BIN (decoder))
    g_signal_connect_object (decoder, "element-added",
        G_CALLBACK (gst_adecswitch_lg_element_added), self, 0);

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
      gst_adecswitch_lg_silence (self, old_decoder);
      self->parked_hw = old_decoder;
      GST_INFO_OBJECT (self, "parking %s instead of tearing it down",
          GST_OBJECT_NAME (old_decoder));
    }
  }

  return GST_PAD_PROBE_OK;
}

/* Back to avdec_truehd, before the next buffer goes in. The new decoder must
 * see the track's own caps, not the ones LG's decoder was given. */
static GstPadProbeReturn
gst_adecswitch_lg_give_up (GstAdecSwitch * self)
{
  GstPadProbeReturn ret;
  GstPad *inner;

  g_atomic_int_set (&self->lg_truehd, FALSE);
  g_atomic_int_set (&self->lg_failed, FALSE);
  ret = gst_adecswitch_plug (self, "avdec_truehd", self->caps);
  if (ret != GST_PAD_PROBE_OK)
    return ret;
  inner = GST_PAD (gst_proxy_pad_get_internal (GST_PROXY_PAD (self->sinkpad)));
  gst_pad_push_event (inner, gst_event_new_caps (self->caps));
  gst_object_unref (inner);
  return GST_PAD_PROBE_OK;
}

/* decodebin3 replaces its decoder when the new track is one we don't take, such as
 * AAC, or the last one was. A jump in that moment starts its flush in the old decoder
 * and ends it in the new one, where the end is lost: we have nothing inside yet, and
 * LG's decproxy keeps a flush-stop that comes before its first buffer. LG's sink then
 * waited for ever and the film hung (C5, a jump within 30 ms of the switch). */
static void
gst_adecswitch_end_flush (GstAdecSwitch * self, GstPad * peer)
{
  GST_INFO_OBJECT (self, "ending the flush of the decoder %s us",
      g_atomic_int_get (&self->flushing) ? "after" : "before");
  gst_pad_send_event (peer, gst_event_new_flush_stop (TRUE));
}

static gboolean
gst_adecswitch_waits_for_flush_stop (GstPad * peer)
{
  return GST_PAD_IS_ACTIVE (peer) && GST_PAD_IS_FLUSHING (peer);
}

/* decodebin3 removes us. */
static void
gst_adecswitch_src_unlinked (GstPad * pad, GstPad * peer, gpointer user_data)
{
  GstAdecSwitch *self = GST_ADECSWITCH (user_data);
  (void) pad;

  if (g_atomic_int_get (&self->flushing) && gst_adecswitch_waits_for_flush_stop (peer))
    gst_adecswitch_end_flush (self, peer);
}

/* Before @event goes on. Anything serialized means that the flush is over above us. */
static void
gst_adecswitch_track_flush (GstAdecSwitch * self, GstEvent * event)
{
  GstPad *peer;

  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_START) {
    g_atomic_int_set (&self->flushing, TRUE);
    return;
  }
  if (!GST_EVENT_IS_SERIALIZED (event))
    return;
  peer = gst_pad_get_peer (self->srcpad);
  /* In this order: a flush that starts right now sets ours first. */
  if (peer != NULL && gst_adecswitch_waits_for_flush_stop (peer)
      && !g_atomic_int_get (&self->flushing)) {
    GstPad *inner = GST_PAD (gst_proxy_pad_get_internal (GST_PROXY_PAD (self->srcpad)));

    gst_adecswitch_end_flush (self, inner);
    gst_object_unref (inner);
  }
  gst_clear_object (&peer);
  if (GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP)
    g_atomic_int_set (&self->flushing, FALSE);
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
    if (g_atomic_int_get (&self->lg_truehd)) {
      GstBuffer *buffer = GST_PAD_PROBE_INFO_BUFFER (info);
      GstFlowReturn flow = GST_FLOW_OK;

      if (g_atomic_int_get (&self->lg_failed)
          || !gst_adecswitch_lg_feed (self, buffer, &flow))
        return gst_adecswitch_lg_give_up (self);
      GST_PAD_PROBE_INFO_FLOW_RETURN (info) = flow;
      gst_buffer_unref (buffer);
      return GST_PAD_PROBE_HANDLED;
    }
    if (self->ddp_look > 0) {
      self->ddp_look--;
      if (gst_adecswitch_has_ddp_frame (GST_PAD_PROBE_INFO_BUFFER (info))) {
        self->ddp_look = 0;
        g_atomic_int_set (&self->ddp_frames, TRUE);
      }
    }
    return GST_PAD_PROBE_OK;
  }
  GstEvent *event = GST_PAD_PROBE_INFO_EVENT (info);
  gst_adecswitch_track_flush (self, event);
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    g_atomic_int_inc (&self->label_serial);
    self->lg_unit++;
  }
  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START
      || GST_EVENT_TYPE (event) == GST_EVENT_FLUSH_STOP)
    gst_adecswitch_lg_reset (self);
  if (GST_EVENT_TYPE (event) != GST_EVENT_CAPS)
    return GST_PAD_PROBE_OK;
  gst_event_parse_caps (event, &caps);
  factory = gst_adecswitch_factory_for_caps (caps);
  gint serial = g_atomic_int_add (&self->label_serial, 1) + 1;

  g_atomic_int_set (&self->ddp_frames, FALSE);
  self->ddp_look = DDP_LOOK_BUFFERS;
  gboolean lg_truehd = !g_strcmp0 (factory, DECPROXY_FACTORY)
      && gst_structure_has_name (gst_caps_get_structure (caps, 0), "audio/x-true-hd");

  if (!g_strcmp0 (factory, DECPROXY_FACTORY) && (!lg_truehd || gst_adecswitch_lg_receiver ()))
    gst_adecswitch_check_label (self, serial,
        (AudioLabel) { AUDIO_CODEC_AC3, ATMOS_PRESENT },
        (AudioLabel) { AUDIO_CODEC_EAC3, ATMOS_PRESENT });
  if (self->caps && gst_caps_is_equal (self->caps, caps)
      && (!g_strcmp0 (factory, "truehdmat") || lg_truehd)
      && !g_strcmp0 (self->decoder_factory, "avdec_truehd")) {
    factory = "avdec_truehd";
    lg_truehd = FALSE;
  }
  self->truehd_fallback = FALSE;
  /* A decproxy keeps the LG decoder it picked first, and LG's one for DTS takes nothing
   * else: a switch from DTS to AC-3 ended the film with an error (QEMU). */
  gboolean other = self->caps != NULL && !g_strcmp0 (factory, DECPROXY_FACTORY)
      && gst_adecswitch_is_dts (self->caps) != gst_adecswitch_is_dts (caps);
  gst_caps_replace (&self->caps, caps);
  if (lg_truehd) {
    if (self->mat == NULL) {
      self->mat = g_new (TruehdMat, 1);
      self->mat_rest = g_byte_array_new ();
      self->lg_marks = g_array_new (FALSE, FALSE, sizeof (LgMark));
    }
    if (!g_atomic_int_get (&self->lg_truehd))
      gst_adecswitch_lg_reset (self);
    GST_PAD_PROBE_INFO_DATA (info) = gst_adecswitch_lg_caps_event (self, event);
    gst_event_unref (event);
    caps = self->caps;
  }
  g_atomic_int_set (&self->lg_failed, FALSE);
  g_atomic_int_set (&self->lg_truehd, lg_truehd);
  if (!factory || (self->decoder && !other && !g_strcmp0 (self->decoder_factory, factory)))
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
  if (transition == GST_STATE_CHANGE_PAUSED_TO_READY) {
    gst_adecswitch_wait_sw_teardown (self);
    gst_clear_buffer (&self->lg_core);
  }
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

  g_free (self->mat);
  if (self->mat_rest != NULL)
    g_byte_array_unref (self->mat_rest);
  if (self->lg_marks != NULL)
    g_array_unref (self->lg_marks);
  gst_clear_event (&self->lg_segment_kept);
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
  GstPad *inner;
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
  inner = GST_PAD (gst_proxy_pad_get_internal (GST_PROXY_PAD (self->sinkpad)));
  gst_pad_set_query_function (inner, gst_adecswitch_inner_query);
  gst_object_unref (inner);
  gst_pad_add_probe (self->sinkpad,
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_EVENT_FLUSH
      | GST_PAD_PROBE_TYPE_BUFFER, gst_adecswitch_sink_event_probe, self, NULL);
  gst_element_add_pad (GST_ELEMENT_CAST (self), self->sinkpad);

  tmpl = gst_static_pad_template_get (&src_template);
  self->srcpad = gst_ghost_pad_new_no_target_from_template ("src", tmpl);
  gst_object_unref (tmpl);
  gst_pad_add_probe (self->srcpad, GST_PAD_PROBE_TYPE_EVENT_UPSTREAM,
      gst_adecswitch_src_event_probe, self, NULL);
  gst_pad_add_probe (self->srcpad,
      GST_PAD_PROBE_TYPE_EVENT_DOWNSTREAM | GST_PAD_PROBE_TYPE_BUFFER,
      gst_adecswitch_multich_probe, self, NULL);
  g_signal_connect (self->srcpad, "unlinked", G_CALLBACK (gst_adecswitch_src_unlinked), self);
  gst_element_add_pad (GST_ELEMENT_CAST (self), self->srcpad);
}

static gboolean
plugin_init (GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT (adecswitch_debug, "adecswitch", 0,
      "audio decoder-switching bin");
  luna_call_start ();

  return gst_element_register (plugin, "adecswitch", ADECSWITCH_RANK,
      GST_TYPE_ADECSWITCH);
}

GST_PLUGIN_DEFINE (GST_VERSION_MAJOR,
    GST_VERSION_MINOR,
    adecswitch,
    "Audio decoder-switching bin (keeps Dolby on the DSP across track switches)",
    plugin_init, VERSION, "LGPL", GST_PACKAGE_NAME, GST_PACKAGE_ORIGIN)
