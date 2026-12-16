#!/usr/bin/env python3
"""Unit tests for static PE32 creature status-effect decay, DOTs, regen, and 16-state AI FSM recovery."""

from __future__ import annotations

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = REPO_ROOT / "tools" / "verify-pe32-creature-status-fsm.py"


def _load_verifier():
    spec = importlib.util.spec_from_file_location("verify_pe32_creature_status_fsm", VERIFIER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def _find_installed_media() -> Path | None:
    candidates = [REPO_ROOT / "working" / "game-nocd"]
    git_proc = subprocess.run(
        ["git", "-C", str(REPO_ROOT), "rev-parse", "--git-common-dir"],
        text=True,
        capture_output=True,
    )
    if git_proc.returncode == 0 and git_proc.stdout.strip():
        common_dir = Path(git_proc.stdout.strip())
        if not common_dir.is_absolute():
            common_dir = (REPO_ROOT / common_dir).resolve()
        candidates.append(common_dir.parent / "working" / "game-nocd")
    for cand in candidates:
        if (cand / "Chaos.exe").is_file():
            return cand
    return None


V = _load_verifier()


class TestCreatureStatusAndFsmFormulas(unittest.TestCase):
    def test_chaos_cfg_delay_clamps_and_defaults(self) -> None:
        # [POISON_POINTS] PoisonDelay: default 5, present clamp [0, 25]
        self.assertEqual(V.clamp_poison_delay(None), 5)
        self.assertEqual(V.clamp_poison_delay("4"), 4)
        self.assertEqual(V.clamp_poison_delay("-3"), 0)
        self.assertEqual(V.clamp_poison_delay("0"), 0)
        self.assertEqual(V.clamp_poison_delay("25"), 25)
        self.assertEqual(V.clamp_poison_delay("99"), 25)

        # [MR_RECOVERY] MRDelay: missing default 30, present clamp [0, 25] (60; -> 25!)
        self.assertEqual(V.clamp_mr_recovery_delay(None), 30)
        self.assertEqual(V.clamp_mr_recovery_delay("60;"), 25)
        self.assertEqual(V.clamp_mr_recovery_delay("12"), 12)
        self.assertEqual(V.clamp_mr_recovery_delay("-5"), 0)
        self.assertEqual(V.clamp_mr_recovery_delay("26"), 25)

    def test_invisibility_warning_expiry_and_wraith_guard(self) -> None:
        # At 20 ticks: swaps PRINTFX 3 -> 6 and decrements to 19
        nxt, ev, dirty = V.step_invisibility(20, species_id=0)
        self.assertEqual((nxt, ev, dirty), (19, ["remove_fx:3", "add_fx:6"], False))

        # Normal creature decays from 19 -> 18, and 1 -> 0 clears PRINTFX 6 + dirty
        self.assertEqual(V.step_invisibility(19, species_id=0), (18, [], False))
        self.assertEqual(V.step_invisibility(1, species_id=0), (0, ["remove_fx:6"], True))

        # Wraith (species 13) innate invisibility never decays while > 1 (except exact 20 branch)
        self.assertEqual(V.step_invisibility(50, species_id=13), (50, [], False))
        self.assertEqual(V.step_invisibility(2, species_id=13), (2, [], False))

    def test_illusion_decay_minus5_warning_and_dispel(self) -> None:
        # 36 -> 31 (no warning yet)
        self.assertEqual(V.step_illusion_lifespan(36, False), (31, False, False, False))
        # 31 -> 26 (<= 30 triggers fade warning once)
        self.assertEqual(V.step_illusion_lifespan(31, False), (26, True, True, False))
        # Already warned does not re-trigger
        self.assertEqual(V.step_illusion_lifespan(26, True), (21, True, False, False))
        # Clamps to 0 and dispels immediately
        self.assertEqual(V.step_illusion_lifespan(3, True), (0, True, False, True))

    def test_on_fire_dot_and_cooldown_recovery(self) -> None:
        # Sub-timer 0 deals species.BurnDamage and reloads SPELL_58.Data1 (10)
        self.assertEqual(V.step_on_fire_dot(5, 0, -2, 13, 10), (4, 10, -3, 13))
        # Non-zero sub-timer decrements without dealing damage
        self.assertEqual(V.step_on_fire_dot(4, 10, -3, 13, 10), (3, 9, -4, 0))
        # Once extinguished, negative heat counter recovers +1/tick toward 0
        self.assertEqual(V.step_on_fire_dot(0, 5, -4, 13, 10), (0, 5, -3, 0))
        self.assertEqual(V.step_on_fire_dot(0, 5, 0, 13, 10), (0, 5, 0, 0))

    def test_earthbind_and_petrify_transitions(self) -> None:
        self.assertEqual(V.step_earthbind(2, can_fly_species=True), (1, False))
        self.assertEqual(V.step_earthbind(1, can_fly_species=True), (0, True))
        self.assertEqual(V.step_earthbind(1, can_fly_species=False, special_kind=3), (0, True))
        self.assertEqual(V.step_earthbind(1, can_fly_species=False, special_kind=0), (0, False))

        # Petrify transitions 1 -> -1 permanent stone sentinel and stays at -1
        self.assertEqual(V.step_petrify(2), (1, False))
        self.assertEqual(V.step_petrify(1), (-1, True))
        self.assertEqual(V.step_petrify(-1), (-1, False))

    def test_pestilence_cure_quirk_and_self_intelligence_contagion(self) -> None:
        # SPELL_65: strength=15, damage=10; Wizard ImmuneSystem=2 (stay=88), Intelligence=50 (spread=23)
        res = V.step_pestilence_tick(
            alive=True,
            immune_to_damage_flag=False,
            spell65_strength=15,
            spell65_damage=10,
            self_immune_system=2,
            self_intelligence=50,
            cure_roll=89,  # > 88 -> cured, yet still takes 10 damage on this tick!
            neighbor_rolls=[(False, 22), (False, 23), (True, 0)],
            game_tick=100,
        )
        self.assertTrue(res["cured"])
        self.assertEqual(res["damage"], 10)
        self.assertEqual(res["spread_chance"], 23)
        self.assertEqual(res["infected_neighbors"], [0])
        self.assertEqual(res["next_tick"], 150)

        # Roll == 88 stays infected (strict > required to cure)
        res_stay = V.step_pestilence_tick(
            alive=True,
            immune_to_damage_flag=True,
            spell65_strength=15,
            spell65_damage=10,
            self_immune_system=2,
            self_intelligence=50,
            cure_roll=88,
            neighbor_rolls=[],
            game_tick=200,
        )
        self.assertFalse(res_stay["cured"])
        self.assertEqual(res_stay["damage"], 0)
        self.assertEqual(res_stay["next_tick"], 250)

    def test_venom_dot_and_mr_recovery_strict_gt(self) -> None:
        # Strict game_tick > next_tick
        self.assertEqual(V.step_venom_dot(5, 100, 100, 4), (5, 100, 0))
        self.assertEqual(V.step_venom_dot(5, 100, 101, 4), (4, 105, 1))

        self.assertEqual(V.step_mr_recovery(40, 50, 100, 100, 25), (40, 100))
        self.assertEqual(V.step_mr_recovery(40, 50, 100, 101, 25), (41, 126))
        self.assertEqual(V.step_mr_recovery(50, 50, 100, 150, 25), (50, 100))

    def test_can_fire_ranged_dragon_airborne_block(self) -> None:
        self.assertFalse(V.can_fire_ranged(18, True, 8, 500, 400, False, False))
        self.assertTrue(V.can_fire_ranged(18, False, 8, 500, 500, False, False))
        self.assertFalse(V.can_fire_ranged(0, False, 0, 500, 400, False, False))
        self.assertFalse(V.can_fire_ranged(18, False, 8, 499, 500, False, False))
        self.assertFalse(V.can_fire_ranged(18, False, 8, 500, 500, True, False))
        self.assertFalse(V.can_fire_ranged(18, False, 8, 500, 500, False, True))

    def test_fsm_dead_lock_cleanup_and_pending_preserve(self) -> None:
        fsm = V.BehaviorFSMState(alive=True, current_state=2, pending_state=0, action_locked=True)
        # Action lock defers transition into pending_state
        self.assertFalse(V.set_behavior_state(fsm, 3))
        self.assertEqual((fsm.current_state, fsm.pending_state), (2, 3))

        # Unlock and enter stun state 8: releases state 2 effects AND preserves pending_state=3
        fsm.action_locked = False
        self.assertTrue(V.set_behavior_state(fsm, 8))
        self.assertEqual(fsm.current_state, 8)
        self.assertEqual(fsm.pending_state, 3)
        self.assertEqual(fsm.released_state2_effects, 1)

        # State 14 also preserves pending_state
        self.assertTrue(V.set_behavior_state(fsm, 14))
        self.assertEqual(fsm.pending_state, 3)

        # Normal state 1 clears pending_state
        self.assertTrue(V.set_behavior_state(fsm, 1))
        self.assertEqual(fsm.pending_state, 0)

        # Dead creature only accepts state 5 (once) and state 16
        fsm.alive = False
        self.assertFalse(V.set_behavior_state(fsm, 3))
        self.assertTrue(V.set_behavior_state(fsm, 5))
        self.assertFalse(V.set_behavior_state(fsm, 5))
        self.assertTrue(V.set_behavior_state(fsm, 16))


class TestLivePe32Verification(unittest.TestCase):
    def test_live_chaos_exe_and_configs(self) -> None:
        media = _find_installed_media()
        if media is None:
            self.skipTest("working/game-nocd/Chaos.exe not present")
        report = V.run_verification(media)
        self.assertTrue(report["ok"], msg=report)
        self.assertEqual(len(report["binary"]["anchors"]), len(V.BINARY_ANCHORS))
        self.assertEqual(len(report["binary"]["fsm_handlers"]), 16)
        self.assertEqual(report["binary"]["fsm_handlers"]["12"]["handler_va"], "0x0")
        self.assertEqual(report["configs"]["verified_fields"]["chaos.MR_RECOVERY.MRDelay"]["clamped"], 25)

    def test_corruption_guard_detects_tampered_jump_table(self) -> None:
        media = _find_installed_media()
        if media is None:
            self.skipTest("working/game-nocd/Chaos.exe not present")
        raw = bytearray((media / "Chaos.exe").read_bytes())
        # Corrupt state 1 jump-table entry
        jt_off = 0x1000 + (V.FSM_JUMP_TABLE_VA - 0x00401000)
        raw[jt_off] ^= 0xFF
        with tempfile.TemporaryDirectory() as td:
            bad_exe = Path(td) / "Chaos.exe"
            bad_exe.write_bytes(raw)
            res = V.verify_pe32_binary(bad_exe)
            self.assertFalse(res["ok"])
            self.assertTrue(any("SHA-256" in e for e in res["errors"]))
            self.assertTrue(any("FSM state 1" in e for e in res["errors"]))


if __name__ == "__main__":
    unittest.main()
