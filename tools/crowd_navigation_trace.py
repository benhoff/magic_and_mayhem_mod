#!/usr/bin/env python3
"""Inspect bounded crowd destinations and input-triggered progress samples."""
import argparse
from collections import Counter
import json
from pathlib import Path
import struct

HEADER = struct.Struct('<8sII')
ROW = struct.Struct('<32I')
RESULTS = ('invalid', 'unchanged', 'spread', 'no_space', 'probe_limit')
OBSERVATIONS = ('pending', 'moved', 'quiet', 'arrived', 'replaced', 'identity_changed')


def inspect(data):
    if len(data) < HEADER.size or len(data) > HEADER.size + 4096 * ROW.size:
        raise ValueError('Invalid bounded crowd trace size')
    if HEADER.unpack_from(data) != (b'MNMCRWD1', 1, ROW.size) or (len(data)-HEADER.size) % ROW.size:
        raise ValueError('Invalid crowd trace header or partial row')
    plans, observations, cohorts = Counter(), Counter(), {}
    rows = []
    def signed(n):
        return n if n < 0x80000000 else n - 0x100000000
    for index, offset in enumerate(range(HEADER.size, len(data), ROW.size), 1):
        row = ROW.unpack_from(data, offset)
        if row[0] != index or row[1] not in (1, 2) or not row[3] or not row[4] or not row[6]:
            raise ValueError('Invalid crowd trace sequence or identity')
        if row[5] >= 256 or row[24] > 512 or row[25] > 31 or row[26] not in (1, 2) or not 1 <= row[27] <= 5 or row[31]:
            raise ValueError('Invalid crowd trace bounds')
        names = RESULTS if row[1] == 1 else OBSERVATIONS
        if row[23] >= len(names):
            raise ValueError('Invalid crowd trace result')
        key = (row[3], row[4], row[5], row[6])
        if row[1] == 1:
            if key in cohorts:
                raise ValueError('Duplicate actor plan')
            cohorts[key] = row[8:14]
            plans[names[row[23]]] += 1
        elif row[23] != 5:
            if cohorts.get(key) != row[8:14]:
                raise ValueError('Progress has no matching actor plan')
            observations[names[row[23]]] += 1
        else:
            observations['identity_changed'] += 1
        rows.append(dict(kind='plan' if row[1] == 1 else 'sample', tick=row[2], session=row[3],
            order=row[4], slot=row[5], generation=row[6], owner=row[7],
            original_goal=list(map(signed, row[8:11])), assigned_goal=list(map(signed, row[11:14])),
            position=list(map(signed, row[14:17])), fine_position=list(map(signed, row[17:20])),
            engine_goal=list(map(signed, row[20:23])), outcome=names[row[23]],
            probes=row[24], changed=row[25], width=row[26], height=row[27],
            route_count=row[28], behavior=row[29], last_progress_tick=row[30]))
    return dict(schema=1, scope='Input-triggered samples only; quiet is not proof of blocking, '
                'deadlock, continuous observation or full arrival. Plan counts are per actor.',
                records=len(rows), capped=len(rows) == 4096,
                plan_results=dict(plans), observations=dict(observations), rows=rows)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('--summary', action='store_true')
    args = parser.parse_args()
    report = inspect(args.trace.read_bytes())
    if args.summary:
        report.pop('rows')
    print(json.dumps(report, indent=2))
