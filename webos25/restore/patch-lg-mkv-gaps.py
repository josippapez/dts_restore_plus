#!/usr/bin/env python3
"""Put the change of patch-mkv-gaps.py into the MKV reader that LG ships on a TV that keeps
its own (C3/G3, C4/G4 and others before webOS 25).

The app does this on the TV, to the TV's own file, from the table in
app/service/lib/mkv-readers.json: one entry per LG file, found by its sha256. LG's file is
never in this repository. This script is where the table's bytes come from.

  patch-lg-mkv-gaps.py LG_FILE OUT         apply the table entry for LG_FILE
  patch-lg-mkv-gaps.py --check FILE        FILE is an LG file in the table, or its patched form
  patch-lg-mkv-gaps.py --build LG_FILE     assemble the entry's code again (needs llvm) and
                                           compare it with the table
  patch-lg-mkv-gaps.py --build LG_FILE name=value ...
                                           print the entry for a file not in the table yet
                                           (names: see "regs" in the table)

The code is in NEW_CODE below. Two of LG's instructions in gst_matroska_demux_sync_streams
jump to it; it sits in the unused bytes after the code segment, and the segment is made that
much longer. The file's size stays the same.
"""
import hashlib
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile

TABLE = pathlib.Path(__file__).resolve().parents[1] / 'app/service/lib/mkv-readers.json'
LLVM = os.environ.get('LLVM', '/opt/homebrew/opt/llvm@22/bin')

# Names in braces are what LG's compiler used in that file (the entry's "regs"):
#   ctx     the GstMatroskaTrackContext of the track
#   p0 p1   its pos (64 bit), g the gap threshold (under 4 s, so one register),
#   s0 s1   demux.segment.position
#   t0 t1   free registers (r12 is free too)
#   e0 e1   the stop of the GAP event that is being sent
# gap_stop, where our last event for the track ended, has no field of its own. Its halves are
# in two holes of the context, at 0x54 (after `type`) and 0x6c, which g_new0 () clears.
NEW_CODE = '''.syntax unified
.thumb
.equ base, {end}
c1:                             @ instead of LG's "bhs <next track>" at hook1
  bhs 8f                        @ LG's own answer: not behind enough, next track
  ldr.w {t0}, [{ctx}, #0x54]    @ gap_stop
  ldr.w {t1}, [{ctx}, #0x6c]
  orrs.w r12, {t0}, {t1}
  beq 9f                        @ 0 = no event sent yet: send
  cmp {t0}, {p0}
  it eq
  cmpeq {t1}, {p1}
  bne 9f                        @ pos moved since our event: send
  adds.w {t0}, {p0}, {g}        @ pos + gap threshold ...
  adc {t1}, {p1}, #0
  movw r12, #0x6500
  movt r12, #0x1dcd             @ ... + GST_SECOND / 2
  adds.w {t0}, {t0}, r12
  adc {t1}, {t1}, #0
  cmp {s0}, {t0}
  sbcs.w {t1}, {s1}, {t1}
  bhs 9f                        @ segment.position got there: send
8:
  b.w c1+{skip}-base            @ still silent and too soon: next track
9:
  b.w c1+{back}-base            @ send, after hook1
c2:                             @ instead of the instruction at hook2
  {moved}
  str.w {e0}, [{ctx}, #0x54]    @ gap_stop = stop
  str.w {e1}, [{ctx}, #0x6c]
  b.w c1+{hook2}+4-base
'''


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def need(ok, message):
    if not ok:
        raise SystemExit(message)


def swap(data, entry, undo=False):
    out = bytearray(data)
    for offset, before, after in entry['edits']:
        before, after = bytes.fromhex(before), bytes.fromhex(after)
        if undo:
            before, after = after, before
        need(out[offset:offset + len(before)] == before, f'unexpected bytes at {offset:#x}')
        out[offset:offset + len(after)] = after
    return bytes(out)


def branch(source, target):
    """A Thumb-2 b.w at `source` to `target`."""
    offset = target - (source + 4)
    s, i1, i2 = offset >> 31 & 1, offset >> 23 & 1, offset >> 22 & 1
    return struct.pack('<HH', 0xf000 | s << 10 | offset >> 12 & 0x3ff,
                       0x9000 | (i1 ^ 1 ^ s) << 13 | (i2 ^ 1 ^ s) << 11 | offset >> 1 & 0x7ff)


def build(data, regs):
    """The edits for LG's file `data`, as the table has them."""
    phoff, = struct.unpack_from('<I', data, 28)
    count, = struct.unpack_from('<H', data, 44)
    headers = [(phoff + 32 * n, struct.unpack_from('<8I', data, phoff + 32 * n)) for n in range(count)]
    loads = [h for h in headers if h[1][0] == 1]
    need(len(loads) == 2, 'not two load segments')
    (code_at, code), (_, rw) = loads
    end = code[4]
    need(code[1] == code[2] == 0 and code[4] == code[5] and code[6] == 5 and end % 4 == 0, 'unexpected code segment')
    with tempfile.TemporaryDirectory() as tmp:
        source, obj, raw = f'{tmp}/a.s', f'{tmp}/a.o', f'{tmp}/a.bin'
        pathlib.Path(source).write_text(NEW_CODE.format(end=hex(end), **regs))
        subprocess.run([f'{LLVM}/clang', '--target=armv7a-linux-gnueabi', '-mthumb', '-c', source, '-o', obj], check=True)
        subprocess.run([f'{LLVM}/llvm-objcopy', '-O', 'binary', '-j', '.text', obj, raw], check=True)
        symbols = subprocess.run([f'{LLVM}/llvm-nm', obj], capture_output=True, text=True, check=True).stdout
        c2 = next(int(line.split()[0], 16) for line in symbols.splitlines() if line.endswith(' c2'))
        new = pathlib.Path(raw).read_bytes()
    new += bytes(-len(new) % 4)
    new_end = end + len(new)
    # Only zeros may be taken, inside the code segment's last page and before the data segment.
    need(new_end <= rw[1] and not any(data[end:rw[1]]) and (end - 1) >> 12 == (new_end - 1) >> 12
         and rw[2] >> 12 > (new_end - 1) >> 12, 'no room after the code segment')
    hook1, hook2 = int(regs['hook1'], 16), int(regs['hook2'], 16)
    return [[offset, before.hex(), after.hex()] for offset, before, after in [
        (hook1, data[hook1:hook1 + 4], branch(hook1, end)),
        (hook2, data[hook2:hook2 + 4], branch(hook2, end + c2)),
        (end, data[end:new_end], new),
        (code_at + 16, struct.pack('<II', end, end), struct.pack('<II', new_end, new_end)),  # p_filesz, p_memsz
    ]]


def main(args):
    readers = json.loads(TABLE.read_text())['readers']
    mode = args[0] if args and args[0].startswith('--') else ''
    if mode == '--check' and len(args) == 2:
        data = pathlib.Path(args[1]).read_bytes()
        for entry in readers:
            if sha256(data) in (entry['sha256'], entry['patchedSha256']):
                undo = sha256(data) == entry['patchedSha256']
                other = sha256(swap(data, entry, undo))
                need(other == entry['sha256' if undo else 'patchedSha256'], 'the table entry does not add up')
                print(f"{'patched' if undo else 'LG'} file of: {entry['tvs']}")
                return
        raise SystemExit(f'not in the table: {sha256(data)}')
    if mode == '--build' and len(args) >= 2:
        data = pathlib.Path(args[1]).read_bytes()
        entry = next((e for e in readers if e['sha256'] == sha256(data)), None)
        regs = dict(a.split('=', 1) for a in args[2:])
        if not regs:
            need(entry, f'not in the table: {sha256(data)} (give the regs)')
            need(build(data, entry['regs']) == entry['edits'], 'the assembled code differs from the table')
            print('the table matches the assembled code')
            return
        edits = build(data, regs)
        new = {'tvs': '', 'sha256': sha256(data), 'size': len(data), 'patchedSha256': '', 'regs': regs, 'edits': edits}
        new['patchedSha256'] = sha256(swap(data, new))
        print(json.dumps(new))
        return
    need(not mode and len(args) == 2, __doc__)
    data = pathlib.Path(args[0]).read_bytes()
    entry = next((e for e in readers if e['sha256'] == sha256(data)), None)
    need(entry and len(data) == entry['size'], f'not in the table: {sha256(data)}')
    out = swap(data, entry)
    need(sha256(out) == entry['patchedSha256'], 'the result is not the expected file')
    pathlib.Path(args[1]).write_bytes(out)
    print(f"{args[1]}: patched, sha256 {sha256(out)}")


if __name__ == '__main__':
    main(sys.argv[1:])
