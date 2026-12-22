#!/usr/bin/env python3
"""Automated test for the top-down combat.cpp provider & 104-spell PE32 VA matrix."""

from __future__ import annotations

import json
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent


def find_media_root() -> Path:
    candidates = [
        REPO_ROOT / "working/game-nocd",
        REPO_ROOT.parent.parent / "game-nocd",
        Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd"),
    ]
    for p in candidates:
        if (p / "Chaos.exe").is_file() and (p / "CFG/Encrypted/spells.cfg").is_file():
            return p
    raise RuntimeError("Unable to locate prepared working/game-nocd/Chaos.exe media root")


def main() -> int:
    media = find_media_root()
    verifier = REPO_ROOT / "tools/verify-pe32-provider-spell-matrix.py"
    proc = subprocess.run(
        [
            sys.executable,
            "-B",
            str(verifier),
            "--repo-root",
            str(REPO_ROOT),
            "--media",
            str(media),
            "--strict",
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0:
        sys.stderr.write(proc.stdout + proc.stderr)
        return proc.returncode
    data = json.loads(proc.stdout)
    assert data["ok"] is True, data
    assert data["pe32_and_cfg"]["provider_anchors_verified"] == 30, data
    assert data["pe32_and_cfg"]["spell_table_matched"] == 103, data
    assert data["pe32_and_cfg"]["unique_handler_vas"] == 41, data
    print(
        f"test-pe32-provider-spell-matrix: PASS "
        f"(30/30 provider VAs, 103/103 spell VAs, 41/41 unique handlers)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
