"""Join the engine and sampled World queue diagnostics at the F11 markers."""
from bisect import bisect_left
from collections import defaultdict
from statistics import fmean

from navigation_baseline import clock, cpu
from navigation_performance import distribution, markers

POST = (
    (10, 12, 'queue_return_to_surface_and_overlay_cleanup'),
    (12, 13, 'remaining_scene_method'),
    (13, 14, 'scene_caller_followup'),
    (14, 17, 'remaining_message_dispatch'),
    (17, 8, 'message_drain_to_pacer'),
)


FOLLOWUP = (
    (13, 18, 'optional_dc_and_initial_setup'),
    (18, 19, 'conditional_first_interface_group'),
    (19, 20, 'conditional_4d84b0'),
    (20, 21, 'interface_call_4da460'),
    (21, 22, 'conditional_555990_and_4dac90'),
    (22, 23, 'tooltip_call_4db7e0'),
    (23, 24, 'optional_overlay_and_copy_setup'),
    (24, 14, 'deferred_copy_drain_58d660'),
)

def require(condition, message):
    if not condition:
        raise ValueError(message)


def elapsed(a, b, frequency):
    return (clock(b) - clock(a)) * 1000 / frequency


def cpu_ms(a, b):
    return (cpu(b) - cpu(a)) / 10000


def analyze(nav, queue, *, population=12):
    require(nav['version'] in (4, 5, 6) and queue.version in (5, 6, 7, 8, 9) and queue.mode == 4 and
            queue.frequency == nav['frequency'], 'Require matched detailed engine and World traces')
    followup_spans = FOLLOWUP
    if nav['version'] == 6:
        followup_spans = (*FOLLOWUP[:4], (21, 25, 'conditional_555990'),
                          (25, 22, 'conditional_4dac90'), *FOLLOWUP[5:])
    followup_kinds = [span[0] for span in followup_spans] + [14]
    frequency = nav['frequency']
    points = [i for i, row in enumerate(nav['rows']) if row[1] == 5]
    require(len(points) == 2, 'Require one paired measurement window')
    start, end = points
    rows = nav['rows'][start:end+1]
    require(population is None or all(row[19] == population for row in rows if row[21] & 16), 'The fixture population changed')
    accepted = [i for i, row in enumerate(rows) if row[1] == 3]
    post = defaultdict(list)
    copy = defaultdict(list)
    followup = defaultdict(list)
    skipped = 0
    for lo, hi in zip(accepted, accepted[1:]):
        first, next_update = rows[lo], rows[hi]
        if (first[2] + 1) % 2**32 != next_update[2] or (first[20] + 1) % 2**32 != next_update[20]:
            skipped += 1
            continue
        boundary = [r for r in rows[lo+1:hi] if r[1] in (10, 12, 13, 14, 17, 8)]
        if [r[1] for r in boundary] != [10, 12, 13, 14, 17, 8]:
            skipped += 1
            continue
        require(all(r[21] & 48 == 48 for r in (first, *boundary, next_update)),
                'World and call-stage marks required')
        times = {r[1]:r for r in boundary}
        require(all((r[2], r[20]) == (next_update[2], first[20]) for r in boundary),
                'Post-queue marks cross an accepted update')
        for begin, finish, name in POST:
            a, b = times[begin], times[finish]
            post[name].append((cpu_ms(a, b), elapsed(a, b, frequency)))
        if nav['version'] >= 5:
            sub = [r for r in rows[lo+1:hi] if r[1] in followup_kinds]
            require([r[1] for r in sub] == followup_kinds
                    and all((r[2],r[20]) == (next_update[2],first[20]) for r in sub),
                    'Incomplete scene-followup marks')
            for (_, _, name), a, b in zip(followup_spans, sub, sub[1:]):
                followup[name].append((cpu_ms(a,b),elapsed(a,b,frequency)))
        copies = [r for r in rows[lo+1:hi] if r[1] in (15, 16)]
        require([r[1] for r in copies] in ([], [15, 16]), 'Unpaired or repeated whole-screen copy')
        if copies:
            a, b = copies
            if clock(b) <= clock(times[10]):
                name = 'before_queue_return'
            elif clock(a) >= clock(times[8]):
                name = 'after_pacer_entry'
            elif clock(times[10]) <= clock(a) <= clock(b) <= clock(times[8]):
                name = 'within_post_queue'
            else:
                raise ValueError('A copy crosses the queue-return/pacer window')
            copy[name].append((cpu_ms(a, b), elapsed(a, b, frequency)))
    complete = len(post[POST[0][2]])
    require(complete >= 100, 'Too few exact post-queue partitions')
    turns = [t for t in queue.turns if clock(rows[0]) <= t[8] < clock(rows[-1])]
    require(len(turns) >= 100 and all(t[5] & 1 for t in turns), 'Require the signalled resident route')
    terrain = {row[0]: value for row, value in zip(queue.turns, queue.terrain)}
    groups = {}
    for rate, arm in ((0, (0, 2)), (32, (1,)), (64, (3,))):
        group = [t for t in turns if t[0] % 4 in arm]
        require(len(group) >= 20, 'Too few interleaved World samples')
        pack = dict(worlds=len(group), walk_cpu_ms=fmean((t[15] + t[16] - t[12] - t[13])/10000 for t in group),
                    walk_wall_ms=fmean((t[14] - t[11])*1000/frequency for t in group))
        if rate:
            samples = sum(t[29] for t in group)
            eligible = sum(t[30] for t in group)
            require(samples >= 1000 and eligible, 'Too few timed callbacks')
            wall, empty, handled = (sum(t[k] for t in group) for k in (26, 27, 28))
            pack.update(samples=samples, eligible=eligible,
                        adapter_estimated_wall_ms=(wall-empty)*1000*rate/frequency/len(group),
                        empty_pair_us=empty*1e6/frequency/samples,
                        handled_wall_share=handled/wall)
            if terrain:
                pack['terrain_callback'], extra = terrain_samples(queue, terrain, group, rate)
                pack['adapter_estimated_wall_ms']-=extra
        groups[str(rate)]=pack
    def means(values):
        return dict(samples=len(values), cpu_ms=fmean(v[0] for v in values),
                    wall_ms=fmean(v[1] for v in values))
    return dict(measurement=markers(dict(nav, rows=rows)), complete_post_updates=complete,
                skipped_updates=skipped, post_queue={k:means(v) for k,v in post.items()},
                whole_screen_copy={k:means(v) for k,v in copy.items()},
                scene_followup={k:means(v) for k,v in followup.items()},
                callback_groups=groups,
                scope='Thread CPU for disjoint post-queue boundaries. Callback costs estimate elapsed '
                      'outer C observer work using randomized sampling and measured empty clock pairs. '
                      'Assembly thunks, original forwarded work, and unhooked calls stay in the walk remainder.')


def terrain_samples(queue, terrain, group, rate):
    detail = [terrain[t[0]] for t in group]
    complete = sum(t[3] for t in detail)
    require(complete >= 100 and not sum(t[4] for t in detail), 'Incomplete terrain callback samples')
    empty = sum(t[27] for t in group) / sum(t[29] for t in group)
    multiplier = 1000 * rate / queue.frequency / len(group)
    phases = {
        name:(sum(t[i] for t in detail) - empty * complete) * multiplier
        for i,name in enumerate(('request', 'caller_state', 'publish'))
    }
    measurements = dict(samples=complete, estimated_calls_per_world=complete*rate/len(group),
                        elapsed_ms_per_world=phases)
    request_clocks = 0
    if queue.version >= 7:
        sprite = sum(t[8] for t in detail)
        palette = sum(t[9] for t in detail)
        request_clocks = 2 * sprite + 3 * palette
        phases['request'] -= empty * request_clocks * multiplier
        measurements['request_detail_ms_per_world'] = {
            name:(sum(t[i] for t in detail) - empty * count) * multiplier
            for i,(name,count) in enumerate(
                (('sprite_copy',sprite),('palette_lookup',palette),('palette_pack',palette)),start=5)
        }
        measurements['request_samples'] = dict(sprite=sprite,palette=palette)
    caller_clocks = 0
    if queue.version >= 9:
        caller = sum(t[12] for t in detail)
        caller_clocks = 4 * caller
        phases['caller_state'] -= empty * caller_clocks * multiplier
        measurements['caller_detail_ms_per_world'] = {
            name:(sum(t[i] for t in detail) - empty * caller) * multiplier
            for i,name in enumerate(('frame_validation','workspace'),start=10)
        }
        measurements['caller_samples'] = caller
    # Estimate the added cost from all stamps inside the observed adapter.
    return measurements, (4 * complete + request_clocks + caller_clocks) * empty * multiplier


def compare_terrain_equal(nav, queue, *, palette=False, sprite=False, state=False,
                          palette_index=False, population=12):
    """Pair each accepted update with its own controlled terrain path."""
    require(sum((palette,sprite,state,palette_index)) <= 1, 'Select one terrain control')
    control_flag = 64 if state else 32 if sprite else 16 if palette else 0
    minimum_version = 9 if state or palette_index else 8 if sprite else 7 if palette else 6
    require(nav['version']==6 and minimum_version<=queue.version<=9 and nav['frequency']==queue.frequency,
            'Require the matching World comparison wire and clock')
    rows = nav['rows']
    start, end = (i for i,r in enumerate(rows) if r[1]==5)
    rows = rows[start:end+1]
    points = [i for i,r in enumerate(rows) if r[1]==3]
    times = [t[8] for t in queue.turns]
    terrain = {t[0]:detail for t,detail in zip(queue.turns,queue.terrain)}
    outcomes = defaultdict(list)
    for lo,hi in zip(points,points[1:]):
        a,b = rows[lo],rows[hi]
        index = bisect_left(times,clock(a))
        require(index<len(times) and times[index]<clock(b)
                and (index+1==len(times) or times[index+1]>=clock(b))
                and (a[2]+1)%2**32==b[2] and (a[20]+1)%2**32==b[20],
                'Require one World in every complete update')
        turn = queue.turns[index]
        steps = [r for r in rows[lo+1:hi] if r[1] in (7,10,8,11)]
        require([r[1] for r in steps]==[7,10,8,11] and
                all((r[2],r[20])==(b[2],a[20]) and r[21]&48==48 for r in steps),
                'Incomplete comparator update markers')
        queue_entry,queue_return,pacer,returned = steps
        require(clock(queue_entry)<=turn[8]<=clock(queue_return) and turn[5]&1
                and (population is None or a[19]==b[19]==population), 'Inconsistent comparator route')
        scalar = ((turn[0]>>2)^(turn[0]>>3)^(turn[0]>>5))&1
        require((turn[5]&112)==control_flag and bool(turn[5]&8)==bool(scalar),
                'Unbalanced terrain control assignment')
        elapsed_ms = elapsed(a,b,queue.frequency)
        outcomes['scalar' if scalar else 'wide'].append((
            turn, cpu_ms(a,b)-cpu_ms(pacer,returned), cpu_ms(queue_entry,queue_return), elapsed_ms,
            elapsed(a,pacer,queue.frequency), a[19], elapsed(queue_entry,queue_return,queue.frequency)))
    result = {}
    for method in ('scalar','wide'):
        values = outcomes[method]
        require(len(values)>=100,'Too few comparator updates')
        arms = {'updates':len(values),
                'cpu_outside_pacer_ms':fmean(v[1] for v in values),
                'queue_cpu_ms':fmean(v[2] for v in values),
                'wall_ms_per_update':fmean(v[3] for v in values),
                'over_50ms':sum(v[3]>50 for v in values),
                'walk_cpu_untimed_ms':fmean((t[15]+t[16]-t[12]-t[13])/10000 for t,*_ in values if not t[0]&1)}
        arms['terrain_by_rate'] = {
            str(rate):terrain_samples(queue,terrain,[t for t,*_ in values if t[0]%4==mod],rate)[0]
            for rate,mod in ((32,1),(64,3))
        }
        if palette_index:
            arms['queue_wall_ms']=distribution([v[6] for v in values])
        if state or palette_index:
            arms['pre_pacer_wall_ms']=distribution([v[4] for v in values])
            arms['over_51ms']=sum(v[3]>51 for v in values)
            arms['population_range']=[min(v[5] for v in values),max(v[5] for v in values)]
        result[method]=arms
    return dict(arms=result, scope='Balanced eight-update blocks in one process and saved route; count elapsed accepted-update intervals strictly over 50 ms.')
