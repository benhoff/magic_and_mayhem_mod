#!/usr/bin/env python3
"""Exercise interrupted queue/pressure deadlines with actual C and API fakes."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from coverage_evidence import Reader, write_report

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--claims', type=Path, required=True)
    parser.add_argument('--report', required=True)
    parser.add_argument('--baseline', default='575371a8768f13aed133d663076e3d2c8430b4ab',
                        help='Pinned pre-fix source for reproducible negative controls')
    args = parser.parse_args()
    declaration = json.loads(args.claims.read_text())
    sources = declaration['sources']
    required = ['runtime/render/command_queue.h', 'runtime/render/command_pressure.h',
                'runtime/render/copy_order.h', 'runtime/render/command_channel.h',
                'tests/render-command-writer-test.c', 'tests/render-command-queue-test.c',
                'tests/render-command-pressure-test.c', 'tools/test-render-resume.py']
    if not set(required) <= sources.keys():
        raise ValueError('Declaration omits tested sources')

    def stable():
        return all(not Path(p).is_absolute() and (ROOT/p).resolve().is_relative_to(ROOT)
                   and hashlib.sha256((ROOT/p).read_bytes()).hexdigest() == digest
                   for p, digest in sources.items())

    if not stable():
        raise ValueError('Prospective sources changed')
    parent = ROOT/'working/tests/render-resume'
    parent.mkdir(parents=True, exist_ok=True)
    run = Path(tempfile.mkdtemp(prefix='run-', dir=parent))
    report = dict(schema=1, success=False, claims=declaration['claims'], sources=sources,
                  cases={}, reproduction='python3 -B tools/test-render-resume.py --claims '
                  + str(args.claims) + ' --report ' + args.report,
                  scope='Actual C queue/copy admission with deterministic Win32, worker and '
                  'reader fakes, including60s scheduling gaps and slow drain beyond5s. '
                  'No physical system suspend, original game, GPU restoration or other watchdogs.')
    try:
        baseline = subprocess.check_output(['git', 'rev-parse', args.baseline], cwd=ROOT, text=True).strip()
        report['baseline'] = baseline
        report['negative_controls'] = {}
        # Use identical new tests against one original header at a time. A
        # behavioral rejection is required, not a compile failure. Retain the
        # exact original bytes/hash in SQLite so later HEAD changes cannot
        # silently select a different baseline.
        for header in ['command_queue.h', 'command_pressure.h']:
            case = run/header.removesuffix('.h')
            for path in required + [str(p.relative_to(ROOT)) for p in (ROOT/'protocols/include/mnm').glob('*.h')]:
                target = case/path
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(ROOT/path, target)
            old = subprocess.check_output(['git', 'show', baseline+':runtime/render/'+header], cwd=ROOT)
            (case/'runtime/render'/header).write_bytes(old)
            binary = case/'negative'
            compatibility = ['-DCOMMAND_SCHEDULING_GAP_MS=1000u'] if header == 'command_queue.h' else []
            subprocess.run(['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', '-O2', *compatibility,
                            str(case/'tests/render-command-pressure-test.c'), '-o', str(binary)],
                           check=True, timeout=60)
            result = subprocess.run([str(binary)], capture_output=True, text=True, timeout=60)
            report['negative_controls'][header] = dict(returncode=result.returncode, stdout=result.stdout,
                stderr=result.stderr, original_source=old.decode(), original_sha256=hashlib.sha256(old).hexdigest())
            assert result.returncode == 1, 'Original policy did not reject the new recovery schedule'
        for label, flags in [('native', ['-O2']), ('sanitized', ['-O1', '-g',
                             '-fsanitize=address,undefined', '-fno-omit-frame-pointer'])]:
            binary = run/label
            command = ['clang', '-std=c11', '-Wall', '-Wextra', '-Werror', *flags,
                       str(ROOT/'tests/render-command-pressure-test.c'), '-o', str(binary)]
            subprocess.run(command, check=True, timeout=60)
            result = subprocess.run([str(binary)], capture_output=True, text=True,
                                    timeout=60, env=dict(os.environ, ASAN_OPTIONS='detect_leaks=1'))
            report['cases'][label] = dict(command=command, returncode=result.returncode,
                                          stdout=result.stdout, stderr=result.stderr,
                                          binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest())
            result.check_returncode()
            rows = [json.loads(line) for line in result.stdout.splitlines()]
            assert rows and all(row['success'] for row in rows)
            assert rows[-2]['scheduling_gap_cases'] == 7
            assert rows[-1]['scheduling_gap_cases'] == 5
            assert rows[-1]['slow_drain_beyond_deadline']
            assert rows[-1]['owned_bytes'] == 83895920
            report['cases'][label]['results'] = rows
        report['success'] = True
    except (OSError, ValueError, AssertionError, subprocess.SubprocessError) as error:
        report['error'] = type(error).__name__ + ': ' + str(error)
    finally:
        report['sources_stable'] = stable()
        report['success'] &= report['sources_stable']
        digest = write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
        with Reader(ROOT) as reader:
            assert reader.json(args.report) == report
        print(json.dumps(dict(success=report['success'], record=args.report, sha256=digest,
                              artifacts=str(run.relative_to(ROOT)), error=report.get('error'))))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
