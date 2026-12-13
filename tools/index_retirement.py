"""Explicit, hash-bound retirement of superseded coverage indexes only."""
from contextlib import closing
from datetime import timedelta
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess

from coverage_evidence import digest_file, pointer
from coverage_gate import REGISTER
from evidence_lifecycle import database, encoded, git, now, policy, connect, timestamp

JOURNAL = 'tools/index-retirements.json'
KINDS = ('source-index', 'evidence-dependencies')
PROOF = 'Review historical index retirement'


def fingerprint(value):
    return hashlib.sha256(encoded(value)).hexdigest()


def index_path(kind, sha):
    if kind not in KINDS or not re.fullmatch('[0-9a-f]{64}', sha):
        raise ValueError('Invalid index identity')
    return f'research/runtime/coverage/{kind}-{sha}.json'


def parse(data):
    value = json.loads(data)
    if value.keys() != {'schema', 'batches'} or value['schema'] != 1 or not isinstance(value['batches'], list):
        raise ValueError('Invalid index retirement journal')
    seen = set()
    for batch in value['batches']:
        for field in ('owner', 'reason', 'consumer_review', 'result', 'reproduction', 'lost_capability'):
            if not isinstance(batch.get(field), str) or not batch[field].strip():
                raise ValueError('Missing index retirement field: ' + field)
        if not re.fullmatch('[0-9a-f]{64}', batch['review_sha256']) or not batch['indexes']:
            raise ValueError('Missing retirement review or indexes')
        when = timestamp(batch['reviewed_at'])
        if when > now():
            raise ValueError('Future index retirement')
        for row in batch['indexes']:
            sha = row['sha256']
            index_path(row['kind'], sha)
            if (sha in seen or type(row['size']) is not int or row['size'] <= 0
                    or not re.fullmatch('[0-9a-f]{40}', row['commit'])
                    or timestamp(row['integrated_at']) + timedelta(days=14) > when):
                raise ValueError('Duplicate, invalid or premature index retirement: ' + sha)
            seen.add(sha)
    return value['batches']


def read_only(path):
    return sqlite3.connect(path.resolve().as_uri() + '?mode=ro', uri=True, timeout=30)


def eligibility(root, wanted, when):
    """Use every acceptance, never the age of a file or commit."""
    from retention_review import windows
    commits = set(git(root, 'rev-list', 'master').splitlines())
    days = policy(root)['review_days']
    with closing(read_only(database(root))) as db:
        db.execute('BEGIN')
        clocks = dict(db.execute('SELECT commit_id,observed_at FROM integrations'))
        eligible = {}
        for item in windows(db, days, when):
            sha = item['sha256']
            if sha not in wanted or item['state'] != 'elapsed' or item['commit'] not in commits:
                continue
            for kind in KINDS:
                if item['path'] == index_path(kind, sha):
                    eligible[sha] = dict(kind=kind, sha256=sha, size=item['bytes'],
                                         commit=item['commit'], integrated_at=clocks[item['commit']])
        return eligible


def check_changes(before, after):
    old = parse(before.raw(JOURNAL)) if JOURNAL in before.entries else []
    new = parse(after.raw(JOURNAL)) if JOURNAL in after.entries else []
    if new[:len(old)] != old:
        raise ValueError('Historical index retirements are append-only')
    for batch in new[len(old):]:
        rows = {r['sha256']: r for r in batch['indexes']}
        if eligibility(after.root, rows, timestamp(batch['reviewed_at'])) != rows:
            raise ValueError('Index acceptance or custody window differs')
        for row in rows.values():
            path = index_path(row['kind'], row['sha256'])
            ref = pointer(row['sha256'], row['size'])
            if before.raw(path) != ref or after.raw(path) != ref:
                raise ValueError('Index pointer must remain unchanged: ' + path)
            # Check the original object while appending its declaration.
            from evidence_objects import Sink
            before.reader.resolver.copy(row['sha256'], row['size'], Sink())


def active_inputs(root, wanted):
    """Intersect exact hashes with current, staged and working pins and merge bases."""
    wanted = set(wanted)
    tip = git(root, 'rev-parse', 'master')
    revs = {tip}
    heads = git(root, 'for-each-ref', '--no-merged=' + tip, '--format=%(objectname)', 'refs/heads')
    revs.update(heads.splitlines())
    active = set()

    def collect(data):
        active.update(wanted.intersection(h.decode() for h in re.findall(
            rb'"(?:sha256|inventory_sha256)"\s*:\s*"([a-f0-9]{64})"', data)))

    records = subprocess.check_output(['git', '-C', str(root), 'worktree', 'list', '--porcelain', '-z'])
    for entry in records.split(b'\0\0'):
        if not entry:
            continue
        info = dict(os.fsdecode(line).partition(' ')[::2] for line in entry.split(b'\0'))
        checkout = Path(info['worktree'])
        revs.add(info['HEAD'])
        path = checkout / REGISTER
        if path.is_file():
            collect(path.read_bytes())
        if git(checkout, 'ls-files', '-u', '--', REGISTER):
            raise ValueError('Unresolved register in ' + str(checkout))
        if git(checkout, 'ls-files', '--', REGISTER):
            collect(subprocess.check_output(['git', '-C', str(checkout), 'show', ':' + REGISTER]))
    for head in list(revs):
        result = subprocess.run(['git', '-C', str(root), 'merge-base', '--all', tip, head], capture_output=True)
        if result.returncode != 1:
            result.check_returncode()
            revs.update(result.stdout.decode().splitlines())
    blobs = set()
    for rev in revs:
        line = git(root, 'ls-tree', rev, '--', REGISTER)
        if line:
            blobs.add(line.split()[2])
    for oid in blobs:
        collect(subprocess.check_output(['git', '-C', str(root), 'cat-file', 'blob', oid]))
    return active


def save(root, entry):
    body = encoded(entry)
    key = fingerprint(entry)
    with closing(connect(root)) as db, db:
        db.execute('INSERT OR IGNORE INTO plans VALUES (?,?)', (key, body))
    return key


def prepare(root, review, owner, reason, consumers, export=False):
    from coverage_bookkeeping import atomic_replace
    from coverage_evidence import Reader
    from evidence_local import local_evidence
    from evidence_objects import Sink
    path = root / JOURNAL
    old = path.read_bytes() if path.exists() else None
    previous = parse(old) if old else []
    with closing(read_only(review)) as db:
        candidates = {row[0] for row in db.execute('SELECT sha FROM followup WHERE review=?', (PROOF,))}
        base = db.execute("SELECT value FROM metadata WHERE key='master'").fetchone()[0]
    subprocess.run(['git', '-C', str(root), 'merge-base', '--is-ancestor', base, 'master'], check=True)
    candidates.difference_update(row['sha256'] for batch in previous for row in batch['indexes'])
    when = now()
    eligible = eligibility(root, candidates, when)
    selected = eligible.keys() - active_inputs(root, eligible)
    if not selected:
        raise ValueError('No new elapsed, unselected indexes')
    batch = dict(review_sha256=digest_file(review), reviewed_at=when.isoformat(), owner=owner,
                 reason=reason, consumer_review=consumers,
                 result='Superseded source census or evidence path map. Original content and Git pointer verified.',
                 reproduction='Use the accepted source revision and its retained inputs with tools/index-coverage-sources.py or tools/index-coverage-evidence.py. Exact historical reconstruction may require unavailable inputs.',
                 lost_capability='The historical index may no longer be loaded for replay, old-base checks or a complete audit. No validation credit.',
                 indexes=[eligible[s] for s in sorted(selected)])
    body = (json.dumps(dict(schema=1, batches=previous + [batch]), indent=2) + '\n').encode()
    parse(body)
    with local_evidence(root, verify_archives=False), Reader(root) as reader:
        for row in batch['indexes']:
            sha, size = row['sha256'], row['size']
            name = index_path(row['kind'], sha)
            if (root / name).read_bytes() != pointer(sha, size):
                raise ValueError('Incorrect index pointer: ' + name)
            accepted = subprocess.check_output(['git', '-C', str(root), 'show', row['commit'] + ':' + name])
            if accepted != pointer(sha, size):
                raise ValueError('Index differs from accepted source')
            reader.resolver.copy(sha, size, Sink())
    key = save(root, batch)
    if export:
        atomic_replace(path, body, old)
    return dict(batch=key, selected=len(selected), held=len(candidates) - len(selected), exported=export)


def admitted(root, review, key):
    """A local review can narrow the master declaration but cannot grant permission."""
    data = subprocess.check_output(['git', '-C', str(root), 'show', 'master:' + JOURNAL])
    batch = next((b for b in parse(data) if fingerprint(b) == key), None)
    if batch is None or digest_file(review) != batch['review_sha256']:
        raise ValueError('Require integrated declaration and matching review database')
    rows = {r['sha256']: r for r in batch['indexes']}
    eligible = eligibility(root, rows, timestamp(batch['reviewed_at']))
    active = active_inputs(root, rows)
    allowed = {s for s, r in rows.items() if eligible.get(s) == r and s not in active}
    with closing(read_only(review)) as db:
        matches = db.execute('SELECT sha,store FROM copies JOIN followup USING(sha) WHERE review=?', (PROOF,))
        stores = {}
        for sha, source in matches:
            if sha in allowed:
                stores.setdefault(Path(source), {})[sha] = rows[sha]
    return stores

def state(root, indexes):
    """Notice new observations, register edits and branch movements during a run."""
    refs = git(root, 'for-each-ref', '--format=%(refname) %(objectname)', 'refs/heads')
    trees = subprocess.check_output(['git', '-C', str(root), 'worktree', 'list', '--porcelain', '-z'])
    stamps = []
    for entry in trees.split(b'\0\0'):
        if not entry:
            continue
        path = Path(os.fsdecode(entry.split(b'\0')[0]).removeprefix('worktree '))
        register = path/REGISTER
        if register.is_file():
            st = register.stat()
            stamps.append((path, st.st_ino, st.st_ctime_ns))
        index = Path(git(path, 'rev-parse', '--absolute-git-dir'))/'index'
        stat = index.stat() if index.exists() else None
        marker = (stat.st_ino, stat.st_ctime_ns) if stat else None
        if path not in indexes or indexes[path][0] != marker:
            indexes[path] = (marker, git(path, 'ls-files', '--stage', '--', REGISTER))
        stamps.append(indexes[path][1])
    with closing(read_only(database(root))) as db:
        clocks = db.execute('SELECT (SELECT COUNT(*) FROM integrations), (SELECT COUNT(*) FROM acceptances)').fetchone()
    return refs, trees, stamps, clocks


def prune(root, review, key, databases=None, execute=False):
    from coverage_evidence import extra_pending_paths
    from index_expiry_store import retire_store
    from integration_queue import _current, FD_VARIABLE
    if _current.get() is not None or os.environ.get(FD_VARIABLE):
        raise ValueError('Index retirement must run outside admission')
    main = database(root).parents[2]
    indexes = {}
    snapshot = state(root, indexes)
    stores = admitted(root, review, key)
    sources = set(databases or stores)
    if not sources <= stores.keys():
        raise ValueError('Choose only a store in this reviewed batch')

    def check():
        if state(root, indexes) != snapshot:
            raise ValueError('Refs, registers or acceptance history changed. Review again.')

    check()
    results = []
    for path in sorted(sources, key=lambda p: p.stat().st_size):
        configured = set(extra_pending_paths(main)) | {main/'working/coverage/evidence-pending.sqlite3'}
        pair = {Path(git(root, 'config', '--get', field)).resolve()
                for field in ('mm.evidencePrimary', 'mm.evidenceReplica')
                if subprocess.run(['git', '-C', str(root), 'config', '--get', field], capture_output=True).returncode == 0}
        if path not in configured or path in pair:
            raise ValueError('Not a local plain pending store')
        plan = save(root, dict(index_batch=key, source=str(path), approved=sorted(stores[path])))
        try:
            result = retire_store(path, main, stores[path], execute, check)
        except (OSError, ValueError, sqlite3.Error, subprocess.CalledProcessError) as error:
            result = dict(source=str(path), held=str(error))
        result.update(index_plan=plan, observed_at=now().isoformat())
        receipt = save(root, result)
        results.append(dict(result, receipt=receipt))
        if 'held' in result:
            check()
    return results
