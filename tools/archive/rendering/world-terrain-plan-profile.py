#!/usr/bin/env python3
"""Compare full and revision-referenced World requests within one live session."""

import argparse
from collections import defaultdict
import json
from pathlib import Path
from statistics import fmean
import struct

from navigation_baseline import clock, cpu
from navigation_performance import decode, distribution


def summarize(trace, planner, channel):
    activations = [row for row in trace['rows'] if row[1] == 9]
    if trace['version'] != 3 or len(activations) != 1 or activations[0][21] & 48 != 48:
        raise ValueError('Require one settled World call-stage activation')
    frequency = trace['frequency']
    start = clock(activations[0]) + 2*frequency
    end = start + 28*frequency
    if clock(trace['rows'][-1]) < end:
        raise ValueError('Incomplete 28-second World comparison window')
    rows = [row for row in trace['rows'] if start <= clock(row) <= end]
    if any(row[21] & 48 != 48 for row in rows):
        raise ValueError('World call-stage sampling changed during the comparison')
    samples = defaultdict(list)
    previous = 0
    for line in planner.splitlines():
        if not line.startswith('plan '):
            continue
        turn, tick, arm, size, bodies, revision, generation, deltas = map(int, line.split()[1:])
        if (turn != previous + 1 or arm not in (0, 1, 2) or not size or
                bool(revision) != (arm == 1) or bool(generation) != (arm == 1) or
                deltas > 4096 or (deltas and arm != 1)):
            raise ValueError('Invalid World planner comparison sample')
        previous = turn
        samples[tick].append((arm, size, bodies, revision, generation, deltas))

    built, appended, _, timed_out, refused = struct.unpack_from('<5I',channel,32)
    planned = [row[2] for frames in samples.values() for row in frames if row[2]]
    if (channel[:8] != b'MNMWTP01' or timed_out or refused or
            built != len(planned) or appended != sum(planned)):
        raise ValueError('The original World caller did not consume all observed native plans')

    points = [i for i, row in enumerate(rows) if row[1] == 3]
    arms = defaultdict(list)
    for low, high in zip(points, points[1:]):
        first, next_update = rows[low], rows[high]
        tick = next_update[2]
        if ((tick-first[2]) % 2**32 != 1 or (next_update[20]-first[20]) % 2**32 != 1 or
                first[21] & next_update[21] & 48 != 48):
            raise ValueError('Incomplete active original update during the comparison')
        pacers = [row for row in rows[low+1:high] if row[1] == 8]
        if len(pacers) != 1 or (pacers[0][2], pacers[0][20]) != (tick, first[20]):
            raise ValueError('Original update has no unique matched pacer entry')
        sample = samples.get(tick, ())
        if len(sample) != 1:
            raise ValueError('Original update has no unique matched World terrain request')
        arm, size, bodies, revision, generation, deltas = sample[0]
        is_cached = ((tick >> 3) ^ (tick >> 4)) & 1
        if bool(arm) != bool(is_cached) or not bodies:
            raise ValueError('Wrong trial assignment or an original search fallback')
        interval = (clock(next_update)-clock(first))*1000/trace['frequency']
        engine = (cpu(pacers[0])-cpu(first))/10000
        arms['cache' if is_cached else 'full'].append((interval, engine, size, bodies, arm, revision, generation, deltas))

    result = {}
    for name in ('full', 'cache'):
        observations = arms[name]
        if len(observations) < 80:
            raise ValueError('Require at least 80 completed original updates per arm')
        intervals, engine, sizes, bodies, modes, revisions, generations, deltas = zip(*observations)
        misses = sum(ms > 50 for ms in intervals)
        result[name] = dict(updates=len(observations), over_50_ms=misses,
            over_50_percent=100*misses/len(observations), pre_pacer_engine_cpu_ms=fmean(engine),
            update_wall_ms=distribution(intervals), request_bytes=distribution(sizes),
            installed_bodies=sum(bodies), full_fallbacks=modes.count(2),
            definition_overrides=distribution(deltas),
            map_revisions=sorted(set(zip(generations, revisions))-{(0, 0)}))
    if result['cache']['full_fallbacks']:
        raise ValueError('The cached comparison arm did not consistently use the acknowledged map')
    return dict(window_seconds=28, warmup_seconds=2, arms=result,
        scope='Same-process ABBA blocks. Original engine-thread CPU from accepted update to pacer entry. '
              'The wall budget counts complete consecutive accepted-update intervals strictly over 50 ms.')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('engine_trace', type=Path)
    parser.add_argument('planner_log', type=Path)
    parser.add_argument('plan_channel', type=Path)
    args = parser.parse_args()
    with args.plan_channel.open('rb') as file:
        channel = file.read(64)
    print(json.dumps(summarize(decode(args.engine_trace.read_bytes()), args.planner_log.read_text(), channel), indent=2))


if __name__ == '__main__':
    main()
