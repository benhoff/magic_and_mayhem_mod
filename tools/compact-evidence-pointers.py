#!/usr/bin/env python3
"""Preview or group unlinked research SQLite pointers into directory manifests."""
import argparse
from collections import defaultdict
from contextlib import closing
import json
import os
from pathlib import Path
import subprocess

from coverage_bookkeeping import atomic_replace
from coverage_evidence import identity
from coverage_reviews import REVIEWS
from coverage_scoped import REGISTER, INDEX, View, dependencies, dependency_paths, git, strings
from evidence_local import local_evidence
from evidence_manifest import NAME, decode, eligible_path, encode, exact_moves

RETIREMENTS = 'research/runtime/coverage/evidence-retirements.json'
APPLICABILITY_PREFIX = 'research/runtime/coverage/applicability/'


def collect_keep(view, reg, deps):
    keep = {os.path.normpath(p) for p in strings(reg) if p.startswith('research/')}
    for ev in reg['evidence']:
        keep.update(os.path.normpath(p) for p in dependency_paths(ev, deps[ev['id']]))
    for meta in (REVIEWS, RETIREMENTS):
        if meta in view.entries:
            keep.update(os.path.normpath(p) for p in strings(view.value(meta)) if p.startswith('research/'))
    for name in view.entries:
        if name.startswith(APPLICABILITY_PREFIX) and name.endswith('.json'):
            raw = view.raw(name)
            if len(raw) > 160 or not identity(raw):
                keep.update(os.path.normpath(p) for p in strings(json.loads(raw)) if p.startswith('research/'))
    return keep


def plan(view, candidates, keep, *, bin_only=False):
    groups = defaultdict(dict)
    for name in sorted(candidates - keep):
        if bin_only and not name.endswith('.bin'):
            continue
        if not eligible_path(name):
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
        rows = decode(previous, directory=directory) if previous else {}
        data = encode(rows | entries, directory=directory)
        paths = {n: directory + '/' + n for n in entries}
        moved = exact_moves(previous, data, {n: view.entries[p] for n, p in paths.items()}, directory=directory)
        if moved != entries.keys():
            raise ValueError('Duplicate physical and virtual pointers in ' + directory)
        yield target, previous, data, list(paths.values())


def compact(root, execute, *, skipped_only=False, bin_only=False):
    branch = git(root, 'symbolic-ref', '--short', 'HEAD').strip()
    head = git(root, 'rev-parse', 'HEAD').decode().strip()
    if execute and (branch in (b'master', b'main') or git(root, 'status', '--porcelain')):
        raise ValueError('Use a clean owned task checkout')
    skipped = {os.fsdecode(row[2:]) for row in git(root, 'ls-files', '-tz').split(b'\0')
               if row.startswith(b'S ')}
    with local_evidence(root, verify_archives=False), closing(View(root, revision=head)) as view:
        reg = view.value(REGISTER)
        if INDEX not in reg:
            raise ValueError('Pinned dependency index required')
        deps = dependencies(view, reg)
        keep = collect_keep(view, reg, deps)
        candidates = skipped if skipped_only else {n for n in view.entries if eligible_path(n)}
        batch = list(plan(view, candidates, keep, bin_only=bin_only))
        expected_bytes = {path: view.raw(path) for _, _, _, paths in batch for path in paths if path not in skipped}
    names = [path for _, _, _, paths in batch for path in paths]
    materialized = [path for path in names if path not in skipped]
    if execute and names:
        if git(root, 'rev-parse', 'HEAD').decode().strip() != head or git(root, 'status', '--porcelain'):
            raise ValueError('Checkout changed during planning')
        for name in names:
            target = root / name
            if name in skipped:
                if os.path.lexists(target):
                    raise ValueError('Refusing to remove a materialized skipped file: ' + name)
            else:
                if target.is_symlink() or not target.is_file() or target.read_bytes() != expected_bytes[name]:
                    raise ValueError('Working pointer differs from committed blob: ' + name)
        for target, previous, data, _ in batch:
            path = root / target
            if path.is_symlink() or path.resolve() != path:
                raise ValueError('Unsafe manifest path: ' + target)
            atomic_replace(path, data, previous)
        # Remove materialized pointers only after their directory manifests are durably written.
        for name in materialized:
            os.unlink(root / name)
        subprocess.run(['git', '-C', str(root), 'update-index', '--force-remove', '-z', '--stdin'],
                       input=b''.join(os.fsencode(n) + b'\0' for n in sorted(names, reverse=True)), check=True)
        deleted = set(filter(None, git(root, 'diff', '--cached', '--name-only', '--no-renames',
                                       '--diff-filter=D', '-z', head).split(b'\0')))
        if deleted != set(map(os.fsencode, names)):
            raise ValueError('Unexpected staged paths; preserve checkout for inspection')
        subprocess.run(['git', '-C', str(root), 'add', '--pathspec-from-file=-', '--pathspec-file-nul'],
                       input=b''.join(os.fsencode(m[0]) + b'\0' for m in batch), check=True)
    return dict(base=head, manifests=len(batch), pointers=len(names), materialized=len(materialized),
                skipped=len(names) - len(materialized), execute=execute,
                manifest_bytes=sum(len(m[2]) for m in batch))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--execute', action='store_true')
    parser.add_argument('--skipped-only', action='store_true')
    parser.add_argument('--bin-only', action='store_true')
    args = parser.parse_args()
    print(json.dumps(compact(Path.cwd().resolve(), args.execute,
                             skipped_only=args.skipped_only, bin_only=args.bin_only)))
