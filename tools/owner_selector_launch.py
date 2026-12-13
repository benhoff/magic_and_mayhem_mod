"""Opt-in native count selector for the existing hostile planner call sites."""
import struct

from primary_ai_launch import supported
from owner_selector_diagnostics import SIZE
from summon_worker_launch import stage_worker, validate_worker, worker_session

MODE = 'MNM_OWNER_SELECTOR_NATIVE'
READY = 'MNM_OWNER_SELECTOR_READY'
CHANNEL = 'MNM_OWNER_SELECTOR_CHANNEL'
WORKER = 'mnm-owner-selector-worker'
FILE = 'owner-selector-v6.bin'
MODES = {'0': 0, 'shadow': 1, '1': 2, 'transitions': 3, 'ranking': 4, 'sweep': 5}


def selected(metadata, env):
    if CHANNEL in env:
        raise ValueError('The launcher owns the selector channel')
    mode = env.get(MODE, '0')
    if mode not in MODES:
        raise ValueError(f'{MODE} must be 0, shadow, 1, transitions, ranking or sweep')
    if mode != '0' and (not supported(metadata, env) or metadata.get('rts_controls_mode') != '1'
                        or env.get('MNM_ENEMY_TASK_SELECTION') != '1'
                        or env.get('MNM_NAV_PERFORMANCE_TRACE')):
        raise ValueError('Native selection needs the ARM64 resident No-CD launch with full RTS controls and enemy task selection')
    return MODES[mode]


def image(mode, ready):
    return struct.pack('<7I', 0x31534f4d, 6, SIZE, ready, 0, 0, mode) + bytes(SIZE - 28)


def stage(root, metadata, env):
    mode = selected(metadata, env)
    if not mode:
        return {}
    fingerprint = stage_worker(root, WORKER, FILE, image(mode, 0), ['tools/owner-selector-worker.cpp'])
    return {'owner_selector': {'mode': mode, 'worker_sha256': fingerprint}}


def validate(root, metadata, env, ready):
    mode = selected(metadata, env)
    staged = metadata.get('owner_selector')
    if not mode and staged is None:
        return None
    if not mode or not staged or staged['mode'] != mode:
        raise ValueError('Selector staging differs from the launch request')
    return validate_worker(root, WORKER, FILE, mode, staged['worker_sha256'], image(mode, ready))


def authorize(root, metadata, env):
    ready = env.pop(READY, None) == '1'
    paths = validate(root, metadata, env, int(ready))
    if ready:
        if paths is None or env.get('MNM_ENEMY_TASK_SELECTION_ACTIVE') != '1':
            raise ValueError('Selector readiness needs the staged worker and admitted selector')
        env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))


def supervise(root, metadata, env):
    return worker_session(validate(root, metadata, env, 0), READY, env)
