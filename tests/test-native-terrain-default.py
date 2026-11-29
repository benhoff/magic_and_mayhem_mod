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
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/'tools'))
import live_terrain_handoff as terrain
from minimap_host_launch import LIGHT_NAME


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


def prepare_with_jpeg_cache(argv):
    # Use the same previously verified source-only JPEG payload on a
    # constrained machine. The launcher still authorizes every staged input.
    import runpy
    import jpeg_backend_launch

    source = Path(os.environ['MNM_TERRAIN_TRIAL_JPEG_CACHE'])
    metadata = load(source/'jpeg-pixels-manifest.json')
    cache = source/'jpeg-pixels-v1.bin'
    assert metadata['source_only'] and digest(cache) == metadata['cache_sha256']

    def stage_cache(root):
        game = root/'game'
        inputs = {p.relative_to(game).as_posix().lower() for p in game.rglob('*')
                  if p.is_file() and p.suffix.lower() in ('.jpg', '.jpeg')}
        assert inputs == set(metadata['inputs'])
        target = root/cache.name
        subprocess.run(['cp', '--reflink=always', '--', cache, target], check=True)
        staged = dict(metadata, cache_path=str(target))
        (root/'jpeg-pixels-manifest.json').write_text(json.dumps(staged,indent=2)+'\n')
        return staged

    jpeg_backend_launch.cache_stage = stage_cache
    sys.argv = argv
    runpy.run_path(argv[0], run_name='__main__')


def python_shim(argv):
    real = os.environ['MNM_TERRAIN_TRIAL_PYTHON']
    arm = os.environ['MNM_TERRAIN_TRIAL_ARM']
    if argv and argv[0] == str(ROOT/'tools/prepare-menu-observer.py'):
        if 'MNM_TERRAIN_TRIAL_JPEG_CACHE' in os.environ:
            command = [real, str(Path(__file__).resolve()), '--prepare-with-cache', *argv]
        else:
            command = [real, *argv]
        staged = subprocess.run(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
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


def stop_active_planner(output, child):
    deadline = time.monotonic() + 230
    log = output/'launch.log'
    while child.poll() is None and time.monotonic() < deadline:
        lines = log.read_text().splitlines()
        roots = [Path(line.removeprefix('Evidence directory: '))
                 for line in lines if line.startswith('Evidence directory: ')]
        if roots:
            root, = roots
            experiment(root)
            report = root/'resident-world-report.json'
            if report.is_file():
                try:
                    world = load(report)
                except (FileNotFoundError, json.JSONDecodeError):
                    continue
                if int(world['verified_returns']) >= 8 and int(world['native_terrain_direct_draws']):
                    directory = root/'terrain-handoff'
                    expected = (os.fsencode(directory/terrain.PLANNER), b'--serve',
                                os.fsencode(directory/terrain.PLAN_NAME), os.fsencode(root/'game'))
                    for entry in Path('/proc').iterdir():
                        if not entry.name.isdecimal():
                            continue
                        try:
                            command = (entry/'cmdline').read_bytes().split(b'\0')
                            if tuple(command[:4]) != expected:
                                continue
                            fd = os.pidfd_open(int(entry.name))
                            try:
                                if tuple((entry/'cmdline').read_bytes().split(b'\0')[:4]) != expected:
                                    continue
                                signal.pidfd_send_signal(fd, signal.SIGKILL)
                                return {'verified_returns':int(world['verified_returns']),
                                        'direct_draws':int(world['native_terrain_direct_draws'])}
                            finally:
                                os.close(fd)
                        except (FileNotFoundError, PermissionError, ProcessLookupError):
                            continue
        time.sleep(.025)
    raise AssertionError('Did not observe a ready planner with verified native draws')


def shared_light_stats(path):
    with path.open('rb') as stream:
        light_header=stream.read(64)
    (magic, _, serial, generation, light_tick, width, height, layers, _, publications,
     world_uses, minimap_uses, shared_uses, world_saved, minimap_saved) = struct.unpack('<8s14I',light_header)
    assert magic==b'MNMLIT01' and serial==2*publications
    light=dict(generation=generation,tick=light_tick,size=[width,height,layers],
               publications=publications,world_uses=world_uses,minimap_uses=minimap_uses,
               shared_uses=shared_uses,world_bytes_saved=world_saved,minimap_bytes_saved=minimap_saved)
    assert 0<shared_uses<=min(world_uses,minimap_uses) and world_saved and minimap_saved
    extent=width*height*((layers+1)//2)
    assert world_saved==world_uses*(extent-4)
    assert minimap_saved==minimap_uses*(width*height//2-16)
    return light


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--main-root',type=Path,required=True)
    parser.add_argument('--prefix-template',type=Path,required=True)
    parser.add_argument('--output',type=Path,required=True)
    parser.add_argument('--arm',choices=('automatic','off','unavailable','lost'),required=True)
    parser.add_argument('--shared-light',action='store_true')
    parser.add_argument('--reflink-jpeg-cache',type=Path)
    args = parser.parse_args()
    assert not args.shared_light or args.arm=='automatic'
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
    if args.reflink_jpeg_cache:
        env['MNM_TERRAIN_TRIAL_JPEG_CACHE']=str(args.reflink_jpeg_cache.resolve(strict=True))
    if args.arm == 'off':
        env[terrain.BYPASS]='0'
    before=ROOT/'tools/original-manifest.sh'
    subprocess.run([before,'verify'],check=True)
    loss = None
    try:
        command=[sys.executable,'-B',ROOT/'tools/run-native-game.py',
                 '--prefix',out/'wineprefix','--prefix-template',args.prefix_template,
                 '--output-owner',out/'owner','--','--skip-movies','--no-native-music',
                 '--live-menu-test',out/'menu-flow.json']
        with (out/'launch.log').open('xb') as log:
            child=subprocess.Popen(command,env=env,stdout=log,stderr=subprocess.STDOUT,
                                   start_new_session=True)
            try:
                if args.arm == 'lost':
                    loss = stop_active_planner(out, child)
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
    assert bool(draws) == (args.arm in ('automatic','lost')),native
    map_plan={}
    if args.arm=='automatic':
        assert manifest['live_terrain_handoff']['plan_map']=='cache'
        with (inputs/terrain.PLAN_NAME).open('rb') as stream:
            header=stream.read(64)
        size, = struct.unpack_from('<I',header,20)
        plan_tick, plan_arm=struct.unpack_from('<II',header,56)
        assert plan_arm==1 and size>0 and plan_tick>=tick
        map_plan=dict(arm='cached',request_bytes=size,tick=plan_tick)
    light={}
    if args.shared_light:
        assert manifest['minimap_host_terrain']['shared_light']
        light=shared_light_stats(root/LIGHT_NAME)
    if loss:
        arrivals = int(native['verified_returns'])
        assert arrivals >= loss['verified_returns']+8
        assert draws >= loss['direct_draws']
        loss['subsequent_verified_returns'] = arrivals-loss['verified_returns']
    if args.arm=='unavailable':
        assert 'Direct terrain startup failed:' in log
    print(json.dumps(dict(success=True,arm=args.arm,experiment=str(root),direct_draws=draws,
                          verified_worlds=int(native['verified_returns']),
                          reset=dict(cell=cell,before=old,after=new,tick=tick),
                          map_plan=map_plan,published_light=light,redcap_ready=bool(redcap_ready),planner_loss=loss)),flush=True)


if __name__=='__main__':
    if len(sys.argv)>1 and sys.argv[1]=='--prepare-with-cache':
        prepare_with_jpeg_cache(sys.argv[2:])
    else:
        main()
