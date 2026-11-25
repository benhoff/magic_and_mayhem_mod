#!/usr/bin/env python3
"""Run the unchanged original visibility predicate in a freestanding x86 fixture."""
import argparse
import hashlib
import json
from pathlib import Path
import shlex
import subprocess

from coverage_evidence import write_report
from original_x86 import PE32

ROOT = Path(__file__).resolve().parents[1]
BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--executable', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--runner', default='', help='Argument prefix, e.g. "muvm --" on ARM')
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists() or not output.is_relative_to(ROOT/'working'):
        raise ValueError('Require fresh owned output under working/')
    sources = {n: sha(ROOT/n) for n in ('tests/delphi-visibility-gate.c',
        'tests/delphi-visibility-gate.S', 'tools/test-delphi-visibility-gate.py', 'tools/original_x86.py')}
    image = PE32(args.executable.read_bytes())
    if image.sha256 != BUILD:
        raise ValueError('Unsupported original executable')
    gate = image.read(0x5668e4, 0x40)
    if gate.hex() != ('8b817802000085c0743683f80175168b838c00000085c07427'
                      '5f5e5d33c05b83c42cc21c0083f80275168b838c00000085c0'
                      '750c5f5e5d33c05b83c42cc21c00'):
        raise ValueError('Original visibility predicate bytes differ')
    output.mkdir(parents=True)
    # Required assembler input, not a second durable evidence report.
    (output/'visibility-gate.inc').write_text('.byte '+','.join(hex(b) for b in gate)+'\n')
    report = dict(success=False, sources=sources, original_sha256=BUILD,
        original_range=['0x5668e4', '0x566924'], original_range_sha256=hashlib.sha256(gate).hexdigest(),
        scope='Unchanged original visibility predicate only: modes0/1/2 and six unsigned invisibility words, plus invisible-to-visible retest. Caller, script parsing/scheduling, full mission and live play are excluded.',
        cases=20, live_validated=False, commands=[])
    try:
        commands = [['clang', '--target=i386-linux-gnu', '-fuse-ld=lld', '-O2', '-Wall',
            '-Wextra', '-Werror', '-ffreestanding', '-fno-builtin', '-fno-stack-protector',
            '-fno-pie', '-nostdlib', '-static', '-Wl,-no-pie', '-I'+str(output),
            str(ROOT/'tests/delphi-visibility-gate.c'), str(ROOT/'tests/delphi-visibility-gate.S'),
            '-o', str(output/'visibility-gate')],
            [*shlex.split(args.runner), str(output/'visibility-gate')]]
        for i, command in enumerate(commands):
            report['commands'].append(command)
            result = subprocess.run(command, capture_output=True, text=True, timeout=60)
            (output/f'{i}.log').write_text(result.stdout+result.stderr)
            result.check_returncode()
        report.update(success=True, executable_sha256=sha(output/'visibility-gate'))
    except (OSError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        report['sources_stable'] = all(sha(ROOT/n) == h for n, h in sources.items())
        report['original_unchanged'] = sha(args.executable) == BUILD
        report['success'] &= report['sources_stable'] and report['original_unchanged']
        write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(report, indent=2))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
