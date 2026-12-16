#!/usr/bin/env python3
"""CLI runner for the Stage S8 pure-native readiness, linkage & coverage audit."""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

from s8_readiness_audit import format_markdown_report, run_s8_readiness_audit


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Audit Stage S8 pure-native readiness, Wine-free linkage, and content coverage."
    )
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root to audit (defaults to repo containing this script).",
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=None,
        help="Optional installed media directory (e.g. working/game-nocd) for content denominator audit.",
    )
    parser.add_argument(
        "--binary",
        type=Path,
        action="append",
        default=[],
        help="Compiled pure-native ELF binary to audit for zero Wine/Win32 linkage (repeatable).",
    )
    parser.add_argument(
        "--markdown",
        action="store_true",
        help="Emit Markdown summary instead of JSON.",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any S8 readiness check fails.",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    report = run_s8_readiness_audit(
        root=args.root,
        media_root=args.media,
        elf_binaries=args.binary,
    )
    if args.markdown:
        sys.stdout.write(format_markdown_report(report))
    else:
        json.dump(report, sys.stdout, indent=2)
        sys.stdout.write("\n")

    if args.strict and not report["overall_gate_passed"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
