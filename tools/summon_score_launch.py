"""Stage and supervise the opted-in kind 15 summon score worker."""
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
MODE = 'MNM_SUMMON_SCORE_HOST'
READY = 'MNM_SUMMON_SCORE_READY'
CHANNEL = 'MNM_SUMMON_SCORE_CHANNEL'
WORKER = 'mnm-summon-score-worker'
FILE = 'summon-score-v1.bin'
WAKE = FILE + '.wake'
SIZE = 84


def selected(metadata, env):
    if CHANNEL in env:
        raise ValueError('The launcher owns the summon score channel')
    mode = env.get(MODE, '0')
    if mode not in ('0', '1'):
        raise ValueError(f'{MODE} must be 0 or 1')
    if mode == '0':
        return False
    if (sys.platform != 'linux' or platform.machine() != 'aarch64'
            or sys.byteorder != 'little' or metadata.get('source_sha256') != SOURCE
            or metadata.get('origin') != 'menu_action_bridge'
            or not metadata.get('resident_world') or not metadata.get('native_render')
            or metadata.get('rts_controls_mode') != '1' or metadata.get('navigation_performance')
            or env.get('MNM_SUMMON_CANDIDATE') != '1'):
        raise ValueError('Summon score hosting needs the opt-in PE32 summon candidate on a resident ARM64 No-CD launch')
    return True


def header(ready):
    return struct.pack('<4I', 0x3153534d, 1, SIZE, ready) + bytes(SIZE - 16)


def stage(root, metadata, env):
    if not selected(metadata, env):
        return {}
    worker = root / WORKER
    try:
        subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                        str(ROOT / 'tools/summon-score-worker.cpp'), '-o', str(worker)], check=True)
    except (OSError, subprocess.CalledProcessError) as error:
        print(f'Summon score worker unavailable. {error}', file=sys.stderr)
        return {}
    fd = os.open(root / FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(header(0))
    fd = os.open(root / WAKE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(bytes(4))
    return {'summon_score_host': digest(worker)}


def validate(root, metadata, env, ready):
    enabled = selected(metadata, env)
    staged = metadata.get('summon_score_host')
    if staged is None:
        return None
    worker, channel, wake = root / WORKER, root / FILE, root / WAKE
    if (not enabled or not root.is_relative_to(ROOT / 'working')
            or worker.is_symlink() or channel.is_symlink() or wake.is_symlink()
            or digest(worker) != staged or channel.read_bytes() != header(ready)
            or wake.read_bytes() != bytes(4)):
        raise ValueError('Summon score staging differs from its admitted policy')
    return worker, channel, wake


def authorize(root, metadata, env):
    ready = env.pop(READY, None)
    if ready != '1':
        return
    paths = validate(root, metadata, env, 1)
    if paths is None or env.get('MNM_SUMMON_CANDIDATE_ACTIVE') != '1':
        raise ValueError('Summon score worker readiness requires the staged candidate adapter')
    env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))


@contextmanager
def supervise(root, metadata, env):
    env.pop(READY, None)
    paths = validate(root, metadata, env, 0)
    if paths is None:
        yield
        return
    worker, channel, wake = paths
    child = None
    try:
        try:
            child = subprocess.Popen([worker, channel, wake], stdin=subprocess.DEVNULL)
            deadline = time.monotonic() + 2
            with channel.open('rb', buffering=0) as stream:
                while child.poll() is None and time.monotonic() < deadline:
                    stream.seek(12)
                    if stream.read(4) == struct.pack('<I', 1):
                        env[READY] = '1'
                        break
                    time.sleep(.005)
        except OSError as error:
            print(f'Summon score worker unavailable. {error}', file=sys.stderr)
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
