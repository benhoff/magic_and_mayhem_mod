#!/usr/bin/env python3
"""Exercise the Control Limit wire service with retained source and output."""
import argparse
from hashlib import sha256
from io import BytesIO
import json
import mmap
from pathlib import Path
import struct
import tempfile
import time
from zipfile import ZipFile

from control_limit_launch import BITMAP, CHANNEL, supervise, authorize, digest, WORKER
from coverage_evidence import read_bytes

ROOT = Path(__file__).resolve().parents[1]
INPUTS = 'native-ui-surface-live-quick-battle-inputs-20261129.bin'
HEADER, SLOT = 64, 1392
REPLY = HEADER + 8 * SLOT


def read_fixture(root):
    with ZipFile(BytesIO(read_bytes(root/'research/runtime'/INPUTS))) as archive:
        trace = archive.read('capture/canvas-producers.bin')
        assert trace[:8] == b'MNMPRO01'
        operations = []
        cursor = HEADER
        while cursor < len(trace):
            fields = struct.unpack_from('<24I', trace, cursor)
            assert 96 <= fields[0] <= len(trace) - cursor
            operations.append((fields, trace[cursor:cursor + fields[0]]))
            cursor += fields[0]
        surfaces = [fields[3] for fields, _ in operations if fields[22] == 0x4DE702]
        assert len(surfaces) == 1
        glyphs = [raw for fields, raw in operations if fields[2] == 8 and fields[3] == surfaces[0]]
        assert len(glyphs) == 4 and all(len(raw) <= SLOT for raw in glyphs)
        tile = archive.read('capture/producer-oracle-0913.565')
        assert len(tile) == 48 * 22 * 2
        return b''.join(raw.ljust(SLOT, b'\0') for raw in glyphs), tile, archive.read('Bitmaps/Control Limit.bmp')


def wait(channel):
    limit = time.monotonic() + 3
    while struct.unpack_from('<I', channel, 12)[0] != 3:
        if time.monotonic() >= limit:
            raise ValueError('Worker did not acknowledge request')
        time.sleep(.001)


def exercise(worker, evidence_root):
    glyphs, tile, asset = read_fixture(evidence_root)
    with tempfile.TemporaryDirectory() as name:
        root = Path(name)
        (root/WORKER).write_bytes(worker.read_bytes())
        (root/WORKER).chmod(0o700)
        (root/BITMAP).write_bytes(asset)
        installed = root/'game/Bitmaps/Control Limit.bmp'
        installed.parent.mkdir(parents=True)
        installed.write_bytes(asset)
        metadata = dict(resident_world=True, native_draw=True, native_render=True,
                        glyph_backend_mode='takeover', glyph_capture=False,
                        control_limit_host={name: digest(root/name) for name in (WORKER, BITMAP)})
        environment = {'MNM_CONTROL_LIMIT_HOST': '1'}
        with supervise(root, metadata, environment):
            authorize(root, metadata, environment)
            with (root/CHANNEL).open('r+b') as stream, mmap.mmap(stream.fileno(), 0) as wire:
                wire[HEADER:HEADER + len(glyphs)] = glyphs
                struct.pack_into('<I', wire, 16, 4)
                struct.pack_into('<I', wire, 12, 2)
                wait(wire)
                assert struct.unpack_from('<I', wire, 20)[0] == 1 and wire[REPLY:REPLY+len(tile)] == tile
                for count, glyph_size in ((9, None), (4, 1025), (0, None)):
                    struct.pack_into('<I', wire, 16, count)
                    if glyph_size is not None:
                        struct.pack_into('<I', wire, HEADER + 19 * 4, glyph_size)
                    struct.pack_into('<I', wire, 12, 2)
                    wait(wire)
                    assert struct.unpack_from('<I', wire, 20)[0] == 0 and wire[REPLY:REPLY+len(tile)] == tile
        authorize(root, {}, environment := {'MNM_CONTROL_LIMIT_CHANNEL': 'ignored'})
        assert not environment
    return dict(success=True, rendered_words=len(tile)//2, tile_sha256=sha256(tile).hexdigest(),
                malformed_requests_refused=3, worker_sha256=digest(worker))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('worker', type=Path)
    parser.add_argument('--evidence-root', type=Path, default=ROOT)
    args = parser.parse_args()
    print(json.dumps(exercise(args.worker.resolve(), args.evidence_root)))
