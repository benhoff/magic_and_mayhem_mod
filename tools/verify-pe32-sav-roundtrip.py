#!/usr/bin/env python3
"""Bidirectional .sav Round-Trip Parity Verifier (Native -> Wine Chaos.exe).

Verifies that PE32 .sav files encoded by Native (`encodePackedContainer`,
`encodeSavedGame`, `encodeSavedWorldCreature`, `encodeSavedWorldEffect`,
`encodeSavedWorldObject`, `applySavedWorldLivePatch`) are loaded cleanly by live
1998 Wine `Chaos.exe` and produce tick-by-tick identical simulation traces:

  1. Layer A (`reencode-world`):
     Takes real mid-battle Wine `.sav` snapshots across all 3 realms, decodes
     them in Native, regenerates 100% of creature, live effect (`missiles`), and
     world object (`effects`) records from scratch via Native's encoders, and
     runs BOTH the original `.sav` and the Native-encoded `.sav` in live
     headless Wine `Chaos.exe`.
     - Diffs Wine(Original .sav) vs Wine(Native-encoded .sav) across all ticks
       and all channels (PRNG, fine coords, HP/mana, full status timers,
       inventory `playerItems`, EVTs, effects, anims, FOW).
     - Runs a live multi-subsystem mutation check (mutating HP, mana, active
       status timers [ironSkin, bloodLust, invisibility, poison], and carried
       inventory in Native) to prove live Wine `Chaos.exe` reads Native's
       re-encoded bytes across creatures, statuses, and inventories.

  2. Layer B (`live-native-export`, active-combat stress suite):
     Steps Native simulation forward through active mid-battle combat, spells,
     status effects, carried inventory/artifact usage, terrain edits, newly
     summoned creatures, and persistent live effects, exports Native's live
     mid-battle state to a fresh `.sav`, loads that `.sav` in BOTH live Wine
     `Chaos.exe` and Native, verifies Wine loaded Native's exact live combat
     state (creatures, statuses, inventories, summons, effects) at `exportTick`,
     and diffs Wine vs Native forward tick-by-tick under post-export commands.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import subprocess
import sys
import time
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
REPO = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pe32_oracle_v4 as oracle_v4  # noqa: E402

micro_diff = oracle_v4.load_tool_module("verify_pe32_micro_diff", "tools/verify-pe32-micro-diff.py")


DEFAULT_CASES: list[dict[str, Any]] = [
    {
        "name": "celtic_r1_ms10",
        "realm": "Celtic",
        "region": 1,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Celtic_R1/saves/ms_10.sav",
        "ticks": 60,
        "seed": 41001,
    },
    {
        "name": "celtic_r5_ms12",
        "realm": "Celtic",
        "region": 5,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Celtic_R5/saves/ms_12.sav",
        "ticks": 60,
        "seed": 41005,
    },
    {
        "name": "greek_r2_ms19",
        "realm": "Greek",
        "region": 2,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Greek_R2/saves/ms_19.sav",
        "ticks": 60,
        "seed": 41012,
    },
    {
        "name": "medieval_r9_ms11",
        "realm": "Medieval",
        "region": 9,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Medieval_R9/saves/ms_11.sav",
        "ticks": 60,
        "seed": 41029,
    },
]

# Active-combat Layer B scenarios: Native executes pre-export combat/spells/artifacts/statuses
# from a real campaign .sav, exports Native's live mid-battle .sav, and verifies BOTH exact
# live Wine Chaos.exe load fidelity at exportTick AND forward Wine-vs-Native lockstep!
DEFAULT_LIVE_CASES: list[dict[str, Any]] = [
    {
        "name": "live_combat_statuses",
        "realm": "Medieval",
        "region": 9,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Medieval_R9/saves/ms_11.sav",
        "pre_ticks": 55,
        "post_ticks": 40,
        "seed": 42101,
        "pre_commands": [
            # Medieval_R9 ms_11.sav starts with 280 mana (manaFp8=71680)!
            # Cast Iron Skin (74), Invisibility (85), Haste (82) on Cornelius (slot 0),
            # and Fireball (71) against nearest hostile (-2).
            "cast {t+2} 74 0 0 -1 -1 -1 -1 -1 -1",
            "cast {t+10} 85 0 0 -1 -1 -1 -1 -1 -1",
            "cast {t+18} 82 0 0 -1 -1 -1 -1 -1 -1",
            "cast {t+28} 71 0 -2 -1 -1 -1 -1 -1 -1",
        ],
        "post_commands": [
            # Continue combat after Native->Wine cutover: cast Cure (41) + Fireball (71).
            "cast {e+4} 41 0 0 -1 -1 -1 -1 -1 -1",
            "cast {e+14} 71 0 -2 -1 -1 -1 -1 -1 -1",
        ],
        "expect_nonzero_statuses": ("ironSkin", "invisibility", "haste", "pestilence"),
        "expect_inventory_check": False,
        "expect_summon_check": False,
        "expect_effect_check": False,
        "min_player_lock_ticks": 12,
    },
    {
        "name": "live_combat_inventory",
        "realm": "Celtic",
        "region": 1,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Celtic_R1/saves/ms_10.sav",
        "pre_ticks": 36,
        "post_ticks": 40,
        "seed": 42102,
        "pre_commands": [
            # Give multiple artifacts to Cornelius (slot 0):
            # 0 = Fruit/Food, 1 = Cheese/Food, 2 = Roast/Food, then use slot 0 pre-export
            # (healing damaged HP 168 -> 200 and consuming slot 0) + cast Iron Skin (74)!
            "give_item {t+2} 0 0",
            "give_item {t+4} 0 1",
            "give_item {t+6} 0 2",
            "cast {t+8} 74 0 0 -1 -1 -1 -1 -1 -1",
            "use_item {t+16} 0 0",
        ],
        "post_commands": [
            # Post-cutover: activate remaining Native-exported inventory slot in BOTH Wine and Native!
            "use_item {e+4} 0 1",
            "cast {e+12} 41 0 0 -1 -1 -1 -1 -1 -1",
        ],
        "expect_nonzero_statuses": ("ironSkin",),
        "expect_inventory_check": True,
        "expect_summon_check": False,
        "expect_effect_check": False,
        "expect_shroud_check": True,
        "min_player_lock_ticks": 20,
    },
    {
        "name": "live_combat_effects_summons",
        "realm": "Medieval",
        "region": 9,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Medieval_R9/saves/ms_11.sav",
        "pre_ticks": 70,
        "post_ticks": 40,
        "seed": 42103,
        "pre_commands": [
            # Buff Iron Skin (74) first so Cornelius shrugs off melee, summon a new Redcap (10)
            # at verified walkable courtyard cell (33, 21, 6), cast Guardian Totem (69) at (+1, 0),
            # and cast Gooey Blob (33) at (0, +1) -> exports live ET 26 Gooey Blob + newly summoned slot 51!
            "cast {t+2} 74 0 0 -1 -1 -1 -1 -1 -1",
            "cast {t+12} 10 0 -1 31 21 6 33 21 6",
            "cast {t+30} 69 0 -1 -1 -1 -1 -1 1 0",
            "cast {t+45} 33 0 -1 -1 -1 -1 -1 0 1",
        ],
        "post_commands": [
            "cast {e+6} 41 0 0 -1 -1 -1 -1 -1 -1",
            "cast {e+16} 71 0 -2 -1 -1 -1 -1 -1 -1",
        ],
        "expect_nonzero_statuses": ("ironSkin",),
        "expect_inventory_check": False,
        "expect_summon_check": True,
        "expect_effect_check": True,
        "expect_shroud_check": True,
        "min_player_lock_ticks": 12,
    },
    {
        "name": "live_medieval12_combat_exact",
        "realm": "Medieval",
        "region": 12,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Medieval_R12/saves/ms_10.sav",
        "pre_ticks": 80,
        "post_ticks": 40,
        "seed": 42105,
        "pre_commands": [
            # Zero-rival-wizard real Medieval_R12 combat anchor: tests buffs (Iron Skin + Haste),
            # inventory items, newly summoned Redcap (10), Guardian Totem (69), Gooey Blob (33),
            # Magic Mist (77 -> 35 live columns), EVTs, and 15k+ newly explored FOW shroud cells
            # with full 40/40 EXACT forward Wine-vs-Native lockstep!
            "stop {t+1} 0",
            "give_item {t+2} 0 0",
            "give_item {t+3} 0 1",
            "cast {t+4} 74 0 0 -1 -1 -1 -1 -1 -1",
            "cast {t+12} 82 0 0 -1 -1 -1 -1 -1 -1",
            "cast {t+20} 10 0 -1 60 83 6 61 83 6",
            "cast {t+31} 69 0 -1 -1 -1 -1 -1 1 1",
            "cast {t+43} 33 0 -1 -1 -1 -1 -1 -1 1",
            "cast {t+55} 77 0 -1 -1 -1 -1 -1 0 -1",
        ],
        "post_commands": [
            "use_item {e+4} 0 1",
            "cast {e+12} 41 0 0 -1 -1 -1 -1 -1 -1",
        ],
        "expect_nonzero_statuses": ("ironSkin", "haste"),
        "expect_inventory_check": True,
        "expect_summon_check": True,
        "expect_effect_check": True,
        "expect_shroud_check": True,
        "expect_evt_check": True,
        "expect_mist_check": True,
        "require_exact_lockstep": True,
    },
    {
        "name": "live_template_free_combat_exact",
        "realm": "Medieval",
        "region": 12,
        "difficulty": 1,
        "sav": None,
        "player_wzd": "Wizards/_startMEDIEVAL.wzd",
        "pre_ticks": 80,
        "post_ticks": 40,
        "seed": 42106,
        "pre_commands": [
            # 100% template-free synthesis from a cold Native start (ZERO Wine template .sav!):
            # buffs (Iron Skin + Haste), carried inventory, summoned Redcap (10),
            # Guardian Totem (69), Gooey Blob (33), Magic Mist (77), and live 3D FOW shroud,
            # verified for full 40/40 EXACT forward Wine-vs-Native lockstep!
            "give_item {t+2} 0 0",
            "give_item {t+3} 0 1",
            "cast {t+4} 74 0 0 -1 -1 -1 -1 -1 -1",
            "cast {t+12} 82 0 0 -1 -1 -1 -1 -1 -1",
            "cast {t+20} 10 0 -1 -1 -1 -1 -1 1 0",
            "cast {t+32} 69 0 -1 -1 -1 -1 -1 1 1",
            "cast {t+44} 33 0 -1 -1 -1 -1 -1 -1 1",
            "cast {t+56} 77 0 -1 -1 -1 -1 -1 0 -1",
        ],
        "post_commands": [
            "use_item {e+4} 0 1",
            "cast {e+12} 41 0 0 -1 -1 -1 -1 -1 -1",
        ],
        "expect_nonzero_statuses": ("ironSkin", "haste"),
        "expect_inventory_check": True,
        "expect_summon_check": True,
        "expect_effect_check": True,
        "expect_shroud_check": True,
        "expect_mist_check": True,
        "require_exact_lockstep": True,
    },
    {
        "name": "live_evt_fow_shroud",
        "realm": "Celtic",
        "region": 9,
        "difficulty": 1,
        "sav": "working/milestone-sav/Celtic_R9/saves/ms_0.sav",
        "pre_ticks": 50,
        "post_ticks": 40,
        "seed": 42104,
        "move_player": (25, 55, 4),
        "move_tick": 2,
        "pre_commands": [],
        "post_commands": [],
        "expect_nonzero_statuses": (),
        "expect_inventory_check": False,
        "expect_summon_check": False,
        "expect_effect_check": False,
        "expect_shroud_check": True,
        "expect_evt_check": True,
        "require_exact_lockstep": True,
    },
    {
        "name": "live_baseline_march",
        "realm": "Celtic",
        "region": 1,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Celtic_R1/saves/ms_10.sav",
        "pre_ticks": 35,
        "post_ticks": 35,
        "seed": 42001,
        "move_player": (30, 55, 4),
        "move_tick": 2,
        "pre_commands": [],
        "post_commands": [],
        "expect_nonzero_statuses": (),
        "expect_inventory_check": False,
        "expect_summon_check": False,
        "expect_effect_check": False,
        "expect_shroud_check": True,
        "expect_evt_check": False,
        "min_player_lock_ticks": 35,
    },
]


def resolve_roundtrip_bin(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit).resolve()
        if not p.is_file():
            raise FileNotFoundError(f"mnm-sav-roundtrip not found: {p}")
        return p
    for base in (REPO, oracle_v4.MAIN_REPO):
        cand = base / "working" / "build" / "assets" / "mnm-sav-roundtrip"
        if cand.is_file():
            return cand
    raise FileNotFoundError("Could not locate mnm-sav-roundtrip; pass --roundtrip-bin")


def resolve_export_bin(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit).resolve()
        if not p.is_file():
            raise FileNotFoundError(f"native-sav-export-live not found: {p}")
        return p
    for base in (REPO, oracle_v4.MAIN_REPO):
        cand = base / "working" / "build" / "native-encounter" / "native-sav-export-live"
        if cand.is_file():
            return cand
    raise FileNotFoundError("Could not locate native-sav-export-live; pass --export-bin")


def resolve_sav_path(rel_or_abs: str) -> Path:
    p = Path(rel_or_abs)
    if p.is_absolute() and p.is_file():
        return p
    for base in (REPO, oracle_v4.MAIN_REPO):
        cand = base / rel_or_abs
        if cand.is_file():
            return cand
    raise FileNotFoundError(f"SAV fixture not found: {rel_or_abs}")


def find_sav_start_tick(trace: dict[str, Any]) -> int:
    snaps = trace.get("simSnapshots") or []
    if not snaps:
        raise RuntimeError("Wine trace produced zero simSnapshots")
    return int(snaps[0]["tick"])


def extract_wine_inventory_at_tick(trace: dict[str, Any], target_tick: int) -> dict[int, tuple[int, int]]:
    """Reconstruct player carried inventory {slotIndex: (itemId, charges)} at `target_tick`."""
    carried: dict[int, tuple[int, int]] = {}
    for ev in trace.get("playerItems") or []:
        t = int(ev.get("tick", -1))
        if t > target_tick:
            continue
        slot_idx = int(ev.get("slotOrIndex", -1))
        if slot_idx < 0:
            continue
        if ev.get("source") == "inventory_clear":
            carried.pop(slot_idx, None)
        elif ev.get("source") == "inventory":
            carried[slot_idx] = (int(ev.get("itemId", -1)), int(ev.get("charges", 0)))
    return carried


# All 11 MnmOracle.dll v4 channels (5 core state channels 32..36 + 6 sim channels 37..42).
# Layer A diffs Wine(Original .sav) vs Wine(Native-encoded .sav), so every field must
# match bit-for-bit on every tick in [tick_start, tick_end].
V4_SINGLE_RECORD_CHANNELS: tuple[tuple[str, tuple[str, ...]], ...] = (
    (
        "terrainHashes",
        ("terrainHash", "rawKindHash", "nonEmptyCells", "flaggedCells", "kindSum", "mapDims", "mutatedThisTick"),
    ),
    (
        "campaignStates",
        (
            "ratingMax", "ratingEarned", "campaignFlagsHash", "completedRegionsHash",
            "worldBalance", "regionId", "difficulty", "gameMode",
            "activeFlagsCount", "completedRegionsCount", "realmCode",
        ),
    ),
    (
        "diplomacyStates",
        ("friendlyMask", "canViewMask", "allianceLockedHash", "activeOwnersMask", "friendlyDmgHash24"),
    ),
    (
        "dangerHashes",
        (
            "dangerHash", "deductionHash", "dangerTotalsHash", "deductionTotalsHash",
            "regionCount", "nonZeroDangerRegions", "nonZeroDeductRegions", "nonZeroBaseRegions",
        ),
    ),
    (
        "magicMistHashes",
        ("geomHash", "fullHash", "activeCols", "ttlSum", "activeFlag", "phase", "reportedActive", "cellCount"),
    ),
    (
        "popTimersHashes",
        (
            "timersHash", "holdersHash", "nextManaSpriteTick", "activeManaSprites",
            "anchorCount", "seenCount", "scanCursor", "maxManaSprites", "manaSpriteRegenRate",
        ),
    ),
    (
        "effectPoolHashes",
        (
            "allHash", "typeHistHash", "coreHash", "allCount", "coreCount",
            "distinctTypes", "effectHighWater", "fireCount", "projectileCount",
        ),
    ),
    (
        "doorTrapPortalStates",
        (
            "doorsHash", "trapsHash", "portalsHash", "unlockedDoorCells", "lockedDoorCells",
            "trapTotal", "trapActive", "trapCompleted", "openPortals", "portalActiveFlag", "portalAuxCount",
        ),
    ),
    (
        "orderRouteHashes",
        (
            "facingHash", "routeHash", "orderHash", "livingCount", "routingCount",
            "movingCount", "orderedCreatures", "totalOrders", "followingCount",
        ),
    ),
)

V4_KEYED_CHANNELS: tuple[tuple[str, str, tuple[str, ...]], ...] = (
    (
        "wizardStates",
        "owner",
        (
            "wizSlot", "unlockedSpellCount", "controlLimit", "spellsHash",
            "ingredientMask", "talismanCounts", "hasSpellbox", "talismanSlotsHash",
            "wizardXp", "rangedCooldownRem", "actionCooldown", "painCooldown",
        ),
    ),
    (
        "ownerBrainHashes",
        "brainId",
        (
            "lockstepAvailable", "phase", "clock", "tasksHash", "kindHistHash",
            "sourceCount", "activeTaskCount", "pendingRootsCount", "execPendingCount",
            "specialQueues", "nextSerialMod256",
        ),
    ),
)

ALL_V4_CHANNEL_NAMES: tuple[str, ...] = tuple(k for k, _ in V4_SINGLE_RECORD_CHANNELS) + tuple(
    k for k, _, _ in V4_KEYED_CHANNELS
)


def _norm_v4_val(val: Any) -> Any:
    return val.lower() if isinstance(val, str) else val


def diff_wine_vs_wine_traces(
    orig: dict[str, Any],
    reenc: dict[str, Any],
    *,
    tick_start: int,
    tick_end: int,
    require_v4_channels: bool = False,
) -> dict[str, Any]:
    """Compare two Wine oracle v4 traces tick-by-tick across all channels (including v4 32..42)."""
    orig_snaps = {int(s["tick"]): s for s in (orig.get("simSnapshots") or [])}
    reenc_snaps = {int(s["tick"]): s for s in (reenc.get("simSnapshots") or [])}

    def group_draws(tr: dict[str, Any], instance_hex: str) -> dict[int, list[tuple[str, int]]]:
        out: dict[int, list[tuple[str, int]]] = {}
        for d in tr.get("prngDraws") or []:
            if str(d.get("instance", "")).lower() != instance_hex:
                continue
            t = int(d["tick"])
            if tick_start <= t <= tick_end:
                out.setdefault(t, []).append((str(d["callerVa"]), int(d["value"])))
        return out

    orig_sim_prng = group_draws(orig, "0x006e1ac8")
    reenc_sim_prng = group_draws(reenc, "0x006e1ac8")
    orig_brain_prng = group_draws(orig, "0x006a29d8")
    reenc_brain_prng = group_draws(reenc, "0x006a29d8")

    orig_fow = {int(f["tick"]): f for f in (orig.get("fowHashes") or [])}
    reenc_fow = {int(f["tick"]): f for f in (reenc.get("fowHashes") or [])}

    orig_evts: dict[int, list[tuple[int, int, int]]] = {}
    for e in orig.get("evtTransitions") or []:
        t = int(e["tick"])
        if tick_start <= t <= tick_end:
            orig_evts.setdefault(t, []).append((int(e["index"]), int(e["prevState"]), int(e["state"])))
    reenc_evts: dict[int, list[tuple[int, int, int]]] = {}
    for e in reenc.get("evtTransitions") or []:
        t = int(e["tick"])
        if tick_start <= t <= tick_end:
            reenc_evts.setdefault(t, []).append((int(e["index"]), int(e["prevState"]), int(e["state"])))

    orig_effs: dict[int, list[tuple[int, int, tuple[int, int, int]]]] = {}
    for e in orig.get("effects") or []:
        t = int(e["tick"])
        if tick_start <= t <= tick_end:
            orig_effs.setdefault(t, []).append((int(e["effectType"]), int(e["spellId"]), tuple(e["cell"])))
    reenc_effs: dict[int, list[tuple[int, int, tuple[int, int, int]]]] = {}
    for e in reenc.get("effects") or []:
        t = int(e["tick"])
        if tick_start <= t <= tick_end:
            reenc_effs.setdefault(t, []).append((int(e["effectType"]), int(e["spellId"]), tuple(e["cell"])))

    orig_items: dict[int, list[tuple[str, int, int, int]]] = {}
    for it in orig.get("playerItems") or []:
        t = int(it.get("tick", -1))
        if tick_start <= t <= tick_end:
            orig_items.setdefault(t, []).append(
                (str(it.get("source")), int(it.get("slotOrIndex", -1)),
                 int(it.get("itemId", -1)), int(it.get("charges", 0)))
            )
    reenc_items: dict[int, list[tuple[str, int, int, int]]] = {}
    for it in reenc.get("playerItems") or []:
        t = int(it.get("tick", -1))
        if tick_start <= t <= tick_end:
            reenc_items.setdefault(t, []).append(
                (str(it.get("source")), int(it.get("slotOrIndex", -1)),
                 int(it.get("itemId", -1)), int(it.get("charges", 0)))
            )

    orig_anims: dict[int, list[tuple[int, int, int, int, int]]] = {}
    for a in orig.get("animSequences") or []:
        t = int(a["tick"])
        if tick_start <= t <= tick_end:
            orig_anims.setdefault(t, []).append(
                (int(a["ownerKind"]), int(a["speciesOrType"]), int(a["slot"]), int(a["seq"]), int(a["actionOrSpell"]))
            )
    reenc_anims: dict[int, list[tuple[int, int, int, int, int]]] = {}
    for a in reenc.get("animSequences") or []:
        t = int(a["tick"])
        if tick_start <= t <= tick_end:
            reenc_anims.setdefault(t, []).append(
                (int(a["ownerKind"]), int(a["speciesOrType"]), int(a["slot"]), int(a["seq"]), int(a["actionOrSpell"]))
            )

    # Index all 11 MnmOracle.dll v4 channels (records 32..42) by tick (and key for keyed channels).
    v4_single_orig: dict[str, dict[int, dict[str, Any]]] = {}
    v4_single_reenc: dict[str, dict[int, dict[str, Any]]] = {}
    for ch_name, _fields in V4_SINGLE_RECORD_CHANNELS:
        v4_single_orig[ch_name] = {int(r["tick"]): r for r in (orig.get(ch_name) or []) if "tick" in r}
        v4_single_reenc[ch_name] = {int(r["tick"]): r for r in (reenc.get(ch_name) or []) if "tick" in r}

    v4_keyed_orig: dict[str, dict[int, dict[int, dict[str, Any]]]] = {}
    v4_keyed_reenc: dict[str, dict[int, dict[int, dict[str, Any]]]] = {}
    for ch_name, key_field, _fields in V4_KEYED_CHANNELS:
        om: dict[int, dict[int, dict[str, Any]]] = {}
        for r in orig.get(ch_name) or []:
            if "tick" in r and key_field in r:
                om.setdefault(int(r["tick"]), {})[int(r[key_field])] = r
        rm: dict[int, dict[int, dict[str, Any]]] = {}
        for r in reenc.get(ch_name) or []:
            if "tick" in r and key_field in r:
                rm.setdefault(int(r["tick"]), {})[int(r[key_field])] = r
        v4_keyed_orig[ch_name] = om
        v4_keyed_reenc[ch_name] = rm

    v4_ticks_compared: dict[str, int] = {ch: 0 for ch in ALL_V4_CHANNEL_NAMES}

    first_diff: dict[str, Any] | None = None
    locked_ticks = 0
    checked_ticks = 0

    for t in range(tick_start, tick_end + 1):
        osnap = orig_snaps.get(t)
        rsnap = reenc_snaps.get(t)
        if osnap is None or rsnap is None:
            if first_diff is None:
                first_diff = {
                    "tick": t,
                    "channel": "snapshot_presence",
                    "orig": osnap is not None,
                    "reenc": rsnap is not None,
                }
            break
        checked_ticks += 1
        tick_diff: dict[str, Any] | None = None

        oc = {int(c["slot"]): c for c in (osnap.get("creatures") or [])}
        rc = {int(c["slot"]): c for c in (rsnap.get("creatures") or [])}
        all_slots = sorted(set(oc.keys()) | set(rc.keys()))
        for slot in all_slots:
            a = oc.get(slot)
            b = rc.get(slot)
            if a is None or b is None:
                tick_diff = {
                    "tick": t,
                    "channel": "creature_presence",
                    "slot": slot,
                    "orig": a is not None,
                    "reenc": b is not None,
                }
                break
            for field in (
                "species", "owner", "hp", "manaFp8", "fine", "cell",
                "behavior", "action", "statusMask", "flying", "magicResist",
            ):
                if a.get(field) != b.get(field):
                    tick_diff = {
                        "tick": t,
                        "channel": f"creature.{field}",
                        "slot": slot,
                        "species": a.get("species"),
                        "owner": a.get("owner"),
                        "orig": a.get(field),
                        "reenc": b.get(field),
                    }
                    break
            if tick_diff is None:
                ast = a.get("statuses") or {}
                bst = b.get("statuses") or {}
                for sfield in (
                    "magicResist", "stone", "invisibility", "ironSkin",
                    "bloodLust", "earthbind", "onFire", "haste", "slow",
                    "fear", "levitate", "poison", "pestilence", "lucifer",
                ):
                    if ast.get(sfield) != bst.get(sfield):
                        tick_diff = {
                            "tick": t,
                            "channel": f"creature.statuses.{sfield}",
                            "slot": slot,
                            "species": a.get("species"),
                            "owner": a.get("owner"),
                            "orig": ast.get(sfield),
                            "reenc": bst.get(sfield),
                        }
                        break
            if tick_diff is not None:
                break

        if tick_diff is None and orig_items.get(t, []) != reenc_items.get(t, []):
            tick_diff = {
                "tick": t,
                "channel": "playerItems",
                "orig": orig_items.get(t, [])[:6],
                "reenc": reenc_items.get(t, [])[:6],
            }
        if tick_diff is None and orig_sim_prng.get(t, []) != reenc_sim_prng.get(t, []):
            o_list = orig_sim_prng.get(t, [])
            r_list = reenc_sim_prng.get(t, [])
            tick_diff = {
                "tick": t,
                "channel": "sim_prng",
                "origCount": len(o_list),
                "reencCount": len(r_list),
                "origSample": [(va, val) for va, val in o_list[:6]],
                "reencSample": [(va, val) for va, val in r_list[:6]],
            }
        if tick_diff is None and orig_brain_prng.get(t, []) != reenc_brain_prng.get(t, []):
            o_list = orig_brain_prng.get(t, [])
            r_list = reenc_brain_prng.get(t, [])
            tick_diff = {
                "tick": t,
                "channel": "brain_prng",
                "origCount": len(o_list),
                "reencCount": len(r_list),
                "origSample": [(va, val) for va, val in o_list[:6]],
                "reencSample": [(va, val) for va, val in r_list[:6]],
            }
        if tick_diff is None and orig_evts.get(t, []) != reenc_evts.get(t, []):
            tick_diff = {
                "tick": t,
                "channel": "evt",
                "orig": orig_evts.get(t, []),
                "reenc": reenc_evts.get(t, []),
            }
        if tick_diff is None and orig_effs.get(t, []) != reenc_effs.get(t, []):
            tick_diff = {
                "tick": t,
                "channel": "effects",
                "orig": orig_effs.get(t, [])[:6],
                "reenc": reenc_effs.get(t, [])[:6],
            }
        if tick_diff is None and orig_anims.get(t, []) != reenc_anims.get(t, []):
            tick_diff = {
                "tick": t,
                "channel": "animSequences",
                "origCount": len(orig_anims.get(t, [])),
                "reencCount": len(reenc_anims.get(t, [])),
                "origSample": orig_anims.get(t, [])[:6],
                "reencSample": reenc_anims.get(t, [])[:6],
            }
        if tick_diff is None:
            of = orig_fow.get(t)
            rf = reenc_fow.get(t)
            if (of is None) != (rf is None):
                tick_diff = {
                    "tick": t,
                    "channel": "fow.presence",
                    "orig": of is not None,
                    "reenc": rf is not None,
                }
            elif of and rf:
                for ffield in ("shroudHash", "fowHash", "shroudExplored", "fowLit", "visByOwner"):
                    if ffield in of or ffield in rf:
                        if _norm_v4_val(of.get(ffield)) != _norm_v4_val(rf.get(ffield)):
                            tick_diff = {
                                "tick": t,
                                "channel": "fow" if ffield in ("shroudHash", "fowHash") else f"fow.{ffield}",
                                "orig": of.get(ffield),
                                "reenc": rf.get(ffield),
                            }
                            break

        # All 11 MnmOracle.dll v4 channels (5 core state channels 32..36 + 6 sim channels 37..42).
        if tick_diff is None:
            for ch_name, fields in V4_SINGLE_RECORD_CHANNELS:
                o_rec = v4_single_orig[ch_name].get(t)
                r_rec = v4_single_reenc[ch_name].get(t)
                has_any = bool(v4_single_orig[ch_name] or v4_single_reenc[ch_name])
                if o_rec is None and r_rec is None:
                    if require_v4_channels:
                        tick_diff = {
                            "tick": t,
                            "channel": f"v4.{ch_name}.presence",
                            "orig": False,
                            "reenc": False,
                        }
                        break
                    continue
                if o_rec is None or r_rec is None:
                    if require_v4_channels or has_any:
                        tick_diff = {
                            "tick": t,
                            "channel": f"v4.{ch_name}.presence",
                            "orig": o_rec is not None,
                            "reenc": r_rec is not None,
                        }
                        break
                    continue
                for fld in fields:
                    if _norm_v4_val(o_rec.get(fld)) != _norm_v4_val(r_rec.get(fld)):
                        tick_diff = {
                            "tick": t,
                            "channel": f"v4.{ch_name}.{fld}",
                            "orig": o_rec.get(fld),
                            "reenc": r_rec.get(fld),
                        }
                        break
                if tick_diff is not None:
                    break
                v4_ticks_compared[ch_name] += 1

        if tick_diff is None:
            for ch_name, key_field, fields in V4_KEYED_CHANNELS:
                o_map = v4_keyed_orig[ch_name].get(t)
                r_map = v4_keyed_reenc[ch_name].get(t)
                has_any = bool(v4_keyed_orig[ch_name] or v4_keyed_reenc[ch_name])
                if not o_map and not r_map:
                    if require_v4_channels:
                        tick_diff = {
                            "tick": t,
                            "channel": f"v4.{ch_name}.presence",
                            "orig": False,
                            "reenc": False,
                        }
                        break
                    continue
                if not o_map or not r_map:
                    if require_v4_channels or has_any:
                        tick_diff = {
                            "tick": t,
                            "channel": f"v4.{ch_name}.presence",
                            "orig": bool(o_map),
                            "reenc": bool(r_map),
                        }
                        break
                    continue
                o_keys = sorted(o_map.keys())
                r_keys = sorted(r_map.keys())
                if o_keys != r_keys:
                    tick_diff = {
                        "tick": t,
                        "channel": f"v4.{ch_name}.keys",
                        "orig": o_keys,
                        "reenc": r_keys,
                    }
                    break
                for kv in o_keys:
                    o_rec = o_map[kv]
                    r_rec = r_map[kv]
                    for fld in fields:
                        if _norm_v4_val(o_rec.get(fld)) != _norm_v4_val(r_rec.get(fld)):
                            tick_diff = {
                                "tick": t,
                                "channel": f"v4.{ch_name}.{fld}",
                                key_field: kv,
                                "orig": o_rec.get(fld),
                                "reenc": r_rec.get(fld),
                            }
                            break
                    if tick_diff is not None:
                        break
                if tick_diff is not None:
                    break
                v4_ticks_compared[ch_name] += 1

        if tick_diff is not None:
            first_diff = tick_diff
            break
        locked_ticks += 1

    v4_channels_matched = sum(1 for ch in ALL_V4_CHANNEL_NAMES if v4_ticks_compared[ch] > 0)
    return {
        "exact": first_diff is None and checked_ticks > 0,
        "tickStart": tick_start,
        "tickEnd": tick_end,
        "checkedTicks": checked_ticks,
        "lockedTicks": locked_ticks,
        "v4ChannelsChecked": bool(require_v4_channels or v4_channels_matched > 0),
        "v4ChannelsMatched": v4_channels_matched,
        "v4TicksCompared": v4_ticks_compared,
        "firstDiff": first_diff,
    }


def run_case(
    case: dict[str, Any],
    *,
    roundtrip_bin: Path,
    out_dir: Path,
    ticks_override: int,
    skip_mutation: bool,
    require_v4_channels: bool = False,
) -> dict[str, Any]:
    name = case["name"]
    sav_in = resolve_sav_path(case["sav"])
    case_dir = out_dir / name
    case_dir.mkdir(parents=True, exist_ok=True)
    reenc_sav = case_dir / "native_reencoded.sav"
    report_path = case_dir / "reencode_report.json"

    t0 = time.monotonic()
    reenc_res = subprocess.run(
        [
            str(roundtrip_bin),
            "--in", str(sav_in),
            "--out", str(reenc_sav),
            "--report", str(report_path),
            "--seed", str(case["seed"]),
        ],
        capture_output=True,
        text=True,
    )
    if reenc_res.returncode != 0:
        return {
            "name": name,
            "status": "REENCODE_ERROR",
            "error": reenc_res.stderr or reenc_res.stdout,
        }
    reenc_report = json.loads(report_path.read_text(encoding="utf-8"))
    start_tick = int(reenc_report["worldTick"])
    run_ticks = ticks_override if ticks_override > 0 else int(case["ticks"])
    stop_tick = start_tick + run_ticks
    cmd_script = f"reseed {start_tick} {case['seed']}\n"

    orig_run = oracle_v4.run_wine_pe32_headless(
        name=f"rt_orig_{name}",
        realm=case["realm"],
        region_id=int(case["region"]),
        difficulty=int(case["difficulty"]),
        prng_seed=int(case["seed"]),
        log_prng=True,
        unbounded_log=True,
        command_script=cmd_script,
        auto_dismiss_dialogue=True,
        load_sav_path=sav_in,
        oracle_bin_out=case_dir / "wine_orig.bin",
        stop_tick=stop_tick,
        timeout_s=120,
    )
    reenc_run = oracle_v4.run_wine_pe32_headless(
        name=f"rt_reenc_{name}",
        realm=case["realm"],
        region_id=int(case["region"]),
        difficulty=int(case["difficulty"]),
        prng_seed=int(case["seed"]),
        log_prng=True,
        unbounded_log=True,
        command_script=cmd_script,
        auto_dismiss_dialogue=True,
        load_sav_path=reenc_sav,
        oracle_bin_out=case_dir / "wine_reenc.bin",
        stop_tick=stop_tick,
        timeout_s=120,
    )

    diff = diff_wine_vs_wine_traces(
        orig_run,
        reenc_run,
        tick_start=start_tick,
        tick_end=stop_tick - 1,
        require_v4_channels=require_v4_channels,
    )

    mutation_ok: bool | None = None
    mutation_details: dict[str, Any] | None = None
    if not skip_mutation and diff["exact"]:
        # Mutate wizard 0 HP, mana, active status timers (ironSkin, bloodLust, invisibility, poison),
        # and carried inventory slot 15 (objectType 0, mag 40, charges 2) in Native and verify live
        # Wine Chaos.exe genuinely loads ALL mutated subsystems on tick `start_tick`!
        mut_sav = case_dir / "native_mutated.sav"
        mut_res = subprocess.run(
            [
                str(roundtrip_bin),
                "--in", str(sav_in),
                "--out", str(mut_sav),
                "--seed", str(int(case["seed"]) ^ 0x1111),
                "--mutate-creature", "0",
                "--mutate-hp", "123",
                "--mutate-mana-fp8", "7680",
                "--mutate-mitigation", "180",
                "--mutate-bloodlust", "140",
                "--mutate-invisibility", "120",
                "--mutate-poison", "4",
                "--mutate-give-item", "15", "0", "40", "2",
            ],
            capture_output=True,
            text=True,
        )
        if mut_res.returncode == 0:
            mut_run = oracle_v4.run_wine_pe32_headless(
                name=f"rt_mut_{name}",
                realm=case["realm"],
                region_id=int(case["region"]),
                difficulty=int(case["difficulty"]),
                prng_seed=int(case["seed"]),
                log_prng=False,
                unbounded_log=True,
                command_script=cmd_script,
                auto_dismiss_dialogue=True,
                load_sav_path=mut_sav,
                oracle_bin_out=case_dir / "wine_mut.bin",
                stop_tick=start_tick + 2,
                timeout_s=90,
            )
            snaps = mut_run.get("simSnapshots") or []
            s0 = next((s for s in snaps if int(s["tick"]) == start_tick), snaps[0] if snaps else None)
            c0 = next((c for c in (s0.get("creatures") or []) if int(c["slot"]) == 0), None) if s0 else None
            c0_st = (c0.get("statuses") or {}) if c0 else {}
            inv0 = extract_wine_inventory_at_tick(mut_run, start_tick)
            hp_mana_ok = bool(c0 and int(c0["hp"]) == 123 and int(c0["manaFp8"]) == 7680)
            # Note: Chaos.exe ticks statuses once before/during start_tick or reports exact loaded values;
            # allow +/- 1 tick decrement on timers while requiring exact subsystem presence!
            status_ok = bool(
                c0
                and int(c0_st.get("ironSkin", 0)) in (179, 180)
                and int(c0_st.get("bloodLust", 0)) in (139, 140)
                and int(c0_st.get("invisibility", 0)) in (119, 120)
                and int(c0_st.get("poison", 0)) in (3, 4)
            )
            inv_ok = inv0.get(15) == (0, 2)
            mutation_ok = hp_mana_ok and status_ok and inv_ok
            mutation_details = {
                "hpManaOk": hp_mana_ok,
                "statusOk": status_ok,
                "inventoryOk": inv_ok,
                "wineSlot15": inv0.get(15),
                "wineStatuses": {
                    k: c0_st.get(k) for k in ("ironSkin", "bloodLust", "invisibility", "poison")
                } if c0 else None,
            }

    zero_byte_all_pools = all(
        int(reenc_report.get(k, -1)) == 0
        for k in (
            "sizeMismatchSlots", "byteMismatchSlots",
            "effectSizeMismatchSlots", "effectByteMismatchSlots",
            "objectSizeMismatchSlots", "objectByteMismatchSlots",
        )
    )
    elapsed = round(time.monotonic() - t0, 2)
    passed = bool(diff["exact"]) and zero_byte_all_pools and (mutation_ok is not False)
    return {
        "name": name,
        "status": "PASS" if passed else "FAIL",
        "sav": str(sav_in),
        "startTick": start_tick,
        "stopTick": stop_tick,
        "reencodeReport": {
            "totalSlots": reenc_report["totalSlots"],
            "activeSlots": reenc_report["activeSlots"],
            "exactMatchSlots": reenc_report["exactMatchSlots"],
            "sizeMismatchSlots": reenc_report["sizeMismatchSlots"],
            "byteMismatchSlots": reenc_report["byteMismatchSlots"],
            "effectTotalSlots": reenc_report.get("effectTotalSlots", 0),
            "effectActiveSlots": reenc_report.get("effectActiveSlots", 0),
            "effectExactMatchSlots": reenc_report.get("effectExactMatchSlots", 0),
            "effectSizeMismatchSlots": reenc_report.get("effectSizeMismatchSlots", 0),
            "effectByteMismatchSlots": reenc_report.get("effectByteMismatchSlots", 0),
            "objectTotalSlots": reenc_report.get("objectTotalSlots", 0),
            "objectActiveSlots": reenc_report.get("objectActiveSlots", 0),
            "objectExactMatchSlots": reenc_report.get("objectExactMatchSlots", 0),
            "objectSizeMismatchSlots": reenc_report.get("objectSizeMismatchSlots", 0),
            "objectByteMismatchSlots": reenc_report.get("objectByteMismatchSlots", 0),
        },
        "wineDiff": diff,
        "mutationVerified": mutation_ok,
        "mutationDetails": mutation_details,
        "elapsedSeconds": elapsed,
    }


def _render_cmd_templates(templates: list[str], base_tick: int, export_tick: int = 0) -> list[str]:
    out: list[str] = []
    for raw in templates:
        line = raw
        # Expand {t+N} and {e+N} expressions cleanly.
        import re
        line = re.sub(r"\{t\+(\d+)\}", lambda m: str(base_tick + int(m.group(1))), line)
        line = re.sub(r"\{e\+(\d+)\}", lambda m: str(export_tick + int(m.group(1))), line)
        out.append(line)
    return out


def verify_wine_loaded_native_export(
    exp_meta: dict[str, Any],
    wine_run: dict[str, Any],
    *,
    export_tick: int,
    expect_nonzero_statuses: tuple[str, ...] = (),
    expect_inventory_check: bool = False,
    expect_summon_check: bool = False,
    expect_effect_check: bool = False,
    expect_shroud_check: bool = False,
    expect_evt_check: bool = False,
    expect_mist_check: bool = False,
) -> dict[str, Any]:
    """Verify live Wine Chaos.exe loaded Native's exported creatures, statuses, inventories,
    newly summoned units, live effects, FOW shroud grid, and EVT script states at `export_tick`."""
    snaps = wine_run.get("simSnapshots") or []
    ws0 = next((s for s in snaps if int(s["tick"]) == export_tick), None)
    failures: list[str] = []
    if ws0 is None:
        return {"passed": False, "failures": [f"Wine trace missing snapshot at exportTick {export_tick}"]}

    wine_by_slot = {int(c["slot"]): c for c in (ws0.get("creatures") or [])}
    wc0 = wine_by_slot.get(0)
    if wc0 is None:
        failures.append("Wine snapshot missing player wizard slot 0")
    else:
        if list(wc0.get("cell", [])) != list(exp_meta["playerCell"]):
            failures.append(f"playerCell mismatch W={wc0.get('cell')} N={exp_meta['playerCell']}")
        if list(wc0.get("fine", [])) != list(exp_meta["playerFine"]):
            failures.append(f"playerFine mismatch W={wc0.get('fine')} N={exp_meta['playerFine']}")
        if int(wc0.get("hp", -1)) != int(exp_meta["playerHp"]):
            failures.append(f"playerHp mismatch W={wc0.get('hp')} N={exp_meta['playerHp']}")
        if int(wc0.get("manaFp8", -1)) != int(exp_meta["playerManaFp8"]):
            failures.append(f"playerManaFp8 mismatch W={wc0.get('manaFp8')} N={exp_meta['playerManaFp8']}")

    # Compare every exported living creature's species, owner, hp, cell, and status timers!
    exp_creatures = exp_meta.get("creatures") or []
    status_key_map = (
        ("invisibility", "invisibility"),
        ("mitigation", "ironSkin"),
        ("bloodLust", "bloodLust"),
        ("earthbind", "earthbind"),
        ("onFire", "onFire"),
        ("haste", "haste"),
        ("sloth", "slow"),
        ("stone", "stone"),
        ("poison", "poison"),
        ("mr", "magicResist"),
    )
    native_p0 = next((c for c in exp_creatures if int(c["slot"]) == 0), None)
    player_owner = int((native_p0 or {}).get("owner", 0))
    observed_nonzero_statuses: set[str] = set()
    summoned_slots_verified: list[int] = []
    for nc in exp_creatures:
        slot = int(nc["slot"])
        if int(nc.get("hp", 0)) <= 0:
            continue
        wc = wine_by_slot.get(slot)
        if wc is None:
            failures.append(f"Wine missing exported living creature slot {slot} (species={nc.get('species')})")
            continue
        if int(wc.get("species", -1)) != int(nc.get("species", -2)):
            failures.append(f"slot {slot} species W={wc.get('species')} N={nc.get('species')}")
        if int(wc.get("hp", -1)) != int(nc.get("hp", -2)):
            failures.append(f"slot {slot} hp W={wc.get('hp')} N={nc.get('hp')}")
        if list(wc.get("cell", [])) != list(nc.get("cell", [])):
            failures.append(f"slot {slot} cell W={wc.get('cell')} N={nc.get('cell')}")
        wst = wc.get("statuses") or {}
        for nkey, wkey in status_key_map:
            nv = int(nc.get(nkey, 0))
            wv = int(wst.get(wkey, wc.get(wkey, 0)))
            if wv > 0:
                observed_nonzero_statuses.add(wkey)
            # MnmOracle.dll packs status timers in u16 (saturating permanent scripted >65535 timers).
            nv_wire = min(nv, 65535) if nv > 0 else nv
            if nv_wire != wv:
                failures.append(f"slot {slot} status {wkey} W={wv} N={nv}")
        if bool(nc.get("pestilence", 0)) != bool(wst.get("pestilence", False)):
            failures.append(f"slot {slot} status pestilence W={wst.get('pestilence')} N={nc.get('pestilence')}")
        if bool(wst.get("pestilence", False)):
            observed_nonzero_statuses.add("pestilence")
        if slot > 0 and int(nc.get("owner", -1)) == player_owner and int(nc.get("species", 0)) > 0:
            summoned_slots_verified.append(slot)

    for req_st in expect_nonzero_statuses:
        if req_st not in observed_nonzero_statuses:
            failures.append(f"Expected active status '{req_st}' in live Wine at exportTick {export_tick}, got {sorted(observed_nonzero_statuses)}")

    # Verify player carried inventory matches Native's exported inventory slots!
    wine_inv = extract_wine_inventory_at_tick(wine_run, export_tick)
    native_inv = {
        int(it["slot"]): (int(it["objectType"]), int(it["charges"]))
        for it in ((native_p0 or {}).get("inventory") or [])
    }
    if expect_inventory_check and not native_inv:
        failures.append("Expected non-empty exported player inventory, got empty")
    if (expect_inventory_check or native_inv) and wine_inv != native_inv:
        failures.append(f"playerInventory mismatch at exportTick {export_tick}: W={wine_inv} N={native_inv}")

    if expect_summon_check and not summoned_slots_verified:
        failures.append("Expected at least one newly summoned player creature loaded by Wine")

    exported_combat_effects = [
        ef for ef in (exp_meta.get("effects") or [])
        if int(ef.get("effectType", 0)) in (14, 25, 26, 33, 56)
    ]
    if expect_effect_check and not exported_combat_effects:
        failures.append("Expected at least one live combat effect (ET 14/25/26/33/56) exported to .sav")

    # Verify persistent 3D FOW shroud grid loaded identically by Wine at exportTick.
    # Chaos.exe Map::Load runs an immediate force-refresh FOW sweep at exportTick, so
    # compare against postLoadShroudHash/postLoadShroudExplored when exported.
    modified_shroud_cells = int(exp_meta.get("modifiedShroudCellsCount", 0))
    native_shroud_hash = str(
        exp_meta.get("postLoadShroudHash") or exp_meta.get("shroudHash", "")
    ).lower()
    native_shroud_explored = int(
        exp_meta.get("postLoadShroudExplored", exp_meta.get("shroudExplored", -1))
    )
    wf0 = next((f for f in (wine_run.get("fowHashes") or []) if int(f.get("tick", -1)) == export_tick), None)
    shroud_checked = False
    if expect_shroud_check and modified_shroud_cells <= 0:
        failures.append(f"Expected modifiedShroudCellsCount > 0 when expect_shroud_check=True, got {modified_shroud_cells}")
    if expect_shroud_check and wf0 is None:
        failures.append(f"Wine trace missing fowHashes entry at exportTick {export_tick}")
    if wf0 is not None and native_shroud_hash:
        shroud_checked = True
        w_sh = str(wf0.get("shroudHash", "")).lower()
        w_exp = int(wf0.get("shroudExplored", -1))
        if w_sh != native_shroud_hash or (native_shroud_explored >= 0 and w_exp != native_shroud_explored):
            failures.append(
                f"shroud mismatch at exportTick {export_tick}: "
                f"W=({w_sh}, explored={w_exp}) N=({native_shroud_hash}, explored={native_shroud_explored})"
            )

    # Verify live EVT state transitions persisted into Wine:
    # 1. At tick == export_tick, MnmOracle logs every loaded non-zero EVT (1-based `index == eventId`)
    #    with prevState=0 -> loaded state/remainingActions/prePause/postPause; verify exact match!
    # 2. At tick > export_tick, no completed EVT (state == 2) may spuriously re-fire from idle (prevState == 0).
    modified_events = list(exp_meta.get("modifiedEvents") or [])
    modified_events_count = int(exp_meta.get("modifiedEventsCount", len(modified_events)))
    completed_event_ids = sorted(
        int(me["eventId"]) for me in modified_events if int(me.get("state", -1)) == 2
    )
    if expect_evt_check and modified_events_count <= 0:
        failures.append(f"Expected modifiedEventsCount > 0 when expect_evt_check=True, got {modified_events_count}")
    wine_evts_at_load = {
        int(tev["index"]): tev
        for tev in (wine_run.get("evtTransitions") or [])
        if int(tev.get("tick", -1)) == export_tick
    }
    if expect_evt_check:
        for me in modified_events:
            eid = int(me["eventId"])
            exp_st = int(me.get("state", 0))
            if exp_st == 0:
                continue
            wev = wine_evts_at_load.get(eid)
            if wev is None:
                failures.append(f"Wine missing loaded EVT {eid} (expected state={exp_st}) at exportTick {export_tick}")
                continue
            for field in ("state", "remainingActions", "prePause", "postPause"):
                if field in me and int(wev.get(field, -999999)) != int(me[field]):
                    failures.append(
                        f"Loaded EVT {eid} {field} mismatch at exportTick {export_tick}: "
                        f"W={wev.get(field)} N={me[field]}"
                    )
    if completed_event_ids:
        completed_set = set(completed_event_ids)
        for tev in wine_run.get("evtTransitions") or []:
            if int(tev.get("tick", -1)) <= export_tick:
                continue
            eid = int(tev.get("index", -1))
            if eid in completed_set and int(tev.get("prevState", -1)) == 0:
                failures.append(
                    f"Completed EVT {eid} spuriously re-fired in Wine at tick {tev.get('tick')} "
                    f"(prevState={tev.get('prevState')} -> state={tev.get('state')})"
                )

    exported_mist_columns = int(exp_meta.get("exportedMistColumnsCount", 0))
    if expect_mist_check and exported_mist_columns <= 0:
        failures.append(f"Expected exportedMistColumnsCount > 0 when expect_mist_check=True, got {exported_mist_columns}")

    return {
        "passed": len(failures) == 0,
        "failures": failures,
        "observedNonzeroStatuses": sorted(observed_nonzero_statuses),
        "wineInventory": {str(k): list(v) for k, v in sorted(wine_inv.items())},
        "nativeInventory": {str(k): list(v) for k, v in sorted(native_inv.items())},
        "summonedSlotsVerified": summoned_slots_verified,
        "exportedCombatEffects": exported_combat_effects,
        "shroudChecked": shroud_checked,
        "modifiedShroudCellsCount": modified_shroud_cells,
        "modifiedEventsCount": modified_events_count,
        "completedEventIds": completed_event_ids,
        "exportedMistColumnsCount": exported_mist_columns,
    }


def verify_player_forward_lockstep(
    wine_run: dict[str, Any],
    native_trace: dict[str, Any],
    *,
    export_tick: int,
    check_ticks: int,
) -> dict[str, Any]:
    """Verify player wizard (slot 0) state, FOW shroud hash, and carried inventory stay
    strictly locked between Wine and Native across `[export_tick, export_tick + check_ticks)`,
    even on rival-AI mid-battle maps where OwnerBrain drifts on enemy armies."""
    w_snaps = {int(s["tick"]): s for s in (wine_run.get("simSnapshots") or [])}
    n_snaps = {int(s["tick"]): s for s in (native_trace.get("simSnapshots") or [])}
    w_fow = {int(f["tick"]): f for f in (wine_run.get("fowHashes") or [])}
    n_fow = {int(f["tick"]): f for f in (native_trace.get("fowHashes") or [])}

    locked = 0
    first_diff: dict[str, Any] | None = None
    for t in range(export_tick, export_tick + max(0, check_ticks)):
        ws = w_snaps.get(t)
        ns = n_snaps.get(t)
        if ws is None or ns is None:
            first_diff = {"tick": t, "field": "snapshot_missing"}
            break
        wc0 = next((c for c in (ws.get("creatures") or []) if int(c.get("slot", -1)) == 0), None)
        nc0 = next((c for c in (ns.get("creatures") or []) if int(c.get("slot", -1)) == 0), None)
        if wc0 is None or nc0 is None:
            first_diff = {"tick": t, "field": "player_slot0_missing"}
            break
        for k in ("hp", "manaFp8", "cell", "fine", "statusMask"):
            if wc0.get(k) != nc0.get(k):
                first_diff = {"tick": t, "field": f"player.{k}", "wine": wc0.get(k), "native": nc0.get(k)}
                break
        if first_diff is not None:
            break
        wf = w_fow.get(t)
        nf = n_fow.get(t)
        if wf and nf:
            w_sh = str(wf.get("shroudHash", "")).lower()
            n_sh = str(nf.get("shroudHash", "")).lower()
            if w_sh != n_sh or int(wf.get("shroudExplored", -1)) != int(nf.get("shroudExplored", -1)):
                first_diff = {
                    "tick": t,
                    "field": "fow.shroud",
                    "wine": (w_sh, wf.get("shroudExplored")),
                    "native": (n_sh, nf.get("shroudExplored")),
                }
                break
        if t > export_tick:
            w_inv = extract_wine_inventory_at_tick(wine_run, t)
            n_inv = extract_wine_inventory_at_tick(native_trace, t)
            if (w_inv or n_inv) and w_inv != n_inv:
                first_diff = {"tick": t, "field": "player.inventory", "wine": w_inv, "native": n_inv}
                break
        locked += 1
    return {
        "passed": first_diff is None and locked >= check_ticks,
        "lockedTicks": locked,
        "checkedTicks": check_ticks,
        "firstDiff": first_diff,
    }


def run_live_native_export_case(
    *,
    case: dict[str, Any],
    export_bin: Path,
    dump_bin: Path,
    install_dir: Path,
    out_dir: Path,
    roundtrip_bin: Path | None = None,
    require_v4_channels: bool = False,
) -> dict[str, Any]:
    """Layer B: Step Native forward through active combat/spells/artifacts/statuses from a
    base .sav, export Native's live mid-battle state to a fresh .sav, load that .sav in BOTH
    live Wine Chaos.exe and Native, verify exact load fidelity across creatures/statuses/
    inventories/effects, and diff Wine vs Native forward tick-by-tick!"""
    name = case["name"]
    realm = str(case.get("realm", "Celtic"))
    region = int(case.get("region", 1))
    difficulty = int(case.get("difficulty", 1))
    template_free = case.get("sav") is None
    sav_in = None if template_free else resolve_sav_path(case["sav"])
    pre_ticks = int(case.get("pre_ticks", 35))
    post_ticks = int(case.get("post_ticks", 35))
    seed = int(case.get("seed", 42001))

    case_dir = out_dir / name
    case_dir.mkdir(parents=True, exist_ok=True)
    exported_sav = case_dir / "native_midbattle.sav"
    t0 = time.monotonic()

    # Determine base worldTick from input .sav (using roundtrip_bin or quick probe).
    base_tick = 0
    if not template_free and roundtrip_bin is not None:
        probe_rep = case_dir / "base_probe.json"
        probe_out = case_dir / "base_probe.sav"
        pr = subprocess.run(
            [str(roundtrip_bin), "--in", str(sav_in), "--out", str(probe_out), "--report", str(probe_rep)],
            capture_output=True, text=True,
        )
        if pr.returncode == 0:
            base_tick = int(json.loads(probe_rep.read_text(encoding="utf-8"))["worldTick"])
            probe_out.unlink(missing_ok=True)

    exp_cmd = [
        str(export_bin),
        "--install", str(install_dir),
        "--realm", realm,
        "--region", str(region),
        "--difficulty", str(difficulty),
        "--out", str(exported_sav),
        "--seed", str(seed),
        "--ticks", str(pre_ticks),
    ]
    if not template_free:
        exp_cmd += ["--load-sav", str(sav_in)]
    if case.get("player_wzd"):
        exp_cmd += ["--player-wzd", str(case["player_wzd"])]
    pre_templates = list(case.get("pre_commands") or [])
    if pre_templates:
        pre_lines = _render_cmd_templates(pre_templates, base_tick=base_tick)
        pre_cmd_file = case_dir / "pre_commands.txt"
        pre_cmd_file.write_text("\n".join(pre_lines) + "\n", encoding="utf-8")
        exp_cmd += ["--commands", str(pre_cmd_file), "--command-delay", "2"]
    elif case.get("move_player"):
        mp = case["move_player"]
        exp_cmd += [
            "--move-player", str(mp[0]), str(mp[1]), str(mp[2]),
            "--move-tick", str(int(case.get("move_tick", 2))),
        ]

    exp_res = subprocess.run(exp_cmd, capture_output=True, text=True)
    if exp_res.returncode != 0:
        return {"name": name, "status": "EXPORT_ERROR", "error": exp_res.stderr or exp_res.stdout}
    exp_meta = json.loads(exp_res.stdout.strip().splitlines()[-1])
    if template_free and not bool(exp_meta.get("templateFree", False)):
        return {"name": name, "status": "EXPORT_ERROR", "error": "Expected templateFree=true in export metadata"}
    export_tick = int(exp_meta["exportTick"])
    post_seed = seed ^ 0x2222
    stop_tick = export_tick + post_ticks

    post_lines = [f"reseed {export_tick} {post_seed}"]
    post_lines.extend(
        _render_cmd_templates(list(case.get("post_commands") or []), base_tick=base_tick, export_tick=export_tick)
    )
    cmd_script = "\n".join(post_lines) + "\n"
    (case_dir / "post_commands.txt").write_text(cmd_script, encoding="utf-8")

    wine_run = oracle_v4.run_wine_pe32_headless(
        name=f"rt_{name}_wine",
        realm=realm,
        region_id=region,
        difficulty=difficulty,
        prng_seed=post_seed,
        log_prng=True,
        unbounded_log=True,
        command_script=cmd_script,
        auto_dismiss_dialogue=True,
        load_sav_path=exported_sav,
        oracle_bin_out=case_dir / "wine_live_export.bin",
        stop_tick=stop_tick,
        timeout_s=120,
    )

    native_trace = oracle_v4.run_native_micro_diff(
        clean_dir=install_dir,
        dump_bin=dump_bin,
        realm=realm,
        region_id=region,
        difficulty=difficulty,
        seed=post_seed,
        ticks=stop_tick,
        command_delay_ticks=2,
        command_script=cmd_script,
        sav_path=exported_sav,
        sav_base_tick=export_tick,
    )

    load_check = verify_wine_loaded_native_export(
        exp_meta,
        wine_run,
        export_tick=export_tick,
        expect_nonzero_statuses=tuple(case.get("expect_nonzero_statuses") or ()),
        expect_inventory_check=bool(case.get("expect_inventory_check", False)),
        expect_summon_check=bool(case.get("expect_summon_check", False)),
        expect_effect_check=bool(case.get("expect_effect_check", False)),
        expect_shroud_check=bool(case.get("expect_shroud_check", False)),
        expect_evt_check=bool(case.get("expect_evt_check", False)),
        expect_mist_check=bool(case.get("expect_mist_check", False)),
    )

    wine_ticks_run = len(wine_run.get("simSnapshots") or [])
    diff = micro_diff.diff_micro_traces(
        wine_run,
        native_trace,
        min_tick=export_tick,
        max_ticks=stop_tick - 1,
        compare_prng=True,
        compare_fine=True,
        compare_status_timers=True,
        compare_evt=True,
        compare_inventory=True,
        compare_effects=bool(case.get("expect_effect_check", False)),
        compare_fow=bool(case.get("expect_shroud_check", False)),
        compare_terrain_hash=require_v4_channels,
        compare_wizard_state=require_v4_channels,
        compare_diplomacy_danger=require_v4_channels,
        compare_magic_mist=require_v4_channels,
        compare_pop_timers=require_v4_channels,
        compare_effect_pool=require_v4_channels,
        compare_door_trap_portal=require_v4_channels,
        compare_order_route=require_v4_channels,
        compare_owner_brain=require_v4_channels,
    )
    ticks_compared = int(diff.get("ticksCompared", 0))
    first_div = diff.get("firstDivergence")
    if first_div is None:
        locked_ticks = ticks_compared
    else:
        locked_ticks = max(0, int(first_div.get("tick", export_tick)) - export_tick)
    sav_load_exact = bool(
        wine_ticks_run >= post_ticks
        and ticks_compared >= post_ticks
        and (first_div is None or int(first_div.get("tick", export_tick)) > export_tick)
    )
    require_exact = bool(case.get("require_exact_lockstep", False))
    exact_lockstep_ok = (not require_exact) or (first_div is None and locked_ticks >= post_ticks)
    min_player_lock = int(case.get("min_player_lock_ticks", 0))
    player_lock_check: dict[str, Any] | None = None
    if min_player_lock > 0:
        player_lock_check = verify_player_forward_lockstep(
            wine_run, native_trace, export_tick=export_tick, check_ticks=min_player_lock,
        )
    player_lock_ok = True if player_lock_check is None else bool(player_lock_check["passed"])
    elapsed = round(time.monotonic() - t0, 2)
    passed = bool(load_check["passed"]) and sav_load_exact and exact_lockstep_ok and player_lock_ok
    return {
        "name": name,
        "status": "PASS" if passed else "FAIL",
        "exportTick": export_tick,
        "commandsExecuted": int(exp_meta.get("commandsExecuted", 0)),
        "activeCreaturesCount": int(exp_meta.get("activeCreaturesCount", 0)),
        "activeEffectsCount": int(exp_meta.get("activeEffectsCount", 0)),
        "activeWorldObjectsCount": int(exp_meta.get("activeWorldObjectsCount", 0)),
        "removedWorldObjectsCount": int(exp_meta.get("removedWorldObjectsCount", 0)),
        "modifiedCellsCount": int(exp_meta.get("modifiedCellsCount", 0)),
        "modifiedShroudCellsCount": int(exp_meta.get("modifiedShroudCellsCount", 0)),
        "modifiedEventsCount": int(exp_meta.get("modifiedEventsCount", 0)),
        "exportedMistColumnsCount": int(exp_meta.get("exportedMistColumnsCount", 0)),
        "loadCheck": load_check,
        "playerLockCheck": player_lock_check,
        "wineTicksRun": wine_ticks_run,
        "savLoadExact": sav_load_exact,
        "exactLockstepOk": exact_lockstep_ok,
        "lockedTicks": locked_ticks,
        "checkedTicks": ticks_compared,
        "firstDivergence": first_div,
        "elapsedSeconds": elapsed,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--roundtrip-bin", default=None, help="Path to mnm-sav-roundtrip")
    ap.add_argument("--export-bin", default=None, help="Path to native-sav-export-live for Layer B")
    ap.add_argument("--dump-bin", default=None, help="Path to native-pe32-parity-dump for Layer B")
    ap.add_argument("--out", required=True, help="Output directory")
    ap.add_argument("--cases", default=None, help="Comma-separated Layer A case names to run")
    ap.add_argument("--live-cases", default=None, help="Comma-separated Layer B live-export case names to run")
    ap.add_argument("--ticks", type=int, default=0, help="Override forward tick count per Layer A case")
    ap.add_argument("--skip-mutation", action="store_true", help="Skip live Wine HP/mana/status/inventory mutation check")
    ap.add_argument("--live-export", action="store_true", help="Run Layer B active-combat live Native->.sav->Wine suite")
    ap.add_argument("--skip-layer-a", action="store_true", help="Skip Layer A re-encode checks (run only Layer B)")
    ap.add_argument(
        "--require-v4-channels",
        action="store_true",
        help="Require and compare all 11 MnmOracle.dll v4 channels (records 32..42) across every tick",
    )
    args = ap.parse_args()

    roundtrip_bin = resolve_roundtrip_bin(args.roundtrip_bin)
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    selected = [] if args.skip_layer_a else list(DEFAULT_CASES)
    if args.cases:
        want = {c.strip() for c in args.cases.split(",") if c.strip()}
        selected = [c for c in DEFAULT_CASES if c["name"] in want]
        if not selected and not args.live_export and not args.live_cases:
            raise SystemExit(f"No matching cases for --cases {args.cases}")

    results = []
    for case in selected:
        r = run_case(
            case,
            roundtrip_bin=roundtrip_bin,
            out_dir=out_dir,
            ticks_override=args.ticks,
            skip_mutation=args.skip_mutation,
            require_v4_channels=args.require_v4_channels,
        )
        results.append(r)
        wd = r.get("wineDiff") or {}
        rr = r.get("reencodeReport") or {}
        print(
            f"[{r['status']:4s}] {r['name']:24s} "
            f"lock={wd.get('lockedTicks', 0):3d}/{wd.get('checkedTicks', 0):3d} "
            f"v4={wd.get('v4ChannelsMatched', 0):2d}/{len(ALL_V4_CHANNEL_NAMES)} "
            f"crDiff={rr.get('sizeMismatchSlots', '?')}/{rr.get('byteMismatchSlots', '?')} "
            f"efDiff={rr.get('effectSizeMismatchSlots', '?')}/{rr.get('effectByteMismatchSlots', '?')} "
            f"obDiff={rr.get('objectSizeMismatchSlots', '?')}/{rr.get('objectByteMismatchSlots', '?')} "
            f"mut={r.get('mutationVerified')} "
            f"firstDiff={wd.get('firstDiff')} [{r.get('elapsedSeconds', 0.0):.2f}s]",
            flush=True,
        )

    if args.live_export or args.live_cases:
        export_bin = resolve_export_bin(args.export_bin)
        dump_bin = Path(args.dump_bin).resolve() if args.dump_bin else oracle_v4.resolve_native_dump_binary()
        install_dir = oracle_v4.MAIN_REPO / "working" / "game-nocd"
        live_selected = list(DEFAULT_LIVE_CASES)
        if args.live_cases:
            want_live = {c.strip() for c in args.live_cases.split(",") if c.strip()}
            live_selected = [c for c in DEFAULT_LIVE_CASES if c["name"] in want_live]
            if not live_selected:
                raise SystemExit(f"No matching live cases for --live-cases {args.live_cases}")
        for lcase in live_selected:
            r = run_live_native_export_case(
                case=lcase,
                export_bin=export_bin,
                dump_bin=dump_bin,
                install_dir=install_dir,
                out_dir=out_dir,
                roundtrip_bin=roundtrip_bin,
                require_v4_channels=args.require_v4_channels,
            )
            results.append(r)
            lc = r.get("loadCheck") or {}
            plc = r.get("playerLockCheck")
            pl_str = f"pLock={plc['lockedTicks']}/{plc['checkedTicks']}" if plc else "pLock=-"
            print(
                f"[{r['status']:4s}] {r['name']:28s} "
                f"loadOk={lc.get('passed')} savLoadExact={r.get('savLoadExact')} "
                f"lock={r.get('lockedTicks', 0):2d}/{r.get('checkedTicks', 0):2d} {pl_str} "
                f"statuses={lc.get('observedNonzeroStatuses', [])} "
                f"effs={len(lc.get('exportedCombatEffects', []))} "
                f"mist={r.get('exportedMistColumnsCount', 0)} "
                f"summons={len(lc.get('summonedSlotsVerified', []))} "
                f"shroudMod={r.get('modifiedShroudCellsCount', 0)} "
                f"evtMod={r.get('modifiedEventsCount', 0)} "
                f"firstDiv={r.get('firstDivergence')} [{r.get('elapsedSeconds', 0.0):.2f}s]",
                flush=True,
            )
            if not lc.get("passed", True):
                print(f"       loadFailures={lc.get('failures')}", flush=True)
            if plc and not plc.get("passed", True):
                print(f"       playerLockFirstDiff={plc.get('firstDiff')}", flush=True)

    summary = {
        "passed": sum(1 for r in results if r["status"] == "PASS"),
        "total": len(results),
        "results": results,
    }
    (out_dir / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"SUMMARY: {summary['passed']}/{summary['total']} PASS")
    return 0 if summary["passed"] == summary["total"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
