"""Stage and supervise the explicit resident Control Limit publication pilot."""
from contextlib import contextmanager
from pathlib import Path
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
CHANNEL = 'control-limit.bin'
WORKER = 'mnm-control-limit-worker'
BITMAP = 'control-limit.bmp'
SIZE = 64 + 8 * (96 + 1024 + 272) + 48 * 22 * 2
MAGIC = 0x314c434d


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def selected(environment):
    value = environment.get('MNM_CONTROL_LIMIT_HOST', '0')
    if value not in ('0', '1'):
        raise ValueError('MNM_CONTROL_LIMIT_HOST must be 0 or 1')
    return value == '1'


def resident(metadata):
    return (metadata.get('resident_world') is True and metadata.get('native_draw') is True
            and metadata.get('native_render') is True and metadata.get('glyph_backend_mode') == 'takeover' and metadata.get('glyph_capture') is False)


def stage(root, metadata, environment):
    if not selected(environment):
        return {}
    if not resident(metadata) or sys.platform != 'linux' or sys.byteorder != 'little':
        raise ValueError('Control Limit host publication requires the resident native player on little-endian Linux')
    build = ROOT/'working/build/control-limit-host'
    subprocess.run(['cmake', '-S', ROOT/'compat/legacy/ui-surface', '-B', build,
                    '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF'], check=True)
    subprocess.run(['cmake', '--build', build, '--target', WORKER, '-j4'], check=True)
    shutil.copy2(build/WORKER, root/WORKER)
    artwork = root/'game/Bitmaps/Control Limit.bmp'
    shutil.copyfile(artwork, root/BITMAP)
    return {'control_limit_host': {name: digest(root/name) for name in (WORKER, BITMAP)}}


def validate(root, metadata, environment):
    enabled = selected(environment)
    policy = metadata.get('control_limit_host')
    if not enabled and policy is None:
        return False
    if not enabled or not resident(metadata) or not isinstance(policy, dict):
        raise ValueError('Control Limit selection differs from staging')
    for name in (WORKER, BITMAP):
        path = root/name
        if path.is_symlink() or not path.is_file() or digest(path) != policy.get(name):
            raise ValueError('Control Limit staged file changed: '+name)
    return True


def authorize(root, metadata, environment):
    environment.pop('MNM_CONTROL_LIMIT_CHANNEL', None)
    if not validate(root, metadata, environment):
        return
    path = root/CHANNEL
    if path.is_symlink() or not path.is_file() or path.stat().st_size != SIZE:
        raise ValueError('Missing supervised Control Limit channel')
    with path.open('rb') as stream:
        if stream.read(64) != struct.pack('<4I48x', MAGIC, 1, SIZE, 1):
            raise ValueError('Control Limit worker is unready or channel is stale')
    environment['MNM_CONTROL_LIMIT_CHANNEL'] = 'Z:'+str(path).replace('/', chr(92))


@contextmanager
def supervise(root, metadata, environment):
    if not validate(root, metadata, environment):
        yield
        return
    path = root/CHANNEL
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(struct.pack('<4I48x', MAGIC, 1, SIZE, 0))
        stream.truncate(SIZE)
    with (root/'control-limit-worker.log').open('xb') as log:
        worker = subprocess.Popen([root/WORKER, path, root/BITMAP], stdin=subprocess.DEVNULL,
                                  stdout=log, stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 3
            with path.open('rb', buffering=0) as stream:
                while True:
                    stream.seek(12)
                    if stream.read(4) == b'\1\0\0\0':
                        break
                    if worker.poll() is not None or time.monotonic() >= deadline:
                        raise RuntimeError('Control Limit worker failed to start')
                    time.sleep(.005)
            yield
        finally:
            worker.terminate()
            try:
                worker.wait(timeout=3)
            except subprocess.TimeoutExpired:
                worker.kill()
                worker.wait(timeout=3)
