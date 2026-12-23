#!/usr/bin/env python3
"""Unit and live-media verification tests for static PE32 doors, traps, and ai.cfg formulas."""

from __future__ import annotations

import importlib.util
import math
import struct
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = REPO_ROOT / "tools" / "verify-pe32-doors-traps-ai-formulas.py"


def _load_tool():
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_doors_traps_ai", TOOL_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {TOOL_PATH}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


MOD = _load_tool()


class StaticPe32DoorsTrapsAiFormulaTests(unittest.TestCase):
    def test_door_loader_clamps_span_and_key_unlock_rules(self) -> None:
        self.assertEqual(MOD.door_clamp_count(-5), 0)
        self.assertEqual(MOD.door_clamp_count(4), 4)
        self.assertEqual(MOD.door_clamp_count(700), 500)

        self.assertEqual(MOD.door_clamp_height(-1), 0)
        self.assertEqual(MOD.door_clamp_height(4), 4)
        self.assertEqual(MOD.door_clamp_height(99), 10)

        self.assertEqual(MOD.door_span_multiplier(10, 10, 20), 1)
        self.assertEqual(MOD.door_span_multiplier(10, 20, 10), 2)
        self.assertEqual(MOD.door_span_multiplier(10, 20, 30), 4)

        self.assertEqual(MOD.door_can_open_tile(0x0080, 5, []), (True, None))
        self.assertEqual(MOD.door_can_open_tile(0x0100, 0x00, [(0x33, True)]), (True, 0))
        self.assertEqual(MOD.door_can_open_tile(0x0100, 0x19, [(0x05, True), (0x10, True)]), (True, 1))
        self.assertEqual(MOD.door_can_open_tile(0x0100, 0x00, [(0x33, False)]), (False, None))
        self.assertEqual(MOD.door_can_open_tile(0x0100, 0x05, [(0x33, True)]), (False, None))
        self.assertEqual(MOD.door_can_open_tile(0x0100, 0x05, [], cheat_override=True), (True, None))

    def test_trap_promotion_xp_grants(self) -> None:
        self.assertEqual(MOD.trap_promotion_xp_grants(0x00, 0, 2, 100, 300), [])
        self.assertEqual(MOD.trap_promotion_xp_grants(0x18, 0, 1, 100, 300), [])
        self.assertEqual(MOD.trap_promotion_xp_grants(0x05, 0, 1, 100, 300), [101])
        self.assertEqual(MOD.trap_promotion_xp_grants(0x05, 1, 1, 100, 300), [])
        self.assertEqual(MOD.trap_promotion_xp_grants(0x05, 0, 2, 100, 300), [101, 301])
        self.assertEqual(MOD.trap_promotion_xp_grants(0x05, 1, 2, 100, 300), [301])
        self.assertEqual(MOD.trap_promotion_xp_grants(0x05, 2, 2, 100, 300), [])

    def test_ai_hyperbolic_normalization_combination_and_spell_scoring(self) -> None:
        self.assertAlmostEqual(MOD.ai_normalize_factor(50, 50.0, 20.0), 0.0, places=7)
        self.assertAlmostEqual(MOD.ai_normalize_factor(70, 50.0, 20.0), 0.5, places=7)
        self.assertAlmostEqual(MOD.ai_normalize_factor(30, 50.0, 20.0), -0.5, places=7)
        self.assertAlmostEqual(MOD.ai_normalize_factor(70, 50.0, 20.0, invert=True), -0.5, places=7)

        centers = {125: 50.0, 126: 10.0, 127: 10.0}
        spreads = {125: 20.0, 126: 10.0, 127: 15.0}
        w, acc = MOD.ai_combine_factor(125, 70, 2.0, 0.0, 0.0, centers, spreads)
        self.assertAlmostEqual(w, 2.0, places=7)
        self.assertAlmostEqual(acc, 0.5, places=7)

        w2, acc2 = MOD.ai_combine_factor(-126, 20, 1.0, w, acc, centers, spreads)
        expected = math.tanh((2.0 * math.atanh(0.5) + 1.0 * math.atanh(-0.5)) / 3.0)
        self.assertAlmostEqual(w2, 3.0, places=7)
        self.assertAlmostEqual(acc2, expected, places=7)

        self.assertEqual(
            MOD.ai_score_spell_cast(
                mana_fp8=50 << 8,
                cast_range=201,
                spell_mana_cost=10,
                cast_count=1,
                spell_prior_p=1.0,
                rng_raw=50,
                total_weight=1.0,
                score=0.5,
                centers=centers,
                spreads=spreads,
            ),
            -1.0,
        )

        self.assertAlmostEqual(MOD.ai_bayes_prior_transform(0.25, 1.0), 0.25, places=7)
        self.assertAlmostEqual(MOD.ai_bayes_prior_transform(0.0, 3.0), 0.5, places=7)

        self.assertAlmostEqual(MOD.ai_apply_personality_bias(0.4, 100), 0.4, places=7)
        self.assertAlmostEqual(MOD.ai_apply_personality_bias(0.4, 0), -1.0, places=7)
        self.assertAlmostEqual(MOD.ai_apply_personality_bias(0.0, 150), 0.5, places=7)

    def test_section_b_totem_headroom_and_circle_spans(self) -> None:
        self.assertEqual(MOD.ai_totem_hazard_headroom(65), 7)
        self.assertEqual(MOD.ai_totem_hazard_headroom(70), 7)
        self.assertEqual(MOD.ai_totem_hazard_headroom(92), 7)
        self.assertEqual(MOD.ai_totem_hazard_headroom(69), 6)
        self.assertEqual(MOD.ai_totem_hazard_headroom(91), 6)
        self.assertEqual(MOD.ai_totem_hazard_headroom(71), 0)

        min_y, rows = MOD.build_effect_circle_spans(3)
        self.assertEqual(min_y, -4)
        self.assertEqual(len(rows), 8)
        self.assertGreater(rows[0][0], rows[0][1])  # sentinel row -4 is empty
        # Row y=0 (index 4) spans [-3, 3]; rows y=+/-3 (index 1, 7) span [-1, 1] (corners excluded)
        self.assertEqual(rows[4], (-3, 3))
        self.assertEqual(rows[1], (-1, 1))
        self.assertEqual(rows[7], (-1, 1))

    def test_group4_strategic_tactical_spell_ai_formulas(self) -> None:
        # 0x0040EFF0 task evaluation deadlines (Kinds 6-14 + default)
        self.assertEqual(MOD.ai_task_evaluation_deadline(6, 100, 3), 126)
        self.assertEqual(MOD.ai_task_evaluation_deadline(7, 100, 3), 126)
        self.assertEqual(MOD.ai_task_evaluation_deadline(8, 100, 3), 146)
        self.assertEqual(MOD.ai_task_evaluation_deadline(9, 100, 5), 115)
        self.assertEqual(MOD.ai_task_evaluation_deadline(10, 100, 5), 110)
        self.assertEqual(MOD.ai_task_evaluation_deadline(11, 100, 3), 111)
        self.assertEqual(MOD.ai_task_evaluation_deadline(12, 100, 3), 121)
        self.assertEqual(MOD.ai_task_evaluation_deadline(13, 100, 5), 105)
        self.assertEqual(MOD.ai_task_evaluation_deadline(14, 100, 3), 116)
        self.assertEqual(MOD.ai_task_evaluation_deadline(99, 100, 3), 130)

        # 0x0052A3A0 wizard low-HP + danger > 0.5 boundary
        self.assertFalse(MOD.ai_wizard_is_critical_low_hp_and_danger(True, False, 50, 100, 5, 9))  # 5/10 == 0.5
        self.assertTrue(MOD.ai_wizard_is_critical_low_hp_and_danger(True, False, 50, 100, 6, 9))   # 6/10 > 0.5
        self.assertFalse(MOD.ai_wizard_is_critical_low_hp_and_danger(True, False, 51, 100, 99, 1))
        self.assertFalse(MOD.ai_wizard_is_critical_low_hp_and_danger(True, True, 20, 100, 99, 1))
        self.assertFalse(MOD.ai_wizard_is_critical_low_hp_and_danger(False, False, 20, 100, 99, 1))

        # 0x00523360 teleport regional danger sentinel 50 (0x32)
        self.assertEqual(MOD.ai_teleport_destination_danger(-1, [10, 20]), 50)
        self.assertEqual(MOD.ai_teleport_destination_danger(1, [10, 20]), 20)

        # 0x00419920 3D tile squared distance (dx/dy scale 32, dz scale 16)
        self.assertTrue(MOD.ai_within_tile_distance_3d((10, 10, 2), (10, 10, 6), 2))
        self.assertFalse(MOD.ai_within_tile_distance_3d((10, 10, 2), (10, 10, 7), 2))
        self.assertTrue(MOD.ai_within_tile_distance_3d((0, 0, 2), (63, 0, 2), 1, (64, 64, 16), True))

        # 0x00415300 roam 4-mode stand/water switch
        self.assertTrue(MOD.ai_roam_support_mode_ok(0, False, 0, 5, 2))
        self.assertTrue(MOD.ai_roam_support_mode_ok(1, True, 0, 5, 2))
        self.assertFalse(MOD.ai_roam_support_mode_ok(1, False, 0, 5, 2))
        self.assertTrue(MOD.ai_roam_support_mode_ok(2, False, 5, 5, 2))
        self.assertFalse(MOD.ai_roam_support_mode_ok(2, False, 4, 5, 2))
        self.assertTrue(MOD.ai_roam_support_mode_ok(3, False, 4, 5, 2))
        self.assertTrue(MOD.ai_roam_support_mode_ok(3, False, 3, 5, 2))
        self.assertFalse(MOD.ai_roam_support_mode_ok(3, False, 2, 5, 2))
        self.assertFalse(MOD.ai_roam_support_mode_ok(3, False, 5, 5, 2))

    def test_negative_controls_detect_corrupted_anchor_and_extra_door_table_reader(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp) / "Chaos.exe"
            buf = bytearray(MOD.TEXT_RAW_START + MOD.TEXT_RAW_SIZE)
            for _, va, hex_bytes in MOD.ANCHOR_SPECS:
                raw = MOD.TEXT_RAW_START + (va - MOD.TEXT_VA_START)
                b = bytes.fromhex(hex_bytes)
                buf[raw : raw + len(b)] = b
            buf[MOD.TEXT_RAW_START + (0x0040EA00 - MOD.TEXT_VA_START)] ^= 0xFF
            buf[MOD.TEXT_RAW_START + 0x20 : MOD.TEXT_RAW_START + 0x24] = struct.pack(
                "<I", MOD.G_DOOR_TABLE_PTR_VA
            )
            fake.write_bytes(buf)

            res = MOD.verify_pe32_binary(fake)
            self.assertFalse(res["ok"])
            self.assertFalse(res["anchors"]["ai_combine_factor_norm"]["ok"])
            self.assertFalse(res["door_open_anim_and_sound_write_only"])
            self.assertTrue(any("g_doorTablePtr xrefs mismatch" in e for e in res["errors"]))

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
            f"live doors/traps/ai.cfg verification failed: {report['binary']['errors'] + report['configs']['errors']}",
        )
        self.assertTrue(report["binary"]["door_open_anim_and_sound_write_only"])
        self.assertTrue(report["configs"]["doors_open_anim_key_mismatch_confirmed"])
        self.assertEqual(report["binary"]["ai_loader_slot_count"], 130)
        self.assertEqual(report["configs"]["ai_cfg_populated_count"], 58)
        self.assertEqual(report["configs"]["ai_cfg_empty_count"], 72)


if __name__ == "__main__":
    unittest.main()
