#!/usr/bin/env python3
"""Compare native payloads in a committed reference and a clean build directory.

A hash mismatch, a missing expected file, an unreadable file or an empty
reference set fails CI: the committed binaries must be what the sources build. For symlinks,
compare both the target bytes and the literal link destination.
"""
import hashlib
import os
from pathlib import Path
import sys


def native_files(directory):
    return {
        p.name: p
        for p in directory.iterdir()
        if p.name.endswith((".so", ".ko"))
        or ".so." in p.name
        or p.name in ("lgroute-control", "rtk-mat-probe")
    }


def fingerprint(path):
    if path is None:
        return None
    if not path.is_file():
        raise ValueError(f"Not a readable regular file or symlink: {path}")
    digest = hashlib.sha256(path.read_bytes()).hexdigest()
    return digest, os.readlink(path) if path.is_symlink() else None


def cell(value):
    if value is None:
        return "—"
    digest, link = value
    return f"`{digest}`" + (f" → `{link}`" if link is not None else "")


def compare(reference, rebuilt, report, component):
    before, after = native_files(reference), native_files(rebuilt)
    rows = [
        f"### {component}: committed vs rebuilt",
        "",
        f"Committed binaries (reference): `{reference}`",
        "",
        f"CI-built binaries (rebuilt): `{rebuilt}`",
        "",
        "| File | Result | Committed SHA-256 | Rebuilt SHA-256 |",
        "| --- | --- | --- | --- |",
    ]
    failed = not before
    for name in sorted(before.keys() | after.keys()):
        left, right = fingerprint(before.get(name)), fingerprint(after.get(name))
        if left is None:
            status = "NEW"
        elif right is None:
            status = "MISSING"
            failed = True
        else:
            status = "MATCH" if left == right else "MISMATCH"
            failed = failed or left != right
        rows.append(f"| `{name}` | {status} | {cell(left)} | {cell(right)} |")
    if not before:
        rows.append("\nERROR: no committed native payloads found.")
    if component == "kmod-out":
        rows.append("\nCompile-only: private firmware ABI/export validation and on-device tests are not performed.")
    rows.append("\nNew files are informational; mismatched and missing files fail CI.")
    output = "\n".join(rows) + "\n"
    report.write_text(output)
    print(output)
    summary = os.environ.get("GITHUB_STEP_SUMMARY")
    if summary:
        with open(summary, "a") as stream:
            stream.write(output)
    return int(failed)


if __name__ == "__main__":
    sys.exit(compare(*(Path(arg) for arg in sys.argv[1:4]), sys.argv[4]))
