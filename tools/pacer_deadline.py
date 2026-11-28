"""Read the owned pacer policy counters and partition a matched ABBA trace."""
from math import fsum
from statistics import fmean
import struct

from navigation_baseline import clock, cpu, stages
from navigation_performance import distribution, markers

WIRE = struct.Struct('<8s6I')
SAMPLE = struct.Struct('<3I')
RING = 4096
BYTES = WIRE.size + RING * SAMPLE.size
FILE = 'pacer-deadline-v2.bin'
ARMS = (0, 1, 1, 0)


def control_bytes(mode):
    return WIRE.pack(b'MNMPDW02', 2, BYTES, mode, 0, 0, 0) + bytes(RING * SAMPLE.size)


def counters(data):
    if len(data) != BYTES:
        raise ValueError('Pacer control extent')
    magic, version, size, mode, sleeps, late_entry, commits = WIRE.unpack_from(data)
    if (magic, version, size) != (b'MNMPDW02', 2, BYTES) or mode > 1:
        raise ValueError('Pacer control identity')
    return mode, sleeps, late_entry, commits


def signed_delta(a, b):
    return ((a - b + 2**31) % 2**32) - 2**31


def wake_samples(data):
    _, count, _, _ = counters(data)
    if count > RING:
        raise ValueError('Whole-session fallback observation exceeds the wake ring')
    return list(SAMPLE.iter_unpack(data[WIRE.size:WIRE.size+count*SAMPLE.size]))


def summarize_load(trace, control, sleeping):
    # Count the same initial accepted World intervals in both arms, including
    # the dense opening. Capture wake eligibility separately over the session.
    accepted = [row for row in trace['rows'] if row[1]==3 and row[21]&16][:101]
    if len(accepted)!=101 or any((b[2]-a[2])%2**32 != 1 or (b[20]-a[20])%2**32 != 1
                                for a,b in zip(accepted,accepted[1:])):
        raise ValueError('Require 100 consecutive loaded World intervals')
    mode, sleeps, late_entry, commits = counters(control)
    if mode != sleeping or bool(sleeps) != sleeping or commits < 100:
        raise ValueError('Dense load control disagrees with the selected mode')
    wall = [(clock(b)-clock(a))*1000/trace['frequency'] for a,b in zip(accepted,accepted[1:])]
    wakes = wake_samples(control)
    return dict(arm='deadline' if sleeping else 'poll', advancing_wall_ms=distribution(wall),
                over_51ms=sum(v>51 for v in wall), first_update=accepted[0][2],
                engine_thread_cpu_ms_per_update=(cpu(accepted[-1])-cpu(accepted[0]))/1_000_000,
                session_commits=commits, session_late_entries=late_entry, session_sleeps=sleeps,
                session_wake_over_deadline_ms=distribution([signed_delta(wake,end) for _,wake,end in wakes
                                                            if signed_delta(wake,end)>0]))


def compare(trace, epochs, population, control, arms=ARMS, *, short_sleep=False):
    if trace['version'] != 3 or len(epochs) != 4:
        raise ValueError('Require v3 call-body samples and four pacer epochs')
    points = [i for i, row in enumerate(trace['rows']) if row[1] == 5]
    if len(points) != 8:
        raise ValueError('Require four paired target-deadline marker windows')
    _, published, _, _ = counters(control)
    windows = []
    for arm, witness, start, stop in zip(arms, epochs, points[::2], points[1::2]):
        rows = trace['rows'][start:stop+1]
        if any(row[19] != population for row in rows if row[21] & 16):
            raise ValueError('Saved route population changed')
        measurement = markers(dict(trace, rows=rows))
        split = stages(trace, rows)
        if split['complete_updates'] < 100 or split['excluded_updates']:
            raise ValueError('Incomplete advancing call-body intervals')
        a, b = witness['counters_before'], witness['counters_after']
        sleeps, late_entry, commits = (v-u for u, v in zip(a[1:], b[1:]))
        if not max(0, published-RING) <= a[1] <= b[1] <= published:
            raise ValueError('Pacer samples missing from retained wake ring')
        wakes = [SAMPLE.unpack_from(control, WIRE.size + (i % RING)*SAMPLE.size)
                 for i in range(a[1], b[1])]
        min_margin, max_margin = (11, 46) if short_sleep else (5, 5)
        if any(not min_margin <= signed_delta(deadline, target) <= max_margin
               for target, _, deadline in wakes):
            raise ValueError('Wake sample differs from the selected wait policy')
        wake_error = [signed_delta(wake, target) for target, wake, _ in wakes]
        missed_deadline = [signed_delta(wake, deadline) for _, wake, deadline in wakes
                           if signed_delta(wake, deadline) > 0]
        if (a[0] != arm or b[0] != arm or
                not .95 * measurement['ticks'] <= commits <= 1.05 * measurement['ticks'] or
                not 0 <= sleeps <= commits or not 0 <= late_entry <= commits or (not arm and sleeps)):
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
            'sleeps':sleeps,'late_entries':late_entry,'commits':commits,
            'wake_error_ms':distribution(wake_error),
            'wake_over_deadline_ms':distribution(missed_deadline),
            'advancing_wall_ms':distribution(wall), 'over_50ms':sum(x>50 for x in wall),
            'over_51ms':sum(x>51 for x in wall)})
    poll = [w for w in windows if w['arm']=='poll']
    deadline = [w for w in windows if w['arm']=='deadline']
    a_rate = [w['measurement']['advancing_hz'] for w in poll]
    cpu_win = min(w['pacer_cpu_ms'] for w in poll) - max(w['pacer_cpu_ms'] for w in deadline) >= 1
    cadence_ok = min(w['measurement']['advancing_hz'] for w in deadline) >= min(a_rate)*.98
    late_rate = {
        key: sum(w['over_51ms'] for w in group) / sum(w['advancing_wall_ms']['samples'] for w in group)
        for key, group in (('poll',poll),('deadline',deadline))
    }
    tail_ok = (
        late_rate['deadline'] <= late_rate['poll']+.02 and all(
            max(w['advancing_wall_ms'][q] for w in deadline) <=
            max(w['advancing_wall_ms'][q] for w in poll)+tolerance
            for q, tolerance in (('p95',1),('p99',2))
        )
    )
    recent_late = 0
    for _, wake, end in wake_samples(control):
        recent_late = ((recent_late << 1) | (signed_delta(wake, end) > 0)) & 0xffffffff
    fallback = recent_late.bit_count() >= 3
    wait_ok = all(w['sleeps'] > 0 for w in deadline) and not fallback
    return dict(windows=windows, pacing_gate_passed=cpu_win and cadence_ok and tail_ok and wait_ok,
                cpu_win=cpu_win,cadence_ok=cadence_ok,tail_ok=tail_ok,wait_ok=wait_ok,
                late_interval_share=late_rate,
                mean_pacer_cpu_ms={key:fmean(w['pacer_cpu_ms'] for w in group)
                                   for key,group in (('poll',poll),('deadline',deadline))},
                scope='One paired instrumented route. CPU is the original engine thread. '
                      'The pacer call includes original work outside the guarded clock loop. '
                      'Wake errors use the same clock the original comparison reads.')
