#!/usr/bin/env python3
"""Verify static PE32 palette Colour-LUT, twilight desaturation, underwater shading & RGB555/565 packing."""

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
RDATA_VA_START = 0x005C5000
RDATA_RAW_START = 0x1C5000
RDATA_RAW_SIZE = 0x13000
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000
DATA_RAW_SIZE = 0x1D000

LUMA_WEIGHT_R = 0.30
LUMA_WEIGHT_G = 0.59
LUMA_WEIGHT_B = 0.11

EXPECTED_RDATA_DOUBLES: dict[str, tuple[int, float]] = {
    "power_clamp_min": (0x005C5380, 0.0),
    "power_clamp_max": (0x005C6FD0, 1000.0),
    "luma_weight_b": (0x005C7868, 0.11),
    "luma_weight_r": (0x005C7870, 0.30),
    "luma_weight_g": (0x005C7878, 0.59),
}

EXPECTED_DATA_INTS: dict[str, tuple[int, int]] = {
    "g_lightCurve": (0x005F18D0, 1),
    "g_colourFactor": (0x005F18D4, 1),
    "g_uwLightCurve": (0x005F18F8, 1),
    "g_uwColourFactor": (0x005F18FC, 1),
}

EXPECTED_DATA_DOUBLES: dict[str, tuple[int, float]] = {
    "g_lightPower": (0x005F18D8, 2.0),
    "g_colourPower": (0x005F18E0, 2.0),
    "g_uwLightPower": (0x005F1900, 2.0),
    "g_uwColourPower": (0x005F1908, 2.0),
    "g_redFactor": (0x005E15D8, -0.3),
    "g_greenFactor": (0x005E15E0, 0.1),
    "g_blueFactor": (0x005E15E8, 0.7),
}

EXPECTED_RETAIL_GLOBAL_OPTIONS: dict[str, float] = {
    "LightCurve": 50.0,
    "LightPower": 2.2,
    "ColourFactor": 50.0,
    "ColourPower": 2.2,
    "UWLightCurve": 40.0,
    "UWLightPower": 2.2,
    "UWColourFactor": 60.0,
    "UWColourPower": 2.2,
    "UWLightGradient": 9.0,
}

EXPECTED_RETAIL_DEBUG_FACTORS: dict[str, float] = {
    "RedFactor": -0.3,
    "GreenFactor": -0.1,
    "BlueFactor": 0.6,
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("lut_set_light_curve", 0x00582210, "890dd0185f00c3"),
    ("lut_set_colour_factor", 0x00582220, "890dd4185f00c3"),
    ("lut_set_light_power", 0x00582230, "8b4424048b4c2408a3d8185f00890ddc185f00c20800"),
    ("lut_set_colour_power", 0x00582250, "8b4424048b4c2408a3e0185f00890de4185f00c20800"),
    ("lut_set_uw_light_curve", 0x00582270, "890df8185f00c3"),
    ("lut_set_uw_colour_factor", 0x00582280, "890dfc185f00c3"),
    ("lut_set_uw_light_power", 0x00582290, "8b4424048b4c2408a300195f00890d04195f00c20800"),
    ("lut_set_uw_colour_power", 0x005822B0, "8b4424048b4c2408a308195f00890d0c195f00c20800"),
    (
        "lut_shade_shift_helper",
        0x005822D0,
        "8d41fe3dfe000000773933c98a883c235800ff248d18235800b807000000c3",
    ),
    (
        "lut_hill_precompute_pows",
        0x005824DC,
        "db05d0185f00dd05d8185f00e8d3970100dd1de8185f00db05d4185f00dd05e0185f00e8bc970100dd1df0185f00",
    ),
    (
        "lut_bt601_luma_weights",
        0x0058259C,
        "d9c1dc0d78785c00d9c1dc0d70785c0089442428dec1d9c3dc0d68785c00dec1dd5c2430",
    ),
    (
        "lut_hill_desat_and_atten",
        0x005825C2,
        "dd05f0185f00d8c4d8fcdd442430d8e2dec9d8c1dd05e8185f00d8c5dc3de8185f00dec9e8f5980100",
    ),
    (
        "lut_row1_black_and_rgb555_565",
        0x005826A1,
        "837c241001750633c033d233c9663dff007605b8ff0000006681faff007605baff0000006681f9ff007605b9ff0000008b35881f6e0085f6741525f800000081e2f8000000c1e0050bc2c1e002eb1325f8ff000081e2fc000000c1e0050bc2c1e003c0e90383e11f0bc18b4c241866",
    ),
    (
        "uw_lut_precompute_uses_lightpower_quirk",
        0x005844E5,
        "db05f8185f00dd05d8185f00e8ca770100dd1d10195f00db05fc185f00dd0508195f00e8b3770100dd1d18195f00",
    ),
    (
        "uw_lut_rgb_factor_tint",
        0x00584672,
        "8d0c3b33c003ce894c2430db44243085f6d9c0dc4d14d9c1dc4d1cdd5c24307e1fdb442414d9c0d8f3d9c3dc4d0cdec9d8c1e8377801008bf0b801000000ddd8",
    ),
    (
        "chaos_cfg_uw_light_gradient_clamp20",
        0x004E543E,
        "83f8147d2d68882a6e00e857710b0083c40485c07e1468882a6e00e846710b0083c404a3e47f",
    ),
]


def shade_level_shift(num_levels: int) -> int:
    """Exact 0x005822d0 mapping {2,4,8,16,32,64,128,256} -> {7,6,5,4,3,2,1,0}."""
    mapping = {2: 7, 4: 6, 8: 5, 16: 4, 32: 3, 64: 2, 128: 1, 256: 0}
    return mapping.get(num_levels, 0)


def shade_row_darkness(row_index_1based: int, num_levels: int) -> int:
    """Exact 0x0058252c..0x0058255c darkness numerator/divisor for row s in 1..N."""
    if not (1 <= row_index_1based <= num_levels):
        raise ValueError(f"row_index_1based={row_index_1based} out of 1..{num_levels}")
    return (127 * (num_levels + 1 - row_index_1based)) // num_levels


def shade_rgb_hill(
    r: int,
    g: int,
    b: int,
    darkness: int,
    *,
    light_curve: int = 50,
    light_power: float = 2.2,
    colour_factor: int = 50,
    colour_power: float = 2.2,
    force_row1_black: bool = False,
) -> tuple[int, int, int]:
    """Exact 0x005824dc..0x005826ad Hill-function desaturation & brightness attenuation."""
    if force_row1_black:
        return (0, 0, 0)
    lc_pow = math.pow(float(light_curve), light_power)
    cf_pow = math.pow(float(colour_factor), colour_power)
    d_pow = math.pow(float(darkness), light_power)
    luma = r * LUMA_WEIGHT_R + g * LUMA_WEIGHT_G + b * LUMA_WEIGHT_B

    def _chan(c: int) -> int:
        if c == 0:
            return 0
        desat_w = d_pow / (d_pow + cf_pow) if (d_pow + cf_pow) != 0.0 else 0.0
        c_desat = float(c) + (luma - float(c)) * desat_w
        bright = lc_pow / (lc_pow + d_pow) if (lc_pow + d_pow) != 0.0 else 0.0
        val = int(c_desat * bright)
        return max(0, min(255, val))

    return (_chan(r), _chan(g), _chan(b))


def apply_underwater_rgb_tint(
    r: int,
    g: int,
    b: int,
    red_factor: float = -0.3,
    green_factor: float = -0.1,
    blue_factor: float = 0.6,
) -> tuple[int, int, int]:
    """Exact 0x00584672..0x00584737 underwater RGB factor tint (preserving pure-blue quirk)."""
    total = float(r + g + b)
    r_out, g_out, b_out = r, g, b
    any_rg = False
    if r > 0 and total > 0.0:
        r_out = int(float(r) + (float(r) / total) * (total * red_factor))
        any_rg = True
    if g > 0 and total > 0.0:
        g_out = int(float(g) + (float(g) / total) * (total * green_factor))
        any_rg = True
    if any_rg and total > 0.0:
        b_out = int(float(b) + (float(b) / total) * (total * blue_factor))
    return (
        max(0, min(255, r_out)),
        max(0, min(255, g_out)),
        max(0, min(255, b_out)),
    )


def pack_rgb16(r: int, g: int, b: int, *, is_rgb555: bool = False) -> int:
    """Exact 0x005826d1..0x00582710 RGB555/RGB565 packing."""
    r = max(0, min(255, r))
    g = max(0, min(255, g))
    b = max(0, min(255, b))
    if is_rgb555:
        return ((((r & 0xF8) << 5) | (g & 0xF8)) << 2) | ((b >> 3) & 0x1F)
    return ((((r & 0xF8) << 5) | (g & 0xFC)) << 3) | ((b >> 3) & 0x1F)


def _load_decode_cfg_module() -> Any:
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg_lut", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _parse_cfg_sections(cfg_text: str) -> dict[str, dict[str, float]]:
    section = ""
    out: dict[str, dict[str, float]] = {}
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
        try:
            out[section][key.strip()] = float(val.strip())
        except ValueError:
            pass
    return out


def verify_media(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    exe_path = media_root / "Chaos.exe"
    cfg_path = media_root / "CFG" / "Encrypted" / "chaos.cfg"

    anchors_result: dict[str, Any] = {}
    constants_result: dict[str, Any] = {}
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

        for name, (va, expected) in EXPECTED_RDATA_DOUBLES.items():
            off = RDATA_RAW_START + (va - RDATA_VA_START)
            actual = struct.unpack_from("<d", raw, off)[0]
            matched = math.isclose(actual, expected, rel_tol=0.0, abs_tol=1e-12)
            constants_result[name] = {"va": f"0x{va:08x}", "actual": actual, "expected": expected, "ok": matched}
            if not matched:
                errors.append(f".rdata double mismatch {name} at 0x{va:08x}: got {actual}, expected {expected}")

        for name, (va, expected) in EXPECTED_DATA_INTS.items():
            off = DATA_RAW_START + (va - DATA_VA_START)
            actual = struct.unpack_from("<i", raw, off)[0]
            matched = actual == expected
            constants_result[name] = {"va": f"0x{va:08x}", "actual": actual, "expected": expected, "ok": matched}
            if not matched:
                errors.append(f".data int mismatch {name} at 0x{va:08x}: got {actual}, expected {expected}")

        for name, (va, expected) in EXPECTED_DATA_DOUBLES.items():
            off = DATA_RAW_START + (va - DATA_VA_START)
            actual = struct.unpack_from("<d", raw, off)[0]
            matched = math.isclose(actual, expected, rel_tol=0.0, abs_tol=1e-12)
            constants_result[name] = {"va": f"0x{va:08x}", "actual": actual, "expected": expected, "ok": matched}
            if not matched:
                errors.append(f".data double mismatch {name} at 0x{va:08x}: got {actual}, expected {expected}")

    if not cfg_path.is_file():
        errors.append(f"Missing encrypted chaos.cfg at {cfg_path}")
    else:
        decode_cfg = _load_decode_cfg_module()
        _, plain = decode_cfg.decode(cfg_path.read_bytes())
        sections = _parse_cfg_sections(plain.decode("latin1"))
        for sec_name, expected_map in (
            ("GLOBAL_OPTIONS", EXPECTED_RETAIL_GLOBAL_OPTIONS),
            ("DEBUG", EXPECTED_RETAIL_DEBUG_FACTORS),
        ):
            sec = sections.get(sec_name, {})
            for key, expected in expected_map.items():
                actual = sec.get(key)
                matched = actual is not None and math.isclose(actual, expected, rel_tol=0.0, abs_tol=1e-9)
                cfg_result[f"{sec_name}.{key}"] = {"actual": actual, "expected": expected, "ok": matched}
                if not matched:
                    errors.append(f"chaos.cfg [{sec_name}] {key} mismatch: got {actual}, expected {expected}")

    return {
        "ok": len(errors) == 0,
        "media_root": str(media_root),
        "pe32": {
            "exe_path": str(exe_path),
            "sha256": exe_sha256,
            "expected_sha256": EXPECTED_CHAOS_EXE_SHA256,
            "anchors": anchors_result,
            "constants": constants_result,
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
        print(f"PE32 palette LUT/underwater verification: {'PASS' if report['ok'] else 'FAIL'} ({ok_count}/{len(anchors)} anchors)")
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    return 1 if (args.strict and not report["ok"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
