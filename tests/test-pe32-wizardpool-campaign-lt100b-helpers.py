#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-wizardpool-campaign-lt100b-helpers.py (Batch 7: 22 functions, 912 B)."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MOD_PATH = ROOT / "tools" / "verify-pe32-wizardpool-campaign-lt100b-helpers.py"
SPEC = importlib.util.spec_from_file_location(
    "verify_pe32_wizardpool_campaign_lt100b_helpers", MOD_PATH
)
assert SPEC is not None and SPEC.loader is not None
V = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = V
SPEC.loader.exec_module(V)


class Batch7WizardPoolCampaignHelpersTests(unittest.TestCase):
    def test_voice_species_switches_and_known_items(self) -> None:
        for voice, species in [(0, 0), (1, 24), (2, 25), (3, 26)]:
            self.assertEqual(V.wizard_voice_to_species(voice), species)
            self.assertEqual(V.wizard_species_to_voice(species), voice)
        self.assertEqual(V.wizard_voice_to_species(7), 7)
        self.assertEqual(V.wizard_species_to_voice(5), 5)
        self.assertEqual(V.wizard_species_to_voice(27), 27)

        slots = [-1] * 25
        self.assertTrue(V.wizard_add_known_item(slots, 12))
        self.assertEqual(slots[0], 12)
        self.assertTrue(V.wizard_add_known_item(slots, 12))  # dedup
        self.assertEqual(slots[1], -1)
        for i in range(1, 25):
            self.assertTrue(V.wizard_add_known_item(slots, 100 + i))
        self.assertFalse(V.wizard_add_known_item(slots, 999))  # full

    def test_wizard_pool_80_slot_scans(self) -> None:
        pool = V.WizardPoolModel()
        self.assertEqual(pool.find_first_free(), 0)
        pool.entries[0] = V.WizardPoolEntry(active=1, flag08=1, name="Cornelius", field38=2, id88=10)
        pool.entries[1] = V.WizardPoolEntry(active=1, flag08=0, name="Cornelius", field38=2, id88=11)
        pool.entries[2] = V.WizardPoolEntry(active=1, flag08=1, name="Lucifer", field38=3, id88=12)
        self.assertEqual(pool.find_first_free(), 3)
        self.assertEqual(pool.find_alive_by_name("Cornelius"), 1)
        self.assertEqual(pool.find_any_by_name("Cornelius"), 0)
        self.assertIsNone(pool.find_alive_by_name("Lucifer"))
        self.assertEqual(pool.find_any_by_name("Lucifer"), 2)
        self.assertEqual(pool.count_active_by_field38(2), 2)
        self.assertEqual(pool.count_active_flag08_by_field38(2), 1)
        self.assertEqual(pool.find_active_by_id88(12), 2)
        self.assertIsNone(pool.find_active_by_id88(-1))
        self.assertIsNone(pool.find_active_by_id88(99))
        pool.reset_all()
        self.assertEqual(pool.find_first_free(), 0)
        self.assertEqual(pool.count_active_by_field38(2), 0)

    def test_world_obj_queue_and_campaign_helpers(self) -> None:
        q = V.WorldObjQueueModel()
        self.assertIsNone(q.peek_first())
        for i in range(32):
            self.assertTrue(q.push((i, i + 1, i + 2, i + 3)))
        self.assertFalse(q.push((99, 0, 0, 0)))
        self.assertEqual(q.peek_first(), (0, 1, 2, 3))
        self.assertEqual(q.cursor, 1)
        q.clear()
        self.assertEqual((len(q.items), q.cursor), (0, 0))

        cur = [0]
        self.assertEqual(V.int_array_iter_next([5, 9], cur), 5)
        self.assertEqual(V.int_array_iter_next([5, 9], cur), 9)
        self.assertEqual(V.int_array_iter_next([5, 9], cur), -1)

        talisman, known, counts = V.wizard_spell_slots_reset()
        self.assertEqual((len(talisman), len(known), counts), (63, 25, [0, 0, 0]))
        self.assertTrue(all(x == -1 for x in talisman))
        self.assertTrue(all(x == -1 for x in known))

        errors: list[str] = []
        dirty = [False]
        self.assertFalse(V.mitems_flush_dirty(dirty, lambda _: True, errors.append))
        dirty = [True]
        self.assertTrue(V.mitems_flush_dirty(dirty, lambda _: False, errors.append))
        self.assertEqual(dirty[0], False)
        self.assertEqual(errors, ["cfg\\MItems.cfg"])

    def test_binary_anchors_when_nocd_present(self) -> None:
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").exists():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").exists():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        rep = V.verify_binary(media)
        self.assertTrue(rep["ok"], msg=rep)
        self.assertEqual(rep["verified_function_count"], 22)
        self.assertEqual(rep["verified_byte_count"], 912)


if __name__ == "__main__":
    unittest.main()
