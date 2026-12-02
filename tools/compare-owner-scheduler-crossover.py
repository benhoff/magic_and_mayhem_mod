#!/usr/bin/env python3
"""Compare complementary PE32 and cached scheduler treatments within matched saves."""
import argparse
from collections import defaultdict
from io import BytesIO
import json
from pathlib import Path
import random
from statistics import mean, median
import struct
from zipfile import ZipFile

from coverage_evidence import read_bytes
from drawing_observed_inputs import regular_bytes
from engine_cadence import decode_bytes, distribution, update_pacer_samples
from world_queue_probe import decode as decode_queue, timing_summary

ROW = struct.Struct('<34I')
MEASURED = 256
BLOCK = 4
CADENCE_HEADER = struct.Struct('<16I')
QUEUE_BYTES_LIMIT = 2 * 1024 * 1024
CADENCE_BYTES_LIMIT = 64 + 262144 * 96
MASK = 0xffffffff
TRACE_FILES = (
    ('engine-cadence.bin', CADENCE_BYTES_LIMIT),
    ('resident-world/world-queue-probe.bin', QUEUE_BYTES_LIMIT),
    ('game/owner-repeat-benchmark-v1.bin', (MEASURED+1)*ROW.size),
)


def treatment(ordinal, phase):
    orientation = (((ordinal // BLOCK) * 0x9e3779b9 + 0x53a2c58f) & MASK) >> 31
    return int((ordinal % BLOCK in (1, 2)) ^ orientation ^ phase)


def require(condition, error):
    if not condition:
        raise ValueError(error)


def clock(row):
    return row[3] | row[4] << 32


def cpu_ms(before, after):
    require(all(b >= a for a, b in zip(before, after, strict=True)),
            'Engine thread CPU counters regressed')
    return (sum(after) - sum(before)) / 10000


def cadence_cpu(row):
    return row[15] | row[16] << 32, row[17] | row[18] << 32


def read_replay(session, phase):
    return decode_replay(*(regular_bytes(session/path, limit) for path, limit in TRACE_FILES), phase)


def read_bundle(bundle, save):
    with ZipFile(BytesIO(read_bytes(bundle))) as archive:
        replays = []
        for phase in (0, 1):
            traces = []
            for name, limit in TRACE_FILES:
                member = archive.getinfo(f'{save}-{phase+1}/{name}')
                require(member.file_size <= limit, f'Overlong crossover member {member.filename}')
                traces.append(archive.read(member))
            replays.append(decode_replay(*traces, phase))
    return compare(*replays)


def decode_replay(cadence, queue_trace, probe, phase):
    freq, stream = decode_bytes(cadence)
    require(CADENCE_HEADER.unpack_from(cadence)[11] == 2, 'Need CPU at update and pacer entry')

    def wall(ticks):
        return ticks * 1000 / freq

    pair_times = update_pacer_samples(freq, stream)
    windows = defaultdict(list)
    current = []
    for row in stream:
        if row[1] == 2:
            current = [row]
        elif current:
            current.append(row)
            if row[1] == 11:
                key = (current[0][6], row[5])
                if key in pair_times:
                    windows[row[5]].append(current)
                current = []

    trace = decode_queue(queue_trace)
    require(trace.mode == 1 and trace.frequency == freq, 'Need coarse queue timing on cadence clock')
    timing_summary(trace)
    queues = defaultdict(list)
    for row in trace.turns:
        queues[(row[3], row[2])].append(row)

    require(len(probe) == (MEASURED+1)*ROW.size, 'Scheduler crossover capture is incomplete')
    samples = list(ROW.iter_unpack(probe))
    first_tick = samples[0][4]
    result = {}
    for ordinal, sample in enumerate(samples):
        require(sample[:4] == (0x3142434d, 1, ROW.size, freq) and
                sample[4] == (first_tick + ordinal) & MASK and sample[33] == ordinal and
                sample[7] == treatment(ordinal, phase) and sample[6] > 0,
                'Scheduler sample has unexpected tick, route, or size')
        if ordinal == MEASURED:
            break  # The final scheduler return writes the buffer.
        tick = sample[4]
        require(len(windows[tick]) == 1, f'Tick {tick} lacks a unique advancing update and pacer')
        update, *body, pacer, pacer_ret = windows[tick][0]
        require(pacer[1] == 1 and pacer_ret[1] == 11 and update[7:9] == pacer[7:9],
                f'Tick {tick} has inconsistent pacer markers')
        queue_calls = [row for row in body if row[1] == 8]
        turns = queues[(update[6], tick)]
        require(len(queue_calls) == len(turns) == 1, f'Tick {tick} lacks a unique World queue')
        queue = turns[0]
        enter, finish = queue[8], queue[23]
        begin = clock(update)
        owner_begin = begin + ((sample[8]-begin) & MASK)
        owner_finish = owner_begin + ((sample[10]-sample[8]) & MASK)
        require(begin <= owner_begin <= owner_finish <= clock(queue_calls[0]) <=
                enter <= finish <= clock(pacer) and queue[4] == queue_calls[0][13],
                f'Tick {tick} does not contain the expected scheduler and queue boundaries')
        to_pacer, in_pacer = pair_times[(update[6], tick)]
        signature = (*sample[4:7], *sample[12:32], update[6], *update[7:11],
                     queue[4], sum(row[1] == 7 for row in body), sum(row[1] == 5 for row in body))
        result[tick] = {
            'route': sample[7], 'signature': signature, 'queue_bytes': queue[6:8],
            'timing_ms': {
                'time_to_pacer_wall': to_pacer,
                'inside_pacer_wall': in_pacer,
                'through_pacer_wall': to_pacer + in_pacer,
                'primary_scheduler_wall': wall(owner_finish-owner_begin),
                'before_queue_wall': wall(enter-begin),
                'world_queue_wall': wall(finish-enter),
                'world_ack_wall': wall(queue[20]-queue[17]),
                'after_queue_wall': wall(clock(pacer)-finish),
                'time_to_pacer_cpu': cpu_ms(cadence_cpu(update), cadence_cpu(pacer)),
                'world_queue_cpu': cpu_ms(queue[9:11], queue[24:26]),
                'world_ack_cpu': cpu_ms(queue[18:20], queue[21:23]),
            },
        }
    return result


def effect(differences):
    """Estimate the typical four-tick contrast and resample consecutive groups."""
    blocks = [mean(differences[start:start+BLOCK]) for start in range(0, len(differences), BLOCK)]
    # Resample 16-tick sequences to preserve some short-range dependence.
    span = 4
    samples = []
    rng = random.Random(0x415c40)
    for _ in range(3000):
        starts = [rng.randrange(len(blocks)) for _ in range(0, len(blocks), span)]
        samples.append(median([blocks[(start+step) % len(blocks)]
                               for start in starts for step in range(span)][:len(blocks)]))
    samples.sort()
    return {'median_block_ms': median(blocks), 'mean_ms': mean(blocks),
            'block_bootstrap_95_ms': [samples[75], samples[2924]], 'blocks': len(blocks)}


def compare(first, second):
    require(len(first) == MEASURED and list(first) == list(second),
            'Complementary replays used different World windows')
    route_rows = [[], []]
    equal_payload_sizes = []
    for tick in first:
        a, b = first[tick], second[tick]
        require(a['route'] != b['route'], f'Tick {tick} did not cross treatments')
        require(a['signature'] == b['signature'], f'Tick {tick} changed scheduler or update witness')
        equal_payload_sizes.append(a['queue_bytes'] == b['queue_bytes'])
        route_rows[a['route']].append(a['timing_ms'])
        route_rows[b['route']].append(b['timing_ms'])

    metrics = route_rows[0][0]
    route_pairs = list(zip(*route_rows, strict=True))
    differences = {key: [b[key]-a[key] for a, b in route_pairs] for key in metrics}
    full_payload_blocks = [
        start for start in range(0, len(first), BLOCK)
        if all(equal_payload_sizes[start:start+BLOCK])
    ]
    same_size_sensitivity = {}
    for key in ('time_to_pacer_wall', 'primary_scheduler_wall', 'world_queue_wall'):
        if key in differences and full_payload_blocks:
            values = differences[key]
            same_size_sensitivity[key] = median([mean(values[start:start+BLOCK])
                                                 for start in full_payload_blocks])
    return {
        'samples_per_treatment': len(first), 'ticks': [next(iter(first)), next(reversed(first))],
        'queue_payload_size_mismatches': len(first) - sum(equal_payload_sizes),
        'equal_queue_size_blocks': len(full_payload_blocks),
        'equal_queue_size_median_block_ms': same_size_sensitivity,
        'pe32': {key: distribution([row[key] for row in route_rows[0]]) for key in metrics},
        'cached': {key: distribution([row[key] for row in route_rows[1]]) for key in metrics},
        'cached_minus_pe32': {
            key: effect(values) for key, values in differences.items()
        },
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('phase_zero', type=Path, nargs='?')
    parser.add_argument('phase_one', type=Path, nargs='?')
    parser.add_argument('--bundle', type=Path, help='Read an archived crossover input bundle')
    parser.add_argument('--save', help='Save tag in the bundle')
    args = parser.parse_args()
    if args.bundle and args.save and not (args.phase_zero or args.phase_one):
        report = read_bundle(args.bundle, args.save)
    elif args.phase_zero and args.phase_one and not (args.bundle or args.save):
        report = compare(read_replay(args.phase_zero, 0), read_replay(args.phase_one, 1))
    else:
        parser.error('Provide both session directories or use --bundle with --save')
    print(json.dumps(report, indent=2))


if __name__ == '__main__':
    main()
