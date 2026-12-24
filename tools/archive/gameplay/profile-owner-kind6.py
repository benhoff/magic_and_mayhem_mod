#!/usr/bin/env python3
"""Compare guarded kind-6 timing and the following pacer on matched World ticks."""
import argparse
from collections import Counter, defaultdict
from io import BytesIO
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from coverage_evidence import read_bytes, write_report
from engine_cadence import decode_bytes, distribution, update_pacer_samples

HEADER = struct.Struct('<7I')
ROW = struct.Struct('<19I')
WORLD_TRACE = 'engine-cadence.bin'
KIND6_TRACE = 'game/owner-kind6-timing-v1.bin'
FILES = (WORLD_TRACE, KIND6_TRACE)
MAX_BYTES = (64 + 262144 * 96, HEADER.size + 4096 * ROW.size)
ROUTES = ('original', 'ineligible', 'fallback', 'timed_out', 'shadow_match', 'shadow_diff', 'applied',
          'resume_fallback', 'resume_timeout', 'resume_shadow_match', 'resume_shadow_diff', 'resume_applied',
          'initial_fallback', 'initial_timeout', 'initial_shadow_match', 'initial_shadow_diff',
          'initial_applied')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def methods(data):
    magic, version, size, frequency, mode, count, dropped = HEADER.unpack_from(data)
    require((magic, version, size) == (0x3154364b, 1, ROW.size) and frequency and
            mode in (0, 1, 2) and count <= 4096 and len(data) == HEADER.size + count * ROW.size,
            'Invalid kind-6 timing trace')
    rows = list(ROW.iter_unpack(data[HEADER.size:]))
    for row in rows:
        require(row[2] in (1, 2) and row[7] < len(ROUTES) and row[11] >= row[10]
                and row[10] >= row[17] + row[18], 'Invalid kind-6 timing row')
    return frequency, mode, rows, dropped


def worlds(data):
    frequency, stream = decode_bytes(data)
    durations = update_pacer_samples(frequency, stream)
    paired = {}
    active = None
    events = Counter()
    for row in stream:
        event = row[1]
        if event == 2:
            active = row
            events = Counter()
        elif active is not None:
            events[event] += 1
            if event == 11:
                key = (active[6], row[5])
                if key in durations:
                    require(row[5] not in paired, 'Ambiguous advancing World tick')
                    paired[row[5]] = (durations[key], (*active[7:11], events[5], events[6],
                                                       events[7], events[8]))
                active = None
    return frequency, paired


def read_pair(cadence, trace):
    frequency, clocks = worlds(cadence)
    kind6_frequency, mode, steps, dropped = methods(trace)
    require(frequency == kind6_frequency, 'Mismatched game timing clocks')
    by_world = defaultdict(list)
    for row in steps:
        by_world[row[0]].append(row)
    return mode, clocks, by_world, steps, dropped, frequency


def summarize_worlds(samples):
    return {'time_to_pacer_ms': distribution([sample[0] for sample in samples]),
            'inside_pacer_ms': distribution([sample[1] for sample in samples])}


def method_witness(rows):
    return [(row[1:7], row[14:17]) for row in rows]


def step_times(rows, frequency):
    def milliseconds(index):
        return distribution([row[index] * 1000 / frequency for row in rows])

    return dict(total_ms=milliseconds(11), original_ms=milliseconds(10),
                original_search_ms=milliseconds(17), original_completion_ms=milliseconds(18),
                snapshot_ms=milliseconds(8), exchange_ms=milliseconds(9),
                decode_ms=distribution([row[12] / 1e6 for row in rows]),
                evaluate_ms=distribution([row[13] / 1e6 for row in rows]))


def compare(baseline, experiment):
    left_mode, left_clock, left_world, left_steps, left_dropped, frequency = read_pair(*baseline)
    right_mode, right_clock, right_world, right_steps, right_dropped, right_rate = read_pair(*experiment)
    require(left_mode == 0 and right_mode in (1, 2) and frequency == right_rate,
            'Expected one original and one native kind-6 arm')
    common = sorted(left_clock.keys() & right_clock.keys())
    matched = []
    changed = Counter()
    left_native_ticks, right_native_ticks = [], []
    left_applied, right_applied = [], []
    left_resume, right_resume = [], []
    left_resume_ticks, right_resume_ticks = [], []
    left_initial, right_initial = [], []
    resume_route = 11 if right_mode == 2 else 9
    initial_route = 16 if right_mode == 2 else 14
    examined = (6 if right_mode == 2 else 4, resume_route, initial_route)
    for tick in common:
        a, b = left_world[tick], right_world[tick]
        cadence_matches = left_clock[tick][1] == right_clock[tick][1]
        methods_match = method_witness(a) == method_witness(b)
        if not cadence_matches or not methods_match:
            changed['cadence_only' if methods_match else
                    'kind6_only' if cadence_matches else 'cadence_and_kind6'] += 1
            continue
        matched.append(tick)
        ordinals = [ordinal for ordinal, row in enumerate(b) if row[7] in examined]
        if ordinals:
            left_native_ticks.append(left_clock[tick][0])
            right_native_ticks.append(right_clock[tick][0])
        resumed = [ordinal for ordinal in ordinals if b[ordinal][7] == resume_route]
        if resumed:
            left_resume_ticks.append(left_clock[tick][0])
            right_resume_ticks.append(right_clock[tick][0])
        for ordinal in ordinals:
            left_applied.append(a[ordinal])
            right_applied.append(b[ordinal])
        for ordinal in resumed:
            left_resume.append(a[ordinal])
            right_resume.append(b[ordinal])
        for ordinal in ordinals:
            if b[ordinal][7] == initial_route:
                left_initial.append(a[ordinal])
                right_initial.append(b[ordinal])
    require(matched, 'No World ticks have both timing boundaries and matching planner witnesses')
    experiment_next = [row for row in right_steps if row[2] == 2]
    return {
        'mode': 'apply' if right_mode == 2 else 'shadow',
        'frequency': frequency,
        'paired_worlds': len(matched), 'common_worlds_excluded': dict(changed),
        'baseline_only_worlds': len(left_clock) - len(common),
        'experiment_only_worlds': len(right_clock) - len(common),
        'baseline_routes': dict(Counter(ROUTES[row[7]] for row in left_steps if row[2] == 2)),
        'experiment_routes': dict(Counter(ROUTES[row[7]] for row in experiment_next)),
        'paired_initial_calls': len(right_initial),
        'baseline_initial_calls': step_times(left_initial, frequency),
        'experiment_initial_calls': step_times(right_initial, frequency),
        'paired_resume_calls': len(right_resume),
        'paired_resume_ticks': len(right_resume_ticks),
        'paired_resumes_yielding_again': sum(row[5] == 0 and row[6] == 0 for row in right_resume),
        'baseline_resume_worlds': summarize_worlds(left_resume_ticks),
        'experiment_resume_worlds': summarize_worlds(right_resume_ticks),
        'baseline_resume_calls': step_times(left_resume, frequency),
        'experiment_resume_calls': step_times(right_resume, frequency),
        'dropped_steps': [left_dropped, right_dropped],
        'paired_native_calls': len(left_applied),
        'unpaired_native_calls': sum(row[7] in examined for row in experiment_next) - len(right_applied),
        'paired_native_ticks': len(left_native_ticks),
        'baseline_world': summarize_worlds([left_clock[tick][0] for tick in matched]),
        'experiment_world': summarize_worlds([right_clock[tick][0] for tick in matched]),
        'baseline_native_worlds': summarize_worlds(left_native_ticks),
        'experiment_native_worlds': summarize_worlds(right_native_ticks),
        'baseline_preparation': step_times([row for row in left_steps if row[2] == 1], frequency),
        'baseline_next': step_times([row for row in left_steps if row[2] == 2], frequency),
        'baseline_paired_calls': step_times(left_applied, frequency),
        'experiment_paired_calls': step_times(right_applied, frequency),
        'scope': 'Accepted advancing World updates paired with the next pacer on the same engine thread. '
                 'Matches World tick, pacing and call counts, plus ordered kind-6 results, budget, '
                 'feature and RNG digests. A resumed search is timed inside its PE32 caller. '
                 'Worker decode and compute exclude guest snapshot and exchange costs. '
                 'Unpaired ticks, rare candidates and observational instrumentation limit the speed inference.',
    }


def load_arms(args):
    if args.bundle:
        with ZipFile(BytesIO(read_bytes(args.bundle))) as archive:
            return [tuple(read_member(archive, arm, name, cap) for name, cap in zip(FILES, MAX_BYTES))
                    for arm in ('pe32', 'native')]
    arms = [tuple((directory / name).read_bytes() for name in FILES) for directory in args.sessions]
    require(all(len(payload) <= limit for arm in arms for payload, limit in zip(arm, MAX_BYTES)),
            'Overlong profiling trace')
    return arms


def read_member(archive, arm, name, limit):
    member = archive.getinfo(arm + '/' + name)
    require(member.file_size <= limit, 'Overlong profiling bundle member')
    return archive.read(member)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('sessions', nargs='*', type=Path, help='PE32 and native session directories')
    parser.add_argument('--bundle', type=Path, help='SQLite-backed or local ZIP of both arms')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    if (args.bundle and args.sessions) or (not args.bundle and len(args.sessions) != 2):
        parser.error('Supply both session directories or a bundle')
    report = compare(*load_arms(args))
    result = (json.dumps(report, indent=2) + '\n').encode()
    if args.report:
        write_report(Path(__file__).resolve().parents[1], args.report, result)
    print(result.decode(), end='')


if __name__ == '__main__':
    main()
