#!/usr/bin/env python3
"""Run bounded native tile planning against retained No-CD World snapshots."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

from combat_search import decode_search
from coverage_evidence import read_bytes, write_report

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_CAPTURE = Path('research/runtime/combat-search-combined-analysis01-20261125.json')


def sha(data):
    return hashlib.sha256(data).hexdigest()


def run(replay, capture, scratch):
    capture_bytes = read_bytes(ROOT / capture, root=ROOT)
    source = json.loads(capture_bytes)
    if not source['success']:
        raise ValueError('Search capture analysis did not complete')
    blobs = []
    inputs = {}
    for name in ('events', 'worlds', 'trace'):
        ref = source['inputs'][name]
        data = read_bytes(ROOT / ref['record'], root=ROOT)
        if sha(data) != ref['sha256']:
            raise ValueError(f'Capture input differs for {name}')
        blobs.append(data)
        inputs[name] = ref['sha256']
    decoded = decode_search(*blobs)
    comparisons = {row['call']: row for row in source['comparisons']}
    rows = []
    with tempfile.TemporaryDirectory(prefix='tile-capture-', dir=scratch) as temp:
        snapshot = Path(temp) / 'world.bin'
        for world in decoded['worlds']:
            call = world['call']
            entry = comparisons[call]
            offset = world['offset']
            body = blobs[1][offset:offset + world['bytes']]
            if sha(body) != world['sha256']:
                raise ValueError('World body differs from verified bytes')
            snapshot.write_bytes(body)
            path = entry['native']['path']
            targets = [('captured_search_goal', world['header'][8:11])]
            if len(path) > 1:
                targets.insert(0, ('adjacent_waypoint', path[1]['xyz']))
            for name, goal in targets:
                argv = [str(replay), str(snapshot), *map(str, goal)]
                output = subprocess.run(argv, capture_output=True, text=True, check=True, timeout=30)
                if 'runtime error:' in output.stderr or 'ERROR: AddressSanitizer' in output.stderr:
                    raise ValueError('Sanitizer diagnostic in tile replay')
                result = json.loads(output.stdout)
                want = 'reached' if name == 'adjacent_waypoint' else 'blocked'
                if (result['status'] != want or result['start'] != path[0]['xyz'] or result['destination'] != goal or
                        result['path'] != ([goal] if want == 'reached' else []) or
                        not result['work_per_slice'] or not all(0 < n <= 53 for n in result['work_per_slice'])):
                    raise ValueError(f'Unexpected tile verdict in capture call {call}: {result}')
                rows.append(dict(call=call, target_kind=name, world_sha256=world['sha256'],
                                 dimensions=world['header'][1:4], route=result))
    if len(rows) != 6 or sum(row['route']['status'] == 'reached' for row in rows) != 2:
        raise ValueError('Captured-world matrix requires two reachable steps and four blocked goals')
    return dict(success=True, parent=dict(path=capture.as_posix(), sha256=sha(capture_bytes), inputs=inputs),
                binary_sha256=sha(replay.read_bytes()), cases=rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--capture', type=Path, default=DEFAULT_CAPTURE)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    scratch = ROOT / 'working'
    scratch.mkdir(exist_ok=True)
    summary = run(args.binary.resolve(), args.capture, scratch)
    encoded = (json.dumps(summary, indent=2) + '\n').encode()
    if args.report is not None:
        write_report(ROOT, args.report, encoded)
    print(encoded.decode(), end='')


if __name__ == '__main__':
    main()
