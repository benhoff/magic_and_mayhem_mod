"""Copy-on-Write reflink copy helpers and Btrfs zstd property helpers for staging/retention."""
import errno
import fcntl
import os
from pathlib import Path
import shutil
import subprocess

# Linux FICLONE ioctl (_IOW(0x94, 9, int))
FICLONE = 0x40049409
_FALLBACK_ERRNOS = {
    errno.EXDEV,
    errno.EOPNOTSUPP,
    errno.ENOTSUP,
    errno.ENOSYS,
    errno.EINVAL,
    errno.EPERM,
    errno.EACCES,
    errno.EISDIR,
    errno.EBADF,
}


def reflink_copy(src, dst, *, follow_symlinks=True):
    """Copy src to dst using a CoW reflink when supported, falling back to shutil.copy2."""
    src_path = Path(src)
    dst_path = Path(dst)
    if dst_path.is_dir():
        dst_path = dst_path / src_path.name
    if not follow_symlinks and src_path.is_symlink():
        if dst_path.exists() or dst_path.is_symlink():
            dst_path.unlink()
        os.symlink(os.readlink(src_path), dst_path)
        return str(dst_path)

    flags = os.O_RDONLY | (0 if follow_symlinks else os.O_NOFOLLOW)
    try:
        src_fd = os.open(src_path, flags)
    except OSError:
        return shutil.copy2(src_path, dst_path, follow_symlinks=follow_symlinks)
    try:
        dst_fd = os.open(dst_path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o666)
    except OSError:
        os.close(src_fd)
        return shutil.copy2(src_path, dst_path, follow_symlinks=follow_symlinks)

    cloned = False
    try:
        fcntl.ioctl(dst_fd, FICLONE, src_fd)
        cloned = True
    except OSError as exc:
        if exc.errno not in _FALLBACK_ERRNOS:
            raise
    finally:
        os.close(dst_fd)
        os.close(src_fd)

    if cloned:
        shutil.copystat(src_path, dst_path, follow_symlinks=follow_symlinks)
        return str(dst_path)
    return shutil.copy2(src_path, dst_path, follow_symlinks=follow_symlinks)


def reflink_copytree(src, dst, *, symlinks=True, ignore=None, dirs_exist_ok=False):
    """Recursive directory copy preferring CoW reflinks on every regular file."""
    return shutil.copytree(
        src, dst, symlinks=symlinks, ignore=ignore,
        copy_function=reflink_copy, dirs_exist_ok=dirs_exist_ok,
    )


def enable_zstd_compression(path):
    """Best-effort enable transparent Btrfs zstd compression on a directory or file.

    Returns True when Btrfs accepted the property, False on non-Btrfs or missing tool.
    """
    target = Path(path)
    if not target.exists() or shutil.which('btrfs') is None:
        return False
    res = subprocess.run(
        ['btrfs', 'property', 'set', str(target), 'compression', 'zstd'],
        capture_output=True, text=True,
    )
    return res.returncode == 0
