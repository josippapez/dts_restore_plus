#!/usr/bin/env python3
"""Check the profile 7 MP4 join in the webOS 25 ARM reader under QEMU."""
import argparse
import os
import shlex
from pathlib import Path
import struct
import subprocess
import tempfile

RESTORE = Path(__file__).resolve().parents[3]
SETS = [bytes([t << 1, 1, t]) for t in (32, 33, 34)]
HEADERS = b''.join(struct.pack('>I', len(n) + 2) + b'\x7e\1' + n for n in SETS)


def words(*values):
    return struct.pack('>' + 'I' * len(values), *values)


def box(kind, data):
    return words(len(data) + 8) + kind + data


def track(number, samples, offsets, entry, scale, nal_size=4):
    # The pictures are synthetic. Only their length, type and order matter.
    width, height = (3840, 2160) if number == 1 else (1920, 1080)
    count = len(samples)
    step = scale // 24
    # Give the EL a gap at picture 19. Matching by sample index would shift
    # the rest of the track by one picture.
    times = [(count, step)] if number == 1 else [(18, step), (1, 2 * step), (count - 19, step)]
    duration = sum(n * delta for n, delta in times)
    tkhd = words(7, 0, 0, number, 0, duration // step) + bytes(52) + words(width << 16, height << 16)
    mdhd = words(0, 0, 0, scale, duration, 0)
    hdlr = words(0, 0) + b'vide' + bytes(13)
    video = bytes(7) + b'\1' + bytes(16) + struct.pack('>HH', width, height) + bytes(50)
    arrays = SETS + [b'\x4e\1\x80'] if entry == b'dvh1' else []
    config = b'\1' + bytes(20) + bytes([nal_size - 1, len(arrays)])
    for nal in arrays:
        config += struct.pack('>BHH', 128 | (nal[0] >> 1), 1, len(nal)) + nal
    video += box(b'hvcC', config)
    if number == 2:
        video += box(b'dvcC', bytes([1, 0, 7 << 1, 6 << 3 | 6, 6 << 4]) + bytes(19))
    tables = box(b'stsd', words(0, 1) + box(entry, video))
    tables += box(b'stts', words(0, len(times)) + b''.join(words(*t) for t in times))
    tables += box(b'stsc', words(0, 1, 1, 1, 1))
    tables += box(b'stsz', words(0, 0, count, *map(len, samples)))
    tables += box(b'stco', words(0, count, *offsets))
    media = box(b'mdhd', mdhd) + box(b'hdlr', hdlr) + box(b'minf', box(b'stbl', tables))
    return box(b'trak', box(b'tkhd', tkhd) + box(b'mdia', media))


def fixture(nal_size=4, dvh1=False, start=0):
    # The enhancement layer ends early. One malformed sample must affect only
    # its own picture. Wrap its other pictures in NAL 63 and keep each RPU.
    base = [words(6) + b'\x26\1' + words(i) for i in range(80)]
    extra, expected = [], []
    for i, picture in enumerate(base):
        expected.append(picture)
        if i == 19 or i >= 75:
            continue
        el = b'\x02\1' + words(i)
        rpu = (6).to_bytes(nal_size, 'big') + b'\x7c\1' + words(i)
        if i == 7:
            extra.append((100).to_bytes(nal_size, 'big') + el)
        else:
            extra.append(len(el).to_bytes(nal_size, 'big') + el + rpu)
            expected[-1] += words(len(el) + 2) + b'\x7e\1' + el + rpu

    if dvh1:
        expected[start] = base[start] + HEADERS + expected[start][len(base[start]):]
    ftyp = box(b'ftyp', b'isom' + words(0) + b'isom')
    payload, offsets = bytearray(), ([], [])
    order = [(i, 0, sample) for i, sample in enumerate(base)]
    order += [(i, 1, sample) for i, sample in enumerate(extra)]
    for _, index, sample in sorted(order):
        offsets[index].append(len(payload))
        payload.extend(sample)

    def moov(start):
        movie = box(b'mvhd', words(0, 0, 0, 24, len(base)) + bytes(80))
        movie += track(1, base, [start + n for n in offsets[0]], b'hvc1' if dvh1 else b'hev1', 24000)
        movie += track(2, extra, [start + n for n in offsets[1]], b'dvh1' if dvh1 else b'dvhe', 48000, nal_size)
        return box(b'moov', movie)

    data = ftyp + moov(len(ftyp) + len(moov(0)) + 8) + box(b'mdat', payload)
    return data, b''.join(base), b''.join(extra), b''.join(expected[start:])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sysroot', required=True, type=Path)
    parser.add_argument('--gst-prefix', required=True, type=Path)
    parser.add_argument('--sdk', required=True, type=Path)
    parser.add_argument('--plugin', type=Path, default=RESTORE / 'demux-out/libgstisomp4.so')
    args = parser.parse_args()
    prefix, root = args.gst_prefix.resolve(), args.sysroot.resolve()
    with tempfile.TemporaryDirectory(prefix='mp4-p7-') as directory:
        work = Path(directory)
        # qemu-arm -L resolves the P7 gate in this private tree.
        (work / 'lib').symlink_to(root / 'lib')
        gates = work / 'run/dts25'
        gates.mkdir(parents=True)
        (gates / 'p7-dv').touch()
        plugins = work / 'plugins'
        plugins.mkdir()
        for plugin in (args.plugin.resolve(), prefix / 'lib/gstreamer-1.0/libgstcoreelements.so'):
            (plugins / plugin.name).symlink_to(plugin)
        env = {k: v for k, v in os.environ.items() if not k.startswith('GST_')}
        env.update(GST_REGISTRY_FORK='no', GST_PLUGIN_SYSTEM_PATH_1_0='',
                   GST_DEBUG='qtdemux:5,GST_ELEMENT_PADS:4', GST_DEBUG_NO_COLOR='1',
                   G_DEBUG='fatal-criticals')
        qemu = ['qemu-arm', '-L', work, '-E',
                f'LD_LIBRARY_PATH={prefix}/lib:{root}/lib:{root}/usr/lib']
        command = [*qemu, prefix / 'bin/gst-launch-1.0', '-v', 'filesrc', 'location=input.mp4',
                   'smart-properties=smart-properties,dolby-vision-support=(boolean)true']
        for mode, queue in [('pull', []), ('push', ['!', 'queue'])]:
            for case in ('off', 'on', 'short lengths', 'rank zero', 'one layer', 'dvh1'):
                joined = case in ('on', 'dvh1', 'one layer')
                paths = [str(plugins)]
                if case not in ('off', 'one layer'):
                    paths.append(str(RESTORE / 'fel-out'))
                env['GST_PLUGIN_PATH_1_0'] = os.pathsep.join(paths)
                env['GST_REGISTRY_1_0'] = str(work / f'{mode}-{case}.bin')
                if case == 'rank zero':
                    env['GST_PLUGIN_FEATURE_RANK'] = 'dovifelparse:0'
                else:
                    env.pop('GST_PLUGIN_FEATURE_RANK', None)
                # A TV that decodes one layer: joined without the FEL plugin, for the RPU.
                own = gates / 'p7-own-rpu'
                own.write_text('base' if case == 'one layer' else 'rpu')
                data, base, extra, expected = fixture(2 if case == 'short lengths' else 4,
                                                      dvh1=case == 'dvh1')
                (work / 'input.mp4').write_bytes(data)
                pipeline = command + queue + ['!', 'qtdemux', 'name=d']
                for i in range(1 if joined else 2):
                    pipeline += [f'd.video_{i}', '!', 'filesink', 'async=false', f'location=out{i}']
                result = subprocess.run(pipeline, cwd=work, env=env, capture_output=True,
                                        text=True, timeout=20)
                if result.returncode or f'activating {mode}' not in result.stderr:
                    raise RuntimeError(result.stdout[-1500:] + result.stderr[-2500:])
                pads = result.stderr.count("adding pad 'video_")
                if pads != (1 if joined else 2) or 'dolby-vision-profile=(int)7' not in result.stdout:
                    raise RuntimeError(f'{mode} {case}: {pads} video pads\n{result.stdout}')
                if ('need-compositor=(boolean)true' in result.stdout) == joined:
                    raise RuntimeError(f'{mode} {case}: unexpected compositor caps')
                for i, payload in enumerate([expected] if joined else [base, extra]):
                    if (work / f'out{i}').read_bytes() != payload:
                        raise RuntimeError(f'{mode} {case}: video_{i} payload differs')
                print(f'PASS {mode}, {case}')

        # Reuse the transport stream probe. Its flush handler discards all
        # pre-seek output. At 24 fps a seek to one second starts at picture 24.
        tools = args.sdk.resolve() / 'bin'
        flags = subprocess.check_output([tools / 'pkg-config', '--cflags', '--libs',
                                         'gstreamer-1.0'], text=True)
        probe = work / 'probe'
        subprocess.run([tools / 'arm-webos-linux-gnueabi-gcc', '-o', probe,
                        RESTORE / 'src/test/m2ts-p7/probe.c', *shlex.split(flags)], check=True)
        data, _, _, expected = fixture(dvh1=True, start=24)
        (work / 'input.mp4').write_bytes(data)
        env.update(P7_PROBE_MP4='1', GST_DEBUG='0')
        # Joined for the FEL plugin, then without it for a TV that decodes one layer.
        for case, paths in [('dvh1', [plugins, RESTORE / 'fel-out']), ('one layer', [plugins])]:
            own.write_text('base' if case == 'one layer' else 'rpu')
            env.update(GST_PLUGIN_PATH_1_0=os.pathsep.join(map(str, paths)),
                       GST_REGISTRY_1_0=str(work / f'push-{case}.bin'))
            (work / 'video_0').unlink(missing_ok=True)
            subprocess.run([*qemu, probe, plugins / 'libgstcoreelements.so',
                            plugins / 'libgstisomp4.so', work / 'input.mp4', work, '1', '1000'],
                           env=env, check=True, timeout=30)
            actual = bytearray()
            with (work / 'video_0').open('rb') as stream:
                while line := stream.readline():
                    pts, dts, size = map(int, line.split())
                    if not actual and dts != 1000000000:
                        raise RuntimeError(f'Unexpected first DTS after seek: {dts}')
                    actual.extend(stream.read(size))
            if actual != expected:
                raise RuntimeError(f'{case}: parameter sets or pictures differ after seek')
            print(f'PASS {case} after seek')


if __name__ == '__main__':
    main()
