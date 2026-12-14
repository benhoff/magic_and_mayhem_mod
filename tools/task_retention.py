"""Compact retention manifests and read-only expiry review for working/task-retention/."""
from collections import Counter
from datetime import datetime, timedelta, timezone
import json
import os
from pathlib import Path
import re
import stat

from evidence_lifecycle import now, timestamp

MANIFEST = 'manifest.json'
REQUIRED_FIELDS = ('task', 'owner', 'purpose')
ALLOWED_FIELDS = {'schema', 'task', 'owner', 'purpose', 'commit', 'created_at',
                  'hold_until', 'budget_mib', 'notes'}


def validate_manifest(value):
    if not isinstance(value, dict) or value.get('schema') != 1:
        raise ValueError('Invalid task-retention manifest schema')
    extra = set(value) - ALLOWED_FIELDS
    if extra:
        raise ValueError('Unknown task-retention manifest fields: ' + ', '.join(sorted(extra)))
    for field in REQUIRED_FIELDS:
        if not isinstance(value.get(field), str) or not value[field].strip():
            raise ValueError('Missing task-retention manifest field: ' + field)
    commit = value.get('commit')
    if commit is not None and not (isinstance(commit, str) and re.fullmatch('[0-9a-f]{40}', commit)):
        raise ValueError('Invalid commit hash in task-retention manifest')
    for ts_field in ('created_at', 'hold_until'):
        if value.get(ts_field) is not None:
            timestamp(value[ts_field])
    budget = value.get('budget_mib')
    if budget is not None and (type(budget) not in (int, float) or budget < 0):
        raise ValueError('Invalid budget_mib in task-retention manifest')
    return value


def write_manifest(directory, *, task, owner, purpose, commit=None, hold_until=None, budget_mib=None, notes=''):
    from btrfs_storage import enable_zstd_compression
    directory = Path(directory)
    directory.mkdir(parents=True, exist_ok=True)
    enable_zstd_compression(directory)
    record = dict(schema=1, task=task, owner=owner, purpose=purpose, created_at=now().isoformat())
    if commit:
        record['commit'] = commit
    if hold_until:
        record['hold_until'] = hold_until
    if budget_mib is not None:
        record['budget_mib'] = budget_mib
    if notes:
        record['notes'] = notes
    validate_manifest(record)
    target = directory / MANIFEST
    target.write_text(json.dumps(record, indent=2, sort_keys=True) + '\n')
    return target, record


def _dir_stats(entry):
    """Return (file_blocks_bytes, file_count, latest_mtime, has_retain) without following symlinks."""
    if entry.is_symlink():
        return 0, 0, entry.lstat().st_mtime, False
    st = entry.lstat()
    if stat.S_ISREG(st.st_mode):
        return st.st_blocks * 512, 1, st.st_mtime, False
    blocks = 0
    files = 0
    latest = st.st_mtime
    has_retain = False
    for r, ds, fs in os.walk(entry, followlinks=False):
        rpath = Path(r)
        ds[:] = [d for d in ds if not (rpath / d).is_symlink()]
        if '.retain' in fs or '.retain' in ds:
            has_retain = True
        for fn in fs:
            fp = rpath / fn
            try:
                s = fp.lstat()
            except OSError:
                continue
            if stat.S_ISREG(s.st_mode):
                blocks += s.st_blocks * 512
                files += 1
                if s.st_mtime > latest:
                    latest = s.st_mtime
    return blocks, files, latest, has_retain


def review_task_retention(main, db, days, observed, limit=20):
    """Read-only expiry triage of working/task-retention/ directories."""
    base = Path(main) / 'working/task-retention'
    if not base.is_dir():
        return dict(entries=0, counts={}, file_blocks_bytes={}, largest_elapsed=[])
    clocks = dict(db.execute('SELECT commit_id, observed_at FROM integrations')) if db is not None else {}
    counts = Counter()
    blocks_by_state = Counter()
    elapsed_items = []
    total_entries = 0

    for entry in sorted(base.iterdir()):
        if entry.name.startswith('.') or entry.is_symlink():
            continue
        total_entries += 1
        blocks, files, latest_mtime, has_retain = _dir_stats(entry)
        mpath = entry / MANIFEST if entry.is_dir() else None
        manifest = None
        if mpath is not None and mpath.is_file() and not mpath.is_symlink():
            try:
                manifest = validate_manifest(json.loads(mpath.read_text()))
            except (OSError, ValueError, json.JSONDecodeError):
                manifest = None

        review_after = None
        if manifest is not None:
            hold_until = timestamp(manifest['hold_until']) if manifest.get('hold_until') else None
            commit = manifest.get('commit')
            clock = clocks.get(commit) if commit else None
            if hold_until and hold_until > observed:
                state = 'held'
                review_after = hold_until.isoformat()
            elif commit and clock is None:
                state = 'pending_integration'
            elif clock is not None:
                end = timestamp(clock) + timedelta(days=days)
                review_after = end.isoformat()
                state = 'in_window' if end > observed else 'elapsed'
            else:
                created = timestamp(manifest['created_at']) if manifest.get('created_at') else datetime.fromtimestamp(latest_mtime, tz=timezone.utc)
                end = created + timedelta(days=days)
                review_after = end.isoformat()
                state = 'in_window' if end > observed else 'elapsed'
        else:
            latest_dt = datetime.fromtimestamp(latest_mtime, tz=timezone.utc)
            end = latest_dt + timedelta(days=days)
            review_after = end.isoformat()
            state = 'unmanifested_recent' if end > observed else 'unmanifested_elapsed'

        counts[state] += 1
        blocks_by_state[state] += blocks
        if state in ('elapsed', 'unmanifested_elapsed'):
            elapsed_items.append(dict(
                name=entry.name,
                state=state,
                file_blocks_bytes=blocks,
                files=files,
                has_retain=has_retain,
                manifested=manifest is not None,
                owner=manifest['owner'] if manifest else None,
                review_after=review_after,
            ))

    elapsed_items.sort(key=lambda item: (-item['file_blocks_bytes'], item['name']))
    return dict(
        entries=total_entries,
        counts=dict(counts),
        file_blocks_bytes=dict(blocks_by_state),
        largest_elapsed=elapsed_items[:limit],
    )
