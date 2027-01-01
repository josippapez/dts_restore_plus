#!/usr/bin/env python3
"""Every subtitle of an MP4 comes out whole and at its time."""

import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

LINES = ["Hello there", "Γειά σου", "Привет", "I", "Two\nlines"]

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--plugin", required=True, help="libgstisomp4.so")
parser.add_argument("--core", required=True, help="the TV's or the build's libgstcoreelements.so")
parser.add_argument("--probe", required=True, help="probe.c, built")
parser.add_argument("--qemu", default="", help="qemu-arm with its options")
args = parser.parse_args()

with tempfile.TemporaryDirectory() as tmp:
    srt, film = Path(tmp, "film.srt"), Path(tmp, "film.mp4")
    srt.write_text("".join(f"{n + 1}\n00:00:0{n + 1},000 --> 00:00:0{n + 1},500\n{line}\n\n"
                           for n, line in enumerate(LINES)), encoding="utf-8")
    subprocess.run(["ffmpeg", "-loglevel", "error", "-f", "lavfi", "-i", "sine=duration=7", "-i", srt,
                    "-c:a", "aac", "-c:s", "mov_text", film], check=True)
    env = dict(os.environ, GST_REGISTRY=f"{tmp}/registry", GST_REGISTRY_FORK="no",
               GST_PLUGIN_SYSTEM_PATH_1_0="", GST_PLUGIN_PATH_1_0="")
    out = subprocess.run([*shlex.split(args.qemu), args.probe, film, args.core, args.plugin],
                         env=env, stdout=subprocess.PIPE, text=True, check=True).stdout.splitlines()

got = [(int(line.split()[1]), bytes.fromhex(line.split()[2]).decode("utf-8", "replace"))
       for line in out if line.startswith("text")]
right = out[-1] == "end" and got == [((n + 1) * 10**9, line) for n, line in enumerate(LINES)]
print("ok   MP4 subtitles" if right else f"FAIL MP4 subtitles: {got}, {out[-1]}")
raise SystemExit(not right)
