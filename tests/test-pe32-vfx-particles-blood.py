#!/usr/bin/env python3
"""Unit tests for static PE32 VFX particle pool, spell-cast splitting, blood/gore & pest-fly physics."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-vfx-particles-blood.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_vfx_blood", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32VfxParticlesBlood(unittest.TestCase):
    def test_base_particle_toroidal_wrap_and_z_termination(self) -> None:
        # Toroidal X/Y wraparound with positive Z.
        alive, nx, ny, nz = V.step_base_particle(2, 62, 10, -5, 4, 2, 64, 64, 32)
        self.assertTrue(alive)
        self.assertEqual((nx, ny, nz), (61, 2, 12))

        # Floor impact (z == 0 and vz < 0) despawns.
        alive_floor, _, _, nz_floor = V.step_base_particle(10, 10, 2, 0, 0, -3, 64, 64, 32)
        self.assertFalse(alive_floor)
        self.assertEqual(nz_floor, 0)

        # Ceiling escape (z > 2*worldSubD and vz >= 0) despawns.
        alive_ceil, _, _, nz_ceil = V.step_base_particle(10, 10, 64, 0, 0, 1, 64, 64, 32)
        self.assertFalse(alive_ceil)
        self.assertEqual(nz_ceil, 65)

    def test_spell_cast_particle_split_trigger(self) -> None:
        # Retail Delay=5, threshold=10.
        self.assertFalse(V.should_split_cast_particle(-4, 11, 5))
        self.assertTrue(V.should_split_cast_particle(-5, 50, 5))
        self.assertTrue(V.should_split_cast_particle(0, 10, 5))

    def test_blood_vs_gore_and_textured_gore_gradient(self) -> None:
        # Exact `<= PercentAsGore` comparison at 0x00548e78.
        self.assertTrue(V.should_spawn_gore(50, 50))
        self.assertFalse(V.should_spawn_gore(51, 50))
        self.assertTrue(V.should_spawn_gore(99, 100))

        # Diagonal gradient: (0,0) -> upper (1.25), (W-1,H-1) -> lower (0.75).
        self.assertAlmostEqual(V.textured_gore_scale(0, 0, 4, 4, 1.25, 0.75), 1.25, places=6)
        self.assertAlmostEqual(V.textured_gore_scale(3, 3, 4, 4, 1.25, 0.75), 0.75, places=6)
        self.assertAlmostEqual(V.textured_gore_scale(1, 1, 3, 3, 1.25, 0.75), 1.00, places=6)

    def test_pest_fly_velocity_clamp(self) -> None:
        self.assertEqual(V.clamp_pest_fly_velocity(12, 8), 8)
        self.assertEqual(V.clamp_pest_fly_velocity(-12, 8), -8)
        self.assertEqual(V.clamp_pest_fly_velocity(-3, 8), -3)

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
        self.assertEqual(len(report["pe32"]["anchors"]), 14)
        self.assertEqual(len(report["pe32"]["data_defaults"]), 20)


if __name__ == "__main__":
    unittest.main()
