#!/usr/bin/env python3
"""Verify static PE32 4-rotation isometric projection, selection tolerance & water/drowning rules."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000

EXPECTED_DATA_INTS: dict[str, tuple[int, int]] = {
    "g_rateOfDrowning": (0x005E1748, 5),
}

EXPECTED_RETAIL_GLOBAL_OPTIONS: dict[str, int] = {
    "SelectTolerence": 45,
    "WaterLevel": 6,
    "RateOfDrowning": 5,
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "iso_project_entry_center_and_subtile",
        0x004F80F0,
        "518b4151539955562bc2578bf88b4155998b59112bc28b51498bf08b413d8b6915c1e005d1ff03fb8b59418d4410108b5145894424108b41",
    ),
    (
        "iso_project_toroidal_dx_wrap",
        0x004F8147,
        "2bc58bea83c010d1ed3bc57c022bc2f7dd3bc57d0203c2",
    ),
    (
        "iso_project_rot_switch_and_rot0",
        0x004F819E,
        "83f9037760ff248d14824f008bca2bc803f903c2eb46",
    ),
    (
        "iso_project_rot1",
        0x004F81B4,
        "8d0c022bc2992bc22bf9d1f803f08b44242489388970045f5e5d5b59c2",
    ),
    (
        "iso_project_rot2",
        0x004F81D3,
        "8bc803c22bca992bc203f9d1f803f08b44242489388970045f5e5d5b59c2",
    ),
    (
        "iso_project_rot3_and_trunc_div2",
        0x004F81F3,
        "8d0c0203f92bc2992bc2d1f8f7d803f08b44242489388970045f5e5d5b59c2",
    ),
    ("iso_project_jump_table", 0x004F8214, "aa814f00b4814f00d3814f00f3814f00"),
    (
        "chaos_cfg_select_tolerance_store",
        0x004E599E,
        "68803d5e00ffd568882a6e00e8f56b0b0083c404a3f1996800",
    ),
    (
        "chaos_cfg_rate_of_drowning_clamp",
        0x004E54D3,
        "68803d5e00ffd585c0742b68882a6e00e8bc700b0083c40485c07e1468882a6e00e8ab700b0083c404a348175e00eb06891d48175e00",
    ),
    (
        "map_cfg_water_level_load",
        0x0052D9B5,
        "6820206e008d8c2464030000e8ea55f5ff85c0751968100004",
    ),
    (
        "drowning_swimming_switch_and_damage",
        0x0052AA96,
        "83f8038d540aff770eff248518ab52003b5424140f9cc384db0f846bffffff8b0d48175e006a016a006afff7d9518bcfe825ccfdff",
    ),
    ("drowning_jump_table", 0x0052AB18, "a6aa5200a6aa5200d0aa520004ab5200"),
]


def tdiv2(value: int) -> int:
    """Exact x86 signed truncation-toward-zero divide by 2 (`cdq; sub eax, edx; sar eax, 1`)."""
    return int(value / 2)


def wrap_signed_subtile(delta: int, map_sub_extent: int) -> int:
    """Exact 0x004f814e..0x004f815e toroidal wrap into [-half, +half)."""
    half = map_sub_extent >> 1
    if delta >= half:
        delta -= map_sub_extent
    if delta < -half:
        delta += map_sub_extent
    return delta


def project_subtile(
    world_sub_x: int,
    world_sub_y: int,
    world_sub_z: int,
    *,
    cam_tile_x: int,
    cam_tile_y: int,
    cam_tile_z: int,
    cam_off_x: int = 0,
    cam_off_y: int = 0,
    cam_off_z: int = 0,
    view_left: int = 0,
    view_top: int = 0,
    view_width: int = 640,
    view_height: int = 480,
    map_tiles_w: int = 64,
    map_tiles_h: int = 64,
    rotation: int = 0,
) -> tuple[int, int]:
    """Exact 0x004f80f0 4-rotation isometric projection."""
    cx = view_left + tdiv2(view_width)
    cy = view_top + tdiv2(view_height)

    cam_sub_x = (cam_tile_x << 5) + cam_off_x + 16
    cam_sub_y = (cam_tile_y << 5) + cam_off_y + 16
    cam_sub_z = (cam_tile_z << 4) + cam_off_z

    dx = wrap_signed_subtile(cam_sub_x - world_sub_x, map_tiles_w << 5)
    dy = wrap_signed_subtile(cam_sub_y - world_sub_y, map_tiles_h << 5)
    dz = cam_sub_z - world_sub_z
    cy += dz

    if rotation == 0:
        return (cx + (dy - dx), cy - tdiv2(dx + dy))
    if rotation == 1:
        return (cx - (dx + dy), cy + tdiv2(dx - dy))
    if rotation == 2:
        return (cx + (dx - dy), cy + tdiv2(dx + dy))
    if rotation == 3:
        return (cx + (dx + dy), cy - tdiv2(dx - dy))
    return (cx, cy)


def creature_is_drowning(
    z: int,
    height: int,
    water_level: int,
    swimming_ability: int,
    *,
    has_surface_support: bool = False,
) -> bool:
    """Exact 0x0052aa96..0x0052ab0e swimming ability drowning switch."""
    top_z = z + height - 1
    if swimming_ability in (0, 1):
        return top_z < water_level
    if swimming_ability == 2:
        if top_z < water_level - 1:
            return True
        if top_z == water_level - 1:
            return not has_surface_support
        return False
    if swimming_ability == 3:
        return False
    return False


def _load_decode_cfg_module() -> Any:
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg_proj", decode_path)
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
        try:
            out[key.strip()] = int(val.strip())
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
            off = TEXT_RAW_START + (va - TEXT_VA_START)
            actual_bytes = raw[off : off + len(expected_bytes)]
            matched = actual_bytes == expected_bytes
            anchors_result[name] = {"va": f"0x{va:08x}", "length": len(expected_bytes), "ok": matched}
            if not matched:
                errors.append(
                    f"Anchor mismatch {name} at 0x{va:08x}: got {actual_bytes.hex()}, expected {expected_hex}"
                )

        for name, (va, expected) in EXPECTED_DATA_INTS.items():
            off = DATA_RAW_START + (va - DATA_VA_START)
            actual = struct.unpack_from("<i", raw, off)[0]
            matched = actual == expected
            data_result[name] = {"va": f"0x{va:08x}", "actual": actual, "expected": expected, "ok": matched}
            if not matched:
                errors.append(f".data int mismatch {name} at 0x{va:08x}: got {actual}, expected {expected}")

    if not cfg_path.is_file():
        errors.append(f"Missing encrypted chaos.cfg at {cfg_path}")
    else:
        decode_cfg = _load_decode_cfg_module()
        _, plain = decode_cfg.decode(cfg_path.read_bytes())
        parsed = _parse_global_options_ints(plain.decode("latin1"))
        for key, expected in EXPECTED_RETAIL_GLOBAL_OPTIONS.items():
            actual = parsed.get(key)
            matched = actual == expected
            cfg_result[key] = {"actual": actual, "expected": expected, "ok": matched}
            if not matched:
                errors.append(f"chaos.cfg [GLOBAL_OPTIONS] {key} mismatch: got {actual}, expected {expected}")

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
        "chaos_cfg": cfg_result,
        "errors": errors,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--media", type=Path, default=Path("working/game-nocd"))
    parser.add_argument("--strict", action="store_true")
    parser.add_argument("--stdout-json", action="store_true")
    args = parser.parse_args(argv)

    report = verify_media(args.media)
    if args.stdout_json:
        print(json.dumps(report, indent=2))
    else:
        anchors = report["pe32"]["anchors"]
        ok_count = sum(1 for a in anchors.values() if a["ok"])
        print(f"PE32 iso projection/drowning verification: {'PASS' if report['ok'] else 'FAIL'} ({ok_count}/{len(anchors)} anchors)")
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    return 1 if (args.strict and not report["ok"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
