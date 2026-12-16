"""Local multi-agent ready queue, single-leader batched drainer, and safe worktree retirement.

Workers finish and validate on their own task/* branches, then enqueue their ready
commit SHA and exit immediately. A single drainer (serialized by mm-drain.lock,
strictly separate from .git/mm-integration.lock) batches all queued tips through
tools/integrate-work.py, isolates any conflicting tip without blocking clean ones,
and retires owner-authorized worktrees outside promotion admission.
"""
from contextlib import closing, contextmanager
from datetime import datetime, timezone
import fcntl
import json
import os
from pathlib import Path
import secrets
import shutil
import sqlite3
import subprocess
import time

import integration_batch as batch
from integration_queue import FD_VARIABLE, _current, status as admission_status


QUEUE_DB_REL = Path('working/coverage/merge-queue.sqlite3')
DRAIN_LOCK_REL = Path('working/coverage/mm-drain.lock')
DRAINER_WORKTREE_NAME = '_merge-drainer'
DRAINER_HOLDING_BRANCH = 'integrate/_merge-drainer'
GIT_PENDING_MARKERS = (
    'MERGE_HEAD',
    'REBASE_HEAD',
    'CHERRY_PICK_HEAD',
    'BISECT_LOG',
    'index.lock',
    'rebase-merge',
    'rebase-apply',
)


def now_iso():
    return datetime.now(timezone.utc).isoformat()


def git(root, *args):
    return subprocess.check_output(
        ['git', '-C', str(root), *args], stderr=subprocess.PIPE
    ).decode().strip()


def git_bytes(root, *args):
    return subprocess.check_output(
        ['git', '-C', str(root), *args], stderr=subprocess.PIPE
    )


def main_checkout(root):
    root = Path(root).resolve()
    common = Path(git(root, 'rev-parse', '--path-format=absolute', '--git-common-dir'))
    main = common.parent.resolve()
    if 'original' in root.parts or 'original' in main.parts:
        raise ValueError('Merge queue must not operate inside original inputs')
    return main


def queue_db_path(root):
    return main_checkout(root) / QUEUE_DB_REL


def drain_lock_path(root):
    return main_checkout(root) / DRAIN_LOCK_REL


def drain_busy(root):
    path = drain_lock_path(root)
    if not path.exists() and not path.is_symlink():
        return False
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW)
    try:
        try:
            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
            fcntl.flock(fd, fcntl.LOCK_UN)
            return False
        except BlockingIOError:
            return True
    finally:
        os.close(fd)


@contextmanager
def drain_lock(root, *, wait=False):
    """Single-leader lock for candidate batching. Never replaces mm-integration.lock."""
    if _current.get() is not None or os.environ.get(FD_VARIABLE):
        raise ValueError('Drain coordination must run outside promotion admission')
    path = drain_lock_path(root)
    path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(path, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    acquired = False
    started = time.monotonic()
    try:
        flags = fcntl.LOCK_EX if wait else (fcntl.LOCK_EX | fcntl.LOCK_NB)
        try:
            fcntl.flock(fd, flags)
            acquired = True
        except BlockingIOError:
            yield None
            return
        os.ftruncate(fd, 0)
        os.lseek(fd, 0, os.SEEK_SET)
        os.write(fd, (json.dumps(dict(pid=os.getpid(), started_at=now_iso())) + '\n').encode())
        yield dict(wait_seconds=time.monotonic() - started, lock=str(path))
    finally:
        if acquired:
            try:
                fcntl.flock(fd, fcntl.LOCK_UN)
            except OSError:
                pass
        os.close(fd)


def connect_queue(root, *, create=True):
    path = queue_db_path(root)
    if not create and not path.is_file():
        return None
    path.parent.mkdir(parents=True, exist_ok=True)
    if create:
        db = sqlite3.connect(path, timeout=30)
    else:
        db = sqlite3.connect(path.resolve().as_uri() + '?mode=ro', uri=True, timeout=30)
    db.row_factory = sqlite3.Row
    if create:
        db.execute('PRAGMA journal_mode=WAL')
        db.execute('PRAGMA busy_timeout=30000')
        db.execute('PRAGMA foreign_keys=ON')
        db.executescript('''
            CREATE TABLE IF NOT EXISTS queue_entries (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                tip TEXT NOT NULL UNIQUE,
                branch TEXT NOT NULL,
                worktree TEXT NOT NULL,
                reason TEXT NOT NULL,
                validation_reason TEXT NOT NULL,
                index_review_reason TEXT NOT NULL DEFAULT '',
                history_reason TEXT NOT NULL DEFAULT '',
                behaviors_json TEXT NOT NULL DEFAULT '[]',
                message TEXT NOT NULL DEFAULT '',
                retire_on_land INTEGER NOT NULL DEFAULT 0,
                clean_build_on_retire INTEGER NOT NULL DEFAULT 0,
                status TEXT NOT NULL DEFAULT 'queued',
                enqueued_at TEXT NOT NULL,
                updated_at TEXT NOT NULL,
                landed_master TEXT,
                batch_branch TEXT,
                error TEXT
            );
            CREATE TABLE IF NOT EXISTS retirements (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                entry_id INTEGER REFERENCES queue_entries(id),
                tip TEXT NOT NULL,
                branch TEXT NOT NULL,
                worktree TEXT NOT NULL,
                observed_master TEXT NOT NULL,
                outcome TEXT NOT NULL,
                reclaimed_bytes INTEGER NOT NULL DEFAULT 0,
                holds_json TEXT NOT NULL DEFAULT '[]',
                inventory_json TEXT NOT NULL DEFAULT '{}',
                recorded_at TEXT NOT NULL
            );
        ''')
    return db


def _row_to_entry(row):
    return dict(
        id=row['id'],
        tip=row['tip'],
        branch=row['branch'],
        worktree=row['worktree'],
        reason=row['reason'],
        validation_reason=row['validation_reason'],
        index_review_reason=row['index_review_reason'],
        history_reason=row['history_reason'],
        behaviors=json.loads(row['behaviors_json'] or '[]'),
        message=row['message'],
        retire_on_land=bool(row['retire_on_land']),
        clean_build_on_retire=bool(row['clean_build_on_retire']),
        status=row['status'],
        enqueued_at=row['enqueued_at'],
        updated_at=row['updated_at'],
        landed_master=row['landed_master'],
        batch_branch=row['batch_branch'],
        error=row['error'],
    )


def _list_worktrees(root):
    raw = git_bytes(root, 'worktree', 'list', '--porcelain', '-z')
    entries = {}
    for record in filter(None, raw.split(b'\0\0')):
        fields = {}
        flags = set()
        for line in record.split(b'\0'):
            if not line:
                continue
            text = os.fsdecode(line)
            key, sep, value = text.partition(' ')
            if sep:
                fields[key] = value
            else:
                flags.add(key)
        if 'worktree' in fields:
            path = str(Path(fields['worktree']).resolve())
            entries[path] = dict(
                path=path,
                head=fields.get('HEAD', ''),
                branch=fields.get('branch', ''),
                flags=sorted(flags),
            )
    return entries


def _has_pending_git_op(worktree):
    git_dir = Path(git(worktree, 'rev-parse', '--path-format=absolute', '--git-dir'))
    found = [name for name in GIT_PENDING_MARKERS if (git_dir / name).exists()]
    return found


def _is_ancestor(root, commit, ancestor_of):
    return subprocess.run(
        ['git', '-C', str(root), 'merge-base', '--is-ancestor', commit, ancestor_of],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
    ).returncode == 0


def _active_processes_in_tree(worktree):
    """Best-effort Linux /proc check for live processes using worktree as cwd or open fd."""
    target = str(Path(worktree).resolve())
    prefix = target + os.sep
    me = os.getpid()
    proc = Path('/proc')
    if not proc.is_dir():
        return []
    hits = []
    for entry in proc.iterdir():
        if not entry.name.isdigit():
            continue
        pid = int(entry.name)
        if pid == me:
            continue
        try:
            cwd = os.readlink(entry / 'cwd')
            if cwd == target or cwd.startswith(prefix):
                hits.append(dict(pid=pid, kind='cwd', path=cwd))
                continue
        except OSError:
            continue
        fd_dir = entry / 'fd'
        try:
            for fd_entry in fd_dir.iterdir():
                try:
                    link = os.readlink(fd_entry)
                except OSError:
                    continue
                if link == target or link.startswith(prefix):
                    hits.append(dict(pid=pid, kind='fd', path=link))
                    break
        except OSError:
            continue
    return hits


def _safe_remove_dir_no_symlinks(path, root):
    """Remove a directory tree strictly inside root without following symlinks or hardlinks."""
    root = Path(root).resolve()
    target = Path(path)
    if not target.exists() and not target.is_symlink():
        return 0
    if target.is_symlink():
        raise ValueError(f'Refusing to remove symlink: {target}')
    resolved = target.resolve()
    if not resolved.is_relative_to(root) or resolved == root:
        raise ValueError(f'Path escapes worktree root: {target}')
    reclaimed = 0
    for dirpath, dirnames, filenames in os.walk(resolved, topdown=False, followlinks=False):
        current = Path(dirpath)
        for name in filenames:
            item = current / name
            st = os.lstat(item)
            if os.path.islink(item):
                raise ValueError(f'Refusing symlink inside build dir: {item}')
            if st.st_nlink > 1:
                raise ValueError(f'Refusing hardlinked file inside build dir: {item}')
            reclaimed += st.st_blocks * 512 if hasattr(st, 'st_blocks') else st.st_size
        for name in dirnames:
            item = current / name
            if os.path.islink(item):
                raise ValueError(f'Refusing symlink directory inside build dir: {item}')
    shutil.rmtree(resolved)
    return reclaimed


def _bookkeeping_is_exported(worktree, db_path):
    """Return (safe_bool, reason) for removing a worktree's working/coverage/bookkeeping.sqlite3."""
    st = os.lstat(db_path)
    if os.path.islink(db_path) or st.st_nlink > 1:
        return False, 'bookkeeping cache is symlinked or hardlinked'
    try:
        with closing(sqlite3.connect(db_path.resolve().as_uri() + '?mode=ro', uri=True)) as db:
            tables = {r[0] for r in db.execute("SELECT name FROM sqlite_master WHERE type='table'")}
            draft_ids = [r[0] for r in db.execute('SELECT id FROM drafts').fetchall()] if 'drafts' in tables else []
            receipt_ids = [r[0] for r in db.execute('SELECT id FROM receipts').fetchall()] if 'receipts' in tables else []
            if draft_ids or receipt_ids:
                from coverage_reviews import accepted_journal
                journal = accepted_journal(worktree, opaque_receipts=True)
                committed = set()
                for item in journal.get('reviews', []):
                    if isinstance(item, dict) and 'id' in item:
                        committed.add(item['id'])
                for item in journal.get('receipt_index', []):
                    if isinstance(item, dict) and 'id' in item:
                        committed.add(item['id'])
                missing_drafts = [did for did in draft_ids if did not in committed]
                if missing_drafts:
                    return False, f'bookkeeping cache has {len(missing_drafts)} unexported draft(s)'
                missing_receipts = [rid for rid in receipt_ids if rid not in committed]
                if missing_receipts:
                    return False, f'bookkeeping cache has {len(missing_receipts)} unexported receipt(s)'
    except (OSError, sqlite3.Error, ValueError) as exc:
        return False, f'bookkeeping cache inspection failed: {exc}'
    return True, 'all drafts and receipts exported to committed journal'


def _validate_no_links(target, worktree):
    """Return hold reasons if target (file or directory) contains symlinks or hardlinks."""
    holds = []
    if target.is_symlink():
        holds.append(f'symlink in build output: {target.relative_to(worktree)}')
        return holds
    if target.is_dir():
        for dp, dns, fns in os.walk(target, followlinks=False):
            cur = Path(dp)
            for n in dns + fns:
                p = cur / n
                if p.is_symlink() or (not p.is_dir() and os.lstat(p).st_nlink > 1):
                    holds.append(f'symlink/hardlink in build output: {p.relative_to(worktree)}')
                    return holds
    elif os.lstat(target).st_nlink > 1:
        holds.append(f'hardlink in build output: {target.relative_to(worktree)}')
    return holds


def _inspect_worktree_untracked(worktree, *, clean_build=False):
    """Inventory untracked/ignored paths and classify as cleanable vs holds."""
    worktree = Path(worktree).resolve()
    raw = git_bytes(worktree, 'status', '--porcelain', '--ignored', '-z')
    holds = []
    cleanable_dirs = []
    cleanable_files = []
    inventory = []

    tokens = raw.split(b'\0')
    idx = 0
    while idx < len(tokens):
        token = tokens[idx]
        idx += 1
        if not token:
            continue
        code = token[:2].decode('ascii', errors='replace')
        rel = os.fsdecode(token[3:])
        if code[0] in ('R', 'C') and idx < len(tokens):
            idx += 1
        if code not in ('??', '!!'):
            holds.append(f'tracked modification ({code.strip()}): {rel}')
            inventory.append(dict(path=rel, status=code.strip(), disposition='hold'))
            continue

        full = worktree / rel
        if not full.exists() and not full.is_symlink():
            continue
        if full.is_symlink():
            holds.append(f'symlink in worktree: {rel}')
            inventory.append(dict(path=rel, status=code, disposition='hold_symlink'))
            continue

        rel_norm = rel.rstrip('/')
        if rel_norm == 'working/build' or rel_norm.startswith('working/build/'):
            if clean_build:
                link_holds = _validate_no_links(full, worktree)
                if link_holds:
                    holds.extend(link_holds)
                    inventory.append(dict(path=rel, status=code, disposition='hold_link'))
                else:
                    cleanable_dirs.append(full)
                    inventory.append(dict(path=rel, status=code, disposition='clean_build'))
            else:
                holds.append(f'build output present (pass --clean-build to auto-remove): {rel}')
                inventory.append(dict(path=rel, status=code, disposition='hold_build'))
            continue

        if rel_norm in ('working/coverage', 'working/coverage/bookkeeping.sqlite3',
                        'working/coverage/bookkeeping.sqlite3-wal',
                        'working/coverage/bookkeeping.sqlite3-shm',
                        'working/coverage/bookkeeping.lock'):
            # Inspect everything inside working/coverage/ individually
            cov_dir = worktree / 'working/coverage'
            items = list(cov_dir.iterdir()) if rel_norm == 'working/coverage' and cov_dir.is_dir() else [full]
            for item in items:
                item_rel = item.relative_to(worktree).as_posix()
                if item.is_symlink():
                    holds.append(f'symlink in working/coverage: {item_rel}')
                    inventory.append(dict(path=item_rel, status=code, disposition='hold_symlink'))
                elif item.name == 'bookkeeping.sqlite3':
                    safe, why = _bookkeeping_is_exported(worktree, item)
                    if safe:
                        cleanable_files.append(item)
                        inventory.append(dict(path=item_rel, status=code, disposition='clean_bookkeeping_cache', detail=why))
                    else:
                        holds.append(f'{item_rel}: {why}')
                        inventory.append(dict(path=item_rel, status=code, disposition='hold_bookkeeping', detail=why))
                elif item.name in ('bookkeeping.sqlite3-wal', 'bookkeeping.sqlite3-shm', 'bookkeeping.lock'):
                    # Cleanable only if main bookkeeping.sqlite3 is cleanable (or absent)
                    main_bk = cov_dir / 'bookkeeping.sqlite3'
                    if not main_bk.exists():
                        cleanable_files.append(item)
                        inventory.append(dict(path=item_rel, status=code, disposition='clean_bookkeeping_sidecar'))
                    else:
                        safe, why = _bookkeeping_is_exported(worktree, main_bk)
                        if safe:
                            cleanable_files.append(item)
                            inventory.append(dict(path=item_rel, status=code, disposition='clean_bookkeeping_sidecar'))
                        else:
                            holds.append(f'{item_rel}: {why}')
                            inventory.append(dict(path=item_rel, status=code, disposition='hold_bookkeeping'))
                elif item.name.startswith('evidence-pending.sqlite3'):
                    holds.append(f'local in-window evidence requires handoff: {item_rel}')
                    inventory.append(dict(path=item_rel, status=code, disposition='hold_evidence'))
                else:
                    holds.append(f'unknown coverage file: {item_rel}')
                    inventory.append(dict(path=item_rel, status=code, disposition='hold_unknown'))
            continue

        if rel_norm == 'working' and full.is_dir():
            # Recurse into working/ to classify individual entries (git --ignored collapses ignored dirs)
            for child in sorted(full.iterdir()):
                child_rel = child.relative_to(worktree).as_posix()
                if child.name == '.gitkeep':
                    continue
                if child.is_symlink():
                    holds.append(f'symlink in working: {child_rel}')
                    inventory.append(dict(path=child_rel, status=code, disposition='hold_symlink'))
                elif child.name == 'build':
                    if clean_build:
                        link_holds = _validate_no_links(child, worktree)
                        if link_holds:
                            holds.extend(link_holds)
                            inventory.append(dict(path=child_rel, status=code, disposition='hold_link'))
                        else:
                            cleanable_dirs.append(child)
                            inventory.append(dict(path=child_rel, status=code, disposition='clean_build'))
                    else:
                        holds.append(f'build output present (pass --clean-build to auto-remove): {child_rel}')
                        inventory.append(dict(path=child_rel, status=code, disposition='hold_build'))
                elif child.name == 'coverage' and child.is_dir():
                    for cov_item in sorted(child.iterdir()):
                        cov_rel = cov_item.relative_to(worktree).as_posix()
                        if cov_item.is_symlink():
                            holds.append(f'symlink in working/coverage: {cov_rel}')
                            inventory.append(dict(path=cov_rel, status=code, disposition='hold_symlink'))
                        elif cov_item.name == 'bookkeeping.sqlite3':
                            safe, why = _bookkeeping_is_exported(worktree, cov_item)
                            if safe:
                                cleanable_files.append(cov_item)
                                inventory.append(dict(path=cov_rel, status=code, disposition='clean_bookkeeping_cache', detail=why))
                            else:
                                holds.append(f'{cov_rel}: {why}')
                                inventory.append(dict(path=cov_rel, status=code, disposition='hold_bookkeeping', detail=why))
                        elif cov_item.name in ('bookkeeping.sqlite3-wal', 'bookkeeping.sqlite3-shm', 'bookkeeping.lock'):
                            main_bk = child / 'bookkeeping.sqlite3'
                            safe = True if not main_bk.exists() else _bookkeeping_is_exported(worktree, main_bk)[0]
                            if safe:
                                cleanable_files.append(cov_item)
                                inventory.append(dict(path=cov_rel, status=code, disposition='clean_bookkeeping_sidecar'))
                            else:
                                holds.append(f'{cov_rel}: bookkeeping sidecar held')
                                inventory.append(dict(path=cov_rel, status=code, disposition='hold_bookkeeping'))
                        elif cov_item.name.startswith('evidence-pending.sqlite3'):
                            holds.append(f'local in-window evidence requires handoff: {cov_rel}')
                            inventory.append(dict(path=cov_rel, status=code, disposition='hold_evidence'))
                        else:
                            holds.append(f'unknown coverage file: {cov_rel}')
                            inventory.append(dict(path=cov_rel, status=code, disposition='hold_unknown'))
                else:
                    holds.append(f'untracked/ignored data: {child_rel}')
                    inventory.append(dict(path=child_rel, status=code, disposition='hold_unknown'))
            continue

        # Any other untracked or ignored file/directory is held safely
        holds.append(f'untracked/ignored data: {rel}')
        inventory.append(dict(path=rel, status=code, disposition='hold_unknown'))

    # Deduplicate cleanables preserving order
    cleanable_dirs = list(dict.fromkeys(cleanable_dirs))
    cleanable_files = list(dict.fromkeys(cleanable_files))
    return holds, cleanable_dirs, cleanable_files, inventory


def _dir_allocated_bytes(path):
    total = 0
    for dp, _, fns in os.walk(path, followlinks=False):
        cur = Path(dp)
        for n in fns:
            try:
                st = os.lstat(cur / n)
                total += st.st_blocks * 512 if hasattr(st, 'st_blocks') else st.st_size
            except OSError:
                pass
    return total


def queue_status(root):
    """Read-only snapshot of the local merge queue, locks, and recent retirements."""
    main = main_checkout(root)
    master = git(main, 'rev-parse', '--verify', 'master^{commit}')
    adm = admission_status(main)
    result = dict(
        main=str(main),
        master=master,
        db=str(queue_db_path(main)),
        drain_lock=str(drain_lock_path(main)),
        drain_busy=drain_busy(main),
        integration_admission_busy=adm['busy'],
        queued=[],
        needs_rebase=[],
        landed_pending_retirement=[],
        recent_retirements=[],
    )
    db = connect_queue(main, create=False)
    if db is None:
        return result
    try:
        with closing(db):
            for row in db.execute('SELECT * FROM queue_entries ORDER BY id ASC').fetchall():
                entry = _row_to_entry(row)
                if entry['status'] == 'queued':
                    result['queued'].append(entry)
                elif entry['status'] == 'needs_rebase':
                    result['needs_rebase'].append(entry)
                elif entry['status'] == 'landed' and entry['retire_on_land']:
                    if Path(entry['worktree']).exists():
                        result['landed_pending_retirement'].append(entry)
            for row in db.execute('SELECT * FROM retirements ORDER BY id DESC LIMIT 20').fetchall():
                result['recent_retirements'].append(dict(
                    id=row['id'],
                    entry_id=row['entry_id'],
                    tip=row['tip'],
                    branch=row['branch'],
                    worktree=row['worktree'],
                    observed_master=row['observed_master'],
                    outcome=row['outcome'],
                    reclaimed_bytes=row['reclaimed_bytes'],
                    holds=json.loads(row['holds_json'] or '[]'),
                    recorded_at=row['recorded_at'],
                ))
    finally:
        pass
    return result


def enqueue(root, *, tip='HEAD', reason='', validation_reason='', index_review_reason='',
            history_reason='', behaviors=(), message='', retire_on_land=False,
            clean_build=False, execute=True):
    """Validate and enqueue a finished task branch tip for single-leader batch integration."""
    root = Path(root).resolve()
    main = main_checkout(root)
    if not reason.strip() or not validation_reason.strip():
        raise ValueError('Concrete --reason and --validation-reason are required')

    branch = git(root, 'symbolic-ref', '--quiet', '--short', 'HEAD')
    if branch == 'master':
        raise ValueError('Enqueue from an owned task worktree, not master')

    resolved_tip = git(root, 'rev-parse', '--verify', '--end-of-options', tip + '^{commit}')
    head = git(root, 'rev-parse', 'HEAD')
    if resolved_tip != head:
        raise ValueError('Enqueued --tip must match worktree HEAD so ownership is exact')

    pending = _has_pending_git_op(root)
    if pending:
        raise ValueError('Worktree has pending Git operation(s): ' + ', '.join(pending))
    if git(root, 'status', '--porcelain'):
        raise ValueError('Worktree must be clean before enqueueing')

    master = git(main, 'rev-parse', 'master')
    if git(main, 'diff', '--name-only', master, resolved_tip, '--', 'original/'):
        raise ValueError('Queued tips must preserve immutable original/ inputs')

    worktrees = _list_worktrees(main)
    wt_info = worktrees.get(str(root))
    if retire_on_land:
        if root == main or wt_info is None:
            raise ValueError('--retire-on-land requires a registered linked worktree (never main checkout)')
        if any(f in wt_info['flags'] for f in ('locked', 'prunable', 'bare', 'detached')):
            raise ValueError(f'Worktree cannot be marked for retirement with flags: {wt_info["flags"]}')

    commit_subject = message.strip() or git(root, 'log', '-1', '--format=%s', resolved_tip)
    already_merged = _is_ancestor(main, resolved_tip, master)

    cleaned_build_bytes = 0
    if execute and clean_build and (root / 'working/build').exists():
        cleaned_build_bytes = _safe_remove_dir_no_symlinks(root / 'working/build', root)

    payload = dict(
        tip=resolved_tip,
        branch=branch,
        worktree=str(root),
        reason=reason.strip(),
        validation_reason=validation_reason.strip(),
        index_review_reason=index_review_reason.strip(),
        history_reason=history_reason.strip(),
        behaviors=list(dict.fromkeys(behaviors)),
        message=commit_subject,
        retire_on_land=bool(retire_on_land),
        clean_build_on_retire=bool(clean_build),
        already_in_master=already_merged,
        cleaned_build_bytes=cleaned_build_bytes,
        enqueued=False,
    )
    if not execute:
        return payload

    ts = now_iso()
    with closing(connect_queue(main, create=True)) as db, db:
        existing = db.execute('SELECT * FROM queue_entries WHERE tip=?', (resolved_tip,)).fetchone()
        if existing is not None:
            if existing['status'] in ('needs_rebase', 'cancelled'):
                db.execute(
                    '''UPDATE queue_entries
                       SET branch=?, worktree=?, reason=?, validation_reason=?,
                           index_review_reason=?, history_reason=?, behaviors_json=?,
                           message=?, retire_on_land=?, clean_build_on_retire=?,
                           status=?, updated_at=?, error=NULL
                       WHERE id=?''',
                    (
                        branch, str(root), payload['reason'], payload['validation_reason'],
                        payload['index_review_reason'], payload['history_reason'],
                        json.dumps(payload['behaviors']), commit_subject,
                        int(bool(retire_on_land)), int(bool(clean_build)),
                        'landed' if already_merged else 'queued', ts, existing['id'],
                    ),
                )
            elif retire_on_land and not existing['retire_on_land']:
                db.execute(
                    'UPDATE queue_entries SET retire_on_land=1, clean_build_on_retire=?, updated_at=? WHERE id=?',
                    (int(bool(clean_build)), ts, existing['id']),
                )
            row = db.execute('SELECT * FROM queue_entries WHERE id=?', (existing['id'],)).fetchone()
        else:
            # Supersede any prior needs_rebase entry for the same worktree/branch
            db.execute(
                '''UPDATE queue_entries SET status='cancelled', updated_at=?, error='superseded by new tip'
                   WHERE worktree=? AND branch=? AND status='needs_rebase' ''',
                (ts, str(root), branch),
            )
            status_val = 'landed' if already_merged else 'queued'
            cur = db.execute(
                '''INSERT INTO queue_entries
                   (tip, branch, worktree, reason, validation_reason, index_review_reason,
                    history_reason, behaviors_json, message, retire_on_land,
                    clean_build_on_retire, status, enqueued_at, updated_at, landed_master)
                   VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)''',
                (
                    resolved_tip, branch, str(root), payload['reason'], payload['validation_reason'],
                    payload['index_review_reason'], payload['history_reason'],
                    json.dumps(payload['behaviors']), commit_subject,
                    int(bool(retire_on_land)), int(bool(clean_build)),
                    status_val, ts, ts, master if already_merged else None,
                ),
            )
            row = db.execute('SELECT * FROM queue_entries WHERE id=?', (cur.lastrowid,)).fetchone()
    result = _row_to_entry(row)
    result['enqueued'] = True
    result['cleaned_build_bytes'] = cleaned_build_bytes
    return result


def cancel(root, *, tip):
    """Cancel a queued or needs_rebase entry."""
    main = main_checkout(root)
    resolved = git(main, 'rev-parse', '--verify', '--end-of-options', tip + '^{commit}')
    ts = now_iso()
    with closing(connect_queue(main, create=True)) as db, db:
        row = db.execute('SELECT * FROM queue_entries WHERE tip=?', (resolved,)).fetchone()
        if row is None:
            raise ValueError(f'Queue entry not found for tip {resolved}')
        if row['status'] == 'landed':
            raise ValueError(f'Cannot cancel already landed tip {resolved}')
        db.execute(
            "UPDATE queue_entries SET status='cancelled', updated_at=?, error='cancelled by owner' WHERE id=?",
            (ts, row['id']),
        )
        updated = db.execute('SELECT * FROM queue_entries WHERE id=?', (row['id'],)).fetchone()
    return _row_to_entry(updated)


def retire_worktree(main, entry):
    """Safely retire one owner-authorized, landed linked worktree outside promotion admission."""
    if _current.get() is not None or os.environ.get(FD_VARIABLE):
        raise ValueError('Worktree retirement must run outside promotion admission')
    main = Path(main).resolve()
    worktree = Path(entry['worktree']).resolve()
    master = git(main, 'rev-parse', '--verify', 'master^{commit}')
    holds = []
    inventory = []
    reclaimed = 0

    def record(outcome):
        with closing(connect_queue(main, create=True)) as db, db:
            db.execute(
                '''INSERT INTO retirements
                   (entry_id, tip, branch, worktree, observed_master, outcome,
                    reclaimed_bytes, holds_json, inventory_json, recorded_at)
                   VALUES (?,?,?,?,?,?,?,?,?,?)''',
                (
                    entry['id'], entry['tip'], entry['branch'], str(worktree), master,
                    outcome, reclaimed, json.dumps(holds), json.dumps(inventory), now_iso(),
                ),
            )
        return dict(
            entry_id=entry['id'],
            tip=entry['tip'],
            branch=entry['branch'],
            worktree=str(worktree),
            observed_master=master,
            outcome=outcome,
            reclaimed_bytes=reclaimed,
            holds=holds,
            inventory=inventory,
        )

    if not entry.get('retire_on_land'):
        holds.append('owner did not authorize --retire-on-land')
        return record('held')
    if entry.get('status') != 'landed':
        holds.append(f'entry status is {entry.get("status")}, not landed')
        return record('held')
    if not _is_ancestor(main, entry['tip'], master):
        holds.append('tip is not an ancestor of master')
        return record('held')
    if worktree == main:
        holds.append('refusing to retire main checkout')
        return record('held')
    if not worktree.exists():
        # Already gone — nothing to delete, do not error.
        return dict(
            entry_id=entry['id'], tip=entry['tip'], branch=entry['branch'],
            worktree=str(worktree), observed_master=master, outcome='already_absent',
            reclaimed_bytes=0, holds=[], inventory=[],
        )

    worktrees = _list_worktrees(main)
    wt_info = worktrees.get(str(worktree))
    if wt_info is None:
        holds.append('path is not a registered linked worktree')
        return record('held')
    bad_flags = [f for f in ('locked', 'prunable', 'bare', 'detached') if f in wt_info['flags']]
    if bad_flags:
        holds.append('worktree flags prevent retirement: ' + ', '.join(bad_flags))
    expected_ref = 'refs/heads/' + entry['branch']
    if wt_info['branch'] == 'refs/heads/master':
        holds.append('refusing to retire master branch worktree')
    elif wt_info['branch'] != expected_ref:
        holds.append(f'worktree branch changed ({wt_info["branch"]} != {expected_ref})')
    try:
        current_head = git(worktree, 'rev-parse', 'HEAD')
        if current_head != entry['tip']:
            holds.append(f'HEAD advanced after enqueue ({current_head[:12]} != {entry["tip"][:12]})')
    except subprocess.CalledProcessError as exc:
        holds.append(f'failed to read worktree HEAD: {exc}')

    pending = _has_pending_git_op(worktree)
    if pending:
        holds.append('pending Git operation(s): ' + ', '.join(pending))

    procs = _active_processes_in_tree(worktree)
    if procs:
        holds.append('active process(es) using worktree: ' + ', '.join(f'pid={p["pid"]}({p["kind"]})' for p in procs[:5]))

    if holds:
        return record('held')

    untracked_holds, cleanable_dirs, cleanable_files, inventory = _inspect_worktree_untracked(
        worktree, clean_build=bool(entry.get('clean_build_on_retire'))
    )
    if untracked_holds:
        holds.extend(untracked_holds)
        return record('held')

    # Clean only explicitly verified safe build/bookkeeping artifacts before git worktree remove
    for d in cleanable_dirs:
        try:
            reclaimed += _safe_remove_dir_no_symlinks(d, worktree)
        except (OSError, ValueError) as exc:
            holds.append(f'failed cleaning {d}: {exc}')
            return record('held')
    for f in cleanable_files:
        try:
            if f.exists() and not f.is_symlink():
                st = os.lstat(f)
                if st.st_nlink > 1:
                    holds.append(f'refusing hardlinked cache file: {f}')
                    return record('held')
                reclaimed += st.st_blocks * 512 if hasattr(st, 'st_blocks') else st.st_size
                f.unlink()
        except OSError as exc:
            holds.append(f'failed cleaning {f}: {exc}')
            return record('held')
    # Remove now-empty working/coverage dir if we cleaned bookkeeping files inside it
    cov_dir = worktree / 'working/coverage'
    if cov_dir.is_dir() and not cov_dir.is_symlink() and not any(cov_dir.iterdir()):
        try:
            cov_dir.rmdir()
        except OSError:
            pass

    # Final pre-removal verification (storage-consolidation.md step 6)
    if git(worktree, 'rev-parse', 'HEAD') != entry['tip']:
        holds.append('HEAD changed immediately before removal')
        return record('held')
    if git(worktree, 'status', '--porcelain'):
        holds.append('worktree became dirty before removal')
        return record('held')
    if _active_processes_in_tree(worktree):
        holds.append('process entered worktree immediately before removal')
        return record('held')

    reclaimed += _dir_allocated_bytes(worktree)
    # Remove via git worktree remove WITHOUT --force, preserving task/* branch ref
    proc = subprocess.run(
        ['git', '-C', str(main), 'worktree', 'remove', str(worktree)],
        capture_output=True,
        text=True,
    )
    if proc.returncode != 0:
        reclaimed = 0
        holds.append('git worktree remove refused: ' + (proc.stderr.strip() or proc.stdout.strip()))
        return record('held')

    return record('retired')


def retire_landed(root):
    """Sweep all landed, owner-authorized entries whose worktrees still exist."""
    main = main_checkout(root)
    results = []
    with closing(connect_queue(main, create=True)) as db:
        rows = db.execute(
            "SELECT * FROM queue_entries WHERE status='landed' AND retire_on_land=1 ORDER BY id ASC"
        ).fetchall()
    for row in rows:
        entry = _row_to_entry(row)
        if Path(entry['worktree']).exists():
            results.append(retire_worktree(main, entry))
    return results


def _ensure_drainer_worktree(main, base, explicit_root=None):
    """Prepare a clean, non-master worktree for batch merges. Returns (path, ephemeral)."""
    if explicit_root is not None:
        drainer = Path(explicit_root).resolve()
        if drainer == main:
            raise ValueError('--drainer-root must be a linked worktree, not the main checkout')
        if git(drainer, 'status', '--porcelain') or _has_pending_git_op(drainer):
            raise ValueError('--drainer-root must be clean with no pending Git operations')
        return drainer, False

    target = main / 'working/worktrees' / DRAINER_WORKTREE_NAME
    if target.exists():
        # Reuse existing clean drainer worktree
        _reset_drainer_worktree(main, target, base)
        return target, True

    target.parent.mkdir(parents=True, exist_ok=True)
    # Try sparse checkout layout if change_scope_index exists; fall back to detached worktree in minimal repos
    use_sparse = False
    try:
        from coverage_gate import REGISTER
        from coverage_scoped import INDEX
        reg_path = main / REGISTER
        if reg_path.is_file() and INDEX in json.loads(reg_path.read_bytes()):
            use_sparse = True
    except Exception:
        use_sparse = False

    if use_sparse:
        import runpy
        add_mod = runpy.run_path(str(Path(__file__).resolve().parent / 'add-task-worktree.py'))
        patterns, _, estimate = add_mod['layout'](main, base)
        policy = main / 'working/storage-policy-local.json'
        floor = json.loads(policy.read_bytes())['minimum_free_gib'] if policy.is_file() else 0
        free = shutil.disk_usage(main).free
        if free - estimate < floor * 2**30:
            raise ValueError('Estimated drainer checkout would breach local free-space floor')
        subprocess.run(
            ['git', '-C', str(main), 'worktree', 'add', '--no-checkout', '-B', DRAINER_HOLDING_BRANCH, str(target), base],
            check=True,
        )
        subprocess.run(
            ['git', '-C', str(target), 'sparse-checkout', 'set', '--no-cone', '--stdin'],
            input=os.fsencode('\n'.join(patterns) + '\n'),
            check=True,
        )
        subprocess.run(['git', '-C', str(target), 'read-tree', '-mu', 'HEAD'], check=True)
    else:
        subprocess.run(
            ['git', '-C', str(main), 'worktree', 'add', '-B', DRAINER_HOLDING_BRANCH, str(target), base],
            check=True,
        )
    return target, True


def _reset_drainer_worktree(main, drainer, base, *, delete_branch=None):
    """Reset the drainer's own worktree back to clean base on holding branch."""
    if _has_pending_git_op(drainer):
        subprocess.run(['git', '-C', str(drainer), 'merge', '--abort'],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run(['git', '-C', str(drainer), 'reset', '--hard', base],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run(['git', '-C', str(drainer), 'clean', '-fd', '--exclude=working/'],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run(['git', '-C', str(drainer), 'switch', '-C', DRAINER_HOLDING_BRANCH, base],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if delete_branch and delete_branch != DRAINER_HOLDING_BRANCH:
        subprocess.run(['git', '-C', str(main), 'branch', '-D', delete_branch],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def _cleanup_ephemeral_drainer(main, drainer):
    """Remove the drainer's own ephemeral worktree cleanly without --force."""
    if not drainer.exists():
        return
    try:
        base = git(main, 'rev-parse', 'master')
        _reset_drainer_worktree(main, drainer, base)
        working = drainer / 'working'
        if working.is_dir() and not working.is_symlink():
            for child in list(working.iterdir()):
                if child.name == '.gitkeep':
                    continue
                if child.is_dir() and not child.is_symlink():
                    _safe_remove_dir_no_symlinks(child, drainer)
                elif not child.is_symlink():
                    child.unlink()
        subprocess.run(['git', '-C', str(main), 'worktree', 'remove', str(drainer)],
                       check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run(['git', '-C', str(main), 'branch', '-D', DRAINER_HOLDING_BRANCH],
                       check=False, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    except Exception:
        pass


def _combine_reasons(entries, *, default_index_reason='', default_history_reason='', extra_behaviors=()):
    reasons = [f"{e['branch']}: {e['reason']}" for e in entries]
    validations = [f"{e['branch']}: {e['validation_reason']}" for e in entries]
    index_reasons = [e['index_review_reason'] for e in entries if e['index_review_reason']]
    history_reasons = [e['history_reason'] for e in entries if e['history_reason']]
    behaviors = list(dict.fromkeys([b for e in entries for b in e['behaviors']] + list(extra_behaviors)))
    if len(entries) == 1:
        msg = entries[0]['message'] or f"Integrate {entries[0]['branch']}"
    else:
        names = ', '.join(e['branch'] for e in entries)
        msg = f'Batch integrate {len(entries)} queued branches ({names})'
    reason_text = '; '.join(reasons)
    validation_text = '; '.join(validations)
    index_text = '; '.join(index_reasons) or default_index_reason or f'Reviewed combined source links for {reason_text}'
    history_text = '; '.join(history_reasons) or default_history_reason
    return dict(
        reason=reason_text,
        validation_reason=validation_text,
        index_reason=index_text,
        history_reason=history_text,
        behaviors=behaviors,
        message=msg,
    )


def _mark_landed(main, entries, *, master_commit, batch_branch=''):
    ts = now_iso()
    with closing(connect_queue(main, create=True)) as db, db:
        for e in entries:
            db.execute(
                '''UPDATE queue_entries
                   SET status='landed', updated_at=?, landed_master=?, batch_branch=?, error=NULL
                   WHERE id=?''',
                (ts, master_commit, batch_branch, e['id']),
            )


def _mark_needs_rebase(main, entry, error_text):
    ts = now_iso()
    with closing(connect_queue(main, create=True)) as db, db:
        db.execute(
            "UPDATE queue_entries SET status='needs_rebase', updated_at=?, error=? WHERE id=?",
            (ts, str(error_text), entry['id']),
        )


def _integrate_entries(main, entries, *, drainer_root=None, default_index_reason='',
                       default_history_reason='', extra_behaviors=()):
    """Attempt to integrate one or more queued entries via integration_batch.execute."""
    base = git(main, 'rev-parse', 'master')
    tips = [e['tip'] for e in entries]

    # Fast-forward path for a single accepted direct child of master:
    # uses the entry's own clean non-master worktree (does not mutate it!) or drainer_root.
    if len(entries) == 1:
        e = entries[0]
        if batch.verified_fast_forward(main, e['tip'], base) is not None:
            runner = Path(drainer_root) if drainer_root else Path(e['worktree'])
            if runner.exists() and not git(runner, 'status', '--porcelain') and not _has_pending_git_op(runner):
                res = batch.execute(runner, tips, expected_master=base, fast_forward=True)
                return res, None, False

    drainer, ephemeral = _ensure_drainer_worktree(main, base, explicit_root=drainer_root)
    tag = f"{datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')}-{secrets.token_hex(4)}"
    branch_name = f'integrate/queue-{tag}'
    report = f'research/runtime/merge-queue/{tag}/preparation.json'
    db_path = Path('working/coverage/bookkeeping.sqlite3')
    meta = _combine_reasons(
        entries,
        default_index_reason=default_index_reason,
        default_history_reason=default_history_reason,
        extra_behaviors=extra_behaviors,
    )
    try:
        res = batch.execute(
            drainer,
            tips,
            branch=branch_name,
            report=report,
            reason=meta['reason'],
            validation_reason=meta['validation_reason'],
            index_reason=meta['index_reason'],
            history_reason=meta['history_reason'],
            behaviors=meta['behaviors'],
            message=meta['message'],
            database=db_path,
            expected_master=base,
            fast_forward=(len(entries) == 1),
        )
        return res, drainer, ephemeral
    except BaseException:
        # Cleanly reset drainer worktree and delete unpromoted temp branch so isolation can proceed
        try:
            _reset_drainer_worktree(main, drainer, git(main, 'rev-parse', 'master'), delete_branch=branch_name)
        except Exception:
            pass
        raise


def drain(root, *, execute=False, wait=False, retire_only=False, max_batches=10,
          drainer_root=None, index_review_reason='', history_reason='', behaviors=()):
    """Preview queue or drain all queued ready tips under a single-leader lock."""
    main = main_checkout(root)
    if not execute:
        return dict(dry_run=True, **queue_status(main))

    if max_batches < 1:
        raise ValueError('--max-batches must be >= 1')

    with drain_lock(main, wait=wait) as lock_info:
        if lock_info is None:
            return dict(
                already_draining=True,
                dry_run=False,
                message='Another drainer holds mm-drain.lock; queued entries will be picked up automatically.',
                **queue_status(main),
            )

        summary = dict(
            dry_run=False,
            already_draining=False,
            drain_wait_seconds=lock_info['wait_seconds'],
            batches=[],
            landed=[],
            needs_rebase=[],
            retirements=[],
        )

        # Sweep already-merged queued entries first
        master = git(main, 'rev-parse', 'master')
        with closing(connect_queue(main, create=True)) as db:
            queued_rows = db.execute(
                "SELECT * FROM queue_entries WHERE status='queued' ORDER BY id ASC"
            ).fetchall()
        already = []
        for row in queued_rows:
            entry = _row_to_entry(row)
            if _is_ancestor(main, entry['tip'], master):
                already.append(entry)
        if already:
            _mark_landed(main, already, master_commit=master, batch_branch='already-in-master')
            summary['landed'].extend([e['tip'] for e in already])

        ephemeral_drainer = None
        try:
            if not retire_only:
                for _ in range(max_batches):
                    with closing(connect_queue(main, create=True)) as db:
                        rows = db.execute(
                            "SELECT * FROM queue_entries WHERE status='queued' ORDER BY id ASC"
                        ).fetchall()
                    entries = [_row_to_entry(r) for r in rows]
                    if not entries:
                        break

                    # Filter out any that became ancestors of master in the meantime
                    master = git(main, 'rev-parse', 'master')
                    still_needed = []
                    for e in entries:
                        if _is_ancestor(main, e['tip'], master):
                            _mark_landed(main, [e], master_commit=master, batch_branch='already-in-master')
                            summary['landed'].append(e['tip'])
                        else:
                            still_needed.append(e)
                    if not still_needed:
                        continue

                    try:
                        res, drainer, ephemeral = _integrate_entries(
                            main,
                            still_needed,
                            drainer_root=drainer_root,
                            default_index_reason=index_review_reason,
                            default_history_reason=history_reason,
                            extra_behaviors=behaviors,
                        )
                        if ephemeral and drainer is not None:
                            ephemeral_drainer = drainer
                        _mark_landed(
                            main,
                            still_needed,
                            master_commit=res['master'],
                            batch_branch=res.get('preparation_report', 'fast-forward'),
                        )
                        summary['batches'].append(dict(
                            mode='fast-forward' if res.get('fast_forward') else 'batch',
                            tips=[e['tip'] for e in still_needed],
                            master=res['master'],
                        ))
                        summary['landed'].extend([e['tip'] for e in still_needed])
                    except (ValueError, OSError, subprocess.CalledProcessError) as batch_err:
                        if 'Master changed' in str(batch_err):
                            # Master moved outside the queue; loop and re-observe fresh master
                            continue
                        if len(still_needed) == 1:
                            _mark_needs_rebase(main, still_needed[0], batch_err)
                            summary['needs_rebase'].append(dict(
                                tip=still_needed[0]['tip'],
                                branch=still_needed[0]['branch'],
                                error=str(batch_err),
                            ))
                            continue

                        # Batch merge hit a conflict: isolate tips one-by-one so clean tips still land!
                        for item in still_needed:
                            try:
                                res, drainer, ephemeral = _integrate_entries(
                                    main,
                                    [item],
                                    drainer_root=drainer_root,
                                    default_index_reason=index_review_reason,
                                    default_history_reason=history_reason,
                                    extra_behaviors=behaviors,
                                )
                                if ephemeral and drainer is not None:
                                    ephemeral_drainer = drainer
                                _mark_landed(
                                    main,
                                    [item],
                                    master_commit=res['master'],
                                    batch_branch=res.get('preparation_report', 'fast-forward'),
                                )
                                summary['batches'].append(dict(
                                    mode='isolated',
                                    tips=[item['tip']],
                                    master=res['master'],
                                ))
                                summary['landed'].append(item['tip'])
                            except (ValueError, OSError, subprocess.CalledProcessError) as item_err:
                                _mark_needs_rebase(main, item, item_err)
                                summary['needs_rebase'].append(dict(
                                    tip=item['tip'],
                                    branch=item['branch'],
                                    error=str(item_err),
                                ))
        finally:
            if drainer_root is None:
                candidate = ephemeral_drainer or (main / 'working/worktrees' / DRAINER_WORKTREE_NAME)
                if candidate.exists():
                    _cleanup_ephemeral_drainer(main, candidate)

        # Always sweep retirement outside mm-integration.lock
        summary['retirements'] = retire_landed(main)
        summary['master'] = git(main, 'rev-parse', 'master')
        return summary
