#!/usr/bin/env python3
"""Unit tests for the PE32 creature orders, action switches, and autonomous substates closeout."""
from __future__ import annotations

import importlib.util
import io
import json
import unittest
from contextlib import redirect_stdout
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL = ROOT / "tools" / "verify-pe32-creature-orders-actions.py"
spec = importlib.util.spec_from_file_location("verify_creature_orders_actions", TOOL)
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


class CreatureOrdersActionsCloseoutTests(unittest.TestCase):
    def test_expected_table_invariants(self) -> None:
        self.assertEqual(len(V.TARGET_DISPATCH_TABLE_IDS), 5)
        self.assertEqual(len(V.EXPECTED_SET_ACTION_TARGETS), 25)
        self.assertEqual(len(V.EXPECTED_AUTONOMOUS_SUBSTATE_TARGETS), 9)
        self.assertEqual(len(V.EXPECTED_MELEE_EVENT4_XLAT), 19)
        self.assertEqual(len(V.EXPECTED_IDLE_EVENT3_XLAT), 19)
        self.assertEqual(len(V.EXPECTED_ALT_MELEE_EVENT4_XLAT), 19)

        # Primary melee event==4 includes species 8 (index 5); alternate melee omits species 8
        primary_active = {3 + i: s for i, s in enumerate(V.EXPECTED_MELEE_EVENT4_XLAT) if s != 6}
        alt_active = {3 + i: s for i, s in enumerate(V.EXPECTED_ALT_MELEE_EVENT4_XLAT) if s != 5}
        self.assertEqual(set(primary_active.keys()), {3, 5, 8, 14, 19, 21})
        self.assertEqual(set(alt_active.keys()), {3, 5, 14, 19, 21})

        # Idle event==3 active actions are {1, 6, 16, 17, 19}
        idle_active = {1 + i: s for i, s in enumerate(V.EXPECTED_IDLE_EVENT3_XLAT) if s != 5}
        self.assertEqual(set(idle_active.keys()), {1, 6, 16, 17, 19})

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

    def test_verify_binary_and_cli(self) -> None:
        exe = _find_chaos_exe()
        if exe is None:
            self.skipTest("Chaos.exe not present in local working directory")
        report = V.verify_binary(exe)
        self.assertTrue(report["ok"], report.get("errors"))
        self.assertEqual(report["verified_tables"], 5)
        self.assertEqual(report["verified_switch_arms"], 91)

        buf = io.StringIO()
        with redirect_stdout(buf):
            rc = V.main(["--media", str(exe.parent), "--strict", "--stdout-json"])
        self.assertEqual(rc, 0)
        payload = json.loads(buf.getvalue())
        self.assertTrue(payload["ok"])
        self.assertEqual(len(payload["binary"]["anchors"]), 12)


if __name__ == "__main__":
    unittest.main()
