#!/usr/bin/env python3
"""High-Fidelity Live Differential Bug-Tracer for Authentic Campaign Regions (Chaos.exe vs Pure Native).

Runs paired unmodified campaign openings in both:
  - Live Chaos.exe under Wine + MnmOracle.dll v4 (exact R250 PRNG seed + sync tick logging)
  - Pure Native (native-pe32-parity-dump --micro-diff)

Diffs on every tick with zero heuristic tolerance:
  1. Tick-1 startup actor roster, HP, mana, cell, statusMask, magicResist, maxPoP
  2. Per-tick actor state (hp, manaFp8, cell, fine, onPoP, airborne, behavior, action,
     targetSlot, statusMask, magicResist)
  3. World simulation R250 PRNG draw stream (exact tick, draw count, value, Chaos.exe caller VA)
  4. EVT script state transitions (completed events, firing ticks, missing/extra events)

Supports caching Wine oracle traces (`--wine-dir`) so iterating on native fixes re-diffs in <1s.

Usage:
  python3 -B tools/trace-pe32-campaign-diff.py run \
    --regions Celtic:3,Celtic:4,Greek:1,Greek:2,Medieval:1,Medieval:2 \
    --ticks 120 --out working/pe32-campaign-diff
  python3 -B tools/trace-pe32-campaign-diff.py diff \
    --regions Celtic:3,Celtic:4,Greek:1,Greek:2,Medieval:1,Medieval:2 \
    --wine-dir working/pe32-campaign-diff/wine --out working/pe32-campaign-diff
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402

DEFAULT_REGIONS = "Celtic:3,Celtic:4,Greek:1,Greek:2,Medieval:1,Medieval:2"

# Built-in interactive campaign play-traces executed on UNMODIFIED campaign scripts.
# Each preset defines region, horizon, and player NetClient commands layered on top of
# authentic campaign openings so mid/late-opening movement, summoning, and EVT triggers
# are diffed live against Chaos.exe.
PLAY_TRACE_PRESETS: dict[str, dict] = {
    "celtic1_play": {
        "realm": "Celtic",
        "regionId": 1,
        "ticks": 240,
        "seed": 18,
        "difficulty": 1,
        "commands": (
            "reseed 1 18\n"
            "move 20 0 14 70 4\n"
            "cast 55 1 0 -1 14 70 4 15 69 4\n"
            "move 80 0 18 66 4\n"
        ),
    },
    "celtic2_play": {
        "realm": "Celtic",
        "regionId": 2,
        "ticks": 240,
        "seed": 18,
        "difficulty": 1,
        "commands": (
            "reseed 1 18\n"
            "move 20 0 26 60 4\n"
            "move 90 0 28 56 4\n"
        ),
    },
    "greek1_play": {
        "realm": "Greek",
        "regionId": 1,
        "ticks": 240,
        "seed": 18,
        "difficulty": 1,
        "commands": (
            "reseed 1 18\n"
            "move 25 0 20 55 6\n"
            "cast 60 1 0 -1 20 55 6 21 54 6\n"
        ),
    },
    "medieval1_play": {
        "realm": "Medieval",
        "regionId": 1,
        "ticks": 240,
        "seed": 18,
        "difficulty": 1,
        "commands": (
            "reseed 1 18\n"
            "move 15 0 49 72 6\n"
            "cast 55 1 0 -1 49 72 6 48 73 6\n"
        ),
    },
}


def _ensure_local_storage_policy() -> None:
    if os.environ.get("MNM_WORKING_STORAGE_POLICY"):
        return
    candidates = [REPO / "working" / "storage-policy-local.json"]
    try:
        common = subprocess.check_output(
            ["git", "rev-parse", "--git-common-dir"],
            cwd=REPO,
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
        if common:
            candidates.append((REPO / common).resolve().parent / "working" / "storage-policy-local.json")
    except Exception:
        pass
    for p in candidates:
        if p.is_file():
            os.environ["MNM_WORKING_STORAGE_POLICY"] = str(p)
            return


def _load_micro_diff_module():
    spec = importlib.util.spec_from_file_location(
        "verify_pe32_micro_diff", REPO / "tools" / "verify-pe32-micro-diff.py"
    )
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def parse_regions(raw: str) -> list[tuple[str, int]]:
    out: list[tuple[str, int]] = []
    if raw.strip().lower() == "all":
        return list(v4.ALL_CAMPAIGN_REGIONS)
    for tok in raw.split(","):
        tok = tok.strip()
        if not tok:
            continue
        if ":" not in tok:
            raise ValueError(f"Region spec '{tok}' must be Realm:Id (e.g. Greek:1)")
        realm_s, rid_s = tok.split(":", 1)
        realm = realm_s.strip().capitalize()
        rid = int(rid_s.strip())
        out.append((realm, rid))
    return out


def diff_evt_transitions(wine_trace: dict, native_trace: dict, max_ticks: int) -> dict:
    """Compare EVT completion/activation transitions between Chaos.exe and Native."""
    def collect(trace: dict) -> tuple[dict[int, list[int]], set[int]]:
        by_idx: dict[int, list[int]] = {}
        completed: set[int] = set()
        for ev in trace.get("evtTransitions") or []:
            t = int(ev.get("tick", 0))
            if t > max_ticks:
                continue
            idx = int(ev.get("index", -1))
            if idx < 0:
                continue
            state = int(ev.get("state", -1))
            valid = bool(ev.get("valid", True))
            if state == 2 or not valid:
                completed.add(idx)
            by_idx.setdefault(idx, []).append(t)
        return by_idx, completed

    w_by_idx, w_comp = collect(wine_trace)
    n_by_idx, n_comp = collect(native_trace)
    only_wine = sorted(w_comp - n_comp)
    only_native = sorted(n_comp - w_comp)
    timing_diffs = []
    for idx in sorted(set(w_by_idx) & set(n_by_idx)):
        wt = sorted(set(w_by_idx[idx]))
        nt = sorted(set(n_by_idx[idx]))
        if wt[0] != nt[0]:
            timing_diffs.append({"event": idx, "wineFirstTick": wt[0], "nativeFirstTick": nt[0]})
    return {
        "wineCompleted": sorted(w_comp),
        "nativeCompleted": sorted(n_comp),
        "completedOnlyInWine": only_wine,
        "completedOnlyInNative": only_native,
        "timingDiffs": timing_diffs[:16],
        "exactEvtMatch": (not only_wine and not only_native and not timing_diffs),
    }


def diff_tick1_roster(wine_trace: dict, native_trace: dict) -> dict:
    """Compare Tick-1 active non-Hermes actors by (owner, species, ordinal)."""
    micro = _load_micro_diff_module()
    w_snaps = {int(s["tick"]): s for s in (wine_trace.get("simSnapshots") or [])}
    n_snaps = {int(s["tick"]): s for s in (native_trace.get("simSnapshots") or [])}
    w1 = w_snaps.get(1)
    n1 = n_snaps.get(1)
    if not w1 or not n1:
        return {"ok": False, "error": f"missing tick 1 (W={bool(w1)}, N={bool(n1)})"}
    wa = micro._actors_by_key(w1.get("creatures") or [])
    na = micro._actors_by_key(n1.get("creatures") or [])
    diffs = []
    if int(w1.get("maxPoP", 0)) != int(n1.get("maxPoP", 0)):
        diffs.append({"field": "maxPoP", "wine": w1.get("maxPoP"), "native": n1.get("maxPoP")})
    for key in sorted(set(wa) | set(na)):
        wc = wa.get(key)
        nc = na.get(key)
        if wc is None or nc is None:
            diffs.append({
                "actor": list(key),
                "field": "presence",
                "wine": wc and {"cell": wc.get("cell"), "hp": wc.get("hp"), "manaFp8": wc.get("manaFp8")},
                "native": nc and {"cell": nc.get("cell"), "hp": nc.get("hp"), "manaFp8": nc.get("manaFp8")},
            })
            continue
        for f in ("cell", "hp", "manaFp8", "statusMask", "magicResist", "onPoP", "airborne"):
            wv = wc.get(f)
            nv = nc.get(f)
            # MnmOracle.dll REC_SIM_WIZARD packs magicResist into 7 bits (0..127)
            if f == "magicResist" and wv == 127 and isinstance(nv, int) and nv > 127:
                nv = 127
            if wv != nv:
                diffs.append({"actor": list(key), "field": f, "wine": wv, "native": nv})
    return {
        "ok": len(diffs) == 0,
        "wineActorCount": len(wa),
        "nativeActorCount": len(na),
        "diffs": diffs[:32],
    }


def run_campaign_diff(
    regions: list[tuple[str, int]],
    out_dir: Path,
    *,
    capture_wine: bool,
    wine_dir: Path | None,
    ticks: int,
    seed: int,
    difficulty: int,
    compare_fine: bool,
    compare_prng: bool,
    compare_status_timers: bool = True,
    compare_world_summary: bool = True,
    compare_spell_sounds: bool = False,
    compare_effects: bool = False,
    compare_world_deltas: bool = False,
    command_script: str | None = None,
    tag_suffix: str = "",
    timeout_s: int,
    dump_bin: Path | None,
    nocd_dir: Path | None,
    clean_dir: Path | None,
) -> dict:
    _ensure_local_storage_policy()
    micro = _load_micro_diff_module()
    out_dir.mkdir(parents=True, exist_ok=True)
    w_dir = wine_dir or (out_dir / "wine")
    w_dir.mkdir(parents=True, exist_ok=True)

    cmd_script = command_script if command_script is not None else f"reseed 1 {seed}\n"
    rows = []

    for realm, rid in regions:
        tag = f"{realm.lower()}{rid}_d{difficulty}_s{seed}{tag_suffix}"
        w_path = w_dir / f"{tag}.json"
        if capture_wine:
            print(f"[TRACE] Capturing live Chaos.exe for {realm} R{rid} (ticks={ticks}, seed={seed})...", flush=True)
            w_trace = v4.run_wine_pe32_headless(
                name=f"camp_{tag}",
                realm=realm,
                region_id=rid,
                difficulty=difficulty,
                nocd_dir=nocd_dir,
                custom_script=None,
                player_wzd=None,
                init_dump=False,
                prng_seed=seed,
                log_prng=compare_prng,
                command_script=cmd_script,
                auto_dismiss_dialogue=True,
                stop_tick=ticks + 2,
                timeout_s=timeout_s,
            )
            w_path.write_text(json.dumps(w_trace, indent=2) + "\n")
        else:
            if not w_path.is_file():
                raise FileNotFoundError(f"Missing cached Wine trace: {w_path}")
            w_trace = json.loads(w_path.read_text())

        n_trace = v4.run_native_micro_diff(
            clean_dir=clean_dir,
            dump_bin=dump_bin,
            realm=realm,
            region_id=rid,
            difficulty=difficulty,
            seed=seed,
            ticks=ticks,
            command_delay_ticks=2,
            script_override=None,
            player_wzd=None,
            command_script=cmd_script,
        )
        (out_dir / f"{tag}_native.json").write_text(json.dumps(n_trace, indent=2) + "\n")

        diff = micro.diff_micro_traces(
            w_trace,
            n_trace,
            max_ticks=ticks,
            compare_prng=compare_prng,
            compare_fine=compare_fine,
            compare_status_timers=compare_status_timers,
            compare_world_summary=compare_world_summary,
            compare_spell_sounds=compare_spell_sounds,
            compare_effects=compare_effects,
            compare_world_deltas=compare_world_deltas,
        )
        t1 = diff_tick1_roster(w_trace, n_trace)
        evt = diff_evt_transitions(w_trace, n_trace, ticks)
        row = {
            "tag": tag,
            "realm": realm,
            "regionId": rid,
            "difficulty": difficulty,
            "seed": seed,
            "ticksRequested": ticks,
            "ticksCompared": diff["ticksCompared"],
            "exactMatch": diff["exactMatch"] and t1["ok"] and evt["exactEvtMatch"],
            "stateExactMatch": diff["firstStateDivergence"] is None and diff["ticksCompared"] > 0,
            "tick1Roster": t1,
            "evtDiff": evt,
            "firstDivergence": diff["firstDivergence"],
            "firstStateDivergence": diff["firstStateDivergence"],
            "firstPrngDivergence": diff["firstPrngDivergence"],
            "firstStatusTimerDivergence": diff.get("firstStatusTimerDivergence"),
            "firstSoundDivergence": diff.get("firstSoundDivergence"),
            "firstEffectDivergence": diff.get("firstEffectDivergence"),
            "firstWorldDeltaDivergence": diff.get("firstWorldDeltaDivergence"),
            "totalDivergences": diff["totalDivergences"],
            "winePrngDrawsTotal": diff["winePrngDrawsTotal"],
            "nativePrngDrawsTotal": diff["nativePrngDrawsTotal"],
            "sampleDivergences": diff["sampleDivergences"][:24],
        }
        rows.append(row)

        fsd = row["firstStateDivergence"]
        fpd = row["firstPrngDivergence"]
        fsd_s = (
            f"STATE@{fsd['tick']}:{fsd['category']}.{fsd['field']}(W={fsd['wine']},N={fsd['native']})"
            if fsd
            else "STATE=EXACT"
        )
        fpd_s = (
            f"PRNG@{fpd['tick']}:{fpd['field']}(W={fpd['wine']},N={fpd['native']},va={fpd.get('wineCallerVa', fpd.get('wineCallers'))})"
            if fpd
            else "PRNG=EXACT"
        )
        evt_s = (
            "EVT=EXACT"
            if evt["exactEvtMatch"]
            else f"EVT(onlyW={evt['completedOnlyInWine']},onlyN={evt['completedOnlyInNative']},dt={len(evt['timingDiffs'])})"
        )
        print(
            f"[CAMP_DIFF] {realm:8s} R{rid:<2d} ticks={row['ticksCompared']:<3d} "
            f"t1={t1['ok']!s:5s} {fsd_s} | {fpd_s} | {evt_s}",
            flush=True,
        )

    report = {
        "regionCount": len(rows),
        "exactMatches": sum(1 for r in rows if r["exactMatch"]),
        "stateExactMatches": sum(1 for r in rows if r["stateExactMatch"]),
        "regions": rows,
    }
    report_path = out_dir / "pe32_campaign_diff_report.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(f"[CAMP_DIFF] Report written to {report_path}", flush=True)
    return report


def main() -> int:
    ap = argparse.ArgumentParser(description="Live Chaos.exe vs Pure-Native Multi-Region Campaign Bug-Tracer")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("run", "diff"):
        sp = sub.add_parser(name)
        sp.add_argument("--regions", default=DEFAULT_REGIONS, help="Comma-separated Realm:Id list or 'all'")
        sp.add_argument(
            "--play-trace",
            choices=sorted(PLAY_TRACE_PRESETS.keys()),
            default=None,
            help="Run a built-in interactive play-trace preset on an unmodified campaign region",
        )
        sp.add_argument(
            "--commands",
            type=Path,
            default=None,
            help="Optional NetClient command script file to inject on the selected campaign region(s)",
        )
        sp.add_argument("--ticks", type=int, default=None)
        sp.add_argument("--seed", type=int, default=None)
        sp.add_argument("--difficulty", type=int, default=None)
        sp.add_argument("--timeout", type=int, default=110)
        sp.add_argument("--compare-fine", action="store_true", default=True)
        sp.add_argument("--no-compare-fine", dest="compare_fine", action="store_false")
        sp.add_argument("--no-prng", action="store_true")
        sp.add_argument("--no-compare-status-timers", dest="compare_status_timers", action="store_false", default=True)
        sp.add_argument("--no-compare-world-summary", dest="compare_world_summary", action="store_false", default=True)
        sp.add_argument("--compare-spell-sounds", action="store_true", default=False)
        sp.add_argument("--compare-effects", action="store_true", default=False)
        sp.add_argument("--compare-world-deltas", action="store_true", default=False)
        sp.add_argument("--out", type=Path, required=True)
        sp.add_argument("--dump-bin", type=Path, default=None)
        sp.add_argument("--nocd-dir", type=Path, default=None)
        sp.add_argument("--clean-dir", type=Path, default=None)
        if name == "diff":
            sp.add_argument("--wine-dir", type=Path, required=True)
    args = ap.parse_args()

    command_script: str | None = None
    tag_suffix = ""
    if args.play_trace:
        preset = PLAY_TRACE_PRESETS[args.play_trace]
        regions = [(preset["realm"], int(preset["regionId"]))]
        ticks = int(args.ticks if args.ticks is not None else preset["ticks"])
        seed = int(args.seed if args.seed is not None else preset["seed"])
        difficulty = int(args.difficulty if args.difficulty is not None else preset["difficulty"])
        command_script = preset["commands"]
        tag_suffix = f"_{args.play_trace}"
    else:
        regions = parse_regions(args.regions)
        ticks = int(args.ticks if args.ticks is not None else 120)
        seed = int(args.seed if args.seed is not None else 18)
        difficulty = int(args.difficulty if args.difficulty is not None else 1)

    if args.commands is not None:
        command_script = args.commands.read_text(encoding="utf-8")
        if not tag_suffix:
            tag_suffix = f"_{args.commands.stem}"

    report = run_campaign_diff(
        regions,
        args.out,
        capture_wine=(args.cmd == "run"),
        wine_dir=getattr(args, "wine_dir", None),
        ticks=ticks,
        seed=seed,
        difficulty=difficulty,
        compare_fine=args.compare_fine,
        compare_prng=not args.no_prng,
        compare_status_timers=args.compare_status_timers,
        compare_world_summary=args.compare_world_summary,
        compare_spell_sounds=args.compare_spell_sounds,
        compare_effects=args.compare_effects,
        compare_world_deltas=args.compare_world_deltas,
        command_script=command_script,
        tag_suffix=tag_suffix,
        timeout_s=args.timeout,
        dump_bin=args.dump_bin,
        nocd_dir=args.nocd_dir,
        clean_dir=args.clean_dir,
    )
    return 0 if report["exactMatches"] == report["regionCount"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
