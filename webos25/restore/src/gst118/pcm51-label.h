/* Tells LG's audiooutputd (webOS 22-24) what this process's pipeline plays, which decides what
 * it sends to a receiver. Include after ../luna-call.h.
 * SPDX-License-Identifier: LGPL-2.1-or-later */
#ifndef PCM51_LABEL_H
#define PCM51_LABEL_H

/* This process's pipeline id, from -scom.webos.pipeline.<id>. */
static gboolean
pcm51_pipeline_id (gchar id[64])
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

/* @resource is ADEC<n>, LG's name for the decoder. TRUE when LG accepts it. Up to 2 s: never on
 * a streaming thread. */
static gboolean
pcm51_label (const gchar * pipeline, const gchar * resource, const gchar * codec, guint channels)
{
  gchar *payload = g_strdup_printf ("{\"categoryType\":\"audioInputInfo\","
      "\"requestType\":\"setAudioInputInfo\",\"activeState\":true,"
      "\"pipelineInfo\":{\"pipelineId\":\"%s\",\"streamType\":\"umimedia\","
      "\"contentType\":\"movie\",\"sourceType\":\"MEDIA\",\"resource\":\"%s\","
      "\"sourceAttribute\":\"MEDIA\",\"reset\":false,\"gameInfo\":{\"isGameMode\":false}},"
      "\"categoryInfo\":{\"codec\":\"%s\",\"channel\":%u,\"immersive\":\"none\"}}",
      pipeline, resource, codec, channels);
  gboolean accepted = luna_call ("luna://com.webos.service.audiooutput/quality/setQualityAttribute",
      payload, NULL);

  g_free (payload);
  return accepted;
}
#endif
