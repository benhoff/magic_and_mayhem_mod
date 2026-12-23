#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch 7 <100 B WizardPool, Voice<->Species, WorldObjQueue & MItems/BattleSetup helpers (22 functions, 912 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Sequence

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)

WIZARD_POOL_CAPACITY = 0x50            # 80 slots
WIZARD_PROFILE_STRIDE = 0x93A          # 2,362 B
WIZARD_KNOWN_ITEM_SLOTS = 0x19         # 25 slots (+0x8c)
WIZARD_TALISMAN_ASSIGN_SLOTS = 0x3F    # 63 slots (3 * 21 at +0xb4)
WORLD_OBJ_QUEUE_CAPACITY = 0x20        # 32 x 16 B = 512 B (0x200)
CAMPAIGN_PROGRESS_ZERO_DWORDS = 0x136  # 310 dwords = 1,240 B

# Full-body .text byte anchors for all 22 Batch 7 functions (912 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    # Group A: Wizard voice <-> species switches, reset, AddKnownItem & forwarder (5 functions, 221 B)
    ("wizard_voice_to_species_0x00505b40", 0x00505B40, "5183f9037720ff248d6c5b500033c059c3b81800000059c3b81900000059c3b81a00000059c38b44240059c3"),
    ("wizard_species_to_voice_0x00505b80", 0x00505B80, "5183f91a772833c08a81c85b5000ff2485b45b500033c059c3b80100000059c3b80200000059c3b80300000059c38b44240059c3"),
    ("wizard_reset_base_spells_0x00509bc0", 0x00509BC0, "33c089816c050000898178010000c3"),
    ("wizard_add_known_item_25_0x00590bd0", 0x00590BD0, "538b5c2408565733c033d28db98c0000008b373bf3741b83feff740f4283c70483fa197cec5f5e5bc20400899c918c0000005f5eb8010000005bc20400"),
    ("wizard_append_bytes_926_0x005925c0", 0x005925C0, "56578b7c241033f685ff7e2053558b6c24148d992609000033c08bcb8a042e50e82bddffff463bf77cee5d5b5f5ec20800"),
    # Group B: WizardPool 80-slot (stride 0x93a) find/count/reset scans (7 functions, 369 B)
    ("wizard_pool_find_free_0x00593ba0", 0x00593BA0, "33c0833900740c4081c13a09000083f8507cef83f850750383c8ffc3"),
    ("wizard_pool_reset_all_80_0x00593be0", 0x00593BE0, "56578bf1bf500000008bcee810eaffff81c63a0900004f75f05f5ec3"),
    ("wizard_pool_find_alive_by_name_0x00593ff0", 0x00593FF0, "53558bc1565733ed8d780c8b4ffc85c975338b7424148bd78a0a8ad93a0e751c84db74148a4a018ad93a4e01750e83c20283c60284db75e033d2eb051bd283daff85d27413053a09000081c73a0900004583fd507cb533c05f5e5d5bc20400"),
    ("wizard_pool_find_any_by_name_0x00594050", 0x00594050, "53558bc1565733ed8d780c8b7424148bd78a0a8ad93a0e751c84db74148a4a018ad93a4e01750e83c20283c60284db75e033d2eb051bd283daff85d27413053a09000081c73a0900004583fd507cbc33c05f5e5d5bc20400"),
    ("wizard_pool_count_active_field38_0x00594200", 0x00594200, "568b74240833c0ba50000000833900740639713875014081c13a0900004a75ec5ec20400"),
    ("wizard_pool_count_active_flag08_field38_0x00594230", 0x00594230, "568b74240833c05783c108ba500000008b79f885ff740b397130750683390074014081c13a0900004a75e55f5ec20400"),
    ("wizard_pool_find_active_by_id88_0x00594260", 0x00594260, "8b5424048bc185d27c1f33c98338007408399088000000740b41053a09000083f9507ce883f950750233c0c20400"),
    # Group C: WorldObjQueue 32x16 B ctor/clear/peek/push (4 functions, 155 B)
    ("world_obj_queue_ctor_0x004c1d40", 0x004C1D40, "568bf16800020000e8035b0d00890633c083c4048946048946088bc65ec3"),
    ("world_obj_queue_clear_0x004c1d70", 0x004C1D70, "33c0894104894108c3"),
    ("world_obj_queue_peek_first_0x004c1d80", 0x004C1D80, "8b410485c07e298b018b542404568b3089328b70048972048b70088972085e8b400c89420cb801000000894108c2040033c0c20400"),
    ("world_obj_queue_push_0x004c1e10", 0x004C1E10, "8b410483f8207d328b1156c1e00403c28b5424088b3289308b72048970048b72088970085e8b520c89500c8b410440894104b801000000c2040033c0c20400"),
    # Group D: BattleSetup, MItems.cfg dirty-reload, campaign progression helpers & no-op (6 functions, 167 B)
    ("battle_setup_set_field65_0x004a9ca0", 0x004A9CA0, "8b442404894165c20400"),
    ("int_array_iter_next_0x004bc7a0", 0x004BC7A0, "8b118b41043bd07d0b8b410c428b4490fc8911c383c8ffc3"),
    ("campaign_progress_zero_init_0x004c3600", 0x004C3600, "8bd157b93601000033c08bfac7827805000000000000f3ab8bc25fc3"),
    ("noop_ret_0c_0x00553a30", 0x00553A30, "c20c00"),
    ("wizard_spell_slots_reset_0x005755d0", 0x005755D0, "8bd157b93f00000083c8ff8dbab4000000f3abb91900000083c8ff8dbab001000081c284000000f3ab33c05f8902894204894208c3"),
    ("mitems_flush_dirty_cfg_0x00578c90", 0x00578C90, "a194105f0085c07427ba084c6f00b9aca35d00e8c8bfffff85c0750ab9aca35d00e82a58f2ffc70594105f0000000000c3"),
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


def wizard_voice_to_species(voice: int) -> int:
    """Exact 0x00505b40: {0,1,2,3} -> {0,24,25,26}; other values pass through unchanged."""
    mapping = {0: 0, 1: 24, 2: 25, 3: 26}
    return mapping.get(voice, voice)


def wizard_species_to_voice(species: int) -> int:
    """Exact 0x00505b80: {0,24,25,26} -> {0,1,2,3}; other values pass through unchanged."""
    mapping = {0: 0, 24: 1, 25: 2, 26: 3}
    return mapping.get(species, species)


def wizard_add_known_item(slots: list[int], item_id: int) -> bool:
    """Exact 0x00590bd0: scan 25 slots (+0x8c) for existing item_id (return True) or first -1."""
    for i in range(min(len(slots), WIZARD_KNOWN_ITEM_SLOTS)):
        if slots[i] == item_id:
            return True
        if slots[i] == -1:
            slots[i] = item_id
            return True
    return False


@dataclass
class WizardPoolEntry:
    active: int = 0   # +0x00
    flag08: int = 0   # +0x08
    name: str = ""    # +0x0c
    field38: int = 0  # +0x38
    id88: int = -1    # +0x88


class WizardPoolModel:
    def __init__(self, entries: Sequence[WizardPoolEntry] | None = None) -> None:
        self.entries: list[WizardPoolEntry] = list(entries) if entries is not None else [
            WizardPoolEntry() for _ in range(WIZARD_POOL_CAPACITY)
        ]
        while len(self.entries) < WIZARD_POOL_CAPACITY:
            self.entries.append(WizardPoolEntry())

    def find_first_free(self) -> int:
        """Exact 0x00593ba0: first slot in 0..79 with active == 0, else -1."""
        for i in range(WIZARD_POOL_CAPACITY):
            if self.entries[i].active == 0:
                return i
        return -1

    def reset_all(self) -> None:
        """Exact 0x00593be0: reset all 80 slots."""
        for i in range(WIZARD_POOL_CAPACITY):
            self.entries[i] = WizardPoolEntry()

    def find_alive_by_name(self, name: str) -> int | None:
        """Exact 0x00593ff0: first slot in 0..79 with flag08 == 0 and name == target."""
        for i in range(WIZARD_POOL_CAPACITY):
            e = self.entries[i]
            if e.flag08 == 0 and e.name == name:
                return i
        return None

    def find_any_by_name(self, name: str) -> int | None:
        """Exact 0x00594050: first slot in 0..79 with name == target."""
        for i in range(WIZARD_POOL_CAPACITY):
            if self.entries[i].name == name:
                return i
        return None

    def count_active_by_field38(self, value: int) -> int:
        """Exact 0x00594200: count slots with active != 0 and field38 == value."""
        return sum(
            1 for e in self.entries[:WIZARD_POOL_CAPACITY]
            if e.active != 0 and e.field38 == value
        )

    def count_active_flag08_by_field38(self, value: int) -> int:
        """Exact 0x00594230: count slots with active != 0, field38 == value, and flag08 != 0."""
        return sum(
            1 for e in self.entries[:WIZARD_POOL_CAPACITY]
            if e.active != 0 and e.field38 == value and e.flag08 != 0
        )

    def find_active_by_id88(self, target_id: int) -> int | None:
        """Exact 0x00594260: None if target_id < 0, else first active slot with id88 == target_id."""
        if target_id < 0:
            return None
        for i in range(WIZARD_POOL_CAPACITY):
            e = self.entries[i]
            if e.active != 0 and e.id88 == target_id:
                return i
        return None


@dataclass
class WorldObjQueueModel:
    items: list[tuple[int, int, int, int]] = field(default_factory=list)
    cursor: int = 0

    def clear(self) -> None:
        """Exact 0x004c1d70."""
        self.items.clear()
        self.cursor = 0

    def peek_first(self) -> tuple[int, int, int, int] | None:
        """Exact 0x004c1d80: copies slot 0 and sets cursor = 1 when count > 0."""
        if not self.items:
            return None
        self.cursor = 1
        return self.items[0]

    def push(self, item: tuple[int, int, int, int]) -> bool:
        """Exact 0x004c1e10: appends up to 32 (0x20) 16-byte items."""
        if len(self.items) >= WORLD_OBJ_QUEUE_CAPACITY:
            return False
        self.items.append(item)
        return True


def int_array_iter_next(data: Sequence[int], cursor_box: list[int]) -> int:
    """Exact 0x004bc7a0: returns next int32 or -1 at end."""
    if cursor_box[0] >= len(data):
        return -1
    val = data[cursor_box[0]]
    cursor_box[0] += 1
    return val


def wizard_spell_slots_reset() -> tuple[list[int], list[int], list[int]]:
    """Exact 0x005755d0: 63 (-1) talisman slots, 25 (-1) known-item slots, 3 (0) alignment counts."""
    return [-1] * WIZARD_TALISMAN_ASSIGN_SLOTS, [-1] * WIZARD_KNOWN_ITEM_SLOTS, [0, 0, 0]


def mitems_flush_dirty(
    dirty_flag: list[bool],
    save_fn: Callable[[str], bool],
    on_error_fn: Callable[[str], None],
) -> bool:
    """Exact 0x00578c90: if dirty, saves cfg\\MItems.cfg, invokes fallback on False, clears dirty."""
    if not dirty_flag[0]:
        return False
    if not save_fn("cfg\\MItems.cfg"):
        on_error_fn("cfg\\MItems.cfg")
    dirty_flag[0] = False
    return True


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

    jt_voice = list(struct.unpack_from("<4I", data, _va_to_raw(secs, 0x00505B6C)))
    idx_species = list(data[_va_to_raw(secs, 0x00505BC8) : _va_to_raw(secs, 0x00505BC8) + 27])
    mitems_str = (
        data[_va_to_raw(secs, 0x005DA3AC) : _va_to_raw(secs, 0x005DA3AC) + 32]
        .split(b"\x00")[0]
        .decode("ascii", errors="replace")
    )
    tables_ok = (
        jt_voice == [0x00505B4D, 0x00505B51, 0x00505B58, 0x00505B5F]
        and idx_species == [0] + [4] * 23 + [1, 2, 3]
        and mitems_str == "cfg\\MItems.cfg"
    )

    return {
        "ok": (sha == EXPECTED_CHAOS_EXE_SHA256) and all_ok and tables_ok,
        "chaos_exe_sha256": sha,
        "sha256_match": sha == EXPECTED_CHAOS_EXE_SHA256,
        "verified_function_count": len(ANCHOR_SPECS),
        "verified_byte_count": total_bytes,
        "tables": {
            "voice_jump_table_ok": jt_voice == [0x00505B4D, 0x00505B51, 0x00505B58, 0x00505B5F],
            "species_index_table_ok": idx_species == [0] + [4] * 23 + [1, 2, 3],
            "mitems_path": mitems_str,
            "ok": tables_ok,
        },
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
