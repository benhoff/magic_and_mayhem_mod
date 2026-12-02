"""Opt-in host readiness for the original kind 15 preparation and cast calls."""
import struct

from summon_worker_launch import stage_worker, supported, validate_worker, worker_session

MODE = 'MNM_SUMMON_READINESS_HOST'
READY = 'MNM_SUMMON_READINESS_READY'
CHANNEL = 'MNM_SUMMON_READINESS_CHANNEL'
WORKER = 'mnm-summon-readiness-worker'
FILE = 'summon-readiness-v1.bin'
SIZE = 96
LIMIT = 192
MODES = {'0': 0, 'shadow': 1, '1': 2}


def selected(metadata, env):
    if CHANNEL in env:
        raise ValueError('The launcher owns the summon readiness channel')
    mode = env.get(MODE, '0')
    if mode not in MODES:
        raise ValueError(f'{MODE} must be 0, shadow or 1')
    if mode != '0' and (not supported(metadata, env) or env.get('MNM_SPELL_READINESS', '0') != '0'):
        raise ValueError('Native summon readiness needs the original readiness callable on a resident ARM64 No-CD launch')
    return MODES[mode]


def header(mode, ready):
    return struct.pack('<7I', 0x3152534d, 1, SIZE, ready, 0, 0, mode) + bytes(SIZE - 28)


def stage(root, metadata, env):
    mode = selected(metadata, env)
    if not mode:
        return {}
    fingerprint = stage_worker(root, WORKER, FILE, header(mode, 0), (
        'tools/summon-readiness-worker.cpp', 'reconstruction/creature-ai/wizard_spell_control.cpp',
        'reconstruction/creature-ai/ownership_helpers.cpp'))
    return {'summon_readiness_host': fingerprint} if fingerprint else {}


def validate(root, metadata, env, ready):
    mode = selected(metadata, env)
    return validate_worker(root, WORKER, FILE, mode, metadata.get('summon_readiness_host'), header(mode, ready))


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
    if actual_mode != mode or not sum(counters[:4]) <= reply <= request <= LIMIT:
        raise ValueError('Inconsistent native summon readiness result')
    if (mode == 1 and any(counters[2:4])) or (mode == 2 and any(counters[:2])):
        raise ValueError('Mixed native summon readiness modes')
    return dict(requested=request, replied=reply, **dict(zip(
        ('prepare_matches', 'execute_matches', 'prepare_applied', 'execute_applied',
         'timed_out', 'refused', 'disagreed'), counters)))
