"""Decode bounded host minimap terrain timings and join them to engine ticks."""
from collections import Counter, defaultdict
from statistics import fmean
import struct

from minimap_store_profile import selected
from navigation_baseline import clock, cpu
from navigation_performance import distribution

FILE = 'minimap-host-profile.bin'
HEADER = struct.Struct('<8s4IQ')
ROW = struct.Struct('<8I4Q')


def summarize(raw, mode, navigation=None):
    if len(raw) < HEADER.size:
        raise ValueError('Missing host minimap profile')
    magic, fields, count, dropped, policy, frequency = HEADER.unpack_from(raw)
    if (magic != b'MNMMHM01' or fields != 16 or not 0 < count <= 8192 or dropped
            or not frequency or policy != {'compare':1, 'timing':2, 'compose-timing':3,
                                            'compose-compare':4, 'compose-default':0}[mode]
            or len(raw) != HEADER.size + ROW.size * count):
        raise ValueError('Incomplete host minimap profile')
    rows = list(ROW.iter_unpack(raw[HEADER.size:]))
    # The final column records checked word counts in comparison mode.
    if mode in ('compose-compare', 'compose-default'):
        expected = 6 if mode == 'compose-compare' else 4
        outcomes = Counter(row[6] for row in rows)
        fallback = {code: count for code, count in sorted(outcomes.items()) if 17 <= code <= 25}
        verified = [row for row in rows if row[6] == expected]
        if not verified or set(outcomes) - {expected, *fallback}:
            difference = next((row for row in rows if row[6] in (2, 7, 8)), None)
            if difference is not None and expected == 6:
                fields = tuple(word for pair in difference[8:11] for word in (pair & 0xffffffff, pair >> 32))
                detail = dict(zip(('reply_words', 'written_words', 'index', 'offset', 'expected', 'actual'), fields))
                raise ValueError(f'Invalid minimap composition results: {dict(outcomes)}. First difference {detail}')
            raise ValueError(f'Invalid minimap composition results: {dict(outcomes)}')
        if any(row[1] > 3 or not 0 < row[4] <= 65536 or row[3] > row[4]
               or (expected == 6 and not row[4] < row[11] <= 65536) for row in rows
               if row[6] == expected):
            raise ValueError('Invalid minimap composition sample')
        orientations = sorted({row[1] for row in verified})
        backgrounds = sorted({row[2] for row in verified})
        return dict(updates=len(rows), composed_updates=len(verified), orientations=orientations,
                    backgrounds=backgrounds, hidden_word_counts=sorted({row[3] for row in verified}),
                    compared_words=sum(row[11] for row in verified) if expected == 6 else 0,
                    visibility_masks=sorted({row[7] for row in verified}) if expected == 6 else [],
                    fallback_updates=fallback)
    composition = mode == 'compose-timing'
    if composition:
        refusals = Counter(row[6] for row in rows if row[6] >= 17)
        if refusals:
            reasons = {17: 'object or map', 18: 'caller',
                       19: 'outline geometry', 20: 'cell markers', 21: 'creature inputs',
                       22: 'creature row binding', 23: 'reply capacity',
                       24: 'legacy diamond border refusal', 25: 'ping inputs or row binding'}
            raise ValueError('Minimap composition fell back: ' + ', '.join(
                f'{reasons.get(code, code)} ({count})' for code, count in sorted(refusals.items())))
    if any(view > 3 or not 0 <= hidden <= cells <= 65536 or not cells or upload > 524288
           or outcome != ((4 if selected(tick) else 1) if composition
                          else (3 if mode == 'timing' and not selected(tick) else 1))
           for tick, view, _, hidden, cells, upload, outcome, *_ in rows):
        raise ValueError('Host minimap profile contains a refusal, mismatch or wrong timing arm')

    host = [row for row in rows if row[6] in (1, 4)]
    result = dict(updates=len(rows), host_updates=len(host),
                  orientations=sorted({row[1] for row in host}),
                  hidden_word_counts=sorted({row[3] for row in host}),
                  background_uploads=[dict(tick=row[0], background=row[2], words=row[5])
                                      for row in host if row[5]],
                  compared_words=sum(row[4] for row in host) if mode == 'compare' else 0)
    if composition:
        result['composed_updates'] = sum(row[6] == 4 for row in host)
    if mode == 'compare':
        return result
    if navigation['version'] != 6:
        raise ValueError('Require World call timings v6')
    marks = [i for i, row in enumerate(navigation['rows']) if row[1] == 5]
    if len(marks) != 2:
        raise ValueError('Require one timing window')
    nav = navigation['rows'][marks[0]:marks[1]+1]
    nav_frequency = navigation['frequency']
    by_tick = defaultdict(list)
    for row in rows:
        by_tick[row[0]].append(row)
    updates = [i for i, row in enumerate(nav) if row[1] == 3]
    arms = {0: [], 1: []}
    for lo, hi in zip(updates, updates[1:]):
        first, following = nav[lo], nav[hi]
        tick = following[2]
        boundaries = [row for row in nav[lo+1:hi] if row[1] in (21, 25)]
        if ((tick-first[2]) % 2**32 != 1 or (following[20]-first[20]) % 2**32 != 1
                or [row[1] for row in boundaries] != [21, 25]
                or any((row[2], row[20]) != (tick, first[20]) for row in boundaries)
                or len(by_tick[tick]) != 1):
            raise ValueError('Missing one minimap update for an advancing engine tick')
        start, finish = boundaries
        row = by_tick[tick][0]
        arms[selected(tick)].append((row, (cpu(finish)-cpu(start)) / 10000,
                                     (clock(finish)-clock(start)) * 1000 / nav_frequency,
                                     (clock(following)-clock(first)) * 1000 / nav_frequency))

    for arm, name in enumerate(('terrain_only', 'composition') if composition else ('pe32', 'arm64')):
        samples = arms[arm]
        if len(samples) < 50:
            raise ValueError('Too few complete timing samples in an arm')
        measurements = dict(updates=len(samples), minimap_cpu_ms=fmean(s[1] for s in samples),
                            minimap_wall_ms=distribution([s[2] for s in samples]),
                            engine_tick_ms=distribution([s[3] for s in samples]),
                            updates_over_50_ms=sum(s[3] > 50 for s in samples),
                            snapshot_ms=distribution([s[0][8] * 1000 / frequency for s in samples]))
        if arm or composition:
            measurements.update(
                publish_prepare_ms=distribution([s[0][9] * 1000 / frequency for s in samples]),
                round_trip_ms=distribution([s[0][10] * 1000 / frequency for s in samples]),
                raster_ms=distribution([s[0][7] / 1_000_000 for s in samples]),
                commit_ms=distribution([s[0][11] * 1000 / frequency for s in samples]))
        result[name] = measurements
    return result
