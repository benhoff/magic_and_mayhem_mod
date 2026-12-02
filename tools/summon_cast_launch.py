"""Stage and supervise the native kind 15 winner-to-cast worker."""
import struct

from primary_ai_launch import SOURCE
from summon_worker_launch import stage_worker, supported, validate_worker, worker_session

MODE = 'MNM_SUMMON_CAST_HOST'
READY = 'MNM_SUMMON_CAST_READY'
CHANNEL = 'MNM_SUMMON_CAST_CHANNEL'
WORKER = 'mnm-summon-cast-worker'
FILE = 'summon-cast-v1.bin'
WAKE = FILE + '.wake'
SIZE = 108
LIMIT = 256


def selected(metadata, env):
    if CHANNEL in env:
        raise ValueError('The launcher owns the summon cast channel')
    mode = env.get(MODE, '0')
    if mode not in ('0', '1'):
        raise ValueError(f'{MODE} must be 0 or 1')
    if mode == '0':
        return False
    if not supported(metadata, env):
        raise ValueError('Native summon casting needs the original kind 15 placement path on a resident ARM64 No-CD launch')
    return True


def header(ready):
    return struct.pack('<4I', 0x3143534d, 1, SIZE, ready) + bytes(SIZE - 16)


def read_result(path):
    data = path.read_bytes()
    if len(data) != SIZE or data[:16] != header(1)[:16]:
        raise ValueError('Invalid native summon cast result')
    requested, replied = struct.unpack_from('<2I', data, 16)
    installed, submitted, timed_out, refused = struct.unpack_from('<4I', data, SIZE - 16)
    if not submitted <= installed <= replied <= requested <= LIMIT or installed + submitted > replied:
        raise ValueError('Inconsistent native summon cast counters')
    return dict(requested=requested, replied=replied, installed=installed, submitted=submitted,
                timed_out=timed_out, refused=refused)


def stage(root, metadata, env):
    if not selected(metadata, env):
        return {}
    fingerprint = stage_worker(root, WORKER, FILE, header(0), ('tools/summon-cast-worker.cpp',))
    return {'summon_cast_host': fingerprint} if fingerprint else {}


def validate(root, metadata, env, ready):
    return validate_worker(root, WORKER, FILE, selected(metadata, env),
                           metadata.get('summon_cast_host'), header(ready))


def authorize(root, metadata, env):
    ready = env.pop(READY, None)
    if ready != '1':
        return
    paths = validate(root, metadata, env, 1)
    if paths is None or env.get('MNM_RTS_CONTROLS_ACTIVE') != '1':
        raise ValueError('Summon cast worker readiness requires the staged full-controls adapter')
    env[CHANNEL] = 'Z:' + str(paths[1]).replace('/', chr(92))


def supervise(root, metadata, env):
    return worker_session(validate(root, metadata, env, 0), READY, env)
