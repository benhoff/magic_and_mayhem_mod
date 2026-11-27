#!/usr/bin/env python3
"""Exercise the frozen regional graph and fresh-process checkpoints."""
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SPEC = spec_from_file_location('fixture', ROOT / 'tools/create-movement-fixture.py')
FIXTURE = module_from_spec(SPEC)
SPEC.loader.exec_module(FIXTURE)


def main():
    sandbox, graph_test = sys.argv[1:]

    def run(*args, expected=0):
        result = subprocess.run(list(map(str, args)), capture_output=True, text=True, timeout=120)
        assert result.returncode == expected, (args, result.stdout, result.stderr)
        assert 'runtime error:' not in result.stderr and 'ERROR: AddressSanitizer' not in result.stderr
        return result.stdout.strip()

    with tempfile.TemporaryDirectory(prefix='mnm-native-regional-') as directory:
        root = Path(directory)
        width, height, layers = 60, 10, 3
        data = FIXTURE.fixture(width=width, height=height, layers=layers)
        flat, closed = root / 'open.mnmwld', root / 'closed.mnmwld'
        flat.write_bytes(data)
        blocked = bytearray(data)
        cells = 92 + 4 * (height + layers)
        for z in range(1, layers):
            for y in range(height):
                struct.pack_into('<H', blocked, cells + 12 * (27 + width * (y + height * z)) + 10, 0x4000)
        closed.write_bytes(blocked)
        print(run(graph_test, flat, closed))

        pending, whole, resumed, stopped, refused = (root / f'{name}.mnms'
            for name in ('pending', 'whole', 'resumed', 'stopped', 'refused'))
        journey = ('move', flat, pending, 1, 2, 1, 58, 2, 1)
        assert run(sandbox, '--regional', *journey, 1) == '1 1 2 1 1 53'
        assert pending.read_bytes()[8:12] == b'\x09\x00\x00\x00'
        journey = (*journey[:2], whole, *journey[3:])
        assert run(sandbox, '--regional', *journey, 170) == '170 58 2 1 3 0'
        assert run(sandbox, '--regional', 'resume', pending, resumed, 169) == '170 58 2 1 3 0'
        assert resumed.read_bytes() == whole.read_bytes()
        assert run(sandbox, '--regional', 'stop', pending, stopped, 12) == '13 1 2 1 6 0'
        run(sandbox, 'resume', pending, refused, 1, expected=1)
        assert not refused.exists()
        assert run(sandbox, '--regional', 'move', closed, root / 'blocked.mnms',
                   1, 2, 1, 58, 2, 1, 170) == '170 1 2 1 4 0'
    print('Opt-in regional Move, Stop and byte-identical process resume passed')


if __name__ == '__main__':
    main()
