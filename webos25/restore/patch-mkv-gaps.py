#!/usr/bin/env python3
"""Send fewer "no data yet" messages (GAP events) for silent tracks in an MKV.

LG's matroskademux moves a silent track up to 0.5 s behind the film (3 s for sound) with a GAP
event, then does it again for nearly every block of the other tracks. A TrueHD track has
hundreds of those a second, so a film with dozens of subtitles kept a C1 too busy to play it.

The first event stays where it was. The next ones for a track that is still silent wait until it
is another 0.5 s behind.
"""
import pathlib
import sys

demux = pathlib.Path(sys.argv[1])
header = demux.with_name('matroska-ids.h')


def once(path, before, after):
    s = path.read_text()
    if s.count(before) != 1:
        raise SystemExit(f'MKV gap anchor mismatch in {path.name} ({s.count(before)}): {before!r}')
    path.write_text(s.replace(before, after))


if 'gap_stop' in demux.read_text():
    raise SystemExit('MKV gap patch already applied')

once(header, '''  gboolean      set_discont; /* TRUE = set DISCONT flag on next buffer */
''', '''  gboolean      set_discont; /* TRUE = set DISCONT flag on next buffer */
  guint64       gap_stop;    /* where our last GAP event ended, 0 = none */
''')
once(demux, '''      gap_threshold = 3 * GST_SECOND;

''', '''      gap_threshold = 3 * GST_SECOND;

    /* still silent since our last GAP event: at most two of them a second */
    if (context->gap_stop && context->pos == context->gap_stop &&
        GST_CLOCK_TIME_IS_VALID (demux->common.segment.position) &&
        context->pos + gap_threshold + GST_SECOND / 2 >
        demux->common.segment.position)
      continue;

''')
once(demux, '''      context->pos = stop;

''', '''      context->pos = context->gap_stop = stop;

''')
