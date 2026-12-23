#!/usr/bin/env python3
"""Verify static PE32 doors, scenario traps, and ai.cfg empirical AI formulas against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import math
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000
TEXT_RAW_SIZE = 0x1C305E
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000
DATA_RAW_SIZE = 0x1D000

G_DOOR_TABLE_PTR_VA = 0x006E1F84
EXPECTED_DOOR_TABLE_XREFS: tuple[int, ...] = (
    0x0048769A,  # LoadDoorsCfg: free previous table
    0x004876C3,  # LoadDoorsCfg: store allocated table
    0x004879CC,  # LoadDoorsCfg: post-load pass checking ObjectNum == -1
    0x004879F1,  # FreeDoorsCfg: load table ptr
    0x00487A04,  # FreeDoorsCfg: null table ptr
    0x004F3719,  # OpenDoor: read DoorDef[doorIdx].Height (+0x0)
    0x004F379E,  # OpenDoor: loop-bound read DoorDef[doorIdx].Height (+0x0)
    0x005579C4,  # Shutdown: free table ptr
)

AI_CENTER_BASE_VA = 0x005F8260  # slot 1..130 at base + 4*slot
AI_SPREAD_BASE_VA = 0x005F87F0  # slot 1..130 at base + 4*slot
AI_EXPECTED_SLOT_COUNT = 130
AI_OUTER_SWITCH_VA = 0x0040DFE4
AI_OUTER_SWITCH_LEN = 124  # slots 1..124 (OG_* 1..58, EG_* 59..112, WA_* 113..124)

AI_EXPECTED_CFG_MISMATCH_EXE_ONLY = frozenset(
    {
        "OG_INVISIBILITY",
        "EG_INVISIBILITY",
        "OG_POTENTIAL_MANA",
        "EG_POTENTIAL_MANA",
        "OG_WIZARD_IN_GROUP",
        "EG_WIZARD_IN_GROUP",
    }
)
AI_EXPECTED_CFG_MISMATCH_FILE_ONLY = frozenset(
    {
        "OG_INVISIBILTY",
        "EG_INVISIBILTY",
        "OG_POTENTIAL_MANA:",
        "EG_POTENTIAL_MANA:",
        "OG_WIZARD_IN_GROUP:",
        "EG_WIZARD_IN_GROUP:",
    }
)

DOOR_KEY_OBJECT_IDS = (0x33, 0x10)  # 51 (single-use key), 16 (3-use key)
WIZARD_SPECIES_IDS = (0x00, 0x18, 0x19, 0x1A)
DOOR_HARDCODED_SOUND_ID = 0x032D  # 813

# Verified exact instruction byte anchors in No-CD Chaos.exe (40209ca7).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "doors_load_count_and_alloc",
        0x00487667,
        "3df40100007d26686ce95f00e82c4f110083c40485c07e11686ce95f00e81b4f110083c4048bf0eb0933f6eb05bef4010000a1841f6e008974241085c0740950e8c401110083c4048bc655c1e00450e89501110083c40433ed85f6a3841f6e0089442410",
    ),
    (
        "doors_load_open_anim_key",
        0x004877C5,
        "686ce95f006828af5f0068bc005e006868e55f00ffd385c07451686ce95f00e8",
    ),
    (
        "doors_load_object_none",
        0x004878F9,
        "689c005e00686ce95f00e83862110083c40885c07509c7460cffffffffeb5168",
    ),
    (
        "doors_postload_flag_bit80",
        0x004879BD,
        "8b80ac0000003dff00000074148b0d841f6e00c1e004837c080cff750466097a0a83",
    ),
    (
        "doors_open_span_and_clear",
        0x004F36EA,
        "8b9c8b840000008b88880000003bd97507bb01000000eb102b988c000000f7db1bdb83e30283c302c1e2048bc28b15841f6e008944241cc7442410000000008b04100fafc385c00f",
    ),
    (
        "doors_open_clear_bits_and_sound",
        0x004F3766,
        "e8a57fffff6681660a7ffe6a01518bcc",
    ),
    (
        "doors_open_hardcoded_sound_813",
        0x004F3820,
        "8b44243485c07406c7002d0300005f5e5d5b83c410c2",
    ),
    (
        "doors_proximity_key_check",
        0x0050F901,
        "8b86ac0000008b0085c0741383f818740e83f819740983f81a0f85230100008d0c7fc7442414000000008d84ce7c0100008b0883f933740583f91075078b481485c97514",
    ),
    (
        "trap_parse_event_type_5",
        0x0055AC15,
        "689cce5e006870386f00e89c2e040083c40885c00f84b20000008b542410bf74c85f0083c9ff33c0c74204050000008d",
    ),
    (
        "trap_parse_terrain_event_enum",
        0x0055FD09,
        "689c005e006870386f00e8a8dd030083c40885c0740cc7853403000000000000eb64684cc35e006870386f00e886dd030083c40885c0740cc7853403000001000000eb426840",
    ),
    (
        "trap_exec_spell_special_55_60",
        0x00569EE0,
        "8b9b0c03000083fb370f84a401000083fb3c0f849f000000c1e00583c0108bd9",
    ),
    (
        "trap_exec_terrain_dispatch",
        0x0056A32A,
        "8b8334030000480f84cb010000480f84aa010000480f85c6020000",
    ),
    (
        "trap_exec_poison_and_promotion",
        0x0056A799,
        "8b833c03000085c0740c6a006aff508bcee88187fbff8b8b4003000085c90f84a20000008b86ac0000008b0085c00f849200000083f8180f848900000083f8190f848000000083f81a747b",
    ),
    (
        "ai_cfg_loader_first_entry",
        0x00408029,
        "8b357c505c00ffd685c0741c68f4875f006864825f006828905d006840745f00e8d43b190083c410",
    ),
    (
        "ai_cfg_loader_last_entry",
        0x0040A05E,
        "5f006828af5f006864865d0068d45b5f00ffd685c05f5e5b741c68f8895f006868845f006828905d006840745f00e891",
    ),
    (
        "ai_combine_factor_norm",
        0x0040EA00,
        "515355568be9578bfa8bc5998bf033f22bf2c1e602d98660825f00e8c0d41800d986f0875f008bd8e8b3d418003bfb7d1a8bcf2bc72bcb03c3894c2410db44241089442410da742410eb188bd72bc32bd303c789542410db44241089442410da742410d95c241085ed7d0ad9442410d9e0d95c2410",
    ),
    (
        "ai_combine_factor_vel_add",
        0x0040EB24,
        "d9c0d80ed80588535c00dc1580535c00dfe0f6c441751ad9c9d806d8f1d91eddd8d9442418d807d91f5f5e5d5b59c20c00ddd8ddd8d9442418c70600000000d807d91f5f5e5d5b59c20c00",
    ),
    (
        "ai_score_spell_cast_range_and_factors",
        0x0040EC86,
        "8bd881fbc80000007e108b4c241c5e5d5bc701000080bfc214008b74241c8b542410578b7c241c8b92e800000056d907d80db0535c00b97d0000005751c1ea08d91c24e832fdffff8b07",
    ),
    (
        "ai_score_spell_cast_bayes_and_jitter",
        0x0040ED0E,
        "d983e5136b00d9c0d80588535c00b9d8296a00d80ed8c1d82588535c00d9c1d82588535c00d80ed8c2d80588535c00def9d91eddd8e8b8f4130025ffffff7fb96400000099f7f95f83ea328954241cdb44241cd80da8535c00d806d916dc1d90535c00df",
    ),
    (
        "ai_personality_bias_scale",
        0x0040EE3C,
        "837c240c6474468b4c2408d901dc0590535c00da4c240cd80db4535c00dc2590535c00d911dc",
    ),
    (
        "ai_compute_factors_dispatch",
        0x0040B4A0,
        "8d46ff83f87b8944242c0f877212000033d28a90e4df4000ff2495ccdf40008b",
    ),
    (
        "ai_score_creature_profile_entry",
        0x0040F1B0,
        "558bec83e4f883ec2c53568b7508576aff680000",
    ),
    (
        "ai_score_creature_profile_hellhound_tank_skip",
        0x0040F3B1,
        "000050e8e7f7ffff83c4448d4c24188d5424246a",
    ),
    (
        "ai_score_creature_profile_role_max_combine",
        0x0040F400,
        "d944241ceb04d9442418d9442420d8d9dfe0f6c441ddd875",
    ),
    (
        "ai_score_creature_profile_enemy_spell_counters",
        0x0040F498,
        "8b88de706b0085c9742d6a12680000f03f6a008d4c24186a",
    ),
    (
        "ai_specific_hth_vs_target",
        0x0040E2D0,
        "8b4424088b4c240456578b7a3550518bcfe8fa69",
    ),
    (
        "ai_specific_lrc_vs_target",
        0x0040E460,
        "8b4424088b4c24045356578b7a3550518bcfe8096911008b",
    ),
    (
        "creature_compute_general_strength",
        0x005244F0,
        "83ec2053568bf133db399e2e0900000f84d70300",
    ),
    (
        "creature_effective_speed",
        0x00520620,
        "8b817807000085c08b4424047e0203c08b917c07",
    ),
    (
        "summon_task_prepare_base_score",
        0x0044220F,
        "6a3f6800000040536a3e6800000040536a3b680000104053",
    ),
    (
        "kind7_cautious_exec_entry",
        0x00433CD0,
        "6aff68c8ef5b0064a10000000050648925000000",
    ),
    (
        "kind7_cautious_cohesion_bands",
        0x00433F2D,
        "db442448d9fae8a87f1600db44244c8bf0d9fae89b7f1600",
    ),
    (
        "kind7_cautious_target_priority",
        0x00434092,
        "8b70358b168b8ee40000008bd98b049540b95f000fafd98d04808d04",
    ),
    (
        "brain1_chokepoint_scanner",
        0x00414180,
        "83ec3c8b91d80000008b81e4000000894c242853",
    ),
    (
        "brain1_owner_unit_clusterer",
        0x00413940,
        "83ec50535556578bf9897c2410e83e6000008bd8b8a02a41",
    ),
    (
        "brain1_sloth_cone_entry",
        0x00412630,
        "83ec3053558b6c243c568b742444578b45088b7c",
    ),
    (
        "brain1_sloth_cone_dot_test",
        0x0041286E,
        "8bcf8bea0faf6c24480fafcb03cd0f88f00100008be80faf",
    ),
    # Section B (500-999 B band): EffectRadius midpoint-circle span table,
    # 27-offset 3D totem/hazard cell finder, and 7 tactical AI observation collectors.
    (
        "ai_circle_span_table_0x484150",
        0x00484150,
        "83ec1053558b6c241c568bf133db8d442dff8bcd8944241883c8ff2b",
    ),
    (
        "ai_totem_hazard_cell_0x412fc0",
        0x00412FC0,
        "83ec08538b5c24105556578b7c242033c0518b0f8944241489442418",
    ),
    (
        "ai_lure_hostile_obs_0x410500",
        0x00410500,
        "6aff68dec45b0064a100000000506489250000000083ec585355568b",
    ),
    (
        "ai_lure_allied_obs_0x411e70",
        0x00411E70,
        "6aff689ec55b0064a100000000506489250000000083ec585355568b",
    ),
    (
        "ai_magic_mist_hostile_obs_0x410860",
        0x00410860,
        "6aff680ec55b0064a100000000506489250000000083ec5c5355568b",
    ),
    (
        "ai_magic_mist_allied_obs_0x4121c0",
        0x004121C0,
        "6aff68cec55b0064a100000000506489250000000083ec5c5355568b",
    ),
    (
        "ai_terror_hostile_obs_0x410bc0",
        0x00410BC0,
        "6aff683ec55b0064a100000000506489250000000083ec585355568b",
    ),
    (
        "ai_totem_hostile_obs_0x411790",
        0x00411790,
        "6aff686ec55b0064a100000000506489250000000083ec585355568b",
    ),
    (
        "ai_totem_allied_obs_0x412cc0",
        0x00412CC0,
        "6aff68fec55b0064a100000000506489250000000083ec585355568b",
    ),
    # Group 4 — Strategic & Tactical Spell AI (17 active functions + 2 helper predicates).
    (
        "ai_raise_dead_graveyard_cache_0x448e60",
        0x00448E60,
        "83ec0c57b9f401000033c0bfa0816500f3aba198546c0033",
    ),
    (
        "ai_raise_dead_graveyard_lookup_0x448f70",
        0x00448F70,
        "51538b5c241455565733ff8be9897c2410beac8165008b46",
    ),
    (
        "ai_obs_hostile_no_hermes_0x40f9e0",
        0x0040F9E0,
        "55568be9e8a79f00008bf0b8a02a410033c9a368ef6d00a1",
    ),
    (
        "ai_obs_hostile_3d_0x40ff50",
        0x0040FF50,
        "535556578be9e8359a00008bf0b8a02a410033c9a368ef6d",
    ),
    (
        "ai_obs_hostile_opensky_0x4100b0",
        0x004100B0,
        "535556578be9e8d59800008bf0b8a02a410033c9a368ef6d",
    ),
    (
        "ai_obs_hostile_nonlevitating_0x410220",
        0x00410220,
        "535556578be9e8659700008bf8b8a02a410033c9a368ef6d",
    ),
    (
        "ai_obs_hostile_nonundead_0x410390",
        0x00410390,
        "535556578be9e8f59500008bf8b8a02a410033c9a368ef6d",
    ),
    (
        "ai_obs_hostile_undead_0x410ea0",
        0x00410EA0,
        "535556578be9e8e58a00008bf8b8a02a410033c9a368ef6d",
    ),
    (
        "ai_obs_strict_owned_3d_0x411ab0",
        0x00411AB0,
        "535556578bd9e8d57e00008bf0b8a02a410033c9a368ef6d",
    ),
    (
        "ai_obs_strict_owned_opensky_0x411be0",
        0x00411BE0,
        "535556578bd9e8a57d00008bf0b8a02a410033c9a368ef6d",
    ),
    (
        "ai_obs_strict_owned_nonundead_0x411d20",
        0x00411D20,
        "535556578bd9e8657c00008bf0b8a02a410033c9a368ef6d",
    ),
    (
        "ai_obs_strict_owned_undead_0x412500",
        0x00412500,
        "535556578bd9e8857400008bf0b8a02a410033c9a368ef6d",
    ),
    (
        "ai_opensky_predicate_0x522610",
        0x00522610,
        "8b91ac000000a19c546c00538b59108b520c5503d3563bd0",
    ),
    (
        "ai_totem_count_fallback_0x414bc0",
        0x00414BC0,
        "518b0de4986800535556578b3933c03bf9894424100f84db",
    ),
    (
        "ai_route_aware_caster_in_effect_0x414cc0",
        0x00414CC0,
        "51535556578b7c2418518d44242832db8bcc50885c241be8",
    ),
    (
        "ai_kind10_prepare_gates_0x4378d0",
        0x004378D0,
        "568bf1578b46278b4e0450518bcec6864901000000e8e675",
    ),
    (
        "ai_task_deadlines_6_14_0x40eff0",
        0x0040EFF0,
        "8b4424085383c0fa5683f808570f8772010000ff248584f1",
    ),
    (
        "ai_roam_support_predicate_0x415300",
        0x00415300,
        "a104455f0056578b3db4505f008b80a80000008d0cc08d0c",
    ),
    (
        "ai_teleport_regional_danger_0x523360",
        0x00523360,
        "83ec545333db5653538bf183ec548d4424648bcc895c2470",
    ),
]


def ai_task_evaluation_deadline(task_kind: int, base_tick: int, group_count: int) -> int:
    """Exact 0x0040EFF0 jump table (0x0040F184) for Task Kinds 6..14 + default (+30)."""
    n = max(0, group_count)
    if task_kind in (6, 7):
        return base_tick + 20 + 2 * n
    if task_kind == 8:
        return base_tick + 40 + 2 * n
    if task_kind == 9:
        return base_tick + 15
    if task_kind == 10:
        return base_tick + 10
    if task_kind == 11:
        return base_tick + 5 + 2 * n
    if task_kind == 12:
        return base_tick + 15 + 2 * n
    if task_kind == 13:
        return base_tick + 5
    if task_kind == 14:
        return base_tick + 10 + 2 * n
    return base_tick + 30


def ai_wizard_is_critical_low_hp_and_danger(
    is_wizard: bool,
    blocked_7c: bool,
    health: int,
    max_health: int,
    danger_num: int,
    danger_den: int,
) -> bool:
    """Exact 0x0052A3A0 predicate: wizard && !blocked7c && hp <= maxHp//2 && num/(den+1) > 0.5."""
    if not is_wizard or blocked_7c:
        return False
    if health > (max_health // 2):
        return False
    return (float(danger_num) / float(danger_den + 1)) > 0.5


def ai_teleport_destination_danger(region_idx: int, region_dangers: list[int]) -> int:
    """Exact 0x00523360: returns sentinel 50 (0x32) when no mapped region covers destination."""
    if region_idx < 0 or region_idx >= len(region_dangers):
        return 50
    return region_dangers[region_idx]


def ai_within_tile_distance_3d(
    a: tuple[int, int, int],
    b: tuple[int, int, int],
    radius: int,
    dims: tuple[int, int, int] = (64, 64, 16),
    wrap_toroidal: bool = True,
) -> bool:
    """Exact 0x00419920 3D tile squared-distance test: ((dx*32)^2 + (dy*32)^2 + (dz*16)^2) >> 10 <= r^2."""
    if radius < 0:
        return False
    dx = a[0] - b[0]
    dy = a[1] - b[1]
    if wrap_toroidal:
        if dims[0] > 0:
            half_x = dims[0] // 2
            while dx > half_x:
                dx -= dims[0]
            while dx < -half_x:
                dx += dims[0]
        if dims[1] > 0:
            half_y = dims[1] // 2
            while dy > half_y:
                dy -= dims[1]
            while dy < -half_y:
                dy += dims[1]
    dz = a[2] - b[2]
    dist_sq = ((dx << 5) ** 2 + (dy << 5) ** 2 + (dz << 4) ** 2) >> 10
    return dist_sq <= radius * radius


def ai_roam_support_mode_ok(
    roam_mode: int,
    can_stand: bool,
    cand_z: int,
    water_level: int,
    creature_height: int,
) -> bool:
    """Exact 0x00415300 4-mode switch (0x004154EC) stand/water support predicate."""
    if roam_mode == 0:
        return True
    if roam_mode == 1:
        return can_stand
    if roam_mode == 2:
        return (not can_stand) and cand_z >= water_level
    if roam_mode == 3:
        return (not can_stand) and (water_level - creature_height) <= cand_z < water_level
    return False


def ai_totem_hazard_headroom(spell_id: int) -> int:
    """Exact 0x00413067..0x00413094 switch (0x004132B0/0x004132BC): 7 for 65/70/92, 6 for 69/91."""
    if spell_id in (65, 70, 92):
        return 7
    if spell_id in (69, 91):
        return 6
    return 0


def build_effect_circle_spans(radius: int) -> tuple[int, list[tuple[int, int]]]:
    """Exact 0x00484150 midpoint-circle row-span builder returning (min_y, [(min_x, max_x), ...])."""
    r = max(0, radius)
    min_y = -1 - r
    rows: list[list[int]] = [[0x7FFFFFFF, -0x80000000] for _ in range(r - min_y + 1)]

    def plot(px: int, py: int) -> None:
        idx = py - min_y
        if 0 <= idx < len(rows):
            if px > rows[idx][1]:
                rows[idx][1] = px
            if px < rows[idx][0]:
                rows[idx][0] = px

    plot(0, r)
    plot(0, -r)
    plot(r, 0)
    plot(-r, 0)
    if r > 0:
        x, y, d, dx, dy = 0, r, 0, 1, 2 * r - 1
        while x < y:
            x += 1
            d += dx
            dx += 2
            if 2 * d > dy:
                y -= 1
                d -= dy
                dy -= 2
            if x > y:
                break
            plot(x, y)
            plot(-x, y)
            plot(x, -y)
            plot(-x, -y)
            if x < y:
                plot(y, x)
                plot(-y, x)
                plot(y, -x)
                plot(-y, -x)
    return min_y, [(a, b) for a, b in rows]


def door_clamp_count(raw_count: int) -> int:
    """Exact 0x00487667..0x00487698 NumberOfDoors clamp to [0, 500]."""
    if raw_count >= 500:
        return 500
    if raw_count <= 0:
        return 0
    return raw_count


def door_clamp_height(raw_height: int) -> int:
    """Exact 0x00487764..0x004877b5 DoorDef.Height clamp to [0, 10]."""
    if raw_height >= 10:
        return 10
    if raw_height <= 0:
        return 0
    return raw_height


def door_clamp_u16_cap(raw_value: int) -> int:
    """Exact 0x004877ec..0x00487966 clamp to [0, 9999] for OpenAnim/SoundNum/ObjectNum."""
    if raw_value >= 9999:
        return 9999
    if raw_value <= 0:
        return 0
    return raw_value


def door_span_multiplier(tile_a: int, tile_b: int, tile_c: int) -> int:
    """Exact 0x004f36ea..0x004f3711 vertical span multiplier (1, 2, or 4)."""
    if tile_a == tile_b:
        return 1
    if tile_a == tile_c:
        return 2
    return 4


def door_can_open_tile(
    tile_flags: int,
    species_id: int,
    inventory: list[tuple[int, bool]],
    *,
    cheat_override: bool = False,
) -> tuple[bool, int | None]:
    """Exact 0x0050f8de..0x0050fa7a proximity door-open and key-unlock rule.

    inventory entries are (object_id, is_active).
    Returns (can_open, matched_slot_index_or_None).
    """
    is_unlocked_door = bool(tile_flags & 0x0080)
    is_locked_door = bool(tile_flags & 0x0100)
    if not (is_unlocked_door or is_locked_door):
        return (False, None)

    matched_slot: int | None = None
    if is_locked_door and species_id in WIZARD_SPECIES_IDS:
        for idx, (obj_id, is_active) in enumerate(inventory):
            if obj_id in DOOR_KEY_OBJECT_IDS and is_active:
                matched_slot = idx
                break

    if matched_slot is not None:
        return (True, matched_slot)
    if is_unlocked_door or cheat_override:
        return (True, None)
    return (False, None)


def trap_promotion_xp_grants(
    species_id: int,
    current_rank: int,
    promotion_mode: int,
    lord_threshold_xp: int,
    king_threshold_xp: int,
) -> list[int]:
    """Exact 0x0056a7af..0x0056a85f TRAP Promotion XP grant sequence.

    promotion_mode: 0=COMMON, 1=LORD, 2=KING.
    Skips wizard archetypes (0, 0x18, 0x19, 0x1a).
    """
    if promotion_mode == 0 or species_id in WIZARD_SPECIES_IDS:
        return []
    grants: list[int] = []
    rank = current_rank
    if promotion_mode == 1:
        if rank == 0:
            grants.append(lord_threshold_xp + 1)
    elif promotion_mode == 2:
        if rank == 0:
            grants.append(lord_threshold_xp + 1)
            rank = 1
        if rank == 1:
            grants.append(king_threshold_xp + 1)
    return grants


def ai_normalize_factor(value: int, center: float, spread: float, *, invert: bool = False) -> float:
    """Exact 0x0040ea00..0x0040ea74 rational hyperbolic normalization into (-1, 1)."""
    c = int(center)  # _ftol truncation toward zero
    s = int(spread)
    diff = value - c
    denom = s + abs(diff)
    if denom == 0:
        raise ZeroDivisionError("spread + |value - center| == 0")
    x = diff / denom
    return -x if invert else x


def _scale_odds_tanh(val: float, exponent: float) -> float:
    p_pos = math.pow(1.0 + val, exponent)
    p_neg = math.pow(1.0 - val, exponent)
    return (p_pos - p_neg) / (p_pos + p_neg)


def ai_combine_factor(
    signed_slot: int,
    value: int,
    weight: float,
    total_weight: float,
    accumulator: float,
    centers: dict[int, float],
    spreads: dict[int, float],
) -> tuple[float, float]:
    """Exact 0x0040ea00..0x0040eb6e AiCombineFactor (weighted hyperbolic/odds-ratio fusion).

    Returns (new_total_weight, new_accumulator).
    """
    slot = abs(signed_slot)
    norm = ai_normalize_factor(
        value,
        centers[slot],
        spreads[slot],
        invert=(signed_slot < 0),
    )
    new_total = total_weight + weight
    if total_weight == 0.0:
        a_scaled = 0.0
    else:
        a_scaled = _scale_odds_tanh(accumulator, total_weight / new_total)
    x_scaled = _scale_odds_tanh(norm, weight / new_total)
    denom = 1.0 + a_scaled * x_scaled
    if denom <= 0.0:
        new_acc = 0.0
    else:
        new_acc = (a_scaled + x_scaled) / denom
    return (new_total, new_acc)


def ai_bayes_prior_transform(score: float, prior_p: float) -> float:
    """Exact 0x0040ed0e..0x0040ed41 Möbius / Bayes odds-ratio scaling by spell prior p."""
    num = (prior_p + 1.0) * score + (prior_p - 1.0)
    den = (prior_p - 1.0) * score + (prior_p + 1.0)
    return num / den


def ai_score_spell_cast(
    *,
    mana_fp8: int,
    cast_range: int,
    spell_mana_cost: int,
    cast_count: int,
    spell_prior_p: float,
    rng_raw: int,
    total_weight: float,
    score: float,
    centers: dict[int, float],
    spreads: dict[int, float],
) -> float:
    """Exact 0x0040ec70..0x0040ed96 AiScoreSpellCast evaluation."""
    if cast_range > 200:
        return -1.0
    w, acc = ai_combine_factor(
        125, mana_fp8 >> 8, total_weight * 0.1, total_weight, score, centers, spreads
    )
    w, acc = ai_combine_factor(-126, cast_range, w, w, acc, centers, spreads)
    w, acc = ai_combine_factor(
        -127, spell_mana_cost * cast_count, w * (1.0 / 6.0), w, acc, centers, spreads
    )
    acc = ai_bayes_prior_transform(acc, spell_prior_p)
    jitter = (((rng_raw & 0x7FFFFFFF) % 100) - 50) * 0.001
    acc += jitter
    if acc > 1.0:
        acc = 1.0
    elif acc < -1.0:
        acc = -1.0
    return acc


def ai_apply_personality_bias(score: float, preference_pct: int) -> float:
    """Exact 0x0040ee3c..0x0040ee61 wizard personality score scaling."""
    if preference_pct == 100:
        return score
    return (score + 1.0) * preference_pct * 0.01 - 1.0


def _va_to_raw(va: int) -> int | None:
    if TEXT_VA_START <= va < TEXT_VA_START + TEXT_RAW_SIZE:
        return TEXT_RAW_START + (va - TEXT_VA_START)
    if DATA_VA_START <= va < DATA_VA_START + DATA_RAW_SIZE:
        return DATA_RAW_START + (va - DATA_VA_START)
    return None


def _read_cstr(data: bytes, va: int) -> str | None:
    off = _va_to_raw(va)
    if off is None or off >= len(data):
        return None
    end = data.find(b"\x00", off)
    if end == -1:
        return None
    return data[off:end].decode("latin1")


def _extract_ai_loader_entries(data: bytes, text: bytes) -> list[tuple[int, str]]:
    pat = b"\x68\x28\x90\x5d\x00\x68\x40\x74\x5f\x00\xe8"
    pos = 0
    out: list[tuple[int, str]] = []
    while True:
        idx = text.find(pat, pos)
        if idx == -1:
            break
        if idx >= 10 and text[idx - 10] == 0x68 and text[idx - 5] == 0x68:
            a2 = struct.unpack_from("<I", text, idx - 9)[0]
            a1 = struct.unpack_from("<I", text, idx - 4)[0]
            slot1 = (a1 - AI_CENTER_BASE_VA) // 4
            slot2 = (a2 - AI_SPREAD_BASE_VA) // 4
            if slot1 != slot2:
                raise ValueError(f"Mismatched ai.cfg slots {slot1} vs {slot2}")
            key = None
            for back in range(10, 65):
                if idx - back >= 0 and text[idx - back] == 0x68:
                    cand = struct.unpack_from("<I", text, idx - back + 1)[0]
                    if 0x005D8000 <= cand < 0x005D9050:
                        key = _read_cstr(data, cand)
                        break
            if key is not None:
                out.append((slot1, key))
        pos = idx + 1
    return out


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    if not exe_path.is_file():
        return {
            "ok": False,
            "sha256": None,
            "anchors": {},
            "door_table_xrefs": [],
            "door_open_anim_and_sound_write_only": False,
            "ai_loader_slot_count": 0,
            "ai_loader_keys": {},
            "ai_outer_switch_ok": False,
            "errors": [f"Missing {exe_path}"],
        }
    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    errors: list[str] = []
    if sha256 != EXPECTED_CHAOS_EXE_SHA256:
        errors.append(
            f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
        )

    anchors: dict[str, dict[str, Any]] = {}
    for name, va, expected_hex in ANCHOR_SPECS:
        expected = bytes.fromhex(expected_hex)
        raw = TEXT_RAW_START + (va - TEXT_VA_START)
        actual = data[raw : raw + len(expected)]
        ok = actual == expected
        anchors[name] = {
            "va": f"0x{va:08x}",
            "length": len(expected),
            "ok": ok,
        }
        if not ok:
            errors.append(
                f"Anchor {name} at 0x{va:08x} mismatch: got {actual.hex()}, expected {expected_hex}"
            )

    text = data[TEXT_RAW_START : TEXT_RAW_START + TEXT_RAW_SIZE]

    # Exact xref audit of g_doorTablePtr (0x006E1F84).
    door_pat = struct.pack("<I", G_DOOR_TABLE_PTR_VA)
    door_xrefs: list[int] = []
    pos = 0
    while True:
        idx = text.find(door_pat, pos)
        if idx == -1:
            break
        door_xrefs.append(TEXT_VA_START + idx)
        pos = idx + 1
    door_xrefs_ok = tuple(door_xrefs) == EXPECTED_DOOR_TABLE_XREFS
    if not door_xrefs_ok:
        errors.append(
            "g_doorTablePtr xrefs mismatch: "
            f"got {[hex(v) for v in door_xrefs]}, expected {[hex(v) for v in EXPECTED_DOOR_TABLE_XREFS]}"
        )

    # Extract all 130 ai.cfg loader slots when .data is present.
    ai_entries: list[tuple[int, str]] = []
    if len(data) >= DATA_RAW_START + DATA_RAW_SIZE:
        try:
            ai_entries = _extract_ai_loader_entries(data, text)
        except ValueError as exc:
            errors.append(str(exc))
    if len(ai_entries) != AI_EXPECTED_SLOT_COUNT:
        errors.append(
            f"ai.cfg loader entry count mismatch: got {len(ai_entries)}, expected {AI_EXPECTED_SLOT_COUNT}"
        )
    else:
        slots = sorted(s for s, _ in ai_entries)
        if slots != list(range(1, AI_EXPECTED_SLOT_COUNT + 1)):
            errors.append(f"ai.cfg loader slots not contiguous 1..{AI_EXPECTED_SLOT_COUNT}")

    # Verify outer switch table size & case count at 0x0040DFE4 (slots 1..124).
    sw_raw = TEXT_RAW_START + (AI_OUTER_SWITCH_VA - TEXT_VA_START)
    sw_bytes = data[sw_raw : sw_raw + AI_OUTER_SWITCH_LEN]
    sw_ok = len(sw_bytes) == AI_OUTER_SWITCH_LEN and set(sw_bytes) == {0, 1, 2, 3, 4, 5}
    if not sw_ok:
        errors.append(f"AiComputeFactors outer switch table at 0x{AI_OUTER_SWITCH_VA:08x} invalid")

    return {
        "ok": len(errors) == 0,
        "sha256": sha256,
        "anchors": anchors,
        "door_table_xrefs": [f"0x{v:08x}" for v in door_xrefs],
        "door_open_anim_and_sound_write_only": door_xrefs_ok,
        "ai_loader_slot_count": len(ai_entries),
        "ai_loader_keys": {slot: key for slot, key in ai_entries},
        "ai_outer_switch_ok": sw_ok,
        "errors": errors,
    }


def _load_decode_cfg_module() -> Any:
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def verify_installed_configs(media_root: Path, exe_ai_keys: dict[int, str]) -> dict[str, Any]:
    errors: list[str] = []

    # 1. Verify plain CFG/doors.cfg
    doors_cfg_path = media_root / "CFG" / "doors.cfg"
    door_sections: dict[str, dict[str, str]] = {}
    if not doors_cfg_path.is_file():
        errors.append(f"Missing {doors_cfg_path}")
    else:
        section = ""
        for raw_line in doors_cfg_path.read_text(encoding="latin1").splitlines():
            line = raw_line.split(";", 1)[0].strip()
            if not line:
                continue
            if line.startswith("[") and line.endswith("]"):
                section = line[1:-1].strip()
                door_sections.setdefault(section, {})
            elif "=" in line and section:
                k, _, v = line.partition("=")
                door_sections[section][k.strip()] = v.strip()

        num_doors = int(door_sections.get("HEADER", {}).get("NumberOfDoors", "-1"))
        if num_doors != 4:
            errors.append(f"doors.cfg NumberOfDoors mismatch: got {num_doors}, expected 4")
        for idx in range(4):
            sec = door_sections.get(f"DOOR_{idx}", {})
            if "OpenAnims" not in sec or "OpenAnim" in sec:
                errors.append(f"doors.cfg [DOOR_{idx}] unexpected OpenAnim(s) key layout: {sec}")
            if sec.get("ObjectNum") != "NONE":
                errors.append(f"doors.cfg [DOOR_{idx}] expected ObjectNum=NONE, got {sec.get('ObjectNum')!r}")

    # 2. Verify encrypted CFG/Encrypted/ai.cfg
    ai_cfg_path = media_root / "CFG" / "Encrypted" / "ai.cfg"
    ai_cfg_keys: dict[str, str] = {}
    ai_populated_curves: dict[str, tuple[float, float]] = {}
    if not ai_cfg_path.is_file():
        errors.append(f"Missing {ai_cfg_path}")
    else:
        dec_mod = _load_decode_cfg_module()
        _, raw_ai = dec_mod.decode(ai_cfg_path.read_bytes())
        for raw_line in raw_ai.decode("latin1").splitlines():
            line = raw_line.strip()
            if not line or line.startswith(";") or line.startswith("["):
                continue
            if "=" in line:
                k, _, v = line.partition("=")
                key = k.strip()
                val = v.strip()
                ai_cfg_keys[key] = val
                if val:
                    parts = [p.strip() for p in val.split(",")]
                    if len(parts) == 2:
                        ai_populated_curves[key] = (float(parts[0]), float(parts[1]))

        if len(ai_cfg_keys) != AI_EXPECTED_SLOT_COUNT:
            errors.append(
                f"ai.cfg key count mismatch: got {len(ai_cfg_keys)}, expected {AI_EXPECTED_SLOT_COUNT}"
            )
        if len(ai_populated_curves) != 58:
            errors.append(
                f"ai.cfg populated curve count mismatch: got {len(ai_populated_curves)}, expected 58"
            )
        if exe_ai_keys:
            exe_set = set(exe_ai_keys.values())
            cfg_set = set(ai_cfg_keys.keys())
            exe_only = exe_set - cfg_set
            cfg_only = cfg_set - exe_set
            if exe_only != AI_EXPECTED_CFG_MISMATCH_EXE_ONLY:
                errors.append(f"Unexpected exe-only ai.cfg keys: {sorted(exe_only)}")
            if cfg_only != AI_EXPECTED_CFG_MISMATCH_FILE_ONLY:
                errors.append(f"Unexpected file-only ai.cfg keys: {sorted(cfg_only)}")

    return {
        "ok": len(errors) == 0,
        "doors_count": len([k for k in door_sections if k.startswith("DOOR_")]),
        "doors_open_anim_key_mismatch_confirmed": all(
            "OpenAnims" in door_sections.get(f"DOOR_{i}", {})
            and "OpenAnim" not in door_sections.get(f"DOOR_{i}", {})
            for i in range(4)
        ),
        "ai_cfg_key_count": len(ai_cfg_keys),
        "ai_cfg_populated_count": len(ai_populated_curves),
        "ai_cfg_empty_count": len(ai_cfg_keys) - len(ai_populated_curves),
        "ai_cfg_sc_curves": {
            k: ai_populated_curves[k]
            for k in (
                "SC_MANA_REMAINING",
                "SC_MANA_DELAY",
                "SC_SPELL_COST",
                "SC_RANGE_USED",
                "SC_DHEALTH",
                "SC_CHANCE",
            )
            if k in ai_populated_curves
        },
        "errors": errors,
    }


def run_verification(media_root: Path) -> dict[str, Any]:
    binary = verify_pe32_binary(media_root / "Chaos.exe")
    configs = verify_installed_configs(media_root, binary.get("ai_loader_keys", {}))
    binary_summary = {k: v for k, v in binary.items() if k != "ai_loader_keys"}
    return {
        "ok": binary["ok"] and configs["ok"],
        "media_root": str(media_root),
        "binary": binary_summary,
        "configs": configs,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Prepared game directory containing Chaos.exe, CFG/doors.cfg, and CFG/Encrypted/ai.cfg",
    )
    parser.add_argument(
        "--json",
        "--stdout-json",
        dest="json",
        action="store_true",
        help="Emit machine-readable JSON report",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero on any verification failure (default behavior)",
    )
    args = parser.parse_args(argv)

    report = run_verification(args.media)
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    else:
        status = "PASS" if report["ok"] else "FAIL"
        print(
            f"[{status}] PE32 doors/traps/ai.cfg verification against {report['media_root']} "
            f"(anchors={sum(1 for a in report['binary']['anchors'].values() if a['ok'])}/{len(report['binary']['anchors'])}, "
            f"ai_slots={report['binary']['ai_loader_slot_count']}, "
            f"ai_populated={report['configs']['ai_cfg_populated_count']}/130)"
        )
        for err in report["binary"]["errors"] + report["configs"]["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
