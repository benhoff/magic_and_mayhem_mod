#!/usr/bin/env python3
"""Unit tests for static PE32 melee combat modifiers, poison/MR recovery clamps & speech box scroll."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-combat-modifiers-speech.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_combat_speech", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32CombatModifiersSpeech(unittest.TestCase):
    def test_impetus_loader_scale_and_piecewise_tiers(self) -> None:
        # Retail Impetus=50 -> (5 * 50) // 2 = 125; binary default 25 -> 62.
        self.assertEqual(V.load_impetus_runtime_value(50), 125)
        self.assertEqual(V.load_impetus_runtime_value(25), 62)
        self.assertEqual(V.load_impetus_runtime_value(999), 1250)

        # Piecewise momentum tiers with I=100:
        self.assertEqual(V.compute_impetus_bonus(200, 100), 0)
        self.assertEqual(V.compute_impetus_bonus(350, 100), 150)   # 100 + 150*100//300
        self.assertEqual(V.compute_impetus_bonus(500, 100), 200)   # 100 + 300*100//300
        self.assertEqual(V.compute_impetus_bonus(625, 100), 250)   # 200 + 125*100//250
        self.assertEqual(V.compute_impetus_bonus(875, 100), 350)   # 300 + 125*100//250
        self.assertEqual(V.compute_impetus_bonus(1001, 100), 400)  # 4 * I

    def test_combined_melee_positional_modifier(self) -> None:
        # High ground (+25) + direct rear backstab octant 4 (+50) + max charge (+500) = +575.
        self.assertEqual(
            V.compute_melee_positional_modifier(6, 4, 4, True, 1200, rel_height=25, runtime_impetus=125),
            575,
        )
        # Low ground (-25) + frontal octant 0 (+0) + no impetus = -25.
        self.assertEqual(
            V.compute_melee_positional_modifier(2, 4, 0, False, 900, rel_height=25, runtime_impetus=125),
            -25,
        )

    def test_poison_and_mr_delay_clamp25_quirk(self) -> None:
        self.assertEqual(V.clamp_poison_or_mr_delay(4, default_if_missing=5), 4)
        self.assertEqual(V.clamp_poison_or_mr_delay(None, default_if_missing=5), 5)
        # Exact 0x004e7ccd quirk: retail MRDelay=60 clamps to 25, while missing key defaults to 30!
        self.assertEqual(V.clamp_poison_or_mr_delay(60, default_if_missing=30), 25)
        self.assertEqual(V.clamp_poison_or_mr_delay(None, default_if_missing=30), 30)

    def test_speech_box_scroll_accel_and_decel(self) -> None:
        # Accelerates up to Maxspeed_0=64 by Accelspeed_0=6.
        self.assertEqual(
            V.step_speech_box_speed(60, 100, 40, max_speed=64, start_speed=8, accel_speed=6),
            64,
        )
        # Decelerates down to Startspeed_0=8 when remaining < braking_dist.
        self.assertEqual(
            V.step_speech_box_speed(10, 20, 40, max_speed=64, start_speed=8, accel_speed=6),
            8,
        )

    def test_negative_control_missing_media(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            report = V.verify_media(Path(tmpdir) / "missing")
            self.assertFalse(report["ok"])
            self.assertGreaterEqual(len(report["errors"]), 2)

    def test_installed_media_verification(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").exists():
                media_root = alt
            else:
                self.skipTest("Prepared game-nocd installation not available")

        report = V.verify_media(media_root)
        self.assertTrue(report["ok"], report["errors"])
        self.assertEqual(len(report["pe32"]["anchors"]), 13)
        self.assertEqual(report["derived"]["retail_impetus_runtime"], 125)
        self.assertEqual(report["derived"]["retail_mr_delay_clamped"], 25)


if __name__ == "__main__":
    unittest.main()
