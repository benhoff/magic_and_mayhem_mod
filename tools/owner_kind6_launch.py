"""Stage the opt-in ARM64 next-candidate worker for ordinary kind-6 calls."""
import struct

from primary_ai_launch import supported
from summon_worker_launch import stage_worker, validate_worker, worker_session

MODE = 'MNM_OWNER_KIND6_NATIVE'
READY = 'MNM_OWNER_KIND6_READY'
CHANNEL = 'MNM_OWNER_KIND6_CHANNEL'
PROFILE = 'MNM_OWNER_KIND6_PROFILE_ACTIVE'
JOURNEY = 'MNM_OWNER_KIND6_JOURNEY'
WORKER = 'mnm-owner-kind6-worker'
FILE = 'owner-kind6-v2.bin'
SIZE = 1315432
MODES = {'0': 0, 'profile': 0, 'shadow': 1, '1': 2}
SOURCES = (
    'tools/owner-kind6-worker.cpp',
    *(f'reconstruction/creature-ai/{name}.cpp' for name in (
        'owner_kind6_planning', 'owner_memory_groups', 'owner_group_features',
        'owner_planner_features', 'owner_task6_feature_inputs', 'owner_task_probe',
        'owner_task_lifecycle', 'owner_planner', 'brain_inference', 'wizard_spell_control',
        'ownership_helpers', 'regional_danger', 'regional_navigation')),
    'reconstruction/pathfinding/route_neighbors.cpp',
    'reconstruction/pathfinding/route_search.cpp',
    'reconstruction/combat/melee.cpp',
)


def selected(metadata, env):
    if CHANNEL in env or PROFILE in env:
        raise ValueError('The launcher owns the kind-6 channel and profiling flags')
    choice = env.get(MODE, '0')
    observe = env.get(JOURNEY, '0')
    if observe not in ('0', '1') or observe == '1' and (
            choice == '0' or any(env.get(key, '0') != '0' for key in (
                'MNM_HOSTILE_TASK_INSTALL', 'MNM_HOSTILE_TASK_EXECUTION'))):
        raise ValueError('Kind-6 journey observation requires the guarded kind-6 profile and stock installation and execution')
    if choice not in MODES:
        raise ValueError(f'{MODE} must be 0, profile, shadow or 1')
    if choice != '0' and (not supported(metadata, env) or any(env.get(key, '0') != '0' for key in (
            'MNM_HOSTILE_PREPARATION', 'MNM_HOSTILE_TARGET_PROBES', 'MNM_HOSTILE_CANDIDATE'))):
        raise ValueError('Kind-6 profiling needs the original kind-6 methods on a resident ARM64 No-CD launch')
    return choice


def image(mode, ready):
    header = struct.pack('<7I', 0x314b364d, 2, SIZE, ready, 0, 0, mode)
    return header + bytes(SIZE - len(header))


def stage(root, metadata, env):
    choice = selected(metadata, env)
    if choice == '0':
        return {}
    staged = {'mode': choice}
    if env.get(JOURNEY) == '1':
        staged['journey'] = True
    if MODES[choice]:
        worker = stage_worker(root, WORKER, FILE, image(MODES[choice], 0), SOURCES)
        if worker is not None:
            staged['worker_sha256'] = worker
    return {'owner_kind6': staged}


def validate(root, metadata, env, ready):
    choice = selected(metadata, env)
    staged = metadata.get('owner_kind6')
    if choice == '0':
        if staged is not None:
            raise ValueError('Kind-6 staging differs from launch mode')
        return None
    if not staged or staged['mode'] != choice or bool(staged.get('journey')) != (env.get(JOURNEY) == '1'):
        raise ValueError('Kind-6 staging differs from launch mode')
    return validate_worker(root, WORKER, FILE, MODES[choice], staged.get('worker_sha256'),
                           image(MODES[choice], ready))


def authorize(root, metadata, env):
    ready = env.pop(READY, None) == '1'
    paths = validate(root, metadata, env, int(ready))
    if env.get(MODE, '0') == '0':
        return
    if env.get('MNM_RTS_CONTROLS_ACTIVE') not in ('1', 'selection'):
        raise ValueError('Kind-6 profiling needs the staged RTS controls adapter')
    env[PROFILE] = '1'
    if ready:
        if paths is None:
            raise ValueError('Kind-6 worker readiness needs staged resources')
        env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))


def supervise(root, metadata, env):
    return worker_session(validate(root, metadata, env, 0), READY, env)
