"""Attribute the original advancing update between the first ANI and World queue."""

from statistics import fmean

from navigation_baseline import clock, cpu
from navigation_performance import distribution, markers


# Each name ends at the specified marker and starts at the preceding marker.
PARTS = (
    (59, 'global_animation'),
    (60, 'creature_scheduler_52a780'),
    (61, 'creature_pass_52a9f0'),
    (62, 'subsystem_and_world_service'),
    (63, 'secondary_object_loop'),
    (64, 'map_entry_and_update_4f2e20'),
    (65, 'map_followup_4f3900'),
    (66, 'remaining_map_setup'),
    (67, 'map_cell_work_46f5d0'),
    (68, 'audio_gate_and_conditional_light'),
    (69, 'effect_services'),
    (70, 'cursor_and_screen_copy'),
    (71, 'interface_before_draw'),
    (72, 'creatures_and_draw_dispatch'),
    (73, 'scene_actor_pass'),
    (74, 'scene_view_arguments'),
    (75, 'scene_view_build_4fcf50'),
    (76, 'scene_view_surfaces'),
    (77, 'scene_deferred_copy_drain'),
    (7, 'scene_viewport_and_queue_arguments'),
)
TOTALS = {
    'animation_to_queue': (6, 7),
    'animation_to_scene': (6, 72),
    'scene_method_before_queue': (72, 7),
    'accepted_to_pacer': (3, 8),
}


def analyze_animation_setup(trace, population):
    if trace['version'] != 13:
        raise ValueError('Require version 13 animation and setup trace')
    measurement = markers(trace)
    rows = trace['rows']
    opening, closing = [i for i, row in enumerate(rows) if row[1] == 5]
    window = rows[opening:closing + 1]
    if any(row[19] != population or row[21] & 48 != 48 for row in window):
        raise ValueError('Require a settled fixed-population setup window')
    points = [i for i, row in enumerate(window) if row[1] == 3]
    kinds = (6, *(kind for kind, _ in PARTS), 10, 8, 11)
    samples = {name: [] for _, name in PARTS}
    samples.update({name: [] for name in TOTALS})
    update_wall = []
    scale = 1000 / trace['frequency']

    def add(name, begin, end):
        samples[name].append(((clock(end) - clock(begin)) * scale,
                              (cpu(end) - cpu(begin)) / 10000))

    for i, j in zip(points, points[1:]):
        first, final = window[i], window[j]
        if (final[2] - first[2]) % 2**32 != 1 or (final[20] - first[20]) % 2**32 != 1:
            raise ValueError('Require adjacent advancing updates')
        chain = [row for row in window[i + 1:j] if row[1] in kinds]
        if tuple(row[1] for row in chain) != kinds:
            raise ValueError('Incomplete or reordered animation and setup stages')
        if any((row[2], row[20]) != (final[2], first[20]) for row in chain):
            raise ValueError('Animation or setup stage crossed a counter boundary')
        for (_, name), begin, end in zip(PARTS, chain, chain[1:]):
            add(name, begin, end)
        by_kind = {row[1]: row for row in (first, *chain)}
        for name, (begin, end) in TOTALS.items():
            add(name, by_kind[begin], by_kind[end])
        update_wall.append((clock(final) - clock(first)) * scale)

    if len(update_wall) < 100:
        raise ValueError('Too few complete animation and setup partitions')
    return dict(
        measurement=measurement,
        complete_updates=len(update_wall),
        updates_over_51ms=sum(elapsed > 51 for elapsed in update_wall),
        update_wall_ms=distribution(update_wall),
        parts={name: dict(wall_ms=distribution([wall for wall, _ in values]),
                          mean_cpu_ms=fmean(cpu_ms for _, cpu_ms in values))
               for name, values in samples.items()},
        scope='Disjoint intervals in one advancing saved battle and aggregate prefix spans. '
              'Elapsed times include scheduling and nested calls. Engine-thread CPU is '
              'quantized and is reported as a cohort mean. Timing includes observer overhead.')
