#!/usr/bin/env python3
"""Check captured-world tile policy and refusal through the replay executable."""
from importlib.util import module_from_spec, spec_from_file_location
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SPEC = spec_from_file_location('fixture', ROOT / 'tools/create-movement-fixture.py')
FIXTURE = module_from_spec(SPEC)
SPEC.loader.exec_module(FIXTURE)


def world(width, height, *, occupied=None):
    out = bytearray(FIXTURE.fixture(width=width, height=height))
    sizes = struct.unpack_from('<7I', out, 64)
    actor = 92 + sum(sizes[:4])
    struct.pack_into('<H', out, actor, 5)
    struct.pack_into('<I', out, actor + 4, 1)
    struct.pack_into('<i', out, actor + 0xa8, 10)
    struct.pack_into('<i', out, actor + 0xe4, 20)
    if occupied:
        x, y, z = occupied
        cell = 92 + sum(sizes[:2]) + 12 * (x + width * (y + height*z))
        struct.pack_into('<H', out, cell + 4, 2)
        out[cell + 10] |= 1
    return out


def main():
    replay = Path(sys.argv[1]).resolve()

    def run(path, goal, *extra, expected=0):
        result = subprocess.run([str(replay), str(path), *map(str, goal), *map(str, extra)],
                                capture_output=True, text=True, timeout=30)
        assert result.returncode == expected, (goal, result.stdout, result.stderr)
        assert 'runtime error:' not in result.stderr and 'ERROR: AddressSanitizer' not in result.stderr
        return json.loads(result.stdout) if expected == 0 else result.stderr

    with tempfile.TemporaryDirectory(prefix='mnm-captured-world-') as temp:
        root = Path(temp)
        wide = root / 'large.bin'
        wide.write_bytes(world(128, 40))
        original = wide.read_bytes()
        short = run(wide, (127, 1, 1))
        assert short['status'] == 'reached' and short['start'] == [1, 1, 1]
        assert short['path'] == [[0, 1, 1], [127, 1, 1]]
        assert short['cost'] > 0
        dest = (60, 1, 1)
        one = run(wide, dest, 1)
        assert one['status'] == 'pending' and one['path'] == [] and one['work_per_slice'] == [53]
        long = run(wide, dest)
        assert long['status'] == 'reached' and long['path'][-1] == list(dest)
        assert long['work_per_slice'][:-1] == [53]*(len(long['work_per_slice'])-1)
        assert 0 < long['work_per_slice'][-1] <= 53 and long == run(wide, dest)
        assert wide.read_bytes() == original

        peer = root / 'peer.bin'
        peer.write_bytes(world(8, 5, occupied=(2, 1, 1)))
        blocked = run(peer, (2, 1, 1))
        assert blocked['status'] == 'blocked' and not blocked['path']
        detour = run(peer, (4, 1, 1))
        assert detour['status'] == 'reached' and [2, 1, 1] not in detour['path']

        invalid = root / 'invalid.bin'
        malformed = world(8, 5)
        struct.pack_into('<I', malformed, 96, 1)
        invalid.write_bytes(malformed)
        assert 'offsets are not canonical' in run(invalid, (2, 1, 1), expected=1)
        malformed = world(8, 5)
        sizes = struct.unpack_from('<7I', malformed, 64)
        malformed[92 + sum(sizes[:4]) + 0x722] = 1
        invalid.write_bytes(malformed)
        assert 'supported ground profile' in run(invalid, (2, 1, 1), expected=1)
        assert 'footprint bounds' in run(wide, (128, 1, 1), expected=1)
        assert 'slice count' in run(wide, dest, 129, expected=1)
    print('Captured-world native tile slices, wrapped path, occupancy and refusals passed')


if __name__ == '__main__':
    main()
