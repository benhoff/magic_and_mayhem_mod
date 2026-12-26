#!/usr/bin/env python3
"""Unit tests for the 14 completed AI and movement PE32 dispatch tables."""
from __future__ import annotations

import importlib.util
import io
import json
import unittest
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "verify-pe32-ai-dispatch-tables.py"
spec = importlib.util.spec_from_file_location("verify_ai_dispatch", TOOL)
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


class AiDispatchTablesTests(unittest.TestCase):
    def test_expected_table_invariants(self) -> None:
        self.assertEqual(len(V.TARGET_DISPATCH_TABLE_IDS), 14)
        self.assertEqual(len(V.EXPECTED_OWNER_TASK_FACTORIES), 53)
        kinds = [k for _, k, _ in V.EXPECTED_OWNER_TASK_FACTORIES]
        self.assertEqual(len(set(kinds)), 53)
        self.assertEqual(set(kinds), {5, 6, 8, 9, *range(11, 60)})
        self.assertEqual(len(V.EXPECTED_WIZARD_VTABLES), 9)
        for kind, (_, slots) in V.EXPECTED_WIZARD_VTABLES.items():
            self.assertEqual(len(slots), 7, f"kind {kind} should have 7 vtable slots")
            self.assertEqual(slots[6], 0x00419910, f"kind {kind} slot 6 should be base no-op")
        self.assertEqual(len(V.EXPECTED_DANGER_XLAT), 28)
        self.assertEqual(
            {65 + i: s for i, s in enumerate(V.EXPECTED_DANGER_XLAT) if s != 4},
            {65: 0, 70: 1, 91: 2, 92: 3},
        )

    def test_register_marks_all_14_tables_complete(self) -> None:
        reg_path = ROOT / "research/runtime/coverage/register.json"
        if not reg_path.is_file():
            self.skipTest("coverage register retired at archive/re-ledger-final")
        reg = json.loads(reg_path.read_text(encoding="utf-8"))
        by_id = {d["id"]: d for d in reg["dispatch_tables"]}
        for tid in V.TARGET_DISPATCH_TABLE_IDS:
            self.assertIn(tid, by_id, f"Missing dispatch table {tid} in register.json")
            entry = by_id[tid]
            self.assertTrue(entry["complete"], f"Dispatch table {tid} is not marked complete")
            unmapped = [e["value"] for e in entry["entries"] if not e.get("behaviors")]
            self.assertEqual(unmapped, [], f"Dispatch table {tid} has unmapped entries: {unmapped}")

    def test_verify_binary_and_cli(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        report = V.verify_binary(exe)
        self.assertTrue(report["ok"], report.get("errors"))
        self.assertEqual(report["verified_tables"], 14)
        self.assertEqual(report["owner_task_factory_live_count"], 53)
        self.assertEqual(report["wizard_vtable_slots_verified"], 63)

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = V.main(["--media", str(exe.parent), "--strict", "--stdout-json"])
        self.assertEqual(rc, 0)
        payload = json.loads(buf.getvalue())
        self.assertTrue(payload["ok"])
        self.assertEqual(len(payload["binary"]["anchors"]), 17)


if __name__ == "__main__":
    unittest.main()
