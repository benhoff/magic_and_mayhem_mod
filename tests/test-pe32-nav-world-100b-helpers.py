#!/usr/bin/env python3
"""Unit tests for Batch R3 100-249 B PE32 navigation, pathfinding, toroidal
movement, and world/map helpers (14 functions, 2,357 B)."""

from __future__ import annotations

import importlib.util
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = REPO_ROOT / "tools" / "verify-pe32-nav-world-100b-helpers.py"
_SPEC = importlib.util.spec_from_file_location(
    "verify_pe32_nav_world_100b_helpers", VERIFIER_PATH
)
assert _SPEC is not None and _SPEC.loader is not None
MOD = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(MOD)


class TestPe32NavWorld100bHelpers(unittest.TestCase):
    def test_pf_clearance_occupancy_and_region_setup(self) -> None:
        # 0x00483f80: SpanTracker reset
        spans = MOD.ref_span_tracker_realloc_reset_0x00483f80(3)
        self.assertEqual(spans, [(MOD.INT32_MAX, MOD.INT32_MIN)] * 3)

        # 0x004e1110: BitmaskGrid max 64-bit row popcount
        row0 = bytes([0xFF, 0x0F, 0, 0, 0, 0, 0, 0])  # 12 bits
        row1 = bytes([0xFF, 0xFF, 0x01, 0, 0, 0, 0, 0])  # 17 bits
        row2 = bytes(8)
        row3 = bytes([0x01, 0, 0, 0, 0, 0, 0, 0])
        self.assertEqual(
            MOD.ref_bitmask_grid_max_row_popcount_0x004e1110(1, row0 + row1 + row2 + row3),
            17,
        )
        self.assertEqual(MOD.ref_bitmask_grid_max_row_popcount_0x004e1110(0, b""), 0)

        # 0x004f45b0: wrapped tall terrain check
        tiles = {(0, 0, 2): 5}
        classes = {5: 8}
        self.assertTrue(
            MOD.ref_has_tall_terrain_in_footprint_0x004f45b0(
                63, 63, 2, 2, 64, 64, lambda x, y, z: tiles.get((x, y, z), 0), lambda t: classes.get(t, 0)
            )
        )
        self.assertFalse(
            MOD.ref_has_tall_terrain_in_footprint_0x004f45b0(
                63, 63, 2, 2, 64, 64, lambda x, y, z: tiles.get((x, y, z), 0), lambda t: 7
            )
        )

        # 0x004f5a40: footprint packing (flying iff +0x723!=0 || +0x5ec==14)
        self.assertEqual(MOD.ref_creature_pack_occupancy_0x004f5a40(0, 14, 1, 2, 3, 4, 9)[6], 1)
        self.assertEqual(MOD.ref_creature_pack_occupancy_0x004f5a40(0, 5, 1, 2, 3, 4, 9)[6], 0)

        # 0x00534310 & 0x0053aa30
        self.assertEqual(MOD.ref_tile_vis_alloc_bytes_0x00534310(64, 64), (4096, 24576))
        self.assertEqual(MOD.ref_nav_region_reset_counts_0x0053aa30(12)["region_stride"], 0x294)

    def test_mv_toroidal_adjacency_and_region_tile_validation(self) -> None:
        # 0x004ead30: wrapped Chebyshev 1-neighborhood
        self.assertTrue(MOD.ref_are_coords_chebyshev_adjacent_0x004ead30(0, 0, 2, 63, 63, 3, 64, 64))
        self.assertFalse(MOD.ref_are_coords_chebyshev_adjacent_0x004ead30(0, 0, 2, 62, 63, 2, 64, 64))
        self.assertFalse(MOD.ref_are_coords_chebyshev_adjacent_0x004ead30(5, 5, 2, 5, 5, 4, 64, 64))

        # 0x004ef5e0: linked rotation resolve (flag 0x08) and class-16 check
        cells = {0: (10, 0x08), 1: (11, 0x00)}
        hits = MOD.ref_validate_no_class16_tiles_0x004ef5e0(
            [(0, 0, 0), (1, 0, 0)],
            10,
            100,
            cells,
            lambda t: t + 100,
            lambda t: 16 if t == 110 else 4,
        )
        self.assertEqual(hits, [0])

    def test_world_relations_lists_unlink_and_event_mgr(self) -> None:
        # 0x00465570: symmetric 8x8 relation update skipping diagonal
        mat = [[0] * 8 for _ in range(8)]
        mat2 = MOD.ref_set_all_symmetric_relations_0x00465570(mat, 3, 2)
        self.assertEqual(mat2[3][3], 0)
        self.assertTrue(all(mat2[3][j] == 2 and mat2[j][3] == 2 for j in range(8) if j != 3))

        # 0x004a0d70: grow by +10 slots (0xa50 B) when free==0
        entries, free, grew = MOD.ref_named_string_list_append_0x004a0d70([], 0, 7, "foo", 99)
        self.assertEqual((entries, free, grew), ([(7, "foo", 99)], 9, 0xA50))

        # 0x00533250: unique append
        u1, ok1 = MOD.ref_region_tile_list_append_unique_0x00533250([], (1, 2, 3, 4))
        u2, ok2 = MOD.ref_region_tile_list_append_unique_0x00533250(u1, (1, 2, 3, 4))
        self.assertTrue(ok1)
        self.assertFalse(ok2)
        self.assertEqual(u2, [(1, 2, 3, 4)])

        # 0x00543de0: unlink head & set empty-cell dirty bit 0x80
        cell = {"tile": 0, "head2": 0xFFFF, "head4": 0xFFFF, "head6": 5, "flags8": 0, "flags_b": 0}
        pool = {5: {"active": 1, "next": 0xFFFF}}
        c_out, p_out = MOD.ref_world_object_unlink_from_cell_0x00543de0(5, cell, pool, lambda c: True)
        self.assertEqual(c_out["head6"], 0xFFFF)
        self.assertEqual(c_out["flags8"], 0x80)
        self.assertEqual(p_out[5]["next"], 0xFFFF)

        # 0x00544e00 & 0x0055a4c0
        regs = MOD.ref_assign_all_nav_regions_0x00544e00(
            [{"active": 1, "x": 3, "y": 4, "z": 1, "region": -1}, {"active": 0, "x": 0, "y": 0, "z": 0, "region": 9}],
            lambda x, y, z: x + y + z,
        )
        self.assertEqual(regs, [8, 9])
        self.assertEqual(MOD.ref_event_manager_layout_0x0055a4c0(10)["array_bytes"], 11480)

    def test_pe32_binary_full_body_anchors(self) -> None:
        exe_path = MOD.resolve_chaos_exe(None)
        if exe_path is None:
            self.skipTest("Chaos.exe not available locally")
        pe32 = MOD.verify_pe32_anchors(exe_path)
        self.assertTrue(pe32["ok"], pe32["errors"])
        self.assertEqual(pe32["anchor_verified_count"], 14)
        self.assertEqual(pe32["total_anchor_bytes"], 2357)


if __name__ == "__main__":
    unittest.main()
