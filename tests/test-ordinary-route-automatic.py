#!/usr/bin/env python3
"""Exercise automatic ordinary routing with the retained stock-budget slices."""
import argparse
import mmap
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time
from unittest.mock import patch

from importlib.util import module_from_spec, spec_from_file_location

SPEC = spec_from_file_location('ordinary_fixture', Path(__file__).with_name('test-ordinary-route-worker.py'))
fixture = module_from_spec(SPEC)
SPEC.loader.exec_module(fixture)
TIMING_SPEC = spec_from_file_location(
    'capture_timing', Path(__file__).resolve().parents[1]/'tools/read-ordinary-capture-timing.py')
capture_timing = module_from_spec(TIMING_SPEC)
TIMING_SPEC.loader.exec_module(capture_timing)

from coverage_evidence import read_bytes, read_json
import ordinary_route_launch as launch
from live_terrain_handoff import RING_BYTES, RING_STRIDE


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


def compact(slices, layers=25):
    windowed = []
    for header, route, world, _ in slices:
        directory = struct.unpack_from('<7I', world, 64)
        layers_at = 92 + directory[0]
        cells_at = layers_at + directory[1]
        object_at = cells_at + sum(directory[2:4])
        assert layers * 4 <= directory[1]
        x, y = struct.unpack_from('<2I', world, object_at+8)
        cells = bytearray()
        for z in range(layers):
            for local_y in range(-20, 21):
                for local_x in range(-20, 21):
                    index = z*10000 + ((y+local_y)%100)*100 + (x+local_x)%100
                    at = cells_at + index*12
                    cells.extend(world[at:at+12])
        result = bytearray(world[:layers_at + layers*4]) + cells + world[cells_at+directory[2]:]
        result[:8] = b'MNMWLD02'
        struct.pack_into('<I', result, 20, layers)
        struct.pack_into('<2I', result, 68, layers*4, len(cells))
        windowed.append((header, route, result, crc32c(result)))
    return windowed


def worker_cases(worker, slices, *, refused=None):
    with tempfile.NamedTemporaryFile() as stream:
        stream.write(launch.header(launch.AUTOMATIC_SLOT, 0, 3))
        stream.truncate(launch.SIZE)
        stream.flush()
        with mmap.mmap(stream.fileno(), launch.SIZE) as channel:
            child = subprocess.Popen([str(worker), stream.name, str(os.getpid())])
            try:
                fixture.wait(channel, 4, 1, child)
                timing_at = launch.SIZE - capture_timing.TIMING_SIZE
                struct.pack_into('<I', channel, 25 * 4, 10_000_000)
                timing = struct.pack('<10I', 0x3154434f, 1, 11, 489948, 54000, 22000,
                                     4000, 8000, 20000, 1)
                channel[timing_at:timing_at + len(timing)] = timing

                def request(ticket, index, init, prior, tick, *, actor=5, epoch=2,
                            crc_flip=0, fixtures=slices):
                    old, route, world, checksum = fixtures[index]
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
                if refused is not None:
                    assert request(11, 0, 1, 0, 10, fixtures=refused) == 0
                assert launch.HEADER.unpack_from(channel)[29] > 0
                assert channel[timing_at:timing_at + len(timing)] == timing
                [profile] = capture_timing.read_capture_timing(Path(stream.name))
                assert profile == dict(order=11, packet_bytes=489948, total_us=5400, cells_us=2200,
                                       catalog_us=400, checksum_us=800, other_us=2000,
                                       capture_missed_deadline=True)
                struct.pack_into('<I', channel, timing_at + 4, 65)
                try:
                    capture_timing.read_capture_timing(Path(stream.name))
                except ValueError:
                    pass
                else:
                    raise AssertionError('Accepted an out-of-bounds profile row count')
            finally:
                launch.stop(child)


def terrain_cases(worker, full_slices, windowed_slices):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        path = root/'terrain-channel.bin'
        projection = root/'navigation.bin'
        with path.open('wb') as target:
            target.write(struct.pack('<8s6I', b'MNMTR001', RING_BYTES, RING_STRIDE, 0, 0, 1, 1))
            target.truncate(RING_BYTES)

        def publish(sequence, revision, world, *, changed=False, generation=9):
            rows, layers, cells, catalog = struct.unpack_from('<4I', world, 64)
            start = 92 + rows + layers
            count = catalog//356
            data = bytearray(struct.pack('<4s7I', b'TNV1', sequence, generation, revision, 100, 100, 25, count))
            for definition, _, _, _, links, flags in struct.iter_unpack('<6H', world[start:start+cells]):
                data.extend(struct.pack('<2I', definition | ((links & 0x3f00)<<16), flags & 0xfffc))
            if changed:
                # Alter a navigation-relevant class while keeping the shape and identity valid.
                data.extend(struct.pack('<2I', struct.unpack_from('<I',world,start+cells+0x94)[0] ^ 1, 0))
            for at in range(start+cells+(356 if changed else 0), start+cells+catalog, 356):
                data.extend(struct.pack('<2I', struct.unpack_from('<I',world,at+0x94)[0], world[at+0xb0]&8))
            temporary = projection.with_suffix('.new')
            temporary.write_bytes(data)
            temporary.replace(projection)
            rows_at = 64 + 256 + (100 + 25)*4
            record = bytearray(rows_at + count*88 + cells + 8)
            struct.pack_into('<8s8I', record, 0, b'MNMTH001', 1, len(record), sequence,
                             generation, 4 if revision else 3, 100, 100, 25)
            struct.pack_into('<I', record, 40, count)
            for index in range(count):
                source = start + cells + index*356
                target = rows_at + index*88
                record[target+80:target+84] = world[source+0x94:source+0x98]
                record[target+85] = world[source+0xb0]
            struct.pack_into('<2I', record, len(record)-8, sequence, len(record))
            with path.open('r+b') as ring:
                os.pwrite(ring.fileno(),record,64 + ((sequence-1)%4)*RING_STRIDE)

        with tempfile.NamedTemporaryFile(dir=root) as stream, path.open('r+b') as ring:
            stream.write(launch.header(launch.AUTOMATIC_SLOT, 0, 3))
            stream.truncate(launch.SIZE)
            stream.flush()
            with mmap.mmap(stream.fileno(), launch.SIZE) as channel, (root/'worker.log').open('w+') as log:
                child = subprocess.Popen([worker, stream.name, str(os.getpid()), path, '--terrain-log'], stdout=log)
                try:
                    fixture.wait(channel,4,1,child)

                    def request(ticket, index, previous, *, reference=0, decline=False, changed_cell=False):
                        old, route, world, checksum = windowed_slices[index]
                        if reference:
                            rows, layers, cells, catalog = struct.unpack_from('<4I', world, 64)
                            at = 92 + rows + layers + cells
                            world = bytearray(world[:at]) + struct.pack('<2I', reference, catalog//356) + world[at+catalog:]
                            world[:8] = b'MNMWLD03'
                            struct.pack_into('<I', world, 76, 8)
                            if changed_cell:
                                world[92+rows+layers+10] ^= 4  # Change a structural flag.
                            checksum = crc32c(world)
                        channel[652:652+len(world)] = world
                        struct.pack_into('<8I',channel,28,len(world),2,*old[9:12],ticket,old[13],checksum)
                        struct.pack_into('<2I',channel,76,int(not previous),previous)
                        struct.pack_into('<I',channel,92,5)
                        struct.pack_into('<I',channel,20,ticket)
                        fixture.wait(channel,6,ticket,child)
                        reply=launch.HEADER.unpack_from(channel)
                        if decline:
                            assert reply[15] == 0
                        else:
                            assert reply[15:19]==old[15:19] and reply[21:23]==old[21:23]
                            assert channel[128:652]==route

                    publish(1,0,full_slices[0][2]); os.pwrite(ring.fileno(),struct.pack('<2I',1,1),16)
                    request(1,0,0)
                    publish(2,1,full_slices[1][2]); os.pwrite(ring.fileno(),struct.pack('<2I',2,2),16)
                    request(2,1,1)
                    os.pwrite(ring.fileno(),struct.pack('<I',3),16)
                    request(3,0,0)  # A producer commit awaiting consumption.
                    publish(3,2,full_slices[1][2],changed=True)
                    os.pwrite(ring.fileno(),struct.pack('<I',3),20)
                    request(4,1,3)  # Cached classification disagrees.
                    os.pwrite(ring.fileno(),struct.pack('<I',2),28)
                    request(5,0,0)  # Worker loss restores the packet path.
                    os.pwrite(ring.fileno(),struct.pack('<I',1),28)
                    publish(4,3,full_slices[0][2])
                    os.pwrite(ring.fileno(),struct.pack('<2I',4,4),16)
                    os.pwrite(ring.fileno(),struct.pack('<I',1),32)
                    request(6,0,0)  # An edit is in progress before publication.
                    request(7,0,0,reference=4,decline=True)
                    os.pwrite(ring.fileno(),struct.pack('<I',0),32)
                    request(8,0,0,reference=4,changed_cell=True)  # Use the catalog with the live cell window.
                    request(9,0,0,reference=3,decline=True)
                    request(10,0,0,reference=4)
                    publish(5,4,full_slices[1][2])
                    os.pwrite(ring.fileno(),struct.pack('<2I',5,5),16)
                    request(11,1,10,reference=5)  # Resume on the latest edit.
                    publish(6,5,full_slices[0][2],changed=True)
                    os.pwrite(ring.fileno(),struct.pack('<2I',6,6),16)
                    request(12,0,0,reference=6,decline=True)
                    projection.unlink()  # Release the current map.
                    os.pwrite(ring.fileno(),struct.pack('<2I',7,7),16)
                    request(13,0,0,reference=7,decline=True)
                    request(14,0,0)
                    publish(8,0,full_slices[0][2],generation=10)
                    os.pwrite(ring.fileno(),struct.pack('<2I',8,8),16)
                    request(15,0,0,reference=8)
                    deadline=time.monotonic()+3
                    while True:
                        log.seek(0)
                        lines=log.read().splitlines()
                        if len(lines)>=15:
                            break
                        assert time.monotonic()<deadline, 'Missing navigation source receipts'
                        time.sleep(.002)
                    assert lines==[
                        'Navigation terrain request 1 cache 1 generation 9 revision 0 result 2',
                        'Navigation terrain request 2 cache 1 generation 9 revision 1 result 1',
                        'Navigation terrain request 3 cache 0 generation 0 revision 0 result 2',
                        'Navigation terrain request 4 cache 0 generation 0 revision 0 result 1',
                        'Navigation terrain request 5 cache 0 generation 0 revision 0 result 2',
                        'Navigation terrain request 6 cache 0 generation 0 revision 0 result 2',
                        'Navigation terrain request 7 cache 0 generation 0 revision 0 result 0 catalog reference 4 bound 0',
                        'Navigation terrain request 8 cache 0 generation 9 revision 3 result 2 catalog reference 4 bound 1',
                        'Navigation terrain request 9 cache 0 generation 0 revision 0 result 0 catalog reference 3 bound 0',
                        'Navigation terrain request 10 cache 1 generation 9 revision 3 result 2 catalog reference 4 bound 1',
                        'Navigation terrain request 11 cache 1 generation 9 revision 4 result 1 catalog reference 5 bound 1',
                        'Navigation terrain request 12 cache 0 generation 0 revision 0 result 0 catalog reference 6 bound 0',
                        'Navigation terrain request 13 cache 0 generation 0 revision 0 result 0 catalog reference 7 bound 0',
                        'Navigation terrain request 14 cache 0 generation 0 revision 0 result 2',
                        'Navigation terrain request 15 cache 1 generation 10 revision 0 result 2 catalog reference 8 bound 1',
                    ]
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


def public_shell_cases():
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        launcher = root/'tools/run-qt-shell.sh'
        launcher.parent.mkdir()
        source = Path(__file__).resolve().parents[1]/'tools/run-qt-shell.sh'
        shutil.copy2(source, launcher)
        build = root/'working/build/qt-shell'
        build.mkdir(parents=True)
        (build/'build.ninja').touch()
        (build/'CMakeCache.txt').write_text(
            f'CMAKE_HOME_DIRECTORY:INTERNAL={root}/apps/qt-shell\n'
            'CMAKE_BUILD_TYPE:STRING=Release\nBUILD_TESTING:BOOL=OFF\n')
        bin_dir = root/'bin'
        bin_dir.mkdir()
        commands = {
            bin_dir/'cmake': '#!/bin/sh\nexit 0\n',
            bin_dir/'uname': '#!/bin/sh\nprintf "%s\\n" "$ORDINARY_TEST_MACHINE"\n',
            build/'mnm-qt-shell': '#!/bin/sh\nprintf "%s\\n" "${MNM_ORDINARY_ROUTE_PUBLIC_DEFAULT-unset}"\n',
        }
        for path, script in commands.items():
            path.write_text(script)
            path.chmod(0o700)
        env = dict(PATH=f'{bin_dir}{os.pathsep}{os.defpath}', MNM_QT_BUILD_TYPE='Release',
                   ORDINARY_TEST_MACHINE='aarch64')
        cases = (
            ({}, '1'),
            ({'MNM_RTS_CONTROLS': '1'}, 'unset'),
            ({'MNM_RTS_CONTROLS': '0'}, 'unset'),
            ({'ORDINARY_TEST_MACHINE': 'x86_64'}, 'unset'),
            ({'MNM_ENGINE_CADENCE_TRACE': '1'}, 'unset'),
            ({'MNM_SCENE_PRODUCTION_PROBE': '0'}, 'unset'),
        )
        for overrides, expected in cases:
            result = subprocess.check_output([str(launcher)], env=env | overrides, text=True).strip()
            assert result == expected, (overrides, result)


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
    worker_cases(binary, compact(slices, 24), refused=compact(slices, 23))
    terrain_cases(binary, slices, compact(slices))
    policy_cases()
    public_shell_cases()
    print('Automatic ordinary route worker and launch controls passed')
