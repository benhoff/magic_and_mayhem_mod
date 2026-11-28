#!/usr/bin/env python3
"""Exercise the two-actor combat channel and the single-slot compatibility path."""
import argparse
import hashlib
import importlib.util
import json
import mmap
from pathlib import Path
import struct
import time

from combat_approach_launch import (
    AUTO_ENV, CHANNEL_ENV, GROUP_ENV, GROUP_HEADER, HANDOFF_ENV, LARGE_GROUP_HEADER, MAX_GROUP,
    MAX_LARGE_GROUP, SLOT_ENV, authorize, selection, stage, supervise,
)
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'NP.combat-cohort-session'
SCENARIO = 'combat.cohort-session-channel'
SIDE, LAYERS = 12, 6
SLOTS = (10, 11)
START = ((2, 4, 1), (4, 2, 1))
TARGET = (6, 6, 1)
# Type, horizontal footprint, height, flying flag.
CROCODILE = (17, 2, 2, 0)
REDCAP = (10, 1, 3, 0)
ZOMBIE = (11, 1, 4, 0)
GROUND_NARROW = (1, 1, 3, 0)
GROUND_WIDE = (2, 2, 4, 0)


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def fixture(starts, slots, target, target_footprint, raised_target, attackers):
    """Authored map with whole occupied bodies and one target sample."""
    stride = SIDE * SIDE
    cells = bytearray(stride * LAYERS * 12)
    for i in range(stride):
        struct.pack_into('<H', cells, i*12, 1)
    target_width, target_height = target_footprint
    if raised_target:
        x, y, z = target
        for dy in range(target_width):
            for dx in range(target_width):
                at = ((z-1)*stride + (y+dy)*SIDE + x+dx)*12
                struct.pack_into('<H', cells, at, 1)
    actors = [(point, profile[1], profile[2], slot) for point, profile, slot in zip(starts, attackers, slots)]
    for (x, y, z), width, height, slot in [*actors, (target, target_width, target_height, 2)]:
        for dz in range(height):
            for dy in range(width):
                for dx in range(width):
                    at = ((z+dz)*stride + (y+dy)*SIDE + x+dx)*12
                    struct.pack_into('<H', cells, at+4, slot)
                    cells[at+10] = 3
    terrain = bytearray(2*0x164)
    struct.pack_into('<i', terrain, 0x164+0x94, 16)
    terrain[0x164+0xb0] = 8
    rows = struct.pack(f'<{SIDE}I', *(y*SIDE for y in range(SIDE)))
    layers = struct.pack(f'<{LAYERS}I', *(z*stride for z in range(LAYERS)))
    maps = (rows, layers, cells, terrain)
    profiles = []
    for slot, position, (creature, width, height, flying) in zip(slots, starts, attackers):
        obj = bytearray(0xd07)
        for off, word in {0:slot, 4:1, 8:position[0], 12:position[1], 16:position[2],
                          0x1c:position[2]*16, 0xa8:creature, 0xe4:100, 0x5ec:3}.items():
            struct.pack_into('<I', obj, off, word)
        profile = bytearray(0x198)
        struct.pack_into('<2I', profile, 8, width, height)
        struct.pack_into('<I', profile, 0x3c, flying)
        struct.pack_into('<I', profile, 0x44, 1)
        profiles.append((obj, profile, bytes(0x5c9)))
    return maps, profiles


def occupied(goal, width=2, height=2):
    x, y, z = goal
    return {((x+dx)%SIDE, (y+dy)%SIDE, z+dz)
            for dx in range(width) for dy in range(width) for dz in range(height)}


def channel_checks(out, automatic=False, large=False):
    for bad in ('10', '10,10', '11,256', '10,', '1,2,3,4,5,6'):
        try:
            selection({GROUP_ENV: bad})
        except ValueError:
            continue
        raise ValueError('Invalid roster accepted: ' + bad)
    try:
        selection({GROUP_ENV: '10,11', SLOT_ENV: '10'})
    except ValueError:
        pass
    else:
        raise ValueError('Simultaneous single and group options were accepted')
    automatic = automatic or large
    header = LARGE_GROUP_HEADER if large else GROUP_HEADER
    limit = MAX_LARGE_GROUP if large else MAX_GROUP
    environment = {AUTO_ENV: 'large' if large else '1'} if automatic else {GROUP_ENV: '11,10'}
    metadata = dict(origin='menu_action_bridge', resident_world=True, rts_controls=True)
    if automatic:
        metadata.update(crowd_navigation=True, crowd_yield=True)
    metadata.update(stage(out, metadata, selection(environment)))
    if automatic:
        require(metadata['combat_approach']['automatic'] and metadata['combat_approach']['version'] == (4 if large else 3),
                'Expected an automatic channel with an empty staged roster')
    else:
        require(metadata['combat_approach']['slots'] == list(SLOTS), 'Roster not canonical')
    with supervise(out, metadata, environment):
        authorize(out, metadata, environment)
        require(CHANNEL_ENV in environment, 'No authorized group channel')
        with (out/'combat-route.bin').open('r+b') as f, mmap.mmap(f.fileno(), 0) as channel:
            if automatic:
                require(environment[HANDOFF_ENV] == '2' and not any(header.unpack_from(channel)[32:33+limit]),
                        'Automatic sessions must start with no slots and share input ownership')

            def exchange(seq, caller, pins=(), malformed=False, starts=START, continuation=None,
                         roster=SLOTS, invalid_roster=False, target=TARGET, target_footprint=(1, 2),
                         raised_target=False, attackers=None, swimming=None, flight_mode=None,
                         repair=None, waiting=None, stage_pins=(), departed=False, omitted=(), resume_cursor=1):
                if attackers is None:
                    attackers = (CROCODILE,) * len(roster)
                require(len(attackers) == len(starts) == len(roster), 'Fixture roster and profile counts differ')
                maps, profiles = fixture(starts, roster, target, target_footprint, raised_target, attackers)
                if swimming is not None:
                    index, value = swimming
                    struct.pack_into('<I', profiles[index][1], 0x44, value)
                if flight_mode is not None:
                    struct.pack_into('<I', profiles[flight_mode][0], 0x104, 1)
                if departed:
                    require(continuation is not None, 'Departure needs an installed destination')
                    source = profiles[caller][0]
                    struct.pack_into('<3I', source, 0x96b, *continuation)
                    struct.pack_into('<2I', source, 0x977, resume_cursor, 3)
                    for at, value in ((0x5fc, 15), (0x688, 1), (0x694, 1)):
                        struct.pack_into('<I', source, at, value)
                slot = roster[caller]
                token = 0x1200000+slot*0xe4b
                caller_parts = (*maps, *profiles[caller])
                primary = b'MNMWLD01' + struct.pack('<12If8I', token, SIDE, SIDE, LAYERS,
                    SIDE*SIDE, 1, 2048, 1, *target, 720, .969, 0x1000000,
                    *(len(p) for p in caller_parts)) + b''.join(caller_parts)
                tail = bytearray()
                pins = dict(pins)
                stage_pins = dict(stage_pins)
                for i, peer in enumerate(roster):
                    body = b''.join(profiles[i])
                    _, width, height, _ = attackers[i]
                    if i in omitted:
                        row = (0,) * 10
                        body = bytes(len(body))
                    elif repair is not None and i == repair[0]:
                        row = (4, 1, 100+i, *repair[1], width, height, 0x1200000+peer*0xe4b, 0)
                    elif i == caller and continuation is not None:
                        row = (8 if departed else 3, 1, 100+i, *continuation, width, height, 0, 0)
                        body = bytes(len(body))
                    elif i in pins or i in stage_pins:
                        kind, goal = (2, pins[i]) if i in pins else (6, stage_pins[i])
                        row = (kind, 1, 100+i, *goal, width, height, 0, 0)
                        body = bytes(len(body))
                    else:
                        kind = 5 if i == waiting else 1
                        row = (kind, 1, 100+i, *starts[i], width, height, 0x1200000+peer*0xe4b, 0)
                    if malformed and i == caller:
                        row = (*row[:1], 17, *row[2:])
                    struct.pack_into('<10I', channel, (33+limit+10*i)*4, *row)
                    tail.extend(body)
                packet = primary+tail
                channel[header.size:header.size+len(packet)] = packet
                if automatic:
                    slots = tuple(reversed(roster)) if invalid_roster else roster
                    struct.pack_into(f'<{1+limit}I', channel, 32*4, len(slots), *slots, *([0] * (limit-len(slots))))
                struct.pack_into('<I', channel, 12, slot)
                struct.pack_into('<12I', channel, 28, len(packet), 1, 100+caller, 1, 2, 1,
                                 *target, *target_footprint, target[2]*16)
                struct.pack_into('<I', channel, 20, seq)
                deadline = time.monotonic()+3
                while struct.unpack_from('<I', channel, 24)[0] != seq:
                    require(time.monotonic() < deadline, 'Group planner failed to respond')
                    time.sleep(.001)
                result = struct.unpack_from('<6I', channel, 19*4)
                require(result[4] <= 2048, 'Group work budget exceeded')
                return result

            first = exchange(1, 0)
            second = exchange(2, 1)
            after_pin = exchange(3, 1, [(0, first[1:4])])
            conflict = ((second[1]-1)%SIDE, second[2], second[3])
            shifted = exchange(4, 1, [(0, conflict)])
            refused = exchange(5, 1, malformed=True)
            recovered = exchange(6, 1, [(0, first[1:4])])
            contact = (6, 7, 1)
            beside_contact = exchange(7, 1, starts=(contact, START[1]))
            holding, = struct.unpack_from('<I', channel, header.size-4)
            # Both actors can advance on the same enemy. Retain exact goals
            # on later calls from closer positions and exclude the other pin.
            resumed_first = exchange(8, 0, [(1, second[1:4])],
                                     starts=((3, 4, 1), START[1]), continuation=first[1:4])
            resumed_second = exchange(9, 1, [(0, first[1:4])],
                                      starts=(START[0], (4, 3, 1)), continuation=second[1:4])
            pinned_block = exchange(10, 1, [(0, conflict)], continuation=second[1:4])
            target_block = exchange(11, 1, continuation=TARGET)
            stale_continuation = exchange(12, 1, malformed=True, continuation=second[1:4])
            if automatic:
                next_roster = (6, 19)
                malformed_roster = exchange(13, 1, roster=next_roster, invalid_roster=True)
                replacement = exchange(14, 1, roster=next_roster)
                require(malformed_roster == (0, 0, 0, 0, 0, 0) and replacement == second,
                        'Replacement roster must be checked independently of the previous request')
                nearby = exchange(15, 0, continuation=first[1:4], target=(5, 6, 1))
                stale = exchange(16, 0, continuation=first[1:4], target=(8, 6, 1))
                follow = exchange(17, 0, target=(8, 6, 1))
                require(nearby[:4] == first[:4] and nearby[5] >= 2,
                        'A nearby target step lost the still-certified arrival cell')
                require(stale[0] == 0 and follow[0] == 1 and follow[1:4] != first[1:4] and follow[5] >= 2,
                        'A displaced target must reject the old cell and admit a fresh route')
            large_results = []
            if large:
                starts = (*START, (0, 0, 1), (8, 0, 1), (0, 8, 1), (8, 8, 1), (4, 9, 1), (9, 4, 1))
                sequence = 18
                for count in (6, 7, 8):
                    roster = tuple(range(10, 10+count))
                    samples = starts[:count]
                    base = exchange(sequence, 0, roster=roster, starts=samples)
                    require(base[0] == 1 and base[5] >= 2, 'Larger roster did not route the caller')
                    pinned = exchange(sequence+1, 0, [(count-1, base[1:4])], roster=roster, starts=samples)
                    require(pinned[0] == 1 and not occupied(base[1:4]) & occupied(pinned[1:4]),
                            'Caller overlapped the final member reservation')
                    last = exchange(sequence+2, count-1, [(0, base[1:4])], roster=roster, starts=samples)
                    require(last[0] == 1 and last[5] >= 2 and not occupied(base[1:4]) & occupied(last[1:4]),
                            'An attacker beyond the original roster limit could not route')
                    large_results.append(dict(count=count, goal=base[1:4],
                                              pinned_goal=pinned[1:4], last_goal=last[1:4]))
                    sequence += 3
                struct.pack_into('<I', channel, 32*4, limit+1)
                struct.pack_into('<I', channel, 20, sequence)
                deadline = time.monotonic()+3
                while struct.unpack_from('<I', channel, 24)[0] != sequence:
                    require(time.monotonic() < deadline, 'Oversized request was not acknowledged')
                    time.sleep(.001)
                require(not any(struct.unpack_from('<6I', channel, 19*4)),
                        'An oversized request published a route')
            wide_seq = sequence + 1 if large else 18 if automatic else 13
            shelf = dict(target=(6, 6, 2), target_footprint=(2, 4), raised_target=True)
            wide_first = exchange(wide_seq, 0, **shelf)
            wide_second = exchange(wide_seq+1, 1, [(0, wide_first[1:4])], **shelf) if large else None
            if large:
                require(all(result[0] == 1 and result[3] == 1 and result[5] >= 2
                            for result in (wide_first, wide_second)),
                        'A broad enemy on a shelf needs a complete adjacent-layer approach')
                require(not occupied(wide_first[1:4]) & occupied(wide_second[1:4]),
                        'The shelf approach overlaps a peer reservation')
            else:
                require(wide_first[0] == 0, 'Earlier group mode gained new adjacent-layer goals')
            flat_seq = wide_seq + (2 if large else 1)
            wide_flat = exchange(flat_seq, 0, target_footprint=(2, 4))
            require(wide_flat[0] == 1 and wide_flat[3] == 1 and wide_flat[5] >= 2,
                    'Each group mode still certifies an approach to a broad enemy on level ground')
            mixed_seq = flat_seq + 1
            mixed_profiles = (REDCAP, ZOMBIE)
            mixed_redcap = exchange(mixed_seq, 0, attackers=mixed_profiles, **shelf)
            ordinary_profiles = (GROUND_WIDE, GROUND_NARROW)
            if large:
                mixed_zombie = exchange(mixed_seq+1, 1, [(0, mixed_redcap[1:4])],
                                        attackers=mixed_profiles, **shelf)
                require(all(result[0] == 1 and result[3] == 1 and result[5] >= 2
                            for result in (mixed_redcap, mixed_zombie)),
                        'Both narrow ground profiles need an approach to the elevated enemy')
                require(not occupied(mixed_redcap[1:4], 1, 3) & occupied(mixed_zombie[1:4], 1, 4),
                        'Mixed profile approach overlaps another body')
                continued = exchange(mixed_seq+2, 0, [(1, mixed_zombie[1:4])],
                                     continuation=mixed_redcap[1:4], attackers=mixed_profiles, **shelf)
                require(continued[:4] == mixed_redcap[:4] and continued[5] >= 2,
                        'Redcap continuation did not recertify the reserved destination')
                ordinary_wide = exchange(mixed_seq+3, 0, attackers=ordinary_profiles, **shelf)
                ordinary_narrow = exchange(mixed_seq+4, 1, [(0, ordinary_wide[1:4])],
                                           attackers=ordinary_profiles, **shelf)
                require(all(result[0] == 1 and result[3] == 1 and result[5] >= 2
                            for result in (ordinary_wide, ordinary_narrow)),
                        'Ordinary ground profiles need a route to the elevated enemy')
                require(not occupied(ordinary_wide[1:4], 2, 4) & occupied(ordinary_narrow[1:4], 1, 3),
                        'The ordinary ground profiles reserved overlapping footprints')
                for seq, profile in enumerate(((4, 2, 4, 1), (0, 1, 4, 0), (22, 1, 2, 0),
                                               (24, 1, 4, 0), (25, 1, 4, 0), (26, 1, 4, 0),
                                               (27, 1, 1, 0), (28, 1, 3, 0)), mixed_seq+5):
                    require(exchange(seq, 0, attackers=(profile, ZOMBIE))[0] == 0,
                            f'Unsupported ground attacker profile admitted: {profile}')
                require(exchange(mixed_seq+13, 0, attackers=ordinary_profiles, swimming=(0, 2))[0] == 0,
                        'Water transition profile admitted')
                larger_profiles = (CROCODILE, ZOMBIE, CROCODILE, GROUND_NARROW, CROCODILE, GROUND_WIDE)
                larger_options = dict(roster=tuple(range(10, 16)), starts=starts[:6], attackers=larger_profiles)
                larger_mixed = exchange(mixed_seq+14, 5, **larger_options)
                require(larger_mixed[0] == 1 and larger_mixed[5] >= 2,
                        'The last member of a mixed six-creature roster could not route')
                require(exchange(mixed_seq+15, 5, flight_mode=3, **larger_options)[0] == 0,
                        'A peer omitted from route search bypassed the current ground-state check')
                repair = exchange(mixed_seq+16, 1, [(0, first[1:4])], repair=(1, after_pin[1:4]))
                require(repair[0] == 1 and repair[5] >= 2 and repair[1:4] != after_pin[1:4] and
                        not occupied(first[1:4]) & occupied(repair[1:4]),
                        'Repair must certify a different approach without displacing the peer pin')
                stale_repair = exchange(mixed_seq+17, 1, repair=(1, after_pin[1:4]), malformed=True)
                peer_repair = exchange(mixed_seq+18, 1, repair=(0, after_pin[1:4]))
                require(stale_repair[0] == peer_repair[0] == 0,
                        'A stale or noncalling repair must decline')
                contact_repair = exchange(mixed_seq+19, 0, starts=(contact, START[1]), repair=(0, contact))
                require(contact_repair[0] == 2, 'A repair must preserve existing melee contact')
            else:
                ordinary_wide = exchange(mixed_seq+1, 0, attackers=ordinary_profiles, **shelf)
                require(mixed_redcap[0] == ordinary_wide[0] == 0,
                        'Earlier wire mode admitted a new attacker type')
                require(exchange(mixed_seq+2, 1, repair=(1, after_pin[1:4]))[0] == 0,
                        'Earlier wire mode admitted a V4 repair')
            if automatic:
                wait_seq = mixed_seq + (20 if large else 3)
                capacity_fixture = dict(roster=(10, 11, 12, 13, 14),
                                        starts=(START[0], (0, 0, 1), (3, 0, 1), (6, 0, 1), (9, 0, 1)))
                occupied_ring = [(1, (4, 4, 1)), (2, (7, 4, 1)), (3, (4, 7, 1)), (4, (7, 7, 1))]
                full = exchange(wait_seq, 0, occupied_ring, **capacity_fixture)
                require(full[0] == (3 if large else 0) and full[1:4] == (0, 0, 0) and not full[5],
                        'Only V4 can publish a capacity wait, with no movement destination')
                freed = exchange(wait_seq+1, 0, occupied_ring[1:], **capacity_fixture)
                require(freed[0] == 1 and freed[5] >= 2 and
                        all(not occupied(goal) & occupied(freed[1:4]) for _, goal in occupied_ring[1:]),
                        'A released reservation must let the caller find a complete route')
                stage_fixture = dict(capacity_fixture, starts=((1, 4, 1), *capacity_fixture['starts'][1:]))
                stage_result = exchange(wait_seq+2, 0, occupied_ring, waiting=0, **stage_fixture)
                waiting_only = exchange(wait_seq+3, 0, occupied_ring, **stage_fixture)
                bad_waiting = exchange(wait_seq+4, 0, occupied_ring[:3], waiting=4, **stage_fixture)
                if large:
                    require(stage_result[0] == 4 and stage_result[1:4] == (2, 4, 1) and stage_result[5] == 2,
                            f'Waiter must get one certified off-ring step: {stage_result}')
                    require(waiting_only[0] == 3 and bad_waiting[0] == 0,
                            'Only the admitted calling waiter can get an off-ring step')
                    phase_held = exchange(wait_seq+5, 0, occupied_ring, waiting=0, **capacity_fixture)
                    approach_first = exchange(wait_seq+6, 0, occupied_ring[1:], waiting=0, **stage_fixture)
                    stage_as_pin = exchange(wait_seq+7, 0, waiting=0, stage_pins=occupied_ring, **stage_fixture)
                    reserve_fixture = dict(roster=(*stage_fixture['roster'], 15),
                                           starts=(*stage_fixture['starts'], (9, 4, 1)))
                    blocked_stage = exchange(wait_seq+8, 0, occupied_ring, waiting=0,
                                             stage_pins=[(5, stage_result[1:4])], **reserve_fixture)
                    require(phase_held[0] == blocked_stage[0] == 3, 'A safe stand-off or reserved step must retain the wait')
                    require(approach_first[0] == 1, 'A free fighting position must win over staging')
                    require(stage_as_pin[0] == 0, 'Waiting positions cannot prove fighting capacity')
                else:
                    require(stage_result[0] == waiting_only[0] == bad_waiting[0] == 0, 'Earlier modes admitted a staging row')
            departure_seq = wait_seq+9 if large else wait_seq+5 if automatic else mixed_seq+3
            departure = exchange(departure_seq, 0, continuation=first[1:4], departed=True, omitted=(1,))
            if large:
                require(departure[0] == 1 and departure[1:4] == first[1:4] and departure[5] >= 2,
                        'The V4 caller lost a certified destination after the last peer left')
                stale = exchange(departure_seq+1, 0, continuation=first[1:4], departed=True, omitted=(1,),
                                 resume_cursor=3)
                blocked = exchange(departure_seq+2, 0, continuation=first[1:4], departed=True, omitted=(1,),
                                   starts=(START[0], first[1:4]))
                require(stale[0] == blocked[0] == 0, 'A consumed route or physically occupied cell must decline')
            else:
                require(departure[0] == 0, 'Earlier group mode admitted the departure continuation')
    for result in (first, second, after_pin, shifted, beside_contact):
        require(result[0] == 1 and result[5] >= 2, f'Expected complete approach: {result}')
    require(not occupied(first[1:4]) & occupied(second[1:4]), 'Joint plan overlaps')
    require(not occupied(first[1:4]) & occupied(after_pin[1:4]), 'Later call overlaps prior reservation')
    require(not occupied(conflict) & occupied(shifted[1:4]), 'Check must compare footprints, not anchor cells')
    require(holding == 1 and not occupied(contact) & occupied(beside_contact[1:4]),
            'Protect the peer already at contact')
    require(refused == (0, 0, 0, 0, 0, 0) and recovered == after_pin, 'Bad binding leaked an old reply')
    require(resumed_first[:4] == first[:4] and resumed_second[:4] == second[:4] and
            min(resumed_first[5], resumed_second[5]) >= 2,
            'A continuation must certify the same goal from the updated position')
    require(pinned_block[0] == target_block[0] == stale_continuation[0] == 0,
            'A blocked or stale continuation must decline')
    return dict(first=list(first), second=list(second), pinned=list(after_pin), shifted=list(shifted),
                nonoverlapping=True, holding_peer_kept=True, invalid_binding_declined=True,
                continuations=[list(resumed_first), list(resumed_second)], unsafe_continuations_declined=True,
                departure_reply=list(departure),
                worker_sha256=metadata['combat_approach']['worker_sha256'],
                wide_shelf_approaches=[list(wide_first), list(wide_second)] if large else [],
                earlier_shelf_declined=not large and wide_first[0] == 0,
                wide_flat_approach=list(wide_flat),
                mixed_ground_approaches=[list(mixed_redcap), list(mixed_zombie)] if large else [],
                ordinary_ground_approaches=[list(ordinary_wide), list(ordinary_narrow)] if large else [],
                expanded_type_fences_verified=True,
                **(dict(capacity_wait=list(full), capacity_released=list(freed), waiting_step=list(stage_result)) if automatic else {}),
                **(dict(waiting_step_checks=dict(held=list(phase_held), approach=list(approach_first),
                                                blocked=list(blocked_stage), stage_pins_only=list(stage_as_pin))) if large else {}),
                **(dict(repair=dict(failed=after_pin[1:4], peer_pin=first[1:4], alternate=repair[1:4],
                                    path_nodes=repair[5], valid_contact_held=True,
                                    stale_and_noncalling_declined=True)) if large else {}),
                **(dict(larger_groups=large_results, oversized_request_declined=True) if large else {}),
                **(dict(target_step_recertified=True, displaced_target_replanned=True) if automatic else {}))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('output', 'report', 'parent-root'):
        parser.add_argument('--'+name, required=True, type=Path)
    args = parser.parse_args()
    out, report = args.output.resolve(), (ROOT/args.report).resolve()
    if (out.exists() or report.exists() or not out.is_relative_to(ROOT/'working')
            or not report.is_relative_to(ROOT/'research/runtime')):
        parser.error('Require fresh owned output and report paths')
    out.mkdir(parents=True)
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior, = [b for b in register['behaviors'] if b['id'] == BEHAVIOR]
    scenario, = [s for s in register['scenarios'] if s['id'] == SCENARIO]
    builds = {b['id']: b for b in register['builds']}
    sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
    sources = {p: sha(ROOT/p) for p in sorted(required_sources(behavior))}
    result = dict(schema=1, success=False, sources=sources, original_game_executed=False,
                  simulation_writes=False, claims=[dict(behavior=BEHAVIOR,
                  contract_sha256=behavior_contract(behavior, builds),
                  scenarios={SCENARIO: scenario_contract(scenario)})])
    try:
        result['group'] = channel_checks(out)
        spec = importlib.util.spec_from_file_location('single_controls', ROOT/'tools/test-combat-route-session.py')
        single = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(single)
        packet, record = single.retained_snapshot(args.parent_root.resolve())
        solo = out/'single-slot'
        solo.mkdir()
        result['single'] = single.check_launch(solo, packet)
        result['retained_single_input'] = record
        result['sources_stable'] = all(sha(ROOT/p) == h for p, h in sources.items())
        require(result['sources_stable'], 'Source changed during execution')
        result['success'] = True
    except (ValueError, OSError, RuntimeError) as error:
        result['error'] = str(error)
    write_report(ROOT, report, (json.dumps(result, indent=2)+'\n').encode())
    print(json.dumps({k: result[k] for k in ('success', 'group', 'single', 'error') if k in result}))
    return 0 if result['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
