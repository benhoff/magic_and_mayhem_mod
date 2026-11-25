"""Own original-format saves across disposable native-menu installations.

The original engine serializes only into its isolated game/Save directory.
This store seeds once from the initial installation and becomes authoritative
for subsequent native sessions. Each exit merges only actual changes against
that session's baseline under a lock; conflicting external edits are preserved.
It does not decode, validate compatibility, or replace original serialization.
"""
from contextlib import contextmanager
import fcntl
import hashlib
import json
import os
import re
from pathlib import Path
import tempfile

BUILD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
MAX_FILES = 100
MAX_BYTES = 256 * 1024 * 1024
MAX_CACHE_BYTES = 512 * 1024 * 1024
MAX_AUX_FILES = 6000

def _name(name):
    if not name.lower().endswith('.sav') or len(name) > 255 or any(ord(c)<32 or c in '/\\:"<>|?*' for c in name):
        raise ValueError('Unsupported save filename: '+repr(name))
    return name

def _member(name):
    """Only original saves, bound history/travel companions and private snapshots."""
    if '/' not in name:
        if name.lower().endswith(('.sav.mnm','.sav.mnt')):
            _name(name[:-4])
            return name
        return _name(name)
    if not re.fullmatch(r'__mnm_campaign/[0-9a-f]{64}/(?:[ABC]-(?:[1-9]|1[0-9])|T-[0-9a-f]{64})\.sav', name):
        raise ValueError('Unsupported replay cache path: '+repr(name))
    return name


def _limits(files, size):
    if sum('/' not in n and n.lower().endswith('.sav') for n in files)>MAX_FILES:
        raise ValueError('Too many saves for original menu enumeration')
    auxiliary=[n for n in files if '/' in n or n.lower().endswith(('.sav.mnm','.sav.mnt'))]
    if len(auxiliary)>MAX_AUX_FILES or sum(size(n) for n in auxiliary)>MAX_CACHE_BYTES:
        raise ValueError('Campaign history/cache exceeds bounded storage policy')
    if len({n.casefold() for n in files})!=len(files):
        raise ValueError('Case-conflicting save names')


def _files(directory):
    if directory.is_symlink(): raise ValueError('Save directory is a symlink')
    files = {}
    if not directory.exists(): return files
    candidates=[]
    for p in directory.iterdir():
        if p.suffix.lower()=='.sav': candidates.append(p)
        elif p.name.lower().endswith(('.sav.mnm','.sav.mnt')):
            # Original Delete removes the save. Its orphan companion is no
            # longer part of the timeline and must disappear from the store.
            if (directory/p.name[:-4]).exists(): candidates.append(p)
        elif p.name=='__mnm_campaign':
            if p.is_symlink() or not p.is_dir(): raise ValueError('Replay cache is redirected')
            for profile in p.iterdir():
                if profile.is_symlink() or not profile.is_dir() or not re.fullmatch('[0-9a-f]{64}',profile.name):
                    raise ValueError('Invalid replay profile directory')
                candidates.extend(profile.iterdir())
    sizes={}
    for p in candidates:
        name=_member(p.relative_to(directory).as_posix())
        if p.is_symlink() or not p.is_file(): raise ValueError('Save is not a regular owned file: '+str(p))
        size = p.stat().st_size
        if not 0 < size <= MAX_BYTES: raise ValueError('Save file size is outside the bounded store policy: '+name)
        sizes[name]=size
        files[name] = hashlib.sha256(p.read_bytes()).hexdigest()
        _limits(files,sizes.__getitem__)
    return files

def _atomic(path, data, *, mtime_ns=None):
    path.parent.mkdir(parents=True,exist_ok=True)
    for parent in path.parents:
        if parent.is_symlink(): raise ValueError('Save parent is a symlink')
    fd, temporary = tempfile.mkstemp(prefix='.save-store-', dir=path.parent)
    try:
        with os.fdopen(fd, 'wb') as out:
            out.write(data); out.flush()
            if mtime_ns is not None:
                os.utime(out.fileno(),ns=(os.fstat(out.fileno()).st_atime_ns,mtime_ns))
            os.fsync(out.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary): os.unlink(temporary)

def _copy(source, destination):
    # Staging is not a new save. Keep the original file's modification time so
    # Save/Load details remain meaningful across disposable installations.
    _atomic(destination,source.read_bytes(),mtime_ns=source.stat().st_mtime_ns)

@contextmanager
def _lock(store):
    if store.is_symlink(): raise ValueError('Save store is a symlink')
    store.mkdir(parents=True, exist_ok=True)
    lock=store/'.lock'
    if lock.is_symlink(): raise ValueError('Save store lock is a symlink')
    with lock.open('a+b') as held:
        fcntl.flock(held.fileno(),fcntl.LOCK_EX)
        yield

def stage(game, store):
    """Initialize/seed once, then copy only the authoritative store into a session."""
    game,store=Path(game),Path(store)
    target=game/'Save'
    if target.is_symlink(): raise ValueError('Staged Save directory is a symlink')
    target.mkdir(parents=True,exist_ok=True)
    if target.resolve()==store.resolve(): raise ValueError('Staged saves alias the persistent store')
    with _lock(store):
        metadata=store/'store.json'
        if metadata.is_symlink(): raise ValueError('Save metadata is a symlink')
        if not metadata.exists():
            initial=_files(target)
            if _files(store): raise ValueError('Uninitialized nonempty store; preserve files for explicit import')
            for name in initial: _copy(target/name,store/name)
            _atomic(metadata,(json.dumps({'schema':1,'build':BUILD,'initial_files':initial},indent=2)+'\n').encode())
            _atomic(store/'.retain',b'Native menu user saves; preserve until explicit user cleanup.\n')
        config=json.loads(metadata.read_text())
        if config.get('schema')!=1 or config.get('build')!=BUILD: raise ValueError('Save store belongs to another schema/build')
        files=_files(store)
        for name in _files(target):
            if name not in files: (target/name).unlink()
        for name in files: _copy(store/name,target/name)
        return {'schema':1,'build':BUILD,'store':str(store.resolve()),'game':str(game.resolve()),'baseline':files}

def commit(state, *, preserve_missing=False):
    """Merge a completed session without replacing concurrent store changes."""
    if state.get('schema')!=1 or state.get('build')!=BUILD: raise ValueError('Invalid save session baseline')
    store=Path(state['store']);target=Path(state['game'])/'Save';baseline=state['baseline']
    for name in baseline:_member(name)
    final=_files(target)
    changed={n for n in set(baseline)|set(final) if baseline.get(n)!=final.get(n)}
    if preserve_missing:
        # An interrupted writer must never turn a missing file into a deletion
        # of the last persistent copy. Clean Quit retains explicit deletions.
        changed.intersection_update(final)
    with _lock(store):
        current=_files(store)
        conflicts=[n for n in changed if current.get(n) not in (baseline.get(n),final.get(n))]
        if conflicts: raise ValueError('Concurrent save changes preserved; session files retained at '+str(target)+': '+', '.join(sorted(conflicts)))
        # Validate the complete merge and case namespace before changing any file.
        merged={**current,**{n:final[n] for n in changed if n in final}}
        for n in changed:
            if n not in final: merged.pop(n,None)
        _limits(merged,lambda n:((target if n in final else store)/n).stat().st_size)
        for name in sorted(changed):
            if name in final: _copy(target/name,store/name)
            elif (store/name).exists(): (store/name).unlink()
        fd=os.open(store,os.O_RDONLY|os.O_DIRECTORY)
        try: os.fsync(fd)
        finally: os.close(fd)
    return {'changed':sorted(changed),'files':merged,'scope':'Atomic per-file copying and locked conflict checks; not a multi-file crash transaction or original serializer/durability equivalence'}


def recover_session(session, root):
    """Copy stopped-session saves before a host starts another installation.

    The caller must first stop and wait for its launcher and Wine prefix. This
    function deliberately cannot infer process ownership from a stale manifest.
    """
    session, root = Path(session).resolve(), Path(root).resolve()
    if not session.is_relative_to(root/'working'):
        raise ValueError('Save recovery session must be owned under working/')
    state = json.loads((session/'manifest.json').read_bytes()).get('save_store')
    if state is None:
        return {'changed': [], 'scope': 'Session has no persistent save store'}
    if Path(state['game']).resolve() != session/'game':
        raise ValueError('Save recovery game differs from the stopped session')
    if not Path(state['store']).resolve().is_relative_to(root/'working'):
        raise ValueError('Save recovery store must be owned under working/')
    return commit(state, preserve_missing=True)


if __name__ == '__main__':
    import argparse
    import sys
    parser = argparse.ArgumentParser(description='Recover saves after the owning launcher and Wine have stopped.')
    parser.add_argument('--stopped-session', required=True, type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(recover_session(args.stopped_session, Path(__file__).resolve().parents[1])))
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.exit(1, 'Session saves retained; synchronization failed: '+str(error)+'\n')
