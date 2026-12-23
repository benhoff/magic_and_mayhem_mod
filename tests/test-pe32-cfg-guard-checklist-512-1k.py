#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-cfg-guard-checklist-512-1k.py."""

from __future__ import annotations

import importlib.util
import io
import json
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "verify-pe32-cfg-guard-checklist-512-1k.py"
spec = importlib.util.spec_from_file_location("verify_pe32_cfg_guard_checklist_512_1k", TOOL)
assert spec is not None and spec.loader is not None
V = importlib.util.module_from_spec(spec)
spec.loader.exec_module(V)


def _find_chaos_exe() -> Path | None:
    candidates = [
        ROOT / "working" / "game-nocd" / "Chaos.exe",
        ROOT.parents[2] / "working" / "game-nocd" / "Chaos.exe",
    ]
    for c in candidates:
        if c.is_file():
            return c
    return None


class Pe32CfgGuardChecklist512To1kTests(unittest.TestCase):
    def test_parse_checklist_structure(self) -> None:
        checklist = ROOT / "research" / "runtime" / "pe32-cfg-guard-clause-checklist-512-1k.md"
        self.assertTrue(checklist.is_file())
        parsed = V.parse_checklist_markdown(checklist)
        self.assertEqual(len(parsed), 141)
        self.assertEqual([f["rank"] for f in parsed], list(range(1, 142)))
        total_guards = sum(len(f["guards"]) for f in parsed)
        self.assertGreaterEqual(total_guards, 1000)
        for f in parsed:
            if f["entry"] in V.LOW_JCC_EXACT_COUNTS:
                self.assertEqual(
                    len(f["guards"]),
                    V.LOW_JCC_EXACT_COUNTS[f["entry"]],
                    f"0x{f['entry']:08x}",
                )
            else:
                self.assertGreaterEqual(len(f["guards"]), 6, f"0x{f['entry']:08x}")
            for g in f["guards"]:
                self.assertIsNotNone(g["va"])
                self.assertIn(g["t_box"], V.VALID_CHECKBOXES)
                self.assertIn(g["f_box"], V.VALID_CHECKBOXES)

    def test_verify_against_nocd_binary_and_register(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        checklist = ROOT / "research" / "runtime" / "pe32-cfg-guard-clause-checklist-512-1k.md"
        res = V.verify_checklist(ROOT, exe, checklist)
        self.assertTrue(res["ok"], res["errors"])
        self.assertEqual(res["function_count"], 141)
        self.assertEqual(res["expected_function_count"], 141)
        self.assertEqual(len(res["binary"]["anchors"]), res["guard_count"])
        self.assertGreaterEqual(res["guard_count"], 1000)

    def test_negative_control_tampered_target_fails(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        checklist = ROOT / "research" / "runtime" / "pe32-cfg-guard-clause-checklist-512-1k.md"
        raw = checklist.read_text(encoding="utf-8")
        # Tamper with first JCC target VA to verify verifier catches target drift
        tampered = raw.replace("jne 0x004db179", "jne 0x004db17a", 1)
        self.assertNotEqual(raw, tampered)
        with tempfile.TemporaryDirectory() as tmp:
            bad = Path(tmp) / "checklist.md"
            bad.write_text(tampered, encoding="utf-8")
            res = V.verify_checklist(ROOT, exe, bad)
            self.assertFalse(res["ok"])
            self.assertTrue(any("target mismatch" in e for e in res["errors"]), res["errors"])

    def test_cli_media_strict_stdout_json(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = V.main(["--media", str(exe.parent), "--strict", "--stdout-json"])
        self.assertEqual(rc, 0)
        payload = json.loads(buf.getvalue())
        self.assertTrue(payload["ok"])
        self.assertEqual(payload["function_count"], 141)
        self.assertGreaterEqual(len(payload["binary"]["anchors"]), 1000)


if __name__ == "__main__":
    unittest.main()
