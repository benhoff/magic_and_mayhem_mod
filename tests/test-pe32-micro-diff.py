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
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def test_prng_and_cmd_binary_decoding():
    """Verify v4 decoding of PRNG_SEED (14), PRNG_DRAW (15), CMD_INJECTED (24), and EVT_TRANSITION (25)."""
    buf = bytearray(b"MNMORCL1" + struct.pack("<II", 4, 32))
    buf += struct.pack("<8I", v4.REC_INIT, 0, 0xFF, 8, 0x40209CA7, 0, 0x6, 18)
    buf += struct.pack("<8I", v4.REC_PRNG_SEED, 2, 0x006E1AC8, 12345, 18, 0x004709BE, 1, 1)
    buf += struct.pack("<8I", v4.REC_PRNG_DRAW, 4, 0x006E1AC8, 0x0048EC70, 0xDEADBEEF, 1, 0, 0)
    buf += struct.pack("<8I", v4.REC_CMD_INJECTED, 4, 0 | (2 << 16), 0 | (42 << 16), 42, 0, 0, 1)
    buf += struct.pack("<8I", v4.REC_CMD_INJECTED, 5, 1 | (6 << 16), 0 | (0 << 16), 0, 0, 0, 1)
    buf += struct.pack("<8I", v4.REC_EVT_TRANSITION, 20, 2 | (5 << 16), 1 | (0 << 8), 1, 0, 9, 0)
    buf += struct.pack("<8I", v4.REC_SOUND_2D, 6, 701, 0, 0, 0, 0x0056F010, 1234)
    buf += struct.pack("<8I", v4.REC_SOUND_SPELL_CAST, 6, 71, 10, 71, 4, 0, 0x00571190)
    buf += struct.pack("<8I", v4.REC_SOUND_3D, 7, 384, 11, 64, 4, 1, 0x00571320)
    buf += struct.pack("<8I", v4.REC_ANIM_SEQ, 7, (1 << 24) | (10 << 16) | 2, 14, (3 << 16) | 1, 0x48, 0x00464CC0, 0)
    buf += struct.pack("<8I", v4.REC_EFFECT_POS, 8, (2 << 16) | 3, 71, 336, 2288, 72, 10 | (71 << 8) | (4 << 16))
    buf += struct.pack("<8I", v4.REC_TERRAIN_DELTA, 10, 8 | (50 << 8) | (7 << 16), 120 | (0 << 16), 0x0180 | (0x0000 << 16), 0, 0, 0)
    buf += struct.pack("<8I", v4.REC_WORLD_OBJ_DELTA, 12, 3 | (4 << 16), 14 | (53 << 8) | (4 << 16) | (2 << 24), 1, 0, 0, 0)
    buf += struct.pack(
        "<8I",
        v4.REC_FOW_HASH,
        15,
        0x12345678,
        0x9ABCDEF0,
        412,
        520 | (3 << 24) | (0 << 28),
        5 | (2 << 8) | (1 << 16) | (0 << 24),
        0 | (0 << 8) | (0 << 16) | (0 << 24),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_TERRAIN_HASH,
        16,
        0xAABBCCDD,
        0x11223344,
        14200,
        320,
        987654,
        64 | (64 << 8) | (8 << 16) | (3 << 24),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_WIZARD_STATE,
        16,
        0 | (0 << 8) | (5 << 16) | (8 << 24),
        0xCAFEBABE,
        0x00000015 | (2 << 21) | (1 << 24) | (3 << 27) | (1 << 30),
        0xDEADC0DE,
        450,
        12 | (4 << 16) | (2 << 24),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_CAMPAIGN_STATE,
        16,
        2400,
        1200,
        0x13579BDF,
        0x2468ACE0,
        0xFFFFFFF6,  # -10
        1 | (2 << 8) | (5 << 12) | (3 << 16) | (4 << 22) | (1 << 28),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_DIPLOMACY,
        16,
        0x00000201,
        0x00000000,
        0x00000201,
        0x00000000,
        0x55667788,
        0x03 | (0xABCDEF << 8),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_DANGER_HASH,
        16,
        0x10203040,
        0x50607080,
        0x90A0B0C0,
        0xD0E0F001,
        48 | (7 << 16),
        5 | (2 << 16),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_MAGIC_MIST_HASH,
        17,
        0x29F409B4,
        0xCA032342,
        9,
        5382,
        1 | (1 << 1) | (9 << 16),
        6400,
    )
    buf += struct.pack(
        "<8I",
        v4.REC_POP_TIMERS_HASH,
        17,
        0x80404384,
        0x20BF4089,
        5000,
        3 | (6 << 16),
        4 | (2 << 16) | (5 << 24),
        4000,
    )
    buf += struct.pack(
        "<8I",
        v4.REC_EFFECT_POOL_HASH,
        17,
        0x11112222,
        0x33334444,
        0x55556666,
        12 | (4 << 16),
        3 | (127 << 16),
        2 | (1 << 16),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_DOOR_TRAP_PORTAL,
        17,
        0xAAAA1111,
        0xBBBB2222,
        0xCCCC3333,
        6 | (2 << 16),
        3 | (1 << 8) | (1 << 16) | (1 << 24),
        1 | (4 << 16),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_ORDER_ROUTE_HASH,
        17,
        0xDEAD0001,
        0xDEAD0002,
        0xDEAD0003,
        5 | (2 << 16),
        2 | (3 << 16),
        4 | (1 << 16),
    )
    buf += struct.pack(
        "<8I",
        v4.REC_OWNER_BRAIN_HASH,
        17,
        1 | (1 << 4) | (4 << 8) | (17 << 16),
        0xA35BDB45,
        0x8E9FB8F2,
        2 | (3 << 16),
        1 | (2 << 16),
        1 | (0 << 8) | (1 << 16) | (5 << 24),
    )

    dec = v4.decode_oracle_v4_bin(bytes(buf))
    assert len(dec["prngSeeds"]) == 1
    assert dec["prngSeeds"][0]["effectiveSeed"] == 18 and dec["prngSeeds"][0]["overridden"] is True
    assert len(dec["prngDraws"]) == 1
    assert dec["prngDraws"][0]["callerVa"] == "0x0048ec70" and dec["prngDraws"][0]["value"] == 0xDEADBEEF
    assert len(dec["commandsInjected"]) == 2
    assert dec["commandsInjected"][0]["kind"] == "move" and dec["commandsInjected"][0]["accepted"] is True
    assert dec["commandsInjected"][1]["kind"] == "use_item" and dec["commandsInjected"][1]["accepted"] is True
    assert len(dec["evtTransitions"]) == 1
    assert dec["evtTransitions"][0]["index"] == 2 and dec["evtTransitions"][0]["tick"] == 20
    assert dec["evtTransitions"][0]["state"] == 1 and dec["evtTransitions"][0]["prevState"] == 0
    assert len(dec["sounds2d"]) == 1 and dec["sounds2d"][0]["soundId"] == 701
    assert len(dec["spellSounds"]) == 1 and dec["spellSounds"][0]["spellId"] == 71 and dec["spellSounds"][0]["cell"] == [10, 71, 4]
    assert len(dec["sounds3d"]) == 1 and dec["sounds3d"][0]["soundId"] == 384 and dec["sounds3d"][0]["dedupe"] is True
    assert len(dec["animSequences"]) == 1 and dec["animSequences"][0]["seq"] == 14 and dec["animSequences"][0]["speciesOrType"] == 10
    assert len(dec["effectPositions"]) == 1 and dec["effectPositions"][0]["spellId"] == 71 and dec["effectPositions"][0]["effectType"] == 2
    assert len(dec["terrainDeltas"]) == 1
    assert dec["terrainDeltas"][0] == {"tick": 10, "cell": [8, 50, 7], "prevKind": 120, "kind": 0, "prevFlags": 0x0180, "flags": 0}
    assert len(dec["worldObjectDeltas"]) == 1
    assert dec["worldObjectDeltas"][0] == {"tick": 12, "slot": 3, "objectId": 4, "event": "despawn", "cell": [14, 53, 4], "charges": 1}
    assert len(dec["fowHashes"]) == 1
    assert dec["fowHashes"][0] == {
        "tick": 15,
        "shroudHash": "0x12345678",
        "fowHash": "0x9abcdef0",
        "shroudExplored": 412,
        "fowLit": 520,
        "fowSubTick": 3,
        "localPlayer": 0,
        "visByOwner": [5, 2, 1, 0, 0, 0, 0, 0],
    }
    assert len(dec["terrainHashes"]) == 1
    assert dec["terrainHashes"][0] == {
        "tick": 16,
        "terrainHash": "0xaabbccdd",
        "rawKindHash": "0x11223344",
        "nonEmptyCells": 14200,
        "flaggedCells": 320,
        "kindSum": 987654,
        "mapDims": [64, 64, 8],
        "mutatedThisTick": 3,
    }
    assert len(dec["wizardStates"]) == 1
    assert dec["wizardStates"][0] == {
        "tick": 16,
        "owner": 0,
        "wizSlot": 0,
        "unlockedSpellCount": 5,
        "controlLimit": 8,
        "spellsHash": "0xcafebabe",
        "ingredientMask": 0x15,
        "talismanCounts": [2, 1, 3],
        "hasSpellbox": True,
        "talismanSlotsHash": "0xdeadc0de",
        "wizardXp": 450,
        "rangedCooldownRem": 12,
        "actionCooldown": 4,
        "painCooldown": 2,
    }
    assert len(dec["campaignStates"]) == 1
    assert dec["campaignStates"][0] == {
        "tick": 16,
        "ratingMax": 2400,
        "ratingEarned": 1200,
        "campaignFlagsHash": "0x13579bdf",
        "completedRegionsHash": "0x2468ace0",
        "worldBalance": -10,
        "regionId": 1,
        "difficulty": 2,
        "gameMode": 5,
        "activeFlagsCount": 3,
        "completedRegionsCount": 4,
        "realmCode": 1,
    }
    assert len(dec["diplomacyStates"]) == 1
    assert dec["diplomacyStates"][0] == {
        "tick": 16,
        "friendlyMask": "0x0000000000000201",
        "canViewMask": "0x0000000000000201",
        "allianceLockedHash": "0x55667788",
        "activeOwnersMask": 3,
        "friendlyDmgHash24": "0xabcdef",
    }
    assert len(dec["dangerHashes"]) == 1
    assert dec["dangerHashes"][0] == {
        "tick": 16,
        "dangerHash": "0x10203040",
        "deductionHash": "0x50607080",
        "dangerTotalsHash": "0x90a0b0c0",
        "deductionTotalsHash": "0xd0e0f001",
        "regionCount": 48,
        "nonZeroDangerRegions": 7,
        "nonZeroDeductRegions": 5,
        "nonZeroBaseRegions": 2,
    }
    assert len(dec["magicMistHashes"]) == 1
    assert dec["magicMistHashes"][0] == {
        "tick": 17,
        "geomHash": "0x29f409b4",
        "fullHash": "0xca032342",
        "activeCols": 9,
        "ttlSum": 5382,
        "activeFlag": True,
        "phase": 1,
        "reportedActive": 9,
        "cellCount": 6400,
    }
    assert len(dec["popTimersHashes"]) == 1
    assert dec["popTimersHashes"][0] == {
        "tick": 17,
        "timersHash": "0x80404384",
        "holdersHash": "0x20bf4089",
        "nextManaSpriteTick": 5000,
        "activeManaSprites": 3,
        "anchorCount": 6,
        "seenCount": 4,
        "scanCursor": 2,
        "maxManaSprites": 5,
        "manaSpriteRegenRate": 4000,
    }
    assert len(dec["effectPoolHashes"]) == 1
    assert dec["effectPoolHashes"][0] == {
        "tick": 17,
        "allHash": "0x11112222",
        "typeHistHash": "0x33334444",
        "coreHash": "0x55556666",
        "allCount": 12,
        "coreCount": 4,
        "distinctTypes": 3,
        "effectHighWater": 127,
        "fireCount": 2,
        "projectileCount": 1,
    }
    assert len(dec["doorTrapPortalStates"]) == 1
    assert dec["doorTrapPortalStates"][0] == {
        "tick": 17,
        "doorsHash": "0xaaaa1111",
        "trapsHash": "0xbbbb2222",
        "portalsHash": "0xcccc3333",
        "unlockedDoorCells": 6,
        "lockedDoorCells": 2,
        "trapTotal": 3,
        "trapActive": 1,
        "trapCompleted": 1,
        "openPortals": 1,
        "portalActiveFlag": True,
        "portalAuxCount": 4,
    }
    assert len(dec["orderRouteHashes"]) == 1
    assert dec["orderRouteHashes"][0] == {
        "tick": 17,
        "facingHash": "0xdead0001",
        "routeHash": "0xdead0002",
        "orderHash": "0xdead0003",
        "livingCount": 5,
        "routingCount": 2,
        "movingCount": 2,
        "orderedCreatures": 3,
        "totalOrders": 4,
        "followingCount": 1,
    }
    assert len(dec["ownerBrainHashes"]) == 1
    assert dec["ownerBrainHashes"][0] == {
        "tick": 17,
        "brainId": 1,
        "lockstepAvailable": True,
        "phase": 4,
        "clock": 17,
        "tasksHash": "0xa35bdb45",
        "kindHistHash": "0x8e9fb8f2",
        "sourceCount": 2,
        "activeTaskCount": 3,
        "pendingRootsCount": 1,
        "execPendingCount": 2,
        "specialQueues": [1, 0, 1],
        "nextSerialMod256": 5,
    }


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

    # Airborne transition divergence must be caught immediately
    air_w = copy.deepcopy(wine)
    air_n = copy.deepcopy(wine)
    for snap in air_w["simSnapshots"]:
        snap["creatures"][0]["airborne"] = False
    for snap in air_n["simSnapshots"]:
        snap["creatures"][0]["airborne"] = False
    air_n["simSnapshots"][2]["creatures"][0]["airborne"] = True
    d4 = micro_mod.diff_micro_traces(air_w, air_n)
    assert d4["exactMatch"] is False
    assert d4["firstDivergence"]["tick"] == 3 and d4["firstDivergence"]["field"] == "airborne"

    # Private OwnerBrain fuzzy-AI PRNG (0x006a29d8 <-> native stream="brain") draws must be
    # excluded from World PRNG diff by default, and diffed accurately when compare_brain_prng=True.
    brain_w = copy.deepcopy(wine)
    brain_n = copy.deepcopy(wine)
    brain_w["prngDraws"].append({"seq": 3, "tick": 3, "instance": "0x006a29d8", "callerVa": "0x0042888a", "value": 777})
    d_br_off = micro_mod.diff_micro_traces(brain_w, brain_n)
    assert d_br_off["exactMatch"] is True
    assert d_br_off["wineBrainPrngDrawsTotal"] == 1 and d_br_off["nativeBrainPrngDrawsTotal"] == 0
    d_br_cnt = micro_mod.diff_micro_traces(brain_w, brain_n, compare_brain_prng=True)
    assert d_br_cnt["exactMatch"] is False
    assert d_br_cnt["firstBrainPrngDivergence"]["tick"] == 3
    assert d_br_cnt["firstBrainPrngDivergence"]["category"] == "brain_prng"
    assert d_br_cnt["firstBrainPrngDivergence"]["field"] == "drawCount"
    assert d_br_cnt["firstBrainPrngDivergence"]["wineCallers"] == ["0x0042888a"]
    brain_n["prngDraws"].append({"seq": 3, "tick": 3, "stream": "brain", "value": 778})
    d_br_val = micro_mod.diff_micro_traces(brain_w, brain_n, compare_brain_prng=True)
    assert d_br_val["exactMatch"] is False
    assert d_br_val["firstBrainPrngDivergence"]["field"] == "draw[0].value"
    assert d_br_val["firstBrainPrngDivergence"]["wineCallerVa"] == "0x0042888a"
    brain_n["prngDraws"][-1]["value"] = 777
    d_br_ok = micro_mod.diff_micro_traces(brain_w, brain_n, compare_brain_prng=True)
    assert d_br_ok["exactMatch"] is True and d_br_ok["firstBrainPrngDivergence"] is None

    # Exact per-tick status timer divergence (even when statusMask bits match!) must be caught
    st_w = copy.deepcopy(wine)
    st_n = copy.deepcopy(wine)
    base_st = {
        "stone": 0, "invisibility": 0, "ironSkin": 0, "bloodLust": 0, "earthbind": 0,
        "onFire": 0, "haste": 15, "slow": 0, "fear": 0, "levitate": 0, "poison": 0,
        "pestilence": False, "lucifer": False,
    }
    st_w["simSnapshots"][1]["creatures"][0]["statuses"] = dict(base_st)
    st_n["simSnapshots"][1]["creatures"][0]["statuses"] = {**base_st, "haste": 14}
    d_st = micro_mod.diff_micro_traces(st_w, st_n, compare_status_timers=True)
    assert d_st["exactMatch"] is False
    assert d_st["firstStatusTimerDivergence"]["tick"] == 2
    assert d_st["firstStatusTimerDivergence"]["field"] == "statuses.haste"
    assert micro_mod.diff_micro_traces(st_w, st_n, compare_status_timers=False)["exactMatch"] is True

    # World summary PoP occupancy divergence must be caught when compare_world_summary=True
    ws_w = copy.deepcopy(wine)
    ws_n = copy.deepcopy(wine)
    ws_w["simSnapshots"][2]["totalOccupiedPoP"] = 1
    ws_n["simSnapshots"][2]["totalOccupiedPoP"] = 0
    ws_w["simSnapshots"][2]["popByOwner"] = [1, 0, 0, 0, 0, 0, 0, 0]
    ws_n["simSnapshots"][2]["popByOwner"] = [0, 0, 0, 0, 0, 0, 0, 0]
    d_ws = micro_mod.diff_micro_traces(ws_w, ws_n, compare_world_summary=True)
    assert d_ws["exactMatch"] is False
    assert d_ws["firstStateDivergence"]["tick"] == 3 and d_ws["firstStateDivergence"]["field"] == "totalOccupiedPoP"

    # Optional spell-sound and active-effect spellId diffs must localize exact tick
    se_w = copy.deepcopy(wine)
    se_n = copy.deepcopy(wine)
    se_w["spellSounds"] = [{"tick": 2, "spellId": 71}]
    se_n["spellSounds"] = [{"tick": 2, "spellId": 72}]
    se_w["effectPositions"] = [{"tick": 3, "spellId": 71}]
    se_n["effectPositions"] = []
    assert micro_mod.diff_micro_traces(se_w, se_n)["exactMatch"] is True
    d_ss = micro_mod.diff_micro_traces(se_w, se_n, compare_spell_sounds=True)
    assert d_ss["exactMatch"] is False and d_ss["firstSoundDivergence"]["tick"] == 2
    d_ef = micro_mod.diff_micro_traces(se_w, se_n, compare_effects=True)
    assert d_ef["exactMatch"] is False and d_ef["firstEffectDivergence"]["tick"] == 3

    # Optional per-tick terrain/door/hazard & WorldObject/artifact delta diffs
    wd_w = copy.deepcopy(wine)
    wd_n = copy.deepcopy(wine)
    wd_w["terrainDeltas"] = [{"tick": 2, "cell": [8, 50, 7], "prevKind": 120, "kind": 0, "prevFlags": 0x0180, "flags": 0}]
    wd_n["terrainDeltas"] = [{"tick": 2, "cell": [8, 50, 7], "prevKind": 120, "kind": 0, "prevFlags": 0x0180, "flags": 0x4000}]
    wd_w["worldObjectDeltas"] = [{"tick": 3, "slot": 0, "objectId": 4, "event": "despawn", "cell": [14, 53, 4]}]
    wd_n["worldObjectDeltas"] = [{"tick": 3, "slot": 5, "objectId": 4, "event": "despawn", "cell": [14, 53, 4]}]
    assert micro_mod.diff_micro_traces(wd_w, wd_n)["exactMatch"] is True
    d_td = micro_mod.diff_micro_traces(wd_w, wd_n, compare_world_deltas=True)
    assert d_td["exactMatch"] is False
    assert d_td["firstWorldDeltaDivergence"]["tick"] == 2
    assert d_td["firstWorldDeltaDivergence"]["category"] == "terrain_delta"
    assert d_td["firstWorldDeltaDivergence"]["cell"] == [8, 50, 7]
    # Matching terrain delta + slot-independent matching worldObject despawn must pass
    wd_n["terrainDeltas"][0]["flags"] = 0
    assert micro_mod.diff_micro_traces(wd_w, wd_n, compare_world_deltas=True)["exactMatch"] is True
    # Missing artifact pickup/despawn must be caught at exact tick 3
    wd_n["worldObjectDeltas"] = []
    d_wo = micro_mod.diff_micro_traces(wd_w, wd_n, compare_world_deltas=True)
    assert d_wo["exactMatch"] is False
    assert d_wo["firstWorldDeltaDivergence"]["tick"] == 3
    assert d_wo["firstWorldDeltaDivergence"]["category"] == "world_object"

    # Optional full trajectory effectPositions comparison (effectType, spellId, cell[, fine])
    ep_w = copy.deepcopy(wine)
    ep_n = copy.deepcopy(wine)
    ep_w["effectPositions"] = [
        {"tick": 2, "effectType": 30, "spellId": 85, "cell": [8, 67, 6], "fine": [272, 2160, 97]},
        {"tick": 2, "effectType": 14, "spellId": 58, "cell": [1, 1, 1], "fine": [48, 48, 24]},
    ]
    ep_n["effectPositions"] = [
        {"tick": 2, "effectType": 30, "spellId": 85, "cell": [10, 68, 5], "fine": [336, 2192, 92]},
    ]
    # Default mode ignores effectPositions; opt-in catches exact cell divergence (and ignores ET 14 cap)
    assert micro_mod.diff_micro_traces(ep_w, ep_n)["exactMatch"] is True
    d_ep = micro_mod.diff_micro_traces(ep_w, ep_n, compare_effect_positions=True)
    assert d_ep["exactMatch"] is False
    assert d_ep["firstEffectPosDivergence"]["tick"] == 2
    assert d_ep["firstEffectPosDivergence"]["category"] == "effect_pos"
    assert d_ep["firstEffectPosDivergence"]["field"] == "effectPositions"
    # Matching cells with differing fine coords passes without compare_fine and fails with compare_fine
    ep_n["effectPositions"][0]["cell"] = [8, 67, 6]
    ep_n["effectPositions"][0]["fine"] = [272, 2160, 98]
    assert micro_mod.diff_micro_traces(ep_w, ep_n, compare_effect_positions=True)["exactMatch"] is True
    d_epf = micro_mod.diff_micro_traces(ep_w, ep_n, compare_fine=True, compare_effect_positions=True)
    assert d_epf["exactMatch"] is False
    assert d_epf["firstEffectPosDivergence"]["field"] == "effectPositionsFine"
    ep_n["effectPositions"][0]["fine"] = [272, 2160, 97]
    assert micro_mod.diff_micro_traces(ep_w, ep_n, compare_fine=True, compare_effect_positions=True)["exactMatch"] is True

    # Optional creature body animSequences comparison (ownerKind=1, fieldOff=0xb0=176, slot-independent)
    an_w = copy.deepcopy(wine)
    an_n = copy.deepcopy(wine)
    an_w["animSequences"] = [
        {"tick": 2, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 68},
        {"tick": 2, "ownerKind": 2, "fieldOff": 352, "slot": 5, "seq": 999},  # effect ANI ignored
    ]
    an_n["simSnapshots"][1]["creatures"][0]["animSeq"] = 64
    an_n["animSequences"] = [{"tick": 2, "ownerKind": 1, "fieldOff": 176, "slot": 0, "seq": 64}]
    assert micro_mod.diff_micro_traces(an_w, an_n)["exactMatch"] is True
    d_an = micro_mod.diff_micro_traces(an_w, an_n, compare_anim_sequences=True)
    assert d_an["exactMatch"] is False
    assert d_an["firstAnimDivergence"]["tick"] == 2
    assert d_an["firstAnimDivergence"]["category"] == "anim"
    assert d_an["firstAnimDivergence"]["field"] == "bodyAnimSeq"
    assert d_an["firstAnimDivergence"]["wine"] == 68 and d_an["firstAnimDivergence"]["native"] == 64
    an_n["simSnapshots"][1]["creatures"][0]["animSeq"] = 68
    an_n["animSequences"][0]["seq"] = 68
    assert micro_mod.diff_micro_traces(an_w, an_n, compare_anim_sequences=True)["exactMatch"] is True

    # Optional direct gameplay sounds2d comparison (1044 portal open, 802 item add; filters 3D/footstep/ambient/UI)
    s2_w = copy.deepcopy(wine)
    s2_n = copy.deepcopy(wine)
    s2_w["sounds2d"] = [
        {"tick": 2, "soundId": 701, "callerVa": "0x005713bd"},  # PlaySound3D forwarder ignored
        {"tick": 2, "soundId": 500, "callerVa": "0x00571085"},  # footstep helper ignored
        {"tick": 2, "soundId": 721, "callerVa": "0x004ff3dc"},  # ambient loop ignored
        {"tick": 2, "soundId": 801, "callerVa": "0x004ceef2"},  # UI click ignored
        {"tick": 2, "soundId": 808, "callerVa": "0x004da059"},  # UI dialogue scroll ignored
        {"tick": 3, "soundId": 1044, "callerVa": "0x00496741"},  # Portal open (gameplay!)
    ]
    s2_n["sounds2d"] = []
    assert micro_mod.diff_micro_traces(s2_w, s2_n)["exactMatch"] is True
    d_s2 = micro_mod.diff_micro_traces(s2_w, s2_n, compare_sounds_2d=True)
    assert d_s2["exactMatch"] is False
    assert d_s2["firstSound2dDivergence"]["tick"] == 3
    assert d_s2["firstSound2dDivergence"]["wine"] == [1044]
    assert d_s2["firstSound2dDivergence"]["native"] == []
    s2_n["sounds2d"] = [{"tick": 3, "soundId": 1044, "source": "portal_open"}]
    assert micro_mod.diff_micro_traces(s2_w, s2_n, compare_sounds_2d=True)["exactMatch"] is True

    # Optional per-tick FOW grid hash & per-owner visibility comparison (REC_FOW_HASH)
    fw_w = copy.deepcopy(wine)
    fw_n = copy.deepcopy(wine)
    base_fow = {
        "tick": 2,
        "shroudHash": "0x11223344",
        "fowHash": "0x55667788",
        "shroudExplored": 412,
        "fowLit": 520,
        "fowSubTick": 1,
        "localPlayer": 0,
        "visByOwner": [3, 1, 0, 0, 0, 0, 0, 0],
    }
    fw_w["fowHashes"] = [dict(base_fow)]
    fw_n["fowHashes"] = [dict(base_fow)]
    assert micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)["exactMatch"] is True
    fw_n["fowHashes"][0]["shroudHash"] = "0xdeadbeef"
    fw_n["fowHashes"][0]["shroudExplored"] = 498
    assert micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=False)["exactMatch"] is True
    d_fw_sh = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
    assert d_fw_sh["exactMatch"] is False
    assert d_fw_sh["firstFowDivergence"]["tick"] == 2
    assert d_fw_sh["firstFowDivergence"]["field"] == "shroudGrid"
    assert d_fw_sh["firstFowDivergence"]["wine"]["explored"] == 412
    assert d_fw_sh["firstFowDivergence"]["native"]["explored"] == 498
    fw_n["fowHashes"][0]["shroudHash"] = base_fow["shroudHash"]
    fw_n["fowHashes"][0]["shroudExplored"] = base_fow["shroudExplored"]
    fw_n["fowHashes"][0]["visByOwner"] = [4, 1, 0, 0, 0, 0, 0, 0]
    d_fw_vis = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
    assert d_fw_vis["exactMatch"] is False
    assert d_fw_vis["firstFowDivergence"]["field"] == "visByOwner"
    fw_n["fowHashes"][0]["visByOwner"] = list(base_fow["visByOwner"])
    fw_n["fowHashes"][0]["fowHash"] = "0xbad00001"
    d_fw_fg = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
    assert d_fw_fg["exactMatch"] is False
    assert d_fw_fg["firstFowDivergence"]["field"] == "fowGrid"
    # Non-light ballistic projectiles (ET 1 STRAIGHTTHROW, ET 5 INDIRECTTHROW, ET 47 BURY)
    # MUST NOT suppress fowHash mismatches!
    for non_light_et in (1, 5, 47):
        fw_w["effectPositions"] = [{"tick": 2, "effectType": non_light_et, "spellId": 94, "cell": [10, 10, 4]}]
        d_fw_nl = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
        assert d_fw_nl["exactMatch"] is False and d_fw_nl["firstFowDivergence"]["field"] == "fowGrid", (
            f"non-light ET {non_light_et} must not mask fowGrid mismatch"
        )
    # Active dynamic-light effect in the current FOW sweep window allows mid-sweep
    # (fowSubTick != 0) fowHash/extra-lit blend when w_lit >= n_lit, while still
    # catching non-light effects mid-sweep, w_lit < n_lit mid-sweep, and any
    # fowLit or fowHash mismatch on commit subTick == 0.
    fw_w["effectPositions"] = [{"tick": 2, "effectType": 77, "spellId": 41, "cell": [10, 10, 4]}]
    d_fw_nonlight = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
    assert d_fw_nonlight["exactMatch"] is False
    assert d_fw_nonlight["firstFowDivergence"]["field"] == "fowGrid"
    fw_w["effectPositions"] = [{"tick": 2, "effectType": 13, "spellId": 71, "cell": [10, 10, 4]}]
    assert micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)["exactMatch"] is True
    fw_n["fowHashes"][0]["fowLit"] = 519  # w_lit(520) >= n_lit(519) on subTick=1 -> allowed
    assert micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)["exactMatch"] is True
    fw_n["fowHashes"][0]["fowLit"] = 521  # w_lit(520) < n_lit(521) -> caught!
    d_fw_lit = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
    assert d_fw_lit["exactMatch"] is False
    assert d_fw_lit["firstFowDivergence"]["field"] == "fowGrid"
    # On commit subTick == 0, even with an active dynamic-light effect and matching
    # fowLit, a fowHash mismatch MUST be caught immediately.
    fw_w["fowHashes"][0]["fowSubTick"] = 0
    fw_n["fowHashes"][0]["fowSubTick"] = 0
    fw_n["fowHashes"][0]["fowLit"] = base_fow["fowLit"]
    d_fw_sub0_hash = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
    assert d_fw_sub0_hash["exactMatch"] is False
    assert d_fw_sub0_hash["firstFowDivergence"]["field"] == "fowGrid"
    fw_n["fowHashes"][0]["fowLit"] = 519
    d_fw_sub0 = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
    assert d_fw_sub0["exactMatch"] is False
    assert d_fw_sub0["firstFowDivergence"]["field"] == "fowGrid"
    # .sav cutover FOW phase desync: require_fow_subtick_sync catches immediate
    # subTick mismatch; without it, once phases align on any tick, any subsequent
    # subTick drift must be caught rather than silently skipped.
    fw_sync_w = copy.deepcopy(wine)
    fw_sync_n = copy.deepcopy(wine)
    fw_sync_w["fowHashes"] = [
        dict(base_fow, tick=2, fowSubTick=2),
        dict(base_fow, tick=3, fowSubTick=3),
    ]
    fw_sync_n["fowHashes"] = [
        dict(base_fow, tick=2, fowSubTick=5),
        dict(base_fow, tick=3, fowSubTick=6),
    ]
    d_sync_strict = micro_mod.diff_micro_traces(
        fw_sync_w, fw_sync_n, min_tick=2, compare_fow=True, require_fow_subtick_sync=True,
    )
    assert d_sync_strict["exactMatch"] is False
    assert d_sync_strict["firstFowDivergence"]["field"] == "fowGrid"
    # Unaligned .sav cutover (no require_fow_subtick_sync): aligns on tick 2, then
    # drifts on tick 3 -> MUST catch the drift on tick 3.
    fw_sync_n["fowHashes"][0]["fowSubTick"] = 2
    d_sync_drift = micro_mod.diff_micro_traces(
        fw_sync_w, fw_sync_n, min_tick=2, compare_fow=True, require_fow_subtick_sync=False,
    )
    assert d_sync_drift["exactMatch"] is False
    assert d_sync_drift["firstFowDivergence"]["tick"] == 3
    assert d_sync_drift["firstFowDivergence"]["field"] == "fowGrid"
    # Dead-player spectator camera (localPlayer == 15): skips shroudGrid/fowGrid
    # camera-disc reveal mismatch while still enforcing visByOwner.
    fw_w["fowHashes"][0]["localPlayer"] = 15
    fw_n["fowHashes"][0]["localPlayer"] = 15
    fw_n["fowHashes"][0]["shroudHash"] = "0xdeadbeef"
    assert micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)["exactMatch"] is True
    fw_n["fowHashes"][0]["visByOwner"] = [9, 1, 0, 0, 0, 0, 0, 0]
    d_fw_spec_vis = micro_mod.diff_micro_traces(fw_w, fw_n, compare_fow=True)
    assert d_fw_spec_vis["exactMatch"] is False
    assert d_fw_spec_vis["firstFowDivergence"]["field"] == "visByOwner"

    # AI-duel Apprentice/Initiate (difficulty 0/1) opening window caps at first
    # 0x006a29d8 0x0040ed48 AI jitter draw rather than hardcoded 3 ticks.
    fuzz_mod = load_mod("fuzz_micro_test", "tools/fuzz-pe32-micro-diff.py")
    ai_arena = fuzz_mod.ARENAS["medieval16_overlord_finale_clash"]
    ai_case = fuzz_mod.FuzzCase(
        name="unit_ai_jitter", arena="medieval16_overlord_finale_clash",
        difficulty=1, seed=728, ticks=3, commands="",
    )
    ai_w = copy.deepcopy(wine)
    ai_n = copy.deepcopy(wine)
    # Diverge at tick 3 (after tick-2 0x0040ed48 jitter), while ticks 1..2 match.
    ai_w["prngDraws"] = [
        {"tick": 2, "instance": "0x006a29d8", "callerVa": "0x0040ed48", "value": 12345},
    ]
    ai_n["simSnapshots"][2]["creatures"][0]["cell"] = [12, 70, 4]
    ai_res = fuzz_mod.evaluate_ai_duel_parity(ai_w, ai_n, micro_mod=micro_mod, arena=ai_arena, case=ai_case)
    assert ai_res["openingTicks"] == 1 and ai_res["openingExact"] is True, f"AI jitter cap failed: {ai_res}"

    # .sav cutover (min_tick=2): pre-cutover inventory deltas fold into baseline and
    # post-cutover totalExperience compares only the XP delta earned at ticks >= min_tick.
    sav_w = copy.deepcopy(wine)
    sav_n = copy.deepcopy(wine)
    sav_w["playerItems"] = [
        {"tick": 1, "source": "inventory", "slotOrIndex": 0, "itemId": 60, "charges": 1},
        {"tick": 3, "source": "inventory_clear", "slotOrIndex": 0, "itemId": 60, "charges": 0},
    ]
    sav_n["playerItems"] = [
        {"tick": 2, "source": "inventory", "slotOrIndex": 0, "itemId": 60, "charges": 1},
        {"tick": 3, "source": "inventory_clear", "slotOrIndex": 0, "itemId": 60, "charges": 0},
    ]
    sav_w["totalExperience"] = 150
    sav_w["missionMilestones"] = [
        {"tick": 1, "totalExperience": 100},
        {"tick": 3, "totalExperience": 150},
    ]
    sav_n["totalExperience"] = 50
    d_sav_ok = micro_mod.diff_micro_traces(
        sav_w, sav_n, min_tick=2, compare_inventory=True, compare_evt=True,
    )
    assert d_sav_ok["exactMatch"] is True, f"sav cutover fold failed: {d_sav_ok['firstDivergence']}"
    sav_n["totalExperience"] = 40
    d_sav_xp = micro_mod.diff_micro_traces(
        sav_w, sav_n, min_tick=2, compare_inventory=True, compare_evt=True,
    )
    assert d_sav_xp["exactMatch"] is False
    assert d_sav_xp["firstEvtDivergence"]["field"] == "totalExperience"

    # Optional per-tick 3D terrain grid checksum comparison (REC_TERRAIN_HASH)
    th_w = copy.deepcopy(wine)
    th_n = copy.deepcopy(wine)
    base_th = {
        "tick": 2,
        "terrainHash": "0x11223344",
        "rawKindHash": "0x55667788",
        "nonEmptyCells": 14200,
        "flaggedCells": 320,
        "kindSum": 987654,
        "mapDims": [64, 64, 8],
        "mutatedThisTick": 0,
    }
    th_w["terrainHashes"] = [dict(base_th)]
    th_n["terrainHashes"] = [dict(base_th)]
    assert micro_mod.diff_micro_traces(th_w, th_n, compare_terrain_hash=True)["exactMatch"] is True
    th_n["terrainHashes"][0]["terrainHash"] = "0xdeadbeef"
    assert micro_mod.diff_micro_traces(th_w, th_n, compare_terrain_hash=False)["exactMatch"] is True
    d_th = micro_mod.diff_micro_traces(th_w, th_n, compare_terrain_hash=True)
    assert d_th["exactMatch"] is False
    assert d_th["firstTerrainHashDivergence"]["tick"] == 2
    assert d_th["firstTerrainHashDivergence"]["category"] == "terrain_hash"
    assert d_th["firstTerrainHashDivergence"]["field"] == "terrainGrid"

    # Optional per-tick wizard spellbook/cooldown/ingredient/talisman/XP & campaign carry-over comparison
    ws_w2 = copy.deepcopy(wine)
    ws_n2 = copy.deepcopy(wine)
    base_ws = {
        "tick": 2,
        "owner": 0,
        "wizSlot": 0,
        "unlockedSpellCount": 3,
        "controlLimit": 8,
        "spellsHash": "0x12345678",
        "ingredientMask": 7,
        "talismanCounts": [1, 1, 1],
        "hasSpellbox": True,
        "talismanSlotsHash": "0x87654321",
        "wizardXp": 100,
        "rangedCooldownRem": 5,
        "actionCooldown": 0,
        "painCooldown": 0,
    }
    base_cs = {
        "tick": 2,
        "ratingMax": 2400,
        "ratingEarned": 1200,
        "campaignFlagsHash": "0x11111111",
        "completedRegionsHash": "0x22222222",
        "worldBalance": -5,
        "regionId": 1,
        "difficulty": 1,
        "gameMode": 5,
        "activeFlagsCount": 2,
        "completedRegionsCount": 3,
        "realmCode": 0,
    }
    ws_w2["wizardStates"] = [dict(base_ws)]
    ws_n2["wizardStates"] = [dict(base_ws)]
    ws_w2["campaignStates"] = [dict(base_cs)]
    ws_n2["campaignStates"] = [dict(base_cs)]
    assert micro_mod.diff_micro_traces(ws_w2, ws_n2, compare_wizard_state=True)["exactMatch"] is True
    for bad_field, bad_val in (
        ("spellsHash", "0xbad00001"),
        ("ingredientMask", 15),
        ("talismanCounts", [2, 1, 1]),
        ("talismanSlotsHash", "0xbad00002"),
        ("wizardXp", 150),
        ("rangedCooldownRem", 4),
    ):
        cand_n = copy.deepcopy(ws_n2)
        cand_n["wizardStates"][0][bad_field] = bad_val
        assert micro_mod.diff_micro_traces(ws_w2, cand_n, compare_wizard_state=False)["exactMatch"] is True
        d_ws2 = micro_mod.diff_micro_traces(ws_w2, cand_n, compare_wizard_state=True)
        assert d_ws2["exactMatch"] is False
        assert d_ws2["firstWizardStateDivergence"]["tick"] == 2
        assert d_ws2["firstWizardStateDivergence"]["field"] == bad_field
    for bad_cfield, bad_cval in (
        ("ratingEarned", 1400),
        ("campaignFlagsHash", "0xbad00003"),
        ("completedRegionsHash", "0xbad00004"),
        ("worldBalance", 10),
    ):
        cand_n = copy.deepcopy(ws_n2)
        cand_n["campaignStates"][0][bad_cfield] = bad_cval
        d_cs = micro_mod.diff_micro_traces(ws_w2, cand_n, compare_wizard_state=True)
        assert d_cs["exactMatch"] is False
        assert d_cs["firstWizardStateDivergence"]["category"] == "campaign_state"
        assert d_cs["firstWizardStateDivergence"]["field"] == bad_cfield

    # Optional per-tick diplomacy matrix & regional danger checksum comparison
    dd_w = copy.deepcopy(wine)
    dd_n = copy.deepcopy(wine)
    base_dip = {
        "tick": 2,
        "friendlyMask": "0x0000000000000201",
        "canViewMask": "0x0000000000000201",
        "allianceLockedHash": "0x55667788",
        "activeOwnersMask": 3,
        "friendlyDmgHash24": "0xabcdef",
    }
    base_dng = {
        "tick": 2,
        "dangerHash": "0x10203040",
        "deductionHash": "0x50607080",
        "dangerTotalsHash": "0x90a0b0c0",
        "deductionTotalsHash": "0xd0e0f001",
        "regionCount": 48,
        "nonZeroDangerRegions": 7,
        "nonZeroDeductRegions": 5,
        "nonZeroBaseRegions": 2,
    }
    dd_w["diplomacyStates"] = [dict(base_dip)]
    dd_n["diplomacyStates"] = [dict(base_dip)]
    dd_w["dangerHashes"] = [dict(base_dng)]
    dd_n["dangerHashes"] = [dict(base_dng)]
    assert micro_mod.diff_micro_traces(dd_w, dd_n, compare_diplomacy_danger=True)["exactMatch"] is True
    for bad_df, bad_dv in (
        ("friendlyMask", "0x0000000000000303"),
        ("canViewMask", "0x0000000000000303"),
        ("allianceLockedHash", "0xbad00005"),
        ("friendlyDmgHash24", "0x123456"),
    ):
        cand_n = copy.deepcopy(dd_n)
        cand_n["diplomacyStates"][0][bad_df] = bad_dv
        assert micro_mod.diff_micro_traces(dd_w, cand_n, compare_diplomacy_danger=False)["exactMatch"] is True
        d_dip = micro_mod.diff_micro_traces(dd_w, cand_n, compare_diplomacy_danger=True)
        assert d_dip["exactMatch"] is False
        assert d_dip["firstDiplomacyDivergence"]["category"] == "diplomacy"
        assert d_dip["firstDiplomacyDivergence"]["field"] == bad_df
    for bad_gf, bad_gv in (
        ("regionCount", 47),
        ("dangerHash", "0xbad00006"),
        ("deductionHash", "0xbad00007"),
        ("dangerTotalsHash", "0xbad00008"),
        ("deductionTotalsHash", "0xbad00009"),
    ):
        cand_n = copy.deepcopy(dd_n)
        cand_n["dangerHashes"][0][bad_gf] = bad_gv
        d_dng = micro_mod.diff_micro_traces(dd_w, cand_n, compare_diplomacy_danger=True)
        assert d_dng["exactMatch"] is False
        assert d_dng["firstDangerDivergence"]["category"] == "danger"
        assert d_dng["firstDangerDivergence"]["field"] == bad_gf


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
    d = micro_mod.diff_micro_traces(
        t1, t2, max_ticks=sc["ticks"], compare_fine=True,
        compare_effect_positions=True, compare_anim_sequences=True, compare_sounds_2d=True,
        compare_terrain_hash=True, compare_wizard_state=True, compare_diplomacy_danger=True,
        compare_magic_mist=True, compare_pop_timers=True, compare_effect_pool=True,
        compare_door_trap_portal=True, compare_order_route=True, compare_owner_brain=True,
    )
    assert d["exactMatch"] is True, f"Native micro-diff non-deterministic: {d['firstDivergence']}"
    assert len(t1.get("animSequences") or []) > 0, "expected native animSequences telemetry"
    assert len(t1.get("terrainHashes") or []) == sc["ticks"], "expected per-tick terrainHashes"
    assert len(t1.get("wizardStates") or []) >= sc["ticks"], "expected per-tick wizardStates"
    assert len(t1.get("campaignStates") or []) == sc["ticks"], "expected per-tick campaignStates"
    assert len(t1.get("diplomacyStates") or []) == sc["ticks"], "expected per-tick diplomacyStates"
    assert len(t1.get("dangerHashes") or []) == sc["ticks"], "expected per-tick dangerHashes"
    assert len(t1.get("magicMistHashes") or []) == sc["ticks"], "expected per-tick magicMistHashes"
    assert len(t1.get("popTimersHashes") or []) == sc["ticks"], "expected per-tick popTimersHashes"
    assert len(t1.get("effectPoolHashes") or []) == sc["ticks"], "expected per-tick effectPoolHashes"
    assert len(t1.get("doorTrapPortalStates") or []) == sc["ticks"], "expected per-tick doorTrapPortalStates"
    assert len(t1.get("orderRouteHashes") or []) == sc["ticks"], "expected per-tick orderRouteHashes"
    assert len(t1.get("ownerBrainHashes") or []) == 2 * sc["ticks"], "expected 2 per-tick ownerBrainHashes"
    assert d["terrainHashTicksCompared"] == sc["ticks"]
    assert d["wizardStateTicksCompared"] == sc["ticks"]
    assert d["diplomacyTicksCompared"] == sc["ticks"]
    assert d["dangerTicksCompared"] == sc["ticks"]
    assert d["magicMistTicksCompared"] == sc["ticks"]
    assert d["popTimersTicksCompared"] == sc["ticks"]
    assert d["effectPoolTicksCompared"] == sc["ticks"]
    assert d["doorTrapPortalTicksCompared"] == sc["ticks"]
    assert d["orderRouteTicksCompared"] == sc["ticks"]
    assert d["ownerBrainTicksCompared"] == sc["ticks"]
    assert d["ticksCompared"] == sc["ticks"]
    assert len(t1["commandsInjected"]) == 3
    assert all(c["accepted"] for c in t1["commandsInjected"])


def test_sim_channels_37_to_42_mutations(micro_mod):
    """Exact match and 1-field mutation controls for simulation channels 37..42."""
    base = {
        "simSnapshots": [
            {
                "tick": t, "maxPoP": 1,
                "creatures": [
                    {"slot": 0, "species": 0, "owner": 0, "hp": 400, "manaFp8": 12800,
                     "cell": [10, 10, 0], "onPoP": 0, "behavior": 1, "action": 0,
                     "targetSlot": -1, "statusMask": 0, "magicResist": 25},
                ],
            }
            for t in (1, 2, 3)
        ],
        "prngDraws": [],
        "magicMistHashes": [
            {"tick": t, "geomHash": "0x29f409b4", "fullHash": "0xca032342",
             "activeCols": 1, "ttlSum": 600, "activeFlag": True, "phase": t & 1,
             "reportedActive": 1, "cellCount": 6400}
            for t in (1, 2, 3)
        ],
        "popTimersHashes": [
            {"tick": t, "timersHash": "0x80404384", "holdersHash": "0x20bf4089",
             "nextManaSpriteTick": 5000, "activeManaSprites": 0, "anchorCount": 0,
             "seenCount": 1, "scanCursor": t, "maxManaSprites": 0, "manaSpriteRegenRate": 5000}
            for t in (1, 2, 3)
        ],
        "effectPoolHashes": [
            {"tick": t, "allHash": "0x11112222", "typeHistHash": "0x33334444",
             "coreHash": "0x55556666", "allCount": 2, "coreCount": 1,
             "distinctTypes": 2, "effectHighWater": 10, "fireCount": 0, "projectileCount": 1}
            for t in (1, 2, 3)
        ],
        "doorTrapPortalStates": [
            {"tick": t, "doorsHash": "0xaaaa1111", "trapsHash": "0xbbbb2222",
             "portalsHash": "0x00000000", "unlockedDoorCells": 4, "lockedDoorCells": 2,
             "trapTotal": 1, "trapActive": 0, "trapCompleted": 0, "openPortals": 0,
             "portalActiveFlag": False, "portalAuxCount": 0}
            for t in (1, 2, 3)
        ],
        "orderRouteHashes": [
            {"tick": t, "facingHash": "0xdead0001", "routeHash": "0xdead0002",
             "orderHash": "0xdead0003", "livingCount": 1, "routingCount": 1,
             "movingCount": 1, "orderedCreatures": 1, "totalOrders": 1, "followingCount": 0}
            for t in (1, 2, 3)
        ],
        "ownerBrainHashes": [
            {"tick": t, "brainId": b, "lockstepAvailable": True, "phase": 0, "clock": t,
             "tasksHash": "0x235cfb28", "kindHistHash": "0xc86f3ce4", "sourceCount": 1,
             "activeTaskCount": 1, "pendingRootsCount": 0, "execPendingCount": 0,
             "specialQueues": [0, 0, 0], "nextSerialMod256": 1}
            for t in (1, 2, 3)
            for b in (0, 1)
        ],
    }
    kw = dict(
        max_ticks=3, compare_prng=False, compare_fine=False, compare_world_summary=False,
        compare_magic_mist=True, compare_pop_timers=True, compare_effect_pool=True,
        compare_door_trap_portal=True, compare_order_route=True, compare_owner_brain=True,
    )
    ok = micro_mod.diff_micro_traces(base, copy.deepcopy(base), **kw)
    assert ok["exactMatch"] is True, ok
    for ck in ("magicMistTicksCompared", "popTimersTicksCompared", "effectPoolTicksCompared",
               "doorTrapPortalTicksCompared", "orderRouteTicksCompared", "ownerBrainTicksCompared"):
        assert ok[ck] == 3, (ck, ok[ck])

    # 1-field mutation in each of the 6 channels must be caught at the exact tick & field
    for list_key, idx, field, bad_val, res_key, exp_tick in (
        ("magicMistHashes", 1, "geomHash", "0xbad00002", "firstMagicMistDivergence", 2),
        ("popTimersHashes", 2, "timersHash", "0xbad00003", "firstPopTimersDivergence", 3),
        ("effectPoolHashes", 1, "coreHash", "0xbad00004", "firstEffectPoolDivergence", 2),
        ("doorTrapPortalStates", 2, "doorsHash", "0xbad00005", "firstDoorTrapPortalDivergence", 3),
        ("orderRouteHashes", 0, "facingHash", "0xbad00006", "firstOrderRouteDivergence", 1),
        ("ownerBrainHashes", 3, "tasksHash", "0xbad00007", "firstOwnerBrainDivergence", 2),
    ):
        mut = copy.deepcopy(base)
        mut[list_key][idx][field] = bad_val
        r = micro_mod.diff_micro_traces(base, mut, **kw)
        assert r["exactMatch"] is False, (list_key, field)
        assert r[res_key] is not None and r[res_key]["tick"] == exp_tick and r[res_key]["field"] == field, r[res_key]

    # Non-lockstep ownerBrainHashes (lockstepAvailable=False on native): skips detailed task-hash diffs cleanly
    non_ls = copy.deepcopy(base)
    for row in non_ls["ownerBrainHashes"]:
        row["lockstepAvailable"] = False
        row["tasksHash"] = "0x00000000"
        row["activeTaskCount"] = 0
    r_nls = micro_mod.diff_micro_traces(base, non_ls, **kw)
    assert r_nls["exactMatch"] is True and r_nls["ownerBrainTicksCompared"] == 3, r_nls


def test_native_status_poison_corpse_dragon_mechanics(micro_mod):
    """Verify EVT status timers, poison DoT cadence, Redcap corpse blood-sipping, and 2x2 Dragon melee."""
    # 1. EVT status timers: Invisibility(1), IronSkin(2), Bloodlust(4), Haste(64) -> mask 71 at tick 1, 0 by tick 20
    sc = micro_mod.MICRO_SCENARIOS["celtic1_status_timers"]
    st = v4.run_native_micro_diff(
        realm=sc["realm"], region_id=sc["regionId"], seed=sc["seed"], ticks=sc["ticks"],
        script_override=sc["customScript"], command_script=sc["commands"],
    )
    redcap_t1 = [c for c in st["simSnapshots"][0]["creatures"] if c["species"] == 10][0]
    redcap_t25 = [c for c in st["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert redcap_t1["statusMask"] == (1 | 2 | 4 | 64), f"unexpected tick-1 statusMask: {redcap_t1['statusMask']}"
    assert "statuses" in redcap_t1 and redcap_t1["statuses"]["haste"] > 0 and redcap_t1["statuses"]["bloodLust"] > 0
    assert redcap_t25["statusMask"] == 0, f"expected expired statusMask at tick 25, got {redcap_t25['statusMask']}"
    assert redcap_t25["statuses"]["haste"] == 0 and redcap_t25["statuses"]["invisibility"] == 0
    assert redcap_t25["cell"] != redcap_t1["cell"], "hasted Redcap did not advance along move path"

    # 2. Poison DoT cadence: InitialPoison=8 drains 8 HP (110 -> 102) and clears poison bit (4096)
    sc_p = micro_mod.MICRO_SCENARIOS["celtic1_poison_dot"]
    pt = v4.run_native_micro_diff(
        realm=sc_p["realm"], region_id=sc_p["regionId"], seed=sc_p["seed"], ticks=sc_p["ticks"],
        script_override=sc_p["customScript"], command_script=sc_p["commands"],
    )
    p_t1 = [c for c in pt["simSnapshots"][0]["creatures"] if c["species"] == 10][0]
    p_end = [c for c in pt["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert p_t1["statusMask"] & 4096, "InitialPoison bit must be set at tick 1"
    assert p_t1["hp"] - p_end["hp"] == 8, f"expected 8 HP poison drain, got {p_t1['hp']} -> {p_end['hp']}"
    assert (p_end["statusMask"] & 4096) == 0, "poison bit must clear after 8 stacks"

    # 3. Wounded Redcap melee exchange: wounded AllyRedcap (50% = 55 HP) damages FoeRedcap (5 -> 3)
    #    and FoeRedcap counter-engages on its phase20 tick.
    sc_c = micro_mod.MICRO_SCENARIOS["celtic1_corpse_bloodsip"]
    ct = v4.run_native_micro_diff(
        realm=sc_c["realm"], region_id=sc_c["regionId"], seed=sc_c["seed"], ticks=sc_c["ticks"],
        script_override=sc_c["customScript"], command_script=sc_c["commands"],
    )
    foe_t1 = [c for c in ct["simSnapshots"][0]["creatures"] if c["species"] == 10 and c["owner"] != 0][0]
    foe_end = [c for c in ct["simSnapshots"][-1]["creatures"] if c["species"] == 10 and c["owner"] != 0][0]
    assert foe_end["hp"] < foe_t1["hp"], f"expected FoeRedcap melee damage, got {foe_t1['hp']} -> {foe_end['hp']}"
    assert foe_end["behavior"] == 9, f"expected FoeRedcap counter-engagement (behavior 9), got {foe_end['behavior']}"

    # 4. 2x2 Dragon melee: both AllyRedcap and FoeDragon exchange HTH hits
    sc_d = micro_mod.MICRO_SCENARIOS["celtic1_dragon_melee"]
    dt = v4.run_native_micro_diff(
        realm=sc_d["realm"], region_id=sc_d["regionId"], seed=sc_d["seed"], ticks=sc_d["ticks"],
        script_override=sc_d["customScript"], command_script=sc_d["commands"],
    )
    d_end = {c["species"]: c["hp"] for c in dt["simSnapshots"][-1]["creatures"] if c["species"] in (10, 18)}
    assert d_end[18] < 500 and d_end[10] < 110, f"expected mutual Redcap/Dragon melee damage, got {d_end}"


def test_native_expanded_mechanics_and_multi_region(micro_mod):
    """Verify food/teleport/use_item, flyer, Gooey Blob, Lightning, collapse, rival AI, Medieval/1, Greek/8, doors, water fall, and all remaining spell families."""
    assert len(micro_mod.MICRO_SCENARIOS) >= 34, f"expected >=34 scenarios, got {len(micro_mod.MICRO_SCENARIOS)}"

    def run_sc(name: str):
        sc = micro_mod.MICRO_SCENARIOS[name]
        return v4.run_native_micro_diff(
            realm=sc["realm"], region_id=sc["regionId"], seed=sc["seed"], ticks=sc["ticks"],
            script_override=sc["customScript"], command_script=sc["commands"],
            player_wzd=sc.get("playerWzd"),
        )

    # 1. Food pickup & Effect 38 EAT_FOOD healing (55 -> 75 HP across first 2 bites)
    ft = run_sc("celtic1_food_eat")
    rc_start = [c for c in ft["simSnapshots"][0]["creatures"] if c["species"] == 10][0]
    rc_end = [c for c in ft["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert rc_end["hp"] > rc_start["hp"], f"expected Fruit EAT_FOOD heal, got {rc_start['hp']} -> {rc_end['hp']}"

    # 2. Full-HP courier pickup -> 54-tick teleport -> opcode-8 use_item -> Effect 38 wizard heal
    at = run_sc("celtic1_artifact_teleport_use")
    use_cmds = [c for c in at["commandsInjected"] if c["kind"] == "use_item"]
    assert len(use_cmds) == 1 and use_cmds[0]["accepted"] is True, f"use_item failed: {use_cmds}"
    wiz_hps = [next(c["hp"] for c in s["creatures"] if c["species"] == 0) for s in at["simSnapshots"]]
    assert min(wiz_hps) < 200 and wiz_hps[-1] > min(wiz_hps), f"expected wound then use_item heal: min={min(wiz_hps)} end={wiz_hps[-1]}"

    # 3. Griffin airborne takeoff & 3D climb
    gt = run_sc("celtic1_flyer_griffin")
    g_start = [c for c in gt["simSnapshots"][0]["creatures"] if c["species"] == 4][0]
    g_end = [c for c in gt["simSnapshots"][-1]["creatures"] if c["species"] == 4][0]
    assert g_start["airborne"] is False and g_end["airborne"] is True
    assert g_end["cell"][2] > g_start["cell"][2], f"expected 3D climb: {g_start['cell']} -> {g_end['cell']}"

    # 4. Gooey Blob & Lightning hazards
    bt = run_sc("celtic1_hazard_gooey_blob")
    b_foe = [c for c in bt["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert b_foe["hp"] < 110 and b_foe["behavior"] == 6, f"expected Gooey Blob damage/ensnare: {b_foe}"
    lt = run_sc("celtic1_hazard_lightning")
    l_foe = [c for c in lt["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert l_foe["hp"] < 110 and (l_foe["statusMask"] & 32), f"expected Lightning damage & burn: {l_foe}"

    # 5. Full corpse blood-sip heal & EVT TRAP COLLAPSE crush
    kt = run_sc("celtic1_corpse_bloodsip_kill")
    k_ally = [c for c in kt["simSnapshots"][-1]["creatures"] if c["species"] == 10 and c["owner"] == 0][0]
    assert k_ally["hp"] > 55, f"expected blood-sip heal above 55 HP: {k_ally}"
    ct = run_sc("celtic1_evt_trap_collapse")
    c_rc = [c for c in ct["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert c_rc["hp"] == 0, f"expected collapse crush kill: {c_rc}"
    ct_th = ct.get("terrainHashes") or []
    assert len(ct_th) >= 2 and ct_th[0]["terrainHash"] != ct_th[-1]["terrainHash"], (
        f"expected collapse trap to mutate terrainHash: {ct_th[0]} vs {ct_th[-1]}"
    )
    assert ct_th[-1]["nonEmptyCells"] < ct_th[0]["nonEmptyCells"], (
        f"expected collapse trap to reduce nonEmptyCells: {ct_th[0]} -> {ct_th[-1]}"
    )

    # 6. Rival AI wizard (Camulos) summon & non-Celtic Medieval/1 Carbonek terrain
    rt = run_sc("celtic1_camulos_rival_ai")
    assert any(c["owner"] == 1 and c["species"] != 0 and not c.get("isWizard") for c in rt["simSnapshots"][-1]["creatures"]), "expected Camulos AI summon"
    mt = run_sc("medieval1_carbonek_sim")
    m_start = [c for c in mt["simSnapshots"][0]["creatures"] if c["species"] == 0][0]
    m_end = [c for c in mt["simSnapshots"][-1]["creatures"] if c["species"] == 0][0]
    assert m_start["cell"][2] >= 6 and m_end["fine"] != m_start["fine"]

    # 7. Remaining spell families (Cure, Earthbind, Gorgon Stare, Subversion, Unsummon,
    #    Raise Dead corpse revival, Chain Lightning, Pestilence, Bury), water fall,
    #    Greek/8 Colchis Palace terrain, and EVT Door opening.
    cure_t = run_sc("celtic1_spell_cure")
    cure_start = [c for c in cure_t["simSnapshots"][0]["creatures"] if c["species"] == 10][0]
    cure_end = [c for c in cure_t["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert cure_end["hp"] > cure_start["hp"] and (cure_end["statusMask"] & 4096) == 0, f"Cure failed: {cure_start} -> {cure_end}"

    eb_t = run_sc("celtic1_spell_earthbind")
    eb_end = [c for c in eb_t["simSnapshots"][-1]["creatures"] if c["species"] == 4][0]
    assert (eb_end["statusMask"] & 8) != 0 and eb_end["airborne"] is False, f"Earthbind failed to ground Griffin: end={eb_end}"

    gs_t = run_sc("celtic1_spell_gorgon_stare")
    gs_end = [c for c in gs_t["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert gs_end["behavior"] == 8 and gs_end["action"] == 14, f"Gorgon Stare stun failed: {gs_end}"

    sub_t = run_sc("celtic1_spell_subversion")
    sub_wiz = [c for c in sub_t["simSnapshots"][-1]["creatures"] if c["species"] == 0][0]
    assert sub_wiz["manaFp8"] < 12800 and len(sub_t["prngDraws"]) >= 10, f"Subversion cast/PRNG resist roll missing: wiz={sub_wiz} prng={len(sub_t['prngDraws'])}"

    un_t = run_sc("celtic1_spell_unsummon")
    un_end_br = [c for c in un_t["simSnapshots"][-1]["creatures"] if not c.get("isWizard")][0]
    assert (un_end_br["statusMask"] & 2048) != 0, f"Unsummon fade-out mask missing: {un_end_br}"

    rd_t = run_sc("celtic1_spell_raise_dead")
    rd_dead = [c for c in rd_t["simSnapshots"][34]["creatures"] if c["species"] == 10][0]
    rd_end = [c for c in rd_t["simSnapshots"][-1]["creatures"] if c["species"] == 10][0]
    assert rd_dead["hp"] == 0 and rd_end["hp"] == 82 and rd_end["owner"] == 0, f"Raise Dead revival failed: dead={rd_dead} end={rd_end}"

    cl_t = run_sc("celtic1_spell_chain_lightning")
    cl_foes = [c for c in cl_t["simSnapshots"][-1]["creatures"] if c["species"] == 10]
    assert len(cl_foes) == 2 and all(c["hp"] < 110 for c in cl_foes), f"Chain Lightning failed to bounce to both foes: {cl_foes}"

    pest_t = run_sc("celtic1_spell_pestilence")
    pest_end = pest_t["simSnapshots"][-1]["creatures"]
    assert any((c["statusMask"] & 16) != 0 for c in pest_end), f"Pestilence failed to infect: {pest_end}"

    bury_t = run_sc("celtic1_spell_bury")
    bury_wiz = [c for c in bury_t["simSnapshots"][-1]["creatures"] if c["species"] == 0][0]
    assert bury_wiz["manaFp8"] < 12800, f"Bury cast failed to deduct mana: {bury_wiz}"

    wd_t = run_sc("celtic1_water_drowning")
    wd_end = [c for c in wd_t["simSnapshots"][-1]["creatures"] if not c.get("isWizard")][0]
    assert wd_end["hp"] == wd_end["maxHealth"] and wd_end["cell"][2] <= 3, f"Water fall failed: {wd_end}"

    g8_t = run_sc("greek8_colchis_sim")
    g8_start = [c for c in g8_t["simSnapshots"][0]["creatures"] if c["species"] == 0][0]
    g8_end = [c for c in g8_t["simSnapshots"][-1]["creatures"] if c["species"] == 0][0]
    assert g8_start["cell"][2] == 6 and g8_end["cell"][2] == 5, f"Greek/8 elevation walk failed: {g8_start['cell']} -> {g8_end['cell']}"

    door_t = run_sc("greek8_evt_door_open")
    door_start = [c for c in door_t["simSnapshots"][0]["creatures"] if c["species"] == 1][0]
    door_end = [c for c in door_t["simSnapshots"][-1]["creatures"] if c["species"] == 1][0]
    assert door_start["cell"][1] > 50 and door_end["cell"][1] < 50, f"Greek/8 EVT door traversal failed: {door_start['cell']} -> {door_end['cell']}"


def test_native_ai_parity_scenarios(micro_mod):
    """Verify Celtic R1, Greek R1, Medieval R1, and Medieval R9 AI parity scenarios."""
    assert len(micro_mod.AI_PARITY_SCENARIOS) >= 6, "expected 6 AI parity scenarios across Celtic/Greek/Medieval"
    for name, sc in micro_mod.AI_PARITY_SCENARIOS.items():
        t1 = v4.run_native_micro_diff(
            realm=sc["realm"], region_id=sc["regionId"], seed=sc["seed"], ticks=sc["ticks"],
            script_override=sc["customScript"], command_script=sc["commands"],
        )
        t2 = v4.run_native_micro_diff(
            realm=sc["realm"], region_id=sc["regionId"], seed=sc["seed"], ticks=sc["ticks"],
            script_override=sc["customScript"], command_script=sc["commands"],
        )
        self_diff = micro_mod.diff_micro_traces(t1, t2, max_ticks=sc["ticks"], compare_fine=True)
        assert self_diff["exactMatch"] is True, f"{name} non-deterministic: {self_diff['firstDivergence']}"
        ai_res = micro_mod.evaluate_ai_parity_invariants(t1, sc["checks"])
        assert ai_res["passed"] is True, f"{name} AI parity failed: {ai_res['failures']} metrics={ai_res['metrics']}"


def test_native_celtic1_level1_unmodified_parity(micro_mod):
    """Verify unmodified CelticScript1.CFG Level 1 parity invariants (D2) and native determinism."""
    sc = micro_mod.LEVEL1_PARITY_SCENARIOS["celtic1_full_unmod_d2"]
    n_cmds = sc.get("commandsNative", sc["commands"])
    t1 = v4.run_native_micro_diff(
        realm=sc["realm"], region_id=sc["regionId"], difficulty=sc["difficulty"],
        seed=sc["seed"], ticks=sc["ticks"], command_delay_ticks=2,
        script_override=None, command_script=n_cmds,
    )
    t2 = v4.run_native_micro_diff(
        realm=sc["realm"], region_id=sc["regionId"], difficulty=sc["difficulty"],
        seed=sc["seed"], ticks=sc["ticks"], command_delay_ticks=2,
        script_override=None, command_script=n_cmds,
    )
    self_diff = micro_mod.diff_micro_traces(t1, t2, max_ticks=sc["ticks"], compare_fine=True)
    assert self_diff["exactMatch"] is True, f"celtic1_full_unmod_d2 non-deterministic: {self_diff['firstDivergence']}"
    l1_res = micro_mod.evaluate_level1_parity_invariants(t1, sc["checks"])
    assert l1_res["passed"] is True, f"celtic1_full_unmod_d2 failed: {l1_res['failures']} metrics={l1_res['metrics']}"


def test_truncated_64_creature_snapshot_guard(micro_mod):
    """Older MnmOracle.dll traces capped REC_SIM_CREATURE at 64 actors; verify truncation guard + negative control."""
    def make_cr(slot: int, owner: int = 0, species: int = 1, target: int = -1) -> dict:
        return {
            "slot": slot, "owner": owner, "species": species, "hp": 50,
            "behavior": 2, "action": 2, "cell": [10, 10, 0], "fine": [320, 320, 0],
            "onPoP": 0, "airborne": False, "isWizard": False, "targetSlot": target,
            "statusMask": 0, "magicResist": 5, "manaFp8": 0,
        }

    base_64 = [make_cr(i, owner=1, species=1) for i in range(64)]
    base_64[16]["targetSlot"] = 68  # points to truncated Wine slot 68
    native_66 = [dict(c) for c in base_64]
    native_66[16]["targetSlot"] = 65
    native_66.append(make_cr(64, owner=1, species=19))
    native_66.append(make_cr(65, owner=1, species=19))

    # Positive: Wine activeCount=66 with 64 emitted creatures -> extra native slots & truncated targetSlot pass.
    w_trunc = {"simSnapshots": [{"tick": 1, "activeCount": 66, "creatures": base_64}], "prngDraws": []}
    n_full = {"simSnapshots": [{"tick": 1, "activeCount": 66, "creatures": native_66}], "prngDraws": []}
    d_ok = micro_mod.diff_micro_traces(w_trunc, n_full, max_ticks=1, compare_prng=False, compare_fine=True)
    assert d_ok["exactMatch"] is True, f"truncated-64 guard should pass, got {d_ok['firstDivergence']}"

    # Negative controls: when activeCount == 64 (NOT truncated), BOTH targetSlot and presence MUST fail!
    w_not_trunc = {"simSnapshots": [{"tick": 1, "activeCount": 64, "creatures": base_64}], "prngDraws": []}
    n_extra = {"simSnapshots": [{"tick": 1, "activeCount": 64, "creatures": native_66}], "prngDraws": []}
    d_fail_tgt = micro_mod.diff_micro_traces(w_not_trunc, n_extra, max_ticks=1, compare_prng=False, compare_fine=True)
    assert d_fail_tgt["exactMatch"] is False and d_fail_tgt["firstDivergence"]["field"] == "targetSlot", (
        f"non-truncated unresolved targetSlot must fail, got {d_fail_tgt['firstDivergence']}"
    )
    base_64_no_tgt = [dict(c, targetSlot=-1) for c in base_64]
    native_66_no_tgt = [dict(c, targetSlot=-1) for c in native_66]
    d_fail_pres = micro_mod.diff_micro_traces(
        {"simSnapshots": [{"tick": 1, "activeCount": 64, "creatures": base_64_no_tgt}], "prngDraws": []},
        {"simSnapshots": [{"tick": 1, "activeCount": 64, "creatures": native_66_no_tgt}], "prngDraws": []},
        max_ticks=1, compare_prng=False, compare_fine=True,
    )
    assert d_fail_pres["exactMatch"] is False and d_fail_pres["firstDivergence"]["field"] == "presence", (
        f"non-truncated extra native actor must fail presence, got {d_fail_pres['firstDivergence']}"
    )


def main():
    micro_mod = load_mod("verify_micro", "tools/verify-pe32-micro-diff.py")
    test_prng_and_cmd_binary_decoding()
    test_exact_first_tick_first_field_divergence(micro_mod)
    test_sim_channels_37_to_42_mutations(micro_mod)
    test_truncated_64_creature_snapshot_guard(micro_mod)
    test_native_micro_determinism_and_commands(micro_mod)
    test_native_status_poison_corpse_dragon_mechanics(micro_mod)
    test_native_expanded_mechanics_and_multi_region(micro_mod)
    test_native_ai_parity_scenarios(micro_mod)
    test_native_celtic1_level1_unmodified_parity(micro_mod)
    print("test-pe32-micro-diff: PASS (PRNG/cmd/use_item/EVT decoder, 1-HP/airborne/PRNG controls, determinism, all 34 mechanics, Celtic/Greek/Medieval AI & unmodified Level 1 parity)")


if __name__ == "__main__":
    main()
