#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch 2 <100 B toroidal math & nav helpers (36 functions, 801 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
from dataclasses import dataclass
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

SUBTILES_PER_TILE = 32
NAV_REGION_STRIDE = 0x294  # 660 bytes
NAV_CORRIDOR_ENTRY_SIZE = 0x20  # 32 bytes

# Full-body byte anchors for all 36 Batch 2 toroidal math & nav <100 B helpers (801 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    # Group A: Toroidal coordinate & sub-tile/tile math primitives (28 functions, 544 B)
    (
        "toroidal_pos3d_sqdist_0x0040a710",
        0x0040A710,
        "56518b4c240c8bc489088d4c2418e87d5000008bf08b54240c518bc48d4c241c"
        "8910e8c95300008bc88b44241c8b5424102bc28bd10fafd10fafc08bce03c20f"
        "afce03c15ec21800",
    ),
    ("subtile_raw_sub_0x0040e7d0", 0x0040E7D0, "8bc12b442404c20400"),
    ("subtile_raw_sub_0x0040eda0", 0x0040EDA0, "8bc12b442404c20400"),
    (
        "subtile_y_wrap_0x0040fd90",
        0x0040FD90,
        "8b4424048b0d98546c0099c1e105f7f98bc285c07d0203c1c20400",
    ),
    (
        "subtile_x_assign_wrapped_0x004114c0",
        0x004114C0,
        "8b442404568b3594546c0099c1e605f7fe85d27c0889118bc15ec204008d0416"
        "5e89018bc1c20400",
    ),
    ("subtile_raw_sub_0x004114f0", 0x004114F0, "8bc12b442404c20400"),
    (
        "subtile_y_assign_wrapped_0x00411500",
        0x00411500,
        "8b442404568b3598546c0099c1e605f7fe85d27c0889118bc15ec204008d0416"
        "5e89018bc1c20400",
    ),
    ("coord_z_assign_0x00411530", 0x00411530, "8bc18b4c24048908c20400"),
    ("coord_get_0x00411540", 0x00411540, "8b01c3"),
    ("coord_get_0x00414860", 0x00414860, "8b01c3"),
    ("coord_get_0x00414870", 0x00414870, "8b01c3"),
    ("coord_get_0x00414880", 0x00414880, "8b01c3"),
    ("tile_coord_sub_from_0x00442090", 0x00442090, "8b4424042bc1c20400"),
    ("tile_coord_sub_from_0x004420a0", 0x004420A0, "8b4424042bc1c20400"),
    ("tile_x_zero_ctor_0x0048ebe0", 0x0048EBE0, "8bc1c70000000000c3"),
    (
        "tile_x_assign_wrapped_0x0048ebf0",
        0x0048EBF0,
        "8b5424048bc18b0d94546c0085d27d0903d178fc8910c204003bd172062bd13b"
        "d173fa8910c20400",
    ),
    ("tile_y_zero_ctor_0x0048ec20", 0x0048EC20, "8bc1c70000000000c3"),
    (
        "tile_y_assign_wrapped_0x0048ecc0",
        0x0048ECC0,
        "8b5424048bc18b0d98546c0085d27d0903d178fc8910c204003bd172062bd13b"
        "d173fa8910c20400",
    ),
    ("subtile_x_copy_assign_0x004e3b90", 0x004E3B90, "8bc18b4c24048b118910c20400"),
    (
        "subtile_x_wrapped_lt_0x004e3ba0",
        0x004E3BA0,
        "8b018b542404568b3594546c002bc299c1e605f7fe8bc285c07d0203c68bced1"
        "e93bc176022bc633d25e85c00f9cc28bc2c20400",
    ),
    ("subtile_x_sub_from_0x004e3be0", 0x004E3BE0, "8b4424042bc1c20400"),
    ("subtile_x_ge_0x004e3bf0", 0x004E3BF0, "8b54240433c03bd10f9dc0c20400"),
    ("subtile_y_copy_assign_0x004e3c00", 0x004E3C00, "8bc18b4c24048b118910c20400"),
    (
        "subtile_y_wrapped_lt_0x004e3c10",
        0x004E3C10,
        "8b018b542404568b3598546c002bc299c1e605f7fe8bc285c07d0203c68bced1"
        "e93bc176022bc633d25e85c00f9cc28bc2c20400",
    ),
    ("subtile_y_sub_from_0x004e3c50", 0x004E3C50, "8b4424042bc1c20400"),
    ("subtile_y_ge_0x004e3c60", 0x004E3C60, "8b54240433c03bd10f9dc0c20400"),
    ("coord_z_copy_assign_0x004e3c70", 0x004E3C70, "8bc18b4c24048b118910c20400"),
    ("creature_get_def_08_0x004e3c80", 0x004E3C80, "8b81ac0000008b4008c3"),
    # Group B: 8-way signed facing delta + MinMax trackers (3 functions, 132 B)
    (
        "signed_facing_delta8_0x004ead10",
        0x004EAD10,
        "2bd183c2088bc2250700008079054883c8f84083f8047e0383c0f8c3",
    ),
    (
        "span_tracker_include_bin_0x00484040",
        0x00484040,
        "8b4424088b51082bc256578d14c5000000008b0103c28b308b78042bf78b7904"
        "03fe8b74240c8979048b78043bf77e038970043b307d0289308b3903d75f8b42"
        "048b328b51042bc603d05e895104c20800",
    ),
    (
        "minmax_pair_include_0x00484450",
        0x00484450,
        "8bc18b4c24043b48047e038948043b087d028908c20400",
    ),
    # Group C: Route/map/region-nav small helpers (5 functions, 125 B)
    (
        "map_cell_set_low2_bits_0x004eb010",
        0x004EB010,
        "668b41088b54240425fcff00000bc266894108c20400",
    ),
    ("route_neighbor_cost4_0x004eb030", 0x004EB030, "b804000000c20c00"),
    (
        "map_region_list_scan28_0x004ecda0",
        0x004ECDA0,
        "518b51648b496833c05683c2143bc17d0d8b72f883c2288974240440ebef5e59c3",
    ),
    (
        "nav_region_array_get_0x00543480",
        0x00543480,
        "8b5424048b41043bd07d1685d27c128b098bc2c1e00503c28d04808d0481c2040033c0c20400",
    ),
    (
        "nav_corridor_stack_pop32_0x005437b0",
        0x005437B0,
        "8b5155568b714933c03bd65e74098d42e083c2e0895155c3",
    ),
]


def wrap_subtile(val: int, map_tiles: int) -> int:
    """Exact 0x0040fd90 / 0x004114c0 / 0x00411500 Euclidean wrap mod (map_tiles * 32)."""
    span = map_tiles * SUBTILES_PER_TILE
    # Match x86 idiv remainder + negative-fixup (`if rem < 0: rem += span`).
    rem = int(val - int(val / span) * span)
    return rem + span if rem < 0 else rem


def wrap_tile(val: int, map_tiles: int) -> int:
    """Exact 0x0048ebf0 / 0x0048ecc0 tile wrap into [0, map_tiles)."""
    v = val
    while v < 0:
        v += map_tiles
    while v >= map_tiles:
        v -= map_tiles
    return v


def wrapped_subtile_diff(lhs: int, rhs: int, map_tiles: int) -> int:
    """Shortest signed toroidal difference in (-span/2, +span/2] matching 0x004e3ba0 / 0x004e3c10."""
    span = map_tiles * SUBTILES_PER_TILE
    d = wrap_subtile(lhs - rhs, map_tiles)
    if d > (span >> 1):
        d -= span
    return d


def wrapped_subtile_lt(lhs: int, rhs: int, map_tiles: int) -> bool:
    """Exact 0x004e3ba0 / 0x004e3c10: returns True iff shortest toroidal (lhs - rhs) < 0."""
    return wrapped_subtile_diff(lhs, rhs, map_tiles) < 0


def toroidal_sqdist_3d(
    ax: int, ay: int, az: int, bx: int, by: int, bz: int, map_w: int, map_h: int
) -> int:
    """Exact 0x0040a710 3D toroidal squared distance in sub-tile units."""
    dx = wrapped_subtile_diff(bx, ax, map_w)
    dy = wrapped_subtile_diff(by, ay, map_h)
    dz = bz - az
    return dx * dx + dy * dy + dz * dz


def signed_facing_delta8(from_dir: int, to_dir: int) -> int:
    """Exact 0x004ead10 (__fastcall(ecx=from_dir, edx=to_dir)): signed 8-way delta in [-3, +4]."""
    d = to_dir - from_dir + 8
    # C/x86 signed `% 8` (truncates toward zero).
    rem = d - int(d / 8) * 8
    if rem > 4:
        rem -= 8
    return rem


@dataclass
class MinMaxPair:
    lo: int
    hi: int

    def include(self, val: int) -> None:
        """Exact 0x00484450."""
        if val > self.hi:
            self.hi = val
        if val < self.lo:
            self.lo = val


class SpanTracker:
    """Exact 0x00484040 indexed MinMax bin tracker with running span sum."""

    def __init__(self, base_key: int, bins: list[MinMaxPair]) -> None:
        self.base_key = base_key
        self.bins = bins
        self.total_span = sum(b.hi - b.lo for b in bins)

    def include_in_bin(self, val: int, key: int) -> None:
        b = self.bins[key - self.base_key]
        self.total_span += b.lo - b.hi
        b.include(val)
        self.total_span += b.hi - b.lo


def map_cell_set_low2_bits(flags: int, bits: int) -> int:
    """Exact 0x004eb010: (flags & 0xfffc) | (bits & 0xffff)."""
    return ((flags & 0xFFFC) | bits) & 0xFFFF


def nav_region_offset(index: int, count: int) -> int | None:
    """Exact 0x00543480: bounds-checked offset index * 0x294 or None."""
    if 0 <= index < count:
        return index * NAV_REGION_STRIDE
    return None


def nav_corridor_pop32(base_ptr: int, top_ptr: int) -> tuple[int | None, int]:
    """Exact 0x005437b0: returns (popped_ptr, new_top_ptr) or (None, top_ptr) when empty."""
    if top_ptr == base_ptr:
        return None, top_ptr
    new_top = top_ptr - NAV_CORRIDOR_ENTRY_SIZE
    return new_top, new_top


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
        description="Verify static PE32 full-body anchors for Batch 2 toroidal math & nav <100 B helpers (36 functions, 801 B)."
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
