"""Verify the saved route using gameplay timing and ordinary input witnesses."""
from collections import defaultdict
import struct
import time

from campaign_gameplay import creatures, read_rows, signed
from campaign_input_admission import fresh_hover
from campaign_input_observation import decode


def picker_prefix(path):
    try:
        raw = path.read_bytes()
    except FileNotFoundError:
        return []
    if len(raw) < 16:
        return []
    if raw[:16] != b'MNMCAI01' + struct.pack('<II', 3, 144):
        raise ValueError('Ground Move requires World-return picker observations')
    # The writer can be appending a row while the private driver reads.
    return decode(raw[:16 + (len(raw) - 16) // 144 * 144])['rows']


def matches_ground(sample, target):
    return (sample is not None and sample['flags'] & 4 and sample['mode'] == 1
            and sample['hit_class'] == 1 and sample['ground'] == target
            and all(0 <= value < bound for value, bound in zip(target, sample['ground_bounds'])))


def ground_hover(rows, after, target, *, settled=False):
    # The private input queue serializes one physical motion before this wait.
    callbacks = [row for row in rows if row['sequence'] > after and row['kind'] == 3]
    if not callbacks:
        return None
    sample = fresh_hover(rows, callbacks[-1]['mouse'], after)
    if not matches_ground(sample, target):
        return None
    if settled:
        previous = fresh_hover(rows[:rows.index(sample)], callbacks[-1]['mouse'], after)
        if (not matches_ground(previous, target)
                or previous['world_return_ordinal'] == sample['world_return_ordinal']):
            return None
    return sample


def await_ground(path, after, target, *, settled=False):
    deadline = time.monotonic() + 2
    while time.monotonic() < deadline:
        sample = ground_hover(picker_prefix(path), after, target, settled=settled)
        if sample is not None:
            return sample
        time.sleep(.025)
    raise ValueError('Original picker did not confirm calibrated ground before the Move')



def goal_observed(actors, goals, after):
    for slot, goal in goals.items():
        actor = actors.get(int(slot))
        if (actor is None or not actor['active'] or actor['health'] <= 0
                or actor['sequence'] <= after
                or [actor['x'], actor['y'], actor['z']] != goal):
            return False
    return True


def goals_sampled(rows, goals, after):
    expected = {int(slot): tuple(goal) for slot, goal in goals.items()}
    reached = {row[4] for row in rows[after:] if row[1] == 1 and row[7] and signed(row[8]) > 0
               and row[9:12] == expected.get(row[4])}
    return reached == expected.keys()


def await_arrivals(path, goals, after, *, during_leg=False):
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        rows = read_rows(path)
        if (goals_sampled(rows, goals, after) if during_leg
                else goal_observed(creatures(rows), goals, after)):
            return
        time.sleep(.1)
    raise ValueError('The group did not reach the calibrated standing goals')


def population_window(path, start, end):
    """Check living actors from complete 250 ms gameplay observation batches."""
    rows = read_rows(path, complete=True)
    if not 0 < start < end <= len(rows):
        raise ValueError('Missing gameplay observations across the timed window')
    prefix = rows[:start]
    # Boundary reads may overlap a batch. Include its remaining retained rows.
    first_clock, last_clock = rows[start - 1][3], rows[end - 1][3]
    initial = creatures(prefix)
    batches = defaultdict(list)
    for row in rows[start:]:
        if (row[3] - first_clock) % 2**32 > (last_clock - first_clock) % 2**32:
            break
        if row[1] == 1:
            batches[row[3]].append(row)
    population = []
    for batch in batches.values():
        initial.update(creatures(batch))
        population.append(sum(actor['active'] != 0 and actor['health'] > 0 for actor in initial.values()))
    if len(population) < 2:
        raise ValueError('Insufficient timed population observations')
    return dict(samples=len(population), minimum=min(population), maximum=max(population))


def assess(fixture, measurement, movement, population, points, policy, move_ticks, last_world):
    """Use the full gameplay-counter window and ordered original group plans."""
    start, end = measurement['initial'], measurement['final']
    ns = measurement['end_ns'] - measurement['start_ns']
    updates = end[1] - start[1]
    if start[0] != end[0] or not 0 < updates < 2**31 or ns <= 0:
        raise ValueError('Gameplay clock or World epoch changed')
    hz = updates * 1e9 / ns
    if len(move_ticks) != len(points) or not move_ticks or sorted(set(move_ticks)) != move_ticks or last_world <= move_ticks[-1]:
        raise ValueError('Missing or unordered original World picks in the timed window')
    # Input observations carry absolute original ticks. The advancing gameplay
    # telemetry count is session-relative and serves only the wall-clock rate.
    in_window = [row for row in movement['rows'] if move_ticks[0] <= row['tick'] <= last_world]
    orders = defaultdict(list)
    for row in in_window:
        if row['kind'] == 'plan':
            orders[row['session'], row['order']].append(row)
    expected = {tuple(point['pixel']): point['goals'] for point in fixture['points']}
    arrivals = defaultdict(list)
    for row in in_window:
        if row['kind'] == 'sample' and row['outcome'] == 'arrived':
            arrivals[row['session'], row['order']].append(row)
    accepted = []
    arrived = 0
    for (order_key, order), pixel, begin, finish in zip(
            orders.items(), points, move_ticks, move_ticks[1:] + [last_world + 1]):
        goals = {str(row['slot']): row['original_goal'] for row in order}
        valid = len(goals) == len(order) and goals == expected[tuple(pixel)]
        accepted.append(valid and all(begin <= row['tick'] < finish and row['outcome'] in ('unchanged', 'spread')
                                      for row in order))
        slots = {row['slot'] for row in arrivals[order_key] if begin <= row['tick'] < finish}
        arrived += slots == set(fixture['actors'])
    identities = defaultdict(set)
    for row in in_window:
        identities[row['slot']].add((row['session'], row['generation'], row['owner']))
    stable = set(identities) == set(fixture['actors']) and all(len(group) == 1 for group in identities.values())
    route_pass = (movement['completed'] and not movement['capped'] and stable
                  and len(orders) == len(points) and all(accepted) and arrived == len(points)
                  and population['minimum'] == population['maximum'] == fixture['population'])
    minimum = policy['minimum_advancing_hz']
    cadence_pass = hz >= minimum and updates >= policy['minimum_updates']
    return dict(advancing_hz=hz, minimum_advancing_hz=minimum, advancing_updates=updates,
                elapsed_seconds=ns / 1e9, population=population, expected_moves=len(points),
                recorded_moves=len(orders), exact_moves=sum(accepted), arrived_moves=arrived,
                route_pass=route_pass, cadence_pass=cadence_pass, passed=route_pass and cadence_pass)
