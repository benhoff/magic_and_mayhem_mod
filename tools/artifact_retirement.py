"""Supporting-artifact retirement, provenance tracking, and safe orphan GC for plain pending stores.

All destructive operations require explicit execution outside integration admission,
never rewrite historical retirement journals, and reuse index_expiry_store's
Copy-on-Write + hole-punching compaction so large stores never need a full second copy.
"""
from contextlib import closing
from datetime import timedelta
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess

from coverage_evidence import Store, artifact, digest_file, identity, pointer
from coverage_gate import REGISTER
import evidence_manifest as manifests
from evidence_lifecycle import (RETIREMENTS, connect, database, encoded, git, now,
                                policy, read_acceptance, timestamp)

JOURNAL = 'tools/artifact-retirements.json'
HEX64 = re.compile(r'\b[0-9a-f]{64}\b')


def fingerprint(value):
    return hashlib.sha256(encoded(value)).hexdigest()


def provenance_path(store_path):
    """Companion WAL SQLite file keeping insertion timestamps without altering the 4-table store schema."""
    p = Path(store_path)
    return p.with_name(p.stem + '.provenance.sqlite3')


def record_provenance(store_path, sha, source, rel_path=''):
    """Best-effort append-only first_seen_at recording for objects written into a plain pending store."""
    if not re.fullmatch('[0-9a-f]{64}', sha):
        return
    target = provenance_path(store_path)
    try:
        target.parent.mkdir(parents=True, exist_ok=True)
        with closing(sqlite3.connect(target, timeout=10)) as db, db:
            db.execute('PRAGMA journal_mode=WAL')
            db.execute(
                'CREATE TABLE IF NOT EXISTS provenance('
                'sha256 TEXT PRIMARY KEY, first_seen_at TEXT NOT NULL, '
                'source TEXT NOT NULL, path TEXT NOT NULL)'
            )
            db.execute(
                'INSERT OR IGNORE INTO provenance VALUES (?,?,?,?)',
                (sha, now().isoformat(), str(source), str(rel_path)),
            )
    except (OSError, sqlite3.Error):
        # Never fail a Git clean filter or report write due to sidecar contention.
        pass


def read_provenance(store_path):
    """Return {sha256: (first_seen_at, source, path)} from the companion provenance DB if present."""
    target = provenance_path(store_path)
    if not target.is_file():
        return {}
    with closing(sqlite3.connect(target.resolve().as_uri() + '?mode=ro', uri=True, timeout=30)) as db:
        if not db.execute("SELECT 1 FROM sqlite_master WHERE type='table' AND name='provenance'").fetchone():
            return {}
        return {r[0]: (r[1], r[2], r[3]) for r in db.execute('SELECT sha256, first_seen_at, source, path FROM provenance')}


def read_only(path):
    return sqlite3.connect(path.resolve().as_uri() + '?mode=ro', uri=True, timeout=30)


def parse(data):
    value = json.loads(data)
    if value.keys() != {'schema', 'batches'} or value['schema'] != 1 or not isinstance(value['batches'], list):
        raise ValueError('Invalid artifact retirement journal')
    seen = set()
    for batch in value['batches']:
        for field in ('owner', 'reason', 'consumer_review', 'result', 'reproduction', 'lost_capability'):
            if not isinstance(batch.get(field), str) or not batch[field].strip():
                raise ValueError('Missing artifact retirement field: ' + field)
        if not batch.get('artifacts'):
            raise ValueError('Missing retirement artifacts')
        when = timestamp(batch['reviewed_at'])
        if when > now():
            raise ValueError('Future artifact retirement')
        for row in batch['artifacts']:
            sha = row.get('sha256', '')
            path = row.get('path', '')
            if (not re.fullmatch('[0-9a-f]{64}', sha)
                    or not isinstance(path, str) or not artifact(path)
                    or sha in seen or type(row.get('size')) is not int or row['size'] <= 0
                    or not re.fullmatch('[0-9a-f]{40}', row.get('commit', ''))
                    or timestamp(row['integrated_at']) + timedelta(days=14) > when):
                raise ValueError('Duplicate, invalid or premature artifact retirement: ' + str(sha))
            seen.add(sha)
    return value['batches']


def _operational_and_registered(root, rev='master'):
    """Collect operational inputs and formal register evidence hashes at rev."""
    raw_reg = subprocess.check_output(['git', '-C', str(root), 'show', f'{rev}:{REGISTER}'])
    reg = json.loads(raw_reg)
    protected = {reg[k]['sha256'] for k in ('code_index', 'change_scope_index') if k in reg}
    protected.update(row['inventory_sha256'] for row in reg.get('builds', []))
    protected.update(row['sha256'] for row in reg.get('evidence_applicability', []))
    protected.update(ev['sha256'] for ev in reg.get('evidence', []))
    return protected


def _is_coverage_index(path):
    return path.startswith('research/runtime/coverage/source-index-') or path.startswith('research/runtime/coverage/evidence-dependencies-')


def _resolve_pointer_in_view(view, path, sha, size):
    """Verify path resolves to (sha, size) either as a physical pointer file or a manifest entry."""
    if path in view.entries:
        return view.raw(path) == pointer(sha, size)
    parent = str(Path(path).parent)
    manifest_rel = f'{parent}/{manifests.NAME}' if parent != '.' else manifests.NAME
    if manifest_rel in view.entries:
        entries = manifests.decode(view.raw(manifest_rel))
        return entries.get(Path(path).name) == (sha, size)
    return False


def eligibility(root, when, *, wanted=None):
    """Return elapsed, master-integrated, non-register supporting artifacts eligible for retirement."""
    from index_retirement import JOURNAL as INDEX_JOURNAL, parse as parse_indexes
    from retention_review import windows
    commits = set(git(root, 'rev-list', 'master').splitlines())
    days = policy(root)['review_days']
    protected = _operational_and_registered(root, 'master')
    if git(root, 'ls-tree', 'master', '--', INDEX_JOURNAL):
        idx_batches = parse_indexes(subprocess.check_output(['git', '-C', str(root), 'show', 'master:' + INDEX_JOURNAL]))
        protected.update(r['sha256'] for b in idx_batches for r in b['indexes'])

    with closing(read_only(database(root))) as db:
        db.execute('BEGIN')
        clocks = dict(db.execute('SELECT commit_id,observed_at FROM integrations'))
        eligible = {}
        for item in windows(db, days, when):
            sha = item['sha256']
            path = item['path']
            if wanted is not None and sha not in wanted:
                continue
            if (item['state'] != 'elapsed' or item['commit'] not in commits
                    or sha in protected or not artifact(path) or _is_coverage_index(path)):
                continue
            eligible[sha] = dict(path=path, sha256=sha, size=item['bytes'],
                                 commit=item['commit'], integrated_at=clocks[item['commit']])
        return eligible


def check_changes(before, after):
    old = parse(before.raw(JOURNAL)) if JOURNAL in before.entries else []
    new = parse(after.raw(JOURNAL)) if JOURNAL in after.entries else []
    if new[:len(old)] != old:
        raise ValueError('Historical artifact retirements are append-only')
    from evidence_objects import Sink
    for batch in new[len(old):]:
        rows = {r['sha256']: r for r in batch['artifacts']}
        if eligibility(after.root, timestamp(batch['reviewed_at']), wanted=rows) != rows:
            raise ValueError('Artifact acceptance or custody window differs')
        for row in rows.values():
            path, sha, size = row['path'], row['sha256'], row['size']
            if not _resolve_pointer_in_view(before, path, sha, size) or not _resolve_pointer_in_view(after, path, sha, size):
                raise ValueError('Artifact pointer or manifest entry must remain unchanged: ' + path)
            before.reader.resolver.copy(sha, size, Sink())


def save(root, entry):
    body = encoded(entry)
    key = fingerprint(entry)
    with closing(connect(root)) as db, db:
        db.execute('INSERT OR IGNORE INTO plans VALUES (?,?)', (key, body))
    return key


def prepare(root, owner, reason, consumers, *, paths=None, min_bytes=0, limit=500, export=False):
    from coverage_bookkeeping import atomic_replace
    from coverage_evidence import Reader
    from evidence_local import local_evidence
    from evidence_objects import Sink
    from index_retirement import active_inputs

    root = Path(root).resolve()
    jpath = root / JOURNAL
    old = jpath.read_bytes() if jpath.exists() else None
    previous = parse(old) if old else []
    already = {r['sha256'] for b in previous for r in b['artifacts']}
    when = now()
    eligible = eligibility(root, when)
    candidates = {}
    path_filter = set(paths) if paths else None
    for sha, row in eligible.items():
        if sha in already or row['size'] < min_bytes:
            continue
        if path_filter is not None and row['path'] not in path_filter:
            continue
        candidates[sha] = row

    active = active_inputs(root, candidates)
    available = {s: r for s, r in candidates.items() if s not in active}
    # Verify original bytes exist locally and match current pointer/manifest
    ordered = sorted(available.values(), key=lambda r: (-r['size'], r['sha256']))
    selected = []
    unavailable = 0
    with local_evidence(root, verify_archives=False), Reader(root) as reader:
        for row in ordered:
            if len(selected) >= limit:
                break
            sha, size, rel = row['sha256'], row['size'], row['path']
            p = root / rel
            matches_tree = False
            if p.is_file() and not p.is_symlink() and p.stat().st_size <= 160 and p.read_bytes() == pointer(sha, size):
                matches_tree = True
            elif manifests.lookup(p) == (sha, size):
                matches_tree = True
            if not matches_tree:
                continue
            try:
                reader.resolver.copy(sha, size, Sink())
            except (ValueError, KeyError):
                unavailable += 1
                continue
            selected.append(row)

    if not selected:
        raise ValueError('No new elapsed, locally available supporting artifacts eligible for retirement')

    selected.sort(key=lambda r: r['sha256'])
    batch = dict(
        reviewed_at=when.isoformat(),
        owner=owner,
        reason=reason,
        consumer_review=consumers,
        result='Elapsed supporting capture or diagnostic artifact. Original content and Git identity verified.',
        reproduction='Re-run the original experiment/capture from the accepted source commit if needed.',
        lost_capability='Original raw supporting artifact bytes are intentionally relinquished after the 14-day review window; no fresh validation credit.',
        artifacts=selected,
    )
    body = (json.dumps(dict(schema=1, batches=previous + [batch]), indent=2) + '\n').encode()
    parse(body)
    key = save(root, batch)
    if export:
        atomic_replace(jpath, body, old)
    return dict(
        batch=key,
        selected=len(selected),
        selected_logical_bytes=sum(r['size'] for r in selected),
        held_active=len(active),
        skipped_unavailable=unavailable,
        exported=export,
    )


def prune(root, key, databases=None, execute=False):
    from coverage_evidence import extra_pending_paths
    from index_expiry_store import retire_store
    from index_retirement import active_inputs, state
    from integration_queue import _current, FD_VARIABLE

    if _current.get() is not None or os.environ.get(FD_VARIABLE):
        raise ValueError('Artifact retirement must run outside admission')
    root = Path(root).resolve()
    main = database(root).parents[2]
    data = subprocess.check_output(['git', '-C', str(root), 'show', 'master:' + JOURNAL])
    batch = next((b for b in parse(data) if fingerprint(b) == key), None)
    if batch is None:
        raise ValueError('Require integrated artifact retirement batch on master')

    rows = {r['sha256']: r for r in batch['artifacts']}
    eligible = eligibility(root, timestamp(batch['reviewed_at']), wanted=rows)
    active = active_inputs(root, rows)
    allowed = {s: r for s, r in rows.items() if eligible.get(s) == r and s not in active}

    indexes = {}
    snapshot = state(root, indexes)
    def check():
        if state(root, indexes) != snapshot:
            raise ValueError('Refs, registers or acceptance history changed. Review again.')

    configured = set(extra_pending_paths(main)) | {main / 'working/coverage/evidence-pending.sqlite3'}
    pair = {Path(git(root, 'config', '--get', field)).resolve()
            for field in ('mm.evidencePrimary', 'mm.evidenceReplica')
            if subprocess.run(['git', '-C', str(root), 'config', '--get', field], capture_output=True).returncode == 0}
    sources = {Path(p).resolve() for p in (databases or [main / 'working/coverage/evidence-pending.sqlite3'])}
    for path in sources:
        if path not in configured or path in pair:
            raise ValueError('Not a local plain pending store: ' + str(path))

    check()
    results = []
    for path in sorted(sources, key=lambda p: p.stat().st_size):
        plan = save(root, dict(artifact_batch=key, source=str(path), approved=sorted(allowed)))
        try:
            result = retire_store(path, main, allowed, execute, check)
        except (OSError, ValueError, sqlite3.Error, subprocess.CalledProcessError) as error:
            result = dict(source=str(path), held=str(error))
        result.update(artifact_plan=plan, observed_at=now().isoformat())
        receipt = save(root, result)
        results.append(dict(result, receipt=receipt))
        if 'held' in result:
            check()
    return results


def _collect_reachable_shas(root, main):
    """Collect every SHA-256 referenced by acceptances, master, all branch tips, and all live worktrees."""
    reachable = set()

    # 1) All lifecycle acceptances (both v2 payload_refs and legacy v1 inline rows)
    db_path = database(root)
    if db_path.is_file():
        with closing(read_only(db_path)) as db:
            for (sha,) in db.execute('SELECT DISTINCT sha256 FROM payload_refs'):
                reachable.add(sha)
            for (cid, rec_blob) in db.execute('SELECT commit_id, record FROM acceptances'):
                rec = json.loads(rec_blob)
                if rec.get('schema') == 1:
                    for item in rec.get('payloads') or []:
                        if isinstance(item, dict) and 'sha256' in item:
                            reachable.add(item['sha256'])

    # 2) All pointers, manifests, registers, and journals across master + every local branch tip
    revs = set(git(root, 'for-each-ref', '--format=%(objectname)', 'refs/heads').splitlines())
    revs.add(git(root, 'rev-parse', 'master'))
    blobs_to_scan = set()
    for rev in revs:
        ls = subprocess.check_output(
            ['git', '-C', str(root), 'ls-tree', '-rz', rev, '--', 'research/runtime/', 'research/formats/', 'tools/index-retirements.json', 'tools/artifact-retirements.json'],
            stderr=subprocess.DEVNULL,
        )
        for entry in filter(None, ls.split(b'\0')):
            meta, path_b = entry.split(b'\t', 1)
            parts = meta.split()
            if len(parts) != 3 or parts[1] != b'blob':
                continue
            oid = parts[2].decode()
            rel = path_b.decode('utf-8', errors='replace')
            if (rel.endswith(('/' + manifests.NAME, 'register.json', 'index-retirements.json', 'artifact-retirements.json', 'evidence-retirements.json'))
                    or rel.startswith('research/runtime/coverage/subsystems/')
                    or artifact(rel)):
                blobs_to_scan.add((oid, rel))

    if blobs_to_scan:
        # Batch cat-file for speed
        oid_list = sorted({oid for oid, _ in blobs_to_scan})
        proc = subprocess.Popen(['git', '-C', str(root), 'cat-file', '--batch'],
                                stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        try:
            for oid in oid_list:
                proc.stdin.write((oid + '\n').encode())
            proc.stdin.close()
            for _ in oid_list:
                hdr = proc.stdout.readline().decode().strip().split()
                if len(hdr) < 3 or hdr[1] != 'blob':
                    continue
                size = int(hdr[2])
                data = proc.stdout.read(size)
                proc.stdout.read(1)  # trailing LF
                if size <= 160 and data.startswith(b'magic-and-mayhem-evidence-v1 '):
                    ident = identity(data)
                    if ident:
                        reachable.add(ident[0])
                elif data.startswith((b'magic-and-mayhem-manifest-v1\n', b'magic-and-mayhem-manifest-v2\n')):
                    for sha, _ in manifests.decode(data).values():
                        reachable.add(sha)
                elif size <= 40 * 1024 * 1024:
                    for tok in HEX64.findall(data.decode('utf-8', errors='ignore')):
                        reachable.add(tok)
        finally:
            proc.stdout.close()
            proc.wait()

    # 3) Every live registered worktree (working tree + index pointers/manifests/registers)
    trees = subprocess.check_output(['git', '-C', str(root), 'worktree', 'list', '--porcelain', '-z'])
    for block in trees.split(b'\0\0'):
        if not block:
            continue
        info = dict(os.fsdecode(line).partition(' ')[::2] for line in block.split(b'\0'))
        checkout = Path(info['worktree'])
        if not checkout.is_dir():
            continue
        for sub in ('research/runtime', 'research/formats'):
            base = checkout / sub
            if not base.is_dir():
                continue
            for r, ds, fs in os.walk(base, followlinks=False):
                rpath = Path(r)
                ds[:] = [d for d in ds if not (rpath / d).is_symlink()]
                for fn in fs:
                    fp = rpath / fn
                    try:
                        st = fp.lstat()
                    except OSError:
                        continue
                    if fp.is_symlink():
                        continue
                    if fn == manifests.NAME:
                        for sha, _ in manifests.decode(fp.read_bytes()).values():
                            reachable.add(sha)
                    elif st.st_size <= 160:
                        data = fp.read_bytes()
                        if data.startswith(b'magic-and-mayhem-evidence-v1 '):
                            ident = identity(data)
                            if ident:
                                reachable.add(ident[0])
                    elif fn in ('register.json', 'evidence-retirements.json') or 'subsystems' in rpath.parts:
                        for tok in HEX64.findall(fp.read_text(errors='ignore')):
                            reachable.add(tok)
    return reachable


def gc_orphans(root, source, *, consumer_review, min_age_days=7, include_untracked_age=False, execute=False):
    """Preview or prune completely unreferenced orphan blobs from an idle plain pending store."""
    from index_expiry_store import retire_store, stopped
    from index_retirement import state
    from integration_queue import _current, FD_VARIABLE

    if _current.get() is not None or os.environ.get(FD_VARIABLE):
        raise ValueError('Orphan GC must run outside admission')
    if not isinstance(consumer_review, str) or not consumer_review.strip():
        raise ValueError('Orphan GC requires an explicit consumer review statement')
    if min_age_days < 0:
        raise ValueError('min_age_days cannot be negative')

    root = Path(root).resolve()
    source = Path(source).resolve()
    main = database(root).parents[2]
    stopped(source, main)

    indexes = {}
    snapshot = state(root, indexes)
    def check():
        if state(root, indexes) != snapshot:
            raise ValueError('Refs, registers or acceptance history changed during orphan GC')

    reachable = _collect_reachable_shas(root, main)
    prov = read_provenance(source)
    cutoff = now() - timedelta(days=min_age_days)

    eligible = {}
    held_recent = 0
    held_untracked = 0
    stored_bytes = 0
    with closing(Store(source, readonly=True)) as store:
        for sha, size in store.db.execute('SELECT sha256, size FROM objects ORDER BY sha256'):
            if sha in reachable:
                continue
            info = prov.get(sha)
            if info is not None:
                if timestamp(info[0]) > cutoff:
                    held_recent += 1
                    continue
            elif not include_untracked_age:
                held_untracked += 1
                continue
            eligible[sha] = dict(size=size)
            stored_bytes += store.db.execute('SELECT sum(length(payload)) FROM chunks WHERE sha256=?', (sha,)).fetchone()[0] or 0

    check()
    plan_id = save(root, dict(
        orphan_gc=True,
        source=str(source),
        consumer_review=consumer_review,
        min_age_days=min_age_days,
        include_untracked_age=include_untracked_age,
        eligible_count=len(eligible),
        eligible_stored_bytes=stored_bytes,
    ))
    result = retire_store(source, main, eligible, execute, check)
    result.update(
        gc_plan=plan_id,
        eligible_stored_bytes=stored_bytes,
        held_recent=held_recent,
        held_untracked_age=held_untracked,
        observed_at=now().isoformat(),
    )
    if execute:
        result['receipt'] = save(root, result)
    return result
