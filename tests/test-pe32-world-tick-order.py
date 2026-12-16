#!/usr/bin/env python3
"""Unit tests for static PE32 master 20 Hz World::Update tick order and verifier."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-world-tick-order.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_world_tick_order", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32WorldTickOrder(unittest.TestCase):
    def test_periodic_512_and_corridor_steps(self) -> None:
        self.assertTrue(V.should_run_periodic_512_hook(0))
        self.assertFalse(V.should_run_periodic_512_hook(1))
        self.assertFalse(V.should_run_periodic_512_hook(511))
        self.assertTrue(V.should_run_periodic_512_hook(512))
        self.assertTrue(V.should_run_periodic_512_hook(1024))

        self.assertEqual(V.corridor_steps_for_tick(True, True), 1)
        self.assertEqual(V.corridor_steps_for_tick(True, False), 1)
        self.assertEqual(V.corridor_steps_for_tick(False, True), 10)
        self.assertEqual(V.corridor_steps_for_tick(False, False), 0)

    def test_frame_skip_clamps(self) -> None:
        self.assertEqual(V.clamp_skip_x_frames(5, min_frame_skip=10), 10)
        self.assertEqual(V.clamp_skip_x_frames(10, min_frame_skip=10), 10)
        self.assertEqual(V.clamp_skip_x_frames(11, min_frame_skip=10), 11)
        self.assertEqual(V.clamp_skip_x_frames(50, min_frame_skip=10), 11)

        self.assertEqual(V.clamp_max_skip_x_frames(-3), 0)
        self.assertEqual(V.clamp_max_skip_x_frames(0), 0)
        self.assertEqual(V.clamp_max_skip_x_frames(8), 8)
        self.assertEqual(V.clamp_max_skip_x_frames(16), 16)
        self.assertEqual(V.clamp_max_skip_x_frames(99), 16)

    def test_live_vs_paused_tick_order_invariants(self) -> None:
        live = V.ordered_live_tick_phases(paused=False, fow_enabled=True)
        # Key ordering invariants from 0x0046b437..0x0046b915:
        self.assertLess(live.index("net_process_frame"), live.index("inc_game_tick"))
        self.assertLess(live.index("creature_base_tick"), live.index("pathfinding_scheduler"))
        self.assertLess(live.index("pathfinding_scheduler"), live.index("creature_pool_ai_combat"))
        self.assertLess(live.index("creature_pool_ai_combat"), live.index("spell_pool_tick"))
        self.assertLess(live.index("spell_pool_tick"), live.index("battle_victory_check"))
        self.assertLess(live.index("fow_grid"), live.index("evt_script_vm"))

        paused = V.ordered_live_tick_phases(paused=True)
        self.assertNotIn("inc_game_tick", paused)
        self.assertNotIn("evt_script_vm", paused)
        self.assertIn("spell_pool_tick", paused)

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
        corrupt_off = V.TEXT_RAW_START + (0x0046B79F - V.TEXT_VA_START)
        orig[corrupt_off + 1] ^= 0xFF

        with tempfile.TemporaryDirectory() as tmpdir:
            bad_exe = Path(tmpdir) / "Chaos.exe"
            bad_exe.write_bytes(bytes(orig))
            report = V.verify_pe32_binary(bad_exe)
            self.assertFalse(report["ok"])
            self.assertFalse(report["anchors"]["world_update_pathfind_then_pool"]["ok"])
            self.assertGreaterEqual(len(report["errors"]), 3)

    def test_live_installed_media_strict(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").exists():
                media_root = alt
            else:
                self.skipTest("Prepared Chaos.exe not available")

        pe_report = V.verify_pe32_binary(media_root / "Chaos.exe")
        self.assertTrue(pe_report["ok"], pe_report["errors"])
        self.assertEqual(pe_report["anchor_verified_count"], len(V.ANCHOR_SPECS))
        self.assertEqual(
            pe_report["call_sequence_verified_count"],
            len(V.EXPECTED_TICK_CALL_SEQUENCE),
        )


if __name__ == "__main__":
    unittest.main()
