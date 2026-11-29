"""Stage and supervise an explicit read-only original terrain handoff."""
import argparse
import contextlib
import hashlib
import importlib.util
import os
from pathlib import Path
import shlex
import shutil
import struct
import subprocess
import threading

ROOT = Path(__file__).resolve().parents[1]
BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
MODE = 'MNM_LIVE_TERRAIN_HANDOFF'
WIRE = 'MNM_LIVE_TERRAIN_JOURNAL'
WORLD_CAPTURE = 'MNM_LIVE_TERRAIN_WORLD_CAPTURE'
WORLD_WIRE = 'MNM_LIVE_TERRAIN_WORLD_JOURNAL'
WORLD_NAME = 'world.bin'
REDCAP_SHADOW = 'MNM_REDCAP_BODY_SHADOW'
REDCAP_WIRE = 'MNM_REDCAP_BODY_SHADOW_JOURNAL'
REDCAP_NAME = 'redcap-bodies.bin'
REDCAP_BODY = 'MNM_REDCAP_BODY'
REDCAP_CACHE_WIRE = 'MNM_REDCAP_BODY_CACHE'
REDCAP_CACHE_NAME = 'redcap-cache.bin'
REDCAP_SPRITE = Path('Creatures/RedCap.spr')
BYPASS = 'MNM_NATIVE_TERRAIN_BYPASS'
PLAN_WIRE = 'MNM_NATIVE_TERRAIN_PLAN_CHANNEL'
PLAN_MAP = 'MNM_NATIVE_TERRAIN_PLAN_MAP'
PLAN_MAP_WIRE = 'MNM_TERRAIN_PLAN_REFERENCE'
PLAN_NAME = 'plan.bin'
PLAN_BYTES = 64 + 10*1024*1024
SOURCES = 'MNM_NATIVE_TERRAIN_SOURCES'
DIRECT = 'MNM_NATIVE_TERRAIN_DIRECT'
SOURCE_WIRE = 'MNM_NATIVE_TERRAIN_SOURCE_CHANNEL'
SOURCE_NAME = 'sources.bin'
SOURCE_DATA = 128 + 12000*4
SOURCE_BYTES = SOURCE_DATA + 32*1024*1024
DIRECT_BYTES = SOURCE_BYTES + 16 + 12000*12
PLANNER = 'mnm-verify-live-terrain-world'
RING = 'MNM_LIVE_TERRAIN_RING'
RING_NAME = 'channel.bin'
RING_HEADER = 64
RING_STRIDE = (64 + 256 + (128 + 32)*4 + 4096*88 + 2*128*128*32*12 + 8 + 63) & ~63
RING_BYTES = RING_HEADER + 4*RING_STRIDE
DLL = 'MnmTerrainHandoff.dll'
WORKER = 'mnm-live-terrain-handoff'


def sha(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def module(name):
    spec = importlib.util.spec_from_file_location(name, ROOT/'tools'/name)
    result = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(result)
    return result


def mode(environment):
    value = environment.get(MODE, '0')
    if value not in ('0', '1', 'auto'):
        raise ValueError(f'{MODE} must be 0, 1 or auto')
    if redcap_mode(environment) == '1' and value == '0':
        raise ValueError(f'{REDCAP_BODY}=1 requires terrain handoff')
    capture = environment.get(WORLD_CAPTURE, '0')
    if capture not in ('0', '1') or (capture == '1' and value != '1'):
        raise ValueError(f'{WORLD_CAPTURE} requires explicit {MODE}=1')
    redcap = environment.get(REDCAP_SHADOW, '0')
    if redcap not in ('0', '1') or (redcap == '1' and capture != '1'):
        raise ValueError(f'{REDCAP_SHADOW} requires {WORLD_CAPTURE}=1')
    bypass = environment.get(BYPASS, '0')
    if bypass not in ('0', '1') or (bypass == '1' and value == '0'):
        raise ValueError(f'{BYPASS} requires an active terrain handoff')
    reference = planner_map(environment)
    if (reference not in ('0', 'cache', 'compare') or
            (reference != '0' and (bypass != '1' or value != 'auto')) or
            (reference == '0' and bypass == '1' and value == 'auto')):
        raise ValueError(f'{PLAN_MAP} requires the terrain planner and its auto handoff ring')
    sources = environment.get(SOURCES, '0')
    if sources not in ('0', '1') or (sources == '1' and bypass != '1'):
        raise ValueError(f'{SOURCES} requires {BYPASS}=1')
    direct = environment.get(DIRECT, '0')
    if direct not in ('0', '1') or (direct == '1' and sources != '1'):
        raise ValueError(f'{DIRECT} requires {SOURCES}=1')
    return value


def planner_map(environment):
    default = 'cache' if environment.get(MODE) == 'auto' and environment.get(BYPASS) == '1' else '0'
    return environment.get(PLAN_MAP, default)


def redcap_mode(environment):
    value = environment.get(REDCAP_BODY, '0')
    if value not in ('0', '1', 'auto'):
        raise ValueError(f'{REDCAP_BODY} must be 0, 1 or auto')
    return value


def prepare_redcap_cache(output, sprite):
    model = module('verify-redcap-body-shadow.py')
    frames = model.sprite_frames(sprite)
    projection = b''.join(struct.pack('<2h', *model.relative_projection(x, y, 0))
                          for x in range(32) for y in range(32))
    catalog = b''.join(struct.pack('<2I', size, checksum) for size, checksum, _ in frames)
    path = output/REDCAP_CACHE_NAME
    with path.open('xb') as stream:
        stream.write(struct.pack('<8s8I', b'MNMRBC01', 40+len(projection)+len(catalog),
                                 1, 0x40209ca7, len(frames), 0, 0, 0, 0))
        stream.write(projection)
        stream.write(catalog)
    return dict(cache=sha(path), sprite=sha(sprite))


def build(output, bypass=False):
    output.mkdir(exist_ok=False)
    observer = ROOT/'runtime/terrain-handoff/observer.c'
    native = [ROOT/path for path in (
        'tools/live-terrain-handoff.cpp', 'apps/world-scene/live_terrain_cache.cpp',
        'reconstruction/rendering/terrain_map.cpp')]
    pe_flags = ['clang', '--target=i686-pc-windows-msvc', '-O2', '-ffreestanding',
                '-fno-builtin', '-fno-stack-protector', '-mno-sse', '-mno-mmx',
                '-Wall', '-Wextra', '-Werror']
    native_flags = ['clang++', '-std=c++17', '-O2', '-pthread', '-Wall', '-Wextra', '-Werror']
    for directory in ('apps/world-scene', 'assets', 'reconstruction/rendering', 'protocols/include'):
        native_flags += ['-I', str(ROOT/directory)]
    planner = []
    qt = []
    if bypass:
        planner = [ROOT/path for path in (
            'tools/verify-live-terrain-world.cpp', 'apps/world-scene/live_terrain_world.cpp',
            'apps/world-scene/terrain_raster_sources.cpp', 'reconstruction/rendering/palette_shading.cpp',
            'reconstruction/rendering/palette_effects.cpp', 'reconstruction/rendering/terrain_selection.cpp',
            'apps/world-scene/live_terrain_plan.cpp', *[str(p.relative_to(ROOT)) for p in native[1:]],
            'reconstruction/rendering/terrain_submission.cpp', 'reconstruction/rendering/terrain_traversal.cpp',
            'reconstruction/rendering/sprite_queue.cpp', 'assets/asset_file.cpp', 'assets/path_resolver.cpp',
            'assets/sprite_loader.cpp', 'assets/terrain_catalog.cpp')]
        flags = shlex.split(subprocess.check_output(['pkg-config','--cflags','Qt6Core'],text=True))
        for flag in flags:
            qt.extend(('-isystem',flag[2:]) if flag.startswith('-I') else (flag,))
    inputs = {Path(__file__).resolve(), ROOT/'tools/build-shadow-bridge.py',
              ROOT/'tools/prepare-shadow-experiment.py', ROOT/'tools/export-menu-support.py'}
    units = [(observer, pe_flags), *((unit, native_flags) for unit in native)]
    units.extend((unit, native_flags+qt) for unit in planner)
    for unit, flags in units:
        listing = subprocess.check_output([*flags, '-MM', unit], text=True).replace('\\\n', ' ')
        inputs.update(Path(path).resolve() for path in shlex.split(listing.split(':', 1)[1]))
    sources = {path.relative_to(ROOT).as_posix(): sha(path) for path in sorted(inputs)}
    imports = dict(module('build-shadow-bridge.py').IMPORTS, GetCurrentThreadId=0, VirtualFree=12,
                   GetFileSize=8, CreateFileMappingA=24, MapViewOfFile=20, UnmapViewOfFile=4,
                   GetTickCount=0, Sleep=4)
    definition = output/'kernel32.def'
    definition.write_text('LIBRARY KERNEL32.dll\nEXPORTS\n' +
                          ''.join(f'{name}@{size}\n' for name, size in imports.items()))
    library = output/'kernel32.lib'
    obj = output/'observer.obj'
    subprocess.run(['llvm-dlltool', '-m', 'i386', '-D', 'KERNEL32.dll', '-d',
                    definition, '-l', library, '--kill-at'], check=True)
    subprocess.run([*pe_flags, '-c', observer, '-o', obj], check=True)
    subprocess.run(['lld-link', '/dll', '/machine:x86', '/entry:DllMain@12',
                    '/nodefaultlib', '/safeseh:no', '/timestamp:0', '/export:TerrainHandoffAnchor',
                    f'/out:{output/DLL}', obj, library], check=True)
    subprocess.run([*native_flags, *native, '-o', output/WORKER], check=True)
    hashes = dict(sources=sources, dll=sha(output/DLL), worker=sha(output/WORKER))
    if bypass:
        libraries = shlex.split(subprocess.check_output(['pkg-config','--libs','Qt6Core'],text=True))
        subprocess.run([*native_flags, *qt, *planner, *libraries, '-o', output/PLANNER],check=True)
        hashes['planner'] = sha(output/PLANNER)
    if any(sha(ROOT/path) != digest for path, digest in sources.items()):
        raise ValueError('Terrain handoff build sources changed during compilation')
    return hashes


def stage(root, original, patched, environment):
    selection = mode(environment)
    if selection=='0':
        return patched, {}
    if hashlib.sha256(original).hexdigest() != BUILD:
        if selection=='auto':
            print('Terrain cache unavailable for this executable.', flush=True)
            return patched, {}
        raise ValueError('Unsupported terrain handoff executable')
    game = root/'game'
    target = game/DLL
    if game.is_symlink() or target.exists() or target.is_symlink():
        raise ValueError('Unsafe or occupied terrain handoff DLL destination')
    output = root/'terrain-handoff'
    try:
        bypass = environment.get(BYPASS)=='1'
        hashes = build(output, bypass=True) if bypass else build(output)
        if bypass:
            with (output/PLAN_NAME).open('xb') as channel:
                os.posix_fallocate(channel.fileno(),0,PLAN_BYTES)
                channel.write(struct.pack('<8sI',b'MNMWTP01',PLAN_BYTES))
        if environment.get(SOURCES)=='1':
            with (output/SOURCE_NAME).open('xb') as channel:
                direct = environment.get(DIRECT)=='1'
                extent = DIRECT_BYTES if direct else SOURCE_BYTES
                channel.truncate(extent)
                channel.write(struct.pack('<8sIII',b'MNMWTS02',extent,0,SOURCE_DATA))
                if direct:
                    channel.seek(SOURCE_BYTES)
                    channel.write(b'MNMWTD01')
            hashes['native_sources'] = True
            if direct:
                hashes['native_direct'] = True
        if selection=='auto':
            with (output/RING_NAME).open('xb') as channel:
                os.posix_fallocate(channel.fileno(),0,RING_BYTES)
                channel.write(struct.pack('<8sII',b'MNMTR001',RING_BYTES,RING_STRIDE))
        staged = module('prepare-shadow-experiment.py').add_import(
            patched, DLL, 'TerrainHandoffAnchor', b'.mnterre')
        shutil.copy2(output/DLL, target)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        if selection!='auto' or bypass:
            raise
        print(f'Terrain cache staging unavailable: {error}', flush=True)
        return patched, {}
    if bypass and selection=='auto':
        hashes['plan_map'] = planner_map(environment)
    policy = dict(version=2 if selection=='auto' else 1,
                  world_capture=environment.get(WORLD_CAPTURE)=='1',
                  redcap_shadow=environment.get(REDCAP_SHADOW)=='1', **hashes)
    redcap = redcap_mode(environment)
    if redcap != '0':
        try:
            policy['redcap_cache'] = prepare_redcap_cache(output, game/REDCAP_SPRITE)
            source = ROOT/'tools/verify-redcap-body-shadow.py'
            hashes['sources'][source.relative_to(ROOT).as_posix()] = sha(source)
        except (OSError, ValueError) as error:
            if redcap == '1':
                raise
            print(f'Redcap body cache unavailable: {error}', flush=True)
    return staged, {'live_terrain_handoff': policy}


def validate(root, metadata, environment):
    policy = metadata.get('live_terrain_handoff')
    selection = mode(environment)
    version = policy.get('version') if policy else None
    if version not in {'0':(None,), '1':(1,), 'auto':(None,2)}[selection]:
        raise ValueError('Terrain handoff selection differs from the staged session')
    if policy is None:
        if environment.get(BYPASS)=='1':
            raise ValueError('Requested terrain planner did not stage')
        return None
    capture = environment.get(WORLD_CAPTURE)=='1'
    bypass = environment.get(BYPASS)=='1'
    if bypass != ('planner' in policy):
        raise ValueError('Terrain bypass selection differs from the staged session')
    if planner_map(environment) != policy.get('plan_map','0'):
        raise ValueError('Terrain planner map selection differs from the staged session')
    if (environment.get(SOURCES)=='1') != policy.get('native_sources', False):
        raise ValueError('Terrain source cache selection differs from the staged session')
    if (environment.get(DIRECT)=='1') != policy.get('native_direct', False):
        raise ValueError('Native terrain drawing selection differs from the staged session')
    if capture != policy.get('world_capture', False):
        raise ValueError('Terrain World capture selection differs from the staged session')
    if (environment.get(REDCAP_SHADOW)=='1') != policy.get('redcap_shadow', False):
        raise ValueError('Redcap shadow selection differs from the staged session')
    if not root.resolve().is_relative_to(ROOT/'working'):
        raise ValueError('Unsupported terrain handoff session')
    directory = root/'terrain-handoff'
    if directory.is_symlink():
        raise ValueError('Redirected terrain handoff directory')
    dll, worker = root/'game'/DLL, directory/WORKER
    binaries = [(dll, policy['dll']), (worker, policy['worker'])]
    if bypass:
        binaries.append((directory/PLANNER, policy['planner']))
        channel=directory/PLAN_NAME
        if channel.is_symlink() or not channel.is_file() or channel.stat().st_size!=PLAN_BYTES:
            raise ValueError('Invalid staged terrain plan channel')
    if policy.get('native_sources'):
        catalog=directory/SOURCE_NAME
        extent = DIRECT_BYTES if policy.get('native_direct') else SOURCE_BYTES
        if catalog.is_symlink() or not catalog.is_file() or catalog.stat().st_size!=extent:
            raise ValueError('Invalid staged terrain source catalog')
    for path, expected in binaries:
        if path.is_symlink() or not path.resolve().is_relative_to(root.resolve()) or sha(path) != expected:
            raise ValueError('Staged terrain handoff binary changed')
    for path, expected in policy['sources'].items():
        source = (ROOT/path).resolve()
        if Path(path).is_absolute() or not source.is_relative_to(ROOT) or sha(source) != expected:
            raise ValueError('Staged terrain handoff source changed')
    journal = directory/'journal.bin'
    if version==1 and (journal.exists() or journal.is_symlink()):
        raise ValueError('Stale or redirected terrain handoff journal')
    if capture and ((directory/WORLD_NAME).exists() or (directory/WORLD_NAME).is_symlink()):
        raise ValueError('Stale or redirected terrain World journal')
    redcap = directory/REDCAP_NAME
    if policy.get('redcap_shadow') and (redcap.exists() or redcap.is_symlink()):
        raise ValueError('Stale or redirected Redcap shadow journal')
    if version==2:
        channel=directory/RING_NAME
        if channel.is_symlink() or not channel.is_file() or channel.stat().st_size!=RING_BYTES:
            raise ValueError('Invalid staged terrain channel')
    return directory


def authorize(root, metadata, environment):
    environment.pop(WIRE, None)
    environment.pop(WORLD_WIRE, None)
    environment.pop(REDCAP_WIRE, None)
    environment.pop(REDCAP_CACHE_WIRE, None)
    environment.pop(PLAN_WIRE, None)
    environment.pop(PLAN_MAP_WIRE, None)
    environment.pop(SOURCE_WIRE, None)
    environment.pop(RING, None)
    directory = validate(root, metadata, environment)
    if directory is not None:
        redcap = redcap_mode(environment)
        if redcap != '0':
            try:
                proof = metadata['live_terrain_handoff'].get('redcap_cache')
                path = directory/REDCAP_CACHE_NAME
                if not proof or path.is_symlink() or sha(path) != proof['cache'] or \
                        sha(root/'game'/REDCAP_SPRITE) != proof['sprite']:
                    raise ValueError('Missing or changed Redcap body cache or sprite')
                environment[REDCAP_CACHE_WIRE] = 'Z:'+str(path.resolve()).replace('/', chr(92))
            except (OSError, ValueError) as error:
                if redcap == '1':
                    raise
                print(f'Redcap body cache not admitted: {error}', flush=True)
        if mode(environment)=='auto':
            environment[RING] = 'Z:'+str(directory.resolve()/RING_NAME).replace('/', chr(92))
        else:
            environment[WIRE] = 'Z:'+str(directory.resolve()/'journal.bin').replace('/', chr(92))
            if environment.get(WORLD_CAPTURE)=='1':
                environment[WORLD_WIRE] = 'Z:'+str(directory.resolve()/WORLD_NAME).replace('/', chr(92))
            if environment.get(REDCAP_SHADOW)=='1':
                environment[REDCAP_WIRE] = 'Z:'+str(directory.resolve()/REDCAP_NAME).replace('/', chr(92))
        if environment.get(BYPASS)=='1':
            environment[PLAN_WIRE] = 'Z:'+str(directory.resolve()/PLAN_NAME).replace('/', chr(92))
            reference = planner_map(environment)
            if reference != '0':
                environment[PLAN_MAP_WIRE] = '2' if reference == 'compare' else '1'
        if environment.get(SOURCES)=='1':
            environment[SOURCE_WIRE] = 'Z:'+str(directory.resolve()/SOURCE_NAME).replace('/', chr(92))


@contextlib.contextmanager
def supervise_ring(directory, environment, *, navigation=False):
    channel = directory/RING_NAME
    arguments = [directory/WORKER, '--ring', channel]
    if environment.get('MNM_LIVE_TERRAIN_CAPTURE')=='1':
        capture = directory/'journal.bin'
        if capture.exists() or capture.is_symlink():
            raise ValueError('Stale or redirected terrain handoff capture')
        arguments.append(capture)
    if navigation:
        arguments.append('--navigation')

    def publish_loss():
        fd = os.open(channel,os.O_WRONLY|os.O_NOFOLLOW)
        try:
            os.pwrite(fd,struct.pack('<I',2),28)
        finally:
            os.close(fd)

    try:
        with (directory/'native.log').open('x') as log:
            process = subprocess.Popen(arguments, stdin=subprocess.DEVNULL,
                                       stdout=log, stderr=subprocess.STDOUT)
    except OSError as error:
        publish_loss()
        print(f'Terrain cache worker could not start: {error}', flush=True)
        yield
        return

    closing = threading.Event()

    def monitor():
        status = process.wait()
        if status or not closing.is_set():
            publish_loss()
            print(f'Terrain cache unavailable. See {directory/"native.log"}', flush=True)

    watcher = threading.Thread(target=monitor)
    watcher.start()
    try:
        yield
    finally:
        closing.set()
        if process.poll() is None:
            process.terminate()
        watcher.join(timeout=10)
        if watcher.is_alive():
            process.kill()
            watcher.join()


@contextlib.contextmanager
def supervise_plan(root, directory, environment):
    if environment.get(BYPASS)!='1':
        yield
        return
    with (directory/'planner.log').open('x') as log:
        arguments = [directory/PLANNER,'--serve',directory/PLAN_NAME,root/'game']
        if environment.get(SOURCES)=='1':
            arguments.append(directory/SOURCE_NAME)
        reference = planner_map(environment)
        if reference != '0':
            arguments.extend(('--map-ring',directory/RING_NAME))
        if reference == 'compare':
            arguments.append('--compare')
        process = subprocess.Popen(arguments, stdin=subprocess.DEVNULL,stdout=log,stderr=subprocess.STDOUT)
        try:
            yield
        finally:
            if process.poll() is None:
                process.terminate()
            try:
                process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)


@contextlib.contextmanager
def supervise(root, metadata, environment):
    directory = validate(root, metadata, environment)
    if directory is None:
        yield
        return
    if mode(environment)=='auto':
        from ordinary_route_launch import AUTOMATIC_SLOT
        navigation = metadata.get('ordinary_route', {}).get('slot') == AUTOMATIC_SLOT
        with supervise_ring(directory, environment, navigation=navigation), supervise_plan(root,directory,environment):
            yield
        return
    with supervise_plan(root, directory, environment), (directory/'native.log').open('x') as log:
        process = subprocess.Popen([directory/WORKER, directory/'journal.bin', '--follow'],
                                   stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
        try:
            yield
        finally:
            if process.poll() is None:
                process.terminate()
            try:
                result = process.wait(timeout=10)
            except subprocess.TimeoutExpired:
                process.kill()
                process.wait(timeout=5)
                raise RuntimeError('Terrain handoff worker did not stop')
    if result:
        raise RuntimeError(f'Terrain handoff worker refused the session. See {directory/"native.log"}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', required=True, type=Path)
    parser.add_argument('--bypass',action='store_true')
    arguments=parser.parse_args()
    print(build(arguments.build.resolve(),arguments.bypass))
