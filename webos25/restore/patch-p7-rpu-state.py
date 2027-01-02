#!/usr/bin/env python3
"""Normalize Dolby Vision profile 7 metadata in the copied HEVC parser."""
from pathlib import Path
import sys

root = Path(sys.argv[1])
directory = root / 'gst-plugins-bad/gst/videoparsers'
source = directory / 'gsth265parse.c'
text = source.read_text()
if 'dovi-rpu-own.h' in text:
    raise SystemExit('P7 RPU state patch already applied')

def replace(before, after):
    global text
    if text.count(before) != 1:
        raise SystemExit('P7 RPU state anchor mismatch: ' + repr(before))
    text = text.replace(before, after, 1)

replace('#define GST_CAT_DEFAULT h265_parse_debug',
        '#define GST_CAT_DEFAULT h265_parse_debug\n#define DOVI_OWN_RPU\n#include "dovi-rpu-own.h"')
replace('''  h265parse->has_dolby_vision_field = FALSE;''', '''  h265parse->has_dolby_vision_field = FALSE;
  g_object_set_qdata_full (G_OBJECT (h265parse), dovi_state_key (), NULL, NULL);
  g_object_set_data (G_OBJECT (h265parse), "dts-restore-p7-bl-enabled", NULL);
  g_object_set_data (G_OBJECT (h265parse), DOVI_L5_FULL_KEY, NULL);''')
replace('''  /* Dolby HDR */
  if (gst_structure_has_field (str, "dolby-vision"))''', '''  /* The profile 7 decoder uses the base layer even when the input has
   * separate encoded layers. Normalize the RPU-bearing track before any
   * layer assembly. A combiner can join encoded tracks without supplying
   * a decoded enhancement-layer residual. The full-frame L5 opt-in is read
   * once here and also sends profile 8 through the same rewrite. */
  {
    gboolean l5_full = dovi_l5_full_wanted ();
    gboolean enabled = dovi_bl_rpu_required (str) ||
        dovi_l5_full_required (str, l5_full);
    g_object_set_data (G_OBJECT (h265parse), DOVI_L5_FULL_KEY,
        GINT_TO_POINTER (l5_full));
    g_object_set_data (G_OBJECT (h265parse), "dts-restore-p7-bl-enabled",
        GINT_TO_POINTER (enabled));
    if (enabled)
      gst_base_parse_set_passthrough (parse, FALSE);
  }
  /* Dolby HDR */
  if (gst_structure_has_field (str, "dolby-vision"))''')
replace('''  switch (GST_EVENT_TYPE (event)) {
    case GST_EVENT_CUSTOM_DOWNSTREAM:''', '''  switch (GST_EVENT_TYPE (event)) {
    case GST_EVENT_STREAM_START:
      g_object_set_qdata_full (G_OBJECT (h265parse), dovi_state_key (), NULL, NULL);
      res = GST_BASE_PARSE_CLASS (parent_class)->sink_event (parse, event);
      break;
    case GST_EVENT_CUSTOM_DOWNSTREAM:''')
replace('''  gst_video_push_user_data_unregistered ((GstElement *) h265parse,
      &h265parse->user_data_unregistered, parse_buffer);

  gst_h265_parse_reset_frame (h265parse);''', '''  gst_video_push_user_data_unregistered ((GstElement *) h265parse,
      &h265parse->user_data_unregistered, parse_buffer);

  if (g_object_get_data (G_OBJECT (h265parse), "dts-restore-p7-bl-enabled")) {
    GstBuffer *normalized = dovi_convert_buffer (GST_ELEMENT (h265parse),
        parse_buffer, h265parse->format == GST_H265_PARSE_FORMAT_BYTE,
        h265parse->nal_length_size);
    if (normalized != parse_buffer)
      gst_buffer_replace (&frame->out_buffer, normalized);
    gst_buffer_unref (normalized);
  }
  gst_h265_parse_reset_frame (h265parse);''')
replace('''        "alignment", G_TYPE_STRING,
        gst_h265_parse_get_string (h265parse, FALSE, h265parse->align), NULL);

    gst_h265_parse_get_par (h265parse, &par_n, &par_d);''', '''        "alignment", G_TYPE_STRING,
        gst_h265_parse_get_string (h265parse, FALSE, h265parse->align), NULL);

    /* A TV that decodes one layer gets a stream of one layer: profile 8. */
    if (dovi_bl_rpu_required (gst_caps_get_structure (caps, 0)) &&
        dovi_own_rpu_choice () == DOVI_OWN_BASE)
      gst_caps_set_simple (caps, "dolby-vision-profile", G_TYPE_INT, 8, NULL);

    gst_h265_parse_get_par (h265parse, &par_n, &par_d);''')

meson = directory / 'meson.build'
build = meson.read_text()
anchor = 'dependencies : [gstcodecparsers_dep, gstbase_dep, gstpbutils_dep, gstvideo_dep]'
if build.count(anchor) != 1:
    raise SystemExit('P7 RPU state meson anchor mismatch')
build = build.replace(anchor, anchor[:-1] + ", cc.find_library('dl')]")
source.write_text(text)
meson.write_text(build)
for name in ('dovi-rpu-normalize.h', 'dovi-rpu-own.h', 'dovi-rpu-p81.h'):
    (directory / name).write_bytes((Path(__file__).parent / 'src' / name).read_bytes())
print('Dolby Vision P7 patch: base-layer RPU normalization, per-stream active area and full-frame L5 opt-in')
