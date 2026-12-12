#!/usr/bin/env python3
"""Compare Save and fresh-window Load using the installed native Greenhenge viewer."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from campaign_kind5_trace import decode, match, movement_rows
from coverage_evidence import read_bytes, write_report
from evidence_local import local_evidence

ROOT = Path(__file__).resolve().parents[1]
RECORDS = ROOT / 'research/runtime'
TRACE = RECORDS / 'native-campaign-regus-20261211-trace.bin'
CHECKPOINT = RECORDS / 'native-campaign-regus-save-20261211-checkpoint.bin'
SOURCES = (
    'apps/scene-session/CMakeLists.txt', 'apps/scene-session/encounter_viewer.cpp',
    'apps/scene-session/source_snapshot.cpp', 'apps/scene-session/session.cpp',
    'apps/world-sandbox/campaign_location_save.cpp', 'apps/world-sandbox/frozen_navigation.cpp',
    'game/simulation/movement.cpp', 'game/persistence/campaign.cpp',
    'game/persistence/store_posix.cpp', 'tests/greenhenge-viewer-test.cpp',
    'tools/campaign_kind5_trace.py', 'tools/campaign_kind5_world.py',
    'tools/prepare-greenhenge-viewer.py', 'tools/test-greenhenge-viewer.py',
    'reconstruction/creature-ai/owner_campaign_interaction.cpp',
    'reconstruction/creature-ai/owner_campaign_general_queue.cpp',
    'reconstruction/creature-ai/regional_navigation.cpp',
    'renderer/scenes/scene_renderer.cpp',
)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def test(build, original, terrain, out, driver):
    with local_evidence(ROOT, verify_archives=False):
        trace = read_bytes(TRACE)
        headless_checkpoint = read_bytes(CHECKPOINT)
    rows = decode(trace)
    _, candidate, install, complete = match(rows, 'Regus', 'CP1 Unicorn2')
    poses = movement_rows(rows, install, complete)
    binary = build / 'greenhenge-viewer-test'
    assets = original / 'working/game-nocd'
    checkpoint = out / 'regus.mnw'
    rejected = out / 'invalid.mnw'
    rejected.write_bytes(b'truncated campaign checkpoint')

    def run(mode, *args):
        return json.loads(subprocess.check_output(
            [binary, mode, assets, terrain, checkpoint, *args], timeout=90, text=True))

    # Closing the saving process and observing its exit precedes starting the loader.
    saved = run('save')
    checkpoint_bytes = checkpoint.read_bytes()
    require(checkpoint_bytes == headless_checkpoint, 'Viewer Save differs from the headless campaign checkpoint')
    loaded = run('load', rejected)
    control = run('control')
    require(saved['installation'] == control['installation']
            and saved['pre_save_frames'] == control['pre_save_frames'],
            'Two fresh planner runs did not select and move Regus identically')
    require(saved['regional_cost'] == control['regional_cost'] == candidate['path_cost']
            and saved['moves_issued'] == control['moves_issued'] == 1
            and loaded['moves_issued'] == 0 and loaded['regional_cost'] == -1,
            'Planner output or loaded Move count differs from the captured command')
    frames = loaded['frames']
    frames[0]['status'] = frames[0]['status'].removeprefix('Loaded · ')
    require(frames[0] == saved['frames'][0], 'Fresh-window Load changed the saved pose')
    require(frames == control['frames'], 'Loaded continuation diverges from uninterrupted viewer')
    require(loaded['invalid_save_rejected'], 'Truncated save was not rejected safely')
    require(len({state['pixels_sha256'] for state in frames}) > 10 and
            saved['initial']['pixels_sha256'] != frames[0]['pixels_sha256'],
            'The visible pose failed to move')
    require('direct rendering: Yes' in driver and 'Accelerated: yes' in driver and
            all('Apple M1' in arm['renderer'] and arm['renderer'] in driver
                for arm in (saved, loaded, control)), 'Viewer and display must use the same Apple M1 renderer')
    for frame, pose in zip(saved['pre_save_frames'][:-1] + frames,
                           (p for p in poses if p['tick'] > install['tick']), strict=True):
        x, y, z = (pose['actor_' + axis] for axis in 'xyz')
        action = 'arrived at' if pose['tick'] == complete['tick'] else 'at'
        require(frame['status'] == f"Tick {pose['tick']} · Regus {action} ({x}, {y}, {z})",
                'Viewer tick or coarse cell differs from original trace')
    return dict(success=True, save_tick=33, arrival_tick=complete['tick'],
                arrival_cell=[complete['actor_' + axis] for axis in 'xyz'],
                completion_count=sum('arrived' in frame['status'] for frame in frames),
                reissued_moves=loaded['moves_issued'], fresh_process=True, invalid_save_rejected=True,
                planner=dict(install_tick=install['tick'], event=install['event'], actor=install['actor'],
                             destination=[candidate[axis] for axis in 'xyz'], duration=candidate['duration'],
                             regional_cost=saved['regional_cost'], original_moves=saved['moves_issued'],
                             load_ran_planner=loaded['regional_cost'] >= 0, initial=saved['initial'],
                             installation=saved['installation'], pre_save_frames=saved['pre_save_frames']),
                checkpoint_sha256=sha256(checkpoint_bytes).hexdigest(),
                identical_frames=len(frames), frames=frames, before_save=saved['frames'][0],
                original_trace=dict(path=TRACE.relative_to(ROOT).as_posix(), sha256=sha256(trace).hexdigest()),
                checkpoint=dict(path=CHECKPOINT.relative_to(ROOT).as_posix(),
                                sha256=sha256(headless_checkpoint).hexdigest()),
                terrain_sha256=sha256(terrain.read_bytes()).hexdigest(),
                planner_input_sha256=sha256(terrain.with_name(terrain.name + '.planner').read_bytes()).hexdigest(),
                viewport=[768, 432], display=[1440, 1000], renderer=saved['renderer'], glxinfo=driver,
                input='QtTest mouse clicks on visible viewer controls and keyboard input to Qt file dialogs')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('--original-root', type=Path, default=ROOT)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--terrain', type=Path, required=True)
    parser.add_argument('--glxinfo', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    original, out = args.original_root.resolve(), args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    verify = [original / 'tools/original-manifest.sh', 'verify']
    implementation = [
        *(ROOT / 'apps/scene-session').glob('greenhenge_viewer.*'),
        *(ROOT / 'apps/world-sandbox').glob('greenhenge_*.*'),
    ]
    report = dict(schema=1, success=False, original_game_executed=False,
                  sources={path.relative_to(ROOT).as_posix(): sha256(path.read_bytes()).hexdigest()
                           for path in sorted([*(ROOT / name for name in SOURCES), *implementation])})
    try:
        subprocess.run(verify, cwd=original, check=True)
        with TemporaryDirectory(prefix='greenhenge-', dir=out) as scratch:
            report.update(test(args.build.resolve(), original, args.terrain.resolve(),
                               Path(scratch), args.glxinfo.read_text()))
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
