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

    # 8. Wave 8: Rival-AI-wizard walk-start anticipation anim (0x005115c2, seq in 0..7)
    #    at first_div_t - 1 is excluded only when d2 is AI_DRIFT_ONLY and the actor matches
    #    the rival AI wizard diverging at first_div_t. Non-walk-start or non-rival-AI must FAIL.
    ai_w = copy.deepcopy(base_w)
    ai_n = copy.deepcopy(base_n)
    for snap in ai_w["simSnapshots"]:
        snap["creatures"] = [
            {"slot": 0, "owner": 0, "species": 0, "hp": 200},
            {"slot": 14, "owner": 2, "species": 25, "hp": 300},
        ]
        snap["wizards"] = [
            {"slot": 0, "owner": 0, "species": 0},
            {"slot": 14, "owner": 2, "species": 25},
        ]
    for snap in ai_n["simSnapshots"]:
        snap["creatures"] = [
            {"slot": 0, "owner": 0, "species": 0, "hp": 200},
            {"slot": 1, "owner": 2, "species": 25, "hp": 300},
        ]
    ai_w["animSequences"] = [
        {"tick": 29, "ownerKind": 1, "fieldOff": 176, "slot": 14, "seq": 3, "callerVa": "0x005115c2"}
    ]
    ai_n["animSequences"] = [
        {"tick": 29, "ownerKind": 1, "fieldOff": 176, "slot": 1, "seq": 48}
    ]
    d2_ai = {
        "status": "AI_DRIFT_ONLY",
        "firstDivergence": {
            "tick": 30,
            "category": "actor",
            "actor": {"owner": 2, "species": 25, "ordinal": 0, "wineSlot": 14, "nativeSlot": 1},
            "field": "action",
            "wine": 2,
            "native": 15,
        },
    }
    res_ai_ok = sweep_mod.evaluate_locked_extra_channels(
        ai_w, ai_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=30, d2=d2_ai
    )
    assert res_ai_ok["passed"] is True, f"rival AI 0x005115c2 walk-start at first_div_t-1 should pass: {res_ai_ok}"

    # Negative control A: non-0x005115c2 caller must FAIL.
    ai_bad_va = copy.deepcopy(ai_w)
    ai_bad_va["animSequences"][0]["callerVa"] = "0x0051687a"
    res_ai_bad_va = sweep_mod.evaluate_locked_extra_channels(
        ai_bad_va, ai_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=30, d2=d2_ai
    )
    assert res_ai_bad_va["passed"] is False, f"non-0x005115c2 caller must fail: {res_ai_bad_va}"

    # Negative control B: seq >= 8 (non-walk-start) must FAIL.
    ai_bad_seq = copy.deepcopy(ai_w)
    ai_bad_seq["animSequences"][0]["seq"] = 64
    res_ai_bad_seq = sweep_mod.evaluate_locked_extra_channels(
        ai_bad_seq, ai_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=30, d2=d2_ai
    )
    assert res_ai_bad_seq["passed"] is False, f"non-walk-start seq must fail: {res_ai_bad_seq}"

    # Negative control C: player wizard slot 0 must FAIL even with 0x005115c2.
    ai_bad_slot_w = copy.deepcopy(ai_w)
    ai_bad_slot_n = copy.deepcopy(ai_n)
    ai_bad_slot_w["animSequences"][0]["slot"] = 0
    ai_bad_slot_n["animSequences"][0]["slot"] = 0
    res_ai_bad_slot = sweep_mod.evaluate_locked_extra_channels(
        ai_bad_slot_w, ai_bad_slot_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=30, d2=d2_ai
    )
    assert res_ai_bad_slot["passed"] is False, f"player actor anim at first_div_t-1 must fail: {res_ai_bad_slot}"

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
        compare_fow=False,
    )
    assert res_all_off["checkedTicks"] == 0 and res_all_off["passed"] is True

    # 7b. Locked-prefix FOW shroud/visibility hash check (and boundary isolation at first_div_t).
    fw_w = copy.deepcopy(base_w)
    fw_n = copy.deepcopy(base_n)
    fw_w["fowHashes"] = [
        {"tick": 26, "shroudHash": "0x11111111", "fowHash": "0x22222222", "shroudExplored": 100, "fowLit": 120, "fowSubTick": 1, "localPlayer": 0, "visByOwner": [1, 0, 0, 0, 0, 0, 0, 0]},
        {"tick": 28, "shroudHash": "0x33333333", "fowHash": "0x44444444", "shroudExplored": 110, "fowLit": 130, "fowSubTick": 3, "localPlayer": 0, "visByOwner": [1, 0, 0, 0, 0, 0, 0, 0]},
    ]
    fw_n["fowHashes"] = copy.deepcopy(fw_w["fowHashes"])
    fw_n["fowHashes"][1]["shroudHash"] = "0xdeadbeef"
    # Divergence at tick 28 == first_div_t must be ignored; divergence at tick 26 inside locked prefix must fail.
    res_fw_bd = sweep_mod.evaluate_locked_extra_channels(
        fw_w, fw_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28,
    )
    assert res_fw_bd["passed"] is True and res_fw_bd["firstFowDivergence"] is None
    fw_n["fowHashes"][0]["shroudHash"] = "0xbadf0001"
    res_fw_fail = sweep_mod.evaluate_locked_extra_channels(
        fw_w, fw_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28,
    )
    assert res_fw_fail["passed"] is False and res_fw_fail["firstFowDivergence"]["tick"] == 26
    assert sweep_mod.evaluate_locked_extra_channels(
        fw_w, fw_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28, compare_fow=False,
    )["passed"] is True

    # 7c. Locked-prefix 5 new MnmOracle.dll channels (terrainHash, wizardState/campaignState, diplomacy, danger).
    oc_w = copy.deepcopy(base_w)
    oc_w["terrainHashes"] = [
        {"tick": t, "terrainHash": "0x11223344", "nonEmptyCells": 500, "flaggedCells": 12, "kindSum": 12345, "mapDims": [64, 64, 16]}
        for t in range(t_start, t_end + 1)
    ]
    oc_w["wizardStates"] = [
        {"tick": t, "owner": 0, "wizSlot": 0, "unlockedSpellCount": 3, "controlLimit": 25, "spellsHash": "0x1178af75", "ingredientMask": 26, "talismanCounts": [1, 1, 1], "hasSpellbox": False, "talismanSlotsHash": "0x00000000", "wizardXp": 0, "rangedCooldownRem": 0, "actionCooldown": 0, "painCooldown": 0}
        for t in range(t_start, t_end + 1)
    ]
    oc_w["campaignStates"] = [
        {"tick": t, "ratingMax": 0, "ratingEarned": 0, "campaignFlagsHash": "0xabcdef01", "completedRegionsHash": "0xabcdef02", "worldBalance": 0, "regionId": 1, "difficulty": 1, "gameMode": 5, "activeFlagsCount": 0, "completedRegionsCount": 0, "realmCode": 0}
        for t in range(t_start, t_end + 1)
    ]
    oc_w["diplomacyStates"] = [
        {"tick": t, "friendlyMask": "0x0102040810204080", "canViewMask": "0x0102040810204080", "allianceLockedHash": "0xdeadbeef", "friendlyDmgHash24": "0x00123456"}
        for t in range(t_start, t_end + 1)
    ]
    oc_w["dangerHashes"] = [
        {"tick": t, "regionCount": 32, "dangerHash": "0xfeedface", "deductionHash": "0x0badc0de", "dangerTotalsHash": "0x12345678", "deductionTotalsHash": "0x87654321"}
        for t in range(t_start, t_end + 1)
    ]
    oc_n = copy.deepcopy(oc_w)

    # Exact match across locked prefix [26..27] (first_div_t=28) with boundary mutations at t_start=25 & t=28 ignored!
    oc_n["terrainHashes"][0]["terrainHash"] = "0xbad00025"  # t_start ignored
    oc_n["terrainHashes"][3]["terrainHash"] = "0xbad00028"  # t==first_div_t ignored
    oc_n["wizardStates"][3]["controlLimit"] = 99
    oc_n["diplomacyStates"][3]["friendlyMask"] = "0xffffffffffffffff"
    oc_n["dangerHashes"][3]["dangerHash"] = "0x99999999"
    res_oc_ok = sweep_mod.evaluate_locked_extra_channels(
        oc_w, oc_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28,
        compare_terrain_hash=True, compare_wizard_state=True, compare_diplomacy_danger=True,
        require_oracle_records=True,
    )
    assert res_oc_ok["passed"] is True, f"expected pass on locked prefix [26..27], got {res_oc_ok}"
    assert res_oc_ok["terrainHashTicksCompared"] == 2
    assert res_oc_ok["wizardStateTicksCompared"] == 2
    assert res_oc_ok["diplomacyTicksCompared"] == 2
    assert res_oc_ok["dangerTicksCompared"] == 2

    # 1-field mutations inside [26..27] must each fail and report per-channel divergence!
    for key, idx, fld, val, res_key in (
        ("terrainHashes", 1, "terrainHash", "0xdead0026", "firstTerrainHashDivergence"),
        ("wizardStates", 2, "controlLimit", 8, "firstWizardStateDivergence"),
        ("campaignStates", 2, "worldBalance", 20, "firstWizardStateDivergence"),
        ("diplomacyStates", 1, "friendlyMask", "0x0000000000000000", "firstDiplomacyDivergence"),
        ("dangerHashes", 2, "dangerHash", "0x00000001", "firstDangerDivergence"),
    ):
        bad_oc = copy.deepcopy(oc_n)
        bad_oc[key][idx][fld] = val
        r_bad = sweep_mod.evaluate_locked_extra_channels(
            oc_w, bad_oc, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28,
            compare_terrain_hash=True, compare_wizard_state=True, compare_diplomacy_danger=True,
            require_oracle_records=True,
        )
        assert r_bad["passed"] is False, f"{key}.{fld} mutation should fail"
        assert r_bad[res_key] is not None and r_bad[res_key]["tick"] == t_start + idx, r_bad
        assert r_bad["firstDivergence"] == r_bad[res_key]

    # Missing oracle records: fail closed when require_oracle_records=True, pass when False (pre-v4 compat).
    empty_oc = copy.deepcopy(base_w)
    r_miss_req = sweep_mod.evaluate_locked_extra_channels(
        empty_oc, oc_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28,
        compare_terrain_hash=True, compare_wizard_state=True, compare_diplomacy_danger=True,
        require_oracle_records=True,
    )
    assert r_miss_req["passed"] is False
    assert r_miss_req["firstTerrainHashDivergence"]["field"] == "missingRecords"
    assert r_miss_req["firstWizardStateDivergence"]["field"] == "missingRecords"
    assert r_miss_req["firstDiplomacyDivergence"]["field"] == "missingRecords"
    assert r_miss_req["firstDangerDivergence"]["field"] == "missingRecords"
    r_miss_compat = sweep_mod.evaluate_locked_extra_channels(
        empty_oc, oc_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28,
        compare_terrain_hash=True, compare_wizard_state=True, compare_diplomacy_danger=True,
        require_oracle_records=False,
    )
    assert r_miss_compat["passed"] is True

    # 7d. Locked-prefix 6 new simulation channels (37..42: magicMist, popTimers, effectPool, doorTrapPortal, orderRoute, ownerBrain).
    sc_w = copy.deepcopy(base_w)
    sc_w["magicMistHashes"] = [
        {"tick": t, "geomHash": "0x29f409b4", "fullHash": "0xca032342", "activeCols": 1,
         "ttlSum": 600, "activeFlag": True, "phase": t & 1, "reportedActive": 1, "cellCount": 6400}
        for t in range(t_start, t_end + 1)
    ]
    sc_w["popTimersHashes"] = [
        {"tick": t, "timersHash": "0x80404384", "holdersHash": "0x20bf4089", "nextManaSpriteTick": 5000,
         "activeManaSprites": 0, "anchorCount": 0, "seenCount": 1, "scanCursor": 1, "maxManaSprites": 0,
         "manaSpriteRegenRate": 5000}
        for t in range(t_start, t_end + 1)
    ]
    sc_w["effectPoolHashes"] = [
        {"tick": t, "allHash": "0x11112222", "typeHistHash": "0x33334444", "coreHash": "0x55556666",
         "allCount": 1, "coreCount": 1, "distinctTypes": 1, "effectHighWater": 10, "fireCount": 0,
         "projectileCount": 1}
        for t in range(t_start, t_end + 1)
    ]
    sc_w["doorTrapPortalStates"] = [
        {"tick": t, "doorsHash": "0xaaaa1111", "trapsHash": "0xbbbb2222", "portalsHash": "0x00000000",
         "unlockedDoorCells": 4, "lockedDoorCells": 2, "trapTotal": 1, "trapActive": 0,
         "trapCompleted": 0, "openPortals": 0, "portalActiveFlag": False, "portalAuxCount": 0}
        for t in range(t_start, t_end + 1)
    ]
    sc_w["orderRouteHashes"] = [
        {"tick": t, "facingHash": "0xdead0001", "routeHash": "0xdead0002", "orderHash": "0xdead0003",
         "livingCount": 2, "routingCount": 1, "movingCount": 1, "orderedCreatures": 1, "totalOrders": 1,
         "followingCount": 0}
        for t in range(t_start, t_end + 1)
    ]
    sc_w["ownerBrainHashes"] = [
        {"tick": t, "brainId": b, "lockstepAvailable": True, "phase": 0, "clock": t,
         "tasksHash": "0x235cfb28", "kindHistHash": "0xc86f3ce4", "sourceCount": 1,
         "activeTaskCount": 1, "pendingRootsCount": 0, "execPendingCount": 0,
         "specialQueues": [0, 0, 0], "nextSerialMod256": 1}
        for t in range(t_start, t_end + 1)
        for b in (0, 1)
    ]
    sc_n = copy.deepcopy(sc_w)
    # Boundary mutations at t_start=25 and t==first_div_t=28 must be ignored!
    sc_n["magicMistHashes"][0]["geomHash"] = "0xbad00025"
    sc_n["magicMistHashes"][3]["geomHash"] = "0xbad00028"
    sc_n["popTimersHashes"][3]["timersHash"] = "0xbad00028"
    sc_n["effectPoolHashes"][3]["coreHash"] = "0xbad00028"
    sc_n["doorTrapPortalStates"][3]["doorsHash"] = "0xbad00028"
    sc_n["orderRouteHashes"][3]["facingHash"] = "0xbad00028"
    sc_n["ownerBrainHashes"][6]["tasksHash"] = "0xbad00028"

    sim_kw = dict(
        compare_magic_mist=True, compare_pop_timers=True, compare_effect_pool=True,
        compare_door_trap_portal=True, compare_order_route=True, compare_owner_brain=True,
        require_oracle_records=True,
    )
    res_sc_ok = sweep_mod.evaluate_locked_extra_channels(
        sc_w, sc_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28, **sim_kw
    )
    assert res_sc_ok["passed"] is True, f"expected pass on locked prefix [26..27], got {res_sc_ok}"
    for ck in ("magicMistTicksCompared", "popTimersTicksCompared", "effectPoolTicksCompared",
               "doorTrapPortalTicksCompared", "orderRouteTicksCompared", "ownerBrainTicksCompared"):
        assert res_sc_ok[ck] == 2, (ck, res_sc_ok[ck])

    # 1-field mutations inside [26..27] must each fail and report per-channel divergence!
    for key, idx, fld, val, res_key, exp_tick in (
        ("magicMistHashes", 1, "geomHash", "0xdead0026", "firstMagicMistDivergence", 26),
        ("popTimersHashes", 2, "timersHash", "0xdead0027", "firstPopTimersDivergence", 27),
        ("effectPoolHashes", 1, "coreHash", "0xdead0026", "firstEffectPoolDivergence", 26),
        ("doorTrapPortalStates", 2, "doorsHash", "0xdead0027", "firstDoorTrapPortalDivergence", 27),
        ("orderRouteHashes", 1, "facingHash", "0xdead0026", "firstOrderRouteDivergence", 26),
        ("ownerBrainHashes", 5, "tasksHash", "0xdead0027", "firstOwnerBrainDivergence", 27),
    ):
        bad_sc = copy.deepcopy(sc_n)
        bad_sc[key][idx][fld] = val
        r_bad = sweep_mod.evaluate_locked_extra_channels(
            sc_w, bad_sc, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28, **sim_kw
        )
        assert r_bad["passed"] is False, f"{key}.{fld} mutation should fail"
        assert r_bad[res_key] is not None and r_bad[res_key]["tick"] == exp_tick, r_bad
        assert r_bad["firstDivergence"] == r_bad[res_key]

    # Missing sim records: fail closed when require_oracle_records=True, pass when False
    r_sc_miss = sweep_mod.evaluate_locked_extra_channels(
        empty_oc, sc_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28, **sim_kw
    )
    assert r_sc_miss["passed"] is False
    for rk in ("firstMagicMistDivergence", "firstPopTimersDivergence", "firstEffectPoolDivergence",
               "firstDoorTrapPortalDivergence", "firstOrderRouteDivergence", "firstOwnerBrainDivergence"):
        assert r_sc_miss[rk]["field"] == "missingRecords", (rk, r_sc_miss[rk])
    r_sc_compat = sweep_mod.evaluate_locked_extra_channels(
        empty_oc, sc_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end, first_div_t=28,
        compare_magic_mist=True, compare_pop_timers=True, compare_effect_pool=True,
        compare_door_trap_portal=True, compare_order_route=True, compare_owner_brain=True,
        require_oracle_records=False,
    )
    assert r_sc_compat["passed"] is True

    # 8. OwnerBrain AI PRNG (0x006a29d8 <-> native stream="brain") diagnostic evaluation.
    br_w = copy.deepcopy(base_w)
    br_n = copy.deepcopy(base_n)
    br_w["prngDraws"] = [
        {"seq": 1, "tick": t_start, "instance": "0x006a29d8", "callerVa": "0x004166ec", "value": 111},  # save tick ignored
        {"seq": 2, "tick": 26, "instance": "0x006a29d8", "callerVa": "0x0042888a", "value": 222},
    ]
    br_n["prngDraws"] = [
        {"seq": 1, "tick": 26, "stream": "brain", "value": 222},
    ]
    res_br_ok = sweep_mod.evaluate_brain_prng(
        br_w, br_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end
    )
    assert res_br_ok["passed"] is True
    assert res_br_ok["wineBrainPrngDraws"] == 1 and res_br_ok["nativeBrainPrngDraws"] == 1
    assert res_br_ok["firstBrainPrngDivergence"] is None

    br_n["prngDraws"][0]["value"] = 999
    res_br_val = sweep_mod.evaluate_brain_prng(
        br_w, br_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end
    )
    assert res_br_val["passed"] is False
    assert res_br_val["firstBrainPrngDivergence"]["tick"] == 26
    assert res_br_val["firstBrainPrngDivergence"]["wineCallerVa"] == "0x0042888a"
    assert "@0x0042888a" in sweep_mod.summarize_div(res_br_val["firstBrainPrngDivergence"])

    br_n["prngDraws"] = []
    res_br_cnt = sweep_mod.evaluate_brain_prng(
        br_w, br_n, micro_diff=micro_mod, t_start=t_start, t_end=t_end
    )
    assert res_br_cnt["passed"] is False
    assert res_br_cnt["firstBrainPrngDivergence"]["field"] == "drawCount"
    assert res_br_cnt["firstBrainPrngDivergence"]["wineCallers"] == ["0x0042888a"]


def test_cli_signature_and_leaderboard(sweep_mod) -> None:
    sig = inspect.signature(sweep_mod.process_one_region)
    for param_name, expected_default in (
        ("compare_effect_positions", True),
        ("compare_anim_sequences", True),
        ("compare_sounds_2d", True),
        ("compare_fow", True),
        ("compare_terrain_hash", False),
        ("compare_wizard_state", False),
        ("compare_diplomacy_danger", False),
        ("compare_magic_mist", False),
        ("compare_pop_timers", False),
        ("compare_effect_pool", False),
        ("compare_door_trap_portal", False),
        ("compare_order_route", False),
        ("compare_owner_brain", False),
        ("require_oracle_records", False),
        ("fail_on_extra_channels", True),
        ("compare_brain_prng", True),
        ("fail_on_brain_prng", False),
    ):
        assert param_name in sig.parameters, f"missing parameter {param_name}"
        assert sig.parameters[param_name].default is expected_default, (
            f"{param_name} should default to {expected_default}"
        )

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
        "--no-compare-fow",
        "--compare-terrain-hash",
        "--compare-wizard-state",
        "--compare-diplomacy-danger",
        "--compare-oracle-channels",
        "--compare-magic-mist",
        "--compare-pop-timers",
        "--compare-effect-pool",
        "--compare-door-trap-portal",
        "--compare-order-route",
        "--compare-owner-brain",
        "--compare-sim-channels",
        "--require-oracle-records",
        "--no-fail-on-extra-channels",
        "--no-compare-brain-prng",
        "--fail-on-brain-prng",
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
            "terrainHashFailSegments": 1,
            "wizardStateFailSegments": 0,
            "diplomacyFailSegments": 1,
            "dangerFailSegments": 0,
            "magicMistFailSegments": 1,
            "popTimersFailSegments": 0,
            "effectPoolFailSegments": 1,
            "doorTrapPortalFailSegments": 0,
            "orderRouteFailSegments": 0,
            "ownerBrainFailSegments": 1,
            "brainPrngDivergentSegments": 1,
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
                    "firstBrainPrngDivergence": {
                        "tick": 526,
                        "category": "brain_prng",
                        "field": "drawCount",
                        "wine": 3,
                        "native": 0,
                        "wineCallers": ["0x0042888a"],
                    },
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
        assert summary["terrainHashFailSegments"] == 1
        assert summary["wizardStateFailSegments"] == 0
        assert summary["diplomacyFailSegments"] == 1
        assert summary["dangerFailSegments"] == 0
        assert summary["magicMistFailSegments"] == 1
        assert summary["effectPoolFailSegments"] == 1
        assert summary["ownerBrainFailSegments"] == 1
        assert summary["brainPrngDivergentSegments"] == 1
        assert summary["topBrainPrngCallers"] == [{"callerVa": "0x0042888a", "segments": 1}]
        lb_md = (out_dir / "leaderboard.md").read_text(encoding="utf-8")
        assert "extra-channel fails: 1" in lb_md
        assert "oracle-5ch fails: th=1/ws=0/dip=1/dng=0" in lb_md
        assert "sim-6ch fails: mm=1/pop=0/ep=1/dtp=0/ord=0/ob=1" in lb_md
        assert "brain-PRNG divs: 1" in lb_md


def test_grade_segment_command_acceptance(sweep_mod) -> None:
    snap_t101 = {
        "tick": 101,
        "creatures": [
            {"slot": 0, "owner": 1, "species": 0, "hp": 400},
            {"slot": 13, "owner": 1, "species": 3, "hp": 80},
            {"slot": 14, "owner": 1, "species": 3, "hp": 0},   # dead player corpse
            {"slot": 27, "owner": 2, "species": 5, "hp": 60},  # alive enemy actor
            {"slot": 30, "owner": 2, "species": 5, "hp": 0},   # dead enemy corpse
        ],
    }

    def run_case(wc: dict, nc: dict) -> dict:
        wine_trace = {"simSnapshots": [snap_t101], "commandsInjected": [wc]}
        native_trace = {"simSnapshots": [snap_t101], "commandsInjected": [nc]}
        return sweep_mod.grade_segment_command_acceptance(
            wine_trace, native_trace, 100, 110, {}
        )

    # 1. Stale attack on dead corpse target a1 (hp == 0) or absent target -> skipped (PASS).
    r_dead_t = run_case(
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 30, "accepted": True},
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 30, "accepted": False, "error": None},
    )
    assert r_dead_t["status"] == "PASS", f"dead target attack should pass: {r_dead_t}"

    r_missing_t = run_case(
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 99, "accepted": True},
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 99, "accepted": False, "error": None},
    )
    assert r_missing_t["status"] == "PASS", f"absent target attack should pass: {r_missing_t}"

    # 2. Stale command on dead corpse attacker a0 (hp == 0) -> skipped (PASS),
    #    including when native rejects with "native command refers to a dormant summon slot".
    r_dead_a = run_case(
        {"index": 1, "tick": 100, "kind": "move", "a0": 14, "accepted": True},
        {"index": 1, "tick": 100, "kind": "move", "a0": 14, "accepted": False, "error": None},
    )
    assert r_dead_a["status"] == "PASS", f"dead attacker move should pass: {r_dead_a}"

    r_dead_dormant = run_case(
        {"index": 1, "tick": 100, "kind": "attack", "a0": 14, "a1": 27, "accepted": True},
        {"index": 1, "tick": 100, "kind": "attack", "a0": 14, "a1": 27, "accepted": False, "error": "native command refers to a dormant summon slot"},
    )
    assert r_dead_dormant["status"] == "PASS", f"dead corpse dormant-slot attack should pass: {r_dead_dormant}"

    r_dead_target_dormant = run_case(
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 30, "accepted": True},
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 30, "accepted": False, "error": "native command refers to a dormant summon slot"},
    )
    assert r_dead_target_dormant["status"] == "PASS", f"dead target dormant-slot attack should pass: {r_dead_target_dormant}"

    # 3. Non-local-player actor (owner 2 vs wizard slot 0 owner 1) -> skipped (PASS).
    r_non_player = run_case(
        {"index": 1, "tick": 100, "kind": "attack", "a0": 27, "a1": 13, "accepted": True},
        {"index": 1, "tick": 100, "kind": "attack", "a0": 27, "a1": 13, "accepted": False, "error": "battle actor is not under player control"},
    )
    assert r_non_player["status"] == "PASS", f"non-player actor attack should pass: {r_non_player}"

    # 4. Negative controls: alive player actor + alive target MUST FAIL.
    r_real_fail = run_case(
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 27, "accepted": True},
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 27, "accepted": False, "error": None},
    )
    assert r_real_fail["status"] == "FAIL", f"genuine alive-target rejection must fail: {r_real_fail}"

    r_real_owner_fail = run_case(
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 27, "accepted": True},
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 27, "accepted": False, "error": "battle actor is not under player control"},
    )
    assert r_real_owner_fail["status"] == "FAIL", f"player actor rejected as non-player must fail: {r_real_owner_fail}"

    r_real_dormant_fail = run_case(
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 27, "accepted": True},
        {"index": 1, "tick": 100, "kind": "attack", "a0": 13, "a1": 27, "accepted": False, "error": "native command refers to a dormant summon slot"},
    )
    assert r_real_dormant_fail["status"] == "FAIL", f"alive actor/target rejected as dormant must fail: {r_real_dormant_fail}"


def test_classify_species0_rival_wizard_drift() -> None:
    tc_mod = load_mod("verify_triple_check_37", "tools/verify-pe32-triple-check-37.py")
    # Species-0 allied/rival AI wizard (e.g. Lucan/Ariadne, owner=2 != localPlayer=1)
    # whose brain PRNG diverges must be classified as AI_DRIFT_ONLY, not SIM_FAIL.
    wine_trace = {
        "fowHashes": [{"tick": 500, "localPlayer": 1}],
        "simSnapshots": [
            {
                "tick": 500,
                "wizards": [
                    {"owner": 1, "species": 0},
                    {"owner": 2, "species": 0},
                ],
                "creatures": [],
            },
            {
                "tick": 505,
                "wizards": [
                    {"owner": 1, "species": 0},
                    {"owner": 2, "species": 0},
                ],
                "creatures": [],
            },
        ],
        "prngDraws": [
            {"tick": 502, "instance": "0x006a29d8", "callerVa": "0x00423a2b", "value": 123},
        ],
    }
    fd_rival = {
        "tick": 505,
        "category": "actor",
        "field": "behavior",
        "actor": {"owner": 2, "species": 0, "wineSlot": 5, "nativeSlot": 5},
        "wine": 2,
        "native": 1,
    }
    diff_rival = {
        "exactMatch": False,
        "firstDivergence": fd_rival,
        "sampleDivergences": [fd_rival],
        "winePrngDrawsTotal": 1,
        "nativePrngDrawsTotal": 1,
    }
    cls_rival = tc_mod.classify_sim_prng_diff(wine_trace, diff_rival, 500, 10)
    assert cls_rival["status"] == "AI_DRIFT_ONLY", (
        f"expected AI_DRIFT_ONLY for species-0 non-local wizard, got {cls_rival}"
    )

    # Local player wizard (owner == localPlayer == 1, species == 0) must still be FAIL.
    fd_local = {
        "tick": 505,
        "category": "actor",
        "field": "behavior",
        "actor": {"owner": 1, "species": 0, "wineSlot": 0, "nativeSlot": 0},
        "wine": 2,
        "native": 1,
    }
    diff_local = {
        "exactMatch": False,
        "firstDivergence": fd_local,
        "sampleDivergences": [fd_local],
        "winePrngDrawsTotal": 1,
        "nativePrngDrawsTotal": 1,
    }
    cls_local = tc_mod.classify_sim_prng_diff(wine_trace, diff_local, 500, 10)
    assert cls_local["status"] == "FAIL", (
        f"local player wizard drift must remain FAIL, got {cls_local}"
    )


def test_mission_milestone_history_window_carryover(micro_mod) -> None:
    import struct

    oracle_v4 = load_mod("pe32_oracle_v4_test", "tools/pe32_oracle_v4.py")
    # Build a synthetic MNMORCL1 v4 binary with:
    #   - pre-window milestone at t=540 (totalExperience=10)
    #   - in-window world tick at t=1025 and t=1525
    #   - in-window milestone at t=1525 (totalExperience=20)
    with tempfile.TemporaryDirectory() as td:
        raw_path = Path(td) / "oracle.bin"
        hdr = b"MNMORCL1" + struct.pack("<II", 4, 32)
        recs = [
            # REC_WORLD_TICK (1) at t=540
            struct.pack("<8I", oracle_v4.REC_WORLD_TICK, 540, 1, 0, 0, 0, 0, 0),
            # REC_MISSION_MILESTONE (14) at t=540: b = totalExperience = 10
            struct.pack("<8I", oracle_v4.REC_MISSION_MILESTONE, 540, 0, 10, 1, 0, 0, 0),
            # REC_WORLD_TICK (1) at t=1025
            struct.pack("<8I", oracle_v4.REC_WORLD_TICK, 1025, 2, 0, 0, 0, 0, 0),
            # REC_WORLD_TICK (1) at t=1525
            struct.pack("<8I", oracle_v4.REC_WORLD_TICK, 1525, 3, 0, 0, 0, 0, 0),
            # REC_MISSION_MILESTONE (14) at t=1525: b = totalExperience = 20
            struct.pack("<8I", oracle_v4.REC_MISSION_MILESTONE, 1525, 0, 20, 2, 0, 0, 0),
        ]
        raw_path.write_bytes(hdr + b"".join(recs))

        scan = oracle_v4.scan_oracle_v4_file(raw_path)
        assert len(scan["missionMilestoneHistory"]) == 2, (
            f"expected 2 milestones in scan history, got {scan['missionMilestoneHistory']}"
        )
        win = oracle_v4.decode_oracle_v4_window(
            raw_path,
            min_tick=1025,
            max_tick=1525,
            tick_index=scan["tickIndex"],
            mission_milestone_history=scan["missionMilestoneHistory"],
        )
        ms = win["missionMilestones"]
        assert len(ms) == 2 and ms[0]["tick"] == 540 and ms[0]["totalExperience"] == 10, (
            f"expected pre-window milestone (t=540, xp=10) carried into window, got {ms}"
        )
        assert ms[1]["tick"] == 1525 and ms[1]["totalExperience"] == 20, (
            f"expected in-window milestone (t=1525, xp=20), got {ms}"
        )

        # Verify diff_micro_traces subtracts carried pre-window XP (20 - 10 == 10).
        native_trace = {
            "simSnapshots": [{"tick": 1025, "creatures": []}, {"tick": 1525, "creatures": []}],
            "prngDraws": [],
            "missionMilestones": [{"tick": 1525, "totalExperience": 10}],
            "totalExperience": 10,
            "evtTransitions": [],
        }
        win["simSnapshots"] = [{"tick": 1025, "creatures": []}, {"tick": 1525, "creatures": []}]
        diff = micro_mod.diff_micro_traces(
            win, native_trace, max_ticks=1525, min_tick=1025, delta_min_tick=1026
        )
        assert diff["exactMatch"] is True, (
            f"expected exact XP delta match (20 - 10 == 10), got {diff['firstDivergence']}"
        )


def test_classify_symmetric_route_budget_contention() -> None:
    triple_mod = load_mod("verify_triple_check_37_rb", "tools/verify-pe32-triple-check-37.py")
    wine_trace = {
        "fowHashes": [{"tick": 60, "localPlayer": 1}],
        "simSnapshots": [
            {
                "tick": 61,
                "wizards": [
                    {"owner": 1, "species": 0},
                    {"owner": 2, "species": 25},
                    {"owner": 3, "species": 24},
                ],
            }
        ],
        "prngDraws": [
            {"tick": 61, "instance": "0x006a29d8", "callerVa": "0x0040b3fb", "value": 1}
        ],
    }
    # Native rival AI exhausts route budget (native=15), causing neutral owner=0
    # (not local player owner=1) to yield in native=15 vs wine=2 -> AI_DRIFT_ONLY.
    diff_native_rb = {
        "exactMatch": False,
        "winePrngDrawsTotal": 0,
        "nativePrngDrawsTotal": 0,
        "totalDivergences": 2,
        "firstDivergence": {
            "tick": 61,
            "category": "actor",
            "actor": {"owner": 0, "species": 10, "ordinal": 50, "wineSlot": 59, "nativeSlot": 62},
            "field": "action",
            "wine": 2,
            "native": 15,
        },
        "sampleDivergences": [
            {
                "tick": 61,
                "category": "actor",
                "actor": {"owner": 0, "species": 10, "ordinal": 50, "wineSlot": 59, "nativeSlot": 62},
                "field": "action",
                "wine": 2,
                "native": 15,
            },
            {
                "tick": 61,
                "category": "actor",
                "actor": {"owner": 2, "species": 10, "ordinal": 0, "wineSlot": 41, "nativeSlot": 44},
                "field": "action",
                "wine": 1,
                "native": 15,
            },
        ],
    }
    res_ok = triple_mod.classify_sim_prng_diff(wine_trace, diff_native_rb, base_tick=60, max_ticks=500)
    assert res_ok["status"] == "AI_DRIFT_ONLY", f"expected AI_DRIFT_ONLY for symmetric route-budget contention, got {res_ok}"

    # Negative control: human player actor (owner=1) yielding in action=15 must still FAIL.
    diff_player = copy.deepcopy(diff_native_rb)
    diff_player["firstDivergence"]["actor"]["owner"] = 1
    diff_player["sampleDivergences"][0]["actor"]["owner"] = 1
    res_player = triple_mod.classify_sim_prng_diff(wine_trace, diff_player, base_tick=60, max_ticks=500)
    assert res_player["status"] == "FAIL", f"player actor route-budget divergence must FAIL, got {res_player}"

    # Negative control: direction mismatch (rival AI wine=15, neutral native=15) must FAIL.
    diff_mismatch = copy.deepcopy(diff_native_rb)
    diff_mismatch["sampleDivergences"][1]["wine"] = 15
    diff_mismatch["sampleDivergences"][1]["native"] = 2
    res_mismatch = triple_mod.classify_sim_prng_diff(wine_trace, diff_mismatch, base_tick=60, max_ticks=500)
    assert res_mismatch["status"] == "FAIL", f"opposite-direction route-budget divergence must FAIL, got {res_mismatch}"


def test_classify_seg_gt0_unserialized_and_rival_ai_rules(sweep_mod, micro_mod) -> None:
    triple_mod = load_mod("verify_triple_check_37_gt0", "tools/verify-pe32-triple-check-37.py")
    # 1. Continuous-segment (seg > 0) Creature::Save unserialized +0x6b0 (recent6b0):
    #    passes ONLY when continuous_sav_reanchor=True and 0x0050c5fc ran with wine.hp < native.hp.
    w_6b0 = {
        "fowHashes": [{"tick": 1025, "localPlayer": 1}],
        "simSnapshots": [{"tick": 1025, "wizards": [{"owner": 1, "species": 0}], "creatures": []}],
        "prngDraws": [{"tick": 1040, "instance": "0x006e1ac8", "callerVa": "0x0050c5fc", "value": 42}],
    }
    fd_6b0 = {
        "tick": 1040,
        "category": "actor",
        "actor": {"owner": 1, "species": 0, "wineSlot": 0, "nativeSlot": 0},
        "field": "hp",
        "wine": 164,
        "native": 169,
    }
    diff_6b0 = {
        "exactMatch": False,
        "firstDivergence": fd_6b0,
        "sampleDivergences": [fd_6b0],
        "winePrngDrawsTotal": 1,
        "nativePrngDrawsTotal": 1,
    }
    assert triple_mod.classify_sim_prng_diff(w_6b0, diff_6b0, 1025, 500, continuous_sav_reanchor=False)["status"] == "FAIL"
    assert triple_mod.classify_sim_prng_diff(w_6b0, diff_6b0, 1025, 500, continuous_sav_reanchor=True)["status"] == "AI_DRIFT_ONLY"
    # Negative control: wine.hp > native.hp must NOT match recent6b0.
    diff_6b0_rev = copy.deepcopy(diff_6b0)
    diff_6b0_rev["firstDivergence"]["wine"] = 175
    diff_6b0_rev["sampleDivergences"][0]["wine"] = 175
    assert triple_mod.classify_sim_prng_diff(w_6b0, diff_6b0_rev, 1025, 500, continuous_sav_reanchor=True)["status"] == "FAIL"

    # 2. Continuous-segment Anim::Save unserialized elapsed (+0x10) on ET 38 eatFood:
    w_eat = {
        "fowHashes": [{"tick": 2527, "localPlayer": 1}],
        "simSnapshots": [{"tick": 2527, "wizards": [{"owner": 1, "species": 0}], "creatures": []}],
        "prngDraws": [],
        "sounds3d": [{"tick": 2531, "soundId": 1027, "callerVa": "0x00498367"}],
    }
    fd_eat = {
        "tick": 2531,
        "category": "actor",
        "actor": {"owner": 4, "species": 25, "wineSlot": 14, "nativeSlot": 2},
        "field": "hp",
        "wine": 620,
        "native": 610,
    }
    diff_eat = {
        "exactMatch": False,
        "firstDivergence": fd_eat,
        "sampleDivergences": [fd_eat],
        "winePrngDrawsTotal": 0,
        "nativePrngDrawsTotal": 0,
    }
    assert triple_mod.classify_sim_prng_diff(w_eat, diff_eat, 2527, 500, continuous_sav_reanchor=False)["status"] == "FAIL"
    assert triple_mod.classify_sim_prng_diff(w_eat, diff_eat, 2527, 500, continuous_sav_reanchor=True)["status"] == "AI_DRIFT_ONLY"

    # 3. Symmetric native_trace non-player idle/stop PRNG (N = W + 2 under CBrain 0x0042888a):
    w_cb = {
        "fowHashes": [{"tick": 2025, "localPlayer": 1}],
        "simSnapshots": [{"tick": 2055, "wizards": [{"owner": 1, "species": 0}, {"owner": 2, "species": 24}], "creatures": []}],
        "prngDraws": [{"tick": 2026, "instance": "0x006a29d8", "callerVa": "0x0042888a", "value": 7}],
        "animSequences": [],
    }
    n_cb = {
        "simSnapshots": [{"tick": 2055, "creatures": [{"slot": 1, "pe32Owner": 2, "owner": 1}]}],
        "animSequences": [{"tick": 2055, "slot": 1, "actionOrSpell": 1, "seq": 98}],
    }
    fd_cb = {"tick": 2055, "category": "prng", "field": "drawCount", "wine": 0, "native": 2, "wineCallers": []}
    diff_cb = {
        "exactMatch": False,
        "firstDivergence": fd_cb,
        "sampleDivergences": [fd_cb],
        "winePrngDrawsTotal": 0,
        "nativePrngDrawsTotal": 2,
    }
    assert triple_mod.classify_sim_prng_diff(w_cb, diff_cb, 2025, 500, native_trace=n_cb)["status"] == "AI_DRIFT_ONLY"
    # Negative control: if the local player (pe32Owner == 1) emitted the idle anim, must FAIL.
    n_cb_player = copy.deepcopy(n_cb)
    n_cb_player["simSnapshots"][0]["creatures"][0]["pe32Owner"] = 1
    assert triple_mod.classify_sim_prng_diff(w_cb, diff_cb, 2025, 500, native_trace=n_cb_player)["status"] == "FAIL"

    # 4. Continuous-segment combined rival-AI-actor + human action 2<->15 route-budget contention:
    w_rb = {
        "fowHashes": [{"tick": 1525, "localPlayer": 0}],
        "simSnapshots": [{"tick": 1580, "wizards": [{"owner": 0, "species": 0}, {"owner": 2, "species": 24}], "creatures": []}],
        "prngDraws": [{"tick": 1526, "instance": "0x006a29d8", "callerVa": "0x0042888a", "value": 9}],
    }
    fd_rb_player = {"tick": 1580, "category": "actor", "actor": {"owner": 0, "species": 0, "wineSlot": 0, "nativeSlot": 0}, "field": "action", "wine": 2, "native": 15}
    fd_rb_ai = {"tick": 1580, "category": "actor", "actor": {"owner": 2, "species": 24, "wineSlot": 21, "nativeSlot": 2}, "field": "behavior", "wine": 2, "native": 3}
    diff_rb = {
        "exactMatch": False,
        "firstDivergence": fd_rb_player,
        "sampleDivergences": [fd_rb_player, fd_rb_ai],
        "winePrngDrawsTotal": 0,
        "nativePrngDrawsTotal": 0,
    }
    assert triple_mod.classify_sim_prng_diff(w_rb, diff_rb, 1525, 500, continuous_sav_reanchor=False)["status"] == "FAIL"
    assert triple_mod.classify_sim_prng_diff(w_rb, diff_rb, 1525, 500, continuous_sav_reanchor=True)["status"] == "AI_DRIFT_ONLY"

    # 5. Continuous-segment idle rival-AI wizard same-seq re-entry (N = W + 2 with suppressed anim log):
    w_idle_wiz = {
        "fowHashes": [{"tick": 10025, "localPlayer": 1}],
        "simSnapshots": [{
            "tick": 10055,
            "wizards": [{"owner": 1, "species": 0}, {"owner": 2, "species": 24}],
            "creatures": [{"slot": 11, "owner": 2, "species": 24, "hp": 850, "action": 1}],
        }],
        "prngDraws": [{"tick": 10027, "instance": "0x006a29d8", "callerVa": "0x0042888a", "value": 3}],
        "animSequences": [],
    }
    fd_idle_wiz = {"tick": 10055, "category": "prng", "field": "drawCount", "wine": 0, "native": 2, "wineCallers": []}
    diff_idle_wiz = {
        "exactMatch": False,
        "firstDivergence": fd_idle_wiz,
        "sampleDivergences": [fd_idle_wiz],
        "winePrngDrawsTotal": 0,
        "nativePrngDrawsTotal": 2,
    }
    assert triple_mod.classify_sim_prng_diff(w_idle_wiz, diff_idle_wiz, 10025, 500, continuous_sav_reanchor=False)["status"] == "FAIL"
    assert triple_mod.classify_sim_prng_diff(w_idle_wiz, diff_idle_wiz, 10025, 500, continuous_sav_reanchor=True)["status"] == "AI_DRIFT_ONLY"


def test_continuous_segment_defs_tape_and_leaderboard(sweep_mod) -> None:
    with tempfile.TemporaryDirectory(prefix="sim-sweep-cont-test-") as tmp:
        tp = Path(tmp)
        saves_dir = tp / "saves"
        saves_dir.mkdir()
        sav0 = saves_dir / "ms_0.sav"
        sav10 = saves_dir / "ms_10.sav"
        sav11 = saves_dir / "ms_11.sav"
        for p in (sav0, sav10, sav11):
            p.write_bytes(b"SAV")

        save_events = [
            {"tick": 525, "slot": 10, "inflight": 0, "normAnim": 1, "reseedVal": 11204, "accepted": True},
            {"tick": 700, "slot": 99, "inflight": 0, "normAnim": 1, "reseedVal": 12000, "accepted": False},
            {"tick": 1025, "slot": 11, "inflight": 1, "normAnim": 0, "reseedVal": 11301, "accepted": True},
        ]

        # Segmented mode splits into 3 segments.
        segs = sweep_mod.build_segment_defs(sav0, saves_dir, 25, 1500, save_events, continuous=False)
        assert len(segs) == 3, f"expected 3 segmented slices, got {len(segs)}"
        assert [(s["segment"], s["tickStart"], s["tickEnd"], s["reseedVal"]) for s in segs] == [
            (0, 25, 525, None),
            (1, 525, 1025, 11204),
            (2, 1025, 1500, 11301),
        ]

        # Continuous mode produces 1 unbroken segment [25..1500] and mirrors accepted save reseeds/anim_norm at st+1.
        cont = sweep_mod.build_segment_defs(sav0, saves_dir, 25, 1500, save_events, continuous=True)
        assert len(cont) == 1, f"expected 1 continuous segment, got {len(cont)}"
        assert cont[0]["segment"] == 0
        assert cont[0]["savPath"] == sav0
        assert cont[0]["tickStart"] == 25 and cont[0]["tickEnd"] == 1500
        assert cont[0]["extraReseeds"] == [(526, 11204), (1026, 11301)]
        assert cont[0]["animNormTicks"] == [526]

        # Continuous tape preserves 0-based bot command indices and appends anim_norm + mirrored reseeds.
        raw_tape = "reseed 25 18\nmove 37 0 20 20 2\n"
        tape = sweep_mod.build_segment_native_tape(
            raw_tape,
            {},
            25,
            None,
            extra_reseeds=cont[0]["extraReseeds"],
            anim_norm_ticks=cont[0]["animNormTicks"],
        )
        lines = [ln.strip() for ln in tape.splitlines() if ln.strip()]
        assert lines[:2] == ["reseed 25 18", "move 37 0 20 20 2"], f"bot command indices shifted: {lines}"
        assert "anim_norm 526" in lines
        assert "reseed 526 11204" in lines
        assert "reseed 1026 11301" in lines
        assert "anim_norm 1026" not in lines

        # CLI signature and leaderboard mode reporting.
        sig = inspect.signature(sweep_mod.process_one_region)
        assert "continuous" in sig.parameters
        out_root = tp / "lb"
        out_root.mkdir()
        sweep_mod.write_leaderboard(
            out_root,
            {
                "Celtic_R9": {
                    "region": "Celtic_R9",
                    "status": "PASS",
                    "continuous": True,
                    "wineMaxTick": 1856,
                    "wineOutcome": "victory",
                    "segmentCount": 1,
                    "exactSegments": 1,
                    "aiDriftSegments": 0,
                    "savLoadFailSegments": 0,
                    "simFailSegments": 0,
                    "cmdFailSegments": 0,
                    "totalLockedTicks": 1852,
                    "totalSegmentTicks": 1852,
                    "wineWallSeconds": 10.0,
                    "nativeWallSeconds": 2.0,
                    "outputDiskMb": 0.4,
                    "segments": [],
                }
            },
            0.0,
            continuous=True,
        )
        lb_md = (out_root / "leaderboard.md").read_text(encoding="utf-8")
        lb_json = json.loads((out_root / "summary.json").read_text(encoding="utf-8"))
        assert "Continuous Tick-by-Tick" in lb_md
        assert lb_json["continuous"] is True


def main() -> int:
    sweep_mod = load_mod("verify_sim_sweep_37", "tools/verify-pe32-sim-sweep-37.py")
    micro_mod = load_mod("verify_micro_diff", "tools/verify-pe32-micro-diff.py")
    test_evaluate_locked_extra_channels(sweep_mod, micro_mod)
    test_cli_signature_and_leaderboard(sweep_mod)
    test_continuous_segment_defs_tape_and_leaderboard(sweep_mod)
    test_grade_segment_command_acceptance(sweep_mod)
    test_classify_species0_rival_wizard_drift()
    test_classify_symmetric_route_budget_contention()
    test_classify_seg_gt0_unserialized_and_rival_ai_rules(sweep_mod, micro_mod)
    test_mission_milestone_history_window_carryover(micro_mod)
    print(
        "test-pe32-sim-sweep-37: PASS (locked-prefix effectPositions/animSequences/sounds2d, "
        "rival-AI drift isolation, per-channel toggles, command-acceptance grading, "
        "milestone XP carry-over, CLI flags & leaderboard reporting)"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
