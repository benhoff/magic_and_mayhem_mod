"""Join owned native acknowledgement timings to the same accepted World updates."""
from bisect import bisect_left
from math import isfinite
from statistics import fmean

from navigation_baseline import clock, cpu
from navigation_performance import distribution, markers


def require(condition, message):
    if not condition:
        raise ValueError(message)


def compare(nav, queue, host, population, *, diagnostic_close=False):
    require(nav['version'] == 3 and queue.mode == 1 and queue.version == 4
            and nav['frequency'] == queue.frequency, 'Require matched World and engine clocks')
    samples = host.get('world_ack_comparison')
    require(host.get('delivery_mode') == 'owned-v5' and isinstance(samples, list)
            and 200 <= len(samples) <= 4096 and host.get('source_outstanding') == 0,
            'Require complete native acknowledgement witnesses')
    count = str(len(samples))
    require(all(host.get(key) == count for key in ('completed', 'imports', 'verified_returns',
                                                   'source_accepted', 'source_returned')),
            'A native acknowledgement or original return is missing')
    normal_quit = host.get('normal_quit_retired') is True and not host.get('error')
    # The private timing driver closes its host window after the last marker.
    # Distinguish its drained shutdown from an error with pending World work.
    expected_close = (f'Owned World producer cancelled before normal Quit '
                      f'(accepted={count}, returned={count}, imports={count}, '
                      'outstanding=0, source_pending=0)')
    drained_close = diagnostic_close and (host.get('error') or '').splitlines()[:1] == [expected_close]
    require(normal_quit or drained_close, 'Unexpected native acknowledgement shutdown')
    measured = {}
    for generation, sample in enumerate(samples, 1):
        require(isinstance(sample, list) and len(sample) == 6, 'Invalid native timing row')
        g, optimized, *phases = sample
        require(type(g) is int and g == generation and isinstance(optimized, bool)
                and optimized == bool(((generation >> 2) ^ (generation >> 3) ^ (generation >> 5)) & 1)
                and all(type(ms) in (int, float) and isfinite(ms) and ms >= 0 for ms in phases),
                'Invalid native timing identity, assignment or elapsed')
        measured[g] = optimized, phases

    summary = markers(nav)
    start, end = (i for i, row in enumerate(nav['rows']) if row[1] == 5)
    rows = nav['rows'][start:end + 1]
    require(all(row[19] == population for row in rows if row[21] & 16), 'Population changed')
    accepted = [i for i, row in enumerate(rows) if row[1] == 3]
    queue_entries = [turn[8] for turn in queue.turns]
    first_turn = queue.turns[0]
    scale = 1000 / queue.frequency
    groups = {False: [], True: []}
    before_probe = 0
    for opening, closing in zip(accepted, accepted[1:]):
        a, b = rows[opening], rows[closing]
        stages = [row for row in rows[opening + 1:closing] if row[1] in (6, 7, 10, 8, 11)]
        require([row[1] for row in stages] == [6, 7, 10, 8, 11]
                and (b[2] - a[2]) % 2**32 == 1 and (b[20] - a[20]) % 2**32 == 1
                and all(row[21] & 48 == 48 for row in (a, *stages, b))
                and all((row[2], row[20]) == (b[2], a[20]) for row in stages),
                'Incomplete or reordered accepted update')
        _, enter, returned, pacer, pacer_returned = stages
        if clock(returned) < queue_entries[0]:
            # The coarse probe starts at World 48 even when the controller's
            # settled timing markers open earlier.
            gap = (first_turn[2] - b[2]) % 2**32
            require(first_turn[0] == 48 and 0 < gap < 48
                    and (first_turn[3] - a[20]) % 2**32 == gap,
                    'Unmatched update before the bounded World probe')
            before_probe += 1
            continue
        i = bisect_left(queue_entries, clock(enter))
        require(i < len(queue_entries) and queue_entries[i] < clock(returned)
                and (i + 1 == len(queue_entries) or queue_entries[i + 1] >= clock(returned)),
                'Expected one World queue within the original call')
        turn = queue.turns[i]
        g = turn[0]
        require(g in measured and turn[2:4] == (b[2], a[20]) and turn[5] & 1
                and clock(enter) <= turn[17] <= turn[20] <= clock(returned),
                'Missing signalled ACK in the matching original call')
        optimized, phases = measured[g]
        groups[optimized].append((
            *phases, (turn[20] - turn[17]) * scale, (clock(pacer) - clock(a)) * scale,
            (clock(b) - clock(a)) * scale,
            (turn[21] + turn[22] - turn[18] - turn[19]) / 10000,
            (cpu(b) - cpu(a) - (cpu(pacer_returned) - cpu(pacer))) / 10000))
    result = {}
    for optimized, name in ((False, 'previous'), (True, 'optimized')):
        values = groups[optimized]
        require(len(values) >= 100, 'Too few matched updates for each ACK path')
        acquire, decode, handoff, publish, reply, pre_pacer, update, reply_cpu, outside_cpu = zip(*values)
        result[name] = dict(
            updates=len(values), native_acquire_ms=fmean(acquire), native_decode_ms=fmean(decode),
            native_handoff_ms=fmean(handoff), native_publish_ms=fmean(publish),
            reply_wall_ms=distribution(reply), pre_pacer_wall_ms=distribution(pre_pacer),
            update_wall_ms=distribution(update), reply_engine_cpu_ms=fmean(reply_cpu),
            outside_pacer_engine_cpu_ms=fmean(outside_cpu),
            updates_over_51ms=sum(value > 51 for value in update))
    return dict(arms=result, measured_ticks=summary['ticks'], updates_before_queue_probe=before_probe,
                closure='normal_quit' if normal_quit else 'diagnostic_window_close',
                scope='Same-process assignment on the signalled resident route. Native phase elapsed '
                      'times and guest wall/CPU spans are joined by World generation. Acquire begins '
                      'at the successful native poll, and publish includes notification write.')
