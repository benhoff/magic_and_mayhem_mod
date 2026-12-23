#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-rendering-mapgen-lt100b-helpers.py (Batch 5: 31 functions, 1,332 B)."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = ROOT / "tools" / "verify-pe32-rendering-mapgen-lt100b-helpers.py"


def _load_verifier():
    spec = importlib.util.spec_from_file_location(
        "verify_rendering_mapgen_lt100b", VERIFIER_PATH
    )
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


V = _load_verifier()


class TestPe32RenderingMapgenLt100bHelpers(unittest.TestCase):
    def test_overlay_binders_spr_loaders_and_worldcell_group_a(self) -> None:
        # 0x0049a5f0: Effect::IsLightAffected
        flags = [0, 1, 0, 1]
        self.assertEqual(V.effect_is_light_affected(flags, 1), 1)
        self.assertEqual(V.effect_is_light_affected(flags, 2), 0)

        # 6 identical 68 B binders (0x0052b360..0x0052b4f0): stride 0x114 = 276 B
        self.assertEqual(len(V.OVERLAY_BINDER_TABLE), 6)
        base = 0x02000000
        for idx, (_fn_va, _mem_off, _cfg_off) in enumerate(V.OVERLAY_BINDER_TABLE):
            ptr, seq, flag = V.bind_overlay_anim(base, seq_id=idx + 10, anim_set_idx=idx)
            self.assertEqual(ptr, base + idx * 0x114)
            self.assertEqual(seq, idx + 10)
            self.assertEqual(flag, 0)

        # 3 lazy .SPR loaders (0x00549210, 0x00549690, 0x00549b00)
        for _fn_va, _slot_va, _str_va, expected_path in V.LAZY_SPR_LOADERS:
            slot = V.LazySpriteSlot(path=expected_path)
            self.assertEqual(slot.ensure_loaded(next_handle=0x1234), 0x1234)
            self.assertEqual(slot.ensure_loaded(next_handle=0x9999), 0x1234)
            self.assertEqual(slot.load_calls, [(expected_path, 2)])

        # 0x0054e6d0: RealmViewer::HasOtherEligibleWizardAtRegion
        eligible = [1, 0, 1, 1]
        regions = [5, 5, 7, 5]
        # Exclude index 0 -> index 1 is ineligible, index 3 is eligible at region 5 -> True
        self.assertTrue(
            V.realm_viewer_has_other_eligible_wizard(eligible, regions, 5, exclude_idx=0)
        )
        # Exclude index 2 at region 7 -> no other wizard at region 7 -> False
        self.assertFalse(
            V.realm_viewer_has_other_eligible_wizard(eligible, regions, 7, exclude_idx=2)
        )
        # Only ineligible wizard at region 5 if index 0 and 3 are ineligible
        self.assertFalse(
            V.realm_viewer_has_other_eligible_wizard([1, 0, 1, 0], regions, 5, exclude_idx=0)
        )

    def test_terrain_gen_rotation_parity_and_resets_group_b(self) -> None:
        gen = V.TerrainGeneratorModel()
        gen.reset_descriptors()
        self.assertEqual(len(gen.descriptors), 50)
        self.assertEqual(gen.descriptors[49].section, -1)

        # Populate descriptor 7 and load into carry via 0x0052f3a0
        gen.descriptors[7] = V.TerrainGenDescriptor(
            section=12, specific=0, special=1, placed=0, edges=[10, 20, 30, 40]
        )
        gen.reset_carry()
        self.assertEqual(gen.carry.rotation_39a0, 0)
        self.assertEqual(gen.carry.edges_39a4, [-1, -1, -1, -1])

        gen.load_descriptor_to_carry(7)
        self.assertEqual(gen.carry.section_3998, 12)
        self.assertEqual(gen.carry.descriptor_399c, 7)
        self.assertEqual(gen.carry.edges_39a4, [10, 20, 30, 40])

        # Exact parity check of 0x00531880 against reconstruction/rendering/terrain_selection.cpp:69
        # rotateRegionEdges(edges, r): result[(i + r) % 4] = edges[i]
        orig = [10, 20, 30, 40]
        for steps in (-3, 0, 1, 2, 3, 4, 5, 7):
            gen.reset_carry()
            gen.load_descriptor_to_carry(7)
            gen.rotate_carry_cw(steps)
            effective_r = 0 if steps <= 0 else (steps % 4)
            expected = [0, 0, 0, 0]
            for i in range(4):
                expected[(i + effective_r) % 4] = orig[i]
            self.assertEqual(gen.carry.edges_39a4, expected, f"steps={steps}")
            self.assertEqual(gen.carry.rotation_39a0, effective_r, f"steps={steps}")

        # 0x0052d480 5x5 column-major stride-37 grid cell reset + 0x00532d80 base
        self.assertEqual(gen.get_grid_base_offset(), 0x39B4)
        off = gen.reset_grid_cell(col=3, row=2)
        self.assertEqual(off, 0x39B4 + (3 * 5 + 2) * 37)
        self.assertEqual(gen.grid[17].occupied, 0)
        self.assertEqual(gen.grid[17].dwords, [-1] * 9)

    def test_fp_flag_path_nodes_group_c(self) -> None:
        fp = V.FpFlagPathModel(
            path_count_10=2,
            point_counts_14=[3, 2, 0, 0, 0, 0, 0, 0],
            point_offsets_34=[0, 3, 0, 0, 0, 0, 0, 0],
            flag_positions_54=[(10, 20), (30, 40), (50, 60), (70, 80)],
            busy_flags_74=[1, 1, 1, 1],
            points_84=[(1, 2), (3, 4), (5, 6), (7, 8), (9, 10)],
        )
        # 0x004a2c30: point count
        self.assertEqual(fp.get_point_count(0), 3)
        self.assertEqual(fp.get_point_count(1), 2)

        # 0x004a2cb0: release busy flag matching coords
        self.assertIsNone(fp.release_slot_by_coords(10, 99))
        self.assertEqual(fp.busy_flags_74, [1, 1, 1, 1])
        self.assertEqual(fp.release_slot_by_coords(50, 60), 2)
        self.assertEqual(fp.busy_flags_74, [1, 1, 0, 1])

        # 0x004a2cf0: last point getter (offset + count - 1), (-1,-1) on OOB or null points
        self.assertEqual(fp.get_last_point(0), (5, 6))
        self.assertEqual(fp.get_last_point(1), (9, 10))
        self.assertEqual(fp.get_last_point(2), (-1, -1))
        fp.points_84 = None
        self.assertEqual(fp.get_last_point(0), (-1, -1))

    def test_voxel_table_and_score_list_group_d(self) -> None:
        # 0x004a0d10: unsigned bounds check + stride 12 + fallback to entry 0
        self.assertEqual(V.blast_voxel_table_entry_addr(0x10000, 100, 0), 0x10000)
        self.assertEqual(V.blast_voxel_table_entry_addr(0x10000, 100, 5), 0x10000 + 60)
        self.assertEqual(V.blast_voxel_table_entry_addr(0x10000, 100, 100), 0x10000)
        self.assertEqual(V.blast_voxel_table_entry_addr(0x10000, 100, -1), 0x10000)

        # 0x004a0d40 / 0x004a0e10 / 0x004a0e30 / 0x004a0e50 / 0x004a0e80
        sl = V.ScoreListModel.construct(allocated_buf=0x20000)
        self.assertEqual(V.SCORE_LIST_ALLOC_BYTES, 10 * 0x108)
        self.assertEqual((sl.used_04, sl.free_08), (0, 10))
        self.assertEqual(sl.get_item_addr(0), 0)
        self.assertEqual(sl.sum_scores(), 0)

        sl.scores = [150, 250, 75]
        sl.used_04 = 3
        sl.free_08 = 7
        self.assertEqual(sl.get_item_addr(0), 0x20000)
        self.assertEqual(sl.get_item_addr(2), 0x20000 + 2 * 0x108)
        self.assertEqual(sl.get_item_addr(3), 0)
        self.assertEqual(sl.sum_scores(), 475)

        sl.clear()
        self.assertEqual((sl.used_04, sl.free_08), (0, 10))

        sl.destroy()
        self.assertEqual((sl.buf_ptr, sl.used_04, sl.free_08), (0, 0, 0))
        self.assertEqual(sl.freed_ptrs, [0x20000, 0])

    def test_pe32_binary_full_body_anchors(self) -> None:
        self.assertEqual(len(V.ANCHOR_SPECS), 31)
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").is_file():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").is_file():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        pe = V.verify_pe32_binary(media / "Chaos.exe")
        self.assertTrue(pe["ok"], pe["errors"])
        self.assertEqual(pe["anchor_verified_count"], 31)
        self.assertEqual(pe["total_anchor_bytes"], 1332)
        for info in pe["spr_strings"].values():
            self.assertTrue(info["ok"], info)


if __name__ == "__main__":
    unittest.main()
