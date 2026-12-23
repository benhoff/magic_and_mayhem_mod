#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-combat-lt100b-helpers.py (Batch 4: 12 functions, 292 B)."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = ROOT / "tools" / "verify-pe32-combat-lt100b-helpers.py"


def _load_verifier():
    spec = importlib.util.spec_from_file_location("verify_combat_lt100b", VERIFIER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


V = _load_verifier()


class TestPe32CombatLt100bHelpers(unittest.TestCase):
    def test_anim_asset_and_selection_and_simple_creature_accessors(self) -> None:
        # 0x00464b90: AnimAsset::SetSpriteCollection (+0x110)
        asset = V.AnimAsset()
        asset.set_sprite_collection(0x006A28F8)
        self.assertEqual(asset.sprite_collection_110, 0x006A28F8)

        # 0x005075a0: Creature::GetPrimarySelected ([0x006e9848])
        self.assertEqual(V.get_primary_selected_creature(0), 0)
        self.assertEqual(V.get_primary_selected_creature(0x00712340), 0x00712340)

        # 0x005155d0 / 0x005183e0 / 0x0051fef0: facing (+0x608), block7c (+0x7c), overlay (+0x7cd)
        creature = V.CreatureState(facing_608=5, overlay_mode_7cd=3)
        self.assertEqual(creature.get_facing(), 5)
        self.assertEqual(creature.get_overlay_mode_7cd(), 3)
        creature.set_block_7c_flag(1)
        self.assertEqual(creature.block_flag_7c, 1)
        creature.set_block_7c_flag(0)
        self.assertEqual(creature.block_flag_7c, 0)

    def test_melee_reach_forwarder_and_saved_cell_match(self) -> None:
        # 0x0050bd40 forwards (target, this->x, this->y, this->z) to 0x0050bd60
        seen: list[tuple[object, int, int, int]] = []

        def fake_reach_from(target: object, x: int, y: int, z: int) -> int:
            seen.append((target, x, y, z))
            return 1

        creature = V.CreatureState(tile_x_08=12, tile_y_0c=19, tile_z_10=3)
        target = object()
        self.assertEqual(
            creature.is_target_in_melee_reach_at_current_tile(target, fake_reach_from),
            1,
        )
        self.assertEqual(seen, [(target, 12, 19, 3)])

        # 0x00520650 compares (+0x96b, +0x96f, +0x973) exactly
        creature.saved_cell_x_96b = 14
        creature.saved_cell_y_96f = 22
        creature.saved_cell_z_973 = 2
        self.assertTrue(creature.matches_saved_cell_96b(14, 22, 2))
        self.assertFalse(creature.matches_saved_cell_96b(15, 22, 2))
        self.assertFalse(creature.matches_saved_cell_96b(14, 23, 2))
        self.assertFalse(creature.matches_saved_cell_96b(14, 22, 3))

    def test_coupled_flag69c_and_nav_region_reset(self) -> None:
        # Coupled pair: 0x0051bc90 -> 0x00542ca0
        nav_mgr = V.NavRegionManager(
            regions=[
                V.NavRegion(field_210=7, other_tag=11),
                V.NavRegion(field_210=42, other_tag=22),
                V.NavRegion(field_210=99, other_tag=33),
            ]
        )
        creature = V.CreatureState(flag_69c=1)

        # Writing 0 stores +0x69c = 0 and skips 0x00542ca0
        triggered = creature.set_flag_69c_and_maybe_reset_nav_regions(0, nav_mgr)
        self.assertFalse(triggered)
        self.assertEqual(creature.flag_69c, 0)
        self.assertEqual([r.field_210 for r in nav_mgr.regions], [7, 42, 99])

        # Writing nonzero stores +0x69c and clears field_210 across all regions without touching other fields
        triggered = creature.set_flag_69c_and_maybe_reset_nav_regions(1, nav_mgr)
        self.assertTrue(triggered)
        self.assertEqual(creature.flag_69c, 1)
        self.assertEqual([r.field_210 for r in nav_mgr.regions], [0, 0, 0])
        self.assertEqual([r.other_tag for r in nav_mgr.regions], [11, 22, 33])

        # 0x00542ca0 count <= 0 early-exit guard
        empty_mgr = V.NavRegionManager(
            regions=[V.NavRegion(field_210=5)], reported_count=0
        )
        self.assertEqual(empty_mgr.reset_all_field_210(), 0)
        self.assertEqual(empty_mgr.regions[0].field_210, 5)
        neg_mgr = V.NavRegionManager(
            regions=[V.NavRegion(field_210=5)], reported_count=-2
        )
        self.assertEqual(neg_mgr.reset_all_field_210(), 0)
        self.assertEqual(neg_mgr.regions[0].field_210, 5)

    def test_spell_hit_overlay_occupancy_cursor_and_order_stack(self) -> None:
        # 0x00522830: stride 0x114 = 276 B, 0x00464ca0 before 0x00464cb0(seq, 0), sets +0x889 = 1
        creature = V.CreatureState()
        base = 0x01000000
        set_ptr = creature.start_spell_hit_overlay_859(
            anim_table_base_6894a0=base,
            anim_index_2f0=17,
            anim_set_index_2f4=5,
        )
        self.assertEqual(set_ptr, base + 5 * 0x114)
        self.assertEqual(creature.hit_overlay_anim_859.anim_set_ptr_1c, base + 5 * 0x114)
        self.assertEqual(creature.hit_overlay_anim_859.sequence_id_00, 17)
        self.assertEqual(creature.hit_overlay_anim_859.play_arg_flag, 0)
        self.assertEqual(creature.hit_overlay_active_889, 1)
        self.assertEqual(
            creature.hit_overlay_anim_859.call_log,
            [("0x00464ca0", (base + 5 * 0x114,)), ("0x00464cb0", (17, 0))],
        )

        # 0x0052b0b0: CreaturePool::ResetOccupancyListCursor ([+0x9c] = *[+0x94])
        first = V.ListNode(node_id=10)
        sentinel = V.ListNode(node_id=0, next_node=first)
        first.next_node = sentinel
        pool = V.CreaturePoolCursor(sentinel_94=sentinel, cursor_9c=sentinel)
        self.assertIs(pool.reset_cursor(), first)
        self.assertIs(pool.cursor_9c, first)

        # 0x0054de10: OrderPresentationStack::GetTopEntry ([+0x4 + 4*[+0x80]])
        stack = V.OrderPresentationStack(default_slot_04=0, entries=[])
        self.assertEqual(stack.get_top_entry(), 0)
        stack.entries.append(8)
        self.assertEqual(stack.get_top_entry(), 8)
        stack.entries.extend([9, 10])
        self.assertEqual(stack.get_top_entry(), 10)
        stack.entries.pop()
        self.assertEqual(stack.get_top_entry(), 9)

    def test_pe32_binary_full_body_anchors(self) -> None:
        self.assertEqual(len(V.ANCHOR_SPECS), 12)
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").is_file():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").is_file():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        pe = V.verify_pe32_binary(media / "Chaos.exe")
        self.assertTrue(pe["ok"], pe["errors"])
        self.assertEqual(pe["anchor_verified_count"], 12)
        self.assertEqual(pe["total_anchor_bytes"], 292)


if __name__ == "__main__":
    unittest.main()
