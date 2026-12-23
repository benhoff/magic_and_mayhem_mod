#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-toroidal-nav-lt100b-helpers.py (Batch 2: 36 functions, 801 B)."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VERIFIER_PATH = ROOT / "tools" / "verify-pe32-toroidal-nav-lt100b-helpers.py"


def _load_verifier():
    spec = importlib.util.spec_from_file_location("verify_toroidal_nav_lt100b", VERIFIER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


V = _load_verifier()


class TestPe32ToroidalNavLt100bHelpers(unittest.TestCase):
    def test_toroidal_wrap_and_comparisons_group_a(self) -> None:
        # Sub-tile wrap (map_tiles=16 -> span=512)
        self.assertEqual(V.wrap_subtile(0, 16), 0)
        self.assertEqual(V.wrap_subtile(-1, 16), 511)
        self.assertEqual(V.wrap_subtile(-512, 16), 0)
        self.assertEqual(V.wrap_subtile(513, 16), 1)

        # Tile wrap (0x0048ebf0 / 0x0048ecc0)
        self.assertEqual(V.wrap_tile(-3, 32), 29)
        self.assertEqual(V.wrap_tile(35, 32), 3)
        self.assertEqual(V.wrap_tile(64, 32), 0)

        # Wrapped less-than (0x004e3ba0 / 0x004e3c10) across seam
        # On 16-tile map (span=512, half=256): 500 -> 10 is +22, so 500 < 10 (diff = -22 < 0).
        self.assertTrue(V.wrapped_subtile_lt(500, 10, 16))
        self.assertFalse(V.wrapped_subtile_lt(10, 500, 16))
        # Exact half-span (diff = +256) is NOT < 0 (`jbe` keeps +half).
        self.assertFalse(V.wrapped_subtile_lt(256, 0, 16))
        self.assertFalse(V.wrapped_subtile_lt(0, 256, 16))

        # 3D squared toroidal distance (0x0040a710)
        # Seam-wrapped dx=+20, dy=-12, dz=+3 -> 400 + 144 + 9 = 553.
        self.assertEqual(V.toroidal_sqdist_3d(500, 10, 2, 8, 510, 5, 16, 16), 553)

    def test_signed_facing_delta8_and_minmax_group_b(self) -> None:
        # Exhaustive 8x8 table against reconstruction/motion/segment_setup.cpp:19
        for a in range(8):
            for b in range(8):
                expected = (b - a + 8) & 7
                if expected > 4:
                    expected -= 8
                self.assertEqual(V.signed_facing_delta8(a, b), expected)
        # Explicit tie-break check: opposite direction yields +4, not -4.
        self.assertEqual(V.signed_facing_delta8(1, 5), 4)
        self.assertEqual(V.signed_facing_delta8(5, 1), 4)
        self.assertEqual(V.signed_facing_delta8(0, 7), -1)

        # MinMaxPair (0x00484450) & SpanTracker (0x00484040)
        pair = V.MinMaxPair(10, 20)
        pair.include(15)
        self.assertEqual((pair.lo, pair.hi), (10, 20))
        pair.include(5)
        pair.include(30)
        self.assertEqual((pair.lo, pair.hi), (5, 30))

        tracker = V.SpanTracker(base_key=100, bins=[V.MinMaxPair(10, 10), V.MinMaxPair(4, 8)])
        self.assertEqual(tracker.total_span, 4)
        tracker.include_in_bin(25, 100)  # bin 0 expands 10..10 -> 10..25 (+15)
        self.assertEqual(tracker.total_span, 19)
        tracker.include_in_bin(1, 101)  # bin 1 expands 4..8 -> 1..8 (+3)
        self.assertEqual(tracker.total_span, 22)

    def test_route_cell_and_region_nav_group_c(self) -> None:
        # 0x004eb010 preserves upper 14 bits and replaces bits 0..1
        self.assertEqual(V.map_cell_set_low2_bits(0xABCD, 0x2), 0xABCE)
        self.assertEqual(V.map_cell_set_low2_bits(0xFFFF, 0x0), 0xFFFC)

        # 0x00543480 bounds-checked NavRegion* stride 0x294
        self.assertEqual(V.nav_region_offset(0, 10), 0)
        self.assertEqual(V.nav_region_offset(4, 10), 4 * 0x294)
        self.assertIsNone(V.nav_region_offset(-1, 10))
        self.assertIsNone(V.nav_region_offset(10, 10))

        # 0x005437b0 32-byte corridor stack pop
        ptr, top = V.nav_corridor_pop32(0x1000, 0x1040)
        self.assertEqual((ptr, top), (0x1020, 0x1020))
        ptr, top = V.nav_corridor_pop32(0x1000, top)
        self.assertEqual((ptr, top), (0x1000, 0x1000))
        ptr, top = V.nav_corridor_pop32(0x1000, top)
        self.assertEqual((ptr, top), (None, 0x1000))

    def test_pe32_binary_full_body_anchors(self) -> None:
        self.assertEqual(len(V.ANCHOR_SPECS), 36)
        media = ROOT / "working" / "game-nocd"
        if not (media / "Chaos.exe").is_file():
            media = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
        if not (media / "Chaos.exe").is_file():
            self.skipTest("working/game-nocd/Chaos.exe not present")
        pe = V.verify_pe32_binary(media / "Chaos.exe")
        self.assertTrue(pe["ok"], pe["errors"])
        self.assertEqual(pe["anchor_verified_count"], 36)
        self.assertEqual(pe["total_anchor_bytes"], 801)


if __name__ == "__main__":
    unittest.main()
