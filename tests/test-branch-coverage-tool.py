#!/usr/bin/env python3
"""Unit tests for tools/measure-native-branch-coverage.py."""

from __future__ import annotations

import importlib.util
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = REPO_ROOT / "tools" / "measure-native-branch-coverage.py"


def load_module():
    spec = importlib.util.spec_from_file_location("measure_native_branch_coverage", TOOL_PATH)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class TestBranchCoverageTool(unittest.TestCase):
    def test_cli_help(self):
        proc = subprocess.run(
            [sys.executable, "-B", str(TOOL_PATH), "--help"],
            capture_output=True,
            text=True,
            check=True,
        )
        self.assertIn("--compare-pe32", proc.stdout)
        self.assertIn("--scope", proc.stdout)

    def test_pe32_cfg_objdump_parser(self):
        mod = load_module()
        sample_objdump = [
            "  509630: 83 ec 0c        subl $0xc, %esp",
            "  509633: 85 c0           testl %eax, %eax",
            "  509635: 74 08           je 0x50963f",
            "  509637: 83 f9 01        cmpl $0x1, %ecx",
            "  50963a: 75 03           jne 0x50963f",
            "  50963c: 89 45 00        movl %eax, 0x0(%ebp)",
            "  50963f: 83 c4 0c        addl $0xc, %esp",
            "  509642: c3              retl",
        ]
        cfg = mod.analyze_pe32_cfg_from_objdump_lines(0x509630, sample_objdump)
        self.assertIsNotNone(cfg)
        self.assertEqual(cfg["jcc"], 2)
        self.assertEqual(cfg["insns"], 8)
        self.assertGreaterEqual(cfg["blocks"], 3)

    def test_classify_missed_branches(self):
        mod = load_module()
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "game" / "simulation" / "sample.cpp"
            src.parent.mkdir(parents=True)
            src.write_text(
                "void used(int x, int* p) {\n"
                "  if (p == nullptr) return;\n"
                "  if (x > 10) {\n"
                "    if (x > 20) {}\n"
                "  }\n"
                "}\n"
                "void unused(int y) {\n"
                "  if (y > 0) {}\n"
                "}\n"
            )
            export_doc = {
                "data": [
                    {
                        "files": [
                            {
                                "filename": str(src),
                                "summary": {
                                    "branches": {"count": 8, "covered": 3, "notcovered": 5, "percent": 37.5},
                                    "lines": {"percent": 60.0},
                                },
                                "branches": [
                                    [2, 7, 2, 19, 0, 5, 0, 0, 4],  # defensive guard T=0
                                    [3, 7, 3, 13, 3, 2, 0, 0, 4],  # fully covered
                                    [4, 9, 4, 15, 0, 0, 0, 0, 4],  # logic BOTH=0
                                    [8, 7, 8, 12, 0, 0, 0, 0, 4],  # inside 0-hit fn
                                ],
                            }
                        ],
                        "functions": [
                            {"name": "used", "count": 5, "filenames": [str(src)], "regions": [[1, 1, 6, 1, 5, 0, 0, 0]]},
                            {"name": "unused", "count": 0, "filenames": [str(src)], "regions": [[7, 1, 9, 1, 0, 0, 0, 0]]},
                        ],
                    }
                ]
            }
            res = mod.classify_missed_branches(export_doc, root, top_n=5)
            t = res["totals"]
            self.assertEqual(t["branch_arms_total"], 8)
            self.assertEqual(t["branch_arms_missed"], 5)
            self.assertEqual(t["missed_in_zero_fn"], 2)
            self.assertEqual(t["missed_defensive"], 1)
            self.assertEqual(t["missed_logic_both0"], 2)
            self.assertEqual(len(res["zero_hit_functions"]), 1)
            self.assertEqual(res["zero_hit_functions"][0]["function"], "unused")


if __name__ == "__main__":
    unittest.main()
