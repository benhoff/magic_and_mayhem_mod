#!/usr/bin/env python3
"""Unit and integration tests for Verifier 2 (Deterministic PRNG + Command-Queue PE32 Micro-Diff)."""
from __future__ import annotations

import copy
import importlib.util
from pathlib import Path
import struct
import sys

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402


def load_mod(name: str, rel: str):
    spec = importlib.util.spec_from_file_location(name, REPO / rel)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_prng_and_cmd_binary_decoding():
    """Verify v4 decoding of PRNG_SEED (14), PRNG_DRAW (15), and CMD_INJECTED (24)."""
    buf = bytearray(b"MNMORCL1" + struct.pack("<II", 4, 32))
    buf += struct.pack("<8I", v4.REC_INIT, 0, 0xFF, 8, 0x40209CA7, 0, 0x6, 18)
    buf += struct.pack("<8I", v4.REC_PRNG_SEED, 2, 0x006E1AC8, 12345, 18, 0x004709BE, 1, 1)
    buf += struct.pack("<8I", v4.REC_PRNG_DRAW, 4, 0x006E1AC8, 0x0048EC70, 0xDEADBEEF, 1, 0, 0)
    buf += struct.pack("<8I", v4.REC_CMD_INJECTED, 4, 0 | (2 << 16), 0 | (42 << 16), 42, 0, 0, 1)

    dec = v4.decode_oracle_v4_bin(bytes(buf))
    assert len(dec["prngSeeds"]) == 1
    assert dec["prngSeeds"][0]["effectiveSeed"] == 18 and dec["prngSeeds"][0]["overridden"] is True
    assert len(dec["prngDraws"]) == 1
    assert dec["prngDraws"][0]["callerVa"] == "0x0048ec70" and dec["prngDraws"][0]["value"] == 0xDEADBEEF
    assert len(dec["commandsInjected"]) == 1
    assert dec["commandsInjected"][0]["kind"] == "move" and dec["commandsInjected"][0]["accepted"] is True


def test_exact_first_tick_first_field_divergence(micro_mod):
    """Negative controls: verify zero-tolerance localization of first tick, first actor/PRNG, first field."""
    wine = {
        "prngDraws": [
            {"seq": 1, "tick": 2, "instance": "0x006e1ac8", "callerVa": "0x0048ec70", "value": 111},
            {"seq": 2, "tick": 3, "instance": "0x006e1ac8", "callerVa": "0x0050c500", "value": 222},
        ],
        "simSnapshots": [
            {
                "tick": 1, "maxPoP": 2,
                "creatures": [
                    {"slot": 0, "species": 0, "owner": 0, "hp": 400, "manaFp8": 12800, "cell": [40, 40, 0], "onPoP": 0, "behavior": 1, "action": 0, "targetSlot": -1, "statusMask": 0, "magicResist": 25},
                ],
            },
            {
                "tick": 2, "maxPoP": 2,
                "creatures": [
                    {"slot": 0, "species": 0, "owner": 0, "hp": 400, "manaFp8": 12800, "cell": [41, 40, 0], "onPoP": 0, "behavior": 2, "action": 1, "targetSlot": -1, "statusMask": 0, "magicResist": 25},
                ],
            },
            {
                "tick": 3, "maxPoP": 2,
                "creatures": [
                    {"slot": 0, "species": 0, "owner": 0, "hp": 399, "manaFp8": 12800, "cell": [41, 40, 0], "onPoP": 0, "behavior": 2, "action": 1, "targetSlot": -1, "statusMask": 0, "magicResist": 25},
                ],
            },
        ],
    }

    # Exact match -> 0 divergences
    same = micro_mod.diff_micro_traces(wine, copy.deepcopy(wine))
    assert same["exactMatch"] is True and same["firstDivergence"] is None

    # 1 HP divergence at tick 3 (would be missed by v3's 25-HP threshold!) must be caught immediately
    hp1 = copy.deepcopy(wine)
    hp1["simSnapshots"][2]["creatures"][0]["hp"] = 400
    d1 = micro_mod.diff_micro_traces(wine, hp1)
    assert d1["exactMatch"] is False
    assert d1["firstDivergence"]["tick"] == 3
    assert d1["firstDivergence"]["field"] == "hp"
    assert d1["firstDivergence"]["wine"] == 399 and d1["firstDivergence"]["native"] == 400

    # PRNG word divergence at tick 2 must report exact tick 2 + Wine caller VA
    prng_bad = copy.deepcopy(wine)
    prng_bad["prngDraws"][0]["value"] = 999
    d2 = micro_mod.diff_micro_traces(wine, prng_bad)
    assert d2["exactMatch"] is False
    assert d2["firstPrngDivergence"]["tick"] == 2
    assert d2["firstPrngDivergence"]["wineCallerVa"] == "0x0048ec70"

    # Sub-tile fine coordinate divergence must be caught when compare_fine=True
    fine_w = copy.deepcopy(wine)
    fine_n = copy.deepcopy(wine)
    for snap in fine_w["simSnapshots"]:
        snap["creatures"][0]["fine"] = [1280, 1280, 0]
    for snap in fine_n["simSnapshots"]:
        snap["creatures"][0]["fine"] = [1280, 1280, 0]
    fine_n["simSnapshots"][1]["creatures"][0]["fine"] = [1281, 1280, 0]
    assert micro_mod.diff_micro_traces(fine_w, fine_n, compare_fine=False)["exactMatch"] is True
    d3 = micro_mod.diff_micro_traces(fine_w, fine_n, compare_fine=True)
    assert d3["exactMatch"] is False
    assert d3["firstDivergence"]["tick"] == 2 and d3["firstDivergence"]["field"] == "fine"


def test_native_micro_determinism_and_commands(micro_mod):
    """Run headless native-pe32-parity-dump --micro-diff twice on move_stop and assert byte-exact determinism."""
    sc = micro_mod.MICRO_SCENARIOS["celtic1_move_stop"]
    t1 = v4.run_native_micro_diff(
        realm=sc["realm"], region_id=sc["regionId"], seed=sc["seed"], ticks=sc["ticks"],
        script_override=sc["customScript"], command_script=sc["commands"],
    )
    t2 = v4.run_native_micro_diff(
        realm=sc["realm"], region_id=sc["regionId"], seed=sc["seed"], ticks=sc["ticks"],
        script_override=sc["customScript"], command_script=sc["commands"],
    )
    d = micro_mod.diff_micro_traces(t1, t2, max_ticks=sc["ticks"], compare_fine=True)
    assert d["exactMatch"] is True, f"Native micro-diff non-deterministic: {d['firstDivergence']}"
    assert d["ticksCompared"] == sc["ticks"]
    assert len(t1["commandsInjected"]) == 3
    assert all(c["accepted"] for c in t1["commandsInjected"])


def main():
    micro_mod = load_mod("verify_micro", "tools/verify-pe32-micro-diff.py")
    test_prng_and_cmd_binary_decoding()
    test_exact_first_tick_first_field_divergence(micro_mod)
    test_native_micro_determinism_and_commands(micro_mod)
    print("test-pe32-micro-diff: PASS (PRNG/cmd decoder, 1-HP & PRNG first-divergence controls, native determinism)")


if __name__ == "__main__":
    main()
