#!/usr/bin/env python3
"""Compare the live terrain request/reply slot with the PE32 planner model."""
import argparse
import ctypes as c
import hashlib
import json
import mmap
import os
from pathlib import Path
from statistics import median
import struct
import subprocess
import time

from coverage_evidence import write_report
from minimap_host_launch import (COMPOSITION_BORDER, COMPOSITION_CREATURES, COMPOSITION_SIZE,
                                 ROOT, SIZE, SOURCES, WORKER, LIGHT_NAME, LIGHT_SIZE, NAME,
                                 WAKE_FILE, WAKE_SUFFIX, authorize, supervise)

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


class View(c.Structure):
    _fields_ = [(name, c.c_int32) for name in
                ('width', 'height', 'cx', 'cy', 'rw', 'rh', 'ox', 'oy', 'orientation')]


class Camera(c.Structure):
    _fields_ = [('width', c.c_int32), ('height', c.c_int32), ('directions', c.c_int32 * 8),
                ('border', c.c_uint32), ('colour', c.c_uint16)]


def compare_composition(channel, model, light=None):
    serial = 0
    words = 0
    refusals = shared_matches = 0
    stride, height = 160, 96
    grid_width, grid_height = 32, 28
    old = (c.c_uint16 * (stride * height))()
    dest = (c.c_uint16 * len(old))()
    plan = (Store * (grid_width * grid_height))()
    origin = c.addressof(dest)
    stores = []
    callback_type = c.CFUNCTYPE(None, c.c_void_p, c.c_uint16)
    sink = callback_type(lambda address, colour: stores.append((address - origin, colour)))
    model.mnm_minimap_camera_with_store.argtypes = [c.POINTER(Plane), c.POINTER(View), c.POINTER(Camera), callback_type]
    model.mnm_minimap_cell_with_store.argtypes = [c.POINTER(Plane), c.POINTER(View), c.c_int32, c.c_int32,
                                                 c.c_uint16, c.c_uint32, c.POINTER(c.c_uint32), callback_type]
    model.mnm_minimap_creature_with_store.argtypes = [c.POINTER(Plane), c.c_int32, c.c_int32, c.c_uint16, callback_type]

    def request(terrain_view, outline_view, fmt, generation, upload, mask, *, border=0, pings=False, many=False, fog=True, concealed=-127, bad=None, bad_fog=False, bad_ref=None, rectangular=False):
        nonlocal serial, words, refusals, shared_matches
        width, height = (grid_height, grid_width) if rectangular else (grid_width, grid_height)
        w, h, cx, cy, rw, rh = width, height, width - 2, 3, width, height
        root_x, root_y = 75, 25
        ox = 75 if not outline_view else stride - (rw if outline_view == 3 else rh) - 8
        oy = 25 if not outline_view else 6
        viewport = (1024, 384)
        corners = (-1, -1, 1, -1, -1, 1, 1, 1)
        palette = [0x1234 + i * 211 for i in range(9)]
        markers = [(4, 7, 1, 0), (4, 7, 7, 1), (2, 5, 3, 1)]
        if many:
            markers *= 85
        creatures = [(4, 7, -1), (10, 8, -127), (2, 5, 127)]
        cells = bytearray(3 * w * h)
        resolved = bytearray(len(cells))
        for i in range(w * h):
            sample = -127 if (i + mask) % 7 < mask else (-128, -1, 0, 127)[i % 4]
            colour = (i * 233 + serial) % 65536
            struct.pack_into('<HB', cells, i * 3, colour, sample & 255)
            struct.pack_into('<HB', resolved, i * 3, colour, fog and sample == concealed)
        shared = light is not None and fog
        if light is not None:
            struct.pack_into('<4I', channel, COMPOSITION_SIZE, 0, 0, 0, 0)
        if shared:
            # Interleave two terrain planes and keep a third for the independently
            # selected creature heights. Three paired planes cover five map layers.
            count = w * h
            packed = bytearray(count * 5 // 2)
            samples = bytearray([0x80]) * (3 * count)
            for i in range(count):
                plane = i & 1
                packed[2*i:2*i+2] = cells[3*i:3*i+2]
                packed[2*count+i//2] |= plane << ((i & 1) * 4)
                samples[plane*count+i] = cells[3*i+2]
            for x, y, sample in creatures:
                samples[2*count+y*w+x] = sample & 255
            light_tick = serial + 3
            publication = 2 * (serial + 1)
            struct.pack_into('<6I', light, 12, publication, generation, light_tick, w, h, 5)
            light[64:64+len(samples)] = samples
            reference = [publication, generation, light_tick, 5]
            if bad_ref == 'plane':
                packed[2*count] |= 15
            elif bad_ref is not None:
                reference[bad_ref] ^= 2 if bad_ref==0 else 1
            struct.pack_into('<4I', channel, COMPOSITION_SIZE, *reference)
            channel[128:128+len(packed)] = packed
        else:
            channel[128:128 + len(cells)] = cells
        if upload:
            for i in range(len(old)):
                old[i] = (i * 17 + generation * 413) % 65536
            channel[HISTORY:HISTORY + len(old) * 2] = bytes(old)
        struct.pack_into('<13I', channel, 32, w, h, cx, cy, terrain_view, root_x, root_y,
                         stride, len(old) // stride, fmt, generation, stride, len(old) // stride)
        struct.pack_into('<I', channel, 84, len(old) if upload else 0)
        struct.pack_into('<2Ii', channel, 96, 1, 2 if bad_fog else fog, concealed)
        struct.pack_into('<6I8i2I9I', channel, SIZE, outline_view, rw, rh, *viewport,
                         len(markers) | len(creatures) << 16, *corners, ox, oy, *palette)
        for i, marker in enumerate(markers):
            struct.pack_into('<4I', channel, SIZE + 4 * (25 + i * 4), *marker)
        for i, (x, y, sample) in enumerate(creatures):
            row_bound = not (fog and sample == concealed)
            struct.pack_into('<3I', channel, SIZE + 4 * (COMPOSITION_CREATURES + i * 3),
                             x, y, (2 if shared else sample & 255) | (row_bound << 8))
        struct.pack_into('<4I', channel, SIZE + 4 * COMPOSITION_BORDER,
                         border, 2 if pings else 0, int(pings), 24 if pings else 0)
        if pings:
            struct.pack_into('<4i', channel, SIZE + 4 * (COMPOSITION_BORDER + 4), 0, 24, -3, 23)
        if bad is not None:
            struct.pack_into('<I', channel, SIZE + 4 * bad[0], bad[1])
        serial += 1
        struct.pack_into('<I', channel, 20, serial)
        deadline = time.monotonic() + 3
        while struct.unpack_from('<I', channel, 24)[0] != serial:
            if time.monotonic() >= deadline:
                raise RuntimeError('Composition worker reply deadline')
            time.sleep(.0001)
        result = struct.unpack_from('<I', channel, 28)[0]
        written, raster_ns = struct.unpack_from('<2I', channel, 88)
        if bad is not None or bad_fog or bad_ref is not None:
            assert (result, written, raster_ns) == (2, 0, 0)
            refusals += 1
            return
        assert result == 1 and written and raster_ns
        dst = Plane(dest, stride, len(dest) // stride, stride, fmt)
        prior = Plane(old, stride, len(old) // stride, stride, fmt)
        hidden = resolved[2::3]
        signature = 2166136261
        for bit in hidden:
            signature = ((signature ^ bit) * 16777619) & 0xffffffff
        visible = sum(not (fog and value == concealed) for _, _, value in creatures)
        assert struct.unpack_from('<3I', channel, 108) == (sum(hidden), signature, visible)
        terrain = Terrain(w, h, cx, cy, terrain_view, root_x, root_y, bytes(resolved))
        assert model.mnm_minimap_terrain_plan(c.byref(dst), c.byref(prior), c.byref(terrain), plan, len(plan))
        stores[:] = [(item.offset, item.value) for item in plan]
        view = View(w, h, cx, cy, rw, rh, ox, oy, outline_view)
        camera = Camera(*viewport, (c.c_int32 * 8)(*corners), border, 0x6260 if fmt else 0xc4c0)
        assert model.mnm_minimap_camera_with_store(c.byref(dst), c.byref(view), c.byref(camera), sink)
        view.orientation = terrain_view
        for x, y, colour, ring in markers:
            offset = c.c_uint32()
            assert model.mnm_minimap_cell_with_store(c.byref(dst), c.byref(view), x, y,
                                                     palette[colour], ring, c.byref(offset), sink)
        for x, y, sample in creatures:
            if fog and sample == concealed:
                continue
            u, v = (x + w // 2 - cx) % w, (y + h // 2 - cy) % h
            u, v = [(u, v), (v, rw-u), (rw-u, rh-v), (rh-v, u)][terrain_view]
            assert model.mnm_minimap_creature_with_store(c.byref(dst), ox + u - v, oy + (u + v)//2,
                                                         0x7e00 if fmt else 0xfc00, sink)
        if pings:
            for x, y in ((0, 24), (-3, 23)):
                for dx, dy in ((0, 0), (0, 0), (1, 0), (-1, 0)):
                    offset = ((oy + y + dy) * stride + ox + x + dx) * 2
                    stores.append((offset, 0x03ff if fmt else 0x07ff))
        final = dict(stores)
        actual = list(struct.iter_unpack('<2I', channel[REPLY:REPLY + written * 8]))
        assert actual == [(offset, final[offset]) for offset, _ in stores]
        words += written
        shared_matches += shared

    for generation in range(1, 3):
        request(0, 0, 0, generation, True, 2)
        for terrain in range(4):
            for outline in range(4):
                for fmt in range(2):
                    request(terrain, outline, fmt, generation, False, (terrain + outline + fmt) % 6)
    for terrain in range(4):
        for outline in range(4):
            for fmt in range(2):
                request(terrain, outline, fmt, 2, False, 3, border=1, pings=True, many=True)
    request(0, 0, 0, 3, False, 5, fog=False)
    request(0, 0, 0, 3, True, 5)
    for concealed in (-128, -1, 0, 127, 129, -129):
        request(0, 0, 0, 3, False, 5, concealed=concealed)
    for fmt in range(2):
        request(0, 0, fmt, 3, False, 5, border=1, pings=True, rectangular=True)
    request(0, 0, 0, 4, False, 5, bad_fog=True)
    for bad in ((0, 4), (5, 256), (6, 0), (16, 65536), (27, 9),
                (COMPOSITION_CREATURES + 2, 2), (COMPOSITION_CREATURES + 2, 512), (COMPOSITION_BORDER, 2),
                (COMPOSITION_BORDER + 1, 65), (COMPOSITION_BORDER + 2, 16),
                (COMPOSITION_BORDER + 4, 0x80000000)):
        request(0, 0, 0, 2, False, 1, pings=True, bad=bad)
    if light is not None:
        for bad_ref in (0, 1, 2, 3, 'plane'):
            request(0, 0, 0, 3, False, 5, bad_ref=bad_ref)
        request(0, 0, 0, 3, True, 5)
    return dict(matched=serial-refusals, words=words, refusals=refusals,
                shared_matches=shared_matches)


def time_composition(channel):
    """Interleave identical synthetic requests with and without the overlays."""
    serial = struct.unpack_from('<I', channel, 24)[0]
    cells = bytearray(100 * 100 * 3)
    for i in range(100 * 100):
        struct.pack_into('<HB', cells, i * 3, i * 313 % 65536, int(i * 1877 % 10000 < 1301))
    channel[128:128 + len(cells)] = cells
    prior = struct.pack('<20000H', *(i * 301 % 65536 for i in range(20000)))
    channel[HISTORY:HISTORY + len(prior)] = prior
    struct.pack_into('<13I', channel, 32, 100, 100, 35, 56, 2, 260, 6, 800, 600, 0, 3, 200, 100)
    struct.pack_into('<6I8i2I9I', channel, SIZE, 0, 100, 100, 800, 600,
                     8 | 12 << 16, -1, -1, -1, 1, 1, -1, 1, 1, 260, 6,
                     *(0x1000 + i * 39 for i in range(9)))
    for i in range(8):
        struct.pack_into('<4I', channel, SIZE + (25 + 4 * i) * 4, 30 + i, 50, i, i % 2)
    struct.pack_into('<2I', channel, 100, 1, 1)
    for i in range(12):
        struct.pack_into('<3I', channel, SIZE + (COMPOSITION_CREATURES + 3 * i) * 4,
                         40, 50 + i, 0x100 | (i % 4 == 0))
    struct.pack_into('<4I', channel, SIZE + 4 * COMPOSITION_BORDER, 0, 0, 0, 0)
    result = [[], []]
    for i in range(328):
        arm = (i + i // 2) % 2
        struct.pack_into('<I', channel, 84, len(prior) // 2 if not i else 0)
        struct.pack_into('<I', channel, 96, arm)
        serial += 1
        start = time.perf_counter_ns()
        struct.pack_into('<I', channel, 20, serial)
        while struct.unpack_from('<I', channel, 24)[0] != serial:
            if time.perf_counter_ns() - start > 3_000_000_000:
                raise RuntimeError('Composition timing reply deadline')
            time.sleep(.0001)
        duration = time.perf_counter_ns() - start
        assert struct.unpack_from('<I', channel, 28)[0] == 1
        written, raster_ns = struct.unpack_from('<2I', channel, 88)
        assert written == 10000 + arm * (32 + 4 * 4 + 4 * 8 + 9 * 13)
        if i >= 8:
            result[arm].append((duration, raster_ns))
    return {name: dict(updates=len(samples), median_round_trip_ns=median(x[0] for x in samples),
                       median_raster_ns=median(x[1] for x in samples))
            for name, samples in zip(('terrain_only', 'composition'), result)}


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
    wake_mode = parser.add_mutually_exclusive_group()
    wake_mode.add_argument('--reply-wake', dest='wake_override', action='store_const', const='1')
    wake_mode.add_argument('--poll', dest='wake_override', action='store_const', const='0')
    args = parser.parse_args()
    out, record = args.output.resolve(), args.report.resolve()
    if out.exists() or record.exists() or not out.is_relative_to(ROOT/'working') or not record.is_relative_to(ROOT/'research/runtime'):
        parser.error('Require fresh owned working output and research/runtime report paths')
    out.mkdir(parents=True)
    def sha(path):
        return hashlib.sha256(path.read_bytes()).hexdigest()
    sources = {name: sha(ROOT/name) for name in DEPENDENCIES}
    wake = {} if args.wake_override is None else {'MNM_MINIMAP_REPLY_WAKE': args.wake_override}
    legacy_wake = args.wake_override == '1'
    shared_wake = args.wake_override != '0'
    report = dict(schema=1, success=False, sources=sources, commands=[], artifacts={},
                  reply_wake=legacy_wake, shared_light_reply_wake=shared_wake,
                  reply_wake_override=args.wake_override)

    def verify_wake(directory, channel, enabled):
        sidecar = directory/(NAME + WAKE_SUFFIX)
        if not enabled:
            assert not sidecar.exists()
            return
        notify = sidecar/WAKE_FILE
        sequence = struct.unpack_from('<I', channel, 24)[0]
        assert sequence > 0
        expected = (b'MNMACK01', 1, sequence & 255)
        deadline = time.monotonic() + 2
        while struct.unpack('<8sIB3x', notify.read_bytes()) != expected:
            if time.monotonic() >= deadline:
                raise RuntimeError('Missing minimap reply notification')
            time.sleep(.001)

    def run(command):
        report['commands'].append(list(map(str, command)))
        subprocess.run(command, cwd=ROOT, check=True)

    try:
        model = out/'minimap-model.so'
        run(['clang', '-shared', '-fPIC', '-O2', *MODEL, '-o', model])
        library = c.CDLL(str(model))
        planner = library.mnm_minimap_terrain_plan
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
            if legacy_wake:
                policy['minimap_host_terrain']['reply_wake'] = True
            with supervise(place, policy, {'MNM_MINIMAP_HOST': 'native', **wake}):
                with (place/'minimap-terrain.bin').open('r+b') as stream:
                    with mmap.mmap(stream.fileno(), SIZE) as channel:
                        report[mode] = exercise(channel, planner)
                        verify_wake(place, channel, legacy_wake)
            if (place/'minimap-terrain-worker.log').stat().st_size:
                raise RuntimeError('Terrain worker diagnostic or sanitizer error')
            composed = out/('composition-'+mode)
            composed.mkdir()
            os.link(worker, composed/WORKER)
            policy['minimap_host_terrain']['mode'] = 'compose'
            with supervise(composed, policy, {'MNM_MINIMAP_HOST': 'compose', **wake}):
                with (composed/'minimap-terrain.bin').open('r+b') as stream:
                    with mmap.mmap(stream.fileno(), COMPOSITION_SIZE) as channel:
                        report['composition_'+mode] = compare_composition(channel, library)
                        if mode == 'release':
                            report['synthetic_worker_timing'] = time_composition(channel)
                        verify_wake(composed, channel, legacy_wake)
            shared = out/('published-light-'+mode)
            shared.mkdir()
            os.link(worker, shared/WORKER)
            policy['live_terrain_handoff'] = {'plan_map': 'cache'}
            policy['minimap_host_terrain']['shared_light'] = True
            if shared_wake:
                policy['minimap_host_terrain']['reply_wake'] = True
            environment = {'MNM_MINIMAP_HOST': 'compose', **wake}
            with supervise(shared, policy, environment):
                authorize(shared, policy, environment)
                assert environment.get('MNM_MINIMAP_HOST_REPLY_WAKE') == ('1' if shared_wake else None)
                with (shared/'minimap-terrain.bin').open('r+b') as slot, (shared/LIGHT_NAME).open('r+b') as field:
                    with mmap.mmap(slot.fileno(), COMPOSITION_SIZE + 16) as channel, mmap.mmap(field.fileno(), LIGHT_SIZE) as light:
                        report['shared_light_'+mode] = compare_composition(channel, library, light)
                        verify_wake(shared, channel, shared_wake)
            for directory in (composed, shared):
                if (directory/'minimap-terrain-worker.log').stat().st_size:
                    raise RuntimeError('Composition worker diagnostic or sanitizer error')
        report['success'] = all(sha(ROOT/name) == expected for name, expected in sources.items())
    except (AssertionError, OSError, RuntimeError, subprocess.SubprocessError) as error:
        report['error'] = repr(error)
    for path in sorted(out.rglob('*')):
        if path.is_file() and path.name != 'minimap-terrain.bin':
            artifact = record.with_name(record.stem + '-' + '-'.join(path.relative_to(out).parts) + '.bin')
            report['artifacts'][str(path.relative_to(out))] = dict(
                record=artifact.relative_to(ROOT).as_posix(), sha256=write_report(ROOT, artifact, path.read_bytes()))
    write_report(ROOT, record, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps({key: report[key] for key in
                      ('success', 'release', 'sanitized', 'composition_release', 'composition_sanitized',
                       'shared_light_release', 'shared_light_sanitized', 'synthetic_worker_timing', 'error')
                      if key in report}))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
