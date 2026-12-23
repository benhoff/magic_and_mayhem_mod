#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-priority1-lt100b-rules.py (12 functions, 850 B)."""

from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MOD_PATH = ROOT / "tools" / "verify-pe32-priority1-lt100b-rules.py"
SPEC = importlib.util.spec_from_file_location("verify_pe32_priority1_lt100b_rules", MOD_PATH)
assert SPEC is not None and SPEC.loader is not None
V = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(V)


class Priority1Lt100BRulesTests(unittest.TestCase):
    def test_forced_move_family(self) -> None:
        st = {"blockDE3": 0, "block962": 0, "block963": 0, "readiness6ac": 0}
        self.assertFalse(V.apply_timed_forced_move(st, V.SPECIES_SPYING_EYE, 20))
        self.assertEqual(st["blockDE3"], 0)
        self.assertTrue(V.apply_timed_forced_move(st, 5, 25))
        self.assertEqual(st, {"blockDE3": 1, "block962": 0, "block963": 25, "readiness6ac": 1})
        self.assertFalse(V.apply_timed_forced_move(st, 5, 10))
        self.assertFalse(V.apply_flagged_forced_move(st))

        V.set_forced_move_flag(st, 0)
        self.assertEqual(st["blockDE3"], 0)
        self.assertEqual(st["block962"], 0)
        self.assertEqual(st["block963"], 0)
        self.assertTrue(V.apply_flagged_forced_move(st))
        self.assertEqual(st["block962"], 1)
        self.assertEqual(st["blockDE3"], 1)

    def test_blast_countdown(self) -> None:
        st = {"active": True, "pos": (3, 4, 2), "countdown": 2}
        r1 = V.tick_blast_countdown(st)
        self.assertFalse(r1["detonated"])
        self.assertTrue(st["active"])
        r2 = V.tick_blast_countdown(st)
        self.assertTrue(r2["detonated"])
        self.assertEqual(r2["sound_id"], 1013)
        self.assertEqual(r2["sound_pos"], (3, 4, 2))
        self.assertFalse(st["active"])
        r3 = V.tick_blast_countdown(st)
        self.assertFalse(r3["detonated"])

    def test_ai_pop_army_rules(self) -> None:
        self.assertEqual(V.ai_execute_simple_move(True, 0x8000007B), (True, 73))
        self.assertEqual(V.ai_execute_simple_move(False, 99), (False, 149))

        active = [True, True, False, True, False, False, False, False]
        pops = [
            [1, -1, -1, -1, -1, -1, -1, -1],
            [-1, -1, 2, -1, -1, -1, -1, -1],
            [-1, 4, -1, 5, -1, -1, -1, -1],
        ]
        self.assertEqual(V.map_count_hostile_occupied_pops(0, active, pops), 1)
        self.assertEqual(V.compute_support_delta_ratio_vs_wizard(False, False, 50, 10, 4), 0.0)
        self.assertEqual(V.compute_support_delta_ratio_vs_wizard(True, True, 50, 10, 4), 0.0)
        self.assertAlmostEqual(
            V.compute_support_delta_ratio_vs_wizard(True, False, 100, 20, 4), 16.0
        )
        self.assertTrue(V.has_melee_power_and_not_dragon(10, 5))
        self.assertFalse(V.has_melee_power_and_not_dragon(10, 18))
        self.assertFalse(V.has_melee_power_and_not_dragon(0, 5))

        armies = [{"active": False, "initialized4": False, "allied_with": [True] * 8} for _ in range(8)]
        armies[0] = {"active": True, "initialized4": True, "allied_with": [True] * 8}
        self.assertFalse(V.army_manager_has_active_hostile(0, armies))
        armies[1] = {"active": True, "initialized4": True, "allied_with": [False] + [True] * 7}
        self.assertTrue(V.army_manager_has_active_hostile(0, armies))

    def test_wizard_waterline_and_terrain_chain(self) -> None:
        base: list[int] = []
        for ex in (0, 24, 25, 26):
            self.assertEqual(V.wizard_add_base_spell(base, ex, 1), (False, 0))
        self.assertEqual(V.wizard_add_base_spell(base, 71, 3), (True, 71 * 0x2D1 + 3 * 36))
        for s in range(1, 50):
            V.wizard_add_base_spell(base, s, 0)
        self.assertEqual(len(base), 30)

        self.assertEqual(V.clamp_map_waterline(5, 16), 5)
        self.assertEqual(V.clamp_map_waterline(20, 16), 15)
        self.assertEqual(V.clamp_map_waterline(-4, 16), 0)
        self.assertEqual(V.clamp_map_waterline(5, 0), 0)

        catalog = [(0, 0), (10, 2), (10, 0), (10, 4), (0xFF, 0), (10, 5)]
        self.assertFalse(V.terrain_morph_chain_indestructible_or_cycle(1, catalog))
        self.assertTrue(V.terrain_morph_chain_indestructible_or_cycle(3, catalog))
        self.assertTrue(V.terrain_morph_chain_indestructible_or_cycle(5, catalog))

    def test_binary_anchors_when_nocd_present(self) -> None:
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").exists():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").exists():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        rep = V.verify_binary(media)
        self.assertTrue(rep["ok"], msg=rep)
        self.assertEqual(rep["verified_function_count"], 12)
        self.assertEqual(rep["verified_byte_count"], 850)


if __name__ == "__main__":
    unittest.main()
