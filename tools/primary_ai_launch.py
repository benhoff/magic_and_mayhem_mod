"""Stage and supervise the opt-in ARM64 score worker in an owned No-CD session."""
from contextlib import contextmanager
import hashlib
import os
from pathlib import Path
import platform
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import time

ROOT = Path(__file__).resolve().parents[1]
MODE = 'MNM_PRIMARY_AI_NATIVE'
CHANNEL = 'MNM_PRIMARY_AI_CHANNEL'
WORKER = 'mnm-ai-energy-worker'
FILE = 'ai-energy-v1.bin'
MAGIC = 0x3145414d
SIZE = 4 * (16 + 128 + 128 * 128)
HEADER = struct.Struct('<16I')
SOURCE = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'


def policy(metadata, env):
    if CHANNEL in env:
        raise ValueError('The launcher owns the primary AI channel path')
    request = env.get(MODE, '0')
    if request == '0':
        return None
    if request not in ('1', 'shadow'):
        raise ValueError(f'{MODE} must be 0, 1 or shadow')
    if (platform.machine() != 'aarch64' or metadata.get('source_sha256') != SOURCE
            or metadata.get('origin') != 'menu_action_bridge'
            or not metadata.get('resident_world') or not metadata.get('native_render')
            or metadata.get('rts_controls_mode') not in ('1', 'selection')
            or metadata.get('navigation_performance')
            or env.get('MNM_CAMPAIGN_AI_SSE2', '1') != '1'):
        raise ValueError('Primary AI scoring needs the No-CD ARM64 resident launch with controls and the unprofiled SSE2 policy')
    return 1 if request == 'shadow' else 2


def header(mode, ready=0):
    return HEADER.pack(MAGIC, 1, SIZE, mode, ready, *([0] * 11))


def digest(path):
    with path.open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def stage(root, metadata, env):
    mode = policy(metadata, env)
    if mode is None:
        return {}
    worker = root / WORKER
    try:
        with TemporaryDirectory(dir=root) as directory:
            transport = str(Path(directory)/'worker.o')
            kernel = ROOT/'reconstruction/creature-ai/quadratic_layer.cpp'
            poll = ROOT/'tools/ai_energy_poll.cpp'
            opts = ['-O2', '-Wall', '-Wextra', '-Werror']
            subprocess.run(['clang', '-std=c11', *opts, '-c', str(ROOT/'tools/ai-energy-worker.c'),
                            '-o', transport], check=True)
            subprocess.run(['clang++', '-std=c++17', *opts, '-ffp-contract=off', '-fno-fast-math',
                            transport, str(kernel), str(poll), '-o', str(worker), '-lm'], check=True)
    except (OSError, subprocess.CalledProcessError) as error:
        print(f'Primary AI worker unavailable. Using in-process scoring. {error}', file=sys.stderr)
        return {}
    fd = os.open(root/FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as out:
        out.write(header(mode))
        out.truncate(SIZE)
    return {'primary_ai_scoring': dict(mode=mode, worker_sha256=digest(worker))}


def validate(root, metadata, env, ready):
    mode = policy(metadata, env)
    staged = metadata.get('primary_ai_scoring')
    if staged is None:
        return None
    channel, worker = root/FILE, root/WORKER
    if (mode != staged['mode'] or not root.is_relative_to(ROOT/'working')
            or channel.is_symlink() or worker.is_symlink() or channel.stat().st_size != SIZE
            or digest(worker) != staged['worker_sha256']):
        raise ValueError('Primary AI staging differs from its admitted policy')
    with channel.open('rb', buffering=0) as source:
        if source.read(HEADER.size) != header(mode, ready):
            raise ValueError('Primary AI scoring channel is incompatible or already used')
    return worker, channel


def authorize(root, metadata, env):
    if env.get('MNM_PRIMARY_AI_READY') != '1':
        policy(metadata, env)
        return
    paths = validate(root, metadata, env, 1)
    if paths is None:
        raise ValueError('Primary AI worker readiness needs staged resources')
    env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))


@contextmanager
def supervise(root, metadata, env):
    env.pop('MNM_PRIMARY_AI_READY', None)
    paths = validate(root, metadata, env, 0)
    if paths is None:
        yield
        return
    worker, channel = paths
    child = None
    try:
        try:
            child = subprocess.Popen([str(worker), str(channel), str(os.getpid())], stdin=subprocess.DEVNULL)
            deadline = time.monotonic() + 2
            with channel.open('rb', buffering=0) as stream:
                while child.poll() is None and time.monotonic() < deadline:
                    stream.seek(16)
                    if stream.read(4) == b'\x01\x00\x00\x00':
                        env['MNM_PRIMARY_AI_READY'] = '1'
                        break
                    time.sleep(.005)
        except OSError as error:
            print(f'Primary AI scoring uses the in-process path. {error}', file=sys.stderr)
        yield
    finally:
        env.pop('MNM_PRIMARY_AI_READY', None)
        if child is not None and child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=1)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
