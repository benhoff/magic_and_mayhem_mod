#!/usr/bin/env python3
"""Verify static PE32 map tiles, dynamic lighting, FOW, Magic Mist & periodic spawn rules against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import math
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000
TEXT_RAW_SIZE = 0x1C305E
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000
DATA_RAW_SIZE = 0x1D000

FOW_RADIUS_INDEX = 0x21  # 33 -> radius 17
MIN_KERNEL_RADIUS = 2
MAX_KERNEL_RADIUS = 17
FOW_AMORTIZED_TICKS = 8
LIGHT_AMORTIZED_TICKS = 2
POWER_POINT_SLOTS = 15
WIZARD_SLOTS = 8
MANA_SPRITE_OBJECT_ID = 0x13  # 19
DEFAULT_MANA_SPRITE_REGEN_TICKS = 4000  # 0x0fa0

EXPECTED_DATA_DEFAULTS: dict[str, tuple[int, int]] = {
    "g_fowAndLightsEnabled": (0x005E1404, 1),
    "g_ambientLight": (0x005E18E8, -108),
    "g_lightRamp": (0x005E18EC, -16),
    "g_indicatorLightLevel": (0x005E18F4, -64),
    "g_objectLightLevel": (0x005E18F8, -50),
    "g_fowForceRefresh": (0x005E41A8, 1),
}

EXPECTED_RETAIL_CHAOS_CFG: dict[str, int] = {
    "AmbientLight": 50,
    "LightRamp": 7,
    "IndicatorLightLevel": -68,
    "ObjectLightLevel": -90,
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "kernel_builder_entry",
        0x004F1890,
        "558bec83e4f883ec1853555657b8010000008d91016400008981080800008981",
    ),
    (
        "kernel_radius_loop_start",
        0x004F1AC3,
        "bf11000000895424148b0a33db3bfb894c24180f8ed7000000895c24",
    ),
    (
        "kernel_hypot_atten_formula",
        0x004F1B5F,
        "8b0dec185e00ba7f0000000fafcf2bd133c903c285c00f9ec14923c183f87f7c05b87f0000008b542424f6d8880432",
    ),
    (
        "dynamic_light_stamp_blend",
        0x004F1E84,
        "8a060fbed30fbef88d7c3a7f85ff7d1383ff817e0902d880c37f881eeb08c60681eb03c60600",
    ),
    (
        "fow_reveal_stamp_shroud_cap",
        0x004F2468,
        "8a5d003a1a7e02881a0fbe55003b15e8185e007d060fbe5500eb068a15e8185e003a167e028816",
    ),
    (
        "fow_and_light_entry",
        0x004F27A0,
        "568bf1e8280000008bcee821030000a1a8415e005e85c0740ac705a8415e0000000000c3",
    ),
    (
        "fow_8tick_batch_budget",
        0x004F28F8,
        "833da8415e0001751a33c9892d988d6e00890d9c8d6e00c705908d6e0007000000eb18a1908d6e00bf080000002bf88d450733d2f7f7a3988d6e00",
    ),
    (
        "fow_8tick_mod_and_commit",
        0x004F2A11,
        "8b0d908d6e004181e10700008079054983c9f841890d908d6e005d75708b832a64000085",
    ),
    (
        "light_2tick_batch_budget",
        0x004F2C80,
        "83fa01751533c9a3a88d6e00890dac8d6e008915a08d6e00eb178b15a08d6e00be020000002bf24033d2f7f6a3a88d6e00",
    ),
    (
        "light_2tick_mod_and_commit",
        0x004F2D80,
        "a1a08d6e0040250100008079054883c8fe40a3a08d6e00752a8b8de00700008bb5d00700008bbdcc0700008b",
    ),
    (
        "animated_tiles_step",
        0x004F2E20,
        "56578bf98b87e80700008b303bf07475538d5e0c8bcbe88520f7ff83f801754b8b46088bcb6681600af7ffe88022",
    ),
    (
        "power_point_15x8_timers",
        0x004F3900,
        "568d8190030000ba0f000000b9080000008b3083c00446498970fc75f44a75ec5ec3",
    ),
    (
        "periodic_mana_sprite_spawn",
        0x004F7540,
        "538bd98b0d90286a00568b83f8070000573bc10f8d000100008bb38000000085f60f84f2",
    ),
    (
        "periodic_mana_sprite_obj19",
        0x004F7624,
        "b948126b00e8c2d604008bf885ff75045f5e5bc38b46088b4e048b165051528bcfe856b400006a138bcfe81dc30400ff83f8070000",
    ),
    (
        "mana_sprite_default_4000",
        0x0052DB54,
        "3935dc7c6500750ac705dc7c6500a00f0000",
    ),
    (
        "magic_mist_2tick_decay",
        0x005343B8,
        "804605fe807e05007f12fe46040fbe6e043be87c04c6460400885605668b06663d0200760883c0fe668906eb0566c7060000",
    ),
    (
        "chaos_cfg_ambient_light_neg",
        0x004E4762,
        "b881ffffffeb05b87f000000f7d8a3e8185e00",
    ),
    (
        "chaos_cfg_light_ramp_clamp",
        0x004E47DE,
        "b881ffffffeb05b87f000000a3ec185e00",
    ),
    (
        "chaos_cfg_no_light_sources",
        0x004E48EF,
        "680c3d5e0068803d5e00ffd585c0741c68d0015e0068882a6e00e832920b0083c40885c07506891d04145e00",
    ),
]


def radius_for_index(index: int) -> int:
    """Exact Chaos.exe [map+0x6404 + idx] radius mapping for idx in 1..33."""
    if not (1 <= index <= 33):
        raise ValueError(f"Light/FOW kernel index out of range 1..33: {index}")
    return (index >> 1) + 1


def clamp_cfg_ambient_light(raw_value: int) -> int:
    """Exact 0x004e472a..0x004e4770 AmbientLight clamp [-127, 127] then negate."""
    clamped = max(-127, min(127, int(raw_value)))
    return -clamped


def clamp_cfg_light_ramp(raw_value: int) -> int:
    """Exact 0x004e47a6..0x004e47ea LightRamp clamp [-127, 127]."""
    return max(-127, min(127, int(raw_value)))


def clamp_cfg_negative_light_level(raw_value: int) -> int:
    """Exact 0x004e4820..0x004e48d6 IndicatorLightLevel / ObjectLightLevel clamp [-127, 0]."""
    return max(-127, min(0, int(raw_value)))


def kernel_voxel_value(dx: int, dy: int, dz: int, radius: int, light_ramp: int) -> int:
    """Exact 0x004f1af7..0x004f1b8b octant voxel attenuation in [-127, 0]."""
    d_xy = int(math.hypot(float(dx * light_ramp), float(dy * light_ramp)))
    d_3d = int(math.hypot(float(d_xy), float(dz * light_ramp)))
    att = d_3d + (127 - radius * light_ramp)
    if att <= 0:
        att = 0
    elif att >= 127:
        att = 127
    return -att


def blend_dynamic_light(existing: int, kernel_val: int) -> int:
    """Exact 0x004f1e84..0x004f1ea9 saturating additive dynamic light blend in [-127, 0]."""
    total = int(existing) + int(kernel_val) + 127
    if total >= 0:
        return 0
    if total <= -127:
        return -127
    return total


def apply_fow_sample(
    live_cell: int, shroud_cell: int, kernel_val: int, ambient_light: int
) -> tuple[int, int]:
    """Exact 0x004f2468..0x004f248e live FOW max and explored shroud cap update."""
    next_live = kernel_val if kernel_val > live_cell else live_cell
    shroud_candidate = kernel_val if kernel_val < ambient_light else ambient_light
    next_shroud = shroud_candidate if shroud_candidate > shroud_cell else shroud_cell
    return next_live, next_shroud


def amortized_batch_size(
    remaining: int, subtick: int, period: int, force_refresh: bool = False
) -> int:
    """Exact 0x004f28f8 (period=8) and 0x004f2c80 (period=2) batch scheduler."""
    if remaining <= 0:
        return 0
    if force_refresh:
        return remaining
    denom = period - subtick
    if denom <= 0:
        raise ValueError(f"Invalid subtick {subtick} for period {period}")
    return (remaining + (period - 1)) // denom


def step_magic_mist_grid(
    cells: list[dict[str, int]],
    phase: int,
    active_flag: bool,
    active_count: int,
    frame_count: int,
    delay_reload: int,
) -> tuple[int, bool, int]:
    """Exact 0x00534380 Magic Mist 2-tick half-grid decay & animation step."""
    if not active_flag:
        return phase, False, active_count

    half = len(cells) // 2
    if phase == 0:
        start, stop = 0, half
        active_count = 0
    else:
        start, stop = half, len(cells)

    for idx in range(start, stop):
        cell = cells[idx]
        if cell["ttl"] == 0:
            continue
        cell["anim_delay"] -= 2
        if cell["anim_delay"] <= 0:
            cell["anim_frame"] += 1
            if cell["anim_frame"] >= frame_count:
                cell["anim_frame"] = 0
            cell["anim_delay"] = delay_reload
        if cell["ttl"] > 2:
            cell["ttl"] -= 2
        else:
            cell["ttl"] = 0
        active_count += 1

    if phase != 0 and active_count == 0:
        active_flag = False

    next_phase = phase + 1
    if next_phase > 1:
        next_phase = 0
    return next_phase, active_flag, active_count


def _va_to_text_offset(va: int) -> int:
    off = TEXT_RAW_START + (va - TEXT_VA_START)
    if not (TEXT_RAW_START <= off < TEXT_RAW_START + TEXT_RAW_SIZE):
        raise ValueError(f"VA {hex(va)} outside .text section")
    return off


def _va_to_data_offset(va: int) -> int:
    off = DATA_RAW_START + (va - DATA_VA_START)
    if not (DATA_RAW_START <= off < DATA_RAW_START + DATA_RAW_SIZE):
        raise ValueError(f"VA {hex(va)} outside .data section")
    return off


def _load_decode_cfg_module() -> Any:
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg_map", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _parse_global_options_ints(cfg_text: str) -> dict[str, int]:
    section = ""
    out: dict[str, int] = {}
    for raw_line in cfg_text.splitlines():
        line = raw_line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip().upper()
            continue
        if section != "GLOBAL_OPTIONS" or "=" not in line:
            continue
        key, val = line.split("=", 1)
        key = key.strip()
        val = val.strip()
        try:
            out[key] = int(val)
        except ValueError:
            pass
    return out


def verify_media(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    exe_path = media_root / "Chaos.exe"
    cfg_path = media_root / "CFG" / "Encrypted" / "chaos.cfg"

    anchors_result: dict[str, Any] = {}
    data_result: dict[str, Any] = {}
    cfg_result: dict[str, Any] = {}
    exe_sha256: str | None = None

    if not exe_path.is_file():
        errors.append(f"Missing Chaos.exe at {exe_path}")
    else:
        raw = exe_path.read_bytes()
        exe_sha256 = hashlib.sha256(raw).hexdigest()
        if exe_sha256 != EXPECTED_CHAOS_EXE_SHA256:
            errors.append(
                f"Chaos.exe SHA-256 mismatch: got {exe_sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
            )
        for name, va, expected_hex in ANCHOR_SPECS:
            expected_bytes = bytes.fromhex(expected_hex)
            off = _va_to_text_offset(va)
            actual_bytes = raw[off : off + len(expected_bytes)]
            matched = actual_bytes == expected_bytes
            anchors_result[name] = {
                "va": f"0x{va:08x}",
                "length": len(expected_bytes),
                "ok": matched,
            }
            if not matched:
                errors.append(
                    f"Anchor mismatch {name} at 0x{va:08x}: "
                    f"got {actual_bytes.hex()}, expected {expected_hex}"
                )

        for name, (va, expected_val) in EXPECTED_DATA_DEFAULTS.items():
            off = _va_to_data_offset(va)
            actual_val = struct.unpack_from("<i", raw, off)[0]
            matched = actual_val == expected_val
            data_result[name] = {
                "va": f"0x{va:08x}",
                "actual": actual_val,
                "expected": expected_val,
                "ok": matched,
            }
            if not matched:
                errors.append(
                    f".data default mismatch {name} at 0x{va:08x}: "
                    f"got {actual_val}, expected {expected_val}"
                )

    if not cfg_path.is_file():
        errors.append(f"Missing encrypted chaos.cfg at {cfg_path}")
    else:
        decode_cfg = _load_decode_cfg_module()
        _, plain = decode_cfg.decode(cfg_path.read_bytes())
        parsed = _parse_global_options_ints(plain.decode("latin1"))
        for key, expected_val in EXPECTED_RETAIL_CHAOS_CFG.items():
            actual_val = parsed.get(key)
            matched = actual_val == expected_val
            cfg_result[key] = {
                "actual": actual_val,
                "expected": expected_val,
                "ok": matched,
            }
            if not matched:
                errors.append(
                    f"chaos.cfg [GLOBAL_OPTIONS] {key} mismatch: "
                    f"got {actual_val}, expected {expected_val}"
                )

    # Sanity-check derived retail kernel properties.
    retail_ramp = EXPECTED_RETAIL_CHAOS_CFG["LightRamp"]
    fow_r = radius_for_index(FOW_RADIUS_INDEX)
    center_val = kernel_voxel_value(0, 0, 0, fow_r, retail_ramp)
    edge_val = kernel_voxel_value(fow_r, 0, 0, fow_r, retail_ramp)
    if center_val != -8 or edge_val != -127:
        errors.append(
            f"Unexpected retail FOW kernel bounds: center={center_val}, edge={edge_val}"
        )

    return {
        "ok": len(errors) == 0,
        "media_root": str(media_root),
        "pe32": {
            "exe_path": str(exe_path),
            "sha256": exe_sha256,
            "expected_sha256": EXPECTED_CHAOS_EXE_SHA256,
            "anchors": anchors_result,
            "data_defaults": data_result,
        },
        "chaos_cfg": {
            "path": str(cfg_path),
            "global_options": cfg_result,
            "effective_ambient_light": clamp_cfg_ambient_light(
                EXPECTED_RETAIL_CHAOS_CFG["AmbientLight"]
            ),
            "fow_radius": fow_r,
            "fow_kernel_center": center_val,
            "fow_kernel_edge": edge_val,
        },
        "errors": errors,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared game-nocd directory",
    )
    parser.add_argument("--strict", action="store_true", help="Exit non-zero on any error")
    parser.add_argument("--stdout-json", action="store_true", help="Emit JSON summary to stdout")
    args = parser.parse_args(argv)

    report = verify_media(args.media)
    if args.stdout_json:
        print(json.dumps(report, indent=2))
    else:
        status = "PASS" if report["ok"] else "FAIL"
        anchors = report["pe32"]["anchors"]
        ok_count = sum(1 for a in anchors.values() if a["ok"])
        print(f"PE32 map/FOW/lighting verification: {status} ({ok_count}/{len(anchors)} anchors)")
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
