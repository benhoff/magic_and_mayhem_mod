#!/usr/bin/env python3
"""Compare completed view-zero Worlds from profiled original and guarded queues."""

import argparse
from collections import Counter, defaultdict
from itertools import groupby
import json
from pathlib import Path
import struct

from engine_cadence import distribution


PROFILE_HEADER = struct.Struct('<8sIIQII')
PROFILE_ROWS = {b'MNMWQP01':struct.Struct('<16I'), b'MNMWQP02':struct.Struct('<19I'),
                b'MNMWQP03':struct.Struct('<21I'), b'MNMWQP04':struct.Struct('<24I'),
                b'MNMWQP05':struct.Struct('<28I')}
PROFILE_LIMIT = 8192
QUEUE_HEADER = struct.Struct('<8s30I')
COMMITTED, REQUESTED, WORKER_READY = 1, 2, 4
VISIT_OUTCOMES = ('no_input', 'unqualified', 'no_plan', 'stale', 'bad_reply', 'admitted')


def read_arm(session, mode, *, require_normal_quit=True):
    directory = session/'terrain-handoff'
    with (directory/'queue-profile.bin').open('rb') as source:
        data = source.read(PROFILE_HEADER.size + max(row.size for row in PROFILE_ROWS.values())*PROFILE_LIMIT + 1)
    if len(data) < PROFILE_HEADER.size:
        raise ValueError('Missing queue profile header')
    magic, row_bytes, profile_mode, frequency, count, overflow = PROFILE_HEADER.unpack_from(data)
    row = PROFILE_ROWS.get(magic)
    if (row is None or row_bytes != row.size or profile_mode != mode
            or not frequency or not 0 < count <= PROFILE_LIMIT or overflow
            or len(data) != PROFILE_HEADER.size + PROFILE_LIMIT*row_bytes):
        raise ValueError('Invalid queue profile header or extent')
    rows = list(row.iter_unpack(data[PROFILE_HEADER.size:PROFILE_HEADER.size+count*row_bytes]))
    if magic != b'MNMWQP01' and any(
            r[16]>r[11] or (r[8] & COMMITTED and r[16]) or r[17]>r[7] or r[18]>max(r[7]-1,0)
            for r in rows):
        raise ValueError('Invalid original sorter sample or row classification')
    if len(rows[0]) >= 21 and any(
            r[19]>r[11] or (r[20] and not 180<=r[20]<=390324) for r in rows):
        raise ValueError('Invalid scene publication timing or extent')
    if len(rows[0]) >= 24 and any(any(span>r[11] for span in r[21:24]) for r in rows):
        raise ValueError('Invalid World phase duration')
    if magic == b'MNMWQP05' and (mode != 5 or any(
            r[24] > 5 or (r[24] < 5 and any(r[25:])) or
            (r[24] == 5 and (not 0 < r[25] <= 16384 or not 0 < r[26] <= r[7] - r[17]
                             or r[27] != 16 + r[25]*36 + r[26]*28))
            for r in rows)):
        raise ValueError('Invalid continuous visit outcome')
    clocks = [r[9] | r[10] << 32 for r in rows]
    if (any(not r[0] or not r[11] or r[7] > 12000 or r[8] & ~7
            or r[8] & COMMITTED and r[8] & (REQUESTED|WORKER_READY) != REQUESTED|WORKER_READY
            for r in rows) or any(a >= b for a, b in zip(clocks, clocks[1:]))):
        raise ValueError('Invalid queue profile World identity or timing')

    if mode == 0:
        if (directory/'queue.bin').exists() or any(r[8] or r[13] or r[14] for r in rows):
            raise ValueError('Queue disabled arm recorded queue activity')
        counters = dict.fromkeys(('requests','qualified','committed','refused','timed_out',
                                  'unavailable','dropped','payload_bytes','final_ready'),0)
    else:
        with (directory/'queue.bin').open('rb') as source:
            queue = QUEUE_HEADER.unpack(source.read(QUEUE_HEADER.size))
        if queue[0] != b'MNMWQT01' or queue[4] != mode:
            raise ValueError('Wrong queue mode')
        counters = dict(requests=queue[13], qualified=queue[14], committed=queue[15],
                        refused=queue[16], timed_out=queue[17], unavailable=queue[22],
                        dropped=queue[28], payload_bytes=queue[20], final_ready=queue[3])
        if (sum(bool(r[8] & COMMITTED) for r in rows) > counters['committed']
                or counters['payload_bytes'] == 0xffffffff
                or (mode == 3 and (counters['committed'] or any(r[13] for r in rows)))):
            raise ValueError('Inconsistent queue profile counters')
    resident = json.loads((session/'resident-world-report.json').read_bytes())
    counts = {key:int(resident[key]) for key in
              ('completed', 'imports', 'verified_returns', 'native_terrain_one_way_draws')}
    counts['normal_quit_retired']=resident['normal_quit_retired']
    counts['pending']=resident['pending']
    if mode in (6, 7):
        counts['native_terrain_bypassed_draws'] = int(resident['native_terrain_bypassed_draws'])
        direct = counts['native_terrain_bypassed_draws']
    else:
        direct = counts['native_terrain_one_way_draws']
    if (not direct and magic != b'MNMWQP05') or resident['error']:
        raise ValueError('Resident direct terrain unavailable')
    if require_normal_quit and (not counts['normal_quit_retired'] or counts['pending']
            or not counts['completed'] == counts['imports'] == counts['verified_returns']):
        raise ValueError('Unbalanced resident World retirement')
    return rows, frequency, counters, counts


def samples(rows, frequency):
    time = [r[9] | r[10] << 32 for r in rows]
    return dict(worlds=len(rows), span_seconds=(time[-1]-time[0])/frequency if time else 0,
                committed=sum(bool(r[8] & COMMITTED) for r in rows),
                original_sort=sum(not r[8] & COMMITTED for r in rows),
                camera_positions=len({r[3:7] for r in rows}),
                mixed_rows=sum(r[7] for r in rows),
                producer_cpu_ms=distribution([r[12]/10000 for r in rows]),
                producer_wall_ms=distribution([r[11]*1000/frequency for r in rows]),
                wait_ms=distribution([r[13]/1000 for r in rows]),
                payload_bytes=distribution([r[14] for r in rows]))


def visit_admission(session):
    rows, _, counters, resident = read_arm(session, 5)
    if len(rows[0]) != 28:
        raise ValueError('Continuous visit profile is required')
    outcomes = Counter(VISIT_OUTCOMES[row[24]] for row in rows)
    admitted = [row for row in rows if row[24] == 5]
    return dict(worlds=len(rows), outcomes=dict(outcomes),
                qualified_original_observations=counters['qualified'],
                native_visits=sum(row[25] for row in admitted),
                bypassed_appends=sum(row[26] for row in admitted),
                visit_reply_bytes=sum(row[27] for row in admitted),
                resident=resident)


def advancing_pairs(rows):
    # Held ticks, reload boundaries and skipped updates cannot supply an
    # adjacent, single view-zero timing pair.
    groups = [list(group) for _, group in groupby(rows, key=lambda r: (r[0], r[2]))]
    for group, following in zip(groups, groups[1:]):
        if len(group) != 1 or len(following) != 1:
            continue
        first, last = group[0], following[0]
        if first[:2] == last[:2] and (last[2]-first[2]) & 0xffffffff == 1:
            yield first, last


def advancing_intervals(rows, frequency):
    timings = []
    for first, last in advancing_pairs(rows):
        before = first[9] | first[10] << 32
        after = last[9] | last[10] << 32
        timings.append((after-before)*1000/frequency)
    return distribution(timings)


def original_sort_cost(session):
    rows, frequency, counters, resident = read_arm(session,0)
    if any(len(row)<19 for row in rows):
        raise ValueError('Original sort timing requires profile version 2 or later')
    active = [first for first, _ in advancing_pairs(rows)]
    if not active or any(not row[16] for row in active):
        raise ValueError('Missing original sort timing on advancing Worlds')
    tied = [row for row in active if row[18]]
    def sort_times(cohort):
        return distribution([row[16]*1000/frequency for row in cohort])
    return dict(worlds=len(rows), advancing_worlds=len(active), original_sort_ms=sort_times(active),
                mixed_tie_sort_ms=sort_times(tied), mixed_tie_worlds=len(tied),
                max_mixed_tie_neighbors=max(row[18] for row in active),
                queue_rows=distribution([row[7] for row in active]),
                nonterrain_rows=distribution([row[17] for row in active]),
                producer_ms=distribution([row[11]*1000/frequency for row in active]),
                producer_cpu_ms=distribution([row[12]/10000 for row in active]),
                advancing_update_interval_ms=advancing_intervals(rows,frequency),
                resident=resident,
                timing_scope='Elapsed original sort call bracket on the engine thread. This includes the '
                             'nearby error-preservation calls and timer uncertainty. It bounds removable '
                             'engine-thread CPU rather than measuring that CPU directly.')


def compare_auto(off, auto):
    arms = {}
    workloads = {}
    for name, session, mode in (('off', off, 0), ('auto', auto, 3)):
        rows, frequency, counters, resident = read_arm(session, mode)
        final_generation = rows[-1][0]
        post_load = [row for row in rows if row[0] == final_generation] if final_generation != rows[0][0] else []
        workloads[name] = index(rows)
        arms[name] = dict(world=samples(rows,frequency), counters=counters, resident=resident,
                          advancing_update_interval_ms=advancing_intervals(rows,frequency),
                          post_load_update_interval_ms=advancing_intervals(post_load,frequency))
    original, shadow = arms['off'], arms['auto']
    a, b = original['advancing_update_interval_ms'], shadow['advancing_update_interval_ms']
    return dict(arms=arms, sorter_bypasses=shadow['counters']['committed'],
                matching_world_signatures=len(workloads['off'].keys() & workloads['auto'].keys()),
                sustained_advancing_updates=bool(a and b and min(a['samples'],b['samples'])>=100),
                p95_increase_ms=b['p95']-a['p95'] if a and b else None,
                timing_scope='Owner CPU through consumer entry. Update intervals are between successive '
                             'single view-zero Worlds on adjacent advancing ticks in one map and revision. '
                             'Held ticks and gaps are excluded. Post-Load timing uses the final map generation.')


def workload_key(row):
    return (*row[:8], row[15])


def index(rows):
    by_key = defaultdict(list)
    for row in rows:
        by_key[workload_key(row)].append(row)
    return {key: same[0] for key, same in by_key.items() if len(same)==1}


def compare(original, guarded):
    a, af, ac, ar = read_arm(original, 3)
    b, bf, bc, br = read_arm(guarded, 4)
    # Exclude the first 16 starts, which include queue qualification and
    # bounded opening diagnostics. Keep all completed Worlds in the totals.
    a_index, b_index = index(a[16:]), index(b[16:])
    common = sorted(a_index.keys() & b_index.keys())
    pa = [a_index[key] for key in common]
    pb = [b_index[key] for key in common]
    return dict(original=dict(full=samples(a,af), steady=samples(a[16:],af), counters=ac,resident=ar),
                guarded=dict(full=samples(b,bf), steady=samples(b[16:],bf), counters=bc,resident=br),
                paired_workload=dict(worlds=len(common), original=samples(pa,af), guarded=samples(pb,bf)),
                timing_scope='The original engine thread from view-zero entry through consumer entry. '
                             'Pairing requires unique map generation, revision, game tick, camera, '
                             'row count and pointer-free consumer-order hash in both arms.')


def scene_preparation(default, full, compact):
    """Compare the default and both SceneSession replacement captures."""
    arms, workloads, frequencies = {}, {}, {}
    for name, session in (('default', default), ('full', full), ('compact', compact)):
        rows, frequency, _, counts = read_arm(session, 0)
        if any(len(r) < 21 for r in rows):
            raise ValueError('Scene preparation needs queue profile version 3 or later in every arm')
        published = [r for r in rows if r[20]]
        resident = json.loads((session/'resident-world-report.json').read_bytes())
        scene = resident.get('live_scene', {})
        applied = scene.get('terrain_batch', {})
        if name == 'default':
            if published or applied:
                raise ValueError('Default arm used the auxiliary scene publication')
        elif (not published or not int(applied.get('applied_worlds', 0))
              or (name == 'compact' and (any(r[20] != 180 for r in published)
                                         or applied['applied_worlds'] != applied['compact_worlds']))
              or (name == 'full' and (not any(r[20] > 180 for r in published)
                                       or int(applied['compact_worlds'])))):
            raise ValueError(f'{name} arm did not apply its selected terrain publication')
        advancing = [first for first, _ in advancing_pairs(rows)]
        work = index([r for r in advancing if name == 'default' or r[20]])
        workloads[name] = work
        frequencies[name] = frequency
        trace = resident.get('frame_trace', {})
        columns = trace.get('columns', [])
        ack_samples = []
        if {'source_before','source_after','original_ack_wait_ms'} <= set(columns):
            before, after, ack = (columns.index(key) for key in
                                  ('source_before','source_after','original_ack_wait_ms'))
            ack_samples = [r[ack] for r in trace['rows'] if int(r[after])>int(r[before])]
        arms[name] = dict(resident=counts, applied=applied,
                          publication_wall_ms=distribution([r[19]*1000/frequency for r in published]),
                          publication_bytes=distribution([r[20] for r in published]),
                          world_source_wire_bytes_per_world=int(resident['world_source_wire_bytes'])/counts['completed'],
                          host_world_ms=resident['native_ms_per_world'],
                          world_ack_wait_ms=distribution(ack_samples),
                          advancing=samples(advancing, frequency),
                          advancing_update_interval_ms=advancing_intervals(rows, frequency))
    common = set.intersection(*(set(work) for work in workloads.values()))
    matched = {}
    for name, work in workloads.items():
        rows = [work[key] for key in sorted(common)]
        frequency = frequencies[name]
        matched[name] = dict(through_consumer=samples(rows, frequency),
                             publication_wall_ms=distribution([r[19]*1000/frequency for r in rows]))
    return dict(arms=arms, matched_workloads=len(common), matched=matched,
                timing_scope='The PE32 clock starts before scene publication and ends at consumer '
                             'entry. It excludes draw consumption. Scene bytes describe successful '
                             'publications and exclude the shared map/light bytes. World source bytes '
                             'and native World times cover each whole session. ACK timing is sampled '
                             'from the retained owner trace at millisecond precision. Advancing '
                             'intervals exclude held ticks and gaps. Workload matching requires the '
                             'same generation, terrain revision, tick, camera, row count and '
                             'pointer-free consumer-order hash. Independent launches can diverge.')



def compare_world_phases(shipping, forward, ready):
    arms, profiles = {}, {}
    for name, session, mode in (('shipping', shipping, 0), ('forward', forward, 6), ('ready', ready, 7)):
        rows, frequency, counters, resident = read_arm(session, mode)
        if len(rows[0]) < 24:
            raise ValueError('World phases require queue profile version 4')
        if name == 'ready' and not counters['committed']:
            raise ValueError('Ready arm did not bypass any original sorts')
        if name in ('ready', 'forward') and any(r[13] for r in rows):
            raise ValueError('Forwarding unexpectedly waited for the sorter')
        arms[name] = dict(counters=counters, resident=resident)
        profiles[name] = (rows, frequency)
    workloads = {name:index([first for first, _ in advancing_pairs(rows)])
                 for name, (rows, _) in profiles.items()}
    common = set.intersection(*(set(work) for work in workloads.values()))
    if not common:
        raise ValueError('Missing comparable advancing World profiles')
    for name, arm in arms.items():
        all_rows, frequency = profiles[name]
        matched = [workloads[name][key] for key in sorted(common)]
        arm['matched'] = samples(matched, frequency)
        arm['matched_phases_ms'] = {
            phase:distribution([row[lane]*1000/frequency for row in matched])
            for phase,lane in (('traversal',21), ('plan_pickup',22), ('sort',16), ('visibility',23))
        }
        arm['all_mixed_ties_with_ready_order'] = sum(
            bool(row[8] & COMMITTED) and bool(row[18]) for row in all_rows)
    return dict(arms=arms, matched_worlds=len(common),
                scope='Original call brackets measured on the World owner. Insertion-time plan pickup is '
                      'included in the traversal bracket. A zero sort or visibility span indicates an '
                      'unobserved or bypassed call. The consumer and the pacer use the separate cadence trace.')


def compare_worker_loss(session):
    rows, frequency, counters, resident = read_arm(session, 4, require_normal_quit=False)
    boundary = next((i for i, row in enumerate(rows) if not row[8] & WORKER_READY), len(rows))
    before, after = rows[:boundary], rows[boundary:]
    if (not any(row[8] & COMMITTED for row in before) or not after
            or any(row[8] & (COMMITTED|WORKER_READY) for row in after)):
        raise ValueError('Missing sustained original sort after worker loss')
    guarded = [row for row in before if row[8] & COMMITTED]
    common = {workload_key(row) for row in guarded} & {workload_key(row) for row in after}
    return dict(before_loss=samples(before,frequency), after_loss=samples(after,frequency),
                matched_workloads=len(common),
                guarded=samples([row for row in guarded if workload_key(row) in common],frequency),
                original=samples([row for row in after if workload_key(row) in common],frequency),
                counters=counters, resident=resident,
                timing_scope='One process, paired by map generation, revision, tick, camera, row count '
                             'and pointer-free consumer-order hash before and after worker loss.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('original',nargs='?',type=Path)
    parser.add_argument('guarded',nargs='?',type=Path)
    parser.add_argument('--worker-loss',type=Path,metavar='SESSION')
    parser.add_argument('--auto',action='store_true',help='Compare a queue 0 session with an auto shadow session')
    parser.add_argument('--sort-cost',type=Path,metavar='SESSION',help='Time the original sorter in a queue 0 session')
    parser.add_argument('--visit-admission',type=Path,metavar='SESSION',
                        help='Summarize capture-off continuous Forest visits and fallback outcomes')
    parser.add_argument('--scene-preparation',nargs=3,type=Path,metavar=('DEFAULT','FULL','COMPACT'),
                        help='Compare normal one-way terrain and both SceneSession capture routes')
    parser.add_argument('--world-phases',nargs=3,type=Path,metavar=('SHIPPING','FORWARD','READY'),
                        help='Compare exact advancing workloads and profiled phases across the three resident routes')
    args = parser.parse_args()
    if args.visit_admission:
        if any((args.original,args.guarded,args.worker_loss,args.auto,args.sort_cost,args.scene_preparation,args.world_phases)):
            parser.error('--visit-admission is a standalone report')
        result = visit_admission(args.visit_admission)
    elif args.world_phases:
        if any((args.original,args.guarded,args.worker_loss,args.auto,args.sort_cost,args.scene_preparation)):
            parser.error('--world-phases is a standalone comparison')
        result = compare_world_phases(*args.world_phases)
    elif args.scene_preparation and not any((args.original,args.guarded,args.worker_loss,args.auto,args.sort_cost)):
        result = scene_preparation(*args.scene_preparation)
    elif args.sort_cost and not any((args.original,args.guarded,args.worker_loss,args.auto)):
        result = original_sort_cost(args.sort_cost)
    elif args.worker_loss and not any((args.original,args.guarded,args.sort_cost,args.auto)):
        result = compare_worker_loss(args.worker_loss)
    elif not (args.worker_loss or args.sort_cost or args.scene_preparation) and args.original is not None and args.guarded is not None:
        result = compare_auto(args.original,args.guarded) if args.auto else compare(args.original,args.guarded)
    else:
        parser.error('provide both comparison sessions, one --worker-loss session, or one --sort-cost session')
    print(json.dumps(result,indent=2))


if __name__ == '__main__':
    main()
