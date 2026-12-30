#!/usr/bin/env python3
"""Join the two video tracks of a Dolby Vision profile 7 MP4 with FEL on.

Add the calls to src/qtdemux-p7.h after the MP4 TrueHD and profile 7 patches.
"""
from pathlib import Path
import sys

path = Path(sys.argv[1])
header = path.with_suffix('.h')
s = path.read_text()
if 'qtdemux-p7.h' in s:
    raise SystemExit('MP4 profile 7 patch already applied')
if 'dts_restore_p7_dv (void)' not in s or 'qtdemux->dv_profile <= 7' not in s:
    raise SystemExit('MP4 profile 7 patch needs the Dolby Vision gate')


def replace(source, before, after):
    if source.count(before) != 1:
        raise SystemExit(f'MP4 profile 7 anchor mismatch ({source.count(before)}): {before!r}')
    return source.replace(before, after)


def once(before, after):
    global s
    s = replace(s, before, after)


fields = 'struct _QtDemuxStream\n{\n  GstPad *pad;'
h = replace(header.read_text(), fields, fields + '''
  guint p7_role;                /* 0, QT_P7_BL or QT_P7_EL */
  gboolean p7_sent_headers;     /* dvh1 parameter sets for this segment */
  GQueue p7_wait;               /* pictures waiting for the other track */
  gsize p7_bytes;''')
anchor = '/* push event on all source pads; takes ownership of the event */'
once(anchor, '#include "qtdemux-p7.h"\n\n' + anchor)

# Keep the enhancement track in the sample and seek loops. Its private pad
# never reaches parsebin or the flow combiner.
anchor = '  GST_DEBUG_OBJECT (qtdemux, "exposing streams");'
once(anchor, anchor + '\n  qt_p7_select (qtdemux);')
once('''  /* Check single- or dual-track */
  if (qtdemux->has_dolby_bl_cand && qtdemux->has_dolby_el_cand) {''',
     '''  /* Only ask for LG's compositor when the tracks are still separate. */
  if (!stream->p7_role && qtdemux->has_dolby_bl_cand &&
      qtdemux->has_dolby_el_cand) {''')
anchor = '    qtdemux->n_video_streams++;\n  } else if (stream->subtype == FOURCC_soun)'
once(anchor, '''    if (stream->p7_role == QT_P7_EL) {
      gst_object_ref_sink (stream->pad);
      stream->stream_tags = list ? list : gst_tag_list_new_empty ();
      return TRUE;
    }
''' + anchor)
anchor = '    gst_tag_list_unref (stream->stream_tags);\n    if (stream->pad) {'
once(anchor, '''    gst_tag_list_unref (stream->stream_tags);
    if (stream->pad && stream->p7_role == QT_P7_EL) {
      gst_pad_set_active (stream->pad, FALSE);
      gst_clear_object (&stream->pad);
    }
    if (stream->pad) {''')

# A replacement moov may reuse a track ID for a different role.
anchor = '    /* Different stream-id, updated */'
once(anchor, '''    if (QTDEMUX_NTH_STREAM (qtdemux, i)->p7_role !=
        QTDEMUX_NTH_OLD_STREAM (qtdemux, i)->p7_role)
      return TRUE;
''' + anchor)
once('      if (oldstream->pad == NULL)',
     '      if (oldstream->pad == NULL || oldstream->p7_role != stream->p7_role)')

once('  ret = gst_pad_push (stream->pad, buf);', '''  if (G_UNLIKELY (stream->p7_role))
    ret = qt_p7_push (qtdemux, stream, buf);
  else
    ret = gst_pad_push (stream->pad, buf);''')
anchor = '  if (stream->pad)\n    ret = gst_flow_combiner_update_pad_flow (demux->flowcombiner, stream->pad,'
once(anchor, '''  if (stream->p7_role == QT_P7_EL) {
    if (ret == GST_FLOW_OK)
      return ret;
    stream = qt_p7_find (demux, QT_P7_BL);
    if (!stream)
      return ret;
  }
''' + anchor)

# Never pair pictures across a seek, a new segment or a reset.
anchor = 'gst_qtdemux_stream_clear (QtDemuxStream * stream)\n{\n  gint i;'
once(anchor, anchor + '\n  qt_p7_clear (stream);')
anchor = '    stream->time_position = desired_offset;'
once(anchor, '    qt_p7_clear (stream);\n' + anchor)
anchor = '      stream->sent_eos = FALSE;\n      stream->time_position = 0;'
once(anchor, '      qt_p7_clear (stream);\n' + anchor)
anchor = '  /* now prepare and send the segment */\n  if (stream->pad) {'
once(anchor, '  qt_p7_clear (stream);\n' + anchor)
anchor = '  if (G_UNLIKELY (demux->need_segment)) {\n    gint i;'
once(anchor, anchor + '''
    for (i = 0; i < QTDEMUX_N_STREAMS (demux); i++)
      qt_p7_clear (QTDEMUX_NTH_STREAM (demux, i));''')

# EOS can come from the pull loop, an early track end or the push-mode sink.
anchor = '        stream->sent_eos = TRUE;'
once(anchor, '        qt_p7_drain (stream);\n' + anchor)
anchor = '      stream->sent_eos = TRUE;\n      event = gst_event_new_eos ();'
once(anchor, '      qt_p7_drain (stream);\n' + anchor)
anchor = '''          if (gst_qtdemux_process_adapter (demux, TRUE) != GST_FLOW_OK) {
            res = FALSE;
          }'''
once(anchor, anchor + '''
          for (i = 0; i < QTDEMUX_N_STREAMS (demux); i++)
            qt_p7_drain (QTDEMUX_NTH_STREAM (demux, i));''')

header.write_text(h)
path.write_text(s)
(path.parent / 'qtdemux-p7.h').write_bytes(
    (Path(__file__).parent / 'src/qtdemux-p7.h').read_bytes())
print('MP4 profile 7: join the two video tracks before the FEL parser')
