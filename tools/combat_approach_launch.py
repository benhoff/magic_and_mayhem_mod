"""Stage and supervise the explicitly selected single-unit combat planner."""
from contextlib import contextmanager
import fcntl
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
MAGIC = 0x3152434D
VERSION = 1
HEADER = struct.Struct('<32I')
SIZE = HEADER.size + 4 * 1024 * 1024
CHANNEL_ENV = 'MNM_COMBAT_ROUTE_CHANNEL'
SLOT_ENV = 'MNM_COMBAT_APPROACH_SLOT'


def selection(environment):
    value = environment.get(SLOT_ENV)
    if value is None:
        return None
    if not re.fullmatch(r'[0-9]{1,3}', value) or int(value) >= 256:
        raise ValueError(f'{SLOT_ENV} requires a creature slot from 0 to 255')
    return int(value)


def check_mode(metadata):
    if (metadata['origin'] != 'menu_action_bridge' or not metadata.get('resident_world')
            or not metadata.get('rts_controls') or metadata.get('crowd_navigation')
            or metadata.get('crowd_yield') or metadata.get('navigation_performance')):
        raise ValueError('Combat approach requires native resident gameplay and RTS controls with crowd travel and navigation profiling disabled')


def stage(root, metadata, slot):
    if slot is None:
        return {}
    check_mode(metadata)
    build = ROOT/'working/build/combat-approach-session-clang'
    build.mkdir(parents=True, exist_ok=True)
    worker = root/'combat-approach-session'
    with (build/'build.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        subprocess.run(['cmake', '-S', str(ROOT/'apps/combat-approach-replay'), '-B', str(build),
                        '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_CXX_COMPILER=clang++',
                        '-DBUILD_TESTING=OFF'], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['cmake', '--build', str(build), '--target', worker.name, '--parallel', '4'],
                        check=True, stdout=subprocess.DEVNULL)
        shutil.copy2(build/worker.name, worker)
    channel = root/'combat-route.bin'
    fd = os.open(channel, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as out:
        out.write(HEADER.pack(MAGIC, VERSION, SIZE, slot, *([0] * 28)))
        out.truncate(SIZE)
    return {'combat_approach': {'version': VERSION, 'slot': slot,
                                'worker_sha256': hashlib.sha256(worker.read_bytes()).hexdigest()}}


def validate(root, metadata, environment, ready):
    policy = metadata.get('combat_approach')
    slot = selection(environment)
    if policy is None and slot is None:
        return None
    check_mode(metadata)
    if policy is None or slot is None or policy['version'] != VERSION or policy['slot'] != slot:
        raise ValueError('Combat approach selection differs from staging')
    if not root.is_relative_to(ROOT/'working'):
        raise ValueError('Combat approach staging must be owned below working/')
    worker, channel = root/'combat-approach-session', root/'combat-route.bin'
    if (worker.is_symlink() or channel.is_symlink() or not channel.is_file()
            or channel.stat().st_size != SIZE
            or hashlib.sha256(worker.read_bytes()).hexdigest() != policy['worker_sha256']):
        raise ValueError('Combat approach staging changed')
    with channel.open('rb', buffering=0) as source:
        header = HEADER.unpack(source.read(HEADER.size))
    if header[:5] != (MAGIC, VERSION, SIZE, slot, ready) or any(header[5:]):
        raise ValueError('Combat route channel is incompatible or has already been used')
    return worker, channel


def authorize(root, metadata, environment):
    environment.pop(CHANNEL_ENV, None)
    paths = validate(root, metadata, environment, 1)
    if paths is not None:
        environment[CHANNEL_ENV] = 'Z:' + str(paths[1]).replace('/', chr(92))


@contextmanager
def supervise(root, metadata, environment):
    environment.pop(CHANNEL_ENV, None)
    paths = validate(root, metadata, environment, 0)
    if paths is None:
        yield
        return
    worker, channel = paths
    child = subprocess.Popen([str(worker), str(channel), str(os.getpid())], stdin=subprocess.DEVNULL)
    try:
        deadline = time.monotonic() + 3
        with channel.open('rb', buffering=0) as source:
            while True:
                if child.poll() is not None or time.monotonic() >= deadline:
                    raise RuntimeError('Combat approach planner did not start')
                source.seek(16)
                if source.read(4) == b'\x01\x00\x00\x00':
                    break
                time.sleep(0.005)
        yield
    finally:
        if child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=2)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
