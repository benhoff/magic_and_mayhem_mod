#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-ai-100b-helpers.py (Batch R1: 13 AI functions, 2,032 B)."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = ROOT / "tools" / "verify-pe32-ai-100b-helpers.py"


def _load_verifier():
    spec = importlib.util.spec_from_file_location("verify_ai_100b_helpers", VERIFIER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


V = _load_verifier()


class TestPe32Ai100bHelpers(unittest.TestCase):
    def test_wounded_wizard_and_group_builders(self) -> None:
        # 0x0040ac70: non-wizard at 1/100 HP ignored; wizard at 33/99 HP triggers (33 <= 33).
        self.assertFalse(V.has_wounded_wizard_below_third([(5, 1, 100), (24, 34, 99)]))
        self.assertTrue(V.has_wounded_wizard_below_third([(5, 100, 100), (25, 33, 99)]))
        self.assertTrue(V.has_wounded_wizard_below_third([(0, 0, 60)]))

        # 0x0040f910: owner filter
        self.assertEqual(
            V.build_owned_creature_group(2, [(10, 1), (11, 2), (12, 2), (13, 0)]),
            [11, 12],
        )

        # 0x00416b80: mode 0 registers all; mode 1 registers wizards with flag_7c == 0
        pool = [(1, 0, 0), (2, 24, 1), (3, 5, 0), (4, 26, 0)]
        self.assertEqual(V.brain_rebuild_selected_creatures(0, pool), [1, 2, 3, 4])
        self.assertEqual(V.brain_rebuild_selected_creatures(1, pool), [1, 4])
        self.assertEqual(V.brain_rebuild_selected_creatures(2, pool), [])

    def test_footprint_sky_column_and_cell_coords(self) -> None:
        # 0x0044d970 & 0x004149f0: flying = (+0x723 != 0 || +0x5ec == 14)
        fp_ground = V.pack_creature_footprint(
            def_0c=16, def_08=24, creature_104=1, def_44=3, species_a8=5, flying_flag_723=0, action_5ec=2
        )
        self.assertEqual(fp_ground["flying"], 0)
        self.assertEqual(fp_ground["pad_10"], 0)
        fp_fly_action = V.pack_creature_footprint(
            def_0c=16, def_08=24, creature_104=1, def_44=3, species_a8=4, flying_flag_723=0, action_5ec=14
        )
        self.assertEqual(fp_fly_action["flying"], 1)

        # 0x00415550 sky column check
        self.assertFalse(V.has_clear_sky_column(blocked_20c=1, line_check_result=0))
        self.assertFalse(V.has_clear_sky_column(blocked_20c=0, line_check_result=1))
        self.assertTrue(V.has_clear_sky_column(blocked_20c=0, line_check_result=0))

        # 0x0043ff90 & 0x00415220: stride-12 MapCell* -> (x, y, z)
        # On 16x16 map, cell (x=5, y=3, z=2) is index 2*256 + 3*16 + 5 = 565 -> byte offset 6780.
        self.assertEqual(V.map_cell_ptr_to_wrapped_coords(565 * 12, 16, 16), (5, 3, 2))

    def test_observation_snapshot_init_and_zero_0x00418a90_0x00418cd0(self) -> None:
        snap = V.OwnerObservationSnapshotModel()
        self.assertEqual(len(snap.route_slots_16), 16)
        self.assertTrue(all(s["0x18"] == 5 for s in snap.route_slots_16))
        snap.header5[2] = 77
        snap.trailer14[13] = 88
        snap.route_slots_16[3]["0x04"] = 99
        snap.zero_header_and_stats()
        self.assertEqual(snap.header5, [0] * 5)
        self.assertEqual(snap.trailer14, [0] * 14)
        self.assertEqual(snap.route_slots_16[3]["0x04"], 99)  # untouched by 0x00418cd0

    def test_pe32_binary_full_body_anchors(self) -> None:
        self.assertEqual(len(V.ANCHOR_SPECS), 13)
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").is_file():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").is_file():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        pe = V.verify_pe32_binary(media / "Chaos.exe")
        self.assertTrue(pe["ok"], pe["errors"])
        self.assertEqual(pe["anchor_verified_count"], 13)
        self.assertEqual(pe["total_anchor_bytes"], 2032)


if __name__ == "__main__":
    unittest.main()
