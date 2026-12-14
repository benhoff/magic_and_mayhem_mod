#!/usr/bin/env python3
"""Exercise ordinary native Redcap input, movement and checkpoints on installed Plains."""
import argparse
import hashlib
from importlib.util import module_from_spec, spec_from_file_location
import json
import os
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
REALM = 'Realms/Celtic/Plains'
MAP = REALM + '/CPsec01.map'
CROP = (14, 30, 9, 9)
START, PASSAGE, GOAL, RETREAT = (3, 4, 4), (4, 4, 4), (5, 4, 4), (2, 4, 4)


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def click(point, button):
    return dict(op='mouse', x=point[0], y=point[1], button=button)


def capture(name):
    return dict(op='capture', name=name)


def steps(count):
    return dict(op='steps', count=count)


def button(name):
    return dict(op='button', button=name)


def pixel_targets(frame, sprites, decoder):
    actors, ground = {}, {}
    for draw in frame['queue']:
        creature = draw['creature']
        ox, oy, opaque = decoder.frame(sprites[int(creature)], draw['frame'])
        identity = draw.get('slot') if creature else None
        cell = tuple(draw['cell']) if 'cell' in draw else None
        for u, v, _ in opaque:
            x, y = u + draw['x'] - ox, v + draw['y'] - oy
            if 0 <= x < 512 and 0 <= y < 256:
                actors[x, y] = identity
                if not creature:
                    ground[x, y] = cell
    return actors, ground


def pixel(ownership, value):
    candidates = [p for p, target in ownership.items() if target == value]
    assert candidates, ('terrain or actor has no visible pixels', value)
    return candidates[len(candidates) // 2]


def state_rows(report):
    return [{k: v for k, v in row.items() if k != 'elapsed_us'} for row in report['ticks']]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('build', type=Path)
    parser.add_argument('installation', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--inside-xvfb', action='store_true', help=argparse.SUPPRESS)
    arg = parser.parse_args()
    if not arg.inside_xvfb:
        subprocess.run(['xvfb-run', '-a', sys.executable, '-B', __file__, *sys.argv[1:], '--inside-xvfb'],
                       check=True, timeout=240)
        return
    build, assets, out = (p.resolve() for p in (arg.build, arg.installation, arg.output))
    main_checkout = Path(subprocess.check_output(
        ['git', '-C', ROOT, 'rev-parse', '--path-format=absolute', '--git-common-dir'], text=True).strip()).parent
    out.mkdir(parents=True, exist_ok=False)
    env = dict(os.environ, QT_QPA_PLATFORM='xcb', LIBGL_ALWAYS_SOFTWARE='1')

    def run(*args, expected=0):
        result = subprocess.run(list(map(str, args)), cwd=ROOT, env=env, capture_output=True, text=True, timeout=90)
        assert result.returncode == expected, (args, result.returncode, result.stdout[-3000:], result.stderr[-3000:])
        assert 'runtime error:' not in result.stderr and 'ERROR: AddressSanitizer' not in result.stderr
        return result.stdout

    def check_manifest():
        return run(main_checkout / 'tools/original-manifest.sh', 'verify').strip()

    manifest_before = check_manifest()
    try:
        names = [MAP, REALM + '/Terrain.ttd', REALM + '/Terrain.spr', 'CFG/Encrypted/creature.cfg',
                 'Creatures/redcap.ani', 'Creatures/RedCap.spr']
        pinned = {name: digest(assets / name) for name in names}
        sprite_pair = [{'sprite': (assets / names[i]).read_bytes(), 'frames': {}} for i in (2, 5)]
        spec = spec_from_file_location('terrain_pixels', ROOT / 'tools/test-terrain-preview.py')
        decoder = module_from_spec(spec)
        spec.loader.exec_module(decoder)
        exporter = build / 'mnm-map-navigation-export'
        preview = build / 'mnm-world-scene-preview'
        window = build / 'world-scene-window-test'
        inspector = build / 'world/mnm-world-sandbox'
        crop = out / 'plains'
        initial = crop.with_suffix('.mnms')
        description = json.loads(run(exporter, '--native-routing', assets, MAP, REALM, *CROP, crop, 10, *START))
        assert description['native_routing'] and description['creature_profile']['type'] == 10
        standing = set(map(tuple, description['standing']))
        assert all(p in standing for p in (START, PASSAGE, GOAL, RETREAT))
        assert (4, 3, 4) not in standing and (4, 5, 4) not in standing
        assert initial.read_bytes()[8:12] == b'\x09\x00\x00\x00'
        shared = ['--root', assets, '--realm', REALM, '--terrain-map', crop.with_suffix('.geometry')]
        options = [*shared, '--native-routing']

        def read(name):
            return json.loads(Path(name).read_text())

        def launch(name, start, actions):
            script = out / f'{name}.json'
            script.write_text(json.dumps(actions) + '\n')
            folder = out / name
            run(window, '--checkpoint', start, *options, '--window-script', script, '--window-output', folder)
            trace = read(folder / 'window-report.json')
            assert trace['all_match'] and read(folder / 'lifecycle.json')['closed_on_application_quit']
            assert trace['ticks'] and all(row['work'] <= 53 for row in trace['ticks'])
            return folder, trace

        def inspect(file):
            return json.loads(run(inspector, 'inspect-json', file))['entities']

        baseline = out / 'baseline'
        run(preview, '--checkpoint', initial, *options, '--output', baseline)
        run(preview, '--checkpoint', initial, *shared, '--output', out / 'wrong-mode', expected=1)
        assert not list(out.glob('wrong-mode*'))
        actor_pixels, cells = pixel_targets(read(baseline.with_suffix('.json'))['frames'][0], sprite_pair, decoder)
        select, order = click(pixel(actor_pixels, 0), 'left'), click(pixel(cells, GOAL), 'right')

        paced, live = launch('paced', initial, [select, dict(op='run', count=56, before=[order]), capture('arrived')])
        assert len(live['inputs']) == 1 and live['inputs'][0]['destination'] == list(GOAL)
        queued = live['inputs'][0]
        rows = live['ticks']
        entered = next(row for row in rows if row['actor']['position'] != list(START))
        moved = next(row for row in rows if row['actor']['fine'] != rows[0]['actor']['fine'])
        arrived = next(row for row in rows if row['actor']['action'] == 3)
        assert arrived['actor']['position'] == list(GOAL)
        assert any(row['actor']['position'] == list(PASSAGE) for row in rows)
        assert entered['actor']['fine'][2] != rows[0]['actor']['fine'][2]
        assert any(row['actor']['animated'] for row in rows)
        assert max(row['work'] for row in rows) > 0

        checkpoint, warm = launch('save-moving', initial, [
            select, order, steps(2), dict(op='save', name='moving'), capture('mid'), steps(54), capture('arrived')])
        moving = checkpoint / 'moving.mnms'
        current = inspect(moving)[0]
        assert current['action'] == 2 and 'animation' in current and 'fine' in current
        cold, restored = launch('cold-moving', moving, [steps(54), capture('arrived')])
        assert state_rows(live) == state_rows(warm)
        assert state_rows(warm)[2:] == state_rows(restored)
        for filename in ('arrived.mnw', 'arrived.565', 'arrived.json'):
            assert (paced / filename).read_bytes() == (checkpoint / filename).read_bytes() == (cold / filename).read_bytes()

        blocked, waiting = launch('blocker', initial, [
            select, order, steps(1), capture('planned'), click(pixel(cells, PASSAGE), 'left'),
            button('spawnCreature'), capture('blocker'), steps(5), capture('waiting')])
        planned = inspect(blocked / 'planned.mnw')[0]
        assert planned['action'] == 2 and planned['route'][0][:3] == list(PASSAGE)
        pending = inspect(blocked / 'waiting.mnw')
        assert [actor['position'] for actor in pending] == [list(START), list(PASSAGE)]
        assert sum(row['waits'] for row in waiting['ticks']) == 5
        actor_pixels, cells = pixel_targets(read(blocked / 'waiting.json'), sprite_pair, decoder)
        stop, interrupted = launch('interrupt', blocked / 'waiting.mnw', [
            click(pixel(actor_pixels, 0), 'left'), button('queueStop'), steps(1), capture('stopped'),
            click(pixel(cells, GOAL), 'right'), steps(1), capture('reissued'),
            click(pixel(cells, RETREAT), 'right'), steps(32), capture('replacement')])
        assert inspect(stop / 'stopped.mnw')[0]['action'] == 6
        reissued = inspect(stop / 'reissued.mnw')[0]
        assert reissued['action'] == 2 and reissued['destination'] == list(GOAL)
        replacement = inspect(stop / 'replacement.mnw')[0]
        assert replacement['action'] == 3 and replacement['position'] == list(RETREAT)
        assert [r['destination'] for r in interrupted['inputs']] == [list(GOAL), list(RETREAT)]
        result = dict(success=True, installed_inputs=pinned, crop=CROP, start=START, passage=PASSAGE,
                      goal=GOAL, replacement=RETREAT, initial_tick=queued['tick'],
                      command_to_fine_displacement_ticks=moved['tick'] - queued['tick'],
                      command_to_fine_displacement_us=moved['elapsed_us'] - queued['elapsed_us'],
                      command_to_first_cell_ticks=entered['tick'] - queued['tick'],
                      command_to_first_cell_us=entered['elapsed_us'] - queued['elapsed_us'],
                      arrival_ticks=arrived['tick'] - queued['tick'],
                      arrival_us=arrived['elapsed_us'] - queued['elapsed_us'],
                      start_height=rows[0]['actor']['fine'][2], first_cell_height=entered['actor']['fine'][2],
                      planner_work=[row['work'] for row in rows],
                      blocker_waits=sum(row['waits'] for row in waiting['ticks']),
                      stop=True, replacement_arrived=True, byte_identical_moving_resume=True,
                      render_identical_moving_resume=True, wrong_mode_refused=True,
                      checkpoint_version=9, playback_hz=10,
                      frozen_sha256=digest(crop.with_suffix('.frozen')),
                      geometry_sha256=digest(crop.with_suffix('.geometry')),
                      final_checkpoint_sha256=digest(paced / 'arrived.mnw'))
        assert all(digest(assets / name) == sha for name, sha in pinned.items())
    finally:
        manifest_after = check_manifest()
    result['verified_original_manifest'] = manifest_before == manifest_after
    assert result['verified_original_manifest']
    print(json.dumps(result))


if __name__ == '__main__':
    main()
