#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch 5 <100 B overlay anim binders, lazy .SPR loaders, map-gen tiles & realm-map nodes (31 functions, 1,332 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

ANIM_SET_STRIDE = 0x114  # 276 B: (((3*i) << 3) - i) * 3 * 4
DESCRIPTOR_COUNT = 50
DESCRIPTOR_STRIDE = 0x3F  # 63 B
GRID_DIM = 5
GRID_CELL_STRIDE = 0x25  # 37 B (1 B occupied + 9 * 4 B dwords)
GRID_BASE_OFFSET = 0x39B4
SCORE_LIST_INITIAL_CAP = 10
SCORE_LIST_ENTRY_STRIDE = 0x108  # 264 B (33 * 8)
SCORE_LIST_ALLOC_BYTES = 0xA50  # 10 * 0x108 = 2640 B
VOXEL_TABLE_ENTRY_STRIDE = 12
PARTICLE_EMITTER_BASE_VTABLE = 0x005C73A8

# Exact (member_offset, anim_cfg_offset) table for the 6 identical 68 B binders.
OVERLAY_BINDER_TABLE: list[tuple[int, int, int]] = [
    (0x0052B360, 0x104, 0x1E0),
    (0x0052B3B0, 0x134, 0x620),
    (0x0052B400, 0x164, 0x630),
    (0x0052B450, 0x194, 0x640),
    (0x0052B4A0, 0x1C4, 0x650),
    (0x0052B4F0, 0x1F4, 0x360),
]

# Exact (fn_va, slot_va, string_va, expected_text) for the 3 lazy .SPR loaders.
LAZY_SPR_LOADERS: list[tuple[int, int, int, str]] = [
    (0x00549210, 0x006F2150, 0x005EB48C, r"SPRITES\FLYS.SPR"),
    (0x00549690, 0x006F2268, 0x005EB4A0, r"SPRITES\CURE.SPR"),
    (0x00549B00, 0x006F21E8, 0x005EB4B4, r"SPRITES\Subvert.SPR"),
]

# Full-body byte anchors for all 31 Batch 5 <100 B functions (1,332 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    # Group A: Overlay anim binders, lazy .SPR loaders, particle/world-cell accessors (14 funcs, 611 B)
    (
        "effect_is_light_affected_0x0049a5f0",
        0x0049A5F0,
        "8b41288b49248d04408b448110c3",
    ),
    (
        "cursor_widget_set_field0c_0x004a5850",
        0x004A5850,
        "8b44240489410cc20400",
    ),
    (
        "creature_pool_bind_overlay_104_0x0052b360",
        0x0052B360,
        "a1d098680056578db9040100008b88e40100008db0e00100008b15a09468008d"
        "0449c1e0032bc18d0c408d048a8bcf50e80b99f3ff8b0e6a00518bcfe80f99f3"
        "ff5f5ec3",
    ),
    (
        "creature_pool_bind_overlay_134_0x0052b3b0",
        0x0052B3B0,
        "a1d098680056578db9340100008b88240600008db0200600008b15a09468008d"
        "0449c1e0032bc18d0c408d048a8bcf50e8bb98f3ff8b0e6a00518bcfe8bf98f3"
        "ff5f5ec3",
    ),
    (
        "creature_pool_bind_overlay_164_0x0052b400",
        0x0052B400,
        "a1d098680056578db9640100008b88340600008db0300600008b15a09468008d"
        "0449c1e0032bc18d0c408d048a8bcf50e86b98f3ff8b0e6a00518bcfe86f98f3"
        "ff5f5ec3",
    ),
    (
        "creature_pool_bind_overlay_194_0x0052b450",
        0x0052B450,
        "a1d098680056578db9940100008b88440600008db0400600008b15a09468008d"
        "0449c1e0032bc18d0c408d048a8bcf50e81b98f3ff8b0e6a00518bcfe81f98f3"
        "ff5f5ec3",
    ),
    (
        "creature_pool_bind_overlay_1c4_0x0052b4a0",
        0x0052B4A0,
        "a1d098680056578db9c40100008b88540600008db0500600008b15a09468008d"
        "0449c1e0032bc18d0c408d048a8bcf50e8cb97f3ff8b0e6a00518bcfe8cf97f3"
        "ff5f5ec3",
    ),
    (
        "creature_pool_bind_overlay_1f4_0x0052b4f0",
        0x0052B4F0,
        "a1d098680056578db9f40100008b88640300008db0600300008b15a09468008d"
        "0449c1e0032bc18d0c408d048a8bcf50e87b97f3ff8b0e6a00518bcfe87f97f3"
        "ff5f5ec3",
    ),
    (
        "particle_emitter_base_dtor_0x00546cd0",
        0x00546CD0,
        "c701a8735c00c3",
    ),
    (
        "ensure_flys_spr_loaded_0x00549210",
        0x00549210,
        "a150216f0085c075116a02688cb45e00b950216f00e8e6400300c3",
    ),
    (
        "ensure_cure_spr_loaded_0x00549690",
        0x00549690,
        "a168226f0085c075116a0268a0b45e00b968226f00e8663c0300c3",
    ),
    (
        "ensure_subvert_spr_loaded_0x00549b00",
        0x00549B00,
        "a1e8216f0085c075116a0268b4b45e00b9e8216f00e8f6370300c3",
    ),
    (
        "realm_viewer_has_other_eligible_wizard_at_region_0x0054e6d0",
        0x0054E6D0,
        "5355568bb10401000032c033d285f6577e318b7c24188b5c241481c1cc0f0000"
        "3bd7740e8ba980fdffff85ed74043919740f4283c1043bd67ce65f5e5d5bc208"
        "00b0015f5e5d5bc20800",
    ),
    (
        "health_bar_set_screen_position_0x0058f7d0",
        0x0058F7D0,
        "8b4424048b54240889410889510cc20800",
    ),
    # Group B: Terrain-generator tile reset/select/rotate & map-gen helpers (8 funcs, 403 B)
    (
        "map_set_region_params_0x004f3210",
        0x004F3210,
        "8b4424048b5424088981000800008991fc070000c20800",
    ),
    (
        "terrain_gen_reset_descriptors_50_0x0052d320",
        0x0052D320,
        "8d41305683c9ffbe3200000033d28948fc881088500189480289500689480a89"
        "480e89481289481689481e89482689482a89482e89483289483688503a83c03f"
        "4e75cb5ec3",
    ),
    (
        "terrain_gen_reset_carry_0x0052d400",
        0x0052D400,
        "83c8ffc781a03900000000000089819839000089819c3900008981a439000089"
        "81a83900008981ac3900008981b0390000c3",
    ),
    (
        "terrain_gen_reset_grid_cell_0x0052d480",
        0x0052D480,
        "8b4424048b5424088d148203c203c88d14c08d049183c9ffc680b43900000089"
        "88b53900008988b93900008988bd3900008988c13900008988c53900008988c9"
        "3900008988cd3900008988d13900008988d5390000c20800",
    ),
    (
        "terrain_gen_load_descriptor_to_carry_0x0052f3a0",
        0x0052F3A0,
        "8b542404568bc2c1e0062bc203c18b702c89919c39000089b1983900008b5056"
        "8991a43900008b505a8991a83900008b505e8991ac3900008b40628981b03900"
        "005ec20400",
    ),
    (
        "terrain_gen_rotate_carry_cw_0x00531880",
        0x00531880,
        "8b44240485c07e55578bd08bb9ac3900008b81b039000089b9b03900008bb9a8"
        "39000089b9ac3900008bb9a43900008981a43900008b81a039000083f80389b9"
        "a8390000750cc781a039000000000000eb07408981a03900004a75af5fc20400",
    ),
    (
        "terrain_gen_dtor_noop_0x00532d70",
        0x00532D70,
        "c3",
    ),
    (
        "terrain_gen_get_grid_base_0x00532d80",
        0x00532D80,
        "8d81b4390000c3",
    ),
    # Group C: Campaign realm-map .FP flag-path node helpers (3 funcs, 125 B)
    (
        "fp_flag_path_get_point_count_0x004a2c30",
        0x004A2C30,
        "8b4424048b448114c20400",
    ),
    (
        "fp_flag_path_release_slot_by_coords_0x004a2cb0",
        0x004A2CB0,
        "568b74240c578b7c240c33d28d41583978fc75043930740e4283c00883fa047c"
        "ee5f5ec208005f5ec744917400000000c20800",
    ),
    (
        "fp_flag_path_get_last_point_0x004a2cf0",
        0x004A2CF0,
        "8b81840000005683caff83ceff85c057741f8b7c2410538b59103bfb5b7d128b"
        "74b9348b54b91403f28b54f0f88b74f0fc8b44240c5f89108970045ec20800",
    ),
    # Group D: Screen-acquisition score list & blast-voxel table helpers (6 funcs, 193 B)
    (
        "blast_voxel_table_get_terrain_entry_0x004a0d10",
        0x004A0D10,
        "8b15086665008b442404568b720c3bc65e730c8b49108d04408d0481c204008b"
        "4110c20400",
    ),
    (
        "score_list_ctor_0x004a0d40",
        0x004A0D40,
        "568bf168500a0000e8336b0f0083c4048906c7460400000000c746080a000000"
        "8bc65ec3",
    ),
    (
        "score_list_get_item_0x004a0e10",
        0x004A0E10,
        "8b4424048b51043bc27c0533c0c204008bd0c1e20503d08b018d04d0c20400",
    ),
    (
        "score_list_clear_0x004a0e30",
        0x004A0E30,
        "8b41048b510803d0c7410400000000895108c3",
    ),
    (
        "score_list_dtor_0x004a0e50",
        0x004A0E50,
        "568bf18b06c746080000000050c7460400000000e8476b0f006a00c706000000"
        "00e83a6b0f0083c4085ec3",
    ),
    (
        "score_list_sum_scores_0x004a0e80",
        0x004A0E80,
        "8b510433c085d27e118b09568b3181c10801000003c64a75f35ec3",
    ),
]


# --- Group A reference models ---


def effect_is_light_affected(light_flags_by_type: list[int], effect_type: int) -> int:
    """Exact 0x0049a5f0: returns [cfgBase + type*12 + 0x10]."""
    return light_flags_by_type[effect_type]


def bind_overlay_anim(
    anim_table_base: int, seq_id: int, anim_set_idx: int
) -> tuple[int, int, int]:
    """Exact 0x0052b360..0x0052b4f0: computes anim_set_ptr = base + idx*0x114 and returns (ptr, seq_id, 0)."""
    eax = (anim_set_idx + 2 * anim_set_idx) << 3
    eax -= anim_set_idx
    ecx = eax + 2 * eax
    ptr = (anim_table_base + 4 * ecx) & 0xFFFFFFFF
    assert ptr == ((anim_table_base + anim_set_idx * ANIM_SET_STRIDE) & 0xFFFFFFFF)
    return ptr, seq_id, 0


@dataclass
class LazySpriteSlot:
    """Exact 0x00549210 / 0x00549690 / 0x00549b00 lazy .SPR loader."""

    path: str
    handle: int = 0
    load_calls: list[tuple[str, int]] = field(default_factory=list)

    def ensure_loaded(self, next_handle: int = 1) -> int:
        if self.handle == 0:
            self.load_calls.append((self.path, 2))
            self.handle = next_handle
        return self.handle


def realm_viewer_has_other_eligible_wizard(
    eligible_flags: list[int],
    wizard_regions: list[int],
    region_id: int,
    exclude_idx: int,
) -> bool:
    """Exact 0x0054e6d0: scans 0..count-1; true iff some i != exclude_idx has eligible[i]!=0 and region[i]==region_id."""
    count = len(wizard_regions)
    for i in range(count):
        if i == exclude_idx:
            continue
        if eligible_flags[i] == 0:
            continue
        if wizard_regions[i] == region_id:
            return True
    return False


# --- Group B reference models (TerrainGenerator) ---


@dataclass
class TerrainGenDescriptor:
    section: int = -1
    specific: int = 0
    special: int = 0
    placed: int = 0
    edges: list[int] = field(default_factory=lambda: [-1, -1, -1, -1])


@dataclass
class TerrainGenGridCell:
    occupied: int = 0
    dwords: list[int] = field(default_factory=lambda: [-1] * 9)


@dataclass
class TerrainGenCarry:
    section_3998: int = -1
    descriptor_399c: int = -1
    rotation_39a0: int = 0
    edges_39a4: list[int] = field(default_factory=lambda: [-1, -1, -1, -1])


class TerrainGeneratorModel:
    """Exact reference model for 0x0052d320, 0x0052d400, 0x0052d480, 0x0052f3a0, 0x00531880, 0x00532d70, 0x00532d80."""

    def __init__(self) -> None:
        self.descriptors = [TerrainGenDescriptor() for _ in range(DESCRIPTOR_COUNT)]
        self.carry = TerrainGenCarry()
        self.grid = [TerrainGenGridCell() for _ in range(GRID_DIM * GRID_DIM)]

    def reset_descriptors(self) -> None:
        """Exact 0x0052d320: resets all 50 stride-0x3f descriptors."""
        for d in self.descriptors:
            d.section = -1
            d.specific = 0
            d.special = 0
            d.placed = 0
            d.edges = [-1, -1, -1, -1]

    def reset_carry(self) -> None:
        """Exact 0x0052d400: zeroes rotation +0x39a0 and sets section/desc/4 edges to -1."""
        self.carry = TerrainGenCarry()

    def reset_grid_cell(self, col: int, row: int) -> int:
        """Exact 0x0052d480: clears 37-byte cell at (col*5 + row) * 0x25 from +0x39b4."""
        idx = col * GRID_DIM + row
        self.grid[idx] = TerrainGenGridCell(occupied=0, dwords=[-1] * 9)
        return GRID_BASE_OFFSET + idx * GRID_CELL_STRIDE

    def load_descriptor_to_carry(self, idx: int) -> None:
        """Exact 0x0052f3a0: copies descriptor[idx] section and 4 edges into carry."""
        d = self.descriptors[idx]
        self.carry.descriptor_399c = idx
        self.carry.section_3998 = d.section
        self.carry.edges_39a4 = list(d.edges)

    def rotate_carry_cw(self, steps: int) -> None:
        """Exact 0x00531880: rotates (N,E,S,W) clockwise `steps` times and increments phase +0x39a0 mod 4."""
        if steps <= 0:
            return
        for _ in range(steps):
            n, e, s, w = self.carry.edges_39a4
            self.carry.edges_39a4 = [w, n, e, s]
            if self.carry.rotation_39a0 == 3:
                self.carry.rotation_39a0 = 0
            else:
                self.carry.rotation_39a0 += 1

    def get_grid_base_offset(self) -> int:
        """Exact 0x00532d80: returns this + 0x39b4."""
        return GRID_BASE_OFFSET


# --- Group C reference models (.FP flag paths) ---


@dataclass
class FpFlagPathModel:
    """Exact reference model for 0x004a2c30, 0x004a2cb0, 0x004a2cf0."""

    path_count_10: int
    point_counts_14: list[int]
    point_offsets_34: list[int]
    flag_positions_54: list[tuple[int, int]]
    busy_flags_74: list[int]
    points_84: list[tuple[int, int]] | None

    def get_point_count(self, path_idx: int) -> int:
        """Exact 0x004a2c30: returns [this + 4*path_idx + 0x14]."""
        return self.point_counts_14[path_idx]

    def release_slot_by_coords(self, x: int, y: int) -> int | None:
        """Exact 0x004a2cb0: scans 4 slots at +0x54; clears first matching busy flag at +0x74."""
        for i in range(4):
            if self.flag_positions_54[i] == (x, y):
                self.busy_flags_74[i] = 0
                return i
        return None

    def get_last_point(self, path_idx: int) -> tuple[int, int]:
        """Exact 0x004a2cf0: returns (-1, -1) if points is null or path_idx >= path_count, else last point."""
        if self.points_84 is None or path_idx >= self.path_count_10:
            return (-1, -1)
        end_idx = self.point_offsets_34[path_idx] + self.point_counts_14[path_idx]
        return self.points_84[end_idx - 1]


# --- Group D reference models (BlastVoxelTable & ScoreList) ---


def blast_voxel_table_entry_addr(
    table_base_10: int, terrain_count: int, terrain_id: int
) -> int:
    """Exact 0x004a0d10: unsigned bounds check terrain_id < terrain_count -> base + id*12, else base."""
    u_id = terrain_id & 0xFFFFFFFF
    u_cnt = terrain_count & 0xFFFFFFFF
    if u_id >= u_cnt:
        return table_base_10
    return (table_base_10 + u_id * VOXEL_TABLE_ENTRY_STRIDE) & 0xFFFFFFFF


@dataclass
class ScoreListModel:
    """Exact reference model for 0x004a0d40, 0x004a0e10, 0x004a0e30, 0x004a0e50, 0x004a0e80."""

    buf_ptr: int = 0
    used_04: int = 0
    free_08: int = 0
    scores: list[int] = field(default_factory=list)
    freed_ptrs: list[int] = field(default_factory=list)

    @classmethod
    def construct(cls, allocated_buf: int) -> ScoreListModel:
        """Exact 0x004a0d40: allocates 0xa50 (10 * 0x108), used=0, free=10."""
        return cls(
            buf_ptr=allocated_buf,
            used_04=0,
            free_08=SCORE_LIST_INITIAL_CAP,
            scores=[],
        )

    def get_item_addr(self, idx: int) -> int:
        """Exact 0x004a0e10: returns 0 if idx >= used_04 (signed), else buf_ptr + idx * 0x108."""
        if idx >= self.used_04:
            return 0
        return (self.buf_ptr + idx * SCORE_LIST_ENTRY_STRIDE) & 0xFFFFFFFF

    def clear(self) -> None:
        """Exact 0x004a0e30: free_08 += used_04; used_04 = 0."""
        self.free_08 += self.used_04
        self.used_04 = 0

    def destroy(self) -> None:
        """Exact 0x004a0e50: zeroes counts, frees buf_ptr, zeroes buf_ptr, frees 0."""
        old_buf = self.buf_ptr
        self.free_08 = 0
        self.used_04 = 0
        self.freed_ptrs.append(old_buf)
        self.buf_ptr = 0
        self.freed_ptrs.append(0)

    def sum_scores(self) -> int:
        """Exact 0x004a0e80: sums dword[0] across used_04 entries (0 if used_04 <= 0)."""
        if self.used_04 <= 0:
            return 0
        return sum(self.scores[: self.used_04])


def _va_to_raw(data: bytes, va: int) -> int:
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", data, pe_off + 20)[0]
    img_base = struct.unpack_from("<I", data, pe_off + 24 + 28)[0]
    sec_off = pe_off + 24 + opt_sz
    for i in range(num_sec):
        o = sec_off + i * 40
        vsz, vaddr, rsz, rptr = struct.unpack_from("<IIII", data, o + 8)
        start = img_base + vaddr
        if start <= va < start + max(vsz, rsz):
            return rptr + (va - start)
    raise ValueError(f"VA 0x{va:08x} outside PE sections")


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

    spr_strings: dict[str, dict[str, Any]] = {}
    for fn_va, slot_va, str_va, expected_str in LAZY_SPR_LOADERS:
        raw_off = _va_to_raw(data, str_va)
        end = data.index(b"\x00", raw_off)
        actual_str = data[raw_off:end].decode("ascii", "replace")
        ok = actual_str == expected_str
        spr_strings[f"0x{fn_va:08x}"] = {
            "slot_va": f"0x{slot_va:08x}",
            "string_va": f"0x{str_va:08x}",
            "actual": actual_str,
            "expected": expected_str,
            "ok": ok,
        }
        if not ok:
            errors.append(
                f".SPR string at 0x{str_va:08x} mismatch: got {actual_str!r}, expected {expected_str!r}"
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
        "spr_strings": spr_strings,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Verify static PE32 full-body anchors for Batch 5 overlay anim binders, "
            "lazy .SPR loaders, map-gen tiles & realm-map <100 B helpers (31 functions, 1,332 B)."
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
