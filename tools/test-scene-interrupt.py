#!/usr/bin/env python3
"""Compare original movement interruptions and dispatch with guarded or omitted cell visits."""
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
BEHAVIOR = 'NR.scene-interrupt'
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
UNINTERRUPTED, IMMEDIATE, FULL, EARLY, LATE, REDIRECT = CASES
COMMAND = {IMMEDIATE: 0, EARLY: 1, FULL: 2, LATE: 3, REDIRECT: 2}
MAINTAIN, COMPLETE, POSITION = 0x509e50, 0x512460, 0x5070e0
PENDING, LEGAL, CURRENT, RETURN = 0x510c35, 0x4f4900, 0x506d7c, 0x80000000
MOTION, IDLE, WAIT = 0x5104b0, 0x50f090, 0x50f7c0
EMPTY, OCCUPIED = (0xffff, 0x40), (0, 0x41)
RESERVED = (OCCUPIED, EMPTY, EMPTY)


def tiles(state):
    return tuple(tuple(get(state, CELL+12*x+p, 2) for p in (4, 10)) for x in range(3))


def fields(state, *offsets):
    return tuple(get(state, ACTOR+p) for p in offsets)


def sequence(arm, case, turn):
    if turn == 0:
        yield 8, REQUEST, arm
        yield 9, MAP, 2
        yield 10, ACTOR, 0
        yield 11, MAP, 1
    yield 15, ACTOR, 0
    yield 1, WORLD, arm
    if arm != PRISTINE:
        yield MAINTAIN, ACTOR, 0
        if turn == 3:
            yield COMPLETE, ACTOR, 0
            yield POSITION, ACTOR, 0
            yield POSITION | RETURN, ACTOR, 0
            yield COMPLETE | RETURN, ACTOR, 0
            if case in COMMAND:
                selector = 2 if case == REDIRECT else 1
                yield PENDING, ACTOR, selector
                yield PENDING | RETURN, ACTOR, selector
            yield LEGAL, MAP, 0
            yield LEGAL | RETURN, MAP, 1
        yield MAINTAIN | RETURN, ACTOR, 0
    yield 2, POOL, 0
    yield 3, POOL, 0
    if arm != PRISTINE:
        for i, offset in enumerate((0, 12, 48, 60)):
            yield 4, CELL+offset, i
            if arm == GUARDED and not i:
                yield 14, CELL, 0
            yield 5, CELL+offset, i
    yield 6, SCENE, 4 if arm != PRISTINE else 0
    # Each mask is the original placement reader at X 0, 1 and 2.
    yield 7, MAP, 1
    if turn == 4:
        if arm != PRISTINE:
            yield CURRENT, ACTOR, 0
            yield CURRENT | RETURN, ACTOR, 0
        yield 13, MAP, 0


def decode(raw):
    require(raw[:4] == b'SM08', 'wrong trace')
    pos = 4
    events = {}
    for arm in range(4):
        for case in CASES:
            state = {}
            for turn in range(5):
                for phase, receiver, ordinal in sequence(arm, case, turn):
                    require(pos+20 <= len(raw), 'short trace')
                    header = struct.unpack_from('<5I', raw, pos)
                    require(header == (case, turn, phase, receiver, ordinal), 'event order')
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
                    key = (arm, case, turn, phase, ordinal if phase in (4, 5) else 0)
                    require(key not in events, 'duplicate event')
                    events[key] = (state.copy(), start, pos)
    require(pos == len(raw), 'trailing data')
    return events


def check_dispatch(at, case, turn):
    requested = 2 if case == REDIRECT else 1
    pending = requested if COMMAND.get(case, 5) <= turn <= 3 else 0
    entry, after = at(MAINTAIN), at(MAINTAIN | RETURN)
    if turn == 0:
        require(tiles(at(9)) == (EMPTY, OCCUPIED, EMPTY)
                and fields(at(10), 8, 0x5ec, 0x5fc, 0x688) == (1, 2, 15, 1)
                and fields(at(11), 8, 0x600, 0x618, 0x977) == (1, MOTION, 1, 1),
                'command and reservation')
    if turn != COMMAND.get(case):
        require(at(15) == at(1), 'unscheduled command')
    else:
        require(fields(at(15), 0x5ec, 0x5f0, 0x618) == (2, 0, 1)
                and fields(at(1), 0x5ec, 0x5f0, 0x618) == (2, requested, 1),
                'interrupt deferral')
        if case == REDIRECT:
            require(get(at(1), ACTOR+0x96b) == 2, 'new destination')
    if turn <= 3:
        require(fields(entry, 8, 0x14, 0x5ec, 0x5f0, 0x5fc, 0x600, 0x604, 0x618, 0xb3f)
                == (1, 32-8*turn, 2, pending, 2, MOTION, 0, 1, 48*turn), 'motion entry')
    if turn < 3:
        require(fields(after, 8, 0x14, 0x5ec, 0x5f0, 0x600, 0x618, 0xb3f, 0xb7b)
                == (1, 24-8*turn, 2, pending, MOTION, 1, 48*(turn+1), 8*(turn+1)),
                'premature transition')
    final = (2, 0, 15, WAIT, 0) if case == REDIRECT else (1, 0, 1, IDLE, 0)
    dispatch = (0x5ec, 0x5f0, 0x5fc, 0x600, 0x618)
    if turn == 3:
        require(fields(at(COMPLETE), 8, 0x14, 0x618, 0xb3f, 0xb7b) == (1, 0, 1, 192, 32)
                and fields(at(POSITION), 8, 0x618, 0x977) == (1, 0, 1)
                and fields(at(POSITION | RETURN), 8, 0x618, 0x977) == (0, 0, 1)
                and fields(at(COMPLETE | RETURN), 8, 0x618, 0x977) == (0, 0, 2), 'snap timing')
        for phase in (COMPLETE, POSITION, POSITION | RETURN, COMPLETE | RETURN):
            require(fields(at(phase), 0x5ec, 0x5f0) == (2, pending), 'selector before snap')
        if pending:
            require(fields(at(PENDING), 8, 0x5ec, 0x5f0, 0x618) == (0, 2, pending, 0)
                    and fields(at(PENDING | RETURN), *dispatch) == final, 'pending dispatch')
        require(at(LEGAL) == at(LEGAL | RETURN) and fields(at(LEGAL), *dispatch) == final
                and get(at(LEGAL), ACTOR+0x104) == 0, 'terrain check')
    if turn >= 3:
        for point in (after, at(4), at(7)):
            require(fields(point, 8, 0x14, 0xb7b, *dispatch) == (0, 0, 0, *final), 'arrival')
    if turn == 4:
        require(fields(entry, *dispatch) == final and tiles(at(CURRENT)) == RESERVED
                and tiles(at(CURRENT | RETURN)) == tiles(at(13)) == (EMPTY,)*3
                and not get(at(13), ACTOR+4), 'release')


def compare(raw):
    events = decode(raw)
    boundaries = common = rows = applied = premature = visits = 0
    visual = set(range(ACTOR+0x754, ACTOR+0x778)) | set(range(ATTEMPTS, ATTEMPTS+4))
    for case in CASES:
        history = (0xffffffff,)*9
        for turn in range(5):
            def state(arm, phase, index=0):
                return events[arm, case, turn, phase, index][0]

            require(state(GUARDED, 14) == state(GUARDED, 4), 'refusal changed state')
            published = False
            for phase, _, ordinal in sequence(ORIGINAL, case, turn):
                index = ordinal if phase in (4, 5) else 0
                if phase == 5 and not index and case != FULL:
                    rows += 1
                    published = True
                if phase == 7:
                    published = False
                ref = state(ORIGINAL, phase, index)
                if (PRISTINE, case, turn, phase, index) in events:
                    require(state(PRISTINE, phase, index) == ref, 'probe drift')
                    common += 1
                require(get(ref, CURSOR) == QUEUE+36*published and
                        get(ref, CURSOR+4) == int(published), 'original publication')
                candidate, omitted = state(GUARDED, phase, index), state(OMITTED, phase, index)
                require(withheld(candidate) == candidate and withheld(omitted) == omitted,
                        'unexpected publication')
                require((withheld(ref) if published else ref) == candidate,
                        f'state mismatch case {case} turn {turn} at {phase:x}')
                require(all(p in visual for p, _ in candidate.items() ^ omitted.items()),
                        'omission escaped history and attempts')
                if phase not in (8, 9, 10, CURRENT | RETURN, 13):
                    require(tiles(ref) == RESERVED, 'reservation changed')
                boundaries += 1
                applied += phase == PENDING

            before, after = state(ORIGINAL, 4), state(ORIGINAL, 5)
            visits += 1
            premature += fields(before, 8, 0x5ec) == (1, 1)
            require(get(before, WORLD+0xfd62) == 41+turn and get(before, ATTEMPTS) == turn
                    and fields(before, *range(0x754, 0x778, 4)) == history, 'visit entry')
            history = ((123, 96, 0) if turn < 3 else (91, 80, 0)) + history[:6]
            require(fields(after, *range(0x754, 0x778, 4)) == history
                    and get(after, ATTEMPTS) == turn+1, 'history and attempts')
            require(state(OMITTED, 4) == state(OMITTED, 5)
                    and fields(state(OMITTED, 7), *range(0x754, 0x778, 4)) == (0xffffffff,)*9
                    and not get(state(OMITTED, 7), ATTEMPTS), 'omission control')
            check_dispatch(lambda p: state(ORIGINAL, p), case, turn)
    require(not premature and visits == 30, "unexpected visit selector")
    require((boundaries, common, rows, applied) == (568, 210, 25, 5), 'unexpected coverage')
    return dict(updates_per_arm=visits, boundaries=boundaries, pristine_matches=common,
                rows_withheld=rows, pending_dispatches=applied, guard_refusals=2*visits,
                placement_reads_per_arm=len(CASES)*8*3, premature_idle_visits=premature)


def controls(raw):
    events = decode(raw)
    checks = []
    for key, reason, addr in (
        ((GUARDED, EARLY, 1, MAINTAIN, 0), 'state mismatch', ACTOR+0x5f0),
        ((GUARDED, REDIRECT, 3, PENDING, 0), 'event order', None),
        ((GUARDED, LATE, 3, POSITION | RETURN, 0), 'state mismatch', ACTOR+8),
        ((GUARDED, LATE, 3, LEGAL, 0), 'event order', None),
        ((GUARDED, IMMEDIATE, 1, 5, 0), 'state mismatch', ACTOR+0x760),
        ((GUARDED, FULL, 2, 5, 0), 'unexpected publication', QUEUE),
        ((OMITTED, REDIRECT, 4, CURRENT | RETURN, 0), 'omission escaped', CELL+4),
        ((PRISTINE, UNINTERRUPTED, 4, 7, 0), 'probe drift', ACTOR+4),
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
                   '-Wl,-e,interruptStart,--image-base=0x10000000', 'tests/scene-interrupt.c']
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
