#!/usr/bin/env python3
"""Compare two dumps of dump.c: only the number of GAP events may differ.

compare.py OLD NEW"""
from collections import Counter
import re
import sys

HALF = 500_000_000


def load(name):
    """All lines but the GAP events, and those by (seek, track)"""
    rest, gaps, seek = [], {}, 0
    for line in open(name, errors='replace'):
        line = line.strip()
        what, _, more = line.partition(' ')
        if what == 'gaps':
            track, *numbers = more.split()
            gaps[seek, track] = [int(n) for n in numbers]
            continue
        seek += what == 'seek'
        rest.append(re.sub(r'0x[0-9a-f]{6,}', 'PTR', line))  # a pointer in an event
    return rest, gaps


old, old_gaps = load(sys.argv[1])
new, new_gaps = load(sys.argv[2])
assert old and new and old[-1] == new[-1] == 'done', 'a run did not finish'
for n, (a, b) in enumerate(zip(old, new)):
    assert a == b, f'line {n} differs:\n old {a}\n new {b}'
assert len(old) == len(new)
assert old_gaps.keys() == new_gaps.keys(), 'other tracks get GAP events'
for key, (_, start, first, last, _) in old_gaps.items():
    count, new_start, new_first, new_last, jump = new_gaps[key]
    assert (start, first) == (new_start, new_first), f'{key}: the first GAP event moved'
    assert last - new_last <= HALF, f'{key}: told up to {new_last}, was {last}'
kinds = Counter(line.split(' ')[0] for line in new)
print(f"same {kinds['pad']} tracks, {kinds['buffer']} buffers, {kinds['event']} events, "
      f"{kinds['seek'] - sum(line == 'seek refused' for line in new)} seeks. "
      f'GAP events {sum(g[0] for g in old_gaps.values())} -> {sum(g[0] for g in new_gaps.values())}')
