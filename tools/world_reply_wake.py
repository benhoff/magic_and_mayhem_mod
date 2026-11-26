"""Measure the four controlled wake epochs against the same engine clock."""
from dataclasses import replace
from math import fsum
from statistics import fmean

from navigation_baseline import clock, stages
from navigation_performance import distribution, markers
from world_queue_probe import timing_summary

ARMS = (0, 1, 1, 0)


def compare(nav, queue, population):
    if nav['version'] != 3 or queue.version != 4 or queue.frequency != nav['frequency']:
        raise ValueError('Require current reply timing and matched v3 engine clocks')
    points = [i for i, row in enumerate(nav['rows']) if row[1] == 5]
    if len(points) != 8:
        raise ValueError('Require four complete reply wake epochs')
    windows = []
    for arm, start, stop in zip(ARMS, points[::2], points[1::2]):
        rows = nav['rows'][start:stop+1]
        if any(row[19] != population for row in rows if row[21] & 16):
            raise ValueError('The saved-route population changed')
        measurement = markers(dict(nav, rows=rows))
        partition = stages(nav, rows)
        if partition['complete_updates'] < 100:
            raise ValueError('Too few complete call-body updates')
        begin, end = clock(rows[0]), clock(rows[-1])
        turns = tuple(turn for turn in queue.turns if begin <= turn[8] < end)
        if len(turns) < 100 or any(turn[5] & 1 != arm for turn in turns):
            raise ValueError('Reply arm differs from its measured World queues')
        timing = timing_summary(replace(queue, turns=turns))
        signalled = sum(bool(turn[5] & 4) for turn in turns)
        if arm and not signalled:
            raise ValueError('The blocking arm recorded no delivered file notifications')
        accepted = [row for row in rows if row[1] == 3]
        walls = [(clock(b)-clock(a))*1000/queue.frequency for a,b in zip(accepted,accepted[1:])
                 if a[21] & b[21] & 16 and (b[2]-a[2]) % 2**32 == 1
                 and (b[20]-a[20]) % 2**32 == 1]
        if not walls:
            raise ValueError('No consecutive advancing updates')
        misses = sum(wall > 50 for wall in walls)
        windows.append({
            'arm': 'signal' if arm else 'poll', 'measurement': measurement,
            'partitions': partition, 'queue_timing': timing,
            'outside_pacer_cpu_ms': fsum(part['mean_cpu_ms']
                 for name,part in partition['parts'].items() if name != 'pacer_call'),
            'reply_wall_ms': distribution([(t[20]-t[17])*1000/queue.frequency for t in turns]),
            'reply_cpu_ms': timing['mean_engine_thread_cpu_ms']['request_to_ack'],
            'blocked_queues': sum(bool(turn[5] & 2) for turn in turns),
            'signalled_queues': signalled,
            'advancing_wall_ms': distribution(walls),
            'over_50ms': misses, 'over_50ms_fraction': misses/len(walls)})
    controls = [windows[0],windows[3]]
    signals = windows[1:3]
    keys = ('outside_pacer_cpu_ms','reply_cpu_ms','over_50ms_fraction')
    differences = {key: fmean(w[key] for w in signals) - fmean(w[key] for w in controls)
                   for key in keys}
    rates = [w['measurement']['advancing_hz'] for w in controls]
    cpu = [w['outside_pacer_cpu_ms'] for w in controls]
    stable = max(rates)/min(rates) <= 1.02 and max(cpu)-min(cpu) <= .5
    return dict(windows=windows, signal_minus_poll=differences, polling_controls_stable=stable,
                scope='One process and one ordinary saved route. Both arms publish file notifications. '
                      'Wall intervals include pacing, and CPU is for the original engine thread. '
                      'A delivered notification is an observed wait result, not a reply validity check.')
