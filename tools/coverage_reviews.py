"""Lossless, hash-pinned shards for the append-only coverage review journal."""
import argparse
import hashlib
import json
import re
from pathlib import Path
from coverage_evidence import Reader, read_bytes, write_report, identity

REVIEWS = 'research/runtime/coverage/change-reviews.json'
ARCHIVES = 'research/runtime/coverage/review-archives/'
FROZEN = 'research/runtime/coverage/frozen-change-reviews.jsonl'
RECEIPTS = 'research/runtime/coverage/review-receipts/'


def encoded(value):
    return (json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=True) + '\n').encode()


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def receipt_path(digest):
    if not isinstance(digest, str) or not re.fullmatch('[a-f0-9]{64}', digest):
        raise ValueError('Invalid review receipt SHA-256')
    return RECEIPTS + digest + '.jsonl'


def frozen_reviews(journal, read):
    data = read(FROZEN)
    if sha256(data) != journal['frozen_sha256']:
        raise ValueError('Frozen change-review journal hash mismatch')
    frozen = json.loads(data)
    if frozen.get('schema') != 1 or 'frozen_sha256' in frozen or frozen.get('archives', []) != journal.get('archives', []):
        raise ValueError('Invalid frozen change-review journal')
    return frozen['reviews']


def storage(journal):
    result = {key: journal[key] for key in ('frozen_sha256', 'receipt_index', 'receipt_index_mode') if key in journal}
    if '_directory_receipts' in journal:
        result['directory_receipts'] = list(journal['_directory_receipts'])
    return result


def preserve_storage(before, after):
    if 'frozen_sha256' not in before:
        return
    if after.get('frozen_sha256') != before['frozen_sha256']:
        raise ValueError('Accepted frozen change-review journal changed')
    previous = before['receipt_index']
    if after['receipt_index'][:len(previous)] != previous:
        raise ValueError('Accepted receipt index removed, rewritten or reordered')
    if before.get('receipt_index_mode') == 'directory':
        if after.get('receipt_index_mode') != 'directory':
            raise ValueError('Directory receipt mode cannot be disabled after adoption')
        prior_dir = set(before.get('directory_receipts', before.get('_directory_receipts', ())))
        after_dir = set(after.get('directory_receipts', after.get('_directory_receipts', ())))
        if not prior_dir <= after_dir:
            raise ValueError('Accepted directory review receipt removed or rewritten')


def enable_directory_mode(root):
    """Switch a frozen journal to directory-indexed receipts so commits stop colliding on change-reviews.json."""
    from coverage_bookkeeping import atomic_replace
    root = Path(root).resolve()
    path = root / REVIEWS
    previous = path.read_bytes()
    journal = json.loads(previous)
    if 'frozen_sha256' not in journal:
        raise ValueError('Directory receipt mode requires a frozen change-review journal')
    if journal.get('receipt_index_mode') == 'directory':
        return {'path': REVIEWS, 'already_enabled': True, 'pinned_receipts': len(journal['receipt_index'])}
    updated = dict(journal, receipt_index_mode='directory')
    atomic_replace(path, encoded(updated), previous)
    return {'path': REVIEWS, 'already_enabled': False, 'pinned_receipts': len(journal['receipt_index'])}


def store_receipts(root, rows):
    from coverage_bookkeeping import atomic_replace

    entries = []
    for row in rows:
        data = encoded(row)
        digest = sha256(data)
        target = Path(root) / receipt_path(digest)
        if target.parent.is_symlink():
            raise ValueError('Review receipt directory is a symlink')
        if target.is_file():
            if target.is_symlink() or target.read_bytes() != data:
                raise ValueError(f'Review receipt differs from its address: {target}')
        else:
            atomic_replace(target, data, None)
        entries.append({'id': row['id'], 'sha256': digest})
    return entries


def freeze_journal(root):
    from coverage_bookkeeping import atomic_replace

    root = Path(root)
    path = root / REVIEWS
    previous = path.read_bytes()
    journal = json.loads(previous)
    if 'frozen_sha256' in journal:
        raise ValueError('Change-review journal already frozen')
    target = root / FROZEN
    expected = target.read_bytes() if target.is_file() else None
    if expected is not None and expected != previous:
        raise ValueError('Existing frozen journal differs from the legacy journal')
    atomic_replace(target, previous, expected)
    index = {**journal, 'frozen_sha256': sha256(previous), 'receipt_index': [], 'reviews': []}
    atomic_replace(path, encoded(index), previous)



def compact_frozen_journal(root):
    """Store an existing frozen review journal as a verified SQLite pointer."""
    import io
    from coverage_bookkeeping import atomic_replace
    from coverage_evidence import opened_store, pending_path, pointer
    from evidence_objects import configured, settings

    root = Path(root).resolve()
    journal = json.loads((root / REVIEWS).read_bytes())
    expected = journal.get('frozen_sha256')
    if not expected:
        raise ValueError('Change-review journal is not frozen')
    target = root / FROZEN
    raw = target.read_bytes()
    ref = identity(raw)
    if ref is not None:
        if ref[0] != expected:
            raise ValueError('Frozen change-review journal pointer hash mismatch')
        return {'path': FROZEN, 'sha256': expected, 'size': ref[1], 'already_compact': True}
    if sha256(raw) != expected:
        raise ValueError('Frozen change-review journal hash mismatch')
    if settings(root):
        with configured(root) as pair:
            stored = pair.put(io.BytesIO(raw), len(raw), copies=2)
    else:
        with opened_store(pending_path(root)) as store:
            with store.db:
                stored = store.put(io.BytesIO(raw), len(raw))
    if stored != expected:
        raise ValueError('Stored frozen review journal hash mismatch')
    atomic_replace(target, pointer(stored, len(raw)), raw)
    assert read_bytes(target, root=root) == raw
    return {'path': FROZEN, 'sha256': expected, 'size': len(raw), 'already_compact': False}


def read_journal(read_bytes, path=REVIEWS, *, trusted_archives=(), raw_bytes=None,
                 trusted_frozen_sha256=None, trusted_receipt_index=(),
                 receipt_cache=None, receipt_files=None, raw_sha=None):
    """Read current or historical Git bytes without executing historical code."""
    journal = json.loads(read_bytes(path))
    reviews = []
    paths = {path}
    trusted = {a['path']: a for a in trusted_archives}
    for entry in journal.get('archives', []):
        name, expected = entry['path'], entry['sha256']
        if (name != ARCHIVES + expected + '.json' or len(expected) != 64
                or any(c not in '0123456789abcdef' for c in expected)):
            raise ValueError('Invalid review archive path: ' + name)
        if name in paths:
            raise ValueError('Duplicate review archive: ' + name)
        if trusted.get(name) == entry:
            if raw_bytes is None:
                raise ValueError('Opaque accepted archives require actual reference bytes')
            raw = raw_bytes(name)
            ref = identity(raw)
            if (ref[0] if ref else hashlib.sha256(raw).hexdigest()) != expected:
                raise ValueError('Accepted review archive identity changed: ' + name)
            paths.add(name)
            continue
        data = read_bytes(name)
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError('Review archive hash mismatch: ' + name)
        archive = json.loads(data)
        if archive.get('schema') != 1 or set(archive) != {'schema', 'reviews'}:
            raise ValueError('Invalid review archive: ' + name)
        reviews.extend(archive['reviews'])
        paths.add(name)
    reviews.extend(journal['reviews'])
    if 'frozen_sha256' in journal:
        if journal['reviews'] or not isinstance(journal.get('receipt_index'), list):
            raise ValueError('Invalid indexed change-review journal')
        read_receipt = raw_bytes or read_bytes
        if trusted_frozen_sha256 is not None and journal['frozen_sha256'] == trusted_frozen_sha256:
            if raw_bytes is None:
                raise ValueError('Opaque accepted frozen journal requires actual reference bytes')
            raw = raw_bytes(FROZEN)
            ref = identity(raw)
            if (ref[0] if ref else sha256(raw)) != journal['frozen_sha256']:
                raise ValueError('Accepted frozen change-review journal identity changed')
        else:
            reviews.extend(frozen_reviews(journal, read_bytes))
        paths.add(FROZEN)
        seen = {review['id'] for review in reviews}
        pinned_shas = set()
        trusted_pinned = {item['sha256']: item['id'] for item in trusted_receipt_index}
        for item in journal['receipt_index']:
            if set(item) != {'id', 'sha256'} or not isinstance(item['id'], str) or item['id'] in seen:
                raise ValueError('Invalid or duplicate indexed review receipt ID')
            name = receipt_path(item['sha256'])
            if trusted_pinned.get(item['sha256']) == item['id']:
                if raw_bytes is None and raw_sha is None:
                    raise ValueError('Opaque accepted review receipts require actual reference bytes')
                actual_sha = raw_sha(name) if raw_sha is not None else sha256(raw_bytes(name))
                if actual_sha != item['sha256']:
                    raise ValueError('Review receipt hash mismatch: ' + name)
                paths.add(name)
                pinned_shas.add(item['sha256'])
                seen.add(item['id'])
                continue
            data = read_receipt(name)
            cached = receipt_cache.get(item['sha256']) if receipt_cache is not None else None
            if cached is not None and cached[0] == data:
                review = cached[1]
            else:
                if sha256(data) != item['sha256']:
                    raise ValueError('Review receipt hash mismatch: ' + name)
                review = json.loads(data)
                if receipt_cache is not None:
                    receipt_cache[item['sha256']] = (data, review)
            if review['id'] != item['id']:
                raise ValueError('Review receipt ID mismatch: ' + name)
            paths.add(name)
            pinned_shas.add(item['sha256'])
            seen.add(item['id'])
            reviews.append(review)
        mode = journal.get('receipt_index_mode')
        if mode is not None and mode != 'directory':
            raise ValueError('Unsupported receipt_index_mode: ' + str(mode))
        directory_receipts = []
        if mode == 'directory':
            for name in sorted(receipt_files or ()):
                if not name.startswith(RECEIPTS) or not name.endswith('.jsonl'):
                    continue
                digest = name[len(RECEIPTS):-len('.jsonl')]
                if not re.fullmatch('[a-f0-9]{64}', digest):
                    raise ValueError('Invalid directory review receipt filename: ' + name)
                if digest in pinned_shas:
                    continue
                data = read_receipt(name)
                cached = receipt_cache.get(digest) if receipt_cache is not None else None
                if cached is not None and cached[0] == data:
                    review = cached[1]
                else:
                    if sha256(data) != digest:
                        raise ValueError('Review receipt hash mismatch: ' + name)
                    review = json.loads(data)
                    if receipt_cache is not None:
                        receipt_cache[digest] = (data, review)
                rid = review.get('id')
                if not isinstance(rid, str) or rid in seen:
                    raise ValueError('Invalid or duplicate directory review receipt ID: ' + name)
                paths.add(name)
                seen.add(rid)
                directory_receipts.append(digest)
                reviews.append(review)
    elif 'receipt_index' in journal:
        raise ValueError('Receipt index requires a frozen change-review journal')
    if [a for a in journal.get('archives', []) if a['path'] in trusted] != list(trusted_archives):
        raise ValueError('Accepted review archive history removed, rewritten or reordered')
    out = dict(journal, reviews=reviews)
    if journal.get('receipt_index_mode') == 'directory':
        out['_directory_receipts'] = directory_receipts
    return out, paths


def load_journal(root, path=REVIEWS, *, trusted_archives=(), trusted_frozen_sha256=None,
                 trusted_receipt_index=()):
    root = Path(root).resolve()
    receipt_dir = root / RECEIPTS
    receipt_files = sorted(
        p.relative_to(root).as_posix() for p in receipt_dir.glob('*.jsonl') if p.is_file()
    ) if receipt_dir.is_dir() else []
    def read(name):
        target = (root/name).resolve()
        if Path(name).is_absolute() or not target.is_relative_to(root):
            raise ValueError('Escaping review path: ' + name)
        return reader.read_bytes(target)
    with Reader(root) as reader:
        return read_journal(read, path, trusted_archives=trusted_archives,
                            raw_bytes=lambda name: (root/name).read_bytes(),
                            trusted_frozen_sha256=trusted_frozen_sha256,
                            trusted_receipt_index=trusted_receipt_index,
                            receipt_files=receipt_files)


def accepted_journal(root, *, opaque_receipts=False):
    """Read source-controlled acceptance metadata, without historical payloads."""
    import os
    import subprocess
    try:
        listing = subprocess.check_output(
            ['git', '-C', str(root), 'ls-tree', '-rz', 'HEAD', '--', 'research/runtime/coverage/'],
            stderr=subprocess.PIPE,
        )
    except subprocess.CalledProcessError:
        return {'reviews': [], 'archives': []}
    blobs = {}
    for row in filter(None, listing.split(b'\0')):
        meta, name = row.split(b'\t', 1)
        _, kind, oid = meta.split()
        if kind == b'blob':
            blobs[os.fsdecode(name)] = oid
    if REVIEWS not in blobs:
        return {'reviews': [], 'archives': []}
    batch = subprocess.Popen(
        ['git', '-C', str(root), 'cat-file', '--batch'],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    cache = {}
    def raw(path):
        if '\n' in path or '\r' in path:
            raise ValueError('Invalid review path: ' + path)
        if path in cache:
            return cache[path]
        spec = blobs.get(path)
        if spec is None:
            spec = ('HEAD:' + path).encode()
        try:
            batch.stdin.write(spec + b'\n')
            batch.stdin.flush()
        except BrokenPipeError as exc:
            raise FileNotFoundError(path) from exc
        header = batch.stdout.readline().split()
        if len(header) != 3 or header[1] != b'blob':
            raise FileNotFoundError(path)
        size = int(header[2])
        body = batch.stdout.read(size)
        if len(body) != size or batch.stdout.read(1) != b'\n':
            raise ValueError('Truncated Git blob: ' + path)
        cache[path] = body
        return body

    try:
        document = json.loads(raw(REVIEWS))
        if 'frozen_sha256' not in document:
            return document
        receipt_files = sorted(n for n in blobs if n.startswith(RECEIPTS) and n.endswith('.jsonl'))
        trusted_receipts = document.get('receipt_index', ()) if opaque_receipts else ()
        return read_journal(raw, trusted_archives=document.get('archives', []), raw_bytes=raw,
                            trusted_frozen_sha256=document.get('frozen_sha256'),
                            trusted_receipt_index=trusted_receipts,
                            receipt_files=receipt_files)[0]
    finally:
        for stream in (batch.stdin, batch.stdout, batch.stderr):
            try:
                stream.close()
            except OSError:
                pass
        batch.wait()


def split_journal(root, max_bytes=32 * 1024 * 1024):
    """Archive oldest receipts unchanged; leave the last shard appendable."""
    root = Path(root)
    path = root/REVIEWS
    from evidence_lifecycle import policy
    trusted = accepted_journal(root).get('archives', []) if policy(root) else []
    complete, _ = load_journal(root, trusted_archives=trusted)
    journal = json.loads(path.read_bytes())
    if 'frozen_sha256' in journal:
        raise ValueError('The indexed change-review journal already stores immutable receipts')
    chunks, chunk, size = [], [], 32
    for review in journal['reviews']:
        length = len(json.dumps(review, ensure_ascii=True, separators=(',', ':')).encode()) + 1
        if length + 32 > max_bytes:
            raise ValueError('One review exceeds the shard size')
        if chunk and size + length > max_bytes:
            chunks.append(chunk)
            chunk, size = [], 32
        chunk.append(review)
        size += length
    archives = list(journal.get('archives', []))
    pending = []
    def archive(reviews):
        data = (json.dumps({'schema': 1, 'reviews': reviews}, separators=(',', ':')) + '\n').encode()
        sha = hashlib.sha256(data).hexdigest()
        name = ARCHIVES + sha + '.json'
        archives.append({'path': name, 'sha256': sha})
        pending.append((name, data))
    for reviews in chunks:
        archive(reviews)
    def encoded():
        return (json.dumps(dict(journal, archives=archives, reviews=chunk), separators=(',', ':')) + '\n').encode()
    data = encoded()
    if len(data) > max_bytes and chunk:
        archive(chunk)
        chunk = []
        data = encoded()
    if len(data) > max_bytes:
        raise ValueError('Archive index exceeds the active journal size')
    # Preserve all existing shard references and bytes. Only newly archived
    # receipts enter the immutable SQLite store; old receipts retain identity.
    for name, payload in pending:
        write_report(root, name, payload)
    temporary = path.with_suffix('.json.tmp')
    with temporary.open('xb') as out:
        out.write(data)
    temporary.replace(path)
    assert load_journal(root, trusted_archives=trusted)[0]['reviews'] == complete['reviews']


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument('--freeze', action='store_true', help='Freeze the legacy journal and start an ordered receipt index')
    parser.add_argument('--compact-frozen', action='store_true', help='Store an already-frozen journal as a verified SQLite pointer')
    parser.add_argument('--directory-mode', action='store_true', help='Enable directory-indexed review receipts so commits stop colliding on change-reviews.json')
    args = parser.parse_args()
    if args.compact_frozen:
        print(json.dumps(compact_frozen_journal(args.root), indent=2))
    elif args.directory_mode:
        print(json.dumps(enable_directory_mode(args.root), indent=2))
    else:
        (freeze_journal if args.freeze else split_journal)(args.root)
