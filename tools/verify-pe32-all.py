#!/usr/bin/env python3
"""Run all static PE32 Chaos.exe verifiers (and optionally PE32 unit tests & original manifest check)."""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import time
from pathlib import Path
from typing import Any

BASELINE_VERIFIERS: tuple[str, ...] = (
    "verify-pe32-ai-mana-formulas.py",
    "verify-pe32-artifact-objects.py",
    "verify-pe32-combat-formulas.py",
    "verify-pe32-combat-modifiers-speech.py",
    "verify-pe32-creature-status-fsm.py",
    "verify-pe32-doors-traps-ai-formulas.py",
    "verify-pe32-evt-vm.py",
    "verify-pe32-iso-projection-drowning.py",
    "verify-pe32-map-fow-lighting.py",
    "verify-pe32-multiplayer-lockstep.py",
    "verify-pe32-music-cd-fmv.py",
    "verify-pe32-original-save.py",
    "verify-pe32-palette-lut-underwater.py",
    "verify-pe32-pathfinding-scheduler.py",
    "verify-pe32-progression-formulas.py",
    "verify-pe32-sound-dispatch.py",
    "verify-pe32-spell-effects.py",
    "verify-pe32-spell-handlers.py",
    "verify-pe32-vfx-particles-blood.py",
    "verify-pe32-world-tick-order.py",
)


# Live/subcommand-based parity runners that are not top-level `--media` static
# PE32 anchor verifiers (invoked separately with their own subcommands).
EXCLUDED_VERIFIERS: frozenset[str] = frozenset({
    "verify-pe32-all.py",
    "verify-pe32-full-map-milestones.py",
    "verify-pe32-init-parity.py",
    "verify-pe32-micro-diff.py",
    "verify-pe32-milestone-sav.py",
    "verify-pe32-quickbattle-diff.py",
    "verify-pe32-stream-visual-37.py",
    "verify-pe32-stream-visual-4000.py",
    "verify-pe32-triple-check-37.py",
    "verify-pe32-visual-diff.py",
})


def discover_verifiers(tools_dir: Path) -> list[Path]:
    return sorted(
        p for p in tools_dir.glob("verify-pe32-*.py")
        if p.is_file() and p.name not in EXCLUDED_VERIFIERS
    )


def discover_pe32_tests(tests_dir: Path) -> list[Path]:
    return sorted(
        p for p in tests_dir.glob("test-pe32-*.py") if p.is_file() and p.name != "test-pe32-all.py"
    )


def _extract_anchor_count(payload: dict[str, Any]) -> int:
    for container in (payload.get("pe32"), payload.get("binary"), payload):
        if isinstance(container, dict):
            anchors = container.get("anchors")
            if isinstance(anchors, (dict, list)):
                return len(anchors)
    return 0


def run_single_verifier(verifier_path: Path, media_root: Path) -> dict[str, Any]:
    src = verifier_path.read_text(encoding="utf-8", errors="ignore")
    cmd = [sys.executable, "-B", str(verifier_path), "--media", str(media_root)]
    if "--strict" in src:
        cmd.append("--strict")
    if "--stdout-json" in src:
        cmd.append("--stdout-json")
    elif '"--json", action="store_true"' in src or "'--json', action='store_true'" in src:
        cmd.append("--json")

    t0 = time.perf_counter()
    proc = subprocess.run(cmd, text=True, capture_output=True)
    elapsed_ms = round((time.perf_counter() - t0) * 1000.0, 2)

    anchor_count = 0
    parsed_ok: bool | None = None
    json_error: str | None = None
    if "{" in proc.stdout:
        try:
            payload = json.loads(proc.stdout[proc.stdout.index("{") :])
            anchor_count = _extract_anchor_count(payload)
            if isinstance(payload.get("ok"), bool):
                parsed_ok = payload["ok"]
        except Exception as exc:
            json_error = str(exc)

    ok = proc.returncode == 0 and (parsed_ok is not False)
    result: dict[str, Any] = {
        "name": verifier_path.name,
        "ok": ok,
        "returncode": proc.returncode,
        "anchors": anchor_count,
        "elapsed_ms": elapsed_ms,
    }
    if not ok:
        stderr_tail = (proc.stderr or proc.stdout).strip().splitlines()[-5:]
        result["error_tail"] = stderr_tail
        if json_error:
            result["json_error"] = json_error
    return result


def run_all(
    repo_root: Path,
    media_root: Path,
    *,
    with_tests: bool = False,
    with_manifest: bool = False,
) -> dict[str, Any]:
    t0 = time.perf_counter()
    tools_dir = repo_root / "tools"
    tests_dir = repo_root / "tests"
    verifiers = discover_verifiers(tools_dir)

    errors: list[str] = []
    discovered_names = {p.name for p in verifiers}
    missing_baseline = sorted(set(BASELINE_VERIFIERS) - discovered_names)
    if missing_baseline:
        errors.append(f"Missing baseline PE32 verifiers: {missing_baseline}")

    verifier_results: list[dict[str, Any]] = []
    total_anchors = 0
    for vpath in verifiers:
        res = run_single_verifier(vpath, media_root)
        verifier_results.append(res)
        total_anchors += res["anchors"]
        if not res["ok"]:
            errors.append(f"Verifier failed: {vpath.name} (rc={res['returncode']})")

    tests_report: dict[str, Any] | None = None
    if with_tests:
        test_files = discover_pe32_tests(tests_dir)
        t_start = time.perf_counter()
        cmd = [sys.executable, "-B", "-m", "unittest", *[str(p) for p in test_files]]
        proc = subprocess.run(cmd, cwd=str(repo_root), text=True, capture_output=True)
        tests_ok = proc.returncode == 0
        tests_report = {
            "ok": tests_ok,
            "file_count": len(test_files),
            "returncode": proc.returncode,
            "elapsed_ms": round((time.perf_counter() - t_start) * 1000.0, 2),
            "summary": (proc.stderr or proc.stdout).strip().splitlines()[-3:],
        }
        if not tests_ok:
            errors.append(f"PE32 unit test suite failed (rc={proc.returncode})")

    manifest_report: dict[str, Any] | None = None
    if with_manifest:
        m_start = time.perf_counter()
        manifest_root = repo_root
        if not (manifest_root / "original").is_dir():
            git_proc = subprocess.run(
                ["git", "-C", str(repo_root), "rev-parse", "--git-common-dir"],
                text=True,
                capture_output=True,
            )
            if git_proc.returncode == 0 and git_proc.stdout.strip():
                common_dir = Path(git_proc.stdout.strip())
                if not common_dir.is_absolute():
                    common_dir = (repo_root / common_dir).resolve()
                candidate_root = common_dir.parent
                if (candidate_root / "original").is_dir():
                    manifest_root = candidate_root
        manifest_script = manifest_root / "tools" / "original-manifest.sh"
        proc = subprocess.run(
            [str(manifest_script), "verify"],
            cwd=str(manifest_root),
            text=True,
            capture_output=True,
        )
        m_ok = proc.returncode == 0
        manifest_report = {
            "ok": m_ok,
            "returncode": proc.returncode,
            "elapsed_ms": round((time.perf_counter() - m_start) * 1000.0, 2),
            "output": (proc.stdout or proc.stderr).strip(),
        }
        if not m_ok:
            errors.append(f"original-manifest.sh verify failed (rc={proc.returncode})")

    return {
        "ok": not errors,
        "errors": errors,
        "media_root": str(media_root),
        "verifier_count": len(verifier_results),
        "verifier_passed_count": sum(1 for r in verifier_results if r["ok"]),
        "total_anchors": total_anchors,
        "elapsed_ms": round((time.perf_counter() - t0) * 1000.0, 2),
        "verifiers": verifier_results,
        "tests": tests_report,
        "manifest": manifest_report,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Unified static PE32 verification runner across all tools/verify-pe32-*.py scripts."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem media directory containing Chaos.exe",
    )
    parser.add_argument(
        "--with-tests",
        action="store_true",
        help="Also run all tests/test-pe32-*.py unit test suites",
    )
    parser.add_argument(
        "--with-manifest",
        action="store_true",
        help="Also run tools/original-manifest.sh verify",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any verifier, test suite, or manifest check fails",
    )
    parser.add_argument(
        "--stdout-json",
        action="store_true",
        help="Emit full JSON report to stdout",
    )
    parser.add_argument(
        "--json",
        type=Path,
        default=None,
        help="Optional path to write full JSON report",
    )
    args = parser.parse_args(argv)

    repo_root = Path(__file__).resolve().parents[1]
    report = run_all(
        repo_root,
        args.media,
        with_tests=args.with_tests,
        with_manifest=args.with_manifest,
    )

    if args.json is not None:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.stdout_json:
        print(json.dumps(report, indent=2))
    else:
        for r in report["verifiers"]:
            status = "PASS" if r["ok"] else "FAIL"
            print(f"[{status}] {r['name']:40s} anchors={r['anchors']:2d} ({r['elapsed_ms']:6.1f} ms)")
        if report["tests"] is not None:
            t = report["tests"]
            print(
                f"[{'PASS' if t['ok'] else 'FAIL'}] unit tests ({t['file_count']} files, {t['elapsed_ms']:.1f} ms)"
            )
        if report["manifest"] is not None:
            m = report["manifest"]
            print(f"[{'PASS' if m['ok'] else 'FAIL'}] manifest: {m['output']}")
        print(
            f"Summary: {report['verifier_passed_count']}/{report['verifier_count']} verifiers passed, "
            f"{report['total_anchors']} .text anchors verified in {report['elapsed_ms']:.1f} ms"
        )

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
