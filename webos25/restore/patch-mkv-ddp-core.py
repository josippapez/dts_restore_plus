#!/usr/bin/env python3
"""Play a Blu-ray style Dolby Digital Plus track (AC-3 core, dependent E-AC-3 frames) in an MKV as
Dolby Digital Plus. src/matroska-ddp-core.h says why and how."""
import pathlib
import shutil
import sys

demux = pathlib.Path(sys.argv[1])
HEADER = pathlib.Path(__file__).resolve().parent / 'src' / 'matroska-ddp-core.h'
s = demux.read_text()
if HEADER.name in s:
    raise SystemExit('MKV DD+ core patch already applied')
for before, after in ((
        '#include "matroska-ids.h"\n',
        '#include "matroska-ids.h"\n#include "matroska-ddp-core.h"\n',
), (
        '''    caps = gst_caps_new_simple ("audio/x-eac3",
''', '''    dts_restore_ddp_core_init ();
    caps = gst_caps_new_simple ("audio/x-eac3",
''')):
    if s.count(before) != 1:
        raise SystemExit(f'MKV DD+ core anchor mismatch ({s.count(before)}): {before!r}')
    s = s.replace(before, after)
demux.write_text(s)
shutil.copyfile(HEADER, demux.with_name(HEADER.name))
