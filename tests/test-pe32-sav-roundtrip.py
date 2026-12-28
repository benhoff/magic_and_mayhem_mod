#!/usr/bin/env python3
"""Offline unit tests for tools/verify-pe32-sav-roundtrip.py and mnm-sav-roundtrip."""
from __future__ import annotations

import json
from pathlib import Path
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO / "tools"))

import pe32_oracle_v4 as oracle_v4  # noqa: E402

rt = oracle_v4.load_tool_module("verify_pe32_sav_roundtrip", "tools/verify-pe32-sav-roundtrip.py")


def test_diff_wine_vs_wine_exact_and_mismatch() -> None:
    snap0 = {
        "tick": 100,
        "creatures": [
            {
                "slot": 0, "species": 0, "owner": 0, "hp": 200, "manaFp8": 10240,
                "fine": [320, 640, 64], "cell": [10, 20, 4], "behavior": 1, "action": 1,
                "statusMask": 0, "flying": 0, "invisibility": 0, "mitigation": 0,
                "bloodLust": 0, "stone": 0, "earthbind": 0, "pestilence": 0,
                "poison": 0, "mr": 30,
            }
        ],
    }
    base = {
        "simSnapshots": [snap0],
        "prngDraws": [
            {"tick": 100, "instance": "0x006e1ac8", "callerVa": "0x0051687a", "value": 42},
            {"tick": 100, "instance": "0x006a29d8", "callerVa": "0x00423a2b", "value": 99},
        ],
        "fowHashes": [{"tick": 100, "shroudHash": 111, "fowHash": 222}],
        "evtTransitions": [],
        "effects": [],
        "animSequences": [],
    }
    d_ok = rt.diff_wine_vs_wine_traces(base, base, tick_start=100, tick_end=100)
    assert d_ok["exact"] and d_ok["lockedTicks"] == 1 and d_ok["firstDiff"] is None, d_ok

    # Verify creature HP mismatch detection
    bad_hp = json.loads(json.dumps(base))
    bad_hp["simSnapshots"][0]["creatures"][0]["hp"] = 199
    d_hp = rt.diff_wine_vs_wine_traces(base, bad_hp, tick_start=100, tick_end=100)
    assert not d_hp["exact"] and d_hp["firstDiff"]["channel"] == "creature.hp", d_hp

    # Verify SIM PRNG mismatch detection
    bad_prng = json.loads(json.dumps(base))
    bad_prng["prngDraws"][0]["value"] = 43
    d_prng = rt.diff_wine_vs_wine_traces(base, bad_prng, tick_start=100, tick_end=100)
    assert not d_prng["exact"] and d_prng["firstDiff"]["channel"] == "sim_prng", d_prng

    # Verify Brain PRNG mismatch detection
    bad_bprng = json.loads(json.dumps(base))
    bad_bprng["prngDraws"][1]["callerVa"] = "0x0040b3fb"
    d_bprng = rt.diff_wine_vs_wine_traces(base, bad_bprng, tick_start=100, tick_end=100)
    assert not d_bprng["exact"] and d_bprng["firstDiff"]["channel"] == "brain_prng", d_bprng

    # Verify FOW hash mismatch detection
    bad_fow = json.loads(json.dumps(base))
    bad_fow["fowHashes"][0]["fowHash"] = 999
    d_fow = rt.diff_wine_vs_wine_traces(base, bad_fow, tick_start=100, tick_end=100)
    assert not d_fow["exact"] and d_fow["firstDiff"]["channel"] == "fow", d_fow


def test_offline_reencode_cli_if_built() -> None:
    try:
        rt_bin = rt.resolve_roundtrip_bin(None)
    except FileNotFoundError:
        return
    try:
        sav_in = rt.resolve_sav_path("working/sim-sweep-37/overnight-all37/Celtic_R1/saves/ms_10.sav")
    except FileNotFoundError:
        return
    with tempfile.TemporaryDirectory(prefix="mnm_sav_rt_test_") as td:
        out_sav = Path(td) / "out.sav"
        rep_path = Path(td) / "report.json"
        res = subprocess.run(
            [str(rt_bin), "--in", str(sav_in), "--out", str(out_sav), "--report", str(rep_path), "--seed", "777"],
            capture_output=True,
            text=True,
            check=True,
        )
        rep = json.loads(rep_path.read_text(encoding="utf-8"))
        assert rep["sizeMismatchSlots"] == 0, rep
        assert rep["byteMismatchSlots"] == 0, rep
        assert rep["exactMatchSlots"] == rep["totalSlots"] == 125, rep
        assert rep["worldTick"] == 541, rep
        assert out_sav.is_file() and out_sav.stat().st_size == rep["packedOutBytes"]


def main() -> int:
    test_diff_wine_vs_wine_exact_and_mismatch()
    test_offline_reencode_cli_if_built()
    print("test-pe32-sav-roundtrip: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
