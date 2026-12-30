#!/usr/bin/env python3
"""Play a web stream of an MKV that carries more than 50 MB of subtitle fonts.

The fonts are one Attachments element in front of the film. LG's matroskademux collects a whole
element before it reads it and gives up over 50 MB, so the player says "Fail To Demultiplex". An
anime with 42 styled subtitle tracks had 615 MB.

Such an element is jumped over instead. The player doesn't see the jump's flush, the way LG keeps
its fast forward jumps to itself (is_rate_changed). From a local file it already plays.

The jump needs the right place in the file. LG counts a skipped element again each time it has to
wait for the rest of it (that film: 4 KB of padding, so the jump went 4 KB too far).
"""
import pathlib
import sys

demux = pathlib.Path(sys.argv[1])


def once(before, after):
    s = demux.read_text()
    if s.count(before) != 1:
        raise SystemExit(f'MKV font anchor mismatch ({s.count(before)}): {before!r}')
    demux.write_text(s.replace(before, after))


if 'dts_restore_skip_fonts' in demux.read_text():
    raise SystemExit('MKV font patch already applied')

once('''  demux->common.offset += flush;
  if (demux->streaming) {
''', '''  if (demux->streaming) {
''')
once('''      gst_adapter_flush (demux->common.adapter, flush);
    else
      return GST_FLOW_EOS;
  }
''', '''      gst_adapter_flush (demux->common.adapter, flush);
    else
      return GST_FLOW_EOS;
  }
  demux->common.offset += flush;
''')
once('''static GstFlowReturn
gst_matroska_demux_find_tracks (GstMatroskaDemux * demux)
''', '''/* dts_restore_plus: jump over fonts that are too big to collect from a stream */
static gboolean
dts_restore_skip_fonts (GstMatroskaDemux * demux, guint64 bytes)
{
  gboolean shown = demux->is_rate_changed;
  gboolean res;

  if (!demux->streaming || !demux->seekable || bytes <= MAX_BLOCK_SIZE ||
      bytes > G_MAXINT64 - demux->common.offset)
    return FALSE;

  demux->is_rate_changed = FALSE;       /* keeps the flush from the player */
  res = perform_seek_to_offset (demux, 1.0, demux->common.offset + bytes,
      gst_util_seqnum_next (), GST_SEEK_FLAG_NONE);
  demux->is_rate_changed = shown;
  if (res)
    demux->common.offset += bytes;
  return res;
}

static GstFlowReturn
gst_matroska_demux_find_tracks (GstMatroskaDemux * demux)
''')
once('''        case GST_MATROSKA_ID_ATTACHMENTS:
          if (!demux->common.attachments_parsed) {
            GST_READ_CHECK (gst_matroska_demux_take (demux, read, &ebml));
''', '''        case GST_MATROSKA_ID_ATTACHMENTS:
          if (dts_restore_skip_fonts (demux, read))
            break;
          if (!demux->common.attachments_parsed) {
            GST_READ_CHECK (gst_matroska_demux_take (demux, read, &ebml));
''')
