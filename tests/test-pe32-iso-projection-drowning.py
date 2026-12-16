#!/usr/bin/env python3
"""Unit tests for static PE32 4-rotation isometric projection & creature drowning rules."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-iso-projection-drowning.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_iso_drown", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32IsoProjectionDrowning(unittest.TestCase):
    def test_4_rotation_projection_and_trunc_div2(self) -> None:
        # Center of camera tile (10, 10, 4) -> sub (336, 336, 64) maps to viewport center (320, 240).
        for rot in range(4):
            self.assertEqual(
                V.project_subtile(336, 336, 64, cam_tile_x=10, cam_tile_y=10, cam_tile_z=4, rotation=rot),
                (320, 240),
            )

        # Delta (+1 tile X = -32 dx, +0 dy, +1 tile Z = -16 dz):
        # rot 0: x=320+(0 - -32)=352, y=240-16 - tdiv2(-32)=240
        self.assertEqual(
            V.project_subtile(368, 336, 80, cam_tile_x=10, cam_tile_y=10, cam_tile_z=4, rotation=0),
            (352, 240),
        )
        # rot 1: x=320-(-32)=352, y=240-16 + tdiv2(-32)=208
        self.assertEqual(
            V.project_subtile(368, 336, 80, cam_tile_x=10, cam_tile_y=10, cam_tile_z=4, rotation=1),
            (352, 208),
        )
        # rot 2: x=320+(-32)=288, y=240-16 + tdiv2(-32)=208
        self.assertEqual(
            V.project_subtile(368, 336, 80, cam_tile_x=10, cam_tile_y=10, cam_tile_z=4, rotation=2),
            (288, 208),
        )
        # rot 3: x=320+(-32)=288, y=240-16 - tdiv2(-32)=240
        self.assertEqual(
            V.project_subtile(368, 336, 80, cam_tile_x=10, cam_tile_y=10, cam_tile_z=4, rotation=3),
            (288, 240),
        )

        # Verify signed truncation toward zero on odd negative delta (-3 -> -1, NOT floor -2).
        self.assertEqual(V.tdiv2(-3), -1)
        self.assertEqual(V.tdiv2(3), 1)

    def test_toroidal_projection_across_map_seam(self) -> None:
        # 64-tile map (2048 sub-units): camera at tile 0 (sub 16), world at tile 63 center (sub 2032)
        # -> dx = 16 - 2032 = -2016 -> wraps to +32 (one tile west!).
        p_seam = V.project_subtile(2032, 16, 0, cam_tile_x=0, cam_tile_y=0, cam_tile_z=0, map_tiles_w=64, map_tiles_h=64, rotation=0)
        p_direct = V.project_subtile(-16, 16, 0, cam_tile_x=0, cam_tile_y=0, cam_tile_z=0, map_tiles_w=64, map_tiles_h=64, rotation=0)
        self.assertEqual(p_seam, p_direct)

    def test_drowning_swimming_ability_switch(self) -> None:
        # SwimmingAbility 0/1: drowns iff z + height - 1 < water_level.
        self.assertTrue(V.creature_is_drowning(2, 4, 6, 0))   # topZ=5 < 6
        self.assertFalse(V.creature_is_drowning(3, 4, 6, 1))  # topZ=6 >= 6
        # SwimmingAbility 2: one tile deeper; at water_level - 1 depends on surface support.
        self.assertTrue(V.creature_is_drowning(1, 4, 6, 2))   # topZ=4 < 5
        self.assertTrue(V.creature_is_drowning(2, 4, 6, 2, has_surface_support=False))  # topZ=5
        self.assertFalse(V.creature_is_drowning(2, 4, 6, 2, has_surface_support=True))  # topZ=5 supported
        self.assertFalse(V.creature_is_drowning(3, 4, 6, 2))  # topZ=6 > 5
        # SwimmingAbility 3: amphibious / never drowns.
        self.assertFalse(V.creature_is_drowning(0, 1, 6, 3))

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
        self.assertEqual(len(report["pe32"]["anchors"]), 12)


if __name__ == "__main__":
    unittest.main()
