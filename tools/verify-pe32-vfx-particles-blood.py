#!/usr/bin/env python3
"""Verify static PE32 VFX particle pool, spell-cast splitting, blood/gore & pest-fly physics against Chaos.exe."""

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
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000

PARTICLE_POOL_CAPACITY = 1792  # 0x1c00 / 4
WORLD_OBJECT_STRIDE = 0x7E  # 126 bytes
SUBTILE_SHIFT_XY = 5  # 32 sub-units per tile
SUBTILE_SHIFT_Z = 4  # 16 sub-units per tile
SPELL_CAST_INTENSITY_SPLIT_THRESHOLD = 10  # 0x0a

EXPECTED_DATA_INTS: dict[str, tuple[int, int]] = {
    "g_bloodLevel": (0x005E1420, 100),
    "g_percentAsGore": (0x005E1424, 50),
    "g_goreTimeOnFloor": (0x005E1428, 40),
    "g_goreSize": (0x005E142C, 2),
    "g_texturedGore": (0x005E1430, 1),
    "g_particlesPerFrame": (0x005E1460, 4),
    "g_castLives": (0x005E1464, 4),
    "g_castSpeed": (0x005E1468, 5),
    "g_castDelay": (0x005E146C, 5),
    "g_castDecay": (0x005E1470, 6),
    "g_castBoost": (0x005E1474, 24),
    "g_indirectParticleLevel": (0x005E1478, 100),
    "g_indirectParticlePeriod": (0x005E147C, 20),
    "g_earthBindDensityMod": (0x005E1490, 50),
    "g_levitateDensityMod": (0x005E14AC, 50),
    "g_pestFlyMinDist": (0x005E14B8, 18),
    "g_pestFlyTopSpeed": (0x005E14BC, 8),
    "g_pestFlyRandom": (0x005E14C0, 4),
}

EXPECTED_DATA_FLOATS: dict[str, tuple[int, float]] = {
    "g_texturedGoreUpper": (0x005E1434, 1.3),
    "g_texturedGoreLower": (0x005E1438, 0.7),
}

EXPECTED_RETAIL_CFG: dict[str, dict[str, int]] = {
    "BLOOD_N_GORE": {
        "BloodLevel": 50,
        "PercentAsGore": 100,
        "GoreTimeOnFloor": 300,
        "TexturedGoreUpper": 125,
        "TexturedGoreLower": 75,
        "Size": 2,
    },
    "SPELL_CAST_EFFECT": {
        "ParticlesPerFrame": 4,
        "Lives": 4,
        "Speed": 5,
        "Delay": 5,
        "Decay": 6,
        "Boost": 24,
        "IndirectSpellParticleLevel": 100,
        "IndirectSpellParticlePeriod": 3,
    },
    "PEST_FLY": {
        "MinDist": 18,
        "TopSpeed": 8,
        "Random": 4,
    },
    "EARTH_BIND_EFFECT": {"DensityMod": 25},
    "LEVITATE_EFFECT": {"DensityMod": 25},
    "SUBVERT_EFFECT": {"FailParticleCount": 25},
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "world_objects_pool_step",
        0x00544D10,
        "538bd955578b43188b2b33ff85c0762d568d752e8b46d685c074138bcee88e01f2ff83f80175078bcde822efffff8b43184783c57e83c67e3bf872d85e5f5d5bc3",
    ),
    (
        "particle_mgr_update_swap_pop",
        0x00545910,
        "53568bf18b9e001c0000c786041c0000000000004b785c578d3c9e8b0f8b01ff501085c075448b0f85c974068b116a01",
    ),
    (
        "particle_mgr_render_subtile_shift",
        0x005459BF,
        "8b45008b48048b78088b400c8bf18bd8897c241cc1eb04c1ee05c1ef05894424183bda8bc37c028bc28b0485",
    ),
    (
        "base_particle_update_toroidal_z",
        0x005456C0,
        "8b41108b510403d089510479128b1580b45e008b410403c289410478f0eb1a",
    ),
    (
        "base_particle_z_bounds_check",
        0x00545732,
        "8b41188b510c03d089510c7907c7410c000000008b1588b45e008b490c03d23bca7e0485c07d0885c9750785c07d0333c0c3b801",
    ),
    (
        "spell_cast_particle_gravity_decay_split",
        0x005468BB,
        "8bf1e8feedffff8b7e1833db4f3bc3897e188bcf0f8430030000395e0c0f8e27030000a170145e008b56282bd0c7442410010000008956288bc28b156c145e00f7da3bca7e0983f80a0f8f010200008b4e2c498bc1894e2c3bc30f8eec010000a174",
    ),
    (
        "spell_cast_particle_boost_and_vel",
        0x0054691B,
        "a174145e008b562803d0b9c87465008956288b3d68145e00e8c878000025ffffff7fb9c874650099f7ff8956108b3d68145e002bfae8ab78000025ffffff7fb9c874650099",
    ),
    (
        "textured_gore_diagonal_gradient",
        0x00547B79,
        "8b4e048b56088d79ff8d42ff8bdf0fafdf8bf80faff803df895c2410db442410d9fad95c2410d90534145e00d82538145e00d95c2420d9442410",
    ),
    (
        "gore_size_clamp_1_16",
        0x00548763,
        "a12c145e008b57048bc83bc275053b4f08745083f8017c0c83f8107e0cb810000000eb05b80100000083f901894704",
    ),
    (
        "blood_vs_gore_percent_roll",
        0x00548E61,
        "b9c8746500e89553000025ffffff7fb96400000099f7f93b1524145e000f8ec6000000",
    ),
    (
        "pest_fly_velocity_clamp_topspeed",
        0x005495EF,
        "8b0dbc145e008b56103bd17e09894e108b0dbc145e008b5610f7d93bd17d03894e108b5424308b4c243c",
    ),
    (
        "chaos_cfg_blood_gore_clamps",
        0x004E6095,
        "83f8017e1268882a6e00e800650b0083c40483f8647d2868882a6e00e8ee640b0083",
    ),
    (
        "chaos_cfg_gore_time_clamp_1200",
        0x004E610F,
        "83f8017e1468882a6e00e886640b0083c4043db00400007d2868882a6e00e872640b",
    ),
    (
        "chaos_cfg_spell_cast_decay_clamp",
        0x004E6807,
        "83f89c7e1268882a6e00e88e5d0b0083c40483f8647d2868882a6e00e87c5d0b0083",
    ),
]


def step_base_particle(
    x: int,
    y: int,
    z: int,
    vx: int,
    vy: int,
    vz: int,
    world_sub_w: int,
    world_sub_h: int,
    world_sub_d: int,
) -> tuple[bool, int, int, int]:
    """Exact 0x005456c0 BaseParticle::Update toroidal XY wrap + Z bounds."""
    nx = x + vx
    while nx < 0:
        nx += world_sub_w
    while nx >= world_sub_w:
        nx -= world_sub_w

    ny = y + vy
    while ny < 0:
        ny += world_sub_h
    while ny >= world_sub_h:
        ny -= world_sub_h

    nz = max(0, z + vz)
    alive = not ((nz > 2 * world_sub_d and vz >= 0) or (nz == 0 and vz < 0))
    return alive, nx, ny, nz


def should_split_cast_particle(vz_after_gravity: int, intensity_after_decay: int, delay: int) -> bool:
    """Exact 0x005468f5..0x00546909 spell-cast split trigger."""
    return (vz_after_gravity <= -delay) or (intensity_after_decay <= SPELL_CAST_INTENSITY_SPLIT_THRESHOLD)


def should_spawn_gore(prng_word: int, percent_as_gore: int) -> bool:
    """Exact 0x00548e6b..0x00548e84 Blood vs. Gore selection roll."""
    return ((prng_word & 0x7FFFFFFF) % 100) <= percent_as_gore


def textured_gore_scale(x: int, y: int, width: int, height: int, upper: float, lower: float) -> float:
    """Exact 0x00547b79..0x00547c58 diagonal gradient multiplier."""
    max_dist = math.sqrt(float((width - 1) ** 2 + (height - 1) ** 2))
    if max_dist <= 0.0:
        return upper
    dist = math.sqrt(float(x * x + y * y))
    return upper - (dist / max_dist) * (upper - lower)


def clamp_pest_fly_velocity(v: int, top_speed: int) -> int:
    """Exact 0x005495ef..0x0054967b symmetric velocity clamp [-TopSpeed, +TopSpeed]."""
    return max(-top_speed, min(top_speed, v))


def _load_decode_cfg_module() -> Any:
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg_vfx", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _parse_cfg_ints(cfg_text: str) -> dict[str, dict[str, int]]:
    section = ""
    out: dict[str, dict[str, int]] = {}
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
            out[section][key.strip()] = int(val.strip())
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

        for name, (va, expected) in EXPECTED_DATA_FLOATS.items():
            off = DATA_RAW_START + (va - DATA_VA_START)
            actual = struct.unpack_from("<f", raw, off)[0]
            matched = math.isclose(actual, expected, rel_tol=0.0, abs_tol=1e-6)
            data_result[name] = {"va": f"0x{va:08x}", "actual": round(actual, 4), "expected": expected, "ok": matched}
            if not matched:
                errors.append(f".data float mismatch {name} at 0x{va:08x}: got {actual}, expected {expected}")

    if not cfg_path.is_file():
        errors.append(f"Missing encrypted chaos.cfg at {cfg_path}")
    else:
        decode_cfg = _load_decode_cfg_module()
        _, plain = decode_cfg.decode(cfg_path.read_bytes())
        sections = _parse_cfg_ints(plain.decode("latin1"))
        for sec_name, expected_map in EXPECTED_RETAIL_CFG.items():
            sec = sections.get(sec_name, {})
            for key, expected in expected_map.items():
                actual = sec.get(key)
                matched = actual == expected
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
        print(f"PE32 VFX particles/blood verification: {'PASS' if report['ok'] else 'FAIL'} ({ok_count}/{len(anchors)} anchors)")
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    return 1 if (args.strict and not report["ok"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
