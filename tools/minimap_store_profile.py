"""Compare minimap store strategies within one marked original battle."""
from collections import defaultdict
from statistics import fmean
import struct

from navigation_baseline import clock, cpu
from navigation_performance import distribution

FILE = 'minimap-store-profile.bin'
HEADER = struct.Struct('<8sII')
ROW = struct.Struct('<4I')
LIMIT = 8192


def selected(tick):
    return ((0x96 >> (tick & 7)) ^ (((tick >> 3) * 0x9e3779b9 & 0xffffffff) >> 31)) & 1


def compare(nav, raw, population):
    if len(raw) < HEADER.size or nav['version'] != 6:
        raise ValueError('Missing minimap store or caller trace')
    magic, count, overflow = HEADER.unpack_from(raw)
    if (magic != b'MNMMST01' or overflow or not 0 < count <= LIMIT
            or len(raw) != HEADER.size + count * ROW.size):
        raise ValueError('Incomplete minimap store profile')
    stores = defaultdict(list)
    for tick, arm, outcome, cells in ROW.iter_unpack(raw[HEADER.size:]):
        if arm != selected(tick) or outcome not in (0, 1, 2) or not 0 < cells <= 65536:
            raise ValueError('Invalid minimap store observation')
        stores[tick].append((arm, outcome, cells))

    rows = nav['rows']
    marks = [index for index, row in enumerate(rows) if row[1] == 5]
    if len(marks) != 2:
        raise ValueError('Require exactly one marked battle window')
    rows = rows[marks[0]:marks[1]+1]
    if any((row[21] & 16) and row[19] != population for row in rows):
        raise ValueError('Minimap fixture population changed')
    edges = [index for index, row in enumerate(rows) if row[1] == 3]
    arms = {0: [], 1: []}
    frequency = nav['frequency']

    def elapsed(a, b):
        return (clock(b) - clock(a)) * 1000 / frequency

    for lo, hi in zip(edges, edges[1:]):
        first, next_update = rows[lo], rows[hi]
        if (next_update[2] != (first[2] + 1) % 2**32
                or next_update[20] != (first[20] + 1) % 2**32):
            raise ValueError('Noncontiguous accepted minimap updates')
        boundary = [row for row in rows[lo+1:hi] if row[1] in (21, 25, 8)]
        if ([row[1] for row in boundary] != [21, 25, 8]
                or any((row[2], row[20]) != (next_update[2], first[20]) for row in boundary)):
            raise ValueError('Incomplete or crossed minimap timing boundaries')
        start, finish, pacer = boundary
        admitted = stores[next_update[2]]
        if len(admitted) != 1:
            raise ValueError('Require one terrain update for each admitted minimap call')
        arm, outcome, cells = admitted[0]
        if outcome != arm:
            raise ValueError('Requested minimap store path did not complete')
        arms[arm].append((elapsed(start, finish), (cpu(finish) - cpu(start)) / 10000,
                          elapsed(first, pacer), elapsed(first, next_update), cells))

    def summarize(samples):
        if len(samples) < 100:
            raise ValueError('Too few matched minimap timing samples')
        return dict(
            updates=len(samples),
            minimap_elapsed_ms=distribution([sample[0] for sample in samples]),
            minimap_cpu_ms=fmean(sample[1] for sample in samples),
            pre_pacer_elapsed_ms=distribution([sample[2] for sample in samples]),
            updates_over_50_ms=sum(sample[3] > 50 for sample in samples),
            updates_over_51_ms=sum(sample[3] > 51 for sample in samples),
            terrain_words=sorted({sample[4] for sample in samples}))

    return dict(scalar=summarize(arms[0]), batch=summarize(arms[1]), observed_terrain_calls=count,
                scope='Both store paths in balanced eight-tick blocks in one saved-battle window. '
                      'Caller elapsed and mean engine CPU include all minimap subwork and timing calls.')
