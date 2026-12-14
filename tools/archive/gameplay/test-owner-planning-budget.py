#!/usr/bin/env python3
"""Compare portable planning budget arithmetic with the pinned original routine."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import platform
import re
import shlex
import subprocess

from coverage_evidence import write_report
from original_x86 import PE32

ROOT = Path(__file__).resolve().parents[1]
BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
ENTRY, END = 0x407600, 0x40764e
TEST = 'tests/owner-planning-budget-test.cpp'
REFERENCE = 'tests/owner-planning-budget-reference.c'
SOURCES = (TEST, REFERENCE, 'tests/rts-controls-freestanding32.h', 'tools/original_x86.py',
           'tools/test-owner-planning-budget.py', 'reconstruction/creature-ai/owner_planning_budget.hpp')


def fingerprints():
    return {name: sha256((ROOT/name).read_bytes()).hexdigest() for name in SOURCES}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    parser.add_argument('--claims', type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    if output.exists() or not output.is_relative_to(ROOT/'working') or args.report.exists():
        parser.error('Require fresh owned output and report paths')
    sources = fingerprints()
    if args.claims:
        declared = json.loads(args.claims.read_bytes())
        if declared['sources'] != sources:
            parser.error('Declared source closure differs from the test inputs')
    else:
        declared = {'claims': []}

    output.mkdir(parents=True)
    image_path = ROOT/'original/Arcane_Nocd/Chaos.exe'
    manifest = [ROOT/'tools/original-manifest.sh', 'verify']
    report = dict(schema=1, success=False, sources=sources, claims=declared['claims'],
                  original_sha256=BUILD, original_range=[ENTRY, END], commands=[])
    logs = {}

    def run(label, command):
        argv = list(map(str, command))
        report['commands'].append(argv)
        result = subprocess.run(argv, cwd=ROOT, capture_output=True, text=True, timeout=90)
        logs[label] = result.stdout + result.stderr
        result.check_returncode()
        return result.stdout

    try:
        run('original-before', manifest)
        image = PE32(image_path.read_bytes())
        if image.sha256 != BUILD:
            raise ValueError('Unsupported original executable')
        body = image.read(ENTRY, END-ENTRY)
        report.update(original_range_sha256=sha256(body).hexdigest(),
                      original_entry_anchors={hex(ENTRY): body[:16].hex()})
        (output/'original-budget.inc').write_text(
            'static const unsigned char originalBudgetBody[] = {'
            + ', '.join(map(str, body)) + '};\n')
        common = ['clang++', '-std=c++17', '-Wall', '-Wextra', '-Werror']
        native = output/'native'
        reference = output/'reference'
        run('build-native', [*common, '-pedantic-errors', '-g', '-O1',
                            '-fsanitize=undefined', '-fno-sanitize-recover=undefined',
                            ROOT/TEST, '-o', native])
        i386 = ['--target=i386-linux-gnu', '-O2', '-Wall', '-Wextra', '-Werror',
                '-ffreestanding', '-fno-builtin', '-fno-stack-protector', '-fno-pie']
        reference_object = output/'original.o'
        run('build-original-support', ['clang', *i386, '-std=c17', '-Wno-unused-function',
                                       '-I', output, '-c', ROOT/REFERENCE, '-o', reference_object])
        run('build-reference', ['clang++', *i386, '-std=c++17', '-nostdlib', '-static',
                                '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000',
                                '-DMNM_PLANNING_BUDGET_REFERENCE', ROOT/TEST,
                                reference_object, '-o', reference])
        native_lines = run('native', [native])
        if platform.machine() in ('aarch64', 'arm64'):
            guest = output/'guest.sh'
            guest_stdout = output/'guest.stdout'
            guest_exit = output/'guest.exit'
            guest.write_text(
                shlex.join(['FEXInterpreter', str(reference)]) + ' > '
                + shlex.quote(str(guest_stdout)) + ' 2>&1\n'
                + 'status=$?\nprintf "%s\\n" "$status" > '
                + shlex.quote(str(guest_exit)) + '\nexit "$status"\n')
            try:
                run('muvm', ['muvm', '--', '/bin/sh', guest])
                if guest_exit.read_text().strip() != '0':
                    raise ValueError('Original fixture did not complete')
            finally:
                if guest_stdout.is_file():
                    logs['original'] = guest_stdout.read_text()
            original_lines = logs['original']
        else:
            original_lines = run('original', [reference])
        expected = {'controlled': 22, 'original deterministic': 9, 'original timed': 35}

        def counts(text):
            return {label: int(count) for label, count in
                    re.findall(r'^([a-z ]+) samples (\d+)$', text, re.M)}

        if counts(native_lines) != {'controlled': expected['controlled']} or counts(original_lines) != expected:
            raise ValueError('Incomplete comparison results')
        report.update(samples=expected, original_target_text_unchanged=True,
                      binaries={p.name: sha256(p.read_bytes()).hexdigest() for p in (native, reference)})
        report['success'] = True
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            run('original-after', manifest)
        finally:
            report['logs'] = logs
            report['original_unchanged'] = sha256(image_path.read_bytes()).hexdigest() == BUILD
            report['sources_stable'] = fingerprints() == sources
            report['success'] &= (report['original_unchanged'] and report['sources_stable']
                                  and logs.get('original-before') == logs.get('original-after')
                                  and bool(logs.get('original-after')))
            print(write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode()))
    print(report['samples'])
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
