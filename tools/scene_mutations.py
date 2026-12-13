#!/usr/bin/env python3
"""Attribute complete endpoint differences from original scene repetition probes."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path

from coverage_evidence import read_bytes
from scene_production import FIXED, POOLS, REGIONS, summarize

KINDS = {name: kind for kind, name in REGIONS.items()}
SCENE = FIXED[2][0]
SUBMISSIONS = 0x6e8db0
# Labels identify storage and known users, never permission to drop a write.
FIELDS = (
    (0x641a90, 16, 'cursor.rectangle'),
    (0x641fc0, 4, 'cursor.delay'),
    (0x642c5c, 4, 'cursor.frame'),
    (SUBMISSIONS, 4, 'queue.submissions'),
    (SCENE + 0x22d, 4, 'queue.cursor'),
    (SCENE + 0x231, 4, 'queue.count'),
    (0x6574c8, 1008, 'rng.particle'),
    (*FIXED[16], 'rng.action'),
    (*FIXED[14], 'animation.global'),
    (0x6c5488, 4, 'pick.x'),
    (0x6c5484, 4, 'pick.y'),
    (0x6cbb64, 4, 'pick.z'),
    (0x6c3750, 4, 'pick.slot'),
    (SCENE + 0x1ed, 4, 'pick.terrain-depth'),
    (SCENE + 0x1f1, 4, 'pick.artifact-depth'),
    (SCENE + 0x1e9, 4, 'pick.actor-depth'),
    (0x657d40, 4, 'pick.actor-slot'),
    (0x656600, 4, 'pick.actor'),
    (0x6dbea4, 4, 'pick.artifact'),
)
ACTOR_FIELDS = (
    (0x24, 32, 'actor.sighting'),
    (0x48, 32, 'actor.observer'),
    (0x74, 4, 'actor.selection'),
    (0x6e4, 4, 'actor.target-markers'),
    (0x754, 36, 'actor.history'),
)


def locate(diff):
    """Use slot-relative identities for pools and coalesce overlapping fixed views."""
    kind = KINDS[diff['region']]
    base, offset = int(diff['base'], 16), diff['offset']
    if kind in POOLS:
        _, stride, maximum = POOLS[kind]
        if not base or not 0 <= offset < stride * maximum or base + offset >= 2**32:
            raise ValueError('Invalid pool witness')
        slot, position = divmod(offset, stride)
        identity = f'{REGIONS[kind]}[{slot}]+{position:#x}'
        fields = ACTOR_FIELDS if kind == 20 else ()
    else:
        expected, size = FIXED[kind]
        if base != expected or not 0 <= offset < size:
            raise ValueError('Invalid fixed witness')
        position = base + offset
        identity = hex(position)
        fields = FIELDS
    field = next((name for start, size, name in fields
                  if start <= position < start + size), 'unknown')
    return identity, field


def audit_case(case, differences):
    number = case['case']
    if (case['status'] not in ('equal', 'critical-difference') or
            case['extra_worlds'] != 1 or case['scene_refusals'] or
            not case['primary_scene_draws'] or not case['extra_scene_draws']):
        raise ValueError(f'Case {number} lacks one accepted repeat')
    views = defaultdict(set)
    values = {}
    bases = {}
    for diff in differences:
        kind = KINDS[diff['region']]
        pair = diff['before'], diff['after']
        if (diff['critical'] != (kind >= 10) or pair[0] == pair[1] or
                not all(type(x) is int and 0 <= x <= 255 for x in pair)):
            raise ValueError('Invalid changed byte')
        identity, field = locate(diff)
        if bases.setdefault(kind, diff['base']) != diff['base'] or kind in views[identity]:
            raise ValueError('Duplicate byte or inconsistent region base')
        views[identity].add(kind)
        if values.setdefault(identity, (field, *pair)) != (field, *pair):
            raise ValueError(f'Contradictory views at {identity}')

    # observer.c saves at most 16 changed bytes per region and 4096 overall.
    # Check totals before merging aliases or deriving any arithmetic from sparse bytes.
    counts = Counter(kind for kinds in views.values() for kind in kinds)
    protected = {k: n for k, n in counts.items() if k >= 10}
    if any(n > 16 for n in counts.values()):
        raise ValueError('Region exceeds probe witness limit')
    if (counts[1], counts[2], len(protected), sum(protected.values())) != (
            case['module_changed_bytes'], case['renderer_changed_bytes'],
            case['critical_changed_regions'], case['critical_changed_bytes']):
        raise ValueError(f'Case {number} has incomplete or inconsistent difference witnesses')
    if (case['status'] == 'critical-difference') != bool(protected):
        raise ValueError('Inconsistent protected outcome')
    # Unchanged bytes cancel even for a carry across several bytes or a DWORD wrap.
    def change(address):
        _, before, after = values.get(hex(address), (None, 0, 0))
        return after - before

    delta = sum(change(SUBMISSIONS + i) << (8 * i) for i in range(4)) % 2**32
    return dict(case=number, world=case['world_counter'], sequence=case['update_sequence'],
                primary_rows=case['primary_scene_draws'], extra_rows=case['extra_scene_draws'],
                row_difference_bytes=case['raw_scene_changed_bytes'],
                protected_difference_bytes=case['critical_changed_bytes'],
                history_calls={key: case.get(key) for key in (
                    'primary_history_forwards', 'extra_history_skips', 'extra_history_forwards')},
                submission_delta=delta, aliases=len(differences) - len(values),
                changes={key: dict(field=field, before=a, after=b)
                         for key, (field, a, b) in sorted(values.items())})


def audit(production):
    cases = production['cases']
    if (not cases or production['mode'] in ('observe', 'budgeted-scene') or
            len(production['differences']) > 4096 or production['foreign'] or production['refusals'] or
            [c['case'] for c in cases] != list(range(1, len(cases) + 1))):
        raise ValueError('Incomplete or refused observation series')
    by_case = defaultdict(list)
    for diff in production['differences']:
        if not 1 <= diff['case'] <= len(cases):
            raise ValueError('Unknown case')
        by_case[diff['case']].append(diff)
    rows = [audit_case(c, by_case[c['case']]) for c in cases]
    fields = Counter(v['field'] for row in rows for v in row['changes'].values())
    return dict(mode=production['mode'], cases=rows, changed_bytes_by_field=dict(fields),
                submission_delta_matches=sum(r['submission_delta'] == r['extra_rows'] for r in rows),
                scope='Changed endpoint bytes only. Transient writes, nested state and reader timing remain open.')


def load(path):
    if path.suffix == '.json':
        data = read_bytes(path)
        production = json.loads(data)['production']
    else:
        stat = path.stat()
        production = summarize(path)
        with path.open('rb') as stream:
            digest = hashlib.file_digest(stream, 'sha256').hexdigest()
        current = path.stat()
        if (stat.st_ino, stat.st_size, stat.st_mtime_ns) != (
                current.st_ino, current.st_size, current.st_mtime_ns):
            raise ValueError('Trace changed during analysis')
        return dict(input_sha256=digest, **audit(production))
    return dict(input_sha256=hashlib.sha256(data).hexdigest(), **audit(production))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('input', type=Path, help='Scene production report or MNMSPR01 trace')
    parser.add_argument('--compare', type=Path, help='Matched repeat series to check against input')
    args = parser.parse_args()
    observed = load(args.input)
    if not args.compare:
        print(json.dumps(observed, indent=2))
        return
    candidate = load(args.compare)
    if observed['mode'] != candidate['mode'] or len(observed['cases']) != len(candidate['cases']):
        raise SystemExit('Different repeat modes or case counts')
    for left, right in zip(observed['cases'], candidate['cases']):
        if left != right:
            print(json.dumps(dict(reference=left, candidate=right), indent=2))
            raise SystemExit(f"First endpoint mismatch in case {left['case']}")
    print(f"Matched {len(observed['cases'])} repeat case summaries and changed endpoint bytes")


if __name__ == '__main__':
    main()
