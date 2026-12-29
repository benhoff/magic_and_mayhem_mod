#!/usr/bin/env python3
"""Unit tests for the 5-channel MnmOracle.dll evaluator in tools/verify-pe32-quickbattle-diff.py."""
from __future__ import annotations

import copy
import importlib.util
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[1]


def load_qb_mod():
    sys.path.insert(0, str(REPO / "tools"))
    spec = importlib.util.spec_from_file_location(
        "verify_pe32_quickbattle_diff", REPO / "tools" / "verify-pe32-quickbattle-diff.py"
    )
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    sys.modules["verify_pe32_quickbattle_diff"] = mod
    spec.loader.exec_module(mod)
    return mod


def make_synthetic_qb_traces(*, wizards: int = 2, magic_items: int = 0) -> tuple[dict, dict, dict]:
    sc = {
        "region": 1,
        "wizards": wizards,
        "mana": 120,
        "health": 400,
        "pops": 4,
        "manaSprites": 5,
        "artefacts": 5,
        "controlLimit": 20,
        "magicItems": magic_items,
        "lives": 1,
        "gameTime": 45,
        "handicaps": (0, 0, 0, 0),
        "sp1": False,
        "stopTick": 5,
    }
    ing_mask = (1 << magic_items) - 1 if magic_items > 0 else 0
    tal = [3, 3, 3] if magic_items > 0 else [0, 0, 0]
    friendly_mask = sum(1 << (o * 8 + o) for o in range(wizards))
    active_mask = (1 << wizards) - 1

    base = {
        "terrainHashes": [
            {
                "tick": t,
                "terrainHash": "0x5236e3d0",
                "rawKindHash": "0x4495c5a3",
                "nonEmptyCells": 19093,
                "flaggedCells": 14807,
                "kindSum": 487739205,
                "mapDims": [80, 80, 24],
                "mutatedThisTick": 0,
            }
            for t in range(1, 6)
        ],
        "wizardStates": [
            {
                "tick": t,
                "owner": o,
                "wizSlot": o,
                "unlockedSpellCount": 9 if (magic_items > 0 and o > 0) else 0,
                "controlLimit": 20,
                "spellsHash": "0x7032f108" if (magic_items > 0 and o > 0) else "0xda0f62ef",
                "ingredientMask": ing_mask,
                "talismanCounts": list(tal),
                "hasSpellbox": bool(magic_items > 0 and o == 0),
                "talismanSlotsHash": "0xacc94f99" if (magic_items > 0 and o == 0) else "0x00000000",
                "wizardXp": 0,
                "rangedCooldownRem": 0,
                "actionCooldown": 0,
                "painCooldown": 0,
            }
            for t in range(1, 6)
            for o in range(wizards)
        ],
        "campaignStates": [
            {
                "tick": t,
                "ratingMax": 0,
                "ratingEarned": 0,
                "campaignFlagsHash": "0xf1fc1875",
                "completedRegionsHash": "0x9bcfe135",
                "worldBalance": 0,
                "regionId": 1,
                "difficulty": 0,
                "gameMode": 1,
                "activeFlagsCount": 0,
                "completedRegionsCount": 0,
                "realmCode": 2,
            }
            for t in range(1, 6)
        ],
        "diplomacyStates": [
            {
                "tick": t,
                "friendlyMask": f"0x{friendly_mask:016x}",
                "canViewMask": "0x0000000000000000",
                "allianceLockedHash": "0xdfde6ac5",
                "activeOwnersMask": active_mask,
                "friendlyDmgHash24": "0xa1d1c5",
            }
            for t in range(1, 6)
        ],
        "dangerHashes": [
            {
                "tick": t,
                "dangerHash": "0xc3bc0b25",
                "deductionHash": "0x8ba2c2c5",
                "dangerTotalsHash": "0x0b2ae445",
                "deductionTotalsHash": "0x0b2ae445",
                "regionCount": 402,
                "nonZeroDangerRegions": 0,
                "nonZeroDeductRegions": 0,
                "nonZeroBaseRegions": 0,
            }
            for t in range(1, 6)
        ],
    }
    return sc, base, copy.deepcopy(base)


def test_zero_items_and_mutations(qb) -> None:
    sc, wine, native = make_synthetic_qb_traces(wizards=3, magic_items=0)
    res = qb.evaluate_qb_oracle_channels(sc, wine, native, require_records=True)
    assert res["checked"] is True and res["diffs"] == [], res
    assert res["ticksCompared"] == {
        "terrainHash": 5,
        "wizardStateOwnersT1": 3,
        "campaignState": 5,
        "diplomacy": 5,
        "danger": 5,
    }

    # 1. terrainHash static drift on magicItems==0 must fail (hash corruption, cell drift, spell mutation),
    # while a legitimate door-open (small kind-only kindSum delta with invariant cell/flag counts) passes.
    bad = copy.deepcopy(native)
    bad["terrainHashes"][3]["terrainHash"] = "0x11111111"
    r = qb.evaluate_qb_oracle_channels(sc, wine, bad, require_records=True)
    assert any("nativeStaticDrift" in d for d in r["diffs"]), r

    bad_cells = copy.deepcopy(native)
    bad_cells["terrainHashes"][3]["terrainHash"] = "0x22222222"
    bad_cells["terrainHashes"][3]["nonEmptyCells"] += 1
    bad_cells["terrainHashes"][3]["kindSum"] += 24
    r_cells = qb.evaluate_qb_oracle_channels(sc, wine, bad_cells, require_records=True)
    assert any("nativeStaticDrift" in d for d in r_cells["diffs"]), r_cells

    bad_mut = copy.deepcopy(native)
    bad_mut["terrainHashes"][3]["mutatedThisTick"] = 16
    r_mut = qb.evaluate_qb_oracle_channels(sc, wine, bad_mut, require_records=True)
    assert any("nativeStaticDrift" in d for d in r_mut["diffs"]), r_mut

    door_open = copy.deepcopy(native)
    door_open["terrainHashes"][3]["terrainHash"] = "0x5af750eb"
    door_open["terrainHashes"][3]["kindSum"] += 24
    door_open["terrainHashes"][3]["mutatedThisTick"] = 1
    r_door = qb.evaluate_qb_oracle_channels(sc, wine, door_open, require_records=True)
    assert r_door["diffs"] == [], r_door

    # 2. wizardState talisman mismatch must fail
    bad = copy.deepcopy(native)
    bad["wizardStates"][0]["talismanCounts"] = [3, 3, 3]
    r = qb.evaluate_qb_oracle_channels(sc, wine, bad, require_records=True)
    assert any("talismanCounts" in d for d in r["diffs"]), r

    # 3. campaignState gameMode mismatch must fail
    bad = copy.deepcopy(native)
    bad["campaignStates"][0]["gameMode"] = 5
    r = qb.evaluate_qb_oracle_channels(sc, wine, bad, require_records=True)
    assert any("gameMode" in d for d in r["diffs"]), r

    # 4. diplomacyStates friendlyMask mismatch must fail
    bad = copy.deepcopy(native)
    bad["diplomacyStates"][2]["friendlyMask"] = "0x0000000000040203"
    r = qb.evaluate_qb_oracle_channels(sc, wine, bad, require_records=True)
    assert any("diplomacy@t3.friendlyMask" in d for d in r["diffs"]), r

    # 5. dangerHashes totals mismatch must fail
    bad = copy.deepcopy(native)
    bad["dangerHashes"][0]["dangerTotalsHash"] = "0xdeadbeef"
    r = qb.evaluate_qb_oracle_channels(sc, wine, bad, require_records=True)
    assert any("danger@t1.dangerTotalsHash" in d for d in r["diffs"]), r

    # 6. require_records=True fails when Wine trace lacks oracle channels
    empty_wine = {}
    r_req = qb.evaluate_qb_oracle_channels(sc, empty_wine, native, require_records=True)
    assert r_req["checked"] is True and len(r_req["diffs"]) == 5, r_req
    r_opt = qb.evaluate_qb_oracle_channels(sc, empty_wine, native, require_records=False)
    assert r_opt["checked"] is False and r_opt["diffs"] == [], r_opt


def test_with_magic_items(qb) -> None:
    sc, wine, native = make_synthetic_qb_traces(wizards=2, magic_items=15)
    # Independent R250 ingredient masks with same popcount=15 must pass!
    native["wizardStates"][0]["ingredientMask"] = ((1 << 15) - 1) << 2
    native["wizardStates"][1]["ingredientMask"] = ((1 << 15) - 1) << 2
    res = qb.evaluate_qb_oracle_channels(sc, wine, native, require_records=True)
    assert res["checked"] is True and res["diffs"] == [], res

    # Wrong ingredient count must fail
    bad = copy.deepcopy(native)
    bad["wizardStates"][1]["ingredientMask"] = (1 << 14) - 1
    r = qb.evaluate_qb_oracle_channels(sc, wine, bad, require_records=True)
    assert any("ingredientCount" in d for d in r["diffs"]), r

    # AI wizard with 0 unlocked spells when magicItems > 0 must fail
    bad2 = copy.deepcopy(native)
    bad2["wizardStates"][1]["unlockedSpellCount"] = 0
    r2 = qb.evaluate_qb_oracle_channels(sc, wine, bad2, require_records=True)
    assert any("aiUnlockedSpells" in d for d in r2["diffs"]), r2


def main() -> int:
    qb = load_qb_mod()
    test_zero_items_and_mutations(qb)
    test_with_magic_items(qb)
    print("test-pe32-quickbattle-oracle-channels: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
