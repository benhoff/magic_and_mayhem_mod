#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-sim-sweep-37.py (locked-prefix extra channels & CLI/leaderboard wiring)."""
from __future__ import annotations

import copy
import importlib.util
import inspect
import json
from pathlib import Path
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[1]


def load_mod(name: str, rel_path: str):
    spec = importlib.util.spec_from_file_location(name, REPO / rel_path)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def make_trace(t_start: int, t_end: int) -> dict:
    snaps = []
    for t in range(t_start, t_end + 1):
        snaps.append(
            {
                "tick": t,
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
        )
    return {
        "simSnapshots": snaps,
        "prngDraws": [],
        "effectPositions": [],
        "animSequences": [],
        "sounds2d": [],
    }


def test_evaluate_locked_extra_channels(sweep_mod, micro_mod) -> None:
    t_start, t_end = 25, 30
    base_w = make_trace(t_start, t_end)
    base_n = copy.deepcopy(base_w)

    # 1. Exact match across full segment [26..30] when first_div_t is None.
    res = sweep_mod.evaluate_locked_extra_channels(
        base_w,
        base_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=None,
    )
    assert res["passed"] is True, f"expected pass, got {res}"
    assert res["checkedTicks"] == 5, f"expected 5 checked ticks, got {res['checkedTicks']}"
    assert res["firstDivergence"] is None
    assert res["firstEffectPosDivergence"] is None
    assert res["firstAnimDivergence"] is None
    assert res["firstSound2dDivergence"] is None

    # 2. effectPositions cell & fine divergences inside locked prefix [26..29] (first_div_t=30).
    ep_w = copy.deepcopy(base_w)
    ep_n = copy.deepcopy(base_n)
    ep_w["effectPositions"] = [
        {"tick": 27, "effectType": 30, "spellId": 85, "cell": [8, 67, 6], "fine": [272, 2160, 97]}
    ]
    ep_n["effectPositions"] = [
        {"tick": 27, "effectType": 30, "spellId": 85, "cell": [10, 68, 5], "fine": [336, 2192, 92]}
    ]
    res_ep = sweep_mod.evaluate_locked_extra_channels(
        ep_w,
        ep_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=30,
    )
    assert res_ep["passed"] is False
    assert res_ep["checkedTicks"] == 4
    assert res_ep["firstEffectPosDivergence"]["tick"] == 27
    assert res_ep["firstEffectPosDivergence"]["field"] == "effectPositions"
    assert res_ep["firstDivergence"] == res_ep["firstEffectPosDivergence"]

    # Same cell, differing fine coordinate must also be caught (compare_fine=True).
    ep_n["effectPositions"][0]["cell"] = [8, 67, 6]
    ep_n["effectPositions"][0]["fine"] = [272, 2160, 98]
    res_epf = sweep_mod.evaluate_locked_extra_channels(
        ep_w,
        ep_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=30,
    )
    assert res_epf["passed"] is False
    assert res_epf["firstEffectPosDivergence"]["field"] == "effectPositionsFine"

    # Disabling compare_effect_positions skips only effectPositions.
    res_ep_off = sweep_mod.evaluate_locked_extra_channels(
        ep_w,
        ep_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=30,
        compare_effect_positions=False,
    )
    assert res_ep_off["passed"] is True

    # 3. Creature body animSequences divergence inside locked prefix.
    an_w = copy.deepcopy(base_w)
    an_n = copy.deepcopy(base_n)
    an_w["animSequences"] = [{"tick": 28, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 68}]
    an_n["animSequences"] = [{"tick": 28, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 64}]
    res_an = sweep_mod.evaluate_locked_extra_channels(
        an_w,
        an_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=30,
    )
    assert res_an["passed"] is False
    assert res_an["firstAnimDivergence"]["tick"] == 28
    assert res_an["firstAnimDivergence"]["field"] == "bodyAnimSeq"
    assert res_an["firstDivergence"] == res_an["firstAnimDivergence"]

    # 4. Direct gameplay sounds2d divergence inside locked prefix.
    s2_w = copy.deepcopy(base_w)
    s2_n = copy.deepcopy(base_n)
    s2_w["sounds2d"] = [{"tick": 26, "soundId": 1044, "callerVa": "0x00496741"}]
    s2_n["sounds2d"] = []
    res_s2 = sweep_mod.evaluate_locked_extra_channels(
        s2_w,
        s2_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=30,
    )
    assert res_s2["passed"] is False
    assert res_s2["firstSound2dDivergence"]["tick"] == 26
    assert res_s2["firstSound2dDivergence"]["wine"] == [1044]
    assert res_s2["firstDivergence"] == res_s2["firstSound2dDivergence"]

    # 5. Multi-channel divergence selects earliest tick for firstDivergence while retaining per-channel entries.
    mc_w = copy.deepcopy(base_w)
    mc_n = copy.deepcopy(base_n)
    mc_w["effectPositions"] = [
        {"tick": 27, "effectType": 30, "spellId": 85, "cell": [8, 67, 6], "fine": [272, 2160, 97]}
    ]
    mc_w["animSequences"] = [{"tick": 28, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 68}]
    mc_n["animSequences"] = [{"tick": 28, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 64}]
    mc_w["sounds2d"] = [{"tick": 29, "soundId": 802, "callerVa": "0x005099c5"}]
    res_mc = sweep_mod.evaluate_locked_extra_channels(
        mc_w,
        mc_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=None,
    )
    assert res_mc["passed"] is False
    assert res_mc["firstEffectPosDivergence"]["tick"] == 27
    assert res_mc["firstAnimDivergence"]["tick"] == 28
    assert res_mc["firstSound2dDivergence"]["tick"] == 29
    assert res_mc["firstDivergence"]["tick"] == 27
    assert res_mc["firstDivergence"]["category"] == "effect_pos"

    # 6. Critical boundary: divergences at or after first_div_t (rival-AI drift tick) MUST be ignored,
    #    and divergences on save-load tick t_start MUST be ignored (delta_min_tick = t_start + 1).
    bd_w = copy.deepcopy(base_w)
    bd_n = copy.deepcopy(base_n)
    bd_w["effectPositions"] = [
        {"tick": t_start, "effectType": 30, "spellId": 85, "cell": [1, 1, 0], "fine": [32, 32, 0]},
        {"tick": 28, "effectType": 30, "spellId": 85, "cell": [8, 67, 6], "fine": [272, 2160, 97]},
    ]
    bd_w["animSequences"] = [
        {"tick": t_start, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 70},
        {"tick": 28, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 68},
    ]
    bd_n["animSequences"] = [
        {"tick": 28, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 64},
    ]
    bd_w["sounds2d"] = [
        {"tick": t_start, "soundId": 1044, "callerVa": "0x00496741"},
        {"tick": 28, "soundId": 1044, "callerVa": "0x00496741"},
        {"tick": 29, "soundId": 802, "callerVa": "0x005099c5"},
    ]
    res_bd = sweep_mod.evaluate_locked_extra_channels(
        bd_w,
        bd_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=28,
    )
    assert res_bd["checkedTicks"] == 2, f"expected 2 locked ticks [26..27], got {res_bd['checkedTicks']}"
    assert res_bd["passed"] is True, f"rival-AI drift / save-tick noise leaked into locked prefix: {res_bd}"

    # 7. Zero locked ticks (first_div_t == t_start + 1) or all channels disabled -> checkedTicks == 0, passed True.
    res_zero = sweep_mod.evaluate_locked_extra_channels(
        ep_w,
        ep_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=t_start + 1,
    )
    assert res_zero["checkedTicks"] == 0 and res_zero["passed"] is True

    res_all_off = sweep_mod.evaluate_locked_extra_channels(
        mc_w,
        mc_n,
        micro_diff=micro_mod,
        t_start=t_start,
        t_end=t_end,
        first_div_t=None,
        compare_effect_positions=False,
        compare_anim_sequences=False,
        compare_sounds_2d=False,
    )
    assert res_all_off["checkedTicks"] == 0 and res_all_off["passed"] is True


def test_cli_signature_and_leaderboard(sweep_mod) -> None:
    sig = inspect.signature(sweep_mod.process_one_region)
    for param_name in (
        "compare_effect_positions",
        "compare_anim_sequences",
        "compare_sounds_2d",
        "fail_on_extra_channels",
    ):
        assert param_name in sig.parameters, f"missing parameter {param_name}"
        assert sig.parameters[param_name].default is True, f"{param_name} should default to True"

    help_proc = subprocess.run(
        [sys.executable, "-B", str(REPO / "tools" / "verify-pe32-sim-sweep-37.py"), "--help"],
        capture_output=True,
        text=True,
        check=True,
    )
    for flag in (
        "--no-compare-effect-positions",
        "--no-compare-anim-sequences",
        "--no-compare-sounds-2d",
        "--no-fail-on-extra-channels",
    ):
        assert flag in help_proc.stdout, f"missing CLI flag {flag} in --help"

    with tempfile.TemporaryDirectory(prefix="test-sim-sweep-37-") as td:
        out_dir = Path(td)
        fake_res = {
            "region": "Celtic_R1",
            "status": "FAIL",
            "wineMaxTick": 1025,
            "segmentCount": 2,
            "exactSegments": 1,
            "aiDriftSegments": 0,
            "savLoadFailSegments": 0,
            "simFailSegments": 1,
            "cmdFailSegments": 0,
            "extraChannelFailSegments": 1,
            "failSegments": 1,
            "totalSegmentTicks": 1000,
            "totalLockedTicks": 505,
            "outputDiskMb": 1.25,
            "wineOutcome": "victory",
            "wineWallSeconds": 10.0,
            "nativeWallSeconds": 2.0,
            "segments": [
                {
                    "segment": 0,
                    "savFile": "ms_0.sav",
                    "tickStart": 25,
                    "tickEnd": 525,
                    "ticks": 500,
                    "lockedTicks": 500,
                    "status": "EXACT",
                    "firstDivergingTick": None,
                    "firstDivergence": None,
                },
                {
                    "segment": 1,
                    "savFile": "ms_10.sav",
                    "tickStart": 525,
                    "tickEnd": 1025,
                    "ticks": 500,
                    "lockedTicks": 5,
                    "status": "SIM_FAIL",
                    "firstDivergingTick": 531,
                    "firstDivergence": {
                        "tick": 531,
                        "category": "effect_pos",
                        "field": "effectPositions",
                        "wine": [[30, 85, [8, 67, 6]]],
                        "native": [[30, 85, [10, 68, 5]]],
                    },
                },
            ],
        }
        sweep_mod.write_leaderboard(out_dir, {"Celtic_R1": fake_res}, 0.0)
        summary = json.loads((out_dir / "summary.json").read_text(encoding="utf-8"))
        assert summary["extraChannelFailSegments"] == 1
        lb_md = (out_dir / "leaderboard.md").read_text(encoding="utf-8")
        assert "extra-channel fails: 1" in lb_md


def main() -> int:
    sweep_mod = load_mod("verify_sim_sweep_37", "tools/verify-pe32-sim-sweep-37.py")
    micro_mod = load_mod("verify_micro_diff", "tools/verify-pe32-micro-diff.py")
    test_evaluate_locked_extra_channels(sweep_mod, micro_mod)
    test_cli_signature_and_leaderboard(sweep_mod)
    print(
        "test-pe32-sim-sweep-37: PASS (locked-prefix effectPositions/animSequences/sounds2d, "
        "rival-AI drift isolation, per-channel toggles, CLI flags & leaderboard reporting)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
