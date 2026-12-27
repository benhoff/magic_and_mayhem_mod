#!/usr/bin/env python3
"""Serialize landing a task worktree branch onto master with an OS flock.

Designed for 4-8+ concurrent agents working in linked Git worktrees:
  1. Acquires an exclusive flock on <git-common-dir>/land-branch.lock
     (auto-released by the OS on exit or crash -- no stale lock files).
  2. Verifies the task worktree and main checkout have no uncommitted tracked
     changes.
  3. If master advanced while the agent worked, rebases the task branch onto
     master (aborting cleanly on conflict so the agent can resolve it) and
     optionally re-runs --test-cmd against the rebased tree.
  4. Fast-forwards master in the main checkout (`git merge --ff-only`).
  5. Optionally cleans working/build, removes the linked worktree, and deletes
     the merged branch (`--clean-build --retire`).
"""

from __future__ import annotations

import argparse
import fcntl
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time


def run_git(cwd: Path, *args: str, check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        ["git", "-C", str(cwd), *args],
        text=True,
        capture_output=True,
        check=check,
    )


def find_main_worktree(repo: Path) -> Path:
    out = run_git(repo, "worktree", "list", "--porcelain").stdout
    current: Path | None = None
    first: Path | None = None
    for line in out.splitlines():
        if line.startswith("worktree "):
            current = Path(line[len("worktree "):]).resolve()
            if first is None:
                first = current
        elif line == "branch refs/heads/master" and current is not None:
            return current
    if first is None:
        raise RuntimeError("Could not locate main worktree")
    return first


def is_tracked_dirty(repo: Path) -> list[str]:
    out = run_git(repo, "status", "--porcelain", "--untracked-files=no").stdout
    return [line for line in out.splitlines() if line.strip()]


def is_ancestor(repo: Path, ancestor: str, descendant: str) -> bool:
    proc = run_git(repo, "merge-base", "--is-ancestor", ancestor, descendant, check=False)
    return proc.returncode == 0


def acquire_lock(lock_path: Path, timeout_seconds: float) -> object:
    lock_path.parent.mkdir(parents=True, exist_ok=True)
    handle = lock_path.open("a+")
    deadline = time.monotonic() + timeout_seconds
    while True:
        try:
            fcntl.flock(handle.fileno(), fcntl.LOCK_EX | fcntl.LOCK_NB)
            return handle
        except BlockingIOError:
            if time.monotonic() >= deadline:
                handle.close()
                raise TimeoutError(
                    f"Timed out after {timeout_seconds:.0f}s waiting for {lock_path}"
                )
            time.sleep(0.1)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--root",
        type=Path,
        default=Path.cwd(),
        help="Task worktree directory to land (default: current directory)",
    )
    parser.add_argument(
        "--target",
        default="master",
        help="Target branch to fast-forward (default: master)",
    )
    parser.add_argument(
        "--test-cmd",
        default="",
        help="Shell command to run inside --root after a rebase (or always with --always-test)",
    )
    parser.add_argument(
        "--always-test",
        action="store_true",
        help="Run --test-cmd even when no rebase onto master was needed",
    )
    parser.add_argument(
        "--offline-regression",
        action="store_true",
        default=os.environ.get("MNM_LAND_OFFLINE_REGRESSION", "").strip().lower() in ("1", "true", "yes"),
        help="Run tools/verify-pe32-offline-regression.py after rebase (or always with --always-test)",
    )
    parser.add_argument(
        "--dump-bin",
        type=Path,
        default=None,
        help="Optional native-pe32-parity-dump binary path for --offline-regression",
    )
    parser.add_argument(
        "--clean-build",
        action="store_true",
        help="Remove <root>/working/build after landing (before --retire)",
    )
    parser.add_argument(
        "--retire",
        action="store_true",
        help="Remove the linked worktree (without --force) and delete the merged branch",
    )
    parser.add_argument(
        "--timeout",
        type=float,
        default=600.0,
        help="Seconds to wait for the landing lock (default: 600)",
    )
    args = parser.parse_args()

    wt = args.root.resolve()
    if not wt.is_dir():
        print(f"Worktree path does not exist: {wt}", file=sys.stderr)
        return 2

    common_dir = Path(run_git(wt, "rev-parse", "--path-format=absolute", "--git-common-dir").stdout.strip())
    main_root = find_main_worktree(wt)
    branch = run_git(wt, "branch", "--show-current").stdout.strip()
    if not branch:
        print("Task worktree is in detached HEAD state; check out a task branch first.", file=sys.stderr)
        return 2
    if branch == args.target:
        print(f"Refusing to land target branch '{args.target}' onto itself.", file=sys.stderr)
        return 2
    if wt == main_root:
        print("Refusing to land from the main checkout; run from a linked task worktree.", file=sys.stderr)
        return 2

    dirty = is_tracked_dirty(wt)
    if dirty:
        print("Task worktree has uncommitted tracked changes:\n" + "\n".join(dirty), file=sys.stderr)
        return 2

    lock_path = common_dir / "land-branch.lock"
    wait_start = time.monotonic()
    try:
        lock_handle = acquire_lock(lock_path, args.timeout)
    except TimeoutError as exc:
        print(str(exc), file=sys.stderr)
        return 1
    wait_seconds = round(time.monotonic() - wait_start, 3)

    try:
        main_branch = run_git(main_root, "branch", "--show-current").stdout.strip()
        if main_branch != args.target:
            print(
                f"Main checkout {main_root} is on '{main_branch}', expected '{args.target}'.",
                file=sys.stderr,
            )
            return 1

        main_dirty = is_tracked_dirty(main_root)
        if main_dirty:
            print(
                f"Main checkout {main_root} has uncommitted tracked changes:\n" + "\n".join(main_dirty),
                file=sys.stderr,
            )
            return 1

        target_before = run_git(main_root, "rev-parse", args.target).stdout.strip()
        head_before = run_git(wt, "rev-parse", "HEAD").stdout.strip()

        if is_ancestor(wt, head_before, target_before):
            result = {
                "status": "already_landed",
                "branch": branch,
                "commit": head_before,
                "master": target_before,
                "lock_wait_s": wait_seconds,
            }
        else:
            rebased = False
            if not is_ancestor(wt, target_before, head_before):
                rb = run_git(wt, "rebase", args.target, check=False)
                if rb.returncode != 0:
                    conflicts = run_git(wt, "diff", "--name-only", "--diff-filter=U", check=False).stdout.strip()
                    run_git(wt, "rebase", "--abort", check=False)
                    print(
                        f"Rebase of '{branch}' onto '{args.target}' ({target_before[:9]}) conflicted.\n"
                        f"Conflicting files:\n{conflicts or '(see stderr)'}\n"
                        f"Rebase was aborted cleanly. Resolve via `git rebase {args.target}` and re-run.",
                        file=sys.stderr,
                    )
                    if rb.stderr.strip():
                        print(rb.stderr.strip(), file=sys.stderr)
                    return 3
                rebased = True

            head_after = run_git(wt, "rev-parse", "HEAD").stdout.strip()

            if args.test_cmd and (rebased or args.always_test):
                test_proc = subprocess.run(
                    args.test_cmd,
                    shell=True,
                    cwd=str(wt),
                )
                if test_proc.returncode != 0:
                    print(
                        f"Post-rebase check failed (exit {test_proc.returncode}); "
                        f"'{args.target}' was NOT updated.",
                        file=sys.stderr,
                    )
                    return 4

            offline_reg_ran = False
            if args.offline_regression and (rebased or args.always_test):
                reg_script = wt / "tools" / "verify-pe32-offline-regression.py"
                reg_cmd = [sys.executable, "-B", str(reg_script)]
                if args.dump_bin is not None:
                    reg_cmd.extend(["--dump-bin", str(args.dump_bin)])
                reg_proc = subprocess.run(reg_cmd, cwd=str(wt))
                if reg_proc.returncode != 0:
                    print(
                        f"Offline PE32 Wine-trace regression gate failed (exit {reg_proc.returncode}); "
                        f"'{args.target}' was NOT updated.",
                        file=sys.stderr,
                    )
                    return 4
                offline_reg_ran = True

            ff = run_git(main_root, "merge", "--ff-only", head_after, check=False)
            if ff.returncode != 0:
                print(
                    f"Fast-forward merge of {head_after[:9]} into '{args.target}' failed:\n{ff.stderr}",
                    file=sys.stderr,
                )
                return 1

            target_after = run_git(main_root, "rev-parse", args.target).stdout.strip()
            result = {
                "status": "landed",
                "branch": branch,
                "rebased": rebased,
                "offline_regression": offline_reg_ran,
                "commit": head_after,
                "master_before": target_before,
                "master_after": target_after,
                "lock_wait_s": wait_seconds,
            }

        if args.clean_build:
            build_dir = wt / "working" / "build"
            if build_dir.is_dir():
                shutil.rmtree(build_dir)
                result["cleaned_build"] = True

        if args.retire:
            os.chdir(main_root)
            rm_wt = run_git(main_root, "worktree", "remove", str(wt), check=False)
            if rm_wt.returncode != 0:
                result["retired"] = False
                result["retire_note"] = rm_wt.stderr.strip() or "worktree has untracked files; left intact"
            else:
                result["retired"] = True
                rm_br = run_git(main_root, "branch", "-d", branch, check=False)
                result["branch_deleted"] = rm_br.returncode == 0

        print(json.dumps(result, indent=2))
        return 0
    finally:
        fcntl.flock(lock_handle.fileno(), fcntl.LOCK_UN)
        lock_handle.close()


if __name__ == "__main__":
    raise SystemExit(main())
