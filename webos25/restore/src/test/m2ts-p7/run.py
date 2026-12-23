#!/usr/bin/env python3
"""Dolby Vision profile 7 in two tracks of a transport stream: tsdemux must put the
enhancement layer into the main one.

The streams are made here, with random bytes in the NAL units. What comes out is
compared with a join written in Python, buffer by buffer."""

import argparse
import os
from pathlib import Path
import random
import shlex
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
GATE = Path("/run/dts25/p7-dv")
MAIN, EL, PCR, PMT = 0x1011, 0x1015, 0x1001, 0x100
FRAME = 3753.75  # 90 kHz at 23.976


def psi(table, body):
    section = bytes([table]) + (0xb000 | len(body) + 4).to_bytes(2, "big") + body
    crc = 0xffffffff
    for byte in section:
        crc ^= byte << 24
        for _ in range(8):
            crc = (crc << 1 ^ (0x04c11db7 if crc >> 31 else 0)) & 0xffffffff
    return b"\0" + section + crc.to_bytes(4, "big")


class Muxer:
    def __init__(self, tracks, program=b"\x05\x04HDMV"):
        """tracks: (PID, stream type, descriptors)"""
        self.count = {}
        self.out = bytearray()
        streams = b"".join(bytes([kind]) + (0xe000 | pid).to_bytes(2, "big") + (0xf000 | len(d)).to_bytes(2, "big") + d
                           for pid, kind, d in tracks)
        self.tables = ((0, psi(0, b"\0\1\xc1\0\0" + b"\0\1" + (0xe000 | PMT).to_bytes(2, "big"))),
                       (PMT, psi(2, b"\0\1\xc1\0\0" + (0xe000 | PCR).to_bytes(2, "big")
                                 + (0xf000 | len(program)).to_bytes(2, "big") + program + streams)))

    def packet(self, pid, data, start=False, pcr=None):
        """one packet with as much of data as fits -> the rest"""
        field = b""
        if pcr is not None:
            field = b"\x10" + (int(pcr) % 2**33 << 15 | 0x7e00).to_bytes(6, "big")
        room = 184 - (1 + len(field) if field else 0)
        n = min(room, len(data))
        if n < 184:
            fill = room - n
            if not field and fill:
                field, fill = (b"\0", fill - 2) if fill > 1 else (b"", 0)
            field = bytes([len(field) + fill]) + field + b"\xff" * fill
        count = self.count.get(pid, 0)
        if n:
            self.count[pid] = count + 1 & 15
        self.out += (b"\0\0\0\0\x47" + (start << 14 | pid).to_bytes(2, "big")
                     + bytes([(0x20 if field else 0) | (0x10 if n else 0) | count]) + field + data[:n])
        assert len(self.out) % 192 == 0
        return data[n:]

    def begin(self, pcr):
        for pid, table in self.tables:
            self.packet(pid, table + b"\xff" * (184 - len(table)), True)
        self.packet(PCR, b"", pcr=pcr)

    def pes(self, pid, pts, dts, data, sized=False):
        stamp = lambda mark, t: bytes([mark << 4 | t >> 29 & 14 | 1, t >> 22 & 255, t >> 14 & 254 | 1, t >> 7 & 255, t << 1 & 254 | 1])
        stamps = stamp(2, pts) if pts == dts else stamp(3, pts) + stamp(1, dts)
        header = bytes([0x84, 0x80 if pts == dts else 0xc0, len(stamps)]) + stamps
        size = len(header) + len(data) if sized else 0
        data = b"\0\0\1\xe0" + size.to_bytes(2, "big") + header + data
        start = True
        while data:
            data = self.packet(pid, data, start)
            start = False


def nal(kind, size):
    """random bytes with many zeros, but no start code"""
    body = bytearray(random.choice([0, 0, 0, 1, 2, 3, 126, 255]) for _ in range(size))
    for i in range(2, size):
        if not body[i - 2] and not body[i - 1] and body[i] < 3:
            body[i] = 3
    return bytes([kind << 1, 1]) + bytes(body) + b"\x80"


def unit(nals):
    return b"".join((b"\0\0\0\1" if not i or random.random() < .5 else b"\0\0\1") + n + b"\0" * random.choice([0, 0, 1, 5])
                    for i, n in enumerate(nals))


def joined(main, el):
    return main + b"".join(b"\0\0\0\1" + (n if n[0] >> 1 == 62 else b"\x7e\1" + n) for n in el or [])


class Film:
    def __init__(self, count=160, first=900000, same_order=True):
        """units: [PTS, DTS, main unit, enhancement NAL units] in coding order"""
        self.units = []
        orders = ([0, 3, 1, 2], [0, 2, 1, 3])
        for i in range(count):
            show = [i - i % 4 + order[i % 4] + 3 for order in (orders if not same_order else orders[:1] * 2)]
            dts = int(first + i * FRAME) % 2**33
            main = [nal(35, 0)] + ([nal(32, 20), nal(33, 40), nal(34, 5)] if not i % 24 else []) + [nal(19 if not i % 24 else 1, random.choice([20, 700, 9000]))]
            el = [nal(35, 0), nal(34, 5)] + [nal(1, random.choice([1, 180, 3000])) for _ in range(random.choice([1, 8]))] + [nal(62, 200)]
            self.units.append([int(first + show[0] * FRAME) % 2**33, int(first + show[1] * FRAME) % 2**33, dts, unit(main), el])

    def mux(self, tracks, ahead=0, no_el=(), no_main=(), **k):
        """ahead: how many units the enhancement layer comes before (or after) the main ones"""
        m = Muxer(tracks, **k)
        main, el = tracks[0][0], tracks[1][0]
        order = sorted([(i, 0, i) for i in range(len(self.units)) if i not in no_main]
                       + [(i - ahead, 1, i) for i in range(len(self.units)) if i not in no_el])
        first = self.units[0][2] - 90000
        for at, second, i in order:
            pts, el_pts, dts, a, b = self.units[i]
            m.begin(first + max(0, at) * FRAME)
            if second:
                m.pes(el, el_pts, dts, unit(b), random.random() < .5)
            else:
                m.pes(main, pts, dts, a)
        return bytes(m.out)

    def expect(self, no_el=(), no_main=()):
        return [(u[0], u[2], joined(u[3], None if i in no_el else u[4])) for i, u in enumerate(self.units) if i not in no_main]


def descriptor(profile, main, el=1, bl=0):
    """as tsMuxeR writes it: registration DOVI, then the Dolby Vision descriptor"""
    return b"\x05\x04DOVI\xb0\x07\1\0" + bytes([profile << 1, 6 << 3 | 4 | el << 1 | bl]) + (main << 3 | 7).to_bytes(2, "big") + b"\x6f"


class Tester:
    def __init__(self, a, work):
        self.work = work
        self.probe = work / "probe"
        libs = [a.gst_libdir, a.sysroot / "lib", a.sysroot / "usr/lib"]
        env = {**os.environ, "PKG_CONFIG_PATH": ":".join(str(x) for x in a.pkgconfig or [a.gst_libdir / "pkgconfig"])}
        flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "gstreamer-1.0"], env=env, text=True))
        subprocess.check_call([*shlex.split(a.cc), "-std=gnu11", "-Wall", "-Wextra", "-Werror", "-O1", HERE / "probe.c", "-o", self.probe, *flags])
        self.command = ([a.qemu, "-L", a.sysroot, "-E", "LD_LIBRARY_PATH=" + ":".join(map(str, libs))] if a.qemu else []) + \
            [self.probe, a.gst_libdir / "gstreamer-1.0/libgstcoreelements.so", a.plugin]
        self.env = {**{k: v for k, v in os.environ.items() if not k.startswith("GST_")}, "G_DEBUG": "fatal-criticals", "GST_PLUGIN_SYSTEM_PATH_1_0": "",
                    "GST_PLUGIN_PATH_1_0": "", "GST_REGISTRY_1_0": str(work / "registry"), "GST_REGISTRY_FORK": "no", "GST_REGISTRY_UPDATE": "no"}
        if not a.qemu:
            self.env["LD_LIBRARY_PATH"] = str(a.gst_libdir)

    def demux(self, data, seeks=(), supported=True):
        """-> {PID: (caps, [(PTS, DTS, bytes)])}"""
        out = Path(tempfile.mkdtemp(dir=self.work))
        (out / "in.m2ts").write_bytes(data)
        r = subprocess.run([str(x) for x in [*self.command, out / "in.m2ts", out, int(supported), *seeks]], env=self.env, capture_output=True, text=True, timeout=60)
        assert r.returncode == 0, (r.returncode, r.stdout[-2000:], r.stderr[-6000:])
        pads = {}
        for line in r.stdout.splitlines():
            if not line.startswith("PAD\t"):
                continue
            _, name, caps = line.split("\t")
            raw = (out / name).read_bytes()
            buffers = []
            at = 0
            while at < len(raw):
                data = raw.index(b"\n", at) + 1
                pts, dts, size = map(int, raw[at:data].split())
                at = data + size
                buffers.append((pts, dts, raw[data:at]))
            pads[int(name.split("_")[2], 16)] = caps, buffers
        return pads


def compare(got, want, what, whole=True):
    """The same buffers, and timestamps with a constant distance to those of the file."""
    if not whole:
        at = [w[2] for w in want].index(got[0][2])
        want = want[at:]
    assert len(got) == len(want), (what, "buffers", len(got), len(want))
    for i, (g, w) in enumerate(zip(got, want)):
        if g[2] != w[2]:
            j = next((j for j, x in enumerate(want) if x[2] == g[2]), None)
            raise AssertionError((what, "buffer", i, "is that of", j, len(g[2]), len(w[2]), w[2].startswith(g[2]), g[2].startswith(w[2])))
        for a, b in ((0, 0), (1, 1)):
            distance = lambda x, y, c: ((y[c] - x[c]) % 2**33 + 2**32) % 2**33 - 2**32
            assert abs((g[a] - got[0][a]) * 9 / 1e5 - distance(want[0], w, b)) < 2, (what, "timestamp", i)


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--plugin", type=Path, default=HERE.parents[2] / "demux-out/libgstmpegtsdemux.so")
    p.add_argument("--gst-libdir", type=Path, required=True, help="LG's GStreamer 1.24: lib directory with gstreamer-1.0/libgstcoreelements.so")
    p.add_argument("--cc", default="arm-linux-gnueabi-gcc")
    p.add_argument("--qemu", default="qemu-arm", help="empty: the plugin is for this machine")
    p.add_argument("--sysroot", type=Path, default=Path("/"))
    p.add_argument("--pkgconfig", type=Path, action="append", help="directory with .pc files (default: that of --gst-libdir)")
    a = p.parse_args()

    disc = [(MAIN, 0x24, b"\x05\x08HDMV\xff\x24\x61\x3f"), (EL, 0x24, b"\x05\x08HDMV\xff\x24\x61\x3f")]
    dovi = [(MAIN, 0x24, b""), (EL, 6, descriptor(7, MAIN))]
    other = [(0x111, 0x24, b""), (0x1ff, 6, descriptor(7, 0x111))]
    film = Film()
    N = len(film.units)
    GATE.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="m2ts-p7-") as d:
        t = Tester(a, Path(d))

        def join(what, tracks, film=film, seeks=(), alone=(), **k):
            """alone: these have an enhancement picture, but its PES packet only ends with the
            next one, and that is too late"""
            pads = t.demux(film.mux(tracks, **k), seeks)
            assert list(pads) == [tracks[0][0]], (what, list(pads))
            caps, got = pads[tracks[0][0]]
            assert "dolby-vision=(boolean)true" in caps and "dolby-vision-profile=(int)7" in caps, (what, caps)
            compare(got, film.expect({*k.get("no_el", ()), *alone}, k.get("no_main", ())), what, not seeks)
            print("PASS", what, len(got), flush=True)

        def apart(what, tracks, caps=(), supported=True, **k):
            pads = t.demux(film.mux(tracks, **k), supported=supported)
            assert list(pads) == [x[0] for x in tracks], (what, list(pads))
            assert "dolby-vision=(boolean)true" not in pads[tracks[0][0]][0], (what, pads[tracks[0][0]][0])
            compare(pads[tracks[0][0]][1], [(u[0], u[2], u[3]) for u in film.units], what)
            print("PASS", what, flush=True)

        GATE.touch()
        try:
            join("disc", disc)
            join("tsMuxeR", dovi)
            join("tsMuxeR, no Blu-ray", other, program=b"")
            join("enhancement layer first", [disc[1], disc[0]][::-1], ahead=1)
            for ahead in (-40, -5, 5, 40):
                join("enhancement layer %+d pictures" % ahead, disc, ahead=ahead)
            join("some are missing", disc, no_el=set(random.sample(range(N), 30)))
            join("some are missing on both sides", disc, no_el=set(range(20, 25)) | {70}, no_main={0, 22, 23, 90})
            join("it starts later", disc, no_el=set(range(30)))
            join("it ends early", disc, no_el=set(range(N - 60, N)), alone={N - 61})
            join("a long gap", disc, no_el=set(range(20, 100)), alone={19})
            join("it is announced, but not there", disc, no_el=set(range(N)))
            join("coded in different orders", disc, film=Film(same_order=False))
            join("the clock starts again", disc, film=Film(first=2**33 - 300000))
            for seeks in ([3000], [5000, 1000], [2000, 4000, 500, 5500]):
                join("jumps to %s" % seeks, disc, seeks=seeks)
            apart("another profile", [dovi[0], (EL, 6, descriptor(4, MAIN))])
            apart("depends on another track", [(MAIN + 1, 0x24, b""), (EL, 6, descriptor(7, MAIN))])
            apart("two videos, not from a disc", disc, program=b"")
            apart("TV without Dolby Vision", disc, supported=False)
            GATE.unlink()
            apart("without our RPU parser", disc)
        finally:
            GATE.unlink(missing_ok=True)


if __name__ == "__main__":
    random.seed(7)
    try:
        main()
    except (AssertionError, subprocess.SubprocessError) as error:
        print("FAIL", error, file=sys.stderr)
        sys.exit(1)
