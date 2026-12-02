"""Opt-in host readiness for the original kind 15 preparation and cast calls."""
import struct

from summon_worker_launch import stage_worker, supported, validate_worker, worker_session

MODE = 'MNM_SUMMON_READINESS_HOST'
INVENTORY = 'MNM_SUMMON_READINESS_INVENTORY'
READY = 'MNM_SUMMON_READINESS_READY'
CHANNEL = 'MNM_SUMMON_READINESS_CHANNEL'
WORKER = 'mnm-summon-readiness-worker'
FILE = 'summon-readiness-v2.bin'
SIZE = 292
LIMIT = 384
MODES = {'0': 0, 'shadow': 1, '1': 2}


def selected(metadata, env):
    if CHANNEL in env:
        raise ValueError('The launcher owns the summon readiness channel')
    mode = env.get(MODE, '0')
    inventory_enabled(env)
    if mode not in MODES:
        raise ValueError(f'{MODE} must be 0, shadow or 1')
    if mode != '0' and (not supported(metadata, env) or env.get('MNM_SPELL_READINESS', '0') != '0'):
        raise ValueError('Native summon readiness needs the original readiness callable on a resident ARM64 No-CD launch')
    return MODES[mode]


def inventory_enabled(env):
    value = env.get(INVENTORY, '0')
    if value not in ('0', '1'):
        raise ValueError(f'{INVENTORY} must be 0 or 1')
    if value == '1' and env.get(MODE, '0') == '0':
        raise ValueError('Inventory readiness needs host readiness enabled')
    return int(value)


def header(mode, ready, inventory=0):
    return (struct.pack('<7I', 0x3152534d, 2, SIZE, ready, 0, 0, mode)
            + bytes(68) + struct.pack('<I', inventory) + bytes(SIZE - 100))


def stage(root, metadata, env):
    mode = selected(metadata, env)
    if not mode:
        return {}
    fingerprint = stage_worker(root, WORKER, FILE, header(mode, 0, inventory_enabled(env)), (
        'tools/summon-readiness-worker.cpp', 'reconstruction/creature-ai/wizard_spell_control.cpp',
        'reconstruction/creature-ai/ownership_helpers.cpp'))
    return {'summon_readiness_host': fingerprint} if fingerprint else {}


def validate(root, metadata, env, ready):
    mode = selected(metadata, env)
    return validate_worker(root, WORKER, FILE, mode, metadata.get('summon_readiness_host'), header(mode, ready, inventory_enabled(env)))


def authorize(root, metadata, env):
    if env.pop(READY, None) != '1':
        return
    paths = validate(root, metadata, env, 1)
    if paths is None or env.get('MNM_RTS_CONTROLS_ACTIVE') != '1':
        raise ValueError('Summon readiness worker needs the staged full-controls adapter')
    env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))


def supervise(root, metadata, env):
    return worker_session(validate(root, metadata, env, 0), READY, env)


def read_result(path, mode):
    payload = path.read_bytes()
    if len(payload) != SIZE or payload[:16] != header(mode, 1)[:16]:
        raise ValueError('Invalid native summon readiness result')
    request, reply, actual_mode = struct.unpack_from('<3I', payload, 16)
    counters = struct.unpack_from('<7I', payload, 68)
    inventory, = struct.unpack_from('<I', payload, 96)
    item_counters = struct.unpack_from('<6I', payload, SIZE - 24)
    completed = sum(counters[:4]) + sum(item_counters)
    if actual_mode != mode or not completed <= reply <= request <= LIMIT or inventory not in (0, 1):
        raise ValueError('Inconsistent native summon readiness result')
    if (mode == 1 and any(counters[2:4] + item_counters[2:4])) or (
            mode == 2 and any(counters[:2] + item_counters[:2])) or (not inventory and any(item_counters)):
        raise ValueError('Mixed native summon readiness modes')
    return dict(requested=request, replied=reply, inventory=bool(inventory), **dict(zip(
        ('prepare_matches', 'execute_matches', 'prepare_applied', 'execute_applied',
         'timed_out', 'refused', 'disagreed', 'item_prepare_matches', 'item_execute_matches',
         'item_prepare_applied', 'item_execute_applied', 'item_prepare_forwarded',
         'item_execute_forwarded'), counters + item_counters)))
