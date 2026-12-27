#!/usr/bin/env python3
"""Unit & end-to-end tests for tools/verify-pe32-offline-regression.py and land-branch --offline-regression."""
from __future__ import annotations

import copy
import importlib.util
import json
from pathlib import Path
import subprocess
import sys

REPO = Path(__file__).resolve().parents[1]


def load_mod(name: str, rel_path: str):
    spec = importlib.util.spec_from_file_location(name, REPO / rel_path)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def test_manifest_and_fixtures(reg_mod) -> None:
    corpus_dir = reg_mod.DEFAULT_CORPUS_DIR
    manifest_path = corpus_dir / "manifest.json"
    assert manifest_path.is_file(), f"missing offline regression manifest: {manifest_path}"
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    cases = manifest.get("cases") or []
    assert len(cases) >= 4, f"expected >= 4 offline regression cases, got {len(cases)}"

    seen_ids: set[str] = set()
    modes: set[str] = set()
    for c in cases:
        cid = c["id"]
        assert cid not in seen_ids, f"duplicate case id: {cid}"
        seen_ids.add(cid)
        modes.add(c.get("mode", "motif"))
        trace_path = corpus_dir / c["wineTraceZst"]
        assert trace_path.is_file(), f"missing trace fixture: {trace_path}"
        decoded = reg_mod.load_zstd_json(trace_path)
        assert isinstance(decoded.get("simSnapshots"), list) and len(decoded["simSnapshots"]) > 0
        if c.get("savFile"):
            sav_path = corpus_dir / c["savFile"]
            assert sav_path.is_file(), f"missing .sav fixture: {sav_path}"
    assert "motif" in modes and "sav_segment" in modes, f"expected both motif & sav_segment cases, got {modes}"


def test_synthetic_regression_controls(reg_mod, micro_mod, triple_mod, sweep_mod) -> None:
    # 1. Motif mode: exact trace passes, 1-field or extra-channel mutation immediately fails.
    snaps = [
        {
            "tick": t,
            "maxPoP": 0,
            "creatures": [
                {
                    "slot": 0,
                    "owner": 0,
                    "species": 0,
                    "isWizard": True,
                    "hp": 400,
                    "maxHealth": 400,
                    "manaFp8": 12800,
                    "cell": [10, 10, 0],
                    "fine": [320, 320, 0],
                    "facing": 0,
                    "behavior": 0,
                    "statusMask": 0,
                    "animSeq": 64,
                }
            ],
        }
        for t in range(1, 6)
    ]
    wine_m = {
        "simSnapshots": snaps,
        "prngDraws": [{"seq": 1, "tick": 2, "instance": "0x006e1ac8", "callerVa": "0x0048ec70", "value": 1234}],
        "effectPositions": [{"tick": 3, "effectType": 30, "spellId": 85, "cell": [8, 67, 6], "fine": [272, 2160, 97]}],
        "animSequences": [{"tick": 3, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 64}],
        "sounds2d": [{"tick": 4, "soundId": 1044, "callerVa": "0x00496741"}],
        "spellSounds": [],
        "sounds3d": [],
        "terrainDeltas": [],
        "worldObjectDeltas": [],
        "evtTransitions": [],
    }
    native_m = copy.deepcopy(wine_m)
    native_m["prngDraws"] = [{"seq": 1, "tick": 2, "stream": "main", "value": 1234}]
    native_m["sounds2d"] = [{"tick": 4, "soundId": 1044, "source": "portal_open"}]
    case_m = {
        "id": "synthetic_motif",
        "mode": "motif",
        "tickStart": 1,
        "tickEnd": 5,
        "expectedStatus": "EXACT",
        "minLockedTicks": 5,
        "channels": {
            "prng": True,
            "fine": True,
            "statusTimers": True,
            "worldSummary": True,
            "spellSounds": True,
            "sounds3d": True,
            "sounds2d": True,
            "effects": True,
            "effectPositions": True,
            "animSequences": True,
            "worldDeltas": True,
            "inventory": False,
            "evt": True,
        },
    }
    r_ok = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, native_m, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_ok["passed"] is True and r_ok["status"] == "EXACT"

    # Mutate effectPositions -> must fail!
    bad_ep = copy.deepcopy(native_m)
    bad_ep["effectPositions"][0]["cell"] = [9, 67, 6]
    r_ep = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, bad_ep, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_ep["passed"] is False and r_ep["firstEffectPosDivergence"]["tick"] == 3

    # Mutate sounds2d -> must fail!
    bad_s2 = copy.deepcopy(native_m)
    bad_s2["sounds2d"] = []
    r_s2 = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, bad_s2, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_s2["passed"] is False and r_s2["firstSound2dDivergence"]["tick"] == 4

    # 2. sav_segment mode: checks locked-prefix extra channels + brain PRNG telemetry.
    seg_snaps = [
        {
            "tick": t,
            "maxPoP": 0,
            "creatures": [
                {
                    "slot": 0,
                    "owner": 0,
                    "species": 0,
                    "isWizard": True,
                    "hp": 400,
                    "maxHealth": 400,
                    "manaFp8": 12800,
                    "cell": [10, 10, 0],
                    "fine": [320, 320, 0],
                    "facing": 0,
                    "behavior": 0,
                    "statusMask": 0,
                    "animSeq": 64,
                }
            ],
        }
        for t in range(25, 31)
    ]
    wine_s = {
        "simSnapshots": seg_snaps,
        "prngDraws": [
            {"seq": 1, "tick": 26, "instance": "0x006a29d8", "callerVa": "0x0042888a", "value": 555},
        ],
        "effectPositions": [],
        "animSequences": [],
        "sounds2d": [],
    }
    native_s = {
        "simSnapshots": copy.deepcopy(seg_snaps),
        "prngDraws": [],
        "effectPositions": [],
        "animSequences": [],
        "sounds2d": [],
    }
    case_s = {
        "id": "synthetic_sav_seg",
        "mode": "sav_segment",
        "tickStart": 25,
        "tickEnd": 30,
        "expectedStatus": "AI_DRIFT_ONLY",
        "minLockedTicks": 5,
        "channels": {"prng": True, "effectPositions": True, "animSequences": True, "sounds2d": True},
    }
    rs_ok = reg_mod.evaluate_offline_case_traces(
        case_s, wine_s, native_s, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert rs_ok["passed"] is True and rs_ok["status"] == "EXACT"
    assert rs_ok["wineBrainPrngDraws"] == 1 and rs_ok["firstBrainPrngDivergence"]["tick"] == 26

    # Player HP regression at tick 27 must trigger SIM_FAIL!
    bad_s = copy.deepcopy(native_s)
    bad_s["simSnapshots"][2]["creatures"][0]["hp"] = 350
    rs_bad = reg_mod.evaluate_offline_case_traces(
        case_s, wine_s, bad_s, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert rs_bad["passed"] is False and rs_bad["status"] == "SIM_FAIL"


def test_land_branch_cli_flags() -> None:
    proc = subprocess.run(
        [sys.executable, "-B", str(REPO / "tools" / "land-branch.py"), "--help"],
        capture_output=True,
        text=True,
        check=True,
    )
    assert "--offline-regression" in proc.stdout
    assert "--dump-bin" in proc.stdout


def test_live_corpus_if_binary_built(reg_mod) -> None:
    try:
        dump_bin = reg_mod.resolve_dump_binary(None)
    except FileNotFoundError:
        print("  [NOTE] native-pe32-parity-dump not built yet; skipping live corpus replay")
        return
    report = reg_mod.run_corpus(reg_mod.DEFAULT_CORPUS_DIR, dump_bin=dump_bin, workers=4)
    assert report["allPassed"] is True, f"Offline Wine-trace regression corpus failed: {report}"
    print(
        f"  [LIVE] replayed {report['passedCount']}/{report['caseCount']} offline Wine-trace cases "
        f"in {report['wallSeconds']:.2f}s"
    )


def main() -> int:
    reg_mod = load_mod("verify_offline_reg", "tools/verify-pe32-offline-regression.py")
    micro_mod = load_mod("verify_micro_diff", "tools/verify-pe32-micro-diff.py")
    triple_mod = load_mod("verify_triple_check", "tools/verify-pe32-triple-check-37.py")
    sweep_mod = load_mod("verify_sim_sweep", "tools/verify-pe32-sim-sweep-37.py")
    test_manifest_and_fixtures(reg_mod)
    test_synthetic_regression_controls(reg_mod, micro_mod, triple_mod, sweep_mod)
    test_land_branch_cli_flags()
    test_live_corpus_if_binary_built(reg_mod)
    print("test-pe32-offline-regression: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
