#!/usr/bin/env python3
"""Verify static PE32 recovery of all remaining special, hazard, totem, equipment & debuff spell handlers."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

DISPATCH_INDEX_VA = 0x0048EAD0  # 103-byte index table for spell IDs 0..102
DISPATCH_TABLE_VA = 0x0048EA2C  # 32-bit handler VA table
DISPATCH_SPELL_COUNT = 103
EXPECTED_UNIQUE_HANDLER_COUNT = 41

# All 24 remaining unique handler VAs (completing 41/41 with tools/verify-pe32-spell-effects.py)
EXPECTED_REMAINING_HANDLERS: dict[int, int] = {
    33: 0x0048D92F,   # Gooey Blob
    34: 0x0048E014,   # Meteor Shower
    35: 0x0048E49B,   # Tangle Vine
    38: 0x0048D198,   # Bury
    44: 0x0048B722,   # Earthbind
    46: 0x0048C49A,   # Gorgon Stare
    50: 0x0048D033,   # Lure
    52: 0x0048C67F,   # Raise Dead
    54: 0x0048BE83,   # Subversion
    58: 0x0048DB4C,   # Fire
    65: 0x0048D85B,   # Pestilence (shared totem/aura)
    68: 0x0048E986,   # Sloth
    69: 0x0048D85B,   # Totem of Life (shared totem/aura)
    70: 0x0048D85B,   # Guardian (shared totem/aura)
    75: 0x0048E8F3,   # Tornado
    76: 0x0048E5FF,   # Terror
    77: 0x0048D679,   # Magic Mist
    78: 0x0048E3E9,   # Scythian Bow
    79: 0x0048E2F3,   # Lucifers Farewell
    80: 0x0048BCD6,   # Levitate
    81: 0x0048D49E,   # Judgement
    83: 0x0048E25F,   # Excalibur
    84: 0x0048E37D,   # Ornithopter
    86: 0x0048CBA9,   # Illusion
    91: 0x0048D85B,   # Totem of Fear (shared totem/aura)
    92: 0x0048D85B,   # Lorelei (shared totem/aura)
    97: 0x0048E5CA,   # Hypnotic Gaze
    101: 0x0048E5CA,  # Unused (shares Hypnotic Gaze handler)
    102: 0x0048B3EE,  # Unused projectile/debuff handler
}

# Complete 41 unique handler VAs across spell IDs 0..102
EXPECTED_ALL_41_UNIQUE_HANDLERS: set[int] = {
    0x0048B191, 0x0048B1F0, 0x0048B306, 0x0048B38D, 0x0048B3EE,
    0x0048B449, 0x0048B4EE, 0x0048B532, 0x0048B697, 0x0048B722,
    0x0048B8C6, 0x0048BCD6, 0x0048BE83, 0x0048C3F3, 0x0048C49A,
    0x0048C4B1, 0x0048C5EA, 0x0048C67F, 0x0048CBA9, 0x0048D033,
    0x0048D198, 0x0048D49E, 0x0048D679, 0x0048D767, 0x0048D85B,
    0x0048D92F, 0x0048DB4C, 0x0048DC89, 0x0048DD6F, 0x0048DDE1,
    0x0048E014, 0x0048E25F, 0x0048E2F3, 0x0048E37D, 0x0048E3E9,
    0x0048E49B, 0x0048E5CA, 0x0048E5FF, 0x0048E8F3, 0x0048E986,
    0x0048EA10,
}

WIZARD_SPECIES_IDS: frozenset[int] = frozenset({0, 24, 25, 26})

RAISE_DEAD_SPECIES_BY_MOD3: dict[int, int] = {
    0: 11,  # Skeleton (0x0b)
    1: 14,  # Zombie (0x0e)
    2: 13,  # Wraith (0x0d)
}

WIZARD_EQUIP_MODE_BY_SPELL: dict[int, int] = {
    83: 1,  # Excalibur
    78: 2,  # Scythian Bow
    84: 3,  # Ornithopter
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("spell102_projectile", 0x0048B3EE, "8b45483bc67508a10b336c0050eb5a3b055cef6d00732869c04b0e00"),
    ("earthbind_mr_div", 0x0048B869, "8b8d98010000a1b58f6b0033d2f7b18400000050e85e570900"),
    ("levitate_apply", 0x0048BD56, "8b811001000085c00f854c0e00008b81a000000085c00f853e0e00008b81e400000085c00f84300e0000e8abed0700"),
    ("subversion_wizard_guard", 0x0048BFF3, "8b8d980100008b81ac0000008b0085c00f841402000083f8180f840b02000083f8190f840202000083f81a0f84f9010000"),
    ("gorgon_stare_state43", 0x0048C49A, "3975480f840d0700006a438bcde804860000e95f250000"),
    ("raise_dead_mod3_roll", 0x0048C774, "e8871a0c0025ffffff7fb90300000099f7f9a1301f6e0085c08bf2741468fd0b00006838015e00b9787d6500e86b"),
    ("illusion_spawn_flag1", 0x0048CD18, "8bcd8b82a800000050e86a27000085c00f8482feffff8b8598010000538bcd8b80a800000050e84d290000"),
    ("lure_duration_hostility", 0x0048D0B9, "8b0d9ba06b0089b0880700008988800700008b45443bc674"),
    ("bury_mr_check_and_call", 0x0048D35C, "8b4d4c8bb8840000008b75608d04898d04c0c1e00403c18b88d5136b0085c975148b88d9136b0085c9750a8b88dd"),
    ("judgement_damage_as_resist_num", 0x0048D4EC, "8b4d4c8bb8840000008d04898d04c0c1e00403c18b88d5136b008bb0c5136b0085c975148b88"),
    ("magic_mist_apply", 0x0048D6B1, "a1a6ec6b00508b048d42b96c005603c251528b15c0496a008d0c408d0c4ae8dc690a00"),
    ("totem_shared_dispatch", 0x0048D894, "83f9210f85cc0b000083f846750c8bcde827360000e96211000083f8458bcd750ae8163a0000e951110000e8dc2f0000e947110000"),
    ("gooey_blob_terrain_check", 0x0048D9B4, "8b45108b4d0c8b550848505152b990546c00e8d53400008b8d94010000668339000f85"),
    ("fire_species_vuln_dmg", 0x0048DBD5, "8b95120200008d8d16020000518b8d9801000052e84224fbff8d0cc08d0c888d14898b8d980100008b84d02d656a0050e8566c0800"),
    ("meteor_shower_chance", 0x0048E014, "6a006a64b9c81a6e00e81e0b00008bf0a1301f6e0085c074"),
    ("excalibur_equip_mode1", 0x0048E2A1, "8b8d980100006a0053e8511c090085c075138bcd"),
    ("lucifers_farewell_arm", 0x0048E34C, "8b8d98010000e80945000085c00f85b10600008b8d98010000e826230900e9a1060000"),
    ("ornithopter_equip_mode3", 0x0048E3BF, "8b8d980100006a006a03e8321b090085c00f85b7eaffff"),
    ("scythian_bow_equip_mode2", 0x0048E441, "6a348bcd898512020000e8606600008b8d98010000556a02e8a21a090085c07513"),
    ("tangle_vine_init_state38", 0x0048E588, "8b0d7c766b006a38894d508bcd897558e8136500008b55108b45"),
    ("hypnotic_gaze_target_call", 0x0048E5CA, "3975480f843d0400008b45443bc60f843204000050b958ef6d00e8c78a00008985980100008b5548528bc8e8c6730800"),
    ("terror_br_resist_check", 0x0048E696, "8bcee89319fbff8d0cc08d0c888d14898b84d045656a00508b454c8d0c808d0cc9c1e1048b940174126b008bcd52e86705000085c00f84e6010000"),
    ("tornado_vortex_step", 0x0048E8F3, "8b452883f807742883f80674238b45588b8dd60100003bc18bcd7d0ae82c420000e9f7000000e8c2440000e9ed000000"),
    ("sloth_spawn_state4b", 0x0048E9CD, "c74424484400000089542450e8d2e3000085c0741c8b4d008d542428894c245c526a548bc8899c241c010000e8225500006a4b8bcde8a9600000eb078bcd"),
    ("check_resist_hyperbolic_helper", 0x0048EC30, "8b494c8d04898d04c0c1e00403c18b88d5136b0085c9751c8b88d9136b0085c975128b88dd136b0085c97508b801000000c20800"),
    ("check_resist_hyperbolic_div", 0x0048EC9B, "8b4424088b54240c8d0c108d048033d28d0480c1e002f7f13bf05e1bc0f7d8c20800"),
    ("equip_wizard_mode_helper", 0x0051FF00, "558b6c24085683fd03578bf175158b86ac00000033ff39783c740a5f5e33c05dc2080033ff8b86cd0700003bc575085f"),
    ("lucifers_arm_helper", 0x00520690, "8b81e400000089818c0700008b1548f26b00a130486c0003d08d8194070000899190070000833800"),
    # Group A effect state-machine sub-handlers (500-999 B band)
    ("fire_spread_0x48a540", 0x0048A540, "81ec08010000535556578bf9897c24188b57108b4f088b5f0c85c98d"),
    ("fire_spread_flammability_roll", 0x0048A608, "668b068d0c808d14c9d1e22bd0a10c6665003bbc90a00000007347b998946800"),
    ("gooey_blob_2x2_wrap_0x48ad20", 0x0048AD20, "81ec200100005355568bd957b93f00000033c08d7c2434f3ab8b4b08"),
    ("raise_dead_graveyard_sink_0x492090", 0x00492090, "518b44240853565785c08bf1c744240c000000000f84070200008b86"),
    ("raise_dead_graveyard_tile466_repl", 0x0049231F, "8b150c6665008b8e940100008b82ac88020050e8d99305008bb69001"),
    ("ground_snap_25cell_0x493530", 0x00493530, "83ec145355568bd957895c241ce87e6bffffb8c0ff5d00894424188b"),
    ("judgement_area_zap_0x493a20", 0x00493A20, "a158ef6d0055568bf1c70560ef6d0000000000a364ef6d008b861202"),
    ("judgement_wandering_lookup", 0x00493A44, "837e540475316880015e00b9803a6400e8a72efdff85c074"),
    # Group 2 spell & hazard mechanics (250-499 B band)
    ("sloth_cone_entry_0x52a150", 0x0052A150, "53558b6c240c8b5c2410568bf1578b7c241c8b46083bc5750e395e0c7509397e"),
    ("sloth_cone_60deg_and_status77c", 0x0052A295, "0fafc10fafddc1e0023bc37c64a14dd36b0033ff3bc77e348b8e7c0700008986"),
    ("fire_place_drop_entry_0x48a770", 0x0048A770, "558b159c546c00568bf1bd010000008b4e108d41013bc272055e33c05dc38b86"),
    ("fire_place_burntime_water_check", 0x0048A893, "8b86900100008b88c400000085c90f86910000008b4e108b15805c6c003bca0f"),
    ("tangle_vine_split_0x492360", 0x00492360, "51578bf98b0d5cef6d008b47443bc10f83cb00000069c04b0e0000030558ef6d"),
    ("tangle_vine_spread_dir_0x492890", 0x00492890, "81ec0c010000538bd955568b430857508d4c2414e8a7bdf7ff894424108b430c"),
    ("scythian_bow_fire_arrow_0x4919d0", 0x004919D0, "81ecfc0000005355568bf157b93f00000033c08d7c2410f3ab83c8ffb9989468"),
    ("scythian_bow_scan_target_0x491b30", 0x00491B30, "81ec0c01000053558be9568b0d5cef6d0083ceff8b454433db3bc1578974241c"),
    ("entangle_behavior6_entry_0x50cf30", 0x0050CF30, "8b81a80000005683f81b7507e8efdbffff5ec383b9f0050000080f84ff000000"),
    ("ground_drop_surface_0x48a0c0", 0x0048A0C0, "5355568bf18b0da0546c00578bbe940100008b5e1066833f00751a85db7e168d"),
    # Group 1 spells & world effects (100-249 B band)
    ("tornado_airborne_0x521580", 0x00521580, "83b9a80000001b7505e9a295feff83b9f0050000080f84d20000008b81640600"),
    ("tornado_airborne_target_dec_0x521601", 0x00521601, "8991640600008bb0680600004e89b068060000794f6a0f899068060000e80d94"),
    ("counter_effect_1a_0x493e20", 0x00493E20, "568bb19401000033c057668b068d14808d14d2d1e22bd0a10c6665008d049089"),
    ("counter_effect_1a_sub90_0x493ee6", 0x00493EE6, "8b158dde6b008bb8d20100008b48242bfa89b8d20100006a008b91380400008b"),
    ("wobj_falling_3d_0x543f30", 0x00543F30, "81ecfc000000568bf157b998946800e86c8ef5ff8bd0b93f00000033c08d7c24"),
    ("wobj_falling_3d_spawn_0x543fd8", 0x00543FD8, "8b462a894c2444894424288b466e8d4c2408894424408b4676516a3d8bcac744"),
    ("vertical_sway_0x493010", 0x00493010, "568bb1ea010000468bc689b1ea01000083f8077e0ac781ea010000000000008b"),
    ("vertical_sway_tables_0x493072", 0x00493072, "2bd38b99ea0100008b1495d4fe5d000faf149dfcfe5d00015014eb1a2bd38b99"),
    ("step_up_z_cell_0x4937c0", 0x004937C0, "53568bf18b0d9c546c008b4610403bc10f83d70000008b8e94010000518bcee8"),
    ("link_to_map_cell_0x4882b0", 0x004882B0, "538b5c2408f6430b407567668b4302663dffff7511668b01668163087fff6689"),
]

VERTICAL_SWAY_AMPLITUDES: tuple[int, ...] = (-1, 3, 4, 5, 6, 7, 8, 9, 10, 12)
VERTICAL_SWAY_PHASE_SIGNS: tuple[int, ...] = (-1, -1, 1, 1, 1, 1, -1, -1)
LIGHTNING_GOOEY_COUNTER_DAMAGE: int = 90  # [0x006bde8d] = SPELL[72].Damage

COMPASS_DIR8_OFFSETS: tuple[tuple[int, int], ...] = (
    (0, -1), (1, -1), (1, 0), (1, 1),
    (0, 1), (-1, 1), (-1, 0), (-1, -1),
)

FIRE_SPREAD_CARDINAL_OFFSETS: tuple[tuple[int, int], ...] = (
    (0, -1),
    (1, 0),
    (0, 1),
    (-1, 0),
)

GOOEY_BLOB_2X2_SIBLING_OFFSETS: tuple[tuple[int, int], ...] = (
    (1, 0),
    (0, 1),
    (1, 1),
)

SPIRAL_5X5_OFFSETS: tuple[tuple[int, int], ...] = (
    (0, 0), (0, -1), (1, -1), (1, 0), (1, 1),
    (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -2),
    (1, -2), (2, -2), (2, -1), (2, 0), (2, 1),
    (2, 2), (1, 2), (0, 2), (-1, 2), (-2, 2),
    (-2, 1), (-2, 0), (-2, -1), (-2, -2), (-1, -2),
)


def hyperbolic_resist_chance_pct(strength: int, resist: int) -> int:
    """Exact 0x0048ec9b..0x0048ecb3 hyperbolic success percentage (100 * S) // (S + R)."""
    denom = strength + resist
    if denom <= 0:
        return 0
    return (100 * strength) // denom


def check_resist_passes(
    strength: int,
    resist: int,
    roll_0_to_99: int,
    *,
    do_mr: bool = False,
    do_it: bool = False,
    do_br: bool = False,
) -> bool:
    """Exact 0x0048ec30 Spell::CheckResist semantics."""
    if not (do_mr or do_it or do_br):
        return True
    return roll_0_to_99 < hyperbolic_resist_chance_pct(strength, resist)


def earthbind_duration_frames(target_magic_resist: int, spell_duration: int = 12000) -> int:
    """Exact 0x0048b86f..0x0048b87d Earthbind duration = Duration // target.magicResist."""
    if target_magic_resist <= 0:
        raise ValueError("target_magic_resist must be positive")
    return spell_duration // target_magic_resist


def raise_dead_species_for_roll(roll_mod_3: int) -> int:
    """Exact 0x0048c774..0x0048c8dc uniform mod-3 undead species roll (11/14/13)."""
    return RAISE_DEAD_SPECIES_BY_MOD3[roll_mod_3 % 3]


def raise_dead_failure_refund_fp8(mana_cost: int = 25) -> int:
    """Exact 0x0048c725..0x0048c736 failed-cast refund in 24.8 fixed-point mana."""
    return mana_cost << 8


def judgement_resist_chance_pct(target_magic_resist: int, spell_damage: int = 75) -> int:
    """Exact 0x0048d506..0x0048d568 Judgement quirk: uses Damage (75) as numerator S."""
    return hyperbolic_resist_chance_pct(spell_damage, target_magic_resist)


def is_wizard_species(species_id: int) -> bool:
    """Exact 0x0048bff3..0x0048c01e and 0x0048d578..0x0048d59d wizard exclusion check."""
    return species_id in WIZARD_SPECIES_IDS


def meteor_shower_spawns(roll_0_to_99: int, spell_strength: int = 15) -> bool:
    """Exact 0x0048e014..0x0048e054 Meteor Shower per-tick spawn roll."""
    return roll_0_to_99 < spell_strength


def wizard_equipment_mode_for_spell(spell_id: int) -> int:
    """Map equipment spell ID to 0x0051ff00 mode (1=Excalibur, 2=Scythian Bow, 3=Ornithopter)."""
    if spell_id not in WIZARD_EQUIP_MODE_BY_SPELL:
        raise ValueError(f"Unsupported equipment spell ID: {spell_id}")
    return WIZARD_EQUIP_MODE_BY_SPELL[spell_id]


def can_apply_wizard_equipment(
    mode: int,
    current_mode: int,
    *,
    target_is_flying_species: bool = False,
) -> bool:
    """Exact 0x0051ff06..0x0051ff34 guards in Creature::EquipWizardMode."""
    if mode == 3 and target_is_flying_species:
        return False
    if current_mode == mode:
        return False
    return True


def lucifers_farewell_expiry_tick(current_tick: int, spell_duration: int = 1) -> int:
    """Exact 0x0052069c..0x005206af Lucifer's Farewell arming expiration tick."""
    return current_tick + spell_duration


def totem_tick_handler_kind(spell_id: int) -> str:
    """Exact 0x0048d894..0x0048d8c4 state-0x21 shared totem/aura dispatch."""
    if spell_id == 70:
        return "guardian_0x00490ed0"
    if spell_id == 69:
        return "totem_of_life_0x004912d0"
    if spell_id in (65, 91, 92):
        return "aura_debuff_0x004908a0"
    raise ValueError(f"Spell ID {spell_id} does not use shared totem handler 0x0048d85b")


def fire_spread_passes(raw_prng: int, tile_flammability: int) -> bool:
    """Exact 0x0048a600..0x0048a623 flammability roll: ((prng & 0x7fffffff) % 99 + 1) < TileDef+0xa0."""
    return ((raw_prng & 0x7FFFFFFF) % 99 + 1) < tile_flammability


def graveyard_column_sink_base_z(start_z: int, grave_depth: int) -> int:
    """Exact 0x004921f8..0x00492203 graveyard sink base layer = start_z + 1 - grave_depth."""
    return start_z + 1 - grave_depth


def resolve_judgement_owner_army(owner_army: int, flag_54: int, wandering_army_id: int) -> int:
    """Exact 0x00493a38..0x00493a75 Judgement 'Wandering' army fallback when owner==-1 && flag54==4."""
    if owner_army == -1 and flag_54 == 4 and wandering_army_id >= 0:
        return wandering_army_id
    return owner_army


def judgement_bolt_origin_subcell(tile_x: int, tile_y: int, tile_z: int, map_z: int) -> tuple[int, int, int]:
    """Exact 0x00493b84..0x00493bb6 sky bolt origin (x*32+16, y*32+16, min((z+4)*16, map_z*16))."""
    return (tile_x * 32 + 16, tile_y * 32 + 16, min((tile_z + 4) * 16, max(0, map_z * 16)))


def sloth_cone_hits(
    origin: tuple[int, int, int],
    direction: tuple[int, int, int],
    target: tuple[int, int, int],
    range_fine: int = 300,
) -> bool:
    """Exact 0x0052a150 60-degree 3D forward cone test in fine units (x<<5, y<<5, z<<4)."""
    if target == origin or range_fine <= 0:
        return False
    vx = (target[0] - origin[0]) * 32
    vy = (target[1] - origin[1]) * 32
    vz = (target[2] - origin[2]) * 16
    v_sq = vx * vx + vy * vy + vz * vz
    if int(v_sq ** 0.5) >= range_fine:
        return False
    dx = direction[0] * 32
    dy = direction[1] * 32
    dz = direction[2] * 16
    d_sq = dx * dx + dy * dy + dz * dz
    if d_sq <= 0:
        return False
    dot = vx * dx + vy * dy + vz * dz
    return dot >= 0 and (dot * dot) * 4 >= v_sq * d_sq


def fire_placement_valid(
    z: int,
    map_z: int,
    cell_flags: int,
    burn_time: int,
    water_level: int,
    flags_b0: int,
    above_tile_id: int,
    above_flags_b0: int,
) -> bool:
    """Exact 0x0048a770 post-drop Fire placement validation gates."""
    if z < 0 or z + 1 >= map_z:
        return False
    if (cell_flags & 0x30) != 0:
        return False
    if burn_time <= 0 or z < water_level:
        return False
    if (flags_b0 & 0x20) != 0 and above_tile_id != 0 and (above_flags_b0 & 0x20) != 0:
        return False
    return True


def tangle_vine_perpendicular_dirs(facing_dir: int) -> tuple[int, int]:
    """Exact 0x004923c5..0x00492436 perpendicular wall branch directions."""
    f = facing_dir & 7
    return ((f + 6) & 7, (f + 2) & 7)


def scythian_bow_score(tile_dist: int, hp: int, species_id: int, raw_prng: int) -> int:
    """Exact 0x00491eff..0x00491f76 Scythian Bow target priority score."""
    score = max(0, (35 - tile_dist) * 20 - hp)
    if species_id in WIZARD_SPECIES_IDS:
        score += 100
    score += (raw_prng & 0x7FFFFFFF) % 50
    return score


def scythian_bow_ballistic_arc(fine_dist: int, range_tiles: int = 9) -> bool:
    """Exact 0x00491cdd half-range ballistic arc toggle (fine_dist < (range_tiles << 5) >> 1)."""
    return fine_dist < ((range_tiles << 5) >> 1)


def entangle_behavior6_eligible(
    species_id: int,
    prev_behavior: int,
    mode: int,
    has_levitate_visual: bool,
    species_can_fly: bool,
    wizard_equip_mode: int,
) -> bool:
    """Exact 0x0050cf30 eligibility gates (includes wizards; excludes 27/22/prev8/mode!=0/unwinged levitate)."""
    if species_id in (27, 22) or prev_behavior == 8 or mode != 0:
        return False
    if has_levitate_visual and not species_can_fly and wizard_equip_mode != 3:
        return False
    return True


def ground_drop_fine_z(landed_z: int, class_94: int) -> int:
    """Exact 0x0048a1c1..0x0048a1de surface fineZ = z*16 + (class_94 if class_94 != 0x10 else 0)."""
    return landed_z * 16 + (class_94 if class_94 != 0x10 else 0)


def tornado_airborne_eligible(species_id: int, prev_behavior: int) -> str:
    """Exact 0x00521580 entry guard: species 27 -> 'hermes_reset', prev_behavior==8 -> 'skip', else 'enter_15'."""
    if species_id == 27:
        return "hermes_reset"
    if prev_behavior == 8:
        return "skip"
    return "enter_15"


def counter_effect_1a_target_z(origin_z: int, tile_id: int, class_94: int, map_z: int) -> int | None:
    """Exact 0x00493e45..0x00493e8c Z-cell selection (z+1 above non-air full block class94==0x10)."""
    z = origin_z + 1 if (class_94 == 0x10 and tile_id != 0) else origin_z
    if z < 0 or z >= map_z:
        return None
    return z


def world_object_falling_subcell(x: int, y: int, z: int) -> tuple[int, int, int]:
    """Exact 0x00543f96..0x00543fd4 EffectType 0x3d spawn subcell (x*32+16, y*32+16, z*16)."""
    return (x * 32 + 16, y * 32 + 16, z * 16)


def vertical_sway_delta(dz: int, current_phase: int) -> tuple[int, int]:
    """Exact 0x00493010: returns (next_phase, amp[dz] * sign[next_phase])."""
    next_phase = current_phase + 1
    if next_phase > 7:
        next_phase = 0
    return (next_phase, VERTICAL_SWAY_AMPLITUDES[dz] * VERTICAL_SWAY_PHASE_SIGNS[next_phase])


def step_up_one_z_subz(z: int, map_z: int) -> int | None:
    """Exact 0x004937c0: if z + 1 < map_z, returns (z + 1) * 16, else None."""
    if z < 0 or z + 1 >= map_z:
        return None
    return (z + 1) * 16


def link_effect_clears_cell8_bit80(cell_flags_a: int, cell_links_8: int) -> tuple[bool, int]:
    """Exact 0x004882b0: rejects (flags_a & 0x4000) != 0, else clears links_8 bit 0x80."""
    if (cell_flags_a & 0x4000) != 0:
        return (False, cell_links_8)
    return (True, cell_links_8 & ~0x80)


def _load_decode_cfg():
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def _parse_ini_sections(text: str) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    current = ""
    for raw_line in text.splitlines():
        line = raw_line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1].strip()
            sections.setdefault(current, {})
            continue
        if "=" in line:
            key, val = line.split("=", 1)
            sections.setdefault(current, {})[key.strip()] = val.strip()
    return sections


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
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
        raw_off = TEXT_RAW_START + (va - TEXT_VA_START)
        actual = data[raw_off : raw_off + len(expected)]
        ok = actual == expected
        anchors[name] = {"va": f"0x{va:08x}", "length": len(expected), "ok": ok}
        if not ok:
            errors.append(
                f"anchor {name} at 0x{va:08x} mismatch: got {actual.hex()}, expected {expected_hex}"
            )

    idx_off = TEXT_RAW_START + (DISPATCH_INDEX_VA - TEXT_VA_START)
    tbl_off = TEXT_RAW_START + (DISPATCH_TABLE_VA - TEXT_VA_START)
    dispatch_map: dict[int, int] = {}
    for sid in range(DISPATCH_SPELL_COUNT):
        slot = data[idx_off + sid]
        va = struct.unpack_from("<I", data, tbl_off + slot * 4)[0]
        dispatch_map[sid] = va

    dispatch_mismatches: list[str] = []
    for sid, expected_va in EXPECTED_REMAINING_HANDLERS.items():
        actual_va = dispatch_map.get(sid)
        if actual_va != expected_va:
            dispatch_mismatches.append(
                f"SPELL_{sid}: got 0x{actual_va:08x}, expected 0x{expected_va:08x}"
            )
    if dispatch_mismatches:
        errors.append(f"remaining dispatch mismatches: {dispatch_mismatches}")

    actual_unique = set(dispatch_map.values())
    if actual_unique != EXPECTED_ALL_41_UNIQUE_HANDLERS:
        missing = sorted(EXPECTED_ALL_41_UNIQUE_HANDLERS - actual_unique)
        extra = sorted(actual_unique - EXPECTED_ALL_41_UNIQUE_HANDLERS)
        errors.append(
            f"41-handler complete set mismatch: missing={[hex(v) for v in missing]}, extra={[hex(v) for v in extra]}"
        )

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "remaining_dispatch_verified_count": len(EXPECTED_REMAINING_HANDLERS) - len(dispatch_mismatches),
        "remaining_dispatch_expected_count": len(EXPECTED_REMAINING_HANDLERS),
        "unique_handler_count": len(actual_unique),
        "expected_unique_handler_count": EXPECTED_UNIQUE_HANDLER_COUNT,
    }


def verify_installed_configs(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    dec = _load_decode_cfg()
    _, plain = dec.decode((media_root / "CFG/Encrypted/spells.cfg").read_bytes())
    spells = _parse_ini_sections(plain.decode("latin1"))

    # (spell_id, label, field_expectations)
    checks: list[tuple[int, str, dict[str, str]]] = [
        (33, "Gooey Blob", {"ManaCost": "22", "Damage": "4", "Duration": "440", "SpellStrength": "60"}),
        (34, "Meteor Shower", {"ManaCost": "40", "Damage": "80", "Duration": "250", "SpellStrength": "15"}),
        (35, "Tangle Vine", {"ManaCost": "10", "Damage": "5", "Duration": "1200", "SpellStrength": "5"}),
        (38, "Bury", {"ManaCost": "22", "Damage": "35", "Duration": "3", "DoMRCheck": "TRUE"}),
        (44, "Earthbind", {"ManaCost": "10", "Duration": "12000", "SpellStrength": "60", "DoMRCheck": "TRUE"}),
        (46, "Gorgon Stare", {"ManaCost": "15", "Damage": "80", "Duration": "5000", "DoMRCheck": "TRUE"}),
        (50, "Lure", {"ManaCost": "25", "Duration": "200", "SpellStrength": "8", "DoMRCheck": "FALSE"}),
        (52, "Raise Dead", {"ManaCost": "25", "SpellStrength": "15", "Data1": "75"}),
        (54, "Subversion", {"ManaCost": "30", "SpellStrength": "8", "DoMRCheck": "TRUE"}),
        (58, "Fire", {"ManaCost": "20", "Damage": "10", "SpellStrength": "25", "Radius": "MEDIUM"}),
        (65, "Pestilence", {"ManaCost": "30", "Damage": "10", "Duration": "6", "SpellStrength": "15"}),
        (68, "Sloth", {"ManaCost": "15", "Duration": "500", "SpellStrength": "300"}),
        (69, "Totem of Life", {"ManaCost": "90", "Damage": "12", "Duration": "7", "SpellStrength": "50"}),
        (70, "Guardian", {"ManaCost": "90", "Damage": "24", "Duration": "7", "SpellStrength": "100"}),
        (75, "Tornado", {"ManaCost": "30", "Duration": "200", "SpellStrength": "5"}),
        (76, "Terror", {"ManaCost": "15", "Duration": "12", "SpellStrength": "25", "DoBRCheck": "True"}),
        (77, "Magic Mist", {"ManaCost": "10", "Damage": "40", "Duration": "600", "Data1": "100"}),
        (78, "Scythian Bow", {"ManaCost": "35", "Damage": "9", "Duration": "0"}),
        (79, "Lucifers Farewell", {"ManaCost": "10", "Damage": "50", "Duration": "1", "Data1": "2"}),
        (80, "Levitate", {"ManaCost": "12", "Duration": "700", "SpellStrength": "60"}),
        (81, "Judgement", {"ManaCost": "100", "Damage": "75", "SpellStrength": "0", "DoMRCheck": "TRUE"}),
        (83, "Excalibur", {"ManaCost": "35", "Damage": "15", "Duration": "200"}),
        (84, "Ornithopter", {"ManaCost": "30", "Duration": "900", "Data1": "400"}),
        (86, "Illusion", {"ManaCost": "12", "SpellStrength": "70"}),
        (91, "Totem of Fear", {"ManaCost": "70", "Duration": "6", "SpellStrength": "11", "DoBRCheck": "True"}),
        (92, "Lorelei", {"ManaCost": "70", "Duration": "6", "SpellStrength": "11", "Radius": "MEDIUM"}),
        (97, "Hypnotic Gaze", {"ManaCost": "1", "Duration": "30", "SpellStrength": "20"}),
        (101, "Unused_101", {"ManaCost": "1", "Damage": "20", "Duration": "2400"}),
        (102, "Unused_102", {"ManaCost": "1", "Damage": "20", "Duration": "0"}),
    ]

    verified: dict[str, dict[str, str]] = {}
    for sid, label, expected_fields in checks:
        sec = spells.get(f"SPELL_{sid}", {})
        verified[f"SPELL_{sid}_{label}"] = {}
        for field, expected_val in expected_fields.items():
            actual_val = sec.get(field)
            verified[f"SPELL_{sid}_{label}"][field] = str(actual_val)
            if actual_val != expected_val:
                errors.append(
                    f"SPELL_{sid} ({label}) {field}: got {actual_val!r}, expected {expected_val!r}"
                )

    return {
        "ok": not errors,
        "errors": errors,
        "spell_checks_count": len(checks),
        "verified": verified,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 recovery of remaining special/hazard/totem/debuff spell handlers."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem media directory containing Chaos.exe and CFG/Encrypted/spells.cfg",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any binary anchor, dispatch entry, or config check fails",
    )
    args = parser.parse_args(argv)

    exe_path = args.media / "Chaos.exe"
    pe_report = verify_pe32_binary(exe_path)
    cfg_report = verify_installed_configs(args.media)

    report = {
        "ok": pe_report["ok"] and cfg_report["ok"],
        "pe32": pe_report,
        "configs": cfg_report,
    }
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
