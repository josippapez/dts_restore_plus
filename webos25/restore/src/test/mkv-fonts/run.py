#!/usr/bin/env python3
"""An MKV streams to its end with any amount of fonts in it, in front of the film or behind it.

The films are made here: 5 s of sound and a subtitle track. The fonts are a hole in the file."""

import argparse
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile

SECONDS, BLOCKS = 5, 20
MB = 1 << 20


def element(ident, data):
    if isinstance(data, int):
        data = data.to_bytes(max(1, (data.bit_length() + 7) // 8), "big")
    return bytes.fromhex(ident) + (1 << 56 | len(data)).to_bytes(8, "big") + data


def master(ident, size):
    return bytes.fromhex(ident) + (1 << 56 | size).to_bytes(8, "big")


def track(number, kind, codec, extra=b""):
    return element("ae", element("d7", number) + element("73c5", number) + element("83", kind)
                   + element("86", codec) + extra)


def write(path, size, last):
    sound = element("e1", element("b5", struct.pack(">d", 48000)) + element("9f", 2) + element("6264", 16))
    # padding that arrives in two pieces, as in most files
    header = (element("ec", bytes(5000)) + element("1549a966", element("2ad7b1", 1000000) + element("4489", struct.pack(">d", SECONDS * 1000)))
              + element("1654ae6b", track(1, 2, b"A_PCM/INT/LIT", sound) + track(2, 17, b"S_TEXT/UTF8")))
    film = b"".join(element("1f43b675", element("e7", second * 1000) + b"".join(
        element("a3", b"\x81" + struct.pack(">hB", n * 1000 // BLOCKS, 0x80) + bytes(192)) for n in range(BLOCKS)))
        for second in range(SECONDS))
    about = element("466e", b"a.ttf") + element("4660", b"font/ttf") + element("46ae", 1)
    fonts = (master("1941a469", 10 + len(about) + 10 + size) + master("61a7", len(about) + 10 + size)
             + about + master("465c", size)) if size else b""
    segment = len(header) + len(film) + len(fonts) + size
    with open(path, "wb") as f:
        f.write(element("1a45dfa3", element("4282", b"matroska") + element("4287", 4) + element("4285", 2)))
        f.write(master("18538067", segment) + header + (film if last else b"") + fonts)
        f.seek(size, os.SEEK_CUR)
        f.write(b"" if last else film)
        f.truncate()


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--plugin", required=True, help="libgstmatroska.so")
parser.add_argument("--core", required=True, help="the TV's or the build's libgstcoreelements.so")
parser.add_argument("--probe", required=True, help="probe.c, built")
parser.add_argument("--qemu", default="", help="qemu-arm with its options")
args = parser.parse_args()

bad = 0
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp, "film.mkv")
    env = dict(os.environ, GST_REGISTRY=f"{tmp}/registry", GST_REGISTRY_FORK="no",
               GST_PLUGIN_SYSTEM_PATH_1_0="", GST_PLUGIN_PATH_1_0="")
    for name, size, last in [("no fonts", 0, False), ("1 MB of fonts", MB, False), ("51 MB of fonts", 51 * MB, False),
                             ("5 GB of fonts", 5120 * MB, False), ("51 MB of fonts behind the film", 51 * MB, True)]:
        write(path, size, last)
        out = subprocess.run([*shlex.split(args.qemu), args.probe, path, args.core, args.plugin],
                             env=env, stdout=subprocess.PIPE, text=True, check=True).stdout.splitlines()
        times = [int(line.split()[2]) for line in out if line.startswith("buffer audio")]
        right = (out[-1] == "end" and sum(line.startswith("track") for line in out) == 2
                 and times == [n * 10**9 // BLOCKS for n in range(SECONDS * BLOCKS)]
                 and not any(line.startswith("flush") for line in out))
        bad += not right
        print(f"{'ok  ' if right else 'FAIL'} {name}: {len(times)} blocks, {out[-1]}")
raise SystemExit(bad and 1)
