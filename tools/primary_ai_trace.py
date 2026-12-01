"""Read the bounded primary AI timing and byte-exact model observations."""
from collections import Counter
from hashlib import sha256
from math import ceil
from statistics import median
import struct

from primary_ai_launch import HEADER, MAGIC, SIZE, TRACE_MODELS, TRACE_ROWS, TRACE_SIZE
from engine_cadence import decode_bytes as decode_cadence

ROW = struct.Struct('<8I')
UNSEEN = 0xffffffff
OUTCOMES = {1:'applied', 2:'shadow', 3:'timeout', 4:'refused', 5:'clock-error'}


def timing(data):
    if len(data) != SIZE + TRACE_SIZE:
        raise ValueError('Primary AI trace length')
    wire = HEADER.unpack_from(data)
    trace = HEADER.unpack_from(data, SIZE)
    if wire[:3] != (MAGIC, 1, SIZE) or wire[3] not in (1, 2) or wire[4] != 1:
        raise ValueError('Primary AI score header')
    if trace[:5] != (0x31525441, 1, TRACE_SIZE, TRACE_ROWS, TRACE_MODELS) or any(trace[11:]):
        raise ValueError('Primary AI trace header')
    frequency, guest, host, picked, models, refused = trace[5:11]
    if (not frequency or not 0 < guest <= min(wire[5], TRACE_ROWS)
            or not 0 <= host <= min(wire[6], TRACE_ROWS) or not host <= picked <= host + 1
            or models > TRACE_MODELS or wire[5] - wire[6] not in (0, 1)):
        raise ValueError('Primary AI trace counters')

    snapshots = []
    model_bytes = 4 + 128 * 128 * 4
    models_start = SIZE + HEADER.size + TRACE_ROWS * ROW.size
    for index in range(models):
        begin = models_start + index * model_bytes
        count, = struct.unpack_from('<I', data, begin)
        if not 0 < count <= 128:
            raise ValueError('Primary AI matrix extent')
        snapshot = data[begin+4:begin+4+count*count*4]
        snapshots.append(dict(id=index+1, dimension=count, sha256=sha256(snapshot).hexdigest()))
    if len({(entry['dimension'], entry['sha256']) for entry in snapshots}) != models:
        raise ValueError('Duplicate primary AI matrix')

    rows = []
    for index in range(guest):
        row = ROW.unpack_from(data, SIZE + HEADER.size + index * ROW.size)
        tick, prepare, wait, pickup, outcome, compute, model_check, model = row
        if outcome not in OUTCOMES or model > models or (index >= host and outcome not in (3, 5)):
            raise ValueError('Primary AI trace row')
        if pickup != UNSEEN and wait != UNSEEN and pickup > wait:
            raise ValueError('Primary AI pickup after reply')
        scale = 1_000_000 / frequency
        rows.append(dict(ordinal=index+1, tick=tick, prepare_us=prepare*scale,
                         wait_us=None if wait==UNSEEN or outcome==5 else wait*scale,
                         pickup_us=None if pickup==UNSEEN else pickup*scale,
                         compute_us=compute/1000 if index<host and compute!=UNSEEN else None,
                         model_check_us=model_check/1000 if index<host and model_check!=UNSEEN else None,
                         outcome=OUTCOMES[outcome], model=model))
    if any(left['tick']>right['tick'] for left,right in zip(rows,rows[1:])):
        raise ValueError('Primary AI tick order')
    return dict(requests=wire[5], replies=wire[6], shape_refusals=refused, samples=rows, models=snapshots)


def distribution(values):
    values = sorted(value for value in values if value is not None)
    if not values:
        return None
    return dict(count=len(values), median=median(values), p95=values[ceil(len(values)*.95)-1],
                p99=values[ceil(len(values)*.99)-1], maximum=values[-1])


def summary(trace, first, last):
    rows = [row for row in trace['samples'] if first<=row['tick']<=last]
    return dict(requests=len(rows), ticks=len({r['tick'] for r in rows}),
                outcomes=dict(Counter(r['outcome'] for r in rows)),
                matrices=dict(Counter(r['model'] for r in rows)),
                spans={key:distribution(r[key] for r in rows) for key in
                       ('prepare_us','wait_us','pickup_us','compute_us','model_check_us')})


def compare_tail(trace, cadence, first, last):
    frequency, events = decode_cadence(cadence)
    starts = {}
    before_animation = {}
    for row in events:
        event, tick, seq = row[1], row[5], row[6]
        qpc = row[3] | row[4] << 32
        if event == 2 and row[10] == 0:
            starts[seq] = qpc
        elif event == 5 and row[13] == 0x46b754 and first<=tick<=last and seq in starts:
            if tick in before_animation:
                raise ValueError('Ambiguous primary AI timing tick')
            before_animation[tick] = (qpc-starts[seq])*1_000_000/frequency
    if sorted(before_animation)!=list(range(first,last+1)):
        raise ValueError('Missing primary AI cadence ticks')
    cutoff = distribution(before_animation.values())['p99']
    slow = sorted(tick for tick,duration in before_animation.items() if duration>=cutoff)
    by_tick = {tick: [] for tick in slow}
    for row in trace['samples']:
        if row['tick'] in by_tick:
            by_tick[row['tick']].append(row)
    return [dict(tick=tick, before_animation_us=before_animation[tick], requests=len(by_tick[tick]),
                 prepare_us=sum(r['prepare_us'] for r in by_tick[tick]),
                 wait_us=sum(r['wait_us'] or 0 for r in by_tick[tick])) for tick in slow]
