#!/usr/bin/env python3
"""Unit tests for static PE32 QuickBattleSetup.cfg & mitems.cfg verifier."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-quickbattle-mitems.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_quickbattle_mitems", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32QuickBattleMitems(unittest.TestCase):
    def test_mitem_spell_sentinel_and_weight_clamps(self) -> None:
        self.assertEqual(V.clamp_mitem_spell_id(-5), 92)
        self.assertEqual(V.clamp_mitem_spell_id(-1), 92)
        self.assertEqual(V.clamp_mitem_spell_id(0), 0)
        self.assertEqual(V.clamp_mitem_spell_id(91), 91)
        self.assertEqual(V.clamp_mitem_spell_id(92), 92)
        self.assertEqual(V.clamp_mitem_spell_id(150), 92)

        # SelectionWeight clamp [0, 100] (including 150/200 -> 100 quirk)
        self.assertEqual(V.clamp_mitem_selection_weight(-10), 0)
        self.assertEqual(V.clamp_mitem_selection_weight(0), 0)
        self.assertEqual(V.clamp_mitem_selection_weight(40), 40)
        self.assertEqual(V.clamp_mitem_selection_weight(100), 100)
        self.assertEqual(V.clamp_mitem_selection_weight(150), 100)
        self.assertEqual(V.clamp_mitem_selection_weight(200), 100)

        raw_sum = sum(t[3] for t in V.EXPECTED_MITEMS_TABLE.values())
        clamped_sum = sum(
            V.clamp_mitem_selection_weight(t[3]) for t in V.EXPECTED_MITEMS_TABLE.values()
        )
        self.assertEqual(raw_sum, 1690)
        self.assertEqual(clamped_sum, 1490)

    def test_mana_filtered_weighted_sampler_without_replacement(self) -> None:
        triples = [
            (1, 2, 3),   # item 0: max cost 40 -> eligible at limit 50
            (4, 5, 6),   # item 1: spell 5 costs 80 -> filtered out at limit 50
            (7, 8, 9),   # item 2: max cost 50 -> eligible at limit 50
            (10, 11, 12),  # item 3: weight 0 -> filtered out
        ]
        weights = [100, 100, 50, 0]
        costs = {1: 10, 2: 20, 3: 40, 4: 10, 5: 80, 6: 10, 7: 50, 8: 25, 9: 30}
        eligible = V.filter_eligible_mitems(triples, weights, costs, mana_limit=50)
        self.assertEqual(eligible, [(0, 100), (2, 50)])

        # Deterministic draws: roll 110 (< 150, >= 100) picks item 2 (w=50); next roll 0 (< 100) picks item 0
        rolls = iter([110, 0, 999])
        picked = V.sample_weighted_mitems_without_replacement(
            eligible, requested_count=5, next_rng_u32=lambda: next(rolls)
        )
        self.assertEqual(picked, [2, 0])

    def test_quickbattle_slider_clamps_and_spellbox_skip_gate(self) -> None:
        self.assertEqual(V.clamp_quickbattle_slider("mana", 10), 50)
        self.assertEqual(V.clamp_quickbattle_slider("mana", 120), 120)
        self.assertEqual(V.clamp_quickbattle_slider("mana", 500), 200)
        self.assertEqual(V.clamp_quickbattle_slider("lives", 0), 1)
        self.assertEqual(V.clamp_quickbattle_slider("lives", 99), 20)
        self.assertEqual(V.clamp_quickbattle_slider("magicItems", 25), 21)
        self.assertEqual(V.clamp_quickbattle_slider("ControlLimit", 40), 30)
        self.assertEqual(V.clamp_quickbattle_slider("regionIndex", 99), 99)

        self.assertTrue(V.quickbattle_skips_spellbox(0, 3, 3, 3))
        self.assertTrue(V.quickbattle_skips_spellbox(15, 0, 0, 0))
        self.assertFalse(V.quickbattle_skips_spellbox(15, 0, 1, 0))
        self.assertFalse(V.quickbattle_skips_spellbox(10, 2, 2, 2))

    def test_negative_control_rejects_corrupted_binary(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            fake = Path(tmpdir) / "Chaos.exe"
            fake.write_bytes(b"\x00" * 0x200000)
            res = V.verify_pe32_binary(fake)
            self.assertFalse(res["ok"])
            self.assertEqual(res["anchor_verified_count"], 0)
            self.assertGreaterEqual(len(res["errors"]), len(V.ANCHOR_SPECS))

    def test_live_installed_media_all_19_anchors_and_configs_pass(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").is_file():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").is_file():
                media_root = alt
            else:
                self.skipTest("Prepared working/game-nocd installation not available")

        report = V.run_verification(media_root)
        self.assertTrue(report["ok"], report["errors"])
        self.assertEqual(report["pe32"]["anchor_verified_count"], 19)
        self.assertEqual(report["configs"]["raw_total_weight"], 1690)
        self.assertEqual(report["configs"]["clamped_total_weight"], 1490)


if __name__ == "__main__":
    unittest.main()
