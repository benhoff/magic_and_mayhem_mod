#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-spell-effect-lt100b-helpers.py (Batch 3: 26 functions, 668 B)."""

from __future__ import annotations

import importlib.util
import struct
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MOD_PATH = ROOT / "tools" / "verify-pe32-spell-effect-lt100b-helpers.py"
SPEC = importlib.util.spec_from_file_location("verify_pe32_spell_effect_lt100b_helpers", MOD_PATH)
assert SPEC is not None and SPEC.loader is not None
V = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = V
SPEC.loader.exec_module(V)


class Batch3SpellEffectHelpersTests(unittest.TestCase):
    def test_effect_manager_iterators_and_lookup(self) -> None:
        slots = [V.EffectSlot(active=1, effect_type=0x10) for _ in range(130)]
        slots[2] = V.EffectSlot(active=0, flag20e=1)  # skipped by alloc_free_slot_low125
        slots[5] = V.EffectSlot(active=0, flag20e=0)  # first truly free low slot
        slots[10] = V.EffectSlot(active=1, effect_type=0x1A)
        slots[12] = V.EffectSlot(active=0, effect_type=0x1A)  # inactive -> skipped
        slots[20] = V.EffectSlot(active=1, effect_type=0x1A)
        slots[126] = V.EffectSlot(active=0, flag20e=1)  # skipped
        slots[127] = V.EffectSlot(active=0, flag20e=0)  # first high free slot

        mgr = V.EffectManagerModel(slots=slots, active_bound_444=25)
        self.assertEqual(mgr.alloc_free_slot_low125(), 5)

        mgr.begin_type_iter(0x1A)
        self.assertEqual(mgr.next_active_of_type(), 10)
        self.assertEqual(mgr.next_active_of_type(), 20)
        self.assertIsNone(mgr.next_active_of_type())

        mgr.begin_free_scan_high()
        self.assertEqual(mgr.iter_cursor_440, 125)
        self.assertEqual(mgr.next_free_from_cursor(), 127)
        self.assertIsNone(mgr.next_free_from_cursor())

        self.assertIs(mgr.get_by_index(10), slots[10])
        self.assertIsNone(mgr.get_by_index(130))
        self.assertIsNone(mgr.get_by_index(-1))

        self.assertEqual(V.index_of_sub_record(0x1000, 4, 0x1000 + 2 * 0x114), 2)
        self.assertEqual(V.index_of_sub_record(0x1000, 4, 0x9999), -1)
        self.assertEqual(V.index_of_sub_record(0x1000, 0, 0x1000), -1)

    def test_cast_packet_and_accessors(self) -> None:
        self.assertIsNone(V.army_offset_by_owner(-1))
        self.assertEqual(V.army_offset_by_owner(3), 3 * 0x154)

        pkt = V.build_cast_packet_22b(
            field00=0x11223344,
            field08=0x22334455,
            field0c=0x33445566,
            field3c=0x44556677,
            field44=0x55667788,
        )
        self.assertEqual(len(pkt), 22)
        self.assertEqual(
            struct.unpack("<IIIIBIB", pkt),
            (0x33445566, 0x22334455, 0x44556677, 0x55667788, 0, 0x11223344, 0),
        )

        self.assertEqual(V.map_cell_test_flags_0a(0x4080, 0x4000), 0x4000)
        self.assertEqual(V.map_cell_test_flags_0a(0x0080, 0x4000), 0)
        self.assertTrue(V.army_is_hostile_byte(0))
        self.assertFalse(V.army_is_hostile_byte(1))

        slot = V.EffectSlot(gravity_armed=0, fall_speed=7)
        V.set_effect_gravity_armed_222(slot, 0)
        self.assertEqual(slot.fall_speed, 7)
        V.set_effect_gravity_armed_222(slot, 1)
        self.assertEqual((slot.gravity_armed, slot.fall_speed), (1, 0))

    def test_blast_init_trap_flag_and_spelldef_clear(self) -> None:
        b = V.init_blast_trigger(10, 20, 3, 1, 50, 4, 2)
        self.assertEqual(
            b,
            {"active": 1, "x": 10, "y": 20, "z": 3, "damage": 50, "countdown": 4, "radius": 2},
        )

        traps = [{"id": 10, "triggered": 0}, {"id": 25, "triggered": 0}]
        self.assertTrue(V.map_mark_trap_triggered(traps, 25))
        self.assertEqual(traps[1]["triggered"], 1)
        self.assertFalse(V.map_mark_trap_triggered(traps, 99))

        self.assertEqual(V.SPELL_DEF_COUNT, 104)
        table = [[1] * 64 for _ in range(104)]
        V.clear_all_spelldef_owner_known(table)
        self.assertTrue(all(v == 0 for row in table for v in row))

    def test_binary_anchors_when_nocd_present(self) -> None:
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").exists():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").exists():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        rep = V.verify_binary(media)
        self.assertTrue(rep["ok"], msg=rep)
        self.assertEqual(rep["verified_function_count"], 26)
        self.assertEqual(rep["verified_byte_count"], 668)


if __name__ == "__main__":
    unittest.main()
