#!/usr/bin/env python3
"""Unit tests for tools/pe32-differential-harness.py.

Verifies binary report parsing, exact integer + bounded float comparison,
first-divergence reporting, and negative-control fault detection.
"""

from __future__ import annotations

import copy
import importlib.util
from pathlib import Path
import struct
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
HARNESS_PATH = ROOT / "tools" / "pe32-differential-harness.py"


def _load_harness():
    spec = importlib.util.spec_from_file_location("pe32_differential_harness", HARNESS_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _make_synthetic_report(mod, is_orig: int, shim_mask: int) -> bytes:
    chunks = [
        struct.pack(
            "<5I",
            mod.PE32_DIFF_MAGIC,
            mod.PE32_DIFF_VERSION,
            is_orig,
            shim_mask,
            mod.TOTAL_VECTORS,
        )
    ]
    for _, count, fmt, fields, meta in mod.SUITE_SPECS:
        float_fields = set(meta["float_fields"])
        for idx in range(count):
            vals = []
            for f_i, f in enumerate(fields):
                if f in float_fields:
                    vals.append(float(idx * 0.05 + f_i * 0.1))
                else:
                    vals.append(idx + f_i)
            chunks.append(struct.pack(fmt, *vals))
    return b"".join(chunks)


class Pe32DifferentialHarnessTests(unittest.TestCase):
    def setUp(self) -> None:
        self.mod = _load_harness()

    def test_parse_and_exact_match(self) -> None:
        orig_raw = _make_synthetic_report(self.mod, 1, 0x7)
        nat_raw = _make_synthetic_report(self.mod, 0, 0x0)
        orig = self.mod.parse_report(orig_raw)
        nat = self.mod.parse_report(nat_raw)

        self.assertTrue(orig["is_original_pe32"])
        self.assertFalse(nat["is_original_pe32"])
        self.assertEqual(len(orig["shims"]), 3)
        self.assertEqual(orig["total_vectors"], 162)

        cmp = self.mod.compare_reports(orig, nat, float_tol=1e-5)
        self.assertTrue(cmp["all_passed"])
        self.assertEqual(cmp["total_passed"], 162)
        self.assertEqual(cmp["total_mismatches"], 0)
        self.assertIsNone(cmp["first_mismatch"])

    def test_detects_integer_divergence(self) -> None:
        orig = self.mod.parse_report(_make_synthetic_report(self.mod, 1, 0x7))
        nat = copy.deepcopy(orig)
        nat["is_original_pe32"] = False
        nat["suites"]["mana_add"][3]["final_mana_fp8"] ^= 1

        cmp = self.mod.compare_reports(orig, nat, float_tol=1e-5)
        self.assertFalse(cmp["all_passed"])
        self.assertEqual(cmp["total_mismatches"], 1)
        self.assertEqual(cmp["first_mismatch"]["suite"], "mana_add")
        self.assertEqual(cmp["first_mismatch"]["vector_index"], 3)
        self.assertEqual(cmp["first_mismatch"]["field"], "final_mana_fp8")

    def test_float_tolerance_and_overflow_detection(self) -> None:
        orig = self.mod.parse_report(_make_synthetic_report(self.mod, 1, 0x7))
        nat = copy.deepcopy(orig)
        nat["is_original_pe32"] = False
        # Within 1e-5 tolerance -> passes
        nat["suites"]["ai_combine"][2]["accumulator"] += 2e-6
        cmp_ok = self.mod.compare_reports(orig, nat, float_tol=1e-5)
        self.assertTrue(cmp_ok["all_passed"])
        self.assertGreater(cmp_ok["suites"]["ai_combine"]["max_abs_diff"], 1e-6)

        # Exceeds 1e-5 tolerance -> fails and pinpoints field
        nat["suites"]["ai_personality"][5]["biased_score"] += 1e-3
        cmp_fail = self.mod.compare_reports(orig, nat, float_tol=1e-5)
        self.assertFalse(cmp_fail["all_passed"])
        self.assertEqual(cmp_fail["first_mismatch"]["suite"], "ai_personality")
        self.assertEqual(cmp_fail["first_mismatch"]["vector_index"], 5)
        self.assertEqual(cmp_fail["first_mismatch"]["field"], "biased_score")

    def test_rejects_bad_magic_and_size(self) -> None:
        with self.assertRaises(ValueError):
            self.mod.parse_report(b"short")
        bad = bytearray(_make_synthetic_report(self.mod, 1, 0x7))
        bad[0] = 0
        with self.assertRaises(ValueError):
            self.mod.parse_report(bytes(bad))


if __name__ == "__main__":
    unittest.main()
