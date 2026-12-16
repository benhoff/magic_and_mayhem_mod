#!/usr/bin/env python3
"""Unit tests for static PE32 pathfinding scheduler & corridor obstacle verifier."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-pathfinding-scheduler.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_pathfinding_scheduler", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32PathfindingScheduler(unittest.TestCase):
    def test_route_budget_and_periodic_stagger_formulas(self) -> None:
        self.assertEqual(V.sched_tick_route_budget(0), 53)
        self.assertEqual(V.sched_tick_route_budget(1), 0)

        self.assertEqual(V.sched_periodic_hits(20, 0, 20, is_multiplayer=False), (True, True))
        self.assertEqual(V.sched_periodic_hits(20, 0, 20, is_multiplayer=True), (True, False))
        self.assertEqual(V.sched_periodic_hits(95, 15, 5, is_multiplayer=False), (True, True))
        self.assertEqual(V.sched_advance_phases(19, 89), (0, 0))
        self.assertEqual(V.sched_advance_phases(5, 12), (6, 13))

    def test_continuation_budget_and_guard_state_machine(self) -> None:
        self.assertEqual(V.cont_request_budget(0, 0), 70)
        self.assertEqual(V.cont_request_budget(0, 1), 210)
        self.assertEqual(V.cont_request_budget(1, 0), 210)

        # Exhausts tick budget (53) while request budget (210) still has 157 left -> save continuation!
        self.assertEqual(V.cont_step_budget_transition(53, 210, 0), (0, 157, True))
        # Finishes with 10 steps remaining in tick slice -> no continuation saved
        self.assertEqual(V.cont_step_budget_transition(53, 70, 10), (10, 27, False))
        # Exhausts final 20 steps of request budget with tick budget remaining -> no continuation saved
        self.assertEqual(V.cont_step_budget_transition(53, 20, 0), (33, 0, False))
        # Exact tie: both hit 0 -> req_budget == 0 so do NOT save continuation
        self.assertEqual(V.cont_step_budget_transition(53, 53, 0), (0, 0, False))

        self.assertTrue(V.cont_guard_blocks(1, 0))
        self.assertFalse(V.cont_guard_blocks(1, 1))
        self.assertFalse(V.cont_guard_blocks(0, 0))

    def test_world_1step_vs_10step_and_corridor_obstacle_filters(self) -> None:
        self.assertEqual(
            V.world_corridor_step_count(sim_paused=False, regional_enabled=True, paused_catchup_flag=False),
            1,
        )
        self.assertEqual(
            V.world_corridor_step_count(sim_paused=False, regional_enabled=False, paused_catchup_flag=True),
            0,
        )
        self.assertEqual(
            V.world_corridor_step_count(sim_paused=True, regional_enabled=False, paused_catchup_flag=True),
            10,
        )
        self.assertEqual(
            V.world_corridor_step_count(sim_paused=True, regional_enabled=True, paused_catchup_flag=False),
            0,
        )

        # Priority ring wraps at 1345 (0x541)
        self.assertEqual(V.corridor_ring_advance(1343), 1344)
        self.assertEqual(V.corridor_ring_advance(1344), 0)

        # Torus-wrapped octagonal distance & 8-tile / 5-tile mixed-passability filters
        self.assertEqual(V.corridor_octagonal_distance(1, 1, 99, 1, 100, 100), 2)
        self.assertEqual(V.corridor_octagonal_distance(0, 0, 6, 4, 100, 100), 8)
        self.assertTrue(V.corridor_pair_allowed(8, passable_a=True, passable_b=True))
        self.assertFalse(V.corridor_pair_allowed(9, passable_a=True, passable_b=True))
        self.assertTrue(V.corridor_pair_allowed(5, passable_a=True, passable_b=False))
        self.assertFalse(V.corridor_pair_allowed(6, passable_a=True, passable_b=False))
        self.assertFalse(V.corridor_pair_allowed(6, passable_a=False, passable_b=True))

    def test_negative_control_rejects_corrupted_binary(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            fake = Path(tmpdir) / "Chaos.exe"
            fake.write_bytes(b"\x00" * 0x200000)
            res = V.verify_pe32_binary(fake)
            self.assertFalse(res["ok"])
            self.assertEqual(res["anchor_verified_count"], 0)
            self.assertGreaterEqual(len(res["errors"]), len(V.ANCHOR_SPECS))

    def test_live_installed_chaos_exe_all_17_anchors_pass(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        exe_path = repo_root / "working" / "game-nocd" / "Chaos.exe"
        if not exe_path.is_file():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd/Chaos.exe")
            if alt.is_file():
                exe_path = alt
            else:
                self.skipTest("Prepared Chaos.exe not available")
        res = V.verify_pe32_binary(exe_path)
        self.assertTrue(res["ok"], res["errors"])
        self.assertEqual(res["anchor_verified_count"], 17)
        self.assertEqual(res["anchor_expected_count"], 17)


if __name__ == "__main__":
    unittest.main()
