"""Stage and supervise resident Control Limit host publication."""
from contextlib import ExitStack, contextmanager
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
SIZE = 397916 + 32 + 112 + 3 * (16 + 16384) + 4 + 3 * 128 * 128 + 48 + 65536 + 768 + 40 + 64 * (96 + 1024 + 272)
SIZE += 4 + 16 + 56 + 3 * 512 + 128 * (16 + 1024)
SIZE += 8 * 4 + 2 * 800 * 600
SIZE += 9 * 4 + 64 * (96 + 1024 + 272)
SIZE += 24 + 8 * 6 * 10 + 2 * 600 * 192 + 6 * 16384
SIZE += 12 * 10 + 8
MAGIC = 0x424c434d
VERSION = 11
SELECTION = 'MNM_CONTROL_LIMIT_HOST'
CHANNEL_ENV = 'MNM_CONTROL_LIMIT_CHANNEL'
AUTOMATIC_ENV = 'MNM_CONTROL_LIMIT_AUTOMATIC'
READY_ENV = 'MNM_CONTROL_LIMIT_WORKER_READY'


def digest(path):
    with path.open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def supported_host():
    return sys.platform == 'linux' and sys.byteorder == 'little'


def selection(environment):
    value = environment.get(SELECTION, '0')
    if value not in ('0', '1', 'auto'):
        raise ValueError(f'{SELECTION} must be 0, 1 or auto')
    return value


def resident(metadata):
    return (metadata.get('resident_world') is True and metadata.get('native_draw') is True
            and metadata.get('native_render') is True and metadata.get('glyph_backend_mode') == 'takeover'
            and metadata.get('glyph_capture') is False)


def fallback(mode, phase, error):
    if mode != 'auto':
        raise error
    print(f'Control Limit host {phase}: {error}. Using compatibility drawing.', file=sys.stderr, flush=True)


def stage(root, metadata, environment):
    mode = selection(environment)
    if mode == '0':
        return {}
    if not resident(metadata) or not supported_host():
        if mode == '1':
            raise ValueError('Control Limit host publication requires the resident native player on little-endian Linux')
        return {}
    try:
        build = ROOT/'working/build/control-limit-host'
        subprocess.run(['cmake', '-S', ROOT/'compat/legacy/ui-surface', '-B', build,
                        '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_TESTING=OFF'], check=True)
        subprocess.run(['cmake', '--build', build, '--target', WORKER, '-j4'], check=True)
        shutil.copy2(build/WORKER, root/WORKER)
        shutil.copyfile(root/'game/Bitmaps/Control Limit.bmp', root/BITMAP)
        return {'control_limit_host': {name: digest(root/name) for name in (WORKER, BITMAP)}}
    except (OSError, subprocess.SubprocessError) as error:
        fallback(mode, 'staging failed', error)
        return {}


def validate(root, metadata, mode):
    policy = metadata.get('control_limit_host')
    if policy is None and mode in ('0', 'auto'):
        return False
    if (mode == '0' or not resident(metadata) or not supported_host()
            or not isinstance(policy, dict)):
        raise ValueError('Control Limit selection differs from staging')
    artwork = root/'game/Bitmaps/Control Limit.bmp'
    if artwork.is_symlink() or digest(artwork) != policy.get(BITMAP):
        raise ValueError('Control Limit installed artwork differs from the worker input')
    for name in (WORKER, BITMAP):
        path = root/name
        if path.is_symlink() or not path.is_file() or digest(path) != policy.get(name):
            raise ValueError('Control Limit staged file changed: '+name)
    return True


def authorize(root, metadata, environment):
    environment.pop(CHANNEL_ENV, None)
    environment.pop(AUTOMATIC_ENV, None)
    ready = environment.pop(READY_ENV, None)
    mode = selection(environment)
    # An automatic startup failure leaves the staged manifest intact. Only the
    # supervisor that actually started a ready worker may grant its channel.
    if mode == 'auto' and ready != '1':
        return
    try:
        if not validate(root, metadata, mode):
            return
        if ready != '1':
            raise ValueError('Control Limit worker was not supervised')
        path = root/CHANNEL
        if path.is_symlink() or not path.is_file() or path.stat().st_size != SIZE:
            raise ValueError('Missing supervised Control Limit channel')
        with path.open('rb') as stream:
            if stream.read(64) != struct.pack('<4I48x', MAGIC, VERSION, SIZE, 1):
                raise ValueError('Control Limit worker is unready or channel is stale')
    except (OSError, ValueError) as error:
        fallback(mode, 'authorization failed', error)
        return
    environment[CHANNEL_ENV] = 'Z:'+str(path).replace('/', chr(92))
    if mode == 'auto':
        environment[AUTOMATIC_ENV] = '1'


def stop_worker(worker):
    worker.terminate()
    try:
        worker.wait(timeout=3)
    except subprocess.TimeoutExpired:
        worker.kill()
        worker.wait(timeout=3)


def start_worker(stack, root):
    path = root/CHANNEL
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, 'wb') as stream:
        stream.write(struct.pack('<4I48x', MAGIC, VERSION, SIZE, 0))
        stream.truncate(SIZE)
    log = stack.enter_context((root/'control-limit-worker.log').open('xb'))
    worker = subprocess.Popen([root/WORKER, path, root/BITMAP], stdin=subprocess.DEVNULL,
                              stdout=log, stderr=subprocess.STDOUT)
    stack.callback(stop_worker, worker)
    deadline = time.monotonic() + 3
    with path.open('rb', buffering=0) as source:
        while worker.poll() is None:
            source.seek(12)
            if source.read(4) == b'\1\0\0\0':
                return
            if time.monotonic() >= deadline:
                break
            time.sleep(.005)
    raise RuntimeError('Control Limit worker failed to start')


@contextmanager
def supervise(root, metadata, environment):
    environment.pop(READY_ENV, None)
    mode = selection(environment)
    with ExitStack() as stack:
        try:
            if validate(root, metadata, mode):
                start_worker(stack, root)
                environment[READY_ENV] = '1'
                stack.callback(environment.pop, READY_ENV, None)
        except (OSError, RuntimeError, ValueError) as error:
            stack.close()
            fallback(mode, 'startup failed', error)
        yield
