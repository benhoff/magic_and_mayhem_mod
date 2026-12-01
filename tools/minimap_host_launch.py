"""Stage and supervise the optional host minimap terrain service."""
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
NAME = 'minimap-terrain.bin'
WORKER = 'minimap-terrain-worker'
WAKE_SUFFIX = '.reply-wake-v1'
WAKE_FILE = 'notify'
WAKE_HEADER = struct.pack('<8s8x', b'MNMACK01')
LIGHT_NAME = 'published-light.bin'
LIGHT_SIZE = 64 + 128**2 * 16
LIGHT_HEADER = struct.pack('<8sI52x', b'MNMLIT01', LIGHT_SIZE)
SOURCES = ('compat/legacy/minimap_terrain_worker.cpp', 'renderer/minimap/minimap.cpp',
           'renderer/minimap/minimap.hpp', 'renderer/minimap/overlays.cpp',
           'renderer/minimap/overlays.hpp', 'protocols/include/mnm/minimap_terrain_v1.h',
           'protocols/include/mnm/minimap_composition_v3.h',
           'protocols/include/mnm/minimap_visibility_v4.h',
           'protocols/include/mnm/world_reply_wake_v1.h',
           'protocols/include/mnm/published_light_v1.h',
           'protocols/include/mnm/published_light_reader.hpp',
           'protocols/include/mnm/terrain_handoff_v1.h',
           'reconstruction/rendering/published_visibility.hpp',
           'reconstruction/rendering/minimap_ping.h',
           'tools/minimap_host_launch.py')
SIZE = 128 + 3 * 256**2 + 2 * 2048 * 256 + 8 * 256**2
COMPOSITION_CREATURES = 16 + 9 + 4 * 255
COMPOSITION_BORDER = COMPOSITION_CREATURES + 3 * 1024
COMPOSITION_SIZE = SIZE + 4 * (COMPOSITION_BORDER + 4 + 2 * 64 + 1)


def channel_format(mode, shared_light=False):
    if shared_light:
        return b'MNMMAP05', 5, COMPOSITION_SIZE + 16
    if mode in ('compose', 'compose-timing', 'compose-compare'):
        return b'MNMMAP04', 4, COMPOSITION_SIZE
    return b'MNMMAP01', 1, SIZE


def supported_host():
    return sys.platform == 'linux' and sys.byteorder == 'little'


def selection(environment):
    value = environment.get('MNM_MINIMAP_HOST', 'off')
    if value not in ('off', 'native', 'compare', 'timing', 'compose', 'compose-timing', 'compose-compare'):
        raise ValueError('MNM_MINIMAP_HOST must be off, native, compare, timing, compose, compose-compare or compose-timing')
    return value


def reply_wake_requested(environment, shared_light):
    value = environment.get('MNM_MINIMAP_REPLY_WAKE', '1' if shared_light else '0')
    if value not in ('0', '1'):
        raise ValueError('MNM_MINIMAP_REPLY_WAKE must be 0 or 1')
    return value == '1'


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def shared_light_enabled(metadata, mode):
    return mode == 'compose' and metadata.get('live_terrain_handoff', {}).get('plan_map') == 'cache'


def stage(root, original, metadata, environment):
    mode = selection(environment)
    if mode == 'off':
        return {}
    shared_light = shared_light_enabled(metadata, mode)
    reply_wake = reply_wake_requested(environment, shared_light)
    if (not supported_host()
            or metadata.get('native_minimap_takeover') is not True
            or metadata.get('resident_world') is not True or metadata.get('directplay_dx6') is None
            or environment.get('MNM_MINIMAP_BATCH_STORES', '1') != '1'):
        raise ValueError('The native minimap requires little-endian Linux, resident play, DirectPlay staging and batch stores')
    from minimap_backend_launch import load
    exporter = load('minimap_host_offsets', 'tools/export-menu-support.py')
    offset = exporter.image_offset(original, 0x554e00, 6)
    if original[offset:offset+6] != bytes.fromhex('81ec84000000'):
        raise ValueError('Unsupported minimap background loader')
    if mode in ('compose', 'compose-timing', 'compose-compare'):
        boundaries = [(0x555c3c, '8b86a4000000'), (0x555dde, 'a1e4496a008b96be000000'),
                      (0x555c69, 'e8e2dbffff'), (0x555cb2, '8bbe96650000'),
                      (0x555cf6, '8b8e8e650000')]
        boundaries.extend((address, '5f5e5d5b83c428c3')
                          for address in (0x552b41, 0x552f14, 0x5532e4, 0x5536b4))
        if mode == 'compose-compare':
            boundaries.append((0x555d14, '39aee6610000'))
        for address, signature in boundaries:
            expected = bytes.fromhex(signature)
            offset = exporter.image_offset(original, address, len(expected))
            if original[offset:offset+len(expected)] != expected:
                raise ValueError('Unsupported minimap composition boundary')
    sources = {name: digest(ROOT/name) for name in SOURCES}
    worker = root/WORKER
    if os.path.lexists(worker):
        raise ValueError('Stale host minimap worker')
    subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                    *(str(ROOT/name) for name in SOURCES if name.endswith('.cpp')),
                    '-o', worker], check=True)
    if any(digest(ROOT/name) != sha for name, sha in sources.items()):
        raise ValueError('Host minimap source changed during build')
    policy = dict(mode=mode, worker_sha256=digest(worker), sources=sources)
    if reply_wake:
        policy['reply_wake'] = True
    if shared_light:
        policy['shared_light'] = True
    return dict(minimap_host_terrain=policy)


def validate(root, metadata, environment):
    mode = selection(environment)
    policy = metadata.get('minimap_host_terrain')
    if policy is None and mode == 'off':
        return None
    if (mode == 'off' or not isinstance(policy, dict) or policy.get('mode') != mode
            or metadata.get('native_minimap_takeover') is not True
            or metadata.get('resident_world') is not True or metadata.get('directplay_dx6') is None
            or environment.get('MNM_MINIMAP_BATCH_STORES', '1') != '1'):
        raise ValueError('Host minimap selection differs from staging')
    shared_light = shared_light_enabled(metadata, mode)
    if policy.get('shared_light', False) != shared_light:
        raise ValueError('Published minimap light selection differs from staging')
    if policy.get('reply_wake', False) != reply_wake_requested(environment, shared_light):
        raise ValueError('Minimap reply wake selection differs from staging')
    worker = root/WORKER
    if worker.is_symlink() or not worker.is_file() or digest(worker) != policy['worker_sha256']:
        raise ValueError('Host minimap worker changed after staging')
    if policy['sources'] != {name: digest(ROOT/name) for name in SOURCES}:
        raise ValueError('Host minimap source differs from staging')
    return mode


def authorize(root, metadata, environment):
    environment.pop('MNM_MINIMAP_HOST_CHANNEL', None)
    environment.pop('MNM_MINIMAP_HOST_CHECK', None)
    environment.pop('MNM_MINIMAP_HOST_TIMING', None)
    environment.pop('MNM_MINIMAP_HOST_REPLY_WAKE', None)
    mode = validate(root, metadata, environment)
    if mode is None:
        return
    shared_light = shared_light_enabled(metadata, mode)
    magic, version, size = channel_format(mode, shared_light)
    path = root/NAME
    if path.is_symlink() or not path.is_file() or path.stat().st_size != size:
        raise ValueError('Missing supervised minimap terrain channel')
    with path.open('rb') as source:
        header = source.read(128)
    if header != struct.pack('<8s3I108x', magic, version, size, 1):
        raise ValueError('Minimap terrain worker is unready or channel is stale')
    if shared_light:
        light = root/LIGHT_NAME
        if light.is_symlink() or not light.is_file() or light.stat().st_size != LIGHT_SIZE:
            raise ValueError('Missing supervised published light')
        with light.open('rb') as source:
            if source.read(len(LIGHT_HEADER)) != LIGHT_HEADER:
                raise ValueError('Published light is stale')
    profile = root/'game/minimap-host-profile.bin'
    if os.path.lexists(profile):
        raise ValueError('Stale minimap terrain profile')
    environment['MNM_MINIMAP_HOST_CHANNEL'] = 'Z:' + str(path).replace('/', '\\')
    if metadata['minimap_host_terrain'].get('reply_wake'):
        environment['MNM_MINIMAP_HOST_REPLY_WAKE'] = '1'
    if mode == 'compare':
        environment['MNM_MINIMAP_HOST_CHECK'] = '1'
    elif mode == 'compose-compare':
        environment['MNM_MINIMAP_HOST_CHECK'] = '2'
    if mode == 'timing':
        environment['MNM_MINIMAP_HOST_TIMING'] = '1'
    elif mode == 'compose-timing':
        environment['MNM_MINIMAP_HOST_TIMING'] = '2'


@contextmanager
def supervise(root, metadata, environment):
    mode = validate(root, metadata, environment)
    if mode is None:
        yield
        return
    shared_light = shared_light_enabled(metadata, mode)
    magic, version, size = channel_format(mode, shared_light)
    path = root/NAME
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(struct.pack('<8s3I', magic, version, size, 0))
        stream.truncate(size)
    arguments = [root/WORKER]
    if metadata['minimap_host_terrain'].get('reply_wake'):
        try:
            wake = root/(NAME + WAKE_SUFFIX)
            wake.mkdir(mode=0o700)
            fd = os.open(wake/WAKE_FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
            with os.fdopen(fd, 'wb') as stream:
                stream.write(WAKE_HEADER)
            arguments.append('--reply-wake')
        except OSError:
            # Optional signalling can fail without preventing the polling route.
            pass
    arguments.append(path)
    if shared_light:
        light = root/LIGHT_NAME
        fd = os.open(light, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
        with os.fdopen(fd, 'wb') as stream:
            stream.write(LIGHT_HEADER)
            stream.truncate(LIGHT_SIZE)
        arguments.append(light)
    with (root/'minimap-terrain-worker.log').open('xb') as log:
        worker = subprocess.Popen(arguments, stdin=subprocess.DEVNULL,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 3
            with path.open('rb', buffering=0) as source:
                while True:
                    source.seek(16)
                    if source.read(4) == b'\1\0\0\0':
                        break
                    if worker.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError('Minimap terrain worker failed to start')
                    time.sleep(.005)
            yield
        finally:
            worker.terminate()
            try:
                worker.wait(timeout=3)
            except subprocess.TimeoutExpired:
                worker.kill()
                worker.wait(timeout=3)
