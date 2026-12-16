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
