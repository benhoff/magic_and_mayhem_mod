#!/usr/bin/env python3
"""Exercise automatic ordinary routing with the retained stock-budget slices."""
import argparse
import mmap
import os
from pathlib import Path
import struct
import subprocess
import tempfile
from unittest.mock import patch

from importlib.util import module_from_spec, spec_from_file_location

SPEC = spec_from_file_location('ordinary_fixture', Path(__file__).with_name('test-ordinary-route-worker.py'))
fixture = module_from_spec(SPEC)
SPEC.loader.exec_module(fixture)

from coverage_evidence import read_bytes, read_json
import ordinary_route_launch as launch


def crc32c(data):
    table = []
    for value in range(256):
        for _ in range(8):
            value = (value >> 1) ^ (0x82f63b78 if value & 1 else 0)
        table.append(value)
    state = 0xffffffff
    for byte in data:
        state = table[(state ^ byte) & 255] ^ (state >> 8)
    return state ^ 0xffffffff


def capture(report):
    proof = read_json(report)
    route = proof['results']['delivery']['routes'][0]
    result = []
    for ticket in route['tickets']:
        raw = read_bytes(Path(proof['replies'][str(ticket)]['record']))
        old = launch.HEADER.unpack_from(raw)
        world = raw[652:652 + old[7]]
        result.append((old, raw[128:652], world, crc32c(world)))
    return result


def compact(slices):
    windowed = []
    for header, route, world, _ in slices:
        directory = struct.unpack_from('<7I', world, 64)
        cells_at = 92 + sum(directory[:2])
        object_at = cells_at + sum(directory[2:4])
        x, y = struct.unpack_from('<2I', world, object_at+8)
        cells = bytearray()
        for z in range(25):
            for local_y in range(-20, 21):
                for local_x in range(-20, 21):
                    index = z*10000 + ((y+local_y)%100)*100 + (x+local_x)%100
                    at = cells_at + index*12
                    cells.extend(world[at:at+12])
        result = bytearray(world[:cells_at]) + cells + world[cells_at+directory[2]:]
        result[:8] = b'MNMWLD02'
        struct.pack_into('<I', result, 72, len(cells))
        windowed.append((header, route, result, crc32c(result)))
    return windowed


def worker_cases(worker, slices):
    with tempfile.NamedTemporaryFile() as stream:
        stream.write(launch.header(launch.AUTOMATIC_SLOT, 0, 3))
        stream.truncate(launch.SIZE)
        stream.flush()
        with mmap.mmap(stream.fileno(), launch.SIZE) as channel:
            child = subprocess.Popen([str(worker), stream.name, str(os.getpid())])
            try:
                fixture.wait(channel, 4, 1, child)

                def request(ticket, index, init, prior, tick, *, actor=5, epoch=2, crc_flip=0):
                    old, route, world, checksum = slices[index]
                    channel[652:652 + len(world)] = world
                    struct.pack_into('<8I', channel, 28, len(world),
                                     epoch, *old[9:12], tick, old[13], checksum ^ crc_flip)
                    struct.pack_into('<2I', channel, 76, init, prior)
                    struct.pack_into('<I', channel, 92, actor)
                    struct.pack_into('<I', channel, 20, ticket)
                    fixture.wait(channel, 6, ticket, child)
                    reply = launch.HEADER.unpack_from(channel)
                    if reply[15]:
                        assert reply[15:19] == old[15:19]
                        assert reply[21:23] == old[21:23]
                        assert channel[128:652] == route
                    return reply[15]

                assert request(1, 1, 0, 0, 1) == 0
                assert request(2, 0, 1, 0, 2) == 2
                assert request(3, 1, 0, 2, 3, actor=22) == 0
                assert request(4, 0, 1, 0, 4) == 2
                assert request(5, 1, 0, 4, 5, epoch=3) == 0
                assert request(6, 0, 1, 0, 6) == 2
                assert request(7, 1, 0, 6, 6) == 0
                assert request(8, 0, 1, 0, 7, crc_flip=1) == 0
                assert request(9, 0, 1, 0, 8) == 2
                assert request(10, 1, 0, 9, 9) == 1
                assert launch.HEADER.unpack_from(channel)[29] > 0
            finally:
                launch.stop(child)


def policy_cases():
    meta = dict(origin='menu_action_bridge', resident_world=True, rts_controls=True,
                source_sha256='40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168',
                crowd_navigation=True, crowd_yield=True, crowd_hold_move=True, combat_approach=True)
    env = {launch.PUBLIC: '1'}
    assert launch.selection(meta, env) == launch.AUTOMATIC_SLOT
    assert launch.selection(meta, {**env, launch.MODE: '0'}) is None
    assert launch.selection(meta, {**env, 'MNM_COMBAT_TRACE_ACTIVE': '1'}) is None
    assert launch.selection(dict(meta, source_sha256='0' * 64), env) is None
    assert launch.selection(dict(meta, resident_world=False), env) is None
    with patch.object(launch, 'validate', side_effect=ValueError('fixture unavailable')):
        with launch.supervise(Path.cwd(), meta, env):
            assert launch.CHANNEL not in env
        launch.authorize(Path.cwd(), meta, env)
        assert launch.CHANNEL not in env


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('worker', type=Path)
    parser.add_argument('stock_report', type=Path)
    args = parser.parse_args()
    assert crc32c(b'123456789') == 0xe3069283
    binary = args.worker.resolve(strict=True)
    slices = capture(args.stock_report)
    worker_cases(binary, slices)
    worker_cases(binary, compact(slices))
    policy_cases()
    print('Automatic ordinary route worker and launch controls passed')
