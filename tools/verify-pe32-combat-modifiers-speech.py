#!/usr/bin/env python3
"""Verify static PE32 melee combat modifiers, poison/MR recovery timers, AlignDrift & speech box physics."""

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
    "g_alignDrift": (0x005E1750, 256),
    "g_relFacing_0": (0x005E1758, 0),
    "g_relFacing_1": (0x005E175C, 0),
    "g_relFacing_2": (0x005E1760, 25),
    "g_relFacing_3": (0x005E1764, 50),
    "g_relFacing_4": (0x005E1768, 75),
    "g_relFacing_5": (0x005E176C, 50),
    "g_relFacing_6": (0x005E1770, 25),
    "g_relFacing_7": (0x005E1774, 0),
    "g_relHeight": (0x005E1778, 25),
    "g_impetus": (0x005E177C, 62),
    "g_speechMax_0": (0x005F08D0, 32),
    "g_speechMax_1": (0x005F08D4, 64),
    "g_speechMax_2": (0x005F08D8, 128),
    "g_speechStart_0": (0x005F08DC, 2),
    "g_speechStart_1": (0x005F08E0, 4),
    "g_speechStart_2": (0x005F08E4, 8),
    "g_speechAccel_0": (0x005F08E8, 2),
    "g_speechAccel_1": (0x005F08EC, 4),
    "g_speechAccel_2": (0x005F08F0, 8),
}

EXPECTED_RETAIL_FACING = [0, 0, 10, 25, 50, 25, 10, 0]
EXPECTED_RETAIL_INTS: dict[str, dict[str, int]] = {
    "GLOBAL_OPTIONS": {"AlignDrift": 128},
    "COMBAT_MODIFIERS": {"RelativeHeight": 25, "Impetus": 50},
    "POISON_POINTS": {"PoisonDelay": 4},
    "MR_RECOVERY": {"MRDelay": 60},
    "SPEECH_BOX": {
        "Maxspeed_0": 64,
        "Startspeed_0": 8,
        "Accelspeed_0": 6,
        "Maxspeed_1": 128,
        "Startspeed_1": 16,
        "Accelspeed_1": 8,
        "Maxspeed_2": 256,
        "Startspeed_2": 24,
        "Accelspeed_2": 12,
    },
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "combat_rel_height_pm",
        0x0050C4BB,
        "8b46108b53102bc233ed85c07e088b2d78175e00eb0a7d088b2d78175e00f7dd",
    ),
    (
        "combat_rel_facing_lookup",
        0x0050C4DB,
        "538bcee84d0400008b0c8558175e008b866c01000003e985c0",
    ),
    (
        "combat_impetus_gt1000_4x",
        0x0050C4FA,
        "8b8670010000c7866c010000000000003de80300007e168b0d7c175e008d148d0000000089542414e98f000000",
    ),
    (
        "combat_impetus_gt750_div250",
        0x0050C527,
        "3dee0200007e278b3d7c175e008d8812fdffff0fafcfb8d34d6210f7e9c1fa048bc28d0c7fc1e81f03d003d1eb59",
    ),
    (
        "combat_impetus_gt500_div250",
        0x0050C555,
        "3df40100007e298b3d7c175e008d880cfeffff0fafcfb8d34d6210f7e9c1fa048bc2c1e81f03d08d0c7a894c2414eb2d",
    ),
    (
        "combat_impetus_gt200_div300",
        0x0050C585,
        "3dc80000007e2a8b3d7c175e008d8838ffffff0fafcfb8b5814e1bf7e9c1fa058bc2c1e81f03d003d789542414",
    ),
    (
        "poison_delay_schedule",
        0x0050A7B4,
        "8b0d30486c008b1530e86d008b460403d13bc58996d9080000",
    ),
    (
        "mr_recovery_increment_and_schedule",
        0x0050A7D3,
        "8b8eac0000008b86840000003b4128732a8b1530486c008b8ee10800003bd1761a40898684000000a130486c008b0ddc496a0003c8898ee1080000",
    ),
    (
        "chaos_cfg_poison_delay_clamp25_def5",
        0x004E7C42,
        "83f8197d2e68882a6e00e853490b0083c40485c07e1468882a6e00e842490b0083c404a330e86d00eb1f33c0a330e86d00eb16b819000000a330e86d00eb0ac70530e86d0005",
    ),
    (
        "chaos_cfg_mr_delay_clamp25_def30",
        0x004E7CCD,
        "83f8197d2e68882a6e00e8c8480b0083c40485c07e1468882a6e00e8b7480b0083c404a3dc496a00eb1f33c0a3dc496a00eb16b819000000a3dc496a00eb0ac705dc496a001e",
    ),
    (
        "chaos_cfg_align_drift_clamp10000",
        0x004E49DD,
        "3d102700007d2468882a6e00e8b67b0b0083c4043bc67e0f68882a6e00e8a57b0b0083c404eb098bc6eb05b810270000a350175e00",
    ),
    (
        "chaos_cfg_impetus_clamp500",
        0x004E5797,
        "3df40100007d2468882a6e00e8fc6d0b0083c40485c07e0f68882a6e00e8eb6d0b0083c404eb0933c0eb05b8f40100008d0480992bc2d1f8a37c175e00",
    ),
    (
        "speech_box_decel_and_accel",
        0x005745B0,
        "8b46348b96ad0000002bc29933c22bc23bc77d2a8b86bf000000c1e0028bb8e8085f008b80dc085f002bcf3bc87e028bc18986b50000005f5e5d83c410c38b86bf000000c1e0028b90e8085f008b80d0085f0003ca3bc87dd88bc15f8986",
    ),
]


def load_impetus_runtime_value(raw_cfg_impetus: int) -> int:
    """Exact 0x004e5797..0x004e57d4 clamp [0, 500] then (5 * v) // 2."""
    clamped = max(0, min(500, int(raw_cfg_impetus)))
    return int((clamped * 5) / 2)


def clamp_poison_or_mr_delay(raw_value: int | None, *, default_if_missing: int) -> int:
    """Exact 0x004e7c42 (PoisonDelay def=5) and 0x004e7ccd (MRDelay def=30), both clamped [0, 25]."""
    if raw_value is None:
        return default_if_missing
    return max(0, min(25, int(raw_value)))


def compute_impetus_bonus(momentum: int, runtime_impetus: int) -> int:
    """Exact 0x0050c50a..0x0050c5b6 4-tier piecewise charge impetus bonus."""
    if momentum > 1000:
        return 4 * runtime_impetus
    if momentum > 750:
        return 3 * runtime_impetus + int(((momentum - 750) * runtime_impetus) / 250)
    if momentum > 500:
        return 2 * runtime_impetus + int(((momentum - 500) * runtime_impetus) / 250)
    if momentum > 200:
        return runtime_impetus + int(((momentum - 200) * runtime_impetus) / 300)
    return 0


def compute_melee_positional_modifier(
    attacker_z: int,
    defender_z: int,
    relative_octant: int,
    has_impetus: bool,
    momentum: int,
    *,
    rel_height: int = 25,
    rel_facing: list[int] | None = None,
    runtime_impetus: int = 125,
) -> int:
    """Exact 0x0050c4bb..0x0050c5ba combined height + facing + impetus melee bonus."""
    facing_table = rel_facing if rel_facing is not None else EXPECTED_RETAIL_FACING
    dz = attacker_z - defender_z
    bonus = rel_height if dz > 0 else (-rel_height if dz < 0 else 0)
    bonus += facing_table[relative_octant & 7]
    if has_impetus:
        bonus += compute_impetus_bonus(momentum, runtime_impetus)
    return bonus


def step_speech_box_speed(
    current_speed: int,
    remaining_dist: int,
    braking_dist: int,
    *,
    max_speed: int,
    start_speed: int,
    accel_speed: int,
) -> int:
    """Exact 0x005745b0..0x00574617 speech box scroll acceleration/deceleration."""
    if abs(remaining_dist) < braking_dist:
        return max(start_speed, current_speed - accel_speed)
    return min(max_speed, current_speed + accel_speed)


def _load_decode_cfg_module() -> Any:
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg_combat", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _parse_cfg(cfg_text: str) -> dict[str, dict[str, str]]:
    section = ""
    out: dict[str, dict[str, str]] = {}
    for raw_line in cfg_text.splitlines():
        line = raw_line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip().upper()
            out.setdefault(section, {})
            continue
        if "=" not in line or not section:
            continue
        key, val = line.split("=", 1)
        out[section][key.strip()] = val.strip()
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
        sections = _parse_cfg(plain.decode("latin1"))
        for sec_name, expected_map in EXPECTED_RETAIL_INTS.items():
            sec = sections.get(sec_name, {})
            for key, expected in expected_map.items():
                raw_val = sec.get(key)
                actual = int(raw_val) if raw_val is not None else None
                matched = actual == expected
                cfg_result[f"{sec_name}.{key}"] = {"actual": actual, "expected": expected, "ok": matched}
                if not matched:
                    errors.append(f"chaos.cfg [{sec_name}] {key} mismatch: got {actual}, expected {expected}")

        facing_raw = sections.get("COMBAT_MODIFIERS", {}).get("RelativeFacing", "")
        facing_actual = [int(x.strip()) for x in facing_raw.split(",") if x.strip()]
        facing_ok = facing_actual == EXPECTED_RETAIL_FACING
        cfg_result["COMBAT_MODIFIERS.RelativeFacing"] = {
            "actual": facing_actual,
            "expected": EXPECTED_RETAIL_FACING,
            "ok": facing_ok,
        }
        if not facing_ok:
            errors.append(
                f"chaos.cfg [COMBAT_MODIFIERS] RelativeFacing mismatch: got {facing_actual}, expected {EXPECTED_RETAIL_FACING}"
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
        "chaos_cfg": cfg_result,
        "derived": {
            "retail_impetus_runtime": load_impetus_runtime_value(50),
            "retail_mr_delay_clamped": clamp_poison_or_mr_delay(60, default_if_missing=30),
        },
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
        print(f"PE32 combat modifiers/speech verification: {'PASS' if report['ok'] else 'FAIL'} ({ok_count}/{len(anchors)} anchors)")
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    return 1 if (args.strict and not report["ok"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
