#!/usr/bin/env python3
"""Replay an observed original campaign LOCATION command through the portable queue."""
import argparse
import configparser
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from campaign_kind5_trace import decode, match, movement_rows, read_graph
from campaign_kind5_world import CROP, make_world
from coverage_evidence import artifact, identity, read_bytes, write_report
from evidence_local import local_evidence

ROOT = Path(__file__).resolve().parents[1]
CAMULOS = ('Camulos', 'CF54 PoP', 'CelticScript1.CFG', 'Forest/CFsec54.evt', 15)
REGUS = ('Regus', 'CP1 Unicorn2', 'CelticScript2.CFG', 'Plains/CPsec01.evt', 8)
REALM = 'Realms/Celtic/'
REPLAY = 'tests/owner-campaign-interaction-replay.cpp'
MODULE = 'reconstruction/creature-ai/'
PATHFINDING = 'reconstruction/pathfinding/'
IMPLEMENTATION = (
    MODULE+'owner_campaign_interaction.cpp', MODULE+'owner_campaign_general_queue.cpp',
    MODULE+'regional_navigation.cpp', PATHFINDING+'route_neighbors.cpp', PATHFINDING+'route_search.cpp',
)
SOURCES = (
    REPLAY, 'tools/test-kind5-campaign-replay.py', 'tools/campaign_kind5_trace.py',
    'tools/prepare-kind5-campaign-observer.py', 'tools/prepare-shadow-experiment.py',
    'runtime/campaign-interaction/observe.c', 'runtime/shadow/win32_min.h',
    *IMPLEMENTATION, PATHFINDING+'route_neighbors.hpp', PATHFINDING+'route_search.hpp',
    *(MODULE + name for name in (
        'owner_campaign_general_queue.hpp',
        'owner_campaign_interaction.hpp',
        'owner_campaign_numeric.hpp', 'owner_campaign_candidates.hpp',
        'owner_campaign_tasks.hpp', 'regional_navigation.hpp')),
)


def signed(value):
    return struct.unpack('<i', struct.pack('<I', value))[0]


def position(row, prefix=''):
    return [signed(row[prefix+axis]) for axis in ('x', 'y', 'z')]


def make_case(journey, event, graph=None, poses=()):
    goal, candidate, install, completion = journey
    for key in ('enabled', 'trigger', 'width', 'height'):
        if not goal[key] or any(row[key] != goal[key] for row in journey):
            raise ValueError('Inconsistent observed ' + key)
    if (position(goal) != position(candidate) or position(candidate) != position(install)
            or (graph is None and position(goal, 'actor_') != position(goal))
            or signed(goal['repeats']) != int(event.get('numberofactions', 0))
            or goal['start_delay'] or goal['deferred']
            or not candidate['speed'] or install['state'] != 1
            or completion['state'] not in (0, 2)):
        raise ValueError('Trace is outside the resolved LOCATION arrival replay scope')
    values = [
        'KIND5CASE2' if graph else 'KIND5CASE1', goal['event'], goal['actor_name'], goal['actor'], goal['owner'], goal['species'], goal['width'], goal['height'],
        *position(goal), *position(goal, 'actor_'), candidate['speed'],
        *(goal[key] for key in ('enabled', 'trigger', 'state')),
        *(signed(goal[key]) for key in ('repeats', 'start_delay', 'post_delay', 'secondary_delay',
                                       'remaining_start', 'remaining_post', 'remaining_secondary', 'counter')),
        goal['score'], *(int(bool(goal[key])) for key in ('requires_idle', 'mark_actor', 'deferred', 'notify')),
        *position(candidate), signed(candidate['path_cost']), signed(candidate['duration']),
        install['tick'], install['state'], completion['tick'], completion['state'],
        signed(completion['repeats']), signed(completion['remaining_post']),
    ]
    lines = [values]
    if graph is not None:
        if ((graph['event'], graph['actor']) != (goal['event'], goal['actor'])
                or graph['start'] == graph['target']
                or [row['tick'] for row in poses] != list(range(install['tick'], completion['tick'] + 1))
                or position(completion, 'actor_') != position(goal)
                or position(poses[-1], 'actor_') != position(goal)):
            raise ValueError('Moving capture and navigation graph disagree')
        lines.append([graph['count'], graph['start'], graph['target'], *graph['movement'], len(poses)])
        for center, edges in graph['regions']:
            lines.append([*center, len(edges), *(value for edge in edges for value in edge)])
        for row in poses:
            # Version 2 reuses path_cost and duration for action and motion in phase 5.
            lines.append([row['tick'], *position(row, 'actor_'), *position(row), row['path_cost'], row['duration']])
    return '\n'.join(' '.join(map(str, line)) for line in lines) + '\n'


def retained_input(path, payload, output):
    path = path.resolve()
    if path.is_relative_to(ROOT):
        name = path.relative_to(ROOT).as_posix()
        if artifact(name) and path.stat().st_size <= 160 and identity(path.read_bytes()):
            return dict(path=name, sha256=sha256(payload).hexdigest())
    return dict(path=output.relative_to(ROOT).as_posix(), sha256=write_report(ROOT, output, payload))


def world_replay_build(out, report):
    build = out/'build'
    subprocess.run(['cmake', '-S', ROOT/'game', '-B', build, '-G', 'Ninja',
                    '-DCMAKE_CXX_COMPILER=clang++', '-DCMAKE_BUILD_TYPE=Release',
                    '-DBUILD_TESTING=ON'], check=True, stdout=subprocess.DEVNULL)
    target = 'native-campaign-interaction-replay'
    subprocess.run(['cmake', '--build', build, '--target', target, '--parallel', '4'],
                   check=True, stdout=subprocess.DEVNULL)
    sources = {'game/CMakeLists.txt', 'reconstruction/pathfinding/CMakeLists.txt',
               'reconstruction/animation/CMakeLists.txt', 'reconstruction/motion/CMakeLists.txt',
               'tools/campaign_kind5_world.py'}
    dependencies = subprocess.check_output(['ninja', '-C', build, '-t', 'deps'], text=True)
    for line in dependencies.splitlines():
        if line.startswith('    '):
            path = (build/line.strip()).resolve()
            if path.is_relative_to(ROOT) and not path.is_relative_to(out):
                sources.add(path.relative_to(ROOT).as_posix())
    report['sources'].update({name: sha256((ROOT/name).read_bytes()).hexdigest() for name in sorted(sources)})
    return build/target


def compare_world_motion(output, poses):
    transitions = []
    previous = position(poses[0], 'actor_')
    for row in poses[1:]:
        current = position(row, 'actor_')
        if current != previous:
            transitions.append([row['tick'], *current])
        previous = current
    lines = output.splitlines()
    steps = [[int(v) for v in line.split()[1:]] for line in lines if line.startswith('step ')]
    arrival = int(lines[-1].split()[1])
    if not steps or steps != transitions or arrival != poses[-1]['tick']:
        raise ValueError(f'Native World steps or arrival differ from original: {steps!r}')
    return dict(steps=steps, position_transitions=len(steps), original_arrival=poses[-1]['tick'],
                native_arrival=arrival, matches_original=True)


def tick_trace(data):
    header = struct.Struct('<5I')
    while data:
        if len(data) < header.size:
            raise ValueError('Incomplete campaign comparison frame')
        size, last_visit, delay, state, active = header.unpack_from(data)
        end = header.size + size
        if not size or end > len(data) or data[header.size:header.size+8] != b'MNMNWLD\0':
            raise ValueError('Invalid campaign comparison frame')
        yield data[:end], (last_visit, delay, state, active)
        data = data[end:]


def verify_campaign_save(binary, case, out, world_args, installation, completion):
    install_tick, arrival_tick = installation['tick'], completion['tick']
    split = 31
    save_tick = install_tick + split
    checkpoint = out/'regus.mnw'

    def call(mode, frames):
        return subprocess.check_output([binary, case, mode, checkpoint, *world_args,
                                        str(split), frames], text=True)

    whole_trace, split_trace, cold_trace = (out/name for name in
                                            ('uninterrupted.ticks', 'split.ticks', 'restored.ticks'))
    whole = call('campaign-full', whole_trace).splitlines()
    prefix = call('campaign-save', split_trace).splitlines()
    suffix = call('campaign-load', cold_trace).splitlines()
    warm, restored = whole_trace.read_bytes(), cold_trace.read_bytes()
    frames = list(tick_trace(warm))
    expected_arrival = [arrival_tick, *position(completion, 'actor_'), completion['state'], 1]

    def result(output, label):
        words = output[-1].split()
        if words[0] != label:
            raise ValueError('Missing campaign checkpoint comparison result')
        return list(map(int, words[1:]))

    if (result(whole, 'campaign-arrival') != [*expected_arrival, 1]
            or result(suffix, 'campaign-arrival') != [*expected_arrival, 0]
            or prefix[:-1] + suffix[:-1] != whole[:-1]):
        raise ValueError('Native Campaign Save/Load reissued or changed the original order')
    saved_tick, cursor, segment_ticks, fine_progress = result(prefix, 'campaign-saved')
    if saved_tick != save_tick or min(cursor, segment_ticks, fine_progress) <= 0:
        raise ValueError('Native Campaign Save/Load did not stop between cells')
    if (warm != restored or len(frames) != arrival_tick-save_tick+4
            or split_trace.read_bytes() != frames[0][0]
            or frames[0][1] != (save_tick, 0, 1, 1)
            or any(frame[1][2:] != (1, 1) for frame in frames[:-4])
            or any(frame[1][2:] != (2, 0) for frame in frames[-4:])):
        raise ValueError('Save/Load changed a native World frame or interaction completion')

    def reject(case_path, terrain, message):
        rejected = subprocess.run([binary, case_path, 'campaign-load', checkpoint,
                                   terrain, *world_args[1:], str(split), out/'refused.ticks'],
                                  capture_output=True, text=True, check=False)
        if rejected.returncode != 1 or message not in rejected.stderr or (out/'refused.ticks').stat().st_size:
            raise ValueError(f'Invalid campaign resume was not rejected: {rejected.stderr}')

    wrong_case = out/'wrong-event.txt'
    header, tail = case.read_text().split('\n', 1)
    fields = header.split()
    fields[1] = str(int(fields[1]) + 1)
    wrong_case.write_text(' '.join(fields) + '\n' + tail, encoding='ascii')
    reject(wrong_case, world_args[0], 'campaign location continuation does not match')
    wrong_terrain = out/'wrong-terrain.frozen'
    terrain = bytearray(world_args[0].read_bytes())
    struct.pack_into('<I', terrain, 32, 301)  # Same legal geometry, different immutable binding.
    wrong_terrain.write_bytes(terrain)
    reject(case, wrong_terrain, 'movement map identity mismatch')

    return dict(save_tick=saved_tick, world_tick=split, route_cursor=cursor, segment_ticks=segment_ticks,
                fine_progress=fine_progress, arrival_tick=arrival_tick, completion_count=1,
                reissued_moves=0, matching_frames=len(frames),
                timeline_sha256=sha256(warm).hexdigest(), timeline_matches=True,
                rejected=['different event', 'different terrain']), checkpoint


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', type=Path, required=True)
    parser.add_argument('--trace', type=Path, required=True)
    parser.add_argument('--graph', type=Path, help='Replay the moving Greenhenge command from its captured graph')
    parser.add_argument('--terrain', type=Path, help='Drive Regus through native World movement using captured tiles')
    parser.add_argument('--campaign-save', action='store_true', help='Compare a mid-move native campaign save in a fresh process')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    if args.campaign_save and not args.terrain:
        parser.error('Native campaign save comparison requires captured World terrain')
    if args.terrain and not args.graph:
        parser.error('Native World replay requires the captured regional graph')
    out = args.output.resolve()
    report_path = args.report.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or report_path.exists():
        parser.error('Require fresh owned working output and a fresh report')
    out.mkdir(parents=True)
    original_root = args.original_root.resolve()
    with local_evidence(original_root, verify_archives=False):
        trace = read_bytes(args.trace.absolute())
        graph_bytes = read_bytes(args.graph.absolute()) if args.graph else None
        terrain = read_bytes(args.terrain.absolute()) if args.terrain else None
    actor, marker, script_file, sector_file, event_number = REGUS if args.graph else CAMULOS
    script_name = REALM + script_file
    sector_name = REALM + sector_file
    verify = [original_root/'tools/original-manifest.sh', 'verify']
    script = original_root/'working/game-nocd'/script_name
    sector = original_root/'original/MagicMayhem_CD'/sector_name
    report = dict(schema=1, success=False, sources={
        name: sha256((ROOT/name).read_bytes()).hexdigest() for name in SOURCES
    }, trace_rows=0, scope='One observed original LOCATION command through the portable general queue. '
                          + ('The replay searches captured navigation regions and feeds observed actor poses '
                             'back into the executor. A test checkpoint retains the pending regional frontier.'
                             if args.graph else 'The replay uses a one-region graph and test checkpoint.'))
    if args.terrain:
        report['scope'] = ('The shipped Regus LOCATION command through the portable general queue and native World. '
                           'The World plans and advances its own movement on a sealed captured terrain crop. '
                           'Original poses are comparison inputs. The planner checkpoint is test-only.')
    if args.campaign_save:
        report['scope'] += (' Save one installed one-shot LOCATION attempt through the native campaign envelope '
                            'between cells and verify the restored task and World through completion.')
    campaign_checkpoint = None
    try:
        subprocess.run(verify, check=True)
        rows = decode(trace)
        report['trace_rows'] = len(rows)
        journey = match(rows, actor, marker)
        graph = read_graph(graph_bytes) if graph_bytes is not None else None
        poses = movement_rows(rows, journey[2], journey[3]) if graph is not None else ()
        if graph is not None:
            report['navigation'] = {key: value for key, value in graph.items() if key != 'regions'}
            report['movement_rows'] = len(poses)
        config = configparser.ConfigParser(interpolation=None)
        script_bytes = script.read_bytes()
        config.read_string(script_bytes.decode('latin-1'))
        event = config[f'EVENT_{event_number}']
        if ((event['commandcharacter'], event['destinationlocation'], event['destinationtype'], event['eventtype'])
                != (actor, marker, 'LOCATION', 'COMMAND') or journey[0]['event'] != event_number - 1):
            raise ValueError('Shipped command changed')
        case = out/'input.txt'
        case.write_text(make_case(journey, event, graph, poses), encoding='ascii')
        report.update(original=dict(script=script_name, event=event_number, script_sha256=sha256(script_bytes).hexdigest(),
                                    marker=marker, sector=sector_name, sector_sha256=sha256(sector.read_bytes()).hexdigest()),
                      goal=journey[0], candidate=journey[1], installation=journey[2], completion=journey[3])
        world_args = ()
        if terrain is not None:
            catalog = original_root/'working/game-nocd'/REALM/'Plains/Terrain.ttd'
            ttd = catalog.read_bytes()
            world, projection = make_world(terrain, ttd, journey[2], graph['movement'])
            frozen = out/'terrain.frozen'
            frozen.write_bytes(world)
            report['world_input'] = dict(projection, catalog_sha256=sha256(ttd).hexdigest(),
                                         frozen_sha256=sha256(world).hexdigest())
            binary = world_replay_build(out, report)
            world_args = (frozen, *map(str, CROP[:2]))
        else:
            binary = out/'kind5-replay'
            subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', ROOT/REPLAY,
                            *(ROOT/name for name in IMPLEMENTATION), '-o', binary], check=True)
        checkpoint = out/'pending.txt'

        def run(mode):
            return subprocess.check_output([binary, case, mode, checkpoint, *world_args], text=True)

        uninterrupted = run('full')
        run('save')
        resumed = run('resume')
        report.update(original_unchanged=True, uninterrupted=uninterrupted.rstrip(), resumed=resumed.rstrip(),
                      pending=checkpoint.read_text(), resume_matches=uninterrupted == resumed)
        if uninterrupted != resumed:
            raise ValueError('Portable cold resume differs')
        if terrain is not None:
            report['world_motion'] = compare_world_motion(resumed, poses)
        if args.campaign_save:
            report['campaign_save'], campaign_checkpoint = verify_campaign_save(
                binary, case, out, world_args, journey[2], journey[3])
        report['success'] = True
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            subprocess.run(verify, check=True)
        except subprocess.SubprocessError:
            report['original_unchanged'] = report['success'] = False
            raise
        finally:
            for role, path, data in (('trace', args.trace, trace), ('graph', args.graph, graph_bytes),
                                     ('terrain', args.terrain, terrain)):
                if data is not None:
                    target = report_path.with_name(f'{report_path.stem}-{role}.bin')
                    report[role] = retained_input(path, data, target)
            if campaign_checkpoint is not None:
                target = report_path.with_name(report_path.stem + '-checkpoint.bin')
                report['campaign_checkpoint'] = retained_input(campaign_checkpoint, campaign_checkpoint.read_bytes(), target)
            print(write_report(ROOT, report_path, (json.dumps(report, indent=2)+'\n').encode()))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
