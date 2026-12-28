#!/usr/bin/env python3
"""Permanent offline Wine-trace PE32 simulation parity regression gate.

Replays a compact zstd-compressed corpus of real Chaos.exe (Wine) oracle traces
against native-pe32-parity-dump with zero Wine dependency, catching simulation,
spell, trajectory (effectPositions), animation (animSequences), 2D/3D SFX,
EVT, inventory, PRNG, and .sav-restore regressions in seconds.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import importlib.util
import json
from pathlib import Path
import subprocess
import sys
import time
from typing import Any

REPO = Path(__file__).resolve().parents[1]
TOOLS_DIR = REPO / "tools"
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pe32_oracle_v4 as oracle_v4  # noqa: E402

DEFAULT_CORPUS_DIR = REPO / "tests" / "fixtures" / "pe32-offline-regression"


def _load_tool_module(name: str, filename: str):
    path = TOOLS_DIR / filename
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {path}")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def load_zstd_json(path: Path) -> dict[str, Any]:
    raw = subprocess.check_output(["zstd", "-dc", str(path)])
    return json.loads(raw.decode("utf-8"))


def resolve_dump_binary(explicit: Path | None) -> Path:
    if explicit is not None:
        if explicit.is_file():
            return explicit.resolve()
        raise FileNotFoundError(f"Specified native-pe32-parity-dump not found: {explicit}")
    main_repo = oracle_v4.find_main_repo()
    candidates = [
        REPO / "working/build/native-encounter/native-pe32-parity-dump",
        REPO / "working/build/encounter/native-pe32-parity-dump",
        REPO / "working/build/sim-sweep-37/native-pe32-parity-dump",
        main_repo / "working/build/native-encounter/native-pe32-parity-dump",
    ]
    for cand in candidates:
        if cand.is_file():
            return cand.resolve()
    raise FileNotFoundError(
        "Could not locate native-pe32-parity-dump; build it first or pass --dump-bin. "
        f"Checked: {[str(c) for c in candidates]}"
    )


def evaluate_offline_case_traces(
    case: dict[str, Any],
    wine_trace: dict[str, Any],
    native_trace: dict[str, Any],
    *,
    micro_diff,
    triple_check,
    sim_sweep,
) -> dict[str, Any]:
    """Grade one offline Wine-vs-Native trace pair against its manifest contract."""
    mode = str(case.get("mode", "motif"))
    ch = case.get("channels") or {}
    t_start = int(case.get("tickStart", 1))
    t_end = int(case["tickEnd"])
    expected_status = str(case.get("expectedStatus", "EXACT"))
    min_locked = int(case.get("minLockedTicks", 0))

    if mode == "sav_segment":
        seg_len = max(0, t_end - t_start)
        sim_diff = micro_diff.diff_micro_traces(
            wine_trace,
            native_trace,
            min_tick=t_start,
            delta_min_tick=t_start + 1,
            max_ticks=t_end,
            compare_prng=bool(ch.get("prng", True)),
            compare_brain_prng=False,
            compare_fine=bool(ch.get("fine", True)),
            compare_status_timers=bool(ch.get("statusTimers", True)),
            compare_world_summary=bool(ch.get("worldSummary", True)),
            compare_spell_sounds=bool(ch.get("spellSounds", False)),
            compare_sounds_3d=bool(ch.get("sounds3d", False)),
            compare_sounds_2d=False,
            compare_effects=bool(ch.get("effects", True)),
            compare_effect_positions=False,
            compare_anim_sequences=False,
            compare_world_deltas=bool(ch.get("worldDeltas", True)),
            compare_inventory=bool(ch.get("inventory", True)),
            compare_evt=bool(ch.get("evt", True)),
        )
        d2 = triple_check.classify_sim_prng_diff(wine_trace, sim_diff, t_start, seg_len)
        first_div_t = d2.get("firstDivergingTick")
        sav_load_exact = first_div_t != t_start
        extra_res = sim_sweep.evaluate_locked_extra_channels(
            wine_trace,
            native_trace,
            micro_diff=micro_diff,
            t_start=t_start,
            t_end=t_end,
            first_div_t=first_div_t,
            compare_effect_positions=bool(ch.get("effectPositions", True)),
            compare_anim_sequences=bool(ch.get("animSequences", True)),
            compare_sounds_2d=bool(ch.get("sounds2d", True)),
        )
        brain_res = sim_sweep.evaluate_brain_prng(
            wine_trace,
            native_trace,
            micro_diff=micro_diff,
            t_start=t_start,
            t_end=t_end,
        )
        if d2["status"] == "PASS":
            actual_status = "EXACT"
        elif d2["status"] == "AI_DRIFT_ONLY":
            actual_status = "AI_DRIFT_ONLY"
        elif not sav_load_exact:
            actual_status = "SAV_LOAD_FAIL"
        else:
            actual_status = "SIM_FAIL"

        locked_ticks = int(d2.get("lockedTicks", 0))
        first_div = d2.get("firstDivergence")
        if not extra_res["passed"] and actual_status in ("EXACT", "AI_DRIFT_ONLY"):
            actual_status = "SIM_FAIL"
            first_div = extra_res["firstDivergence"]
            locked_ticks = max(0, int(first_div["tick"]) - t_start - 1)

        require_brain_prng = bool(ch.get("brainPrng", False))
        brain_ok = (not require_brain_prng) or (
            brain_res["firstBrainPrngDivergence"] is None
            and int(brain_res["wineBrainPrngDraws"]) > 0
        )
        allowed_statuses = (
            {"EXACT"} if expected_status == "EXACT" else {"EXACT", "AI_DRIFT_ONLY"}
        )
        passed = (
            actual_status in allowed_statuses
            and locked_ticks >= min_locked
            and bool(extra_res["passed"])
            and brain_ok
            and int(sim_diff.get("ticksCompared", 0)) >= max(1, seg_len)
        )
        return {
            "id": case["id"],
            "mode": mode,
            "passed": passed,
            "status": actual_status,
            "expectedStatus": expected_status,
            "ticksCompared": int(sim_diff.get("ticksCompared", 0)),
            "lockedTicks": locked_ticks,
            "minLockedTicks": min_locked,
            "extraChannelsPassed": bool(extra_res["passed"]),
            "extraChannelsCheckedTicks": int(extra_res["checkedTicks"]),
            "winePrngDraws": int(sim_diff.get("winePrngDrawsTotal", 0)),
            "nativePrngDraws": int(sim_diff.get("nativePrngDrawsTotal", 0)),
            "wineBrainPrngDraws": int(brain_res["wineBrainPrngDraws"]),
            "nativeBrainPrngDraws": int(brain_res["nativeBrainPrngDraws"]),
            "firstDivergence": first_div,
            "firstBrainPrngDivergence": brain_res["firstBrainPrngDivergence"],
        }

    # Standard micro-diff / motif exact-match case (full channel lock).
    diff = micro_diff.diff_micro_traces(
        wine_trace,
        native_trace,
        min_tick=t_start,
        max_ticks=t_end,
        compare_prng=bool(ch.get("prng", True)),
        compare_brain_prng=bool(ch.get("brainPrng", False)),
        compare_fine=bool(ch.get("fine", True)),
        compare_status_timers=bool(ch.get("statusTimers", True)),
        compare_world_summary=bool(ch.get("worldSummary", True)),
        compare_spell_sounds=bool(ch.get("spellSounds", True)),
        compare_sounds_3d=bool(ch.get("sounds3d", True)),
        compare_sounds_2d=bool(ch.get("sounds2d", True)),
        compare_effects=bool(ch.get("effects", True)),
        compare_effect_positions=bool(ch.get("effectPositions", True)),
        compare_anim_sequences=bool(ch.get("animSequences", True)),
        compare_world_deltas=bool(ch.get("worldDeltas", True)),
        compare_inventory=bool(ch.get("inventory", False)),
        compare_evt=bool(ch.get("evt", True)),
    )
    ticks_compared = int(diff.get("ticksCompared", 0))
    exact = bool(diff.get("exactMatch")) and ticks_compared >= max(1, min_locked)
    return {
        "id": case["id"],
        "mode": mode,
        "passed": exact,
        "status": "EXACT" if exact else "FAIL",
        "expectedStatus": expected_status,
        "ticksCompared": ticks_compared,
        "lockedTicks": ticks_compared if exact else 0,
        "minLockedTicks": min_locked,
        "extraChannelsPassed": (
            diff.get("firstEffectPosDivergence") is None
            and diff.get("firstAnimDivergence") is None
            and diff.get("firstSound2dDivergence") is None
        ),
        "winePrngDraws": int(diff.get("winePrngDrawsTotal", 0)),
        "nativePrngDraws": int(diff.get("nativePrngDrawsTotal", 0)),
        "wineBrainPrngDraws": int(diff.get("wineBrainPrngDrawsTotal", 0)),
        "nativeBrainPrngDraws": int(diff.get("nativeBrainPrngDrawsTotal", 0)),
        "firstDivergence": diff.get("firstDivergence"),
        "firstEffectPosDivergence": diff.get("firstEffectPosDivergence"),
        "firstAnimDivergence": diff.get("firstAnimDivergence"),
        "firstSound2dDivergence": diff.get("firstSound2dDivergence"),
        "firstBrainPrngDivergence": diff.get("firstBrainPrngDivergence"),
    }


def run_offline_case(
    case: dict[str, Any],
    *,
    corpus_dir: Path,
    clean_dir: Path,
    dump_bin: Path,
    micro_diff,
    triple_check,
    sim_sweep,
    motifs_by_name: dict[str, Any],
    arenas_by_name: dict[str, Any],
) -> dict[str, Any]:
    t0 = time.monotonic()
    wine_trace = load_zstd_json(corpus_dir / case["wineTraceZst"])
    mode = str(case.get("mode", "motif"))

    if mode == "motif" and case.get("motifName"):
        mc = motifs_by_name[case["motifName"]]
        ar = arenas_by_name[mc.arena]
        realm = ar.realm
        region_id = int(ar.region_id)
        difficulty = int(mc.difficulty)
        seed = int(mc.seed)
        ticks = int(case.get("tickEnd", mc.ticks))
        script_override = ar.script
        player_wzd = ar.player_wzd
        cmd_script = mc.command_script()
        sav_path = None
        sav_base_tick = None
    else:
        realm = str(case["realm"])
        region_id = int(case["regionId"])
        difficulty = int(case.get("difficulty", 1))
        seed = int(case.get("seed", 18))
        ticks = int(case["tickEnd"])
        script_override = case.get("scriptOverride")
        player_wzd = case.get("playerWzd")
        cmds = case.get("commands") or []
        cmd_script = "\n".join(cmds) + ("\n" if cmds else "")
        sav_rel = case.get("savFile")
        sav_path = (corpus_dir / sav_rel) if sav_rel else None
        sav_base_tick = int(case["savBaseTick"]) if case.get("savBaseTick") is not None else None

    native_trace = oracle_v4.run_native_micro_diff(
        clean_dir=clean_dir,
        dump_bin=dump_bin,
        realm=realm,
        region_id=region_id,
        difficulty=difficulty,
        seed=seed,
        ticks=ticks,
        command_delay_ticks=int(case.get("commandDelayTicks", 2)),
        script_override=script_override,
        player_wzd=player_wzd,
        command_script=cmd_script,
        sav_path=sav_path,
        sav_base_tick=sav_base_tick,
        pe32_ownerbrain_lockstep=bool(case.get("pe32OwnerbrainLockstep", False)),
    )
    res = evaluate_offline_case_traces(
        case,
        wine_trace,
        native_trace,
        micro_diff=micro_diff,
        triple_check=triple_check,
        sim_sweep=sim_sweep,
    )
    res["wallSeconds"] = round(time.monotonic() - t0, 2)
    return res


def run_corpus(
    corpus_dir: Path,
    *,
    dump_bin: Path | None = None,
    clean_dir: Path | None = None,
    case_filter: set[str] | None = None,
    workers: int = 4,
) -> dict[str, Any]:
    t0 = time.monotonic()
    manifest_path = corpus_dir / "manifest.json"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    cases = list(manifest.get("cases") or [])
    if case_filter:
        cases = [c for c in cases if c["id"] in case_filter]
        if not cases:
            raise ValueError(f"No offline regression cases matched filter: {sorted(case_filter)}")

    resolved_dump = resolve_dump_binary(dump_bin)
    resolved_clean = oracle_v4.resolve_media_dir(clean_dir, "game-clean")
    micro_diff = _load_tool_module("verify_pe32_micro_diff", "verify-pe32-micro-diff.py")
    triple_check = _load_tool_module("verify_pe32_triple_check_37", "verify-pe32-triple-check-37.py")
    sim_sweep = _load_tool_module("verify_pe32_sim_sweep_37", "verify-pe32-sim-sweep-37.py")
    fuzzer = _load_tool_module("fuzz_pe32_micro_diff", "fuzz-pe32-micro-diff.py")
    motifs_by_name = {m.name: m for m in fuzzer.generate_motif_cases()}
    arenas_by_name = fuzzer.ARENAS

    eff_workers = max(1, min(int(workers), len(cases)))
    if eff_workers == 1:
        results = [
            run_offline_case(
                c,
                corpus_dir=corpus_dir,
                clean_dir=resolved_clean,
                dump_bin=resolved_dump,
                micro_diff=micro_diff,
                triple_check=triple_check,
                sim_sweep=sim_sweep,
                motifs_by_name=motifs_by_name,
                arenas_by_name=arenas_by_name,
            )
            for c in cases
        ]
    else:
        with ThreadPoolExecutor(max_workers=eff_workers) as pool:
            futs = [
                pool.submit(
                    run_offline_case,
                    c,
                    corpus_dir=corpus_dir,
                    clean_dir=resolved_clean,
                    dump_bin=resolved_dump,
                    micro_diff=micro_diff,
                    triple_check=triple_check,
                    sim_sweep=sim_sweep,
                    motifs_by_name=motifs_by_name,
                    arenas_by_name=arenas_by_name,
                )
                for c in cases
            ]
            results = [f.result() for f in futs]

    passed_count = sum(1 for r in results if r["passed"])
    return {
        "corpusDir": str(corpus_dir),
        "dumpBin": str(resolved_dump),
        "caseCount": len(results),
        "passedCount": passed_count,
        "failedCount": len(results) - passed_count,
        "allPassed": passed_count == len(results) and len(results) > 0,
        "wallSeconds": round(time.monotonic() - t0, 2),
        "cases": results,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--corpus", type=Path, default=DEFAULT_CORPUS_DIR, help="Offline Wine-trace corpus directory")
    ap.add_argument("--dump-bin", type=Path, default=None, help="Path to native-pe32-parity-dump")
    ap.add_argument("--clean-dir", type=Path, default=None, help="Path to game-clean media directory")
    ap.add_argument("--case", action="append", default=[], help="Restrict to specific case id(s)")
    ap.add_argument("--workers", type=int, default=4, help="Parallel native replay workers (default: 4)")
    ap.add_argument("--list", action="store_true", help="List cases in the corpus manifest and exit")
    ap.add_argument("--json-out", type=Path, default=None, help="Optional JSON report output path")
    args = ap.parse_args(argv)

    manifest = json.loads((args.corpus / "manifest.json").read_text(encoding="utf-8"))
    if args.list:
        for c in manifest.get("cases") or []:
            print(f"{c['id']:44s} mode={c.get('mode','motif'):11s} {c.get('description','')}")
        return 0

    case_filter = set(args.case) if args.case else None
    report = run_corpus(
        args.corpus,
        dump_bin=args.dump_bin,
        clean_dir=args.clean_dir,
        case_filter=case_filter,
        workers=args.workers,
    )
    for r in report["cases"]:
        tag = "PASS" if r["passed"] else "FAIL"
        div = r.get("firstDivergence")
        div_s = f" firstDiv=@t{div['tick']}({div.get('category')}.{div.get('field')})" if (not r["passed"] and div) else ""
        br_s = (
            f" brain={r['wineBrainPrngDraws']}/{r['nativeBrainPrngDraws']}"
            if (r.get("wineBrainPrngDraws") or r.get("nativeBrainPrngDraws"))
            else ""
        )
        print(
            f"  [{tag}] {r['id']:42s} {r['status']:13s} ticks={r['ticksCompared']:3d} "
            f"lock={r['lockedTicks']:3d} prng={r['winePrngDraws']:3d}/{r['nativePrngDraws']:3d}"
            f"{br_s}{div_s} [{r['wallSeconds']:.2f}s]"
        )
    print(
        f"PE32 offline regression: {report['passedCount']}/{report['caseCount']} PASS "
        f"({report['wallSeconds']:.2f}s)"
    )
    if args.json_out is not None:
        args.json_out.parent.mkdir(parents=True, exist_ok=True)
        args.json_out.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    return 0 if report["allPassed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
