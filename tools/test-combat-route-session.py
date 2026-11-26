#!/usr/bin/env python3
"""Check the normal combat planner channel against a retained battle snapshot."""
import argparse
import hashlib
import json
import mmap
from pathlib import Path
import struct
import time
from unittest.mock import patch

from combat_approach_launch import CHANNEL_ENV, SLOT_ENV, authorize, selection, stage, supervise
from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import Reader, write_report

ROOT = Path(__file__).resolve().parents[1]
BEHAVIOR = 'NP.combat-route-session'
SCENARIO = 'combat.route-session-channel'
PILOT = 'research/runtime/combat-route-application-pilot-result-20261126.json'
PILOT_SNAPSHOT = '15d20751ccfa4c6002481e281e342aa4a3ee94daf68ad233b5462c75d5dbf929'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def retained_snapshot(parent):
    with Reader(parent) as reader:
        pilot = reader.json(PILOT)
        require(pilot['success'] and pilot['native_certificate']['world_sha256'] == PILOT_SNAPSHOT,
                'Retained pilot identity')
        report = reader.json(pilot['input_capture'])
        entry, = [v for k, v in report['artifacts'].items() if Path(k).name == 'combat-search-world.bin']
        data = reader.read_bytes(entry['record'])
        require(len(data) == entry['bytes'] and sha(data) == entry['sha256'], 'Retained parent hash')
    offset = 64
    while offset + 64 <= len(data):
        kind, length = struct.unpack_from('<II', data, offset)
        if kind != 1:
            break
        require(64 < length <= len(data) - offset, 'Retained packet bounds')
        packet = data[offset + 64:offset + length]
        if sha(packet) == PILOT_SNAPSHOT:
            return packet, entry['record']
        offset += length
    raise ValueError('Exact pilot snapshot absent')


def check_launch(out, packet):
    metadata = dict(origin='menu_action_bridge', resident_world=True, rts_controls=True)
    environment = {CHANNEL_ENV: 'inherited'}
    require(selection(environment) is None and not stage(out, metadata, None), 'Default staging')
    with supervise(out, metadata, environment):
        authorize(out, metadata, environment)
        require(CHANNEL_ENV not in environment and not (out/'combat-route.bin').exists(), 'Default launch')
    for bad in ('', '-1', '256', '+1', '１２'):
        try:
            selection({SLOT_ENV: bad})
        except ValueError:
            continue
        raise ValueError('Invalid slot accepted: ' + bad)
    for feature in ('crowd_navigation', 'crowd_yield', 'navigation_performance'):
        try:
            stage(out, dict(metadata, **{feature: True}), 11)
        except ValueError:
            continue
        raise ValueError('Incompatible navigation policy accepted: ' + feature)

    environment[SLOT_ENV] = '11'
    metadata.update(stage(out, metadata, selection(environment)))
    import subprocess
    start = subprocess.Popen
    children = []
    def spawn(*args, **kwargs):
        child = start(*args, **kwargs)
        children.append(child)
        return child

    with patch('combat_approach_launch.subprocess.Popen', side_effect=spawn):
        with supervise(out, metadata, environment):
            authorize(out, metadata, environment)
            require(environment[CHANNEL_ENV] == 'Z:' + str(out/'combat-route.bin').replace('/', chr(92)),
                    'Authorizer did not use the staged channel')
            child, = children
            with (out/'combat-route.bin').open('r+b') as f, mmap.mmap(f.fileno(), 0) as channel:
                def exchange(sequence, snapshot, *, target=2):
                    channel[128:128 + len(snapshot)] = snapshot
                    struct.pack_into('<12I', channel, 28, len(snapshot), 1, 6, 1, target, 1,
                                     79, 23, 6, 1, 4, 97)
                    struct.pack_into('<I', channel, 20, sequence)
                    deadline = time.monotonic() + 3
                    while struct.unpack_from('<I', channel, 24)[0] != sequence:
                        require(time.monotonic() < deadline, 'No planner reply')
                        time.sleep(0.001)
                    return struct.unpack_from('<6I', channel, 19 * 4)

                good = (1, 77, 24, 6, 396, 12)
                require(exchange(1, packet) == good, 'Complete pilot route did not round-trip')
                require(exchange(2, b'damaged') == (0, 0, 0, 0, 0, 0), 'Malformed snapshot retained an old goal')
                require(exchange(3, packet, target=11) == (0, 0, 0, 0, 0, 0), 'Self target admitted')
                require(exchange(4, packet) == good, 'Valid request after refusal failed')
                contact = bytearray(packet)
                # This authored control places the source on the certified cell
                # while retaining the original terrain and enemy.
                object_offset = 92 + sum(struct.unpack_from('<4I', packet, 64))
                struct.pack_into('<6I', contact, object_offset + 8, 77, 24, 6, 77*32, 24*32, 6*16)
                hold = exchange(5, contact)
                require(hold == (2, 0, 0, 0, 0, 0), 'Current melee contact should hold')
            try:
                authorize(out, metadata, environment)
            except ValueError:
                pass
            else:
                raise ValueError('An already used channel was authorized again')
        require(child.poll() is not None, 'Planner process was left running')
    return dict(route=list(good), declined_requests=2, sequence_after_refusal=4, hold=list(hold),
                default_off=True, incompatible_navigation_rejected=True, worker_reaped=True,
                worker_sha256=metadata['combat_approach']['worker_sha256'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('output', 'report', 'parent-root'):
        parser.add_argument('--'+name, required=True, type=Path)
    args = parser.parse_args()
    out, report_path = args.output.resolve(), (ROOT/args.report).resolve()
    if (out.exists() or report_path.exists() or not out.is_relative_to(ROOT/'working')
            or not report_path.is_relative_to(ROOT/'research/runtime')):
        parser.error('Require fresh owned output and research report paths')
    out.mkdir(parents=True)
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    scenario = next(s for s in register['scenarios'] if s['id'] == SCENARIO)
    builds = {b['id']: b for b in register['builds']}
    sources = {n: sha((ROOT/n).read_bytes()) for n in sorted(required_sources(behavior))}
    result = dict(schema=1, success=False, sources=sources, original_game_executed=False,
                  simulation_writes=False, claims=[dict(behavior=BEHAVIOR,
                  contract_sha256=behavior_contract(behavior, builds),
                  scenarios={SCENARIO: scenario_contract(scenario)})])
    try:
        packet, record = retained_snapshot(args.parent_root.resolve())
        result['input'] = dict(record=record, snapshot_sha256=PILOT_SNAPSHOT, bytes=len(packet))
        result['checks'] = check_launch(out, packet)
        result['sources_stable'] = all(sha((ROOT/n).read_bytes()) == h for n, h in sources.items())
        require(result['sources_stable'], 'Source changed during the test')
        result['success'] = True
    except (OSError, ValueError, RuntimeError) as error:
        result['error'] = str(error)
    write_report(ROOT, report_path, (json.dumps(result, indent=2)+'\n').encode())
    print(json.dumps({k: result[k] for k in ('success', 'checks', 'error') if k in result}))
    return 0 if result['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
