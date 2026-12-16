#!/usr/bin/env python3
"""Unit tests for static PE32 map tiles, dynamic lighting, FOW, Magic Mist & periodic spawn formulas."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-map-fow-lighting.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_map_fow_lighting", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32MapFowLighting(unittest.TestCase):
    def test_radius_for_index_table(self) -> None:
        self.assertEqual(V.radius_for_index(1), 1)
        self.assertEqual(V.radius_for_index(2), 2)
        self.assertEqual(V.radius_for_index(3), 2)
        self.assertEqual(V.radius_for_index(16), 9)
        self.assertEqual(V.radius_for_index(17), 9)
        self.assertEqual(V.radius_for_index(32), 17)
        self.assertEqual(V.radius_for_index(33), 17)
        with self.assertRaises(ValueError):
            V.radius_for_index(0)
        with self.assertRaises(ValueError):
            V.radius_for_index(34)

    def test_chaos_cfg_clamps_and_ambient_negation(self) -> None:
        self.assertEqual(V.clamp_cfg_ambient_light(50), -50)
        self.assertEqual(V.clamp_cfg_ambient_light(200), -127)
        self.assertEqual(V.clamp_cfg_ambient_light(-200), 127)
        self.assertEqual(V.clamp_cfg_light_ramp(7), 7)
        self.assertEqual(V.clamp_cfg_light_ramp(500), 127)
        self.assertEqual(V.clamp_cfg_light_ramp(-500), -127)
        self.assertEqual(V.clamp_cfg_negative_light_level(-68), -68)
        self.assertEqual(V.clamp_cfg_negative_light_level(25), 0)
        self.assertEqual(V.clamp_cfg_negative_light_level(-200), -127)

    def test_3d_kernel_voxel_attenuation_retail_ramp(self) -> None:
        # Retail LightRamp=7, FOW radius=17: 127 - 17*7 = 8 -> center=-8, edge=-127.
        self.assertEqual(V.kernel_voxel_value(0, 0, 0, 17, 7), -8)
        self.assertEqual(V.kernel_voxel_value(1, 0, 0, 17, 7), -15)
        self.assertEqual(V.kernel_voxel_value(0, 1, 0, 17, 7), -15)
        self.assertEqual(V.kernel_voxel_value(0, 0, 1, 17, 7), -15)
        self.assertEqual(V.kernel_voxel_value(17, 0, 0, 17, 7), -127)
        # Smaller radius R=10: 127 - 70 = 57 -> center=-57, edge=-127.
        self.assertEqual(V.kernel_voxel_value(0, 0, 0, 10, 7), -57)
        self.assertEqual(V.kernel_voxel_value(10, 0, 0, 10, 7), -127)
        # Diagonal (10, 10, 0) exceeds radius -> clamps to -127.
        self.assertEqual(V.kernel_voxel_value(10, 10, 0, 10, 7), -127)

    def test_dynamic_light_saturating_additive_blend(self) -> None:
        # In [-127, 0] brightness space (B = v + 127), blend is min(127, B1 + B2) - 127.
        self.assertEqual(V.blend_dynamic_light(-127, -127), -127)
        self.assertEqual(V.blend_dynamic_light(-127, -50), -50)
        self.assertEqual(V.blend_dynamic_light(-50, -50), 0)  # 77 + 77 = 154 -> clamp 127 -> 0
        self.assertEqual(V.blend_dynamic_light(-100, -100), -73)  # 27 + 27 = 54 -> -73
        self.assertEqual(V.blend_dynamic_light(0, -100), 0)

    def test_fow_live_reveal_and_explored_shroud_cap(self) -> None:
        # Bright unit vision (-8) lifts live to -8 and shroud to AmbientLight (-50).
        live, shroud = V.apply_fow_sample(-127, -127, -8, -50)
        self.assertEqual(live, -8)
        self.assertEqual(shroud, -50)

        # Dim peripheral vision (-90) lifts shroud only to -90 (below cap -50).
        live2, shroud2 = V.apply_fow_sample(-127, -127, -90, -50)
        self.assertEqual(live2, -90)
        self.assertEqual(shroud2, -90)

        # Already explored shroud (-50) never darkens when peripheral vision (-90) overlaps.
        live3, shroud3 = V.apply_fow_sample(-40, -50, -90, -50)
        self.assertEqual(live3, -40)
        self.assertEqual(shroud3, -50)

    def test_amortized_batch_schedulers_cover_all_units(self) -> None:
        # 8-tick FOW scheduler processes all N units within 8 ticks.
        for total in (1, 5, 8, 9, 23, 64):
            rem = total
            processed = 0
            for subtick in range(V.FOW_AMORTIZED_TICKS):
                batch = V.amortized_batch_size(rem, subtick, V.FOW_AMORTIZED_TICKS)
                take = min(rem, batch)
                processed += take
                rem -= take
            self.assertEqual(processed, total)
            self.assertEqual(rem, 0)

        # 2-tick Dynamic Lighting scheduler processes all M emitting spells within 2 ticks.
        for total in (1, 2, 3, 17):
            rem = total
            processed = 0
            for subtick in range(V.LIGHT_AMORTIZED_TICKS):
                batch = V.amortized_batch_size(rem, subtick, V.LIGHT_AMORTIZED_TICKS)
                take = min(rem, batch)
                processed += take
                rem -= take
            self.assertEqual(processed, total)
            self.assertEqual(rem, 0)

        # Force refresh processes everything in one tick.
        self.assertEqual(V.amortized_batch_size(37, 0, 8, force_refresh=True), 37)

    def test_magic_mist_2tick_half_grid_decay(self) -> None:
        cells = [
            {"ttl": 4, "anim_frame": 0, "anim_delay": 2},
            {"ttl": 0, "anim_frame": 0, "anim_delay": 0},
            {"ttl": 1, "anim_frame": 2, "anim_delay": 1},
            {"ttl": 3, "anim_frame": 0, "anim_delay": 3},
        ]
        # Tick 1 (phase 0): updates cells[0..2)
        phase, active, count = V.step_magic_mist_grid(cells, 0, True, 0, 3, 4)
        self.assertEqual((phase, active, count), (1, True, 1))
        self.assertEqual(cells[0], {"ttl": 2, "anim_frame": 1, "anim_delay": 4})
        self.assertEqual(cells[2]["ttl"], 1)  # second half untouched on phase 0

        # Tick 2 (phase 1): updates cells[2..4)
        phase, active, count = V.step_magic_mist_grid(cells, phase, active, count, 3, 4)
        self.assertEqual((phase, active, count), (0, True, 3))
        self.assertEqual(cells[2], {"ttl": 0, "anim_frame": 0, "anim_delay": 4})  # frame wrapped 3->0
        self.assertEqual(cells[3], {"ttl": 1, "anim_frame": 0, "anim_delay": 1})

        # Tick 3 (phase 0) & Tick 4 (phase 1): remaining TTLs expire to 0; next full pass turns inactive.
        phase, active, count = V.step_magic_mist_grid(cells, phase, active, count, 3, 4)
        phase, active, count = V.step_magic_mist_grid(cells, phase, active, count, 3, 4)
        self.assertTrue(all(c["ttl"] == 0 for c in cells))
        # One more 2-tick sweep sees 0 active cells and shuts down active_flag.
        phase, active, count = V.step_magic_mist_grid(cells, phase, active, count, 3, 4)
        phase, active, count = V.step_magic_mist_grid(cells, phase, active, count, 3, 4)
        self.assertEqual((phase, active, count), (0, False, 0))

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
        self.assertEqual(len(report["pe32"]["anchors"]), 19)
        self.assertEqual(len(report["pe32"]["data_defaults"]), 6)
        self.assertEqual(report["chaos_cfg"]["effective_ambient_light"], -50)


if __name__ == "__main__":
    unittest.main()
