#!/usr/bin/env python3
"""Unit tests for static PE32 EVT / Script*.CFG VM formulas and verifier."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-evt-vm.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_evt_vm", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32EvtVm(unittest.TestCase):
    def test_event_type_enum_has_slot7_gap(self) -> None:
        self.assertEqual(V.EVENT_TYPE_ENUM["DIPLOMACY"], 6)
        self.assertNotIn(7, V.EVENT_TYPE_ENUM.values())
        self.assertEqual(V.EVENT_TYPE_ENUM["EXPERIENCE"], 8)
        self.assertEqual(V.EVENT_TYPE_ENUM["FLAG"], 9)
        self.assertEqual(V.REGION_COMPLETE_ARRAY_VA, V.FLAG_ARRAY_VA + V.FLAG_ARRAY_SIZE)

    def test_time_window_and_dependency_gates(self) -> None:
        self.assertTrue(V.evt_time_window_allows(100, time_elapsed=100, time_limit=200))
        self.assertFalse(V.evt_time_window_allows(99, time_elapsed=100, time_limit=200))
        self.assertFalse(V.evt_time_window_allows(201, time_elapsed=100, time_limit=200))
        self.assertTrue(V.evt_time_window_allows(500, time_elapsed=0, time_limit=0))

        # Complete1..5: state == 2 is COMPLETED
        self.assertTrue(V.evt_dependency_group_allows([2, 0], require_completed=True, require_all=False))
        self.assertFalse(V.evt_dependency_group_allows([2, 0], require_completed=True, require_all=True))
        self.assertTrue(V.evt_dependency_group_allows([2, 2], require_completed=True, require_all=True))
        # InComplete1..5: state != 2
        self.assertTrue(V.evt_dependency_group_allows([0, 1], require_completed=False, require_all=True))
        self.assertFalse(V.evt_dependency_group_allows([0, 2], require_completed=False, require_all=True))
        self.assertTrue(V.evt_dependency_group_allows([0, 2], require_completed=False, require_all=False))

    def test_difficulty_flag_region_gates_and_flag_order(self) -> None:
        flags = [0] * 60
        flags[5] = 1
        regions = [0] * 40
        regions[6] = 1

        self.assertTrue(
            V.evt_difficulty_flag_region_allows(
                2, flags, regions, min_difficulty=1, max_difficulty=3, flag_set=5, flag_clear=4, region_complete=6, region_incomplete=7
            )
        )
        self.assertFalse(V.evt_difficulty_flag_region_allows(0, flags, regions, min_difficulty=1))
        self.assertFalse(V.evt_difficulty_flag_region_allows(2, flags, regions, flag_clear=5))
        self.assertFalse(V.evt_difficulty_flag_region_allows(2, flags, regions, region_incomplete=6))

        # ClearFlag runs BEFORE SetFlag -> same index ends up SET (1)
        out = V.evt_execute_flag_action(flags, clear_flag=5, set_flag=5)
        self.assertEqual(out[5], 1)
        # Distinct indices clear one and set the other; >= 60 ignored
        out2 = V.evt_execute_flag_action(flags, clear_flag=5, set_flag=59)
        self.assertEqual(out2[5], 0)
        self.assertEqual(out2[59], 1)
        self.assertEqual(V.evt_execute_flag_action(flags, clear_flag=60, set_flag=-1), flags)

    def test_pre_pause_bypass_and_complete_event_transitions(self) -> None:
        # COMMAND (1) bypasses PrePause; DIALOGUE (2) waits
        self.assertFalse(V.evt_should_enter_pre_pause(V.EVENT_TYPE_ENUM["COMMAND"], 40))
        self.assertTrue(V.evt_should_enter_pre_pause(V.EVENT_TYPE_ENUM["DIALOGUE"], 40))
        self.assertFalse(V.evt_should_enter_pre_pause(V.EVENT_TYPE_ENUM["DIALOGUE"], 0))

        # PostPause / SoundDelay defers completion into state 1 (0x00564e82)
        self.assertEqual(V.evt_complete_event_transition(1, post_pause=10), (1, 1))
        self.assertEqual(V.evt_complete_event_transition(1, sound_delay=5), (1, 1))
        # Infinite repeat (-1) resets to state 0 with -1 preserved
        self.assertEqual(V.evt_complete_event_transition(-1), (0, -1))
        # Multi-shot decrements and re-arms until 0 -> COMPLETED (2)
        self.assertEqual(V.evt_complete_event_transition(2), (0, 1))
        self.assertEqual(V.evt_complete_event_transition(1), (2, 0))
        self.assertEqual(V.evt_complete_event_transition(0), (2, 0))

    def test_group1_location_center_interface_cmd_death_and_exit_gate(self) -> None:
        # 0x0056ba90: toroidal XY + floor z0
        self.assertEqual(V.evt_find_location_center(10, 20, 4, 14, 28, 8, 80, 80), (12, 24, 4))
        self.assertEqual(V.evt_find_location_center(78, 76, 3, 2, 6, 9, 80, 80), (0, 1, 3))
        self.assertEqual(V.evt_find_location_center(70, 50, 2, 4, 10, 6, 80, 80), (77, 70, 2))

        # 0x0056c060 / 0x0056c188 per-command argument gate
        self.assertFalse(V.evt_interface_command_arg_matches(0, arg1_spell=14, arg2_creature=14))
        self.assertTrue(
            V.evt_interface_command_arg_matches(1, expected_spell=14, expected_creature=99, arg1_spell=14, arg2_creature=0)
        )
        self.assertFalse(V.evt_interface_command_arg_matches(2, expected_spell=14, arg1_spell=71))
        for cmd in (3, 4, 6, 7):
            self.assertTrue(
                V.evt_interface_command_arg_matches(cmd, expected_spell=99, expected_creature=14, arg1_spell=0, arg2_creature=14)
            )
            self.assertFalse(V.evt_interface_command_arg_matches(cmd, expected_creature=14, arg2_creature=10))
        for cmd in (5, 8, 9):
            self.assertTrue(
                V.evt_interface_command_arg_matches(cmd, expected_spell=14, expected_creature=14, arg1_spell=0, arg2_creature=0)
            )

        # 0x0056c290: OnActorDeath
        self.assertEqual(
            V.evt_on_actor_death_outcome(27, 1, key_character=True),
            {"suppress_normal_death": True, "fire_death_events": False, "next_status": 1, "trigger_mission_defeat": False},
        )
        self.assertEqual(
            V.evt_on_actor_death_outcome(0, 4, key_character=True),
            {"suppress_normal_death": True, "fire_death_events": True, "next_status": 4, "trigger_mission_defeat": False},
        )
        self.assertEqual(
            V.evt_on_actor_death_outcome(0, 1, key_character=True),
            {"suppress_normal_death": False, "fire_death_events": True, "next_status": 2, "trigger_mission_defeat": True},
        )
        self.assertEqual(
            V.evt_on_actor_death_outcome(10, 1, key_character=False),
            {"suppress_normal_death": False, "fire_death_events": True, "next_status": 2, "trigger_mission_defeat": False},
        )

        # 0x0056c7a0: CheckCorneliusExit selector
        self.assertTrue(
            V.evt_is_cornelius_exit_gate(
                valid=True, state=0, event_type=2, dependent_character="Cornelius", dependent_status=4, speaking_character="Cornelius"
            )
        )
        self.assertFalse(
            V.evt_is_cornelius_exit_gate(
                valid=True, state=2, event_type=2, dependent_character="Cornelius", dependent_status=4, speaking_character="Cornelius"
            )
        )
        self.assertFalse(
            V.evt_is_cornelius_exit_gate(
                valid=True, state=0, event_type=3, dependent_character="Cornelius", dependent_status=4, speaking_character="Cornelius"
            )
        )

    def test_group2_100b_evt_vm_and_trap_helpers(self) -> None:
        # 1. 0x0056b690 IsPointInNamedRegion (toroidal X/Y wrap + non-wrapping Z)
        boxes = [
            ("WrapZone", (75, 70, 2), (4, 5, 6)),
            ("NormalZone", (10, 12, 1), (20, 22, 3)),
        ]
        self.assertTrue(V.evt_is_point_in_named_region(boxes, "WrapZone", (78, 2, 4)))
        self.assertTrue(V.evt_is_point_in_named_region(boxes, "WrapZone", (2, 74, 6)))
        self.assertFalse(V.evt_is_point_in_named_region(boxes, "WrapZone", (40, 2, 4)))
        self.assertFalse(V.evt_is_point_in_named_region(boxes, "WrapZone", (78, 2, 7)))
        self.assertTrue(V.evt_is_point_in_named_region(boxes, "NormalZone", (15, 18, 2)))
        self.assertFalse(V.evt_is_point_in_named_region(boxes, "normalzone", (15, 18, 2)))

        # 2. 0x0056bea0 ArmyHasSpellCount (42-slot scan, alive/+0x178 gate, count > 0 && >= min)
        creatures = [
            {"active": True, "health": 100, "army_index": 0, "slot_count": 2, "slots": [(26, 1), (26, 0)]},
            {"active": True, "health": 0, "army_index": 0, "slot_count": 1, "slots": [(26, 1)]},
            {"active": True, "health": 50, "army_index": 0, "slot_count": 1, "slots": [(26, 1)]},
            {"active": True, "health": 50, "army_index": 1, "slot_count": 1, "slots": [(26, 1)]},
        ]
        self.assertTrue(V.evt_army_has_spell_count(creatures, 0, 26, 2))
        self.assertFalse(V.evt_army_has_spell_count(creatures, 0, 26, 3))
        self.assertFalse(V.evt_army_has_spell_count(creatures, 0, 99, 0))  # count==0 fails even for min=0

        # 3. 0x0056c1b0 tutorial restriction gate (jump table 0x0056c268)
        gate_spell = [
            {"valid": True, "state": 1, "event_type": 2, "tutorial_command": 2, "tutorial_spell": 14, "tutorial_selected": -1}
        ]
        self.assertFalse(V.evt_is_interface_command_restricted([], 2, arg1_spell=71))
        self.assertFalse(V.evt_is_interface_command_restricted(gate_spell, 2, arg1_spell=14))
        self.assertTrue(V.evt_is_interface_command_restricted(gate_spell, 2, arg1_spell=71))
        self.assertTrue(V.evt_is_interface_command_restricted(gate_spell, 1, arg1_spell=14))
        gate_fly = [
            {"valid": True, "state": 1, "event_type": 2, "tutorial_command": 5, "tutorial_spell": -1, "tutorial_selected": -1}
        ]
        self.assertTrue(V.evt_is_interface_command_restricted(gate_fly, 5))

        # 4. 0x00568100 ProcessTriggerType10
        evs_normal = [
            {"valid": True, "state": 0, "event_type": 2, "conditions_satisfied": True, "pre_pause": 0, "post_pause": 0, "remaining_actions": 1},
        ]
        r_norm = V.evt_process_trigger_type10(False, evs_normal)
        self.assertTrue(r_norm["keep_open"] and r_norm["executed"] == 0)
        evs_skip = [
            {"valid": True, "state": 0, "event_type": 2, "conditions_satisfied": True, "pre_pause": 0, "post_pause": 0, "remaining_actions": 1},
            {"valid": True, "state": 0, "event_type": 2, "conditions_satisfied": True, "pre_pause": 0, "post_pause": 5, "remaining_actions": 1},
            {"valid": True, "state": 0, "event_type": 2, "conditions_satisfied": True, "pre_pause": 0, "post_pause": 0, "remaining_actions": 1},
        ]
        r_skip = V.evt_process_trigger_type10(True, evs_skip)
        self.assertFalse(r_skip["keep_open"])
        self.assertEqual(r_skip["skipped"], [0, 1])  # stops when post_pause != 0

        # 5. 0x004f2eb0 Map::RemoveAnimatedTile
        found, flags, tid, rem = V.map_remove_animated_tile([10, 20, 30], 20, 0x4008, 77, 0)
        self.assertTrue(found)
        self.assertEqual(flags, 0x4000)
        self.assertEqual(tid, 0)
        self.assertEqual(rem, [10, 30])
        found2, flags2, tid2, rem2 = V.map_remove_animated_tile([10, 30], 99, 0x4008, 77, 0)
        self.assertFalse(found2)
        self.assertEqual((flags2, tid2, rem2), (0x4008, 77, [10, 30]))

    def test_negative_control_corrupted_binary_detected(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").exists():
                media_root = alt
            else:
                self.skipTest("Prepared Chaos.exe not available")

        orig = bytearray((media_root / "Chaos.exe").read_bytes())
        corrupt_off = V.TEXT_RAW_START + (0x00566DEF - V.TEXT_VA_START)
        orig[corrupt_off] ^= 0xFF
        tbl_off = V.TEXT_RAW_START + (V.EXECUTE_EVENT_TABLE_VA - V.TEXT_VA_START)
        orig[tbl_off] ^= 0xFF

        with tempfile.TemporaryDirectory() as tmpdir:
            bad_exe = Path(tmpdir) / "Chaos.exe"
            bad_exe.write_bytes(bytes(orig))
            report = V.verify_pe32_binary(bad_exe)
            self.assertFalse(report["ok"])
            self.assertFalse(report["anchors"]["evt_execute_flag_clear_then_set"]["ok"])
            self.assertGreaterEqual(len(report["errors"]), 3)

    def test_live_installed_media_strict(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").exists():
                media_root = alt
            else:
                self.skipTest("Prepared game-nocd installation not available")

        pe_report = V.verify_pe32_binary(media_root / "Chaos.exe")
        self.assertTrue(pe_report["ok"], pe_report["errors"])
        self.assertEqual(pe_report["anchor_verified_count"], len(V.ANCHOR_SPECS))

        script_report = V.verify_installed_scripts(media_root)
        self.assertTrue(script_report["ok"], script_report["errors"])
        self.assertGreaterEqual(script_report["script_file_count"], 36)
        self.assertEqual(len(script_report["event_type_counts"]), 9)


if __name__ == "__main__":
    unittest.main()
