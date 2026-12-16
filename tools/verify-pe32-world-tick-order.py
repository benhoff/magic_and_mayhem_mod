#!/usr/bin/env python3
"""Verify static PE32 master 20 Hz World::Update tick order and scheduling anchors against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

WORLD_UPDATE_ENTRY_VA = 0x0046AFC0
PERIODIC_512_MASK = 0x1FF
CORRIDOR_BURST_STEPS = 10
PAUSED_SPELL_SLOT_COUNT = 125
TEAM_CONTROLLER_COUNT = 8
TEAM_CONTROLLER_BASE_VA = 0x006DEFFC
TEAM_CONTROLLER_STRIDE = 0x30

# Exact ordered call sequence inside World::Update (0x0046afc0)
EXPECTED_TICK_CALL_SEQUENCE: list[tuple[str, int, int]] = [
    ("net_client_process_frame", 0x0046B444, 0x005383C0),
    ("periodic_512_hook", 0x0046B5F9, 0x00477060),
    ("global_housekeeping", 0x0046B60E, 0x004A5070),
    ("creature_base_tick", 0x0046B735, 0x00509E50),
    ("team_ctrl_0", 0x0046B74F, 0x00464EC0),
    ("team_ctrl_7", 0x0046B795, 0x00464EC0),
    ("pathfinding_scheduler", 0x0046B79F, 0x0052A780),
    ("creature_pool_ai_combat", 0x0046B7A9, 0x0052A9F0),
    ("corridor_update_single", 0x0046B7BB, 0x005404A0),
    ("corridor_update_burst10", 0x0046B7D4, 0x005404A0),
    ("world_actor_step", 0x0046B7DE, 0x004724C0),
    ("spell_pool_tick_live", 0x0046B805, 0x004970E0),
    ("spell_pool_tick_paused125", 0x0046B828, 0x004970E0),
    ("magic_mist_update", 0x0046B847, 0x00534380),
    ("map_tiles_update", 0x0046B851, 0x004F2E20),
    ("map_lighting_update", 0x0046B85B, 0x004F3900),
    ("vfx_particles_update", 0x0046B865, 0x00544D10),
    ("world_objects_update", 0x0046B86D, 0x00545910),
    ("world_subsystems_update", 0x0046B878, 0x004E0F00),
    ("battle_victory_check", 0x0046B87F, 0x0046F5D0),
    ("sound_listener_update", 0x0046B899, 0x00571300),
    ("net_host_pump", 0x0046B8AC, 0x00536F00),
    ("periodic_map_update", 0x0046B8CE, 0x004F7540),
    ("fow_grid_update", 0x0046B8F7, 0x004F27A0),
    ("evt_script_vm_check", 0x0046B90B, 0x00564E90),
    ("evt_script_vm_tick", 0x0046B915, 0x00564B40),
]

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "world_update_net_process_frame",
        0x0046B437,
        "8b8662fd00005550b998286a00e877cf0c0085c00f8452080000",
    ),
    (
        "world_update_inc_game_tick",
        0x0046B488,
        "a130486c008b0d141f6e00403bc1a330486c00750ca1",
    ),
    (
        "world_update_periodic_512_tick",
        0x0046B5E8,
        "f70530486c00ff010000750ab998386c00e862ba0000391d",
    ),
    (
        "world_update_creatures_and_8_teams",
        0x0046B733,
        "8bcfe816e70900a180f16d004581c74b0e00003be872e4b9fcef6d00e86c97ffffb92cf06d00e86297ff",
    ),
    (
        "world_update_pathfind_then_pool",
        0x0046B79A,
        "b958ef6d00e8dcef0b00b958ef6d00e842f20b00391d",
    ),
    (
        "world_update_corridor_1_or_10",
        0x0046B7AE,
        "391d3c1f6e007426b908af6e00e8e04c0d00eb1a381d5b486c007412bf0a000000b908af6e00e8c74c0d004f75f38bce",
    ),
    (
        "world_update_spells_pool_or_125",
        0x0046B7DC,
        "8bcee8dd6c00008b865afd00008b3d989468003bc37529a1dc98680033ed3bc37638395f0474078bcfe8",
    ),
    (
        "world_update_mist_map_vfx_battle",
        0x0046B842,
        "b9c0496a00e8348b0c00b990546c00e8ca750800b990546c00e8a0800800b948126b00e8a6940d008d4e12e89ea00d008d8e1a1c0000e8835607008bcee84c3d0000",
    ),
    (
        "world_update_sound_host_fow_evt",
        0x0046B894,
        "b978816500e8625a10008b8662fd00006a0150b928296a00e84fb60c0085c00f84ea0300008b0d30486c008b86eafd00",
    ),
    (
        "world_update_evt_vm_tick_after_fow",
        0x0046B8EA,
        "391d04145e00740ab990546c00e8a46e08006aff6aff536aff536a01b9703a6f00e880950f00b9703a6f00e826920f00",
    ),
    (
        "outer_frame_calls_world_update",
        0x00576890,
        "83f802750ab978bb6c00e82147efff8b0d90526f008d",
    ),
]


def should_run_periodic_512_hook(game_tick: int) -> bool:
    """Exact 0x0046b5e8 testl $0x1ff, g_gameTick == 0."""
    return (game_tick & PERIODIC_512_MASK) == 0


def corridor_steps_for_tick(single_flag: bool, burst_flag: bool) -> int:
    """Exact 0x0046b7ae..0x0046b7dc corridor step count (1 if single_flag else 10 if burst_flag else 0)."""
    if single_flag:
        return 1
    if burst_flag:
        return CORRIDOR_BURST_STEPS
    return 0


def clamp_skip_x_frames(raw_value: int, min_frame_skip: int = 10) -> int:
    """Exact 0x004e4d97..0x004e4df4 SkipXFrames clamp to [min_frame_skip, 11]."""
    v = raw_value if raw_value > min_frame_skip else min_frame_skip
    return 11 if v >= 11 else v


def clamp_max_skip_x_frames(raw_value: int) -> int:
    """Exact 0x004e4e28..0x004e4e70 MaxSkipXFrames clamp to [0, 16]."""
    if raw_value <= 0:
        return 0
    return 16 if raw_value >= 16 else raw_value


def ordered_live_tick_phases(*, paused: bool = False, fow_enabled: bool = True) -> list[str]:
    """Return canonical PE32 World::Update phase order for a live or paused tick."""
    phases = [
        "net_process_frame",
        "inc_frame_counter",
    ]
    if not paused:
        phases.extend(["inc_game_tick", "periodic_512_check"])
    phases.extend(
        [
            "global_housekeeping",
            "net_compose_send",
            "creature_base_tick",
            "team_controllers_8",
            "pathfinding_scheduler",
            "creature_pool_ai_combat",
            "corridor_obstacles",
            "world_actor_step",
            "spell_pool_tick",
        ]
    )
    if not paused:
        phases.extend(
            [
                "magic_mist",
                "map_tiles_and_lighting",
                "vfx_particles",
                "world_objects",
                "battle_victory_check",
                "sound_listener",
                "net_host_pump",
                "periodic_map_update",
            ]
        )
        if fow_enabled:
            phases.append("fow_grid")
        phases.append("evt_script_vm")
    return phases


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

    # Verify every E8 relative call target in exact ascending VA order inside World::Update
    call_checks: list[dict[str, Any]] = []
    prev_va = 0
    for label, call_va, expected_target in EXPECTED_TICK_CALL_SEQUENCE:
        if call_va <= prev_va:
            errors.append(f"call sequence non-monotonic at {label} (0x{call_va:08x})")
        prev_va = call_va
        raw_off = TEXT_RAW_START + (call_va - TEXT_VA_START)
        opcode = data[raw_off]
        rel = struct.unpack_from("<i", data, raw_off + 1)[0]
        actual_target = (call_va + 5 + rel) & 0xFFFFFFFF
        ok = opcode == 0xE8 and actual_target == expected_target
        call_checks.append(
            {
                "label": label,
                "call_va": f"0x{call_va:08x}",
                "target_va": f"0x{actual_target:08x}",
                "ok": ok,
            }
        )
        if not ok:
            errors.append(
                f"call {label} at 0x{call_va:08x}: opcode=0x{opcode:02x} target=0x{actual_target:08x}, expected 0x{expected_target:08x}"
            )

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "call_sequence_verified_count": sum(1 for c in call_checks if c["ok"]),
        "call_sequence_expected_count": len(EXPECTED_TICK_CALL_SEQUENCE),
        "call_sequence": call_checks,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 20 Hz World::Update tick order against Chaos.exe."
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
        help="Exit non-zero if any check fails",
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
