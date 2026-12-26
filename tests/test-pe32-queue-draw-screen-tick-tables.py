#!/usr/bin/env python3
"""Unit tests for the 5 closed RI.queue-draw and shared screen-tick PE32 dispatch tables."""
from __future__ import annotations

import importlib.util
import io
import json
import unittest
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "verify-pe32-queue-draw-screen-tick-tables.py"
spec = importlib.util.spec_from_file_location("verify_queue_draw_screen_tick", TOOL)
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


class QueueDrawScreenTickDispatchTablesTests(unittest.TestCase):
    def test_expected_table_invariants(self) -> None:
        self.assertEqual(len(V.TARGET_DISPATCH_TABLE_IDS), 5)
        self.assertEqual(len(V.QUEUE_DRAW_TABLES), 3)
        self.assertEqual(len(V.EXPECTED_SCREEN_TICK_DIRECT_TARGETS), 8)
        self.assertEqual(len(V.EXPECTED_SCREEN_VTABLES), 22)
        self.assertEqual(len(V.SHARED_TICK_CALLBACK_OFFSETS), 6)
        self.assertEqual(len(V.EXPECTED_SCREEN_VTABLES) * len(V.SHARED_TICK_CALLBACK_OFFSETS), 132)

    def test_register_marks_all_5_tables_complete(self) -> None:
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

    def test_verify_binary_and_132_register_targets(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        report = V.verify_binary(exe)
        self.assertTrue(report["ok"], report.get("errors"))
        self.assertEqual(report["verified_tables"], 5)
        self.assertEqual(report["queue_draw_targets_checked"], 105)
        self.assertEqual(report["screen_vtables_inheriting_5595d0"], 22)
        self.assertEqual(report["screen_concrete_targets_checked"], 132)

        # Cross-check all 132 register concrete target addresses against Chaos.exe when register exists
        reg_path = ROOT / "research/runtime/coverage/register.json"
        if reg_path.is_file():
            pe = V.PEImage(exe.read_bytes())
            reg = json.loads(reg_path.read_text(encoding="utf-8"))
            tbl = next(d for d in reg["dispatch_tables"] if d["id"] == "screen-shared-tick-concrete-targets")
            self.assertEqual(len(tbl["entries"]), 132)
            for e in tbl["entries"]:
                lhs, rhs = e["value"].split("=")
                vt_s, off_s = lhs[5:].split("+")
                self.assertEqual(pe.read_u32(int(vt_s, 16) + int(off_s, 16)), int(rhs, 16), e["value"])

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = V.main(["--media", str(exe.parent), "--strict", "--stdout-json"])
        self.assertEqual(rc, 0)
        payload = json.loads(buf.getvalue())
        self.assertTrue(payload["ok"])
        self.assertEqual(len(payload["binary"]["anchors"]), 13)


if __name__ == "__main__":
    unittest.main()
