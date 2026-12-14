#!/usr/bin/env python3
"""Compare a closed Chat Console repaint with retained original pixels."""
import argparse
from contextlib import ExitStack
from hashlib import sha256
from io import BytesIO
import json
import mmap
from pathlib import Path
import shutil
import struct
import subprocess
import time
from zipfile import ZipFile

from control_limit_launch import BITMAP, CHANNEL, WORKER, start_worker
from coverage_evidence import read_bytes, write_report
from drawing_copy_records import producer_records

ROOT = Path(__file__).resolve().parents[1]
INPUT = 'research/runtime/native-ui-surface-live-quick-battle-inputs-20261129.bin'
CARD_META = 496416
CARD_SOURCE = CARD_META + 48
PCX_LIMIT = 65536
PAINT_META = CARD_SOURCE + PCX_LIMIT + 768
PAINT_RECORD_BYTES = 96 + 1024 + 272
PAINT_LIMIT = 64
TOOLTIP_REPLY = 64 + 8 * (96 + 1024 + 272) + 48 * 22 * 2 + 32 + 32 + 2904
WIDTH, HEIGHT = 436, 108


def digest(data):
    return sha256(data).hexdigest()


def packet(header, create, paints):
    destination = [0] * 24
    destination[2:7] = [1, 2, 0, WIDTH, HEIGHT]
    copy = destination.copy()
    copy[2] = 6
    copy[4] = create[3]
    copy[7] = WIDTH
    copy[12:15] = [WIDTH, HEIGHT, 0xffffffff]
    records = [(create, b''), (destination, b''), *paints, (copy, b'')]
    result = bytearray(header)
    struct.pack_into('<I', result, 24, 1)
    for ordinal, (words, payload) in enumerate(records, 1):
        result.extend(struct.pack('<24I', 96 + len(payload), ordinal, *words[2:]))
        result.extend(payload)
    return bytes(result)


def replay(compositor, output, installed):
    with ZipFile(BytesIO(read_bytes(INPUT, root=ROOT))) as archive:
        binding = json.loads(archive.read('report.json'))
        trace = archive.read('capture/canvas-producers.bin')
    capture = binding['canvas_producers']
    assert binding['success'] and binding['original_manifest_verified_before_after']
    assert not binding['live_replacement'] and not capture['failures']
    assert digest(trace) == capture['sha256'] and trace[:8] == b'MNMPRO01'
    rows = producer_records(trace)
    sequence = next(index for index, (r, data) in enumerate(rows)
                    if r[2] == 18 and r[22] == 0x4dcad2 and data[:r[19]] == installed)
    surface_id = rows[sequence][0][3]
    create = next(r for r, _ in rows[:sequence] if r[2:7] == (1, surface_id, 0, WIDTH, HEIGHT))
    checkpoints = {entry['sequence']: entry for entry in capture['checkpoints']}
    paints, trial, worker_paints, artwork = [], [], [], None
    for row, data in rows[sequence:]:
        if row[3] != surface_id or row[2] in (3, 4):
            continue
        if row[2] == 18:
            assert not paints and row[22] == 0x4dcad2 and data[:row[19]] == installed
            assert len(data) == row[19] + 768
            artwork = data
        elif row[2] == 10:
            if paints[-1][0][2] != 17:
                continue
            original = checkpoints[row[1]]
            request = packet(trace[:64], create, paints)
            path = output / f'card-{len(trial)}.bin'
            path.write_bytes(request)
            result = path.with_suffix('')
            subprocess.run([compositor, path, output, result], check=True)
            tile = (result/'ui-surface.565').read_bytes()
            assert len(tile) == WIDTH * HEIGHT * 2 and digest(tile) == original['sha256']
            assert (result/'ui-output.565').read_bytes() == tile
            trial.append(dict(original=original, request_sha256=digest(request),
                              tile_sha256=digest(tile), words=len(tile)//2,
                              paint=[r[2] for r, _ in paints]))
            worker_paints.append([(r, data) for r, data in paints if r[2] in (8, 9)])
            if len(trial) == 3:
                break
            paints = []
            continue
        else:
            assert paints and row[2] in (8, 9, 17) and paints[-1][0][2] != 17
        paints.append((row, data))
    assert len(trial) == 3 and trial[0]['paint'] == [18, 17]
    assert any(8 in result['paint'] and 9 in result['paint'] for result in trial)
    return trial, artwork, worker_paints


def worker_check(worker, bitmap, path, pcx, palette, trials, worker_paints):
    path.mkdir()
    shutil.copy2(worker, path/WORKER)
    shutil.copyfile(bitmap, path/BITMAP)
    with ExitStack() as stack:
        start_worker(stack, path)
        with (path/CHANNEL).open('r+b') as channel, mmap.mmap(channel.fileno(), 0) as raw:
            struct.pack_into('<I', raw, TOOLTIP_REPLY - 2904 - 32, 6)
            raw[CARD_SOURCE:CARD_SOURCE+len(pcx)] = pcx
            start = CARD_SOURCE + PCX_LIMIT
            raw[start:start+len(palette)] = palette

            def request(size):
                struct.pack_into('<I', raw, CARD_META, size)
                struct.pack_into('<I', raw, 12, 2)
                deadline = time.monotonic() + 3
                while struct.unpack_from('<I', raw, 12)[0] != 3:
                    if time.monotonic() >= deadline:
                        raise RuntimeError('Chat Console worker reply deadline')
                    time.sleep(.001)
                return struct.unpack_from('<I', raw, 20)[0]

            for trial, paints in zip(trials, worker_paints, strict=True):
                assert len(paints) <= PAINT_LIMIT
                for number, (row, data) in enumerate(paints):
                    assert len(data) <= PAINT_RECORD_BYTES - 96
                    at = PAINT_META + 40 + number * PAINT_RECORD_BYTES
                    struct.pack_into('<24I', raw, at, *row)
                    raw[at+96:at+96+len(data)] = data
                    struct.pack_into('<I', raw, at+96+28, 0)
                struct.pack_into('<I', raw, PAINT_META, len(paints))
                assert request(len(pcx)) == 1
                tile = raw[TOOLTIP_REPLY:TOOLTIP_REPLY+WIDTH*HEIGHT*2]
                assert digest(tile) == trial['tile_sha256']
            assert request(896) == 0
            raw[CARD_SOURCE + len(pcx) - 769] = 0
            assert request(len(pcx)) == 0
            raw[CARD_SOURCE + len(pcx) - 769] = 12
            struct.pack_into('<I', raw, PAINT_META, PAINT_LIMIT + 1)
            assert request(len(pcx)) == 0
            assert raw[TOOLTIP_REPLY:TOOLTIP_REPLY+len(tile)] == tile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('compositor', type=Path)
    parser.add_argument('worker', type=Path)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    output, report = args.output.resolve(), args.report.resolve()
    if (not output.is_relative_to(ROOT/'working') or not report.is_relative_to(ROOT/'research/runtime')
            or output.exists() or report.exists()):
        parser.error('Select new owned output and evidence paths')
    output.mkdir(parents=True)
    bitmap = ROOT/'working/game-nocd/Bitmaps'
    installed = (bitmap/'ChatConsole.pcx').read_bytes()
    subprocess.run([ROOT/'tools/original-manifest.sh', 'verify'], check=True)
    try:
        trials, payload, worker_paints = replay(args.compositor.resolve(), output, installed)
        worker_check(args.worker.resolve(), bitmap/'Control Limit.bmp', output/'worker',
                     payload[:-768], payload[-768:], trials, worker_paints)
    finally:
        subprocess.run([ROOT/'tools/original-manifest.sh', 'verify'], check=True)
    result = dict(schema=1, success=True, source=INPUT, artwork_sha256=digest(installed),
                  trials=trials, worker_refusals=3,
                  compositor_sha256=digest(args.compositor.read_bytes()), worker_sha256=digest(args.worker.read_bytes()))
    payload = (json.dumps(result, indent=2) + '\n').encode()
    write_report(ROOT, report, payload)
    assert read_bytes(report, root=ROOT) == payload
    print(f'Matched {sum(row["words"] for row in trials)} original words in {len(trials)} Chat Console redraws')


if __name__ == '__main__':
    main()
