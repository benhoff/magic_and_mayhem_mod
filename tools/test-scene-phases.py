#!/usr/bin/env python3
"""Compare original i386 cell visits with host-native replay on owned inputs."""
import argparse
import base64
import hashlib
import json
from pathlib import Path
import shlex
import subprocess
import tempfile
import zlib

from coverage_claims import behavior_contract, required_sources
from coverage_evidence import read_bytes, write_report

ROOT = Path(__file__).resolve().parents[1]
BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
BEHAVIOR = 'NR.scene-phase-observation'
ARMS = ('pristine', 'observed')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def run(*args):
    return subprocess.run(args, cwd=ROOT, check=True, stdout=subprocess.PIPE, timeout=90).stdout


def acquire(out, image):
    raw = image.read_bytes()
    if digest(raw) != BUILD:
        raise ValueError('expected pinned No-CD Chaos.exe')
    # .text and .rdata use file offsets equal to RVA on this exact image.
    # No executable is launched. Only this copy of the code is mapped by the fixture.
    (out/'image').write_bytes(raw[:0x1d8000])
    run('clang', '--target=i386-linux-gnu', '-std=c11', '-O2', '-Wall', '-Wextra',
        '-Werror', '-Wno-unused-function', '-mno-sse', '-mno-mmx', '-mstackrealign',
        '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-nostdlib',
        '-static', '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000',
        'tests/scene-phase-probe.c', '-o', out/'probe')
    script = out/'run.sh'
    script.write_text('set -eu\nulimit -c 0\ncd ' + shlex.quote(str(out)) + '\n'
                      + ''.join(f'(printf "\\00{i}"; cat image) | FEXInterpreter "$PWD/probe" > {arm}\n'
                                for i, arm in enumerate(ARMS))
                      + 'touch complete\n')
    run('muvm', '--', '/bin/sh', script)
    if not (out/'complete').is_file() or digest(image.read_bytes()) != BUILD:
        raise RuntimeError('incomplete execution or image drift')
    return {arm: (out/arm).read_bytes() for arm in ARMS}


def compare(out, traces):
    run('clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', '-pedantic',
        'tests/scene-phase-replay.cpp', 'reconstruction/rendering/effect_cleanup.cpp',
        '-o', out/'replay')
    pristine, observed = (out/arm for arm in ARMS)
    for name, data in traces.items():
        (out/name).write_bytes(data)
    result = json.loads(run(out/'replay', pristine, observed))
    if result != dict(cases=16, visits=32, service_boundaries=116):
        raise ValueError(f'incomplete comparison {result}')
    # Keep the changed-byte record structurally valid and alter just the adjacent
    # actor cell's occupancy at the first local ownership test.
    raw = traces['observed']
    pos = raw.index(bytes.fromhex('16007101')) + 3
    controls = dict(occupancy=raw[:pos] + b'\x03' + raw[pos+1:],
                    truncated=raw[:-1], trailing=raw+b'\0')
    for name, damaged in controls.items():
        (out/'damaged').write_bytes(damaged)
        check = subprocess.run([out/'replay', pristine, out/'damaged'],
                               capture_output=True, timeout=30)
        expected = dict(occupancy=b'state mismatch', truncated=b'short trace',
                        trailing=b'trailing data')[name]
        if check.returncode != 1 or expected not in check.stderr:
            raise ValueError(f'failed negative control {name}')
    return dict(result, rejected=list(controls))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--image', type=Path)
    source.add_argument('--replay', type=Path)
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    if args.report:
        path = args.report.resolve()
        if path.exists() or path.parent != ROOT/'research/runtime' or path.suffix != '.json':
            parser.error('use a fresh research/runtime JSON reference for new reports')
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    row = next(b for b in register['behaviors'] if b['id'] == BEHAVIOR)
    contract = behavior_contract(row, {b['id']: b for b in register['builds']})

    def sources():
        return {p: digest((ROOT/p).read_bytes()) for p in sorted(required_sources(row))}

    report = dict(original_sha256=BUILD, success=False, sources=sources(),
                  claims=[dict(behavior=BEHAVIOR, contract_sha256=contract, scenarios={})],
                  scope=row['scope'], limitations=row['remaining_gaps'])
    (ROOT/'working').mkdir(exist_ok=True)
    try:
        with tempfile.TemporaryDirectory(dir=ROOT/'working') as temp:
            out = Path(temp)
            if args.image:
                traces = acquire(out, args.image)
                report['probe_sha256'] = digest((out/'probe').read_bytes())
                report['traces'] = {name: dict(sha256=digest(raw), zlib_base64=base64.b64encode(
                    zlib.compress(raw, 9)).decode()) for name, raw in traces.items()}
            else:
                payload = read_bytes(args.replay.resolve(), root=ROOT)
                prior = json.loads(payload)
                if not prior['success'] or prior['original_sha256'] != BUILD:
                    raise ValueError('unusable reference')
                report['parent'] = dict(record=args.replay.resolve().relative_to(ROOT).as_posix(),
                                        sha256=digest(payload),
                                        fresh_original_execution=False)
                traces = {}
                for arm in ARMS:
                    record = prior['traces'][arm]
                    raw = zlib.decompress(base64.b64decode(record['zlib_base64'], validate=True))
                    if digest(raw) != record['sha256']:
                        raise ValueError('trace hash mismatch')
                    traces[arm] = raw
            report['comparison'] = compare(out, traces)
            report['replay_sha256'] = digest((out/'replay').read_bytes())
            report['sources_stable'] = sources() == report['sources']
            if not report['sources_stable']:
                raise RuntimeError('source drift during test')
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
