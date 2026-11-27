"""Stage and supervise a single-slot ordinary Move worker in an owned game session."""
from contextlib import contextmanager
import fcntl
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import time

ROOT = Path(__file__).resolve().parents[1]
MODE = 'MNM_ORDINARY_ROUTE'
CHANNEL = 'MNM_ORDINARY_ROUTE_CHANNEL'
LOG = 'MNM_ORDINARY_ROUTE_LOG'
WORKER = 'mnm-ordinary-route-worker'
HEADER = struct.Struct('<32I')
SIZE = HEADER.size + 524 + 4 * 1024 * 1024


def selection(meta, env):
    request = env.get(MODE)
    if request is None:
        return None
    slot = env.get('MNM_COMBAT_LIVE_SLOT', '')
    if (request != '1' or not slot.isascii() or not slot.isdecimal() or len(slot) > 3 or int(slot) >= 256 or
            env.get('MNM_COMBAT_TRACE_ACTIVE') != '1' or env.get('MNM_COMBAT_LIVE_ACTIVE') != '1' or
            any(env.get(k) is not None for k in ('MNM_ORDINARY_MOVE_SHADOW', 'MNM_ORDINARY_SEARCH',
                'MNM_COMBAT_SEARCH_ACTIVE', 'MNM_COMBAT_DECISIONS_ACTIVE', CHANNEL, LOG)) or
            meta.get('origin') != 'menu_action_bridge' or
            not all(meta.get(k) is True for k in ('resident_world', 'combat_trace', 'rts_controls')) or
            any(meta.get(k) for k in ('crowd_navigation', 'crowd_yield', 'combat_approach', 'navigation_performance'))):
        raise ValueError('Ordinary route delivery requires exclusive resident RTS Move observation of one slot')
    return int(slot)


def header(slot, ready):
    return HEADER.pack(0x31524f4d, 1, SIZE, slot, ready, *([0] * 27))


def stage(root, meta, env):
    slot = selection(meta, env)
    if slot is None:
        return {}
    build = ROOT/'working/build/ordinary-route-clang'
    build.mkdir(parents=True, exist_ok=True)
    worker = root/WORKER
    with (build/'build.lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        subprocess.run(['cmake', '-S', str(ROOT/'apps/live-movement-replay'), '-B', str(build),
                        '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', '-DCMAKE_CXX_COMPILER=clang++',
                        '-DBUILD_TESTING=OFF'], check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['cmake', '--build', str(build), '--target', WORKER, '--parallel', '4'],
                       check=True, stdout=subprocess.DEVNULL)
        shutil.copy2(build/WORKER, worker)
    fd = os.open(root/'ordinary-route.bin', os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as out:
        out.write(header(slot, 0))
        out.truncate(SIZE)
    return {'ordinary_route': dict(slot=slot, sha256=hashlib.sha256(worker.read_bytes()).hexdigest())}


def validate(root, meta, env, ready):
    if CHANNEL in env or LOG in env:
        raise ValueError('Ordinary route output paths are assigned by the launcher')
    slot = selection(meta, env)
    policy = meta.get('ordinary_route')
    if slot is None and policy is None:
        return None
    if slot is None or not policy or policy['slot'] != slot or not root.is_relative_to(ROOT/'working'):
        raise ValueError('Ordinary route policy differs from the owned staging')
    worker, channel, log = root/WORKER, root/'ordinary-route.bin', root/'ordinary-route-events.bin'
    if (worker.is_symlink() or channel.is_symlink() or log.exists() or log.is_symlink() or
            channel.stat().st_size != SIZE or
            hashlib.sha256(worker.read_bytes()).hexdigest() != policy['sha256']):
        raise ValueError('Ordinary route staging changed')
    with channel.open('rb', buffering=0) as source:
        if source.read(HEADER.size) != header(slot, ready):
            raise ValueError('Ordinary route channel is incompatible or has already been used')
    return worker, channel, log


def authorize(root, meta, env):
    paths = validate(root, meta, env, 1)
    if paths:
        env[CHANNEL], env[LOG] = ('Z:' + str(p).replace('/', chr(92)) for p in paths[1:])


@contextmanager
def supervise(root, meta, env):
    paths = validate(root, meta, env, 0)
    if not paths:
        yield
        return
    worker, channel, _ = paths
    child = subprocess.Popen([str(worker), str(channel), str(os.getpid())], stdin=subprocess.DEVNULL)
    try:
        deadline = time.monotonic() + 3
        with channel.open('rb', buffering=0) as source:
            while True:
                if child.poll() is not None or time.monotonic() >= deadline:
                    raise RuntimeError('Ordinary route worker did not start')
                source.seek(16)
                if source.read(4) == b'\x01\x00\x00\x00':
                    break
                time.sleep(.005)
        yield
    finally:
        if child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=2)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
