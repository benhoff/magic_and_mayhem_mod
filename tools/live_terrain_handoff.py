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
import sys
import tempfile
import threading
import time

ROOT = Path(__file__).resolve().parents[1]
BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
MODE = 'MNM_LIVE_TERRAIN_HANDOFF'
WIRE = 'MNM_LIVE_TERRAIN_JOURNAL'
WORLD_CAPTURE = 'MNM_LIVE_TERRAIN_WORLD_CAPTURE'
WORLD_ASSEMBLY = 'MNM_LIVE_TERRAIN_WORLD_ASSEMBLY_SHADOW'
WORLD_WIRE = 'MNM_LIVE_TERRAIN_WORLD_JOURNAL'
WORLD_NAME = 'world.bin'
WORLD_ASSEMBLY_NAME = WORLD_NAME + '.assembly'
WORLD_LAYOUT = 'MNM_LIVE_TERRAIN_WORLD_LAYOUT_SHADOW'
WORLD_LAYOUT_NAME = WORLD_NAME + '.layout'
WORLD_QUEUE = 'MNM_LIVE_TERRAIN_QUEUE'
QUEUE_WIRE = 'MNM_LIVE_TERRAIN_QUEUE_CHANNEL'
QUEUE_NAME = 'queue.bin'
QUEUE_BYTES = 128 + 10*1024*1024 + 4*12000
QUEUE_READY_AT = 16
QUEUE_MODES = {'shadow': 1, 'sort': 2, 'auto': 3, 'auto-sort': 4, 'auto-assemble': 5, 'auto-forward': 6, 'auto-ready': 7}
FORWARD_QUEUES = ('auto-forward', 'auto-ready')
ASSEMBLED_QUEUES = ('auto-assemble', *FORWARD_QUEUES)
AUTOMATIC_QUEUES = ('auto', 'auto-sort', *ASSEMBLED_QUEUES)
QUEUE_PROFILE = 'MNM_LIVE_TERRAIN_QUEUE_PROFILE'
QUEUE_PROFILE_WIRE = 'MNM_LIVE_TERRAIN_QUEUE_PROFILE_CHANNEL'
QUEUE_PROFILE_NAME = 'queue-profile.bin'
REDCAP_SHADOW = 'MNM_REDCAP_BODY_SHADOW'
REDCAP_WIRE = 'MNM_REDCAP_BODY_SHADOW_JOURNAL'
REDCAP_NAME = 'redcap-bodies.bin'
REDCAP_BODY = 'MNM_REDCAP_BODY'
REDCAP_CACHE_WIRE = 'MNM_REDCAP_BODY_CACHE'
REDCAP_CACHE_NAME = 'redcap-cache.bin'
BODY_FAMILY_WIRE = 'MNM_REDCAP_BODY_FAMILIES'
BODY_SHADOW_FAMILY_WIRE = 'MNM_REDCAP_BODY_SHADOW_FAMILIES'
BODY_SPRITES = {
    1: Path('Creatures/Brownie.spr'),
    2: Path('Creatures/Centaur.spr'),
    3: Path('Creatures/Elf.spr'),
    4: Path('Creatures/Griffin.spr'),
    5: Path('Creatures/Hero.spr'),
    6: Path('Creatures/Phoenix.spr'),
    7: Path('Creatures/Unicorn.spr'),
    8: Path('Creatures/Dog.spr'),
    9: Path('Creatures/Manticore.spr'),
    10: Path('Creatures/RedCap.spr'),
    11: Path('Creatures/skeleton.spr'),
    12: Path('Creatures/Vampire.spr'),
    13: Path('Creatures/Wraith.spr'),
    14: Path('Creatures/zombie.spr'),
    15: Path('Creatures/Bat.spr'),
    16: Path('Creatures/basilisk.spr'),
    17: Path('Creatures/Crocodile.spr'),
    18: Path('Creatures/Dragon.spr'),
    19: Path('Creatures/faun.spr'),
    20: Path('Creatures/Law.spr'),
    21: Path('Creatures/Troll.spr'),
    22: Path('Creatures/eye.spr'),
    23: Path('Creatures/Chaos.spr'),
}
BYPASS = 'MNM_NATIVE_TERRAIN_BYPASS'
PLAN_WIRE = 'MNM_NATIVE_TERRAIN_PLAN_CHANNEL'
PLAN_MAP = 'MNM_NATIVE_TERRAIN_PLAN_MAP'
PLAN_WAIT = 'MNM_NATIVE_TERRAIN_PLAN_WAIT'
PLAN_MAP_WIRE = 'MNM_TERRAIN_PLAN_REFERENCE'
PLAN_AUTO_WIRE = 'MNM_TERRAIN_PLAN_AUTOMATIC'
PLAN_NAME = 'plan.bin'
PLAN_READY = 'MNM_NATIVE_TERRAIN_PLAN_READY'
LIGHT_WIRE = 'MNM_PUBLISHED_LIGHT_CHANNEL'
PLAN_BYTES = 64 + 10*1024*1024
SOURCES = 'MNM_NATIVE_TERRAIN_SOURCES'
DIRECT = 'MNM_NATIVE_TERRAIN_DIRECT'
ONE_WAY = 'MNM_NATIVE_TERRAIN_ONE_WAY'
READY_PLAN = 'MNM_NATIVE_TERRAIN_ONE_WAY_PLAN'
ASSEMBLED = 'MNM_NATIVE_TERRAIN_ASSEMBLY'
DRAW_BYPASS = 'MNM_NATIVE_TERRAIN_DRAW_BYPASS'
EARLY_APPEND = 'MNM_NATIVE_TERRAIN_APPEND'
EARLY_APPEND_WIRE = 'MNM_NATIVE_TERRAIN_APPEND_CHANNEL'
EARLY_APPEND_NAME = 'early-append.bin'
SOURCE_WIRE = 'MNM_NATIVE_TERRAIN_SOURCE_CHANNEL'
SOURCE_NAME = 'sources.bin'
SOURCE_DATA = 128 + 12000*4
SOURCE_BYTES = SOURCE_DATA + 32*1024*1024
DIRECT_BYTES = SOURCE_BYTES + 16 + 12000*12
DIRECT_PLAN_BYTES = SOURCE_BYTES + 16 + 12000*32
ASSEMBLED_PLAN_BYTES = DIRECT_PLAN_BYTES + 12000*8
FORWARD_PLAN_BYTES = ASSEMBLED_PLAN_BYTES + 16 + 12000*8
ASSET_BYTES = SOURCE_BYTES + 40 + 256 + 1024*8 + 16384*4
READY_PLAN_BYTES = ASSET_BYTES + ASSEMBLED_PLAN_BYTES - SOURCE_BYTES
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
    if redcap_mode(environment) in ('1', 'early') and value == '0':
        raise ValueError(f'{REDCAP_BODY} requires terrain handoff for explicit body replacement')
    capture = environment.get(WORLD_CAPTURE, '0')
    if capture not in ('0', '1') or (capture == '1' and value != '1'):
        raise ValueError(f'{WORLD_CAPTURE} requires explicit {MODE}=1')
    redcap = environment.get(REDCAP_SHADOW, '0')
    if redcap not in ('0', '1') or (redcap == '1' and capture != '1'):
        raise ValueError(f'{REDCAP_SHADOW} requires {WORLD_CAPTURE}=1')
    bypass = environment.get(BYPASS, '0')
    if bypass not in ('0', '1') or (bypass == '1' and value == '0'):
        raise ValueError(f'{BYPASS} requires an active terrain handoff')
    assembly = environment.get(WORLD_ASSEMBLY, '0')
    if assembly not in ('0', '1') or (assembly == '1' and (
            capture != '1' or bypass != '0' or
            environment.get('MNM_LIVE_TERRAIN_WORLD_FLIGHT_CAPTURE', '0') != '0')):
        raise ValueError(f'{WORLD_ASSEMBLY} requires the bounded original World capture')
    layout = environment.get(WORLD_LAYOUT, '0')
    if layout not in ('0', '1') or (layout == '1' and assembly != '1'):
        raise ValueError(f'{WORLD_LAYOUT} requires {WORLD_ASSEMBLY}=1')
    queue = environment.get(WORLD_QUEUE, '0')
    if queue not in ('0', *QUEUE_MODES):
        raise ValueError(f'{WORLD_QUEUE} must be 0, auto, auto-sort, auto-assemble, auto-forward, auto-ready, shadow or sort')
    if queue in AUTOMATIC_QUEUES and value != 'auto':
        raise ValueError(f'{WORLD_QUEUE}={queue} requires {MODE}=auto')
    if queue in ASSEMBLED_QUEUES and environment.get(ASSEMBLED) != '1':
        raise ValueError(f'{WORLD_QUEUE}={queue} requires {ASSEMBLED}=1')
    draw_bypass = environment.get(DRAW_BYPASS, '0')
    if draw_bypass not in ('0', '1'):
        raise ValueError(f'{DRAW_BYPASS} must be 0 or 1')
    early_append = environment.get(EARLY_APPEND, '0')
    if early_append not in ('0', '1', '2', '3', '4') or (early_append != '0' and queue != 'auto-assemble'):
        raise ValueError(f'{EARLY_APPEND}=1, 2, 3, or 4 requires {WORLD_QUEUE}=auto-assemble')
    if early_append == '4':
        tick = environment.get('MNM_TERRAIN_APPEND_TICK', '')
        if environment.get(PLAN_WAIT) != 'insertion':
            raise ValueError(f'{EARLY_APPEND}=4 requires insertion pickup')
        if tick and (not tick.isascii() or not tick.isdecimal() or len(tick) > 9 or int(tick) == 0):
            raise ValueError('MNM_TERRAIN_APPEND_TICK requires a positive 1–9 digit tick in mode 4')
        if not tick and environment.get('MNM_TERRAIN_APPEND_VISIBILITY_FIXTURE') == '1':
            raise ValueError('Mode 4 visibility capture requires MNM_TERRAIN_APPEND_TICK')
    profile = environment.get(QUEUE_PROFILE, '0')
    if profile not in ('0', '1') or (profile == '1' and (value != 'auto' or queue in ('shadow', 'sort'))):
        raise ValueError(f'{QUEUE_PROFILE} requires automatic terrain handoff and an automatic or disabled queue')
    if queue in ('shadow', 'sort') and assembly != '1':
        raise ValueError(f'{WORLD_QUEUE}={queue} requires {WORLD_ASSEMBLY}=1')
    sources = environment.get(SOURCES, '0')
    if sources not in ('0', '1') or (sources == '1' and bypass != '1'):
        raise ValueError(f'{SOURCES} requires {BYPASS}=1')
    direct = environment.get(DIRECT, '0')
    if direct not in ('0', '1', 'auto'):
        raise ValueError(f'{DIRECT} must be 0, 1 or auto')
    if direct == '1' and (value != 'auto' or bypass == '1') and sources != '1':
        raise ValueError(f'{DIRECT}=1 requires {MODE}=auto or {SOURCES}=1')
    return value


def plan_options(environment, resident_world):
    selection = mode(environment)
    direct = environment.get(DIRECT, '0')
    requested_bypass = environment.get(BYPASS) == '1'
    if direct == '1' and environment.get(BYPASS) == '0':
        raise ValueError(f'{DIRECT}=1 conflicts with {BYPASS}=0')
    if selection == 'auto' and BYPASS not in environment and direct != '0':
        supported = resident_world and sys.platform == 'linux' and sys.byteorder == 'little'
        if direct == '1' and not supported:
            raise ValueError('Direct terrain requires a resident native World on little-endian Linux')
        options = (supported, supported, supported)
    else:
        options = (requested_bypass, environment.get(SOURCES) == '1', direct == '1')
    reference = planner_map(environment, options[0])
    wait = environment.get(PLAN_WAIT, 'traversal')
    if wait not in ('traversal', 'insertion'):
        raise ValueError(f'{PLAN_WAIT} must be traversal or insertion')
    if wait == 'insertion' and (reference != 'cache' or not options[2] or requested_bypass):
        raise ValueError(f'{PLAN_WAIT}=insertion requires automatic direct terrain with a cached plan')
    one_way = one_way_options(environment, options[2])
    ready_plan_options(environment, one_way)
    if environment.get(DRAW_BYPASS) == '1' and not (
            one_way or environment.get(WORLD_QUEUE, '0') in FORWARD_QUEUES):
        raise ValueError(f'{DRAW_BYPASS} requires one-way terrain or {WORLD_QUEUE}=auto-forward or auto-ready')
    return options


def one_way_options(environment, direct):
    """Use cell placement in automatic resident sessions with ordinary terrain settings."""
    setting = environment.get(ONE_WAY, 'auto')
    eligible = (direct and environment.get(MODE) == 'auto' and BYPASS not in environment
                and environment.get(PLAN_WAIT, 'traversal') == 'traversal'
                and environment.get(PLAN_MAP, 'cache') == 'cache')
    assembled = environment.get(ASSEMBLED, '0')
    if assembled not in ('0', '1') or (assembled == '1' and (
            not direct or environment.get(MODE) != 'auto' or BYPASS in environment
            or environment.get(PLAN_MAP, 'cache') != 'cache' or setting == '1'
            or environment.get(WORLD_QUEUE, '0') not in ('0', *ASSEMBLED_QUEUES))):
        raise ValueError(f'{ASSEMBLED} requires automatic resident cached direct terrain and a compatible queue')
    if setting not in ('0', '1', 'auto') or (setting == '1' and not eligible):
        raise ValueError(f'{ONE_WAY} requires automatic resident direct terrain with standard settings')
    return assembled == '0' and eligible and setting != '0'


def ready_plan_options(environment, one_way):
    setting = environment.get(READY_PLAN, '0')
    if setting not in ('0', '1') or (setting == '1' and (
            not one_way or environment.get(WORLD_QUEUE, '0') != '0'
            or environment.get(WORLD_CAPTURE, '0') != '0')):
        raise ValueError(f'{READY_PLAN} requires one-way terrain with the legacy queue and no World capture')
    return setting == '1'


def planner_map(environment, bypass):
    has_ring_plan = environment.get(MODE) == 'auto' and bypass
    reference = environment.get(PLAN_MAP, 'cache' if has_ring_plan else '0')
    if reference not in (('cache', 'compare') if has_ring_plan else ('0',)):
        raise ValueError(f'{PLAN_MAP} requires the terrain planner and its auto handoff ring')
    return reference


def optional_plan(environment):
    return (mode(environment) == 'auto' and environment.get(DIRECT) != '1'
            and environment.get(BYPASS) != '1' and environment.get(ONE_WAY) != '1'
            and environment.get(ASSEMBLED) != '1' and environment.get(READY_PLAN) != '1')


def plan_fallback(phase, error):
    print(f'Direct terrain {phase}: {error}. Using the regular World path.', file=sys.stderr, flush=True)


def redcap_mode(environment):
    value = environment.get(REDCAP_BODY, '0')
    if value not in ('0', '1', 'auto', 'early'):
        raise ValueError(f'{REDCAP_BODY} must be 0, 1, auto or early')
    return value


def prepare_redcap_cache(output, game, *, early=False):
    model = module('verify-redcap-body-shadow.py')
    projection = b''.join(struct.pack('<2h', *model.relative_projection(x, y, 0))
                          for x in range(32) for y in range(32))
    records, slices, sprites = [], [], {}
    first = 0
    for family, name in BODY_SPRITES.items():
        try:
            source = game/name
            digest = sha(source)
            frames = model.sprite_frames(source)
            if sha(source) != digest:
                raise ValueError('Sprite changed while cataloging it')
        except (OSError, ValueError) as error:
            print(f'Ordinary body type {family} unavailable: {error}', flush=True)
            continue
        records.append(struct.pack('<3I', family, first, len(frames)))
        slices.extend(struct.pack('<2I', size, checksum) for size, checksum, _ in frames)
        sprites[str(family)] = digest
        first += len(frames)
    if not records:
        raise ValueError('No installed ordinary body sprite is available')
    directory, catalog = b''.join(records), b''.join(slices)
    path = output/REDCAP_CACHE_NAME
    with path.open('xb') as stream:
        magic, version = (b'MNMOBC03', 3) if early else (b'MNMOBC02', 2)
        stream.write(struct.pack('<8s8I', magic, 40+len(projection)+len(directory)+len(catalog),
                                 version, 0x40209ca7, len(records), 0, 0, 0, 0))
        stream.write(projection)
        stream.write(directory)
        stream.write(catalog)
    proof = dict(cache=sha(path), sprites=sprites,
                 asset_paths={family: BODY_SPRITES[int(family)].as_posix() for family in sprites})
    effect_sprites = {}
    for sheet in range(1, 4):
        try:
            effect_sprites[str(sheet)] = sha(game/f'Sprites/effects{sheet}.spr')
        except OSError:
            continue
    proof['effect_sprites'] = effect_sprites
    if '2' in effect_sprites:
        proof['excalibur_sprite_sha256'] = effect_sprites['2']
    return proof


def admitted_body_families(game, proof):
    mask = 0
    for family, name in BODY_SPRITES.items():
        expected = proof['sprites'].get(str(family))
        if expected is None:
            continue
        try:
            current = sha(game/name)
        except OSError:
            current = None
        if current == expected:
            mask |= 1 << family
        else:
            print(f'Ordinary body type {family} sprite changed; using original append', flush=True)
    return mask


def build(output, bypass=False, *, queue=False):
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
    if bypass or queue:
        planner = [ROOT/path for path in (
            'tools/verify-live-terrain-world.cpp', 'apps/world-scene/live_terrain_world.cpp',
            'apps/world-scene/live_terrain_assembly.cpp', 'reconstruction/rendering/ground_picking.cpp',
            'reconstruction/rendering/sprite_visibility.cpp',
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
                   GetTickCount=0, Sleep=4, GetProcAddress=8, GetThreadTimes=20,
                   QueryPerformanceCounter=4, QueryPerformanceFrequency=4)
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
                    '/export:TerrainHandoffProducerBypassV1=_TerrainHandoffProducerBypassV1@4',
                    '/export:TerrainHandoffProducerBypassPeekV1=_TerrainHandoffProducerBypassPeekV1@4',
                    '/export:TerrainHandoffMapRevisionV1=_TerrainHandoffMapRevisionV1@0',
                    '/export:TerrainHandoffSyncHostPickV1=_TerrainHandoffSyncHostPickV1@0',
                    f'/out:{output/DLL}', obj, library], check=True)
    subprocess.run([*native_flags, *native, '-o', output/WORKER], check=True)
    hashes = dict(sources=sources, dll=sha(output/DLL), worker=sha(output/WORKER))
    if planner:
        libraries = shlex.split(subprocess.check_output(['pkg-config','--libs','Qt6Core'],text=True))
        subprocess.run([*native_flags, *qt, *planner, *libraries, '-o', output/PLANNER],check=True)
        hashes['planner' if bypass else 'queue_worker'] = sha(output/PLANNER)
    if any(sha(ROOT/path) != digest for path, digest in sources.items()):
        raise ValueError('Terrain handoff build sources changed during compilation')
    return hashes


def stage(root, original, patched, environment, *, resident_world=False):
    selection = mode(environment)
    bypass, sources, direct = plan_options(environment, resident_world)
    one_way = one_way_options(environment, direct)
    ready_plan = ready_plan_options(environment, one_way)
    assembled = environment.get(ASSEMBLED) == '1'
    queue = environment.get(WORLD_QUEUE, '0')
    if queue != '0' and not resident_world:
        raise ValueError('Live terrain queue observation requires the resident World')
    if selection=='0':
        return patched, {}
    if hashlib.sha256(original).hexdigest() != BUILD:
        if selection=='auto' and optional_plan(environment):
            print('Terrain cache unavailable for this executable.', flush=True)
            return patched, {}
        raise ValueError('Unsupported terrain handoff executable')
    game = root/'game'
    target = game/DLL
    if game.is_symlink() or target.exists() or target.is_symlink():
        raise ValueError('Unsafe or occupied terrain handoff DLL destination')
    output = root/'terrain-handoff'
    try:
        if bypass and optional_plan(environment):
            if output.exists() or output.is_symlink():
                raise ValueError('Occupied terrain handoff staging path')
            with tempfile.TemporaryDirectory(prefix='.terrain-plan-', dir=root) as scratch:
                staged_build = Path(scratch)/'build'
                try:
                    hashes = build(staged_build, bypass=True)
                except (OSError, ValueError, subprocess.SubprocessError) as error:
                    plan_fallback('staging failed', error)
                    bypass = sources = direct = one_way = False
                    hashes = build(output)
                else:
                    staged_build.rename(output)
        else:
            if queue in ('shadow', 'sort'):
                hashes = build(output, queue=True)
            else:
                hashes = build(output, bypass=True) if bypass else build(output)
        if queue in AUTOMATIC_QUEUES:
            if one_way or (assembled and queue in ASSEMBLED_QUEUES):
                hashes['queue_worker'] = hashes['planner']
            else:
                print('Automatic terrain queue shadow requires the direct terrain asset route.', flush=True)
                queue = '0'
        if queue != '0':
            with (output/QUEUE_NAME).open('xb') as channel:
                channel.truncate(QUEUE_BYTES)
                channel.write(struct.pack('<8sIIII', b'MNMWQT01', QUEUE_BYTES, 0, 0, QUEUE_MODES[queue]))
            hashes['world_queue'] = queue
        if bypass and (not one_way or ready_plan):
            with (output/PLAN_NAME).open('xb') as channel:
                os.posix_fallocate(channel.fileno(),0,PLAN_BYTES)
                channel.write(struct.pack('<8sI',b'MNMWTP01',PLAN_BYTES))
        if sources:
            with (output/SOURCE_NAME).open('xb') as channel:
                plan_references = direct and selection == 'auto' and environment.get(BYPASS) != '1'
                extent = READY_PLAN_BYTES if ready_plan else FORWARD_PLAN_BYTES if queue in FORWARD_QUEUES else ASSEMBLED_PLAN_BYTES if assembled else ASSET_BYTES if one_way else (
                    (DIRECT_PLAN_BYTES if plan_references else DIRECT_BYTES) if direct else SOURCE_BYTES)
                channel.truncate(extent)
                channel.write(struct.pack('<8sIII',b'MNMWTS02',extent,0,SOURCE_DATA))
                if direct:
                    channel.seek(SOURCE_BYTES)
                    channel.write(b'MNMWTD04' if queue in FORWARD_QUEUES else b'MNMWTD03' if assembled else b'MNMWTA01' if one_way else
                                  b'MNMWTD02' if plan_references else b'MNMWTD01')
                if ready_plan:
                    channel.seek(ASSET_BYTES)
                    channel.write(b'MNMWTAR1')
            hashes['native_sources'] = True
            if direct:
                hashes['native_direct'] = True
                if one_way:
                    hashes['native_terrain_one_way'] = True
                    if ready_plan:
                        hashes['native_terrain_ready_plan'] = True
                elif plan_references:
                    hashes['native_plan_references'] = True
                    if assembled:
                        hashes['native_terrain_assembly'] = True
        if selection=='auto':
            with (output/RING_NAME).open('xb') as channel:
                os.posix_fallocate(channel.fileno(),0,RING_BYTES)
                channel.write(struct.pack('<8sII',b'MNMTR001',RING_BYTES,RING_STRIDE))
        staged = module('prepare-shadow-experiment.py').add_import(
            patched, DLL, 'TerrainHandoffAnchor', b'.mnterre')
        shutil.copy2(output/DLL, target)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        if selection!='auto' or (bypass and not optional_plan(environment)):
            raise
        print(f'Terrain cache staging unavailable: {error}', flush=True)
        return patched, {}
    if bypass and selection=='auto':
        hashes['plan_map'] = planner_map(environment, bypass)
    policy = dict(version=2 if selection=='auto' else 1,
                  world_capture=environment.get(WORLD_CAPTURE)=='1',
                  redcap_shadow=environment.get(REDCAP_SHADOW)=='1', **hashes)
    if environment.get(WORLD_ASSEMBLY) == '1':
        policy['world_assembly_shadow'] = True
    if environment.get(WORLD_LAYOUT) == '1':
        policy['world_layout_shadow'] = True
    redcap = redcap_mode(environment)
    if redcap != '0':
        try:
            policy['redcap_cache'] = prepare_redcap_cache(output, game, early=redcap == 'early')
            if redcap == 'early':
                policy['redcap_early'] = True
            source = ROOT/'tools/verify-redcap-body-shadow.py'
            hashes['sources'][source.relative_to(ROOT).as_posix()] = sha(source)
        except (OSError, ValueError) as error:
            if redcap in ('1', 'early'):
                raise
            print(f'Ordinary body cache unavailable: {error}', flush=True)
    return staged, {'live_terrain_handoff': policy}


def validate(root, metadata, environment):
    policy = metadata.get('live_terrain_handoff')
    selection = mode(environment)
    version = policy.get('version') if policy else None
    if version not in {'0':(None,), '1':(1,), 'auto':(None,2)}[selection]:
        raise ValueError('Terrain handoff selection differs from the staged session')
    expected = plan_options(environment, metadata.get('resident_world') is True)
    if (redcap_mode(environment) == 'early') != bool(policy and policy.get('redcap_early')):
        raise ValueError('Early body selection differs from the staged session')
    if policy is None:
        if expected[0] and not optional_plan(environment):
            raise ValueError('Required terrain planner was not staged')
        return None
    capture = environment.get(WORLD_CAPTURE)=='1'
    actual = ('planner' in policy, policy.get('native_sources', False), policy.get('native_direct', False))
    if actual != expected and not (optional_plan(environment) and actual == (False, False, False)):
        raise ValueError('Terrain plan selection differs from the staged session')
    reference = planner_map(environment, expected[0]) if actual[0] else '0'
    if one_way_options(environment, actual[2]) != policy.get('native_terrain_one_way', False):
        raise ValueError('One-way terrain selection differs from the staged session')
    if ready_plan_options(environment, policy.get('native_terrain_one_way')) != policy.get('native_terrain_ready_plan', False):
        raise ValueError('One-way ready plan selection differs from the staged session')
    if (environment.get(ASSEMBLED) == '1') != policy.get('native_terrain_assembly', False):
        raise ValueError('Terrain assembly selection differs from the staged session')
    if reference != policy.get('plan_map', '0'):
        raise ValueError('Terrain planner map selection differs from the staged session')
    if capture != policy.get('world_capture', False):
        raise ValueError('Terrain World capture selection differs from the staged session')
    assembly = environment.get(WORLD_ASSEMBLY) == '1'
    if assembly != policy.get('world_assembly_shadow', False):
        raise ValueError('Terrain World assembly shadow selection differs from the staged session')
    if (environment.get(WORLD_LAYOUT) == '1') != policy.get('world_layout_shadow', False):
        raise ValueError('Terrain World layout shadow selection differs from the staged session')
    requested_queue = environment.get(WORLD_QUEUE, '0')
    actual_queue = policy.get('world_queue', '0')
    if requested_queue != actual_queue and not (requested_queue in AUTOMATIC_QUEUES and actual_queue == '0'):
        raise ValueError('Live terrain queue selection differs from the staged session')
    if (environment.get(REDCAP_SHADOW)=='1') != policy.get('redcap_shadow', False):
        raise ValueError('Redcap shadow selection differs from the staged session')
    if not root.resolve().is_relative_to(ROOT/'working'):
        raise ValueError('Unsupported terrain handoff session')
    directory = root/'terrain-handoff'
    if directory.is_symlink():
        raise ValueError('Redirected terrain handoff directory')
    dll, worker = root/'game'/DLL, directory/WORKER
    binaries = [(dll, policy['dll']), (worker, policy['worker'])]
    if 'world_queue' in policy:
        binaries.append((directory/PLANNER, policy['queue_worker']))
        channel = directory/QUEUE_NAME
        if channel.is_symlink() or not channel.is_file() or channel.stat().st_size != QUEUE_BYTES:
            raise ValueError('Invalid staged live terrain queue channel')
        with channel.open('rb') as file:
            header = file.read(28)
        if len(header)!=28:
            raise ValueError('Truncated staged live terrain queue channel')
        magic, length, state, ready, channel_mode, turn = struct.unpack('<8sIIIII', header)
        if (magic, length, state, channel_mode, turn) != (
                b'MNMWQT01', QUEUE_BYTES, 0, QUEUE_MODES[policy['world_queue']], 0) or ready not in (0, 1):
            raise ValueError('Stale or mismatched terrain queue channel')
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
    shadow = directory/WORLD_ASSEMBLY_NAME
    if assembly and (shadow.exists() or shadow.is_symlink()):
        raise ValueError('Stale or redirected terrain World assembly journal')
    layout = directory/WORLD_LAYOUT_NAME
    if policy.get('world_layout_shadow') and (layout.exists() or layout.is_symlink()):
        raise ValueError('Stale or redirected terrain World layout journal')
    redcap = directory/REDCAP_NAME
    if policy.get('redcap_shadow') and (redcap.exists() or redcap.is_symlink()):
        raise ValueError('Stale or redirected Redcap shadow journal')
    if version==2:
        channel=directory/RING_NAME
        if channel.is_symlink() or not channel.is_file() or channel.stat().st_size!=RING_BYTES:
            raise ValueError('Invalid staged terrain channel')
    return directory


def validate_plan(directory, policy):
    planner = directory/PLANNER
    if planner.is_symlink() or not planner.is_file() or sha(planner) != policy['planner']:
        raise ValueError('Staged terrain planner changed')
    channel = directory/PLAN_NAME
    one_way = policy.get('native_terrain_one_way')
    ready_plan = policy.get('native_terrain_ready_plan')
    if (not one_way or ready_plan) and (channel.is_symlink() or not channel.is_file() or channel.stat().st_size != PLAN_BYTES):
        raise ValueError('Invalid staged terrain plan channel')
    if policy.get('native_sources'):
        catalog = directory/SOURCE_NAME
        extent = READY_PLAN_BYTES if ready_plan else FORWARD_PLAN_BYTES if policy.get('world_queue') in FORWARD_QUEUES else ASSEMBLED_PLAN_BYTES if policy.get('native_terrain_assembly') else ASSET_BYTES if one_way else (
            (DIRECT_PLAN_BYTES if policy.get('native_plan_references') else DIRECT_BYTES)
            if policy.get('native_direct') else SOURCE_BYTES)
        if catalog.is_symlink() or not catalog.is_file() or catalog.stat().st_size != extent:
            raise ValueError('Invalid staged terrain source catalog')


def plan_ready(directory, policy):
    if policy.get('native_terrain_one_way'):
        with (directory/SOURCE_NAME).open('rb', buffering=0) as channel:
            channel.seek(SOURCE_BYTES)
            return channel.read(12) == struct.pack('<8sI', b'MNMWTA01', 1)
    with (directory/PLAN_NAME).open('rb', buffering=0) as channel:
        header = channel.read(56)
    return (len(header) == 56 and
            header[:12] == struct.pack('<8sI', b'MNMWTP01', PLAN_BYTES) and
            bool(struct.unpack_from('<I', header, 52)[0] & 1))


def authorize(root, metadata, environment):
    environment.pop(WIRE, None)
    environment.pop(WORLD_WIRE, None)
    environment.pop(QUEUE_WIRE, None)
    environment.pop(QUEUE_PROFILE_WIRE, None)
    environment.pop(EARLY_APPEND_WIRE, None)
    environment.pop(REDCAP_WIRE, None)
    environment.pop(REDCAP_CACHE_WIRE, None)
    environment.pop(BODY_FAMILY_WIRE, None)
    environment.pop(BODY_SHADOW_FAMILY_WIRE, None)
    environment.pop(PLAN_WIRE, None)
    environment.pop(PLAN_MAP_WIRE, None)
    environment.pop(PLAN_AUTO_WIRE, None)
    environment.pop(SOURCE_WIRE, None)
    environment.pop(LIGHT_WIRE, None)
    environment.pop(RING, None)
    ready = environment.pop(PLAN_READY, None)
    directory = validate(root, metadata, environment)
    if directory is None:
        return
    redcap = redcap_mode(environment)
    if redcap != '0':
        try:
            proof = metadata['live_terrain_handoff'].get('redcap_cache')
            path = directory/REDCAP_CACHE_NAME
            if not proof or path.is_symlink() or sha(path) != proof['cache']:
                raise ValueError('Missing or changed ordinary body cache')
            mask = admitted_body_families(root/'game', proof)
            if not mask or (redcap == 'early' and not mask & (1 << 10)):
                raise ValueError('Required ordinary body sprite is unavailable')
            environment[REDCAP_CACHE_WIRE] = 'Z:'+str(path.resolve()).replace('/', chr(92))
            environment[BODY_FAMILY_WIRE] = f'{mask:08x}'
        except (OSError, ValueError) as error:
            if redcap in ('1', 'early'):
                raise
            print(f'Ordinary body cache not admitted: {error}', flush=True)
    automatic = mode(environment) == 'auto'
    window = 'Z:'+str(directory.resolve()).replace('/', chr(92))+chr(92)
    if automatic:
        environment[RING] = window+RING_NAME
    else:
        environment[WIRE] = window+'journal.bin'
        if environment.get(WORLD_CAPTURE) == '1':
            environment[WORLD_WIRE] = window+WORLD_NAME
        if environment.get(REDCAP_SHADOW) == '1':
            environment[REDCAP_WIRE] = window+REDCAP_NAME
            environment[BODY_SHADOW_FAMILY_WIRE] = f'{sum(1 << family for family in BODY_SPRITES):08x}'
    shared_light = metadata.get('minimap_host_terrain', {}).get('shared_light')
    if automatic and shared_light and environment.get('MNM_LIVE_SCENE_MANIFEST'):
        from minimap_host_launch import LIGHT_NAME
        environment[LIGHT_WIRE] = 'Z:' + str(root/LIGHT_NAME).replace('/', chr(92))
    policy = metadata['live_terrain_handoff']
    if 'world_queue' in policy and (policy['world_queue'] not in AUTOMATIC_QUEUES or shared_light):
        environment[QUEUE_WIRE] = window+QUEUE_NAME
    if (shared_light and policy.get('world_queue') == 'auto-assemble'
            and (environment.get(EARLY_APPEND) in ('1', '2', '3') or
                 (environment.get(EARLY_APPEND) == '4' and environment.get('MNM_TERRAIN_APPEND_TICK')))):
        environment[EARLY_APPEND_WIRE] = window+EARLY_APPEND_NAME
    if 'planner' not in policy:
        return
    if automatic and ready != '1':
        if optional_plan(environment):
            return
        raise ValueError('Required terrain planner was not supervised')
    try:
        validate_plan(directory, policy)
        if automatic and not plan_ready(directory, policy):
            raise ValueError('Terrain planner is no longer ready')
    except (OSError, ValueError) as error:
        if not optional_plan(environment):
            raise
        plan_fallback('authorization failed', error)
        return
    if not policy.get('native_terrain_one_way') or policy.get('native_terrain_ready_plan'):
        environment[PLAN_WIRE] = window+PLAN_NAME
    if environment.get(QUEUE_PROFILE) == '1' and (policy.get('native_terrain_one_way') or policy.get('native_terrain_assembly')):
        environment[QUEUE_PROFILE_WIRE] = window+QUEUE_PROFILE_NAME
    if metadata.get('minimap_host_terrain', {}).get('shared_light'):
        from minimap_host_launch import LIGHT_NAME
        environment[LIGHT_WIRE] = 'Z:' + str(root/LIGHT_NAME).replace('/', '\\')
    reference = policy.get('plan_map')
    if reference and not policy.get('native_terrain_one_way'):
        environment[PLAN_MAP_WIRE] = '2' if reference == 'compare' else '1'
        if reference == 'cache' and policy.get('native_direct') and environment.get(BYPASS) != '1':
            environment[PLAN_AUTO_WIRE] = '1'
    if policy.get('native_sources'):
        environment[SOURCE_WIRE] = window+SOURCE_NAME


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


def stop_planner(process):
    if process.poll() is None:
        process.terminate()
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        process.kill()
        process.wait(timeout=5)


@contextlib.contextmanager
def supervise_plan(root, directory, policy, environment, *, shared_light=False):
    environment.pop(PLAN_READY, None)
    with contextlib.ExitStack() as stack:
        if 'planner' in policy:
            try:
                validate_plan(directory, policy)
                log = stack.enter_context((directory/'planner.log').open('x'))
                if policy.get('native_terrain_one_way'):
                    arguments = [directory/PLANNER, '--serve-sources', directory/SOURCE_NAME, root/'game']
                    if policy.get('native_terrain_ready_plan'):
                        if not shared_light:
                            raise ValueError('One-way ready plan requires shared published light')
                        from minimap_host_launch import LIGHT_NAME
                        arguments.extend((directory/PLAN_NAME, directory/RING_NAME, root/LIGHT_NAME))
                else:
                    arguments = [directory/PLANNER, '--serve', directory/PLAN_NAME, root/'game']
                    if policy.get('native_sources'):
                        arguments.append(directory/SOURCE_NAME)
                    reference = policy.get('plan_map')
                    if reference:
                        arguments.extend(('--map-ring', directory/RING_NAME))
                    if shared_light:
                        from minimap_host_launch import LIGHT_NAME
                        arguments.extend(('--published-light', root/LIGHT_NAME))
                    if policy.get('world_queue') in FORWARD_QUEUES:
                        if not shared_light:
                            raise RuntimeError('Forward World assembly requires shared published light')
                        arguments.extend(('--forward-queue', directory/QUEUE_NAME))
                    if reference == 'compare':
                        arguments.append('--compare')
                process = subprocess.Popen(arguments, stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
                stack.callback(stop_planner, process)
                if mode(environment) == 'auto':
                    deadline = time.monotonic()+3
                    while process.poll() is None and not plan_ready(directory, policy) and time.monotonic()<deadline:
                        time.sleep(.005)
                    if process.poll() is not None or not plan_ready(directory, policy):
                        raise RuntimeError('Terrain planner failed to start')
                    environment[PLAN_READY] = '1'
                    stack.callback(environment.pop, PLAN_READY, None)
            except (OSError, ValueError, RuntimeError) as error:
                if not optional_plan(environment):
                    raise
                stack.close()
                plan_fallback('startup failed', error)
        yield


@contextlib.contextmanager
def supervise_queue(root, directory, policy, *, shared_light=False):
    if policy.get('world_queue', '0') in ('0', *FORWARD_QUEUES):
        yield
        return
    channel = directory/QUEUE_NAME
    if policy['world_queue'] in AUTOMATIC_QUEUES:
        if not shared_light:
            print('Automatic terrain queue shadow requires shared published light.', flush=True)
            yield
            return
        from minimap_host_launch import LIGHT_NAME
        command = [directory/PLANNER, '--serve-queue-shadow', channel, root/'game',
                   directory/RING_NAME, root/LIGHT_NAME]
    else:
        command = [directory/PLANNER, '--serve-queue', channel, root/'game']
        if policy.get('world_layout_shadow'):
            command.append('--layout-shadow')
    with (directory/'queue.log').open('x') as log:
        try:
            process = subprocess.Popen(command,
                                       stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT)
        except OSError as error:
            print(f'Live terrain queue worker unavailable: {error}', file=sys.stderr, flush=True)
            yield
            return
        closing = threading.Event()

        def watch():
            process.wait()
            if not closing.is_set():
                fd = os.open(channel, os.O_WRONLY | os.O_NOFOLLOW)
                try:
                    os.pwrite(fd, struct.pack('<I', 0), QUEUE_READY_AT)
                finally:
                    os.close(fd)
                print('Live terrain queue worker stopped. See terrain-handoff/queue.log.', file=sys.stderr, flush=True)

        watcher = threading.Thread(target=watch)
        watcher.start()
        try:
            deadline = time.monotonic()+3
            with channel.open('rb', buffering=0) as mapped:
                while process.poll() is None and time.monotonic()<deadline:
                    mapped.seek(QUEUE_READY_AT)
                    if mapped.read(4)==struct.pack('<I', 1):
                        break
                    time.sleep(.005)
            yield
        finally:
            closing.set()
            stop_planner(process)
            watcher.join(timeout=5)


@contextlib.contextmanager
def supervise(root, metadata, environment):
    directory = validate(root, metadata, environment)
    if directory is None:
        yield
        return
    policy = metadata['live_terrain_handoff']
    if mode(environment)=='auto':
        from ordinary_route_launch import AUTOMATIC_SLOT
        navigation = metadata.get('ordinary_route', {}).get('slot') == AUTOMATIC_SLOT
        shared_light = metadata.get('minimap_host_terrain', {}).get('shared_light', False)
        with (supervise_ring(directory, environment, navigation=navigation),
              supervise_plan(root, directory, policy, environment, shared_light=shared_light),
              supervise_queue(root, directory, policy, shared_light=shared_light)):
            yield
        return
    with (supervise_plan(root, directory, policy, environment),
          supervise_queue(root, directory, policy), (directory/'native.log').open('x') as log):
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
    choice = parser.add_mutually_exclusive_group()
    choice.add_argument('--bypass',action='store_true')
    choice.add_argument('--queue',action='store_true')
    arguments = parser.parse_args()
    print(build(arguments.build.resolve(),arguments.bypass,queue=arguments.queue))
