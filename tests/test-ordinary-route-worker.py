#!/usr/bin/env python3
"""Exercise the worker's wire state machine using retained initialized searches."""
import argparse
import json
import mmap
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from combat_live import fnv
from coverage_evidence import read_bytes, read_json
from ordinary_route_launch import HEADER, SIZE, header, selection


def wait(channel, index, expected, worker):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline and worker.poll() is None:
        if struct.unpack_from('<I', channel, index * 4)[0] == expected:
            return
        time.sleep(.001)
    raise AssertionError(f'Missing worker word {index} = {expected}')


def cases(report):
    result = read_json(report)
    packet = read_bytes(Path(result['search_input']['record']))
    at = 64
    for _ in range(2):
        packet_size = struct.unpack_from('<I', packet, at)[0]
        route_at = at + 96
        world_at = route_at + 524
        yield packet[route_at:world_at], packet[world_at:at + packet_size]
        at += packet_size


def exercise(binary, captured):
    with tempfile.NamedTemporaryFile() as stream:
        stream.write(header(5, 0))
        stream.truncate(SIZE)
        stream.flush()
        with mmap.mmap(stream.fileno(), SIZE) as channel:
            worker = subprocess.Popen([str(binary), stream.name, str(os.getpid())])
            try:
                wait(channel, 4, 1, worker)
                good, exhausted = captured
                for ticket, ((route, world), admitted, corrupt) in enumerate(
                        [(good, True, False), (exhausted, False, False),
                         (good, False, True), (good, True, False)], 1):
                    channel[652:652 + len(world)] = world
                    struct.pack_into('<8I', channel, 28, len(world), 1, 1, ticket, ticket, 1, 53,
                                     fnv(world) ^ corrupt)
                    struct.pack_into('<I', channel, 20, ticket)
                    wait(channel, 6, ticket, worker)
                    words = HEADER.unpack_from(channel)
                    if admitted:
                        assert words[15:17] == (1, 46)
                        assert words[18] == fnv(route)
                        assert channel[128:652] == route
                    else:
                        assert words[15:19] == (0, 0, 0, 0)
                struct.pack_into('<I', channel, 20, 6)
                assert worker.wait(timeout=5) == 0
                assert HEADER.unpack_from(channel)[6] == 4
            finally:
                if worker.poll() is None:
                    worker.kill()
                    worker.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('worker', type=Path, nargs='+')
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    captured = list(cases(args.report))
    for binary in args.worker:
        exercise(binary.resolve(strict=True), captured)
    meta = dict(origin='menu_action_bridge', resident_world=True, combat_trace=True, rts_controls=True)
    env = dict(MNM_ORDINARY_ROUTE='1', MNM_COMBAT_TRACE_ACTIVE='1',
               MNM_COMBAT_LIVE_ACTIVE='1', MNM_COMBAT_LIVE_SLOT='5')
    assert selection(meta, {}) is None
    assert selection(meta, env) == 5
    for refused in (dict(meta, crowd_navigation=True), dict(meta, resident_world=False),
                    dict(meta, combat_approach=True)):
        try:
            selection(refused, env)
        except ValueError:
            continue
        raise AssertionError('Conflicting gameplay mode accepted')
    for refused in (dict(env, MNM_COMBAT_LIVE_SLOT='256'), dict(env, MNM_ORDINARY_SEARCH='1'),
                    dict(env, MNM_ORDINARY_ROUTE_CHANNEL='/tmp/ordinary-route.bin')):
        try:
            selection(meta, refused)
        except ValueError:
            continue
        raise AssertionError('Conflicting diagnostics or channel accepted')
    print(json.dumps(dict(success=True, workers=len(args.worker), acknowledged=4,
                          skipped_serial_refused=True, launch_refusals=6)))


if __name__ == '__main__':
    main()
