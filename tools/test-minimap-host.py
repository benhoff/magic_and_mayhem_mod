#!/usr/bin/env python3
"""Compare the live terrain request/reply slot with the PE32 planner model."""
import argparse
import ctypes as c
import hashlib
import json
import mmap
import os
from pathlib import Path
import struct
import subprocess
import time

from coverage_evidence import write_report
from minimap_host_launch import ROOT, SIZE, SOURCES, WORKER, supervise

MODEL = ('reconstruction/rendering/minimap_pixels.c', 'reconstruction/rendering/pixel_kernel.c')
DEPENDENCIES = (*SOURCES, *MODEL, 'reconstruction/rendering/minimap_pixels.h',
                'reconstruction/rendering/pixel_kernel.h', 'protocols/include/mnm/cpu_word_store_v1.h',
                'tools/test-minimap-host.py')
MAX_CELLS = 256**2
HISTORY = 128 + 3 * MAX_CELLS
REPLY = HISTORY + 2 * 2048 * 256


class Plane(c.Structure):
    _fields_ = [('pixels', c.POINTER(c.c_uint16)), ('width', c.c_uint32), ('height', c.c_uint32),
                ('stride', c.c_uint32), ('format', c.c_uint32)]


class Terrain(c.Structure):
    _fields_ = [(name, c.c_uint32) for name in ('width', 'height', 'x', 'y', 'orientation')] + [
        ('root_x', c.c_int32), ('root_y', c.c_int32), ('cells', c.c_char_p)]


class Store(c.Structure):
    _fields_ = [('offset', c.c_uint32), ('value', c.c_uint16)]


def exercise(channel, planner):
    serial = 0
    seen = dict(matched=0, words=0, refusals=0, background_uploads=0)
    stride, height = 620, 310
    history_stride, history_height = 520, 256
    dest = (c.c_uint16 * (stride * height))()
    old = (c.c_uint16 * (history_stride * history_height))()

    def request(w, h, x, y, view, fmt, background, upload, mask, *, root=(260, 16), refuse=False):
        nonlocal serial
        count = w * h
        cells = bytearray(3 * count)
        for i in range(count):
            hidden = 3 if mask < 0 else int(bool(mask) and (i * 31 + mask) % 5 < mask)
            struct.pack_into('<HB', cells, 3 * i, (i * 733 + serial * 487) % 65536, hidden)
        channel[128:128 + len(cells)] = cells
        if upload:
            channel[HISTORY:HISTORY + 2 * len(old)] = bytes(old)
            seen['background_uploads'] += 1
        struct.pack_into('<13I', channel, 32, w, h, x, y, view, *root, stride, height, fmt,
                         background, history_stride, history_height)
        struct.pack_into('<I', channel, 84, len(old) if upload else 0)
        serial += 1
        struct.pack_into('<I', channel, 20, serial)
        deadline = time.monotonic() + 3
        while struct.unpack_from('<I', channel, 24)[0] != serial:
            if time.monotonic() >= deadline:
                raise RuntimeError('Terrain worker reply deadline')
            time.sleep(.0001)
        result = struct.unpack_from('<I', channel, 28)[0]
        written, raster_ns = struct.unpack_from('<2I', channel, 88)
        if refuse:
            assert (result, written, raster_ns) == (2, 0, 0)
            seen['refusals'] += 1
            return
        assert result == 1 and written == count and raster_ns
        actual = list(struct.iter_unpack('<2I', channel[REPLY:REPLY + count * 8]))
        plan = (Store * count)()
        dst = Plane(dest, stride, height, stride, fmt)
        prior = Plane(old, history_stride, history_height, history_stride, fmt)
        terrain = Terrain(w, h, x, y, view, *root, bytes(cells))
        assert planner(c.byref(dst), c.byref(prior), c.byref(terrain), plan, count) == 1
        assert actual == [(store.offset, store.value) for store in plan]
        assert len({offset for offset, _ in actual}) == count
        seen['matched'] += 1
        seen['words'] += count

    # Same-size reload with a wholly different background. A missing new
    # background must refuse instead of taking hidden words from the prior map.
    for background, (w, h) in enumerate(((100, 100), (100, 100), (256, 256)), 1):
        for i in range(len(old)):
            old[i] = (i * 823 + background * 13) % 65536
        request(w, h, 0, 0, 0, 0, background, False, 0)
        request(w, h, 0, 0, 0, 0, background, False, 1, refuse=True)
        request(w, h, 0, 0, 0, 0, background, True, 1)
        for fmt in range(2):
            for view in range(4):
                for mask in (0, 2, 3, 5):
                    request(w, h, w - 1, h - 1, view, fmt, background, False, mask,
                            root=(260, 0))
        request(w, h, 0, 0, 0, 0, background, False, -1, refuse=True)
        request(w, h, 0, 0, 4, 0, background, False, 0, refuse=True)
        request(w, h, 0, 0, 0, 0, background, False, 0, root=(0, 0), refuse=True)
    return seen


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out, record = args.output.resolve(), args.report.resolve()
    if out.exists() or record.exists() or not out.is_relative_to(ROOT/'working') or not record.is_relative_to(ROOT/'research/runtime'):
        parser.error('Require fresh owned working output and research/runtime report paths')
    out.mkdir(parents=True)
    def sha(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()
    sources = {name: sha(ROOT/name) for name in DEPENDENCIES}
    report = dict(schema=1, success=False, sources=sources, commands=[], artifacts={})

    def run(command):
        report['commands'].append(list(map(str, command)))
        subprocess.run(command, cwd=ROOT, check=True)

    try:
        model = out/'minimap-model.so'
        run(['clang', '-shared', '-fPIC', '-O2', *MODEL, '-o', model])
        planner = c.CDLL(str(model)).mnm_minimap_terrain_plan
        planner.argtypes = [c.POINTER(Plane), c.POINTER(Plane), c.POINTER(Terrain),
                            c.POINTER(Store), c.c_uint32]
        for mode, flags in (('release', ['-O2']), ('sanitized', ['-O1', '-g', '-fsanitize=address,undefined'])):
            place = out/mode
            place.mkdir()
            worker = place/WORKER
            run(['clang++', '-std=c++17', '-Wall', '-Wextra', '-Werror', *flags,
                 *(name for name in SOURCES if name.endswith('.cpp')), '-o', worker])
            policy = dict(native_minimap_takeover=True, resident_world=True, directplay_dx6={},
                          minimap_host_terrain=dict(mode='native', worker_sha256=sha(worker),
                                                    sources={name: sources[name] for name in SOURCES}))
            with supervise(place, policy, {'MNM_MINIMAP_HOST': 'native'}):
                with (place/'minimap-terrain.bin').open('r+b') as stream:
                    with mmap.mmap(stream.fileno(), SIZE) as channel:
                        report[mode] = exercise(channel, planner)
            if (place/'minimap-terrain-worker.log').stat().st_size:
                raise RuntimeError('Terrain worker diagnostic or sanitizer error')
        report['success'] = all(sha(ROOT/name) == expected for name, expected in sources.items())
    except (AssertionError, OSError, RuntimeError, subprocess.SubprocessError) as error:
        report['error'] = repr(error)
    for path in sorted(out.rglob('*')):
        if path.is_file() and path.name != 'minimap-terrain.bin':
            artifact = record.with_name(record.stem + '-' + '-'.join(path.relative_to(out).parts) + '.bin')
            report['artifacts'][str(path.relative_to(out))] = dict(
                record=artifact.relative_to(ROOT).as_posix(), sha256=write_report(ROOT, artifact, path.read_bytes()))
    write_report(ROOT, record, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({key: report[key] for key in ('success', 'release', 'sanitized', 'error') if key in report}))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
