#!/usr/bin/env python3
"""Verify static PE32 pathfinding scheduler (0x0052a780), continuation state (0x006df184), and 1-step vs 10-step corridor obstacle scheduler (0x005404a0) against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

# Exact CreaturePool (0x006def58) & Continuation State (0x006df184) constants
CREATURE_POOL_VA = 0x006DEF58
CREATURE_STRIDE = 0x0E4B          # 3659 bytes
CONT_ACTIVE_VA = 0x006DF184       # CreaturePool + 0x22c
CONT_TICK_BUDGET_VA = 0x006DF188  # CreaturePool + 0x230
CONT_REQ_BUDGET_VA = 0x006DF18C   # CreaturePool + 0x234
CONT_DEFERRED_VA = 0x006DF1A0     # CreaturePool + 0x248

TICK_ROUTE_BUDGET = 0x35          # 53 search steps per advancing 20 Hz tick
REQ_BUDGET_LONG = 0xD2            # 210 max steps (direct/regional search)
REQ_BUDGET_SHORT = 0x46           # 70 max steps (searchMode == 0 && allowRegional == 0)
PERIODIC_MOD_FAST = 0x14          # 20 ticks (1 Hz @ 20 Hz)
PERIODIC_MOD_SLOW = 0x5A          # 90 ticks (4.5 s @ 20 Hz)

# Exact World::Update (0x0046afc0) & RegionManager (0x006eaf08) corridor constants
REGION_MANAGER_VA = 0x006EAF08
REGION_RECORD_STRIDE = 0x294      # 660 bytes = ((idx<<5)+idx)*5*4
CORRIDOR_RING_CAPACITY = 0x541    # 1345 entries
CORRIDOR_PER_CALL_BUDGET = 0x0A   # 10 obstacle/corridor probes per 0x005404a0 call
CORRIDOR_PAUSED_CALLS = 0x0A      # 10 calls/tick while paused when [0x006c485b] != 0
CORRIDOR_ACTIVE_CALLS = 1         # 1 call/tick while unpaused when [0x006e1f3c] != 0
CORRIDOR_MAX_OCT_DIST = 8         # Skip pairs with octagonal distance > 8
CORRIDOR_MIXED_PASS_MAX_DIST = 5  # Reject mixed-passability pairs with distance > 5
CORRIDOR_MAX_NEIGHBORS = 0x12     # 18 neighbor slots per region (stride 0x1c)

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "sched_budget_init_52a78f",
        0x0052A78F,
        "c78730020000350000008b0d441f6e003bcb7406899f30020000",
    ),
    (
        "sched_round_robin_call_52a7db",
        0x0052A7DB,
        "e800f3feff3bc3750e399f2c020000740e899f2c020000399f2c0200007528",
    ),
    (
        "sched_round_robin_wrap_52a7fa",
        0x0052A7FA,
        "8baf580200008b9728020000458bcd89af580200003bca7c0b899f58020000be01000000",
    ),
    (
        "sched_periodic_mod20_52a849",
        0x0052A849,
        "8bc5b91400000099f7f939975c0200000f85e8000000",
    ),
    (
        "sched_periodic_mod90_52a947",
        0x0052A947,
        "391d1c996800754e8bc5b95a00000099f7f9399764020000",
    ),
    (
        "sched_phase_advance_52a9b2",
        0x0052A9B2,
        "8b8f5c020000418bc1898f5c02000083f8147c06899f5c0200008b8f64020000418bc1898f6402000083f85a7c06899f64020000",
    ),
    (
        "cont_key_match_5130d4",
        0x005130D4,
        "a184f16d0085c07457393590f16d00754f8b8c24c4020000a194f16d003bc1753f8b1598f16d008b8424c802",
    ),
    (
        "cont_budget_init_513134",
        0x00513134,
        "85dbc605dc4d6c0001c7058cf16d00d20000000f85000100008b8424d002000085c0750ac7058cf16d0046000000",
    ),
    (
        "cont_budget_deduct_5131b8",
        0x005131B8,
        "8b54241c8b0d8cf16d00a188f16d002bf22bce2bc6890d8cf16d00a388f16d00a188f16d0033d23bc20f8fc500000039158cf16d000f8eb9",
    ),
    (
        "cont_save_active_513208",
        0x00513208,
        "c70584f16d0001000000a390f16d00890d94f16d00891598f16d00891d9cf16d008b4508a3a4f16d008b4d0c890da8f16d008b55108915acf16d00b902000000",
    ),
    (
        "cont_guard_51a600",
        0x0051A600,
        "a184f16d0053555683f801578bf17512a1a0f16d0033db3bc3750933c05f5e5d5bc3",
    ),
    (
        "world_corridor_1step_vs_10step_46b79a",
        0x0046B79A,
        "b958ef6d00e8dcef0b00b958ef6d00e842f20b00391d3c1f6e007426b908af6e00e8e04c0d00eb1a381d5b486c007412bf0a000000b908af6e00e8c74c0d004f75f3",
    ),
    (
        "corridor_pause_and_ring_head_5404a3",
        0x005404A3,
        "a1481f6e00535533d256573bc28bf9895424140f85500300008b87d569000083cbff3bc30f85830000",
    ),
    (
        "corridor_ring_wrap_1345_54051e",
        0x0054051E,
        "8b8fcd690000418bc1898fcd6900003d410500007c068997cd6900008997d9690000",
    ),
    (
        "corridor_step_budget_10_54055e",
        0x0054055E,
        "8b178bc1c1e00503c1c744241c0a0000008d0c808b87d969",
    ),
    (
        "corridor_octagonal_cutoff_8_5405f6",
        0x005405F6,
        "3bce7e0e8d044e992bc2d1f889442410eb0c8d0471992bc2d1f88944241083f8080f8fbe010000",
    ),
    (
        "corridor_passability_5tile_5407a3",
        0x005407A3,
        "85c07409837c2410057f2d33f6397424187425b8010000008b5424148d4c241c51525055538bcfe85100",
    ),
]


def sched_tick_route_budget(disable_flag: int = 0) -> int:
    """Exact 0x0052a78f..0x0052a7a9 per-tick route search budget (53 or 0)."""
    return 0 if disable_flag != 0 else TICK_ROUTE_BUDGET


def sched_periodic_hits(
    slot_idx: int,
    phase20: int,
    phase90: int,
    *,
    is_multiplayer: bool = False,
) -> tuple[bool, bool]:
    """Exact 0x0052a849 / 0x0052a947 modulo-20 (1 Hz) and modulo-90 (4.5 s) stagger matches."""
    hit20 = (slot_idx % PERIODIC_MOD_FAST) == phase20
    hit90 = (not is_multiplayer) and ((slot_idx % PERIODIC_MOD_SLOW) == phase90)
    return (hit20, hit90)


def sched_advance_phases(phase20: int, phase90: int) -> tuple[int, int]:
    """Exact 0x0052a9b2..0x0052a9e6 phase counter wrap."""
    next20 = phase20 + 1
    if next20 >= PERIODIC_MOD_FAST:
        next20 = 0
    next90 = phase90 + 1
    if next90 >= PERIODIC_MOD_SLOW:
        next90 = 0
    return (next20, next90)


def cont_request_budget(search_mode: int, allow_regional: int) -> int:
    """Exact 0x00513134..0x00513162 per-request search step cap (210 vs 70)."""
    if search_mode == 0 and allow_regional == 0:
        return REQ_BUDGET_SHORT
    return REQ_BUDGET_LONG


def cont_step_budget_transition(
    tick_budget: int,
    req_budget: int,
    remaining_after_search: int,
) -> tuple[int, int, bool]:
    """Exact 0x00513162..0x00513248 dual budget deduction and continuation-save decision.

    Returns (new_tick_budget, new_req_budget, should_save_continuation).
    """
    slice_budget = min(tick_budget, req_budget)
    used = slice_budget - remaining_after_search
    new_req = req_budget - used
    new_tick = tick_budget - used
    save_cont = (new_tick <= 0) and (new_req > 0)
    return (new_tick, new_req, save_cont)


def cont_guard_blocks(cont_active: int, cont_deferred: int) -> bool:
    """Exact 0x0051a600..0x0051a621 guard: blocks competing probes when active==1 && deferred==0."""
    return cont_active == 1 and cont_deferred == 0


def world_corridor_step_count(
    *,
    sim_paused: bool,
    regional_enabled: bool,
    paused_catchup_flag: bool,
) -> int:
    """Exact 0x0046b7ae..0x0046b7da 1-step (unpaused) vs 10-step (paused) corridor scheduler."""
    if not sim_paused:
        return CORRIDOR_ACTIVE_CALLS if regional_enabled else 0
    return CORRIDOR_PAUSED_CALLS if paused_catchup_flag else 0


def corridor_ring_advance(head: int) -> int:
    """Exact 0x0054051e..0x0054053a priority ring wrap at 0x541 (1345)."""
    nxt = head + 1
    return 0 if nxt >= CORRIDOR_RING_CAPACITY else nxt


def corridor_octagonal_distance(
    x1: int, y1: int, x2: int, y2: int, map_w: int, map_h: int
) -> int:
    """Exact 0x005405a6..0x00540614 torus-wrapped octagonal distance."""
    dx = abs(x1 - x2)
    if dx > map_w // 2:
        dx = map_w - dx
    dy = abs(y1 - y2)
    if dy > map_h // 2:
        dy = map_h - dy
    if dx > dy:
        return (dy + dx * 2) // 2
    return (dx + dy * 2) // 2


def corridor_pair_allowed(
    oct_dist: int,
    *,
    passable_a: bool,
    passable_b: bool,
) -> bool:
    """Exact 0x00540614 & 0x005406e1/0x005407a7 distance (<=8) and mixed-passability (<=5) filters."""
    if oct_dist > CORRIDOR_MAX_OCT_DIST:
        return False
    if passable_a != passable_b and oct_dist > CORRIDOR_MIXED_PASS_MAX_DIST:
        return False
    return True


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    if not exe_path.is_file():
        return {
            "ok": False,
            "errors": [f"Missing executable: {exe_path}"],
            "exe_path": str(exe_path),
            "exe_sha256": None,
            "anchors": {},
            "anchor_verified_count": 0,
            "anchor_expected_count": len(ANCHOR_SPECS),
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
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify Chaos.exe static PE32 pathfinding scheduler, continuation state, and corridor obstacle anchors."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem media directory containing Chaos.exe",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any PE32 anchor or SHA-256 check fails",
    )
    parser.add_argument(
        "--stdout-json",
        action="store_true",
        help="Print JSON report to stdout",
    )
    parser.add_argument(
        "--json",
        type=Path,
        default=None,
        help="Optional path to write JSON report",
    )
    args = parser.parse_args(argv)

    pe32 = verify_pe32_binary(args.media / "Chaos.exe")
    report = {
        "ok": pe32["ok"],
        "media_root": str(args.media),
        "pe32": pe32,
        "constants": {
            "creature_pool_va": f"0x{CREATURE_POOL_VA:08x}",
            "cont_active_va": f"0x{CONT_ACTIVE_VA:08x}",
            "tick_route_budget": TICK_ROUTE_BUDGET,
            "req_budget_long": REQ_BUDGET_LONG,
            "req_budget_short": REQ_BUDGET_SHORT,
            "periodic_mod_fast": PERIODIC_MOD_FAST,
            "periodic_mod_slow": PERIODIC_MOD_SLOW,
            "corridor_ring_capacity": CORRIDOR_RING_CAPACITY,
            "corridor_per_call_budget": CORRIDOR_PER_CALL_BUDGET,
            "corridor_active_calls": CORRIDOR_ACTIVE_CALLS,
            "corridor_paused_calls": CORRIDOR_PAUSED_CALLS,
            "corridor_max_oct_dist": CORRIDOR_MAX_OCT_DIST,
            "corridor_mixed_pass_max_dist": CORRIDOR_MIXED_PASS_MAX_DIST,
            "corridor_max_neighbors": CORRIDOR_MAX_NEIGHBORS,
        },
        "errors": pe32["errors"],
    }

    if args.json is not None:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    if args.stdout_json:
        print(json.dumps(report, indent=2))
    else:
        status = "PASS" if report["ok"] else "FAIL"
        print(
            f"[{status}] PE32 pathfinding scheduler & corridor obstacles: "
            f"anchors={pe32['anchor_verified_count']}/{pe32['anchor_expected_count']}"
        )
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
