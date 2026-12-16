#!/usr/bin/env python3
"""Unit tests for static PE32 palette Colour-LUT, twilight desaturation & underwater shading."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-palette-lut-underwater.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_lut_uw", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32PaletteLutUnderwater(unittest.TestCase):
    def test_shade_level_shift_table(self) -> None:
        self.assertEqual(V.shade_level_shift(2), 7)
        self.assertEqual(V.shade_level_shift(4), 6)
        self.assertEqual(V.shade_level_shift(8), 5)
        self.assertEqual(V.shade_level_shift(16), 4)
        self.assertEqual(V.shade_level_shift(32), 3)
        self.assertEqual(V.shade_level_shift(64), 2)
        self.assertEqual(V.shade_level_shift(128), 1)
        self.assertEqual(V.shade_level_shift(256), 0)
        self.assertEqual(V.shade_level_shift(12), 0)

    def test_hill_curve_half_knee_and_desaturation(self) -> None:
        # At darkness == 0, colour is preserved bit-for-bit.
        self.assertEqual(V.shade_rgb_hill(200, 100, 50, 0), (200, 100, 50))
        # At darkness == LightCurve == ColourFactor == 50:
        # desatWeight = 0.5, brightScale = 0.5.
        # Pure grey (200, 200, 200) -> luma=200 -> exact half brightness (100, 100, 100).
        self.assertEqual(V.shade_rgb_hill(200, 200, 200, 50), (100, 100, 100))
        # Saturated red (200, 0, 0): luma = 60; R_desat = 200 + (60-200)*0.5 = 130; *0.5 = 65; G/B stay 0.
        self.assertEqual(V.shade_rgb_hill(200, 0, 0, 50), (65, 0, 0))
        # Row 1 forced black override.
        self.assertEqual(V.shade_rgb_hill(255, 255, 255, 127, force_row1_black=True), (0, 0, 0))

    def test_underwater_rgb_tint_and_pure_blue_quirk(self) -> None:
        # Retail (-0.3, -0.1, +0.6) on (100, 100, 100) -> (70, 90, 160).
        self.assertEqual(V.apply_underwater_rgb_tint(100, 100, 100, -0.3, -0.1, 0.6), (70, 90, 160))
        # Bright blue saturates at 255.
        self.assertEqual(V.apply_underwater_rgb_tint(200, 200, 200, -0.3, -0.1, 0.6), (140, 180, 255))
        # Exact 0x005846cf quirk: pure blue (0, 0, 100) skips BlueFactor!
        self.assertEqual(V.apply_underwater_rgb_tint(0, 0, 100, -0.3, -0.1, 0.6), (0, 0, 100))

    def test_rgb555_and_rgb565_packing(self) -> None:
        # Pure white -> 0xffff (RGB565) and 0x7fff (RGB555).
        self.assertEqual(V.pack_rgb16(255, 255, 255, is_rgb555=False), 0xFFFF)
        self.assertEqual(V.pack_rgb16(255, 255, 255, is_rgb555=True), 0x7FFF)
        # Pure green (0, 255, 0): 0x07e0 (RGB565) vs 0x03e0 (RGB555).
        self.assertEqual(V.pack_rgb16(0, 255, 0, is_rgb555=False), 0x07E0)
        self.assertEqual(V.pack_rgb16(0, 255, 0, is_rgb555=True), 0x03E0)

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
        self.assertEqual(len(report["pe32"]["anchors"]), 16)


if __name__ == "__main__":
    unittest.main()
