#!/usr/bin/env python3
"""Unit tests for Slice 1C PE32 static audit verifier."""
from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "verify-pe32-slice1c-ai-audit.py"
spec = importlib.util.spec_from_file_location("verify_slice1c", TOOL)
V = importlib.util.module_from_spec(spec)
assert spec.loader is not None
spec.loader.exec_module(V)


def _find_chaos_exe() -> Path | None:
    candidates = [
        ROOT / "working" / "game-nocd" / "Chaos.exe",
        ROOT.parents[2] / "working" / "game-nocd" / "Chaos.exe",
        ROOT.parents[2] / "working" / "check-inputs" / "game-a1e8c2b7098d0fdfa7718323" / "Chaos.exe",
    ]
    for c in candidates:
        if c.is_file():
            return c
    return None


class Slice1CPe32AuditTests(unittest.TestCase):
    def test_constants_and_switch_accounting(self) -> None:
        self.assertEqual(sorted(V.DEAD_TASK_CLASSES.keys()), [1, 2, 3, 4, 7, 10])
        self.assertEqual(len(V.NOOP_EXPIRE_CALLBACKS), 8)
        self.assertEqual(len(V.MAINT_5416D0_EXPECTED_CALLERS), 8)
        self.assertEqual(V.KIND59_SLOTS[2], 0x0044A160)
        self.assertEqual(V.KIND59_SLOTS[5], 0x0044A3D0)

    def test_verify_binary_nocd(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        res = V.verify_binary(exe)
        self.assertEqual(res["ai_task_vtables"], 61)
        self.assertEqual(res["live_factory_entries"], 53)
        self.assertEqual(res["dead_task_kinds"], [1, 2, 3, 4, 7, 10])
        self.assertEqual(res["ai_compute_factors_switches"], 4)
        self.assertEqual(res["ai_compute_factors_cases"], 247)
        self.assertEqual(res["regional_maint_5416d0_callers"], 8)
        self.assertTrue(res["regional_maint_cat3_unreachable"])
        self.assertTrue(res["ok"])
        self.assertGreaterEqual(len(res["binary"]["anchors"]), 10)

    def test_cli_media_strict_stdout_json(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        import io
        import json
        from contextlib import redirect_stdout

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = V.main(["--media", str(exe.parent), "--strict", "--stdout-json"])
        self.assertEqual(rc, 0)
        payload = json.loads(buf.getvalue())
        self.assertTrue(payload["ok"])
        self.assertGreaterEqual(len(payload["binary"]["anchors"]), 10)


if __name__ == "__main__":
    unittest.main()
