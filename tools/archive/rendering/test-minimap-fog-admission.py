#!/usr/bin/env python3
"""Check terrain fog admission and compare the production splice with No-CD."""
import argparse
import hashlib
import json
import os
import platform
from pathlib import Path
import shlex
import subprocess

from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
ORIGINAL_SHA = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
SPLICE = [
    'tests/minimap-fog-splice-test.c', 'tests/pixel-splice-state-probe.S',
    'runtime/canvas-writers/minimap_bridge.c', 'runtime/canvas-writers/minimap_route.c',
    'runtime/canvas-writers/minimap_entry.S', 'reconstruction/rendering/minimap_pixels.c',
    'reconstruction/rendering/pixel_kernel.c',
]
CONTROL = 'tests/minimap-fog-region-test.c'
SOURCES = SPLICE + [
    CONTROL, 'runtime/canvas-writers/minimap_memory.h', 'runtime/canvas-writers/minimap_route.h',
    'runtime/canvas-writers/minimap_scalar_stores.h', 'runtime/canvas-writers/producer_status.h',
    'runtime/canvas-writers/history.h', 'runtime/shadow/win32_min.h',
    'reconstruction/rendering/minimap_pixels.h', 'reconstruction/rendering/pixel_kernel.h',
    'reconstruction/rendering/minimap_ping.h', 'tests/rts-controls-freestanding32.h', 'tools/original-manifest.sh',
    'protocols/include/mnm/cpu_word_store_v1.h', 'runtime/native-draw/cpu_word_stores.h',
    'runtime/native-draw/dirty_bytes.h',
    'tools/test-minimap-fog-admission.py',
]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out, record = args.output.resolve(), args.report.resolve()
    if out.exists() or record.exists() or not out.is_relative_to(ROOT/'working') or not record.is_relative_to(ROOT/'research/runtime'):
        parser.error('Require fresh owned working output and research/runtime evidence paths')
    out.mkdir(parents=True)
    original = ROOT/'original/Arcane_Nocd/Chaos.exe'
    report = dict(schema=1, success=False, original_sha256=ORIGINAL_SHA,
                  sources={name: sha((ROOT/name).read_bytes()) for name in SOURCES},
                  scope='One-region fog proofs and exact original terrain versus the actual production splice in an i386 host with supplied Win32 and owned-plane adapters. Also compares the native ping footprint to unmodified original 0x556380 over all four rotations, 16 phases, and clipped and wrapped inputs.',
                  commands=[], artifacts={})

    def run(label, command, env=None):
        command = list(map(str, command))
        p = subprocess.run(command, cwd=ROOT, capture_output=True, env=env, timeout=90)
        report['commands'].append(dict(label=label, command=command, exit=p.returncode))
        (out/(label+'.log')).write_bytes(p.stdout+p.stderr)
        p.check_returncode()
        return p.stdout

    try:
        if sha(original.read_bytes()) != ORIGINAL_SHA:
            raise ValueError('Unexpected No-CD image')
        run('original-before', [ROOT/'tools/original-manifest.sh', 'verify'])
        flags = ['-std=c11', '-Wall', '-Wextra', '-Werror']
        for label, options in [('release', ['-O2']),
                               ('sanitized', ['-O1','-g','-fsanitize=address,undefined'])]:
            binary = out/label
            run(label+'-build', ['clang', *flags, *options, CONTROL, '-o', binary])
            proof = run(label+'-run', [binary], dict(os.environ, ASAN_OPTIONS='detect_leaks=0'))
            if b'4,096 adjacent cells use one VirtualQuery.' not in proof:
                raise ValueError('Fog cell proof did not run')
        binary = out/'terrain-i386'
        run('i386-build', ['clang', *flags, '--target=i386-linux-gnu', '-march=i686', '-mno-sse', '-mno-mmx',
            '-O2','-ffreestanding','-fno-builtin','-fno-stack-protector','-fno-pie','-fdeclspec',
            '-Wno-ignored-attributes','-nostdlib','-static','-fuse-ld=lld',
            '-Wl,-e,_start,--image-base=0x10000000','-DMNM_MINIMAP_WRITER_SELFTEST',
            *SPLICE, '-o', binary])
        if platform.machine() in ('aarch64','arm64'):
            launcher = out/'execute-i386.sh'
            log, status = out/'i386-executed.log', out/'i386-exited'
            launcher.write_text(f'cd {shlex.quote(str(ROOT))} || exit 90\n'
                f'FEXInterpreter {shlex.quote(str(binary))} > {shlex.quote(str(log))} 2>&1\n'
                f'code=$?\nprintf "%s\\n" "$code" > {shlex.quote(str(status))}\nexit "$code"\n')
            run('muvm', ['muvm', '--', '/bin/bash', launcher])
            if status.read_text().strip() != '0':
                raise ValueError('Original terrain fixture failed in FEX')
            proof = log.read_bytes()
        else:
            proof = run('i386-executed', [binary])
        if proof.splitlines() != [
                b'67 original/native terrain cases matched pixels and caller state. One refusal forwarded.',
                b'34 committed batches, 33 scalar fallbacks and private-surface dirty/refusal controls.',
                b'7168 original/native ping cases matched full surface words.',
                b'3033 interior cases matched the ordered write count across all 16 phases.']:
            raise ValueError('Missing actual original terrain comparisons')
        report.update(success=True, terrain_cases=67, rectangular_cases=4, forwarded_cases=1,
                      batch_commits=34, scalar_fallbacks=33, protected_store_controls=True,
                      ping_cases=7168, interior_ping_counts=3033)
    except (ValueError,OSError,subprocess.SubprocessError) as error:
        report['error'] = str(error)
    finally:
        try:
            run('original-after', [ROOT/'tools/original-manifest.sh', 'verify'])
            report['original_unchanged'] = sha(original.read_bytes()) == ORIGINAL_SHA
        except (OSError,subprocess.SubprocessError) as error:
            report.update(original_unchanged=False, manifest_error=str(error))
        report['sources_stable'] = all(sha((ROOT/name).read_bytes()) == digest for name,digest in report['sources'].items())
        report['success'] &= report['sources_stable'] and report['original_unchanged']
        for path in sorted(out.iterdir()):
            if path.is_file():
                raw = path.read_bytes()
                name = record.with_name(record.stem+'-'+path.name+'.bin')
                report['artifacts'][path.name] = dict(record=name.relative_to(ROOT).as_posix(),
                    bytes=len(raw), sha256=write_report(ROOT,name,raw))
        digest = write_report(ROOT,record,(json.dumps(report,indent=2)+'\n').encode())
        print(json.dumps(dict(record=str(record), sha256=digest, success=report['success'], error=report.get('error'))))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
