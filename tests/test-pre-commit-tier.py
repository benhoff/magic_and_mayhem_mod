#!/usr/bin/env python3
"""Unit tests for tools/pre-commit-tier.py."""
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
TOOLS = ROOT / "tools"
sys.path.insert(0, str(TOOLS))

spec = importlib.util.spec_from_file_location("pre_commit_tier", TOOLS / "pre-commit-tier.py")
pre_commit_tier = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pre_commit_tier)


class PreCommitTierTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.repo = Path(self.tmp.name)
        self.git("init")
        self.git("config", "user.email", "test@example.com")
        self.git("config", "user.name", "Test")
        reg = {
            "behaviors": [
                {
                    "id": "MV.test",
                    "implementation": ["game/sim.cpp"],
                    "tests": ["tests/sim-test.cpp"],
                    "documents": ["docs/linked-spec.md"],
                    "validation_dependencies": [],
                }
            ],
            "scenarios": [],
            "recovered_ranges": [],
            "dispatch_tables": [],
            "classifications": [],
        }
        self.write("research/runtime/coverage/register.json", json.dumps(reg))
        self.write("docs/guide.md", "initial\n")
        self.write("docs/linked-spec.md", "spec\n")
        self.write("AGENTS.md", "rules\n")
        self.write("game/sim.cpp", "int main() { return 0; }\n")
        self.write(".gitignore", "/working/\n")
        self.git("add", "-A")
        self.git("commit", "-m", "initial")

    def tearDown(self):
        self.tmp.cleanup()

    def git(self, *args):
        return subprocess.check_output(
            ["git", "-C", str(self.repo), *args], text=True, stderr=subprocess.PIPE
        )

    def write(self, rel, text):
        path = self.repo / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")
        return path

    def run_cli(self, *args, env_extra=None):
        env = dict(os.environ)
        env["PYTHONPATH"] = str(TOOLS) + (
            os.pathsep + env["PYTHONPATH"] if env.get("PYTHONPATH") else ""
        )
        if env_extra:
            env.update(env_extra)
        return subprocess.run(
            [sys.executable, "-B", str(TOOLS / "pre-commit-tier.py"), "--root", str(self.repo), *args],
            capture_output=True,
            text=True,
            env=env,
        )

    def test_unlinked_doc_and_gitignore_are_fast_prose(self):
        self.write("docs/guide.md", "updated\n")
        self.write(".gitignore", "/working/\n/tmp.log\n")
        self.git("add", "docs/guide.md", ".gitignore")
        res = pre_commit_tier.classify(self.repo)
        self.assertEqual(res["tier"], "fast-prose")
        self.assertEqual(res["errors"], [])
        cli = self.run_cli("--check")
        self.assertEqual(cli.returncode, pre_commit_tier.EXIT_FAST_PASS)
        strict = self.run_cli("--check", env_extra={"MM_PRECOMMIT_STRICT": "1"})
        self.assertEqual(strict.returncode, pre_commit_tier.EXIT_RUN_COVERAGE)

    def test_executable_markdown_is_not_fast_prose(self):
        p = self.write("docs/guide.md", "updated\n")
        p.chmod(0o755)
        self.git("add", "docs/guide.md")
        res = pre_commit_tier.classify(self.repo)
        self.assertEqual(res["tier"], "scoped-fast")

    def test_markdown_control_file_or_makefile_is_scoped_fast(self):
        self.write("AGENTS.md", "trimmed rules\n")
        self.write("Makefile", "help:\n\t@true\n")
        self.git("add", "AGENTS.md", "Makefile")
        res = pre_commit_tier.classify(self.repo)
        self.assertEqual(res["tier"], "scoped-fast")
        cli = self.run_cli("--check")
        self.assertEqual(cli.returncode, pre_commit_tier.EXIT_RUN_COVERAGE)

    def test_linked_doc_and_engine_code_are_contract_full(self):
        self.write("docs/linked-spec.md", "changed spec\n")
        self.git("add", "docs/linked-spec.md")
        self.assertEqual(pre_commit_tier.classify(self.repo)["tier"], "contract-full")

        self.git("reset", "--hard", "HEAD")
        self.write("reconstruction/new.cpp", "int x = 1;\n")
        self.git("add", "reconstruction/new.cpp")
        self.assertEqual(pre_commit_tier.classify(self.repo)["tier"], "contract-full")

    def test_original_modification_fails_hygiene(self):
        self.write("original/file.bin", "bad")
        self.git("add", "-f", "original/file.bin")
        cli = self.run_cli("--check")
        self.assertEqual(cli.returncode, pre_commit_tier.EXIT_HYGIENE_FAIL)
        self.assertIn("immutable original/", cli.stderr)

    def test_staged_deletion_and_large_batches_avoid_argv_limits(self):
        self.git("rm", "docs/guide.md")
        entries = dict(pre_commit_tier.staged_entries(self.repo))
        self.assertIn("docs/guide.md", entries)
        self.assertIsNone(entries["docs/guide.md"])
        # Deleting a prose doc still requires coverage review rather than fast-prose.
        res = pre_commit_tier.classify(self.repo)
        self.assertEqual(res["tier"], "fast-prose")
        self.assertEqual(res["errors"], [])


if __name__ == "__main__":
    unittest.main()
