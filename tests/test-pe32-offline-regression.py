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
    th_cases = 0
    ws_cases = 0
    dd_cases = 0
    mm_cases = 0
    pt_cases = 0
    ep_cases = 0
    dtp_cases = 0
    or_cases = 0
    ob_cases = 0
    ob_lockstep_cases = 0
    for c in cases:
        cid = c["id"]
        assert cid not in seen_ids, f"duplicate case id: {cid}"
        seen_ids.add(cid)
        modes.add(c.get("mode", "motif"))
        ch = c.get("channels") or {}
        sim_all = bool(ch.get("simChannels", False))
        trace_path = corpus_dir / c["wineTraceZst"]
        assert trace_path.is_file(), f"missing trace fixture: {trace_path}"
        decoded = reg_mod.load_zstd_json(trace_path)
        assert isinstance(decoded.get("simSnapshots"), list) and len(decoded["simSnapshots"]) > 0
        if ch.get("terrainHash"):
            th_cases += 1
            assert isinstance(decoded.get("terrainHashes"), list) and len(decoded["terrainHashes"]) > 0, (
                f"{cid} enables terrainHash but trace lacks terrainHashes"
            )
        if ch.get("wizardState"):
            ws_cases += 1
            assert isinstance(decoded.get("wizardStates"), list) and len(decoded["wizardStates"]) > 0, (
                f"{cid} enables wizardState but trace lacks wizardStates"
            )
            assert isinstance(decoded.get("campaignStates"), list) and len(decoded["campaignStates"]) > 0, (
                f"{cid} enables wizardState but trace lacks campaignStates"
            )
        if ch.get("diplomacyDanger"):
            dd_cases += 1
            assert isinstance(decoded.get("diplomacyStates"), list) and len(decoded["diplomacyStates"]) > 0, (
                f"{cid} enables diplomacyDanger but trace lacks diplomacyStates"
            )
            assert isinstance(decoded.get("dangerHashes"), list) and len(decoded["dangerHashes"]) > 0, (
                f"{cid} enables diplomacyDanger but trace lacks dangerHashes"
            )
        if ch.get("magicMist", sim_all):
            mm_cases += 1
            assert isinstance(decoded.get("magicMistHashes"), list) and len(decoded["magicMistHashes"]) > 0, (
                f"{cid} enables magicMist but trace lacks magicMistHashes"
            )
        if ch.get("popTimers", sim_all):
            pt_cases += 1
            assert isinstance(decoded.get("popTimersHashes"), list) and len(decoded["popTimersHashes"]) > 0, (
                f"{cid} enables popTimers but trace lacks popTimersHashes"
            )
        if ch.get("effectPool", sim_all):
            ep_cases += 1
            assert isinstance(decoded.get("effectPoolHashes"), list) and len(decoded["effectPoolHashes"]) > 0, (
                f"{cid} enables effectPool but trace lacks effectPoolHashes"
            )
        if ch.get("doorTrapPortal", sim_all):
            dtp_cases += 1
            assert isinstance(decoded.get("doorTrapPortalStates"), list) and len(decoded["doorTrapPortalStates"]) > 0, (
                f"{cid} enables doorTrapPortal but trace lacks doorTrapPortalStates"
            )
        if ch.get("orderRoute", sim_all):
            or_cases += 1
            assert isinstance(decoded.get("orderRouteHashes"), list) and len(decoded["orderRouteHashes"]) > 0, (
                f"{cid} enables orderRoute but trace lacks orderRouteHashes"
            )
        if ch.get("ownerBrain", sim_all):
            ob_cases += 1
            if c.get("pe32OwnerbrainLockstep"):
                ob_lockstep_cases += 1
            assert isinstance(decoded.get("ownerBrainHashes"), list) and len(decoded["ownerBrainHashes"]) > 0, (
                f"{cid} enables ownerBrain but trace lacks ownerBrainHashes"
            )
        if c.get("savFile"):
            sav_path = corpus_dir / c["savFile"]
            assert sav_path.is_file(), f"missing .sav fixture: {sav_path}"
    assert "motif" in modes and "sav_segment" in modes, f"expected both motif & sav_segment cases, got {modes}"
    assert th_cases >= 5 and ws_cases >= 5 and dd_cases >= 5, (
        f"expected >=5 cases covering oracle channels 32..36, got th={th_cases} ws={ws_cases} dd={dd_cases}"
    )
    assert mm_cases >= 9 and pt_cases >= 9 and ep_cases >= 9 and dtp_cases >= 9 and or_cases >= 9 and ob_cases >= 9 and ob_lockstep_cases >= 1, (
        f"expected >=9 cases covering sim channels 37..42 (and >=1 ownerBrain lockstep), "
        f"got mm={mm_cases} pt={pt_cases} ep={ep_cases} dtp={dtp_cases} or={or_cases} ob={ob_cases} ob_lock={ob_lockstep_cases}"
    )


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
        "terrainHashes": [
            {
                "tick": t,
                "terrainHash": "0x11223344",
                "nonEmptyCells": 500,
                "flaggedCells": 12,
                "kindSum": 12345,
                "mapDims": [64, 64, 16],
            }
            for t in range(1, 6)
        ],
        "wizardStates": [
            {
                "tick": t,
                "owner": 0,
                "wizSlot": 0,
                "unlockedSpellCount": 3,
                "controlLimit": 25,
                "spellsHash": "0x1178af75",
                "ingredientMask": 26,
                "talismanCounts": [1, 1, 1],
                "hasSpellbox": False,
                "talismanSlotsHash": "0x00000000",
                "wizardXp": 0,
                "rangedCooldownRem": 0,
                "actionCooldown": 0,
                "painCooldown": 0,
            }
            for t in range(1, 6)
        ],
        "campaignStates": [
            {
                "tick": t,
                "ratingMax": 0,
                "ratingEarned": 0,
                "campaignFlagsHash": "0xabcdef01",
                "completedRegionsHash": "0xabcdef02",
                "worldBalance": 20 if t >= 3 else 0,
                "regionId": 1,
                "difficulty": 1,
                "gameMode": 5,
                "activeFlagsCount": 0,
                "completedRegionsCount": 0,
                "realmCode": 0,
            }
            for t in range(1, 6)
        ],
        "diplomacyStates": [
            {
                "tick": t,
                "friendlyMask": "0x0102040810204080",
                "canViewMask": "0x0102040810204080",
                "allianceLockedHash": "0xdeadbeef",
                "friendlyDmgHash24": "0x00123456",
            }
            for t in range(1, 6)
        ],
        "dangerHashes": [
            {
                "tick": t,
                "regionCount": 32,
                "dangerHash": "0xfeedface",
                "deductionHash": "0x0badc0de",
                "dangerTotalsHash": "0x12345678",
                "deductionTotalsHash": "0x87654321",
            }
            for t in range(1, 6)
        ],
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
            "terrainHash": True,
            "wizardState": True,
            "diplomacyDanger": True,
        },
    }
    r_ok = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, native_m, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_ok["passed"] is True and r_ok["status"] == "EXACT"
    assert r_ok["terrainHashTicksCompared"] == 5 and r_ok["wizardStateTicksCompared"] == 5
    assert r_ok["diplomacyTicksCompared"] == 5 and r_ok["dangerTicksCompared"] == 5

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

    # Mutate terrainHashes, wizardStates, campaignStates, diplomacyStates, dangerHashes -> all must fail!
    bad_th = copy.deepcopy(native_m)
    bad_th["terrainHashes"][2]["terrainHash"] = "0x99999999"
    r_th = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, bad_th, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_th["passed"] is False and r_th["firstTerrainHashDivergence"]["tick"] == 3

    bad_ws = copy.deepcopy(native_m)
    bad_ws["wizardStates"][1]["controlLimit"] = 8
    r_ws = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, bad_ws, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_ws["passed"] is False and r_ws["firstWizardStateDivergence"]["tick"] == 2

    bad_cs = copy.deepcopy(native_m)
    bad_cs["campaignStates"][2]["worldBalance"] = 0
    r_cs = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, bad_cs, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_cs["passed"] is False and r_cs["firstWizardStateDivergence"]["tick"] == 3
    assert r_cs["firstWizardStateDivergence"]["field"] == "worldBalance"

    bad_dip = copy.deepcopy(native_m)
    bad_dip["diplomacyStates"][3]["friendlyMask"] = "0x0102040810204083"
    r_dip = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, bad_dip, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_dip["passed"] is False and r_dip["firstDiplomacyDivergence"]["tick"] == 4

    bad_dng = copy.deepcopy(native_m)
    bad_dng["dangerHashes"][4]["dangerHash"] = "0x00000001"
    r_dng = reg_mod.evaluate_offline_case_traces(
        case_m, wine_m, bad_dng, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_dng["passed"] is False and r_dng["firstDangerDivergence"]["tick"] == 5

    # Missing trace records when enabled must fail (never silently pass!).
    missing_th = copy.deepcopy(wine_m)
    missing_th["terrainHashes"] = []
    r_mth = reg_mod.evaluate_offline_case_traces(
        case_m, missing_th, native_m, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_mth["passed"] is False and r_mth["firstTerrainHashDivergence"]["field"] == "missingRecords"

    # 1b. Motif mode with all 6 new simulation channels (37..42) enabled via simChannels=True.
    sim_ch_data = {
        "magicMistHashes": [
            {"tick": t, "geomHash": "0x29f409b4", "fullHash": "0xca032342", "activeCols": 1,
             "ttlSum": 600, "activeFlag": True, "phase": t & 1, "reportedActive": 1, "cellCount": 6400}
            for t in range(1, 6)
        ],
        "popTimersHashes": [
            {"tick": t, "timersHash": "0x80404384", "holdersHash": "0x20bf4089", "nextManaSpriteTick": 5000,
             "activeManaSprites": 0, "anchorCount": 0, "seenCount": 1, "scanCursor": t, "maxManaSprites": 0,
             "manaSpriteRegenRate": 5000}
            for t in range(1, 6)
        ],
        "effectPoolHashes": [
            {"tick": t, "allHash": "0x11112222", "typeHistHash": "0x33334444", "coreHash": "0x55556666",
             "allCount": 1, "coreCount": 1, "distinctTypes": 1, "effectHighWater": 10, "fireCount": 0,
             "projectileCount": 1}
            for t in range(1, 6)
        ],
        "doorTrapPortalStates": [
            {"tick": t, "doorsHash": "0xaaaa1111", "trapsHash": "0xbbbb2222", "portalsHash": "0x00000000",
             "unlockedDoorCells": 4, "lockedDoorCells": 0, "trapTotal": 1, "trapActive": 0,
             "trapCompleted": 0, "openPortals": 0, "portalActiveFlag": False, "portalAuxCount": 0}
            for t in range(1, 6)
        ],
        "orderRouteHashes": [
            {"tick": t, "facingHash": "0xdead0001", "routeHash": "0xdead0002", "orderHash": "0xdead0003",
             "livingCount": 1, "routingCount": 1, "movingCount": 1, "orderedCreatures": 1, "totalOrders": 1,
             "followingCount": 0}
            for t in range(1, 6)
        ],
        "ownerBrainHashes": [
            {"tick": t, "brainId": b, "lockstepAvailable": True, "phase": 0, "clock": t,
             "tasksHash": "0x235cfb28", "kindHistHash": "0xc86f3ce4", "sourceCount": 1,
             "activeTaskCount": 1, "pendingRootsCount": 0, "execPendingCount": 0,
             "specialQueues": [0, 0, 0], "nextSerialMod256": 1}
            for t in range(1, 6)
            for b in (0, 1)
        ],
    }
    wine_m6 = copy.deepcopy(wine_m)
    wine_m6.update(copy.deepcopy(sim_ch_data))
    native_m6 = copy.deepcopy(wine_m6)
    case_m6 = copy.deepcopy(case_m)
    case_m6["channels"]["simChannels"] = True
    r_m6_ok = reg_mod.evaluate_offline_case_traces(
        case_m6, wine_m6, native_m6, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert r_m6_ok["passed"] is True, r_m6_ok
    for ck in ("magicMistTicksCompared", "popTimersTicksCompared", "effectPoolTicksCompared",
               "doorTrapPortalTicksCompared", "orderRouteTicksCompared", "ownerBrainTicksCompared"):
        assert r_m6_ok[ck] == 5, (ck, r_m6_ok[ck])

    # 1-field mutation & missingRecords fail-closed for each of the 6 new channels
    for list_key, idx, field, bad_val, res_key, exp_tick in (
        ("magicMistHashes", 1, "geomHash", "0xbad10001", "firstMagicMistDivergence", 2),
        ("popTimersHashes", 2, "timersHash", "0xbad10002", "firstPopTimersDivergence", 3),
        ("effectPoolHashes", 3, "coreHash", "0xbad10003", "firstEffectPoolDivergence", 4),
        ("doorTrapPortalStates", 2, "trapsHash", "0xbad10004", "firstDoorTrapPortalDivergence", 3),
        ("orderRouteHashes", 4, "orderHash", "0xbad10005", "firstOrderRouteDivergence", 5),
        ("ownerBrainHashes", 5, "kindHistHash", "0xbad10006", "firstOwnerBrainDivergence", 3),
    ):
        bad_m6 = copy.deepcopy(native_m6)
        bad_m6[list_key][idx][field] = bad_val
        r_bm6 = reg_mod.evaluate_offline_case_traces(
            case_m6, wine_m6, bad_m6, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
        )
        assert r_bm6["passed"] is False and r_bm6[res_key]["tick"] == exp_tick, (list_key, r_bm6)
        miss_m6 = copy.deepcopy(wine_m6)
        miss_m6[list_key] = []
        r_mm6 = reg_mod.evaluate_offline_case_traces(
            case_m6, miss_m6, native_m6, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
        )
        assert r_mm6["passed"] is False and r_mm6[res_key]["field"] == "missingRecords", (list_key, r_mm6)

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
        "terrainHashes": [
            {
                "tick": t,
                "terrainHash": "0x22334455",
                "nonEmptyCells": 500,
                "flaggedCells": 12,
                "kindSum": 12345,
                "mapDims": [64, 64, 16],
            }
            for t in range(25, 31)
        ],
        "wizardStates": [
            {
                "tick": t,
                "owner": 0,
                "wizSlot": 0,
                "unlockedSpellCount": 3,
                "controlLimit": 15,
                "spellsHash": "0x1178af75",
                "ingredientMask": 26,
                "talismanCounts": [1, 1, 1],
                "hasSpellbox": False,
                "talismanSlotsHash": "0x00000000",
                "wizardXp": 100,
                "rangedCooldownRem": 0,
                "actionCooldown": 0,
                "painCooldown": 0,
            }
            for t in range(25, 31)
        ],
        "campaignStates": [
            {
                "tick": t,
                "ratingMax": 0,
                "ratingEarned": 0,
                "campaignFlagsHash": "0xabcdef01",
                "completedRegionsHash": "0xabcdef02",
                "worldBalance": 0,
                "regionId": 8,
                "difficulty": 1,
                "gameMode": 5,
                "activeFlagsCount": 0,
                "completedRegionsCount": 0,
                "realmCode": 0,
            }
            for t in range(25, 31)
        ],
        "diplomacyStates": [
            {
                "tick": t,
                "friendlyMask": "0x0102040810204080",
                "canViewMask": "0x0102040810204080",
                "allianceLockedHash": "0xdeadbeef",
                "friendlyDmgHash24": "0x00123456",
            }
            for t in range(25, 31)
        ],
        "dangerHashes": [
            {
                "tick": t,
                "regionCount": 32,
                "dangerHash": "0xfeedface",
                "deductionHash": "0x0badc0de",
                "dangerTotalsHash": "0x12345678",
                "deductionTotalsHash": "0x87654321",
            }
            for t in range(25, 31)
        ],
    }
    native_s = copy.deepcopy(wine_s)
    native_s["prngDraws"] = []
    case_s = {
        "id": "synthetic_sav_seg",
        "mode": "sav_segment",
        "tickStart": 25,
        "tickEnd": 30,
        "expectedStatus": "AI_DRIFT_ONLY",
        "minLockedTicks": 5,
        "channels": {
            "prng": True,
            "effectPositions": True,
            "animSequences": True,
            "sounds2d": True,
            "terrainHash": True,
            "wizardState": True,
            "diplomacyDanger": True,
        },
    }
    rs_ok = reg_mod.evaluate_offline_case_traces(
        case_s, wine_s, native_s, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert rs_ok["passed"] is True and rs_ok["status"] == "EXACT"
    assert rs_ok["wineBrainPrngDraws"] == 1 and rs_ok["firstBrainPrngDivergence"]["tick"] == 26
    assert rs_ok["terrainHashTicksCompared"] == 5 and rs_ok["wizardStateTicksCompared"] == 5
    assert rs_ok["diplomacyTicksCompared"] == 5 and rs_ok["dangerTicksCompared"] == 5

    # Locked-prefix dangerHash regression at tick 28 must promote to SIM_FAIL!
    bad_s_dng = copy.deepcopy(native_s)
    bad_s_dng["dangerHashes"][3]["dangerHash"] = "0x11111111"
    rs_bad_dng = reg_mod.evaluate_offline_case_traces(
        case_s, wine_s, bad_s_dng, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert rs_bad_dng["passed"] is False and rs_bad_dng["status"] == "SIM_FAIL"
    assert rs_bad_dng["firstDangerDivergence"]["tick"] == 28

    # Player HP regression at tick 27 must trigger SIM_FAIL!
    bad_s = copy.deepcopy(native_s)
    bad_s["simSnapshots"][2]["creatures"][0]["hp"] = 350
    rs_bad = reg_mod.evaluate_offline_case_traces(
        case_s, wine_s, bad_s, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert rs_bad["passed"] is False and rs_bad["status"] == "SIM_FAIL"

    # 2b. sav_segment mode with simChannels=True (37..42): locked-prefix pass, mutation -> SIM_FAIL, missing -> SIM_FAIL.
    wine_s6 = copy.deepcopy(wine_s)
    wine_s6["magicMistHashes"] = [
        {"tick": t, "geomHash": "0x00000000", "fullHash": "0x00000000", "activeCols": 0,
         "ttlSum": 0, "activeFlag": False, "phase": t & 1, "reportedActive": 0, "cellCount": 4096}
        for t in range(25, 31)
    ]
    wine_s6["popTimersHashes"] = [
        {"tick": t, "timersHash": "0x80404384", "holdersHash": "0x20bf4089", "nextManaSpriteTick": 5000,
         "activeManaSprites": 0, "anchorCount": 0, "seenCount": 0, "scanCursor": 0, "maxManaSprites": 0,
         "manaSpriteRegenRate": 5000}
        for t in range(25, 31)
    ]
    wine_s6["effectPoolHashes"] = [
        {"tick": t, "allHash": "0x00000000", "typeHistHash": "0x00000000", "coreHash": "0x00000000",
         "allCount": 0, "coreCount": 0, "distinctTypes": 0, "effectHighWater": 0, "fireCount": 0,
         "projectileCount": 0}
        for t in range(25, 31)
    ]
    wine_s6["doorTrapPortalStates"] = [
        {"tick": t, "doorsHash": "0x811c9dc5", "trapsHash": "0x811c9dc5", "portalsHash": "0x00000000",
         "unlockedDoorCells": 0, "lockedDoorCells": 0, "trapTotal": 0, "trapActive": 0,
         "trapCompleted": 0, "openPortals": 0, "portalActiveFlag": False, "portalAuxCount": 0}
        for t in range(25, 31)
    ]
    wine_s6["orderRouteHashes"] = [
        {"tick": t, "facingHash": "0xdead0001", "routeHash": "0x00000000", "orderHash": "0x00000000",
         "livingCount": 1, "routingCount": 0, "movingCount": 0, "orderedCreatures": 0, "totalOrders": 0,
         "followingCount": 0}
        for t in range(25, 31)
    ]
    wine_s6["ownerBrainHashes"] = [
        {"tick": t, "brainId": b, "lockstepAvailable": True, "phase": 0, "clock": t,
         "tasksHash": "0x00000000", "kindHistHash": "0x00000000", "sourceCount": 0,
         "activeTaskCount": 0, "pendingRootsCount": 0, "execPendingCount": 0,
         "specialQueues": [0, 0, 0], "nextSerialMod256": 0}
        for t in range(25, 31)
        for b in (0, 1)
    ]
    native_s6 = copy.deepcopy(wine_s6)
    native_s6["prngDraws"] = []
    case_s6 = copy.deepcopy(case_s)
    case_s6["channels"]["simChannels"] = True
    rs6_ok = reg_mod.evaluate_offline_case_traces(
        case_s6, wine_s6, native_s6, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert rs6_ok["passed"] is True and rs6_ok["status"] == "EXACT", rs6_ok
    assert rs6_ok["orderRouteTicksCompared"] == 5 and rs6_ok["ownerBrainTicksCompared"] == 5
    bad_s6 = copy.deepcopy(native_s6)
    bad_s6["orderRouteHashes"][3]["facingHash"] = "0x99999999"
    rs6_bad = reg_mod.evaluate_offline_case_traces(
        case_s6, wine_s6, bad_s6, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert rs6_bad["passed"] is False and rs6_bad["status"] == "SIM_FAIL"
    assert rs6_bad["firstOrderRouteDivergence"]["tick"] == 28
    miss_s6 = copy.deepcopy(wine_s6)
    miss_s6["popTimersHashes"] = []
    rs6_miss = reg_mod.evaluate_offline_case_traces(
        case_s6, miss_s6, native_s6, micro_diff=micro_mod, triple_check=triple_mod, sim_sweep=sweep_mod
    )
    assert rs6_miss["passed"] is False and rs6_miss["firstPopTimersDivergence"]["field"] == "missingRecords"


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
