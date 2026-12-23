#!/usr/bin/env python3
"""A silent MKV track gets at most two GAP events a second, and its lines still come on time.

The film is made here: 10 s of sound in 1 ms blocks, and subtitle tracks with one line each."""

import argparse
from collections import Counter
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent
SUBTITLES, SECONDS, LINE_MS = 20, 10, 7000


def element(ident, data):
    if isinstance(data, int):
        data = data.to_bytes(max(1, (data.bit_length() + 7) // 8), "big")
    return bytes.fromhex(ident) + (1 << 56 | len(data)).to_bytes(8, "big") + data


def track(number, kind, codec, extra=b""):
    return element("ae", element("d7", number) + element("73c5", number) + element("83", kind)
                   + element("86", codec) + extra)


def film():
    sound = element("e1", element("b5", struct.pack(">d", 48000)) + element("9f", 2) + element("6264", 16))
    tracks = track(1, 2, b"A_PCM/INT/LIT", sound) + b"".join(
        track(n, 17, b"S_TEXT/UTF8") for n in range(2, SUBTITLES + 2))
    clusters = b""
    for second in range(SECONDS):
        blocks = b""
        for ms in range(1000):
            blocks += element("a3", b"\x81" + struct.pack(">hB", ms, 0x80) + bytes(48 * 4))
            if second * 1000 + ms == LINE_MS:
                blocks += b"".join(element("a0", element("a1", bytes([0x80 | n]) + struct.pack(">hB", ms, 0) + b"x")
                                           + element("9b", 500)) for n in range(2, SUBTITLES + 2))
        clusters += element("1f43b675", element("e7", second * 1000) + blocks)
    info = element("1549a966", element("2ad7b1", 1000000) + element("4489", struct.pack(">d", SECONDS * 1000)))
    return (element("1a45dfa3", element("4282", b"matroska") + element("4287", 4) + element("4285", 2))
            + element("18538067", info + element("1654ae6b", tracks) + clusters))


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--plugin", required=True, help="libgstmatroska.so")
parser.add_argument("--core", required=True, help="the TV's or the build's libgstcoreelements.so")
parser.add_argument("--probe", required=True, help="probe.c, built")
parser.add_argument("--qemu", default="", help="qemu-arm with its options")
args = parser.parse_args()

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp, "film.mkv")
    path.write_bytes(film())
    env = dict(os.environ, GST_REGISTRY=f"{tmp}/registry", GST_REGISTRY_FORK="no",
               GST_PLUGIN_SYSTEM_PATH_1_0="", GST_PLUGIN_PATH_1_0="")
    out = subprocess.run([*shlex.split(args.qemu), args.probe, path, args.core, args.plugin],
                         env=env, stdout=subprocess.PIPE, text=True, check=True).stdout

lines = [line.split() for line in out.splitlines() if line.startswith(("gap ", "buffer "))]
buffers = [(pad, int(at)) for what, pad, at in lines if what == "buffer"]
gaps = [(pad, int(at)) for what, pad, at in lines if what == "gap"]
silent = Counter(pad for pad, _ in gaps)
shown = {pad: at for pad, at in buffers if pad.startswith("subtitle")}
print(f"{len(gaps)} GAP events, at most {max(silent.values())} for a track")
assert len(silent) == SUBTITLES, "every silent track must still move on"
assert max(silent.values()) <= 2 * SECONDS, "too many GAP events"
for pad in silent:
    times = [0] + [int(at) for _, name, at in lines if name == pad]
    assert max(b - a for a, b in zip(times, times[1:])) <= 10**9, f"{pad} fell behind"
assert len(shown) == SUBTITLES and set(shown.values()) == {LINE_MS * 10**6}, "a subtitle is missing or late"
assert sum(pad.startswith("audio") for pad, _ in buffers) == SECONDS * 1000, "sound is missing"
print("ok")
