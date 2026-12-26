#!/usr/bin/env python3
"""Unit tests for the 16 open-frontier dispatch table audit (2 closed, 14 retained open)."""
from __future__ import annotations

import importlib.util
import io
import json
import unittest
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "verify-pe32-frontier-table-audit.py"
spec = importlib.util.spec_from_file_location("verify_frontier_audit", TOOL)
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


class FrontierTableAuditTests(unittest.TestCase):
    def test_register_closed_and_retained_open_tables(self) -> None:
        reg_path = ROOT / "research/runtime/coverage/register.json"
        if not reg_path.is_file():
            self.skipTest("coverage register retired at archive/re-ledger-final")
        reg = json.loads(reg_path.read_text(encoding="utf-8"))
        by_id = {d["id"]: d for d in reg["dispatch_tables"]}

        # 2 real PE32 AI vtables closed with all 7 slots mapped
        for tid, expected_slots in [
            ("owner-fallback-owned-lifecycle-domain", V.EXPECTED_FALLBACK_SLOTS),
            ("owner-task6-owned-source-domain", V.EXPECTED_TASK6_SLOTS),
        ]:
            entry = by_id[tid]
            self.assertTrue(entry["complete"], f"{tid} should be complete")
            unmapped = [e["value"] for e in entry["entries"] if not e.get("behaviors")]
            self.assertEqual(unmapped, [], f"{tid} has unmapped entries: {unmapped}")
            mapped_ints = {e["value"] for e in entry["entries"] if isinstance(e["value"], int)}
            for slot in expected_slots:
                self.assertIn(slot, mapped_ints, f"{tid} missing vtable slot 0x{slot:08x}")

        # 14 synthetic/live-observation open-frontier checklists honestly retained incomplete
        for tid in V.RETAINED_OPEN_FRONTIER_TABLES:
            entry = by_id[tid]
            self.assertFalse(entry["complete"], f"{tid} should remain complete=false")

        # Total remaining incomplete dispatch tables should be exactly 14
        remaining_incomplete = [d["id"] for d in reg["dispatch_tables"] if not d.get("complete")]
        self.assertEqual(set(remaining_incomplete), set(V.RETAINED_OPEN_FRONTIER_TABLES))

    def test_verify_binary_and_cli(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        report = V.verify_binary(exe)
        self.assertTrue(report["ok"], report.get("errors"))
        self.assertEqual(report["indexed_primary_6c4e3c_total_refs"], 67)
        self.assertEqual(report["indexed_primary_6c4e3c_call_refs"], 59)
        self.assertEqual(
            report["indexed_primary_6c4e3c_targets"],
            ["0x57de00", "0x581730", "0x5947b2", "0x59521a"],
        )

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = V.main(["--media", str(exe.parent), "--strict", "--stdout-json"])
        self.assertEqual(rc, 0)
        payload = json.loads(buf.getvalue())
        self.assertTrue(payload["ok"])
        self.assertEqual(len(payload["binary"]["anchors"]), 6)


if __name__ == "__main__":
    unittest.main()
