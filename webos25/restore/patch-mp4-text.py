#!/usr/bin/env python3
"""Show MP4 subtitles whole (issue #181).

Every subtitle starts with two bytes for its length. LG's qtdemux runs the step that removes them
twice, so the first two bytes of the text went too: two Latin letters, or one Greek or Cyrillic one.
The second run stays, because WebVTT needs the times that are set between the two.
"""
import pathlib
import sys

demux = pathlib.Path(sys.argv[1])

STEP = '''  if (G_UNLIKELY (stream->process_func))
    buf = stream->process_func (qtdemux, stream, buf);

  if (!buf) {
    goto exit;
  }

'''
TIMES = '''  GST_BUFFER_DTS (buf) = dts;
  GST_BUFFER_PTS (buf) = pts;
  GST_BUFFER_DURATION (buf) = duration;
  GST_BUFFER_OFFSET (buf) = -1;
  GST_BUFFER_OFFSET_END (buf) = -1;

'''

s = demux.read_text()
if s.count(STEP) != 2 or s.count(STEP + TIMES + STEP) != 1:
    raise SystemExit(f'MP4 text anchor mismatch ({s.count(STEP)} steps)')
demux.write_text(s.replace(STEP + TIMES + STEP, TIMES + STEP))
