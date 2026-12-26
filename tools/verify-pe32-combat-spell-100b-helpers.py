#!/usr/bin/env python3
"""Static PE32 full-body byte-anchor verifier and reference models for
Batch R2 100-249 B combat, creature order/inventory, spell mana/effect,
named-entity tracker, and projectile launch helpers (14 functions, 2,235 B).

Covers all 14 Batch R2 functions in Chaos.exe (nocd-40209ca7):
  CB.pe32-creature-orders-mana-inventory-100b (9 functions, 1,437 B):
    0x00507c20 (100 B) Creature::SetMaxManaAndFillPerOwnerPools
    0x00509ad0 (133 B) Creature::UseInventorySlot
    0x0050af10 (143 B) Creature::IssueAttackCreatureOrder
    0x0050cc10 (179 B) Creature::IssueAttackCoordOrder
    0x00517820 (155 B) Creature::ReleaseMeleeEngagementSlot
    0x0051d570 (239 B) Creature::UseFirstHealingPotionSlot19
    0x00522250 (226 B) Creature::InitStatsFromSpeciesTable
    0x005240b0 (113 B) OrderSnapshot::ConstructWrapped
    0x0052d110 (149 B) CombatEventRecord::CopyWithWrappedCoords

  SP.pe32-spell-mana-special-and-projectile-helpers-100b (5 functions, 798 B):
    0x005141e0 (205 B) Creature::TriggerDeathOrSpecialEffect58
    0x0051e6c0 (200 B) Creature::EstimateTicksToSpellManaForObserver
    0x0056c650 (163 B) NamedEntityTracker::OnCreatureDeathOrDespawn
    0x0056cfe0 (108 B) NamedEntityTracker::FindByName
    0x00574390 (122 B) Projectile::BeginLaunchTrajectory
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_NOCD_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
WIZARD_SPECIES = frozenset({0, 24, 25, 26})
INT32_MAX = 0x7FFFFFFF

PE32_ANCHORS: dict[str, tuple[int, str]] = {
    # CB.pe32-creature-orders-mana-inventory-100b (9 functions, 1,437 B)
    "creature_set_max_mana_fill_pools_0x00507c20": (
        0x00507C20,
        "538b5c2408568bf1578b86ac000000899eec0000008b0085c0740f83f818740a83f819"
        "740583f81a75228b86740100008b0d204564003bc175128b467c85c0750b53b9404e6c"
        "00e894bdfcff8bc38dbe2b0e0000b908000000c1e008f3ab5f5e5bc20400",
    ),
    "creature_use_inventory_slot_0x00509ad0": (
        0x00509AD0,
        "53558b6c240c56578bf98d446d008d34c78b84c78c01000085c074628b867c0100008d"
        "9e7c01000083f85477518b869001000085c074478bd3e802f0f5ff8b8f74010000a120"
        "4564003bc8750b55b9d02d6a00e858d6fcff8b868c01000085c0751c833b547317c786"
        "90010000000000008b8778010000488987780100005f5e5d5bc20400",
    ),
    "creature_issue_attack_creature_order_0x0050af10": (
        0x0050AF10,
        "83ec14538bd983bbf0050000087479568d4424085750e865580100b9050000008bf08d"
        "7c240cf3a58b44240c5f83f8038b4424205e750639442414744b833d0c1f6e00017e3a"
        "8a0b8a108d442404884c241050b998286a00c744240800000000c744240c07000000c7"
        "4424100e00000088542415e847cc02005b83c414c20400508bcbe878fdffff5b83c414"
        "c20400",
    ),
    "creature_issue_attack_coord_order_0x0050cc10": (
        0x0050CC10,
        "83ec14538bd95683bbf0050000080f84970000008d4424085750e8613b0100b9050000"
        "008bf08d7c240cf3a58b44240c8b4c24288b74242483f8048b44242c5f75123974240c"
        "750c394c24107506394424147457833d0c1f6e00017e448a1366894424198d44240866"
        "894c241750b998286a00c744240c00000000c74424100a000000c74424141300000088"
        "5424186689742419e827af02005e5b83c414c20c005051568bcbe875fdffff5e5b83c4"
        "14c20c00",
    ),
    "creature_release_melee_engagement_0x00517820": (
        0x00517820,
        "8b816406000033d23bc2560f84880000008b81fc05000083f80a753d8b814c0600008b"
        "355cef6d003bc6730e69c04b0e0000030558ef6d00eb0233c08991640600008b886806"
        "00004989886806000079488990680600005ec383f814753b8b81a80600008b355cef6d"
        "003bc6730e69c04b0e0000030558ef6d00eb0233c08991640600008b88680600004989"
        "886806000079068990680600005ec3",
    ),
    "creature_use_first_potion19_0x0051d570": (
        0x0051D570,
        "83ec10535556578bf933db8d877c0100008b481485c9740583381374114383c01883fb"
        "2a72eb5f5e5d5b83c410c3833d0c1f6e00017e398a078d4c241051b998286a00c74424"
        "1400000000c744241808000000c744241c0e00000088442420885c2421e8f8a501005f"
        "5e5d5b83c410c38d145b8b84d78c0100008d34d785c074668b867c0100008dae7c0100"
        "0083f85477558b869001000085c0744b8bd58bcfe8fbb4f4ff8b87740100008b0d2045"
        "64003bc1750b53b9d02d6a00e8509bfbff8b868c01000085c0751d837d00547317c786"
        "90010000000000008b8778010000488987780100005f5e5d5b83c410c3",
    ),
    "creature_init_stats_from_species_0x00522250": (
        0x00522250,
        "568b7424085733ff8d04f689b99400000089b1a80000008d04868d14808d84d6805f6a"
        "008981ac0000008b50188991e40000008b50588991f80000008b503c8991040100008b"
        "54241089917401000033d283fe0d89b9780700000f95c24a89b9cd07000083e26489b9"
        "ed08000089b92401000089b99000000089918c00000089b97c0700008b5028be010000"
        "008991840000008b40148981880000008b4424143bc789797c742b8b91e4000000b81f"
        "85eb510faf155da66b00f7e2c1ea058991e4000000750689b1e400000089b1f8000000"
        "89b12e090000e8c32100005f5ec20c00",
    ),
    "order_snapshot_construct_wrapped_0x005240b0": (
        0x005240B0,
        "8bc1568b4c24088b118b4c240c89108b1185d27d0c8b0d94546c0003d178fceb108b35"
        "94546c003bd672062bd63bd673fa8950048b5424108b1285d27d0c8b0d98546c0003d1"
        "78fceb108b3598546c003bd672062bd63bd673fa8b4c24148950085e8b118b4c241489"
        "500c894810c21400",
    ),
    "combat_event_copy_wrapped_0x0052d110": (
        0x0052D110,
        "56578bf98bf285ff0f84840000008b065389078b46048d5f04508bcbe81f15eeff8903"
        "8b46088d5f08508bcbe89f61eeff89038b4e0c894f0c8b56108957108b46148b0d9454"
        "6c005b85c07d0603c178fceb0a3bc172062bc13bc173fa8947148b46188b0d98546c00"
        "85c07d0603c178fceb0a3bc172062bc13bc173fa8947188b461c89471c8b4e20894f20"
        "8a56248857245f5ec3",
    ),
    # SP.pe32-spell-mana-special-and-projectile-helpers-100b (5 functions, 798 B)
    "creature_trigger_effect58_0x005141e0": (
        0x005141E0,
        "81ecfc00000053558bd95657b940476300e8eac5f8ff8be8b93f00000033c08d7c2410"
        "f3ab83c8ff6a146a008bcb8944242c8944242889442424894424208944241c89442418"
        "8944243c894424388944243489442430c744244807000000c744244001000000894424"
        "44e8b1be000085ed744fa13bb76b0081ecfc0000008b530cb93f0000008db4240c0100"
        "008bfcc784242c0100003a0000008d44800ff3a58b4b106a016a016a14c1e00241508b"
        "43085152508bcde825b3f8ff8bcde8aeb3f8ff5f5e5d5b81c4fc000000c3",
    ),
    "creature_estimate_ticks_to_spell_mana_0x0051e6c0": (
        0x0051E6C0,
        "518b81740100005355568b742414573bf08944241075148b44241c6a0150e84dfeffff"
        "5f5e5d5b59c208008b44241c8d14808d14d2c1e2048bac0270126b008b94b12b0e0000"
        "8bc5c1e0088bf82bfa85ff7e0a2bc285c08944241c750a5f5e5d33c05b59c208008b3d"
        "845c6c0033db85ff7e488d14b540566c008b3508195e008b442410390275078bc6c1e0"
        "0803d883c2204f75eb85db7e223ba9ec000000771a8b4c241c5f5e5d8d440bff99f7fb"
        "5b0faf0504195e0059c208005f5e5db8ffffff7f5b59c20800",
    ),
    "named_entity_on_creature_death_0x0056c650": (
        0x0056C650,
        "a1f8376f00568b35fc376f0033c985f60f8e890000008b542408833800740a39502875"
        "0583faff750c4183c0403bce7ce95ec204003bce7d6685c074623b155cef6d00731069"
        "d24b0e0000031558ef6d008bcaeb0233c983b9a80000001b750bc74024030000005ec2"
        "040083782401752e8b503c85d275278b503885d27420c7402402000000c74028ffffff"
        "ff8b510889502c8b510c8950308b49108948345ec20400",
    ),
    "named_entity_find_by_name_0x0056cfe0": (
        0x0056CFE0,
        "518b018b49045355565733ff894c241085c97e4a8d680483380074378b7424188bcd8a"
        "198ad33a1e751c84d274148a59018ad33a5e01750e83c10283c60284d275e033c9eb05"
        "1bc983d9ff85c98b4c2410740b4783c04083c5403bf97cb93bf95f5e5d5b7c0233c059"
        "c20400",
    ),
    "projectile_begin_launch_trajectory_0x00574390": (
        0x00574390,
        "51568bf18a462284c0756c8b5624c646220183faff745c8b4e2883f9ff74548b462c83"
        "f8ff744c578d7c24086a2057894638508b86b1000000894e34518b8ead000000895630"
        "528b96a90000005051528d4e71c686be00000000e8b1aff6ff8b86bf0000005f8b0c85"
        "dc085f00898eb5000000c64623005e59c3",
    ),
}


# ---------------------------------------------------------------------------
# Reference models matching Chaos.exe (nocd-40209ca7) exact semantics
# ---------------------------------------------------------------------------


def wrap_coord(val: int, span: int) -> int:
    """Exact toroidal wrap loop in 0x005240b0 / 0x0052d110."""
    while val < 0:
        val += span
    while val >= span:
        val -= span
    return val


def ref_set_max_mana_0x00507c20(
    species: int,
    owner: int,
    local_owner: int,
    block7c: int,
    max_mana: int,
) -> tuple[int, bool, list[int]]:
    """0x00507c20: stores max_mana (+0xec), notifies HUD iff local non-illusion wizard,
    fills 8 per-owner fixed-point pools (+0xe2b[0..7]) with max_mana << 8."""
    hud_updated = (
        species in WIZARD_SPECIES and owner == local_owner and block7c == 0
    )
    pools = [(max_mana << 8) & 0xFFFFFFFF] * 8
    return max_mana, hud_updated, pools


def ref_use_inventory_slot_0x00509ad0(
    slot_idx: int,
    slots: list[dict[str, int]],
    item_count: int,
    owner: int,
    local_owner: int,
    consume_fn=None,
) -> tuple[bool, bool, int]:
    """0x00509ad0: activates inventory slot (itemId<=0x54, charges!=0, active!=0),
    updates local HUD, and clears slot/decrements count if charges==0 && itemId<0x54."""
    slot = slots[slot_idx]
    if (
        slot["charges"] == 0
        or (slot["item_id"] & 0xFFFFFFFF) > 0x54
        or slot["active"] == 0
    ):
        return False, False, item_count
    if consume_fn is not None:
        consume_fn(slot)
    else:
        slot["charges"] = max(0, slot["charges"] - 1)
    hud_refresh = owner == local_owner
    if slot["charges"] == 0 and (slot["item_id"] & 0xFFFFFFFF) < 0x54:
        slot["active"] = 0
        item_count -= 1
    return True, hud_refresh, item_count


def ref_issue_attack_creature_order_0x0050af10(
    actor_slot: int,
    actor_state_5f0: int,
    cur_order: tuple[int, int, int, int, int],
    target_slot: int,
    target_ptr_id: int,
    player_count: int,
) -> tuple[str, bytes | int | None]:
    """0x0050af10: guards state!=8 & dedup (order==3 && target==arg),
    packs 14-byte opcode-7 MP packet or dispatches SP 0x0050ad10."""
    if actor_state_5f0 == 8:
        return "noop", None
    if cur_order[0] == 3 and cur_order[2] == target_ptr_id:
        return "noop", None
    if player_count > 1:
        pkt = struct.pack(
            "<IIIBB", 0, 7, 0x0E, actor_slot & 0xFF, target_slot & 0xFF
        )
        return "mp_packet", pkt
    return "sp_dispatch", target_ptr_id


def ref_issue_attack_coord_order_0x0050cc10(
    actor_slot: int,
    actor_state_5f0: int,
    cur_order: tuple[int, int, int, int, int],
    x: int,
    y: int,
    z: int,
    player_count: int,
) -> tuple[str, bytes | tuple[int, int, int] | None]:
    """0x0050cc10: guards state!=8 & dedup (order==4 && (x,y,z)==arg),
    packs 19-byte opcode-10 MP packet or dispatches SP 0x0050ca30."""
    if actor_state_5f0 == 8:
        return "noop", None
    if cur_order[0] == 4 and cur_order[1] == x and cur_order[2] == y and cur_order[3] == z:
        return "noop", None
    if player_count > 1:
        pkt = struct.pack(
            "<IIIBHHH",
            0,
            0x0A,
            0x13,
            actor_slot & 0xFF,
            x & 0xFFFF,
            y & 0xFFFF,
            z & 0xFFFF,
        )
        return "mp_packet", pkt
    return "sp_dispatch", (x, y, z)


def ref_release_melee_engagement_0x00517820(
    locked_664: int,
    action_5fc: int,
    slot_64c: int,
    slot_6a8: int,
    pool_counts_668: list[int],
) -> tuple[int, list[int]]:
    """0x00517820: if +0x664!=0 and +0x5fc in {10,20}, clears +0x664 and decrements
    target->+0x668 clamped at >=0."""
    counts = list(pool_counts_668)
    if locked_664 == 0:
        return locked_664, counts
    if action_5fc == 10:
        idx = slot_64c
    elif action_5fc == 20:
        idx = slot_6a8
    else:
        return locked_664, counts
    locked_664 = 0
    if 0 <= idx < len(counts):
        counts[idx] = max(0, counts[idx] - 1)
    return locked_664, counts


def ref_use_first_potion19_0x0051d570(
    actor_slot: int,
    slots: list[dict[str, int]],
    item_count: int,
    owner: int,
    local_owner: int,
    player_count: int,
) -> tuple[str, Any]:
    """0x0051d570: scans 42 slots for active itemId==0x13 (19); enqueues 14-byte
    opcode-8 MP packet or executes inlined UseInventorySlot."""
    found = None
    for idx, slot in enumerate(slots[:0x2A]):
        if slot["active"] != 0 and slot["item_id"] == 0x13:
            found = idx
            break
    if found is None:
        return "none", None
    if player_count > 1:
        pkt = struct.pack(
            "<IIIBB", 0, 8, 0x0E, actor_slot & 0xFF, found & 0xFF
        )
        return "mp_packet", pkt
    used, hud, new_count = ref_use_inventory_slot_0x00509ad0(
        found, slots, item_count, owner, local_owner
    )
    return "sp_use", (found, used, hud, new_count)


def ref_init_stats_from_species_0x00522250(
    species_id: int,
    owner_id: int,
    is_illusion: int,
    species_def: dict[str, int],
    illusion_hp_pct: int,
) -> dict[str, int]:
    """0x00522250: initializes Creature stats from 1481-byte SpeciesDef table at 0x6a5f80,
    sets Wraith (13) stealth +0x8c=100, and applies illusion HP% scaling (min 1) & +0xf8=1."""
    hp = species_def["hp"]
    combat = species_def["combat"]
    if is_illusion != 0:
        scaled = ((hp * illusion_hp_pct) & 0xFFFFFFFF) // 100
        hp = scaled if scaled != 0 else 1
        combat = 1
    return {
        "species": species_id,
        "def_offset": species_id * 1481,
        "hp": hp,
        "combat_f8": combat,
        "stat_104": species_def["stat_3c"],
        "owner": owner_id,
        "stealth_8c": 100 if species_id == 13 else 0,
        "stat_84": species_def["stat_28"],
        "stat_88": species_def["stat_14"],
        "block7c": 0,
        "flag_92e": 1,
    }


def ref_order_snapshot_construct_wrapped_0x005240b0(
    order_type: int, x: int, y: int, z: int, extra: int, map_w: int, map_h: int
) -> tuple[int, int, int, int, int]:
    """0x005240b0: builds 20-byte OrderSnapshot with wrapped X/Y."""
    return (order_type, wrap_coord(x, map_w), wrap_coord(y, map_h), z, extra)


def ref_combat_event_copy_wrapped_0x0052d110(
    src: dict[str, int], map_w: int, map_h: int
) -> dict[str, int]:
    """0x0052d110: copies 37-byte combat event record wrapping both (x04,y08) and (x14,y18)."""
    return {
        "f00": src["f00"],
        "x04": wrap_coord(src["x04"], map_w),
        "y08": wrap_coord(src["y08"], map_h),
        "z0c": src["z0c"],
        "f10": src["f10"],
        "x14": wrap_coord(src["x14"], map_w),
        "y18": wrap_coord(src["y18"], map_h),
        "z1c": src["z1c"],
        "f20": src["f20"],
        "b24": src["b24"] & 0xFF,
    }


def ref_effect58_duration_0x005141e0(global_6bb73b: int) -> int:
    """0x005141e0: computes EffectType 58 duration = (([0x6bb73b] * 5) + 15) * 4."""
    return ((global_6bb73b * 5 + 15) << 2) & 0xFFFFFFFF


def ref_estimate_ticks_to_spell_mana_0x0051e6c0(
    self_owner: int,
    observer_owner: int,
    spell_cost: int,
    max_mana: int,
    observer_pool_fp: int,
    pop_owners_for_observer: list[int],
    mana_per_pop: int,
    tick_interval: int,
) -> int | str:
    """0x0051e6c0: estimates ticks until wizard has spell_cost mana from observer's view."""
    if observer_owner == self_owner:
        return "delegate_0x0051e530"
    needed = (spell_cost << 8) - observer_pool_fp
    if needed <= 0:
        return 0
    total_rate = sum((mana_per_pop << 8) for o in pop_owners_for_observer if o == self_owner)
    if total_rate <= 0 or spell_cost > max_mana:
        return INT32_MAX
    cycles = (needed + total_rate - 1) // total_rate
    return cycles * tick_interval


def ref_named_entity_on_creature_death_0x0056c650(
    creature_slot: int,
    species: int,
    pos: tuple[int, int, int],
    entries: list[dict[str, Any]],
) -> list[dict[str, Any]]:
    """0x0056c650: updates matching active NamedEntity entry on creature death/despawn."""
    out = [dict(e) for e in entries]
    if creature_slot == -1:
        return out
    for e in out:
        if e["active"] != 0 and e["slot"] == creature_slot:
            if species == 0x1B:
                e["state"] = 3
            elif e["state"] == 1 and e["flag_3c"] == 0 and e["flag_38"] != 0:
                e["state"] = 2
                e["slot"] = -1
                e["last_x"], e["last_y"], e["last_z"] = pos
            break
    return out


def ref_named_entity_find_by_name_0x0056cfe0(
    entries: list[dict[str, Any]], name: str
) -> dict[str, Any] | None:
    """0x0056cfe0: linear scan of stride-0x40 NamedEntity array for active exact name match."""
    for e in entries:
        if e["active"] != 0 and e["name"] == name:
            return e
    return None


def ref_projectile_begin_launch_0x00574390(
    proj: dict[str, Any], speed_table: list[int]
) -> tuple[bool, bool, dict[str, Any]]:
    """0x00574390: one-shot trajectory latch (+0x22), copies valid target XYZ to +0x30..+0x38,
    calls 0x004df3a0 with step=32, loads speed from 0x5f08dc[type_bf], clears +0x23."""
    p = dict(proj)
    if p["launched_22"] != 0:
        return False, False, p
    p["launched_22"] = 1
    initialized_traj = False
    if p["tx"] != -1 and p["ty"] != -1 and p["tz"] != -1:
        p["dst_x"], p["dst_y"], p["dst_z"] = p["tx"], p["ty"], p["tz"]
        p["flag_be"] = 0
        p["speed_b5"] = speed_table[p["type_bf"]]
        initialized_traj = True
    p["flag_23"] = 0
    return True, initialized_traj, p


# ---------------------------------------------------------------------------
# PE32 binary anchor verification
# ---------------------------------------------------------------------------


def _parse_pe_sections(exe_bytes: bytes) -> list[tuple[int, int, int]]:
    pe_off = struct.unpack_from("<I", exe_bytes, 0x3C)[0]
    if exe_bytes[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise ValueError("Invalid PE signature")
    nsec = struct.unpack_from("<H", exe_bytes, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", exe_bytes, pe_off + 20)[0]
    image_base = struct.unpack_from("<I", exe_bytes, pe_off + 24 + 28)[0]
    sec_off = pe_off + 24 + opt_sz
    sections: list[tuple[int, int, int]] = []
    for i in range(nsec):
        s = sec_off + i * 40
        _vsz, vaddr, rsz, rptr = struct.unpack_from("<IIII", exe_bytes, s + 8)
        sections.append((image_base + vaddr, rsz, rptr))
    return sections


def _va_to_foff(sections: list[tuple[int, int, int]], va: int) -> int:
    for base, rsz, rptr in sections:
        if base <= va < base + rsz:
            return rptr + (va - base)
    raise ValueError(f"VA {hex(va)} not mapped in PE sections")


def resolve_chaos_exe(media: Path | None) -> Path | None:
    candidates: list[Path] = []
    if media is not None:
        if media.is_file():
            candidates.append(media)
        else:
            candidates.append(media / "Chaos.exe")
            candidates.append(media / "chaos.exe")
    else:
        repo_root = Path(__file__).resolve().parent.parent
        candidates.extend(
            [
                repo_root / "working" / "game-nocd" / "Chaos.exe",
                repo_root / "working" / "game-install" / "Chaos.exe",
                repo_root.parent.parent / "game-nocd" / "Chaos.exe",
                repo_root.parent.parent / "game-install" / "Chaos.exe",
            ]
        )
    for c in candidates:
        if c.is_file():
            return c
    return None


def verify_pe32_anchors(exe_path: Path) -> dict[str, Any]:
    exe_bytes = exe_path.read_bytes()
    sha256 = hashlib.sha256(exe_bytes).hexdigest()
    sections = _parse_pe_sections(exe_bytes)
    anchors_out: dict[str, Any] = {}
    errors: list[str] = []
    total_bytes = 0

    if sha256 != EXPECTED_NOCD_SHA256:
        errors.append(
            f"Unexpected Chaos.exe sha256: {sha256} != {EXPECTED_NOCD_SHA256}"
        )

    for name, (va, expected_hex) in PE32_ANCHORS.items():
        expected = bytes.fromhex(expected_hex)
        foff = _va_to_foff(sections, va)
        actual = exe_bytes[foff : foff + len(expected)]
        ok = actual == expected
        total_bytes += len(expected)
        anchors_out[name] = {
            "va": f"0x{va:08x}",
            "length": len(expected),
            "ok": ok,
        }
        if not ok:
            errors.append(
                f"Anchor mismatch at {name} (0x{va:08x}, {len(expected)} B)"
            )

    verified = sum(1 for a in anchors_out.values() if a["ok"])
    return {
        "ok": len(errors) == 0,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors_out,
        "anchor_verified_count": verified,
        "anchor_expected_count": len(PE32_ANCHORS),
        "total_anchor_bytes": total_bytes,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify Batch R2 100-249 B PE32 combat & spell helper anchors."
    )
    parser.add_argument("--media", type=Path, default=None)
    parser.add_argument("--strict", action="store_true")
    parser.add_argument("--json", type=Path, default=None)
    parser.add_argument("--stdout-json", action="store_true")
    args = parser.parse_args(argv)

    exe_path = resolve_chaos_exe(args.media)
    if exe_path is None:
        result: dict[str, Any] = {
            "ok": not args.strict,
            "pe32": {
                "ok": False,
                "errors": ["Chaos.exe not found"],
                "anchors": {},
                "anchor_verified_count": 0,
                "anchor_expected_count": len(PE32_ANCHORS),
            },
        }
    else:
        pe32 = verify_pe32_anchors(exe_path)
        result = {"ok": pe32["ok"], "pe32": pe32}

    payload = json.dumps(result, indent=2)
    if args.json is not None:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(payload + "\n", encoding="utf-8")
    if args.stdout_json or args.json is None:
        print(payload)
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
