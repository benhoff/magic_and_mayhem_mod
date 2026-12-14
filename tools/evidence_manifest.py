"""Lossless directory indexes for historical SQLite evidence pointers.

Manifests are versioned source metadata. Each row represents one ordinary
SQLite pointer in the same directory. Only previously committed, byte-identical
pointers can move into this representation.

Version 1 (`magic-and-mayhem-manifest-v1`) stores `.bin` pointers only.
Version 2 (`magic-and-mayhem-manifest-v2`) stores any artifact-policy SQLite
pointer suffix (`.bin`, `.gz`, `.json`, `.log`, `.md`, `.png`) under
`research/runtime/` or `research/formats/`.
"""
from functools import lru_cache
import hashlib
from pathlib import Path
import re

NAME = 'evidence.manifest'
HEADER = b'magic-and-mayhem-manifest-v1\n'
HEADER_V2 = b'magic-and-mayhem-manifest-v2\n'
ROW = re.compile(rb'([0-9a-f]{64}) (0|[1-9][0-9]{0,18}) ([A-Za-z0-9_.+-]+\.bin)\n')
ROW_V2 = re.compile(rb'([0-9a-f]{64}) (0|[1-9][0-9]{0,18}) ([A-Za-z0-9_.+-]+\.(?:bin|gz|json|log|md|png))\n')
ARTIFACT_SUFFIXES = frozenset({'.bin', '.gz', '.json', '.log', '.md', '.png'})
MANIFEST_ROOTS = ('research/runtime/', 'research/formats/')
FORBIDDEN_NAMES = frozenset({
    NAME,
    'register.json',
    'change-reviews.json',
    'evidence-retirements.json',
    'gate-baseline.json',
    'mmsprite-source-lock.json',
    'frozen-change-reviews.jsonl',
})
LIMIT = 32 * 1024 * 1024


def is_manifest(name):
    return name.startswith(MANIFEST_ROOTS) and name.endswith('/' + NAME)


_artifact_fn = None
_magic_bytes = None


def _load_evidence_helpers():
    global _artifact_fn, _magic_bytes
    if _artifact_fn is None:
        from coverage_evidence import MAGIC, artifact
        _artifact_fn = artifact
        _magic_bytes = MAGIC
    return _artifact_fn, _magic_bytes


def eligible_path(name):
    if not name.startswith(MANIFEST_ROOTS) or name.endswith('/' + NAME):
        return False
    artifact_fn, _ = _load_evidence_helpers()
    return artifact_fn(name)


def _allowed_basename(name):
    if name in FORBIDDEN_NAMES or name.endswith(('register.json', '-coverage.json')):
        return False
    if name.endswith('.md') and not (name.startswith('summary') or name == 'coverage-summary.md'):
        return False
    return True


def decode(data, *, directory=None):
    artifact_fn, magic = _load_evidence_helpers()
    if len(data) > LIMIT:
        raise ValueError('Invalid evidence manifest header or size')
    if data.startswith(HEADER):
        header, pattern = HEADER, ROW
    elif data.startswith(HEADER_V2):
        header, pattern = HEADER_V2, ROW_V2
    else:
        raise ValueError('Invalid evidence manifest header or size')
    if len(data) == len(header):
        raise ValueError('Invalid evidence manifest header or size')
    entries = {}
    last = ''
    dir_ok = False
    if directory is not None:
        clean_dir = (
            isinstance(directory, str) and '\\' not in directory and '//' not in directory
            and not directory.startswith('./') and not directory.endswith('/') and '/.' not in directory
        )
        if clean_dir:
            prefix = directory + '/'
            dir_ok = (
                prefix.startswith(MANIFEST_ROOTS)
                and not prefix.startswith('research/runtime/coverage/subsystems/')
                and directory != 'research/runtime/coverage/subsystems'
            )
    for row in data[len(header):].splitlines(keepends=True):
        match = pattern.fullmatch(row)
        if not match:
            raise ValueError('Invalid evidence manifest row')
        sha, size, filename = match.groups()
        name = filename.decode('ascii')
        if name <= last or len(filename) > 255 or not _allowed_basename(name):
            raise ValueError('Duplicate, unsorted or disallowed manifest name: ' + name)
        if directory is not None:
            if not dir_ok:
                full = directory + '/' + name
                if not full.startswith(MANIFEST_ROOTS) or not artifact_fn(full):
                    raise ValueError('Manifest entry outside artifact policy: ' + full)
            elif name.endswith('.md'):
                if not (
                    (directory == 'research/runtime/coverage' and name.startswith('summary'))
                    or (directory == 'research/runtime' and name == 'coverage-summary.md')
                ):
                    raise ValueError('Manifest entry outside artifact policy: ' + directory + '/' + name)
        entries[name] = magic + sha + b' ' + size + b'\n'
        last = name
    return entries


def encode(entries, *, directory=None):
    from coverage_evidence import MAGIC
    header = HEADER if entries and all(name.endswith('.bin') for name in entries) else HEADER_V2
    data = header + b''.join(entries[name][len(MAGIC):-1] + b' ' + name.encode('ascii') + b'\n'
                             for name in sorted(entries))
    if decode(data, directory=directory) != entries:
        raise ValueError('Manifest pointer round trip failed')
    return data


def location(path):
    if path.suffix not in ARTIFACT_SUFFIXES or not _allowed_basename(path.name):
        return None
    index = path.with_name(NAME)
    if index.is_symlink():
        raise ValueError('Unsafe evidence manifest: ' + str(index))
    if not index.is_file():
        return None
    if not any(p.name in ('runtime', 'formats') and p.parent.name == 'research' for p in path.parents):
        return None
    return index


def stamp(path):
    s = path.stat()
    return s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns


@lru_cache(maxsize=32)
def _directory(index, observed):
    if observed[2] > LIMIT:
        raise ValueError('Oversized evidence manifest')
    rows = decode(index.read_bytes())
    if stamp(index) != observed:
        raise ValueError('Evidence manifest changed during read')
    return rows


def lookup(path):
    index = location(path)
    if index is None:
        return None
    data = _directory(index, stamp(index)).get(path.name)
    if data is not None and (path.exists() or path.is_symlink()):
        raise ValueError('Physical file shadows evidence manifest: ' + str(path))
    return data


def raw(path, *, head=False):
    data = lookup(path)
    if data is not None:
        return data
    if head:
        with path.open('rb') as source:
            return source.read(161)
    return path.read_bytes()


def blob_id(data, length):
    algorithm = {40: 'sha1', 64: 'sha256'}[length]
    return hashlib.new(algorithm, b'blob %d\0' % len(data) + data).hexdigest().encode()


def exact_moves(old, new, removed, *, directory=None):
    """Bind each added row to a 100644 deletion in the same Git transition.

    removed maps basenames to (mode, full Git blob ID). Existing rows are
    immutable. The manifest itself receives its own exact SHA-256 receipt.
    """
    before = decode(old, directory=directory) if old is not None else {}
    after = decode(new, directory=directory)
    if not before.items() <= after.items():
        raise ValueError('Existing evidence manifest identities are immutable')
    added = after.keys() - before.keys()
    for name in added:
        mode, oid = removed.get(name, (None, None))
        if mode != b'100644' or blob_id(after[name], len(oid)) != oid:
            raise ValueError('Manifest requires an exact committed pointer move: ' + name)
    return added


def check_transition(before, after, changed):
    """Return only physical deletions already covered by exact manifest moves."""
    moved = set()
    indexes = {n for n in changed if is_manifest(n)}
    for name in changed:
        if eligible_path(name) and name in after.entries:
            index = name.rpartition('/')[0] + '/' + NAME
            if is_manifest(index) and index in after.entries:
                indexes.add(index)
    for index in indexes:
        if index not in after.entries or after.entries[index][0] != b'100644':
            raise ValueError('Missing or invalid evidence manifest: ' + index)
        directory = index.rpartition('/')[0]
        prefix = directory + '/'
        data = after.raw(index)
        rows = decode(data, directory=directory)
        removed = {}
        for name in rows:
            path = prefix + name
            if path in after.entries:
                raise ValueError('Physical file shadows evidence manifest: ' + path)
            if path in changed and path in before.entries:
                removed[name] = before.entries[path]
        if index in changed:
            old = before.raw(index) if index in before.entries else None
            moved.update(prefix + n for n in exact_moves(old, data, removed, directory=directory))
    return moved
