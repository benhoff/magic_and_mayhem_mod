#!/usr/bin/env python3
"""Unit tests for static PE32 3D LOS raymarching, voxel/hitbox collision, ballistic projectiles & AoE splash."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-los-projectile-physics.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_los_proj", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32LosProjectilePhysics(unittest.TestCase):
    def test_3d_tile_and_subtile_range_checks(self) -> None:
        # Horizontal 3 tiles across toroidal seam (tile 1 to tile 62 on 64-wide map -> dx=3).
        ok, dist = V.is_within_tile_range(1, 0, 0, 62, 0, 0, 3, 64, 64)
        self.assertTrue(ok)
        self.assertEqual(dist, 3)

        # Z has half horizontal weight (<<4 vs <<5): dz=4 tiles => 2 tile-equivalents.
        ok_z, dist_z = V.is_within_tile_range(10, 10, 0, 10, 10, 4, 2, 64, 64)
        self.assertTrue(ok_z)
        self.assertEqual(dist_z, 2)

        # Sub-tile range is strict '<'.
        self.assertTrue(V.is_within_subtile_range(0, 0, 0, 30, 40, 0, 51, 64, 64))
        self.assertFalse(V.is_within_subtile_range(0, 0, 0, 30, 40, 0, 50, 64, 64))

    def test_voxel_8x8x4_and_creature_16x16_hitbox(self) -> None:
        mask = bytearray(32)
        # Set voxel (vx=3, vy=5, vz=2) -> byte [2*8 + 5] bit (0x80 >> 3 = 0x10).
        mask[2 * 8 + 5] = 0x10
        self.assertTrue(V.is_voxel_solid(bytes(mask), 3, 5, 2))
        self.assertFalse(V.is_voxel_solid(bytes(mask), 4, 5, 2))

        small_rows, small_h = V.make_creature_hitbox(2, False)
        # Small diamond center (dx=16 -> bit 4, dy=16 -> row 4 = 0xff00) is inside; corner (0, 0) outside.
        self.assertTrue(V.hitbox_contains(small_rows, small_h, 16, 16, 10))
        self.assertFalse(V.hitbox_contains(small_rows, small_h, 0, 0, 10))
        self.assertFalse(V.hitbox_contains(small_rows, small_h, 16, 16, 32))  # z >= 2*16

        big_rows, big_h = V.make_creature_hitbox(3, True)
        # Big 12x12 box: row 2..13 = 0x3ffc (cols 2..13).
        self.assertTrue(V.hitbox_contains(big_rows, big_h, 8, 8, 47))
        self.assertFalse(V.hitbox_contains(big_rows, big_h, 4, 8, 10))  # col 1 is 0 in 0x3ffc
        self.assertFalse(V.hitbox_contains(big_rows, big_h, 8, 8, 48))  # z >= 3*16

    def test_los_raymarch_wall_and_magic_mist_blinding(self) -> None:
        # Clear 3-tile LOS (sub 16 -> sub 112 = 24 quarter-sub steps, cost 48 < budget 128).
        self.assertTrue(
            V.trace_los_quarter_sub(
                16, 16, 16, 112, 16, 16, 256, 64, 64,
                is_voxel_blocked=lambda tx, ty, tz, vx, vy, vz: False,
            )
        )
        # Solid wall at tile (2, 0, 1) blocks LOS.
        self.assertFalse(
            V.trace_los_quarter_sub(
                16, 16, 16, 112, 16, 16, 256, 64, 64,
                is_voxel_blocked=lambda tx, ty, tz, vx, vy, vz: (tx == 2 and ty == 0 and tz == 1),
            )
        )
        # Two tiles of Magic Mist add 2 * 100 = 200 to dist, exceeding budget 128 and blinding LOS!
        self.assertFalse(
            V.trace_los_quarter_sub(
                16, 16, 16, 112, 16, 16, 256, 64, 64,
                is_voxel_blocked=lambda tx, ty, tz, vx, vy, vz: False,
                has_mist=lambda tx, ty, tz: tx in (1, 2),
                ignore_mist=False,
            )
        )
        # Same ray succeeds when ignore_mist=True.
        self.assertTrue(
            V.trace_los_quarter_sub(
                16, 16, 16, 112, 16, 16, 256, 64, 64,
                is_voxel_blocked=lambda tx, ty, tz, vx, vy, vz: False,
                has_mist=lambda tx, ty, tz: tx in (1, 2),
                ignore_mist=True,
            )
        )

    def test_parabolic_ballistic_arc_and_pitch_frames(self) -> None:
        # Launch upward at vz=+12, vx=+10, vy=0 from z=32.
        # t=1: z = trunc(32 + 12 - 0.5*0.969*1) = 43, ascending (pitch frame < 2).
        nx1, ny1, nz1, pf1 = V.eval_ballistic_arc_step(100, 200, 32, 10.0, 0.0, 12.0, 1)
        self.assertEqual((nx1, ny1, nz1), (110, 200, 43))
        self.assertLess(pf1, 2)
        # t=12: apex (vz - g*t ≈ +0.37), level pitch frame == 2.
        _, _, nz12, pf12 = V.eval_ballistic_arc_step(100, 200, 32, 10.0, 0.0, 12.0, 12)
        self.assertEqual(nz12, 106)
        self.assertEqual(pf12, 2)
        # t=25: descending strongly (vz - g*t ≈ -12.22), pitch frame > 2.
        _, _, nz25, pf25 = V.eval_ballistic_arc_step(100, 200, 32, 10.0, 0.0, 12.0, 25)
        self.assertEqual(nz25, 29)
        self.assertGreater(pf25, 2)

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
        self.assertEqual(len(report["pe32"]["anchors"]), 21)


if __name__ == "__main__":
    unittest.main()
