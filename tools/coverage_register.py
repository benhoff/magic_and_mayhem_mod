"""Lossless subsystem-sharded representation and loader for register.json."""
import hashlib
import json
from pathlib import Path
import re

from coverage_evidence import read_bytes

REGISTER = 'research/runtime/coverage/register.json'
SUBSYSTEM_DIR = 'research/runtime/coverage/subsystems'
SHARD_SECTIONS = ('behaviors', 'evidence', 'scenarios')
SHARD_SCHEMA = 1


def canonical_bytes(value):
    return (json.dumps(value, indent=2, sort_keys=True, ensure_ascii=True) + '\n').encode('utf-8')


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def subsystem_key(item_id):
    """Derive a stable filesystem-safe subsystem shard name from an ID prefix."""
    if not isinstance(item_id, str) or not item_id:
        return 'MISC'
    prefix = item_id.split('.', 1)[0] if '.' in item_id else item_id.split('-', 1)[0]
    cleaned = re.sub(r'[^A-Za-z0-9_-]+', '_', prefix).strip('_').upper()
    return cleaned or 'MISC'


def split_register(register, *, shard_dir=SUBSYSTEM_DIR):
    """Split behaviors, evidence and scenarios into deterministic per-subsystem shards.

    Behaviors partition by their subsystem ID prefix (e.g. AI, GP, NR, TOOL).
    Evidence and scenarios referenced by a single behavior subsystem live in that
    subsystem's shard; shared or unlinked evidence/scenarios live in SHARED.
    Returns (manifest_dict, {shard_path: encoded_bytes}).
    """
    buckets = {}

    def bucket(key):
        return buckets.setdefault(
            key,
            {'schema': SHARD_SCHEMA, 'subsystem': key, 'behaviors': [], 'evidence': [], 'scenarios': []},
        )

    behavior_owner = {}
    evidence_owners = {}
    for row in register.get('behaviors', ()):
        key = subsystem_key(row['id'])
        behavior_owner[row['id']] = key
        bucket(key)['behaviors'].append(row)
        for eid in row.get('evidence', ()):
            evidence_owners.setdefault(eid, set()).add(key)

    known_subsystems = set(buckets)

    for row in register.get('scenarios', ()):
        owners = {behavior_owner[bid] for bid in row.get('behaviors', ()) if bid in behavior_owner}
        if len(owners) == 1:
            key = next(iter(owners))
        elif not owners and subsystem_key(row['id']) in known_subsystems:
            key = subsystem_key(row['id'])
        else:
            key = 'SHARED'
        bucket(key)['scenarios'].append(row)
        for eid in row.get('evidence', ()):
            if key != 'SHARED':
                evidence_owners.setdefault(eid, set()).add(key)

    for row in register.get('evidence', ()):
        owners = evidence_owners.get(row['id'], set())
        if len(owners) == 1:
            key = next(iter(owners))
        elif not owners and subsystem_key(row['id']) in known_subsystems:
            key = subsystem_key(row['id'])
        else:
            key = 'SHARED'
        bucket(key)['evidence'].append(row)

    shards = {}
    entries = []
    prefix = shard_dir.rstrip('/')
    for key in sorted(buckets):
        shard_obj = buckets[key]
        raw = canonical_bytes(shard_obj)
        digest = sha256_bytes(raw)
        path = f'{prefix}/{key}.json'
        shards[path] = raw
        entries.append({
            'subsystem': key,
            'path': path,
            'sha256': digest,
            'counts': {section: len(shard_obj[section]) for section in SHARD_SECTIONS},
        })

    manifest = dict(register)
    for section in SHARD_SECTIONS:
        manifest[section] = []
    manifest['register_shards'] = entries
    return manifest, shards


def assemble_register(document, read_shard_bytes):
    """Assemble a sharded register manifest into a standard register dict.

    Monolithic registers (without 'register_shards') are returned unchanged.
    """
    if 'register_shards' not in document:
        return document
    entries = document['register_shards']
    if not isinstance(entries, list):
        raise ValueError('register_shards must be a list')

    assembled = {k: v for k, v in document.items() if k != 'register_shards'}
    for section in SHARD_SECTIONS:
        assembled[section] = list(document.get(section, ()))
    seen_ids = {
        section: {row['id'] for row in assembled[section]}
        for section in SHARD_SECTIONS
    }
    seen_paths = set()

    for entry in entries:
        path = entry.get('path')
        expected = entry.get('sha256')
        subsystem = entry.get('subsystem')
        if (not isinstance(path, str) or not path or Path(path).is_absolute()
                or '..' in Path(path).parts or not isinstance(expected, str)
                or not re.fullmatch(r'[0-9a-f]{64}', expected)):
            raise ValueError(f'Invalid register shard entry: {entry!r}')
        if path in seen_paths:
            raise ValueError(f'Duplicate register shard path: {path}')
        seen_paths.add(path)
        raw = read_shard_bytes(path)
        actual = sha256_bytes(raw)
        if actual != expected:
            raise ValueError(f'Register shard hash mismatch for {path}: expected {expected}, got {actual}')
        shard = json.loads(raw)
        if shard.get('schema') != SHARD_SCHEMA or shard.get('subsystem') != subsystem:
            raise ValueError(f'Invalid register shard header in {path}')
        for section in SHARD_SECTIONS:
            rows = shard.get(section, ())
            if not isinstance(rows, list):
                raise ValueError(f'Invalid section {section} in register shard {path}')
            for row in rows:
                rid = row['id']
                if rid in seen_ids[section]:
                    raise ValueError(f'Duplicate {section} ID across register shards: {rid}')
                seen_ids[section].add(rid)
                assembled[section].append(row)

    return assembled


def load_register(root, path=REGISTER):
    """Load either a monolithic or sharded register.json from a repository root."""
    root = Path(root).resolve()
    target = Path(path)
    if not target.is_absolute():
        target = root / target
    target = target.resolve()
    if not target.is_relative_to(root):
        raise ValueError(f'Escaping register path: {path}')
    doc = json.loads(read_bytes(target, root=root))
    return assemble_register(doc, lambda rel: read_bytes((root / rel).resolve(), root=root))


def load_register_from_git(root, rev, path=REGISTER):
    """Load either a monolithic or sharded register.json from a Git revision."""
    import subprocess
    root = Path(root).resolve()
    raw = subprocess.check_output(['git', '-C', str(root), 'show', f'{rev}:{path}'], stderr=subprocess.PIPE)
    doc = json.loads(raw)
    if 'register_shards' not in doc:
        return doc
    paths = [entry['path'] for entry in doc['register_shards']]
    proc = subprocess.Popen(
        ['git', '-C', str(root), 'cat-file', '--batch'],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    blobs = {}
    try:
        proc.stdin.write(b''.join(f'{rev}:{p}\n'.encode() for p in paths))
        proc.stdin.flush()
        for p in paths:
            header = proc.stdout.readline().split()
            if len(header) != 3 or header[1] != b'blob':
                raise ValueError(f'Missing register shard {p} at {rev}')
            size = int(header[2])
            body = proc.stdout.read(size)
            if len(body) != size or proc.stdout.read(1) != b'\n':
                raise ValueError(f'Truncated register shard {p} at {rev}')
            blobs[p] = body
    finally:
        for stream in (proc.stdin, proc.stdout, proc.stderr):
            try:
                stream.close()
            except OSError:
                pass
        proc.wait()
    return assemble_register(doc, lambda rel: blobs[rel])


def write_register(root, register, *, path=REGISTER, shard=None, shard_dir=SUBSYSTEM_DIR):
    """Write a register preserving sharded vs monolithic storage (or switching via shard=True/False)."""
    from coverage_bookkeeping import atomic_replace
    root = Path(root).resolve()
    target = root / path
    previous = target.read_bytes() if target.is_file() else None
    prior_doc = json.loads(previous) if previous is not None else {}
    use_shards = ('register_shards' in prior_doc) if shard is None else bool(shard)
    if not use_shards:
        data = (json.dumps(register, indent=2) + '\n').encode('utf-8')
        if data != previous:
            atomic_replace(target, data, previous)
            return [path]
        return []
    manifest, shards = split_register(register, shard_dir=shard_dir)
    written = []
    prior_paths = {e['path'] for e in prior_doc.get('register_shards', ())}
    for shard_path, raw in sorted(shards.items()):
        sp = root / shard_path
        old_raw = sp.read_bytes() if sp.is_file() else None
        if old_raw != raw:
            atomic_replace(sp, raw, old_raw)
            written.append(shard_path)
    for obsolete in sorted(prior_paths - set(shards)):
        op = root / obsolete
        if op.is_file():
            op.unlink()
    manifest_bytes = canonical_bytes(manifest)
    if manifest_bytes != previous:
        atomic_replace(target, manifest_bytes, previous)
        written.insert(0, path)
    return written


def update_register_metadata(root, updates, *, path=REGISTER):
    """Update top-level register metadata keys without touching subsystem shards."""
    from coverage_bookkeeping import atomic_replace
    root = Path(root).resolve()
    target = root / path
    previous = target.read_bytes()
    doc = json.loads(previous)
    for key, value in updates.items():
        if key in SHARD_SECTIONS or key == 'register_shards':
            raise ValueError('Use write_register for sharded register sections: ' + key)
        doc[key] = value
    data = canonical_bytes(doc) if 'register_shards' in doc else (json.dumps(doc, indent=2) + '\n').encode('utf-8')
    atomic_replace(target, data, previous)
    return path


def verify_roundtrip(register):
    """Verify split_register -> assemble_register preserves every record losslessly."""
    manifest, shards = split_register(register)
    rebuilt = assemble_register(manifest, lambda rel: shards[rel])
    for key in register:
        if key in SHARD_SECTIONS:
            orig_map = {row['id']: row for row in register[key]}
            rebuilt_map = {row['id']: row for row in rebuilt[key]}
            if orig_map != rebuilt_map or len(register[key]) != len(rebuilt[key]):
                raise ValueError(f'Round-trip mismatch in section {key}')
        elif rebuilt.get(key) != register[key]:
            raise ValueError(f'Round-trip mismatch in metadata key {key}')
    return {
        'subsystems': len(shards),
        'manifest_bytes': len(canonical_bytes(manifest)),
        'largest_shard_bytes': max((len(v) for v in shards.values()), default=0),
        'total_shard_bytes': sum(len(v) for v in shards.values()),
        'counts': {s: len(register.get(s, ())) for s in SHARD_SECTIONS},
    }
