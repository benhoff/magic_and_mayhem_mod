"""Strict bounded engine trace decoder; counters and nesting, not frame parity."""
from collections import Counter
import math
import statistics
import struct
from drawing_observed_inputs import regular_bytes

EVENTS={1:'pacer-enter',11:'pacer-return',2:'accepted-update',3:'world-tick',
        5:'animation-enter',15:'animation-return',6:'scheduler-enter',16:'scheduler-return',
        7:'maintenance-enter',17:'maintenance-return',8:'world-queue-enter'}
ROUTE_EVENTS={9:'draw-suppression-gate',10:'draw-transition-gate',18:'world-scene-enter',20:'results-push',21:'scene-target-gate'}
EVENTS.update(ROUTE_EVENTS)

def distribution(values):
    if not values:return None
    values=sorted(values)
    return dict(samples=len(values),mean=statistics.mean(values),median=statistics.median(values),
                p95=values[math.ceil(len(values)*.95)-1],maximum=values[-1])

def decode(path):
    return decode_bytes(regular_bytes(path,64+262144*96))

def decode_bytes(raw):
    if len(raw)>64+262144*96:raise ValueError('Engine trace size limit')
    if len(raw)<64 or raw[:8]!=b'MNMCAD01':raise ValueError('Engine trace header')
    h=struct.unpack_from('<16I',raw)
    if h[2] not in (1,2) or h[3]!=96 or h[10]!=262144 or h[11] not in (0,1,2) or any(h[12:]):raise ValueError('Engine trace version/bounds')
    frequency=h[4]|h[5]<<32
    if not frequency or not 1<=h[6]<=h[10] or h[7] or h[8] or not h[9]:raise ValueError('Engine trace incomplete/foreign-thread')
    if len(raw)!=64+h[6]*96:raise ValueError('Engine trace length')
    rows=list(struct.iter_unpack('<24I',raw[64:]));previous=0
    for index,r in enumerate(rows):
        qpc=r[3]|r[4]<<32
        if r[0]!=index+1 or r[1] not in EVENTS or h[2]==1 and r[1] in ROUTE_EVENTS or r[2]!=h[9] or r[10]>255 or qpc<previous:raise ValueError('Engine trace identity/time')
        if (r[1]==2 and h[11] or r[1]==1 and h[11]==2) and r[19]!=1:raise ValueError('Incomplete engine CPU sample')
        previous=qpc
    return frequency,rows

def update_pacer_samples(frequency, rows):
    """Pair each advancing update with its first following pacer entry and return."""
    samples = {}
    update = tick = pacer = None

    def timestamp(row):
        return row[3] | row[4] << 32

    for row in rows:
        event = row[1]
        if event == 2:
            update = row if row[10] == 0 else None
            tick = pacer = None
        elif event == 3 and update is not None:
            if tick is not None or (row[5] - update[5]) & 0xffffffff != 1:
                update = tick = pacer = None
            else:
                tick = row
        elif event == 1 and update is not None and tick is not None:
            if pacer is None and row[5] == tick[5]:
                pacer = row
            else:
                update = tick = pacer = None
        elif event == 11 and pacer is not None:
            if row[5] == tick[5]:
                samples[(update[6], tick[5])] = (
                    (timestamp(pacer) - timestamp(update)) * 1000 / frequency,
                    (timestamp(row) - timestamp(pacer)) * 1000 / frequency,
                )
            update = tick = pacer = None
    return samples


def summarize(path):
    frequency,rows=decode(path);counts=Counter(EVENTS[r[1]] for r in rows)
    stack=[];durations={e:[] for e in (1,5,6,7)};animation_changes=0;animation_active=0;frames=[];current=None
    for r in rows:
        event=r[1]
        if event in durations:stack.append(r)
        elif event in (11,15,16,17):
            if not stack or stack[-1][1]!=event-10:raise ValueError('Engine trace unmatched return')
            before=stack.pop()
            if event!=11 and before[13]!=r[13]:raise ValueError('Engine trace return caller')
            durations[event-10].append(((r[3]|r[4]<<32)-(before[3]|before[4]<<32))*1000/frequency)
            if event==15:
                animation_changes+=before[15:24]!=r[15:24]
                animation_active+=before[17]!=0
        if event==2:
            if current:frames.append(current)
            current=dict(sequence=r[6],counter_before=r[5],pacing_ms=r[7],companion=r[8],mode=r[10],
                         qpc=r[3]|r[4]<<32,events=Counter(),queue_counters=[],tick_counters=[],suppress_values=[])
        if current:
            current['events'][EVENTS[event]]+=1
            if event==3:current['tick_counters'].append(r[5])
            if event==8:current['queue_counters'].append(r[5]);current['suppress_values'].append(r[9])
    if stack:raise ValueError('Engine trace incomplete call')
    # Last accepted update has no following boundary and is deliberately excluded.
    active=[f for f in frames if f['events']['world-tick']==1 and f['mode']==0]
    if len(active)<100:raise ValueError('Insufficient counter-advancing updates')
    deltas=Counter((f['tick_counters'][0]-f['counter_before'])&0xffffffff for f in active)
    queue_counts=Counter(f['events']['world-queue-enter'] for f in active)
    animation_counts=Counter(f['events']['animation-enter'] for f in active)
    scheduler_counts=Counter(f['events']['scheduler-enter'] for f in active)
    queue_counter_matches=sum(all(q==f['tick_counters'][0] for q in f['queue_counters']) for f in active if f['queue_counters'])
    consecutive=[]
    for a,b in zip(frames,frames[1:]):
        if a['mode']==b['mode']==0 and (b['sequence']-a['sequence'])&0xffffffff==1:
            consecutive.append((b['qpc']-a['qpc'])*1000/frequency)
    pacer_samples = update_pacer_samples(frequency, rows)
    return dict(events=dict(counts),owner_thread=rows[0][2],frequency=frequency,records=len(rows),
        accepted_update_windows=len(frames),advancing_update_windows=len(active),counter_delta_counts=dict(deltas),
        queues_per_advancing_update=dict(queue_counts),animation_calls_per_advancing_update=dict(animation_counts),
        scheduler_calls_per_advancing_update=dict(scheduler_counts),queue_windows_matching_tick=queue_counter_matches,
        pacing_target_counts=dict(Counter(f['pacing_ms'] for f in active)),
        companion_counts=dict(Counter(f['companion'] for f in active)),
        mode_counts=dict(Counter(f['mode'] for f in frames)),
        suppressed_queue_values=dict(Counter(v for f in active for v in f['suppress_values'])),
        active_animation_calls=animation_active,animation_state_changes=animation_changes,
        accepted_update_interval_ms=distribution(consecutive),
        time_to_pacer_ms=distribution([sample[0] for sample in pacer_samples.values()]),
        advancing_update_pacer_wait_ms=distribution([sample[1] for sample in pacer_samples.values()]),
        call_wall_ms={EVENTS[e]:distribution(v) for e,v in durations.items()},
        excluded_final_update=True,
        scope='Observed pinned call sites only, unchanged pacing and simulation. Eight global ANI controllers, not all creature/effect animations. No render-only invocation, independent simulation clock, pixel equivalence or uninstrumented speed guarantee.')
