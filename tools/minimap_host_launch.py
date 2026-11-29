"""Stage and supervise the optional host minimap terrain service."""
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import platform
import struct
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
NAME = 'minimap-terrain.bin'
WORKER = 'minimap-terrain-worker'
SOURCES = ('compat/legacy/minimap_terrain_worker.cpp', 'renderer/minimap/minimap.cpp',
           'renderer/minimap/minimap.hpp', 'protocols/include/mnm/minimap_terrain_v1.h',
           'tools/minimap_host_launch.py')
SIZE = 128 + 3 * 256**2 + 2 * 2048 * 256 + 8 * 256**2


def selection(environment):
    value = environment.get('MNM_MINIMAP_HOST', 'off')
    if value not in ('off', 'native', 'compare', 'timing'):
        raise ValueError('MNM_MINIMAP_HOST must be off, native, compare or timing')
    return value


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def stage(root, original, metadata, environment):
    mode = selection(environment)
    if mode == 'off':
        return {}
    if (platform.machine() != 'aarch64' or metadata.get('native_minimap_takeover') is not True
            or metadata.get('resident_world') is not True or metadata.get('directplay_dx6') is None
            or environment.get('MNM_MINIMAP_BATCH_STORES', '1') != '1'):
        raise ValueError('Host minimap terrain requires ARM64 resident play, DirectPlay staging and batch stores')
    from minimap_backend_launch import load
    exporter = load('minimap_host_offsets', 'tools/export-menu-support.py')
    offset = exporter.image_offset(original, 0x554e00, 6)
    if original[offset:offset+6] != bytes.fromhex('81ec84000000'):
        raise ValueError('Unsupported minimap background loader')
    sources = {name: digest(ROOT/name) for name in SOURCES}
    worker = root/WORKER
    if os.path.lexists(worker):
        raise ValueError('Stale host minimap worker')
    subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                    *(str(ROOT/name) for name in SOURCES if name.endswith('.cpp')),
                    '-o', worker], check=True)
    if any(digest(ROOT/name) != sha for name, sha in sources.items()):
        raise ValueError('Host minimap source changed during build')
    return dict(minimap_host_terrain=dict(mode=mode, worker_sha256=digest(worker), sources=sources))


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
    mode = validate(root, metadata, environment)
    if mode is None:
        return
    path = root/NAME
    if path.is_symlink() or not path.is_file() or path.stat().st_size != SIZE:
        raise ValueError('Missing supervised minimap terrain channel')
    with path.open('rb') as source:
        header = source.read(128)
    if header != struct.pack('<8s3I108x', b'MNMMAP01', 1, SIZE, 1):
        raise ValueError('Minimap terrain worker is unready or channel is stale')
    profile = root/'game/minimap-host-profile.bin'
    if os.path.lexists(profile):
        raise ValueError('Stale minimap terrain profile')
    environment['MNM_MINIMAP_HOST_CHANNEL'] = 'Z:' + str(path).replace('/', '\\')
    if mode == 'compare':
        environment['MNM_MINIMAP_HOST_CHECK'] = '1'
    if mode == 'timing':
        environment['MNM_MINIMAP_HOST_TIMING'] = '1'


@contextmanager
def supervise(root, metadata, environment):
    if validate(root, metadata, environment) is None:
        yield
        return
    path = root/NAME
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(struct.pack('<8s3I', b'MNMMAP01', 1, SIZE, 0))
        stream.truncate(SIZE)
    with (root/'minimap-terrain-worker.log').open('xb') as log:
        worker = subprocess.Popen([root/WORKER, path], stdin=subprocess.DEVNULL,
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
