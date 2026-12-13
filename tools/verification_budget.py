"""A repository-wide bound on concurrently executing snapshot workers."""
from contextlib import contextmanager
from contextvars import ContextVar
import fcntl
import os
from pathlib import Path
import subprocess
import time

DIRECTORY = 'MM_VERIFICATION_DIRECTORY'
_current = ContextVar('verification_budget', default=None)
LIMIT = 4
GIB = 1024 ** 3


def memory_budget():
    """Return host headroom, further restricted by visible cgroup v2 limits."""
    try:
        rows = Path('/proc/meminfo').read_text().splitlines()
        info = {line.split(':')[0]: int(line.split()[1]) * 1024 for line in rows}
        total, available = info['MemTotal'], info['MemAvailable']
    except (OSError, KeyError, IndexError, ValueError):
        return None
    root = Path('/sys/fs/cgroup')
    try:
        relative = next(line[3:] for line in Path('/proc/self/cgroup').read_text().splitlines()
                        if line.startswith('0::'))
        current = root / relative.lstrip('/')
        if '..' in current.parts:
            current = root
    except (StopIteration, OSError):
        current = root
    while current.is_relative_to(root):
        try:
            limit = int((current/'memory.max').read_text())
            used = int((current/'memory.current').read_text())
            total = min(total, limit)
            available = min(available, max(0, limit - used))
        except (OSError, ValueError):
            pass
        current = current.parent
    return total, available


def snapshot_limit():
    # A large check peaked above 3 GiB, and a parent finish process can
    # retain another GiB. Allow one job to progress even on a small machine.
    budget = memory_budget()
    if budget is None:
        return 1
    total, available = budget
    return max(1, min(LIMIT, (total - 2 * GIB) // (5 * GIB),
                      (available - 2 * GIB) // (5 * GIB)))


def directory(root):
    if os.environ.get(DIRECTORY):
        return Path(os.environ[DIRECTORY]).resolve()
    result = subprocess.run(['git', '-C', str(root), 'rev-parse', '--git-common-dir'],
                            capture_output=True, text=True)
    if result.returncode == 0:
        common = Path(result.stdout.strip())
        return ((common if common.is_absolute() else Path(root)/common).resolve()
                / 'mm-verification-slots')
    return Path(root).resolve()/'working/coverage/verification-slots'


@contextmanager
def workers(root, requested=1, *, snapshot=False):
    """Wait for one slot, then borrow available extras without holding a queue.

    A nested prefetch borrows additional slots around its thread pool. The outer
    snapshot keeps one slot for sequential audit work. Kernel locks release on
    cancellation/process exit; no stale PID records or cached decisions exist.
    """
    if type(requested) is not int or not 1 <= requested <= LIMIT:
        raise ValueError('Verification worker request must be from one to four')
    path = directory(root)
    if 'original' in path.parts:
        raise ValueError('Verification slots must not use original inputs')
    path.mkdir(parents=True, exist_ok=True)
    parent = _current.get()
    held = parent[1] if parent and parent[0] == path else 0
    if held >= requested:
        yield requested
        return
    acquired = []
    token = None
    try:
        while True:
            # Count actual locked slots, including older clients and holes
            # left by exiting jobs. Probes never wait with a partial set.
            ceiling = snapshot_limit() if snapshot and not held else LIMIT
            for index in range(LIMIT):
                fd = os.open(path/str(index), os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
                try:
                    fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                except BlockingIOError:
                    os.close(fd)
                    continue
                except BaseException:
                    os.close(fd)
                    raise
                acquired.append(fd)
                if ceiling == LIMIT and held + len(acquired) >= requested:
                    break
            if ceiling < LIMIT:
                busy = LIMIT - len(acquired)
                keep = min(requested, max(0, ceiling - busy))
                while len(acquired) > keep:
                    os.close(acquired.pop())
            if held or acquired:
                break
            time.sleep(0.5 if snapshot else 0.05)
        count = held + len(acquired)
        token = _current.set((path, count))
        yield min(requested, count)
    finally:
        if token is not None:
            _current.reset(token)
        for fd in acquired:
            os.close(fd)
