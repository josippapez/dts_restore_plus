#!/usr/bin/env python3
"""Join the two video tracks of a Dolby Vision profile 7 M2TS file into one.

The code is in src/tsdemux-p7.h. This adds its calls to the copied tsdemux.c, after
patch-hdmv-truehd-ac3.py and the dts_restore_p7_dv () gate.
"""
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
s = path.read_text()
if 'tsdemux-p7.h' in s:
    raise SystemExit('M2TS profile 7 patch already applied')
if 'dts_restore_p7_dv (void)' not in s:
    raise SystemExit('M2TS profile 7 patch needs the dts_restore_p7_dv () gate')


def once(before, after, count=1):
    global s
    if s.count(before) != count:
        raise SystemExit(f'M2TS profile 7 anchor mismatch ({s.count(before)}): {before!r}')
    s = s.replace(before, after)


once('''  /* if != 0, output only PES from that substream */
  guint8 target_pes_substream;
''', '''  /* if != 0, output only PES from that substream */
  guint8 target_pes_substream;

  /* Dolby Vision profile 7 in two tracks, see tsdemux-p7.h */
  guint16 p7_el_pid;            /* main track: the PID of its enhancement layer */
  guint16 p7_main_pid;          /* enhancement layer: the PID of the main track */
  gboolean p7_alone;            /* main track: no enhancement layer for a while */
  GQueue p7_waiting;            /* main track: pictures that wait for theirs */
  GQueue p7_el;                 /* main track: enhancement pictures */
  GByteArray *p7_pes;           /* enhancement layer: the PES packet so far */
''')
once('#define gst_ts_demux_parent_class parent_class\n',
     '#include "tsdemux-p7.h"\n\n#define gst_ts_demux_parent_class parent_class\n')

# The main track is announced like a profile 7 MKV.
once('''
      tag_name = GST_TAG_VIDEO_CODEC;
      codec_name = g_strdup ("ITU H.265");
      program->video_num++;
      break;
''', '''
      if (!desc)
        stream->p7_el_pid =
            gst_ts_demux_p7_el_pid (demux, program, bstream->pid);
      if (stream->p7_el_pid)
        gst_caps_set_simple (caps, "dolby-vision", G_TYPE_BOOLEAN, TRUE,
            "dolby-vision-profile", G_TYPE_INT, 7, NULL);

      tag_name = GST_TAG_VIDEO_CODEC;
      codec_name = g_strdup ("ITU H.265");
      program->video_num++;
      break;
''')
once('''    /* Create the pad */
    if (bstream->stream_type != 0xff) {
''', '''    /* Create the pad */
    stream->p7_main_pid =
        gst_ts_demux_p7_main_pid (demux, program, bstream->pid);
    if (bstream->stream_type != 0xff && !stream->p7_main_pid) {
''')

once('''  if (section) {
    GST_DEBUG ("buffer size %d", section->section_length);
    return res;
  }
''', '''  if (section) {
    GST_DEBUG ("buffer size %d", section->section_length);
    return res;
  }
  if (stream->p7_main_pid)
    return gst_ts_demux_p7_el_packet (demux, stream, packet);
''')
once('''      res = gst_pad_push (stream->pad, pend->buffer);
''', '''      res = gst_ts_demux_p7_push (demux, stream, pend->buffer, pend->pts,
          pend->dts);
''')
once('''        base->out_segment.position = GST_BUFFER_PTS (buffer);

      res = gst_pad_push (stream->pad, buffer);
      /* Record that a buffer was pushed */
      stream->nb_out_buffers += 1;

''', '''        base->out_segment.position = GST_BUFFER_PTS (buffer);

      res = gst_ts_demux_p7_push (demux, stream, buffer, stream->raw_pts,
          stream->raw_dts);
      /* Record that a buffer was pushed */
      stream->nb_out_buffers += 1;

''')

# What waits is dropped with the other data of a track, or pushed before the end.
once('''  GST_DEBUG ("flushing stream %p", stream);
''', '''  GST_DEBUG ("flushing stream %p", stream);

  gst_ts_demux_p7_clear (stream);
''')
once('''          gst_ts_demux_push_pending_data ((GstTSDemux *) base, stream, NULL);
        }

        GST_DEBUG_OBJECT (stream->pad, "Pushing out EOS");
''', '''          gst_ts_demux_push_pending_data ((GstTSDemux *) base, stream, NULL);
          gst_ts_demux_p7_drain (stream, NULL);
        }

        GST_DEBUG_OBJECT (stream->pad, "Pushing out EOS");
''')
once('''          gst_pad_is_active (stream->pad)) {
        gst_ts_demux_push_pending_data (demux, stream, NULL);
      }
''', '''          gst_pad_is_active (stream->pad)) {
        gst_ts_demux_push_pending_data (demux, stream, NULL);
        gst_ts_demux_p7_drain (stream, demux->program);
      }
''')
once('''    if (stream->pad) {
      res = gst_ts_demux_push_pending_data (demux, stream, NULL);
      if (G_UNLIKELY (res != GST_FLOW_OK))
''', '''    if (stream->pad) {
      res = gst_ts_demux_push_pending_data (demux, stream, NULL);
      if (res == GST_FLOW_OK)
        res = gst_ts_demux_p7_drain (stream, demux->program);
      if (G_UNLIKELY (res != GST_FLOW_OK))
''')
path.write_text(s)
(path.parent / 'tsdemux-p7.h').write_bytes(
    (pathlib.Path(__file__).parent / 'src/tsdemux-p7.h').read_bytes())
print('M2TS profile 7: the enhancement layer joins the main video track')
