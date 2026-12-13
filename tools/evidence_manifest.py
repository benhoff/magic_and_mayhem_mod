"""Lossless directory indexes for historical SQLite binary pointers.

Manifests are versioned source metadata. Each row represents one ordinary
pointer in the same directory. Only previously committed, byte-identical
pointers can move into this representation.
"""
from functools import lru_cache
import hashlib
from pathlib import Path
import re

NAME = 'evidence.manifest'
HEADER = b'magic-and-mayhem-manifest-v1\n'
ROW = re.compile(rb'([0-9a-f]{64}) (0|[1-9][0-9]{0,18}) ([A-Za-z0-9_.+-]+\.bin)\n')
LIMIT = 32 * 1024 * 1024


def is_manifest(name):
    return name.startswith('research/runtime/') and name.endswith('/' + NAME)


def decode(data):
    from coverage_evidence import MAGIC
    if len(data) > LIMIT or not data.startswith(HEADER) or len(data) == len(HEADER):
        raise ValueError('Invalid evidence manifest header or size')
    entries = {}
    last = ''
    for row in data[len(HEADER):].splitlines(keepends=True):
        match = ROW.fullmatch(row)
        if not match:
            raise ValueError('Invalid evidence manifest row')
        sha, size, filename = match.groups()
        name = filename.decode('ascii')
        if name <= last or len(filename) > 255:
            raise ValueError('Duplicate, unsorted or oversized manifest name: ' + name)
        entries[name] = MAGIC + sha + b' ' + size + b'\n'
        last = name
    return entries


def encode(entries):
    from coverage_evidence import MAGIC
    data = HEADER + b''.join(entries[name][len(MAGIC):-1] + b' ' + name.encode('ascii') + b'\n'
                             for name in sorted(entries))
    if decode(data) != entries:
        raise ValueError('Manifest pointer round trip failed')
    return data


def location(path):
    if path.suffix != '.bin':
        return None
    index = path.with_name(NAME)
    if index.is_symlink():
        raise ValueError('Unsafe evidence manifest: ' + str(index))
    if not index.is_file():
        return None
    if not any(p.name == 'runtime' and p.parent.name == 'research' for p in path.parents):
        return None
    return index


def stamp(path):
    s = path.stat()
    return s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns


@lru_cache(maxsize=8)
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


def exact_moves(old, new, removed):
    """Bind each added row to a 100644 deletion in the same Git transition.

    removed maps basenames to (mode, full Git blob ID). Existing rows are
    immutable. The manifest itself receives its own exact SHA-256 receipt.
    """
    before = decode(old) if old is not None else {}
    after = decode(new)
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
        if name.endswith('.bin') and name in after.entries:
            index = name.rpartition('/')[0] + '/' + NAME
            if is_manifest(index) and index in after.entries:
                indexes.add(index)
    for index in indexes:
        if index not in after.entries or after.entries[index][0] != b'100644':
            raise ValueError('Missing or invalid evidence manifest: ' + index)
        prefix = index.rpartition('/')[0] + '/'
        data = after.raw(index)
        rows = decode(data)
        removed = {}
        for name in rows:
            path = prefix + name
            if path in after.entries:
                raise ValueError('Physical file shadows evidence manifest: ' + path)
            if path in changed and path in before.entries:
                removed[name] = before.entries[path]
        if index in changed:
            old = before.raw(index) if index in before.entries else None
            moved.update(prefix + n for n in exact_moves(old, data, removed))
    return moved
