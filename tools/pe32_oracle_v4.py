#!/usr/bin/env python3
"""Shared PE32 v4 differential oracle decoder and headless Wine/Native runners.

Decodes MNMORCL1 v1..v4 binary logs emitted by MnmOracle.dll, including:
  - PRNG seed/draw streams (R250::Seed 0x0054e170, R250::Next 0x0054e200)
  - Exhaustive Tick-1 struct/init tables (CreatureDef[0..27], 8 HTH matrices,
    SpellDef[0..102], ObjectSpec[0..122], WorldObject[], EVT events, extended
    Creature[], and map/PoP header)
  - Engine command-queue injection logs (NetClient 0x006a2898 / 0x00537bd0)
"""
from __future__ import annotations

import atexit
import configparser
import ctypes as c
from contextlib import contextmanager
import gzip
import hashlib
import importlib.util
import json
import mmap
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
from typing import Any

REPO = Path(__file__).resolve().parents[1]
MAIN_REPO = Path("/home/hoff/swdev/magic_and_mayhem_mod")
EXPECTED_NOCD_SHA256 = "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"

# Exact verified Chaos.exe (40209ca7) hook sites and prologue bytes (v4: 8 hooks)
ORACLE_HOOKS_V4 = (
    ("World::Update", 0x0046AFC0, bytes.fromhex("83ec74535556")),
    ("Effect::SetType", 0x00494AB0, bytes.fromhex("8b44240481ec4c010000")),
    ("SoundManager::PlaySoundId", 0x0056F000, bytes.fromhex("53558be95657")),
    ("PlaySpellCastSound", 0x00571180, bytes.fromhex("8b442404c705903d6f0000000000")),
    ("PlaySound3D", 0x00571310, bytes.fromhex("a1b4016b0053")),
    ("Animation::StartSequence", 0x00464CB0, bytes.fromhex("8b4424045356")),
    ("R250::Seed", 0x0054E170, bytes.fromhex("558bec8b4508")),
    ("R250::Next", 0x0054E200, bytes.fromhex("8b01568b148540b95e00")),
)

REC_INIT = 1
REC_WORLD_TICK = 2
REC_EFFECT_SET_TYPE = 3
REC_SOUND_2D = 4
REC_SOUND_SPELL_CAST = 5
REC_SOUND_3D = 6
REC_ANIM_SEQ = 7
REC_EFFECT_POS = 8
REC_CAMERA_DIALOGUE = 9
REC_SIM_WORLD = 10
REC_SIM_WIZARD = 11
REC_SIM_CREATURE = 12
REC_SIM_STATUS = 13
REC_PRNG_SEED = 14
REC_PRNG_DRAW = 15
REC_INIT_CREATURE_DEF = 16
REC_INIT_HTH_MATRIX = 17
REC_INIT_SPELL_DEF = 18
REC_INIT_OBJECT_SPEC = 19
REC_INIT_WORLD_OBJ = 20
REC_INIT_EVT = 21
REC_INIT_CREATURE_EXT = 22
REC_INIT_HEADER = 23
REC_CMD_INJECTED = 24
REC_EVT_TRANSITION = 25
REC_TERRAIN_DELTA = 26
REC_WORLD_OBJ_DELTA = 27
REC_MISSION_MILESTONE = 28
REC_PLAYER_ITEM = 29
REC_QB_PLAYER_STATE = 30
REC_FOW_HASH = 31
REC_TERRAIN_HASH = 32
REC_WIZARD_STATE = 33
REC_CAMPAIGN_STATE = 34
REC_DIPLOMACY = 35
REC_DANGER_HASH = 36
REC_MAGIC_MIST_HASH = 37
REC_POP_TIMERS_HASH = 38
REC_EFFECT_POOL_HASH = 39
REC_DOOR_TRAP_PORTAL = 40
REC_ORDER_ROUTE_HASH = 41
REC_OWNER_BRAIN_HASH = 42

WORLD_OBJ_EVENT_NAMES = {
    0: "init",
    1: "spawn",
    2: "despawn",
    3: "move",
}

HTH_MATRIX_NAMES = (
    "HTH_Matrix",
    "Stun_Matrix",
    "LRC_Matrix",
    "Taunt_Matrix",
    "Assist_Matrix",
    "FearHate_Matrix",
    "ResponsetoLRC_Matrix",
    "Evasion_Matrix",
)

CMD_KIND_NAMES = {
    1: "reseed",
    2: "move",
    3: "stop",
    4: "attack",
    5: "cast",
    6: "use_item",
    7: "save",
    8: "iface",
    9: "move_portal",
    10: "cast_owner",
    11: "attack_owner",
    12: "move_owner",
    13: "move_item",
    14: "iface_evt",
    15: "cam",
    16: "capture",
    17: "give_item",
    18: "damage_owner",
    19: "move_nearest_item",
    20: "qb_expire_timer",
    21: "give_item_owner",
}

ALL_CAMPAIGN_REGIONS: tuple[tuple[str, int], ...] = (
    tuple(("Celtic", r) for r in range(1, 10))
    + tuple(("Greek", r) for r in range(1, 13))
    + tuple(("Medieval", r) for r in range(1, 17))
)

_PREP_LOCK = threading.Lock()
_STAGED_SOURCE_CACHE: dict[Path, tuple[Path, Path | None]] = {}


def _cleanup_staged_sources() -> None:
    for _staged, tmp_parent in list(_STAGED_SOURCE_CACHE.values()):
        if tmp_parent is not None:
            shutil.rmtree(tmp_parent, ignore_errors=True)
    _STAGED_SOURCE_CACHE.clear()


atexit.register(_cleanup_staged_sources)


def _i16(val: int) -> int:
    val &= 0xFFFF
    return val - 0x10000 if val >= 0x8000 else val


def _i8(val: int) -> int:
    val &= 0xFF
    return val - 0x100 if val >= 0x80 else val


def _i32(val: int) -> int:
    val &= 0xFFFFFFFF
    return val - 0x100000000 if val >= 0x80000000 else val


def find_main_repo() -> Path:
    if (REPO / "original").is_dir():
        return REPO
    try:
        out = subprocess.check_output(
            ["git", "-C", str(REPO), "worktree", "list", "--porcelain"],
            text=True,
        )
        for line in out.splitlines():
            if line.startswith("worktree "):
                cand = Path(line.split(" ", 1)[1].strip())
                if (cand / "original").is_dir():
                    return cand
    except Exception:
        pass
    if (MAIN_REPO / "original").is_dir():
        return MAIN_REPO
    return REPO


def resolve_media_dir(explicit: Path | None, subdir: str) -> Path:
    if explicit is not None:
        return explicit.resolve()
    for base in (REPO, find_main_repo(), MAIN_REPO):
        cand = base / "working" / subdir
        if cand.is_dir():
            return cand.resolve()
    raise FileNotFoundError(f"Could not locate working/{subdir}")


def resolve_native_dump_binary(explicit: Path | None = None) -> Path:
    if explicit is not None:
        p = explicit.resolve()
        if not p.is_file():
            raise FileNotFoundError(f"native-pe32-parity-dump not found: {p}")
        return p
    for base in (REPO, find_main_repo(), MAIN_REPO):
        for rel in (
            "working/build/native-encounter/native-pe32-parity-dump",
            "working/build/game/native-pe32-parity-dump",
        ):
            cand = base / rel
            if cand.is_file():
                return cand.resolve()
    raise FileNotFoundError(
        "native-pe32-parity-dump binary not found; build target 'native-pe32-parity-dump' in apps/native-encounter"
    )


def load_tool_module(name: str, rel_path: str):
    path = REPO / rel_path
    if not path.is_file():
        path = find_main_repo() / rel_path
    spec = importlib.util.spec_from_file_location(name, path)
    mod = importlib.util.module_from_spec(spec)
    sys.modules[name] = mod
    spec.loader.exec_module(mod)
    return mod


def decode_oracle_v4_bin(
    data: bytes | memoryview,
    *,
    min_tick: int | None = None,
    max_tick: int | None = None,
) -> dict:
    """Decode MNMORCL1 v1..v4 binary stream into structured simulation, PRNG, cmd, and init tables.

    When min_tick / max_tick are specified, only records in that tick window are retained
    (always keeping REC_INIT, and keeping REC_CMD_INJECTED from min_tick - 2 so 2-tick
    NetClient delay commands crossing the segment start are preserved).
    """
    if len(data) < 16 or bytes(data[:8]) != b"MNMORCL1":
        raise ValueError("Invalid MNMORCL1 oracle log header")
    version, rec_size = struct.unpack_from("<II", data, 8)
    if version not in (1, 2, 3, 4) or rec_size != 32:
        raise ValueError(f"Unsupported MNMORCL1 version={version} rec_size={rec_size}")

    init_info = None
    world_ticks = []
    effects = []
    effect_positions = []
    sounds_2d = []
    spell_sounds = []
    sounds_3d = []
    anim_sequences = []
    sounds = []
    camera_dialogue = []
    evt_transitions = []
    mission_milestones = []
    player_items = []
    qb_player_states = []
    fow_hashes = []
    terrain_hashes = []
    wizard_states = []
    campaign_states = []
    diplomacy_states = []
    danger_hashes = []
    magic_mist_hashes = []
    pop_timers_hashes = []
    effect_pool_hashes = []
    door_trap_portal_states = []
    order_route_hashes = []
    owner_brain_hashes = []
    prng_seeds = []
    prng_draws = []
    commands_injected = []
    terrain_deltas = []
    world_object_deltas = []
    sim_by_tick: dict[int, dict] = {}

    # Init-dump accumulators
    creature_defs: dict[int, dict] = {}
    hth_matrices: dict[int, dict[str, list[int]]] = {}
    spell_defs: dict[int, dict] = {}
    object_specs: dict[int, dict] = {}
    world_objects: list[dict] = []
    evt_map: dict[int, dict] = {}
    init_creatures: dict[int, dict] = {}
    init_header = None

    def get_sim_tick(t: int) -> dict:
        entry = sim_by_tick.get(t)
        if entry is None:
            entry = {
                "tick": t,
                "maxPoP": 0,
                "totalOccupiedPoP": 0,
                "livingCount": 0,
                "activeCount": 0,
                "wizardCount": 0,
                "popByOwner": [0] * 8,
                "livingByOwner": [0] * 8,
                "wizards": [],
                "creatures": [],
                "_statusBySlot": {},
            }
            sim_by_tick[t] = entry
        return entry

    cmd_min_tick = (min_tick - 2) if min_tick is not None else None
    for off in range(16, len(data) - 31, 32):
        kind, tick, a, b, c_val, d, e, f = struct.unpack_from("<8I", data, off)
        if kind != REC_INIT:
            if max_tick is not None and tick > max_tick:
                continue
            if min_tick is not None:
                if kind == REC_CMD_INJECTED:
                    if tick < cmd_min_tick:
                        continue
                elif tick < min_tick:
                    continue
        if kind == REC_INIT:
            init_info = {
                "version": version,
                "installedMask": a,
                "expectedHooks": b,
                "targetBuild": f"0x{c_val:08x}",
                "tickCountMs": d,
                "v4Flags": e,
                "seedOverride": f,
            }
        elif kind == REC_WORLD_TICK:
            world_ticks.append({
                "tick": tick,
                "seq": a,
                "cameraView": b,
                "effectHighWater": c_val,
                "creatureCount": d,
                "playerHp": e,
                "playerCell": [f & 0xFF, (f >> 8) & 0xFF, (f >> 16) & 0xFF],
            })
        elif kind == REC_EFFECT_SET_TYPE:
            effects.append({
                "tick": tick,
                "effectType": a,
                "spellId": b,
                "cell": [c_val, d, e],
                "aniOrd": f,
            })
        elif kind == REC_SOUND_2D:
            sounds_2d.append({
                "tick": tick,
                "soundId": a,
                "flags": b,
                "volume": _i32(c_val),
                "pan": _i32(d),
                "callerVa": f"0x{e:08x}",
                "tickCountMs": f,
            })
            sounds.append({
                "tick": tick,
                "kind": "2d",
                "id": a,
            })
        elif kind == REC_SOUND_SPELL_CAST:
            spell_sounds.append({
                "tick": tick,
                "spellId": a,
                "cell": [b, c_val, d],
                "isGlobal": bool(e),
                "callerVa": f"0x{f:08x}",
            })
            sounds.append({
                "tick": tick,
                "kind": "spell_cast",
                "id": a,
                "cell": [b, c_val, d],
            })
        elif kind == REC_SOUND_3D:
            sounds_3d.append({
                "tick": tick,
                "soundId": a,
                "cell": [b, c_val, d],
                "dedupe": bool(e),
                "callerVa": f"0x{f:08x}",
            })
            sounds.append({
                "tick": tick,
                "kind": "3d",
                "id": a,
                "cell": [b, c_val, d],
            })
        elif kind == REC_ANIM_SEQ:
            anim_sequences.append({
                "tick": tick,
                "ownerKind": (a >> 24) & 0xFF,
                "speciesOrType": (a >> 16) & 0xFF,
                "slot": a & 0xFFFF,
                "seq": b,
                "actionOrSpell": (c_val >> 16) & 0xFFFF,
                "flags": c_val & 0xFFFF,
                "fieldOff": d,
                "callerVa": f"0x{e:08x}",
            })
        elif kind == REC_EFFECT_POS:
            effect_positions.append({
                "tick": tick,
                "effectType": (a >> 16) & 0xFFFF,
                "slot": a & 0xFFFF,
                "spellId": b,
                "fine": [_i32(c_val), _i32(d), _i32(e)],
                "cell": [f & 0xFF, (f >> 8) & 0xFF, (f >> 16) & 0xFF],
            })
        elif kind == REC_MISSION_MILESTONE:
            mission_milestones.append({
                "tick": tick,
                "victory": bool(a & 0xFF),
                "portalActive": bool((a >> 8) & 0xFF),
                "defeat": bool((a >> 16) & 0xFF),
                "totalExperience": _i32(b),
                "expCount": c_val,
                "playerInvCount": d,
                "portalCount": e,
                "lastExpItemGained": _i32(f),
            })
        elif kind == REC_PLAYER_ITEM:
            src_name = (
                "exp_item_gained"
                if a == 1
                else ("inventory_clear" if a == 3 else "inventory")
            )
            player_items.append({
                "tick": tick,
                "source": src_name,
                "itemId": _i32(b),
                "chargesOrPoints": _i32(c_val),
                "slotOrIndex": d,
                "invCount": e,
                "charges": f,
            })
        elif kind == REC_CAMERA_DIALOGUE:
            camera_dialogue.append({
                "tick": tick,
                "camCol": _i32(a),
                "camRow": _i32(b),
                "camView": c_val & 0xFF,
                "cutLevel": (c_val >> 8) & 0xFF,
                "gameMode": (c_val >> 16) & 0xFF,
                "speechActive": bool(d & 1),
                "speechClosing": bool(d & 2),
                "speechCard": bool(d & 4),
                "speechEvent": e,
            })
        elif kind == REC_EVT_TRANSITION:
            evt_transitions.append({
                "tick": tick,
                "index": a & 0xFFFF,
                "valid": bool((a >> 16) & 1),
                "eventType": (a >> 24) & 0xFF,
                "state": b & 0xFF,
                "prevState": (b >> 8) & 0xFF,
                "remainingActions": _i32(c_val),
                "prePause": d,
                "postPause": e,
                "speechEvent": f,
            })
        elif kind == REC_SIM_WORLD:
            st = get_sim_tick(tick)
            st["maxPoP"] = a & 0xFF
            st["totalOccupiedPoP"] = (a >> 8) & 0xFF
            st["livingCount"] = (a >> 16) & 0xFFFF
            st["popByOwner"] = [(b >> (8 * k)) & 0xFF for k in range(4)] + [
                (c_val >> (8 * k)) & 0xFF for k in range(4)
            ]
            st["livingByOwner"] = [(d >> (8 * k)) & 0xFF for k in range(4)] + [
                (e >> (8 * k)) & 0xFF for k in range(4)
            ]
            st["activeCount"] = f & 0xFFFF
            st["wizardCount"] = (f >> 16) & 0xFFFF
        elif kind == REC_SIM_WIZARD:
            st = get_sim_tick(tick)
            owner_raw = (a >> 24) & 0xFF
            tgt_raw = (f >> 16) & 0xFFFF
            st["wizards"].append({
                "slot": a & 0xFFFF,
                "species": (a >> 16) & 0xFF,
                "owner": -1 if owner_raw == 0xFF else owner_raw,
                "hp": b,
                "manaFp8": c_val,
                "maxMana": d & 0xFFFF,
                "behavior": (d >> 16) & 0xFF,
                "action": (d >> 24) & 0xFF,
                "cell": [e & 0xFF, (e >> 8) & 0xFF, (e >> 16) & 0xFF],
                "onPoP": bool((e >> 24) & 1),
                "magicResist": (e >> 25) & 0x7F,
                "statusMask": f & 0xFFFF,
                "targetSlot": -1 if tgt_raw == 0xFFFF else tgt_raw,
            })
        elif kind == REC_SIM_CREATURE:
            st = get_sim_tick(tick)
            owner_raw = (a >> 24) & 0xFF
            tgt_raw = (e >> 16) & 0xFFFF
            st["creatures"].append({
                "slot": a & 0xFFFF,
                "species": (a >> 16) & 0xFF,
                "owner": -1 if owner_raw == 0xFF else owner_raw,
                "hp": b & 0xFFFF,
                "behavior": (b >> 16) & 0xFF,
                "action": (b >> 24) & 0xFF,
                "cell": [c_val & 0xFF, (c_val >> 8) & 0xFF, (c_val >> 16) & 0xFF],
                "onPoP": 1 if ((c_val >> 24) & 1) else 0,
                "airborne": bool((c_val >> 25) & 1),
                "isWizard": bool((c_val >> 26) & 1),
                "fine": [_i16(d & 0xFFFF), _i16((d >> 16) & 0xFFFF), _i16(e & 0xFFFF)],
                "targetSlot": -1 if tgt_raw == 0xFFFF else tgt_raw,
                "statusMask": f & 0xFFFF,
                "primaryStatusTimer": (f >> 16) & 0xFFFF,
            })
        elif kind == REC_SIM_STATUS:
            st = get_sim_tick(tick)
            slot = a & 0xFFFF
            st["_statusBySlot"][slot] = {
                "magicResist": (a >> 16) & 0xFF,
                "stone": -1 if ((a >> 24) & 0xFF) == 0xFF else ((a >> 24) & 0xFF),
                "invisibility": b & 0xFFFF,
                "ironSkin": (b >> 16) & 0xFFFF,
                "bloodLust": c_val & 0xFFFF,
                "earthbind": (c_val >> 16) & 0xFFFF,
                "onFire": d & 0xFFFF,
                "haste": (d >> 16) & 0xFFFF,
                "slow": e & 0xFFFF,
                "fear": (e >> 16) & 0xFFFF,
                "levitate": f & 0xFFFF,
                "poison": (f >> 16) & 0xFF,
                "pestilence": bool((f >> 24) & 1),
                "lucifer": bool((f >> 25) & 1),
            }
        elif kind == REC_PRNG_SEED:
            prng_seeds.append({
                "seq": f,
                "tick": tick,
                "instance": f"0x{a:08x}",
                "origSeed": b,
                "effectiveSeed": c_val,
                "callerVa": f"0x{d:08x}",
                "overridden": bool(e & 1),
                "cmdReseed": bool(e & 2),
            })
        elif kind == REC_PRNG_DRAW:
            prng_draws.append({
                "seq": d,
                "tick": tick,
                "instance": f"0x{a:08x}",
                "callerVa": f"0x{b:08x}",
                "value": c_val,
            })
        elif kind == REC_INIT_CREATURE_DEF:
            sp = a & 0xFF
            sub = (a >> 8) & 0xFF
            entry = creature_defs.setdefault(sp, {"species": sp, "matrices": {}})
            if sub == 0:
                entry["tileSizeXY"] = (a >> 16) & 0xFF
                entry["tileHeight"] = (a >> 24) & 0xFF
                entry["health"] = b
                entry["magicResist"] = c_val
                entry["bravery"] = _i32(d)
                entry["burnTime"] = e & 0xFFFF
                entry["burnDamage"] = (e >> 16) & 0xFFFF
                entry["weight"] = f & 0xFFFF
                entry["groundSpeed"] = (f >> 16) & 0xFFFF
            elif sub == 1:
                entry["flyingSpeed"] = (a >> 16) & 0xFF
                entry["swimmingAbility"] = (a >> 24) & 0xFF
                entry["fireRange"] = _i16(b & 0xFFFF)
                entry["fireRate"] = (b >> 16) & 0xFFFF
                entry["viewRange"] = c_val & 0xFFFF
                entry["intelligence"] = (c_val >> 16) & 0xFFFF
                entry["immuneSystem"] = d & 0xFFFF
                entry["defense"] = (d >> 16) & 0xFFFF
                entry["stamina"] = e & 0xFFFF
                entry["acceleration"] = (e >> 16) & 0xFFFF
                entry["flyingHeight"] = f
                entry["canFly"] = entry["flyingSpeed"] > 0
        elif kind == REC_INIT_HTH_MATRIX:
            sp = a & 0xFF
            m_idx = (a >> 8) & 0xFF
            chunk = (a >> 16) & 0xFF
            if m_idx < len(HTH_MATRIX_NAMES) and chunk < 4:
                mname = HTH_MATRIX_NAMES[m_idx]
                row = hth_matrices.setdefault(sp, {}).setdefault(mname, [0] * 28)
                vals = [
                    _i16(b), _i16(b >> 16),
                    _i16(c_val), _i16(c_val >> 16),
                    _i16(d), _i16(d >> 16),
                    _i16(e), _i16(e >> 16),
                ]
                for j, v in enumerate(vals):
                    pos = chunk * 8 + j
                    if pos < 28:
                        row[pos] = v
        elif kind == REC_INIT_SPELL_DEF:
            sid = a & 0xFF
            sub = (a >> 8) & 0xFF
            entry = spell_defs.setdefault(sid, {"spellId": sid})
            if sub == 0:
                entry["lof"] = (a >> 16) & 0xFF
                entry["alignment"] = (a >> 24) & 0xFF
                entry["manaCost"] = _i32(b)
                entry["spellStrength"] = _i32(c_val)
                entry["damage"] = _i32(d)
                entry["duration"] = _i32(e)
                entry["speed"] = f & 0xFFFF
                entry["noRequired"] = (f >> 16) & 0xFFFF
            elif sub == 1:
                entry["radius"] = (a >> 16) & 0xFF
                entry["balanceAmount"] = b
                entry["doMRCheck"] = 1 if (c_val & 1) else 0
                entry["doITCheck"] = 1 if (c_val & 2) else 0
                entry["doBRCheck"] = 1 if (c_val & 4) else 0
                entry["data1"] = _i32(d)
        elif kind == REC_INIT_OBJECT_SPEC:
            oid = a & 0xFFFF
            object_specs[oid] = {
                "objectId": oid,
                "usedBy": (a >> 16) & 0xFF,
                "data4": (a >> 24) & 0xFF,
                "data1": _i32(b),
                "data2": _i32(c_val),
                "data3": _i32(d),
                "occurance": e & 0xFFFF,
                "animNum": (e >> 16) & 0xFFFF,
                "weighting": f,
            }
        elif kind == REC_INIT_WORLD_OBJ:
            world_objects.append({
                "slot": a & 0xFFFF,
                "objectId": (a >> 16) & 0xFFFF,
                "cell": [b & 0xFF, (b >> 8) & 0xFF, (b >> 16) & 0xFF],
                "data1": _i32(c_val),
                "data2": _i32(d),
                "data3": _i32(e),
                "charges": f,
            })
        elif kind == REC_INIT_EVT:
            idx1 = a & 0xFFFF
            sub = (a >> 16) & 0xFF
            ev = evt_map.setdefault(idx1, {"index": idx1})
            if sub == 0:
                ev["valid"] = 1 if ((a >> 24) & 1) else 0
                ev["eventType"] = (a >> 25) & 0x7F
                ev["state"] = b & 0xFF
                ev["minDifficulty"] = _i8(b >> 8)
                ev["maxDifficulty"] = _i8(b >> 16)
                ev["numberOfActions"] = _i32(c_val)
                ev["prePause"] = d & 0xFFFF
                ev["postPause"] = (d >> 16) & 0xFFFF
                ev["timeElapsed"] = e
                ev["timeLimit"] = f
            elif sub == 1:
                ev["flagSet"] = _i16(b)
                ev["flagClear"] = _i16(b >> 16)
                ev["setFlag"] = _i16(c_val)
                ev["clearFlag"] = _i16(c_val >> 16)
                ev["depCharStatus"] = d & 0xFFFF
                ev["depArtStatus"] = (d >> 16) & 0xFFFF
                ev["interfaceCommand"] = e
        elif kind == REC_INIT_CREATURE_EXT:
            slot = a & 0xFFFF
            if ((a >> 16) & 0xFF) == 1 and ((a >> 17) & 0x7F) == 0 and (a & 0x00FF0000) == 0x00010000 and slot in init_creatures and "action" not in init_creatures[slot]:
                # Sub-record 1 (a = slot | (1<<16) | (action<<24))
                cr = init_creatures[slot]
                cr["action"] = (a >> 24) & 0xFF
                cr["cell"] = [b & 0xFF, (b >> 8) & 0xFF, (b >> 16) & 0xFF]
                cr["fine"] = [_i16(c_val), _i16(c_val >> 16), _i16(d)]
                tgt = (d >> 16) & 0xFFFF
                cr["targetSlot"] = -1 if tgt == 0xFFFF else tgt
                cr["maxHealthOverride"] = e
                cr["statusMask"] = f
            else:
                owner_raw = (a >> 24) & 0xFF
                sp = (a >> 16) & 0xFF
                init_creatures[slot] = {
                    "slot": slot,
                    "species": sp,
                    "owner": -1 if owner_raw == 0xFF else owner_raw,
                    "isWizard": sp in (0, 24, 25, 26),
                    "hp": b,
                    "maxHealth": c_val,
                    "manaFp8": d,
                    "maxMana": e & 0xFFFF,
                    "onPoP": (e >> 16) & 1,
                    "behavior": (e >> 17) & 0xFF,
                    "magicResist": f & 0xFFFF,
                    "bravery": (f >> 16) & 0xFFFF,
                }
        elif kind == REC_INIT_HEADER:
            init_header = {
                "dumpTick": tick,
                "maxPoP": a & 0xFFFF,
                "difficulty": (a >> 16) & 0xFFFF,
                "maxManaSprites": b,
                "manaSpriteRegenRate": c_val,
                "activeCreatures": d & 0xFFFF,
                "activeWorldObjects": (d >> 16) & 0xFFFF,
                "evtCount": e & 0xFFFF,
                "numObjectSpecs": (e >> 16) & 0xFFFF,
                "mapDims": [f & 0xFF, (f >> 8) & 0xFF, (f >> 16) & 0xFF],
            }
        elif kind == REC_CMD_INJECTED:
            kind_id = (a >> 16) & 0xFFFF
            commands_injected.append({
                "index": a & 0xFFFF,
                "tick": tick,
                "kindId": kind_id,
                "kind": CMD_KIND_NAMES.get(kind_id, f"cmd_{kind_id}"),
                "a0": b & 0xFFFF,
                "a1": (b >> 16) & 0xFFFF,
                "a2": _i32(c_val),
                "a3": d & 0xFFFF,
                "accepted": bool(f),
            })
        elif kind == REC_TERRAIN_DELTA:
            terrain_deltas.append({
                "tick": tick,
                "cell": [a & 0xFF, (a >> 8) & 0xFF, (a >> 16) & 0xFF],
                "prevKind": b & 0xFFFF,
                "kind": (b >> 16) & 0xFFFF,
                "prevFlags": c_val & 0xFFFF,
                "flags": (c_val >> 16) & 0xFFFF,
            })
        elif kind == REC_WORLD_OBJ_DELTA:
            ev_id = (b >> 24) & 0xFF
            ev_name = WORLD_OBJ_EVENT_NAMES.get(ev_id, f"ev_{ev_id}")
            entry = {
                "tick": tick,
                "slot": a & 0xFFFF,
                "objectId": (a >> 16) & 0xFFFF,
                "event": ev_name,
                "cell": [b & 0xFF, (b >> 8) & 0xFF, (b >> 16) & 0xFF],
                "charges": c_val,
            }
            if ev_name == "move":
                entry["prevCell"] = [d & 0xFF, (d >> 8) & 0xFF, (d >> 16) & 0xFF]
            world_object_deltas.append(entry)
        elif kind == REC_QB_PLAYER_STATE:
            score_signed = b - 0x100000000 if (b & 0x80000000) else b
            qb_player_states.append({
                "tick": tick,
                "owner": a & 0xFF,
                "remainingLives": (a >> 8) & 0xFF,
                "invManaSprites": (a >> 16) & 0xFF,
                "alive": bool((a >> 24) & 1),
                "qbEnded": bool((a >> 25) & 1),
                "score": score_signed,
                "kills": c_val & 0xFFFF,
                "deaths": (c_val >> 16) & 0xFFFF,
                "respawnTick": None if d == 0xFFFFFFFF else d,
                "wizHp": e,
                "activeManaSprites": f,
            })
        elif kind == REC_FOW_HASH:
            fow_hashes.append({
                "tick": tick,
                "shroudHash": f"0x{a:08x}",
                "fowHash": f"0x{b:08x}",
                "shroudExplored": c_val,
                "fowLit": d & 0x00FFFFFF,
                "fowSubTick": (d >> 24) & 0x0F,
                "localPlayer": (d >> 28) & 0x0F,
                "visByOwner": [
                    e & 0xFF,
                    (e >> 8) & 0xFF,
                    (e >> 16) & 0xFF,
                    (e >> 24) & 0xFF,
                    f & 0xFF,
                    (f >> 8) & 0xFF,
                    (f >> 16) & 0xFF,
                    (f >> 24) & 0xFF,
                ],
            })
        elif kind == REC_TERRAIN_HASH:
            terrain_hashes.append({
                "tick": tick,
                "terrainHash": f"0x{a:08x}",
                "rawKindHash": f"0x{b:08x}",
                "nonEmptyCells": c_val,
                "flaggedCells": d,
                "kindSum": e,
                "mapDims": [f & 0xFF, (f >> 8) & 0xFF, (f >> 16) & 0xFF],
                "mutatedThisTick": (f >> 24) & 0xFF,
            })
        elif kind == REC_WIZARD_STATE:
            wiz_slot_raw = (a >> 8) & 0xFF
            wizard_states.append({
                "tick": tick,
                "owner": a & 0xFF,
                "wizSlot": -1 if wiz_slot_raw == 0xFF else wiz_slot_raw,
                "unlockedSpellCount": (a >> 16) & 0xFF,
                "controlLimit": (a >> 24) & 0xFF,
                "spellsHash": f"0x{b:08x}",
                "ingredientMask": c_val & 0x1FFFFF,
                "talismanCounts": [
                    (c_val >> 21) & 0x7,
                    (c_val >> 24) & 0x7,
                    (c_val >> 27) & 0x7,
                ],
                "hasSpellbox": bool((c_val >> 30) & 1),
                "talismanSlotsHash": f"0x{d:08x}",
                "wizardXp": e,
                "rangedCooldownRem": f & 0xFFFF,
                "actionCooldown": (f >> 16) & 0xFF,
                "painCooldown": (f >> 24) & 0xFF,
            })
        elif kind == REC_CAMPAIGN_STATE:
            campaign_states.append({
                "tick": tick,
                "ratingMax": a,
                "ratingEarned": b,
                "campaignFlagsHash": f"0x{c_val:08x}",
                "completedRegionsHash": f"0x{d:08x}",
                "worldBalance": _i32(e),
                "regionId": f & 0xFF,
                "difficulty": (f >> 8) & 0x0F,
                "gameMode": (f >> 12) & 0x0F,
                "activeFlagsCount": (f >> 16) & 0x3F,
                "completedRegionsCount": (f >> 22) & 0x3F,
                "realmCode": (f >> 28) & 0x0F,
            })
        elif kind == REC_DIPLOMACY:
            diplomacy_states.append({
                "tick": tick,
                "friendlyMask": f"0x{((b << 32) | a):016x}",
                "canViewMask": f"0x{((d << 32) | c_val):016x}",
                "allianceLockedHash": f"0x{e:08x}",
                "activeOwnersMask": f & 0xFF,
                "friendlyDmgHash24": f"0x{((f >> 8) & 0xFFFFFF):06x}",
            })
        elif kind == REC_DANGER_HASH:
            danger_hashes.append({
                "tick": tick,
                "dangerHash": f"0x{a:08x}",
                "deductionHash": f"0x{b:08x}",
                "dangerTotalsHash": f"0x{c_val:08x}",
                "deductionTotalsHash": f"0x{d:08x}",
                "regionCount": e & 0xFFFF,
                "nonZeroDangerRegions": (e >> 16) & 0xFFFF,
                "nonZeroDeductRegions": f & 0xFFFF,
                "nonZeroBaseRegions": (f >> 16) & 0xFFFF,
            })
        elif kind == REC_MAGIC_MIST_HASH:
            magic_mist_hashes.append({
                "tick": tick,
                "geomHash": f"0x{a:08x}",
                "fullHash": f"0x{b:08x}",
                "activeCols": c_val,
                "ttlSum": d,
                "activeFlag": bool(e & 1),
                "phase": (e >> 1) & 1,
                "reportedActive": (e >> 16) & 0xFFFF,
                "cellCount": f,
            })
        elif kind == REC_POP_TIMERS_HASH:
            pop_timers_hashes.append({
                "tick": tick,
                "timersHash": f"0x{a:08x}",
                "holdersHash": f"0x{b:08x}",
                "nextManaSpriteTick": c_val,
                "activeManaSprites": d & 0xFFFF,
                "anchorCount": (d >> 16) & 0xFFFF,
                "seenCount": e & 0xFFFF,
                "scanCursor": (e >> 16) & 0xFF,
                "maxManaSprites": (e >> 24) & 0xFF,
                "manaSpriteRegenRate": f,
            })
        elif kind == REC_EFFECT_POOL_HASH:
            effect_pool_hashes.append({
                "tick": tick,
                "allHash": f"0x{a:08x}",
                "typeHistHash": f"0x{b:08x}",
                "coreHash": f"0x{c_val:08x}",
                "allCount": d & 0xFFFF,
                "coreCount": (d >> 16) & 0xFFFF,
                "distinctTypes": e & 0xFFFF,
                "effectHighWater": (e >> 16) & 0xFFFF,
                "fireCount": f & 0xFFFF,
                "projectileCount": (f >> 16) & 0xFFFF,
            })
        elif kind == REC_DOOR_TRAP_PORTAL:
            door_trap_portal_states.append({
                "tick": tick,
                "doorsHash": f"0x{a:08x}",
                "trapsHash": f"0x{b:08x}",
                "portalsHash": f"0x{c_val:08x}",
                "unlockedDoorCells": d & 0xFFFF,
                "lockedDoorCells": (d >> 16) & 0xFFFF,
                "trapTotal": e & 0xFF,
                "trapActive": (e >> 8) & 0xFF,
                "trapCompleted": (e >> 16) & 0xFF,
                "openPortals": (e >> 24) & 0xFF,
                "portalActiveFlag": bool(f & 1),
                "portalAuxCount": (f >> 16) & 0xFFFF,
            })
        elif kind == REC_ORDER_ROUTE_HASH:
            order_route_hashes.append({
                "tick": tick,
                "facingHash": f"0x{a:08x}",
                "routeHash": f"0x{b:08x}",
                "orderHash": f"0x{c_val:08x}",
                "livingCount": d & 0xFFFF,
                "routingCount": (d >> 16) & 0xFFFF,
                "movingCount": e & 0xFFFF,
                "orderedCreatures": (e >> 16) & 0xFFFF,
                "totalOrders": f & 0xFFFF,
                "followingCount": (f >> 16) & 0xFFFF,
            })
        elif kind == REC_OWNER_BRAIN_HASH:
            owner_brain_hashes.append({
                "tick": tick,
                "brainId": a & 0x0F,
                "lockstepAvailable": bool((a >> 4) & 0x0F),
                "phase": (a >> 8) & 0xFF,
                "clock": (a >> 16) & 0xFFFF,
                "tasksHash": f"0x{b:08x}",
                "kindHistHash": f"0x{c_val:08x}",
                "sourceCount": d & 0xFFFF,
                "activeTaskCount": (d >> 16) & 0xFFFF,
                "pendingRootsCount": e & 0xFFFF,
                "execPendingCount": (e >> 16) & 0xFFFF,
                "specialQueues": [f & 0xFF, (f >> 8) & 0xFF, (f >> 16) & 0xFF],
                "nextSerialMod256": (f >> 24) & 0xFF,
            })

    # Attach matrices to creatureDefs
    for sp, entry in creature_defs.items():
        entry["matrices"] = hth_matrices.get(sp, {})

    # Finalize simSnapshots (merge per-slot wizard mana/MR into creature snapshots)
    sim_snapshots = []
    for t in sorted(sim_by_tick):
        st = sim_by_tick[t]
        status_map = st.pop("_statusBySlot", {})
        wiz_by_slot = {w["slot"]: w for w in st["wizards"]}
        for cr in st["creatures"]:
            slot = cr["slot"]
            if slot in status_map:
                cr["statuses"] = status_map[slot]
                cr["magicResist"] = status_map[slot]["magicResist"]
            if slot in wiz_by_slot:
                cr["manaFp8"] = wiz_by_slot[slot]["manaFp8"]
                cr["maxMana"] = wiz_by_slot[slot]["maxMana"]
                cr["magicResist"] = wiz_by_slot[slot]["magicResist"]
            else:
                cr.setdefault("manaFp8", 0)
                cr.setdefault("maxMana", 0)
                cr.setdefault("magicResist", 0)
        sim_snapshots.append(st)

    init_dump = None
    if init_header is not None or creature_defs or spell_defs:
        init_dump = {
            "header": init_header,
            "creatureDefs": [creature_defs[k] for k in sorted(creature_defs)],
            "spellDefs": [spell_defs[k] for k in sorted(spell_defs)],
            "objectSpecs": [object_specs[k] for k in sorted(object_specs)],
            "worldObjects": world_objects,
            "events": [evt_map[k] for k in sorted(evt_map)],
            "creatures": [init_creatures[k] for k in sorted(init_creatures)],
        }

    victory = any(m["victory"] for m in mission_milestones)
    defeat = any(m["defeat"] for m in mission_milestones)
    victory_tick = next((m["tick"] for m in mission_milestones if m["victory"]), None)
    defeat_tick = next((m["tick"] for m in mission_milestones if m["defeat"]), None)
    total_experience = mission_milestones[-1]["totalExperience"] if mission_milestones else 0
    outcome = "victory" if victory else ("defeat" if defeat else "inProgress")

    return {
        "init": init_info,
        "worldTicks": world_ticks,
        "effects": effects,
        "effectPositions": effect_positions,
        "sounds2d": sounds_2d,
        "spellSounds": spell_sounds,
        "sounds3d": sounds_3d,
        "animSequences": anim_sequences,
        "sounds": sounds,
        "cameraDialogue": camera_dialogue,
        "evtTransitions": evt_transitions,
        "missionMilestones": mission_milestones,
        "playerItems": player_items,
        "qbPlayerStates": qb_player_states,
        "fowHashes": fow_hashes,
        "terrainHashes": terrain_hashes,
        "wizardStates": wizard_states,
        "campaignStates": campaign_states,
        "diplomacyStates": diplomacy_states,
        "dangerHashes": danger_hashes,
        "magicMistHashes": magic_mist_hashes,
        "popTimersHashes": pop_timers_hashes,
        "effectPoolHashes": effect_pool_hashes,
        "doorTrapPortalStates": door_trap_portal_states,
        "orderRouteHashes": order_route_hashes,
        "ownerBrainHashes": owner_brain_hashes,
        "outcome": outcome,
        "victory": victory,
        "defeat": defeat,
        "victoryTick": victory_tick,
        "defeatTick": defeat_tick,
        "totalExperience": total_experience,
        "prngSeeds": prng_seeds,
        "prngDraws": prng_draws,
        "commandsInjected": commands_injected,
        "terrainDeltas": terrain_deltas,
        "worldObjectDeltas": world_object_deltas,
        "simSnapshots": sim_snapshots,
        "initDump": init_dump,
    }


def compress_oracle_bin(src: Path, out_dir: Path, stem: str = "oracle.bin") -> Path:
    """Compress raw MNMORCL1 binary trace into .zst (preferred) or .gz, deleting raw src."""
    src = Path(src).resolve()
    out_dir = Path(out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    zstd_bin = shutil.which("zstd")
    if zstd_bin:
        dst = out_dir / f"{stem}.zst"
        subprocess.run(
            [zstd_bin, "-3", "-q", "-f", "--rm", str(src), "-o", str(dst)],
            check=True,
        )
        return dst
    dst = out_dir / f"{stem}.gz"
    with src.open("rb") as fi, gzip.open(dst, "wb", compresslevel=5) as fo:
        shutil.copyfileobj(fi, fo, length=1024 * 1024)
    src.unlink(missing_ok=True)
    return dst


@contextmanager
def open_oracle_bin_uncompressed(path: Path):
    """Yield an uncompressed oracle.bin Path (decompressing .zst/.gz to a temp file if needed)."""
    p = Path(path).resolve()
    if p.suffix == ".zst":
        zstd_bin = shutil.which("zstd")
        if not zstd_bin:
            raise RuntimeError(f"zstd binary required to read {p}")
        with tempfile.TemporaryDirectory(prefix="mnm-orc-zst-", dir="/tmp") as td:
            raw = Path(td) / "oracle.bin"
            subprocess.run([zstd_bin, "-d", "-q", "-f", str(p), "-o", str(raw)], check=True)
            yield raw
    elif p.suffix == ".gz":
        with tempfile.TemporaryDirectory(prefix="mnm-orc-gz-", dir="/tmp") as td:
            raw = Path(td) / "oracle.bin"
            with gzip.open(p, "rb") as fi, raw.open("wb") as fo:
                shutil.copyfileobj(fi, fo, length=1024 * 1024)
            yield raw
    else:
        yield p


def scan_oracle_v4_file(raw_path: Path) -> dict[str, Any]:
    """Single-pass streaming scan of an uncompressed MNMORCL1 file (constant RAM).

    Returns save events, world-tick repeat counts (for SpeechBox pause alignment),
    outcome summary, and a coarse (tick, byte_offset) index for fast windowed seeks.
    """
    raw_path = Path(raw_path).resolve()
    file_size = raw_path.stat().st_size
    if file_size < 16:
        raise ValueError(f"MNMORCL1 file too small: {raw_path} ({file_size} bytes)")

    init_info = None
    save_events: list[dict[str, Any]] = []
    world_tick_counts: dict[int, int] = {}
    player_item_history: list[dict[str, Any]] = []
    mission_milestone_history: list[dict[str, Any]] = []
    max_tick = 0
    victory = False
    defeat = False
    victory_tick: int | None = None
    defeat_tick: int | None = None
    total_experience = 0
    record_count = 0
    tick_index: list[tuple[int, int]] = []
    last_indexed_tick = -1

    chunk_bytes = 4 * 1024 * 1024  # multiple of 32
    with raw_path.open("rb") as fh:
        hdr = fh.read(16)
        if hdr[:8] != b"MNMORCL1":
            raise ValueError(f"Invalid MNMORCL1 header in {raw_path}")
        version, rec_size = struct.unpack_from("<II", hdr, 8)
        if version not in (1, 2, 3, 4) or rec_size != 32:
            raise ValueError(f"Unsupported MNMORCL1 version={version} rec_size={rec_size}")

        cur_off = 16
        while True:
            buf = fh.read(chunk_bytes)
            if not buf:
                break
            usable = (len(buf) // 32) * 32
            for off in range(0, usable, 32):
                kind, tick, a, b, c_val, d, e, f = struct.unpack_from("<8I", buf, off)
                rec_off = cur_off + off
                record_count += 1
                if tick > max_tick:
                    max_tick = tick
                if kind in (REC_SIM_WORLD, REC_WORLD_TICK) and tick > last_indexed_tick:
                    if last_indexed_tick < 0 or (tick - last_indexed_tick) >= 25:
                        tick_index.append((tick, rec_off))
                        last_indexed_tick = tick
                if kind == REC_INIT:
                    init_info = {
                        "version": version,
                        "installedMask": a,
                        "expectedHooks": b,
                        "targetBuild": f"0x{c_val:08x}",
                        "tickCountMs": d,
                        "v4Flags": e,
                        "seedOverride": f,
                    }
                elif kind == REC_WORLD_TICK:
                    world_tick_counts[tick] = world_tick_counts.get(tick, 0) + 1
                elif kind == REC_PLAYER_ITEM:
                    src_name = (
                        "exp_item_gained"
                        if a == 1
                        else ("inventory_clear" if a == 3 else "inventory")
                    )
                    if src_name != "exp_item_gained":
                        player_item_history.append({
                            "tick": tick,
                            "source": src_name,
                            "itemId": _i32(b),
                            "chargesOrPoints": _i32(c_val),
                            "slotOrIndex": d,
                            "invCount": e,
                            "charges": f,
                        })
                elif kind == REC_CMD_INJECTED:
                    kind_id = (a >> 16) & 0xFFFF
                    if kind_id == 7:  # save
                        save_events.append({
                            "index": a & 0xFFFF,
                            "tick": tick,
                            "slot": b & 0xFFFF,
                            "inflight": (b >> 16) & 0xFFFF,
                            "normAnim": _i32(c_val),
                            "reseedVal": d & 0xFFFF,
                            "accepted": bool(f),
                        })
                elif kind == REC_MISSION_MILESTONE:
                    v_now = (a & 0xFF) != 0
                    d_now = ((a >> 16) & 0xFF) != 0
                    victory = v_now
                    defeat = d_now
                    if v_now:
                        victory_tick = tick
                    elif victory_tick is not None:
                        victory_tick = None
                    if d_now:
                        defeat_tick = tick
                    elif defeat_tick is not None:
                        defeat_tick = None
                    total_experience = _i32(b)
                    mission_milestone_history.append({
                        "tick": tick,
                        "victory": v_now,
                        "portalActive": ((a >> 8) & 0xFF) != 0,
                        "defeat": d_now,
                        "totalExperience": total_experience,
                        "expCount": c_val,
                        "playerInvCount": d,
                        "portalCount": e,
                        "lastExpItemGained": _i32(f),
                    })
            cur_off += usable

    outcome = "victory" if victory else ("defeat" if defeat else "inProgress")
    return {
        "init": init_info,
        "fileSizeBytes": file_size,
        "recordCount": record_count,
        "maxTick": max_tick,
        "outcome": outcome,
        "victory": victory,
        "defeat": defeat,
        "victoryTick": victory_tick,
        "defeatTick": defeat_tick,
        "totalExperience": total_experience,
        "saveEvents": save_events,
        "worldTickCounts": world_tick_counts,
        "playerItemHistory": player_item_history,
        "missionMilestoneHistory": mission_milestone_history,
        "tickIndex": tick_index,
    }


def decode_oracle_v4_window(
    raw_path: Path,
    *,
    min_tick: int,
    max_tick: int,
    tick_index: list[tuple[int, int]] | None = None,
    player_item_history: list[dict[str, Any]] | None = None,
    mission_milestone_history: list[dict[str, Any]] | None = None,
) -> dict:
    """Decode only records in [min_tick, max_tick] from an uncompressed MNMORCL1 file.

    When player_item_history is supplied (from scan_oracle_v4_file), synthesizes
    the active player inventory slots carried over from ticks < min_tick at tick=min_tick
    so edge-triggered REC_PLAYER_ITEM records remain accurate for mid-mission windows.
    """
    raw_path = Path(raw_path).resolve()
    file_size = raw_path.stat().st_size
    start_off = 16
    end_off = file_size
    if tick_index:
        # Back up ~2 index entries before min_tick to capture all records for min_tick - 2
        seek_target = max(0, min_tick - 5)
        for idx_i, (t_idx, b_off) in enumerate(tick_index):
            if t_idx >= seek_target:
                start_off = tick_index[max(0, idx_i - 2)][1] if idx_i >= 2 else 16
                break
            start_off = b_off
        stop_target = max_tick + 5
        for idx_i, (t_idx, b_off) in enumerate(tick_index):
            if t_idx > stop_target:
                end_off = b_off
                break

    with raw_path.open("rb") as fh:
        hdr = fh.read(16)
        fh.seek(start_off)
        body = fh.read(max(0, end_off - start_off))
    decoded = decode_oracle_v4_bin(hdr + body, min_tick=min_tick, max_tick=max_tick)
    if player_item_history:
        carried: dict[int, dict[str, Any]] = {}
        for ev in player_item_history:
            if int(ev["tick"]) >= min_tick:
                break
            slot_idx = int(ev.get("slotOrIndex", -1))
            if slot_idx < 0:
                continue
            if ev.get("source") == "inventory_clear":
                carried.pop(slot_idx, None)
            else:
                carried[slot_idx] = ev
        if carried:
            baseline_events = [
                {
                    "tick": min_tick,
                    "source": "inventory",
                    "itemId": ev["itemId"],
                    "chargesOrPoints": ev["chargesOrPoints"],
                    "slotOrIndex": slot_idx,
                    "invCount": len(carried),
                    "charges": ev["charges"],
                }
                for slot_idx, ev in sorted(carried.items())
            ]
            decoded["playerItems"] = baseline_events + decoded["playerItems"]
    if mission_milestone_history:
        last_pre: dict[str, Any] | None = None
        for m in mission_milestone_history:
            if int(m["tick"]) < min_tick:
                last_pre = m
            else:
                break
        if last_pre is not None:
            existing = decoded.get("missionMilestones") or []
            if not existing or int(existing[0].get("tick", min_tick)) > int(last_pre["tick"]):
                decoded["missionMilestones"] = [dict(last_pre)] + list(existing)
    return decoded


def _find_case_insensitive(parent: Path, filename: str) -> Path | None:
    direct = parent / filename
    if direct.is_file():
        return direct
    if not parent.is_dir():
        return None
    target = filename.lower()
    for ent in parent.iterdir():
        if ent.is_file() and ent.name.lower() == target:
            return ent
    return None


def stage_region_wizards_for_swap(
    game_dir: Path,
    realm: str,
    region_id: int,
    *,
    stage_start_wzd: bool = True,
) -> None:
    """Stage _start*.wzd and <Realm><regionId><k>.wzd into Celtic Region 1 WZD slots.

    Chaos.exe's Effect 0x40 wizard deployment (0x0048f9ed..0x0048fab0) resolves rival
    wizards from Wizards/%s%d%d.wzd using the active realm ("Celtic") and regionId (1),
    and New Game enters with Wizards/_start.wzd. Mirroring the target region's WZD
    roster into Wizards/Celtic1<k>.wzd (and _startGREEK/_startMEDIEVAL -> _start.wzd
    when no explicit player_wzd override is requested) ensures Chaos.exe spawns
    authentic rival wizards and realm-appropriate Cornelius.
    """
    wiz_dir = game_dir / "Wizards"
    if not wiz_dir.is_dir():
        return
    realm_cap = realm.capitalize()
    if stage_start_wzd:
        if realm_cap == "Greek":
            src_start = _find_case_insensitive(wiz_dir, "_startGREEK.wzd")
            if src_start is not None:
                shutil.copy2(src_start, wiz_dir / "_start.wzd")
        elif realm_cap == "Medieval":
            src_start = _find_case_insensitive(wiz_dir, "_startMEDIEVAL.wzd")
            if src_start is not None:
                shutil.copy2(src_start, wiz_dir / "_start.wzd")

    for k in range(10):
        old = _find_case_insensitive(wiz_dir, f"Celtic1{k}.wzd")
        if old is not None:
            old.unlink()
    for k in range(10):
        src = _find_case_insensitive(wiz_dir, f"{realm_cap}{region_id}{k}.wzd")
        if src is not None:
            shutil.copy2(src, wiz_dir / f"Celtic1{k}.wzd")


def region_swap_spec(realm: str, region_id: int) -> tuple[str, int, str] | None:
    """Map (realm, region_id) to (realm_cfg_rel, region_id, script_cfg_rel) for Region-1 swap."""
    if realm == "Celtic" and region_id == 1:
        return None
    realm_cap = realm.capitalize()
    return (
        f"Realms/{realm_cap}/{realm_cap}.cfg",
        region_id,
        f"Realms/{realm_cap}/{realm_cap}Script{region_id}.CFG",
    )


def run_wine_pe32_headless(
    *,
    name: str,
    realm: str = "Celtic",
    region_id: int = 1,
    difficulty: int = 1,
    nocd_dir: Path | None = None,
    custom_script: str | None = None,
    player_wzd: str | None = None,
    init_dump: bool = False,
    init_dump_tick: int = 1,
    prng_seed: int | None = None,
    log_prng: bool = False,
    unbounded_log: bool = False,
    command_script: str | None = None,
    auto_dismiss_dialogue: bool = False,
    load_sav_path: Path | None = None,
    save_out_dir: Path | None = None,
    oracle_bin_out: Path | None = None,
    capture_dir: Path | None = None,
    capture_every_tick: int = 0,
    capture_start_tick: int = 1,
    on_stream_frame: Any = None,
    decode_trace: bool = True,
    stop_tick: int = 4,
    stop_on_outcome: bool = False,
    stall_timeout_s: float = 0.0,
    timeout_s: int = 45,
) -> dict:
    """Run Chaos.exe under Wine with MnmOracle.dll v4, using engine stop-tick & command injection.

    Uses XTest ONLY for the 3 MainMenu -> RegionEntry clicks to enter battle.
    Once battle tick 1 begins, ZERO XTest and ZERO wall-clock sleeps are used:
    init dumps, PRNG seeding/logging, command-queue injection, and stop-tick exit
    all happen synchronously on the Chaos.exe engine thread inside World::Update.
    """
    oracle_mod = load_tool_module("run_oracle_mod", "tools/run-differential-oracle.py")
    builder_mod = load_tool_module("build_oracle_mod", "tools/build-differential-oracle.py")
    prep_menu = load_tool_module("prep_menu_v4", "tools/prepare-menu-observer.py")
    prep_shadow = load_tool_module("prep_shadow_v4", "tools/prepare-shadow-experiment.py")
    observer_dec = load_tool_module("obs_dec_v4", "tools/test-menu-observer.py")

    nocd_path = resolve_media_dir(nocd_dir, "game-nocd")
    oracle_dll = Path(builder_mod.build())
    oracle_dll_sha = hashlib.sha256(oracle_dll.read_bytes()).hexdigest()
    with _PREP_LOCK:
        cached = _STAGED_SOURCE_CACHE.get(nocd_path)
        if cached is None or not cached[0].is_dir():
            cached = oracle_mod.ensure_staged_source_game(nocd_path)
            _STAGED_SOURCE_CACHE[nocd_path] = cached
        staged_source = cached[0]
        experiment = prep_menu.prepare(campaign_observe=True, source_game=str(staged_source))
    base_wineprefix = find_main_repo() / "working/wineprefix"
    if not base_wineprefix.is_dir():
        base_wineprefix = None
    game_dir = experiment / "game"

    # Inject MnmOracle.dll v4 into disposable Chaos.exe copy
    shutil.copy2(oracle_dll, game_dir / "MnmOracle.dll")
    patched = prep_shadow.add_import(
        (game_dir / "Chaos.exe").read_bytes(), "MnmOracle.dll", "OracleAnchor", b".mnmorc"
    )
    (game_dir / "Chaos.exe").write_bytes(patched)
    manifest_path = experiment / "manifest.json"
    manifest = json.loads(manifest_path.read_text())
    manifest["staged_sha256"] = hashlib.sha256(patched).hexdigest()
    manifest["oracle_dll_sha256"] = oracle_dll_sha
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")

    swap = region_swap_spec(realm, region_id)
    if swap is not None:
        src_cfg_rel, src_rid, src_script_rel = swap
        oracle_mod.replace_region1_in_celtic_cfg(
            game_dir / "Realms/Celtic/Celtic.cfg",
            game_dir / src_cfg_rel,
            src_rid,
        )
        src_script_path = game_dir / src_script_rel
        if src_script_path.is_file():
            shutil.copy2(src_script_path, game_dir / "Realms/Celtic/CelticScript1.CFG")
        stage_region_wizards_for_swap(
            game_dir, realm, region_id, stage_start_wzd=(player_wzd is None)
        )
    if player_wzd is not None:
        src_player = game_dir / player_wzd
        dst_start = game_dir / "Wizards/_start.wzd"
        if src_player.is_file() and src_player.resolve() != dst_start.resolve():
            shutil.copy2(src_player, dst_start)
    if custom_script is not None:
        (game_dir / "Realms/Celtic/CelticScript1.CFG").write_text(custom_script, encoding="latin1")
    (game_dir / "Save").mkdir(parents=True, exist_ok=True)
    if load_sav_path is not None:
        sav_src = Path(load_sav_path).resolve()
        if not sav_src.is_file():
            raise FileNotFoundError(f"load_sav_path not found: {sav_src}")
        for old_sav in (game_dir / "Save").glob("*.sav"):
            old_sav.unlink(missing_ok=True)
        shutil.copy2(sav_src, game_dir / "Save" / "anchor.sav")

    tests_root = REPO / "working/tests"
    tests_root.mkdir(parents=True, exist_ok=True)
    run_root = Path(tempfile.mkdtemp(prefix=f"wine-v4-{name}-", dir=tests_root))
    prefix = run_root / "wineprefix"
    if base_wineprefix is not None and base_wineprefix.is_dir():
        subprocess.run(["cp", "-a", "--reflink=auto", str(base_wineprefix), str(prefix)], check=True)

    oracle_bin = experiment / "oracle.bin"
    events_bin = experiment / "events.bin"
    cmd_file = experiment / "oracle_commands.txt"
    if command_script is not None:
        cmd_file.write_text(command_script, encoding="ascii")

    server = launcher = display = None
    fb_dir: Path | None = None
    fb_file = None
    fb_mmap = None
    fb_w = 800
    fb_h = 600
    fb_data_off = 0
    try:
        if on_stream_frame is not None:
            fb_dir = Path(tempfile.mkdtemp(prefix="mnm-xvfb-", dir="/tmp"))
        with (run_root / "display").open("w+") as dfd, (run_root / "xvfb.log").open("w") as xlog:
            xvfb_cmd = ["Xvfb", "-displayfd", str(dfd.fileno()), "-screen", "0", "800x600x24", "-nolisten", "tcp"]
            if fb_dir is not None:
                xvfb_cmd.extend(["-fbdir", str(fb_dir)])
            server = subprocess.Popen(
                xvfb_cmd,
                pass_fds=(dfd.fileno(),),
                stdout=xlog,
                stderr=subprocess.STDOUT,
            )
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                dfd.seek(0)
                disp_num = dfd.read().strip()
                if disp_num:
                    break
                if server.poll() is not None:
                    raise RuntimeError("Xvfb exited unexpectedly")
                time.sleep(0.05)
            else:
                raise RuntimeError("Timed out waiting for Xvfb display")

        if fb_dir is not None:
            fb_path = fb_dir / "Xvfb_screen0"
            fb_deadline = time.monotonic() + 10.0
            while time.monotonic() < fb_deadline:
                if fb_path.is_file() and fb_path.stat().st_size >= 100 + 800 * 600 * 4:
                    break
                time.sleep(0.02)
            else:
                raise RuntimeError(f"Timed out waiting for Xvfb -fbdir file: {fb_path}")
            fb_file = fb_path.open("rb")
            fb_mmap = mmap.mmap(fb_file.fileno(), 0, access=mmap.ACCESS_READ)
            xwd_fields = struct.unpack(">25I", fb_mmap[:100])
            fb_w = int(xwd_fields[4])
            fb_h = int(xwd_fields[5])
            fb_data_off = int(xwd_fields[0]) + int(xwd_fields[19]) * 12
            if fb_data_off + fb_w * fb_h * 4 > len(fb_mmap):
                raise RuntimeError(
                    f"Unexpected XWD layout in {fb_path}: off={fb_data_off} {fb_w}x{fb_h} len={len(fb_mmap)}"
                )

        env = {k: v for k, v in os.environ.items() if not k.startswith("MNM_")}
        env.pop("WAYLAND_DISPLAY", None)
        env.pop("DBUS_SESSION_BUS_ADDRESS", None)
        env.pop("SESSION_MANAGER", None)
        env.update(
            DISPLAY=":" + disp_num,
            WINEDEBUG="-all",
            LIBGL_ALWAYS_SOFTWARE="1",
            MNM_VERIFY_ORIGINALS="0",
            MNM_MENU_CAMPAIGN_OBSERVE="Z:" + str(experiment / "campaign.bin").replace("/", "\\"),
            MNM_ORACLE_LOG="Z:" + str(oracle_bin).replace("/", "\\"),
        )
        if init_dump:
            env["MNM_ORACLE_INIT_DUMP"] = "1"
            env["MNM_ORACLE_INIT_DUMP_TICK"] = str(max(1, int(init_dump_tick)))
        if prng_seed is not None:
            env["MNM_ORACLE_PRNG_SEED"] = str(int(prng_seed))
        if log_prng:
            env["MNM_ORACLE_LOG_PRNG"] = "1"
        if unbounded_log:
            env["MNM_ORACLE_UNBOUNDED_LOG"] = "1"
        if command_script is not None:
            env["MNM_ORACLE_CMD_SCRIPT"] = "Z:" + str(cmd_file).replace("/", "\\")
        if stop_tick > 0:
            env["MNM_ORACLE_STOP_TICK"] = str(int(stop_tick))
        if auto_dismiss_dialogue:
            env["MNM_ORACLE_AUTO_DISMISS_DIALOGUE"] = "1"
        capture_dir_resolved: Path | None = None
        expected_capture_tags: set[int] = set()
        captured_frames: list[dict] = []
        if capture_dir is not None:
            capture_dir_resolved = Path(capture_dir).resolve()
            capture_dir_resolved.mkdir(parents=True, exist_ok=True)
            for old in capture_dir_resolved.glob("ready_*.txt"):
                old.unlink(missing_ok=True)
            for old in capture_dir_resolved.glob("ack_*.txt"):
                old.unlink(missing_ok=True)
            env["MNM_ORACLE_CAPTURE_DIR"] = "Z:" + str(capture_dir_resolved).replace("/", "\\")
            if capture_every_tick > 0:
                env["MNM_ORACLE_CAPTURE_EVERY_TICK"] = str(int(capture_every_tick))
                env["MNM_ORACLE_CAPTURE_START_TICK"] = str(int(capture_start_tick))
            if command_script and capture_every_tick <= 0:
                for raw_line in command_script.splitlines():
                    parts = raw_line.split("#", 1)[0].strip().split()
                    if len(parts) >= 3 and parts[0] == "capture":
                        try:
                            ctick = int(parts[1])
                            ctag = int(parts[2])
                            if stop_tick <= 0 or ctick <= stop_tick:
                                expected_capture_tags.add(ctag)
                        except ValueError:
                            pass

        with (run_root / "launcher.log").open("w") as llog:
            launcher = subprocess.Popen(
                [
                    str(REPO / "tools/run-menu-observer.py"),
                    str(experiment),
                    "--seconds",
                    str(timeout_s),
                    "--prefix",
                    str(prefix),
                ],
                env=env,
                stdout=llog,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )

        # Wait for Main Menu ready
        deadline = time.monotonic() + 75.0
        while time.monotonic() < deadline:
            rows = (
                observer_dec.decode(events_bin.read_bytes())
                if events_bin.exists() and (events_bin.stat().st_size - 16) % 64 == 0
                else []
            )
            if any(
                r["event"] in (1, 4)
                and r["menu_id"] == 3
                and r["initialized"] == 1
                and not r["next_screen"]
                and not r["returning"]
                and not r["fade_active"]
                for r in rows
            ):
                break
            if launcher.poll() is not None:
                raise RuntimeError(f"[{name}] Wine launcher exited before Main Menu ready")
            time.sleep(0.08)
        else:
            raise RuntimeError(f"[{name}] Main Menu did not become ready within 75s")

        # Click strictly MainMenu -> RegionEntry -> Enter (zero gameplay XTest!)
        x11 = c.CDLL("libX11.so.6")
        xt = c.CDLL("libXtst.so.6")
        x11.XOpenDisplay.argtypes = [c.c_char_p]
        x11.XOpenDisplay.restype = c.c_void_p
        x11.XFlush.argtypes = x11.XCloseDisplay.argtypes = [c.c_void_p]
        x11.XKeysymToKeycode.argtypes = [c.c_void_p, c.c_ulong]
        x11.XKeysymToKeycode.restype = c.c_uint
        xt.XTestFakeMotionEvent.argtypes = [c.c_void_p, c.c_int, c.c_int, c.c_int, c.c_ulong]
        xt.XTestFakeButtonEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]
        xt.XTestFakeKeyEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]

        display = x11.XOpenDisplay(env["DISPLAY"].encode())
        if not display:
            raise RuntimeError("Failed to open Xvfb display")

        def click_xy(px: int, py: int):
            xt.XTestFakeMotionEvent(display, -1, px, py, 0)
            x11.XFlush(display)
            time.sleep(0.10)
            xt.XTestFakeButtonEvent(display, 1, 1, 0)
            x11.XFlush(display)
            time.sleep(0.08)
            xt.XTestFakeButtonEvent(display, 1, 0, 0)
            x11.XFlush(display)
            time.sleep(0.10)

        def press_key(keysym: int):
            kc = x11.XKeysymToKeycode(display, keysym)
            if kc:
                xt.XTestFakeKeyEvent(display, kc, 1, 0)
                x11.XFlush(display)
                time.sleep(0.05)
                xt.XTestFakeKeyEvent(display, kc, 0, 0)
                x11.XFlush(display)
                time.sleep(0.05)

        cfg_main = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
        cfg_main.read(game_dir / "Interface/MainScreen/screen (MainMenu).cfg")
        if load_sav_path is not None:
            # Click MainMenu -> Load Game (TEXTBUTTON_2, Text=1).
            # menu-observer does not hook LoadGame's own tick, so wait for MainMenu's
            # transition event (next_screen != 0) + fade settle, then select row 0 & click Load.
            prev_row_count = (
                len(observer_dec.decode(events_bin.read_bytes()))
                if events_bin.exists() and (events_bin.stat().st_size - 16) % 64 == 0
                else 0
            )
            rect_load_menu = list(map(int, cfg_main["TEXTBUTTON_2"]["Rect2"].split(",")))
            click_xy((rect_load_menu[0] + rect_load_menu[2]) // 2,
                     (rect_load_menu[1] + rect_load_menu[3]) // 2)
            deadline = time.monotonic() + 5.0
            while time.monotonic() < deadline:
                rows = (
                    observer_dec.decode(events_bin.read_bytes())[prev_row_count:]
                    if events_bin.exists() and (events_bin.stat().st_size - 16) % 64 == 0
                    else []
                )
                if any(r["next_screen"] != 0 or r["menu_id"] != 3 for r in rows):
                    break
                time.sleep(0.05)
            # Allow Load Game screen fade-in and Save/*.sav directory scan to complete
            time.sleep(1.5)
            cfg_load = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
            cfg_load.read(game_dir / "Interface/LoadGame/screen (Load Game).cfg")
            r_list = list(map(int, cfg_load["LISTBOX_1"]["Rect2"].split(",")))
            # Select row 0 (anchor.sav) — proven coordinates (400, 247)
            click_xy((r_list[0] + r_list[2]) // 2, r_list[1] + 14)
            time.sleep(0.25)
            r_load = list(map(int, cfg_load["TEXTBUTTON_1"]["Rect2"].split(",")))
            click_xy((r_load[0] + r_load[2]) // 2, (r_load[1] + r_load[3]) // 2)
        else:
            rect = list(map(int, cfg_main["TEXTBUTTON_1"]["Rect2"].split(",")))
            click_xy((rect[0] + rect[2]) // 2, (rect[1] + rect[3]) // 2)

            deadline = time.monotonic() + 20.0
            while time.monotonic() < deadline:
                rows = (
                    [r for r in observer_dec.decode(events_bin.read_bytes()) if r["event"] in (9, 10) and r["menu_id"] == 18]
                    if events_bin.exists()
                    else []
                )
                if any(
                    r["initialized"] == 1 and not r["fade_active"] and not r["next_screen"] and not r["returning"] and r["result"] == 4
                    for r in rows
                ):
                    break
                time.sleep(0.05)
            else:
                raise RuntimeError(f"[{name}] Region Entry screen did not become ready")

            cfg_entry = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
            cfg_entry.read(game_dir / "Interface/RegionEntry/screen (Region Entry).cfg")
            diff_btn = f"RADIOBUTTON_{max(0, min(3, int(difficulty))) + 1}"
            r_diff = list(map(int, cfg_entry[diff_btn]["Rect2"].split(",")))
            click_xy((r_diff[0] + r_diff[2]) // 2, (r_diff[1] + r_diff[3]) // 2)
            r_enter = list(map(int, cfg_entry["TEXTBUTTON_1"]["Rect2"].split(",")))
            click_xy((r_enter[0] + r_enter[2]) // 2, (r_enter[1] + r_enter[3]) // 2)

        # Wait until Chaos.exe hits stop_tick (or target init dump / tick) and finishes cleanly.
        # Scan newly appended 32-byte MNMORCL1 records incrementally (O(1) per poll) rather than
        # re-decoding the entire multi-MB trace every 80ms.
        target_wait_tick = max(1, stop_tick - 1) if stop_tick > 1 else 1
        deadline = time.monotonic() + max(30.0, timeout_s)
        decoded = None
        last_dismiss_wall = 0.0
        dismiss_attempt = 0
        scan_offset = 16
        max_t = 0
        t_loop_start = time.monotonic()
        last_progress_wall = t_loop_start
        last_tick_advance_wall = t_loop_start
        have_init_hdr = False
        latest_speech_active = False
        latest_speech_closing = False
        outcome_reached = False
        stream_frame_count = 0
        prev_stream_tag: str | None = None
        seen_stream_tags: set[str] = set()
        reanchor_sav_dir = Path(save_out_dir).resolve() if save_out_dir is not None else capture_dir_resolved
        if reanchor_sav_dir is not None:
            reanchor_sav_dir.mkdir(parents=True, exist_ok=True)
        def poll_visual_captures() -> None:
            if capture_dir_resolved is None:
                return
            nonlocal last_tick_advance_wall, max_t, stream_frame_count, prev_stream_tag
            if on_stream_frame is not None and fb_mmap is not None:
                for ready_file in sorted(capture_dir_resolved.glob("ready_*.txt")):
                    stem = ready_file.stem
                    tag_str = stem[len("ready_"):]
                    if tag_str in seen_stream_tags:
                        continue
                    ack_file = capture_dir_resolved / f"ack_{tag_str}.txt"
                    if ack_file.exists():
                        seen_stream_tags.add(tag_str)
                        continue
                    meta: dict[str, int] = {}
                    raw_txt = ""
                    read_deadline = time.monotonic() + 2.0
                    while time.monotonic() < read_deadline:
                        raw_txt = ready_file.read_text(encoding="ascii", errors="replace")
                        if "end=1\n" in raw_txt or "end=1\r\n" in raw_txt:
                            break
                        time.sleep(0.001)
                    if "end=1" not in raw_txt:
                        continue
                    for line in raw_txt.splitlines():
                        if "=" in line:
                            k, v = line.split("=", 1)
                            try:
                                meta[k.strip()] = int(v.strip())
                            except ValueError:
                                pass
                    reanchor_sav: Path | None = None
                    if "savedSlot" in meta and reanchor_sav_dir is not None:
                        slot_id = int(meta["savedSlot"])
                        src_sav = game_dir / "Save" / f"ms_{slot_id}.sav"
                        if src_sav.is_file():
                            dst_sav = reanchor_sav_dir / f"reanchor_ms_{slot_id}_t{meta.get('savedTick', 0)}.sav"
                            shutil.copy2(src_sav, dst_sav)
                            reanchor_sav = dst_sav
                    bgrx = bytes(fb_mmap[fb_data_off : fb_data_off + fb_w * fb_h * 4])
                    on_stream_frame(meta, bgrx, fb_w, fb_h, reanchor_sav)
                    ack_file.write_text("ok\n", encoding="ascii")
                    seen_stream_tags.add(tag_str)
                    if prev_stream_tag is not None:
                        (capture_dir_resolved / f"ready_{prev_stream_tag}.txt").unlink(missing_ok=True)
                        (capture_dir_resolved / f"ack_{prev_stream_tag}.txt").unlink(missing_ok=True)
                    prev_stream_tag = tag_str
                    stream_frame_count += 1
                    rt = int(meta.get("renderedTick", 0))
                    if rt > max_t:
                        max_t = rt
                    last_tick_advance_wall = time.monotonic()
                return
            for ready_file in sorted(capture_dir_resolved.glob("ready_*.txt")):
                stem = ready_file.stem  # ready_<tag>
                tag_str = stem[len("ready_"):]
                ack_file = capture_dir_resolved / f"ack_{tag_str}.txt"
                if ack_file.exists():
                    continue
                time.sleep(0.03)
                meta: dict[str, int] = {}
                for line in ready_file.read_text(encoding="ascii", errors="replace").splitlines():
                    if "=" in line:
                        k, v = line.split("=", 1)
                        try:
                            meta[k.strip()] = int(v.strip())
                        except ValueError:
                            pass
                full_png = capture_dir_resolved / f"wine_{tag_str}_full.png"
                crop_png = capture_dir_resolved / f"wine_{tag_str}.png"
                subprocess.run(
                    ["import", "-window", "root", "-display", env["DISPLAY"], str(full_png)],
                    check=True,
                )
                from PIL import Image as _PilImage
                with _PilImage.open(full_png) as im:
                    im_rgb = im.convert("RGB")
                    iw, ih = im_rgb.size
                    vl = max(0, min(iw, int(meta.get("viewLeft", 0))))
                    vt = max(0, min(ih, int(meta.get("viewTop", 0))))
                    vr = max(vl + 1, min(iw, int(meta.get("viewRight", iw))))
                    vb = max(vt + 1, min(ih, int(meta.get("viewBottom", ih))))
                    im_rgb.crop((vl, vt, vr, vb)).save(crop_png)
                rec_out = {
                    "tag": int(meta.get("tag", tag_str)) if tag_str.lstrip("-").isdigit() else tag_str,
                    "renderedTick": int(meta.get("renderedTick", 0)),
                    "camera": meta,
                    "fullPng": str(full_png),
                    "viewportPng": str(crop_png),
                }
                (capture_dir_resolved / f"wine_{tag_str}.json").write_text(
                    json.dumps(rec_out, indent=2) + "\n", encoding="utf-8"
                )
                captured_frames.append(rec_out)
                ack_file.write_text("ok\n", encoding="ascii")
                last_tick_advance_wall = time.monotonic()

        while time.monotonic() < deadline:
            poll_visual_captures()
            if oracle_bin.exists():
                fsize = oracle_bin.stat().st_size
                aligned_end = 16 + ((max(0, fsize - 16)) // 32) * 32
                if aligned_end > scan_offset:
                    with oracle_bin.open("rb") as fh:
                        fh.seek(scan_offset)
                        chunk = fh.read(aligned_end - scan_offset)
                    for off in range(0, len(chunk), 32):
                        r_kind, r_tick, r_a, _, _, r_d, _, _ = struct.unpack_from("<8I", chunk, off)
                        if r_kind in (REC_SIM_WORLD, REC_SIM_WIZARD, REC_SIM_CREATURE) and r_tick > max_t:
                            max_t = r_tick
                            last_tick_advance_wall = time.monotonic()
                        elif r_kind == REC_INIT_HEADER:
                            have_init_hdr = True
                        elif r_kind == REC_CAMERA_DIALOGUE:
                            latest_speech_active = bool(r_d & 1)
                            latest_speech_closing = bool(r_d & 2)
                        elif r_kind == REC_MISSION_MILESTONE:
                            if (r_a & 0xFF) != 0 or ((r_a >> 16) & 0xFF) != 0:
                                outcome_reached = True
                    scan_offset = aligned_end
                if unbounded_log and on_stream_frame is None and max_t > 0:
                    now_p = time.monotonic()
                    if (now_p - last_progress_wall) >= 30.0:
                        elapsed_p = max(0.001, now_p - t_loop_start)
                        mb_p = fsize / (1024.0 * 1024.0)
                        print(
                            f"[wine-sim] {name}: tick={max_t}/{target_wait_tick} "
                            f"rate={max_t / elapsed_p:.1f} ticks/s oracle={mb_p:.1f}MB "
                            f"elapsed={elapsed_p:.0f}s",
                            flush=True,
                        )
                        last_progress_wall = now_p
                have_init = (not init_dump) or have_init_hdr
                if auto_dismiss_dialogue and not outcome_reached:
                    now = time.monotonic()
                    # MnmOracle.dll (MNM_ORACLE_AUTO_DISMISS_DIALOGUE=1) already invokes
                    # Chaos.exe SpeechBox::Advance (0x00574980) deterministically on the
                    # exact frame a speech card opens. Only use XTest mouse-click fallback
                    # if ticks have actually stalled (>= 3.0s), and NEVER press Return
                    # (scancode 0x1c -> 0x0046c47f), which sets ScriptManager+0x24
                    # (0x006f3a94 = 1) and skips remaining chained dialogues without
                    # running ExecuteDialogue / StampFowCircle / Hermes spawn.
                    stalled_wall = max_t > 0 and (now - last_tick_advance_wall) >= 3.0
                    need_dismiss = stalled_wall and (
                        (latest_speech_active and not latest_speech_closing) or stalled_wall
                    )
                    if need_dismiss and (now - last_dismiss_wall) >= 0.5:
                        dismiss_pts = ((400, 300), (400, 440), (400, 230), (400, 500), (400, 180))
                        px, py = dismiss_pts[dismiss_attempt % len(dismiss_pts)]
                        dismiss_attempt += 1
                        click_xy(px, py)
                        last_dismiss_wall = now
                all_captures_done = (
                    not expected_capture_tags
                    or all(
                        (capture_dir_resolved / f"ack_{t}.txt").exists()
                        for t in expected_capture_tags
                    )
                )
                stream_stalled = (
                    (
                        on_stream_frame is not None
                        and stream_frame_count > 0
                        and (time.monotonic() - last_tick_advance_wall) >= 45.0
                    )
                    or (
                        stall_timeout_s > 0.0
                        and max_t > 0
                        and (time.monotonic() - last_tick_advance_wall) >= stall_timeout_s
                    )
                )
                allow_outcome_stop = stop_on_outcome and outcome_reached and (
                    on_stream_frame is None or stream_frame_count >= 5
                )
                if have_init and all_captures_done and (
                    allow_outcome_stop
                    or stream_stalled
                    or max_t >= target_wait_tick
                    or (init_dump and stop_tick <= 3)
                ):
                    exit_reason = (
                        "outcome" if allow_outcome_stop else
                        "stream_stalled" if stream_stalled else
                        "target_tick" if max_t >= target_wait_tick else
                        "init_dump"
                    )
                    # Give stop-tick or outcome exit a moment to flush cleanly
                    time.sleep(0.35 if outcome_reached else 0.25)
                    poll_visual_captures()
                    if decode_trace:
                        decoded = decode_oracle_v4_bin(oracle_bin.read_bytes())
                    else:
                        decoded = {
                            "maxTick": max_t,
                            "streamFrameCount": stream_frame_count,
                            "exitReason": exit_reason,
                            "outcomeReached": outcome_reached,
                        }
                    break
            if launcher.poll() is not None:
                poll_visual_captures()
                if decode_trace:
                    if oracle_bin.exists() and oracle_bin.stat().st_size >= 48:
                        decoded = decode_oracle_v4_bin(oracle_bin.read_bytes())
                else:
                    decoded = {
                        "maxTick": max_t,
                        "streamFrameCount": stream_frame_count,
                        "exitReason": f"launcher_exited(rc={launcher.returncode})",
                        "outcomeReached": outcome_reached,
                    }
                break
            if on_stream_frame is not None:
                time.sleep(0.002)
            else:
                time.sleep(0.025 if capture_dir_resolved is not None else 0.08)
        if decoded is None:
            if decode_trace and oracle_bin.exists() and oracle_bin.stat().st_size >= 48:
                decoded = decode_oracle_v4_bin(oracle_bin.read_bytes())
            elif not decode_trace and (stream_frame_count > 0 or (oracle_bin.exists() and oracle_bin.stat().st_size >= 48)):
                decoded = {
                    "maxTick": max_t,
                    "streamFrameCount": stream_frame_count,
                    "exitReason": "timeout",
                    "outcomeReached": outcome_reached,
                }

        if decoded is None:
            raise RuntimeError(f"[{name}] No MNMORCL1 data produced by Chaos.exe")

        decoded["streamFrameCount"] = stream_frame_count

        if oracle_bin_out is not None and oracle_bin.is_file():
            oracle_bin_out = Path(oracle_bin_out).resolve()
            oracle_bin_out.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(oracle_bin, oracle_bin_out)
            decoded["oracleBinPath"] = str(oracle_bin_out)

        saved_files: list[str] = []
        if save_out_dir is not None:
            save_out_dir = Path(save_out_dir)
            save_out_dir.mkdir(parents=True, exist_ok=True)
            save_dir = game_dir / "Save"
            if save_dir.is_dir():
                for sav in sorted(save_dir.iterdir()):
                    if sav.is_file() and sav.suffix.lower() == ".sav":
                        dst = save_out_dir / sav.name
                        shutil.copy2(sav, dst)
                        saved_files.append(str(dst))
        decoded["savedFiles"] = saved_files
        decoded["visualCaptures"] = captured_frames
        decoded["realm"] = realm
        decoded["regionId"] = region_id
        decoded["oracleDllSha256"] = oracle_dll_sha
        decoded["sourceSha256"] = EXPECTED_NOCD_SHA256
        return decoded
    except Exception:
        for log_name in ("launcher.log", "xvfb.log"):
            lp = run_root / log_name
            if lp.exists():
                lines = lp.read_text(errors="replace").splitlines()[-25:]
                if lines:
                    print(f"--- [{name}] {log_name} tail ---", file=sys.stderr)
                    print("\n".join(lines), file=sys.stderr)
        raise
    finally:
        if fb_mmap is not None:
            try:
                fb_mmap.close()
            except Exception:
                pass
        if fb_file is not None:
            try:
                fb_file.close()
            except Exception:
                pass
        if fb_dir is not None:
            shutil.rmtree(fb_dir, ignore_errors=True)
        if display:
            x11.XCloseDisplay(display)
        if launcher is not None and launcher.poll() is None:
            os.killpg(launcher.pid, signal.SIGTERM)
            try:
                launcher.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(launcher.pid, signal.SIGKILL)
                launcher.wait()
        if prefix.exists():
            subprocess.run(
                ["wineserver", "-k"],
                env=dict(os.environ, WINEPREFIX=str(prefix)),
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10,
                check=False,
            )
        if server is not None:
            server.terminate()
            try:
                server.wait(timeout=5)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
        shutil.rmtree(run_root, ignore_errors=True)
        try:
            with _PREP_LOCK:
                sys.path.insert(0, str(find_main_repo() / "tools"))
                from experiment_environment import release as release_env
                release_env(experiment / "game")
        except Exception:
            pass
        shutil.rmtree(experiment, ignore_errors=True)


def run_native_init_dump(
    *,
    clean_dir: Path | None = None,
    dump_bin: Path | None = None,
    realm: str = "Celtic",
    region_id: int = 1,
    all_regions: bool = False,
    difficulty: int = 1,
    seed: int = 18,
    dump_tick: int = 1,
    script_override: str | None = None,
) -> dict:
    bin_path = resolve_native_dump_binary(dump_bin)
    media = resolve_media_dir(clean_dir, "game-clean")
    with tempfile.TemporaryDirectory(prefix="native-init-dump-") as tmp:
        tp = Path(tmp)
        out_json = tp / "native_init.json"
        cmd = [
            str(bin_path),
            "--init-dump", str(media),
            "--difficulty", str(difficulty),
            "--seed", str(seed),
            "--dump-tick", str(dump_tick),
            "--out", str(out_json),
        ]
        if all_regions:
            cmd.append("--all-regions")
        else:
            cmd.extend(["--realm", realm, "--region", str(region_id)])
        if script_override is not None:
            sc_path = tp / "override.cfg"
            sc_path.write_text(script_override, encoding="latin1")
            cmd.extend(["--script-override", str(sc_path)])
        subprocess.run(cmd, check=True)
        return json.loads(out_json.read_text())


def run_native_micro_diff(
    *,
    clean_dir: Path | None = None,
    dump_bin: Path | None = None,
    realm: str = "Celtic",
    region_id: int = 1,
    difficulty: int = 1,
    seed: int = 18,
    ticks: int = 30,
    command_delay_ticks: int = 0,
    stop_on_outcome: bool = False,
    respect_tutorial_dialogue: bool = False,
    script_override: str | None = None,
    player_wzd: str | None = None,
    command_script: str | None = None,
    sav_path: Path | None = None,
    sav_base_tick: int | None = None,
    fow_subtick: int | None = None,
    sav_continuous_commands: bool = False,
    pe32_ownerbrain_lockstep: bool = False,
) -> dict:
    bin_path = resolve_native_dump_binary(dump_bin)
    media = resolve_media_dir(clean_dir, "game-clean")
    with tempfile.TemporaryDirectory(prefix="native-micro-diff-") as tmp:
        tp = Path(tmp)
        out_json = tp / "native_micro.json"
        cmd = [
            str(bin_path),
            "--micro-diff", str(media),
            "--realm", realm,
            "--region", str(region_id),
            "--difficulty", str(difficulty),
            "--seed", str(seed),
            "--ticks", str(ticks),
            "--command-delay-ticks", str(command_delay_ticks),
            "--out", str(out_json),
        ]
        if stop_on_outcome:
            cmd.append("--stop-on-outcome")
        if respect_tutorial_dialogue:
            cmd.append("--respect-tutorial-dialogue")
        if script_override is not None:
            sc_path = tp / "override.cfg"
            sc_path.write_text(script_override, encoding="latin1")
            cmd.extend(["--script-override", str(sc_path)])
        if player_wzd is not None:
            cmd.extend(["--player-wzd", player_wzd])
        if command_script is not None:
            cf = tp / "commands.txt"
            cf.write_text(command_script, encoding="ascii")
            cmd.extend(["--commands", str(cf)])
        if sav_path is not None:
            cmd.extend(["--sav", str(sav_path)])
        if sav_base_tick is not None:
            cmd.extend(["--sav-base-tick", str(sav_base_tick)])
        if fow_subtick is not None:
            cmd.extend(["--fow-subtick", str(int(fow_subtick))])
        if sav_continuous_commands:
            cmd.append("--sav-continuous-commands")
        if pe32_ownerbrain_lockstep:
            cmd.append("--pe32-ownerbrain-lockstep")
        subprocess.run(cmd, check=True)
        return json.loads(out_json.read_text())
