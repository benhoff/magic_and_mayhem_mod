#!/usr/bin/env python3
"""Reproduce the portable kind-6 feature prefix against a paired original capture."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from coverage_evidence import read_bytes, write_report

ROOT = Path(__file__).resolve().parents[1]
SOURCES = (
    'tools/owner-kind6-feature-replay.cpp',
    'reconstruction/creature-ai/owner_task6_feature_inputs.cpp',
    'reconstruction/creature-ai/owner_group_features.cpp',
    'reconstruction/creature-ai/owner_planner_features.cpp',
    'reconstruction/creature-ai/wizard_spell_control.cpp',
    'reconstruction/creature-ai/ownership_helpers.cpp',
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--compiler', default='clang++')
    parser.add_argument('--sanitize', action='store_true')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    trace = read_bytes(args.capture.resolve(), root=ROOT)
    with tempfile.TemporaryDirectory(prefix='kind6-features-', dir=ROOT / 'working') as directory:
        run = Path(directory)
        program = run / 'feature-replay'
        inputs = run / 'features.bin'
        inputs.write_bytes(trace)
        flags = ['-O1', '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer'] if args.sanitize else ['-O2']
        subprocess.run([args.compiler, '-std=c++17', '-Wall', '-Wextra', '-Werror', *flags,
                        *SOURCES, '-o', str(program)], cwd=ROOT, check=True)
        env = dict(os.environ)
        if args.sanitize:
            env.update(ASAN_OPTIONS='detect_leaks=1:halt_on_error=1', UBSAN_OPTIONS='halt_on_error=1')
        result = subprocess.run([program, inputs], env=env, capture_output=True, text=True, check=False)
    if result.stderr:
        sys.stderr.write(result.stderr)
    if result.returncode not in (0, 1):
        return 2
    report = {
        'schema': 1, 'compiler': args.compiler, 'sanitized': args.sanitize,
        'trace_sha256': hashlib.sha256(trace).hexdigest(),
        'comparison': json.loads(result.stdout),
    }
    encoded = json.dumps(report, indent=2) + '\n'
    if args.report:
        write_report(ROOT, args.report, encoded.encode())
    print(encoded, end='')
    return result.returncode


if __name__ == '__main__':
    raise SystemExit(main())
