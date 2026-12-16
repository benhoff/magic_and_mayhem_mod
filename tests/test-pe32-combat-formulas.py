#!/usr/bin/env python3
"""Unit and live-media verification tests for static PE32 combat, spell, and rank formulas."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = REPO_ROOT / "tools" / "verify-pe32-combat-formulas.py"


def _load_tool():
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_combat", TOOL_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {TOOL_PATH}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


MOD = _load_tool()


class StaticPe32CombatFormulaTests(unittest.TestCase):
    def test_combat_modifier_fixed_point_conversion_and_impetus_tiers(self) -> None:
        self.assertEqual(MOD.pct_to_combat_fp256(50), 125)
        self.assertEqual(MOD.pct_to_combat_fp256(25), 62)
        self.assertEqual(MOD.pct_to_combat_fp256(10), 25)
        self.assertEqual(MOD.pct_to_combat_fp256(600), 1250)  # clamped to 500 -> 1250
        self.assertEqual(MOD.pct_to_combat_fp256(-5), 0)

        # 4-tier piecewise-linear impetus curve (Impetus_fp = 125):
        self.assertEqual(MOD.impetus_bonus_fp256(200, 125), 0)
        self.assertEqual(MOD.impetus_bonus_fp256(201, 125), 125)
        self.assertEqual(MOD.impetus_bonus_fp256(350, 125), 187)  # 125 + trunc(150*125/300)
        self.assertEqual(MOD.impetus_bonus_fp256(500, 125), 250)
        self.assertEqual(MOD.impetus_bonus_fp256(750, 125), 375)
        self.assertEqual(MOD.impetus_bonus_fp256(1000, 125), 500)
        self.assertEqual(MOD.impetus_bonus_fp256(1200, 125), 500)

    def test_melee_damage_formula_modifiers_rng_rank_and_giant(self) -> None:
        # Mean roll (128 -> 1.0x), neutral modifiers -> exact base HTH.
        self.assertEqual(MOD.compute_melee_damage(20, 128), 20)
        # Max roll (256 -> 2.0x), min roll (0 -> 0 miss).
        self.assertEqual(MOD.compute_melee_damage(20, 256), 40)
        self.assertEqual(MOD.compute_melee_damage(20, 0), 0)

        # Ground attacking flying -> base / 3 (trunc toward 0): 20 / 3 = 6.
        self.assertEqual(
            MOD.compute_melee_damage(20, 128, attacker_flying=False, defender_flying=True),
            6,
        )
        # Flying attacking flying -> no penalty.
        self.assertEqual(
            MOD.compute_melee_damage(20, 128, attacker_flying=True, defender_flying=True),
            20,
        )

        # Rear backstab (+125/256) + high ground (+62/256) = +187/256 on base 100 -> 100 + trunc(18700/256) = 173.
        self.assertEqual(
            MOD.compute_melee_damage(100, 128, height_cmp=1, facing_sector=4),
            173,
        )

        # Lord (+50%), King (+100%), and Giant Growth (4x).
        self.assertEqual(MOD.compute_melee_damage(20, 128, attacker_rank=1), 30)
        self.assertEqual(MOD.compute_melee_damage(20, 128, attacker_rank=2), 40)
        self.assertEqual(MOD.compute_melee_damage(20, 128, attacker_rank=2, attacker_giant=True), 160)

    def test_ranged_lrc_and_apply_damage_mitigation(self) -> None:
        self.assertEqual(MOD.compute_ranged_damage(16, 128), 16)
        self.assertEqual(MOD.compute_ranged_damage(16, 256, attacker_rank=1), 48)
        self.assertEqual(
            MOD.compute_ranged_damage(16, 128, attacker_flying=False, defender_flying=True),
            5,  # 16 / 3 = 5
        )

        # Iron Skin (SPELL_74, SpellStrength=66): passes (dmg * 34) / 100, absorbs 66%.
        self.assertEqual(MOD.apply_damage_mitigation(100, iron_skin_active=True), (34, 66))
        # Giant Growth takes 1/4x incoming damage.
        self.assertEqual(MOD.apply_damage_mitigation(100, defender_giant=True), (25, 0))
        # Iron Skin + Giant Growth combined: 100 -> 34 -> 34 / 4 = 8.
        self.assertEqual(
            MOD.apply_damage_mitigation(100, iron_skin_active=True, defender_giant=True),
            (8, 66),
        )
        self.assertEqual(MOD.apply_damage_mitigation(100, invulnerable=True), (0, 0))

    def test_hyperbolic_spell_resistance(self) -> None:
        self.assertEqual(MOD.spell_resist_chance_pct(50, 50), 50)
        self.assertEqual(MOD.spell_resist_chance_pct(60, 20), 75)
        self.assertEqual(MOD.spell_resist_chance_pct(30, 50), 37)

        # Strict < check: roll == chancePct is resisted.
        self.assertTrue(MOD.spell_lands(49, 50, 50, do_mr_check=True))
        self.assertFalse(MOD.spell_lands(50, 50, 50, do_mr_check=True))

        # No check flags enabled -> always lands even with huge MR.
        self.assertTrue(
            MOD.spell_lands(99, 1, 999, do_mr_check=False, do_it_check=False, do_br_check=False)
        )

    def test_creature_xp_lord_and_unique_king_promotion(self) -> None:
        # Strict > threshold check (exact equality does NOT promote).
        self.assertEqual(MOD.promote_creature_rank(0, 108, 108, 270), 0)
        self.assertEqual(MOD.promote_creature_rank(0, 109, 108, 270), 1)
        # King promotion requires strict > KingExperienceLevel AND no existing King of same species.
        self.assertEqual(MOD.promote_creature_rank(1, 270, 108, 270), 1)
        self.assertEqual(MOD.promote_creature_rank(1, 271, 108, 270), 2)
        self.assertEqual(
            MOD.promote_creature_rank(1, 271, 108, 270, species_king_already_exists=True),
            1,
        )
        # Wizards (0, 24, 25, 26) and dead creatures never promote.
        self.assertEqual(MOD.promote_creature_rank(0, 999999, 10, 20, species_id=0), 0)
        self.assertEqual(MOD.promote_creature_rank(0, 999999, 10, 20, alive=False), 0)

    def test_negative_controls_detect_corrupted_anchor(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp) / "Chaos.exe"
            buf = bytearray(MOD.TEXT_RAW_START + MOD.TEXT_RAW_SIZE)
            for _, va, hex_bytes in MOD.ANCHOR_SPECS:
                raw = MOD.TEXT_RAW_START + (va - MOD.TEXT_VA_START)
                b = bytes.fromhex(hex_bytes)
                buf[raw : raw + len(b)] = b
            # Corrupt spell_resist_formula_div
            corrupt = MOD.TEXT_RAW_START + (0x0048BAC8 - MOD.TEXT_VA_START)
            buf[corrupt] ^= 0xFF
            fake.write_bytes(buf)

            res = MOD.verify_pe32_binary(fake)
            self.assertFalse(res["ok"])
            self.assertFalse(res["anchors"]["spell_resist_formula_div"]["ok"])
            self.assertTrue(any("SHA-256 mismatch" in e for e in res["errors"]))

    def test_live_installed_game_nocd_verification(self) -> None:
        candidates = [
            REPO_ROOT / "working/game-nocd",
            REPO_ROOT.parent.parent / "game-nocd",
            REPO_ROOT.parent.parent.parent / "working/game-nocd",
        ]
        media = next((p for p in candidates if (p / "Chaos.exe").is_file()), None)
        if media is None:
            self.skipTest("working/game-nocd/Chaos.exe not present in this checkout")

        report = MOD.run_verification(media)
        self.assertTrue(
            report["ok"],
            f"live combat verification failed: {report['binary']['errors'] + report['configs']['errors']}",
        )
        self.assertEqual(report["binary"]["xref_counts"]["do_mr_check"], 5)
        self.assertEqual(report["binary"]["xref_counts"]["add_creature_xp_calls"], 7)
        self.assertEqual(report["configs"]["iron_skin"]["spell_strength"], 66)
        self.assertEqual(report["configs"]["combat_modifiers"]["fp256_impetus"], 125)
        self.assertEqual(report["configs"]["combat_modifiers"]["fp256_height"], 62)


if __name__ == "__main__":
    unittest.main()
