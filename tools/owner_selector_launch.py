"""Opt-in native count selector for the existing hostile planner call sites."""
import struct

from primary_ai_launch import supported
from owner_selector_diagnostics import SIZE, V8_SIZE
from summon_worker_launch import stage_worker, validate_worker, worker_session

MODE = 'MNM_OWNER_SELECTOR_NATIVE'
READY = 'MNM_OWNER_SELECTOR_READY'
CHANNEL = 'MNM_OWNER_SELECTOR_CHANNEL'
WORKER = 'mnm-owner-selector-worker'
FILE = 'owner-selector-v6.bin'
MODES = {'0': 0, 'shadow': 1, '1': 2, 'transitions': 3, 'ranking': 4, 'sweep': 5, 'sweep6': 6}
KIND6_FILE = 'owner-selector-v8.bin'
KIND6_CHANNEL = 'MNM_OWNER_SELECTOR_KIND6_CHANNEL'


def selected(metadata, env):
    if CHANNEL in env or KIND6_CHANNEL in env:
        raise ValueError('The launcher owns the selector channel')
    mode = env.get(MODE, '0')
    if mode not in MODES:
        raise ValueError(f'{MODE} must be 0, shadow, 1, transitions, ranking, sweep or sweep6')
    if mode == 'sweep6' and any(env.get(key, '0') != '0' for key in (
            'MNM_OWNER_KIND6_NATIVE', 'MNM_HOSTILE_PREPARATION',
            'MNM_HOSTILE_TARGET_PROBES', 'MNM_HOSTILE_CANDIDATE')):
        raise ValueError('The combined sweep requires the stock kind-6 callbacks')
    if mode != '0' and (not supported(metadata, env) or metadata.get('rts_controls_mode') != '1'
                        or env.get('MNM_ENEMY_TASK_SELECTION') != '1'
                        or env.get('MNM_NAV_PERFORMANCE_TRACE')):
        raise ValueError('Native selection needs the ARM64 resident No-CD launch with full RTS controls and enemy task selection')
    return MODES[mode]


def image(mode, ready):
    version, size = (8, V8_SIZE) if mode == 6 else (6, SIZE)
    return struct.pack('<7I', 0x31534f4d, version, size, ready, 0, 0, mode) + bytes(size - 28)


def stage(root, metadata, env):
    mode = selected(metadata, env)
    if not mode:
        return {}
    sources = ['tools/owner-selector-worker.cpp']
    if mode == 6:
        from owner_kind6_launch import SOURCES
        sources = ['tools/owner-sweep-kind6-worker.cpp', *SOURCES[1:]]
    fingerprint = stage_worker(root, WORKER, KIND6_FILE if mode == 6 else FILE, image(mode, 0), sources)
    return {'owner_selector': {'mode': mode, 'worker_sha256': fingerprint}}


def validate(root, metadata, env, ready):
    mode = selected(metadata, env)
    staged = metadata.get('owner_selector')
    if not mode and staged is None:
        return None
    if not mode or not staged or staged['mode'] != mode:
        raise ValueError('Selector staging differs from the launch request')
    return validate_worker(root, WORKER, KIND6_FILE if mode == 6 else FILE, mode,
                           staged['worker_sha256'], image(mode, ready))


def authorize(root, metadata, env):
    ready = env.pop(READY, None) == '1'
    paths = validate(root, metadata, env, int(ready))
    if ready:
        if paths is None or env.get('MNM_ENEMY_TASK_SELECTION_ACTIVE') != '1':
            raise ValueError('Selector readiness needs the staged worker and admitted selector')
        env[KIND6_CHANNEL if env[MODE] == 'sweep6' else CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))


def supervise(root, metadata, env):
    return worker_session(validate(root, metadata, env, 0), READY, env)
