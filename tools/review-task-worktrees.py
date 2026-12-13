#!/usr/bin/env python3
"""Identify integrated worktrees for owner review. Never remove files or refs."""
import json
from pathlib import Path
import subprocess


def git(root, *args):
    return subprocess.check_output(['git', '--no-optional-locks', '-C', str(root), *args],
                                   text=True, errors='surrogateescape')


def review(root):
    master = git(root, 'rev-parse', 'master').strip()
    merged = set(git(root, 'for-each-ref', '--merged=' + master, '--format=%(refname)',
                     'refs/heads').splitlines())
    records = git(root, 'worktree', 'list', '--porcelain', '-z').split('\0\0')
    checkouts = []
    for record in filter(None, records):
        values = {s.partition(' ')[0]: s.partition(' ')[2] for s in record.split('\0')}
        path = Path(values['worktree'])
        branch = values.get('branch')
        if branch == 'refs/heads/master':
            continue
        holds = [key for key in ('locked', 'prunable', 'detached', 'bare') if key in values]
        if branch not in merged:
            holds.append('integration unconfirmed')
        if not holds:
            try:
                if git(path, 'status', '--porcelain', '--ignored', '--untracked-files=normal'):
                    holds.append('changed, untracked or ignored data')
                if git(path, 'rev-parse', 'HEAD').strip() != values['HEAD']:
                    holds.append('HEAD advanced')
            except (OSError, subprocess.CalledProcessError):
                holds.append('inspection failed')
        checkouts.append(dict(path=str(path), branch=branch, head=values.get('HEAD'), holds=holds))
    return dict(master=master, merged_local_branches=len(merged), checkouts=checkouts,
                limits='Candidates require owner completion, consumer, pin, custody and inventory review.')


if __name__ == '__main__':
    print(json.dumps(review(Path.cwd()), indent=2))
