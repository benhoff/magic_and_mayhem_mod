#!/usr/bin/env python3
"""Classify staged changes into pre-commit tiers and run fast hygiene checks.

Tiers:
  fast-prose     Standalone non-contract Markdown docs (outside research/, not
                 CONTROL_FILES, not linked in register.json) and .gitignore.
                 Passes after fast hygiene checks unless MM_PRECOMMIT_STRICT=1.
  scoped-fast    Markdown control docs, root build front doors, or unlinked
                 code/tests/tools. Runs check-re-coverage.py --staged.
  contract-full  Engine contracts, reconstruction/, runtime/, protocols/,
                 research/, hooks/CI, or any register-linked file. Runs
                 check-re-coverage.py --staged.

Exit codes for --check:
  0   fast-prose hygiene passed; hook may allow commit directly.
  1   hygiene violation; hook must block commit.
  10  tier requires full staged coverage gate (check-re-coverage.py --staged).
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys

from coverage_gate import CONTROL_FILES, REGISTER

CONTRACT_PREFIXES = (
    "reconstruction/",
    "runtime/",
    "protocols/",
    "research/",
    ".githooks/",
    ".github/",
)
FAST_PROSE_EXACT = {".gitignore"}
EXIT_FAST_PASS = 0
EXIT_HYGIENE_FAIL = 1
EXIT_RUN_COVERAGE = 10


def git(root, *args):
    return subprocess.check_output(
        ["git", "-C", str(root), *args], stderr=subprocess.PIPE
    )


def staged_entries(root):
    """Return list of (path, mode_or_none) for staged changes against HEAD."""
    has_head = (
        subprocess.run(
            ["git", "-C", str(root), "rev-parse", "--verify", "HEAD"],
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        ).returncode
        == 0
    )
    if not has_head:
        stage_raw = git(root, "ls-files", "--stage", "-z")
        entries = []
        for entry in filter(None, stage_raw.split(b"\0")):
            meta, name = entry.split(b"\t", 1)
            entries.append((os.fsdecode(name), meta.split()[0].decode()))
        return entries
    raw = git(root, "diff", "--cached", "--raw", "--no-abbrev", "--no-renames", "-z", "HEAD")
    parts = raw.split(b"\0")
    entries = []
    for i in range(0, len(parts) - 1, 2):
        fields = parts[i].split()
        if len(fields) < 5:
            continue
        new_mode = fields[1].decode()
        path = os.fsdecode(parts[i + 1])
        entries.append((path, None if new_mode == "000000" else new_mode))
    return entries


def register_linked_paths(root):
    """Read paths explicitly referenced in the current register.json (monolithic or sharded)."""
    reg_path = Path(root) / REGISTER
    if not reg_path.is_file():
        return set()
    from coverage_register import load_register
    reg = load_register(root, REGISTER)
    linked = set()
    for b in reg.get("behaviors", ()):
        for role in ("implementation", "tests", "documents", "validation_dependencies"):
            linked.update(b.get(role, ()))
    for s in reg.get("scenarios", ()):
        linked.update(s.get("tests", ()))
    for section in ("recovered_ranges", "dispatch_tables"):
        for row in reg.get(section, ()):
            if "document" in row:
                linked.add(row["document"])
    for row in reg.get("classifications", ()):
        linked.update(row.get("documents", ()))
    return {os.path.normpath(p) for p in linked}


def classify(root, *, strict=False):
    entries = staged_entries(root)
    paths = [p for p, _ in entries]
    errors = []

    for path in paths:
        norm = os.path.normpath(path)
        if norm == "original" or norm.startswith("original/"):
            errors.append(f"Refusing staged modification under immutable original/: {path}")

    if not paths:
        return {
            "tier": "fast-prose",
            "paths": [],
            "errors": errors,
            "strict": strict,
            "reason": "No staged changes.",
        }

    control_set = set(CONTROL_FILES)
    non_md_control = {c for c in control_set if not c.endswith(".md")}
    linked = register_linked_paths(root)

    if any(
        p.startswith(CONTRACT_PREFIXES)
        or p in non_md_control
        or os.path.normpath(p) in linked
        for p in paths
    ):
        tier = "contract-full"
        reason = "Staged changes touch engine/research/hook contracts or register-linked paths."
    elif all(
        (
            p in FAST_PROSE_EXACT
            or (
                p.endswith(".md")
                and not p.startswith("research/")
                and p not in control_set
                and os.path.normpath(p) not in linked
                and (mode is None or mode == "100644")
            )
        )
        for p, mode in entries
    ):
        tier = "fast-prose"
        reason = "Staged changes touch only standalone non-contract Markdown docs or .gitignore."
    else:
        tier = "scoped-fast"
        reason = "Staged changes touch Markdown control docs, build front doors, or unlinked files."

    return {
        "tier": tier,
        "paths": paths,
        "errors": errors,
        "strict": strict,
        "reason": reason,
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parents[1])
    parser.add_argument("--check", action="store_true", help="Return hook exit code (0/1/10)")
    parser.add_argument("--json", action="store_true", help="Print JSON classification")
    args = parser.parse_args()

    strict = os.environ.get("MM_PRECOMMIT_STRICT", "") == "1"
    root = args.root.resolve()
    if args.check and not strict:
        try:
            from finish_handoff import verify_handoff
        except ImportError:
            verify_handoff = None
        if verify_handoff is not None:
            token = verify_handoff(root)
            if token is not None:
                print(
                    f"Pre-commit tier: finish-verified (checked_tree {token['checked_tree'][:12]} "
                    "matched active finish-work.py; skipping duplicate snapshot pass; "
                    "set MM_PRECOMMIT_STRICT=1 to force).",
                    file=sys.stderr,
                )
                return EXIT_FAST_PASS
    result = classify(root, strict=strict)

    if args.json:
        print(json.dumps(result, indent=2))
    elif args.check:
        if result["errors"]:
            for err in result["errors"]:
                print(f"Pre-commit hygiene error: {err}", file=sys.stderr)
            return EXIT_HYGIENE_FAIL
        if result["tier"] == "fast-prose" and not strict:
            print(
                f"Pre-commit tier: fast-prose ({len(result['paths'])} file(s)); "
                "hygiene passed, skipping coverage gate (set MM_PRECOMMIT_STRICT=1 to force).",
                file=sys.stderr,
            )
            return EXIT_FAST_PASS
        mode_note = " (strict override)" if strict and result["tier"] == "fast-prose" else ""
        print(
            f"Pre-commit tier: {result['tier']}{mode_note} ({len(result['paths'])} staged file(s)).",
            file=sys.stderr,
        )
        return EXIT_RUN_COVERAGE

    if result["errors"]:
        return EXIT_HYGIENE_FAIL
    return EXIT_FAST_PASS


if __name__ == "__main__":
    raise SystemExit(main())
