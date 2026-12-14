#!/usr/bin/env python3
"""Summarize active vs. historical campaign layout in tools/ and tests/ (read-only)."""
import argparse
from collections import Counter
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]

ACTIVE_TOOLS = {
    "add-task-worktree.py",
    "archive-tools-tests.py",
    "audit-re-coverage.py",
    "backup-evidence.py",
    "check-re-coverage.py",
    "compact-evidence-pointers.py",
    "coverage-bookkeeping.py",
    "evidence-applicability.py",
    "evidence-lifecycle.py",
    "evidence-store.py",
    "finish-work.py",
    "index-coverage-evidence.py",
    "index-coverage-sources.py",
    "install-coverage-hook.py",
    "integrate-work.py",
    "layout-inventory.py",
    "original-manifest.sh",
    "path_aliases.py",
    "pre-commit-tier.py",
    "prepare-working.sh",
    "register-shards.py",
    "render-replay.py",
    "review-integration.py",
    "review-task-worktrees.py",
    "run-game.sh",
    "run-native-game.py",
    "run-qt-shell.sh",
    "serve-coverage-ui.py",
    "sync-evidence.py",
    "with-integration-lock.py",
    "working-retention.py",
}


def pinned_paths(root):
    from coverage_scoped import View, dependencies, dependency_paths
    from evidence_local import local_evidence

    with local_evidence(root, verify_archives=False):
        view = View(root, revision="HEAD")
        try:
            reg = view.value("research/runtime/coverage/register.json")
            deps = dependencies(view, reg)
            dep_paths = set()
            for ev in reg["evidence"]:
                dep_paths.update(dependency_paths(ev, deps[ev["id"]]))
            reg_paths = set()
            for b in reg["behaviors"]:
                for role in ("implementation", "tests", "documents", "validation_dependencies"):
                    reg_paths.update(b.get(role, ()))
            for s in reg.get("scenarios", ()):
                reg_paths.update(s.get("tests", ()))
            return reg_paths | dep_paths
        finally:
            view.close()


def summarize_dir(root, dirname, pinned):
    d = root / dirname
    direct = sorted(p.name for p in d.iterdir() if p.is_file() and p.name != "README.md")
    archive_dir = d / "archive"
    archived = sum(1 for p in archive_dir.rglob("*") if p.is_file() and p.name != "README.md") if archive_dir.is_dir() else 0
    prefixes = Counter(n.split("-")[0].split("_")[0] for n in direct)
    active = [n for n in direct if dirname == "tools" and n in ACTIVE_TOOLS]
    unpinned = [
        f"{dirname}/{n}"
        for n in direct
        if f"{dirname}/{n}" not in pinned
        and not (dirname == "tools" and n in ACTIVE_TOOLS)
    ]
    return {
        "direct_files": len(direct),
        "archived_files": archived,
        "active_curated": len(active),
        "pinned_in_register_or_evidence": len(direct) - len(unpinned),
        "unpinned_migratable": len(unpinned),
        "top_prefixes": prefixes.most_common(10),
        "unpinned_sample": unpinned[:20],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--skip-pins", action="store_true", help="Skip reading register/change_scope_index")
    args = parser.parse_args()
    root = args.root.resolve()
    pins = set() if args.skip_pins else pinned_paths(root)
    report = {
        "tools": summarize_dir(root, "tools", pins),
        "tests": summarize_dir(root, "tests", pins),
    }
    if args.json:
        print(json.dumps(report, indent=2))
        return 0
    for name in ("tools", "tests"):
        info = report[name]
        print(f"=== {name}/ ===")
        print(f"  Direct files:   {info['direct_files']}")
        if info['archived_files']:
            print(f"  Archived files: {info['archived_files']} (under {name}/archive/)")
        if name == "tools":
            print(f"  Curated active: {info['active_curated']} (see tools/README.md)")
        if not args.skip_pins:
            print(f"  Evidence/register pinned: {info['pinned_in_register_or_evidence']}")
            print(f"  Unpinned (safe to relocate to {name}/campaigns/): {info['unpinned_migratable']}")
        top = ", ".join(f"{k} ({v})" for k, v in info["top_prefixes"])
        print(f"  Top prefixes:   {top}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
