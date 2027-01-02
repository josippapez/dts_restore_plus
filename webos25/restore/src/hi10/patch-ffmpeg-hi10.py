#!/usr/bin/env python3
"""Add h264hi10_neon.c to an FFmpeg source tree, for 32-bit and 64-bit ARM.

Usage: patch-ffmpeg-hi10.py <ffmpeg source folder>
Every place has to be there exactly once, so another FFmpeg version stops here.
"""
import pathlib
import shutil
import sys

root = pathlib.Path(sys.argv[1]) / "libavcodec"
here = pathlib.Path(__file__).resolve().parent


def replace(path, old, new):
    text = (root / path).read_text()
    if text.count(old) != 1:
        sys.exit(f"{path}: {text.count(old)} times instead of once: {old!r}")
    (root / path).write_text(text.replace(old, new))


for name in ("h264hi10_neon.c", "h264hi10_neon.h"):
    shutil.copy(here / name, root / name)

for arch, suffix in (("arm", "arm"), ("aarch64", "aarch64")):
    with open(root / arch / "Makefile", "a") as makefile:
        makefile.write("\nNEON-OBJS-$(CONFIG_H264DSP) += h264hi10_neon.o\n")
    for part, context, after in (
        ("dsp", "H264DSPContext *c, const int bit_depth,\n", "chroma_format_idc"),
        ("qpel", "H264QpelContext *c, int bit_depth)", ""),
        ("chroma", "H264ChromaContext *c, int bit_depth)", ""),
    ):
        path = f"{arch}/h264{part}_init_{suffix}.c"
        flags = "    int cpu_flags = av_get_cpu_flags();\n"
        text = (root / path).read_text()
        start = text.index(f"void ff_h264{part}_init_{suffix}(")
        body = text[start:]
        if context not in body or body.count(flags) != 1:
            sys.exit(f"{path}: not the expected init function")
        call = f"ff_h264{part}_init_hi10_neon(c{', ' + after if after else ''});"
        # At the end of the function, so that it wins over FFmpeg's own 10-bit functions.
        end = body.index("\n}\n")
        hook = f"\n    if (have_neon(cpu_flags) && bit_depth == 10)\n        {call}"
        body = body[:end] + hook + body[end:]
        head = text[:start].replace('#include "libavutil/attributes.h"\n',
                                    '#include "libavutil/attributes.h"\n#include "libavcodec/h264hi10_neon.h"\n', 1)
        if "h264hi10_neon.h" not in head:
            sys.exit(f"{path}: no place for the include")
        (root / path).write_text(head + body)
