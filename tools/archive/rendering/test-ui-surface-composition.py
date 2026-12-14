#!/usr/bin/env python3
"""Compare a retained Control Limit tile with native closed-surface composition."""
import argparse
import gzip
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile

from coverage_evidence import read_json

ROOT = Path(__file__).resolve().parents[1]
SCENE = Path('tests/fixtures/drawing-scene/scene.json')
COMPARISON = Path('research/runtime/native-world-producer-handoff-gpu-current-comparison-20261008.json')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def expand(root, entry):
    packed = (root/entry['path']).read_bytes()
    if digest(packed) != entry['sha256']:
        raise ValueError('Retained compressed input changed')
    raw = gzip.decompress(packed)
    if digest(raw) != entry['raw_sha256']:
        raise ValueError('Retained raw input changed')
    return raw


def build_packet(raw):
    selected = {17870: 1, 17871: 5, 17872: 20, **dict.fromkeys(range(17876, 17880), 8), 20438: 6}
    records = {}
    offset = 64
    while selected.keys() != records.keys() and offset + 96 <= len(raw):
        fields = list(struct.unpack_from('<24I', raw, offset))
        size, sequence, kind, target = fields[:4]
        if size < 96 or size > len(raw) - offset:
            raise ValueError('Invalid retained producer record extent')
        if sequence in selected:
            if kind != selected[sequence] or target != (2 if kind == 6 else 52):
                raise ValueError('Retained Control Limit route changed')
            records[sequence] = fields, raw[offset+96:offset+size]
        offset += size
    if selected.keys() != records.keys():
        raise ValueError('Missing retained Control Limit record')
    copy, _ = records[20438]
    if copy[4:15] != [52, 800, 600, 800, 714, 442, 0, 0, 48, 22, 31]:
        raise ValueError('Retained Control Limit copy changed')
    # Rebase the final copy to its footprint. The output uses a known authored
    # background so preservation of keyed pixels is measured independently.
    copy[5:10] = [48, 22, 48, 0, 0]
    background = [0] * 24
    background[2:7] = [1, 2, 0, 48, 22]
    fill = background.copy()
    fill[2] = 5
    fill[12:15] = [48, 22, 0x1234]
    operations = [records[17870], (background, b''), (fill, b''),
                  *(records[n] for n in selected if n != 17870)]
    packet = bytearray(raw[:64])
    struct.pack_into('<I', packet, 24, 1)
    for sequence, (fields, data) in enumerate(operations, 1):
        fields[0:2] = [96 + len(data), sequence]
        packet.extend(struct.pack('<24I', *fields))
        packet.extend(data)
    return packet


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('preview', type=Path)
    parser.add_argument('--fixture-root', type=Path, default=ROOT)
    args = parser.parse_args()
    root = args.fixture_root.resolve()
    scene = json.loads((root/SCENE).read_text())
    old = read_json(root/COMPARISON, root=root)
    original_path = str(Path(scene['historical_stream']['path']).with_name('producer-oracle-0913.565'))
    if old['inputs'].get(scene['historical_stream']['path']) != scene['historical_stream']['sha256']:
        raise ValueError('Fixture and original checkpoint have different producer streams')
    original_sha = old['inputs'][original_path]
    tile = next(item for item in scene['assets'] if item['name'] == 'bitmaps\\Control Limit.bmp')
    packet = build_packet(expand(root, scene['input']))
    with tempfile.TemporaryDirectory(prefix='ui-surface-') as temporary:
        place = Path(temporary)
        assets = place/'assets'
        (assets/'bitmaps').mkdir(parents=True)
        (assets/'bitmaps/Control Limit.bmp').write_bytes(expand(root, tile))
        (place/'input.bin').write_bytes(packet)
        subprocess.run([args.preview.resolve(), place/'input.bin', assets, place/'output'], check=True)
        surface = (place/'output/ui-surface.565').read_bytes()
        output = (place/'output/ui-output.565').read_bytes()
    if len(surface) != 48 * 22 * 2 or digest(surface) != original_sha:
        raise ValueError('Native Control Limit surface differs from the retained original checkpoint')
    words = struct.unpack('<1056H', surface)
    expected = struct.pack('<1056H', *(0x1234 if word == 31 else word for word in words))
    if output != expected:
        raise ValueError('Native Control Limit copy differs from the independent keyed reference')
    print(json.dumps(dict(success=True, original_tile_sha256=original_sha, tile_words=len(words),
                          copied_words=sum(word != 31 for word in words), keyed_words=words.count(31),
                          output_sha256=digest(output), packet_sha256=digest(packet))))


if __name__ == '__main__':
    main()
