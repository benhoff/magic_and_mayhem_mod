#!/usr/bin/env python3
"""Compare original movement and map ownership with guarded or omitted cell visits."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
import zlib

from coverage_claims import behavior_contract, required_sources
from coverage_evidence import read_bytes, write_report

ROOT = Path(__file__).resolve().parents[1]
BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
BEHAVIOR = 'NR.scene-movement'
QUEUE = 0x750000
CURSOR = 0x689930 + 0x22d
CELL = 0x710000
ACTOR = 0x720000


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def unpack(record):
    raw = zlib.decompress(base64.b64decode(record['zlib_base64'], validate=True))
    require(sha(raw) == record['sha256'], 'trace digest')
    return raw


def get(state, address, size=4):
    return sum(state.get(address+i, 0) << (8*i) for i in range(size))


def withheld(state):
    # Only the single body row and the cursor/count it would publish may differ.
    expected = state.copy()
    for p in (*range(QUEUE, QUEUE+36), *range(CURSOR, CURSOR+8)):
        expected.pop(p, None)
    for i, byte in enumerate(struct.pack('<I', QUEUE)):
        if byte:
            expected[CURSOR+i] = byte
    return expected


WORLD, SCENE, POOL, MAP = 0x6cbb78, 0x689930, 0x6def58, 0x6c5490
REQUEST, ATTEMPTS = 0x7e8000, 0x6e8db0
PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)
CASES = range(10, 16)
MOVING, DEFERRED, FULL, COMPLETED, LANDING, FORCED = CASES
STEP, ATTACH, POSITION = 0x5112d9, 0x509230, 0x5070e0
LAND_CURRENT, LAND_SAVED = 0x510379, 0x5103af
CURRENT, SAVED, RETURN = 0x506d7c, 0x506db4, 0x80000000
EMPTY, OCCUPIED, STRANDED = (0xffff, 0x40), (0, 0x41), (0xffff, 0x41)


def tiles(state):
    return tuple(tuple(get(state, CELL+12*x+p, 2) for p in (4, 10)) for x in range(3))


def fields(state, *offsets):
    return tuple(get(state, ACTOR+p) for p in offsets)


def sequence(arm, case):
    def service(phase, x):
        if arm != PRISTINE:
            yield phase, ACTOR, x
            yield phase | RETURN, ACTOR, x

    yield 8, REQUEST, arm
    yield 9, MAP, 2
    yield 10, ACTOR, 0
    yield from service(STEP, 1)
    yield from service(ATTACH, 0)
    yield 11, MAP, 1
    yield 1, WORLD, arm
    yield 2, POOL, 0
    yield 3, POOL, 0
    if arm != PRISTINE:
        for i, offset in enumerate((0, 12, 48, 60)):
            yield 4, CELL+offset, i
            if arm == GUARDED and not i:
                yield 14, CELL, 0
            yield 5, CELL+offset, i
    yield 6, SCENE, 4 if arm != PRISTINE else 0
    # Placement returns one bit per blocked cell, in ascending X order.
    extra = 2 if case == FORCED and arm != OMITTED else 0
    yield 7, MAP, 1 | extra
    x = 2 if case == LANDING else 0 if case == COMPLETED else 1
    if case == COMPLETED:
        yield from service(POSITION, 0)
    if case == LANDING:
        yield from service(LAND_CURRENT, 1)
        yield from service(LAND_SAVED, 0)
        yield from service(POSITION, 2)
        yield from service(ATTACH, 2)
    yield 12, MAP, 4 if case == LANDING else 1 | extra
    yield from service(CURRENT, x)
    if case != COMPLETED:
        yield from service(SAVED, 0)
    yield 13, MAP, extra


def event_index(phase, ordinal):
    return ordinal if phase in (4, 5, ATTACH, ATTACH | RETURN) else 0


def decode(raw):
    require(raw[:4] == b'SM07', 'wrong trace')
    pos = 4
    events = {}
    for arm in range(4):
        for case in CASES:
            state = {}
            for phase, receiver, ordinal in sequence(arm, case):
                require(pos+20 <= len(raw), 'short trace')
                header = struct.unpack_from('<5I', raw, pos)
                require(header == (case, 0, phase, receiver, ordinal), 'event order')
                start = pos
                pos += 20
                last = 0x5d8000-1
                while True:
                    require(pos+4 <= len(raw), 'short trace')
                    word, = struct.unpack_from('<I', raw, pos)
                    pos += 4
                    if not word:
                        break
                    addr, value = word & 0xffffff, word >> 24
                    require(last < addr < 0x800000 and state.get(addr, 0) != value, 'invalid delta')
                    if value:
                        state[addr] = value
                    else:
                        del state[addr]
                    last = addr
                key = (arm, case, phase, event_index(phase, ordinal))
                require(key not in events, 'duplicate event')
                events[key] = (state.copy(), start, pos)
    require(pos == len(raw), 'trailing data')
    return events


def check_case(at, case, arm):
    vacant = (EMPTY, EMPTY, EMPTY)
    reserved = (OCCUPIED, EMPTY, EMPTY)
    require(tiles(at(9)) == tiles(at(10)) == (EMPTY, OCCUPIED, EMPTY)
            and fields(at(10), 8, 0x5ec, 0x5f4, 0x5fc, 0x688) == (1, 2, 0x510010, 15, 1),
            'move admission')
    require(tiles(at(STEP | RETURN)) == vacant and at(STEP | RETURN) == at(ATTACH)
            and tiles(at(ATTACH | RETURN)) == reserved and not get(at(ATTACH | RETURN), ACTOR+0x618)
            and fields(at(11), 8, 0x14, 0x5ec, 0x5fc, 0x608, 0x618, 0x977, 0x97f, 0x99b)
            == (1, 32, 2, 2, 6, 1, 1, 3, 0), 'reservation timing')
    deferred = case in (DEFERRED, FORCED)
    require(tiles(at(4)) == reserved and get(at(4), CELL+20, 2) == 128
            and fields(at(4), 8, 0x5ec, 0x5f0, 0x618) == (1, 1 if case == FORCED else 2, int(deferred), 1),
            'deferred behavior')
    flag = STRANDED if case == FORCED and arm != OMITTED else EMPTY
    require(tiles(at(5)) == tiles(at(7)) == (OCCUPIED, flag, EMPTY), 'visit ownership')
    history = (0xffffffff,)*9
    offsets = range(0x754, 0x778, 4)
    require(fields(at(4), *offsets) == history and not get(at(4), ATTEMPTS), 'initial history')
    if arm == OMITTED:
        require(at(4) == at(5), 'omission changed state')
    else:
        history = (123, 96, 0) + history[3:]
    for phase in (5, 7, 12, 13):
        require(fields(at(phase), *offsets) == history and get(at(phase), ATTEMPTS) == (arm != OMITTED),
                'history and attempts')
    if case == COMPLETED:
        require(fields(at(POSITION), 8, 0x618, 0x977) == (1, 0, 1)
                and fields(at(POSITION | RETURN), 8, 0x14, 0x977) == (0, 0, 1)
                and fields(at(12), 8, 0x618, 0x977) == (0, 0, 2)
                and tiles(at(12)) == reserved, 'arrival timing')
    elif case == LANDING:
        require(at(LAND_CURRENT) == at(LAND_CURRENT | RETURN)
                and tiles(at(LAND_SAVED)) == reserved and tiles(at(LAND_SAVED | RETURN)) == vacant
                and fields(at(POSITION), 8, 0x618) == (1, 1)
                and fields(at(POSITION | RETURN), 8, 0x14) == (2, 64)
                and tiles(at(ATTACH, 2)) == vacant
                and tiles(at(ATTACH | RETURN, 2)) == tiles(at(12)) == (EMPTY, EMPTY, OCCUPIED)
                and fields(at(12), 8, 0x618, 0x977) == (2, 1, 1), 'landing timing')
    if case in (COMPLETED, LANDING):
        require(tiles(at(CURRENT | RETURN)) == vacant, 'current detach')
    else:
        require(at(CURRENT) == at(CURRENT | RETURN) and tiles(at(SAVED)) == (OCCUPIED, flag, EMPTY),
                'unowned detach')
    if case != COMPLETED:
        require(tiles(at(SAVED | RETURN)) == (EMPTY, flag, EMPTY), 'saved detach')
    require(tiles(at(13)) == (EMPTY, flag, EMPTY) and not get(at(13), ACTOR+4), 'release')


def compare(raw):
    events = decode(raw)
    boundaries = common = rows = 0
    stale = []
    for case in CASES:
        def state(arm, phase, index=0):
            return events[arm, case, phase, index][0]

        if case == FORCED:
            for arm in range(4):
                before = 4 if arm != PRISTINE else 1
                control = events[arm, DEFERRED, before, 0][0]
                require(state(arm, before).items() ^ control.items()
                        == {(ACTOR+0x5ec, 1), (ACTOR+0x5ec, 2)}, 'unpaired control')
        require(state(GUARDED, 14) == state(GUARDED, 4), 'refusal changed state')
        published = False
        for phase, _, ordinal in sequence(ORIGINAL, case):
            index = event_index(phase, ordinal)
            if phase == 5 and not index and case != FULL:
                published = True
                rows += 1
            if phase == 7:
                published = False
            ref = state(ORIGINAL, phase, index)
            if (PRISTINE, case, phase, index) in events:
                require(state(PRISTINE, phase, index) == ref, 'probe drift')
                common += 1
            require(get(ref, CURSOR) == QUEUE+36*published and
                    get(ref, CURSOR+4) == int(published), 'original publication')
            candidate = state(GUARDED, phase, index)
            omitted = state(OMITTED, phase, index)
            require(withheld(candidate) == candidate and withheld(omitted) == omitted,
                    'unexpected publication')
            require((withheld(ref) if published else ref) == candidate,
                    f'state mismatch case {case} at {phase:x}')
            boundaries += 1
        if tiles(state(ORIGINAL, 13)) != tiles(state(OMITTED, 13)):
            stale.append(case)
        for arm in (ORIGINAL, GUARDED, OMITTED):
            check_case(lambda p, i=0: state(arm, p, i), case, arm)
    require(stale == [FORCED], "unexpected placement divergence")
    require((boundaries, common, rows) == (170, 66, 5), 'unexpected coverage')
    return dict(updates_per_arm=len(CASES), boundaries=boundaries, pristine_matches=common,
                rows_withheld=rows, placement_reads_per_arm=len(CASES)*5*3,
                guard_refusals=len(CASES)*4, unforced_stale_cells=len(set(stale)-{FORCED}),
                forced_stale_cells=stale.count(FORCED))


def controls(raw):
    events = decode(raw)
    checks = []
    for key, reason, addr in (
        ((GUARDED, MOVING, STEP, 0), 'event order', None),
        ((GUARDED, MOVING, ATTACH | RETURN, 0), 'state mismatch', CELL+10),
        ((GUARDED, MOVING, 5, 0), 'state mismatch', ACTOR+0x754),
        ((GUARDED, FULL, 5, 0), 'unexpected publication', QUEUE),
        ((GUARDED, COMPLETED, POSITION, 0), 'event order', None),
        ((GUARDED, LANDING, LAND_SAVED, 0), 'event order', None),
        ((OMITTED, MOVING, SAVED | RETURN, 0), 'saved detach', CELL+4),
        ((PRISTINE, MOVING, 9, 0), 'probe drift', ACTOR+4),
    ):
        _, start, end = events[key]
        changed = bytearray(raw)
        if addr is None:
            changed[start+8] ^= 1
        else:
            pos = start+20
            while pos < end-4 and (struct.unpack_from('<I', raw, pos)[0] & 0xffffff) < addr:
                pos += 4
            if struct.unpack_from('<I', raw, pos)[0] & 0xffffff == addr:
                changed[pos+3] ^= 0x40
            else:
                changed[pos:pos] = struct.pack('<I', addr | 0x40000000)
        checks.append((reason, changed))
    checks.extend([('short trace', raw[:-4]), ('trailing data', raw+b'X')])
    for reason, changed in checks:
        try:
            compare(changed)
        except ValueError as exc:
            require(str(exc).startswith(reason), f'expected {reason}, got {exc}')
        else:
            raise ValueError('damaged trace accepted')
    return [reason for reason, _ in checks]


def execute(image, report):
    exe = image.read_bytes()
    require(sha(exe) == BUILD, 'expected pinned working No-CD image')
    with tempfile.TemporaryDirectory(dir=ROOT/'working') as temp:
        out = Path(temp)
        command = ['clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-ffunction-sections',
                   '-Wl,--gc-sections', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                   '-mno-sse', '-mno-mmx', '-mstackrealign', '-ffreestanding', '-fno-builtin',
                   '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static', '-fuse-ld=lld',
                   '-Wl,-e,movementStart,--image-base=0x10000000', 'tests/scene-movement.c']
        report['compile'] = command
        subprocess.run([*command, '-o', out/'guest'], cwd=ROOT, check=True, timeout=60)
        report['guest_sha256'] = sha((out/'guest').read_bytes())
        (out/'input').write_bytes(exe[:0x1d8000])
        script = out/'run.sh'
        script.write_text('set -eu\nulimit -c 0\ncd '+shlex.quote(str(out))+
                          '\nFEXInterpreter "$PWD/guest" <input >trace\ntouch complete\n')
        subprocess.run(['muvm', '--', '/bin/sh', script], check=True, timeout=300)
        require((out/'complete').is_file() and sha(image.read_bytes()) == BUILD,
                'guest incomplete or image changed')
        return (out/'trace').read_bytes()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--image', type=Path)
    mode.add_argument('--replay', type=Path)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    if args.report:
        path = args.report.resolve()
        if args.replay or path.parent != ROOT/'research/runtime' or path.suffix != '.json' or path.exists():
            parser.error('new reports require --image and a fresh research/runtime JSON reference')
    if args.replay:
        source = json.loads(read_bytes(args.replay.resolve(), root=ROOT))
        require(source['success'] and source['original_sha256'] == BUILD, 'wrong recording')
        trace = unpack(source['trace'])
        result = compare(trace)
        require(result == source['comparison'], 'recorded comparison changed')
        require(controls(trace) == source['rejected'], 'control drift')
        print(json.dumps(result))
        return

    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    contract = behavior_contract(behavior, {b['id']: b for b in register['builds']})

    def sources():
        return {p: sha((ROOT/p).read_bytes()) for p in sorted(required_sources(behavior))}

    report = dict(success=False, original_sha256=BUILD,
                  scope=behavior['scope'], limitations=behavior['remaining_gaps'], sources=sources(),
                  claims=[dict(behavior=BEHAVIOR, contract_sha256=contract, scenarios={})])
    (ROOT/'working').mkdir(exist_ok=True)
    try:
        trace = execute(args.image, report)
        report['trace'] = dict(sha256=sha(trace), zlib_base64=base64.b64encode(
            zlib.compress(trace, 9)).decode())
        report['comparison'] = compare(trace)
        report['rejected'] = controls(trace)
        report['sources_stable'] = report['sources'] == sources()
        require(report['sources_stable'], 'source drift')
        report['success'] = True
        print(json.dumps(report['comparison']))
    except Exception as error:
        report['failure'] = str(error)
        raise
    finally:
        if args.report:
            print(write_report(ROOT, path, (json.dumps(report, indent=2)+'\n').encode()))


if __name__ == '__main__':
    main()
