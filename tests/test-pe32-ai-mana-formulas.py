#!/usr/bin/env python3
"""Unit and live-media verification tests for static PE32 mana, alignment, and AI formulas."""

from __future__ import annotations

import importlib.util
import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = REPO_ROOT / "tools" / "verify-pe32-ai-mana-formulas.py"


def _load_tool():
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_ai_mana", TOOL_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {TOOL_PATH}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


MOD = _load_tool()


class StaticPe32AiManaFormulaTests(unittest.TestCase):
    def test_mana_clamping_smooth_regen_sprites_and_pop_estimator(self) -> None:
        # 24.8 fixed-point clamping to [0, maxMana << 8].
        self.assertEqual(MOD.add_mana_fp8(10 << 8, -20 << 8, 50), 0)
        self.assertEqual(MOD.add_mana_fp8(45 << 8, 20 << 8, 50), 50 << 8)
        self.assertEqual(MOD.add_mana_fp8(10 << 8, 5 << 8, 50), 15 << 8)

        # Smooth regen: (1 << 8) / 30 = 8 fp8/frame.
        self.assertEqual(MOD.smooth_mana_regen_step_fp8(0, 50, 1, 30), 8)
        self.assertEqual(MOD.smooth_mana_regen_step_fp8((50 << 8) - 3, 50, 1, 30), 50 << 8)

        # Effective mana includes active Mana Sprite (0x13) inventory slots only.
        eff = MOD.effective_mana_with_sprites_fp8(
            10 << 8,
            [(0x13, 15, True), (0x13, 20, False), (0x01, 50, True), (0x13, 5, True)],
        )
        self.assertEqual(eff, 30 << 8)

        # Place of Power ceiling-period time-to-afford estimator.
        self.assertEqual(MOD.pop_frames_to_afford(5 << 8, 0), 0x7FFFFFFF)
        self.assertEqual(MOD.pop_frames_to_afford(1 << 8, 1), 30)
        self.assertEqual(MOD.pop_frames_to_afford((2 << 8) + 1, 2), 60)  # ceil(513 / 512) = 2 * 30
        self.assertEqual(MOD.pop_frames_to_afford(4 << 8, 2), 60)       # ceil(1024 / 512) = 2 * 30

    def test_world_balance_update_directions(self) -> None:
        self.assertEqual(MOD.update_world_balance(0, 0, 20), -20)  # Law subtracts
        self.assertEqual(MOD.update_world_balance(0, 1, 20), 0)    # Neutral unchanged
        self.assertEqual(MOD.update_world_balance(0, 2, 20), 20)   # Chaos adds

    def test_creature_ai_matrix_formulas(self) -> None:
        # Assist + FearHate with HP scaling and Berserk override (fh -> 10).
        self.assertEqual(MOD.ai_assist_threshold(6, -4, 100, 100), 10)  # 2*6 + (-2) = 10
        self.assertEqual(MOD.ai_assist_threshold(6, -4, 50, 100), 5)    # half HP -> 5
        self.assertEqual(MOD.ai_assist_threshold(6, -12, 100, 100, berserk=True), 17)  # 2*6 + 5 = 17

        # ResponsetoLRC health decile gate & sign-directed flee/engage.
        self.assertEqual(MOD.ai_lrc_response_mode(-10, 100, 100), 2)          # decile 10 <= 10, neg -> flee
        self.assertEqual(MOD.ai_lrc_response_mode(-5, 60, 100), 0)            # decile 6 > 5 -> ignore
        self.assertEqual(MOD.ai_lrc_response_mode(9, 90, 100, can_engage=True), 1)
        self.assertEqual(MOD.ai_lrc_response_mode(9, 90, 100, can_engage=False), 2)

        # Evasion check: roll <= evasion succeeds.
        self.assertTrue(MOD.ai_evasion_succeeds(70, 70))
        self.assertFalse(MOD.ai_evasion_succeeds(71, 70))

    def test_negative_controls_detect_corrupted_anchor_and_extra_balance_reader(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp) / "Chaos.exe"
            buf = bytearray(MOD.TEXT_RAW_START + MOD.TEXT_RAW_SIZE)
            for _, va, hex_bytes in MOD.ANCHOR_SPECS:
                raw = MOD.TEXT_RAW_START + (va - MOD.TEXT_VA_START)
                b = bytes.fromhex(hex_bytes)
                buf[raw : raw + len(b)] = b
            # Corrupt add_mana_clamp_fp8 and inject an unexpected reader of g_worldBalance.
            buf[MOD.TEXT_RAW_START + (0x00507F00 - MOD.TEXT_VA_START)] ^= 0xFF
            buf[MOD.TEXT_RAW_START + 0x20 : MOD.TEXT_RAW_START + 0x24] = struct.pack(
                "<I", MOD.G_WORLD_BALANCE_VA
            )
            fake.write_bytes(buf)

            res = MOD.verify_pe32_binary(fake)
            self.assertFalse(res["ok"])
            self.assertFalse(res["anchors"]["add_mana_clamp_fp8"]["ok"])
            self.assertFalse(res["world_balance_write_only"])
            self.assertTrue(any("g_worldBalance xrefs mismatch" in e for e in res["errors"]))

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
            f"live AI/mana verification failed: {report['binary']['errors'] + report['configs']['errors']}",
        )
        self.assertTrue(report["binary"]["world_balance_write_only"])
        self.assertTrue(report["binary"]["outcome_fractions_write_only"])
        self.assertEqual(report["configs"]["outcome_fractions_entries"], 9)


if __name__ == "__main__":
    unittest.main()
