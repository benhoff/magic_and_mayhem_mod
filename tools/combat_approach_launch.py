"""Stage and supervise the opt-in combat approach planner."""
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
HANDOFF_ENV = 'MNM_COMBAT_CROWD_HANDOFF'
AUTO_ENV = 'MNM_COMBAT_APPROACH'
PUBLIC_DEFAULT_ENV = 'MNM_COMBAT_APPROACH_PUBLIC_DEFAULT'
SLOT_ENV = 'MNM_COMBAT_APPROACH_SLOT'
GROUP_ENV = 'MNM_COMBAT_APPROACH_SLOTS'
AUTOMATIC = 'accepted-attack'
LARGE_AUTOMATIC = 'large-accepted-attack'
MAX_GROUP = 5
MAX_LARGE_GROUP = 8
GROUP_HEADER = struct.Struct('<119I')
GROUP_SIZE = GROUP_HEADER.size + 4 * 1024 * 1024
LARGE_GROUP_HEADER = struct.Struct(f'<{34 + MAX_LARGE_GROUP * 17}I')
LARGE_GROUP_SIZE = LARGE_GROUP_HEADER.size + 4 * 1024 * 1024


def selection(environment, metadata=None):
    value = environment.get(SLOT_ENV)
    group = environment.get(GROUP_ENV)
    automatic = environment.get(AUTO_ENV)
    if automatic not in (None, '0', '1', 'large'):
        raise ValueError(f'{AUTO_ENV} must be 0, 1 or large')
    if automatic in ('1', 'large'):
        if value is not None or group is not None:
            raise ValueError(f'{AUTO_ENV} selects the accepted Attack without slot overrides')
        return LARGE_AUTOMATIC if automatic == 'large' else AUTOMATIC
    if group is not None:
        if value is not None:
            raise ValueError(f'Choose either {SLOT_ENV} or {GROUP_ENV}')
        raw = group.split(',')
        if (not 2 <= len(raw) <= MAX_GROUP
                or any(not re.fullmatch(r'[0-9]{1,3}', slot) for slot in raw)):
            raise ValueError(f'{GROUP_ENV} requires two to five comma-separated creature slots')
        slots = tuple(sorted(map(int, raw)))
        if slots[-1] >= 256 or len(set(slots)) != len(slots):
            raise ValueError(f'{GROUP_ENV} requires distinct creature slots from 0 to 255')
        return slots
    if value is None:
        if (automatic is None and environment.get(PUBLIC_DEFAULT_ENV) == '1'
                and metadata and metadata.get('origin') == 'menu_action_bridge'
                and metadata.get('resident_world') and metadata.get('rts_controls')
                and metadata.get('crowd_navigation') and not metadata.get('navigation_performance')
                and 'MNM_ENGINE_CADENCE_TRACE' not in environment
                and environment.get('MNM_CAMPAIGN_ORDER_ADMISSION') != '1'):
            return AUTOMATIC
        return None
    if not re.fullmatch(r'[0-9]{1,3}', value) or int(value) >= 256:
        raise ValueError(f'{SLOT_ENV} requires a creature slot from 0 to 255')
    return int(value)


def wire_policy(selection_value):
    if selection_value == LARGE_AUTOMATIC:
        return 4, LARGE_GROUP_HEADER, LARGE_GROUP_SIZE, 0, (), {'automatic': True}
    if selection_value == AUTOMATIC:
        return 3, GROUP_HEADER, GROUP_SIZE, 0, (), {'automatic': True}
    if isinstance(selection_value, tuple):
        return (2, GROUP_HEADER, GROUP_SIZE, 0,
                (len(selection_value), *selection_value), {'slots': list(selection_value)})
    return VERSION, HEADER, SIZE, selection_value, (), {'slot': selection_value}


def fresh_header(version, header, size, actor, roster, ready):
    words = [MAGIC, version, size, actor, ready] + [0] * 27
    words.extend(roster)
    words.extend([0] * (header.size//4 - len(words)))
    return header.pack(*words)


def check_mode(metadata, slot):
    if (metadata['origin'] != 'menu_action_bridge' or not metadata.get('resident_world')
            or not metadata.get('rts_controls') or metadata.get('navigation_performance')):
        raise ValueError('Combat approach requires native resident gameplay and RTS controls without navigation profiling')
    if metadata.get('crowd_yield') and (slot not in (AUTOMATIC, LARGE_AUTOMATIC) or not metadata.get('crowd_navigation')):
        raise ValueError('Idle yielding with combat approach requires automatic Attack groups and crowd navigation')


def stage(root, metadata, slot):
    if slot is None:
        return {}
    check_mode(metadata, slot)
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
    version, header, size, actor, roster, policy = wire_policy(slot)
    channel = root/'combat-route.bin'
    fd = os.open(channel, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, 'wb') as out:
        out.write(fresh_header(version, header, size, actor, roster, 0))
        out.truncate(size)
    return {'combat_approach': {'version': version, **policy,
                                'worker_sha256': hashlib.sha256(worker.read_bytes()).hexdigest()}}


def validate(root, metadata, environment, ready):
    policy = metadata.get('combat_approach')
    slot = selection(environment, metadata)
    if policy is None and slot is None:
        return None
    check_mode(metadata, slot)
    if policy is None or slot is None:
        raise ValueError('Combat approach selection differs from staging')
    version, header, size, actor, roster, selected = wire_policy(slot)
    if policy['version'] != version or any(policy.get(k) != v for k, v in selected.items()):
        raise ValueError('Combat approach selection differs from staging')
    if not root.is_relative_to(ROOT/'working'):
        raise ValueError('Combat approach staging must be owned below working/')
    worker, channel = root/'combat-approach-session', root/'combat-route.bin'
    if (worker.is_symlink() or channel.is_symlink() or not channel.is_file()
            or channel.stat().st_size != size
            or hashlib.sha256(worker.read_bytes()).hexdigest() != policy['worker_sha256']):
        raise ValueError('Combat approach staging changed')
    with channel.open('rb', buffering=0) as source:
        actual = source.read(header.size)
    if actual != fresh_header(version, header, size, actor, roster, ready):
        raise ValueError('Combat route channel is incompatible or has already been used')
    return worker, channel


def authorize(root, metadata, environment):
    environment.pop(CHANNEL_ENV, None)
    environment.pop(HANDOFF_ENV, None)
    paths = validate(root, metadata, environment, 1)
    if paths is not None:
        environment[CHANNEL_ENV] = 'Z:' + str(paths[1]).replace('/', chr(92))
        if metadata['combat_approach'].get('automatic'):
            environment[HANDOFF_ENV] = '2'
        elif metadata.get('crowd_navigation'):
            environment[HANDOFF_ENV] = '1'


@contextmanager
def supervise(root, metadata, environment):
    environment.pop(CHANNEL_ENV, None)
    environment.pop(HANDOFF_ENV, None)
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
