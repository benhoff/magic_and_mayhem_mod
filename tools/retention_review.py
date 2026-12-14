"""Read-only triage for evidence windows and linked checkout ownership review."""
from collections import Counter, defaultdict
from contextlib import closing
from datetime import timedelta
import json
import os
from pathlib import Path
import sqlite3
import stat
import subprocess

from coverage_gate import REGISTER
from evidence_lifecycle import (POLICY, RETIREMENTS, database, declarations, git, now,
                                read_acceptance, timestamp, validate_policy)


def windows(db, days, observed):
    """The latest consumer wins. Any unclocked acceptance holds the whole object."""
    clocks = dict(db.execute('SELECT commit_id, observed_at FROM integrations'))
    due, holds, sizes, paths = {}, set(), {}, {}
    for commit, in db.execute('SELECT commit_id FROM acceptances'):
        record = read_acceptance(db, commit)
        clock = clocks.get(commit)
        end = timestamp(clock) + timedelta(days=max(days, record['review_days'])) if clock else None
        for item in record['payloads']:
            sha = item['sha256']
            if sizes.setdefault(sha, item['size']) != item['size']:
                raise ValueError('Inconsistent accepted size for ' + sha)
            paths.setdefault(sha, item['path'])
            if end is None:
                holds.add(sha)
            elif sha not in due or end > due[sha][0]:
                due[sha] = end, commit
    for sha, size in sizes.items():
        end, commit = due.get(sha, (None, None))
        state = 'pending_integration' if sha in holds else 'in_window' if end > observed else 'elapsed'
        yield dict(sha256=sha, bytes=size, path=paths[sha], state=state, commit=commit,
                   review_after=end.isoformat() if end and sha not in holds else None)


def evidence_review(root, master, db, limit):
    def read(path):
        return git(root, 'show', master + ':' + path)
    policy = validate_policy(json.loads(read(POLICY)))
    register = json.loads(read(REGISTER))
    active = {register[k]['sha256'] for k in ('code_index', 'change_scope_index') if k in register}
    active.update(row['inventory_sha256'] for row in register.get('builds', []))
    active.update(row['sha256'] for row in register.get('evidence_applicability', []))
    retired = declarations(read) if git(root, 'ls-tree', master, '--', RETIREMENTS) else {}
    from index_retirement import JOURNAL, parse
    batches = parse(read(JOURNAL)) if git(root, 'ls-tree', master, '--', JOURNAL) else []
    expired_indexes = {row['sha256'] for batch in batches for row in batch['indexes']}
    from artifact_retirement import JOURNAL as ARTIFACT_JOURNAL, parse as parse_artifacts
    art_batches = parse_artifacts(read(ARTIFACT_JOURNAL)) if git(root, 'ls-tree', master, '--', ARTIFACT_JOURNAL) else []
    expired_artifacts = {row['sha256'] for batch in art_batches for row in batch['artifacts']}
    ids = defaultdict(list)
    for evidence in register['evidence']:
        ids[evidence['sha256']].append(evidence['id'])
    totals, counts, candidates, unknown = Counter(), Counter(), [], []
    observed = now()
    for row in windows(db, policy['review_days'], observed):
        sha, state = row['sha256'], row['state']
        if state == 'elapsed':
            if sha in active:
                state = 'operational'
            elif sha in expired_indexes and not ids[sha]:
                state = 'index_retirement_declared'
            elif sha in expired_artifacts and not ids[sha]:
                state = 'artifact_retirement_declared'
            elif not ids[sha]:
                state = 'unregistered_or_metadata'
                unknown.append(dict(row, state=state))
            elif all(eid in retired for eid in ids[sha]):
                state = 'declared'
            else:
                state = 'consumer_review'
                candidates.append(dict(row, state=state, evidence=sorted(ids[sha])))
        totals[state] += row['bytes']
        counts[state] += 1
    candidates.sort(key=lambda item: (-item['bytes'], item['sha256']))
    unknown.sort(key=lambda item: (-item['bytes'], item['sha256']))
    unmatched = db.execute('SELECT count(*) FROM integrations LEFT JOIN acceptances USING(commit_id) '
                           'WHERE acceptances.commit_id IS NULL').fetchone()[0]
    return dict(observed_at=observed.isoformat(), objects=dict(counts), logical_bytes=dict(totals),
                integrations_without_acceptance=unmatched, largest=candidates[:limit],
                largest_unclassified=unknown[:limit])


def inspect_checkout(path, main, head, holds):
    from worktree_compaction import git as physical_git, source_idle
    if path == main or path.resolve() != path or not (path/'.git').is_file() or (path/'.git').is_symlink():
        raise ValueError('Expected a non-aliased linked checkout')
    common = git(path, 'rev-parse', '--path-format=absolute', '--git-common-dir')
    if Path(common) != main/'.git' or git(path, 'rev-parse', 'HEAD') != head:
        raise ValueError('Checkout registration changed')
    admin = Path(git(path, 'rev-parse', '--absolute-git-dir'))
    if any((admin/key).exists() for key in ('index.lock', 'locked', 'MERGE_HEAD', 'CHERRY_PICK_HEAD',
                                            'REVERT_HEAD', 'rebase-apply', 'rebase-merge', 'sequencer')):
        holds.add('unfinished_or_locked')
    if physical_git(path, '--no-optional-locks', 'status', '--porcelain', '--untracked-files=normal',
                    '--ignored=matching'):
        holds.add('modified_untracked_or_ignored')
    try:
        source_idle(path)
    except (OSError, ValueError):
        holds.add('process_or_access')
    allocated = 0
    def unreadable(error):
        holds.add('incomplete_scan')
    for folder, dirs, files in os.walk(path, onerror=unreadable, followlinks=False):
        for name in dirs + files:
            entry = Path(folder)/name
            s = entry.lstat()
            if name == '.retain':
                holds.add('pin')
            if stat.S_ISLNK(s.st_mode) or (not stat.S_ISDIR(s.st_mode) and
                                          (s.st_nlink != 1 or not stat.S_ISREG(s.st_mode))):
                holds.add('shared_or_special_file')
            elif stat.S_ISREG(s.st_mode):
                allocated += s.st_blocks * 512
    return allocated


def review(root, inspect=(), limit=20):
    if limit < 0:
        raise ValueError('Review limit cannot be negative')
    source = database(root)
    main = source.parents[2]
    master = git(root, 'rev-parse', '--verify', 'master^{commit}')
    entries = subprocess.check_output(['git', '-C', str(root), 'worktree', 'list', '--porcelain', '-z'])
    selected = {Path(p).absolute() for p in inspect}
    trees = []
    for block in entries.split(b'\0\0'):
        if not block:
            continue
        info = dict(os.fsdecode(line).partition(' ')[::2] for line in block.split(b'\0'))
        path = Path(info['worktree'])
        if path == main:
            continue
        holds = set(info) & {'locked', 'prunable', 'detached'}
        head = info.get('HEAD')
        if not head or subprocess.run(['git', '-C', str(root), 'merge-base', '--is-ancestor', head, master]).returncode:
            holds.add('integration_unconfirmed')
        allocated = None
        if path in selected:
            selected.remove(path)
            try:
                allocated = inspect_checkout(path, main, head, holds)
            except (ValueError, OSError, subprocess.CalledProcessError):
                holds.add('incomplete_scan')
        else:
            holds.add('not_inspected')
        trees.append(dict(path=str(path), head=head, branch=info.get('branch'), holds=sorted(holds),
                          file_blocks_bytes=allocated))
    if selected:
        raise ValueError('Select registered linked worktrees only')
    evidence = None
    task_ret = None
    from task_retention import review_task_retention
    if source.is_file():
        with closing(sqlite3.connect(source.as_uri() + '?mode=ro', uri=True)) as db:
            db.execute('BEGIN')
            evidence = evidence_review(main, master, db, limit)
            days = validate_policy(json.loads(git(main, 'show', master + ':' + POLICY)))['review_days']
            task_ret = review_task_retention(main, db, days, now(), limit)
    else:
        task_ret = review_task_retention(main, None, 14, now(), limit)
    return dict(master=master, evidence=evidence, worktrees=trees, task_retention=task_ret,
                scope='Review only. A missing lifecycle store gives no expiry credit. Confirm owners, pins, '
                      'all consumers, declarations and original bytes separately. Logical bytes and file blocks '
                      'cannot predict physical savings on compressed or shared storage.')
