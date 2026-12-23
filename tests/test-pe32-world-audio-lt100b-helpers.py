#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-world-audio-lt100b-helpers.py (Batch 8: 8 functions, 341 B)."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = ROOT / "tools" / "verify-pe32-world-audio-lt100b-helpers.py"


def _load_verifier():
    spec = importlib.util.spec_from_file_location("verify_world_audio_lt100b", VERIFIER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


V = _load_verifier()


class TestPe32WorldAudioLt100bHelpers(unittest.TestCase):
    def test_world_helpers_0x00468ad0_to_0x0055a5b0(self) -> None:
        # 0x00468ad0 WorldObject spawn wrapper
        ok, obj = V.world_object_spawn_and_register(0, 12, 3, 4, 1)
        self.assertFalse(ok)
        self.assertIsNone(obj)
        ok, obj = V.world_object_spawn_and_register(2, 12, 3, 4, 1)
        self.assertTrue(ok)
        self.assertEqual(obj, {"type": 12, "x": 3, "y": 4, "z": 1})

        # 0x004f7670 Map::FindFirstFreePoPSlot (15 slots)
        occupied = [(1, 0, 0), (0, 2, 0), (0, 0, 3), (0, 0, 0)] + [(1, 1, 1)] * 11
        self.assertEqual(V.map_find_first_free_pop_slot(occupied), 3)
        self.assertEqual(V.map_find_first_free_pop_slot([(1, 0, 0)] * 15), 15)

        # 0x005024c0 WorldObject::ResetDefaults
        self.assertEqual(
            V.world_object_reset_defaults(),
            {"0x00": 0, "0x04": 5, "0x08": 21, "0x13": 0, "0x14": 0},
        )

        # 0x00544d60 WorldObjectManager::NextActive (stride 0x7e)
        cur = V.WorldObjectCursor([0, 1, 0, 1, 0])
        self.assertEqual(cur.next_active_offset(), 1 * 0x7E)
        self.assertEqual(cur.next_active_offset(), 3 * 0x7E)
        self.assertIsNone(cur.next_active_offset())

        # 0x0055a5b0 EventManager::ResetAll
        res = V.event_manager_reset_all(7)
        self.assertEqual(res["reset_events"], 7)
        self.assertEqual(res["zeroed_dwords_at_0x28"], 100)

    def test_timer_hud_alarm_0x004de610(self) -> None:
        call = V.timer_hud_start_alarm_loop()
        self.assertEqual(call["sound_id"], 1048)
        self.assertEqual(call["loop"], 1)
        self.assertEqual(call["voice_handle_offset"], 0x4F)
        self.assertEqual(call["alarm_latch_offset"], 0x4E)
        self.assertEqual(call["alarm_latch_value"], 1)

    def test_pe32_binary_and_sounds_ini_anchors(self) -> None:
        self.assertEqual(len(V.ANCHOR_SPECS), 8)
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").is_file():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").is_file():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        pe = V.verify_pe32_binary(media / "Chaos.exe")
        self.assertTrue(pe["ok"], pe["errors"])
        self.assertEqual(pe["anchor_verified_count"], 8)
        self.assertEqual(pe["total_anchor_bytes"], 341)
        snd = V.verify_sounds_ini(media)
        self.assertTrue(snd["ok"], snd["errors"])


if __name__ == "__main__":
    unittest.main()
