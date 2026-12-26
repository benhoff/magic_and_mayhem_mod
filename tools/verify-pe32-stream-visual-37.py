#!/usr/bin/env python3
"""Full 37-Region End-to-End Every-Tick Visual Parity Sweep (to Victory).

Orchestrates `tools/verify-pe32-stream-visual-4000.py --to-victory --clean-reanchor-savs`
sequentially across all 37 campaign regions (Celtic R1..R9, Greek R1..R12,
Medieval R1..R16) on private Apple M1 hardware OpenGL, updating a live
`leaderboard.md` and `summary.json` after every region, supporting `--resume`,
and enforcing a free-disk-space safety floor before every region.

Usage:
  python3 -B tools/verify-pe32-stream-visual-37.py \
      --out working/stream-visual-37/overnight --resume
"""
from __future__ import annotations

import argparse
from datetime import datetime
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import time
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
REPO = TOOLS_DIR.parent
SINGLE_SCRIPT = TOOLS_DIR / "verify-pe32-stream-visual-4000.py"

ALL_37_REGIONS: list[tuple[str, int]] = (
    [("Celtic", r) for r in range(1, 10)]
    + [("Greek", r) for r in range(1, 13)]
    + [("Medieval", r) for r in range(1, 17)]
)


def free_disk_gib(path: Path) -> float:
    path.mkdir(parents=True, exist_ok=True)
    st = shutil.disk_usage(path)
    return st.free / (1024.0 ** 3)


def write_leaderboard(out_root: Path, results: dict[str, dict[str, Any]], started_wall: float) -> None:
    ordered: list[dict[str, Any]] = []
    for realm, rid in ALL_37_REGIONS:
        rk = f"{realm}_R{rid}"
        if rk in results:
            ordered.append(results[rk])

    ok_rows = [r for r in ordered if r.get("status") == "ok"]
    err_rows = [r for r in ordered if r.get("status") != "ok"]
    total_frames = sum(int(r.get("framesCompared", 0)) for r in ok_rows)
    total_outliers = sum(int(r.get("outlierCount", 0)) for r in ok_rows)
    total_flickers = sum(int(r.get("flickerCount", 0)) for r in ok_rows)
    total_reanchors = sum(int(r.get("reanchorCount", 0)) for r in ok_rows)
    total_disk_mb = sum(float(r.get("outputDiskMb", 0.0)) for r in ok_rows)
    weighted_mae = (
        sum(float(r.get("meanMaeRgb", 0.0)) * int(r.get("framesCompared", 0)) for r in ok_rows)
        / max(1, total_frames)
    )
    weighted_non_speech_mae = (
        sum(float(r.get("nonSpeechMeanMaeRgb", 0.0)) * int(r.get("framesCompared", 0)) for r in ok_rows)
        / max(1, total_frames)
    )
    weighted_ssim = (
        sum(float(r.get("meanSsim", 0.0)) * int(r.get("framesCompared", 0)) for r in ok_rows)
        / max(1, total_frames)
    )
    elapsed_s = time.monotonic() - started_wall

    agg = {
        "updatedAt": datetime.now().isoformat(timespec="seconds"),
        "completedRegions": len(ordered),
        "okRegions": len(ok_rows),
        "failedRegions": len(err_rows),
        "totalRegionsPlanned": len(ALL_37_REGIONS),
        "totalFramesCompared": total_frames,
        "totalReanchors": total_reanchors,
        "totalOutliers": total_outliers,
        "totalOutlierPct": round(100.0 * total_outliers / max(1, total_frames), 3),
        "totalFlickers": total_flickers,
        "frameWeightedMeanMaeRgb": round(weighted_mae, 3),
        "frameWeightedNonSpeechMeanMaeRgb": round(weighted_non_speech_mae, 3),
        "frameWeightedMeanSsim": round(weighted_ssim, 4),
        "totalDiskMb": round(total_disk_mb, 2),
        "freeDiskGib": round(free_disk_gib(out_root), 2),
        "elapsedWallSeconds": round(elapsed_s, 1),
        "regions": ordered,
    }
    (out_root / "summary.json").write_text(json.dumps(agg, indent=2) + "\n", encoding="utf-8")

    md = [
        "# 37-Region End-to-End Every-Tick Visual Parity Leaderboard",
        "",
        f"- **Updated:** {agg['updatedAt']} (elapsed {agg['elapsedWallSeconds']}s / {agg['elapsedWallSeconds']/3600.0:.2f}h)",
        f"- **Progress:** {agg['okRegions']} OK, {agg['failedRegions']} failed ({agg['completedRegions']}/{agg['totalRegionsPlanned']} finished)",
        f"- **Total Frames Compared:** {agg['totalFramesCompared']:,} ({agg['totalReanchors']} re-anchors)",
        f"- **Frame-Weighted Fidelity:** mean MAE={agg['frameWeightedMeanMaeRgb']}, non-speech mean MAE={agg['frameWeightedNonSpeechMeanMaeRgb']}, mean SSIM={agg['frameWeightedMeanSsim']}",
        f"- **Total Outliers / Flickers:** {agg['totalOutliers']:,} ({agg['totalOutlierPct']}%), {agg['totalFlickers']} flickers",
        f"- **Storage:** {agg['totalDiskMb']} MB used, {agg['freeDiskGib']} GiB free",
        "",
        "| Region | Status | Bot Victory | Bot Ticks | Frames | Reanchors | Mean MAE | Non-Speech p95 | Max MAE | Mean SSIM | Min SSIM | Outliers | Flickers | Exit Reason | Wall (s) | Disk (MB) |",
        "| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- | ---: | ---: |",
    ]
    for r in ordered:
        if r.get("status") == "ok":
            md.append(
                f"| {r['region']} | OK | {'yes' if r.get('botVictory') else 'no'} | "
                f"{r.get('botVictoryTicks', 0)} | {r.get('framesCompared', 0)} | "
                f"{r.get('reanchorCount', 0)} | {r.get('meanMaeRgb', 0.0)} | "
                f"{r.get('nonSpeechP95MaeRgb', 0.0)} | {r.get('maxMaeRgb', 0.0)} (@t{r.get('maxMaeTick', 0)}) | "
                f"{r.get('meanSsim', 0.0)} | {r.get('minSsim', 0.0)} | "
                f"{r.get('outlierCount', 0)} ({r.get('outlierPct', 0.0)}%) | "
                f"{r.get('flickerCount', 0)} | {r.get('wineExitReason', '')} | "
                f"{r.get('totalWallSeconds', 0.0)} | {r.get('outputDiskMb', 0.0)} |"
            )
        else:
            err = str(r.get("error", "")).replace("\n", " ")[:120]
            md.append(
                f"| {r['region']} | FAIL | - | - | - | - | - | - | - | - | - | - | - | `{err}` | {r.get('totalWallSeconds', 0.0)} | - |"
            )

    if ok_rows:
        md.extend([
            "",
            "## Worst Regions by Non-Speech Mean MAE",
            "",
            "| Rank | Region | Non-Speech Mean MAE | Non-Speech p95 | Outliers | Flickers | Frames |",
            "| ---: | --- | ---: | ---: | ---: | ---: | ---: |",
        ])
        ranked = sorted(ok_rows, key=lambda x: float(x.get("nonSpeechMeanMaeRgb", 0.0)), reverse=True)
        for idx, r in enumerate(ranked[:15], 1):
            md.append(
                f"| {idx} | {r['region']} | {r.get('nonSpeechMeanMaeRgb', 0.0)} | "
                f"{r.get('nonSpeechP95MaeRgb', 0.0)} | {r.get('outlierCount', 0)} ({r.get('outlierPct', 0.0)}%) | "
                f"{r.get('flickerCount', 0)} | {r.get('framesCompared', 0)} |"
            )

    (out_root / "leaderboard.md").write_text("\n".join(md) + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--resume", action="store_true", help="Skip regions that already have a valid summary.json")
    ap.add_argument("--realms", nargs="*", default=None, help="Filter realms (e.g. Celtic Greek Medieval)")
    ap.add_argument("--regions", nargs="*", default=None, help="Filter specific region keys (e.g. Celtic_R1 Medieval_R9)")
    ap.add_argument("--stride", type=int, default=1)
    ap.add_argument("--reanchor-every", type=int, default=500)
    ap.add_argument("--sample-every", type=int, default=500)
    ap.add_argument("--max-outlier-triptychs", type=int, default=12)
    ap.add_argument("--seed", type=int, default=18)
    ap.add_argument("--timeout-per-region", type=int, default=0, help="Per-region timeout in seconds (0 = auto-scale up to 14400s)")
    ap.add_argument("--min-free-gb", type=float, default=11.0, help="Abort cleanly if free disk space falls below this GiB floor")
    ap.add_argument("--bot-bin", type=Path, default=None)
    ap.add_argument("--visual-bin", type=Path, default=None)
    ap.add_argument("--software-gl", action="store_true")
    args = ap.parse_args(argv)

    out_root = args.out.resolve()
    out_root.mkdir(parents=True, exist_ok=True)
    started_wall = time.monotonic()

    selected: list[tuple[str, int]] = []
    realm_set = {r.lower() for r in args.realms} if args.realms else None
    region_set = {r.lower() for r in args.regions} if args.regions else None
    for realm, rid in ALL_37_REGIONS:
        rk = f"{realm}_R{rid}"
        if realm_set is not None and realm.lower() not in realm_set:
            continue
        if region_set is not None and rk.lower() not in region_set:
            continue
        selected.append((realm, rid))

    results: dict[str, dict[str, Any]] = {}
    # Load any existing completed summaries so leaderboard stays complete on --resume.
    for realm, rid in ALL_37_REGIONS:
        rk = f"{realm}_R{rid}"
        sp = out_root / rk / "summary.json"
        if sp.is_file():
            try:
                data = json.loads(sp.read_text(encoding="utf-8"))
                if int(data.get("framesCompared", 0)) > 0:
                    data["status"] = "ok"
                    results[rk] = data
            except Exception:
                pass

    print(
        f"=== 37-Region End-to-End Streaming Visual Parity Sweep ===\n"
        f"Selected: {len(selected)} regions, stride={args.stride}, "
        f"reanchorEvery={args.reanchor_every}, resume={args.resume}, "
        f"freeDisk={free_disk_gib(out_root):.2f} GiB (floor={args.min_free_gb:.1f} GiB)\n"
        f"Output: {out_root}",
        flush=True,
    )

    for idx, (realm, rid) in enumerate(selected, 1):
        rk = f"{realm}_R{rid}"
        if args.resume and rk in results and results[rk].get("status") == "ok":
            print(
                f"[{idx:2d}/{len(selected)}] {rk}: RESUME-SKIP "
                f"(frames={results[rk]['framesCompared']}, meanMAE={results[rk]['meanMaeRgb']})",
                flush=True,
            )
            continue

        avail_gb = free_disk_gib(out_root)
        if avail_gb < args.min_free_gb:
            print(
                f"[ABORT] Free disk {avail_gb:.2f} GiB < floor {args.min_free_gb:.1f} GiB before {rk}!",
                file=sys.stderr,
                flush=True,
            )
            write_leaderboard(out_root, results, started_wall)
            return 2

        reg_out = out_root / rk
        reg_out.mkdir(parents=True, exist_ok=True)
        reg_log = reg_out / "run.log"
        cmd = [
            sys.executable,
            "-B",
            str(SINGLE_SCRIPT),
            "--realm", realm,
            "--region", str(rid),
            "--to-victory",
            "--stride", str(args.stride),
            "--reanchor-every", str(args.reanchor_every),
            "--sample-every", str(args.sample_every),
            "--max-outlier-triptychs", str(args.max_outlier_triptychs),
            "--seed", str(args.seed),
            "--timeout-s", str(args.timeout_per_region),
            "--clean-reanchor-savs",
            "--out", str(reg_out),
        ]
        if args.bot_bin is not None:
            cmd.extend(["--bot-bin", str(args.bot_bin)])
        if args.visual_bin is not None:
            cmd.extend(["--visual-bin", str(args.visual_bin)])
        if args.software_gl:
            cmd.append("--software-gl")

        print(
            f"\n[{idx:2d}/{len(selected)}] Starting {rk} (freeDisk={avail_gb:.2f} GiB)...",
            flush=True,
        )
        t0 = time.monotonic()
        with reg_log.open("w", encoding="utf-8") as lf:
            proc = subprocess.run(cmd, stdout=lf, stderr=subprocess.STDOUT, text=True)
        wall_s = time.monotonic() - t0

        sp = reg_out / "summary.json"
        if proc.returncode == 0 and sp.is_file():
            data = json.loads(sp.read_text(encoding="utf-8"))
            data["status"] = "ok"
            results[rk] = data
            print(
                f"[{idx:2d}/{len(selected)}] {rk} DONE in {wall_s:.1f}s: "
                f"frames={data['framesCompared']}, meanMAE={data['meanMaeRgb']}, "
                f"nonSpeechP95={data['nonSpeechP95MaeRgb']}, SSIM={data['meanSsim']}, "
                f"outliers={data['outlierCount']} ({data['outlierPct']}%), "
                f"flickers={data['flickerCount']}, exit={data.get('wineExitReason')}, "
                f"disk={data['outputDiskMb']}MB",
                flush=True,
            )
        else:
            tail = ""
            if reg_log.is_file():
                lines = reg_log.read_text(errors="replace").splitlines()
                tail = " | ".join(lines[-5:])
            results[rk] = {
                "region": rk,
                "status": "fail",
                "returnCode": proc.returncode,
                "totalWallSeconds": round(wall_s, 1),
                "error": tail or f"rc={proc.returncode}",
            }
            print(
                f"[{idx:2d}/{len(selected)}] {rk} FAILED (rc={proc.returncode}) in {wall_s:.1f}s: {tail}",
                file=sys.stderr,
                flush=True,
            )

        write_leaderboard(out_root, results, started_wall)

    write_leaderboard(out_root, results, started_wall)
    print(f"\nLeaderboard written to: {out_root / 'leaderboard.md'}", flush=True)
    failed = sum(1 for r in results.values() if r.get("status") != "ok")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
