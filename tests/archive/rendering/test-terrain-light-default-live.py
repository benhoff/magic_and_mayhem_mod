#!/usr/bin/env python3
"""Exercise the public ARM64 lighting default in a private original-game session."""

import argparse
import hashlib
import io
import json
import mmap
import os
from pathlib import Path
import runpy
import shutil
import signal
import sqlite3
import struct
import subprocess
import sys
import time
import zipfile

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from coverage_evidence import write_report
from engine_cadence import decode, distribution
from menu_save_store import stage as initialize_save_store
from terrain_light_session import (DELTA_STATS, DELTA_STATS_OFFSET, DIALOGUE_LOG, DIALOGUE_ROW,
                                   SHADOW_ENV, SHADOW_JOURNAL, SHADOW_OFFSET, SHADOW_ROW,
                                   SHADOW_RESULTS, STATS, publication_observations)

CHECKED_PUBLICATIONS = frozenset(SHADOW_RESULTS[3:])
DIALOGUE_ACQUISITIONS = frozenset(SHADOW_RESULTS[5:])


def await_opening_illumination(arguments):
    # Keep the first Save early. Resume normal play after Save and after Load
    # until an actual tick-100 acquisition has sampled the original stamp.
    output = Path(arguments[arguments.index('--output')+1]).name
    if output == 'storage-input-0.json':
        return
    channel = Path(arguments[arguments.index('--input-channel')+1]).parent/'terrain-light-session/channel.bin'
    assert channel.resolve().is_relative_to(ROOT/'working/experiments/menu-observer')
    deadline = time.monotonic()+35
    with channel.open('rb') as stream, mmap.mmap(stream.fileno(),0,access=mmap.ACCESS_READ) as mapping:
        while time.monotonic()<deadline:
            shadow = publication_observations(mapping)
            generation = max((row['lighting_generation'] for row in shadow['acquisitions']),default=0)
            events = {e['worker_sequence'] for e in shadow['dialogue_stamps']
                      if e['lighting_generation']==generation and e['tick']==100}
            witnesses = [r for r in shadow['acquisitions']
                         if r['lighting_generation']==generation and r['tick']==100
                         and r['worker_sequence'] in events and r['outcome'] in CHECKED_PUBLICATIONS]
            if witnesses:
                return
            time.sleep(.1)
    raise RuntimeError('Opening illumination was not acquired in the active lighting generation')


def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def load(path):
    return json.loads(path.read_bytes())


def prepare_shim(arguments):
    if os.environ.get('MNM_TERRAIN_TRIAL_ARM') == 'automatic':
        helpers = runpy.run_path(str(ROOT / 'tests/test-native-terrain-default.py'))
        helpers['python_shim'](arguments)
        return
    if arguments and arguments[0] == str(ROOT / 'tools/prepare-menu-observer.py'):
        helpers = runpy.run_path(str(ROOT / 'tests/test-native-terrain-default.py'))
        helpers['prepare_with_jpeg_cache'](arguments)
        return
    if (arguments and arguments[0] == str(ROOT/'tools/menu-storage-input.py') and
            os.environ.get('MNM_LIGHT_DIALOGUE_WITNESS')=='1' and
            arguments[arguments.index('--mode')+1]=='mini'):
        await_opening_illumination(arguments)
    if (arguments and arguments[0] == str(ROOT / 'tools/menu-storage-input.py') and
            os.environ.get('MNM_LIGHTING_ROLLOUT_PACING') == '1' and
            '--mode' in arguments and arguments[arguments.index('--mode') + 1] == 'mini'):
        # Both arms spend the same additional time in the loaded battle before
        # the existing physical Mini input. The Qt and game threads keep running.
        time.sleep(20)
    os.execv(sys.executable, [sys.executable, *arguments])


def stats(channel):
    return dict(zip(STATS, struct.unpack_from('<17I', channel, 56)))


def lighting_state(channel):
    phase, sequence = struct.unpack_from('<I12xI', channel, 16)
    before = stats(channel)
    fields = dict(zip(DELTA_STATS, struct.unpack_from('<6Q', channel, DELTA_STATS_OFFSET)))
    base, generation = struct.unpack_from('<I4xI', channel, 128 + 116)
    shape = struct.unpack_from('<4I', channel, 128 + 32)
    caller, = struct.unpack_from('<I', channel, 128 + 108)
    if phase != 0 or struct.unpack_from('<I12xI', channel, 16) != (phase, sequence):
        return None
    return dict(sequence=sequence, stats=before, traffic=fields, base=base,
                generation=generation, shape=shape, caller=caller)


def wait_session(output, process, expected, case):
    deadline = time.monotonic() + 280
    experiment, channel, previous, loss = None, None, None, None
    milestones = []
    try:
        while time.monotonic() < deadline and process.poll() is None:
            if experiment is None:
                journals = list((output / 'owner/sessions').glob('*.json'))
                if len(journals) == 1:
                    experiment = Path(load(journals[0])['session'])
                    assert experiment.parent == ROOT / 'working/experiments/menu-observer'
                    (output / 'session-path.txt').write_text(str(experiment) + '\n')
            if experiment is not None and channel is None:
                with (experiment / 'terrain-light-session/channel.bin').open('rb') as stream:
                    channel = mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ)
                assert channel[:8] == f'MNMLS00{expected}'.encode()
            if channel is not None and expected == 2:
                sample = lighting_state(channel)
                if sample and sample['sequence'] and (previous is None or sample['sequence'] != previous['sequence']):
                    if previous is None or sample['generation'] != previous['generation'] or sample['caller'] == 0x472201:
                        milestones.append(sample)
                    previous = sample
            if channel is not None and case == 'loss' and loss is None and stats(channel)['applied'] >= 16:
                with sqlite3.connect(experiment / 'terrain-light-session/outcome.sqlite3') as db:
                    pid, start = db.execute("SELECT pid,start_ticks FROM lifecycle WHERE phase='started'").fetchone()
                identity = Path('/proc', str(pid), 'stat').read_text().rsplit(') ', 1)[1].split()
                assert int(identity[19]) == start
                assert Path('/proc', str(pid), 'exe').resolve() == experiment / 'lighting-build/mnm-terrain-light-session'
                loss = stats(channel)
                os.kill(pid, signal.SIGKILL)
            time.sleep(.003 if channel is not None else .05)
        if process.poll() is None:
            raise RuntimeError('Private player did not finish before the test deadline')
        if experiment is None or channel is None:
            raise RuntimeError('No owned lighting session was admitted')
        return experiment, milestones, loss
    finally:
        if channel is not None:
            channel.close()


def cadence(path):
    frequency, rows = decode(path)
    ticks = []
    for row in rows:
        if row[1] == 3 and row[10] == 0:
            ticks.append((row[5], row[3] | row[4] << 32))
    intervals = {b[0]: (b[1] - a[1]) * 1000 / frequency
                 for a, b in zip(ticks, ticks[1:]) if b[0] == a[0] + 1}
    # Keep data from the settled part of the loaded World.
    return dict(distribution=distribution(list(intervals.values())[12:]), intervals_ms=intervals,
                trace_sha256=digest(path))


def validate(output, experiment, case, exit_code, milestones, lost, fixture_digest, require_dialogue):
    version = 1 if case == 'dense' else 2
    manifest = load(experiment / 'manifest.json')
    lighting = manifest['terrain_light_session']
    assert lighting['protocol'] == version
    assert lighting['mode'] == 'native' and lighting['capture'] == 'none'
    assert all(digest(ROOT / source) == sha for source, sha in lighting['sources'].items())
    with sqlite3.connect(experiment / 'terrain-light-session/outcome.sqlite3') as db:
        outcome = json.loads(db.execute('SELECT payload FROM results').fetchone()[0])
        pid, start = db.execute("SELECT pid,start_ticks FROM lifecycle WHERE phase='started'").fetchone()
    proc_stat = Path('/proc', str(pid), 'stat')
    assert not proc_stat.exists() or int(proc_stat.read_text().rsplit(') ', 1)[1].split()[19]) != start
    original = load(experiment / 'original-process-result.json')
    resident = load(experiment / 'resident-world-report.json')
    assert original['original_exit_code'] == 0 and resident['normal_quit_retired'] and not resident['error']
    assert int(resident['verified_returns']) == int(resident['imports']) == int(resident['completed']) > 16
    result = outcome['statistics']
    if case == 'loss':
        assert exit_code != 0 and lost and not outcome['success']
        assert outcome['worker_exited_early'] and result['disabled'] and result['fallback'] >= 16
        assert lost['applied'] <= result['applied'] <= lost['applied'] + 1
    else:
        assert exit_code == 0 and outcome['success']
        assert result['calls'] == result['applied'] == result['processed'] > 16
        assert result['fallback'] == result['refused'] == result['rejected'] == 0
    flow = load(output / 'flow.json')
    if case != 'loss':
        assert flow['success']
        if case != 'reset':
            assert flow['normal_quit']
    if case == 'reload':
        assert any(item.get('action') == 'saveGameSave' for item in flow['states'])
        assert any(item.get('action') == 'loadGameLoad' for item in flow['states'])
        assert outcome['traffic']['seeds'] >= 2
        initial = milestones[0]
        reload = [item for item in milestones if item['caller'] == 0x472201 and item['shape'] == initial['shape']
                  and item['base'] == 0 and item['generation'] > initial['generation']]
        assert reload and result['applied'] >= reload[0]['sequence'] + 8
    publication = outcome.get('publication_shadow')
    shared = None
    if lighting.get('publication_shadow'):
        helpers = runpy.run_path(str(ROOT / 'tests/test-native-terrain-default.py'))
        shared = helpers['shared_light_stats'](experiment / helpers['LIGHT_NAME'])
        assert publication and publication['count'] > 16 and publication['dropped'] == 0
        eligible = [row for row in publication['acquisitions']
                    if row['outcome'] in CHECKED_PUBLICATIONS and row['publication_serial']]
        assert {row['consumer'] for row in eligible} == {'world', 'minimap'}
        if case == 'reload':
            for consumer in ('world', 'minimap'):
                identities = {row['lighting_generation'] for row in eligible if row['consumer'] == consumer}
                assert {initial['generation'], reload[0]['generation']} <= identities
        if require_dialogue:
            assert not publication['dialogue_dropped']
            witnessed = [row for row in eligible if row['outcome'] in DIALOGUE_ACQUISITIONS and row['tick']==100]
            assert {row['lighting_generation'] for row in witnessed} == {initial['generation'],reload[0]['generation']}
            assert {row['consumer'] for row in witnessed} == {'world','minimap'}
            assert any(row['outcome']=='dialogue_recovered' for row in witnessed)
            assert not publication['totals']['dialogue_different'] and not publication['totals']['different']
    edit = None
    if case == 'reset':
        cell, old, new, tick = struct.unpack('<4I', (experiment / 'terrain-edit.bin').read_bytes())
        assert old and not new and tick >= 2
        updates = (experiment / 'terrain-handoff/native.log').read_text().splitlines()
        assert any(row['kind'] == 6 and row['revision'] > 0 and row['tick'] >= tick
                   for line in updates if line.startswith('{') for row in [json.loads(line)])
        assert any(row['tick'] >= tick and row['outcome'] in CHECKED_PUBLICATIONS
                   for row in publication['acquisitions'])
        edit = dict(cell=cell, old=old, new=new, tick=tick)
    if fixture_digest:
        assert flow['saved_sha256'] == fixture_digest
    metrics = cadence(experiment / 'engine-cadence.bin') if case in ('dense', 'delta') else None
    if metrics:
        assert metrics['distribution'] and metrics['distribution']['samples'] >= 32
    return dict(success=True, case=case, protocol=version, exit_code=exit_code, outcome=outcome,
                shared_light=shared, terrain_edit=edit,
                verified_worlds=int(resident['verified_returns']), original=original, flow=flow,
                generations=milestones, worker_loss_before=lost, cadence=metrics,
                lighting_sources=lighting['sources'], fixture_sha256=fixture_digest,
                dll_sha256=lighting['dll_sha256'], worker_sha256=lighting['worker_sha256'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--prefix', type=Path, required=True)
    parser.add_argument('--prefix-template', type=Path)
    parser.add_argument('--jpeg-cache', type=Path, required=True)
    parser.add_argument('--fixture', type=Path, required=True)
    parser.add_argument('--fixture-game', type=Path, required=True)
    parser.add_argument('--storage-policy', type=Path, required=True)
    parser.add_argument('--case', choices=('reload', 'loss', 'reset', 'dense', 'delta'), required=True)
    parser.add_argument('--publication-shadow', action='store_true')
    parser.add_argument('--require-dialogue-shadow', action='store_true',
                        help='Exercise the stock tick-100 Hermes event before and after Save/Load')
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    if (args.case == 'reset' and not args.publication_shadow) or (args.case == 'dense' and args.publication_shadow):
        parser.error('The reset case requires publication shadow, which requires V2 lighting')
    if args.require_dialogue_shadow and (args.case!='reload' or not args.publication_shadow):
        parser.error('--require-dialogue-shadow requires the Save/Load shadow case')
    output, prefix = args.output.resolve(), args.prefix.resolve()
    assert output.is_relative_to(ROOT / 'working') and prefix.is_relative_to(ROOT / 'working')
    assert args.report.startswith('research/runtime/') and not (ROOT / args.report).exists()
    output.mkdir(parents=True)
    shim = output / 'shim'
    shim.mkdir()
    command = shim / 'python3'
    command.write_text(f'#!{sys.executable}\nimport runpy,sys\n'
                       f"runpy.run_path({str(Path(__file__).resolve())!r})['prepare_shim'](sys.argv[1:])\n")
    command.chmod(0o700)
    saves = output / 'saves'
    initialize_save_store(output / 'empty-game', saves)
    fixture_digest = None
    name = 'lighting-rollout'
    if args.case in ('dense', 'delta'):
        fixture_digest = digest(args.fixture)
        name = args.fixture.stem
        for suffix in ('', '.mnm', '.mnt'):
            source = Path(str(args.fixture) + suffix)
            shutil.copyfile(source, saves / source.name)
    environment = {key: value for key, value in os.environ.items() if not key.startswith(('MNM_', 'WINE'))}
    environment.update(PATH=str(shim) + os.pathsep + environment['PATH'],
                       XDG_CONFIG_HOME=str(output / 'config'), QT_QPA_PLATFORM='xcb',
                       LIBGL_ALWAYS_SOFTWARE='1', GALLIUM_DRIVER='llvmpipe', LP_NUM_THREADS='4',
                       QT_XCB_GL_INTEGRATION='xcb_glx', WINEDEBUG='-all', PYTHONDONTWRITEBYTECODE='1',
                       MNM_QT_BUILD_TYPE='Release', MNM_CACHE_ADAPTERS='1',
                       MNM_CAMPAIGN_SMOKE_TEST='1', MNM_CAMPAIGN_STORAGE='1',
                       MNM_CAMPAIGN_DIFFICULTY='1', MNM_CAMPAIGN_NORMAL_QUIT='1',
                       MNM_CAMPAIGN_STORAGE_NAME=name, MNM_CAMPAIGN_TIMEOUT_MS='150000',
                       MNM_ACCEPTANCE_SKIP_INTROS='1', MNM_MENU_SAVE_STORE=str(saves),
                       MNM_NO_ROUTE_SCREENSHOTS='1', MNM_PERFORMANCE_RECORDING='0',
                       MNM_RENDER_SESSION_ARCHIVE='0', MNM_TERRAIN_TRIAL_JPEG_CACHE=str(args.jpeg_cache.resolve()),
                       MNM_WORKING_STORAGE_POLICY=str(args.storage_policy.resolve()))
    if args.publication_shadow:
        environment.update({SHADOW_ENV: '1', 'MNM_TERRAIN_LIGHT_DELTA': '1'})
    if args.require_dialogue_shadow:
        environment['MNM_LIGHT_DIALOGUE_WITNESS']='1'
    if args.case == 'reset':
        environment.update(MNM_TERRAIN_TRIAL_ARM='automatic', MNM_TERRAIN_TRIAL_PYTHON=sys.executable)
    if args.case == 'reset' or (args.case == 'loss' and not args.publication_shadow):
        environment.pop('MNM_CAMPAIGN_SMOKE_TEST')
        environment.update(MNM_LIVE_MENU_TEST_QT_JOURNEY='1')
    if args.case in ('dense', 'delta'):
        environment.update(MNM_CAMPAIGN_STORAGE_RESTART='1', MNM_ENGINE_CADENCE_TRACE='1',
                           MNM_LIGHTING_ROLLOUT_PACING='1', MNM_MENU_GAME_SOURCE=str(args.fixture_game.resolve()))
    if args.case == 'dense':
        environment['MNM_TERRAIN_LIGHT_DELTA'] = '0'
    command = [sys.executable, '-B', str(ROOT / 'tools/run-native-game.py'), '--prefix', str(prefix)]
    if args.prefix_template:
        command.extend(['--prefix-template', str(args.prefix_template.resolve())])
    command.extend(['--output-owner', str(output / 'owner'), '--',
                    '--skip-movies', '--no-native-music', '--live-menu-test', str(output / 'flow.json')])
    result, experiment = dict(success=False, case=args.case), None
    events, lost = [], None
    original_check = ROOT / 'tools/original-manifest.sh'
    subprocess.run([original_check, 'verify'], check=True)
    try:
        with (output / 'launch.log').open('xb') as log:
            process = subprocess.Popen(command, cwd=ROOT, env=environment, stdout=log,
                                       stderr=subprocess.STDOUT, start_new_session=True)
            try:
                experiment, events, lost = wait_session(output, process, 1 if args.case == 'dense' else 2, args.case)
                result = validate(output, experiment, args.case, process.wait(timeout=10), events, lost, fixture_digest,
                                  args.require_dialogue_shadow)
            finally:
                if process.poll() is None:
                    os.killpg(process.pid, signal.SIGTERM)
                    try:
                        process.wait(timeout=15)
                    except subprocess.TimeoutExpired:
                        os.killpg(process.pid, signal.SIGKILL)
                        process.wait(timeout=10)
    except Exception as error:
        result.update(error=repr(error), generations=events, worker_loss_before=lost)
    finally:
        subprocess.run([original_check, 'verify'], check=True)
    result['original_manifest_verified_before_after'] = True
    paths = {'launch.log': output / 'launch.log', 'flow.json': output / 'flow.json'}
    ocr = shutil.which('tesseract')
    if ocr and Path(ocr).resolve().is_relative_to(ROOT / 'working'):
        paths['harness/tesseract'] = Path(ocr)
    if fixture_digest:
        paths['fixture/CelticScript1.CFG'] = args.fixture_game / 'Realms/Celtic/CelticScript1.CFG'
    if experiment is None and (output / 'session-path.txt').is_file():
        experiment = Path((output / 'session-path.txt').read_text().strip())
    if experiment is not None:
        for name in ('manifest.json', 'events.bin', 'original-process-result.json', 'resident-world-report.json',
                     'terrain-light-session/outcome.sqlite3', 'terrain-light-session/worker.log', 'engine-cadence.bin',
                     'terrain-edit.bin', 'terrain-handoff/native.log'):
            paths[name] = experiment / name
        with (experiment / 'terrain-light-session/channel.bin').open('rb') as stream:
            (output / 'lighting-header.bin').write_bytes(stream.read(128))
            stream.seek(DELTA_STATS_OFFSET)
            (output / 'lighting-counters.bin').write_bytes(stream.read(48))
            if args.publication_shadow:
                stream.seek(SHADOW_OFFSET)
                header = stream.read(64)
                count, = struct.unpack_from('<I', header, 36)
                stream.seek(SHADOW_JOURNAL)
                (output / 'publication-shadow.bin').write_bytes(header + stream.read(count * SHADOW_ROW.size))
                paths['publication-shadow.bin'] = output / 'publication-shadow.bin'
                dialogue_count, = struct.unpack_from('<I', header, 48)
                stream.seek(DIALOGUE_LOG)
                (output / 'publication-dialogue.bin').write_bytes(stream.read(dialogue_count * DIALOGUE_ROW.size))
                paths['publication-dialogue.bin'] = output / 'publication-dialogue.bin'
        paths.update({key: output / key for key in ('lighting-header.bin', 'lighting-counters.bin')})
        save_root = experiment / 'game/Save'
        paths.update({f'game-saves/{p.relative_to(save_root)}': p for p in save_root.rglob('*.sav*') if p.is_file()})
    paths.update({f'saves/{p.name}': p for p in saves.glob('*.sav*')})
    blob = io.BytesIO()
    with zipfile.ZipFile(blob, 'w', compression=zipfile.ZIP_DEFLATED) as archive:
        for name, path in paths.items():
            if path.is_file():
                archive.write(path, name)
    data = blob.getvalue()
    raw_path = args.report.removesuffix('.json') + '-inputs.bin'
    write_report(ROOT, raw_path, data)
    result['archive'] = dict(record=raw_path, sha256=hashlib.sha256(data).hexdigest())
    names = ('tests/test-terrain-light-default-live.py', 'tests/test-native-terrain-default.py',
             'tools/run-native-game.py', 'apps/qt-shell/campaign_storage_test.cpp', 'tools/engine_cadence.py')
    if args.publication_shadow:
        names += ('runtime/terrain-handoff/observer.c', 'runtime/terrain-handoff/published_light.h',
                  'runtime/terrain-handoff/light_publication_shadow.h', 'tools/prepare-menu-observer.py',
                  'runtime/terrain-handoff/world_snapshot.h', 'tools/minimap_host_launch.py',
                  'tools/live_terrain_handoff.py', 'tests/live-terrain-edit-driver.c')
    result['sources'] = dict(result.get('lighting_sources', {})) | {name: digest(ROOT / name) for name in names}
    export = (json.dumps(result, indent=2, sort_keys=True) + '\n').encode()
    write_report(ROOT, args.report, export)
    print(json.dumps({key: result[key] for key in ('success', 'case', 'protocol', 'verified_worlds', 'error') if key in result}))
    return 0 if result['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
