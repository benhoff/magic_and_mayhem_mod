#!/usr/bin/env python3
"""Verify static PE32 3D LOS raymarching, voxel/hitbox collision, ballistic projectiles & AoE splash."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import math
import struct
import sys
from pathlib import Path
from typing import Any, Callable

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000
RDATA_VA_START = 0x005C5000
RDATA_RAW_START = 0x1C5000
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000

EXPECTED_GRAVITY_HEX = "6210783f"       # 0x005e15f0 -> 0.969f
EXPECTED_HALF_HEX = "000000000000e03f"  # 0x005c5a88 -> 0.5 (f64)
EXPECTED_PITCH_SCALE_HEX = "83f92240"   # 0x005c6264 -> 8 / pi = 2.546479f
EXPECTED_MIST_LOS_PENALTY = 100         # [SPELL_77] Data1 = 100

EXPECTED_NEIGHBOR_27: list[tuple[int, int, int]] = [
    (1, 1, 1),
    (0, -1, 0),
    (1, -1, 0),
    (1, 0, 0),
    (1, 1, 0),
    (0, 1, 0),
    (-1, 1, 0),
    (-1, 0, 0),
    (-1, -1, 0),
    (0, 0, 1),
    (0, -1, 1),
    (1, -1, 1),
    (1, 0, 1),
    (1, 1, 1),
    (0, 1, 1),
    (-1, 1, 1),
    (-1, 0, 1),
    (-1, -1, 1),
    (0, 0, -1),
    (0, -1, -1),
    (1, -1, -1),
    (1, 0, -1),
    (1, 1, -1),
    (0, 1, -1),
    (-1, 1, -1),
    (-1, 0, -1),
    (-1, -1, -1),
]

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("ray2d_bresenham_init", 0x004DF260, "8b54240c33c089411089411489411889411c8b442404563bd07c0f8b"),
    ("ray3d_torus_init", 0x004DF3A0, "83ec088b442428538b1d98546c00558b6c2420568bf10fafd88b0d94546c0057"),
    ("ray3d_z_axis_init", 0x004DF47D, "8bc72bc1998bc88bc333ca2bc52bca9933c22bc23bc87e028bc18b5c24308b7c"),
    ("ray3d_step_main", 0x004DF500, "8b41308b512c2bd08b442410565785d289512c7e1b8b5424148b318b3a03fe89"),
    ("ray3d_step_xy_cost_2_3", 0x004DF589, "8b3103f289318b0883c1025e8908c210008b712003f28b54240c8971288b7110"),
    ("terrain_voxel_solid_8x8x4", 0x004E10E0, "8b5424088bc18b4c240c53b3808d14ca8a4c2408d2eb8a040222c35bf6d81bc0f7d8c2"),
    ("creature_hitbox_16x16_contains", 0x004E1200, "568bf18b4c240885c97c4583f94073408b44240c85c07c3883f84073338b54241085d27c"),
    ("creature_hitbox_16x16_bit_test", 0x004E1231, "c1e902ba0080000066d3eac1e802662314465e66f7da1bd2f7da8bc2c20c0033"),
    ("creature_hitbox_init_big_small", 0x004E1260, "8b44240433d28941208b4424083bc274768d410266891166891083c00266c700fc3f"),
    ("is_within_tile_range_3d", 0x004E13B4, "8b7424288b54241c2bf28bc8c1e6040fafc80faff68bd703f10fafd703f2c1ee0a85"),
    ("is_within_subtile_range_3d", 0x004E1458, "8b4c24208b5424142bca8bd10fafd18bc80fafc88bc603d10fafc603d08954240cdb4424"),
    ("los_quarter_sub_mist_penalty", 0x004E1698, "8b44244c85c07521575652b9c0496a00e8e32d050085c0740c8b4424108b0dc6ec6b0001088b4c24"),
    ("los_quarter_sub_voxel_mask", 0x004E16F3, "8b54243883e10783e203895424288b54242403d18ac880e107b080d2e88b4c24288404ca7513"),
    ("proj_linear_step_z_bounds", 0x00488587, "e8746f05008b1385d20f8c1f060000a19c546c00c1e0043bd00f830f060000"),
    ("proj_linear_wall_voxel_hit", 0x00488972, "8b4424148b8e90010000505753e85c87050085c074588b4628c74648ffff"),
    ("proj_linear_27nbr_hitbox", 0x00488A14, "83b8a80000001b74288b4e148b50148b78182bca8b56182bd78b7e1c2b781c5752518d88970b0000e8bf87050085c075"),
    ("proj_ballistic_arc_gravity", 0x00489080, "83ec0c568bf18b5678428bc289567889442408db442408d9542404d84e6cda4660e83a2e1100d944"),
    ("proj_ballistic_arc_z_parabola", 0x004890B8, "db442408d9442404d84e7489463cda4668d905f0155e00d8cad8cadc0d885a5c00dee9e8002e110085c0ddd8"),
    ("proj_ballistic_pitch_atan2", 0x004890FE, "d94670d9466cd9442404d80df0155e005357d86e74d9c2d8cbd9c2d8cbdec1d9fad9f3dddaddd8d80d64"),
    ("proj_vertical_drop_step", 0x00488D3B, "8b7e348b56104f8bc7897e3489461c8bc8c1e80283e003c1e9048bf83bca898eca010000"),
    ("aoe_splash_tile_range_knockback", 0x0048E744, "8bcf33d2e8332c050085c00f84620100008b7e088b5d088b550c2bfb8b5e0cb990546c00"),
]


def torus_delta(a: int, b: int, span: int) -> int:
    """Shortest signed toroidal delta (a - b) wrapped into [-(span//2), +(span//2)]."""
    d = a - b
    half = span // 2
    if d > half:
        d -= span
    if d < -half:
        d += span
    return d


def is_within_tile_range(
    x1: int, y1: int, z1: int, x2: int, y2: int, z2: int,
    range_tiles: int, map_w: int, map_h: int
) -> tuple[bool, int]:
    """Exact 0x004e1380 3D toroidal tile-range check."""
    dx_sub = torus_delta(x1, x2, map_w) << 5
    dy_sub = torus_delta(y1, y2, map_h) << 5
    dz_sub = (z1 - z2) << 4
    dist_sq_tiles = (dx_sub * dx_sub + dy_sub * dy_sub + dz_sub * dz_sub) >> 10
    dist_tiles = int(math.sqrt(dist_sq_tiles))
    return (dist_sq_tiles <= range_tiles * range_tiles, dist_tiles)


def is_within_subtile_range(
    sx1: int, sy1: int, sz1: int, sx2: int, sy2: int, sz2: int,
    max_sub_range: int, map_w: int, map_h: int
) -> bool:
    """Exact 0x004e1400 3D toroidal sub-tile range check (strict <)."""
    dx = torus_delta(sx1, sx2, map_w << 5)
    dy = torus_delta(sy1, sy2, map_h << 5)
    dz = sz1 - sz2
    return int(math.sqrt(dx * dx + dy * dy + dz * dz)) < max_sub_range


def is_voxel_solid(block_mask_32: bytes, vx: int, vy: int, vz: int) -> bool:
    """Exact 0x004e10e0 8x8x4 terrain block solid-voxel bitmask check."""
    bit = (0x80 >> (vx & 7)) & 0xFF
    return (block_mask_32[((vz & 3) << 3) + (vy & 7)] & bit) != 0


def make_creature_hitbox(height_tiles: int, is_big: bool) -> tuple[list[int], int]:
    """Exact 0x004e1260 creature 16x16 footprint bitmask initializer."""
    if is_big:
        rows = [0x0000, 0x0000] + [0x3FFC] * 12 + [0x0000, 0x0000]
    else:
        rows = [0x1800, 0x3C00, 0x7E00, 0xFF00, 0xFF00, 0x7E00, 0x3C00, 0x1800] + [0x0000] * 8
    return rows, height_tiles


def hitbox_contains(rows: list[int], height_tiles: int, dx: int, dy: int, dz: int) -> bool:
    """Exact 0x004e1200 creature 3D hitbox containment test."""
    if dx < 0 or dx >= 64 or dy < 0 or dy >= 64 or dz < 0 or dz >= (height_tiles << 4):
        return False
    bit = (0x8000 >> (dx >> 2)) & 0xFFFF
    return (rows[dy >> 2] & bit) != 0


class Ray3D:
    """Exact 0x004df260 / 0x004df3a0 / 0x004df500 3D toroidal Bresenham stepper."""

    def __init__(
        self,
        x1: int, y1: int, z1: int,
        x2: int, y2: int, z2: int,
        map_w: int, map_h: int, scale: int,
    ) -> None:
        wrap_w = map_w * scale
        wrap_h = map_h * scale
        if abs(x1 - x2) > abs(x1 + wrap_w - x2):
            x2 -= wrap_w
        if abs(x1 - x2) > abs(x1 - wrap_w - x2):
            x2 += wrap_w
        if abs(y1 - y2) > abs(y1 + wrap_h - y2):
            y2 -= wrap_h
        if abs(y1 - y2) > abs(y1 - wrap_h - y2):
            y2 += wrap_h

        sx = 1 if x2 >= x1 else -1
        dx = abs(x2 - x1)
        sy = 1 if y2 >= y1 else -1
        dy = abs(y2 - y1)
        self.diag_x = sx
        self.diag_y = sy
        if dx >= dy:
            self.xy_major = dx
            self.xy_minor = dy
            self.straight_x = sx
            self.straight_y = 0
        else:
            self.xy_major = dy
            self.xy_minor = dx
            self.straight_x = 0
            self.straight_y = sy
        self.xy_err = self.xy_major
        self.xy_add = 2 * self.xy_major
        self.xy_sub = 2 * self.xy_minor

        sz = 1 if z2 >= z1 else -1
        dz = abs(z2 - z1)
        self.z_diag = sz
        if dz >= self.xy_major:
            self.z_major = dz
            self.z_minor = self.xy_major
            self.z_straight = sz
            self.xy_on_straight = False
        else:
            self.z_major = self.xy_major
            self.z_minor = dz
            self.z_straight = 0
            self.xy_on_straight = True
        self.z_err = self.z_major
        self.z_add = 2 * self.z_major
        self.z_sub = 2 * self.z_minor

    def step(self, x: int, y: int, z: int, dist: int) -> tuple[int, int, int, int]:
        self.z_err -= self.z_sub
        if self.z_err > 0:
            z += self.z_straight
            straight_branch = True
            if self.z_straight != 0:
                dist += 1
        else:
            self.z_err += self.z_add
            z += self.z_diag
            straight_branch = False
            if self.z_diag != 0:
                dist += 1

        if (not straight_branch) or self.xy_on_straight:
            self.xy_err -= self.xy_sub
            if self.xy_err > 0:
                x += self.straight_x
                y += self.straight_y
                dist += 2
            else:
                self.xy_err += self.xy_add
                x += self.diag_x
                y += self.diag_y
                dist += 3
        return x, y, z, dist


def trace_los_quarter_sub(
    sx1: int, sy1: int, sz1: int,
    sx2: int, sy2: int, sz2: int,
    max_sub_range: int,
    map_w: int, map_h: int,
    *,
    is_voxel_blocked: Callable[[int, int, int, int, int, int], bool],
    has_mist: Callable[[int, int, int], bool] = lambda tx, ty, tz: False,
    ignore_mist: bool = False,
    mist_penalty: int = EXPECTED_MIST_LOS_PENALTY,
) -> bool:
    """Exact 0x004e14a0 3D quarter-sub-tile LOS raymarcher."""
    w_sub = map_w << 5
    h_sub = map_h << 5
    sx1 %= w_sub
    sy1 %= h_sub
    sx2 %= w_sub
    sy2 %= h_sub

    x1, y1, z1 = sx1 >> 2, sy1 >> 2, sz1 >> 2
    x2, y2, z2 = sx2 >> 2, sy2 >> 2, sz2 >> 2
    w_q, h_q = w_sub >> 2, h_sub >> 2
    budget = max_sub_range >> 1

    if x1 == x2 and y1 == y2 and z1 == z2:
        return True
    if budget <= 0:
        return False

    ray = Ray3D(x1, y1, z1, x2, y2, z2, map_w, map_h, 8)
    x, y, z, dist = x1, y1, z1, 0
    cur_tx, cur_ty, cur_tz = x >> 3, y >> 3, z >> 2

    while True:
        x, y, z, dist = ray.step(x, y, z, dist)
        if x < 0:
            x += w_q
        elif x >= w_q:
            x -= w_q
        if y < 0:
            y += h_q
        elif y >= h_q:
            y -= h_q

        tx, ty, tz = x >> 3, y >> 3, z >> 2
        if tx != cur_tx or ty != cur_ty or tz != cur_tz:
            cur_tx, cur_ty, cur_tz = tx, ty, tz
            if (not ignore_mist) and has_mist(tx, ty, tz):
                dist += mist_penalty

        if x == x2 and y == y2 and z == z2:
            return True
        if is_voxel_blocked(tx, ty, tz, x & 7, y & 7, z & 3):
            return False
        if dist >= budget:
            return False


def eval_ballistic_arc_step(
    origin_x: int, origin_y: int, origin_z: int,
    vx: float, vy: float, vz: float,
    tick: int,
    *,
    gravity: float = 0.968999981880188,
    pitch_scale: float = 2.5464789867401123,
) -> tuple[int, int, int, int]:
    """Exact 0x00489080..0x004891b3 parabolic ballistic position + 5-frame pitch index."""
    t = float(tick)
    nx = int(origin_x + vx * t)
    ny = int(origin_y + vy * t)
    nz = int(origin_z + vz * t - 0.5 * gravity * t * t)
    vz_t = vz - gravity * t
    horiz = math.hypot(vx, vy)
    pitch = math.atan2(vz_t, horiz)
    raw_idx = 2 - int(math.floor(pitch * pitch_scale + 0.5))
    pitch_frame = max(0, min(4, raw_idx))
    return nx, ny, nz, pitch_frame


def _load_decode_cfg_module() -> Any:
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg_los", decode_path)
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
    spells_cfg_path = media_root / "CFG" / "Encrypted" / "spells.cfg"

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

        # Verify ballistic floating-point constants.
        grav_off = DATA_RAW_START + (0x005E15F0 - DATA_VA_START)
        grav_hex = raw[grav_off : grav_off + 4].hex()
        grav_ok = grav_hex == EXPECTED_GRAVITY_HEX
        constants_result["g_gravity_0x005e15f0"] = {"hex": grav_hex, "expected": EXPECTED_GRAVITY_HEX, "ok": grav_ok}
        if not grav_ok:
            errors.append(f"g_gravity mismatch: got {grav_hex}, expected {EXPECTED_GRAVITY_HEX}")

        half_off = RDATA_RAW_START + (0x005C5A88 - RDATA_VA_START)
        half_hex = raw[half_off : half_off + 8].hex()
        half_ok = half_hex == EXPECTED_HALF_HEX
        constants_result["half_0x005c5a88"] = {"hex": half_hex, "expected": EXPECTED_HALF_HEX, "ok": half_ok}
        if not half_ok:
            errors.append(f"half constant mismatch: got {half_hex}, expected {EXPECTED_HALF_HEX}")

        ps_off = RDATA_RAW_START + (0x005C6264 - RDATA_VA_START)
        ps_hex = raw[ps_off : ps_off + 4].hex()
        ps_ok = ps_hex == EXPECTED_PITCH_SCALE_HEX
        constants_result["pitch_scale_0x005c6264"] = {"hex": ps_hex, "expected": EXPECTED_PITCH_SCALE_HEX, "ok": ps_ok}
        if not ps_ok:
            errors.append(f"pitch_scale constant mismatch: got {ps_hex}, expected {EXPECTED_PITCH_SCALE_HEX}")

        # Verify 27-neighbor 3D search offset table at 0x005e1780.
        nbr_off = DATA_RAW_START + (0x005E1780 - DATA_VA_START)
        actual_nbrs = [struct.unpack_from("<3i", raw, nbr_off + i * 12) for i in range(27)]
        nbr_ok = actual_nbrs == EXPECTED_NEIGHBOR_27
        constants_result["neighbor_27_table_0x005e1780"] = {"count": len(actual_nbrs), "ok": nbr_ok}
        if not nbr_ok:
            errors.append("27-neighbor offset table mismatch at 0x005e1780")

    if not spells_cfg_path.is_file():
        errors.append(f"Missing encrypted spells.cfg at {spells_cfg_path}")
    else:
        decode_cfg = _load_decode_cfg_module()
        _, plain = decode_cfg.decode(spells_cfg_path.read_bytes())
        sections = _parse_cfg(plain.decode("latin1"))
        raw_d1 = sections.get("SPELL_77", {}).get("Data1")
        actual_d1 = int(raw_d1) if raw_d1 is not None else None
        d1_ok = actual_d1 == EXPECTED_MIST_LOS_PENALTY
        cfg_result["SPELL_77.Data1"] = {
            "actual": actual_d1,
            "expected": EXPECTED_MIST_LOS_PENALTY,
            "ok": d1_ok,
        }
        if not d1_ok:
            errors.append(f"spells.cfg [SPELL_77] Data1 mismatch: got {actual_d1}, expected {EXPECTED_MIST_LOS_PENALTY}")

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
        "spells_cfg": cfg_result,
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
        print(f"PE32 LOS/projectile physics verification: {'PASS' if report['ok'] else 'FAIL'} ({ok_count}/{len(anchors)} anchors)")
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    return 1 if (args.strict and not report["ok"]) else 0


if __name__ == "__main__":
    raise SystemExit(main())
