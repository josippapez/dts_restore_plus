#!/usr/bin/env python3
"""Make VC-1 optional in the copied video parser plugin.

LG's codec parser library on the C6 (webOS 26) has no VC-1 parser, and a plugin
that imports gst_vc1_* does not load there (#124). The imports become weak, and
vc1parse is registered only where the library has them, as in LG's own plugin.
"""
from pathlib import Path
import sys

directory = Path(sys.argv[1]) / 'gst-plugins-bad/gst/videoparsers'
SYMBOLS = ('gst_vc1_identify_next_bdu', 'gst_vc1_parse_frame_header',
           'gst_vc1_parse_frame_layer', 'gst_vc1_parse_sequence_header',
           'gst_vc1_parse_sequence_layer')
WEAK = ''.join('#pragma weak %s\n' % s for s in SYMBOLS)

def patch(name, edits):
    path = directory / name
    text = path.read_text()
    if '#pragma weak gst_vc1_' in text:
        raise SystemExit('VC-1 optional patch already applied: ' + name)
    for before, after in edits:
        if text.count(before) != 1:
            raise SystemExit('VC-1 optional anchor mismatch in %s: %r' % (name, before))
        text = text.replace(before, after, 1)
    path.write_text(text)

element = (directory / 'gstvc1parse.c').read_text()
used = {s for s in SYMBOLS if s + ' (' in element}
if used != set(SYMBOLS):
    raise SystemExit('VC-1 optional: gstvc1parse.c calls %r' % sorted(used))

patch('gstvc1parse.c', [
    ('#include "gstvc1parse.h"\n', '#include "gstvc1parse.h"\n\n' + WEAK),
])
patch('plugin.c', [
    ('#include "gstvideoparserselements.h"\n',
     '#include "gstvideoparserselements.h"\n'
     '#ifdef ENABLE_VC1\n#include <gst/codecparsers/gstvc1parser.h>\n' + WEAK + '#endif\n'),
    ('  ret |= GST_ELEMENT_REGISTER (vc1parse, plugin);\n',
     '  /* dts_restore_plus: only where the codec parser library has VC-1 (#124) */\n'
     '  if (' + ' && '.join(SYMBOLS) + ')\n'
     '    ret |= GST_ELEMENT_REGISTER (vc1parse, plugin);\n'),
])
