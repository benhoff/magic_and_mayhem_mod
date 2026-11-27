#!/usr/bin/env python3
"""Cold native Move and Stop on an authored frozen terrain fixture."""
import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('fixture', ROOT / 'tools/create-movement-fixture.py')
FIXTURE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(FIXTURE)


def main():
    sandbox = sys.argv[1]

    def run(*args, expected=0):
        result = subprocess.run([sandbox, *map(str, args)], capture_output=True, text=True, timeout=120)
        assert result.returncode == expected, (args, result.stdout, result.stderr)
        assert 'runtime error:' not in result.stderr and 'ERROR: AddressSanitizer' not in result.stderr
        return tuple(map(int, result.stdout.split()))

    with tempfile.TemporaryDirectory(prefix='mnm-native-tile-') as directory:
        root = Path(directory)
        terrain = root / 'ground.mnmwld'
        data = FIXTURE.fixture(width=60, height=4)
        terrain.write_bytes(data)
        pending, whole, resumed, stopped = [root / (name + '.mnms') for name in ('pending', 'whole', 'resumed', 'stopped')]
        coords = (1, 1, 1, 58, 1, 1)
        assert run('move', terrain, pending, *coords, 1) == (1, 1, 1, 1, 1, 53)
        assert pending.read_bytes()[8:12] == b'\x09\x00\x00\x00'
        assert run('move', terrain, whole, *coords, 150) == (150, 58, 1, 1, 3, 0)
        assert run('resume', pending, resumed, 149) == (150, 58, 1, 1, 3, 0)
        assert whole.read_bytes() == resumed.read_bytes()
        assert run('stop', pending, stopped, 12) == (13, 1, 1, 1, 6, 0)
        terrain.write_bytes(data[:-1] + bytes([data[-1] ^ 1]))
        refused = root / 'refused.mnms'
        run('resume', pending, refused, 10, expected=1)
        assert not refused.exists()
    print('Native frozen terrain Move, Stop and byte-identical cold resume passed')


if __name__ == '__main__':
    main()
