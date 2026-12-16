#!/usr/bin/env python3
"""Unit and live-media verification tests for static PE32 progression formulas."""

from __future__ import annotations

import importlib.util
import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = REPO_ROOT / "tools" / "verify-pe32-progression-formulas.py"


def _load_tool():
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_progression", TOOL_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {TOOL_PATH}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


MOD = _load_tool()


class StaticPe32ProgressionFormulaTests(unittest.TestCase):
    def test_c_div_trunc_towards_zero(self) -> None:
        self.assertEqual(MOD.c_div_trunc(199, 100), 1)
        self.assertEqual(MOD.c_div_trunc(-199, 100), -1)
        self.assertEqual(MOD.c_div_trunc(199, -100), -1)
        self.assertEqual(MOD.c_div_trunc(-199, -100), 1)
        self.assertEqual(MOD.c_div_trunc(-55 * 50, 100), -27)
        self.assertEqual(MOD.c_div_trunc(5 * 50, 100), 2)

    def test_wizard_stat_scaling_enemy_ally_player_and_multiplayer(self) -> None:
        base = {
            "Health": 200,
            "Mana": 100,
            "ControlLimit": 20,
            "MagicResist": 50,
            "Intelligence": 50,
            "CombatRating": 40,
        }
        # Player (DifficultyModifier = 0) never scales.
        for diff in range(4):
            self.assertEqual(MOD.scale_wizard_stats(base, diff, 0), base)

        # Multiplayer / non-campaign (g_006e1f0c != 0) bypasses scaling even for +100.
        self.assertEqual(MOD.scale_wizard_stats(base, 3, 100, game_mode=2), base)

        # Enemy (+100) on Wizard (difficulty 3): +55% H, +50% M, +20% C, +50% MR, +50% Int, +100% Combat.
        self.assertEqual(
            MOD.scale_wizard_stats(base, 3, 100),
            {
                "Health": 310,
                "Mana": 150,
                "ControlLimit": 24,
                "MagicResist": 75,
                "Intelligence": 75,
                "CombatRating": 80,
            },
        )
        # Enemy (+100) on Initiate (difficulty 0): -5% H, -25% M, -25% C, -20% MR, -20% Int, -50% Combat.
        self.assertEqual(
            MOD.scale_wizard_stats(base, 0, 100),
            {
                "Health": 190,
                "Mana": 75,
                "ControlLimit": 15,
                "MagicResist": 40,
                "Intelligence": 40,
                "CombatRating": 20,
            },
        )

        # Ally (-50) on Wizard (difficulty 3): -27% H, -25% M, -10% C, -25% MR, -25% Int, -50% Combat.
        self.assertEqual(
            MOD.scale_wizard_stats(base, 3, -50),
            {
                "Health": 146,
                "Mana": 75,
                "ControlLimit": 18,
                "MagicResist": 38,  # 50 + trunc(-1250/100) = 50 - 12 = 38
                "Intelligence": 38,
                "CombatRating": 20,
            },
        )
        # Ally (-50) on Initiate (difficulty 0): +2% H, +12% M, +12% C, +10% MR, +10% Int, +25% Combat.
        self.assertEqual(
            MOD.scale_wizard_stats(base, 0, -50),
            {
                "Health": 204,
                "Mana": 112,
                "ControlLimit": 22,  # 20 + trunc(240/100) = 22
                "MagicResist": 55,
                "Intelligence": 55,
                "CombatRating": 50,
            },
        )

    def test_campaign_rating_update_and_four_tiers(self) -> None:
        # Zero state defaults to Initiate (0%).
        self.assertEqual(
            MOD.format_campaign_rating(0, 0),
            ("Initiate", 0, "Rating: Initiate (0%)"),
        )

        # Perfect 100% XP run at each difficulty hits 100% of that difficulty's tier.
        expected_tiers = ["Initiate", "Apprentice", "Adept", "Wizard"]
        for diff, expected_tier in enumerate(expected_tiers):
            rmax, rearned = MOD.update_campaign_rating(0, 0, 100, 100, diff)
            self.assertEqual(rmax, 400)
            self.assertEqual(rearned, (diff + 1) * 100)
            tier, pct, label = MOD.format_campaign_rating(rmax, rearned)
            self.assertEqual(tier, expected_tier)
            self.assertEqual(pct, 100)
            self.assertEqual(label, f"Rating: {expected_tier} (100%)")

        # Partial mixed-difficulty campaign: 100/100 on Apprentice (200/400) + 50/100 on Wizard (200/400)
        # -> total 400/800 (quarter = 200 -> exact 2*quarter -> Apprentice 100%).
        rmax, rearned = MOD.update_campaign_rating(0, 0, 100, 100, 1)
        rmax, rearned = MOD.update_campaign_rating(rmax, rearned, 100, 50, 3)
        self.assertEqual(
            MOD.format_campaign_rating(rmax, rearned),
            ("Apprentice", 100, "Rating: Apprentice (100%)"),
        )
        # Crossing above 2*quarter enters Adept tier with denominator 3*quarter = 600.
        self.assertEqual(
            MOD.format_campaign_rating(800, 401),
            ("Adept", 66, "Rating: Adept (66%)"),
        )

    def test_character_upgrade_pricing_matches_recovered_formula(self) -> None:
        specs = MOD.INSTALLED_CHARACTER_UPGRADE_SPECS
        # Starting Cornelius: Mana 50 -> 55 (index 11): trunc((11 * 0.6)^1.3) = trunc(11.613...) = 11?
        # Let's check exact IEEE-754 value: (11 * 0.6)^1.3 = 6.6^1.3 = 11.6134... -> trunc = 11!
        self.assertEqual(MOD.character_upgrade_price(50, specs["Mana"], True), 11)
        self.assertEqual(MOD.character_upgrade_price(55, specs["Mana"], False), 11)
        # Health 200 -> 220 (index 11): same (0.6, 1.3) curve -> 11
        self.assertEqual(MOD.character_upgrade_price(200, specs["Health"], True), 11)
        # Control 15 -> 16 (index 16): trunc((16 * 0.5)^1.4) = trunc(8^1.4) = trunc(18.379...) = 18
        self.assertEqual(MOD.character_upgrade_price(15, specs["Control"], True), 18)
        # Talismans 1 -> 2 (index 2): trunc((2 * 22.0)^1.1) = trunc(44^1.1) = trunc(64.243...) = 64
        self.assertEqual(MOD.character_upgrade_price(1, specs["Law"], True), 64)
        self.assertEqual(MOD.character_upgrade_price(6, specs["Chaos"], True), 254)

    def test_wizard_levels_rank_boosters_and_death_mana_refund(self) -> None:
        self.assertEqual(MOD.wizard_level_for_regions(0), 1)
        self.assertEqual(MOD.wizard_level_for_regions(3), 1)
        self.assertEqual(MOD.wizard_level_for_regions(4), 2)
        self.assertEqual(MOD.wizard_level_for_regions(8), 3)
        self.assertEqual(MOD.wizard_level_for_regions(14), 4)
        self.assertEqual(MOD.wizard_level_for_regions(20), 5)
        self.assertEqual(MOD.wizard_level_for_regions(28), 6)
        self.assertEqual(MOD.wizard_level_for_regions(36), 6)

        self.assertEqual(MOD.apply_rank_booster(100, 0), 100)
        self.assertEqual(MOD.apply_rank_booster(100, 1), 150)
        self.assertEqual(MOD.apply_rank_booster(100, 2), 200)
        self.assertEqual(MOD.apply_rank_booster(45, 1), 67)

        # 25 casting cost * 20% = 5 mana -> 5 << 8 = 1280 fixed-point units
        self.assertEqual(MOD.death_mana_refund_fp8(25, 20), 5 << 8)
        self.assertEqual(MOD.death_mana_refund_fp8(19, 20), 3 << 8)

    def test_negative_controls_detect_corrupted_binary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake_exe = Path(tmp) / "Chaos.exe"
            buf = bytearray(MOD.TEXT_RAW_START + MOD.TEXT_RAW_SIZE)
            # Populate all anchors, then corrupt one byte and insert a forbidden SpellBox xref.
            for _, va, hex_bytes in MOD.ANCHOR_SPECS:
                raw = MOD.TEXT_RAW_START + (va - MOD.TEXT_VA_START)
                b = bytes.fromhex(hex_bytes)
                buf[raw : raw + len(b)] = b
            # Corrupt first byte of campaign_rating_update
            corrupt_raw = MOD.TEXT_RAW_START + (0x00474571 - MOD.TEXT_VA_START)
            buf[corrupt_raw] ^= 0xFF
            # Inject forbidden g_difficulty reference inside SpellBox.CPP VA window
            sb_raw = MOD.TEXT_RAW_START + (MOD.SPELLBOX_VA_START + 0x10 - MOD.TEXT_VA_START)
            buf[sb_raw : sb_raw + 4] = struct.pack("<I", MOD.G_DIFFICULTY_VA)
            fake_exe.write_bytes(buf)

            res = MOD.verify_pe32_binary(fake_exe)
            self.assertFalse(res["ok"])
            self.assertFalse(res["anchors"]["campaign_rating_update"]["ok"])
            self.assertTrue(
                any("SHA-256 mismatch" in e for e in res["errors"]), res["errors"]
            )
            self.assertTrue(
                any("unexpected SpellBox.CPP xref" in e for e in res["errors"]),
                res["errors"],
            )

    def test_live_installed_game_nocd_verification(self) -> None:
        # Check worktree-relative, shared working/, or main-repo working/game-nocd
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
            f"live PE32 verification failed: {report['binary']['errors'] + report['configs']['errors']}",
        )
        self.assertEqual(report["binary"]["xref_counts"]["g_difficulty"], 24)
        self.assertEqual(report["binary"]["xref_counts"]["g_rating_max"], 7)
        self.assertEqual(report["binary"]["xref_counts"]["g_rating_earned"], 6)
        self.assertEqual(
            report["configs"]["wizard_difficulty_modifier_census"]["allied_minus_50_count"],
            24,
        )


if __name__ == "__main__":
    unittest.main()
