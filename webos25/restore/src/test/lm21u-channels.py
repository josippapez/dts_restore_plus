#!/usr/bin/env python3
"""Are the channels of a decoded track where they are in the reference?

  lm21u-channels.py <reference.raw> <decoded.raw> <channels>

Both files are interleaved signed 16-bit little-endian PCM. The decoded one
went through a lossy encoder, and may be late by that encoder's 256 samples.
For every channel the reference channel it follows best must be the same
channel, closely (correlation of 0.9 or more), at the same level (within
1.5 dB). A channel that is silent in the reference must be quiet in the other.
Used by lm21u-tests.sh. Exit 0 when all channels pass.
"""
import array
import math
import sys


def planes(path, channels, frames):
    data = array.array("h")
    with open(path, "rb") as handle:
        data.frombytes(handle.read(frames * channels * 2))
    if sys.byteorder == "big":
        data.byteswap()
    return [data[c::channels] for c in range(channels)]


def corr(a, b):
    n = min(len(a), len(b))
    sab = saa = sbb = 0
    for i in range(n):
        x = a[i]
        y = b[i]
        sab += x * y
        saa += x * x
        sbb += y * y
    if saa == 0 or sbb == 0:
        return 0.0
    return sab / math.sqrt(saa * sbb)


def rms(a):
    return math.sqrt(sum(x * x for x in a) / max(1, len(a)))


def main():
    channels = int(sys.argv[3])
    frames = 96000
    ref = planes(sys.argv[1], channels, frames)
    got = planes(sys.argv[2], channels, frames + 256)
    ok = True
    for c in range(channels):
        level = rms(ref[c])
        if level < 4:
            quiet = rms(got[c]) < 16
            print("channel %d: silent in the reference, %s" % (c, "quiet" if quiet else "NOT quiet"))
            ok = ok and quiet
            continue
        scores = []
        for r in range(channels):
            scores.append(max(corr(got[c][lag:], ref[r]) for lag in (0, 256)))
        best = max(range(channels), key=lambda r: scores[r])
        db = 20 * math.log10(max(rms(got[c]), 1e-9) / level)
        good = best == c and scores[c] >= 0.9 and abs(db) <= 1.5
        print("channel %d: follows %d (%.3f), own %.3f, level %+.2f dB%s"
              % (c, best, scores[best], scores[c], db, "" if good else "  <-- WRONG"))
        ok = ok and good
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
