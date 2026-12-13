#!/usr/bin/env python3
"""Compare original effect-driven creature spawning and reuse with guarded or omitted cell visits."""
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
BEHAVIOR = 'NR.scene-spawn'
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
EFFECTS, REQUEST, RETRY = 0x689498, 0x7e8000, 0x7e8400
PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)
SAME, MOVED, FULL, DAMAGED, CLEARED = 10, 11, 12, 15, 13
CASES = (SAME, MOVED, FULL, DAMAGED, CLEARED)
SPACE, FIND, POSITION, ACTIVATE, ATTACH = 0x4f13f0, 0x52a640, 0x5070e0, 0x506290, 0x509230
BASELINE, MAINTAIN, CLEAN, RELEASE, DETACH = 0x5065e0, 0x509e50, 0x51f5e0, 0x506d30, 0x5093e0
SIGNAL, ALLOC, RETURN = 0x49d070, 0x49cdb0, 0x80000000
EMPTY, OCCUPIED, STALE = (0xffff, 0x40), (0, 0x41), (0, 0x40)


def tile(state, x):
    return tuple(get(state, CELL+12*x+p, 2) for p in (4, 10))


def history(state):
    return tuple(get(state, ACTOR+p) for p in range(0x754, 0x778, 4))


def location(case, turn):
    return 2 if turn >= 3 and case in (MOVED, DAMAGED) else 0


def sequence(arm, case, turn):
    x = location(case, turn)
    if turn % 3 == 0:
        yield 8, REQUEST, x
        if arm != PRISTINE:
            yield SPACE, MAP, x
            yield SPACE | RETURN, MAP, 0
            yield FIND, POOL, 0
            yield FIND | RETURN, POOL, ACTOR
            yield POSITION, ACTOR, x
            yield POSITION | RETURN, ACTOR, x
            yield ACTIVATE, ACTOR, 2
            yield ATTACH, ACTOR, x
            yield ATTACH | RETURN, ACTOR, x
            yield BASELINE, ACTOR, 0
            yield BASELINE | RETURN, ACTOR, 0
            yield ACTIVATE | RETURN, ACTOR, 2
        yield 9, REQUEST, 1
        if arm != PRISTINE:
            yield 12, MAP, x
            yield 12 | RETURN, MAP, 1
        yield 10, RETRY, 0
    yield 1, WORLD, arm
    if arm != PRISTINE:
        yield MAINTAIN, ACTOR, 0
        if turn == 1 or (case == CLEARED and turn == 4):
            yield SIGNAL, EFFECTS, 0
            yield ALLOC, EFFECTS, 0
            yield ALLOC | RETURN, EFFECTS, 0
            yield SIGNAL | RETURN, EFFECTS, 0
        if turn % 3 == 2:
            yield CLEAN, ACTOR, 0
            yield CLEAN | RETURN, ACTOR, 0
            yield RELEASE, ACTOR, 0
            yield DETACH, ACTOR, x
            yield DETACH | RETURN, ACTOR, x
            yield RELEASE | RETURN, ACTOR, 0
        yield MAINTAIN | RETURN, ACTOR, 0
    yield 2, POOL, 0
    yield 3, POOL, 0
    if turn % 3 == 1:
        if arm != PRISTINE:
            for i, offset in enumerate((0, 12, 48, 60)):
                yield 4, CELL+offset, i
                yield 5, CELL+offset, i
        yield 6, SCENE, 4 if arm != PRISTINE else 0
    yield 7, WORLD, arm


def decode(raw):
    require(raw[:4] == b'SM06', 'wrong trace')
    pos = 4
    events = {}
    for arm in range(4):
        for case in CASES:
            state = {}
            for turn in range(6):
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
                    events[key] = (state.copy(), start, pos)
    require(pos == len(raw), 'trailing data')
    return events


def check_spawn(at, x, turn):
    before, attached = at(ATTACH), at(ATTACH | RETURN)
    baseline, initialized = at(BASELINE), at(BASELINE | RETURN)
    require(not get(at(8), ACTOR+4) and not get(at(8), POOL+0x228)
            and get(at(8), REQUEST+0x48) == 0xffffffff and not get(at(8), REQUEST+0x198)
            and get(at(8), ACTOR+0x708) == 0x7e2000 and get(at(8), ACTOR+0x8f9) == 0x7e2040,
            'free slot')
    require(at(8) == at(SPACE) == at(SPACE | RETURN) == at(FIND) == at(FIND | RETURN)
            and get(at(POSITION), REQUEST+0x198) == ACTOR, 'admission')
    require(at(POSITION | RETURN) == at(ACTIVATE) and get(before, ACTOR+8) == x
            and get(before, ACTOR+20) == x*32 and get(before, ACTOR+0x174) == 2
            and get(before, ACTOR+0xa8) == 7 and get(before, ACTOR+0xac) == 0x6a5f80+7*0x5c9,
            'position and type')
    require(tile(before, x) == EMPTY and tile(attached, x) == OCCUPIED and
            not get(attached, ACTOR+4) and not get(attached, POOL+0x228), 'attachment timing')
    offsets = {4, 5, 10}
    if turn and not x:
        offsets.add(8)
    require(get(before, CELL+12*x+8, 2) == (128 if 8 in offsets else 0)
            and not get(attached, CELL+12*x+8, 2) and
            {p for p, _ in before.items() ^ attached.items()} ==
            {CELL+12*x+k for k in offsets}, 'attachment writes')
    require(get(baseline, ACTOR+4) == get(baseline, POOL+0x228) == 1 and
            tile(baseline, x) == OCCUPIED and history(baseline) == history(at(8)), 'publication timing')
    require(history(initialized) == (0xffffffff,)*9 and get(initialized, ACTOR+0x2c) == 30
            and get(initialized, ACTOR+0xe4) == 50 and get(initialized, ACTOR+0x750) == int(turn == 3),
            'activation baseline')
    for s in (initialized, at(ACTIVATE | RETURN), at(9), at(1), at(7)):
        require(tile(s, x) == OCCUPIED and history(s) == history(initialized)
                and get(s, ACTOR+0xe4) == 50 and get(s, ACTOR+4) == 1
                and get(s, ACTOR+0x750) == int(turn == 3), 'healthy occupant')
    require(get(at(9), REQUEST+0x48) == 0 and get(at(9), REQUEST+0x198) == ACTOR
            and get(at(9), 0x5e41a8) == 1 and get(at(9), RETRY+0x48) == 0xffffffff
            and not get(at(9), RETRY+0x198) and at(9) == at(12) == at(12 | RETURN) == at(10),
            'occupied spawn changed state')


def check_turn(at, previous, arm, case, turn):
    x = location(case, turn)
    step = turn % 3
    entry, end = at(1), at(7)
    require(get(entry, WORLD+0xfd62) == 40+turn and get(entry, 0x6c4830) == 90+turn
            and get(end, WORLD+0xfd62) == 41+turn and get(end, 0x6c4830) == 91+turn
            and get(end, 0x7e0210) == get(end, 0x7e030c) == 41+turn
            and not get(end, 0x7e044c-64*(turn % 2)), 'World packet')
    require(get(entry, 0x6e1f00) == (turn in (0, 2, 3)) and
            get(entry, WORLD+0x100b2, 1) == (turn == 5), 'draw gates')
    if turn == 3:
        require(history(at(8)) == history(previous) and
                {p for p, _ in at(8).items() ^ previous.items()} <=
                {REQUEST+8, RETRY+8, REQUEST+0x19a, *range(REQUEST+0x48, REQUEST+0x4c)},
                'state crossed release')
    if step == 0:
        check_spawn(at, x, turn)
    else:
        require(history(entry) == history(previous) and get(entry, ACTOR+0xcff) == (10 if step == 1 else 5)
                and get(entry, ACTOR+0x750) == (turn != 1 and not (case == CLEARED and turn == 4))
                and get(end, ACTOR+0xcff) == (5 if step == 1 else 0), 'expiry')
        require(get(end, ACTOR+0x750) == 1 and not get(end, 0x6898dc), 'expiry latch')
    damaged = case == DAMAGED and arm == OMITTED
    if step == 1:
        if turn == 1 or case == CLEARED:
            require(not get(at(SIGNAL), ACTOR+0x750) and at(SIGNAL) == at(ALLOC) ==
                    at(ALLOC | RETURN) == at(SIGNAL | RETURN) and get(at(MAINTAIN | RETURN), ACTOR+0x750) == 1,
                    'effect request')
        require(tile(at(4), x) == (STALE if case == DAMAGED and turn == 1 else OCCUPIED)
                and tile(at(5), x) == (STALE if damaged and turn == 1 else OCCUPIED), 'visit repair')
        if not x and arm != OMITTED:
            require(history(end)[:2] == ((91, 80) if turn == 1 else (107, 72))
                    and history(end)[3:] == (0xffffffff,)*6, 'history rotation')
        else:
            require(history(end) == (0xffffffff,)*9, 'undrawn history')
    if step == 2:
        stale = damaged and turn == 2
        require(get(at(CLEAN | RETURN), ACTOR+4) == get(at(DETACH | RETURN), ACTOR+4) == 1
                and tile(at(DETACH), x) == (STALE if stale else OCCUPIED)
                and tile(at(DETACH | RETURN), x) == (STALE if stale else EMPTY)
                and not get(at(DETACH), CELL+12*x+8, 2)
                and get(at(DETACH | RETURN), CELL+12*x+8, 2) == (0 if stale else 128)
                and not get(at(RELEASE | RETURN), ACTOR+4) and not get(end, POOL+0x228)
                and history(end) == history(entry), 'detach timing')
    expected = EMPTY if step == 2 else OCCUPIED
    require(tile(end, x) == (STALE if damaged and turn in (1, 2) else expected)
            and tile(end, 2-x) == (STALE if damaged and x else EMPTY), 'cell alias')


def compare(raw):
    events = decode(raw)
    rows = common = boundaries = signals = releases = spawns = stale = 0
    for case in CASES:
        for turn in range(6):
            def state(arm, phase, index=0):
                return events[arm, case, turn, phase, index][0]

            published = False
            for phase, _, ordinal in sequence(ORIGINAL, case, turn):
                index = ordinal if phase in (4, 5) else 0
                ref, candidate = state(ORIGINAL, phase, index), state(GUARDED, phase, index)
                if phase == 5 and not index and case != FULL and not location(case, turn):
                    published = True
                    rows += 1
                if phase == 7:
                    published = False
                if (PRISTINE, case, turn, phase, index) in events:
                    require(state(PRISTINE, phase, index) == ref, 'probe drift')
                    common += 1
                require(get(ref, CURSOR) == QUEUE+36*published and
                        get(ref, CURSOR+4) == int(published), 'original publication')
                omitted = state(OMITTED, phase, index)
                require(withheld(candidate) == candidate and withheld(omitted) == omitted,
                        'unexpected publication')
                require((withheld(ref) if published else ref) == candidate,
                        f'state mismatch case {case} update {turn+1} at {phase:x}')
                boundaries += 1
                signals += phase == SIGNAL
                releases += phase == RELEASE
                spawns += phase == 9
            if turn % 3 == 2 and case != DAMAGED:
                stale += any(tile(state(OMITTED, 7), x) != EMPTY for x in (0, 2))
            for arm in (ORIGINAL, GUARDED, OMITTED):
                previous = events[arm, case, turn-1, 7, 0][0] if turn else None
                check_turn(lambda p: state(arm, p), previous, arm, case, turn)
                if (case, turn) in ((DAMAGED, 1), (CLEARED, 4)):
                    other, addr = (MOVED, CELL+10) if case == DAMAGED else (SAME, ACTOR+0x750)
                    control = events[arm, other, turn, 1, 0][0]
                    require(state(arm, 1).items() ^ control.items() ==
                            ({(addr, 64), (addr, 65)} if case == DAMAGED else {(addr, 1)}),
                            'unpaired control')
    require((boundaries, common, rows, spawns, releases, signals) == (524, 160, 6, 10, 10, 6),
            'unexpected coverage')
    return dict(updates_per_arm=len(CASES)*6, boundaries=boundaries, pristine_matches=common,
                rows_withheld=rows, spawns=spawns, occupied_refusals=spawns, releases=releases,
                expiry_effect_requests=signals, unforced_stale_cells=stale)


def controls(raw):
    events = decode(raw)
    checks = []
    for key, reason, addr in (
        ((GUARDED, SAME, 0, ATTACH, 0), 'event order', None),
        ((GUARDED, SAME, 0, ATTACH | RETURN, 0), 'state mismatch', CELL+10),
        ((GUARDED, SAME, 3, BASELINE | RETURN, 0), 'state mismatch', ACTOR+0x754),
        ((GUARDED, SAME, 3, 10, 0), 'state mismatch', RETRY+0x48),
        ((GUARDED, SAME, 1, 5, 0), 'unexpected publication', QUEUE),
        ((GUARDED, CLEARED, 4, SIGNAL, 0), 'event order', None),
        ((OMITTED, MOVED, 2, DETACH | RETURN, 0), 'detach timing', CELL+4),
        ((OMITTED, SAME, 2, DETACH | RETURN, 0), 'detach timing', CELL+8),
        ((PRISTINE, FULL, 0, 9, 0), 'probe drift', ACTOR+4),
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
                   '-Wl,-e,spawnStart,--image-base=0x10000000', 'tests/scene-spawn.c']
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
