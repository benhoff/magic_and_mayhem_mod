#!/usr/bin/env python3
"""Compare bounded ordinary attacks from paired native campaign captures."""
import argparse
import hashlib
import json
from pathlib import Path
from tempfile import TemporaryDirectory

from campaign_gameplay import read_rows
from combat_approach_launch import GROUP_HEADER, GROUP_SIZE
from combat_capture_driver import discovery
from combat_decisions import decode_decisions
from combat_live import decode_live
from combat_trace import decode, observed_identity, overlap, point
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import Reader, write_report

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'NP.combat-cohort-play-comparison'
SCENARIO = 'combat.cohort-play-comparison'
WINDOWS = (32, 360)
START_FIELDS = ('slot', 'type', 'owner', 'width', 'height', 'form', 'health',
                'x', 'y', 'z', 'fine_x', 'fine_y', 'fine_z', 'behavior', 'action',
                'route_count', 'route_cursor', 'destination_x', 'destination_y', 'destination_z')


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def attack_window(trace, records, slots, target, ticks):
    """Align to the first accepted Attack for every selected creature."""
    accepted = {}
    for event in records:
        slot = event['slot']
        if event['kind'] == 4 and slot in slots and slot not in accepted:
            require(event['target'] == target and event['pending'] == 0,
                    'First accepted order differs from the selected target')
            accepted[slot] = event
    marks = {(event['epoch'], event['tick']) for event in accepted.values()}
    require(set(accepted) == set(slots) and len(marks) == 1, 'Expected one accepted attack batch')
    tick = next(iter(marks))[1]
    window = [frame for frame in trace['frames'] if tick < frame['tick'] <= tick+ticks]
    require(len(window) == ticks and len({f['epoch'] for f in window}) == 1 and
            all(f['tick'] == tick+i for i, f in enumerate(window, 1)),
            'Missing contiguous post-order World frames')
    return accepted, tick, window


def shares_attack(actor, reference, target):
    return (actor and observed_identity(actor) == observed_identity(reference) and actor['health'] > 0
            and actor['behavior'] == 3 and actor['target'] == target and actor['target_relation'] == 0)


def measure(window, slots, target):
    """Count route churn only across adjacent stationary-target attack samples."""
    zero = dict(active_samples=0, stationary_transitions=0, chosen_changes=0,
                destination_changes=0, route_cursor_resets=0, nearby_cohort_contacts=0)
    counts = {slot: dict(zero) for slot in slots}
    start = window[0]['actors']
    for previous, current in zip(window, window[1:]):
        before, after = previous['actors'], current['actors']
        old_enemy, enemy = before.get(target), after.get(target)
        if (not old_enemy or not enemy or observed_identity(enemy) != observed_identity(start[target])
                or observed_identity(old_enemy) != observed_identity(enemy) or enemy['health'] <= 0):
            continue
        stationary = (not enemy['motion'] and not old_enemy['motion'] and
                      point(enemy) == point(old_enemy) and point(enemy, 'fine_') == point(old_enemy, 'fine_'))
        for slot in slots:
            old, actor = before.get(slot), after.get(slot)
            if not shares_attack(actor, start[slot], target):
                continue
            result = counts[slot]
            result['active_samples'] += 1
            if actor['next_valid']:
                result['nearby_cohort_contacts'] += any(
                    peer != slot and (other := after.get(peer)) and other['health'] > 0
                    and observed_identity(other) == observed_identity(start[peer])
                    and overlap(actor, point(actor, 'next_'), other, current['dimensions'])
                    for peer in slots)
            if stationary and shares_attack(old, start[slot], target):
                result['stationary_transitions'] += 1
                result['chosen_changes'] += point(old, 'chosen_') != point(actor, 'chosen_')
                result['destination_changes'] += point(old, 'destination_') != point(actor, 'destination_')
                result['route_cursor_resets'] += bool(old['route_count'] and actor['route_count']
                                                     and actor['route_cursor'] < old['route_cursor'])
    return dict(per_actor=counts, totals={name: sum(row[name] for row in counts.values()) for name in zero})


def inspect_arm(reader, capture_path, input_path, scratch, enabled):
    capture, exercise = reader.json(capture_path), reader.json(input_path)
    require(all(capture.get(k) for k in ('success', 'sources_stable', 'original_game_executed',
                                        'original_unchanged', 'staged_rts_sources_bound'))
            and exercise.get('success') and exercise.get('producer_record') == capture_path
            and capture['simulation_writes'] == enabled,
            'Incomplete or unbound original-game acquisition')
    refs = {Path(name).name: ref for name, ref in capture['artifacts'].items()}

    def read(name):
        ref = refs[name]
        data = reader.read_bytes(ref['record'])
        require(len(data) == ref['bytes'] and digest(data) == ref['sha256'], f'Changed capture artifact {name}')
        return data

    manifest = json.loads(read('manifest.json'))
    settings = ('crowd_navigation', 'crowd_yield', 'crowd_hold_move', 'navigation_performance')
    require(not any(manifest.get(k) for k in settings), 'Compare with the same isolated Attack profile')
    roster = exercise['scenario']['slots']
    target = exercise['scenario']['target']
    owner = exercise['scenario']['owner']
    actor_type = exercise['scenario']['type']
    right_clicks = [a for a in exercise['actions'] if a['kind'] == 'click' and a['value'].get('button') == 3]
    require(len(right_clicks) == 1 and exercise['hover_witness']['slot'] == target
            and bool(manifest.get('combat_approach')) == enabled
            and ('combat-route.bin' in refs) == enabled, 'Attack target, input count or planner mode mismatch')
    bridge = json.loads(read('bridge-build.json'))
    require(bridge['sha256'] == manifest['dll_sha256'] == digest(read('MnmMenu.dll'))
            and manifest['rts_controls_dll_sha256'] == digest(read('MnmRtsControls.dll'))
            and all(digest((ROOT/n).read_bytes()) == value for n, value in bridge['compiled_sources'].items()),
            'Staged native adapter bytes or dependencies differ')
    trace_bytes = read('combat-trace.bin')
    trace = decode(trace_bytes)
    live = decode_live(read('combat-live.bin'), read('combat-live-world.bin'))
    accepted, tick, window = attack_window(trace, live['records'], roster, target, max(WINDOWS))
    snapshots = discovery(read('combat-discovery.bin'), read('combat-context.bin'))['snapshots']
    initial = next((f for f in reversed(snapshots) if f['tick'] < tick), None)
    require(initial and tick - initial['tick'] <= 10 and initial['context']['selected'] == roster
            and initial['context']['owner'] == owner and initial['dimensions'] == window[0]['dimensions']
            and set((*roster, target)) <= set(initial['actors']) and
            set((*roster, target)) <= set(window[0]['actors'])
            and observed_identity(initial['actors'][target]) == tuple(exercise['scenario']['target_identity']),
            'Missing matching nearby pre-attack observation')
    applied = {}
    if enabled:
        raw = read('combat-route.bin')
        require(len(raw) == GROUP_SIZE and manifest['combat_approach']['slots'] == roster,
                'Expected the complete V2 channel for the whole selected group')
        h = GROUP_HEADER.unpack_from(raw)
        require(h[:2] == (0x3152434d, 2) and h[32] == len(roster) and list(h[33:33+len(roster)]) == roster,
                'Planner channel identity mismatch')
        decisions = decode_decisions(read('combat-decisions.bin'), trace_bytes)['events']
        returns = {e['pair']: e for e in decisions if e['kind'] == 2}
        for index, slot in enumerate(roster):
            order, x, y, z, applied_tick, holding = h[88+6*index:94+6*index]
            if not order:
                continue
            require(order == accepted[slot]['order'] and tick <= applied_tick <= window[-1]['tick'],
                    'Planner receipt lacks the accepted Attack or falls outside the window')
            events = [e for e in decisions if e['kind'] == 1 and e['slot'] == slot and e['tick'] == applied_tick
                      and e['target'] == target and e['arguments'][:3] == [x, y, z]]
            require(len(events) == 1, 'Planner receipt lacks an exact original request')
            returned = returns[events[0]['pair']]
            applied[slot] = dict(order=order, relative_tick=applied_tick-tick, goal=[x, y, z],
                                 holding_slots=[peer for i, peer in enumerate(roster) if holding & (1 << i)],
                                 original_result=returned['result'],
                                 waypoints=returned['actor']['route_count'])
        require(applied and any(slot not in a['holding_slots'] and a['original_result'] == 1
                                and a['waypoints'] > 0 for slot, a in applied.items()),
                'Planner arm lacks a witnessed ready approach')

    gameplay = scratch / 'gameplay-events.bin'
    gameplay.write_bytes(read(gameplay.name))
    hits = [row for row in read_rows(gameplay, complete=True)
            if row[1] == 2 and row[2] == window[0]['thread'] and row[4] in roster and row[5] == actor_type
            and row[6] == owner and row[8] == target and row[13] and 0 < row[11] < 0x80000000
            and (row[12] > 0x7fffffff or row[12] < row[11])]
    metrics = {}
    for ticks in WINDOWS:
        ends = window[ticks-1]['milliseconds']
        landed = [r for r in hits if window[0]['milliseconds'] < r[3] <= ends]
        metrics[ticks] = measure(window[:ticks], roster, target)
        metrics[ticks]['attributed_melee_hits'] = len(landed)
        metrics[ticks]['attacking_slots_with_hits'] = sorted({r[4] for r in landed})
    start = {s: {k: initial['actors'][s][k] for k in START_FIELDS} for s in (*roster, target)}
    configuration = dict(build=capture['original_sha256'], seed=capture['seed'], host=capture['host_binary']['sha256'],
                         menu=manifest['dll_sha256'], rts=manifest['rts_controls_dll_sha256'],
                         dimensions=window[0]['dimensions'], owner=owner, roster=roster, target=target)
    return configuration, dict(capture=capture_path, input=input_path, start=start, metrics=metrics,
                               attack_tick=tick, pre_attack_sample_age=tick-initial['tick'],
                               applied=applied, trace_sha256=trace['sha256'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('baseline-capture', 'baseline-input', 'planner-capture', 'planner-input', 'report'):
        parser.add_argument('--'+name, required=True)
    args = parser.parse_args()
    target = Path(args.report)
    require(not target.is_absolute() and target.is_relative_to('research/runtime') and
            not target.exists() and target.resolve().is_relative_to(ROOT/'research/runtime'),
            'Require a fresh owned research report path')
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior, = (b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    scenario, = (s for s in register['scenarios'] if s['id'] == SCENARIO)
    builds = {b['id']: b for b in register['builds']}
    sources = {n: digest((ROOT/n).read_bytes()) for n in sorted(required_sources(behavior))}
    with Reader(ROOT) as reader, TemporaryDirectory(dir=ROOT/'working') as scratch:
        config, baseline = inspect_arm(reader, args.baseline_capture, args.baseline_input, Path(scratch), False)
        other, planner = inspect_arm(reader, args.planner_capture, args.planner_input, Path(scratch), True)
    require(config == other, 'Arms differ in inputs, native/PE runtime, map or selected actors')
    start_differences = {slot: {k: [value, planner['start'][slot][k]] for k, value in actor.items()
                               if value != planner['start'][slot][k]}
                         for slot, actor in baseline['start'].items() if actor != planner['start'][slot]}
    scope = 'Paired descriptive sample. Route counters use adjacent stationary-target snapshots. No elapsed-time or generalized causal result.'
    stable = all(digest((ROOT/n).read_bytes()) == value for n, value in sources.items())
    require(stable, 'Comparison source changed during measurement')
    result = dict(success=True, sources_stable=stable, original_game_executed=True, original_unchanged=True,
                  sources=sources, scope=scope, config=config, start_differences=start_differences,
                  claims=[dict(behavior=BEHAVIOR, contract_sha256=behavior_contract(behavior, builds),
                               scenarios={SCENARIO: scenario_contract(scenario)})],
                  baseline=baseline, planner=planner)
    write_report(ROOT, target, (json.dumps(result, indent=2)+'\n').encode())
    print(json.dumps(dict(start_differences=start_differences, applied=planner['applied'],
                          baseline=baseline['metrics'], planner=planner['metrics'])))


if __name__ == '__main__':
    main()
