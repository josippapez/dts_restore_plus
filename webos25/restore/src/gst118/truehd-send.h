/* TrueHD as it is, Atmos included, to an eARC receiver: the part of gstpcm51dec.c that packs it
 * and hands it to LG's bypass (../lgroute.c). While that isn't possible, or stops being
 * possible, the element decodes.
 *
 * The bytes are the ones gstdtsdec.c sends on webOS 25: FFmpeg's IEC 61937 bursts, one MAT frame
 * of 20 ms in each, big-endian. LG's output takes the first byte of a sample as its high one on
 * webOS 23 too (cpy_es8 in the DSP firmware is the same code).
 * SPDX-License-Identifier: LGPL-2.1-or-later */

enum { SEND_ASK, SEND_ON, SEND_OFF };

/* Silence first, while the receiver switches: 0.5 s at 192 kHz. */
#define SEND_LEAD 96000
#define SEND_FRAME 16           /* 8 channels of 16 bits */

static void
pcm51_mux_close (GstPcm51Dec * self)
{
  avformat_free_context (self->mux);
  self->mux = NULL;
}

static gboolean
pcm51_mux_open (GstPcm51Dec * self)
{
  AVStream *stream;
  guint8 *header;
  gboolean ok;

  if (avformat_alloc_output_context2 (&self->mux, NULL, "spdif", NULL) < 0
      || !(stream = avformat_new_stream (self->mux, NULL))
      || avio_open_dyn_buf (&self->mux->pb) < 0) {
    pcm51_mux_close (self);
    return FALSE;
  }
  stream->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
  stream->codecpar->codec_id = AV_CODEC_ID_TRUEHD;
  stream->codecpar->sample_rate = 48000;
  ok = av_opt_set (self->mux->priv_data, "spdif_flags", "be", 0) >= 0
      && avformat_write_header (self->mux, NULL) >= 0;
  avio_close_dyn_buf (self->mux->pb, &header);
  av_free (header);
  self->mux->pb = NULL;
  if (!ok)
    pcm51_mux_close (self);
  return ok;
}

/* Lets go of LG's sink at once. After a failure the route stays until the decoded sound's caps
 * reach the sink: it drops the bursts that still wait there, which would be noise. */
static void
pcm51_send_stop (GstPcm51Dec * self, gint next)
{
  pcm51_mux_close (self);
  lgroute_disarm (&self->route);
  self->send = next;
}

/* Decodes from here on. The route stays until the decoded sound's caps reach the sink, see above. */
static void
pcm51_send_give_up (GstPcm51Dec * self, const gchar * why)
{
  pcm51_note ("decoding instead: %s", why);
  pcm51_mux_close (self);
  self->route.failed = TRUE;
  self->route.reason = why;
  self->send = SEND_OFF;
  self->deaf = 0;
}

/* Why this track cannot go out as it is, NULL when it can. */
static const gchar *
pcm51_send_start (GstPcm51Dec * self, const guint8 * sync)
{
  gchar pipeline[64];
  GstElement *sink = NULL;
  GstCaps *caps;
  gboolean ok;

  if ((sync[8] >> 4) > 2)
    return "its sample rate is not 48, 96 or 192 kHz";
  if (!pcm51_pipeline_id (pipeline))
    return "not in LG's player";
  if (!pcm51_mux_open (self))
    return "FFmpeg cannot pack it";
  /* From here pcm-multi-ch is the route's. */
  g_atomic_int_set (&self->mode, MODE_SEND);
  if (!lgroute_arm (&self->route)) {
    g_atomic_int_set (&self->mode, MODE_NONE);
    return "LG's output cannot take it, see lgroute.log";
  }
  g_mutex_lock (&self->lock);
  if (self->sink != NULL)
    sink = gst_object_ref (self->sink);
  g_mutex_unlock (&self->lock);
  if (sink != NULL) {
    g_mutex_lock (&owner_lock);
    g_object_set_qdata (G_OBJECT (sink), owner_quark, NULL);
    g_mutex_unlock (&owner_lock);
    gst_object_unref (sink);
  }
  caps = lgroute_carrier_caps ();
  ok = gst_audio_decoder_set_output_caps (GST_AUDIO_DECODER (self), caps);
  gst_caps_unref (caps);
  if (!ok) {
    lgroute_disarm (&self->route);
    g_atomic_int_set (&self->mode, MODE_NONE);
    return "the caps were refused";
  }
  self->lead = 0;
  self->rate = 0;               /* decoding later starts with its own caps */
  pcm51_tag (self);
  return NULL;
}

/* Takes one access unit. FALSE: decode it. */
static gboolean
pcm51_send (GstPcm51Dec * self, GstBuffer * input, GstFlowReturn * result)
{
  GstMapInfo map;
  GstBuffer *output;
  AVPacket packet = { 0 };
  guint8 *burst = NULL;
  gint size, ret;

  if (self->send == SEND_ON && self->route.failed)
    pcm51_send_give_up (self, self->route.reason);
  if (self->send == SEND_ASK && access (LGROUTE_HD, F_OK) != 0) {
    pcm51_note ("not sent to the receiver: the switch is off");
    self->send = SEND_OFF;
  }
  if (self->send == SEND_OFF || !gst_buffer_map (input, &map, GST_MAP_READ))
    return FALSE;
  if (self->send == SEND_ASK) {
    const gchar *why = map.size < 10 || GST_READ_UINT32_BE (map.data + 4) != MLP_SYNC_TRUEHD
        ? "it does not start with TrueHD" : pcm51_send_start (self, map.data);

    if (why != NULL) {
      pcm51_note ("not sent to the receiver: %s", why);
      pcm51_mux_close (self);
      self->send = SEND_OFF;
      gst_buffer_unmap (input, &map);
      return FALSE;
    }
    pcm51_note ("sending TrueHD to the receiver");
    self->send = SEND_ON;
  }

  *result = GST_FLOW_OK;
  if ((self->mux == NULL && !pcm51_mux_open (self)) || avio_open_dyn_buf (&self->mux->pb) < 0) {
    gst_buffer_unmap (input, &map);
    pcm51_send_give_up (self, "FFmpeg cannot pack it any more");
    return FALSE;
  }
  self->pending++;
  packet.data = map.data;
  packet.size = (int) map.size;
  packet.pts = packet.dts = AV_NOPTS_VALUE;
  ret = av_write_frame (self->mux, &packet);
  size = avio_close_dyn_buf (self->mux->pb, &burst);
  self->mux->pb = NULL;
  gst_buffer_unmap (input, &map);
  if (ret < 0 || size <= 0) {
    av_free (burst);
    if (ret < 0 && ++self->deaf == PCM51_DEAF)
      pcm51_send_give_up (self, "FFmpeg cannot pack this track");
    return TRUE;
  }
  self->deaf = 0;
  output = gst_buffer_new_wrapped_full (0, burst, size, 0, size, burst, av_free);
  if (self->lead < SEND_LEAD) {
    self->lead += size / SEND_FRAME;
    gst_buffer_memset (output, 0, 0, size);
  }
  GST_BUFFER_FLAG_SET (output, LGROUTE_ES_FLAG);
  ret = self->pending;
  self->pending = 0;
  pcm51_step (self, STEP_OUTPUT);
  *result = pcm51_pushed (self,
      gst_audio_decoder_finish_frame (GST_AUDIO_DECODER (self), output, ret));
  return TRUE;
}

/* As in gstdtsdec.c: LG takes its output down after the end, so nothing may be sent past it, and
 * a replay in the same pipeline decides again. So does another track. */
static gboolean
gst_pcm51dec_sink_event (GstAudioDecoder * bdec, GstEvent * event)
{
  GstPcm51Dec *self = GST_PCM51DEC (bdec);
  gboolean eos = GST_EVENT_TYPE (event) == GST_EVENT_EOS, ret;

  if (GST_EVENT_TYPE (event) == GST_EVENT_STREAM_START) {
    const gchar *id = NULL;

    gst_event_parse_stream_start (event, &id);
    if (g_strcmp0 (self->stream_id, id)) {
      if (self->stream_id != NULL) {
        pcm51_send_stop (self, SEND_ASK);
        lgroute_init (&self->route, GST_ELEMENT (self));
      }
      g_free (self->stream_id);
      self->stream_id = g_strdup (id);
    }
  }
  ret = GST_AUDIO_DECODER_CLASS (gst_pcm51dec_parent_class)->sink_event (bdec, event);
  if (eos && self->send == SEND_ON) {
    gboolean routed = self->route.configured;

    pcm51_send_stop (self, SEND_ASK);
    self->route.replay = routed;
  }
  return ret;
}
