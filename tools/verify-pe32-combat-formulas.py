#!/usr/bin/env python3
"""Verify static PE32 combat, spell resistance, armour, and creature rank formulas against Chaos.exe."""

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
TEXT_RAW_SIZE = 0x1C305E

SPELL_TABLE_BASE_VA = 0x006B1268
SPELL_STRUCT_STRIDE = 721  # 0x2d1 = 5 * 9 * 16 + 1
IRON_SKIN_SPELL_ID = 74
IRON_SKIN_STRENGTH_VA = SPELL_TABLE_BASE_VA + IRON_SKIN_SPELL_ID * SPELL_STRUCT_STRIDE + 0x0C  # 0x006be2de

DO_MR_CHECK_VA = 0x006B13D5
DO_IT_CHECK_VA = 0x006B13D9
DO_BR_CHECK_VA = 0x006B13DD
ADD_CREATURE_XP_VA = 0x00514E40

COMBAT_MOD_FACING_VA = 0x005E1758
COMBAT_MOD_HEIGHT_VA = 0x005E1778
COMBAT_MOD_IMPETUS_VA = 0x005E177C

# Verified exact instruction byte anchors in No-CD Chaos.exe (40209ca7).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("combat_mod_impetus_store", 0x004E57C2, "b8f40100008d0480992bc2d1f8a37c175e00"),
    ("combat_mod_facing_loop", 0x004E58CC, "c744241c01000000bf58175e00395c24"),
    (
        "melee_flying_div3",
        0x0050C453,
        "8b8eac0000008b8c81a0010000b856555555f7e98bcac1ea1f03caeb0d",
    ),
    (
        "melee_height_facing",
        0x0050C4BB,
        "8b46108b53102bc233ed85c07e088b2d78175e00eb0a7d088b2d78175e00f7dd538bcee84d0400008b0c8558175e008b866c010000",
    ),
    (
        "melee_impetus_tiers",
        0x0050C50A,
        "3de80300007e168b0d7c175e008d148d0000000089542414e98f0000003dee0200007e278b3d7c175e008d8812",
    ),
    (
        "melee_mod_div256_rng257",
        0x0050C5D1,
        "85ed74138bc50fafc79981e2ff00000003c2c1f80803f833c985ff0f9cc14923f9b9c81a6e00e8041c040025ffffff7fb90101000099f7f9",
    ),
    (
        "melee_rng_div128_rank",
        0x0050C628,
        "8bc50fafc79983e27f03c28bc8c1f90785c90f8ee40200008b86240100008bd183f8018954241075088b1510195e00eb0b83f80275208b1514195e00",
    ),
    (
        "melee_stun_check",
        0x0050C77E,
        "b9c81a6e00e8781a040025ffffff7fb96400000099f7f9a1301f6e0085c08bfa741468a916000068",
    ),
    (
        "apply_damage_armour_giant",
        0x00514892,
        "8b879000000085c0742ba1dee26b00ba640000002bd0b81f85eb510fafd6f7e2c1ea058bce8bf22bce518bcfe89db4000085f67e768b871d08000085c0740d8bc69983e20303c2c1f8028bf0",
    ),
    (
        "creature_xp_lord_king",
        0x00514E70,
        "8b8ee400000085c90f84130200008b4424108b96280100008b9e2401000003d085db8996280100008bfa0f85d80000008b86a8000000558d",
    ),
    (
        "ranged_lrc_rng_rank",
        0x00515D4A,
        "e8b184030025ffffff7fb90101000099f7f9a1301f6e0085c08bea7414689e29000068109c5e00b9787d6500e895fdf6ff0fafdd8b8624010000c1eb",
    ),
    (
        "spell_resist_hyperbolic",
        0x0048BA74,
        "8b88d5136b0085c975148b88d9136b0085c9750a8b88dd136b0085c9744eb9c81a6e00e864270c0025ffffff7fb96400",
    ),
    (
        "spell_resist_formula_div",
        0x0048BAC8,
        "8d0c3e8d34b633d28d04b6c1e002f7f13bd80f83ad130000",
    ),
]

EXPECTED_DO_MR_CHECK_XREFS: tuple[int, ...] = (
    0x0048BA76,
    0x0048BF7F,
    0x0048D375,
    0x0048D502,
    0x0048EC40,
)

EXPECTED_ADD_CREATURE_XP_CALLS: tuple[int, ...] = (
    0x0050C757,
    0x00515EF6,
    0x0052AEBC,
    0x00568CC9,
    0x00568CE8,
    0x0056A833,
    0x0056A85A,
)

INSTALLED_COMBAT_MODIFIERS_CFG = {
    "RelativeFacing": [0, 0, 10, 25, 50, 25, 10, 0],
    "RelativeHeight": 25,
    "Impetus": 50,
}


def c_div_trunc(numerator: int, denominator: int) -> int:
    """Exact C / x86 signed integer division truncating toward zero."""
    if denominator == 0:
        raise ZeroDivisionError("division by zero")
    q = abs(numerator) // abs(denominator)
    return -q if (numerator < 0) ^ (denominator < 0) else q


def pct_to_combat_fp256(pct: int) -> int:
    """Exact 0x004e57c2..0x004e5979 clamp [0, 500] and (val * 5) / 2 conversion."""
    clamped = max(0, min(500, pct))
    return c_div_trunc(clamped * 5, 2)


def impetus_bonus_fp256(charge_speed: int, impetus_fp256: int = 125) -> int:
    """Exact 0x0050c50a..0x0050c5b6 4-tier piecewise-linear charge impetus bonus."""
    if charge_speed > 1000:
        return 4 * impetus_fp256
    if charge_speed > 750:
        return 3 * impetus_fp256 + c_div_trunc((charge_speed - 750) * impetus_fp256, 250)
    if charge_speed > 500:
        return 2 * impetus_fp256 + c_div_trunc((charge_speed - 500) * impetus_fp256, 250)
    if charge_speed > 200:
        return impetus_fp256 + c_div_trunc((charge_speed - 200) * impetus_fp256, 300)
    return 0


def compute_melee_damage(
    base_hth: int,
    roll_0_to_256: int,
    *,
    attacker_flying: bool = False,
    defender_flying: bool = False,
    melee_bonus_pct: int = 0,
    berserk: bool = False,
    height_cmp: int = 0,
    facing_sector: int = 0,
    charging: bool = False,
    charge_speed: int = 0,
    target_vulnerable: bool = False,
    attacker_rank: int = 0,
    attacker_giant: bool = False,
    relative_height_fp: int = 62,
    relative_facing_fp: tuple[int, ...] = (0, 0, 25, 62, 125, 62, 25, 0),
    impetus_fp: int = 125,
    lord_booster: int = 50,
    king_booster: int = 100,
) -> int:
    """Exact 0x0050c439..0x0050c693 melee combat damage formula."""
    dmg = c_div_trunc(base_hth, 3) if (defender_flying and not attacker_flying) else base_hth
    if melee_bonus_pct != 0:
        dmg += c_div_trunc(dmg * melee_bonus_pct, 100)
    if berserk:
        dmg *= 2

    mod = 0
    if height_cmp > 0:
        mod += relative_height_fp
    elif height_cmp < 0:
        mod -= relative_height_fp
    mod += relative_facing_fp[facing_sector & 7]
    if charging:
        mod += impetus_bonus_fp256(charge_speed, impetus_fp)
    if target_vulnerable:
        mod += 50  # 0x32 at 0x0050c5ce

    if mod != 0:
        dmg += c_div_trunc(dmg * mod, 256)
    if dmg < 0:
        dmg = 0

    hit = c_div_trunc(dmg * roll_0_to_256, 128)
    if hit <= 0:
        return 0
    if attacker_rank == 1:
        hit += c_div_trunc(hit * lord_booster, 100)
    elif attacker_rank == 2:
        hit += c_div_trunc(hit * king_booster, 100)
    if attacker_giant:
        hit *= 4
    return hit


def compute_ranged_damage(
    base_lrc: int,
    roll_0_to_256: int,
    *,
    attacker_flying: bool = False,
    defender_flying: bool = False,
    attacker_rank: int = 0,
    lord_booster: int = 50,
    king_booster: int = 100,
) -> int:
    """Exact 0x00515d05..0x00515dc0 ranged (LRC) damage formula."""
    base = c_div_trunc(base_lrc, 3) if (defender_flying and not attacker_flying) else base_lrc
    if base <= 0:
        return 0
    hit = (base * roll_0_to_256) >> 7
    if attacker_rank == 1:
        hit += (hit * lord_booster) // 100
    elif attacker_rank == 2:
        hit += (hit * king_booster) // 100
    return hit


def apply_damage_mitigation(
    damage: int,
    *,
    iron_skin_active: bool = False,
    iron_skin_strength: int = 66,
    defender_giant: bool = False,
    invulnerable: bool = False,
) -> tuple[int, int]:
    """Exact 0x00514860..0x005148de ApplyDamage mitigation -> (final_damage, iron_skin_absorbed)."""
    if damage <= 0 or invulnerable:
        return 0, 0
    absorbed = 0
    if iron_skin_active:
        remaining = (damage * (100 - iron_skin_strength)) // 100
        absorbed = damage - remaining
        damage = remaining
        if damage <= 0:
            return 0, absorbed
    if defender_giant:
        damage = c_div_trunc(damage, 4)
    return max(0, damage), absorbed


def spell_resist_chance_pct(spell_strength: int, target_resistance: int) -> int:
    """Exact 0x0048bac8..0x0048bad8 hyperbolic chancePct = floor((S * 100) / (S + R))."""
    denom = spell_strength + target_resistance
    if denom <= 0:
        return 0
    return (spell_strength * 100) // denom


def spell_lands(
    roll_0_to_99: int,
    spell_strength: int,
    target_resistance: int,
    *,
    do_mr_check: bool = True,
    do_it_check: bool = False,
    do_br_check: bool = False,
) -> bool:
    """Exact 0x0048ba74..0x0048bada spell resistance check."""
    if not (do_mr_check or do_it_check or do_br_check):
        return True
    return roll_0_to_99 < spell_resist_chance_pct(spell_strength, target_resistance)


def promote_creature_rank(
    current_rank: int,
    new_xp: int,
    lord_xp_threshold: int,
    king_xp_threshold: int,
    *,
    species_king_already_exists: bool = False,
    species_id: int = 1,
    alive: bool = True,
) -> int:
    """Exact 0x00514e45..0x00514fb8 creature Lord/King promotion check (strict >)."""
    if not alive or species_id in (0, 24, 25, 26):
        return current_rank
    if current_rank == 0 and new_xp > lord_xp_threshold:
        return 1
    if current_rank == 1 and new_xp > king_xp_threshold and not species_king_already_exists:
        return 2
    return current_rank


def _load_decode_cfg():
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def _parse_ini_sections(text: str) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    current = ""
    for raw_line in text.splitlines():
        line = raw_line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            current = line[1:-1].strip()
            sections.setdefault(current, {})
            continue
        if "=" in line:
            key, val = line.split("=", 1)
            sections.setdefault(current, {})[key.strip()] = val.strip()
    return sections


def _find_imm32_xrefs(data: bytes, target_va: int) -> list[int]:
    region = data[TEXT_RAW_START : TEXT_RAW_START + TEXT_RAW_SIZE]
    pat = struct.pack("<I", target_va)
    out: list[int] = []
    pos = 0
    while True:
        idx = region.find(pat, pos)
        if idx == -1:
            break
        out.append(TEXT_VA_START + idx)
        pos = idx + 1
    return out


def _find_rel32_calls(data: bytes, target_va: int) -> list[int]:
    region = data[TEXT_RAW_START : TEXT_RAW_START + TEXT_RAW_SIZE]
    out: list[int] = []
    for i in range(len(region) - 5):
        if region[i] == 0xE8:
            rel = struct.unpack_from("<i", region, i + 1)[0]
            if (TEXT_VA_START + i + 5 + rel) == target_va:
                out.append(TEXT_VA_START + i)
    return out


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    """Verify SHA-256, combat/spell/XP anchors, and xrefs in Chaos.exe."""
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

    mr_xrefs = tuple(_find_imm32_xrefs(data, DO_MR_CHECK_VA))
    xp_calls = tuple(_find_rel32_calls(data, ADD_CREATURE_XP_VA))
    if mr_xrefs != EXPECTED_DO_MR_CHECK_XREFS:
        errors.append(f"DoMRCheck xrefs mismatch: {[hex(x) for x in mr_xrefs]}")
    if xp_calls != EXPECTED_ADD_CREATURE_XP_CALLS:
        errors.append(f"AddCreatureExperience calls mismatch: {[hex(x) for x in xp_calls]}")

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "xref_counts": {
            "do_mr_check": len(mr_xrefs),
            "add_creature_xp_calls": len(xp_calls),
        },
        "iron_skin_strength_va": f"0x{IRON_SKIN_STRENGTH_VA:08x}",
    }


def verify_installed_configs(media_root: Path) -> dict[str, Any]:
    """Decode chaos.cfg, HTH.cfg, spells.cfg, and creature.cfg and verify key invariants."""
    errors: list[str] = []
    dec = _load_decode_cfg()

    def load_encrypted(rel: str) -> dict[str, dict[str, str]]:
        p = media_root / rel
        _, plain = dec.decode(p.read_bytes())
        return _parse_ini_sections(plain.decode("latin1"))

    chaos = load_encrypted("CFG/Encrypted/chaos.cfg")
    cm = chaos.get("COMBAT_MODIFIERS", {})
    facing = [int(x.strip()) for x in cm.get("RelativeFacing", "").split(",") if x.strip()]
    height = int(cm.get("RelativeHeight", "-1"))
    impetus = int(cm.get("Impetus", "-1"))
    if facing != INSTALLED_COMBAT_MODIFIERS_CFG["RelativeFacing"]:
        errors.append(f"RelativeFacing mismatch: {facing}")
    if height != INSTALLED_COMBAT_MODIFIERS_CFG["RelativeHeight"]:
        errors.append(f"RelativeHeight mismatch: {height}")
    if impetus != INSTALLED_COMBAT_MODIFIERS_CFG["Impetus"]:
        errors.append(f"Impetus mismatch: {impetus}")

    hth = load_encrypted("CFG/Encrypted/HTH.cfg")
    for required_sec in ("HTH_Matrix", "Stun_Matrix", "LRC_Matrix"):
        rows = hth.get(required_sec, {})
        if len(rows) < 28:
            errors.append(f"HTH.cfg [{required_sec}] expected >=28 rows, found {len(rows)}")

    spells = load_encrypted("CFG/Encrypted/spells.cfg")
    iron_skin = spells.get("SPELL_74", {})
    iron_skin_name = iron_skin.get("TextName", "")
    iron_skin_strength = int(iron_skin.get("SpellStrength", "-1"))
    if iron_skin_name != "Iron Skin" or iron_skin_strength != 66:
        errors.append(
            f"SPELL_74 mismatch: TextName={iron_skin_name!r}, SpellStrength={iron_skin_strength}"
        )

    mr_checked_spells = [
        sec for sec, kv in spells.items() if sec.startswith("SPELL_") and kv.get("DoMRCheck", "").upper() == "TRUE"
    ]

    creatures = load_encrypted("CFG/Encrypted/creature.cfg")
    creature_rows = 0
    for sid in range(28):
        if f"CREATURE_{sid}" in creatures:
            creature_rows += 1
    if creature_rows != 28:
        errors.append(f"creature.cfg expected 28 species (0..27), found {creature_rows}")

    return {
        "ok": not errors,
        "errors": errors,
        "combat_modifiers": {
            "cfg_facing": facing,
            "fp256_facing": [pct_to_combat_fp256(x) for x in facing],
            "cfg_height": height,
            "fp256_height": pct_to_combat_fp256(height),
            "cfg_impetus": impetus,
            "fp256_impetus": pct_to_combat_fp256(impetus),
        },
        "iron_skin": {
            "spell_id": IRON_SKIN_SPELL_ID,
            "name": iron_skin_name,
            "spell_strength": iron_skin_strength,
            "remaining_pct": 100 - iron_skin_strength,
        },
        "mr_checked_spell_count": len(mr_checked_spells),
        "creature_species_count": creature_rows,
    }


def run_verification(media_root: Path) -> dict[str, Any]:
    binary = verify_pe32_binary(media_root / "Chaos.exe")
    configs = verify_installed_configs(media_root)
    return {
        "ok": binary["ok"] and configs["ok"],
        "media_root": str(media_root),
        "binary": binary,
        "configs": configs,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 combat, spell resistance, armour, and rank formulas."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to installed No-CD game directory (default: working/game-nocd)",
    )
    parser.add_argument("--strict", action="store_true", help="Exit non-zero on failure")
    parser.add_argument("--stdout-json", action="store_true", help="Emit JSON report to stdout")
    parser.add_argument("--json", type=Path, help="Optional path to write JSON report")
    args = parser.parse_args(argv)

    report = run_verification(args.media)
    encoded = json.dumps(report, indent=2, sort_keys=True) + "\n"
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(encoded, encoding="utf-8")
    if args.stdout_json:
        sys.stdout.write(encoded)
    else:
        status = "PASS" if report["ok"] else "FAIL"
        anchors_ok = sum(1 for a in report["binary"]["anchors"].values() if a["ok"])
        anchors_total = len(report["binary"]["anchors"])
        print(
            f"PE32 combat/spell/rank verification: {status} "
            f"(anchors {anchors_ok}/{anchors_total}, "
            f"DoMRCheck xrefs {report['binary']['xref_counts']['do_mr_check']}/5, "
            f"AddCreatureXP calls {report['binary']['xref_counts']['add_creature_xp_calls']}/7)"
        )
        for err in report["binary"]["errors"] + report["configs"]["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
