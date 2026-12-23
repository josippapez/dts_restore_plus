#!/usr/bin/env python3
"""Put the change of patch-mkv-gaps.py into gst/libgstmatroska.so, the MKV reader of the CX and
the C2 family.

That file is upstream's build of LG's GStreamer 1.14.4. A rebuild would swap the compiler under
everything in it, so only the GAP code is changed: two instructions now jump to the new code
below, which sits in the unused bytes after the code segment. The rest stays byte for byte.

  patch-cx-mkv-gaps.py            patch gst/libgstmatroska.so in place
  patch-cx-mkv-gaps.py --check    undo the patch in memory and expect upstream's exact file
"""
import hashlib
import pathlib
import struct
import sys

FILE = pathlib.Path(__file__).resolve().parents[2] / 'gst/libgstmatroska.so'
UPSTREAM = 'b2214f25f71f2fe74163f62d079f2b3b22a515bf2a389c6c570660220c9bdf1f'
CODE_END = 0x50220  # of the first LOAD segment, where file offset and address are the same

# In gst_matroska_demux_sync_streams, inlined at 0x15180: r4 = context, r8:r9 = context->pos,
# r6:r7 = gap_threshold, r0:r1 = segment.position. gap_stop has no field of its own here. Its
# halves are in two holes of GstMatroskaTrackContext, after `type` and after `flags`, which
# g_new0 () clears.
NEW_CODE = [
    # 0x50220, from 0x155f0
    0x9aff1567,  # bls   0x157c4            the check that was at 0x155f0: next track
    0xe5942054,  # ldr   r2, [r4, #0x54]    gap_stop
    0xe594306c,  # ldr   r3, [r4, #0x6c]
    0xe192c003,  # orrs  r12, r2, r3
    0x0aff14ef,  # beq   0x155f4            0 = none sent yet: send
    0xe1530009,  # cmp   r3, r9
    0x01520008,  # cmpeq r2, r8
    0x1aff14ec,  # bne   0x155f4            pos moved since: send
    0xe306c500,  # movw  r12, #0x6500
    0xe341cdcd,  # movt  r12, #0x1dcd       GST_SECOND / 2
    0xe0982006,  # adds  r2, r8, r6
    0xe0a93007,  # adc   r3, r9, r7
    0xe092200c,  # adds  r2, r2, r12        pos + gap_threshold + GST_SECOND / 2
    0xe2a33000,  # adc   r3, r3, #0
    0xe1510003,  # cmp   r1, r3
    0x01500002,  # cmpeq r0, r2
    0x3aff1557,  # blo   0x157c4            still silent, and too soon: next track
    0xeaff14e2,  # b     0x155f4            send
    # 0x50268, from 0x15798
    0xe1c467f8,  # strd  r6, r7, [r4, #120] what was at 0x15798: context->pos = stop
    0xe5846054,  # str   r6, [r4, #0x54]    gap_stop = stop
    0xe584706c,  # str   r7, [r4, #0x6c]
    0xeaff1548,  # b     0x1579c
]
NEW_END = CODE_END + 4 * len(NEW_CODE)
CHANGES = [  # file offset, upstream's words, ours
    (0x155f0, [0x9a000073], [0xea00eb0a]),  # bls 0x157c4 -> b 0x50220
    (0x15798, [0xe1c467f8], [0xea00eab2]),  # strd r6, r7, [r4, #120] -> b 0x50268
    (CODE_END, [0] * len(NEW_CODE), NEW_CODE),
    (0x64, [CODE_END, CODE_END], [NEW_END, NEW_END]),  # the segment's p_filesz and p_memsz
]


def swap(data, undo):
    out = bytearray(data)
    for offset, before, after in CHANGES:
        if undo:
            before, after = after, before
        size = 4 * len(before)
        if out[offset:offset + size] != struct.pack(f'<{len(before)}I', *before):
            raise SystemExit(f'{FILE.name}: unexpected bytes at {offset:#x}')
        out[offset:offset + size] = struct.pack(f'<{len(after)}I', *after)
    return bytes(out)


def sha256(data):
    return hashlib.sha256(data).hexdigest()


data = FILE.read_bytes()
if sys.argv[1:] == ['--check']:
    if sha256(swap(data, undo=True)) != UPSTREAM:
        raise SystemExit(f'{FILE.name} differs from upstream in more than the GAP patch')
    print(f'{FILE.name}: upstream plus the GAP patch, sha256 {sha256(data)}')
elif sys.argv[1:]:
    raise SystemExit(__doc__)
else:
    if sha256(data) != UPSTREAM:
        raise SystemExit(f"{FILE.name} is not upstream's file (already patched? try --check)")
    data = swap(data, undo=False)
    FILE.write_bytes(data)
    print(f'{FILE.name}: patched, sha256 {sha256(data)}')
