"""Private staging and lifecycle shared by the two kind 15 command workers."""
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


def supported(metadata, env):
    return (sys.platform == 'linux' and platform.machine() == 'aarch64'
            and sys.byteorder == 'little' and metadata.get('source_sha256') == SOURCE
            and metadata.get('origin') == 'menu_action_bridge'
            and metadata.get('resident_world') and metadata.get('native_render')
            and metadata.get('rts_controls_mode') == '1' and not metadata.get('navigation_performance')
            and env.get('MNM_SUMMON_EXECUTION', '0') == '0')


def stage_worker(root, worker_name, channel_name, image, sources):
    worker = root / worker_name
    try:
        subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                        *(str(ROOT / source) for source in sources), '-o', str(worker)], check=True)
    except (OSError, subprocess.CalledProcessError) as error:
        print(f'{worker_name} unavailable. {error}', file=sys.stderr)
        return None
    for name, data in ((channel_name, image), (channel_name + '.wake', bytes(4))):
        fd = os.open(root / name, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, 'wb') as stream:
            stream.write(data)
    return digest(worker)


def validate_worker(root, worker_name, channel_name, enabled, fingerprint, image):
    if fingerprint is None:
        return None
    worker, channel, wake = root / worker_name, root / channel_name, root / (channel_name + '.wake')
    if (not enabled or not root.is_relative_to(ROOT / 'working')
            or worker.is_symlink() or channel.is_symlink() or wake.is_symlink()
            or digest(worker) != fingerprint or channel.read_bytes() != image or wake.read_bytes() != bytes(4)):
        raise ValueError(f'{worker_name} staging differs from its admitted policy')
    return worker, channel, wake


@contextmanager
def worker_session(paths, ready, env):
    env.pop(ready, None)
    child = None
    try:
        if paths is not None:
            worker, channel, wake = paths
            try:
                child = subprocess.Popen([worker, channel, wake], stdin=subprocess.DEVNULL)
                deadline = time.monotonic() + 2
                with channel.open('rb', buffering=0) as stream:
                    while child.poll() is None and time.monotonic() < deadline:
                        stream.seek(12)
                        if stream.read(4) == struct.pack('<I', 1):
                            env[ready] = '1'
                            break
                        time.sleep(.005)
            except OSError as error:
                print(f'{worker.name} unavailable. {error}', file=sys.stderr)
        yield
    finally:
        env.pop(ready, None)
        if child is not None and child.poll() is None:
            child.terminate()
            try:
                child.wait(timeout=1)
            except subprocess.TimeoutExpired:
                child.kill()
                child.wait()
