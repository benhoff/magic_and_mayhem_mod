#!/usr/bin/env python3
"""Unit tests for unified static PE32 verification runner (tools/verify-pe32-all.py)."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_runner():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-all.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_all", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


R = _load_runner()


class TestPe32AllRunner(unittest.TestCase):
    def test_discovers_all_baseline_verifiers_and_tests(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        verifiers = {p.name for p in R.discover_verifiers(repo_root / "tools")}
        self.assertNotIn("verify-pe32-all.py", verifiers)
        self.assertNotIn("verify-pe32-init-parity.py", verifiers)
        self.assertNotIn("verify-pe32-micro-diff.py", verifiers)
        for required in R.BASELINE_VERIFIERS:
            self.assertIn(required, verifiers)

        tests = {p.name for p in R.discover_pe32_tests(repo_root / "tests")}
        self.assertNotIn("test-pe32-all.py", tests)
        self.assertGreaterEqual(len(tests), len(R.BASELINE_VERIFIERS))

    def test_negative_control_missing_media_fails_strict(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        with tempfile.TemporaryDirectory() as tmpdir:
            report = R.run_all(repo_root, Path(tmpdir) / "nonexistent-media")
            self.assertFalse(report["ok"])
            self.assertEqual(report["verifier_passed_count"], 0)
            self.assertGreaterEqual(len(report["errors"]), len(R.BASELINE_VERIFIERS))

    def test_live_installed_media_all_verifiers_pass(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").exists():
                media_root = alt
            else:
                self.skipTest("Prepared game-nocd installation not available")

        report = R.run_all(repo_root, media_root, with_tests=False, with_manifest=False)
        self.assertTrue(report["ok"], report["errors"])
        self.assertGreaterEqual(report["verifier_count"], 20)
        self.assertEqual(report["verifier_passed_count"], report["verifier_count"])
        self.assertGreaterEqual(report["total_anchors"], 320)


if __name__ == "__main__":
    unittest.main()
