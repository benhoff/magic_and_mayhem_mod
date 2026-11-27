#!/usr/bin/env python3
"""Evaluate an owned live Move trace with the native planner, one slice per order."""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile
import time

from combat_live import fnv

HEADER = struct.Struct('<8s14I')
ROW = struct.Struct('<8I3i5I')
CAUSES = {1: 'world', 3: 'stop', 4: 'replacement', 5: 'identity', 7: 'closed'}
CAPTURE = 2
REJECTED = 6
MAX_BYTES = 32 * 1024 * 1024


class MoveTrace:
    def __init__(self, stream):
        raw = stream.read(HEADER.size)
        if len(raw) != HEADER.size:
            raise ValueError('Incomplete MNMMOV01 header')
        magic, version, size, slot, budget, captures, *reserved = HEADER.unpack(raw)
        if (magic, version, size, budget, captures) != (b'MNMMOV01', 1, 64, 53, 8) or slot >= 256 or any(reserved):
            raise ValueError('Invalid MNMMOV01 header')
        self.stream = stream
        self.slot = slot
        self.sequence = self.epoch = self.order = self.captures = self.payload = 0
        self.active = None
        self.closed = False

    def poll(self):
        if self.closed:
            if self.stream.read(1):
                raise ValueError('Data after MNMMOV01 close')
            return
        while True:
            at = self.stream.tell()
            raw = self.stream.read(ROW.size)
            if len(raw) < ROW.size:
                self.stream.seek(at)
                return
            kind, size, sequence, epoch, slot, generation, order, tick, x, y, z, checksum, size_body, *reserved = ROW.unpack(raw)
            if (kind not in (*CAUSES, CAPTURE, REJECTED) or sequence != self.sequence + 1 or sequence > 16384 or
                    slot != self.slot or any(reserved) or size != ROW.size + size_body or
                    self.payload + size_body > MAX_BYTES or (kind == CAPTURE) != bool(size_body)):
                raise ValueError('Invalid MNMMOV01 record')
            body = self.stream.read(size_body)
            if len(body) != size_body:
                self.stream.seek(at)
                return
            key = (epoch, slot, generation, order)
            if kind in (CAPTURE, REJECTED):
                if epoch <= 0 or epoch <= self.epoch or not generation or order <= self.order or self.active is not None:
                    raise ValueError('Stale or unreconciled Move identity')
                self.order = order
            if kind == CAPTURE:
                self.captures += 1
                self.payload += size_body
                if (self.captures > 8 or size_body < 92 or body[:8] != b'MNMWLD01' or fnv(body) != checksum or
                        struct.unpack_from('<I3iI', body, 32) != (53, x, y, z, 0)):
                    raise ValueError('Invalid MNMWLD01 Move payload')
                self.active = key
            elif checksum or (kind != REJECTED and (x or y or z)):
                raise ValueError('Unexpected ordinary Move data')
            if kind in (3, 4, 5):
                if self.active != key:
                    raise ValueError('Invalid ordinary Move retirement')
                self.active = None
            elif kind in (1, 7):
                if order or generation or epoch < self.epoch or (self.active and epoch != self.active[0]):
                    raise ValueError('Invalid ordinary Move boundary')
                self.active = None
                self.epoch = epoch
                self.closed = kind == 7
            self.sequence = sequence
            yield kind, key, tick, (x, y, z), body
            if self.closed:
                if self.stream.read(1):
                    raise ValueError('Data after MNMMOV01 close')
                return


def replay(binary, body, goal):
    with tempfile.NamedTemporaryFile(prefix='mnm-move-', suffix='.bin') as snapshot:
        snapshot.write(body)
        snapshot.flush()
        result = subprocess.run([str(binary), snapshot.name, *map(str, goal), '1'],
                                capture_output=True, check=True, timeout=10)
    output = json.loads(result.stdout)
    if (output['destination'] != list(goal) or output['status'] not in ('pending', 'blocked', 'reached') or
            len(output['work_per_slice']) != 1 or not 0 <= output['work_per_slice'][0] <= 53):
        raise ValueError('Invalid native ordinary Move result')
    return output


def observe(trace, binary, deadline):
    held = None
    while time.monotonic() < deadline:
        for kind, key, tick, goal, body in trace.poll():
            if kind == CAPTURE:
                held = key
                yield dict(event='plan', key=key, tick=tick, result=replay(binary, body, goal))
            elif kind == REJECTED:
                yield dict(event='rejected', key=key, tick=tick, destination=goal)
            elif held is not None:
                yield dict(event='retired', key=held, tick=tick, reason=CAUSES[kind])
                held = None
        if trace.closed:
            return
        time.sleep(.025)
    raise TimeoutError('Ordinary Move trace did not close before the deadline')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('planner', type=Path)
    parser.add_argument('--seconds', type=int, default=120, choices=range(1, 901), metavar='1..900')
    args = parser.parse_args()
    deadline = time.monotonic() + args.seconds
    try:
        while time.monotonic() < deadline:
            if args.trace.is_file() and args.trace.stat().st_size >= HEADER.size:
                break
            time.sleep(.05)
        with args.trace.open('rb') as stream:
            for event in observe(MoveTrace(stream), args.planner.resolve(strict=True), deadline):
                print(json.dumps(event), flush=True)
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f'{error}\n')


if __name__ == '__main__':
    main()
