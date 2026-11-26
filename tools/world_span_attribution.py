"""Join bounded nav v4–v6 and World queue v5 diagnostics at the F11 markers."""
from collections import defaultdict
from statistics import fmean

from navigation_baseline import clock, cpu
from navigation_performance import markers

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


def analyze(nav, queue):
    require(nav['version'] in (4, 5, 6) and queue.version == 5 and queue.mode == 4 and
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
    require(all(row[19] == 12 for row in rows if row[21] & 16), 'The fixture population changed')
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
