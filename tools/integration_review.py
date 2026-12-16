"""Narrow merge bookkeeping. Unknown semantic conflicts always require review."""
import hashlib
import json
from pathlib import Path
import subprocess

import evidence_manifest as manifests
import path_aliases
from coverage_bookkeeping import Workspace, atomic_replace, encoded
from coverage_evidence import Reader, MAGIC, artifact, identity, read_bytes, write_report
from coverage_reviews import RECEIPTS, frozen_reviews, load_journal, receipt_path, sha256, store_receipts
from evidence_local import local_evidence
from evidence_objects import Sink

REGISTER = 'research/runtime/coverage/register.json'
JOURNAL = 'research/runtime/coverage/change-reviews.json'
LEDGER = 'research/runtime/coverage-ledger.md'
ALLOWED = {REGISTER, JOURNAL, LEDGER}


def managed_report(root, report):
    if report is None:
        raise ValueError('A new SQLite-backed report path is required')
    path = Path(report)
    if path.is_absolute():
        path = path.relative_to(root)
    if ('..' in path.parts or path.parts[:2] != ('research', 'runtime')
            or path.suffix != '.json' or not artifact(path.as_posix())
            or (root/path).exists() or (root/path).is_symlink()):
        raise ValueError('Use a new generated research/runtime/*.json report reference')
    return path.as_posix()


def git(root, *args):
    return subprocess.check_output(['git', '-C', str(root), *args], stderr=subprocess.PIPE)


def merge_json(base, ours, theirs, *, path='', census=False):
    if ours == theirs:
        return ours
    if ours == base:
        return theirs
    if theirs == base:
        return ours
    if census and path == '/code_index':
        return ours  # Acknowledged stale until finish regenerates the combined census.
    if all(isinstance(v, dict) for v in (base, ours, theirs)):
        result = {}
        for key in dict.fromkeys([*ours, *theirs]):
            if key not in base:
                if key in ours and key in theirs and ours[key] != theirs[key]:
                    raise ValueError('Conflicting metadata addition: '+path+'/'+key)
                result[key] = ours.get(key, theirs.get(key))
            elif key not in ours or key not in theirs:
                raise ValueError('Metadata deletion requires review: '+path+'/'+key)
            else:
                result[key] = merge_json(base[key], ours[key], theirs[key], path=path+'/'+key, census=census)
        return result
    if all(isinstance(v, list) for v in (base, ours, theirs)):
        for key in ('id', 'path'):
            if not all(isinstance(v, dict) and key in v for seq in (base, ours, theirs) for v in seq):
                continue
            maps = [{v[key]:v for v in seq} for seq in (base, ours, theirs)]
            if any(len(m) != len(seq) for m,seq in zip(maps, (base, ours, theirs))):
                continue
            b, o, t = maps
            if not set(b) <= set(o) or not set(b) <= set(t):
                raise ValueError('Metadata member deletion requires review: '+path)
            result = []
            for name in dict.fromkeys([*o, *t]):
                if name not in b:
                    if name in o and name in t and o[name] != t[name]:
                        raise ValueError('Conflicting keyed addition: '+path+'/'+str(name))
                    result.append(o.get(name, t.get(name)))
                elif o[name] == t[name] or t[name] == b[name]:
                    result.append(o[name])
                elif o[name] == b[name]:
                    result.append(t[name])
                else:
                    # Never synthesize a behavior, evidence definition or review
                    # receipt from independent changes to the same record.
                    raise ValueError('Both parents changed one metadata record: '+path+'/'+str(name))
            return result
    raise ValueError('Semantic metadata conflict requires review: '+path)


def merge_register(root, parents):
    """Rebuild a contested provenance index only for compatible additions."""
    from coverage_scoped import INDEX, decode_index, encode_index
    from coverage_gate import digest
    registers = [json.loads(data) for data in parents]
    base, left, right = [r.get(INDEX) for r in registers]
    if not all((base, left, right)) or left == right or base in (left, right):
        return merge_json(*registers, census=True), None

    # Verify all three maps before deriving a new pointer. Never combine
    # diverging path sets or allow an edit to an existing evidence definition.
    rows = {}
    with local_evidence(root, verify_archives=False):
        for register in registers:
            ref = register.pop(INDEX)
            path = ref['path']
            if (set(ref) != {'path', 'sha256'} or not path.startswith('research/runtime/coverage/')
                    or '..' in Path(path).parts or (root/path).resolve() != root.resolve()/path):
                raise ValueError('Unsafe dependency index path')
            body = read_bytes(root/path, root=root)
            if sha256(body) != ref['sha256']:
                raise ValueError('Dependency index hash mismatch')
            catalog = decode_index(json.loads(body))
            definitions = register['evidence']
            if len(catalog) != len(definitions) or set(catalog) != {ev['id'] for ev in definitions}:
                raise ValueError('Dependency index membership differs')
            for ev in definitions:
                eid = ev['id']
                row = catalog[eid]
                if row['definition_sha256'] != digest(ev) or rows.setdefault(eid, row) != row:
                    raise ValueError('Conflicting dependency definition or paths: ' + eid)
    result = merge_json(*registers, census=True)
    if set(rows) != {ev['id'] for ev in result['evidence']}:
        raise ValueError('Dependency deletion requires review')
    body = encode_index(rows)
    fingerprint = sha256(body)
    name = 'research/runtime/coverage/evidence-dependencies-' + fingerprint + '.json'
    result[INDEX] = dict(path=name, sha256=fingerprint)
    return result, (name, body)


def merge_review_journal(root, parents):
    """Merge exact receipt identities, carrying legacy branch additions forward."""
    journals = [json.loads(data) for data in parents]
    indexed = next((journal for journal in journals if 'frozen_sha256' in journal), None)
    if indexed is None:
        return encoded(merge_json(*journals)), []
    from coverage_evidence import read_bytes as read_evidence_bytes
    frozen = frozen_reviews(indexed, lambda path: read_evidence_bytes(root/path, root=root))
    frozen_by_id = {row['id']: row for row in frozen}
    additions = {}
    normalized = []
    for journal in journals:
        if journal.get('archives', []) != indexed.get('archives', []):
            raise ValueError('Review archive rollover requires explicit cross-format reconciliation')
        if 'frozen_sha256' in journal:
            if journal['frozen_sha256'] != indexed['frozen_sha256']:
                raise ValueError('Parents have different frozen review journals')
            normalized.append(journal)
            continue
        entries = []
        for row in journal['reviews']:
            previous = frozen_by_id.get(row['id'])
            if previous is not None:
                if previous != row:
                    raise ValueError('Conflicting frozen receipt ID: ' + row['id'])
                continue
            digest = sha256(encoded(row))
            entries.append({'id': row['id'], 'sha256': digest})
            additions[digest] = row
        normalized.append(dict(journal, frozen_sha256=indexed['frozen_sha256'],
                               reviews=[], receipt_index=entries))
    merged = merge_json(*normalized)
    return encoded(merged), [additions[entry['sha256']] for entry in merged['receipt_index']
                             if entry['sha256'] in additions]


def reconcile(root, *, execute=False, reason='', report=None):
    root = Path(root).resolve()
    incoming = git(root, 'rev-parse', '--verify', 'MERGE_HEAD').decode().strip()
    conflicts = [p.decode() for p in git(root, 'diff', '--name-only', '--diff-filter=U', '-z').split(b'\0') if p]
    if not set(conflicts) <= ALLOWED:
        raise ValueError('Nonmetadata conflicts require manual resolution: '+str(sorted(set(conflicts)-ALLOWED)))
    planned = []
    dependency = None
    for name in conflicts:
        parents = [git(root, 'show', ':'+str(stage)+':'+name) for stage in (1, 2, 3)]
        receipts = []
        if name == JOURNAL:
            result, receipts = merge_review_journal(root, parents)
        elif name == LEDGER:
            base, ours, theirs = parents
            if not ours.startswith(base) or not theirs.startswith(base):
                raise ValueError('Ledger changes are not append-only; resolve manually')
            result = ours if ours == theirs else ours + b'\n\n' + theirs[len(base):]
        else:
            value, dependency = merge_register(root, parents)
            result = (json.dumps(value, indent=2)+'\n').encode()
        planned.append(dict(path=name, before=(root/name).read_bytes(), after=result,
                            receipts=receipts, parent_sha256=[hashlib.sha256(p).hexdigest() for p in parents]))
    value = dict(schema=1, kind='reviewed_merge_metadata_union', dry_run=not execute,
        head=git(root, 'rev-parse', 'HEAD').decode().strip(), incoming=incoming,
        needs_census_refresh=REGISTER in conflicts,
        dependency_index=dependency[0] if dependency else None,
        files=[dict(path=p['path'],parent_sha256=p['parent_sha256'],
                    before_sha256=hashlib.sha256(p['before']).hexdigest(),
                    after_sha256=hashlib.sha256(p['after']).hexdigest()) for p in planned],
        reason=reason, scientific_validation_performed=False)
    if not execute:
        return value
    if not reason.strip() or report is None:
        raise ValueError('Applying metadata needs a review reason and new SQLite-backed report path')
    report = managed_report(root, report)
    for p in planned:
        if (root/p['path']).read_bytes() != p['before']:
            raise ValueError('Merge input changed during metadata review')
    receipt_paths = []
    if dependency:
        write_report(root, *dependency)
        receipt_paths.append(dependency[0])
    for p in planned:
        receipt_paths.extend(receipt_path(entry['sha256']) for entry in store_receipts(root, p['receipts']))
        atomic_replace(root/p['path'], p['after'], p['before'])
    value['report_sha256'] = write_report(root, report, (json.dumps(value, indent=2)+'\n').encode())
    if planned:
        subprocess.run(['git', '-C', str(root), 'add', '--', *(p['path'] for p in planned), *receipt_paths], check=True)
    return value


def review_history(root, base, tips, *, record=False, reason='', database=None, report=None,
                   behaviors=(), pending_gaps=()):
    root = Path(root).resolve()
    if record:
        if not reason.strip() or database is None or not behaviors:
            raise ValueError('Recording needs a concrete reason, affected behavior IDs and dedicated review database')
        report = managed_report(root, report)
        from coverage_register import load_register
        known = {b['id'] for b in load_register(root, REGISTER)['behaviors']}
        if set(behaviors)-known:
            raise ValueError('Unknown affected behavior IDs: '+str(sorted(set(behaviors)-known)))
    base = git(root, 'rev-parse', '--verify', '--end-of-options', base+'^{commit}').decode().strip()
    tips = [git(root, 'rev-parse', '--verify', '--end-of-options', t+'^{commit}').decode().strip() for t in tips]
    commits = git(root, 'rev-list', '--reverse', *tips, '^'+base).decode().splitlines()
    from evidence_lifecycle import policy
    base_doc = json.loads(git(root, 'show', base + ':' + JOURNAL)) if policy(root) else {}
    journal, review_paths = load_journal(root, trusted_archives=base_doc.get('archives', []),
                                         trusted_frozen_sha256=base_doc.get('frozen_sha256'))
    receipts = {(f['path'],f.get('before_sha256'),f.get('after_sha256'))
                for r in journal['reviews'] for f in r.get('files', [])}
    process = subprocess.Popen(['git', '-C', str(root), 'cat-file', '--batch'],
                               stdin=subprocess.PIPE, stdout=subprocess.PIPE)
    cache = {}; refs = {}; pointer_blobs = set(); rows = []; reviews = []
    def file_hash(oid, name):
        if set(oid) == {'0'}:
            return None
        if oid not in cache:
            process.stdin.write(oid.encode()+b'\n');process.stdin.flush()
            header = process.stdout.readline().split()
            if len(header) != 3 or header[1] != b'blob':
                raise ValueError('Missing historical Git blob')
            body = process.stdout.read(int(header[2]))
            if len(body) != int(header[2]) or process.stdout.read(1) != b'\n':
                raise ValueError('Truncated historical Git blob')
            if body.startswith(MAGIC) and len(body) <= 160:
                pointer_blobs.add(oid)
                sha, size = identity(body)
                if refs.setdefault(sha, size) != size:
                    raise ValueError('Conflicting historical pointer sizes')
            else:
                sha = hashlib.sha256(body).hexdigest()
            cache[oid] = sha
        if oid in pointer_blobs and not artifact(name):
            raise ValueError('Evidence pointer outside report storage policy')
        return cache[oid]
    try:
        with local_evidence(root,verify_archives=False), Reader(root) as reader:
            for commit in commits:
                parent = git(root, 'rev-parse', commit+'^1').decode().strip()
                raw = git(root, 'diff-tree', '--no-commit-id', '--raw', '--no-abbrev', '--no-renames', '-r', '-z', parent, commit).split(b'\0')
                # A manifest receipt covers the exact old Git pointer blobs
                # it reconstructs. Verify each pair before grouping its rows.
                indexes = [i for i in range(0, len(raw)-1, 2)
                           if manifests.is_manifest(raw[i+1].decode())]
                grouped = set()
                if indexes:
                    removed = {}
                    for i in range(0, len(raw)-1, 2):
                        fields = raw[i].split()
                        if fields[4] == b'D' and manifests.eligible_path(raw[i+1].decode()):
                            directory, _, filename = raw[i+1].decode().rpartition('/')
                            removed.setdefault(directory, {})[filename] = (fields[0][1:], fields[2])
                    for i in indexes:
                        name = raw[i+1].decode()
                        directory = name.rpartition('/')[0]
                        fields = raw[i].split()
                        old = None if fields[4] == b'A' else git(root, 'cat-file', 'blob', fields[2])
                        if fields[1] != b'100644':
                            raise ValueError('Missing or invalid historical evidence manifest')
                        new = git(root, 'cat-file', 'blob', fields[3])
                        moved = manifests.exact_moves(old, new, removed.get(directory, {}), directory=directory)
                        grouped.update(directory + '/' + n for n in moved)
                alias_idx = [i for i in range(0, len(raw)-1, 2)
                             if raw[i+1].decode() == path_aliases.ALIASES]
                if alias_idx:
                    idx = alias_idx[0]
                    af = raw[idx].split()
                    old_a = None if af[4] == b'A' else git(root, 'cat-file', 'blob', af[2])
                    if af[1] != b'100644':
                        raise ValueError('Missing or invalid historical path aliases file')
                    new_a = git(root, 'cat-file', 'blob', af[3])
                    rem_a, add_a = {}, {}
                    for i in range(0, len(raw)-1, 2):
                        fl = raw[i].split()
                        p = raw[i+1].decode()
                        if fl[4] == b'D':
                            rem_a[p] = (fl[0][1:], fl[2])
                        elif fl[4] == b'A':
                            add_a[p] = (fl[1], fl[3])
                    grouped.update(path_aliases.exact_moves(old_a, new_a, rem_a, add_a))
                missing = []; count = 0
                for n in range(0, len(raw)-1, 2):
                    fields = raw[n].split();name = raw[n+1].decode()
                    if name in grouped:
                        count += 1
                        continue
                    if name.startswith('original/'):
                        raise ValueError('Original-file transition requires separate review')
                    before, after = (file_hash(o.decode(), name) for o in fields[2:4]);count += 1
                    if (name,before,after) in receipts:
                        continue
                    if (before is None and name in review_paths
                            and name.startswith(RECEIPTS) and name.endswith('.jsonl')
                            and after == name[len(RECEIPTS):-len('.jsonl')]):
                        continue
                    for sha in (before, after):
                        if record and sha in refs:
                            reader.resolver.copy(sha, refs[sha], Sink())
                    missing.append(dict(path=name,before_sha256=before,after_sha256=after))
                if missing:
                    review = dict(files=missing,
                        behaviors=[],affected_behavior_ids=list(dict.fromkeys(behaviors)),
                        pending_gaps=list(pending_gaps),
                        reason=reason+' Exact committed transition '+parent+'..'+commit+'; no past gate pass inferred.',
                        validation=dict(status='pending',reason='Retrospective custody only; no new execution or status promotion.',evidence=[]))
                    # Independent reviewers can cover the same transition
                    # with different reasons, owners or explicit limitations.
                    review['id'] = 'retrospective-integration-' + sha256(encoded(review))
                    reviews.append(review)
                    receipts.update((f['path'],f['before_sha256'],f['after_sha256']) for f in missing)
                rows.append(dict(commit=commit,parent=parent,transitions=count,manifest_moves=len(grouped),missing_files=missing))
    finally:
        process.stdin.close();process.stdout.close();process.wait()
    result = dict(schema=1,kind='integration_committed_history_review',dry_run=not record,
                  base=base,tips=tips,rows=rows,transitions=sum(r['transitions'] for r in rows),
                  missing_receipt_count=sum(len(r['missing_files']) for r in rows),
                  scope='Existing exact pairs retain their original pinned payload hashes. Previously unreceipted pointer payloads are freshly verified before recording. No historical code executes.')
    if record:
        workspace = Workspace(root, database)
        try:
            with workspace.locked():
                existing = {r['id']:r for r in workspace.sync()['reviews']}
                for review in reviews:
                    if review['id'] not in existing:
                        workspace.insert(review)
                    elif existing[review['id']] != review:
                        raise ValueError('Historical receipt ID reused with different content')
            with workspace.locked():
                result['exported_receipts'] = workspace.export()
        finally:
            workspace.close()
        result['report_sha256'] = write_report(root, report, (json.dumps(result, indent=2)+'\n').encode())
    return result
