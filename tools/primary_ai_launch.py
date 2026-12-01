"""Stage and supervise the ARM64 score worker in an owned No-CD session."""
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
from typing import NamedTuple

ROOT = Path(__file__).resolve().parents[1]
MODE = 'MNM_PRIMARY_AI_NATIVE'
CHANNEL = 'MNM_PRIMARY_AI_CHANNEL'
TRACE = 'MNM_PRIMARY_AI_TRACE'
TRACE_ACTIVE = 'MNM_PRIMARY_AI_TRACE_ACTIVE'
EVALUATOR = 'MNM_PRIMARY_AI_EVALUATOR'
EVALUATOR_ACTIVE = 'MNM_PRIMARY_AI_EVALUATOR_ACTIVE'
WAKE = 'MNM_PRIMARY_AI_WAKE'
WAKE_ACTIVE = 'MNM_PRIMARY_AI_WAKE_ACTIVE'
WORKER = 'mnm-ai-energy-worker'
FILE = 'ai-energy-v1.bin'
WAKE_FILE = FILE + '.request-wake-v1'
WAKE_HEADER = struct.pack('<6I', 0x3157414d, 1, 0, 0, 0, 0)
CPU_FILE = 'ai-energy-worker-cpu.bin'
MAGIC = 0x3145414d
SIZE = 4 * (16 + 128 + 128 * 128)
HEADER = struct.Struct('<16I')
TRACE_ROWS = 8192
TRACE_MODELS = 16
TRACE_SIZE = 64 + 32 * TRACE_ROWS + (4 + 128 * 128 * 4) * TRACE_MODELS
TRACE_HEADER = HEADER.pack(0x31525441, 1, TRACE_SIZE, TRACE_ROWS, TRACE_MODELS, *([0] * 11))
EVAL_SIZE = 4 * (20 + 6 + 128 + 4 * (2 + 3 * (1 + 128 * (12 + 128))))


SOURCE = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'


class ScoringPolicy(NamedTuple):
    mode: int
    trace: bool
    evaluator: str
    wake: bool


def auxiliary(selection):
    if selection.trace:
        return TRACE_HEADER, TRACE_SIZE
    if selection.evaluator != '0':
        mode = 1 if selection.evaluator == 'shadow' else 2
        return struct.pack('<20I', 0x31455641, 1, EVAL_SIZE, mode, *([0] * 16)), EVAL_SIZE
    return b'', 0


def supported(metadata, env):
    return (sys.platform == 'linux' and platform.machine() == 'aarch64'
            and sys.byteorder == 'little' and metadata.get('source_sha256') == SOURCE
            and metadata.get('origin') == 'menu_action_bridge'
            and metadata.get('resident_world') and metadata.get('native_render')
            and metadata.get('rts_controls_mode') in ('1', 'selection')
            and not metadata.get('navigation_performance')
            and env.get('MNM_CAMPAIGN_AI_SSE2', '1') == '1')


def policy(metadata, env):
    if any(key in env for key in (CHANNEL, TRACE_ACTIVE, EVALUATOR_ACTIVE, WAKE_ACTIVE)):
        raise ValueError('The launcher owns the primary AI channel path')
    request = env.get(MODE, '0')
    if request not in ('0', '1', 'shadow', 'auto'):
        raise ValueError(f'{MODE} must be 0, 1, shadow or auto')
    available = request != '0' and supported(metadata, env)
    automatic = request == 'auto' and available
    if request == 'auto':
        request = '1' if automatic else '0'
    trace = env.get(TRACE, '0')
    if trace not in ('0', '1') or trace == '1' and request == '0':
        raise ValueError('Primary AI tracing needs an enabled primary AI worker')
    evaluator = env.get(EVALUATOR, '1' if automatic and trace == '0' else '0')
    if evaluator not in ('0', '1', 'shadow') or evaluator != '0' and (request != '1' or trace == '1'):
        raise ValueError('The primary AI evaluator needs apply mode without layer tracing')
    wake = env.get(WAKE, '1' if automatic and evaluator != '0' else '0')
    if wake not in ('0', '1') or wake == '1' and evaluator == '0':
        raise ValueError('Primary AI request notification needs the whole evaluator')
    if request == '0':
        return None
    if not available:
        raise ValueError('Primary AI scoring needs the No-CD Linux ARM64 resident launch with controls and the unprofiled SSE2 policy')
    return ScoringPolicy(1 if request == 'shadow' else 2, trace == '1', evaluator, wake == '1')


def header(mode, ready=0):
    return HEADER.pack(MAGIC, 1, SIZE, mode, ready, *([0] * 11))


def digest(path):
    with path.open('rb') as source:
        return hashlib.file_digest(source, 'sha256').hexdigest()


def stage(root, metadata, env):
    selection = policy(metadata, env)
    if selection is None:
        return {}
    worker = root / WORKER
    try:
        with TemporaryDirectory(dir=root) as directory:
            transport = str(Path(directory)/'worker.o')
            kernel = ROOT/'reconstruction/creature-ai/quadratic_layer.cpp'
            poll = ROOT/'tools/ai_energy_poll.cpp'
            evaluate = ROOT/'reconstruction/creature-ai/primary_evaluator.cpp'
            opts = ['-O2', '-Wall', '-Wextra', '-Werror']
            subprocess.run(['clang', '-std=c11', *opts, '-c', str(ROOT/'tools/ai-energy-worker.c'),
                            '-o', transport], check=True)
            subprocess.run(['clang++', '-std=c++17', *opts, '-ffp-contract=off', '-fno-fast-math',
                            transport, str(kernel), str(poll), str(evaluate), '-o', str(worker), '-lm'], check=True)
    except (OSError, subprocess.CalledProcessError) as error:
        print(f'Primary AI worker unavailable. Using in-process scoring. {error}', file=sys.stderr)
        return {}
    fd = os.open(root/FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as out:
        tail, size = auxiliary(selection)
        out.write(header(selection.mode))
        if tail:
            out.seek(SIZE)
            out.write(tail)
        out.truncate(SIZE + size)
    staged = dict(mode=selection.mode, tail_bytes=size, worker_sha256=digest(worker))
    if selection.wake:
        fd = os.open(root/WAKE_FILE, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        with os.fdopen(fd, 'wb') as output:
            output.write(WAKE_HEADER)
        staged['request_wake'] = True
    return {'primary_ai_scoring': staged}


def validate(root, metadata, env, ready):
    selection = policy(metadata, env)
    staged = metadata.get('primary_ai_scoring')
    if staged is None:
        return None
    if selection is None:
        raise ValueError('Primary AI staging differs from its admitted policy')
    channel, worker = root/FILE, root/WORKER
    wake = root/WAKE_FILE if selection.wake else None
    tail, size = auxiliary(selection)
    if (selection.mode != staged['mode'] or size != staged.get('tail_bytes', 0) or not root.is_relative_to(ROOT/'working')
            or channel.is_symlink() or worker.is_symlink() or channel.stat().st_size != SIZE + size
            or digest(worker) != staged['worker_sha256']):
        raise ValueError('Primary AI staging differs from its admitted policy')
    if bool(wake) != staged.get('request_wake', False) or (
            wake is not None and (wake.is_symlink() or wake.read_bytes() != WAKE_HEADER)):
        raise ValueError('Primary AI request notification differs from its admitted policy')
    with channel.open('rb', buffering=0) as source:
        if source.read(HEADER.size) != header(selection.mode, ready):
            raise ValueError('Primary AI scoring channel is incompatible or already used')
        if tail:
            source.seek(SIZE)
            if source.read(len(tail)) != tail:
                raise ValueError('Primary AI channel tail is incompatible or already used')
    return worker, channel, wake, selection


def authorize(root, metadata, env):
    if env.get('MNM_PRIMARY_AI_READY') != '1':
        policy(metadata, env)
        return
    paths = validate(root, metadata, env, 1)
    if paths is None:
        raise ValueError('Primary AI worker readiness needs staged resources')
    env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))
    selection = paths[3]
    if selection.trace:
        env[TRACE_ACTIVE] = '1'
    if selection.evaluator != '0':
        env[EVALUATOR_ACTIVE] = '1'
    if selection.wake:
        env[WAKE_ACTIVE] = '1'


def worker_cpu_ns(pid):
    fields = Path(f'/proc/{pid}/stat').read_bytes().rsplit(b') ', 1)[1].split()
    ticks = int(fields[11]) + int(fields[12])
    # Linux rounds each user/kernel counter down to clock ticks.
    return (ticks + 2) * 1_000_000_000 // os.sysconf('SC_CLK_TCK')


def record_worker_cpu(root, worker):
    try:
        cpu_ns = worker_cpu_ns(worker.pid)
        with (root/CPU_FILE).open('xb') as output:
            output.write(struct.pack('<8sQ', b'MNMCPU01', cpu_ns))
    except OSError:
        # The worker may already have stopped or been sampled by the replay.
        return


@contextmanager
def supervise(root, metadata, env):
    env.pop('MNM_PRIMARY_AI_READY', None)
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
            try:
                if env.get('MNM_ENGINE_CADENCE_CPU') == '1':
                    record_worker_cpu(root, child)
            finally:
                child.terminate()
                try:
                    child.wait(timeout=1)
                except subprocess.TimeoutExpired:
                    child.kill()
                    child.wait()
