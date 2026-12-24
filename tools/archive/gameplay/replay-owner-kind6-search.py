#!/usr/bin/env python3
"""Run the portable regional search on a read-only No-CD kind-6 capture."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from coverage_evidence import read_bytes, write_report

ROOT = Path(__file__).resolve().parents[1]
SOURCES = (
    'tools/owner-kind6-search-replay.cpp',
    'reconstruction/creature-ai/regional_navigation.cpp',
    'reconstruction/creature-ai/owner_task_lifecycle.cpp',
    'reconstruction/combat/melee.cpp',
    'reconstruction/pathfinding/route_neighbors.cpp',
    'reconstruction/pathfinding/route_search.cpp',
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--candidates', type=Path)
    parser.add_argument('--methods', type=Path)
    parser.add_argument('--compiler', default='clang++')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    if args.methods and not args.candidates:
        parser.error('--methods requires --candidates from the same run')
    capture = args.capture.resolve()
    trace = read_bytes(capture, root=ROOT)
    candidates = read_bytes(args.candidates.resolve(), root=ROOT) if args.candidates else b''
    methods = read_bytes(args.methods.resolve(), root=ROOT) if args.methods else b''
    working = ROOT / 'working'
    with tempfile.TemporaryDirectory(prefix='kind6-search-', dir=working) as run_dir:
        run = Path(run_dir)
        program = run / 'search'
        inputs = run / 'trace.bin'
        inputs.write_bytes(trace)
        command = [args.compiler, '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror',
                   '-ffunction-sections', '-fdata-sections', *SOURCES,
                   '-Wl,--gc-sections', '-o', str(program)]
        subprocess.run(command, cwd=ROOT, check=True)
        replay = [program, inputs]
        if args.candidates:
            candidate_data = run / 'candidates.bin'
            candidate_data.write_bytes(candidates)
            replay.append(candidate_data)
        if args.methods:
            method_data = run / 'methods.bin'
            method_data.write_bytes(methods)
            replay.append(method_data)
        result = subprocess.run(replay, capture_output=True, text=True, check=False)
    if result.stderr:
        sys.stderr.write(result.stderr)
    if result.returncode not in (0, 1):
        return 2
    comparison = json.loads(result.stdout)
    report = {
        'schema': 1,
        'compiler': args.compiler,
        'trace_sha256': hashlib.sha256(trace).hexdigest(),
        'comparison': comparison,
    }
    if args.candidates:
        report['candidates_sha256'] = hashlib.sha256(candidates).hexdigest()
    if args.methods:
        report['methods_sha256'] = hashlib.sha256(methods).hexdigest()
    if args.report:
        write_report(ROOT, args.report, (json.dumps(report, indent=2) + '\n').encode())
    print(json.dumps(report, indent=2))
    return result.returncode


if __name__ == '__main__':
    raise SystemExit(main())
