#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch 3 <100 B EffectManager, Spell/Cast & Blast helpers (26 functions, 668 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Sequence

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)

EFFECT_RECORD_STRIDE = 0x22E        # 558 B
EFFECT_LOW_RESERVED_SLOTS = 0x7D    # 125 slots
EFFECT_SUB_RECORD_STRIDE = 0x114    # 276 B
ARMY_STRIDE = 0x154                 # 340 B
CAST_PACKET_SIZE = 22               # 5 dwords + 1 word
SPELL_DEF_TABLE_BASE = 0x006B1268
SPELL_DEF_TABLE_END = 0x006C3750
SPELL_DEF_STRIDE = 0x2D1            # 721 B
SPELL_DEF_OWNER_KNOWN_OFFSET = 0x185
SPELL_DEF_OWNER_KNOWN_DWORDS = 0x40 # 64 dwords = 8x8 matrix
SPELL_DEF_COUNT = (SPELL_DEF_TABLE_END - SPELL_DEF_TABLE_BASE) // SPELL_DEF_STRIDE  # 104

# Full-body .text byte anchors for all 26 Batch 3 functions (668 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    # Group A: EffectManager pool iterators & indexed lookup (7 functions, 303 B)
    ("effect_mgr_alloc_free_slot_0x0049cec0", 0x0049CEC0, "8b0133c98b500485d2750a8b900e02000085d2740d41052e02000083f97d72e433c0c3"),
    ("effect_mgr_index_of_sub_0x0049cef0", 0x0049CEF0, "8b1574ed5f0033c085d2567e168b49088b7424083bf1740e4081c1140100003bc27cf183c8ff5ec20400"),
    ("effect_mgr_begin_type_iter_0x0049cf90", 0x0049CF90, "8b442404c781400400000000000089813c040000c20400"),
    ("effect_mgr_next_by_type_0x0049cfb0", 0x0049CFB0, "8b9140040000538bc2568b3157c1e0052bc28d04c08d04468bb1440400003bd6732b8bb9400400004789b9400400008b780485ff740d8b78288b993c0400003bfb740c42052e0200003bd672d533c05f5e5bc3"),
    ("effect_mgr_begin_free_scan_125_0x0049d010", 0x0049D010, "c781400400007d000000c3"),
    ("effect_mgr_next_free_after_125_0x0049d020", 0x0049D020, "8b9140040000568b318bc2c1e0052bc2578d04c08d04468b71043bd673288bb9400400004789b9400400008b780485ff750a8bb80e02000085ff740c42052e0200003bd672d833c05f5ec3"),
    ("effect_mgr_get_by_index_0x0049e420", 0x0049E420, "8b5424048b41043bd073128b098bc2c1e0052bc28d04c08d0441c2040033c0c20400"),
    # Group B: Cast/actor/alliance/packet accessors (9 functions, 167 B)
    ("army_get_by_owner_0x00466a80", 0x00466A80, "8b54240483faff750533c0c204008bc2c1e00403c28d04808d0481c20400"),
    ("get_field_0c_0x0048eb70", 0x0048EB70, "8b410cc3"),
    ("get_field_04_0x0048eb80", 0x0048EB80, "8b4104c3"),
    ("get_field_08_0x0048eb90", 0x0048EB90, "8b4108c3"),
    ("actor_is_active_0x00491270", 0x00491270, "8b4104c3"),
    ("build_cast_packet_22b_0x00491280", 0x00491280, "83ec188b410c8b5108894424008b413c89442408895424048b51448b0932c05688442414884424198b44242057894c2419b9050000008d7424088bf889542414f3a566a55f5e83c418c20400"),
    ("creature_get_visual_attach_798_0x00493780", 0x00493780, "8b8198070000c3"),
    ("creature_get_forced_move_de3_0x004938b0", 0x004938B0, "8b81e30d0000c3"),
    ("army_is_hostile_byte_0x0049a590", 0x0049A590, "8b5424045333c08a5c0a1884db0f94c05bc20400"),
    # Group C: Effect / map-cell accessors & gravity helper (7 functions, 70 B)
    ("map_cell_test_flags_0a_0x004906e0", 0x004906E0, "33c0668b410a8b4c240423c1c20400"),
    ("effect_pool_reset_iter_0x004970d0", 0x004970D0, "8b01c741080000000089410cc3"),
    ("effect_set_gravity_armed_222_0x0049a8b0", 0x0049A8B0, "8b4424048b91220200003bd07410898122020000c7812602000000000000c20400"),
    ("get_active_flag_04_0x0049e250", 0x0049E250, "8b4104c3"),
    ("effect_get_next_cell_id_1a0_0x0049e3f0", 0x0049E3F0, "668b81a0010000c3"),
    ("effect_get_type_28_0x0049e400", 0x0049E400, "8b4128c3"),
    ("effect_get_payload_ptr_2c_0x0049e410", 0x0049E410, "8d412cc3"),
    # Group D: Blast-trigger init, map-trap list flag & SpellDef owner-known reset (3 functions, 128 B)
    ("blast_trigger_init_0x0049f610", 0x0049F610, "8b4424108b54240489018b4424088951048b54240c8941088b44241489510c8b5424188941108b44241c895114894118c21c00"),
    ("map_mark_trap_triggered_0x004f3010", 0x004F3010, "8b89e80700008b013bc174198b54240439500874098b003bc175f5c20400c7402c01000000c20400"),
    ("spelldef_clear_owner_known_all_0x0057b640", 0x0057B640, "57ba68126b008dba8501000081c2d1020000b94000000033c081fa50376c00f3ab72e35fc3"),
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


@dataclass
class EffectSlot:
    active: int = 0        # +0x04
    effect_type: int = 0   # +0x28
    next_cell_id: int = 0xFFFF  # +0x1a0
    flag20e: int = 0       # +0x20e
    gravity_armed: int = 0 # +0x222
    fall_speed: int = 0    # +0x226


@dataclass
class EffectManagerModel:
    slots: list[EffectSlot] = field(default_factory=list)
    active_bound_444: int = 0  # +0x444
    iter_cursor_440: int = 0   # +0x440
    iter_type_43c: int = 0     # +0x43c

    def alloc_free_slot_low125(self) -> int | None:
        """Exact 0x0049cec0: scan slots 0..124 for active == 0 and flag20e == 0."""
        limit = min(len(self.slots), EFFECT_LOW_RESERVED_SLOTS)
        for idx in range(limit):
            if self.slots[idx].active == 0 and self.slots[idx].flag20e == 0:
                return idx
        return None

    def begin_type_iter(self, effect_type: int) -> None:
        """Exact 0x0049cf90: cursor = 0, filter = effect_type."""
        self.iter_cursor_440 = 0
        self.iter_type_43c = effect_type

    def next_active_of_type(self) -> int | None:
        """Exact 0x0049cfb0: advance cursor < active_bound_444 returning active matching effectType."""
        limit = min(self.active_bound_444, len(self.slots))
        while self.iter_cursor_440 < limit:
            idx = self.iter_cursor_440
            self.iter_cursor_440 += 1
            slot = self.slots[idx]
            if slot.active != 0 and slot.effect_type == self.iter_type_43c:
                return idx
        return None

    def begin_free_scan_high(self) -> None:
        """Exact 0x0049d010: cursor = 125 (0x7d)."""
        self.iter_cursor_440 = EFFECT_LOW_RESERVED_SLOTS

    def next_free_from_cursor(self) -> int | None:
        """Exact 0x0049d020: scan from cursor < capacity for active == 0 and flag20e == 0."""
        while self.iter_cursor_440 < len(self.slots):
            idx = self.iter_cursor_440
            self.iter_cursor_440 += 1
            slot = self.slots[idx]
            if slot.active == 0 and slot.flag20e == 0:
                return idx
        return None

    def get_by_index(self, index: int) -> EffectSlot | None:
        """Exact 0x0049e420: unsigned bounds check index < capacity."""
        if 0 <= index < len(self.slots):
            return self.slots[index]
        return None


def index_of_sub_record(base_addr: int, count: int, ptr: int) -> int:
    """Exact 0x0049cef0: scan count records at stride 0x114 (276 B) from base_addr."""
    if count <= 0:
        return -1
    cur = base_addr
    for i in range(count):
        if ptr == cur:
            return i
        cur += EFFECT_SUB_RECORD_STRIDE
    return -1


def army_offset_by_owner(owner_idx: int) -> int | None:
    """Exact 0x00466a80: returns None for -1, else owner_idx * 0x154 (340 B)."""
    if owner_idx == -1:
        return None
    return owner_idx * ARMY_STRIDE


def build_cast_packet_22b(
    field00: int, field08: int, field0c: int, field3c: int, field44: int
) -> bytes:
    """Exact 0x00491280: pack 22-byte cast/effect descriptor."""
    return struct.pack(
        "<IIIIBIB",
        field0c & 0xFFFFFFFF,
        field08 & 0xFFFFFFFF,
        field3c & 0xFFFFFFFF,
        field44 & 0xFFFFFFFF,
        0,
        field00 & 0xFFFFFFFF,
        0,
    )


def map_cell_test_flags_0a(flags_0a: int, mask: int) -> int:
    """Exact 0x004906e0: (uint16(flags_0a) & mask)."""
    return (flags_0a & 0xFFFF) & mask


def army_is_hostile_byte(relation_byte: int) -> bool:
    """Exact 0x0049a590: byte [army + other + 0x18] == 0 -> hostile (1)."""
    return (relation_byte & 0xFF) == 0


def set_effect_gravity_armed_222(slot: EffectSlot, value: int) -> None:
    """Exact 0x0049a8b0: if +0x222 != value, write +0x222 = value and zero +0x226."""
    if slot.gravity_armed != value:
        slot.gravity_armed = value
        slot.fall_speed = 0


def init_blast_trigger(
    x: int, y: int, z: int, active: int, damage: int, countdown: int, radius: int
) -> dict[str, int]:
    """Exact 0x0049f610: populate 7-dword BlastTrigger struct."""
    return {
        "active": active,
        "x": x,
        "y": y,
        "z": z,
        "damage": damage,
        "countdown": countdown,
        "radius": radius,
    }


def map_mark_trap_triggered(traps: list[dict[str, int]], trap_id: int) -> bool:
    """Exact 0x004f3010: walk trap list for node.id (+0x8) == trap_id; set node.triggered (+0x2c) = 1."""
    for node in traps:
        if node["id"] == trap_id:
            node["triggered"] = 1
            return True
    return False


def clear_all_spelldef_owner_known(table: list[list[int]]) -> None:
    """Exact 0x0057b640: zero 64-dword (8x8) ownerKnown matrix for all 104 SpellDef records."""
    for entry in table[:SPELL_DEF_COUNT]:
        for i in range(min(len(entry), SPELL_DEF_OWNER_KNOWN_DWORDS)):
            entry[i] = 0


def verify_binary(media_dir: Path) -> dict[str, Any]:
    exe_path = media_dir / "Chaos.exe"
    data = exe_path.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    secs = _pe_sections(data)

    anchors: dict[str, dict[str, Any]] = {}
    all_ok = True
    total_bytes = 0
    for name, va, expected_hex in ANCHOR_SPECS:
        raw = _va_to_raw(secs, va)
        expected = bytes.fromhex(expected_hex)
        actual = data[raw : raw + len(expected)]
        ok = actual == expected
        all_ok = all_ok and ok
        total_bytes += len(expected)
        anchors[name] = {"va": f"0x{va:08x}", "size": len(expected), "ok": ok}

    return {
        "ok": (sha == EXPECTED_CHAOS_EXE_SHA256) and all_ok,
        "chaos_exe_sha256": sha,
        "sha256_match": sha == EXPECTED_CHAOS_EXE_SHA256,
        "verified_function_count": len(ANCHOR_SPECS),
        "verified_byte_count": total_bytes,
        "spelldef_count": SPELL_DEF_COUNT,
        "anchors": anchors,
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
