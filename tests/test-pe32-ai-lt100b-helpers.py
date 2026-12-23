#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-ai-lt100b-helpers.py (Batch 1: 35 AI functions, 1,246 B)."""

from __future__ import annotations

import importlib.util
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = ROOT / "tools" / "verify-pe32-ai-lt100b-helpers.py"


def _load_verifier():
    spec = importlib.util.spec_from_file_location("verify_ai_lt100b_helpers", VERIFIER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


V = _load_verifier()


class TestPe32AiLt100bHelpers(unittest.TestCase):
    def test_owner_group_ctor_add_count_next_0x00417300_to_0x00407990(self) -> None:
        g = V.init_owner_group(owner="brain0", tag=0x2A)
        self.assertEqual(g.owner, "brain0")
        self.assertEqual(g.tag, 0x2A)
        self.assertEqual(g.cursor_free, [True] * 8)

        m1 = V.OwnerGroupMember(1, filtered_35=0, visibility_89=0, flag_7c=1, flag_108=0)
        m2 = V.OwnerGroupMember(2, filtered_35=1, visibility_89=5, flag_7c=0, flag_108=0)
        m3 = V.OwnerGroupMember(3, filtered_35=1, visibility_89=20, flag_7c=1, flag_108=1)

        self.assertTrue(g.add_member(m1))
        self.assertFalse(g.add_member(m1))  # already assigned (+0x39 != 0)
        self.assertTrue(g.add_member(m2))
        self.assertTrue(g.add_member(m3))

        # Locked group (+0x35 != 0) refuses new member.
        g.locked_35 = 1
        m4 = V.OwnerGroupMember(4)
        self.assertFalse(g.add_member(m4))
        self.assertIsNone(m4.group)
        g.locked_35 = 0

        # Threshold 10 filters m2 (filtered_35=1, visibility_89=5 < 10) while keeping m1 and m3.
        self.assertEqual(g.count_members(threshold=10), 2)
        self.assertEqual(g.count_members(threshold=0), 3)
        self.assertEqual(g.cursor_free, [True] * 8)

    def test_owner_group_threshold_and_predicates_0x00407bc0_0x0040abd0_0x0040ac20(self) -> None:
        g = V.init_owner_group(owner="brain1", tag=1)
        g.add_member(V.OwnerGroupMember(1, filtered_35=1, visibility_89=15, flag_7c=1, flag_108=0))
        g.add_member(V.OwnerGroupMember(2, filtered_35=1, visibility_89=30, flag_7c=0, flag_108=1))

        global_thresh = [99]
        self.assertTrue(g.has_any_at_threshold(25, global_thresh))
        self.assertEqual(global_thresh[0], 99)  # restored
        self.assertFalse(g.has_any_at_threshold(31, global_thresh))
        self.assertEqual(global_thresh[0], 99)  # restored
        self.assertEqual(g.cursor_free, [True] * 8)  # drained cleanly

        self.assertTrue(g.has_unflagged_7c(threshold=20))
        self.assertFalse(g.has_unflagged_7c(threshold=35))
        self.assertTrue(g.has_flagged_108(threshold=20))
        self.assertFalse(g.has_flagged_108(threshold=35))
        self.assertEqual(g.cursor_free, [True] * 8)

    def test_ai_ctors_and_defaults_group_b(self) -> None:
        self.assertEqual(
            V.init_owner_knowledge_entry(),
            {"0x1c": 0, "0x20": 0, "0x24": 0, "0x28": 0, "0x2c": 0},
        )
        self.assertEqual(V.init_owner_knowledge_slot(), {"0x24": 1, "0x28": -1, "0x2c": 0})
        self.assertEqual(V.init_zero_dwords(6), [0] * 6)
        self.assertEqual(V.init_zero_dwords(3), [0] * 3)
        self.assertEqual(V.init_zero_dwords(5), [0] * 5)
        self.assertEqual(
            V.init_stand_search_state(),
            {"0x00": 5, "0x0c": 0, "0x10": 0, "0x14": 0, "0x18": 0},
        )
        self.assertEqual(
            V.init_route_request_header(),
            {"0x00": 0, "0x04": 0, "0x08": 0, "0x0c": 0, "0x14": 0, "0x18": 5},
        )
        self.assertEqual(
            V.init_regional_eval_state(),
            {
                "0x00": 0x7FFFFFFF,
                "0x04": 0,
                "0x08": 5,
                "0x14": 0,
                "0x18": 0,
                "0x1c": 0,
                "0x20": 0,
            },
        )
        params = V.init_ai_task_params()
        self.assertEqual(len(params), 0x3F)
        for i in (0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11):
            self.assertEqual(params[i], -1)
        self.assertEqual(params[10], 1)
        self.assertEqual(params[12], 7)
        self.assertTrue(all(w == 0 for w in params[13:]))

    def test_brain_creature_army_helpers_group_c(self) -> None:
        # 0x00413310 regional danger dispatch
        self.assertEqual(
            V.creature_get_regional_danger_for_owner(2, 2, [10, 20, 30], lambda: 99),
            99,
        )
        self.assertEqual(
            V.creature_get_regional_danger_for_owner(2, 1, [10, 20, 30], lambda: 99),
            20,
        )

        # 0x00477020 / 0x00477040 stride-29 brain eval slot table
        buf = bytearray(0x10 + 4 * 29)
        V.brain_eval_set_slot_pending(buf, 2, 12345)
        slot2 = 0x10 + 2 * 29
        self.assertEqual(buf[slot2], 2)
        self.assertEqual(struct.unpack_from("<i", buf, slot2 + 0x19)[0], 12345)
        V.brain_eval_clear_slot(buf, 2)
        self.assertEqual(buf[slot2], 0)

        # 0x0052b190 / 0x0052b1a0 / 0x0052b210 CreaturePool AI iterator (stride 0xe4b)
        self.assertEqual(
            V.creature_pool_iterate_ai([0, 3, 10], capacity=5),
            [0, 3 * 0xE4B, None],
        )

        # 0x0052b880 visible alliance read
        vis = [0, 1, 1]
        ally = [1, 0, 1]
        self.assertEqual(V.army_get_visible_alliance_flag(0, vis, ally), 0)
        self.assertEqual(V.army_get_visible_alliance_flag(1, vis, ally), 0)
        self.assertEqual(V.army_get_visible_alliance_flag(2, vis, ally), 1)

    def test_pe32_binary_full_body_anchors(self) -> None:
        self.assertEqual(len(V.ANCHOR_SPECS), 35)
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").is_file():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").is_file():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        pe = V.verify_pe32_binary(media / "Chaos.exe")
        self.assertTrue(pe["ok"], pe["errors"])
        self.assertEqual(pe["anchor_verified_count"], 35)
        self.assertEqual(pe["total_anchor_bytes"], 1246)


if __name__ == "__main__":
    unittest.main()
