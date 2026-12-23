#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch 4 <100 B combat, status, saved-cell, overlay & order accessors (12 functions, 292 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

ANIM_SET_STRIDE = 0x114  # 276 B: ((3*i << 3) - i) * 3 * 4 = 23 * 3 * 4
HIT_OVERLAY_CONFIG_OFFSET = 0x2F0  # offset inside [0x006898d0]
NAV_REGION_STRIDE = 0x294  # 660 B per NavRegion entry
NAV_REGION_FIELD_210 = 0x210  # dword cleared by 0x00542ca0
GLOBAL_PRIMARY_SELECTED_VA = 0x006E9848
GLOBAL_NAV_REGION_MANAGER_VA = 0x006EAF08

# Full-body byte anchors for all 12 Batch 4 <100 B combat/status/overlay/order helpers (292 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "anim_asset_set_sprite_collection_0x00464b90",
        0x00464B90,
        "8b442404898110010000c20400",
    ),
    (
        "creature_get_primary_selected_0x005075a0",
        0x005075A0,
        "a148986e00c3",
    ),
    (
        "creature_is_target_in_melee_reach_current_tile_0x0050bd40",
        0x0050BD40,
        "8b41108b510c508b4108528b54240c5052e80a000000c20400",
    ),
    (
        "creature_get_facing_0x005155d0",
        0x005155D0,
        "8b8108060000c3",
    ),
    (
        "creature_set_block7c_flag_0x005183e0",
        0x005183E0,
        "8b44240489417cc20400",
    ),
    (
        "creature_set_flag69c_and_reset_nav_regions_0x0051bc90",
        0x0051BC90,
        "8b44240485c089819c060000740ab908af6e00e8f86f0200c20400",
    ),
    (
        "creature_get_overlay_mode_7cd_0x0051fef0",
        0x0051FEF0,
        "8b81cd070000c3",
    ),
    (
        "creature_matches_saved_cell_96b_0x00520650",
        0x00520650,
        "8b816b0900008b5424043bc275218b916f0900008b4424083bd075138b817309"
        "00008b4c240c3bc17505b001c20c0032c0c20c00",
    ),
    (
        "creature_start_spell_hit_overlay_859_0x00522830",
        0x00522830,
        "a1d09868005356578db8f00200008bf18b15a09468008b4f048d9e590800008d"
        "0449c1e0032bc18d0c408d048a8bcb50e83b24f4ff8b0f6a00518bcbe83f24f4"
        "ffc78689080000010000005f5e5bc3",
    ),
    (
        "creature_pool_reset_occupancy_cursor_0x0052b0b0",
        0x0052B0B0,
        "8b81940000008b0089819c000000c3",
    ),
    (
        "nav_region_manager_reset_all_field210_0x00542ca0",
        0x00542CA0,
        "8b11568b710833c085f67e1a81c210020000c702000000008b71084081c29402"
        "00003bc67cec5ec3",
    ),
    (
        "order_presentation_stack_get_top_0x0054de10",
        0x0054DE10,
        "8b81800000008b448104c3",
    ),
]


@dataclass
class AnimAsset:
    """Reference model for AnimAsset::SetSpriteCollection (0x00464b90)."""

    sprite_collection_110: int = 0

    def set_sprite_collection(self, sprite_bag_ptr: int) -> None:
        """Exact 0x00464b90: stores arg0 into [this+0x110]."""
        self.sprite_collection_110 = sprite_bag_ptr & 0xFFFFFFFF


@dataclass
class NavRegion:
    """Single NavRegion entry (stride 0x294) inside NavRegionManager (0x006eaf08)."""

    field_210: int = 0
    other_tag: int = 0


@dataclass
class NavRegionManager:
    """Reference model for NavRegionManager::ResetAllRegionField210 (0x00542ca0)."""

    regions: list[NavRegion] = field(default_factory=list)
    reported_count: int | None = None

    def reset_all_field_210(self) -> int:
        """Exact 0x00542ca0: if count <= 0 no-op; else zero [region + 0x210] for i in 0..count-1."""
        count = len(self.regions) if self.reported_count is None else self.reported_count
        if count <= 0:
            return 0
        cleared = 0
        for i in range(count):
            self.regions[i].field_210 = 0
            cleared += 1
        return cleared


@dataclass
class AnimController:
    """Reference model for Creature +0x859 spell-hit overlay AnimController."""

    anim_set_ptr_1c: int = 0
    sequence_id_00: int = 0
    play_arg_flag: int = 0
    call_log: list[tuple[str, tuple[int, ...]]] = field(default_factory=list)

    def set_anim_set(self, anim_set_ptr: int) -> None:
        """0x00464ca0: stores anim_set_ptr into [this+0x1c]."""
        self.anim_set_ptr_1c = anim_set_ptr & 0xFFFFFFFF
        self.call_log.append(("0x00464ca0", (self.anim_set_ptr_1c,)))

    def play_sequence(self, seq_id: int, flag: int) -> None:
        """0x00464cb0: initializes sequence seq_id with arg1=flag."""
        self.sequence_id_00 = seq_id
        self.play_arg_flag = flag
        self.call_log.append(("0x00464cb0", (seq_id, flag)))


@dataclass
class OrderPresentationStack:
    """Reference model for Creature+0xbf3 presentation stack (0x0054dad0/0x0054dba0/0x0054de10)."""

    default_slot_04: int = 0
    entries: list[int] = field(default_factory=list)

    def get_top_entry(self) -> int:
        """Exact 0x0054de10: reads [this + 4*[this+0x80] + 0x4].

        0x0054dad0 pushes slot k at [this + 0x8 + 4*k] and increments [this+0x80],
        so count==0 reads [this+0x4] and count>0 reads entries[count - 1].
        """
        count = len(self.entries)
        if count == 0:
            return self.default_slot_04
        return self.entries[count - 1]


@dataclass
class CreatureState:
    """Reference model for Batch 4 Creature accessors & helpers."""

    tile_x_08: int = 0
    tile_y_0c: int = 0
    tile_z_10: int = 0
    block_flag_7c: int = 0
    facing_608: int = 0
    flag_69c: int = 0
    overlay_mode_7cd: int = 0
    hit_overlay_anim_859: AnimController = field(default_factory=AnimController)
    hit_overlay_active_889: int = 0
    saved_cell_x_96b: int = 0
    saved_cell_y_96f: int = 0
    saved_cell_z_973: int = 0
    order_stack_bf3: OrderPresentationStack = field(
        default_factory=OrderPresentationStack
    )

    def is_target_in_melee_reach_at_current_tile(
        self,
        target: Any,
        reach_from_fn: Callable[[Any, int, int, int], int],
    ) -> int:
        """Exact 0x0050bd40: forwards (target, this->x, this->y, this->z) to 0x0050bd60."""
        return reach_from_fn(target, self.tile_x_08, self.tile_y_0c, self.tile_z_10)

    def get_facing(self) -> int:
        """Exact 0x005155d0: returns [this+0x608]."""
        return self.facing_608

    def set_block_7c_flag(self, value: int) -> None:
        """Exact 0x005183e0: stores value into [this+0x7c]."""
        self.block_flag_7c = value

    def set_flag_69c_and_maybe_reset_nav_regions(
        self, value: int, nav_mgr: NavRegionManager
    ) -> bool:
        """Exact 0x0051bc90 -> 0x00542ca0: stores [this+0x69c]=value; if nonzero calls 0x00542ca0."""
        self.flag_69c = value
        if value != 0:
            nav_mgr.reset_all_field_210()
            return True
        return False

    def get_overlay_mode_7cd(self) -> int:
        """Exact 0x0051fef0: returns [this+0x7cd]."""
        return self.overlay_mode_7cd

    def matches_saved_cell_96b(self, x: int, y: int, z: int) -> bool:
        """Exact 0x00520650: compares (x, y, z) against (+0x96b, +0x96f, +0x973)."""
        return (
            self.saved_cell_x_96b == x
            and self.saved_cell_y_96f == y
            and self.saved_cell_z_973 == z
        )

    def start_spell_hit_overlay_859(
        self,
        anim_table_base_6894a0: int,
        anim_index_2f0: int,
        anim_set_index_2f4: int,
    ) -> int:
        """Exact 0x00522830: binds anim_set at base + idx*0x114, plays anim_index_2f0 (arg1=0), sets +0x889=1."""
        # Replicate exact x86 address arithmetic: (((3*i) << 3) - i) * 3 * 4 == i * 0x114
        eax = (anim_set_index_2f4 + 2 * anim_set_index_2f4) << 3
        eax -= anim_set_index_2f4
        ecx = eax + 2 * eax
        anim_set_ptr = (anim_table_base_6894a0 + 4 * ecx) & 0xFFFFFFFF
        assert anim_set_ptr == (
            (anim_table_base_6894a0 + anim_set_index_2f4 * ANIM_SET_STRIDE) & 0xFFFFFFFF
        )
        self.hit_overlay_anim_859.set_anim_set(anim_set_ptr)
        self.hit_overlay_anim_859.play_sequence(anim_index_2f0, 0)
        self.hit_overlay_active_889 = 1
        return anim_set_ptr


@dataclass
class ListNode:
    """Minimal intrusive/MSVC std::list node (first dword = next pointer)."""

    node_id: int
    next_node: ListNode | None = None


@dataclass
class CreaturePoolCursor:
    """Reference model for CreaturePool::ResetOccupancyListCursor (0x0052b0b0)."""

    sentinel_94: ListNode
    cursor_9c: ListNode | None = None

    def reset_cursor(self) -> ListNode | None:
        """Exact 0x0052b0b0: [this+0x9c] = *([this+0x94])."""
        self.cursor_9c = self.sentinel_94.next_node
        return self.cursor_9c


def get_primary_selected_creature(global_6e9848: int) -> int:
    """Exact 0x005075a0: returns dword [0x006e9848]."""
    return global_6e9848 & 0xFFFFFFFF


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    errors: list[str] = []

    if sha256 != EXPECTED_CHAOS_EXE_SHA256:
        errors.append(
            f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
        )

    anchors: dict[str, dict[str, Any]] = {}
    total_bytes = 0
    for name, va, expected_hex in ANCHOR_SPECS:
        expected = bytes.fromhex(expected_hex)
        total_bytes += len(expected)
        raw_off = TEXT_RAW_START + (va - TEXT_VA_START)
        actual = data[raw_off : raw_off + len(expected)]
        ok = actual == expected
        anchors[name] = {"va": f"0x{va:08x}", "length": len(expected), "ok": ok}
        if not ok:
            errors.append(
                f"anchor {name} at 0x{va:08x} mismatch: got {actual.hex()}, expected {expected_hex}"
            )

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "total_anchor_bytes": total_bytes,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Verify static PE32 full-body anchors for Batch 4 combat, status, "
            "saved-cell, overlay & order <100 B accessors (12 functions, 292 B)."
        )
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem media directory",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any binary anchor check fails",
    )
    args = parser.parse_args(argv)

    pe_report = verify_pe32_binary(args.media / "Chaos.exe")
    report = {"ok": pe_report["ok"], "pe32": pe_report}
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
