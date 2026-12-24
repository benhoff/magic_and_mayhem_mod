#!/usr/bin/env python3
"""Compare Save and fresh-window Load using the installed native Greenhenge viewer."""
import argparse
from collections import Counter
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory

from campaign_kind5_trace import decode, match, movement_rows, read_graph
from campaign_kind5_world import CELL, CROP
from coverage_evidence import read_bytes, write_report
from evidence_local import local_evidence

ROOT = Path(__file__).resolve().parents[1]
RECORDS = ROOT / 'research/runtime'
TRACE = RECORDS / 'native-campaign-regus-20261211-trace.bin'
GRAPH = RECORDS / 'original-campaign-regus-world-20261211-graph.bin'
CHECKPOINT = RECORDS / 'native-campaign-regus-save-20261211-checkpoint.bin'
STARTUP = RECORDS / 'greenhenge-startup-observation-20261212-startup.bin'
STARTUP_SHA256 = '1ba43a8c03109a593e7ed895cbadc1efa5f011df4461b110bd113252f38a9351'
SOURCES = (
    'apps/scene-session/CMakeLists.txt', 'apps/scene-session/encounter_viewer.cpp',
    'apps/scene-session/source_snapshot.cpp', 'apps/scene-session/session.cpp',
    'apps/world-sandbox/campaign_location_save.cpp', 'apps/world-sandbox/frozen_navigation.cpp',
    'apps/world-sandbox/frozen_navigation.hpp',
    'apps/world-sandbox/frozen_regional_routing.cpp', 'apps/world-sandbox/frozen_regional_routing.hpp',
    'game/navigation/tile-movement/CMakeLists.txt', 'reconstruction/pathfinding/route_world.cpp',
    'reconstruction/pathfinding/route_line.cpp', 'game/simulation/movement.cpp', 'game/persistence/campaign.cpp',
    'game/persistence/store_posix.cpp', 'tests/greenhenge-viewer-test.cpp',
    'tools/campaign_kind5_trace.py', 'tools/campaign_kind5_world.py',
    'tools/prepare-greenhenge-viewer.py', 'tools/test-greenhenge-viewer.py',
    'tools/compare-greenhenge-startup.py', 'tools/compare-greenhenge-nod-seed.py', 'tools/decode-cfg.py',
    'apps/command-session/native_geometry.cpp', 'apps/command-session/native_regional_graph.cpp',
    'apps/command-session/CMakeLists.txt', 'assets/asset_file.cpp', 'assets/map.cpp', 'assets/nod.cpp', 'assets/mps.cpp',
    'assets/config_loader.cpp', 'assets/packed_container.cpp', 'assets/creature_movement.cpp',
    'assets/CMakeLists.txt', 'assets/persistence.hpp', 'assets/evt.cpp', 'assets/evt.hpp',
    'assets/region_recipe.cpp', 'assets/region_recipe.hpp',
    'reconstruction/rendering/terrain_generated.cpp', 'reconstruction/rendering/terrain_generated.hpp',
    'reconstruction/rendering/terrain_catalog.cpp', 'reconstruction/rendering/terrain_catalog.hpp',
    'reconstruction/rendering/terrain_generation.cpp', 'reconstruction/rendering/terrain_generation.hpp',
    'reconstruction/rendering/terrain_constraints.cpp', 'reconstruction/rendering/terrain_constraints.hpp',
    'reconstruction/rendering/terrain_solver.cpp', 'reconstruction/rendering/terrain_solver.hpp',
    'reconstruction/rendering/terrain_specific.cpp', 'reconstruction/rendering/terrain_specific.hpp',
    'reconstruction/rendering/terrain_selection.cpp', 'reconstruction/rendering/terrain_selection.hpp',
    'reconstruction/creature-ai/regional_graph.cpp', 'reconstruction/creature-ai/regional_maintenance.cpp',
    'reconstruction/motion/creature_profile.cpp',
    'assets/animation.cpp', 'assets/animation.hpp', 'assets/terrain_catalog.cpp', 'assets/terrain_catalog.hpp',
    'reconstruction/rendering/terrain_sections.cpp', 'reconstruction/rendering/terrain_sections.hpp',
    'reconstruction/rendering/terrain_map.cpp', 'reconstruction/rendering/terrain_map.hpp',
    'reconstruction/rendering/terrain_entity_updates.cpp', 'reconstruction/rendering/terrain_entity_updates.hpp',
    'reconstruction/rendering/CMakeLists.txt',
    'reconstruction/creature-ai/owner_campaign_interaction.cpp',
    'reconstruction/creature-ai/owner_campaign_general_queue.cpp',
    'reconstruction/creature-ai/regional_navigation.cpp',
    'renderer/scenes/scene_renderer.cpp',
)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def startup_navigation_projection(original):
    require(sha256(original).hexdigest() == STARTUP_SHA256, 'Unexpected original startup observation')
    spec = spec_from_file_location('startup_capture', ROOT/'tools/compare-greenhenge-startup.py')
    capture = module_from_spec(spec)
    spec.loader.exec_module(capture)
    before, _, _ = capture.read_startup(original)
    projected = bytearray()
    highest = 0
    for kind, _, occupant, _, links, flags in capture.CELL.iter_unpack(before['cells']):
        projected.extend(struct.pack('<4H', kind, occupant, links, flags))
        highest = max(highest, kind)
    for classification, validity_flags in before['catalog'][:highest+1]:
        projected.extend(struct.pack('<iI', classification, validity_flags))
    return dict(sha256=sha256(projected).hexdigest(), bytes=len(projected), cells=len(before['cells'])//12,
                validity_records=highest+1, original_capture_sha256=STARTUP_SHA256)


def compare_crops(generated, retained):
    require(generated[:92] == retained[:92] and generated[:8] == b'MNMWLD01',
            'The installed crop changed the route adapter header')
    rows, layers, cells, catalog, actor, scalar, generator = struct.unpack_from('<7I', retained, 64)
    x0, y0, width, height, depth = CROP
    start = 92 + rows + layers
    end = start + cells
    require(cells == width * height * depth * CELL.size
            and len(generated) == len(retained) == end + catalog + actor + scalar + generator
            and generated[92:start] == retained[92:start] and generated[end:] == retained[end:],
            'The installed crop changed strides, TTD bytes or Unicorn movement parameters')
    cache_cells = 0
    references = []
    for index, (built, original) in enumerate(zip(CELL.iter_unpack(generated[start:end]),
                                                  CELL.iter_unpack(retained[start:end]), strict=True)):
        z, xy = divmod(index, width * height)
        y, x = divmod(xy, width)
        point = [x0 + x, y0 + y, z]
        require(built[0] == original[0] and built[2] == original[2] and built[5] == original[5],
                f'The installed crop changed terrain, occupancy or movement flags at {point}: {built} vs {original}')
        require((built[4] & ~0x8004) == (original[4] & ~0x8004),
                f'The installed crop changed non-cache terrain links at {point}')
        cache_cells += built[4] != original[4]
        require(built[1] == built[3] == 0xffff, f'Unexpected installed actor reference at {point}')
        if (built[1], built[3]) != (original[1], original[3]):
            references.append(dict(point=point, retained=[original[1], original[3]]))
    return dict(cells=cells//CELL.size, terrain_records=catalog//356,
                producer_cache_cells=cache_cells, retained_actor_references=references,
                installed_sha256=sha256(generated).hexdigest(), retained_sha256=sha256(retained).hexdigest())


def binding_refusals(binary, assets, out):
    realm = out / 'bad-installation/Realms/Celtic'
    sections = realm / 'Plains'
    sections.mkdir(parents=True)
    script_path = 'Realms/Celtic/CelticScript2.CFG'
    evt_path = 'Realms/Celtic/Plains/CPsec01.evt'
    script = (assets / script_path).read_bytes()
    evt = (assets / evt_path).read_bytes()
    at = script.index(b'[EVENT_8]')
    end = script.index(b'CommandCharacter = Regus', at)
    bad_script = script[:end] + script[end:].replace(b'CommandCharacter = Regus', b'CommandCharacter = Unknown', 1)
    require(evt.count(b'CP1 Unicorn Start\0') == 1, 'Unexpected retained marker for refusal controls')
    missing = evt.replace(b'CP1 Unicorn Start\0', b'CP1 Missing Start\0', 1)
    record = next(row for i in range(16, len(evt), 72)
                  if (row := evt[i:i+72])[24:].split(b'\0', 1)[0] == b'CP1 Unicorn Start')
    ambiguous = bytearray(evt + record)
    struct.pack_into('<I', ambiguous, 12, (len(ambiguous) - 16) // 72)
    expected = {
        'unsupported_event': (bad_script, evt, 'Unsupported Greenhenge event 8 binding'),
        'missing_marker': (script, missing, 'Missing Greenhenge EVT name: CP1 Unicorn Start'),
        'ambiguous_marker': (script, ambiguous, 'Ambiguous Greenhenge EVT name: CP1 Unicorn Start'),
    }
    result = {}
    output = out / 'rejected.frozen'
    for key, (script_data, evt_data, error) in expected.items():
        (out / 'bad-installation' / script_path).write_bytes(script_data)
        (out / 'bad-installation' / evt_path).write_bytes(evt_data)
        refused = subprocess.run([binary, 'crop', out/'bad-installation', '--installed', output],
                                 capture_output=True, text=True, timeout=15, check=False)
        require(refused.returncode == 1 and refused.stderr.strip() == error and not output.exists(),
                f'Unexpected assets-only refusal for {key}: {refused.stderr}')
        result[key] = True
    return result


def generated_layout_comparison(binary, assets, prepared_planner, out):
    rows = prepared_planner.read_text(encoding='ascii').splitlines()
    sections = [[int(value) for value in row.split()] for row in rows[1:]]
    require(len(sections) == 7 and all(len(row) == 4 for row in sections),
            'Expected seven retained Greenhenge placements')
    def layout(seed):
        return json.loads(subprocess.check_output(
            [binary, 'layout', assets, str(seed), out], timeout=20, text=True))
    primary = layout('--installed')
    alternate = layout(173)
    different = layout(0)
    require(primary == dict(seed=100, attempts=1, sections=sections)
            and alternate == dict(seed=173, attempts=1, sections=sections),
            'Generated Greenhenge section IDs, origins, rotations or NOD load order differ')
    require(different['seed'] == 0 and different['sections'] != sections,
            'The installed layout control ignored its generation seed')
    return dict(default=primary, alternate=alternate, different=different)


def test(build, original, terrain, out, driver, captured_terrain=None, retained_terrain=None,
         retained_lookup_terrain=None, retained_crop_terrain=None, prepared_launch_terrain=None):
    installed_launch = terrain is None
    planner_file = None if installed_launch else terrain.with_name(terrain.name + '.planner')
    version = None if installed_launch else planner_file.read_bytes().split(maxsplit=1)[0]
    installed_crop = installed_launch or version == b'MNMREGUS7'
    installed_lookup = installed_crop or version == b'MNMREGUS6'
    installed_startup = installed_lookup or version == b'MNMREGUS5'
    lookup_file = None if installed_launch else terrain.with_name(terrain.name + '.regional')
    if installed_launch:
        require(prepared_launch_terrain is not None, 'Assets-only proof requires a version-seven control')
    elif installed_lookup:
        require(not lookup_file.exists() and not terrain.with_name(terrain.name + '.startup').exists(),
                'Installed lookup proof needs a sidecar-free primary fixture')
        require(retained_crop_terrain is not None if installed_crop else retained_lookup_terrain is not None,
                'A retained viewer control is required')
    if version == b'MNMREGUS7':
        require(not terrain.exists(), 'Installed crop proof requires the planner file alone')
    with local_evidence(ROOT, verify_archives=False):
        trace = read_bytes(TRACE)
        graph_bytes = read_bytes(GRAPH)
        headless_checkpoint = read_bytes(CHECKPOINT)
        expected_terrain = startup_navigation_projection(read_bytes(STARTUP)) if installed_startup else None
    graph = read_graph(graph_bytes)
    expected_path = [graph['start'], 89, graph['target']]
    require(expected_path == [62, 89, 115], 'Unexpected retained graph and replay endpoints')
    rows = decode(trace)
    _, candidate, install, complete = match(rows, 'Regus', 'CP1 Unicorn2')
    poses = movement_rows(rows, install, complete)
    binary = build / 'greenhenge-viewer-test'
    assets = original / 'working/game-nocd'
    checkpoint = out / 'regus.mnw'
    delayed_checkpoint = out / 'regus-delayed.mnw'
    legacy_checkpoint = out / 'regus-v1.mnw'
    legacy_checkpoint.write_bytes(headless_checkpoint)
    rejected = out / 'invalid.mnw'
    rejected.write_bytes(b'truncated campaign checkpoint')
    crop_comparison = None
    crop_bytes = None
    launch_comparison = None
    primary = '--installed' if installed_launch else terrain
    if installed_crop:
        generated = out / 'generated.frozen'
        subprocess.run([binary, 'crop', assets, primary, generated], check=True, timeout=90)
        crop_bytes = generated.read_bytes()
    if installed_crop and retained_crop_terrain is not None:
        crop_comparison = compare_crops(crop_bytes, retained_crop_terrain.read_bytes())
    if installed_launch:
        prepared_planner = prepared_launch_terrain.with_name(prepared_launch_terrain.name + '.planner')
        require(prepared_planner.read_bytes().split(maxsplit=1)[0] == b'MNMREGUS7',
                'Assets-only proof requires the version-seven planner')
        subprocess.run([binary, 'binding', assets, prepared_launch_terrain, out], check=True, timeout=90)
        launch_comparison = dict(binding_matches=True, crop_bytes_match=True,
                                 prepared_planner_sha256=sha256(prepared_planner.read_bytes()).hexdigest(),
                                 generated_layout=generated_layout_comparison(binary, assets, prepared_planner, out),
                                 refusals=binding_refusals(binary, assets, out))

    def run(mode, path=checkpoint, *args, prepared=primary):
        return json.loads(subprocess.check_output(
            [binary, mode, assets, prepared, path, *args], timeout=90, text=True))

    expected_graph = {
        'assembled_at_startup': True, 'regions': 342, 'connections': 3542,
        'active_bytes': 177840, 'sha256': 'b705daa090d3445b27850cedb1de78a8d264d37446263ae6ff611ea9a6870a97',
    }
    native_input = installed_startup or version == b'MNMREGUS4'
    # Each save arm exits before its corresponding loader opens a new window.
    saved = run('save')
    loaded = run('load', checkpoint, rejected)
    control = run('control')
    delayed = run('delayed-save', delayed_checkpoint)
    delayed_loaded = run('delayed-load', delayed_checkpoint, rejected)
    legacy = run('legacy-load', legacy_checkpoint, rejected)
    arms = (saved, loaded, control, delayed, delayed_loaded, legacy)
    if native_input:
        require(all(arm['startup_graph'] == expected_graph for arm in arms),
                'The viewer did not use the exact native startup graph in every process')
    else:
        require(all(not arm['startup_graph']['assembled_at_startup'] for arm in arms),
                'An older fixture changed graph sources')
    if installed_startup:
        require(all(arm['installed_startup_terrain'] and arm['startup_terrain_sha256'] == expected_terrain['sha256']
                    for arm in arms), 'The viewer did not build the exact captured navigation terrain from assets')
    require(all(arm['installed_endpoint_lookup'] == installed_lookup for arm in arms),
            'A viewer process used the wrong endpoint terrain source')
    require(all(arm['installed_movement_crop'] == installed_crop for arm in arms),
            'A viewer process used the wrong movement crop source')
    require(all(arm['installed_event_binding'] == installed_launch for arm in arms),
            'A viewer process used the wrong source for the campaign event binding')
    captured_control_matches = False
    retained_control_matches = False
    replay_fields = ('initial', 'outside', 'installation', 'pre_save_frames', 'frames',
                     'activation_tick', 'moves_issued', 'regional_cost', 'regional_path', 'renderer')
    if captured_terrain is not None:
        captured = run('control', prepared=captured_terrain)
        native_graph, old_graph = control['startup_graph'], captured['startup_graph']
        require(native_input and native_graph == expected_graph and not old_graph['assembled_at_startup'],
                'Expected one native-startup and one captured-graph control')
        require(all(captured[k] == control[k] for k in replay_fields),
                'The captured-graph and native-startup controls displayed different replays')
        captured_control_matches = True
    if retained_terrain is not None:
        retained = run('control', prepared=retained_terrain)
        require(installed_startup and not retained['installed_startup_terrain'] and
                retained['startup_graph'] == expected_graph and
                retained['startup_terrain_sha256'] == expected_terrain['sha256'] and
                all(retained[k] == control[k] for k in replay_fields),
                'Retained-startup terrain and installed terrain control arms diverged')
        retained_control_matches = True

    if crop_comparison is not None:
        retained_planner = retained_crop_terrain.with_name(retained_crop_terrain.name + '.planner')
        require(retained_planner.read_bytes().split(maxsplit=1)[0] == b'MNMREGUS6',
                'The retained crop control must use the version-six planner')
        prior = run('control', prepared=retained_crop_terrain)
        require(not prior['installed_movement_crop'] and prior['installed_endpoint_lookup']
                and prior['startup_graph'] == expected_graph
                and prior['startup_terrain_sha256'] == expected_terrain['sha256']
                and all(prior[k] == control[k] for k in replay_fields)
                and all(prior[key] == control[key] for key in ('endpoint_lookup', 'bounded_route_controls')),
                'The installed crop changed viewer replay or endpoint decisions')
        prior_save = out / 'retained.mnw'
        run('save', prior_save, prepared=retained_crop_terrain)
        require(prior_save.read_bytes() == checkpoint.read_bytes(),
                'The new crop changed the checkpoint binding or saved movement')
        crop_comparison['retained_viewer_matches'] = True
        crop_comparison['checkpoint_bytes_match'] = True

    if installed_launch:
        prior = run('control', prepared=prepared_launch_terrain)
        require(not prior['installed_event_binding'] and prior['installed_movement_crop']
                and prior['startup_graph'] == expected_graph
                and prior['startup_terrain_sha256'] == expected_terrain['sha256']
                and all(prior[k] == control[k] for k in replay_fields)
                and all(prior[key] == control[key] for key in ('endpoint_lookup', 'bounded_route_controls')),
                'The installed event binding changed the prepared viewer replay')
        prior_save = out / 'prepared.mnw'
        run('save', prior_save, prepared=prepared_launch_terrain)
        require(prior_save.read_bytes() == checkpoint.read_bytes(),
                'The installed event binding changed the prepared viewer checkpoint')
        launch_comparison.update(viewer_replay_matches=True, checkpoint_bytes_match=True)

    lookup_comparison = None
    if retained_lookup_terrain is not None:
        retained_planner = retained_lookup_terrain.with_name(retained_lookup_terrain.name + '.planner')
        retained_lookup = retained_lookup_terrain.with_name(retained_lookup_terrain.name + '.regional')
        require(installed_lookup and retained_planner.read_bytes().split(maxsplit=1)[0] == b'MNMREGUS5',
                'The lookup control must use the version-five planner')
        if installed_crop:
            compare_crops(crop_bytes, retained_lookup_terrain.read_bytes())
        else:
            require(retained_lookup_terrain.read_bytes() == terrain.read_bytes(),
                    'The lookup control must use the same frozen movement crop')
        prior = run('control', prepared=retained_lookup_terrain)
        require(prior['installed_startup_terrain'] and not prior['installed_endpoint_lookup']
                and prior['startup_graph'] == expected_graph
                and prior['startup_terrain_sha256'] == expected_terrain['sha256']
                and all(prior[k] == control[k] for k in replay_fields),
                'Installed and retained endpoint terrain changed the viewer replay')
        actual = control['endpoint_lookup']
        require(actual == prior['endpoint_lookup'] == saved['endpoint_lookup'] == delayed['endpoint_lookup'],
                f'Installed and retained endpoint terrain changed planner probes: {actual} vs {prior["endpoint_lookup"]}')
        endpoints = {(tuple(row['point']), row['region']) for row in actual['endpoints']}
        require(endpoints == {((13, 29, 7), 62), ((23, 29, 6), 115)},
                'The Greenhenge endpoints resolved to unexpected regions')
        counts = Counter(probe['kind'] for probe in actual['probes'])
        require(counts['legality'] and counts['line'], 'Missing live endpoint probes')
        bounded_routes = control['bounded_route_controls']
        require(bounded_routes == prior['bounded_route_controls']
                and [probe['accepted'] for probe in bounded_routes] == [True, True, False, False],
                f'Bounded-route control outcomes differ: {bounded_routes} vs {prior["bounded_route_controls"]}')
        lookup_comparison = dict(
            endpoints=actual['endpoints'], probes=actual['probes'],
            counts={kind: counts[kind] for kind in ('legality', 'line', 'bounded_route')},
            bounded_route_controls=bounded_routes,
            retained_lookup_sha256=sha256(retained_lookup.read_bytes()).hexdigest(),
            retained_planner_sha256=sha256(retained_planner.read_bytes()).hexdigest(),
        )

    def tail(load):
        frames = load['frames']
        frames[0]['status'] = frames[0]['status'].removeprefix('Loaded · ')
        require(load['invalid_save_rejected'] and load['moves_issued'] == 0 and load['regional_cost'] == -1
                and not load['regional_path'] and not load['endpoint_lookup']['probes']
                and not load['endpoint_lookup']['endpoints'],
                'A fresh loader selected, issued a Move, or displaced its state after an invalid load')
        return frames

    frames, delayed_frames, legacy_frames = (tail(arm) for arm in (loaded, delayed_loaded, legacy))
    require(saved['installation'] == control['installation']
            and saved['pre_save_frames'] == control['pre_save_frames'],
            'Two fresh trigger runs did not select and move Regus identically')
    require(saved['activation_tick'] == loaded['activation_tick'] == legacy['activation_tick'] == install['tick']
            and delayed['activation_tick'] == delayed_loaded['activation_tick'] == install['tick'] + 5,
            'Checkpoint lost the native activation tick')
    require(saved['regional_cost'] == control['regional_cost'] == delayed['regional_cost'] == candidate['path_cost']
            and saved['moves_issued'] == control['moves_issued'] == delayed['moves_issued'] == 1
            and all(arm['regional_path'] == expected_path for arm in (saved, delayed, control)),
            f"Regional selection differs from the retained route {expected_path}. "
            f"Observed {[arm['regional_path'] for arm in (saved, delayed, control)]} "
            f"with costs {[arm['regional_cost'] for arm in (saved, delayed, control)]}")
    require(frames[0] == saved['frames'][0] and delayed_frames[0] == delayed['frames'][0],
            'Fresh-window Load changed a saved pose')
    require(frames == control['frames'], 'Loaded continuation diverges from uninterrupted viewer')
    require([f['pixels_sha256'] for f in delayed_frames] == [f['pixels_sha256'] for f in frames],
            'Delaying the trigger changed the resumed display sequence')
    require(len({state['pixels_sha256'] for state in frames}) > 10,
            'The visible pose failed to move')
    require('direct rendering: Yes' in driver and 'Accelerated: yes' in driver and
            all('Apple M1' in arm['renderer'] and arm['renderer'] in driver
                for arm in (saved, loaded, control, delayed, delayed_loaded, legacy)),
            'Viewer and display must use the same Apple M1 renderer')

    def compare(frames, minimum, delay=0):
        for frame, pose in zip(frames, (p for p in poses if p['tick'] >= minimum), strict=True):
            x, y, z = (pose['actor_' + axis] for axis in 'xyz')
            action = 'arrived at' if pose['tick'] == complete['tick'] else 'at'
            require(frame['status'] == f"Tick {pose['tick']+delay} · Regus {action} ({x}, {y}, {z})",
                    'Viewer tick or coarse cell differs from original trace')
    compare(saved['pre_save_frames'][:-1] + frames, install['tick'] + 1)
    compare(delayed['pre_save_frames'][:-1] + delayed_frames, install['tick'] + 1, 5)
    compare(legacy_frames, 33)
    completions = sum('arrived' in frame['status'] for frame in frames)
    require(completions == 1, 'Expected exactly one completion after Load')
    return dict(success=True, save_tick=33, arrival_tick=complete['tick'],
                arrival_cell=[complete['actor_' + axis] for axis in 'xyz'],
                completion_count=completions,
                reissued_moves=loaded['moves_issued'], fresh_process=True, invalid_save_rejected=True,
                trigger=dict(activation_tick=saved['activation_tick'], moves=saved['moves_issued'],
                             region_cost=saved['regional_cost'], regional_path=saved['regional_path'],
                             start=saved['initial'],
                             outside=saved['outside'], activation=saved['installation'],
                             reentry=saved['pre_save_frames'][:3]),
                delayed=dict(activation_tick=delayed['activation_tick'], arrival_tick=complete['tick']+5,
                             outside=delayed['outside'], frames=len(delayed_frames),
                             moves=delayed['moves_issued'], reissued_moves=delayed_loaded['moves_issued'],
                             checkpoint_sha256=sha256(delayed_checkpoint.read_bytes()).hexdigest()),
                legacy=dict(checkpoint_sha256=sha256(headless_checkpoint).hexdigest(),
                            frames=len(legacy_frames), reissued_moves=legacy['moves_issued']),
                checkpoint_sha256=sha256(checkpoint.read_bytes()).hexdigest(),
                identical_frames=len(frames), frames=frames, before_save=saved['frames'][0],
                original_trace=dict(path=TRACE.relative_to(ROOT).as_posix(), sha256=sha256(trace).hexdigest()),
                checkpoint=dict(path=CHECKPOINT.relative_to(ROOT).as_posix(),
                                sha256=sha256(headless_checkpoint).hexdigest()),
                startup_graph=control['startup_graph'], captured_control_matches=captured_control_matches,
                installed_startup_terrain=installed_startup, startup_navigation_terrain=expected_terrain,
                retained_terrain_control_matches=retained_control_matches,
                installed_endpoint_lookup=installed_lookup,
                installed_movement_crop=installed_crop, crop_comparison=crop_comparison,
                installed_event_binding=installed_launch, assets_only_comparison=launch_comparison,
                retained_lookup_control_matches=lookup_comparison is not None,
                lookup_probe_comparison=lookup_comparison,
                startup_terrain_sha256=(sha256(terrain.with_name(terrain.name + '.startup').read_bytes()).hexdigest()
                                        if version == b'MNMREGUS4' else None),
                original_graph=dict(path=GRAPH.relative_to(ROOT).as_posix(),
                                    sha256=sha256(graph_bytes).hexdigest(),
                                    start=graph['start'], target=graph['target'],
                                    allocated_nodes=graph['count']),
                regional_terrain_sha256=None if installed_lookup else sha256(lookup_file.read_bytes()).hexdigest(),
                terrain_sha256=sha256(crop_bytes if installed_crop else terrain.read_bytes()).hexdigest(),
                planner_input_sha256=None if installed_launch else sha256(planner_file.read_bytes()).hexdigest(),
                viewport=[768, 432], display=[1440, 1000], renderer=saved['renderer'], glxinfo=driver,
                input='QtTest mouse clicks on visible viewer controls and keyboard input to Qt file dialogs')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('--original-root', type=Path, default=ROOT)
    parser.add_argument('--output', type=Path, required=True)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--terrain', type=Path)
    source.add_argument('--assets-only', action='store_true')
    parser.add_argument('--captured-terrain', type=Path)
    parser.add_argument('--retained-startup-terrain', type=Path)
    parser.add_argument('--retained-lookup-terrain', type=Path)
    parser.add_argument('--retained-crop-terrain', type=Path)
    parser.add_argument('--prepared-launch-terrain', type=Path)
    parser.add_argument('--xtest-check', type=Path, help='Requested and observed root pointer coordinates')
    parser.add_argument('--glxinfo', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    original, out = args.original_root.resolve(), args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    verify = [original / 'tools/original-manifest.sh', 'verify']
    implementation = [
        *(ROOT / 'apps/scene-session').glob('greenhenge_viewer.*'),
        *(ROOT / 'apps/world-sandbox').glob('greenhenge_*.*'),
        *(ROOT / 'reconstruction/creature-ai').glob('regional_seed_graph.*'),
        *(ROOT / 'reconstruction/creature-ai').glob('regional_startup_graph.*'),
        *(ROOT / 'reconstruction/rendering').glob('terrain_power_points.*'),
    ]
    report = dict(schema=1, success=False, original_game_executed=False,
                  sources={path.relative_to(ROOT).as_posix(): sha256(path.read_bytes()).hexdigest()
                           for path in sorted([*(ROOT / name for name in SOURCES), *implementation])})
    try:
        subprocess.run(verify, cwd=original, check=True)
        if args.xtest_check is not None:
            pointer = json.loads(args.xtest_check.read_text())
            require(pointer['requested'] == pointer['observed'] == [137, 181],
                    'Private display did not report the requested XTest pointer position')
            report['xtest_pointer'] = pointer
        with TemporaryDirectory(prefix='greenhenge-', dir=out) as scratch:
            report.update(test(args.build.resolve(), original, args.terrain.resolve() if args.terrain else None,
                               Path(scratch), args.glxinfo.read_text(),
                               args.captured_terrain.resolve() if args.captured_terrain else None,
                               args.retained_startup_terrain.resolve() if args.retained_startup_terrain else None,
                               args.retained_lookup_terrain.resolve() if args.retained_lookup_terrain else None,
                               args.retained_crop_terrain.resolve() if args.retained_crop_terrain else None,
                               args.prepared_launch_terrain.resolve() if args.prepared_launch_terrain else None))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            subprocess.run(verify, cwd=original, check=True)
            report['original_unchanged'] = True
        except subprocess.SubprocessError:
            report.update(success=False, original_unchanged=False)
            raise
        finally:
            print(write_report(ROOT, args.report, (json.dumps(report, indent=2) + '\n').encode()))


if __name__ == '__main__':
    main()
