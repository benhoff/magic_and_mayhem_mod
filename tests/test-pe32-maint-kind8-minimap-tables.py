#!/usr/bin/env python3
"""Unit tests for the 21 closed regional-maintenance, kind8-vtable, and minimap dispatch tables."""
from __future__ import annotations

import importlib.util
import io
import json
import unittest
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "verify-pe32-maint-kind8-minimap-tables.py"
spec = importlib.util.spec_from_file_location("verify_maint_kind8_minimap", TOOL)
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


class MaintKind8MinimapDispatchTablesTests(unittest.TestCase):
    def test_expected_table_invariants(self) -> None:
        self.assertEqual(len(V.TARGET_DISPATCH_TABLE_IDS), 21)
        self.assertEqual(len(V.EXPECTED_KIND8_VTABLES), 16)
        slot_counts = {tid: len(slots) for tid, (_, slots) in V.EXPECTED_KIND8_VTABLES.items()}
        self.assertEqual(sum(1 for c in slot_counts.values() if c == 6), 11)
        self.assertEqual(sum(1 for c in slot_counts.values() if c == 7), 3)
        self.assertEqual(sum(1 for c in slot_counts.values() if c == 8), 2)
        self.assertEqual(sum(slot_counts.values()), 103)
        # Verify exact contiguous packing in .rdata (only 4-byte float 31.0f at 0x5c7490)
        ordered = sorted(V.EXPECTED_KIND8_VTABLES.values(), key=lambda x: x[0])
        for (va_a, slots_a), (va_b, _) in zip(ordered, ordered[1:]):
            end_a = va_a + 4 * len(slots_a)
            if end_a == 0x005C7490:
                self.assertEqual(va_b, 0x005C7494)
            else:
                self.assertEqual(end_a, va_b, f"Unexpected gap between 0x{end_a:08x} and 0x{va_b:08x}")

    def test_register_marks_all_21_tables_complete(self) -> None:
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
        for tid, (_, slots) in V.EXPECTED_KIND8_VTABLES.items():
            entry = by_id[tid]
            self.assertEqual(
                [e["value"] for e in entry["entries"]],
                list(range(len(slots))),
                f"{tid} slot list mismatch",
            )

    def test_verify_binary_and_cli(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        report = V.verify_binary(exe)
        self.assertTrue(report["ok"], report.get("errors"))
        self.assertEqual(report["verified_tables"], 21)
        self.assertEqual(report["kind8_total_slots"], 103)

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = V.main(["--media", str(exe.parent), "--strict", "--stdout-json"])
        self.assertEqual(rc, 0)
        payload = json.loads(buf.getvalue())
        self.assertTrue(payload["ok"])
        self.assertEqual(len(payload["binary"]["anchors"]), 29)


if __name__ == "__main__":
    unittest.main()
