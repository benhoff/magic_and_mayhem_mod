"""Stage and supervise the universal ARM64 pathfinding worker in an owned No-CD session."""
from contextlib import contextmanager
import fcntl
import hashlib
import os
from pathlib import Path
import platform
import shutil
import struct
import subprocess
import sys
import time
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[1]
MODE = 'MNM_NATIVE_PATHFINDING'
CHANNEL = 'MNM_PATHFINDING_CHANNEL'
WAKE_ACTIVE = 'MNM_PATHFINDING_WAKE_ACTIVE'
READY_ENV = 'MNM_PATHFINDING_READY'
WORKER = 'mnm-pathfinding-worker'
FILE = 'pathfinding-v1.bin'
WAKE_FILE = FILE + '.request-wake-v1'
WAKE_MAGIC = 0x31574650
WAKE_HEADER = struct.pack('<6I', WAKE_MAGIC, 1, 0, 0, 0, 0)
MAGIC = 0x3146504d
VERSION = 1
HEADER_WORDS = 80
HEADER_BYTES = HEADER_WORDS * 4
ROUTE_BYTES = 0x20c
REG_PATH_BYTES = 52 * 4
PAYLOAD_CAP = 5 * 1024 * 1024
SIZE = HEADER_BYTES + ROUTE_BYTES + REG_PATH_BYTES + PAYLOAD_CAP
HEADER_PREFIX = struct.Struct('<8I')
SOURCE = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'


class PathfindingPolicy(NamedTuple):
    mode: int
    wake: bool


def supported(metadata, env):
    if env.get('MNM_ORDINARY_ROUTE') in ('1', 'auto'):
        return False
    return (sys.platform == 'linux' and platform.machine() == 'aarch64'
            and sys.byteorder == 'little' and metadata.get('source_sha256') == SOURCE
            and metadata.get('origin') == 'menu_action_bridge'
            and metadata.get('resident_world') and metadata.get('native_render')
            and metadata.get('rts_controls_mode') in ('1', 'selection')
            and not metadata.get('navigation_performance'))


def policy(metadata, env):
    if any(key in env for key in (CHANNEL, WAKE_ACTIVE)):
        raise ValueError('The launcher owns the native pathfinding channel path')
    request = env.get(MODE, '0')
    if request not in ('0', '1', 'shadow', 'auto'):
        raise ValueError(f'{MODE} must be 0, 1, shadow or auto')
    if request == '0':
        return None
    available = supported(metadata, env)
    if request == 'auto':
        if not available:
            return None
        request = '1'
    elif not available:
        raise ValueError('Native pathfinding requires the No-CD Linux ARM64 resident launch with RTS controls')
    return PathfindingPolicy(1 if request == 'shadow' else 2, True)


def active_requested(metadata, env):
    try:
        return policy(metadata, env) is not None
    except ValueError:
        return False


def header(mode, ready=0):
    return HEADER_PREFIX.pack(MAGIC, VERSION, SIZE, mode, ready, 0, 0, 0)


def digest(path):
    with path.open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def prepare_worker(root):
    build = ROOT / 'working/build/live-movement-replay'
    build.mkdir(parents=True, exist_ok=True)
    lock_path = build / '.mnm-pathfinding-worker.build.lock'
    with lock_path.open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        built = build / WORKER
        if not built.is_file():
            generator = ['-G', 'Ninja'] if shutil.which('ninja') else []
            subprocess.run(['cmake', '-S', str(ROOT / 'apps/live-movement-replay'),
                            '-B', str(build), *generator, '-DCMAKE_BUILD_TYPE=RelWithDebInfo'],
                           check=True)
            subprocess.run(['cmake', '--build', str(build), '--target', WORKER], check=True)
        staged = root / WORKER
        shutil.copy2(built, staged)
        return staged


def stage(root, metadata, env):
    selection = policy(metadata, env)
    if selection is None:
        return {}
    try:
        worker = prepare_worker(root)
    except (OSError, subprocess.CalledProcessError) as error:
        print(f'Native pathfinding worker unavailable. Using in-process pathfinding. {error}',
              file=sys.stderr)
        return {}
    fd = os.open(root / FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as out:
        out.write(header(selection.mode))
        out.truncate(SIZE)
    staged = dict(mode=selection.mode, size=SIZE, worker_sha256=digest(worker), request_wake=selection.wake)
    if selection.wake:
        fd = os.open(root / WAKE_FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, 'wb') as out:
            out.write(WAKE_HEADER)
    return {'native_pathfinding': staged}


def validate(root, metadata, env, ready):
    selection = policy(metadata, env)
    staged = metadata.get('native_pathfinding')
    if staged is None:
        return None
    if selection is None:
        raise ValueError('Native pathfinding staging differs from its admitted policy')
    channel, worker = root / FILE, root / WORKER
    wake = root / WAKE_FILE if selection.wake else None
    if (selection.mode != staged['mode'] or staged.get('size') != SIZE
            or not root.is_relative_to(ROOT / 'working')
            or channel.is_symlink() or worker.is_symlink()
            or channel.stat().st_size != SIZE
            or digest(worker) != staged['worker_sha256']):
        raise ValueError('Native pathfinding staging differs from its admitted policy')
    if bool(wake) != staged.get('request_wake', False) or (
            wake is not None and (wake.is_symlink() or wake.read_bytes() != WAKE_HEADER)):
        raise ValueError('Native pathfinding wake file differs from its admitted policy')
    with channel.open('rb', buffering=0) as source:
        if source.read(HEADER_PREFIX.size) != header(selection.mode, ready):
            raise ValueError('Native pathfinding channel is incompatible or already used')
    return worker, channel, wake, selection


def authorize(root, metadata, env):
    if env.get(READY_ENV) != '1':
        policy(metadata, env)
        return
    paths = validate(root, metadata, env, 1)
    if paths is None:
        raise ValueError('Native pathfinding worker readiness needs staged resources')
    env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))
    if paths[3].wake:
        env[WAKE_ACTIVE] = '1'


@contextmanager
def supervise(root, metadata, env):
    env.pop(READY_ENV, None)
    paths = validate(root, metadata, env, 0)
    if paths is None:
        yield
        return
    worker, channel, wake, _ = paths
    child = None
    try:
        try:
            command = [str(worker), str(channel), str(os.getpid())]
            if wake is not None:
                command.append(str(wake))
            child = subprocess.Popen(command, stdin=subprocess.DEVNULL)
            deadline = time.monotonic() + 2.0
            with channel.open('rb', buffering=0) as stream:
                while child.poll() is None and time.monotonic() < deadline:
                    stream.seek(16)
                    if stream.read(4) == b'\x01\x00\x00\x00':
                        env[READY_ENV] = '1'
                        break
                    time.sleep(0.005)
        except OSError as error:
            print(f'Native pathfinding uses the in-process path. {error}', file=sys.stderr)
        yield
    finally:
        env.pop(READY_ENV, None)
        if child is not None and child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=1)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
