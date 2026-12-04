#!/usr/bin/env python3
"""Qualify a shared advancing actor-heavy World window from live shipping captures."""

import argparse
from collections import Counter
import hashlib
import io
import json
from pathlib import Path
import sqlite3
import struct
import sys
import zipfile

from engine_cadence import decode_bytes, update_pacer_samples

PROFILE_HEADER = struct.Struct('<8sIIQII')
PROFILE_ROW = struct.Struct('<24I')


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def queue_rows(data):
    magic, width, mode, frequency, count, dropped = PROFILE_HEADER.unpack_from(data)
    require(magic == b'MNMWQP04' and width == PROFILE_ROW.size and not mode
            and frequency and count and not dropped, 'Incomplete one-way queue profile')
    end = PROFILE_HEADER.size + count * width
    require(end <= len(data), 'Truncated queue profile')
    return list(PROFILE_ROW.iter_unpack(data[PROFILE_HEADER.size:end]))


def advancing_queues(frequency, cadence, queues):
    # Match the trace and profile by observed queue order, including redraws.
    samples = update_pacer_samples(frequency, cadence)
    queues_by_update = {}
    ordinal = 0
    update = None
    for row in cadence:
        if row[1] == 2:
            update = row[6]
        elif row[1] == 8:
            require(ordinal < len(queues) and row[5] == queues[ordinal][2],
                    'Cadence queue tick differs from the queue profile')
            queues_by_update.setdefault((update, row[5]), []).append(ordinal)
            ordinal += 1
    require(ordinal == len(queues), 'Cadence and queue sequence counts differ')
    return {ordinals[0] for key, ordinals in queues_by_update.items()
            if key in samples and len(ordinals) == 1}


def read_arm(database, label, capture, *, shipping):
    row = database.execute('SELECT payload,sha256 FROM arm WHERE arm=?', (label,)).fetchone()
    require(row is not None, f'No terminal launch for {label}')
    payload, sha = row
    require(hashlib.sha256(payload).hexdigest() == sha, f'Launch payload hash differs for {label}')
    with zipfile.ZipFile(io.BytesIO(payload)) as archive:
        report = json.loads(archive.read('session/resident-world-report.json'))
        flow = json.loads(archive.read('flow.json'))
        queues = queue_rows(archive.read('terrain/queue-profile.bin'))
        frequency, cadence = decode_bytes(archive.read('session/engine-cadence.bin'))
    worlds = json.loads(capture.read_text())
    require(flow['success'] and flow['normal_quit'] and report['normal_quit_retired']
            and not report['pending'] and not report['error'], f'Unretired launch {label}')
    require(worlds['renderer'].startswith('Apple M1') and report['renderer'].startswith('Apple M1'),
            f'Apple M1 OpenGL is required for {label}')
    require(report['completed'] == report['imports'] == report['verified_returns'] == str(len(queues)),
            f'World and queue sequence counts differ for {label}')
    bypassed = int(report['native_terrain_bypassed_draws'])
    require(not int(report['native_terrain_planned_worlds']) and (bypassed == 0) == shipping,
            f'Unexpected terrain route in {label}')
    require(flow.get('saved_sha256'), f'No restored checkpoint hash in {label}')
    replay = worlds['worlds']
    require(0 < len(replay) <= min(len(queues), 256), f'Invalid capture prefix for {label}')
    advancing = advancing_queues(frequency, cadence, queues)
    for ordinal, world in enumerate(replay, 1):
        require(world['generation'] == ordinal and len(world['world_input_sha256']) == 64
                and len(world['image_sha256']) == 64, f'Invalid replay identity in {label}')
    # The capture begins at the first World of the restored map. A later
    # map may reuse its tick values after another save is loaded.
    map_generation = queues[0][0]
    by_tick = {}
    for index, (queue, world) in enumerate(zip(queues, replay)):
        tick = queue[2]
        if (queue[0] == map_generation and index in advancing and world['one_way_draws']
                and (shipping or world['splice_draws'])):
            # Refuse ambiguous advancing observations within this map.
            if tick in by_tick:
                by_tick[tick] = None
            else:
                by_tick[tick] = (queue, world)
    return flow['saved_sha256'], by_tick


def compare(control, candidate, minimum, min_nonterrain):
    common = sorted(control.keys() & candidate.keys())
    failures = Counter()
    windows = []
    contiguous = []
    for tick in common:
        if not control[tick] or not candidate[tick]:
            failure = 'redraw'
        else:
            a, left = control[tick]
            b, right = candidate[tick]
            if a[:7] != b[:7]:
                failure = 'world_metadata'
            elif a[7] != b[7]:
                failure = 'row_count'
            elif min(a[17], b[17]) < min_nonterrain:
                failure = 'nonterrain_rows'
            elif (a[15], a[17], a[18]) != (b[15], b[17], b[18]):
                failure = 'mixed_order'
            elif left['world_input_sha256'] != right['world_input_sha256']:
                failure = 'ordered_draw_inputs'
            elif left['image_sha256'] != right['image_sha256']:
                failure = 'world_pixels'
            else:
                failure = None
        if failure or (contiguous and tick != contiguous[-1] + 1):
            if contiguous:
                windows.append(contiguous)
            contiguous = []
        if failure:
            failures[failure] += 1
        else:
            contiguous.append(tick)
    if contiguous:
        windows.append(contiguous)
    eligible = [window for window in windows if any(control[tick][0][18] for tick in window)]
    best = max(eligible, key=len, default=[])
    return dict(
        qualified=len(best) >= minimum, minimum_updates=minimum,
        minimum_nonterrain_rows=min_nonterrain, shared_ticks=len(common),
        exact_matches=sum(map(len, windows)), rejected=dict(failures),
        longest_uninterrupted_match=max(map(len, windows), default=0),
        longest_match_with_mixed_ties=len(best), ticks=best,
        first_tick=best[0] if best else None, last_tick=best[-1] if best else None,
        equal_depth_neighbors=sum(control[tick][0][18] for tick in best),
        nonterrain_range=[min(control[tick][0][17] for tick in best),
                          max(control[tick][0][17] for tick in best)] if best else [],
        body_reference_range=[min(control[tick][1]['body_references'] for tick in best),
                              max(control[tick][1]['body_references'] for tick in best)] if best else [],
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('database', type=Path)
    parser.add_argument('control', help='First shipping arm label')
    parser.add_argument('candidate', help='Second arm label')
    parser.add_argument('--splice', action='store_true', help='Require bypassed draws in the second arm')
    parser.add_argument('--minimum-updates', type=int, default=60)
    parser.add_argument('--minimum-nonterrain-rows', type=int, default=20)
    args = parser.parse_args()
    require(args.minimum_updates > 1 and args.minimum_nonterrain_rows > 0, 'Invalid qualification bounds')
    require(args.database.is_file(), 'Missing terminal arm database')
    require(all(Path(label).name == label and label not in ('', '.', '..')
                for label in (args.control, args.candidate)), 'Invalid arm label')
    require(args.control != args.candidate, 'Two independently acquired arms are required')
    lab = args.database.parent
    uri = f'{args.database.resolve().as_uri()}?mode=ro'
    with sqlite3.connect(uri, uri=True) as db:
        sha_a, control = read_arm(db, args.control, lab/args.control/'replay.json', shipping=True)
        sha_b, candidate = read_arm(db, args.candidate, lab/args.candidate/'replay.json', shipping=not args.splice)
    require(sha_a == sha_b, 'Restored checkpoint hashes differ')
    result = compare(control, candidate, args.minimum_updates, args.minimum_nonterrain_rows)
    result.update(checkpoint_sha256=sha_a, control=args.control, candidate=args.candidate,
                  candidate_route='splice' if args.splice else 'shipping')
    print(json.dumps(result, indent=2))
    return 0 if result['qualified'] else 1


if __name__ == '__main__':
    try:
        sys.exit(main())
    except (KeyError, OSError, ValueError, struct.error) as error:
        sys.exit(str(error))
