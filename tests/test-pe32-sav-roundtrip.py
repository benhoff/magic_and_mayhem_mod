#!/usr/bin/env python3
"""Offline unit tests for tools/verify-pe32-sav-roundtrip.py, mnm-sav-roundtrip,
and Native->Wine .sav cutover helpers in tools/fuzz-pe32-micro-diff.py."""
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
fuzz = oracle_v4.load_tool_module("fuzz_pe32_micro_diff", "tools/fuzz-pe32-micro-diff.py")


def test_diff_wine_vs_wine_exact_and_mismatch() -> None:
    snap0 = {
        "tick": 100,
        "creatures": [
            {
                "slot": 0, "species": 0, "owner": 0, "hp": 200, "manaFp8": 10240,
                "fine": [320, 640, 64], "cell": [10, 20, 4], "behavior": 1, "action": 1,
                "statusMask": 2, "flying": 0, "magicResist": 30,
                "statuses": {
                    "magicResist": 30, "stone": 0, "invisibility": 0, "ironSkin": 180,
                    "bloodLust": 0, "earthbind": 0, "onFire": 0, "haste": 0, "slow": 0,
                    "fear": 0, "levitate": 0, "poison": 0, "pestilence": False, "lucifer": False,
                },
            }
        ],
    }
    base = {
        "simSnapshots": [snap0],
        "playerItems": [
            {"tick": 100, "source": "inventory", "slotOrIndex": 1, "itemId": 0, "charges": 2},
        ],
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

    # Verify nested status timer mismatch detection
    bad_st = json.loads(json.dumps(base))
    bad_st["simSnapshots"][0]["creatures"][0]["statuses"]["ironSkin"] = 179
    d_st = rt.diff_wine_vs_wine_traces(base, bad_st, tick_start=100, tick_end=100)
    assert not d_st["exact"] and d_st["firstDiff"]["channel"] == "creature.statuses.ironSkin", d_st

    # Verify playerItems inventory mismatch detection
    bad_inv = json.loads(json.dumps(base))
    bad_inv["playerItems"][0]["charges"] = 1
    d_inv = rt.diff_wine_vs_wine_traces(base, bad_inv, tick_start=100, tick_end=100)
    assert not d_inv["exact"] and d_inv["firstDiff"]["channel"] == "playerItems", d_inv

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


def test_diff_wine_vs_wine_v4_11_channels() -> None:
    snap0 = {
        "tick": 100,
        "creatures": [
            {
                "slot": 0, "species": 0, "owner": 0, "hp": 200, "manaFp8": 10240,
                "fine": [320, 640, 64], "cell": [10, 20, 4], "behavior": 1, "action": 1,
                "statusMask": 0, "flying": 0, "magicResist": 30,
                "statuses": {
                    "magicResist": 30, "stone": 0, "invisibility": 0, "ironSkin": 0,
                    "bloodLust": 0, "earthbind": 0, "onFire": 0, "haste": 0, "slow": 0,
                    "fear": 0, "levitate": 0, "poison": 0, "pestilence": False, "lucifer": False,
                },
            }
        ],
    }
    base = {
        "simSnapshots": [snap0],
        "playerItems": [],
        "prngDraws": [],
        "fowHashes": [{
            "tick": 100, "shroudHash": "0x11111111", "fowHash": "0x22222222",
            "shroudExplored": 1234, "fowLit": 56, "visByOwner": [1, 0, 0, 0, 0, 0, 0, 0],
        }],
        "evtTransitions": [],
        "effects": [],
        "animSequences": [],
        "terrainHashes": [{
            "tick": 100, "terrainHash": "0xaaaa0001", "rawKindHash": "0xaaaa0002",
            "nonEmptyCells": 19000, "flaggedCells": 14000, "kindSum": 500000,
            "mapDims": [80, 80, 24], "mutatedThisTick": 0,
        }],
        "wizardStates": [
            {
                "tick": 100, "owner": 0, "wizSlot": 0, "unlockedSpellCount": 9,
                "controlLimit": 20, "spellsHash": "0xbbbb0001", "ingredientMask": 0x7FFF,
                "talismanCounts": [3, 3, 3], "hasSpellbox": True, "talismanSlotsHash": "0xbbbb0002",
                "wizardXp": 100, "rangedCooldownRem": 0, "actionCooldown": 0, "painCooldown": 0,
            },
            {
                "tick": 100, "owner": 1, "wizSlot": 1, "unlockedSpellCount": 9,
                "controlLimit": 20, "spellsHash": "0xbbbb0003", "ingredientMask": 0x7FFF,
                "talismanCounts": [3, 3, 3], "hasSpellbox": False, "talismanSlotsHash": "0x00000000",
                "wizardXp": 0, "rangedCooldownRem": 0, "actionCooldown": 0, "painCooldown": 0,
            },
        ],
        "campaignStates": [{
            "tick": 100, "ratingMax": 500, "ratingEarned": 100,
            "campaignFlagsHash": "0xcccc0001", "completedRegionsHash": "0xcccc0002",
            "worldBalance": 10, "regionId": 1, "difficulty": 1, "gameMode": 0,
            "activeFlagsCount": 2, "completedRegionsCount": 1, "realmCode": 0,
        }],
        "diplomacyStates": [{
            "tick": 100, "friendlyMask": "0x0000000000000101", "canViewMask": "0x0000000000000101",
            "allianceLockedHash": "0xdddd0001", "activeOwnersMask": 3, "friendlyDmgHash24": "0x123456",
        }],
        "dangerHashes": [{
            "tick": 100, "dangerHash": "0xeeee0001", "deductionHash": "0xeeee0002",
            "dangerTotalsHash": "0xeeee0003", "deductionTotalsHash": "0xeeee0004",
            "regionCount": 402, "nonZeroDangerRegions": 12, "nonZeroDeductRegions": 4, "nonZeroBaseRegions": 2,
        }],
        "magicMistHashes": [{
            "tick": 100, "geomHash": "0x11110001", "fullHash": "0x11110002",
            "activeCols": 5, "ttlSum": 120, "activeFlag": True, "phase": 0,
            "reportedActive": 5, "cellCount": 6400,
        }],
        "popTimersHashes": [{
            "tick": 100, "timersHash": "0x22220001", "holdersHash": "0x22220002",
            "nextManaSpriteTick": 4000, "activeManaSprites": 4, "anchorCount": 5,
            "seenCount": 3, "scanCursor": 12, "maxManaSprites": 5, "manaSpriteRegenRate": 4000,
        }],
        "effectPoolHashes": [{
            "tick": 100, "allHash": "0x33330001", "typeHistHash": "0x33330002",
            "coreHash": "0x33330003", "allCount": 8, "coreCount": 3,
            "distinctTypes": 4, "effectHighWater": 12, "fireCount": 1, "projectileCount": 2,
        }],
        "doorTrapPortalStates": [{
            "tick": 100, "doorsHash": "0x44440001", "trapsHash": "0x44440002",
            "portalsHash": "0x44440003", "unlockedDoorCells": 2, "lockedDoorCells": 1,
            "trapTotal": 6, "trapActive": 1, "trapCompleted": 2, "openPortals": 1,
            "portalActiveFlag": False, "portalAuxCount": 0,
        }],
        "orderRouteHashes": [{
            "tick": 100, "facingHash": "0x55550001", "routeHash": "0x55550002",
            "orderHash": "0x55550003", "livingCount": 10, "routingCount": 3,
            "movingCount": 2, "orderedCreatures": 4, "totalOrders": 5, "followingCount": 1,
        }],
        "ownerBrainHashes": [
            {
                "tick": 100, "brainId": 0, "lockstepAvailable": True, "phase": 2, "clock": 100,
                "tasksHash": "0x66660001", "kindHistHash": "0x66660002", "sourceCount": 3,
                "activeTaskCount": 2, "pendingRootsCount": 1, "execPendingCount": 0,
                "specialQueues": [0, 0, 0], "nextSerialMod256": 7,
            },
            {
                "tick": 100, "brainId": 1, "lockstepAvailable": True, "phase": 0, "clock": 100,
                "tasksHash": "0x66660003", "kindHistHash": "0x66660004", "sourceCount": 2,
                "activeTaskCount": 1, "pendingRootsCount": 0, "execPendingCount": 0,
                "specialQueues": [0, 0, 0], "nextSerialMod256": 8,
            },
        ],
    }

    ok = rt.diff_wine_vs_wine_traces(base, base, tick_start=100, tick_end=100, require_v4_channels=True)
    assert ok["exact"] and ok["v4ChannelsChecked"] and ok["v4ChannelsMatched"] == 11, ok
    assert all(v == 1 for v in ok["v4TicksCompared"].values()), ok

    # Case-insensitive hex matching passes
    upper = json.loads(json.dumps(base))
    upper["terrainHashes"][0]["terrainHash"] = "0xAAAA0001"
    ok_ci = rt.diff_wine_vs_wine_traces(base, upper, tick_start=100, tick_end=100, require_v4_channels=True)
    assert ok_ci["exact"], ok_ci

    # 1-field mutation in every single one of the 11 v4 channels must fail closed.
    mutations = (
        ("terrainHashes", 0, "terrainHash", "0xdeadbeef"),
        ("wizardStates", 1, "spellsHash", "0xdeadbeef"),
        ("campaignStates", 0, "worldBalance", 11),
        ("diplomacyStates", 0, "friendlyMask", "0x0000000000000303"),
        ("dangerHashes", 0, "deductionHash", "0xdeadbeef"),
        ("magicMistHashes", 0, "ttlSum", 121),
        ("popTimersHashes", 0, "nextManaSpriteTick", 3999),
        ("effectPoolHashes", 0, "allHash", "0xdeadbeef"),
        ("doorTrapPortalStates", 0, "trapsHash", "0xdeadbeef"),
        ("orderRouteHashes", 0, "routeHash", "0xdeadbeef"),
        ("ownerBrainHashes", 1, "tasksHash", "0xdeadbeef"),
    )
    for ch_name, idx, fld, bad_val in mutations:
        mut = json.loads(json.dumps(base))
        mut[ch_name][idx][fld] = bad_val
        res = rt.diff_wine_vs_wine_traces(base, mut, tick_start=100, tick_end=100, require_v4_channels=True)
        assert not res["exact"] and res["firstDiff"]["channel"] == f"v4.{ch_name}.{fld}", (ch_name, fld, res)

    # Presence asymmetry fails even with require_v4_channels=False
    asym = json.loads(json.dumps(base))
    asym["effectPoolHashes"] = []
    res_asym = rt.diff_wine_vs_wine_traces(base, asym, tick_start=100, tick_end=100, require_v4_channels=False)
    assert not res_asym["exact"] and res_asym["firstDiff"]["channel"] == "v4.effectPoolHashes.presence", res_asym

    # Keyed-channel key set mismatch fails closed
    bad_keys = json.loads(json.dumps(base))
    bad_keys["ownerBrainHashes"].pop()
    res_keys = rt.diff_wine_vs_wine_traces(base, bad_keys, tick_start=100, tick_end=100, require_v4_channels=True)
    assert not res_keys["exact"] and res_keys["firstDiff"]["channel"] == "v4.ownerBrainHashes.keys", res_keys

    # Missing v4 channel in both traces fails closed when require_v4_channels=True
    missing_both = json.loads(json.dumps(base))
    missing_both["magicMistHashes"] = []
    res_req = rt.diff_wine_vs_wine_traces(
        missing_both, missing_both, tick_start=100, tick_end=100, require_v4_channels=True
    )
    assert not res_req["exact"] and res_req["firstDiff"]["channel"] == "v4.magicMistHashes.presence", res_req


def test_verify_wine_loaded_native_export() -> None:
    exp_meta = {
        "exportTick": 48,
        "playerCell": [10, 71, 4],
        "playerFine": [320, 2272, 64],
        "playerHp": 180,
        "playerManaFp8": 7680,
        "creatures": [
            {
                "slot": 0, "species": 0, "owner": 0, "hp": 180, "manaFp8": 7680,
                "cell": [10, 71, 4], "fine": [320, 2272, 64],
                "invisibility": 0, "mitigation": 200, "bloodLust": 0, "earthbind": 0,
                "pestilence": 0, "onFire": 0, "haste": 150, "sloth": 0, "stone": 0,
                "poison": 0, "mr": 50,
                "inventory": [{"slot": 1, "objectType": 2, "charges": 1}],
            },
            {
                "slot": 5, "species": 10, "owner": 0, "hp": 110, "manaFp8": 0,
                "cell": [12, 71, 4], "fine": [384, 2272, 64],
                "invisibility": 0, "mitigation": 0, "bloodLust": 0, "earthbind": 0,
                "pestilence": 0, "onFire": 0, "haste": 0, "sloth": 0, "stone": 0,
                "poison": 0, "mr": 9, "inventory": [],
            },
        ],
        "effects": [
            {"effectId": 0, "effectType": 26, "spellId": 33, "cell": [11, 70, 4], "remainingTicks": 420},
        ],
    }
    wine_trace = {
        "simSnapshots": [{
            "tick": 48,
            "creatures": [
                {
                    "slot": 0, "species": 0, "owner": 0, "hp": 180, "manaFp8": 7680,
                    "cell": [10, 71, 4], "fine": [320, 2272, 64],
                    "statuses": {
                        "magicResist": 50, "stone": 0, "invisibility": 0, "ironSkin": 200,
                        "bloodLust": 0, "earthbind": 0, "onFire": 0, "haste": 150, "slow": 0,
                        "fear": 0, "levitate": 0, "poison": 0, "pestilence": False, "lucifer": False,
                    },
                },
                {
                    "slot": 5, "species": 10, "owner": 0, "hp": 110, "manaFp8": 0,
                    "cell": [12, 71, 4], "fine": [384, 2272, 64],
                    "statuses": {
                        "magicResist": 9, "stone": 0, "invisibility": 0, "ironSkin": 0,
                        "bloodLust": 0, "earthbind": 0, "onFire": 0, "haste": 0, "slow": 0,
                        "fear": 0, "levitate": 0, "poison": 0, "pestilence": False, "lucifer": False,
                    },
                },
            ],
        }],
        "playerItems": [
            {"tick": 48, "source": "inventory", "slotOrIndex": 1, "itemId": 2, "charges": 1},
        ],
    }
    ok = rt.verify_wine_loaded_native_export(
        exp_meta,
        wine_trace,
        export_tick=48,
        expect_nonzero_statuses=("ironSkin", "haste"),
        expect_inventory_check=True,
        expect_summon_check=True,
        expect_effect_check=True,
    )
    assert ok["passed"] and ok["summonedSlotsVerified"] == [5] and len(ok["exportedCombatEffects"]) == 1, ok

    # Verify inventory mismatch fails check
    bad_wine = json.loads(json.dumps(wine_trace))
    bad_wine["playerItems"] = []
    fail_inv = rt.verify_wine_loaded_native_export(
        exp_meta, bad_wine, export_tick=48, expect_inventory_check=True,
    )
    assert not fail_inv["passed"] and any("playerInventory" in f for f in fail_inv["failures"]), fail_inv

    # Verify live FOW shroud hash & EVT completion persistence checks
    exp_evt_shroud = json.loads(json.dumps(exp_meta))
    exp_evt_shroud["shroudHash"] = "0x11112222"
    exp_evt_shroud["shroudExplored"] = 4190
    exp_evt_shroud["postLoadShroudHash"] = "0x1234abcd"
    exp_evt_shroud["postLoadShroudExplored"] = 4200
    exp_evt_shroud["modifiedShroudCellsCount"] = 640
    exp_evt_shroud["modifiedEventsCount"] = 2
    exp_evt_shroud["modifiedEvents"] = [
        {"eventId": 1, "state": 2, "remainingActions": 0, "prePause": 0, "postPause": 0},
        {"eventId": 4, "state": 1, "remainingActions": 1, "prePause": 0, "postPause": 5},
    ]
    wine_evt_shroud = json.loads(json.dumps(wine_trace))
    wine_evt_shroud["fowHashes"] = [{"tick": 48, "shroudHash": "0x1234abcd", "shroudExplored": 4200}]
    wine_evt_shroud["evtTransitions"] = [
        {"tick": 48, "index": 1, "prevState": 0, "state": 2, "remainingActions": 0, "prePause": 0, "postPause": 0},
        {"tick": 48, "index": 4, "prevState": 0, "state": 1, "remainingActions": 1, "prePause": 0, "postPause": 5},
        {"tick": 53, "index": 4, "prevState": 1, "state": 2, "remainingActions": 0, "prePause": 0, "postPause": 0},
    ]
    ok_ef = rt.verify_wine_loaded_native_export(
        exp_evt_shroud, wine_evt_shroud, export_tick=48,
        expect_shroud_check=True, expect_evt_check=True,
    )
    assert ok_ef["passed"] and ok_ef["shroudChecked"] and ok_ef["completedEventIds"] == [1], ok_ef

    # Shroud hash mismatch must fail
    bad_shroud = json.loads(json.dumps(wine_evt_shroud))
    bad_shroud["fowHashes"][0]["shroudHash"] = "0xdeadbeef"
    fail_sh = rt.verify_wine_loaded_native_export(
        exp_evt_shroud, bad_shroud, export_tick=48, expect_shroud_check=True,
    )
    assert not fail_sh["passed"] and any("shroud mismatch" in f for f in fail_sh["failures"]), fail_sh

    # Loaded EVT field mismatch at exportTick must fail
    bad_evt_load = json.loads(json.dumps(wine_evt_shroud))
    bad_evt_load["evtTransitions"][1]["postPause"] = 99
    fail_evl = rt.verify_wine_loaded_native_export(
        exp_evt_shroud, bad_evt_load, export_tick=48, expect_evt_check=True,
    )
    assert not fail_evl["passed"] and any("Loaded EVT 4 postPause mismatch" in f for f in fail_evl["failures"]), fail_evl

    # Completed EVT spuriously re-firing from idle (prevState=0) after exportTick must fail
    bad_evt = json.loads(json.dumps(wine_evt_shroud))
    bad_evt["evtTransitions"].append({"tick": 49, "index": 1, "prevState": 0, "state": 2})
    fail_ev = rt.verify_wine_loaded_native_export(
        exp_evt_shroud, bad_evt, export_tick=48, expect_evt_check=True,
    )
    assert not fail_ev["passed"] and any("Completed EVT 1 spuriously re-fired" in f for f in fail_ev["failures"]), fail_ev

    # Magic Mist check requires exportedMistColumnsCount > 0
    fail_mist = rt.verify_wine_loaded_native_export(
        exp_evt_shroud, wine_evt_shroud, export_tick=48, expect_mist_check=True,
    )
    assert not fail_mist["passed"] and any("exportedMistColumnsCount" in f for f in fail_mist["failures"]), fail_mist
    exp_evt_shroud["exportedMistColumnsCount"] = 12
    ok_mist = rt.verify_wine_loaded_native_export(
        exp_evt_shroud, wine_evt_shroud, export_tick=48, expect_mist_check=True,
    )
    assert ok_mist["passed"] and ok_mist["exportedMistColumnsCount"] == 12, ok_mist

    # Permanent scripted status timers (>65535) clamp to 65535 in MnmOracle's u16 wire field
    exp_perm = json.loads(json.dumps(exp_evt_shroud))
    exp_perm["creatures"][0]["mitigation"] = 1999726
    wine_perm = json.loads(json.dumps(wine_evt_shroud))
    wine_perm["simSnapshots"][0]["creatures"][0]["statuses"]["ironSkin"] = 65535
    ok_perm = rt.verify_wine_loaded_native_export(
        exp_perm, wine_perm, export_tick=48, expect_nonzero_statuses=("ironSkin",),
    )
    assert ok_perm["passed"], ok_perm

    # Player forward lockstep check must pass on matching traces and catch 2-tick mana/cast delay drift
    t1 = {
        "simSnapshots": [
            {"tick": 48, "creatures": [{"slot": 0, "hp": 200, "manaFp8": 50688, "cell": [10, 20, 4], "fine": [320, 640, 64], "statusMask": 2}]},
            {"tick": 49, "creatures": [{"slot": 0, "hp": 200, "manaFp8": 48128, "cell": [10, 20, 4], "fine": [320, 640, 64], "statusMask": 2}]},
        ],
        "fowHashes": [
            {"tick": 48, "shroudHash": "0x1234abcd", "shroudExplored": 4200},
            {"tick": 49, "shroudHash": "0x1234abcd", "shroudExplored": 4200},
        ],
        "playerItems": [{"tick": 48, "source": "inventory", "slotOrIndex": 1, "itemId": 0, "charges": 1}],
    }
    pl_ok = rt.verify_player_forward_lockstep(t1, t1, export_tick=48, check_ticks=2)
    assert pl_ok["passed"] and pl_ok["lockedTicks"] == 2, pl_ok
    t2 = json.loads(json.dumps(t1))
    t2["simSnapshots"][1]["creatures"][0]["manaFp8"] = 50688
    pl_bad = rt.verify_player_forward_lockstep(t1, t2, export_tick=48, check_ticks=2)
    assert not pl_bad["passed"] and pl_bad["firstDiff"]["field"] == "player.manaFp8", pl_bad


def test_partition_commands_at_cutover() -> None:
    cmds = (
        "reseed 1 6201",
        "give_item 2 0 1",
        "cast 10 74 0 0 10 71 4 10 71 4",
        "save 36 0 0 1",
        "reseed 36 16201",
        "use_item 40 0 0",
    )
    pre, post = fuzz._partition_commands_at_cutover(cmds, 36, 9999)
    assert "reseed 1 6201" in pre and "give_item 2 0 1" in pre and "save 36" not in pre
    assert post.startswith("reseed 36 16201\n") and "use_item 40 0 0" in post and "save 36" not in post
    motifs = fuzz.generate_native_to_wine_sav_motifs()
    assert len(motifs) >= 4 and all(m.sav_save_tick is not None for m in motifs)
    tf_cases = [c for c in rt.DEFAULT_LIVE_CASES if c.get("sav") is None]
    assert any(c["name"] == "live_template_free_combat_exact" and c.get("require_exact_lockstep") for c in tf_cases)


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
        subprocess.run(
            [str(rt_bin), "--in", str(sav_in), "--out", str(out_sav), "--report", str(rep_path), "--seed", "777"],
            capture_output=True,
            text=True,
            check=True,
        )
        rep = json.loads(rep_path.read_text(encoding="utf-8"))
        assert rep["sizeMismatchSlots"] == 0, rep
        assert rep["byteMismatchSlots"] == 0, rep
        assert rep["exactMatchSlots"] == rep["totalSlots"] == 125, rep
        assert rep["effectSizeMismatchSlots"] == 0 and rep["effectByteMismatchSlots"] == 0, rep
        assert rep["effectExactMatchSlots"] == rep["effectTotalSlots"] > 0, rep
        assert rep["objectSizeMismatchSlots"] == 0 and rep["objectByteMismatchSlots"] == 0, rep
        assert rep["objectExactMatchSlots"] == rep["objectTotalSlots"] > 0, rep
        assert rep["worldTick"] == 541, rep
        assert out_sav.is_file() and out_sav.stat().st_size == rep["packedOutBytes"]

        # Verify status + inventory mutation CLI succeeds and self-decodes cleanly.
        mut_sav = Path(td) / "mut.sav"
        subprocess.run(
            [
                str(rt_bin), "--in", str(sav_in), "--out", str(mut_sav), "--seed", "888",
                "--mutate-creature", "0", "--mutate-hp", "123", "--mutate-mana-fp8", "7680",
                "--mutate-mitigation", "180", "--mutate-bloodlust", "140",
                "--mutate-invisibility", "120", "--mutate-poison", "4",
                "--mutate-give-item", "15", "0", "40", "2",
            ],
            capture_output=True,
            text=True,
            check=True,
        )
        assert mut_sav.is_file() and mut_sav.stat().st_size > 1000


def main() -> int:
    test_diff_wine_vs_wine_exact_and_mismatch()
    test_diff_wine_vs_wine_v4_11_channels()
    test_verify_wine_loaded_native_export()
    test_partition_commands_at_cutover()
    test_offline_reencode_cli_if_built()
    print("test-pe32-sav-roundtrip: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
