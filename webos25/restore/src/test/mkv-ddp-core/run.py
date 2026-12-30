#!/usr/bin/env python3
"""ac3parse names a Dolby Digital Plus track with an AC-3 core E-AC-3, and the others as before.

The film is made here: 3 s of frames that are a header and zeros, one track for each kind."""

import argparse
import os
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile

BLOCKS, MS = 94, 32


def element(ident, data):
    if isinstance(data, int):
        data = data.to_bytes(max(1, (data.bit_length() + 7) // 8), "big")
    return bytes.fromhex(ident) + (1 << 56 | len(data)).to_bytes(8, "big") + data


def ac3():
    """640 kbit/s, 3/2 and LFE"""
    return (b"\x0b\x77\0\0" + bytes([36, 6 << 3, 7 << 5 | 1]) + b"\0").ljust(2560, b"\0")


def eac3(size, dependent, acmod, lfe):
    words = size // 2 - 1
    return (b"\x0b\x77" + bytes([dependent << 6 | words >> 8, words & 255, 3 << 4 | acmod << 1 | lfe, 16 << 3])
            ).ljust(size, b"\0")


CORE, DEPENDENT = ac3(), eac3(1536, 1, 2, 0)
INDEPENDENT = eac3(1792, 0, 7, 1)
#        codec ID    a block                  the buffers ac3parse makes of it, and the name
KINDS = [(b"A_EAC3", CORE + DEPENDENT, [len(CORE), len(DEPENDENT)], "audio/x-eac3"),
         (b"A_EAC3", INDEPENDENT, [len(INDEPENDENT)], "audio/x-eac3"),
         (b"A_EAC3", INDEPENDENT + DEPENDENT, [len(INDEPENDENT) + len(DEPENDENT)], "audio/x-eac3"),
         (b"A_EAC3", CORE, [len(CORE)], "audio/x-ac3"),
         (b"A_AC3", CORE, [len(CORE)], "audio/x-ac3")]


def film():
    sound = element("e1", element("b5", struct.pack(">d", 48000)) + element("9f", 6))
    tracks = b"".join(element("ae", element("d7", n) + element("73c5", n) + element("83", 2)
                              + element("86", kind[0]) + sound) for n, kind in enumerate(KINDS, 1))
    clusters = b"".join(
        element("1f43b675", element("e7", block * MS) + b"".join(
            element("a3", bytes([0x80 | n]) + struct.pack(">hB", 0, 0x80) + kind[1])
            for n, kind in enumerate(KINDS, 1)))
        for block in range(BLOCKS))
    info = element("1549a966", element("2ad7b1", 1000000) + element("4489", struct.pack(">d", BLOCKS * MS)))
    return (element("1a45dfa3", element("4282", b"matroska") + element("4287", 4) + element("4285", 2))
            + element("18538067", info + element("1654ae6b", tracks) + clusters))


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--probe", required=True, help="probe.c, built")
parser.add_argument("--qemu", default="", help="qemu-arm with its options")
parser.add_argument("--keep", help="write what came out here, to compare two builds")
parser.add_argument("plugins", nargs="+", help="libgstcoreelements.so, libgstaudioparsers.so, libgstmatroska.so")
args = parser.parse_args()

with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp, "film.mkv")
    path.write_bytes(film())
    env = dict(os.environ, GST_REGISTRY=f"{tmp}/registry", GST_REGISTRY_FORK="no",
               GST_PLUGIN_SYSTEM_PATH_1_0="", GST_PLUGIN_PATH_1_0="")
    out = subprocess.run([*shlex.split(args.qemu), args.probe, path, *args.plugins],
                         env=env, stdout=subprocess.PIPE, text=True, check=True).stdout
if args.keep:
    Path(args.keep).write_text(out)

first, again = out.split("again\n")
for part in (first, again):
    for n, (codec, _, want, name) in enumerate(KINDS):
        lines = [line.split(" ", 2) for line in part.splitlines() if f" audio_{n} " in line]
        caps = [rest for what, _, rest in lines if what == "caps"]
        sizes = [int(rest.split()[0]) for what, _, rest in lines if what == "buffer"]
        if part is first:
            assert sizes == want * BLOCKS, f"track {n}: a frame is missing"
        else:
            assert len(sizes) >= 60 * len(want), f"track {n}: only {len(sizes)} frames after the seek"
        print(f"track {n} {codec.decode()} {want}: {caps[0].split(',')[0]}")
        assert {c.split(",")[0] for c in caps} == {name}, f"track {n} is {caps}, not {name}"
        assert "channels=(int)6" in caps[0] and "framed=(boolean)true" in caps[0], caps
print("ok")
