#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-ai-wizard-audio-micro-rules.py (7 functions, 837 B)."""

from __future__ import annotations

import importlib.util
import math
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = ROOT / "tools" / "verify-pe32-ai-wizard-audio-micro-rules.py"


def _load_verifier():
    spec = importlib.util.spec_from_file_location("verify_micro_rules", VERIFIER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


V = _load_verifier()


class TestPe32AiWizardAudioMicroRules(unittest.TestCase):
    def test_abandonment_0x0040a600(self) -> None:
        # High wizard danger vs stalled task (0 successes / 9 attempts) abandons at full duration.
        self.assertTrue(
            V.ai_task_should_abandon(
                has_owner_wizard=True,
                wizard_numerator=10,
                wizard_denominator=1,
                task_baseline=0.0,
                task_successes=0,
                task_attempts=9,
                start_tick=100,
                end_tick=200,
                now_tick=200,
            )
        )
        # At start_tick (elapsed == 0), pow(base, 0) == 1.0 -> never abandons.
        self.assertFalse(
            V.ai_task_should_abandon(
                has_owner_wizard=True,
                wizard_numerator=10,
                wizard_denominator=1,
                task_baseline=0.0,
                task_successes=0,
                task_attempts=9,
                start_tick=100,
                end_tick=200,
                now_tick=100,
            )
        )
        # Missing owner wizard uses 0.0 ratio (base = (1/1)*(0.5+0.001)/(0.001) = 501.0) -> no abandon.
        p = V.ai_task_abandon_probability(
            has_owner_wizard=False,
            wizard_numerator=999,
            wizard_denominator=0,
            task_baseline=0.5,
            task_successes=0,
            task_attempts=0,
            start_tick=0,
            end_tick=100,
            now_tick=50,
        )
        self.assertAlmostEqual(p, math.sqrt(501.0), places=9)
        self.assertFalse(p < V.AI_ABANDON_THRESHOLD)

    def test_ai_attack_execute_0x0043ef20(self) -> None:
        issued, delay = V.ai_execute_attack_task(
            has_creature=True,
            same_actor=False,
            attacker_owner=1,
            owners_allied=False,
            target_visible_to_owner=True,
            target_health=40,
            ai_rng_raw=0x8000002B,  # masked = 43 -> 50 + 43 = 93
        )
        self.assertTrue(issued)
        self.assertEqual(delay, 93)

        # Hidden or dead or allied or owner>=8 skips attack order, still returns 50 + raw%100.
        for bad in (
            dict(target_visible_to_owner=False),
            dict(target_health=0),
            dict(owners_allied=True),
            dict(same_actor=True),
            dict(attacker_owner=8),
            dict(attacker_owner=-1),
            dict(has_creature=False),
        ):
            kw = dict(
                has_creature=True,
                same_actor=False,
                attacker_owner=1,
                owners_allied=False,
                target_visible_to_owner=True,
                target_health=40,
                ai_rng_raw=199,
            )
            kw.update(bad)
            issued_bad, delay_bad = V.ai_execute_attack_task(**kw)
            self.assertFalse(issued_bad)
            self.assertEqual(delay_bad, 149)

    def test_ai_move_execute_0x0043fed0(self) -> None:
        draws = 0

        def next_rng() -> int:
            nonlocal draws
            draws += 1
            return 0x40000000  # u = 0.5 -> -ln(0.5) = ln(2)

        # Busy creature: does not move, does not draw AI RNG, returns baseDelay.
        moved, used, delay = V.ai_execute_move_task(
            has_creature=True,
            creature_busy=True,
            base_delay=25,
            species_wander_delay=100,
            ai_rng_next=next_rng,
        )
        self.assertFalse(moved)
        self.assertFalse(used)
        self.assertEqual(delay, 25)
        self.assertEqual(draws, 0)

        # Idle creature: moves, consumes 1 AI RNG draw, returns trunc(25 + 100*ln(2)) = 94.
        moved, used, delay = V.ai_execute_move_task(
            has_creature=True,
            creature_busy=False,
            base_delay=25,
            species_wander_delay=100,
            ai_rng_next=next_rng,
        )
        self.assertTrue(moved)
        self.assertTrue(used)
        self.assertEqual(delay, 94)
        self.assertEqual(draws, 1)

    def test_sole_wizard_group_0x0040a860(self) -> None:
        for sp in (0, 24, 25, 26):
            self.assertTrue(V.ai_group_is_sole_wizard([sp]))
        self.assertFalse(V.ai_group_is_sole_wizard([]))
        self.assertFalse(V.ai_group_is_sole_wizard([5]))
        self.assertFalse(V.ai_group_is_sole_wizard([0, 5]))
        self.assertFalse(V.ai_group_is_sole_wizard([0, 24]))

    def test_wizard_count_unique_spells_0x00509dd0(self) -> None:
        slots = [
            (71, True),
            (71, True),   # duplicate
            (41, False),  # inactive
            (42, True),
            (73, True),
        ]
        self.assertEqual(V.wizard_count_unique_active_spells_plus_base(slots, 3), 6)
        # 42 active unique slots + base 2 -> capped at 26 (0x1a).
        many = [(i + 1, True) for i in range(45)]
        self.assertEqual(V.wizard_count_unique_active_spells_plus_base(many, 0), 26)
        # Slots beyond index 41 are ignored.
        tail_only = [(0, False)] * 42 + [(99, True)]
        self.assertEqual(V.wizard_count_unique_active_spells_plus_base(tail_only, 1), 1)

    def test_special_order_sound_0x00570e10(self) -> None:
        self.assertEqual(V.pe32_special_order_sound_id(5, 0, 0), 284)
        self.assertEqual(V.pe32_special_order_sound_id(19, 0, 0), 263)
        self.assertIsNone(V.pe32_special_order_sound_id(5, 1, 0))
        self.assertIsNone(V.pe32_special_order_sound_id(19, 2, 0))
        self.assertIsNone(V.pe32_special_order_sound_id(1, 0, 0))
        self.assertEqual(V.pe32_special_order_sound_id(19, 3, 3), 263)

    def test_find_first_object_0x0056bf90(self) -> None:
        pool = [
            (False, 19, 1, 2, 3),
            (True, 5, 4, 5, 6),
            (True, 19, 10, 20, 2),
            (True, 19, 30, 40, 3),
        ]
        self.assertEqual(V.find_first_world_object_of_type(pool, 19), (10, 20, 2))
        self.assertIsNone(V.find_first_world_object_of_type(pool, 99))

    def test_pe32_binary_and_sounds_ini_anchors(self) -> None:
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").is_file():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").is_file():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        pe = V.verify_pe32_binary(media / "Chaos.exe")
        self.assertTrue(pe["ok"], pe["errors"])
        self.assertEqual(pe["anchor_verified_count"], pe["anchor_expected_count"])
        snd = V.verify_sounds_ini(media)
        self.assertTrue(snd["ok"], snd["errors"])


if __name__ == "__main__":
    unittest.main()
