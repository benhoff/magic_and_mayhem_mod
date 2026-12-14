"""Lossless, byte-verified path relocation aliases for historical coverage paths.

Allows historical files under `tools/` and `tests/` to move into archive or
subsystem directories without mutating immutable evidence records or rewriting
thousands of register links.

Invariants:
- Existing aliases are immutable.
- Every newly added `old -> new` entry must correspond to an exact byte- and
  mode-identical move (deleted at `old`, added at `new`) in the same Git
  transition.
- A physical file at an aliased `old` path is rejected as shadowing.
- Any subsequent edit or deletion at `new` maps back to `old` so all pinned
  behaviors and evidence records are still flagged as affected/stale.
"""
from functools import lru_cache
import json
import os
from pathlib import Path

ALIASES = 'research/runtime/coverage/path-aliases.json'
SCHEMA = 1
ALLOWED_PREFIXES = ('tools/', 'tests/')
SCOPE = (
    'Exact byte-preserving file relocations for historical coverage paths; '
    'grants no new validation or status promotion.'
)


def _valid_path(value):
    if not isinstance(value, str) or not value:
        return False
    p = Path(value)
    if p.is_absolute() or '..' in p.parts or '\\' in value:
        return False
    if os.path.normpath(value) != value:
        return False
    return value.startswith(ALLOWED_PREFIXES)


def decode(data):
    doc = json.loads(data)
    if not isinstance(doc, dict) or doc.get('schema') != SCHEMA:
        raise ValueError('Unsupported path-aliases schema')
    aliases = doc.get('aliases')
    if not isinstance(aliases, dict):
        raise ValueError('Invalid path-aliases map')
    targets = set()
    for old_path, new_path in aliases.items():
        if not _valid_path(old_path) or not _valid_path(new_path) or old_path == new_path:
            raise ValueError(f'Invalid path alias: {old_path!r} -> {new_path!r}')
        if new_path in targets:
            raise ValueError('Duplicate path alias target: ' + new_path)
        targets.add(new_path)
    if set(aliases) & targets:
        raise ValueError('Chained path aliases are disallowed')
    return dict(aliases)


def encode(aliases):
    ordered = {k: aliases[k] for k in sorted(aliases)}
    data = (json.dumps({'schema': SCHEMA, 'scope': SCOPE, 'aliases': ordered}, indent=2) + '\n').encode()
    if decode(data) != ordered:
        raise ValueError('Path-aliases round trip failed')
    return data


def _stamp(path):
    s = path.stat()
    return s.st_dev, s.st_ino, s.st_size, s.st_mtime_ns, s.st_ctime_ns


@lru_cache(maxsize=16)
def _load_cached(path, observed):
    data = path.read_bytes()
    if _stamp(path) != observed:
        raise ValueError('Path aliases changed during read: ' + str(path))
    return decode(data)


def load(root):
    root = Path(root).resolve()
    target = root / ALIASES
    if target.is_symlink():
        raise ValueError('Unsafe path aliases file: ' + str(target))
    if not target.is_file():
        return {}
    return _load_cached(target, _stamp(target))


def resolve(root, rel_path):
    aliases = load(root)
    target = aliases.get(rel_path)
    if target is None:
        return None
    old_abs = Path(root).resolve() / rel_path
    if old_abs.exists() or old_abs.is_symlink():
        raise ValueError('Physical file shadows path alias: ' + rel_path)
    return target


def exact_moves(old_data, new_data, removed, added):
    """Verify every newly added alias against exact Git (mode, oid) deletion/addition."""
    before = decode(old_data) if old_data is not None else {}
    after = decode(new_data)
    if not before.items() <= after.items():
        raise ValueError('Existing path aliases are immutable')
    moved = set()
    for old_path in after.keys() - before.keys():
        new_path = after[old_path]
        old_entry = removed.get(old_path)
        new_entry = added.get(new_path)
        if old_entry is None or new_entry is None or old_entry != new_entry:
            raise ValueError(f'Path alias requires exact byte-identical move: {old_path} -> {new_path}')
        moved.add(old_path)
        moved.add(new_path)
    return moved


def _entry_identity(view, path):
    mode, oid = view.entries[path]
    if oid is not None:
        return mode, oid
    # Working-tree view before staging: verify exact mode and content bytes.
    actual_mode = b'100755' if (view.root / path).stat().st_mode & 0o111 else b'100644'
    return actual_mode, view.raw(path)


def check_transition(before, after, changed):
    """Return (moved_paths, reverse_affected_old_paths) for verified path aliases."""
    if ALIASES not in after.entries:
        if ALIASES in before.entries:
            raise ValueError('Path aliases file cannot be removed')
        return set(), set()
    if after.entries[ALIASES][0] != b'100644':
        raise ValueError('Invalid path aliases mode: ' + ALIASES)
    new_data = after.raw(ALIASES)
    after_aliases = decode(new_data)
    for old_path, new_path in after_aliases.items():
        if old_path in after.entries:
            raise ValueError('Physical file shadows path alias: ' + old_path)
        if new_path not in after.entries:
            raise ValueError('Missing path alias target: ' + new_path)
    moved = set()
    if ALIASES in changed:
        old_data = before.raw(ALIASES) if ALIASES in before.entries else None
        before_aliases = decode(old_data) if old_data is not None else {}
        if not before_aliases.items() <= after_aliases.items():
            raise ValueError('Existing path aliases are immutable')
        for old_path in after_aliases.keys() - before_aliases.keys():
            new_path = after_aliases[old_path]
            if (old_path not in changed or new_path not in changed
                    or old_path not in before.entries or old_path in after.entries
                    or new_path in before.entries or new_path not in after.entries):
                raise ValueError(f'Path alias requires exact move in transition: {old_path} -> {new_path}')
            old_mode, old_oid = before.entries[old_path]
            new_mode, new_oid = after.entries[new_path]
            if old_oid is not None and new_oid is not None:
                same = (old_mode, old_oid) == (new_mode, new_oid)
            else:
                b_mode = b'100755' if (not before.revision and not before.staged and (before.root / old_path).stat().st_mode & 0o111) else old_mode
                a_mode = b'100755' if (not after.revision and not after.staged and (after.root / new_path).stat().st_mode & 0o111) else new_mode
                same = b_mode == a_mode and before.raw(old_path) == after.raw(new_path)
            if not same:
                raise ValueError(f'Path alias requires exact byte-identical move: {old_path} -> {new_path}')
            moved.add(old_path)
            moved.add(new_path)
    reverse = {new_path: old_path for old_path, new_path in after_aliases.items()}
    reverse_affected = {reverse[p] for p in (changed - moved) if p in reverse}
    return moved, reverse_affected
