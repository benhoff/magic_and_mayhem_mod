"""Stage the opt-in primary scheduler program."""
from contextlib import contextmanager
import os
from pathlib import Path
import platform
import struct
import subprocess
import sys
import time

from primary_ai_launch import SOURCE, digest

ROOT = Path(__file__).resolve().parents[1]
MODE = 'MNM_OWNER_NATIVE_SLICE'
CHANNEL = 'MNM_OWNER_COUNT_SLICE_CHANNEL'
CACHE_CHANNEL = 'MNM_OWNER_COUNT_CACHE_CHANNEL'
CACHE = 'owner-count-cache-v1.bin'
CACHE_BYTES = 364
CACHE_PREFIX = struct.pack('<3I', 0x3143434d, 1, CACHE_BYTES)
READY = 'MNM_OWNER_COUNT_SLICE_READY'
FILE = 'owner-count-slice-v1.bin'
WORKER = 'mnm-owner-count-slice-worker'
SIZE = 452
PREFIX = struct.pack('<3I', 0x3153434d, 1, SIZE)


def selected(metadata, env):
    if CHANNEL in env or CACHE_CHANNEL in env:
        raise ValueError('The launcher owns the owner count slice channel')
    mode = env.get(MODE, '0')
    if mode not in ('0', '1', 'cached'):
        raise ValueError(f'{MODE} must be 0, 1 or cached')
    if mode == '0':
        return False
    if (sys.platform != 'linux' or platform.machine() != 'aarch64'
            or sys.byteorder != 'little' or metadata.get('source_sha256') != SOURCE
            or metadata.get('origin') != 'menu_action_bridge'
            or not metadata.get('resident_world') or not metadata.get('native_render')
            or metadata.get('rts_controls_mode') not in (('1', 'selection') if mode == 'cached' else ('1',))
            or metadata.get('navigation_performance')):
        raise ValueError('The owner count slice needs an unprofiled Linux ARM64 resident No-CD launch with compatible RTS controls')
    return mode


def header(ready):
    return PREFIX + struct.pack('<I', ready) + bytes(SIZE - 16)


def stage(root, metadata, env):
    mode = selected(metadata, env)
    if not mode:
        return {}
    worker = root/WORKER
    try:
        subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra',
                        '-Werror', str(ROOT/'tools/owner-count-slice-worker.cpp'),
                        '-o', str(worker)], check=True)
        if mode == 'cached':
            subprocess.run([worker, '--cache', root/CACHE], check=True)
            return {'owner_count_cache': digest(root/CACHE)}
    except (OSError, subprocess.CalledProcessError) as error:
        print(f'Owner count slice worker unavailable. {error}', file=sys.stderr)
        return {}
    fd = os.open(root/FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(header(0))
    return {'owner_count_slice': digest(worker)}


def validate(root, metadata, env, ready):
    selection = selected(metadata, env)
    staged = metadata.get('owner_count_slice')
    if staged is None:
        return None
    worker, channel = root/WORKER, root/FILE
    if (selection != '1' or not root.is_relative_to(ROOT/'working')
            or worker.is_symlink() or channel.is_symlink()
            or digest(worker) != staged or channel.read_bytes() != header(ready)):
        raise ValueError('Owner count slice staging differs from its admitted policy')
    return worker, channel


def authorize(root, metadata, env):
    ready = env.pop(READY, None)
    if selected(metadata, env) == 'cached':
        staged = metadata.get('owner_count_cache')
        if staged is None:
            return
        cache = root/CACHE
        if (not root.is_relative_to(ROOT/'working') or cache.is_symlink()
                or digest(cache) != staged):
            raise ValueError('Owner count cache differs from staging')
        image = cache.read_bytes()
        if len(image) != CACHE_BYTES or not image.startswith(CACHE_PREFIX):
            raise ValueError('Owner count cache has an invalid wire header')
        env[CACHE_CHANNEL] = 'Z:' + str(cache).replace('/', chr(92))
        return
    if ready != '1':
        return
    paths = validate(root, metadata, env, 1)
    if paths is None:
        raise ValueError('Owner count slice worker readiness needs staged resources')
    env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))


@contextmanager
def supervise(root, metadata, env):
    env.pop(READY, None)
    paths = validate(root, metadata, env, 0)
    if paths is None:
        yield
        return
    worker, channel = paths
    child = None
    try:
        try:
            child = subprocess.Popen([worker, channel], stdin=subprocess.DEVNULL)
            deadline = time.monotonic() + 2
            with channel.open('rb', buffering=0) as stream:
                while child.poll() is None and time.monotonic() < deadline:
                    stream.seek(12)
                    if stream.read(4) == struct.pack('<I', 1):
                        env[READY] = '1'
                        break
                    time.sleep(.005)
        except OSError as error:
            print(f'Owner count slice worker unavailable. {error}', file=sys.stderr)
        yield
    finally:
        env.pop(READY, None)
        if child is not None and child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=1)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
