#!/usr/bin/env python3
"""Compare original World release and reuse with guarded or omitted cell visits."""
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
BEHAVIOR = 'NR.scene-reuse'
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


WORLD, SCENE, POOL = 0x6cbb78, 0x689930, 0x6def58
HEAD, NEXT, BOUND = 0x730000, 0x73022e, 0x6898dc
PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)
CASES = (10, 11, 12, 15, 0, 1)
MAINTAIN, CLEAN, RELEASE = 0x509e50, 0x51f5e0, 0x506d30
EFFECT, EFFECT_RELEASE = 0x4970e0, 0x4943f0
DETACH, UNLINK = 0x5093e0, 0x488330
RETURN = 0x80000000
EMPTY = 0xffff


def sequence(arm, case, turn):
    if turn == 2:
        for phase in (8, 9, 10):
            yield phase, ACTOR, 0
    yield 1, WORLD, arm
    if arm != PRISTINE:
        yield MAINTAIN, ACTOR, 0
        if turn % 2:
            yield CLEAN, ACTOR, 0
            if case == 1:
                yield EFFECT_RELEASE, NEXT, 0
                yield UNLINK, NEXT, CELL
                yield UNLINK | RETURN, NEXT, CELL
                yield EFFECT_RELEASE | RETURN, NEXT, 0
            yield CLEAN | RETURN, ACTOR, 0
            yield RELEASE, ACTOR, 0
            x = 2 if case == 11 and turn == 3 else 0
            yield DETACH, ACTOR, x
            yield DETACH | RETURN, ACTOR, x
            yield RELEASE | RETURN, ACTOR, 0
        yield MAINTAIN | RETURN, ACTOR, 0
        if case == 0 or (case == 1 and not turn % 2):
            yield EFFECT, NEXT, 0
            if turn % 2:
                yield EFFECT_RELEASE, NEXT, 0
                yield UNLINK, NEXT, CELL
                yield UNLINK | RETURN, NEXT, CELL
                yield EFFECT_RELEASE | RETURN, NEXT, 0
            yield EFFECT | RETURN, NEXT, 0
    yield 2, POOL, 0
    yield 3, POOL, 0
    if not turn % 2:
        if arm != PRISTINE:
            for i, offset in enumerate((0, 12, 48, 60)):
                yield 4, CELL+offset, i
                yield 5, CELL+offset, i
        yield 6, SCENE, 4 if arm != PRISTINE else 0
    yield 7, WORLD, arm


def decode(raw):
    require(raw[:4] == b'SM05', 'wrong trace')
    pos = 4
    events = {}
    for arm in range(4):
        for case in CASES:
            state = {}
            for turn in range(4):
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


def compare(raw):
    events = decode(raw)
    rows = boundaries = common = releases = effects = effect_releases = 0
    stale_actors, stale_effects = [], []
    for case in CASES:
        for turn in range(4):
            def at(arm, phase, index=0):
                return events[arm, case, turn, phase, index][0]

            live = not turn % 2
            for arm in range(4):
                entry, end = at(arm, 1), at(arm, 7)
                require(get(entry, 0x6e1f00) == (turn == 1) and
                        get(entry, WORLD+0x100b2, 1) == (turn == 3), 'draw gates')
                if not turn and case == 15:
                    baseline = events[arm, 10, 0, 1, 0][0]
                    require(baseline[CELL+10] == 0x40 and
                            entry == {**baseline, CELL+10: 0x41}, 'attachment control')
                if turn:
                    previous = events[arm, case, turn-1, 7, 0][0]
                    if turn == 2:
                        require(at(arm, 8) == previous, 'slot search changed state')
                        previous = at(arm, 10)
                    require(all(entry.get(p) == previous.get(p) for p in
                                (entry.keys() | previous.keys()) - {0x6e1f00, WORLD+0x100b2}),
                            'state reset')
                require(get(entry, WORLD+0xfd62) == 40+turn and get(entry, 0x6c4830) == 90+turn
                        and get(end, WORLD+0xfd62) == 41+turn and get(end, 0x6c4830) == 91+turn
                        and get(end, 0x7e0210) == 41+turn, 'world advancement')
                require(get(end, 0x7e030c) == 41+turn and
                        get(end, 0x7e044c-64*(turn % 2)) == 0, 'local packet')
                require(get(entry, ACTOR+4) == 1 and get(entry, ACTOR+0xcff) == (10 if live else 5)
                        and get(end, ACTOR+0xcff) == (5 if live else 0), 'expiry')
                require(get(end, ACTOR+4) == get(end, POOL+0x228) == int(live), 'actor bound')
                if turn == 2:
                    reset = at(arm, 9)
                    require(not get(reset, ACTOR+4) and get(reset, ACTOR+0x10c) == 5 and
                            get(reset, ACTOR+0x708) == 0x7e2000 and
                            get(reset, ACTOR+0x8f9) == 0x7e2040 and
                            not any(reset.get(p) for p in range(ACTOR+0x754, ACTOR+0x778)),
                            'history crossed reset')
                if case < 2:
                    require(get(end, NEXT+4) == int(live) and get(end, BOUND) == 2*live and
                            get(end, HEAD+0x20e) == 1, 'effect lifetime')
                    if live:
                        require(get(end, NEXT+0x198) == ACTOR and not get(end, NEXT+0x22a),
                                'effect target')
                else:
                    attempts = 0 if arm == OMITTED else 1+int(turn >= 2 and case != 11)
                    require(get(end, 0x6e8db0) == attempts and
                            get(end, 0x6574c8) == (249+attempts) % 250, 'history cadence')

            if case >= 10:
                history = tuple(get(at(GUARDED, 7), ACTOR+p) for p in (0x754, 0x758, 0x760))
                expected = (91, 80, 17) if turn < 2 else ((0, 0, 0) if case == 11 else (107, 72, 0))
                require(history == expected, 'visual history')
            published = False
            for phase, receiver, ordinal in sequence(ORIGINAL, case, turn):
                index = ordinal if phase in (4, 5) else 0
                ref = at(ORIGINAL, phase, index)
                candidate = at(GUARDED, phase, index)
                if phase == 5 and not index and case in (10, 11, 15) and not (case == 11 and turn == 2):
                    published = True
                    rows += 1
                if phase == 7:
                    published = False
                if (PRISTINE, case, turn, phase, index) in events:
                    require(at(PRISTINE, phase, index) == ref, 'probe drift')
                    common += 1
                require(get(ref, CURSOR) == QUEUE+36*published and
                        get(ref, CURSOR+4) == int(published), 'original publication')
                require(withheld(candidate) == candidate and
                        withheld(at(OMITTED, phase, index)) == at(OMITTED, phase, index),
                        'unexpected publication')
                require((withheld(ref) if published else ref) == candidate,
                        f'state mismatch case {case} update {turn+1} at {phase:x}')
                boundaries += 1
                releases += phase == RELEASE
                effects += phase == EFFECT
                effect_releases += phase == EFFECT_RELEASE

            if not live:
                require(get(at(GUARDED, CLEAN | RETURN), ACTOR+4) == 1 and
                        get(at(GUARDED, RELEASE | RETURN), ACTOR+4) == 0, 'cleanup vs release')
                for arm in (GUARDED, OMITTED):
                    if case < 2:
                        before, after = at(arm, UNLINK), at(arm, UNLINK | RETURN)
                        require(get(before, NEXT+4) == get(after, NEXT+4) == 1 and
                                get(after, HEAD+0x1a0, 2) == EMPTY and
                                get(before, CELL+2, 2) == (1 if arm == GUARDED else 0) and
                                get(after, CELL+2, 2) == (EMPTY if arm == GUARDED else 0),
                                'effect unlink timing')
                    else:
                        before, after = at(arm, DETACH), at(arm, DETACH | RETURN)
                        origin = CELL + (24 if case == 11 and turn == 3 else 0)
                        attached = arm == GUARDED or case == 15 or turn == 3
                        require(get(before, ACTOR+4) == get(after, ACTOR+4) == 1 and
                                get(before, origin+4, 2) == 0 and
                                (before[origin+10] & 1) == attached and
                                get(after, origin+4, 2) == (EMPTY if attached else 0),
                                'actor detach timing')
                kept, skipped = at(GUARDED, 7), at(OMITTED, 7)
                field = CELL + (2 if case < 2 else 4)
                require(get(kept, field, 2) == EMPTY and get(kept, CELL+8, 2) & 0x80,
                        'cell still occupied')
                if get(skipped, field, 2) != EMPTY:
                    (stale_effects if case < 2 else stale_actors).append([case, turn+1])
            if turn == 2 and case == 11:
                for arm in (GUARDED, OMITTED):
                    state = at(arm, 10)
                    require(get(state, ACTOR+8) == 2 and get(state, CELL+28, 2) == 0 and
                            get(state, CELL+4, 2) == (EMPTY if arm == GUARDED else 0), 'alias control')
            if turn == 2 and case < 2:
                require(get(at(GUARDED, 10), CELL+2, 2) == 1 and
                        get(at(OMITTED, 10), CELL+2, 2) == 0 and
                        get(at(OMITTED, 10), HEAD+0x1a0, 2) == 1, 'effect reattachment')
    require(stale_actors == [[10, 2], [11, 2], [11, 4], [12, 2]] and
            stale_effects == [[0, 2], [0, 4], [1, 2], [1, 4]], 'omission sensitivity')
    require((boundaries, common, rows, releases, effects, effect_releases) ==
            (370, 126, 5, 12, 6, 4), 'unexpected coverage')
    return dict(updates_per_arm=4*len(CASES), boundaries=boundaries, pristine_matches=common,
                rows_withheld=rows, actor_releases=releases, active_effect_updates=effects,
                effect_releases=effect_releases, stale_actor_cells=stale_actors, stale_effect_heads=stale_effects)


def controls(raw):
    events = decode(raw)
    checks = []
    for key, reason, addr in (
        ((GUARDED, 10, 0, MAINTAIN, 0), 'local packet', 0x7e044e),
        ((GUARDED, 1, 1, EFFECT_RELEASE, 0), 'event order', None),
        ((GUARDED, 10, 2, 9, 0), 'history crossed reset', ACTOR+0x754),
        ((GUARDED, 11, 1, DETACH | RETURN, 0), 'state mismatch', CELL+4),
        ((GUARDED, 0, 1, UNLINK | RETURN, 0), 'state mismatch', CELL+2),
        ((GUARDED, 10, 0, 5, 0), 'unexpected publication', QUEUE),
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
                   '-Wl,-e,reuseStart,--image-base=0x10000000', 'tests/scene-reuse.c']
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
