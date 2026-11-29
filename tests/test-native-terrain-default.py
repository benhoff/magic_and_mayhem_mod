#!/usr/bin/env python3
"""Run the resident Quick Battle with automatic, off, or unavailable direct terrain."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import live_terrain_handoff as terrain


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load(path):
    return json.loads(path.read_bytes())


def experiment(path):
    assert path.is_dir() and not path.is_symlink()
    assert path.parent == ROOT/'working/experiments/menu-observer'
    return path


def add_edit_fixture(root):
    game = root/'game'
    metadata = load(root/'manifest.json')
    path = game/'Chaos.exe'
    assert metadata['resident_world'] and digest(path) == metadata['staged_sha256']
    original_stage = path.read_bytes()
    driver = game/'TerrainEditDriver.dll'
    assert not driver.exists() and not driver.is_symlink()
    obj = root/'terrain-edit-fixture.obj'
    subprocess.run(['clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding',
                    '-fno-builtin', '-fno-stack-protector', '-mno-sse', '-mno-mmx',
                    '-Wall', '-Wextra', '-Werror', '-c', ROOT/'tests/live-terrain-edit-driver.c',
                    '-o', obj], check=True)
    subprocess.run(['lld-link', '/dll', '/machine:x86', '/entry:DllMain@12', '/nodefaultlib',
                    '/safeseh:no', '/timestamp:0', '/export:TerrainEditDriverAnchor',
                    f'/out:{driver}', obj, root/'terrain-handoff/kernel32.lib'], check=True)
    patched = terrain.module('prepare-shadow-experiment.py').add_import(
        original_stage, driver.name, 'TerrainEditDriverAnchor', b'.mntest')
    pe, = struct.unpack_from('<I', original_stage, 60)
    count, = struct.unpack_from('<H', original_stage, pe+6)
    sections = pe+24+struct.unpack_from('<H', original_stage, pe+20)[0]
    for index in range(count):
        size, offset = struct.unpack_from('<II', original_stage, sections+40*index+16)
        assert original_stage[offset:offset+size] == patched[offset:offset+size]
    prior = metadata['staged_sha256']
    path.write_bytes(patched)
    metadata['staged_sha256'] = digest(path)
    metadata['terrain_edit_test_fixture'] = {'driver_sha256':digest(driver), 'prior_sha256':prior}
    (root/'manifest.json').write_text(json.dumps(metadata,indent=2)+'\n')


def python_shim(argv):
    real = os.environ['MNM_TERRAIN_TRIAL_PYTHON']
    arm = os.environ['MNM_TERRAIN_TRIAL_ARM']
    if argv and argv[0] == str(ROOT/'tools/prepare-menu-observer.py'):
        staged = subprocess.run([real, *argv], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        if staged.returncode:
            sys.stdout.buffer.write(staged.stdout)
            return staged.returncode
        roots = [Path(os.fsdecode(line.removeprefix(b'Evidence directory: ')))
                 for line in staged.stdout.splitlines() if line.startswith(b'Evidence directory: ')]
        root, = roots
        add_edit_fixture(experiment(root))
        sys.stdout.buffer.write(staged.stdout)
        return 0
    if len(argv) > 1 and argv[0] == str(ROOT/'tools/run-menu-observer.py'):
        root = experiment(Path(argv[1]))
        os.environ['MNM_TERRAIN_EDIT_FIXTURE_RESULT'] = 'Z:'+str(root/'terrain-edit.bin').replace('/',chr(92))
        if arm == 'unavailable':
            planner = root/'terrain-handoff'/terrain.PLANNER
            assert planner.is_file() and not planner.is_symlink()
            planner.chmod(0o600)
    os.execv(real, [real, *argv])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--main-root',type=Path,required=True)
    parser.add_argument('--prefix-template',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--arm',choices=('automatic','off','unavailable'),required=True)
    args = parser.parse_args()
    out=args.output.resolve()
    assert out.is_relative_to(ROOT/'working') and not out.exists()
    assert os.environ.get('DISPLAY')
    out.mkdir(parents=True)
    shim=out/'shim'
    shim.mkdir()
    python=shim/'python3'
    python.write_text(f'#!{sys.executable}\nimport runpy,sys\n'
                      f"runner=runpy.run_path({str(Path(__file__).resolve())!r})\n"
                      "raise SystemExit(runner['python_shim'](sys.argv[1:]))\n")
    python.chmod(0o700)
    env={key:value for key,value in os.environ.items() if not key.startswith('MNM_')}
    env.update(PATH=str(shim)+os.pathsep+env['PATH'],
               XDG_CONFIG_HOME=str(out/'config'), QT_QPA_PLATFORM='xcb',
               LIBGL_ALWAYS_SOFTWARE='1', GALLIUM_DRIVER='llvmpipe', LP_NUM_THREADS='4',
               WINEDEBUG='-all', PYTHONDONTWRITEBYTECODE='1',
               MNM_QT_BUILD_TYPE='Release', MNM_LIVE_MENU_TEST_QT_JOURNEY='1',
               MNM_WORKING_STORAGE_POLICY=str(args.main_root.resolve()/'working/storage-policy-local.json'),
               MNM_TERRAIN_TRIAL_PYTHON=sys.executable, MNM_TERRAIN_TRIAL_ARM=args.arm,
               MNM_MENU_SAVE_STORE=str(out/'saves'),
               MNM_PERFORMANCE_DATABASE=str(out/'performance.sqlite3'))
    if args.arm == 'off':
        env[terrain.DIRECT]='0'
    before=ROOT/'tools/original-manifest.sh'
    subprocess.run([before,'verify'],check=True)
    try:
        command=[sys.executable,'-B',ROOT/'tools/run-native-game.py',
                 '--prefix',out/'wineprefix','--prefix-template',args.prefix_template,
                 '--output-owner',out/'owner','--','--skip-movies','--no-native-music',
                 '--live-menu-test',out/'menu-flow.json']
        with (out/'launch.log').open('xb') as log:
            child=subprocess.Popen(command,env=env,stdout=log,stderr=subprocess.STDOUT,
                                   start_new_session=True)
            try:
                assert child.wait(timeout=260)==0, 'Native player refused. See launch.log.'
            finally:
                if child.poll() is None:
                    os.killpg(child.pid,signal.SIGTERM)
                    try:
                        child.wait(timeout=20)
                    except subprocess.TimeoutExpired:
                        os.killpg(child.pid,signal.SIGKILL)
                        child.wait(timeout=5)
    finally:
        subprocess.run([before,'verify'],check=True)
    log=(out/'launch.log').read_text()
    root,=[experiment(Path(line.removeprefix('Evidence directory: '))) for line in log.splitlines()
           if line.startswith('Evidence directory: ')]
    manifest=load(root/'manifest.json')
    native=load(root/'resident-world-report.json')
    launch=load(out/'owner/launch-result.json')
    flow=load(out/'menu-flow.json')
    assert launch['success'] and launch['native_only_requested']
    assert flow['success'] and not flow['native_fallback'] and not flow['native_error']
    assert native['normal_quit_retired'] and not native['error']
    assert int(native['completed']) == int(native['verified_returns']) == int(native['imports']) > 8
    assert manifest['live_terrain_handoff']['version']==2
    assert 'redcap_cache' in manifest['live_terrain_handoff']
    inputs=root/'terrain-handoff'
    assert not (inputs/'journal.bin').exists() and not (inputs/terrain.WORLD_NAME).exists()
    redcap_ready, = struct.unpack_from('<I',(inputs/terrain.REDCAP_CACHE_NAME).read_bytes(),24)
    assert redcap_ready==1
    cell,old,new,tick=struct.unpack('<4I',(root/'terrain-edit.bin').read_bytes())
    assert old and not new and tick>=2
    cache=[json.loads(line) for line in (inputs/'native.log').read_text().splitlines() if line.startswith('{')]
    assert any(row['kind']==6 and row['revision']>0 and row['tick']>=tick for row in cache)
    draws=int(native['native_terrain_direct_draws'])
    assert ('planner' in manifest['live_terrain_handoff']) == (args.arm!='off')
    assert bool(draws) == (args.arm=='automatic'),native
    map_plan={}
    if args.arm=='automatic':
        assert manifest['live_terrain_handoff']['plan_map']=='cache'
        with (inputs/terrain.PLAN_NAME).open('rb') as stream:
            header=stream.read(64)
        size, = struct.unpack_from('<I',header,20)
        plan_tick, plan_arm=struct.unpack_from('<II',header,56)
        assert plan_arm==1 and size>0 and plan_tick>=tick
        map_plan=dict(arm='cached',request_bytes=size,tick=plan_tick)
    if args.arm=='unavailable':
        assert 'Direct terrain startup failed:' in log
    print(json.dumps(dict(success=True,arm=args.arm,experiment=str(root),direct_draws=draws,
                          verified_worlds=int(native['verified_returns']),
                          reset=dict(cell=cell,before=old,after=new,tick=tick),
                          map_plan=map_plan,redcap_ready=bool(redcap_ready))),flush=True)


if __name__=='__main__':
    main()
