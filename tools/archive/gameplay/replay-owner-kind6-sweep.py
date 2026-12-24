#!/usr/bin/env python3
"""Compare preparation, search, candidate scores and installation from one No-CD run."""
import argparse
from hashlib import sha256
import io
import json
from pathlib import Path
import runpy
import shlex
import subprocess
import sys
import tempfile
import zipfile

from coverage_evidence import read_bytes, write_report

ROOT = Path(__file__).resolve().parents[1]
TRACE_NAMES = ('sweep', 'features', 'search', 'candidates', 'methods')
SOURCES = ('tools/owner-kind6-sweep-replay.cpp',
           'reconstruction/creature-ai/brain_inference.cpp',
           'reconstruction/creature-ai/owner_memory_groups.cpp',
           'reconstruction/creature-ai/owner_task_lifecycle.cpp',
           'reconstruction/creature-ai/owner_task_probe.cpp',
           'reconstruction/creature-ai/owner_planner.cpp',
           'reconstruction/creature-ai/ownership_helpers.cpp',
           'reconstruction/combat/melee.cpp',
           'reconstruction/creature-ai/regional_danger.cpp',
           'reconstruction/creature-ai/regional_navigation.cpp',
           'reconstruction/pathfinding/route_neighbors.cpp',
           'reconstruction/pathfinding/route_search.cpp')


def run(command):
    result = subprocess.run(command, cwd=ROOT, check=False, capture_output=True, text=True)
    if result.stderr:
        sys.stderr.write(result.stderr)
    if result.returncode not in (0, 1):
        raise RuntimeError(f'Replay failed before comparison: {command[0]}')
    return result.returncode == 0, json.loads(result.stdout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path, help='SQLite reference or ZIP containing the five same-run traces')
    parser.add_argument('--compiler', default='clang++')
    parser.add_argument('--report', type=Path)
    args = parser.parse_args()
    payload = read_bytes(args.capture.resolve(), root=ROOT)
    with zipfile.ZipFile(io.BytesIO(payload)) as bundle, tempfile.TemporaryDirectory(
            prefix='kind6-sweep-', dir=ROOT / 'working') as directory:
        run_dir = Path(directory)
        paths = {name: run_dir / (name + '.bin') for name in TRACE_NAMES}
        for name, path in paths.items():
            member = bundle.getinfo(path.name)
            if sum(item.filename == member.filename for item in bundle.infolist()) != 1 or member.file_size > 8 * 1024**2:
                raise ValueError('Unexpected trace entry size or duplicate member: ' + name)
            path.write_bytes(bundle.read(member))
        program = run_dir / 'sweep'
        flags = ['-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror']
        subprocess.run([args.compiler, *flags, '-ffunction-sections', '-fdata-sections',
                        *SOURCES, '-Wl,--gc-sections', '-o', str(program)], cwd=ROOT, check=True)
        sweep_ok, sweep = run([program, paths['sweep'], paths['candidates'], paths['features'], paths['search']])
        search_ok, search = run([sys.executable, '-B', 'tools/replay-owner-kind6-search.py',
            paths['search'], '--candidates', paths['candidates'], '--methods', paths['methods'],
            '--compiler', args.compiler])
        feature_ok, features = run([sys.executable, '-B', 'tools/replay-owner-kind6-features.py',
            paths['features'], '--compiler', args.compiler])
    dependencies = {'tools/replay-owner-kind6-sweep.py'}
    # The component runner owns build flags and direct source lists. Read those
    # lists without launching another comparison.
    all_sources = set(SOURCES)
    for tool in ('tools/replay-owner-kind6-search.py', 'tools/replay-owner-kind6-features.py'):
        dependencies.add(tool)
        all_sources.update(runpy.run_path(str(ROOT / tool))['SOURCES'])
    for source in sorted(all_sources):
        output = subprocess.check_output([args.compiler, '-std=c++17', '-MM', source], cwd=ROOT, text=True)
        paths = shlex.split(output.replace('\\\n', ' ').partition(':')[2])
        dependencies.update((ROOT / path).resolve().relative_to(ROOT).as_posix() for path in paths)
    same_offer_count = sweep['scores'] == features['comparison']['cases']
    observed_search = search['comparison']
    search_fields = ('unmatched', 'refused', 'incomplete', 'budget_diffs',
                     'endpoint_diffs', 'path_diffs', 'movement_diffs', 'rng_diffs',
                     'duration_diffs', 'candidate_path_diffs', 'method_budget_diffs',
                     'candidate_records_dropped')
    sampled_search_matches = (observed_search['calls'] > 0 and
        observed_search['calls'] == observed_search['compared'] and
        observed_search['candidate_path_witnesses'] == sweep['scores'] and
        not any(observed_search[field] for field in search_fields))
    success = (sweep_ok and sampled_search_matches and feature_ok and same_offer_count
               and sweep['scores'] > 0 and sweep['ranking_offers'] > 0)
    result = {'schema': 1, 'success': success, 'compiler': args.compiler,
              'capture_sha256': sha256(payload).hexdigest(), 'sweep': sweep,
              'search': search, 'features': features, 'same_offer_count': same_offer_count,
              'complete_search_capture': search_ok, 'sampled_search_matches': sampled_search_matches,
              'sources': {name: sha256((ROOT / name).read_bytes()).hexdigest() for name in sorted(dependencies)}}
    encoded = (json.dumps(result, indent=2) + '\n').encode()
    if args.report:
        write_report(ROOT, args.report, encoded)
    print(encoded.decode(), end='')
    return 0 if success else 1


if __name__ == '__main__':
    raise SystemExit(main())
