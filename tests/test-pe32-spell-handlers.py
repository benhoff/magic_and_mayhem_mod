#!/usr/bin/env python3
"""Unit tests for static PE32 remaining spell handler formulas and verifier."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-spell-handlers.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_spell_handlers", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32RemainingSpellHandlers(unittest.TestCase):
    def test_hyperbolic_resist_and_check_resist(self) -> None:
        # Terror: SpellStrength=25 vs Bravery=25 -> 50%
        self.assertEqual(V.hyperbolic_resist_chance_pct(25, 25), 50)
        self.assertTrue(V.check_resist_passes(25, 25, 49, do_br=True))
        self.assertFalse(V.check_resist_passes(25, 25, 50, do_br=True))
        # All three resist flags false -> guaranteed pass even if roll is 99
        self.assertTrue(V.check_resist_passes(1, 100, 99, do_mr=False, do_it=False, do_br=False))
        # Subversion: SpellStrength=8 vs MR=32 -> 20%
        self.assertEqual(V.hyperbolic_resist_chance_pct(8, 32), 20)
        self.assertTrue(V.check_resist_passes(8, 32, 19, do_mr=True))
        self.assertFalse(V.check_resist_passes(8, 32, 20, do_mr=True))

    def test_earthbind_duration_frames(self) -> None:
        self.assertEqual(V.earthbind_duration_frames(30), 400)
        self.assertEqual(V.earthbind_duration_frames(50), 240)
        self.assertEqual(V.earthbind_duration_frames(100), 120)
        with self.assertRaises(ValueError):
            V.earthbind_duration_frames(0)

    def test_raise_dead_mod3_species_and_refund(self) -> None:
        self.assertEqual(V.raise_dead_species_for_roll(0), 11)  # Skeleton
        self.assertEqual(V.raise_dead_species_for_roll(1), 14)  # Zombie
        self.assertEqual(V.raise_dead_species_for_roll(2), 13)  # Wraith
        self.assertEqual(V.raise_dead_species_for_roll(5), 13)  # wraps mod 3
        self.assertEqual(V.raise_dead_failure_refund_fp8(25), 6400)

    def test_judgement_damage_as_resist_numerator_and_wizard_exclusion(self) -> None:
        # Judgement uses Damage=75 (not SpellStrength=0): vs MR=75 -> 50%, vs MR=25 -> 75%
        self.assertEqual(V.judgement_resist_chance_pct(75), 50)
        self.assertEqual(V.judgement_resist_chance_pct(25), 75)
        self.assertEqual(V.judgement_resist_chance_pct(0), 100)
        for wiz in (0, 24, 25, 26):
            self.assertTrue(V.is_wizard_species(wiz))
        for non_wiz in (1, 11, 13, 14, 23, 27):
            self.assertFalse(V.is_wizard_species(non_wiz))

    def test_meteor_shower_spawn_roll(self) -> None:
        self.assertTrue(V.meteor_shower_spawns(0, 15))
        self.assertTrue(V.meteor_shower_spawns(14, 15))
        self.assertFalse(V.meteor_shower_spawns(15, 15))
        self.assertFalse(V.meteor_shower_spawns(99, 15))

    def test_wizard_equipment_modes_and_guards(self) -> None:
        self.assertEqual(V.wizard_equipment_mode_for_spell(83), 1)  # Excalibur
        self.assertEqual(V.wizard_equipment_mode_for_spell(78), 2)  # Scythian Bow
        self.assertEqual(V.wizard_equipment_mode_for_spell(84), 3)  # Ornithopter
        with self.assertRaises(ValueError):
            V.wizard_equipment_mode_for_spell(71)

        # Already equipped with same mode -> rejected
        self.assertFalse(V.can_apply_wizard_equipment(1, 1))
        self.assertTrue(V.can_apply_wizard_equipment(1, 0))
        # Ornithopter (mode 3) rejects naturally flying species
        self.assertFalse(V.can_apply_wizard_equipment(3, 0, target_is_flying_species=True))
        self.assertTrue(V.can_apply_wizard_equipment(3, 0, target_is_flying_species=False))

    def test_lucifers_farewell_and_totem_dispatch(self) -> None:
        self.assertEqual(V.lucifers_farewell_expiry_tick(1000, 1), 1001)
        self.assertEqual(V.totem_tick_handler_kind(70), "guardian_0x00490ed0")
        self.assertEqual(V.totem_tick_handler_kind(69), "totem_of_life_0x004912d0")
        for sid in (65, 91, 92):
            self.assertEqual(V.totem_tick_handler_kind(sid), "aura_debuff_0x004908a0")
        with self.assertRaises(ValueError):
            V.totem_tick_handler_kind(71)

    def test_group_a_effect_subhandler_formulas(self) -> None:
        # 0x0048a540 Fire spread flammability roll: ((prng & 0x7fffffff) % 99 + 1) < flam
        self.assertTrue(V.fire_spread_passes(0, 2))
        self.assertFalse(V.fire_spread_passes(0, 1))
        self.assertTrue(V.fire_spread_passes(0x80000000 | 48, 50))
        self.assertFalse(V.fire_spread_passes(0x80000000 | 49, 50))
        self.assertEqual(len(V.FIRE_SPREAD_CARDINAL_OFFSETS), 4)
        # 0x0048ad20 Gooey Blob 2x2 sibling offsets
        self.assertEqual(V.GOOEY_BLOB_2X2_SIBLING_OFFSETS, ((1, 0), (0, 1), (1, 1)))
        # 0x00492090 Raise Dead graveyard sink base Z
        self.assertEqual(V.graveyard_column_sink_base_z(4, 2), 3)
        self.assertEqual(V.graveyard_column_sink_base_z(2, 1), 2)
        # 0x00493530 25-cell clockwise 5x5 spiral table
        self.assertEqual(len(V.SPIRAL_5X5_OFFSETS), 25)
        self.assertEqual(V.SPIRAL_5X5_OFFSETS[0], (0, 0))
        self.assertEqual(V.SPIRAL_5X5_OFFSETS[-1], (-1, -2))
        self.assertEqual(len(set(V.SPIRAL_5X5_OFFSETS)), 25)
        # 0x00493a20 Judgement Wandering fallback & sky bolt origin
        self.assertEqual(V.resolve_judgement_owner_army(-1, 4, 5), 5)
        self.assertEqual(V.resolve_judgement_owner_army(-1, 3, 5), -1)
        self.assertEqual(V.resolve_judgement_owner_army(2, 4, 5), 2)
        self.assertEqual(V.judgement_bolt_origin_subcell(4, 7, 2, 8), (144, 240, 96))
        self.assertEqual(V.judgement_bolt_origin_subcell(4, 7, 6, 8), (144, 240, 128))

    def test_group2_spell_hazard_formulas(self) -> None:
        # 0x0052a150 Sloth 60-deg 3D cone
        self.assertTrue(V.sloth_cone_hits((5, 5, 1), (1, 0, 0), (8, 5, 1), 300))
        self.assertFalse(V.sloth_cone_hits((5, 5, 1), (1, 0, 0), (5, 5, 1), 300))  # origin skipped
        self.assertFalse(V.sloth_cone_hits((5, 5, 1), (1, 0, 0), (3, 5, 1), 300))  # behind
        self.assertFalse(V.sloth_cone_hits((5, 5, 1), (1, 0, 0), (6, 8, 1), 300))  # >60 deg
        self.assertFalse(V.sloth_cone_hits((5, 5, 1), (1, 0, 0), (15, 5, 1), 300))  # >=300 fine
        # 0x0048a770 Fire placement validation
        self.assertTrue(V.fire_placement_valid(1, 8, 0x00, 150, 1, 0x20, 0, 0x20))
        self.assertFalse(V.fire_placement_valid(7, 8, 0x00, 150, 0, 0x00, 0, 0x00))  # z+1 >= map_z
        self.assertFalse(V.fire_placement_valid(1, 8, 0x10, 150, 0, 0x00, 0, 0x00))  # flags & 0x30
        self.assertFalse(V.fire_placement_valid(1, 8, 0x00, 0, 0, 0x00, 0, 0x00))    # burn_time==0
        self.assertFalse(V.fire_placement_valid(1, 8, 0x00, 150, 2, 0x00, 0, 0x00))  # underwater
        self.assertFalse(V.fire_placement_valid(1, 8, 0x00, 150, 0, 0x20, 5, 0x20))  # occluded
        # 0x00492360 / 0x00492890 Tangle Vine perpendicular dirs & 0x5dfdf8 table
        self.assertEqual(len(V.COMPASS_DIR8_OFFSETS), 8)
        self.assertEqual(V.tangle_vine_perpendicular_dirs(0), (6, 2))
        self.assertEqual(V.tangle_vine_perpendicular_dirs(2), (0, 4))
        self.assertEqual(V.tangle_vine_perpendicular_dirs(7), (5, 1))
        # 0x00491b30 / 0x004919d0 Scythian Bow scoring & half-range ballistic arc
        self.assertEqual(V.scythian_bow_score(5, 100, 1, 0), 500)
        self.assertEqual(V.scythian_bow_score(5, 100, 24, 17), 617)
        self.assertTrue(V.scythian_bow_ballistic_arc(143, 9))
        self.assertFalse(V.scythian_bow_ballistic_arc(144, 9))
        # 0x0050cf30 EnterEntangledBehavior6 guards (wizards allowed)
        self.assertTrue(V.entangle_behavior6_eligible(0, 1, 0, False, False, 0))
        self.assertFalse(V.entangle_behavior6_eligible(27, 1, 0, False, False, 0))
        self.assertFalse(V.entangle_behavior6_eligible(22, 1, 0, False, False, 0))
        self.assertFalse(V.entangle_behavior6_eligible(5, 8, 0, False, False, 0))
        self.assertFalse(V.entangle_behavior6_eligible(5, 1, 1, False, False, 0))
        self.assertFalse(V.entangle_behavior6_eligible(5, 1, 0, True, False, 0))
        self.assertTrue(V.entangle_behavior6_eligible(0, 1, 0, True, False, 3))
        # 0x0048a0c0 Ground drop fineZ snap
        self.assertEqual(V.ground_drop_fine_z(2, 0), 32)
        self.assertEqual(V.ground_drop_fine_z(2, 8), 40)
        self.assertEqual(V.ground_drop_fine_z(2, 0x10), 32)

    def test_group1_spells_and_world_effects_formulas(self) -> None:
        # 0x00521580 Creature::EnterTornadoAirborneState
        self.assertEqual(V.tornado_airborne_eligible(27, 1), "hermes_reset")
        self.assertEqual(V.tornado_airborne_eligible(5, 8), "skip")
        self.assertEqual(V.tornado_airborne_eligible(5, 1), "enter_15")
        # 0x00493e20 Spell-vs-EffectType 0x1a (26) counter-interaction
        self.assertEqual(V.LIGHTNING_GOOEY_COUNTER_DAMAGE, 90)
        self.assertEqual(V.counter_effect_1a_target_z(2, 5, 0x10, 8), 3)
        self.assertIsNone(V.counter_effect_1a_target_z(7, 5, 0x10, 8))
        self.assertEqual(V.counter_effect_1a_target_z(2, 0, 0x10, 8), 2)
        self.assertEqual(V.counter_effect_1a_target_z(2, 5, 8, 8), 2)
        # 0x00543f30 WorldObject::ConvertToFallingEffect3D
        self.assertEqual(V.world_object_falling_subcell(4, 7, 3), (144, 240, 48))
        # 0x00493010 Vertical multi-tile effect sway
        self.assertEqual(V.VERTICAL_SWAY_AMPLITUDES, (-1, 3, 4, 5, 6, 7, 8, 9, 10, 12))
        self.assertEqual(V.VERTICAL_SWAY_PHASE_SIGNS, (-1, -1, 1, 1, 1, 1, -1, -1))
        self.assertEqual(sum(V.VERTICAL_SWAY_PHASE_SIGNS), 0)
        self.assertEqual(V.vertical_sway_delta(0, 7), (0, 1))
        self.assertEqual(V.vertical_sway_delta(9, 1), (2, 12))
        self.assertEqual(V.vertical_sway_delta(3, 5), (6, -5))
        # 0x004937c0 Effect::StepUpOneZCell
        self.assertEqual(V.step_up_one_z_subz(2, 8), 48)
        self.assertIsNone(V.step_up_one_z_subz(7, 8))
        # 0x004882b0 Effect::LinkToMapCell
        self.assertEqual(V.link_effect_clears_cell8_bit80(0x0000, 0x00ff), (True, 0x007f))
        self.assertEqual(V.link_effect_clears_cell8_bit80(0x4000, 0x00ff), (False, 0x00ff))

    def test_negative_control_corrupted_binary_detected(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            # Fallback to main checkout media when running from a lightweight task worktree
            alt_media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt_media / "Chaos.exe").exists():
                media_root = alt_media
            else:
                self.skipTest("Prepared Chaos.exe not available")

        orig = bytearray((media_root / "Chaos.exe").read_bytes())
        # Corrupt the Earthbind division anchor byte
        corrupt_off = V.TEXT_RAW_START + (0x0048B869 - V.TEXT_VA_START)
        orig[corrupt_off] ^= 0xFF
        # Also corrupt one dispatch jump table entry
        tbl_off = V.TEXT_RAW_START + (V.DISPATCH_TABLE_VA - V.TEXT_VA_START)
        orig[tbl_off] ^= 0xFF

        with tempfile.TemporaryDirectory() as tmpdir:
            bad_exe = Path(tmpdir) / "Chaos.exe"
            bad_exe.write_bytes(bytes(orig))
            report = V.verify_pe32_binary(bad_exe)
            self.assertFalse(report["ok"])
            self.assertFalse(report["anchors"]["earthbind_mr_div"]["ok"])
            self.assertGreaterEqual(len(report["errors"]), 3)

    def test_live_installed_media_strict(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            alt_media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt_media / "Chaos.exe").exists():
                media_root = alt_media
            else:
                self.skipTest("Prepared game-nocd installation not available")

        pe_report = V.verify_pe32_binary(media_root / "Chaos.exe")
        self.assertTrue(pe_report["ok"], pe_report["errors"])
        self.assertEqual(pe_report["anchor_verified_count"], len(V.ANCHOR_SPECS))
        self.assertEqual(pe_report["unique_handler_count"], 41)
        self.assertEqual(
            pe_report["remaining_dispatch_verified_count"],
            len(V.EXPECTED_REMAINING_HANDLERS),
        )

        cfg_report = V.verify_installed_configs(media_root)
        self.assertTrue(cfg_report["ok"], cfg_report["errors"])
        self.assertEqual(cfg_report["spell_checks_count"], 29)


if __name__ == "__main__":
    unittest.main()
