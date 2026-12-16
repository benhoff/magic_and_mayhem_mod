#!/usr/bin/env python3
"""Unit and live-media verification tests for static PE32 artifact/object dispatch."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = REPO_ROOT / "tools" / "verify-pe32-artifact-objects.py"


def _load_tool():
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_artifact_objects", TOOL_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {TOOL_PATH}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


MOD = _load_tool()


class StaticPe32ArtifactObjectDispatchTests(unittest.TestCase):
    def test_objects_cfg_loader_atoi_and_clamps(self) -> None:
        # Data1/Data2 clamp [0, 1000]: 1200-tick buffs clamp to 1000, Chest -1 clamps to 0.
        self.assertEqual(MOD.clamp_object_field("Data1", "1200"), 1000)
        self.assertEqual(MOD.clamp_object_field("Data1", "-1"), 0)
        # Floating-point effigy Data1 truncates toward zero via atoi (NOT round-to-nearest!).
        self.assertEqual(MOD.clamp_object_field("Data1", "15.6666666666667"), 15)
        self.assertEqual(MOD.clamp_object_field("Data1", "175.666666666667"), 175)
        # Data3 [0, 100], Data4 [1, 6], Occurance [1, 100], AnimNum [1, 999], Weighting [0, 999].
        self.assertEqual(MOD.clamp_object_field("Data3", "150"), 100)
        self.assertEqual(MOD.clamp_object_field("Data4", "0"), 1)
        self.assertEqual(MOD.clamp_object_field("Data4", "9"), 6)
        self.assertEqual(MOD.clamp_object_field("Occurance", "0"), 1)
        self.assertEqual(MOD.clamp_object_field("AnimNum", "0"), 1)
        self.assertEqual(MOD.clamp_object_field("Weighting", "0"), 0)

    def test_food_statue_effigy_and_combat_artifact_formulas(self) -> None:
        # Food pickup heals Data1 * 4 HP for {0,1,2,3,4,6}; object 5 is unused/no-op.
        self.assertEqual(MOD.food_pickup_heal_hp(0, 25), 100)
        self.assertEqual(MOD.food_pickup_heal_hp(6, 50), 200)
        self.assertEqual(MOD.food_pickup_heal_hp(5, 5), 0)

        # Summoning Statues cover 28..49 (species 1..22) plus 58 (species 23 Champion of Chaos).
        self.assertEqual(MOD.summon_statue_species_id(28), 1)
        self.assertEqual(MOD.summon_statue_species_id(49), 22)
        self.assertEqual(MOD.summon_statue_species_id(58), 23)
        self.assertIsNone(MOD.summon_statue_species_id(50))

        # Creature Effigies cover 62..84 -> species 1..23.
        self.assertEqual(MOD.effigy_target_species_id(62), 1)
        self.assertEqual(MOD.effigy_target_species_id(84), 23)
        self.assertIsNone(MOD.effigy_target_species_id(61))
        self.assertIsNone(MOD.effigy_target_species_id(85))

        # Gauntlet of Might (+0x81d): 4x outgoing melee, /4 incoming damage.
        # Amulet of Protection (+0x8c5): 100% damage invulnerability.
        self.assertEqual(MOD.gauntlet_outgoing_melee(25, True), 100)
        self.assertEqual(MOD.gauntlet_outgoing_melee(25, False), 25)
        self.assertEqual(MOD.artifact_incoming_damage(100, gauntlet_active=True), 25)
        self.assertEqual(MOD.artifact_incoming_damage(100, amulet_active=True), 0)
        self.assertEqual(
            MOD.artifact_incoming_damage(100, amulet_active=True, gauntlet_active=True), 0
        )

        # Syrinx Pipes hyperbolic charm threshold: floor((Data2 * 100) / (Data2 + stat_0x84)).
        self.assertEqual(MOD.syrinx_pipes_charm_chance_pct(80, 0), 100)
        self.assertEqual(MOD.syrinx_pipes_charm_chance_pct(80, 80), 50)
        self.assertEqual(MOD.syrinx_pipes_charm_chance_pct(80, 20), 80)

    def test_expected_switch_tables_cover_full_domains(self) -> None:
        self.assertEqual(len(MOD.EXPECTED_WIZARD_PICKUP), 123)
        self.assertEqual(len(MOD.EXPECTED_CREATURE_PICKUP), 51)
        self.assertEqual(len(MOD.EXPECTED_USE_ITEM), 85)
        self.assertEqual(len(MOD.EXPECTED_DIRECT_TRIGGER), 53)
        # Object 58 is in Summoning Statues in UseItem; 53..56 are Scrolls; 62..84 are Effigies.
        self.assertEqual(MOD.EXPECTED_USE_ITEM[58], MOD.EXPECTED_USE_ITEM[28])
        self.assertEqual(
            {MOD.EXPECTED_USE_ITEM[i] for i in range(53, 57)}, {0x00468BE9}
        )
        self.assertEqual(
            {MOD.EXPECTED_USE_ITEM[i] for i in range(62, 85)}, {0x00468D6B}
        )
        self.assertEqual(
            {MOD.EXPECTED_WIZARD_PICKUP[i] for i in range(97, 123)}, {0x0046869B}
        )

    def test_negative_control_detects_corrupted_anchor_and_jump_tables(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp) / "Chaos.exe"
            buf = bytearray(MOD.TEXT_RAW_START + MOD.TEXT_RAW_SIZE)
            for _, va, hex_bytes in MOD.ANCHOR_SPECS:
                raw = MOD.TEXT_RAW_START + (va - MOD.TEXT_VA_START)
                b = bytes.fromhex(hex_bytes)
                buf[raw : raw + len(b)] = b
            # Corrupt Gauntlet ApplyDamage /4 anchor.
            buf[MOD.TEXT_RAW_START + (0x005148C7 - MOD.TEXT_VA_START)] ^= 0xFF
            fake.write_bytes(buf)

            res = MOD.verify_pe32_binary(fake)
            self.assertFalse(res["ok"])
            self.assertFalse(res["anchors"]["gauntlet_apply_damage_div4"]["ok"])
            self.assertTrue(any("wizard_pickup jump table mismatches" in e for e in res["errors"]))
            self.assertTrue(any("use_item jump table mismatches" in e for e in res["errors"]))

    def test_live_installed_game_nocd_verification(self) -> None:
        candidates = [
            REPO_ROOT / "working/game-nocd",
            REPO_ROOT.parent.parent / "game-nocd",
            REPO_ROOT.parent.parent.parent / "working/game-nocd",
        ]
        media = next((p for p in candidates if (p / "Chaos.exe").is_file()), None)
        if media is None:
            self.skipTest("working/game-nocd/Chaos.exe not present in this checkout")

        report = MOD.run_verification(media)
        self.assertTrue(
            report["ok"],
            f"live artifact/object verification failed: "
            f"{report['binary']['errors'] + report['configs']['errors']}",
        )
        sw = report["binary"]["switches"]
        self.assertEqual(sw["wizard_pickup"]["verified_count"], 123)
        self.assertEqual(sw["wizard_pickup"]["unique_handler_count"], 6)
        self.assertEqual(sw["creature_pickup"]["verified_count"], 51)
        self.assertEqual(sw["creature_pickup"]["unique_handler_count"], 3)
        self.assertEqual(sw["use_item"]["verified_count"], 85)
        self.assertEqual(sw["use_item"]["unique_handler_count"], 24)
        self.assertEqual(sw["direct_trigger"]["verified_count"], 53)
        self.assertEqual(sw["direct_trigger"]["unique_handler_count"], 8)
        self.assertEqual(report["configs"]["declared_count"], 123)


if __name__ == "__main__":
    unittest.main()
