#!/usr/bin/env python3
"""Unit tests for the final 19 recovered 100-249 B PE32 helpers across
R4 (RS/RE/FX), R5 (AU), and R6 (GP) (2,699 B)."""

from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = REPO_ROOT / "tools" / "verify-pe32-final-100b-helpers.py"
_SPEC = importlib.util.spec_from_file_location(
    "verify_pe32_final_100b_helpers", VERIFIER_PATH
)
assert _SPEC is not None and _SPEC.loader is not None
MOD = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(MOD)


class TestPe32Final100bHelpers(unittest.TestCase):
    def test_rs_worldcell_anim_and_sprite_helpers(self) -> None:
        # 0x00465370
        res = MOD.ref_anim_seek_to_frame_0x00465370(
            [(1, 11), (0, 0), (2, 22), (0, 0)], 3
        )
        self.assertEqual(res, {"cursor": 3, "keyframe_idx": 1, "f0c": 11, "f14": 22})

        # 0x00505aa0, 0x0051faa0, 0x00520540, 0x0052b0c0, 0x0052b2e0
        tables = {0: [(1, 2)], 1: [(3, 4)], 2: [(5, 6)]}
        self.assertEqual(MOD.ref_get_rotated_attach_offset_0x00505aa0(2, 0, tables), (5, 6))
        self.assertIsNone(MOD.ref_get_rotated_attach_offset_0x00505aa0(3, 0, tables))
        self.assertEqual(MOD.ref_clamp_sprite_frame(5, 4), 0)
        self.assertEqual(MOD.ref_clamp_sprite_frame(4, 4), 4)
        self.assertEqual(MOD.ref_special_attach_offsets_0x00520540(10, 20, 30, -2, 3), (8, 38))
        self.assertEqual(
            MOD.ref_creature_pool_next_at_tile_0x0052b0c0(
                [{"id": 1, "x": 1, "y": 2, "z": 3}, {"id": 2, "x": 4, "y": 5, "z": 6}],
                4, 5, 6,
            ),
            2,
        )
        self.assertEqual(MOD.ref_bind_dual_anim_slots_0x0052b2e0(10), (13, 12))

    def test_re_and_fx_mapgen_pixel_and_trail_helpers(self) -> None:
        # 0x005318e0: wrapped E/N/S/W compass steps
        self.assertEqual(MOD.ref_step_wrapped_grid_coord_0x005318e0("E", 4, 5, 5), 0)
        self.assertEqual(MOD.ref_step_wrapped_grid_coord_0x005318e0("N", 0, 5, 5), 4)
        self.assertEqual(MOD.ref_step_wrapped_grid_coord_0x005318e0("S", 4, 5, 5), 0)
        self.assertEqual(MOD.ref_step_wrapped_grid_coord_0x005318e0("W", 0, 5, 5), 4)
        self.assertEqual(MOD.ref_step_wrapped_grid_coord_0x005318e0("X", 2, 5, 5), 0)

        # 0x00531980: column-major 5x5 grid stride 37
        self.assertEqual(MOD.ref_commit_candidate_cell_index_0x00531980(2, 3), 13 * 37)

        # 0x00546030: LightColor quantization (555 vs 565)
        self.assertEqual(MOD.ref_light_color_quantize_0x00546030(255, 255, 255, 100, True), (31, 31, 31))
        self.assertEqual(MOD.ref_light_color_quantize_0x00546030(255, 255, 255, 100, False), (31, 63, 31))

        # 0x00555e20 & 0x0057d560: RGB888 -> 555/565 & 565 -> 555 conversion
        p555 = MOD.ref_pack_rgb888_to_16bit_0x00555e20(0xFF, 0xFF, 0xFF, True)
        p565 = MOD.ref_pack_rgb888_to_16bit_0x00555e20(0xFF, 0xFF, 0xFF, False)
        self.assertEqual(p555, 0x7FFF)
        self.assertEqual(p565, 0xFFFF)
        self.assertEqual(MOD.ref_convert_pixel_565_to_555_0x0057d560(p565), 0x7FFF)

        # 0x0049bd20: stale effect unlink predicate
        self.assertFalse(MOD.ref_effect_should_unlink_0x0049bd20(1, (1, 2, 3), (1, 2, 3)))
        self.assertTrue(MOD.ref_effect_should_unlink_0x0049bd20(0, (1, 2, 3), (1, 2, 3)))
        self.assertTrue(MOD.ref_effect_should_unlink_0x0049bd20(1, (1, 2, 3), (1, 2, 4)))

    def test_au_and_gp_helpers(self) -> None:
        # 0x00570480: wizard vs creature melee attack cues
        self.assertEqual(MOD.ref_play_melee_attack_cue_0x00570480(1, 0, 0), 450)
        self.assertEqual(MOD.ref_play_melee_attack_cue_0x00570480(1, 25, 3), 1100)
        self.assertEqual(MOD.ref_play_melee_attack_cue_0x00570480(1, 5, 0), 404)
        self.assertIsNone(MOD.ref_play_melee_attack_cue_0x00570480(0, 5, 0))

        # 0x00570510: 30-axis melee impact index mapping
        self.assertEqual(MOD.ref_melee_impact_matrix_index_0x00570510(0, 2), 2)
        self.assertEqual(MOD.ref_melee_impact_matrix_index_0x00570510(26, 3), 26)
        self.assertEqual(MOD.ref_melee_impact_matrix_index_0x00570510(5, 0), 7)

        # 0x00570da0: local-only Hero (286) & Faun (265) move-order cues
        self.assertEqual(MOD.ref_play_move_order_cue_0x00570da0(1, 1, 1, 5), 286)
        self.assertEqual(MOD.ref_play_move_order_cue_0x00570da0(1, 1, 1, 19), 265)
        self.assertIsNone(MOD.ref_play_move_order_cue_0x00570da0(1, 2, 1, 5))
        self.assertIsNone(MOD.ref_play_move_order_cue_0x00570da0(1, 1, 1, 7))

        # 0x00590310: 19 demo-allowed IDs + capacity check
        self.assertEqual(len(MOD.DEMO_ALLOWED_IDS), 19)
        self.assertEqual(MOD.ref_wizard_spell_list_append_0x00590310(True, [], 4, 2), (False, []))
        self.assertEqual(MOD.ref_wizard_spell_list_append_0x00590310(True, [], 4, 0x57), (True, [0x57]))
        self.assertEqual(MOD.ref_wizard_spell_list_append_0x00590310(False, [1], 1, 2), (False, [1]))

        # 0x00593b10: 42-slot inventory append
        ok, slots = MOD.ref_wizard_record_append_inv_0x00593b10([], (1, 2, 3, 4, 5))
        self.assertTrue(ok)
        self.assertEqual(slots, [(1, 2, 3, 4, 5)])
        ok_full, _ = MOD.ref_wizard_record_append_inv_0x00593b10([(0, 0, 0, 0, 0)] * 42, (1, 2, 3, 4, 5))
        self.assertFalse(ok_full)

    def test_pe32_binary_full_body_anchors(self) -> None:
        exe_path = MOD.resolve_chaos_exe(None)
        if exe_path is None:
            self.skipTest("Chaos.exe not available locally")
        pe32 = MOD.verify_pe32_anchors(exe_path)
        self.assertTrue(pe32["ok"], pe32["errors"])
        self.assertEqual(pe32["anchor_verified_count"], 19)
        self.assertEqual(pe32["total_anchor_bytes"], 2699)


if __name__ == "__main__":
    unittest.main()
