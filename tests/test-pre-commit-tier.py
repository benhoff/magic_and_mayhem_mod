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

    def run_cli(self, *args, env_extra=None, pass_fds=()):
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
            pass_fds=pass_fds,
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

    def test_finish_handoff_verifies_exact_tree_head_nonce_and_unlinked_fd(self):
        import hashlib
        from finish_handoff import FD_ENV, NONCE_ENV, open_handoff

        self.write("research/runtime/coverage/change-reviews.json", '{"schema":1,"reviews":[]}\n')
        self.write("game/sim.cpp", "int main() { return 1; }\n")
        self.git("add", "research/runtime/coverage/change-reviews.json", "game/sim.cpp")
        head = self.git("rev-parse", "HEAD").strip()
        tree = self.git("write-tree").strip()
        reviews_sha = hashlib.sha256(
            (self.repo / "research/runtime/coverage/change-reviews.json").read_bytes()
        ).hexdigest()

        # Without handoff, contract-full requires full coverage check.
        self.assertEqual(self.run_cli("--check").returncode, pre_commit_tier.EXIT_RUN_COVERAGE)

        with open_handoff(self.repo, head, tree, reviews_sha) as (fd, henv):
            # Exact match passes without re-running snapshot.
            ok = self.run_cli("--check", env_extra=henv, pass_fds=(fd,))
            self.assertEqual(ok.returncode, pre_commit_tier.EXIT_FAST_PASS, ok.stderr)
            self.assertIn("finish-verified", ok.stderr)

            # Strict mode overrides handoff and runs full coverage gate.
            strict = self.run_cli(
                "--check",
                env_extra={**henv, "MM_PRECOMMIT_STRICT": "1"},
                pass_fds=(fd,),
            )
            self.assertEqual(strict.returncode, pre_commit_tier.EXIT_RUN_COVERAGE)

            # Wrong nonce fails closed to full check.
            bad_nonce = self.run_cli(
                "--check",
                env_extra={**henv, NONCE_ENV: "0" * 32},
                pass_fds=(fd,),
            )
            self.assertEqual(bad_nonce.returncode, pre_commit_tier.EXIT_RUN_COVERAGE)

            # Mutating the index after attestation fails closed to full check.
            self.write("game/sim.cpp", "int main() { return 2; }\n")
            self.git("add", "game/sim.cpp")
            mutated = self.run_cli("--check", env_extra=henv, pass_fds=(fd,))
            self.assertEqual(mutated.returncode, pre_commit_tier.EXIT_RUN_COVERAGE)

        # Forging with a linked on-disk file (st_nlink != 0) is rejected.
        self.write("game/sim.cpp", "int main() { return 1; }\n")
        self.git("add", "game/sim.cpp")
        forged = self.repo / "forged-token.json"
        nonce = "a" * 32
        forged.write_text(
            json.dumps(
                {
                    "schema": 1,
                    "nonce": nonce,
                    "root": str(self.repo.resolve()),
                    "base": head,
                    "checked_tree": tree,
                    "reviews_sha256": reviews_sha,
                }
            ),
            encoding="utf-8",
        )
        with forged.open("rb") as handle:
            res = self.run_cli(
                "--check",
                env_extra={FD_ENV: str(handle.fileno()), NONCE_ENV: nonce},
                pass_fds=(handle.fileno(),),
            )
            self.assertEqual(res.returncode, pre_commit_tier.EXIT_RUN_COVERAGE)

        # Staged original/ change is still blocked even with matching checked_tree.
        self.write("original/bad.bin", "nope")
        self.git("add", "-f", "original/bad.bin")
        bad_tree = self.git("write-tree").strip()
        with open_handoff(self.repo, head, bad_tree, reviews_sha) as (fd, henv):
            blocked = self.run_cli("--check", env_extra=henv, pass_fds=(fd,))
            self.assertEqual(blocked.returncode, pre_commit_tier.EXIT_HYGIENE_FAIL)


if __name__ == "__main__":
    unittest.main()
