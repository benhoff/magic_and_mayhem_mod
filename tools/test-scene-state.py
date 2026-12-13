#!/usr/bin/env python3
"""Compare a guarded state-only visit and downstream original readers with SM02."""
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
PARENT = 'research/runtime/scene-phase-original-20261212.json'
PARENT_SHA = 'd856e1a755ebd2cf404caf7de1f46b9b0fd5e69419bc3baedb9f25c1b3051b08'
BEHAVIOR = 'NR.scene-state-visit'
QUEUE = 0x750000
CURSOR = 0x689930 + 0x22d
CELL = 0x710000
ACTOR = 0x720000
PARTICLE = 0x6574c8


def require(ok, message):
    if not ok:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def unpack(record):
    raw = zlib.decompress(base64.b64decode(record['zlib_base64'], validate=True))
    require(sha(raw) == record['sha256'], 'trace digest')
    return raw


def inputs():
    payload = read_bytes(ROOT/PARENT, root=ROOT)
    require(sha(payload) == PARENT_SHA, 'unexpected SM02 payload')
    parent = json.loads(payload)
    require(parent['success'] and parent['original_sha256'] == BUILD, 'SM02 identity')
    for path in ('tests/scene-phase-probe.c', 'tests/rts-controls-freestanding32.h',
                 'tests/scene-phase-cases.h'):
        require(sha((ROOT/path).read_bytes()) == parent['sources'][path], 'SM02 fixture drift')
    return [unpack(parent['traces'][arm]) for arm in ('pristine', 'observed')]


def decode(raw, arms, readers):
    words = iter(struct.iter_unpack('<I', raw))

    def word():
        try:
            return next(words)[0]
        except StopIteration as exc:
            raise ValueError('short trace') from exc

    result = {}
    for arm in arms:
        for case in range(16):
            state = {}
            for visit in range(2):
                events = []
                while True:
                    c, v, phase, receiver, value = (word() for _ in range(5))
                    require((c, v) == (case, visit), 'case order')
                    require(bool(phase) == bool(events), 'visit boundary')
                    if phase <= 2:
                        require(receiver == value == 0, 'unexpected visit arguments')
                    if phase == 2:
                        require(readers and events[-1][0] == 1, 'misplaced reader')
                    last = 0x5d8000-1
                    while change := word():
                        p, byte = change & 0xffffff, change >> 24
                        require(last < p < 0x800000 and state.get(p, 0) != byte, 'invalid delta')
                        last = p
                        if byte:
                            state[p] = byte
                        else:
                            del state[p]
                    events.append((phase, receiver, value, state.copy()))
                    if phase == (2 if readers else 1):
                        break
                if readers:
                    state = events[-2][3].copy()  # The guest restores the reader fork.
                result[arm, case, visit] = events
    require(next(words, None) is None, 'trailing data')
    return result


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


def compare(raw, pristine, observed):
    source = decode(pristine, ['original'], False)
    probes = decode(observed, ['observed'], False)
    require(raw.startswith(b'SM03'), 'missing guard checks')
    actual = decode(raw[4:], ['reference', 'state', 'omitted'], True)
    counts = dict(effect=0, visibility=0, particle=0)
    boundaries = rows = 0
    examples = {}
    for case in range(16):
        for visit in range(2):
            label = f'case {case} visit {visit}'
            ref = actual['reference', case, visit]
            kept = actual['state', case, visit]
            skipped = actual['omitted', case, visit]
            require(ref[:-1] == source['original', case, visit], 'reference drift '+label)
            original = probes['observed', case, visit]
            require(len(kept) == len(original)+1, 'call count '+label)
            for expected, seen in zip(original, kept[:-1]):
                require(expected[:3] == seen[:3], 'service order/result '+label)
                require(withheld(expected[3]) == seen[3], 'visit mismatch '+label)
            boundaries += len(original)-2
            rows += get(ref[-2][3], CURSOR+4)
            require(withheld(ref[-2][3]) == kept[-2][3], 'endpoint '+label)
            require(withheld(ref[-1][3]) == kept[-1][3], 'reader mismatch '+label)
            require(len(skipped) == 3 and skipped[0][3] == skipped[1][3]
                    == source['original', case, 0][0][3], 'omission control '+label)
            # Count only reader-visible outputs, not preexisting unrelated differences.
            def signature(s):
                if case < 5:
                    return [get(s, CELL+2, 2), get(s, CELL+8, 1), get(s, 0x7301a0, 2)]
                if case < 10:
                    return [get(s, ACTOR+0x30), get(s, ACTOR+0x54)]
                return [get(s, 0x7d0000+i) for i in (16, 20, 24)]

            name = 'effect' if case < 5 else 'visibility' if case < 10 else 'particle'
            retained, omitted = signature(kept[-1][3]), signature(skipped[-1][3])
            sensitive = case in (0, 1, 2, 5, 6, 7, 10, 11, 12)
            require((retained != omitted) == sensitive, 'unexpected reader sensitivity '+label)
            if case in (5, 6, 7):
                require(retained == [30, 0] and omitted == [30, ACTOR+0xe4b],
                        'shared sight observer credit '+label)
            if retained != omitted:
                counts[name] += 1
                examples.setdefault(name, dict(case=case, visit=visit, kept=retained, omitted=omitted))
            if case >= 10:
                for arm in (ref, kept, skipped):
                    for p in (PARTICLE, PARTICLE+4):
                        require(get(arm[-1][3], p) == (get(arm[-2][3], p)+6) % 250,
                                'particle constructor consumption '+label)
    require((boundaries, rows) == (116, 10), 'unexpected coverage')
    return dict(visits=32, service_boundaries=boundaries, rows_withheld=rows,
                reader_matches=32, changed_when_omitted=counts, examples=examples)


def execute(image, pristine, report):
    exe = image.read_bytes()
    require(sha(exe) == BUILD, 'expected pinned working No-CD image')
    with tempfile.TemporaryDirectory(dir=ROOT/'working') as temp:
        out = Path(temp)
        command = ['clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-ffunction-sections',
                   '-Wl,--gc-sections', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                   '-mno-sse', '-mno-mmx', '-mstackrealign', '-ffreestanding', '-fno-builtin',
                   '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static', '-fuse-ld=lld',
                   '-Wl,-e,_start,--image-base=0x10000000', 'tests/scene-state-readers.c']
        report['compile'] = command
        subprocess.run([*command, '-o', out/'guest'], cwd=ROOT, check=True, timeout=60)
        report['guest_sha256'] = sha((out/'guest').read_bytes())
        (out/'input').write_bytes(exe[:0x1d8000]+pristine)
        script = out/'run.sh'
        script.write_text('set -eu\nulimit -c 0\ncd '+shlex.quote(str(out))+
                          '\nFEXInterpreter "$PWD/guest" <input >trace\ntouch complete\n')
        subprocess.run(['muvm', '--', '/bin/sh', script], check=True, timeout=120)
        require((out/'complete').is_file() and sha(image.read_bytes()) == BUILD,
                'guest incomplete or image changed')
        return (out/'trace').read_bytes()


def controls(raw, pristine, observed):
    # Damage the first reader return after a native state-only visit. Also
    # inject a row byte at the end of a visit that should have no publication.
    marker = struct.pack('<6I', 0, 0, 2, 0, 0, 0xff710002)
    first = raw.index(marker, 4)
    pos = raw.index(marker, first+len(marker))
    changed = bytearray(raw)
    changed[pos+23] ^= 1
    cases = [('reader mismatch', changed),
             ('visit mismatch', raw[:pos-4]+struct.pack('<I', QUEUE | 1 << 24)+raw[pos-4:]),
             ('short trace', raw[:-4]), ('trailing data', raw+b'\0'*4)]
    for reason, damaged in cases:
        try:
            compare(damaged, pristine, observed)
        except ValueError as error:
            require(str(error).startswith(reason), f'expected {reason}, got {error}')
        else:
            raise ValueError('accepted damaged trace '+reason)
    return [reason for reason, _ in cases]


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
    pristine, observed = inputs()
    if args.replay:
        source = json.loads(read_bytes(args.replay.resolve(), root=ROOT))
        require(source['success'] and source['parent_sha256'] == PARENT_SHA
                and source['original_sha256'] == BUILD, 'wrong recording')
        trace = unpack(source['trace'])
        result = compare(trace, pristine, observed)
        require(result == source['comparison'], 'recorded comparison changed')
        require(controls(trace, pristine, observed) == source['rejected'], 'control drift')
        print(json.dumps(result))
        return

    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    contract = behavior_contract(behavior, {b['id']: b for b in register['builds']})

    def sources():
        return {p: sha((ROOT/p).read_bytes()) for p in sorted(required_sources(behavior))}

    report = dict(success=False, original_sha256=BUILD, parent=PARENT, parent_sha256=PARENT_SHA,
                  scope=behavior['scope'], limitations=behavior['remaining_gaps'], sources=sources(),
                  claims=[dict(behavior=BEHAVIOR, contract_sha256=contract, scenarios={})])
    (ROOT/'working').mkdir(exist_ok=True)
    try:
        trace = execute(args.image, pristine, report)
        report['trace'] = dict(sha256=sha(trace), zlib_base64=base64.b64encode(
            zlib.compress(trace, 9)).decode())
        report['comparison'] = compare(trace, pristine, observed)
        report['rejected'] = controls(trace, pristine, observed)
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
