"""Rewrite only a disposable private copy of a stopped, reviewed SQLite store."""
from contextlib import closing
import json
import os
from pathlib import Path
import shutil
import sqlite3
import subprocess
import tempfile

from compact_snapshot_activity import busy
from coverage_evidence import Store, digest_file
from evidence_objects import Sink


def stamp(source):
    st = source.lstat()
    return st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns, st.st_nlink


def stopped(source, main, *, allow_pinned=False):
    if (not source.is_relative_to(main/'working') or source.resolve() != source
            or not source.is_file() or source.stat().st_nlink != 1
            or source.stat().st_uid != os.geteuid()
            or len(source.stem) == 64 or 'worktrees' in source.relative_to(main).parts
            or (not allow_pinned and any((p/'.retain').exists() or (p/'.retain').is_symlink()
                   for p in source.parents if p.is_relative_to(main)))):
        raise ValueError('Require an owned, unpinned plain pending store')
    if busy(source) or any(os.path.lexists(str(source) + s) for s in ('-wal', '-shm', '-journal')):
        raise ValueError('Store is active or has sidecars')


def inventory(db):
    schema = list(db.execute("SELECT type,name,sql FROM sqlite_master WHERE sql IS NOT NULL ORDER BY name"))
    tables = {name for kind, name, _ in schema if kind == 'table'}
    triggers = {name for kind, name, _ in schema if kind == 'trigger'}
    if (tables != {'metadata', 'objects', 'versions', 'chunks'}
            or triggers != {'objects_no_update', 'objects_no_delete', 'chunks_no_update', 'chunks_no_delete'}
            or any(kind == 'view' for kind, _, _ in schema)):
        raise ValueError('Unknown or shared schema')
    return (schema, dict(db.execute('SELECT key,value FROM metadata')),
            dict((s, (n, b)) for s, n, b in db.execute('SELECT sha256,size,git_blob FROM objects')),
            set(db.execute('SELECT git_blob,path,sha256 FROM versions')))


def rewrite(target, selected, compact):
    """Only called on the unpublished staging file, never on the live database."""
    with closing(sqlite3.connect(target)) as db:
        schema, _, _, _ = inventory(db)
        db.execute('PRAGMA foreign_keys=ON')
        db.execute('PRAGMA secure_delete=ON')
        for sha in selected:
            # Bound rollback space to a single object. Reinstall the exact
            # immutable schema inside each transaction on the private copy.
            with db:
                db.execute('BEGIN IMMEDIATE')
                db.execute('DROP TRIGGER chunks_no_delete')
                db.execute('DROP TRIGGER objects_no_delete')
                for table in ('versions', 'chunks', 'objects'):
                    db.execute('DELETE FROM ' + table + ' WHERE sha256=?', (sha,))
                for kind, name, sql in schema:
                    if kind == 'trigger' and name.endswith('_no_delete'):
                        db.execute(sql)
        if compact:
            db.execute('VACUUM')
    if not compact:
        # Only zero runs become holes. SQLite's freelist remains reusable.
        subprocess.run(['fallocate', '--dig-holes', str(target)], check=True)


def retire_store(source, main, rows, execute, recheck, *, allow_pinned=False):
    stopped(source, main, allow_pinned=allow_pinned)
    start = stamp(source)
    st = source.stat()
    with closing(Store(source, readonly=True)) as store:
        schema, metadata, objects, versions = inventory(store.db)
        selected = objects.keys() & rows.keys()
        result = dict(source=str(source), selected=len(selected), deletion_performed=False)
        if not selected:
            return result
        for sha in selected:
            expected_size = rows[sha]['size'] if isinstance(rows[sha], dict) else rows[sha]
            if objects[sha][0] != expected_size:
                raise ValueError('Reviewed size differs')
            store.copy(sha, expected_size, Sink())
        if not execute:
            return result
        compressed = sum(store.db.execute('SELECT sum(length(payload)) FROM chunks WHERE sha256=?',
                                          (sha,)).fetchone()[0] or 0 for sha in selected)
    budget = main/'working/storage-policy-local.json'
    reserve = json.loads(budget.read_bytes())['minimum_free_gib'] * 2**30 if budget.exists() else 0
    compact = st.st_size <= 32 * 2**20
    required = (3 * st.st_size if compact else compressed) + 64 * 2**20
    if shutil.disk_usage(source).free < reserve + required:
        raise ValueError('Insufficient headroom above storage reserve')
    original = digest_file(source)
    with tempfile.TemporaryDirectory(prefix='index-expiry-', dir=source.parent) as stage:
        target = Path(stage)/source.name
        if compact:
            shutil.copyfile(source, target)
        else:
            subprocess.run(['cp', '--reflink=always', '--', str(source), str(target)], check=True)
        if digest_file(target) != original:
            raise ValueError('Unstable input copy')
        rewrite(target, selected, compact)
        with closing(Store(target, readonly=True)) as survivor:
            remaining = {s: value for s, value in objects.items() if s not in selected}
            bindings = {v for v in versions if v[2] not in selected}
            if inventory(survivor.db) != (schema, metadata, remaining, bindings):
                raise ValueError('Surviving store metadata differs')
            survivor.verify()
        os.chmod(target, st.st_mode & 0o777)
        with target.open('rb') as stream:
            os.fsync(stream.fileno())
        result.update(before_sha256=original, after_sha256=digest_file(target), retired=sorted(selected),
                      before_blocks_bytes=st.st_blocks*512, after_blocks_bytes=target.stat().st_blocks*512)
        if shutil.disk_usage(source).free < reserve:
            raise ValueError('Free space dropped below reserve')
        recheck()
        # Exclude SQLite writers across the final identity and inactivity check.
        with closing(sqlite3.connect(source.as_uri()+'?mode=rw', uri=True, timeout=0)) as lock:
            lock.execute('BEGIN EXCLUSIVE')
            stopped(source, main, allow_pinned=allow_pinned)
            if stamp(source) != start or digest_file(source) != original:
                raise ValueError('Store changed during expiry')
            stopped(source, main, allow_pinned=allow_pinned)
            recheck()
            os.replace(target, source)
        fd = os.open(source.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
    result.update(deletion_performed=True, released_blocks_bytes=st.st_blocks*512-source.stat().st_blocks*512)
    return result
