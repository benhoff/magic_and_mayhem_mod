#!/usr/bin/env python3
"""Parallel 37-region completion bot benchmarker, telemetry aggregator & hint-manifest runner."""
import argparse
import concurrent.futures
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

def _find_main_repo() -> Path:
    here = Path(__file__).resolve().parent.parent
    for cand in (here, *here.parents):
        if (cand / "working" / "game-clean").is_dir():
            return cand
    return here


REPO = _find_main_repo()
DEFAULT_GAME = REPO / "working/game-clean"
ALL_37 = (
    [("Celtic", r) for r in range(1, 10)]
    + [("Greek", r) for r in range(1, 13)]
    + [("Medieval", r) for r in range(1, 17)]
)


def resolve_sav(game_repo: Path, realm: str, rid: int) -> Path:
    rk = f"{realm}_R{rid}"
    for base in (
        game_repo / "working/milestone-sav",
        game_repo / "working/triple-check-37/sav-corpus",
    ):
        p = base / rk / "saves" / "ms_0.sav"
        if p.is_file():
            return p
    raise FileNotFoundError(f"Missing ms_0.sav for {rk}")


def run_one(
    bin_path: Path,
    game_dir: Path,
    realm: str,
    rid: int,
    mode: str,
    seed: int,
    search_budget_ms: int,
    search_budget_ticks: int,
    max_ticks: int | None,
    hint_arm: str | None,
    no_search: bool,
    pe32_dual_owner_brain: bool = False,
) -> dict:
    rk = f"{realm}_R{rid}"
    with tempfile.NamedTemporaryFile(prefix=f"bot_{rk}_{mode}_", suffix=".json", delete=False) as tf:
        report_path = Path(tf.name)

    cmd = [
        str(bin_path),
        str(game_dir),
        "--realm",
        realm,
        "--region",
        str(rid),
        "--quiet",
        "--search-budget-ms",
        str(search_budget_ms),
        "--search-budget-ticks",
        str(search_budget_ticks),
        "--json-report",
        str(report_path),
    ]
    if max_ticks is not None:
        cmd.extend(["--max-ticks", str(max_ticks)])
    if no_search:
        cmd.append("--no-search")
    if pe32_dual_owner_brain:
        cmd.append("--pe32-dual-owner-brain")
    if hint_arm:
        cmd.extend(["--hint-arm", hint_arm])
    if mode == "sav":
        sav = resolve_sav(REPO, realm, rid)
        cmd.extend(["--load-sav", str(sav), "--reseed", str(seed), "--strict-pe32"])

    # Decouple external process safety timeout from authoritative C++ search budget
    # so Phase 2 backtracking is never truncated by a hardcoded 300s SIGKILL.
    proc_timeout = max(360, int(search_budget_ms / 1000) + 180)
    t0 = time.monotonic()
    try:
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=proc_timeout)
        rc = res.returncode
        out = (res.stdout + "\n" + res.stderr).strip()
    except subprocess.TimeoutExpired:
        rc = -9
        out = f"[STALLED] SUBPROCESS_TIMEOUT (>{proc_timeout}s)"
    dt = time.monotonic() - t0

    report_entry = None
    if report_path.is_file():
        try:
            loaded = json.loads(report_path.read_text())
            if isinstance(loaded, list) and loaded:
                report_entry = loaded[0]
        except Exception:
            report_entry = None
        try:
            report_path.unlink()
        except OSError:
            pass

    line = ""
    for ln in out.splitlines():
        if ln.startswith("[VICTORY]") or ln.startswith("[STALLED]") or ln.startswith("[EXCEPT"):
            line = ln
            break

    if report_entry is not None:
        victory = bool(report_entry.get("victory", False))
        defeat = bool(report_entry.get("defeat", False))
        cat = str(report_entry.get("failureCategory", "unknown"))
        timeout = (not victory) and (not defeat) and cat not in ("exception",)
        r = {
            "region": rk,
            "mode": mode,
            "victory": victory,
            "defeat": defeat,
            "timeout": timeout,
            "failureCategory": cat,
            "ticks": int(report_entry.get("ticks", -1)),
            "eventsDone": int(report_entry.get("eventsDone", 0)),
            "eventsTotal": int(report_entry.get("eventsTotal", 0)),
            "criticalDone": int(report_entry.get("criticalDone", 0)),
            "criticalTotal": int(report_entry.get("criticalTotal", 0)),
            "winningArm": str(report_entry.get("winningArm", "")),
            "branchesExplored": int(report_entry.get("branchesExplored", 1)),
            "bossMinHpPct": int(report_entry.get("bossMinHpPct", 100)),
            "bossMinHpName": str(report_entry.get("bossMinHpName", "")),
            "uniqueVisitedCells": int(report_entry.get("uniqueVisitedCells", 0)),
            "manaStarvedPct": int(report_entry.get("manaStarvedPct", 0)),
            "stagnantTicks": int(report_entry.get("stagnantTicks", 0)),
            "armTimeline": report_entry.get("armTimeline", []),
            "stuckSampleCell": report_entry.get("stuckSampleCell"),
            "rc": rc,
            "wall_s": round(dt, 2),
            "line": line or str(report_entry.get("failureReason", "")),
        }
    else:
        victory = line.startswith("[VICTORY]")
        defeat = "Mission defeat" in line
        timeout = "Did not reach victory" in line or "SUBPROCESS_TIMEOUT" in line
        cat = (
            "victory"
            if victory
            else ("exception" if line.startswith("[EXCEPT") else ("budget_exhausted" if timeout else "unknown"))
        )
        m_ticks = re.search(r"ticks=\s*(\d+)", line)
        m_dtick = re.search(r"Mission defeat at tick (\d+)", line)
        ticks = int(m_ticks.group(1)) if m_ticks else (int(m_dtick.group(1)) if m_dtick else -1)
        r = {
            "region": rk,
            "mode": mode,
            "victory": victory,
            "defeat": defeat,
            "timeout": timeout,
            "failureCategory": cat,
            "ticks": ticks,
            "rc": rc,
            "wall_s": round(dt, 2),
            "line": line or (out.splitlines()[-1] if out else "(empty)"),
        }

    tag = "PASS" if r["victory"] else r["failureCategory"].upper()[:14]
    print(f"  [{mode:5s}] {rk:13s} {tag:14s} {dt:5.1f}s | {r['line'][:120]}", flush=True)
    return r


def main():
    ap = argparse.ArgumentParser(description="37-region completion bot benchmarker & telemetry harness")
    ap.add_argument("--bin", type=Path, required=True, help="Path to native-campaign-37region-completion-test")
    ap.add_argument("--game-dir", type=Path, default=DEFAULT_GAME)
    ap.add_argument("--mode", choices=["fresh", "sav", "both"], default="both")
    ap.add_argument("--regions", nargs="*", default=None)
    ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--seed", type=int, default=18)
    ap.add_argument("--search-budget-ms", type=int, default=240000)
    ap.add_argument("--search-budget-ticks", type=int, default=75000)
    ap.add_argument("--max-ticks", type=int, default=None)
    ap.add_argument("--no-search", action="store_true")
    ap.add_argument("--pe32-dual-owner-brain", action="store_true")
    ap.add_argument("--hint-manifest", type=Path, default=None, help="JSON map of {mode:{region:arm}} winning-arm hints")
    ap.add_argument("--write-manifest", type=Path, default=None, help="Write winning-arm hints JSON from this run")
    ap.add_argument("--json-out", type=Path, default=None)
    args = ap.parse_args()

    hints: dict = {}
    if args.hint_manifest and args.hint_manifest.is_file():
        hints = json.loads(args.hint_manifest.read_text())

    selected = ALL_37
    if args.regions:
        want = {r.lower() for r in args.regions}
        selected = [(rlm, rid) for rlm, rid in ALL_37 if f"{rlm}_R{rid}".lower() in want]

    modes = ["fresh", "sav"] if args.mode == "both" else [args.mode]
    tasks = [(rlm, rid, m) for m in modes for rlm, rid in selected]
    t0 = time.monotonic()
    results = []
    with concurrent.futures.ThreadPoolExecutor(max_workers=args.jobs) as ex:
        futs = {}
        for rlm, rid, m in tasks:
            rk = f"{rlm}_R{rid}"
            h = hints.get(m, {}).get(rk)
            futs[
                ex.submit(
                    run_one,
                    args.bin,
                    args.game_dir,
                    rlm,
                    rid,
                    m,
                    args.seed,
                    args.search_budget_ms,
                    args.search_budget_ticks,
                    args.max_ticks,
                    h,
                    args.no_search,
                    args.pe32_dual_owner_brain,
                )
            ] = (rlm, rid, m)
        for fut in concurrent.futures.as_completed(futs):
            results.append(fut.result())

    order = {f"{rlm}_R{rid}": i for i, (rlm, rid) in enumerate(ALL_37)}
    manifest_out: dict = dict(hints)
    for m in modes:
        sub = sorted([r for r in results if r["mode"] == m], key=lambda r: order[r["region"]])
        v = sum(1 for r in sub if r["victory"])
        cats: dict[str, int] = {}
        for r in sub:
            if not r["victory"]:
                c = r.get("failureCategory", "unknown")
                cats[c] = cats.get(c, 0) + 1
            elif r.get("winningArm"):
                manifest_out.setdefault(m, {})[r["region"]] = r["winningArm"]
        cat_str = ", ".join(f"{k}={cnt}" for k, cnt in sorted(cats.items())) or "none"
        print(f"\n=== MODE: {m.upper()} ({v}/{len(sub)} VICTORY | failures: {cat_str}) ===")
        for r in sub:
            if not r["victory"]:
                boss_info = (
                    f" bossMin={r.get('bossMinHpPct', 100)}%({r.get('bossMinHpName', '')})"
                    if r.get("bossMinHpName")
                    else ""
                )
                print(
                    f"  FAIL {r['region']:13s} [{r.get('failureCategory', '?'):18s}]"
                    f" ({r['wall_s']:5.1f}s, mpStarv={r.get('manaStarvedPct', 0)}%, vis={r.get('uniqueVisitedCells', 0)}{boss_info}): {r['line']}"
                )
        if v == len(sub):
            print("  ALL PASSED!")

    print(f"\nTotal wall: {time.monotonic() - t0:.1f}s")
    if args.json_out:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(results, indent=2) + "\n")
    if args.write_manifest:
        args.write_manifest.parent.mkdir(parents=True, exist_ok=True)
        args.write_manifest.write_text(json.dumps(manifest_out, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
