#!/usr/bin/env python3
"""Preview or create a sparse task checkout from a pinned local commit."""
import argparse
from contextlib import closing
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from coverage_evidence import identity
from coverage_gate import REGISTER
from coverage_scoped import INDEX, View, dependencies, dependency_paths, git, strings
from evidence_local import local_evidence


def layout(root, commit, *, include_drawing_fixtures=False):
    """Keep all ordinary files, named inputs and raw or unrecognized binaries.

    By default, also omits bulk compressed drawing-session fixtures under
    tests/fixtures/drawing-*/*.gz (pass include_drawing_fixtures=True to keep).
    """
    with local_evidence(root, verify_archives=False), closing(View(root, revision=commit)) as view:
        register = view.value(REGISTER)
        if INDEX not in register:
            raise ValueError('A pinned coverage dependency index is required')
        deps = dependencies(view, register)
        keep = {os.path.normpath(p) for p in strings(register) if '.bin' in p}
        for ev in register['evidence']:
            keep.update(dependency_paths(ev, deps[ev['id']]))

        omitted = set()
        exceptions = []
        block = os.statvfs(root).f_frsize
        estimate = 0
        for entry in git(root, 'ls-tree', '-rlz', commit).split(b'\0'):
            if not entry:
                continue
            meta, name = entry.split(b'\t', 1)
            path = os.fsdecode(name)
            size = int(meta.split()[-1])
            if re.fullmatch(r'research/runtime/[^/]*-results-[^/]*/.*\.bin', path):
                if path not in keep and size <= 160 and identity(view.raw(path)):
                    omitted.add(path)
                    continue
                # These are literal include patterns, never user-supplied globs.
                if any(c in path for c in '\r\n'):
                    raise ValueError('Unsupported newline in sparse checkout path')
                exceptions.append('/' + re.sub(r'([\\*?\[])', r'\\\1', path))
            elif (not include_drawing_fixtures
                  and re.fullmatch(r'tests/fixtures/drawing-[^/]+/.*\.gz', path)):
                omitted.add(path)
                continue
            estimate += ((size + block - 1) // block) * block
        # Non-cone patterns retain a full index. Allow for its replacement too.
        estimate += 2 * (root/'.git/index').stat().st_size
        patterns = ['/*', '!/research/runtime/*-results-*/**/*.bin']
        if not include_drawing_fixtures:
            patterns.extend(['!/tests/fixtures/drawing-*/*.gz', '!/tests/fixtures/drawing-*/**/*.gz'])
        patterns.extend(exceptions)
        return patterns, omitted, estimate


def create(root, name, base, execute, *, include_drawing_fixtures=False):
    if not re.fullmatch(r'[A-Za-z0-9][A-Za-z0-9._-]*', name):
        raise ValueError('Use a single task name without directory components')
    branch = 'task/' + name
    git(root, 'check-ref-format', 'refs/heads/' + branch)
    main = Path(git(root, 'rev-parse', '--path-format=absolute', '--git-common-dir').decode().strip()).parent
    target = main/'working/worktrees'/name
    if target.resolve() != target or target.is_symlink() or target.exists():
        raise ValueError('Task checkout must be a new path under working/worktrees')
    commit = git(root, 'rev-parse', '--verify', '--end-of-options', base+'^{commit}').decode().strip()
    patterns, omitted, estimate = layout(main, commit, include_drawing_fixtures=include_drawing_fixtures)
    policy = main/'working/storage-policy-local.json'
    floor = json.loads(policy.read_bytes())['minimum_free_gib'] if policy.is_file() else 0
    free = shutil.disk_usage(main).free
    result = dict(branch=branch, path=str(target), commit=commit, omitted=len(omitted),
                  include_drawing_fixtures=include_drawing_fixtures,
                  estimated_bytes=estimate, free_bytes=free, minimum_free_gib=floor, created=False)
    if not execute:
        return result
    if free - estimate < floor * 2**30:
        raise ValueError('Estimated checkout would breach the local free-space floor')
    # Set patterns before populating the index. Failures preserve the owned
    # checkout for inspection. Never reset or remove an existing worktree.
    subprocess.run(['git', '-C', str(main), 'worktree', 'add', '--no-checkout',
                    '-b', branch, str(target), commit], check=True)
    subprocess.run(['git', '-C', str(target), 'sparse-checkout', 'set', '--no-cone', '--stdin'],
                   input=os.fsencode('\n'.join(patterns)+'\n'), check=True)
    git(target, 'read-tree', '-mu', 'HEAD')
    skipped = {os.fsdecode(row[2:]) for row in git(target, 'ls-files', '-tz').split(b'\0')
               if row.startswith(b'S ')}
    if (skipped != omitted or git(target, 'rev-parse', 'HEAD').decode().strip() != commit
            or git(target, 'status', '--porcelain')):
        raise ValueError('Unexpected checkout contents. Inspect the preserved worktree at ' + str(target))
    return dict(result, created=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('name', help='New task/<name> branch and working/worktrees/<name> directory')
    parser.add_argument('--base', default='master')
    parser.add_argument('--include-drawing-fixtures', action='store_true',
                        help='Check out bulk compressed tests/fixtures/drawing-*/*.gz blobs too')
    parser.add_argument('--execute', action='store_true', help='Create the checkout (default is preview)')
    args = parser.parse_args()
    try:
        print(json.dumps(create(Path(__file__).resolve().parents[1], args.name, args.base, args.execute,
                                include_drawing_fixtures=args.include_drawing_fixtures), indent=2))
    except (ValueError, OSError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))


if __name__ == '__main__':
    main()
