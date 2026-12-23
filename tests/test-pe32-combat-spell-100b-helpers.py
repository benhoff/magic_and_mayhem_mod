#!/usr/bin/env python3
"""Unit tests for Batch R2 100-249 B PE32 combat, order, inventory, spell,
named-entity tracker, and projectile helpers (14 functions, 2,235 B)."""

from __future__ import annotations

import importlib.util
import struct
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = REPO_ROOT / "tools" / "verify-pe32-combat-spell-100b-helpers.py"
_SPEC = importlib.util.spec_from_file_location(
    "verify_pe32_combat_spell_100b_helpers", VERIFIER_PATH
)
assert _SPEC is not None and _SPEC.loader is not None
MOD = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(MOD)


class TestPe32CombatSpell100bHelpers(unittest.TestCase):
    def test_mana_and_inventory_helpers(self) -> None:
        # 0x00507c20: local real wizard updates HUD and fills 8 fixed-point pools
        m, hud, pools = MOD.ref_set_max_mana_0x00507c20(24, 1, 1, 0, 50)
        self.assertEqual(m, 50)
        self.assertTrue(hud)
        self.assertEqual(pools, [50 << 8] * 8)
        # Illusion wizard does NOT update HUD
        _, hud_ill, _ = MOD.ref_set_max_mana_0x00507c20(24, 1, 1, 1, 50)
        self.assertFalse(hud_ill)

        # 0x00509ad0 & 0x0051d570: potion 19 slot scan, MP opcode 8, SP depletion
        slots = [
            {"item_id": 5, "charges": 2, "active": 1},
            {"item_id": 0x13, "charges": 1, "active": 1},
        ]
        kind, pkt = MOD.ref_use_first_potion19_0x0051d570(7, slots, 2, 1, 1, 2)
        self.assertEqual(kind, "mp_packet")
        self.assertEqual(pkt, struct.pack("<IIIBB", 0, 8, 0x0E, 7, 1))

        kind_sp, res = MOD.ref_use_first_potion19_0x0051d570(7, slots, 2, 1, 1, 1)
        self.assertEqual(kind_sp, "sp_use")
        self.assertEqual(res, (1, True, True, 1))
        self.assertEqual(slots[1]["active"], 0)
        self.assertEqual(slots[1]["charges"], 0)

    def test_orders_melee_release_and_species_init(self) -> None:
        # 0x0050af10: dedup + MP opcode 7 (14 B) + SP dispatch
        self.assertEqual(
            MOD.ref_issue_attack_creature_order_0x0050af10(
                3, 8, (0, 0, 0, 0, 0), 9, 99, 2
            ),
            ("noop", None),
        )
        self.assertEqual(
            MOD.ref_issue_attack_creature_order_0x0050af10(
                3, 1, (3, 0, 99, 0, 0), 9, 99, 2
            ),
            ("noop", None),
        )
        self.assertEqual(
            MOD.ref_issue_attack_creature_order_0x0050af10(
                3, 1, (2, 0, 0, 0, 0), 9, 99, 2
            ),
            ("mp_packet", struct.pack("<IIIBB", 0, 7, 0x0E, 3, 9)),
        )

        # 0x0050cc10: dedup + MP opcode 10 (19 B) + SP dispatch
        self.assertEqual(
            MOD.ref_issue_attack_coord_order_0x0050cc10(
                4, 1, (4, 10, 20, 2, 0), 10, 20, 2, 2
            ),
            ("noop", None),
        )
        self.assertEqual(
            MOD.ref_issue_attack_coord_order_0x0050cc10(
                4, 1, (1, 0, 0, 0, 0), 10, 20, 2, 2
            ),
            ("mp_packet", struct.pack("<IIIBHHH", 0, 10, 0x13, 4, 10, 20, 2)),
        )
        self.assertEqual(
            MOD.ref_issue_attack_coord_order_0x0050cc10(
                4, 1, (1, 0, 0, 0, 0), 10, 20, 2, 1
            ),
            ("sp_dispatch", (10, 20, 2)),
        )

        # 0x00517820: action 10 (+0x64c) vs action 20 (+0x6a8), clamped at >= 0
        lock, counts = MOD.ref_release_melee_engagement_0x00517820(
            1, 10, 1, 2, [0, 1, 3]
        )
        self.assertEqual((lock, counts), (0, [0, 0, 3]))
        lock2, counts2 = MOD.ref_release_melee_engagement_0x00517820(
            1, 20, 1, 0, [0, 1, 3]
        )
        self.assertEqual((lock2, counts2), (0, [0, 1, 3]))

        # 0x00522250: Wraith (13) gets stealth 100; illusion scales HP (min 1) & combat=1
        sdef = {"hp": 40, "combat": 12, "stat_3c": 3, "stat_28": 8, "stat_14": 6}
        wraith = MOD.ref_init_stats_from_species_0x00522250(13, 2, 0, sdef, 25)
        self.assertEqual(wraith["stealth_8c"], 100)
        self.assertEqual(wraith["def_offset"], 13 * 1481)
        self.assertEqual(wraith["hp"], 40)
        ill = MOD.ref_init_stats_from_species_0x00522250(5, 2, 1, {"hp": 2, "combat": 9, "stat_3c": 1, "stat_28": 4, "stat_14": 2}, 10)
        self.assertEqual(ill["stealth_8c"], 0)
        self.assertEqual(ill["hp"], 1)  # clamped from 0 to 1
        self.assertEqual(ill["combat_f8"], 1)

        # 0x005240b0 & 0x0052d110: toroidal wrapping
        self.assertEqual(
            MOD.ref_order_snapshot_construct_wrapped_0x005240b0(4, -3, 66, 2, 99, 64, 64),
            (4, 61, 2, 2, 99),
        )
        ev = MOD.ref_combat_event_copy_wrapped_0x0052d110(
            {"f00": 1, "x04": -1, "y08": 65, "z0c": 3, "f10": 4, "x14": 64, "y18": -2, "z1c": 5, "f20": 6, "b24": 0xAB},
            64,
            64,
        )
        self.assertEqual((ev["x04"], ev["y08"], ev["x14"], ev["y18"], ev["b24"]), (63, 1, 0, 62, 0xAB))

    def test_spell_mana_effect58_named_entity_and_projectile(self) -> None:
        # 0x005141e0: EffectType 58 duration
        self.assertEqual(MOD.ref_effect58_duration_0x005141e0(0), 60)
        self.assertEqual(MOD.ref_effect58_duration_0x005141e0(3), 120)

        # 0x0051e6c0: observer mana ETA
        self.assertEqual(
            MOD.ref_estimate_ticks_to_spell_mana_0x0051e6c0(1, 1, 20, 50, 0, [1], 4, 10),
            "delegate_0x0051e530",
        )
        self.assertEqual(
            MOD.ref_estimate_ticks_to_spell_mana_0x0051e6c0(1, 2, 20, 50, 20 << 8, [1], 4, 10),
            0,
        )
        self.assertEqual(
            MOD.ref_estimate_ticks_to_spell_mana_0x0051e6c0(1, 2, 20, 50, 10 << 8, [1, 2, 1], 4, 10),
            20,  # needed=10<<8, rate=8<<8 -> ceil(10/8)=2 cycles * 10 ticks
        )
        self.assertEqual(
            MOD.ref_estimate_ticks_to_spell_mana_0x0051e6c0(1, 2, 60, 50, 0, [1], 4, 10),
            MOD.INT32_MAX,
        )

        # 0x0056c650 & 0x0056cfe0: NamedEntityTracker death/despawn & lookup
        entries = [
            {"active": 1, "name": "Cornelius", "slot": 5, "state": 1, "flag_38": 1, "flag_3c": 0, "last_x": 0, "last_y": 0, "last_z": 0},
            {"active": 1, "name": "Golem", "slot": 8, "state": 1, "flag_38": 0, "flag_3c": 0, "last_x": 0, "last_y": 0, "last_z": 0},
        ]
        self.assertEqual(MOD.ref_named_entity_find_by_name_0x0056cfe0(entries, "Golem")["slot"], 8)
        self.assertIsNone(MOD.ref_named_entity_find_by_name_0x0056cfe0(entries, "Missing"))
        updated = MOD.ref_named_entity_on_creature_death_0x0056c650(5, 4, (11, 22, 3), entries)
        self.assertEqual((updated[0]["state"], updated[0]["slot"], updated[0]["last_x"], updated[0]["last_y"], updated[0]["last_z"]), (2, -1, 11, 22, 3))
        updated_sp27 = MOD.ref_named_entity_on_creature_death_0x0056c650(8, 0x1B, (1, 2, 3), entries)
        self.assertEqual(updated_sp27[1]["state"], 3)

        # 0x00574390: one-shot projectile launch trajectory
        proj = {"launched_22": 0, "flag_23": 1, "tx": 10, "ty": 20, "tz": 3, "dst_x": 0, "dst_y": 0, "dst_z": 0, "flag_be": 1, "type_bf": 2, "speed_b5": 0}
        ran, traj, p1 = MOD.ref_projectile_begin_launch_0x00574390(proj, [100, 200, 350])
        self.assertTrue(ran and traj)
        self.assertEqual((p1["launched_22"], p1["flag_23"], p1["flag_be"], p1["speed_b5"], p1["dst_x"], p1["dst_y"], p1["dst_z"]), (1, 0, 0, 350, 10, 20, 3))
        ran2, _, _ = MOD.ref_projectile_begin_launch_0x00574390(p1, [100, 200, 350])
        self.assertFalse(ran2)

    def test_pe32_binary_full_body_anchors(self) -> None:
        exe_path = MOD.resolve_chaos_exe(None)
        if exe_path is None:
            self.skipTest("Chaos.exe not available locally")
        pe32 = MOD.verify_pe32_anchors(exe_path)
        self.assertTrue(pe32["ok"], pe32["errors"])
        self.assertEqual(pe32["anchor_verified_count"], 14)
        self.assertEqual(pe32["total_anchor_bytes"], 2235)


if __name__ == "__main__":
    unittest.main()
