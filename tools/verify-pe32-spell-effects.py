#!/usr/bin/env python3
"""Verify static PE32 spell effect dispatch table and core spell family formulas against Chaos.exe."""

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
SPELL_STRUCT_STRIDE = 721  # 0x2d1

DISPATCH_INDEX_VA = 0x0048EAD0  # 103-byte index table for spell IDs 0..102
DISPATCH_TABLE_VA = 0x0048EA2C  # 32-bit handler VA table
DISPATCH_SPELL_COUNT = 103

EXPECTED_DISPATCH_HANDLERS: dict[int, int] = {
    1: 0x0048B4EE,   # Brownie (summon family 0..26)
    33: 0x0048D92F,  # Gooey Blob
    34: 0x0048E014,  # Meteor Shower
    35: 0x0048E49B,  # Tangle Vine
    38: 0x0048D198,  # Bury
    41: 0x0048B532,  # Cure
    42: 0x0048C3F3,  # Blood Lust
    43: 0x0048B8C6,  # Disenchant
    44: 0x0048B722,  # Earthbind
    46: 0x0048C49A,  # Gorgon Stare
    50: 0x0048D033,  # Lure
    52: 0x0048C67F,  # Raise Dead
    54: 0x0048BE83,  # Subversion
    58: 0x0048DB4C,  # Fire
    60: 0x0048C4B1,  # Unsummon
    62: 0x0048B306,  # Super Fireball
    65: 0x0048D85B,  # Pestilence (shared totem/aura)
    68: 0x0048E986,  # Sloth
    69: 0x0048D85B,  # Totem of Life (shared totem/aura)
    70: 0x0048D85B,  # Guardian (shared totem/aura)
    71: 0x0048B191,  # Fireball
    72: 0x0048DC89,  # Lightning
    74: 0x0048D767,  # Iron Skin
    75: 0x0048E8F3,  # Tornado
    76: 0x0048E5FF,  # Terror
    77: 0x0048D679,  # Magic Mist
    78: 0x0048E3E9,  # Scythian Bow
    79: 0x0048E2F3,  # Lucifers Farewell
    80: 0x0048BCD6,  # Levitate
    81: 0x0048D49E,  # Judgement
    82: 0x0048C5EA,  # Haste
    83: 0x0048E25F,  # Excalibur
    84: 0x0048E37D,  # Ornithopter
    85: 0x0048B697,  # Invisibility
    86: 0x0048CBA9,  # Illusion
    87: 0x0048DD6F,  # Chain Lightning
    88: 0x0048DDE1,  # Storm Lightning
    89: 0x0048B306,  # Super Fireball (alt)
    91: 0x0048D85B,  # Totem of Fear (shared totem/aura)
    92: 0x0048D85B,  # Lorelei (shared totem/aura)
    93: 0x0048B38D,  # Arrow (shared projectile 93..96)
    97: 0x0048E5CA,  # Hypnotic Gaze
    98: 0x0048B449,  # Magic Arrow
    99: 0x0048B1F0,  # Fire Attack
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "dispatch_switch_table",
        0x0048B173,
        "8b454c83c40c83f8660f878e38000033d28a90d0ea4800ff24952cea4800",
    ),
    (
        "fireball_direct_dmg",
        0x0048B191,
        "a1bcdb6b008bcd50e8523b00008b4d443bce741c",
    ),
    (
        "cure_heal_and_cleanse",
        0x0048B5C2,
        "8d14808d14d2c1e2048b840274126b0050e818c107008b8d98010000e86dab08008b8d980100006a006a006a00c781d5",
    ),
    (
        "invisibility_set_dur",
        0x0048B6D6,
        "8b454c8d14808d14d2c1e2048b8402c9136b0050e891c908008b8598",
    ),
    (
        "disenchant_strip_buffs",
        0x0048BAE0,
        "8b8d980100008b819000000085c0741a6a00e8c9c508008b8d980100006a0581",
    ),
    (
        "blood_lust_set_dur",
        0x0048C44D,
        "8b454c8d14808d14d2c1e2048b8402c9136b0050e89abc08008b",
    ),
    (
        "unsummon_hp_ratio_refund",
        0x0048C589,
        "85f6be5600000075068bb1a80000008bb9e4000000e84db007008bc88d04b68d14c0c1e2048b843270126b0033d20fafc7c1e008f7f18b8d9801",
    ),
    (
        "haste_set_dur",
        0x0048C640,
        "a1bbfa6b0050e8c53409008b4d10",
    ),
    (
        "iron_skin_set_dur",
        0x0048D808,
        "8b454c8d0c808d0cc9c1e1048b9401c9136b008b8d9801000052e899a808008b",
    ),
    (
        "chain_lightning_dmg_hop",
        0x0048DD96,
        "8b85120200008b4d608d95160200005250518b8d98010000e8ad6a0800397548740f8b55648b8d9801000052e8c9",
    ),
    (
        "storm_lightning_chance",
        0x0048DDE1,
        "33ffb9c81a6e00576a64e8500d00008bf0a1301f6e00",
    ),
    (
        "apply_spell_damage_entry",
        0x0048ECF0,
        "8bd15355568b42485783f8ff742d8b8a9801000085c90f84250100008d82160200008b9212020000508b4424185250e83c5b08005f5e5d5b",
    ),
]


def unsummon_mana_refund_fp8(
    species_summon_cost: int,
    current_hp: int,
    max_hp: int,
    *,
    is_illusion: bool = False,
    illusion_spell_cost: int = 12,
) -> int:
    """Exact 0x0048c589..0x0048c5dd Unsummon proportional HP mana refund in 24.8 fp."""
    if max_hp <= 0 or current_hp <= 0:
        return 0
    cost = illusion_spell_cost if is_illusion else species_summon_cost
    return ((cost * current_hp) << 8) // max_hp


def storm_lightning_strikes(roll_0_to_99: int, spell_strength: int = 7) -> bool:
    """Exact 0x0048dde1..0x0048de22 Storm Lightning per-tick strike roll."""
    return roll_0_to_99 < spell_strength


def cure_heal_hp(current_hp: int, max_hp: int, spell_strength: int = 100) -> int:
    """Exact 0x0048b5c2..0x0048b5d8 Cure heal clamped to max_hp."""
    if current_hp <= 0:
        return current_hp
    return min(max_hp, current_hp + spell_strength)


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

    idx_off = TEXT_RAW_START + (DISPATCH_INDEX_VA - TEXT_VA_START)
    tbl_off = TEXT_RAW_START + (DISPATCH_TABLE_VA - TEXT_VA_START)
    dispatch_map: dict[int, int] = {}
    for sid in range(DISPATCH_SPELL_COUNT):
        slot = data[idx_off + sid]
        va = struct.unpack_from("<I", data, tbl_off + slot * 4)[0]
        dispatch_map[sid] = va

    dispatch_mismatches: list[str] = []
    for sid, expected_va in EXPECTED_DISPATCH_HANDLERS.items():
        actual_va = dispatch_map.get(sid)
        if actual_va != expected_va:
            dispatch_mismatches.append(
                f"SPELL_{sid}: got 0x{actual_va:08x}, expected 0x{expected_va:08x}"
            )
    if dispatch_mismatches:
        errors.append(f"dispatch jump table mismatches: {dispatch_mismatches}")

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "dispatch_verified_count": len(EXPECTED_DISPATCH_HANDLERS) - len(dispatch_mismatches),
        "dispatch_expected_count": len(EXPECTED_DISPATCH_HANDLERS),
        "unique_handler_count": len(set(dispatch_map.values())),
    }


def verify_installed_configs(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    dec = _load_decode_cfg()
    _, plain = dec.decode((media_root / "CFG/Encrypted/spells.cfg").read_bytes())
    spells = _parse_ini_sections(plain.decode("latin1"))

    checks = {
        41: ("Cure", "SpellStrength", 100),
        42: ("Blood Lust", "Duration", 600),
        43: ("Disenchant", "SpellStrength", 11),
        62: ("Super Fireball", "Damage", 100),
        71: ("Fireball", "Damage", 20),
        74: ("Iron Skin", "Duration", 800),
        82: ("Haste", "Duration", 700),
        85: ("Invisibility", "Duration", 600),
        86: ("Illusion", "ManaCost", 12),
        87: ("Chain Lightning", "Damage", 70),
        88: ("Storm Lightning", "SpellStrength", 7),
    }
    verified: dict[str, dict[str, Any]] = {}
    for sid, (exp_name, field, exp_val) in checks.items():
        sec = spells.get(f"SPELL_{sid}", {})
        nm = sec.get("TextName", "")
        val = int(sec.get(field, "-1"))
        ok = nm == exp_name and val == exp_val
        verified[f"SPELL_{sid}"] = {"name": nm, "field": field, "value": val, "ok": ok}
        if not ok:
            errors.append(
                f"SPELL_{sid} mismatch: got ({nm!r}, {field}={val}), expected ({exp_name!r}, {exp_val})"
            )

    return {
        "ok": not errors,
        "errors": errors,
        "verified_spells": verified,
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
        description="Verify static PE32 spell effect dispatch table and core spell family formulas."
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
            f"PE32 spell effects verification: {status} "
            f"(anchors {anchors_ok}/{anchors_total}, "
            f"dispatch {report['binary']['dispatch_verified_count']}/{report['binary']['dispatch_expected_count']}, "
            f"unique_handlers={report['binary']['unique_handler_count']})"
        )
        for err in report["binary"]["errors"] + report["configs"]["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
