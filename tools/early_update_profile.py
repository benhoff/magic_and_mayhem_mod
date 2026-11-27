"""Partition the optional No-CD v7–v12 pre-animation timing window."""
from statistics import fmean

from navigation_baseline import clock, cpu
from navigation_performance import distribution, markers

EARLY = (
    (27, 'service_487b10'),
    (28, 'service_485b00'),
    (26, 'branches_to_world_counter'),
    (33, 'counter_to_event_join'),
    (34, 'optional_branch_work'),
    (35, 'input_and_control_service'),
    (29, 'input_return_to_command_service'),
    (30, 'command_service_537fe0'),
    (31, 'command_return_to_maintenance'),
    (32, 'creature_maintenance_loop'),
    (6, 'maintenance_to_animation'),
)
LATE = (7, 10, 8, 11)
AI_BUDGET = (36, 37, 38)
AI_PHASES = ('primary_ai', 'secondary_ai', 'budgeted_ai_pair')
AI_INNER = (39, 40, 41, 42)
PLANNER_CALLS = {43: 'general_evaluator', 45: 'grouped_evaluator', 47: 'planning_snapshot'}
GROUPED_CALLS = {49: 'task_selector', 51: 'merge_distance'}
SELECTOR_CALLBACKS = {53: 'prepare', 55: 'next'}
INFERENCE = {57: 'task_inference'}


def paired_calls(rows, begin, end, kinds):
    """Pair inclusive timing boundaries in one slice."""
    observed = [row for row in rows if row[1] in kinds or row[1] - 1 in kinds]
    if len(observed) % 2:
        raise ValueError('Unmatched planning call')
    for a, b in zip(observed[::2], observed[1::2]):
        if (a[1] not in kinds or b[1] != a[1] + 1 or
                not begin[0] < a[0] < b[0] < end[0] or
                any((row[2], row[20]) != (begin[2], begin[20]) for row in (a, b))):
            raise ValueError('Invalid planning call order or counter boundary')
        yield a, b


def add_call(total, elapsed):
    wall, engine_cpu = elapsed
    total[0] += 1
    total[1] += wall
    total[2] += engine_cpu


def planner_calls(rows, begin, end, span, level):
    totals = {phase: [0, 0., 0.] for phase in PLANNER_CALLS.values()}
    grouped = []
    for a, b in paired_calls(rows, begin, end, PLANNER_CALLS):
        add_call(totals[PLANNER_CALLS[a[1]]], span(a, b))
        if a[1] == 45:
            grouped.append((a[0], b[0]))
    inner = {}
    if level >= 9:
        inner = {phase: [0, 0., 0.] for phase in GROUPED_CALLS.values()}
        selectors = []
        for a, b in paired_calls(rows, begin, end, GROUPED_CALLS):
            if not any(lo < a[0] < b[0] < hi for lo, hi in grouped):
                raise ValueError('Grouped subcall outside its original evaluator')
            add_call(inner[GROUPED_CALLS[a[1]]], span(a, b))
            if a[1] == 49:
                selectors.append((a[0], b[0]))
        if level >= 10:
            inner.update({name: [0, 0., 0.] for name in (*SELECTOR_CALLBACKS.values(),
                                                       *INFERENCE.values())})
            for a, b in paired_calls(rows, begin, end, SELECTOR_CALLBACKS):
                if not any(lo < a[0] < b[0] < hi for lo, hi in selectors):
                    raise ValueError('Task callback outside its selector')
                if a[23] != b[23] or not 0x401000 <= a[23] < 0x5c5000:
                    raise ValueError('Task callback target changed or is outside original text')
                label = SELECTOR_CALLBACKS[a[1]]
                elapsed = span(a, b)
                add_call(inner[label], elapsed)
                add_call(inner.setdefault(f'{label}_{a[23]:06x}', [0, 0., 0.]), elapsed)
            for a, b in paired_calls(rows, begin, end, INFERENCE):
                if not any(lo < a[0] < b[0] < hi for lo, hi in selectors):
                    raise ValueError('Inference outside its selector')
                elapsed = span(a, b)
                add_call(inner['task_inference'], elapsed)
                if level >= 11:
                    add_call(inner.setdefault(f'inference_cw_{a[23]:04x}', [0, 0., 0.]), elapsed)
    return totals, inner

def analyze_early_update(trace, population):
    if trace['version'] not in (7, 8, 9, 10, 11, 12):
        raise ValueError('Require No-CD early update stage profile v7–v12')
    timed_calls = trace['version'] >= 8
    summary = markers(trace)
    rows = trace['rows']
    start, end = [i for i, row in enumerate(rows) if row[1] == 5]
    window = rows[start:end + 1]
    if any(row[19] != population or row[21] & 48 != 48 for row in window):
        raise ValueError('Require the settled fixed-population stage window')
    expected = [kind for kind, _ in EARLY] + list(LATE)
    boundaries = {3, *expected}
    members = [i for i, row in enumerate(window) if row[1] == 3]
    cohorts = {'on_time': [], 'over_51ms': []}
    modes, allocations = {}, {}
    skipped_ai = refreshed_ai = 0
    energy_arms = {i: [] for i in range(4)}
    max_disputed = 0
    scale = 1000 / trace['frequency']
    for lo, hi in zip(members, members[1:]):
        first, final = window[lo], window[hi]
        if (final[2] - first[2]) % 2**32 != 1 or (final[20] - first[20]) % 2**32 != 1:
            raise ValueError('Require adjacent advancing updates')
        stages = [row for row in window[lo + 1:hi] if row[1] in boundaries]
        if [row[1] for row in stages] != expected:
            raise ValueError('Incomplete or reordered early update stages')
        if any((row[2], row[20]) != (first[2] if index < 2 else final[2], first[20])
               for index, row in enumerate(stages)):
            raise ValueError('Early update stage crossed a counter boundary')

        def span(a, b):
            return (clock(b) - clock(a)) * scale, (cpu(b) - cpu(a)) / 10000

        ai = [row for row in window[lo + 1:hi] if row[1] in AI_BUDGET]
        kinds = tuple(row[1] for row in ai)
        parent_start, parent_end = stages[3:5]
        if (kinds not in ((), (38,), AI_BUDGET)
                or any(row[2] != final[2] or row[20] != first[20] or not
                       parent_start[0] < row[0] < parent_end[0] for row in ai)):
            raise ValueError('Invalid optional AI stage partition')
        early = [first, *stages[:len(EARLY)]]
        sample = {phase: span(a, b) for (_, phase), a, b in zip(EARLY, early, early[1:])}
        sample['early_total'] = span(first, early[-1])
        sample['pre_pacer'] = span(first, stages[-2])
        counts = {}
        energy = None
        sample['update'] = span(first, final)
        if kinds == AI_BUDGET:
            a, b, c = ai
            modes[a[23]] = modes.get(a[23], 0) + 1
            allocations[b[23]] = allocations.get(b[23], 0) + 1
            sample.update(zip(AI_PHASES, (span(a, b), span(b, c), span(a, c))))
            inner = [row for row in window[lo + 1:hi] if row[1] in AI_INNER]
            if any(not a[0] < row[0] < c[0] or (row[2], row[20]) != (final[2], first[20])
                   for row in inner):
                raise ValueError('AI substage crossed a planner boundary')
            for begin, stop, prefix in ((a, b, 'primary'), (b, c, 'secondary')):
                local = [row for row in inner if begin[0] < row[0] < stop[0]]
                states = {row[1]: row for row in local}
                expected_inner = AI_INNER if 39 in states else (41, 42)
                if len(states) != len(local) or tuple(states) not in (expected_inner, expected_inner[:-1]):
                    raise ValueError('Incomplete or reordered AI substages')
                if 39 in states:
                    sample[prefix + '_regional_danger'] = span(states[39], states[40])
                    sample[prefix + '_regional_deduction'] = span(states[40], states[41])
                if 42 in states:
                    sample[prefix + '_planning'] = span(states[41], states[42])
                    sample[prefix + '_execution'] = span(states[42], stop)
                    if trace['version'] == 12 and prefix == 'primary':
                        eligible, applied, refused, disputed = states[42][15:19]
                        mode = states[42][23]
                        if (mode not in energy_arms or applied > eligible or
                                (mode != 3 and applied) or (mode in (0, 2) and (eligible or refused))):
                            raise ValueError('AI energy trial record is inconsistent')
                        energy = mode, eligible, applied, refused
                        max_disputed = max(max_disputed, disputed)
                    if timed_calls:
                        calls, grouped = planner_calls(
                            [row for row in window[lo + 1:hi] if begin[0] < row[0] < stop[0]],
                            states[41], states[42], span,
                            trace['version'] if prefix == 'primary' else 8)
                        remaining_wall, remaining_cpu = sample[prefix + '_planning']
                        for phase, (count, wall, engine_cpu) in calls.items():
                            name = prefix + '_' + phase
                            counts[name] = count
                            sample[name] = (wall, engine_cpu)
                            remaining_wall -= wall
                            remaining_cpu -= engine_cpu
                        sample[prefix + '_other_planning'] = (max(0., remaining_wall),
                                                               max(0., remaining_cpu))
                        for phase, (count, wall, engine_cpu) in grouped.items():
                            name = prefix + '_' + phase
                            counts[name] = count
                            sample[name] = (wall, engine_cpu)
        elif kinds:
            refreshed_ai += 1
        else:
            skipped_ai += 1
        key = 'over_51ms' if sample['update'][0] > 51 else 'on_time'
        cohorts[key].append((sample, counts))
        if energy is not None:
            mode, eligible, applied, refused = energy
            energy_arms[mode].append((sample, counts, eligible, applied, refused))

    all_updates = cohorts['on_time'] + cohorts['over_51ms']
    if len(all_updates) < 100:
        raise ValueError('Too few complete early update partitions')

    def means(group):
        if not group:
            return None
        result = {}
        for name in dict.fromkeys(name for row, _ in group for name in row):
            label, _, target = name.rpartition('_')
            if target and label in ('primary_prepare', 'primary_next'):
                values = [row.get(name, (0., 0.)) for row, _ in group if label in row]
            else:
                values = [row[name] for row, _ in group if name in row]
            result[name] = {'wall_ms': distribution([wall for wall, _ in values]),
                            'mean_engine_cpu_ms': fmean(cpu for _, cpu in values)}
            counts = [calls[name] for _, calls in group if name in calls]
            if counts:
                result[name]['calls'] = sum(counts)
                result[name]['updates_with_calls'] = sum(count > 0 for count in counts)
        return result

    result = dict(measurement=summary, updates=len(all_updates), over_51ms=len(cohorts['over_51ms']),
                ai_budget_modes=modes, ai_allocations=allocations, skipped_ai=skipped_ai,
                refreshed_ai=refreshed_ai, all=means(all_updates), cohorts={name: means(group) for name, group in cohorts.items()},
                scope='Disjoint instrumented No-CD early update intervals. Compare cohort averages '
                      'for quantized engine-thread CPU. Elapsed includes scheduling and any waits.')

    if trace['version'] == 12:
        arms = {}
        for mode, name in ((1,'shadow'),(2,'original'),(3,'sse2')):
            arm = energy_arms[mode]
            calls = sum(counts.get('primary_task_inference', 0) for _, counts, *_ in arm)
            wall = sum(sample['primary_task_inference'][0] for sample, *_ in arm)
            cpu_time = sum(sample['primary_task_inference'][1] for sample, *_ in arm)
            arms[name] = dict(
                updates=len(arm), inference_calls=calls,
                eligible_rows=sum(eligible for _, _, eligible, _, _ in arm),
                applied_rows=sum(applied for _, _, _, applied, _ in arm),
                refused_rows=sum(refused for *_, refused in arm),
                inference_wall_ms_per_call=wall/calls if calls else None,
                inference_cpu_ms_per_call=cpu_time/calls if calls else None,
                pre_pacer_wall_ms=distribution([sample['pre_pacer'][0] for sample, *_ in arm]),
                over_51ms=sum(sample['update'][0]>51 for sample, *_ in arm))
        result['energy_trial']=dict(
            arms=arms, mismatched_rows=max_disputed,
            parity_pass=not max_disputed and arms['shadow']['eligible_rows']>=1000,
            timing_qualified=not max_disputed and arms['shadow']['eligible_rows']>=1000
                and arms['sse2']['applied_rows']>=1000
                and all(arms[name]['inference_calls']>=30 for name in ('original','sse2')),
            scope='Same-process update assignment after a 96-update exact score shadow. '
                  'Conditional inference means include original callback work and probe costs.')
    return result
