#!/usr/bin/env python3
"""Verify static PE32 recovery of Priority-1 <100 B Micro-Rules (12 functions, 850 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path
from typing import Any, Sequence

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)

SPECIES_DRAGON = 18
SPECIES_SPYING_EYE = 22
SOUND_BLAST_EXPLODE = 0x3F5  # 1013
EXCLUDED_BASE_SPELL_IDS: frozenset[int] = frozenset({0, 24, 25, 26})
WIZARD_MAX_BASE_SPELLS = 30
TERRAIN_INDESTRUCTIBLE_RESISTANCE = 0xFF

# Full exact .text bodies for all 12 Priority-1 <100 B functions (850 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("timed_forced_move_0x00522970", 0x00522970, "568bf183bea800000016750632c05ec210008b86e30d000085c0740632c05ec210008b4424088b4c24148b5424108986630900008b44240c5152508bcee82ed1feffb8010000008986e30d00008986ac0600005ec21000"),
    ("flagged_forced_move_0x005229d0", 0x005229D0, "568bf18b86e30d000085c0740632c05ec20c008b4424108b4c240c8b5424085051528bcec6866209000001e8e0d0feffc786e30d000001000000c786ac06000001000000b0015ec20c00"),
    ("set_forced_move_flag_0x00522a20", 0x00522A20, "8b44240433d23bc28981e30d0000740dc781ac06000001000000c20400889162090000899163090000c20400"),
    ("blast_countdown_0x0049f650", 0x0049F650, "568bf18b461485c07e3b4885c08946147533e8790000008bcee8720c00008b460c8b4e088b56046a006a006a0050515268f5030000b978816500e8811c0d00c706000000005ec3"),
    ("ai_simple_move_0x0043f180", 0x0043F180, "568bf18b4e08e89587fcff8b4e0850e85c88fcff85c0741c8b8e620100008b965e010000518b8e5a01000052518bc8e82c090d00b9d8296a00e842f0100025ffffff7fb96400000099f7f95e8bc283c032c3"),
    ("map_hostile_pops_0x004f3930", 0x004F3930, "8b91f407000033c085d27e50538b5c2408555657bf6c0000008bea33f63bf3742883feff750433d2eb118bd6c1e20403d68d14928d1495803a6400833a0074098d1437833c91ff75084683fe087cceeb014083c7084d75c35f5e5d5bc20400"),
    ("support_delta_ratio_0x0052a0f0", 0x0052A0F0, "568bf1b9803a64008b867401000050e86cc7f3ff85c0743a3bc674368b86740100008bce508b44240c50e821fdffff8b8e2a0900002bc18b8e220900008944240841db442408894c24085eda742404c20400d905b05b5c005ec20400"),
    ("melee_not_dragon_0x0052a410", 0x0052A410, "8b810e09000085c07e0f83b9a8000000127406b801000000c333c0c3"),
    ("wizard_add_base_spell_0x00509b60", 0x00509B60, "8b44240485c0744d83f818744883f819744383f81a743e8b916c05000083fa1e7333898491700500008b916c0500004289916c0500008b89740100008d14c98d0c808d0cc9c1e10403c8c78491ed136b0001000000c20400"),
    ("map_waterline_clamp_0x004f3230", 0x004F3230, "8b410c8d50ff8b4424043bd07d028bc233d285c00f9cc24a23d08991f0070000c20400"),
    ("army_hostile_check_0x00466980", 0x00466980, "8bc18b4c24045633d28d4c0118833800740c8b700485f67405803900741742055401000081c15401000083fa087cde5e33c0c204005eb801000000c20400"),
    ("terrain_morph_chain_0x00472e30", 0x00472E30, "8b4424048b5104578d0c808d0cc9d1e12bc88bbc8a9c0000008d0c8a81ffff000000742c8b89a400000085c974283bc8741e8bc18d0c808d0cc9d1e12bc88bbc8a9c0000008d0c8a81ffff00000075d4b0015fc2040032c05fc20400"),
]


def _pe_sections(data: bytes) -> list[tuple[str, int, int, int, int]]:
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = struct.unpack_from("<H", data, pe + 20)[0]
    imgbase = struct.unpack_from("<I", data, pe + 24 + 28)[0]
    secs = []
    for i in range(nsec):
        off = pe + 24 + opt + i * 40
        name = data[off : off + 8].rstrip(b"\x00").decode("ascii", errors="replace")
        vsz, rva, rsz, raw = struct.unpack_from("<IIII", data, off + 8)
        secs.append((name, imgbase + rva, vsz, raw, rsz))
    return secs


def _va_to_raw(secs: list[tuple[str, int, int, int, int]], va: int) -> int:
    for _, vstart, vsz, raw, rsz in secs:
        if vstart <= va < vstart + max(vsz, rsz):
            return raw + (va - vstart)
    raise ValueError(f"VA 0x{va:08x} outside PE sections")


def apply_timed_forced_move(
    state: dict[str, int], species_id: int, duration_ticks: int
) -> bool:
    if species_id == SPECIES_SPYING_EYE or state["blockDE3"] != 0:
        return False
    state["block963"] = duration_ticks
    state["blockDE3"] = 1
    state["readiness6ac"] = 1
    return True


def apply_flagged_forced_move(state: dict[str, int]) -> bool:
    if state["blockDE3"] != 0:
        return False
    state["block962"] = 1
    state["blockDE3"] = 1
    state["readiness6ac"] = 1
    return True


def set_forced_move_flag(state: dict[str, int], value: int) -> None:
    state["blockDE3"] = value
    if value != 0:
        state["readiness6ac"] = 1
    else:
        state["block962"] = 0
        state["block963"] = 0


def tick_blast_countdown(state: dict[str, Any]) -> dict[str, Any]:
    if state["countdown"] <= 0:
        return {"detonated": False, "sound_id": 0, "remaining": state["countdown"]}
    state["countdown"] -= 1
    if state["countdown"] != 0:
        return {"detonated": False, "sound_id": 0, "remaining": state["countdown"]}
    state["active"] = False
    return {
        "detonated": True,
        "sound_id": SOUND_BLAST_EXPLODE,
        "sound_pos": state["pos"],
        "remaining": 0,
    }


def ai_execute_simple_move(has_creature: bool, ai_rng_raw: int) -> tuple[bool, int]:
    return has_creature, 50 + ((ai_rng_raw & 0x7FFFFFFF) % 100)


def map_count_hostile_occupied_pops(
    owner_idx: int,
    army_active: Sequence[bool],
    pop_occupancy: Sequence[Sequence[int]],
) -> int:
    count = 0
    for slots in pop_occupancy:
        for army in range(8):
            if army == owner_idx or not army_active[army]:
                continue
            if slots[army] != -1:
                count += 1
                break
    return count


def compute_support_delta_ratio_vs_wizard(
    has_owner_wizard: bool,
    is_owner_wizard: bool,
    support_score: int,
    baseline_92a: int,
    denom_922: int,
) -> float:
    if not has_owner_wizard or is_owner_wizard or denom_922 + 1 == 0:
        return 0.0
    return float(support_score - baseline_92a) / float(denom_922 + 1)


def has_melee_power_and_not_dragon(melee_power_90e: int, species_id: int) -> bool:
    return melee_power_90e > 0 and species_id != SPECIES_DRAGON


def wizard_add_base_spell(base_spells: list[int], spell_id: int, owner_idx: int) -> tuple[bool, int]:
    if spell_id in EXCLUDED_BASE_SPELL_IDS or len(base_spells) >= WIZARD_MAX_BASE_SPELLS:
        return False, 0
    base_spells.append(spell_id)
    return True, spell_id * 0x2D1 + owner_idx * 36


def clamp_map_waterline(requested_z: int, map_z: int) -> int:
    capped = min(requested_z, map_z - 1)
    return 0 if capped < 0 else capped


def army_manager_has_active_hostile(
    owner_idx: int, armies: Sequence[dict[str, Any]]
) -> bool:
    if not (0 <= owner_idx < 8):
        return False
    for army in armies:
        if army["active"] and army["initialized4"] and not army["allied_with"][owner_idx]:
            return True
    return False


def terrain_morph_chain_indestructible_or_cycle(
    terrain_id: int, catalog: Sequence[tuple[int, int]]
) -> bool:
    if terrain_id < 0 or terrain_id >= len(catalog):
        return False
    cur = terrain_id
    for _ in range(len(catalog)):
        resist, nxt = catalog[cur]
        if resist == TERRAIN_INDESTRUCTIBLE_RESISTANCE:
            return True
        if nxt == 0:
            return False
        if nxt == cur:
            return True
        if nxt < 0 or nxt >= len(catalog):
            return False
        cur = nxt
    return True


def verify_binary(media_dir: Path) -> dict[str, Any]:
    exe_path = media_dir / "Chaos.exe"
    data = exe_path.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    secs = _pe_sections(data)

    anchors: dict[str, dict[str, Any]] = {}
    all_anchors_ok = True
    total_bytes = 0
    for name, va, expected_hex in ANCHOR_SPECS:
        raw = _va_to_raw(secs, va)
        expected = bytes.fromhex(expected_hex)
        actual = data[raw : raw + len(expected)]
        ok = actual == expected
        all_anchors_ok = all_anchors_ok and ok
        total_bytes += len(expected)
        anchors[name] = {
            "va": f"0x{va:08x}",
            "size": len(expected),
            "ok": ok,
        }

    zero_float = struct.unpack_from("<f", data, _va_to_raw(secs, 0x005C5BB0))[0]
    vtable_5c5944 = struct.unpack_from("<I", data, _va_to_raw(secs, 0x005C5944))[0]
    constants_ok = (zero_float == 0.0) and (vtable_5c5944 == 0x0043F180)

    return {
        "ok": (sha == EXPECTED_CHAOS_EXE_SHA256) and all_anchors_ok and constants_ok,
        "chaos_exe_sha256": sha,
        "sha256_match": sha == EXPECTED_CHAOS_EXE_SHA256,
        "verified_function_count": len(ANCHOR_SPECS),
        "verified_byte_count": total_bytes,
        "anchors": anchors,
        "constants": {
            "0x005c5bb0_float": zero_float,
            "0x005c5944_vtable_slot": f"0x{vtable_5c5944:08x}",
            "ok": constants_ok,
        },
    }


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--media", type=Path, default=Path("working/game-nocd"))
    parser.add_argument("--strict", action="store_true")
    args = parser.parse_args(argv)
    report = verify_binary(args.media)
    print(json.dumps(report, indent=2, sort_keys=True))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
