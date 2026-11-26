"""Read the owned pacer policy counters and partition a matched ABBA trace."""
from math import fsum
from statistics import fmean
import struct

from navigation_baseline import clock, stages
from navigation_performance import distribution, markers

WIRE = struct.Struct('<8s6I')
FILE = 'pacer-deadline-v1.bin'
ARMS = (0, 1, 1, 0)


def counters(data):
    if len(data) != WIRE.size:
        raise ValueError('Pacer control extent')
    magic, version, size, mode, sleeps, requested, commits = WIRE.unpack(data)
    if (magic, version, size) != (b'MNMPDW01', 1, WIRE.size) or mode > 1:
        raise ValueError('Pacer control identity')
    return mode, sleeps, requested, commits


def compare(trace, epochs, population):
    if trace['version'] != 3 or len(epochs) != 4:
        raise ValueError('Require v3 call-body samples and four pacer epochs')
    points = [i for i, row in enumerate(trace['rows']) if row[1] == 5]
    if len(points) != 8:
        raise ValueError('Require four paired target-deadline marker windows')
    windows = []
    for arm, witness, start, stop in zip(ARMS, epochs, points[::2], points[1::2]):
        rows = trace['rows'][start:stop+1]
        if any(row[19] != population for row in rows if row[21] & 16):
            raise ValueError('Saved route population changed')
        measurement = markers(dict(trace, rows=rows))
        split = stages(trace, rows)
        if split['complete_updates'] < 100 or split['excluded_updates']:
            raise ValueError('Incomplete advancing call-body intervals')
        a, b = witness['counters_before'], witness['counters_after']
        sleeps, requested, commits = (v-u for u, v in zip(a[1:], b[1:]))
        if (a[0] != arm or b[0] != arm or
                not .95 * measurement['ticks'] <= commits <= 1.05 * measurement['ticks'] or
                not 0 <= sleeps <= requested or bool(sleeps) != bool(arm)):
            raise ValueError('The guarded 50 ms path or selected wait arm differs')
        accepted = [row for row in rows if row[1] == 3]
        wall = [(clock(y)-clock(x))*1000/trace['frequency'] for x,y in zip(accepted,accepted[1:])
                if x[21]&y[21]&16 and (y[2]-x[2]) % 2**32 == 1 and (y[20]-x[20]) % 2**32 == 1]
        if not wall:
            raise ValueError('No consecutive advancing updates')
        windows.append({
            'arm':'deadline' if arm else 'poll',
            'measurement':measurement, 'partitions':split['complete_updates'],
            'pacer_cpu_ms':split['parts']['pacer_call']['mean_cpu_ms'],
            'pacer_wall_ms':split['parts']['pacer_call']['wall_ms'],
            'outside_pacer_cpu_ms':fsum(p['mean_cpu_ms'] for name,p in split['parts'].items() if name!='pacer_call'),
            'sleeps':sleeps,'requested_ms':requested,'commits':commits,
            'advancing_wall_ms':distribution(wall), 'over_50ms':sum(x>50 for x in wall),
            'over_51ms':sum(x>51 for x in wall)})
    poll = [windows[0],windows[-1]]
    deadline = windows[1:3]
    a_rate = [w['measurement']['advancing_hz'] for w in poll]
    cpu_win = min(w['pacer_cpu_ms'] for w in poll) - max(w['pacer_cpu_ms'] for w in deadline) >= 1
    cadence_ok = min(w['measurement']['advancing_hz'] for w in deadline) >= min(a_rate)*.98
    tail_ok = max(w['advancing_wall_ms']['p95'] for w in deadline) <= max(w['advancing_wall_ms']['p95'] for w in poll)+1
    return dict(windows=windows, pacing_gate_passed=cpu_win and cadence_ok and tail_ok,
                cpu_win=cpu_win,cadence_ok=cadence_ok,tail_ok=tail_ok,
                mean_pacer_cpu_ms={key:fmean(w['pacer_cpu_ms'] for w in group)
                                   for key,group in (('poll',poll),('deadline',deadline))},
                scope='One paired instrumented route. CPU is the original engine thread. '
                      'The pacer call includes original work outside the guarded clock loop. '
                      'The guarded counters witness a 50 ms period and the actual sleep path.')
