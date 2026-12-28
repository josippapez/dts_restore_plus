/* dtsdec for Realtek webOS 5 TVs (GStreamer 1.14.4, ALSA card "Mars"), first
 * reported on a 55NANO916NA: gstdtsdec116.c with a gate in front of passthrough.
 *
 * LGPL, like gstdtsdec116.c, which is included unchanged: this file only adds a
 * subclass, so the C1 plugin's source and binary stay what C1 testers ran.
 *
 * Why a gate. On each new film LG's audio service sets a gain on the decoder input
 * and on the ARC output (measured on that TV: -3 dB and +3 dB). A bitstream only
 * survives at 0 dB, so until both are put back the receiver plays loud noise. The
 * gains belong to root and the player isn't root, so the boot script's watcher sets
 * them. This side:
 *
 *   - writes its decision with an id: "<epoch> passthrough <why> #<pid>.<us>";
 *   - sends silence of the same size and format instead of the bitstream until the
 *     watcher answers "<its pid> <id>" in gains-ok, and for MIN_SILENCE at least:
 *     LG sets its gains a moment after the sound starts. That is counted in sound,
 *     not on a clock, because a player that is loaded but paused fills its sink;
 *   - decodes to stereo if no answer comes, or once the answer is withdrawn;
 *   - passes DTS to an ARC or eARC receiver only. What LG does to the optical output
 *     on these TVs isn't known.
 */

#include <gst/gst.h>

GType gst_dtsdec_gated_get_type (void);
#define gst_element_register(plugin, name, rank, type) \
  gst_element_register (plugin, name, rank, gst_dtsdec_gated_get_type ())
#include "gstdtsdec116.c"

#define DTSC1_GAINS_OK DTSC1_RUN_DIR "/gains-ok"
#define MIN_SILENCE (48000 * 3 / 2)     /* samples */
#define MAX_SILENCE (48000 * 4)
#define MAX_WAIT (4 * G_USEC_PER_SEC)

typedef struct
{
  GstDtsDec dts;

  gchar id[48];
  gboolean open;                /* the bitstream may go out */
  gint64 since, checked;        /* monotonic: the decision, the last look at gains-ok */
  gint silent;                  /* samples of silence sent */
} GstDtsDecGated;

typedef struct
{
  GstDtsDecClass parent_class;
} GstDtsDecGatedClass;

G_DEFINE_TYPE (GstDtsDecGated, gst_dtsdec_gated, gst_dtsdec_get_type ());

/* The boot script creates the file writable for the player, which can't write to
 * the directory. */
static void
gated_record (GstDtsDecGated * self, const gchar * what, const gchar * why)
{
  FILE *f = fopen (DTSC1_LAST, "w");

  GST_INFO_OBJECT (self, "%s (%s) #%s", what, why, self->id);
  if (!f)
    return;
  fprintf (f, "%" G_GINT64_FORMAT " %s %s #%s\n",
      g_get_real_time () / G_USEC_PER_SEC, what, why, self->id);
  fclose (f);
}

/* Why the base class decodes: it keeps its own reason to itself. */
static void
gated_record_decode (GstDtsDecGated * self, const gchar * otherwise)
{
  gchar why[160];

  if (dtsc1_effective_mode (&self->dts) == DTSDEC_OUTPUT_DECODE)
    g_strlcpy (why, "decode forced", sizeof why);
  else if (access (DTSC1_PT_FLAG, F_OK) != 0)
    g_strlcpy (why, "passthrough not enabled", sizeof why);
  else if (dtsc1_receiver_live (why, sizeof why))
    g_strlcpy (why, otherwise, sizeof why);
  gated_record (self, "decode", why);
}

static gboolean
gated_arc (void)
{
  char output[64];
  gboolean arc = FALSE;
  FILE *f = fopen (DTSC1_SOUND_OUTPUT, "r");

  if (f) {
    arc = fscanf (f, "%*d %63s", output) == 1 && !strcmp (output, "external_arc");
    fclose (f);
  }
  return arc;
}

/* The watcher holds both gains at 0 dB for this stream, and is still running. */
static gboolean
gated_held (GstDtsDecGated * self)
{
  long pid = 0;
  char id[48] = "", proc[64];
  FILE *f = fopen (DTSC1_GAINS_OK, "r");

  if (!f)
    return FALSE;
  if (fscanf (f, "%ld %47s", &pid, id) != 2)
    pid = 0;
  fclose (f);
  snprintf (proc, sizeof proc, "/proc/%ld", pid);
  return pid > 0 && !strcmp (id, self->id) && access (proc, F_OK) == 0;
}

static void
gated_decode (GstDtsDecGated * self, const gchar * why)
{
  self->dts.passthrough = FALSE;
  gated_record (self, "decode", why);
}

static void
gated_decide (GstDtsDecGated * self, GstBuffer * buffer)
{
  GstDtsDec *dts = &self->dts;
  GstMapInfo map;

  g_snprintf (self->id, sizeof self->id, "%ld.%" G_GINT64_FORMAT,
      (long) getpid (), g_get_monotonic_time ());
  self->open = FALSE;
  self->since = self->checked = g_get_monotonic_time ();
  self->silent = 0;

  if (!gst_buffer_map (buffer, &map, GST_MAP_READ))
    return;
  gst_dtsdec_decide (dts, map.data, map.size);
  gst_buffer_unmap (buffer, &map);
  if (!dts->passthrough)
    gated_record_decode (self, "not a 16-bit 48 kHz DTS core");
  else if (!dts->pt_auto)
    self->open = TRUE;          /* forced, for tests */
  else if (!gated_arc ())
    gated_decode (self, "only ARC and eARC on this TV");
  else
    gated_record (self, "passthrough", "external_arc, passThrough");
}

static GstFlowReturn
gated_silence (GstDtsDecGated * self)
{
  GstAudioDecoder *bdec = GST_AUDIO_DECODER (self);
  GstBuffer *outbuf =
      gst_audio_decoder_allocate_output_buffer (bdec, self->dts.pt_period);

  if (!outbuf)
    return GST_FLOW_ERROR;
  gst_buffer_memset (outbuf, 0, 0, self->dts.pt_period);
  self->silent += self->dts.pt_period / 4;
  return gst_audio_decoder_finish_frame (bdec, outbuf, 1);
}

static GstFlowReturn
gst_dtsdec_gated_handle_frame (GstAudioDecoder * bdec, GstBuffer * buffer)
{
  GstDtsDecGated *self = (GstDtsDecGated *) bdec;
  GstDtsDec *dts = &self->dts;
  gboolean passing;
  GstFlowReturn ret;

  if (G_UNLIKELY (!buffer))
    return GST_FLOW_OK;
  if (!dts->decided)
    gated_decide (self, buffer);

  if (dts->passthrough && dts->pt_auto) {
    gint64 now = g_get_monotonic_time ();

    if (!self->open) {
      if (gated_held (self) && self->silent >= MIN_SILENCE) {
        self->open = TRUE;
        self->checked = now;
      } else if (self->silent < MAX_SILENCE || now - self->since < MAX_WAIT) {
        return gated_silence (self);
      } else {
        gated_decode (self, "LG's gains were not confirmed at 0 dB");
      }
    } else if (now - self->checked >= G_USEC_PER_SEC) {
      self->checked = now;
      if (!gated_held (self))
        gated_decode (self, "LG's gains are no longer held at 0 dB");
      else if (!gated_arc ())
        gated_decode (self, "only ARC and eARC on this TV");
    }
  }

  passing = dts->passthrough;
  ret = GST_AUDIO_DECODER_CLASS (gst_dtsdec_gated_parent_class)->handle_frame (bdec,
      buffer);
  if (passing && !dts->passthrough)
    gated_record_decode (self, "stream changed mid-play, decoding instead");
  return ret;
}

static void
gst_dtsdec_gated_class_init (GstDtsDecGatedClass * klass)
{
  GST_AUDIO_DECODER_CLASS (klass)->handle_frame =
      GST_DEBUG_FUNCPTR (gst_dtsdec_gated_handle_frame);
}

static void
gst_dtsdec_gated_init (GstDtsDecGated * self)
{
}
