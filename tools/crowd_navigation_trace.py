#!/usr/bin/env python3
"""Inspect bounded group destinations and versioned progress/contact observations."""
import argparse
from collections import Counter
import json
from pathlib import Path
import struct

HEADER = struct.Struct('<8sII')
ROW = struct.Struct('<32I')  # Historical input-triggered version1.
ROW2 = struct.Struct('<48I')
FOOTER = struct.Struct('<8sII')
RESULTS = ('invalid', 'unchanged', 'spread', 'no_space', 'probe_limit')
OBSERVATIONS = ('pending', 'moved', 'quiet', 'arrived', 'replaced', 'identity_changed')
CONTACTS = ('not_sampled', 'no_route', 'nonlocal_route', 'invalid', 'clear', 'occupied', 'ambiguous')


def inspect(data, complete=True):
    if len(data) < HEADER.size:
        raise ValueError('Invalid bounded crowd trace size')
    magic, version, size = HEADER.unpack_from(data)
    if magic != b'MNMCRWD1' or (version, size) not in ((1, ROW.size), (2, ROW2.size)):
        raise ValueError('Invalid crowd trace header')
    end = len(data)
    finished=False
    if version == 2 and data[-16:-8]==b'MNMEND02':
        if end < HEADER.size + FOOTER.size:
            raise ValueError('Unfinished crowd trace')
        footer, count, reserved = FOOTER.unpack_from(data, end - FOOTER.size)
        end -= FOOTER.size
        if footer != b'MNMEND02' or reserved or count * size != end - HEADER.size:
            raise ValueError('Unfinished or mismatching crowd trace footer')
        finished=True
    elif version==2 and complete:
        raise ValueError('Unfinished crowd trace')
    if end > HEADER.size + 4096 * size or (end - HEADER.size) % size:
        raise ValueError('Invalid bounded crowd trace size or partial row')
    plans, observations, contacts, cohorts, latest = Counter(), Counter(), Counter(), {}, {}
    rows = []
    def signed(n):
        return n if n < 0x80000000 else n - 0x100000000
    for index, offset in enumerate(range(HEADER.size, end, size), 1):
        row = (ROW if version == 1 else ROW2).unpack_from(data, offset)
        if row[0] != index or row[1] not in (1, 2) or not row[3] or not row[4] or not row[6]:
            raise ValueError('Invalid crowd trace sequence or identity')
        if row[5] >= 256 or row[7] >= 80 or row[24] > 512 or row[25] > 31 or row[26] not in (1, 2) or not 1 <= row[27] <= 5:
            raise ValueError('Invalid crowd trace bounds')
        names = RESULTS if row[1] == 1 else OBSERVATIONS
        if row[23] >= len(names):
            raise ValueError('Invalid crowd trace result')
        key = (row[3], row[4], row[5], row[6])
        if row[1] == 1:
            if key in cohorts:
                raise ValueError('Duplicate actor plan')
            cohorts[key] = row[8:14]
            latest[key] = row[2]
            plans[names[row[23]]] += 1
        else:
            if cohorts.get(key) != row[8:14]:
                # Version1 historically wrote the current session for a retired lifetime.
                if version != 1 or row[23] != 5:
                    raise ValueError('Progress has no matching actor plan')
            if row[23] != 5 and row[2] < latest.get(key, 0):
                raise ValueError('Regressing actor sample tick')
            latest[key] = row[2]
            observations[names[row[23]]] += 1
        item = dict(kind='plan' if row[1] == 1 else 'sample', tick=row[2], session=row[3],
            order=row[4], slot=row[5], generation=row[6], owner=row[7],
            original_goal=list(map(signed, row[8:11])), assigned_goal=list(map(signed, row[11:14])),
            position=list(map(signed, row[14:17])), fine_position=list(map(signed, row[17:20])),
            engine_goal=list(map(signed, row[20:23])), outcome=names[row[23]],
            probes=row[24], changed=row[25], width=row[26], height=row[27],
            route_count=row[28], behavior=row[29], last_progress_tick=row[30])
        if version == 1:
            if row[31]:
                raise ValueError('Invalid version1 reserved word')
            item['source'] = 'input'
        else:
            if row[47] or row[32] >= len(CONTACTS) or row[31] not in (0, 1, 2):
                raise ValueError('Invalid contact/source fields')
            if (row[1] == 1 and row[31] != 0) or (row[1] == 2 and (not row[31] or (row[31] == 2 and row[23] != 5))):
                raise ValueError('Invalid sample boundary')
            if row[32] and (row[1] != 2 or row[23] != 2):
                raise ValueError('Contacts require a quiet sample')
            if row[32] == 5:
                if row[37] >= 256 or row[37] == row[5] or not row[38] or row[39] >= 80 or row[40] > 1 or row[45] not in (1, 2) or not 1 <= row[46] <= 5:
                    raise ValueError('Invalid occupied actor identity')
            elif row[37] != 0xffffffff or any(row[38:47]):
                raise ValueError('Unresolved contact has actor fields')
            if row[32] in (4, 5, 6) and (row[28] > 16 or row[33] >= row[28]):
                raise ValueError('Invalid local route cursor')
            item.update(source=('input', 'world_counter', 'lifecycle')[row[31]],
                contact=CONTACTS[row[32]], route_cursor=row[33], route_point=list(map(signed, row[34:37])),
                occupant=None if row[32] != 5 else dict(slot=row[37], generation=row[38], owner=row[39],
                    idle=bool(row[40]), behavior=row[41], position=list(map(signed, row[42:45])), width=row[45], height=row[46]))
            if row[1] == 2:
                contacts[CONTACTS[row[32]]] += 1
        rows.append(item)
    return dict(schema=version, completed=finished, scope=(
        'World-counter-boundary snapshots, at most once per five ticks; local route-point occupancy '
        'is a conflict witness, not proof of causation, continuous blocking or deadlock. Normal detach footer required.'
        if version == 2 else 'Input-triggered samples only; quiet is not proof of blocking, deadlock or continuous observation.'),
        records=len(rows), capped=len(rows) == 4096, plan_results=dict(plans),
        observations=dict(observations), contacts=dict(contacts), rows=rows)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('trace', type=Path)
    parser.add_argument('--summary', action='store_true')
    args = parser.parse_args()
    report = inspect(args.trace.read_bytes())
    if args.summary:
        report.pop('rows')
    print(json.dumps(report, indent=2))
