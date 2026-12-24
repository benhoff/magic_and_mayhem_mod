#!/usr/bin/env python3
"""Tests for tools/land-branch.py including 8-way concurrent worktree landing."""

from __future__ import annotations

from concurrent.futures import ThreadPoolExecutor
import json
from pathlib import Path
import subprocess
import sys
import tempfile


SCRIPT = Path(__file__).resolve().parents[1] / "tools" / "land-branch.py"


def git(cwd: Path, *args: str) -> str:
    proc = subprocess.run(
        ["git", "-C", str(cwd), *args],
        text=True,
        capture_output=True,
        check=True,
    )
    return proc.stdout.strip()


def init_repo(root: Path) -> Path:
    main = root / "repo"
    main.mkdir()
    git(main, "init", "-b", "master")
    git(main, "config", "user.name", "Test")
    git(main, "config", "user.email", "test@example.com")
    (main / "README.md").write_text("initial\n", encoding="utf-8")
    git(main, "add", "README.md")
    git(main, "commit", "-m", "initial")
    return main


def add_worktree(main: Path, wt_root: Path, name: str) -> Path:
    wt = wt_root / name
    git(main, "worktree", "add", "-b", f"task/{name}", str(wt), "master")
    return wt


def run_land(wt: Path, *extra: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, "-B", str(SCRIPT), "--root", str(wt), *extra],
        text=True,
        capture_output=True,
    )


def test_eight_parallel_agents() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        main = init_repo(root)
        wt_root = root / "worktrees"
        wt_root.mkdir()

        worktrees: list[tuple[int, Path]] = []
        for i in range(8):
            wt = add_worktree(main, wt_root, f"agent-{i}")
            (wt / f"agent_{i}.txt").write_text(f"payload-{i}\n", encoding="utf-8")
            (wt / "working" / "build").mkdir(parents=True, exist_ok=True)
            (wt / "working" / "build" / "dummy.o").write_text("obj", encoding="utf-8")
            git(wt, "add", f"agent_{i}.txt")
            git(wt, "commit", "-m", f"Add agent_{i}.txt")
            worktrees.append((i, wt))

        def land_one(item: tuple[int, Path]) -> tuple[int, subprocess.CompletedProcess[str]]:
            idx, wt = item
            proc = run_land(
                wt,
                "--test-cmd",
                f"test -f agent_{idx}.txt",
                "--clean-build",
                "--retire",
            )
            return idx, proc

        with ThreadPoolExecutor(max_workers=8) as pool:
            results = list(pool.map(land_one, worktrees))

        for idx, proc in results:
            assert proc.returncode == 0, f"agent-{idx} failed: {proc.stderr}\n{proc.stdout}"
            data = json.loads(proc.stdout)
            assert data["status"] == "landed", data
            assert data["retired"] is True, data
            assert data["branch_deleted"] is True, data

        # Verify all 8 files landed on master in a clean linear history
        for i in range(8):
            assert (main / f"agent_{i}.txt").read_text(encoding="utf-8") == f"payload-{i}\n"
            assert not (wt_root / f"agent-{i}").exists()

        commit_count = int(git(main, "rev-list", "--count", "master"))
        assert commit_count == 9, f"Expected 9 linear commits, got {commit_count}"
        branches = git(main, "branch", "--format=%(refname:short)").splitlines()
        assert branches == ["master"], f"Expected only master branch, got {branches}"


def test_rebase_conflict_aborts_cleanly() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        main = init_repo(root)
        wt_root = root / "worktrees"
        wt_root.mkdir()

        wt1 = add_worktree(main, wt_root, "first")
        wt2 = add_worktree(main, wt_root, "second")

        (wt1 / "README.md").write_text("from first\n", encoding="utf-8")
        git(wt1, "add", "README.md")
        git(wt1, "commit", "-m", "first edit")

        (wt2 / "README.md").write_text("from second\n", encoding="utf-8")
        git(wt2, "add", "README.md")
        git(wt2, "commit", "-m", "second edit")

        p1 = run_land(wt1, "--retire")
        assert p1.returncode == 0, p1.stderr
        master_after_first = git(main, "rev-parse", "master")

        p2 = run_land(wt2)
        assert p2.returncode == 3, f"Expected exit 3 on conflict, got {p2.returncode}: {p2.stderr}"
        assert "README.md" in p2.stderr
        # Verify rebase was aborted cleanly and master did not move
        assert git(main, "rev-parse", "master") == master_after_first
        assert git(wt2, "status", "--porcelain") == ""


def test_post_rebase_test_failure_blocks_master() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        main = init_repo(root)
        wt_root = root / "worktrees"
        wt_root.mkdir()

        wt1 = add_worktree(main, wt_root, "a")
        wt2 = add_worktree(main, wt_root, "b")

        (wt1 / "a.txt").write_text("a\n", encoding="utf-8")
        git(wt1, "add", "a.txt")
        git(wt1, "commit", "-m", "a")
        assert run_land(wt1, "--retire").returncode == 0
        master_sha = git(main, "rev-parse", "master")

        (wt2 / "b.txt").write_text("b\n", encoding="utf-8")
        git(wt2, "add", "b.txt")
        git(wt2, "commit", "-m", "b")

        p2 = run_land(wt2, "--test-cmd", "false")
        assert p2.returncode == 4, f"Expected exit 4 on test fail, got {p2.returncode}"
        assert git(main, "rev-parse", "master") == master_sha
        assert not (main / "b.txt").exists()


def test_idempotent_already_landed() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        main = init_repo(root)
        wt_root = root / "worktrees"
        wt_root.mkdir()

        wt = add_worktree(main, wt_root, "once")
        (wt / "x.txt").write_text("x\n", encoding="utf-8")
        git(wt, "add", "x.txt")
        git(wt, "commit", "-m", "x")

        assert run_land(wt).returncode == 0
        p2 = run_land(wt, "--retire")
        assert p2.returncode == 0, p2.stderr
        data = json.loads(p2.stdout)
        assert data["status"] == "already_landed", data
        assert data["retired"] is True, data


def main() -> int:
    test_eight_parallel_agents()
    test_rebase_conflict_aborts_cleanly()
    test_post_rebase_test_failure_blocks_master()
    test_idempotent_already_landed()
    print("test-land-branch.py: ALL PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
