#!/usr/bin/env python3
"""Compare bounded Cure and Magic Sphere planner controls with pinned No-CD code."""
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
PIN = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
RANGES = {
    0x41bbf0: 0x41bd3c, 0x446150: 0x446206, 0x446210: 0x4465f0,
    0x4465f0: 0x4465fd, 0x446600: 0x4466e7,
    0x41c880: 0x41c974, 0x44a3e0: 0x44a4fd, 0x44a500: 0x44ac93,
    0x44aca0: 0x44acb8, 0x44acc0: 0x44ae67,
}
SUPPORT = {0x40e2c0: 0x40e2cd, 0x40e8d0: 0x40e8dd, 0x40eec0: 0x40eecd,
           0x44d110: 0x44d117, 0x44ccf0: 0x44ccfd, 0x44cd00: 0x44cd0d, 0x464c50: 0x464c78}
NATIVE = 'owner-campaign-wizard-test'
REFERENCE = 'tests/owner-campaign-wizard-original-test.c'
SOURCES = (
    *('reconstruction/creature-ai/' + name for name in (
        'CMakeLists.txt', 'owner_campaign_wizard.cpp', 'owner_campaign_wizard.hpp',
        'owner_campaign_numeric.hpp', 'owner_campaign_tasks.hpp',
        'wizard_target_task.cpp', 'wizard_target_task.hpp',
        'wizard_projectile_task.cpp', 'wizard_projectile_task.hpp')),
    *('reconstruction/combat/' + name for name in (
        'autonomy.hpp', 'ai.hpp', 'control.hpp', 'melee.hpp')),
    'tests/owner-campaign-wizard-test.cpp', REFERENCE, 'tests/rts-controls-freestanding32.h',
    'tools/test-owner-campaign-wizard.py', 'tools/original_x86.py',
)


def fingerprints():
    return {path: sha256((ROOT/path).read_bytes()).hexdigest() for path in SOURCES}


def checks(output, label):
    result = re.search(rf'^{label} (\d+) checks$', output, re.M)
    if not result or not int(result[1]):
        raise ValueError(f'{label}: check count missing')
    return int(result[1])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', type=Path, default=ROOT)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or args.report.exists():
        parser.error('Require fresh output under working/ and a new report')
    out.mkdir(parents=True)
    source_hashes = fingerprints()
    original_root = args.original_root.resolve()
    original = original_root/'original/Arcane_Nocd/Chaos.exe'
    manifest = original_root/'tools/original-manifest.sh'
    report = dict(schema=1, success=False, original_sha256=PIN,
                  sources=source_hashes, commands=[], logs={})

    def run(label, args):
        command = list(map(str, args))
        report['commands'].append(command)
        result = subprocess.run(command, capture_output=True, text=True, cwd=ROOT, timeout=120)
        report['logs'][label] = result.stdout + result.stderr
        result.check_returncode()
        return result.stdout

    try:
        run('original-before', [manifest, 'verify'])
        image = PE32(original.read_bytes())
        if image.sha256 != PIN:
            raise ValueError('Unsupported original build')
        regions = {start: image.read(start, end-start) for start, end in (RANGES | SUPPORT).items()}
        report['original_methods'] = {
            hex(start): dict(end=end, sha256=sha256(regions[start]).hexdigest(),
                             anchor=regions[start][:16].hex()) for start, end in RANGES.items()
        }
        report['support_bodies'] = {
            hex(start): dict(end=end, sha256=sha256(regions[start]).hexdigest())
            for start, end in SUPPORT.items()
        }
        build = out/'native'
        run('configure', ['cmake', '-S', ROOT/'reconstruction/creature-ai', '-B', build,
                          '-G', 'Ninja', '-DCMAKE_CXX_COMPILER=clang++', '-DCMAKE_BUILD_TYPE=Release'])
        run('build', ['cmake', '--build', build, '-j', '2', '--target', NATIVE])
        native = build/NATIVE
        native_output = run('native', [native])
        rows = ''.join(f'{{{start:#x}, {len(data)}, (const unsigned char[]){{'
                       + ','.join(map(str, data)) + '}},\n' for start, data in regions.items())
        (out/'campaign-wizard-original.inc').write_text(
            'static const struct { uintptr_t address; unsigned size; const unsigned char *bytes; } bodies[] = {\n'
            + rows + '};\n')
        reference = out/'original'
        run('build-reference', ['clang', '--target=i386-linux-gnu', '-std=c17', '-O2',
            '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-ffreestanding',
            '-mstackrealign', '-fno-builtin', '-fno-stack-protector', '-fno-pie', '-nostdlib', '-static',
            '-fuse-ld=lld', '-Wl,-e,_start,--image-base=0x10000000',
            '-I', out, ROOT/REFERENCE, '-o', reference])
        if platform.machine() in ('arm64', 'aarch64'):
            guest, stdout = out/'guest.sh', out/'guest.stdout'
            guest.write_text(shlex.join(['FEXInterpreter', str(reference)])
                             + ' > ' + shlex.quote(str(stdout)) + ' 2>&1\n')
            try:
                run('muvm', ['muvm', '--', '/bin/sh', guest])
            finally:
                if stdout.is_file():
                    report['logs']['original'] = stdout.read_text()
            original_output = stdout.read_text()
        else:
            original_output = run('original', [reference])
        report.update(native_checks=checks(native_output, 'portable campaign wizard:'),
                      original_checks=checks(original_output, 'original campaign wizard:'),
                      original_executed=[hex(start) for start in RANGES],
                      binaries={path.name: sha256(path.read_bytes()).hexdigest()
                                for path in (native, reference)})
        report['success'] = True
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            after = run('original-after', [manifest, 'verify'])
            report['original_unchanged'] = (sha256(original.read_bytes()).hexdigest() == PIN
                                            and after == report['logs'].get('original-before'))
            report['sources_stable'] = fingerprints() == source_hashes
            report['success'] &= report['original_unchanged'] and report['sources_stable']
        finally:
            digest = write_report(ROOT, args.report, (json.dumps(report, indent=2) + '\n').encode())
            print(digest)
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
