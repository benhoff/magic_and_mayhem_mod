#!/usr/bin/env python3
"""Real Git changes, provenance scope, staged isolation and immutable claims."""

import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from coverage_scoped import capture, write_index, INDEX, View, dependencies
from coverage_gate import REGISTER, REVIEWS, BASELINE, check, changes, draft
from coverage_evidence import Reader

spec = importlib.util.spec_from_file_location(
    "scoped_fixtures", ROOT / "tests/test-coverage-gate.py"
)
fixtures = importlib.util.module_from_spec(spec)
spec.loader.exec_module(fixtures)


class Scoped(unittest.TestCase):
    def setUp(self):
        self.f = fixtures.GateTests()
        self.f.setUp()
        self.addCleanup(self.f.doCleanups)
        self.root = self.f.root
        self.f.json(REVIEWS, dict(schema=1, reviews=[]))
        self.f.json(BASELINE, self.f.before)
        self.git("init", "-qb", "master")
        self.git("config", "user.name", "Fixture")
        self.git("config", "user.email", "fixture@example.invalid")
        self.git("config", "core.hooksPath", "/dev/null")
        self.git("add", ".")
        self.git("commit", "-qm", "base")
        write_index(self.root)
        self.f.register = json.loads((self.root / REGISTER).read_bytes())
        self.git("add", "research")
        self.git("commit", "-qm", "provenance")

    def git(self, *args):
        return (
            subprocess.check_output(
                ["git", "-C", str(self.root), *args], stderr=subprocess.PIPE
            )
            .decode()
            .strip()
        )

    def update(self):
        self.f.sync()

    def test_docs_only_does_not_open_unrelated_evidence_or_inventory(self):
        self.f.write("docs/note.md", "ordinary prose\n")
        with patch(
            "coverage_scoped.dependency",
            side_effect=AssertionError("historical evidence decoded"),
        ):
            a, b, r, j, c = capture(self.root, "HEAD")
        self.assertEqual(r["checked_scope"]["behaviors"], [])
        self.assertEqual(r["checked_scope"]["evidence"], [])
        self.assertEqual([v["path"] for v in changes(a, b)["files"]], ["docs/note.md"])

    def test_linked_prose_keeps_exact_review_without_reopening_history(self):
        self.f.write("research/finding.md", "Edited observations\n")
        self.git("add", "research")
        for staged in (False, True):
            a, b, report, journal, _ = capture(self.root, "HEAD", staged)
            self.assertEqual(report["checked_scope"]["accounting_only_behaviors"], ["MV.test"])
            self.assertEqual(report["checked_scope"]["evidence"], [])
            self.assertTrue(changes(a, b)["behaviors"])
            self.assertTrue(check(a, b, journal, report)["errors"])
        self.f.write("assets/model.cpp", "new implementation\n")
        self.update()
        report = capture(self.root, "HEAD")[2]
        self.assertIn("old-original", report["checked_scope"]["evidence"])

    def test_markdown_control_file_keeps_control_review_without_reopening_history(self):
        self.f.register["behaviors"][0]["documents"].append("AGENTS.md")
        self.f.write("AGENTS.md", "Initial rules\n")
        self.f.sync()
        self.git("add", "-A")
        self.git("commit", "-m", "link agents doc")
        self.f.write("AGENTS.md", "Trimmed rules\n")
        self.git("add", "AGENTS.md")
        with patch(
            "coverage_scoped.dependency",
            side_effect=AssertionError("historical evidence decoded"),
        ):
            a, b, report, journal, _ = capture(self.root, "HEAD", True)
        self.assertEqual(report["checked_scope"]["behaviors"], [])
        self.assertEqual(report["checked_scope"]["evidence"], [])
        self.assertEqual(report["checked_scope"]["accounting_only_behaviors"], ["MV.test"])
        self.assertIn("Unreviewed source change: AGENTS.md", check(a, b, journal, report)["errors"])

    def test_unchanged_shared_evidence_does_not_cascade_to_unrelated_behaviors(self):
        from coverage_scoped import affected, View
        self.f.write("assets/other.cpp", "unrelated code\n")
        self.f.json("research/other.json", dict(success=True, sources={"assets/other.cpp": self.f.sha("assets/other.cpp")}))
        self.f.register["evidence"].append(
            dict(id="other-ev", kind="static", record="research/other.json", sha256=self.f.sha("research/other.json"))
        )
        self.f.register["behaviors"].append(
            dict(
                id="MV.unrelated",
                original=[],
                implementation=["assets/other.cpp"],
                tests=[],
                documents=[],
                evidence=["old-original", "other-ev"],
                status=dict(understanding="scoped", implementation="scoped", comparison="none", integration="none", replacement="none"),
            )
        )
        self.f.register["scenarios"].append(
            dict(
                id="SC.unrelated",
                behaviors=["MV.unrelated"],
                evidence=["old-original", "other-ev"],
                tests=["assets/other.cpp"],
            )
        )
        self.f.sync()
        self.git("add", "-A")
        self.git("commit", "-qm", "add unrelated behavior sharing unchanged evidence")
        # Editing MV.test's source includes old-original for MV.test's contract,
        # without cascading into MV.unrelated, SC.unrelated, or other-ev.
        self.f.write("assets/model.cpp", "updated model\n")
        self.f.sync()
        before, after = View(self.root, "HEAD"), View(self.root)
        try:
            reg_old, reg_new = before.value(REGISTER), after.value(REGISTER)
            deps = {
                "old-original": dict(paths=("assets/model.cpp",)),
                "other-ev": dict(paths=("assets/other.cpp",)),
            }
            # Case A: old-original itself is NOT dependent on assets/model.cpp -> no cascade to MV.unrelated or SC.unrelated
            deps_unchanged = {"old-original": dict(paths=()), "other-ev": dict(paths=())}
            _, bids, eids = affected(before, after, reg_old, reg_new, deps_unchanged, deps_unchanged)
            self.assertEqual(bids, {"MV.test"})
            self.assertEqual(eids, {"old-original"})
            from coverage_scoped import subset
            sub = subset(reg_new, bids, eids)
            self.assertEqual([s["id"] for s in sub["scenarios"]], [])
            # Case B: old-original's provenance DOES include changed assets/model.cpp -> direct_evs selects BOTH behaviors
            _, bids_direct, eids_direct = affected(before, after, reg_old, reg_new, deps, deps)
            self.assertEqual(bids_direct, {"MV.test", "MV.unrelated"})
            self.assertEqual(eids_direct, {"old-original", "other-ev"})
        finally:
            before.close()
            after.close()

    def test_markdown_provenance_keeps_semantic_audit(self):
        from coverage_scoped import affected, View
        self.f.write("research/finding.md", "updated observation\n")
        reg = self.f.register
        deps = {"old-original": dict(paths=("research/finding.md",))}
        before, after = View(self.root, "HEAD"), View(self.root)
        try:
            _, bids, eids = affected(before, after, reg, reg, deps, deps)
            self.assertEqual((bids, eids), ({"MV.test"}, {"old-original"}))
        finally:
            before.close()
            after.close()

    def test_scenario_only_test_change_selects_linked_evidence(self):
        from coverage_scoped import affected, View
        self.f.write("tests/scenario.py", "changed test\n")
        reg = self.f.register
        reg["scenarios"] = [dict(id="case", behaviors=["MV.test"],
                                 evidence=["old-original"], tests=["tests/scenario.py"])]
        deps = {"old-original": dict(paths=())}
        before, after = View(self.root, "HEAD"), View(self.root)
        try:
            _, bids, eids = affected(before, after, reg, reg, deps, deps)
            self.assertEqual((bids, eids), ({"MV.test"}, {"old-original"}))
        finally:
            before.close()
            after.close()

    def test_affected_engine_change_keeps_stale_proof_and_requires_receipt(self):
        self.f.write("assets/model.cpp", "new engine code\n")
        self.update()
        a, b, r, j, c = capture(self.root, "HEAD")
        self.assertIn("MV.test", r["checked_scope"]["behaviors"])
        self.assertTrue(r["findings"]["stale_evidence"])
        self.assertTrue(check(a, b, j, r)["errors"])
        receipt = draft(changes(a, b))["reviews"][0]
        receipt["reason"] = "Reviewed bounded change"
        receipt["validation"]["reason"] = "Original comparison remains pending"
        self.assertEqual(
            check(a, b, dict(schema=1, reviews=[receipt]), r)["errors"], []
        )

    def test_staged_source_ignores_unstaged_fix(self):
        self.f.write("assets/model.cpp", "staged wrong census\n")
        self.git("add", "assets/model.cpp")
        self.update()
        with self.assertRaisesRegex(ValueError, "census drift"):
            capture(self.root, "HEAD", True)

    def test_reuses_identical_report_fields_but_checks_each_views_sources(self):
        self.f.write("assets/model.cpp", "changed engine code\n")
        self.update()
        read_json = Reader.json
        digest = Reader.digest
        reads = []
        digests = []

        def observe(reader, path):
            if Path(path).name == "record.json":
                reads.append(path)
            return read_json(reader, path)

        def observe_digest(reader, path):
            if Path(path).name == "record.json":
                digests.append(path)
            return digest(reader, path)

        with patch.object(Reader, "json", observe), patch.object(Reader, "digest", observe_digest):
            _, _, report, _, _ = capture(self.root, "HEAD")
        self.assertEqual(len(reads), 1)
        self.assertEqual(len(digests), 2)
        self.assertTrue(report["findings"]["stale_evidence"])

    def test_staged_snapshot_reads_git_blobs_without_copying_source_tree(self):
        self.f.write("assets/model.cpp", "staged source\n")
        self.update()
        self.git("add", "assets", "research")
        staged_hash = self.f.sha("assets/model.cpp")
        self.f.write("assets/model.cpp", "different working source\n")
        with patch.object(Path, "write_bytes", side_effect=AssertionError("snapshot copied a file")):
            _, after, report, _, _ = capture(self.root, "HEAD", staged=True)
        self.assertEqual(after["sources"]["assets/model.cpp"]["sha256"], staged_hash)
        self.assertTrue(report["findings"]["stale_evidence"])

    def test_working_view_refuses_a_changed_input_on_reread(self):
        view = View(self.root)
        self.addCleanup(view.close)
        view.raw("assets/model.cpp")
        self.f.write("assets/model.cpp", "modified after the first read\n")
        with self.assertRaisesRegex(ValueError, "Input changed during coverage snapshot"):
            view.raw("assets/model.cpp")

    def test_working_view_reads_skip_worktree_entries_from_git_index(self):
        import hashlib
        self.f.write("tests/fixtures/drawing-sample/frame.gz", "compressed-fixture-bytes")
        self.git("add", "tests/fixtures/drawing-sample/frame.gz")
        self.git("commit", "-qm", "add fixture")
        self.git("update-index", "--skip-worktree", "tests/fixtures/drawing-sample/frame.gz")
        (self.root / "tests/fixtures/drawing-sample/frame.gz").unlink()
        view = View(self.root)
        self.addCleanup(view.close)
        self.assertEqual(view.raw("tests/fixtures/drawing-sample/frame.gz"), b"compressed-fixture-bytes")
        self.assertEqual(
            view.sha("tests/fixtures/drawing-sample/frame.gz"),
            hashlib.sha256(b"compressed-fixture-bytes").hexdigest(),
        )

    def test_index_cannot_hide_historical_dependency(self):
        view = View(self.root)
        try:
            reg = view.value(REGISTER)
            data = view.value(reg[INDEX]["path"])
        finally:
            view.close()
        from coverage_gate import digest

        empty = digest([])
        data["path_sets"][empty] = []
        data["evidence"]["old-original"]["path_set"] = empty
        self.f.json("research/bad-index.json", data)
        self.f.register[INDEX] = dict(
            path="research/bad-index.json", sha256=self.f.sha("research/bad-index.json")
        )
        self.update()
        with self.assertRaisesRegex(ValueError, "dependencies rewritten"):
            capture(self.root, "HEAD")

    def test_changed_evidence_bytes_are_verified(self):
        self.f.json("research/record.json", dict(success=False))
        with self.assertRaisesRegex(
            ValueError, "evidence.*hash mismatch|evidence assertion"
        ):
            capture(self.root, "HEAD")

    def test_duplicate_metadata_and_original_edits_refuse(self):
        self.f.register["evidence"] *= 2
        self.update()
        with self.assertRaisesRegex(ValueError, "Duplicate evidence"):
            capture(self.root, "HEAD")

    def test_forged_promotion_needs_current_execution(self):
        self.f.register["behaviors"][0]["status"]["implementation"] = "scoped"
        self.update()
        a, b, r, j, c = capture(self.root, "HEAD")
        receipt = draft(changes(a, b))["reviews"][0]
        receipt["reason"] = "Promotion attempted"
        receipt["validation"]["reason"] = "Pending proof"
        self.assertTrue(
            any(
                "promotion" in e
                for e in check(a, b, dict(schema=1, reviews=[receipt]), r)["errors"]
            )
        )

    def test_new_code_without_census_refuses(self):
        self.f.write("assets/new.cpp", "new unindexed code\n")
        with self.assertRaisesRegex(ValueError, "census drift"):
            capture(self.root, "HEAD")

    def test_unlinked_collector_provenance_expands_claim_scope(self):
        self.f.write("tools/collector.py", "old collector\n")
        self.f.record["sources"]["tools/collector.py"] = self.f.sha(
            "tools/collector.py"
        )
        self.f.json("research/record.json", self.f.record)
        self.f.register["evidence"][0]["sha256"] = self.f.sha("research/record.json")
        self.update()
        write_index(self.root)
        self.f.register = json.loads((self.root / REGISTER).read_bytes())
        self.git("add", "tools", "research")
        self.git("commit", "-qm", "collector provenance")
        self.f.write("tools/collector.py", "changed collector\n")
        self.update()
        a, b, r, j, c = capture(self.root, "HEAD")
        self.assertIn("MV.test", r["checked_scope"]["behaviors"])
        self.assertIn("MV.test", [v["id"] for v in changes(a, b)["behaviors"]])
        self.assertTrue(r["findings"]["stale_evidence"])

    def test_mode_only_change_needs_exact_mode_review(self):
        (self.root / "tests/model.py").chmod(0o755)
        a, b, r, j, c = capture(self.root, "HEAD")
        delta = changes(a, b)
        row = next(v for v in delta["files"] if v["path"] == "tests/model.py")
        self.assertEqual((row["before_mode"], row["after_mode"]), ("100644", "100755"))
        self.assertTrue(check(a, b, j, r)["errors"])
        receipt = draft(delta)["reviews"][0]
        receipt["reason"] = "Reviewed executable mode"
        receipt["validation"]["reason"] = "Source bytes are unchanged"
        self.assertEqual(
            check(a, b, dict(schema=1, reviews=[receipt]), r)["errors"], []
        )

    def test_scoped_cli_checks_actual_index_without_full_snapshot(self):
        self.f.write("docs/note.md", "prose\n")
        a, b, r, j, c = capture(self.root, "HEAD")
        receipt = draft(changes(a, b))["reviews"][0]
        receipt["reason"] = "Reviewed prose"
        receipt["validation"]["reason"] = "No contract change"
        self.f.json(REVIEWS, dict(schema=1, reviews=[receipt]))
        self.git("add", "docs", REVIEWS)
        cli = fixtures.cli
        from contextlib import redirect_stdout
        import io

        with patch.object(
            cli, "snapshot", side_effect=AssertionError("whole corpus scanned")
        ), patch.object(
            sys,
            "argv",
            ["gate", "--root", str(self.root), "--base", "HEAD", "--staged"],
        ), redirect_stdout(
            io.StringIO()
        ) as out:
            self.assertEqual(cli.main(), 0, out.getvalue())

    def test_legacy_relative_alias_is_preserved_but_detects_canonical_change(self):
        self.f.record["sources"]["assets/../assets/model.cpp"] = self.f.record[
            "sources"
        ]["assets/model.cpp"]
        self.f.json("research/record.json", self.f.record)
        self.f.register["evidence"][0]["sha256"] = self.f.sha("research/record.json")
        self.update()
        write_index(self.root)
        self.f.register = json.loads((self.root / REGISTER).read_bytes())
        self.git("add", "research")
        self.git("commit", "-qm", "historical alias")
        self.f.write("assets/model.cpp", "changed canonical source\n")
        self.update()
        a, b, r, j, c = capture(self.root, "HEAD")
        self.assertIn("MV.test", r["checked_scope"]["behaviors"])
        self.assertIn(
            "assets/../assets/model.cpp", b["evidence_sources"]["old-original"]
        )
        self.assertTrue(r["findings"]["stale_evidence"])

    def add_range(self):
        data = dict(
            source_sha256="a" * 64,
            success=True,
            sources=self.f.record["sources"],
            anchors={"0x100a": "90"},
        )
        self.f.json("research/range.json", data)
        ev = copy.deepcopy(self.f.register["evidence"][0])
        ev.update(
            id="range-proof",
            record="research/range.json",
            sha256=self.f.sha("research/range.json"),
        )
        ev.pop("claims_pointer", None)
        self.f.register["evidence"].append(ev)
        self.f.register["recovered_ranges"].append(
            dict(
                id="entry-gap",
                build="fixture",
                start=4106,
                end=4112,
                document="research/finding.md",
                evidence="range-proof",
                anchors_pointer="/anchors",
            )
        )
        self.update()
        write_index(self.root)
        self.f.register = json.loads((self.root / REGISTER).read_bytes())
        self.git("add", "research")
        self.git("commit", "-qm", "range proof")

    def test_unreferenced_range_does_not_pull_missing_subset_evidence(self):
        self.add_range()
        self.f.write("research/finding.md", "prose scope review\n")
        a, b, r, j, c = capture(self.root, "HEAD")
        self.assertNotIn("range-proof", r["checked_scope"]["evidence"])
        self.assertEqual(r["errors"], [])

    def test_referenced_range_closes_over_its_original_proof(self):
        self.add_range()
        self.f.register["behaviors"][0]["original"] = [
            dict(
                build="fixture",
                address=4106,
                scope="entry",
                recovered_range="entry-gap",
            )
        ]
        self.update()
        a, b, r, j, c = capture(self.root, "HEAD")
        self.assertIn("range-proof", r["checked_scope"]["evidence"])
        self.assertEqual(r["errors"], [])

    def test_native_api_mapping_keeps_its_build_without_behavior_address(self):
        from coverage_scoped import subset

        reg = copy.deepcopy(self.f.register)
        reg["behaviors"][0]["original"] = []
        reg["behaviors"][0]["evidence"] = []
        reg["api_bindings"] = [dict(build="fixture", behaviors=["MV.test"])]
        selected = subset(reg, {"MV.test"}, set())
        self.assertEqual([b["id"] for b in selected["builds"]], ["fixture"])

    def test_recorded_validation_cannot_use_stale_execution(self):
        self.f.write("assets/model.cpp", "new code\n")
        self.update()
        a, b, r, j, c = capture(self.root, "HEAD")
        receipt = draft(changes(a, b))["reviews"][0]
        receipt["reason"] = "Attempt stale credit"
        receipt["validation"] = dict(
            status="recorded", reason="Old run", evidence=["old-original"]
        )
        self.assertTrue(
            any(
                "stale" in e
                for e in check(a, b, dict(schema=1, reviews=[receipt]), r)["errors"]
            )
        )

    def test_evidence_extract_worker_and_fast_helpers_match_exact_semantics(self):
        import hashlib
        import io
        from coverage_evidence import Store, artifact, pointer
        from coverage_gate import gap_items

        # Fast-path artifact() checks match policy for edge paths.
        self.assertTrue(artifact("research/runtime/report.json"))
        self.assertTrue(artifact("./research/runtime/report.json"))
        self.assertTrue(artifact("research/runtime/coverage/summary-1.md"))
        self.assertTrue(artifact("research/runtime/coverage-summary.md"))
        self.assertFalse(artifact("research/runtime/coverage/register.json"))
        self.assertFalse(artifact("research/runtime/coverage/subsystems/ai.json"))
        self.assertFalse(artifact("research/runtime/foo-coverage.json"))
        self.assertFalse(artifact("research/runtime/notes.md"))
        self.assertFalse(artifact("docs/guide.md"))

        # gap_items() stale_cache produces identical keys and entries.
        fake_report = {
            "claim_bindings_required": True,
            "findings": {
                "stale_evidence": [
                    {"id": "ev-1", "changed_sources": ["a/b.cpp", 'x/"q".cpp']},
                    {"id": "ev-2", "changed_sources": ["a/b.cpp"]},
                ],
                "validation_gaps": [{"behavior": "MV.test", "stage": "comparison", "limitations": ["stale"]}],
            },
        }
        cache = {}
        first_gaps = gap_items(fake_report, stale_cache=cache)
        second_gaps = gap_items(fake_report, stale_cache=cache)
        self.assertEqual(first_gaps, gap_items(fake_report))
        self.assertEqual(second_gaps, first_gaps)
        self.assertEqual(len(cache), 3)

        # Direct worker extracts requested pointers and skips missing objects cleanly.
        (self.root / ".evidence-store.json").write_text('{"schema":1,"archives":[]}\n')
        payload = json.dumps({"ok": True, "sources": {"a.cpp": "1" * 64}, "nested": {"k": [1, 2]}}).encode()
        store_path = self.root / "working/coverage/evidence-pending.sqlite3"
        store = Store(store_path)
        try:
            with store.db:
                sha = store.put(io.BytesIO(payload), len(payload))
        finally:
            store.close()
        req = {
            "root": str(self.root),
            "archive_mode": "targeted",
            "jobs": [
                {"sha": sha, "size": len(payload), "pointers": ["/ok", "/sources", "/nested"], "retain": ["/sources"]},
                {"sha": "f" * 64, "size": 10, "pointers": ["/ok"], "retain": []},
            ],
        }
        worker = Path(__file__).resolve().parents[1] / "tools/evidence_extract_worker.py"
        proc = subprocess.run(
            [sys.executable, "-B", str(worker)],
            input=json.dumps(req).encode(),
            capture_output=True,
            check=True,
        )
        out = json.loads(proc.stdout)
        self.assertEqual(out["verified"], [[sha, len(payload)]])
        self.assertEqual(out["fields"][sha]["/ok"], True)
        self.assertEqual(out["fields"][sha]["/sources"], {"a.cpp": "1" * 64})
        self.assertEqual(out["fields"][sha]["/nested"], {"k": [1, 2]})


if __name__ == "__main__":
    unittest.main()
