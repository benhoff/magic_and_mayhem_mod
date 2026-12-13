#!/usr/bin/env python3
"""Preview or group skipped, unlinked runtime binary pointers in an owned checkout."""
import argparse
from collections import defaultdict
from contextlib import closing
import json
import os
from pathlib import Path
import subprocess

from coverage_bookkeeping import atomic_replace
from coverage_evidence import identity
from coverage_scoped import REGISTER, INDEX, View, dependencies, dependency_paths, git, strings
from evidence_local import local_evidence
from evidence_manifest import NAME, encode, exact_moves, decode


def plan(view, skipped, keep):
    groups = defaultdict(dict)
    for name in skipped - keep:
        if not name.startswith('research/runtime/') or not name.endswith('.bin'):
            continue
        if view.entries[name][0] != b'100644':
            continue
        data = view.raw(name)
        if len(data) <= 160 and identity(data):
            directory, _, filename = name.rpartition('/')
            groups[directory][filename] = data
    for directory, entries in sorted(groups.items()):
        target = directory + '/' + NAME
        previous = view.raw(target) if target in view.entries else None
        rows = decode(previous) if previous else {}
        data = encode(rows | entries)
        paths = {n: directory + '/' + n for n in entries}
        moved = exact_moves(previous, data, {n: view.entries[p] for n, p in paths.items()})
        if moved != entries.keys():
            raise ValueError('Duplicate physical and virtual pointers in ' + directory)
        yield target, previous, data, paths.values()


def compact(root, execute):
    branch = git(root, 'symbolic-ref', '--short', 'HEAD').strip()
    head = git(root, 'rev-parse', 'HEAD').decode().strip()
    if execute and (branch in (b'master', b'main') or git(root, 'status', '--porcelain')):
        raise ValueError('Use a clean owned sparse task checkout')
    skipped = {os.fsdecode(row[2:]) for row in git(root, 'ls-files', '-tz').split(b'\0')
               if row.startswith(b'S ')}
    with local_evidence(root, verify_archives=False), closing(View(root, revision=head)) as view:
        reg = view.value(REGISTER)
        if INDEX not in reg:
            raise ValueError('Pinned dependency index required')
        deps = dependencies(view, reg)
        keep = {os.path.normpath(p) for p in strings(reg) if '.bin' in p}
        for ev in reg['evidence']:
            keep.update(dependency_paths(ev, deps[ev['id']]))
        batch = list(plan(view, skipped, keep))
    names = [path for _, _, _, paths in batch for path in paths]
    if execute and names:
        if git(root, 'rev-parse', 'HEAD').decode().strip() != head or git(root, 'status', '--porcelain'):
            raise ValueError('Checkout changed during planning')
        for name in names:
            if os.path.lexists(root / name):
                raise ValueError('Refusing to remove a materialized file: ' + name)
        for target, previous, data, _ in batch:
            path = root / target
            if path.resolve() != path:
                raise ValueError('Unsafe manifest path: ' + target)
            atomic_replace(path, data, previous)
        # Only absent skip-worktree entries. No working files or payloads are deleted.
        subprocess.run(['git', '-C', str(root), 'update-index', '--force-remove', '-z', '--stdin'],
                       input=b''.join(os.fsencode(n) + b'\0' for n in sorted(names, reverse=True)), check=True)
        deleted = set(filter(None, git(root, 'diff', '--cached', '--name-only', '--no-renames',
                                       '--diff-filter=D', '-z', head).split(b'\0')))
        if deleted != set(map(os.fsencode, names)):
            raise ValueError('Unexpected staged paths; preserve checkout for inspection')
        subprocess.run(['git', '-C', str(root), 'add', '--', *(m[0] for m in batch)], check=True)
    return dict(base=head, manifests=len(batch), pointers=len(names), execute=execute,
                manifest_bytes=sum(len(m[2]) for m in batch))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--execute', action='store_true')
    print(json.dumps(compact(Path.cwd().resolve(), parser.parse_args().execute)))
