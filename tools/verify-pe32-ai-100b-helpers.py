#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch R1 100-249 B AI brain & snapshot helpers (13 functions, 2,032 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Sequence

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

WIZARD_SPECIES_IDS: frozenset[int] = frozenset({0, 24, 25, 26})
MAP_CELL_SIZE = 12
FOOTPRINT_DESC_BYTES = 22

# Full-body byte anchors for all 13 Batch R1 100-249 B AI functions (2,032 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "owner_group_reset_cursors_recursive_0x00407b10",
        0x00407B10,
        "558b2d4c855d00568bf1b801010101c7054c855d00000000008d4e4157890189"
        "41048bcee8e7fdffff8bf88b44be498b4e2d3bc174258b0883c00485c98944be"
        "4974208b413585c074158b9189000000a14c855d003bd07d06ebd033c9eb0485"
        "c9750985c9c6443741017407e88fffffffebb85f892d4c855d005e5dc3",
    ),
    (
        "owner_group_has_wounded_wizard_0x0040ac70",
        0x0040AC70,
        "5356578bf9e8a6ccffff8bd88bcf53e86ccdffff85c074488b88ac0000008b09"
        "85c9740f83f918740a83f919740583f91a75218bb0e40000008bc8e840c90f00"
        "8bc8b856555555f7e98bc2c1e81f03d03bf27612538bcfe824cdffff85c075b8"
        "5f5e32c05bc3538bcfe812cdffff85c0740c538bcfe806cdffff85c075f45f5e"
        "b0015bc3",
    ),
    (
        "owner_brain_build_owned_group_0x0040f910",
        0x0040F910,
        "53568bd9e877a000008bf0b8a02a410033c9a368ef6d00a158ef6d00890d60ef"
        "6d00890d6cef6d00b958ef6d00a364ef6d00e8c9ad110085c0747f558b6c2410"
        "5739a874010000755a508bcbe8afa000008b4e358944241485c975478b483985"
        "c975408b462d8b7e298d4e258d542414526a0150e8b7a9010033c08d4e498a54"
        "064184d2750d8b56292bd7c1fa02c1e20201114083c10483f8087ce28b442414"
        "897039b958ef6d00e853ad110085c075905f8bc65d5e5bc204008bc65e5bc204"
        "00",
    ),
    (
        "creature_check_boundary_at_pos_0x004149f0",
        0x004149F0,
        "8a812307000083ec3084c05657750d83b9ec0500000e740433d2eb05ba010000"
        "008b81ac0000008d7c2420c6442418008854241d8b700c8d542420897424088b"
        "70088b40448974240c8bb1040100008b89a800000089742410894c2419b90500"
        "00008d7424088944241452f3a5518d44244c8bcc5066a5e854a4ffff518d5424"
        "4c8bcc52e8579effff518d44244c8bcc50e83a98ffffb990546c00e810f70d00"
        "5f5e83c430c20c00",
    ),
    (
        "ai_task_spell_range_at_cell_ptr_0x00415220",
        0x00415220,
        "83ec0833c0568944240889442404a1dc546c00572bc8b8abaaaa2af7e9d1fa8b"
        "c28d4c2408c1e81f03d08bf28bc699f73da0546c008bf82b34bdc2b86c008bc6"
        "99f73d94546c0050e873e0ffff8b0c8542b96c0089442408a194546c002bf179"
        "0603f078fceb0a3bf072062bf03bf073fa518d54240c8bc4518bcc8974241452"
        "8938e82996ffff8d442414518bcc50e80c90ffffe8470000005f5e83c408c21c"
        "00",
    ),
    (
        "ai_task_has_clear_sky_column_0x00415550",
        0x00415550,
        "83ec1833c0568bf139860c020000740932c05e83c418c21c008b560c89442410"
        "8844241489442415884424198d442404b9010000005051894c240c894c241089"
        "4c24148bcc52e81599ffff8b4608518bcc50e8f992ffff8b5604518bcc52e8dd"
        "8cffffa180175e0051488bcc50e8ee98ffff8b5608518bcc52e8d292ffff8b46"
        "04518bcc50e8b68cffffb990546c00e8bcf50d00f7d81bc05e4083c418c21c00",
    ),
    (
        "owner_brain_rebuild_from_pool_0x00416b80",
        0x00416B80,
        "568bf1e838efffff8bcee821ebffffb8a02a410033c9a368ef6d00a158ef6d00"
        "890d60ef6d00890d6cef6d00a364ef6d008b062bc1744b48756cb958ef6d00e8"
        "4c3b110085c0745e8b88ac0000008b0985c9740f83f918740a83f919740583f9"
        "1a750f8b487c85c97508508bcee89ef9ffffb958ef6d00e8143b110085c075c8"
        "5ec3b958ef6d00e8043b110085c07416508bcee878f9ffffb958ef6d00e8ee3a"
        "110085c075ea5ec3",
    ),
    (
        "owner_brain_remove_tracked_task_0x00416ca0",
        0x00416CA0,
        "83ec0c8b442410535556578d701f8db9ba000000894c2414568bcfe8807b0100"
        "568bcf8be8e8467901008bd83bdd895c2410740f8d4c2410e823700100396c24"
        "1075f1558d4c241c53518bcfe8ff4901008b542414568dbac31d01008bcfe83d"
        "7b0100568bcf8bd8e8037901008bf03bf389742410740f8d4c2410e8e06f0100"
        "395c241075f1538d44241c56508bcfe8bc4901008b7424208b462385c07c0b50"
        "b998386c00e8d60206008b4e0885f6c741050000000074108bcee8f112000056"
        "e80b0b180083c4045f5e5d5b83c40cc20400",
    ),
    (
        "owner_obs_snapshot_init_defaults_0x00418a90",
        0x00418A90,
        "8bc156be1000000033c98d5014894a0c894a08894a04890a894a14c742180500"
        "000083c21c4e75e58988d80100008988d401000089481089480c894808894804"
        "89088988000200008988fc0100008988f80100008988f40100008988f0010000"
        "8988ec0100008988e80100008988e40100008988e00100008988dc0100008988"
        "080200008988040200005ec3",
    ),
    (
        "owner_obs_snapshot_zero_header_stats_0x00418cd0",
        0x00418CD0,
        "33c08981d80100008981d401000089411089410c894108894104890189810002"
        "00008981fc0100008981f80100008981f40100008981f00100008981ec010000"
        "8981e80100008981e40100008981e00100008981dc0100008981080200008981"
        "04020000c3",
    ),
    (
        "owner_danger_map_find_or_insert_0x004297f0",
        0x004297F0,
        "64a1000000006aff6846eb5b0050b8bc1c000064892500000000e8f127170056"
        "8bf18d4c241ce895c50d008b8424d01c00008b542414c78424c81c0000000000"
        "008994246c0e00008b088b442418898c24680e00008d4c241c518d8c24780e00"
        "00898424740e0000e803f3feff8d9424680e00008d44240c52508bcec68424d0"
        "1c000001e8570d00008b30c68424c81c0000008b4804894c24088d8c24740e00"
        "00e8dac60d008d4c241cc78424c81c0000ffffffffe8c6c60d008b8c24c01c00"
        "008d46105e64890d0000000081c4c81c0000c20400",
    ),
    (
        "map_cell_ptr_to_wrapped_coords_0x0043ff90",
        0x0043FF90,
        "8b542404568b714cb8abaaaa2a2bd6f7ead1fa8bc2c1e81f03d08bf28bc699f7"
        "79108b54241489022bb481326400008bc699f779048b1598546c0085c07d0603"
        "c278fceb0a3bc272062bc23bc273fa8b54241089028b9481b2640000a194546c"
        "002bf2790e03f078fc8b44240c89305ec210003bf072102bf03bf073fa8b4c24"
        "0c89315ec210008b54240c89325ec21000",
    ),
    (
        "creature_pack_footprint_descriptor_0x0044d970",
        0x0044D970,
        "8a812307000083ec1884c0750d83b9ec0500000e740433d2eb05ba010000008b"
        "81ac0000005657c6442418008b700c8854241d897424088b70088b4044897424"
        "0c8bb1040100008b89a8000000894424148b44242489742410894c2419b90500"
        "00008d7424088bf8f3a566a55f5e83c418c20400",
    ),
]


def has_wounded_wizard_below_third(
    members: Sequence[tuple[int, int, int]],
) -> bool:
    """Exact 0x0040ac70: returns True iff any wizard (species in {0,24,25,26}) has hp <= max_hp // 3."""
    for species, hp, max_hp in members:
        if species in WIZARD_SPECIES_IDS:
            # Signed integer division by 3 (`0x55555556` + sign fixup), unsigned `jbe`.
            third = int(max_hp / 3)
            if (hp & 0xFFFFFFFF) <= (third & 0xFFFFFFFF):
                return True
    return False


def brain_rebuild_selected_creatures(
    mode: int,
    active_creatures: Sequence[tuple[int, int, int]],
) -> list[int]:
    """Exact 0x00416b80: mode 0 selects all active creatures; mode 1 selects wizards with flag_7c == 0."""
    if mode == 0:
        return [cid for cid, _, _ in active_creatures]
    if mode == 1:
        return [
            cid
            for cid, species, flag_7c in active_creatures
            if species in WIZARD_SPECIES_IDS and flag_7c == 0
        ]
    return []


def build_owned_creature_group(
    owner_idx: int,
    active_creatures: Sequence[tuple[int, int]],
) -> list[int]:
    """Exact 0x0040f910: collects all active creature IDs whose +0x174 owner == owner_idx."""
    return [cid for cid, owner in active_creatures if owner == owner_idx]


def pack_creature_footprint(
    *,
    def_0c: int,
    def_08: int,
    creature_104: int,
    def_44: int,
    species_a8: int,
    flying_flag_723: int,
    action_5ec: int,
) -> dict[str, int]:
    """Exact 0x0044d970 & 0x004149f0 22-byte CreatureFootprint descriptor."""
    flying = 1 if (flying_flag_723 != 0 or action_5ec == 14) else 0
    return {
        "def_0c": def_0c,
        "def_08": def_08,
        "creature_104": creature_104,
        "def_44": def_44,
        "pad_10": 0,
        "species_a8": species_a8,
        "flying": flying,
    }


def has_clear_sky_column(blocked_20c: int, line_check_result: int) -> bool:
    """Exact 0x00415550: returns False if +0x20c != 0, else (line_check_result == 0)."""
    if blocked_20c != 0:
        return False
    return line_check_result == 0


def map_cell_ptr_to_wrapped_coords(
    cell_offset_bytes: int,
    map_w: int,
    map_h: int,
) -> tuple[int, int, int]:
    """Exact 0x0043ff90 & 0x00415220: decodes byte offset (stride 12) into wrapped (x, y, z)."""
    idx = cell_offset_bytes // MAP_CELL_SIZE
    plane = map_w * map_h
    z = idx // plane
    rem = idx - z * plane
    y = rem // map_w
    x = rem - y * map_w
    while y < 0:
        y += map_h
    while y >= map_h:
        y -= map_h
    while x < 0:
        x += map_w
    while x >= map_w:
        x -= map_w
    return x, y, z


@dataclass
class OwnerObservationSnapshotModel:
    """Exact 0x00418a90 (16 route-request slots + header/trailer) & 0x00418cd0 (header/trailer only)."""

    header5: list[int] = field(default_factory=lambda: [0] * 5)
    route_slots_16: list[dict[str, int]] = field(
        default_factory=lambda: [
            {"0x00": 0, "0x04": 0, "0x08": 0, "0x0c": 0, "0x14": 0, "0x18": 5}
            for _ in range(16)
        ]
    )
    trailer14: list[int] = field(default_factory=lambda: [0] * 14)

    def zero_header_and_stats(self) -> None:
        """Exact 0x00418cd0: zeroes +0x00..+0x10 and +0x1d4..+0x208, leaving route_slots_16 intact."""
        self.header5 = [0] * 5
        self.trailer14 = [0] * 14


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
        description="Verify static PE32 full-body anchors for Batch R1 100-249 B AI helpers (13 functions, 2,032 B)."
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
