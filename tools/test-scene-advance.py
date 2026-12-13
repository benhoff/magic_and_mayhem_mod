#!/usr/bin/env python3
"""Compare consecutive original World updates with and without cell publication."""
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
BEHAVIOR = 'NR.scene-advance'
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
PRISTINE, ORIGINAL, GUARDED, OMITTED = range(4)


def sequence(arm, update):
    yield 1, WORLD, arm
    yield 2, POOL, 0
    yield 3, POOL, 0
    if update in (0, 2):
        if arm != PRISTINE:
            offsets = (0, 12, 48, 60) if not update else (180, 144, 36, 0)
            for ordinal, offset in enumerate(offsets):
                yield 4, CELL+offset, ordinal
                yield 5, CELL+offset, ordinal
        yield 6, SCENE, 4 if arm != PRISTINE else 0
    yield 7, WORLD, arm


def decode(raw):
    require(raw[:4] == b'SM04', 'wrong trace')
    pos = 4
    events = {}
    for arm in range(4):
        for case in range(16):
            state = {}
            for update in range(4):
                for phase, receiver, ordinal in sequence(arm, update):
                    require(pos+20 <= len(raw), 'short trace')
                    header = struct.unpack_from('<5I', raw, pos)
                    require(header == (case, update, phase, receiver, ordinal), 'event order')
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
                    key = (arm, case, update, phase, ordinal if phase in (4, 5) else 0)
                    events[key] = (state.copy(), start, pos)
    require(pos == len(raw), 'trailing data')
    return events


def compare(raw):
    events = decode(raw)
    rows = visits = matches = exits = readers = 0
    differences = []
    for case in range(16):
        for update in range(4):
            label = f'case {case} update {update}'

            def at(arm, phase, index=0):
                return events[arm, case, update, phase, index][0]

            for arm in range(4):
                before, after = at(arm, 1), at(arm, 7)
                require(get(before, 0x6e1f00) == (update == 1) and
                        get(before, WORLD+0x100b2, 1) == (update == 3), 'draw gates')
                if update:
                    carried = events[arm, case, update-1, 7, 0][0]
                    allowed = {0x6e1f00, WORLD+0x100b2}
                    if update == 2:
                        allowed.update([0x6c5c80, SCENE+0x39, SCENE+0x3d, *range(SCENE+0x15, SCENE+0x19)])
                    require(all(before.get(p) == carried.get(p)
                                for p in (before.keys() | carried.keys()) - allowed), 'state reset')
                require(get(before, WORLD+0xfd62) == 40+update and
                        get(before, 0x6c4830) == 90+update, 'entry counters')
                for state in (at(arm, 2), at(arm, 3), after):
                    require(get(state, 0x6c4830) == 91+update and
                            get(state, 0x6a28d0) == 40+update and
                            all(get(state, p) == 41+update for p in
                                (WORLD+0xfd62, 0x6c5144, 0x657e78, 0x7e0210)), 'advancement')
                    require(all(get(state, POOL+p) == 6+update for p in (0x25c, 0x264)),
                            'scheduler')
                require(get(at(arm, 2), POOL+0x260) == update % 2 and
                        get(at(arm, 3), POOL+0x260) == 1-update % 2, 'observer cadence')
                require(withheld(after) == after, 'queue retirement')
            published = 0
            for phase, receiver, ordinal in sequence(ORIGINAL, update):
                index = ordinal if phase in (4, 5) else 0
                ref = at(ORIGINAL, phase, index)
                candidate = at(GUARDED, phase, index)
                if phase in (4, 5):
                    require(get(ref, SCENE+0x79) == receiver, 'cell pointer')
                    x, y = (receiver-CELL)//12 % 4, (receiver-CELL)//48
                    require((get(ref, SCENE+0x7d), get(ref, SCENE+0x81)) == (x, y), 'coordinates')
                    if phase == 5:
                        visits += 1
                        if receiver == CELL and case >= 10 and case != 12:
                            published = 1
                            rows += 1
                else:
                    require(at(PRISTINE, phase) == ref, 'probe drift '+label)
                if phase == 7:
                    exits += 1
                    published = 0
                if phase == 3:
                    readers += 1
                require(get(ref, CURSOR) == QUEUE+36*published and
                        get(ref, CURSOR+4) == published, 'original publication')
                require((withheld(ref) if published else ref) == candidate, 'state mismatch '+label)
                require(withheld(candidate) == candidate, 'guarded publication')
                require(withheld(at(OMITTED, phase, index)) == at(OMITTED, phase, index),
                        'omission published')
                matches += 1
            if case >= 10:
                attempts = 1+update//2
                for arm in range(4):
                    expected = 0 if arm == OMITTED else attempts
                    require(get(at(arm, 7), 0x6e8db0) == expected, 'submission attempts')
                    draws = expected if case <= 12 else 0
                    require(get(at(arm, 7), 0x6574c8) == (249+draws) % 250, 'jitter stream')
            if update in (1, 3) and 5 <= case <= 9:
                def sight(arm):
                    s = at(arm, 3)
                    return get(s, ACTOR+0x30), get(s, ACTOR+0x54)
                timer = 28 if case == 8 and update == 3 else 30
                require(sight(OMITTED) == (timer, ACTOR+0xe4b), 'observer control')
                require(sight(GUARDED) == (timer, 0 if case <= 7 else ACTOR+0xe4b), 'observer')
                if sight(OMITTED) != sight(GUARDED):
                    differences.append([case, update+1])
    require((rows, visits, exits, readers, matches) == (10, 128, 64, 64, 544), 'coverage')
    return dict(updates_per_arm=exits, scene_calls=32, suppressed=32, cell_visits=visits,
                rows_withheld=rows, matched_boundaries=matches, visibility_returns=readers,
                observer_differences=differences)


def controls(raw):
    events = decode(raw)

    def damage(key, offset):
        changed = bytearray(raw)
        changed[events[key][1]+offset] ^= 1
        return changed

    # Change only the stored observer after the first discovery. Inject a
    # publication byte at the end of the last body visit in a wrapped pass.
    _, _, end = events[GUARDED, 5, 1, 3, 0]
    observer = bytearray(raw)
    observer[end-4:end-4] = struct.pack('<I', (ACTOR+0x54) | 1 << 24)
    _, _, end = events[GUARDED, 10, 2, 5, 3]
    row = raw[:end-4]+struct.pack('<I', QUEUE | 1 << 24)+raw[end-4:]
    # Change the advancing tick on the way into visibility.
    _, start, end = events[GUARDED, 0, 0, 2, 0]
    tick = bytearray(raw)
    tick[raw.index(struct.pack('<I', 0x6c4830 | 91 << 24), start, end)+3] ^= 128
    checks = [('advancement', tick),
              ('event order', damage((ORIGINAL, 1, 2, 4, 1), 12)),
              ('state mismatch', observer), ('queue retirement', row),
              ('short trace', raw[:-4]), ('trailing data', raw+b'X')]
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
                   '-Wl,-e,_start,--image-base=0x10000000', 'tests/scene-advance.c']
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
