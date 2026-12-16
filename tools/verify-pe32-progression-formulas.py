#!/usr/bin/env python3
"""Verify static PE32 difficulty, rating, SpellBox, and upgrade formulas against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import math
import re
import struct
import sys
from dataclasses import asdict, dataclass
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000
TEXT_RAW_SIZE = 0x1C305E

G_DIFFICULTY_VA = 0x00689924
G_RATING_MAX_VA = 0x006E2034
G_RATING_EARNED_VA = 0x006E2038
G_CHAR_PRICE_CFG_VA = 0x00659958

SPELLBOX_VA_START = 0x00574D00
SPELLBOX_VA_END = 0x0057B600

# Verified exact instruction byte anchors in No-CD Chaos.exe (40209ca7).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("difficulty_loader_health_0", 0x004E7649, "a3ac1f6e006880276e00680001000068"),
    (
        "wizard_stat_scale_entry",
        0x005929AE,
        "8b4d5485c90f847a010000a10c1f6e0085c00f856d010000a1249968008b7540",
    ),
    (
        "wizard_stat_scale_div100",
        0x005929D2,
        "1f6e00b81f85eb510fafd1f7eac1fa058bc2c1e81f03d0b8",
    ),
    (
        "ai_randomness_check",
        0x00423A30,
        "be6400000099f7fe8b0d249968003b148d0c206e007d0db8010000008883dc1d",
    ),
    (
        "campaign_rating_update",
        0x00474571,
        "b9703a6f00e885810f008b0d249968008b1534206e00410fafcd8d0482a334206e00a138206e0003c1a338206e00",
    ),
    (
        "campaign_rating_format",
        0x00474B60,
        "81ec04010000a134206e00539983e2035503c2568bd857baf0a45d00b95d000000c1fb0233edc74424104f000000e81d",
    ),
    (
        "character_price_formula",
        0x004B5D10,
        "5153568bf1578b7e7f8b9eab0000008b472899f7fb8944240cdb44240cd88eb3",
    ),
    (
        "sp_upgrade_level_loop",
        0x00593A90,
        "8b810001000056408981000100008bf0ba02000000b864476c003b30740d83c004423d74476c007ef15ec38991fc0000005e",
    ),
    (
        "lord_king_booster",
        0x00507661,
        "8b892401000083f901751c8b4e18b81f85eb518bd15e0faf1510195e00f7e28bc2c1e80503c1c3",
    ),
    (
        "mana_generation_refund",
        0x0050799F,
        "8b8c0270126b00b81f85eb510faf0d00195e00f7e1c1ea05c1e208",
    ),
]

EXPECTED_DIFFICULTY_XREFS: tuple[int, ...] = (
    0x00423A3A,
    0x0046BD12,
    0x0046BD26,
    0x0046BD77,
    0x0046BD8B,
    0x0047457D,
    0x004B31FC,
    0x004B3459,
    0x004B34FC,
    0x004B3537,
    0x004B3593,
    0x004BF7BC,
    0x004E8736,
    0x004E8920,
    0x004E8AA8,
    0x004E8B2F,
    0x00565608,
    0x0056C743,
    0x005929C7,
    0x00592A0C,
    0x00592A49,
    0x00592A86,
    0x00592AC3,
    0x00592B00,
)

EXPECTED_RATING_MAX_XREFS: tuple[int, ...] = (
    0x00474583,
    0x0047458F,
    0x00474B67,
    0x00474BB8,
    0x004A76B1,
    0x004EA471,
    0x004EA7A0,
)

EXPECTED_RATING_EARNED_XREFS: tuple[int, ...] = (
    0x00474594,
    0x0047459B,
    0x00474BC1,
    0x004A76AB,
    0x004EA487,
    0x004EA7BA,
)

INSTALLED_DIFFICULTY_TABLE: dict[str, tuple[int, int, int, int]] = {
    "HealthModify": (-5, 0, 25, 55),
    "ManaModify": (-25, 0, 25, 50),
    "ControlModify": (-25, 0, 10, 20),
    "MagicResistModify": (-20, 0, 25, 50),
    "IntelligenceModify": (-20, 0, 25, 50),
    "CombatModify": (-50, 0, 50, 100),
    "AIRandomness": (60, 15, 0, 0),
}

RATING_TIER_NAMES: tuple[str, str, str, str] = (
    "Initiate",
    "Apprentice",
    "Adept",
    "Wizard",
)


@dataclass(frozen=True)
class CharacterUpgradeSpec:
    name: str
    minimum: int
    maximum: int
    increment: int
    initial: float
    linear: float
    exponential: float


INSTALLED_CHARACTER_UPGRADE_SPECS: dict[str, CharacterUpgradeSpec] = {
    "Mana": CharacterUpgradeSpec("Mana", 0, 200, 5, 0.0, 0.6, 1.3),
    "Health": CharacterUpgradeSpec("Health", 0, 800, 20, 0.0, 0.6, 1.3),
    "Control": CharacterUpgradeSpec("Control", 0, 40, 1, 0.0, 0.5, 1.4),
    "Law": CharacterUpgradeSpec("Law", 0, 7, 1, 0.0, 22.0, 1.1),
    "Neutral": CharacterUpgradeSpec("Neutral", 0, 7, 1, 0.0, 22.0, 1.1),
    "Chaos": CharacterUpgradeSpec("Chaos", 0, 7, 1, 0.0, 22.0, 1.1),
}


def c_div_trunc(numerator: int, denominator: int) -> int:
    """Exact C/x86 signed integer division truncating toward zero."""
    if denominator == 0:
        raise ZeroDivisionError("division by zero")
    q = abs(numerator) // abs(denominator)
    return -q if (numerator < 0) ^ (denominator < 0) else q


def scale_wizard_stat(
    base_stat: int,
    table_pct: int,
    difficulty_modifier: int,
    game_mode: int = 0,
) -> int:
    """Exact 0x005929ae..0x00592b33 wizard stat scaling formula."""
    if difficulty_modifier == 0 or game_mode != 0:
        return base_stat
    eff_pct = c_div_trunc(table_pct * difficulty_modifier, 100)
    delta = c_div_trunc(base_stat * eff_pct, 100)
    return base_stat + delta


def scale_wizard_stats(
    stats: dict[str, int],
    difficulty: int,
    difficulty_modifier: int,
    game_mode: int = 0,
    table: dict[str, tuple[int, int, int, int]] = INSTALLED_DIFFICULTY_TABLE,
) -> dict[str, int]:
    """Apply 0x005929ae..0x00592b33 to all 6 wizard stats."""
    if not 0 <= difficulty <= 3:
        raise ValueError(f"difficulty out of range 0..3: {difficulty}")
    mapping = {
        "Health": "HealthModify",
        "Mana": "ManaModify",
        "ControlLimit": "ControlModify",
        "MagicResist": "MagicResistModify",
        "Intelligence": "IntelligenceModify",
        "CombatRating": "CombatModify",
    }
    return {
        field: scale_wizard_stat(
            stats[field],
            table[key][difficulty],
            difficulty_modifier,
            game_mode=game_mode,
        )
        for field, key in mapping.items()
    }


def update_campaign_rating(
    rating_max: int,
    rating_earned: int,
    max_region_xp: int,
    earned_mission_xp: int,
    difficulty: int,
) -> tuple[int, int]:
    """Exact 0x00474571..0x0047459a victory rating accumulator update."""
    if not 0 <= difficulty <= 3:
        raise ValueError(f"difficulty out of range 0..3: {difficulty}")
    new_max = rating_max + 4 * max_region_xp
    new_earned = rating_earned + (difficulty + 1) * earned_mission_xp
    return new_max, new_earned


def format_campaign_rating(
    rating_max: int,
    rating_earned: int,
    prefix: str = "Rating:",
    tiers: tuple[str, str, str, str] = RATING_TIER_NAMES,
) -> tuple[str, int, str]:
    """Exact 0x00474b60..0x00474c56 4-tier campaign rating formatter."""
    quarter = c_div_trunc(rating_max, 4)
    tier_index = 0
    pct = 0
    if rating_max != 0:
        if rating_earned <= quarter:
            tier_index = 0
            pct = c_div_trunc(rating_earned * 100, quarter)
        elif rating_earned <= 2 * quarter:
            tier_index = 1
            pct = c_div_trunc(rating_earned * 100, 2 * quarter)
        elif rating_earned <= 3 * quarter:
            tier_index = 2
            pct = c_div_trunc(rating_earned * 100, 3 * quarter)
        else:
            tier_index = 3
            pct = c_div_trunc(rating_earned * 100, rating_max)
    tier_name = tiers[tier_index]
    return tier_name, pct, f"{prefix} {tier_name} ({pct}%)"


def character_upgrade_price(
    current_value: int,
    spec: CharacterUpgradeSpec,
    is_increase: bool = True,
) -> int:
    """Exact 0x004b5d10 Character Screen step pricing formula."""
    index = c_div_trunc(current_value, spec.increment)
    if is_increase:
        index += 1
    raw = spec.initial + math.pow(float(index) * spec.linear, spec.exponential)
    return int(math.trunc(raw))


def wizard_level_for_regions(
    regions_conquered: int,
    thresholds: tuple[int, ...] = (4, 8, 14, 20, 28),
) -> int:
    """Cumulative wizard level matching SPUpgradeLevel at 0x00593a90..0x00593aff."""
    level = 1
    for idx, threshold in enumerate(thresholds):
        if regions_conquered >= threshold:
            level = 2 + idx
    return level


def apply_rank_booster(
    base_stat: int,
    rank: int,
    lord_booster: int = 50,
    king_booster: int = 100,
) -> int:
    """Exact 0x00507661..0x005076a8 Lord/King booster formula (non-negative stats)."""
    if rank == 1:
        return base_stat + (base_stat * lord_booster) // 100
    if rank == 2:
        return base_stat + (base_stat * king_booster) // 100
    return base_stat


def death_mana_refund_fp8(casting_cost: int, mana_generation: int = 20) -> int:
    """Exact 0x0050799f..0x005079b7 creature death mana refund in 24.8 fixed-point."""
    return ((casting_cost * mana_generation) // 100) << 8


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


def _find_imm32_xrefs(data: bytes, target_va: int, va_start: int, va_end: int) -> list[int]:
    raw_start = TEXT_RAW_START + (va_start - TEXT_VA_START)
    raw_end = TEXT_RAW_START + (va_end - TEXT_VA_START)
    region = data[raw_start:raw_end]
    pat = struct.pack("<I", target_va)
    out: list[int] = []
    pos = 0
    while True:
        idx = region.find(pat, pos)
        if idx == -1:
            break
        out.append(va_start + idx)
        pos = idx + 1
    return out


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    """Verify SHA-256, opcode anchors, and xref inventories in Chaos.exe."""
    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    errors: list[str] = []

    if sha256 != EXPECTED_CHAOS_EXE_SHA256:
        errors.append(
            f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
        )

    anchor_results: dict[str, dict[str, Any]] = {}
    for name, va, expected_hex in ANCHOR_SPECS:
        expected_bytes = bytes.fromhex(expected_hex)
        raw_off = TEXT_RAW_START + (va - TEXT_VA_START)
        actual_bytes = data[raw_off : raw_off + len(expected_bytes)]
        ok = actual_bytes == expected_bytes
        anchor_results[name] = {
            "va": f"0x{va:08x}",
            "length": len(expected_bytes),
            "ok": ok,
        }
        if not ok:
            errors.append(
                f"anchor {name} at 0x{va:08x} mismatch: got {actual_bytes.hex()}, expected {expected_hex}"
            )

    text_end = TEXT_VA_START + TEXT_RAW_SIZE
    diff_xrefs = tuple(_find_imm32_xrefs(data, G_DIFFICULTY_VA, TEXT_VA_START, text_end))
    rating_max_xrefs = tuple(
        _find_imm32_xrefs(data, G_RATING_MAX_VA, TEXT_VA_START, text_end)
    )
    rating_earned_xrefs = tuple(
        _find_imm32_xrefs(data, G_RATING_EARNED_VA, TEXT_VA_START, text_end)
    )

    if diff_xrefs != EXPECTED_DIFFICULTY_XREFS:
        errors.append(
            f"g_difficulty xref mismatch: got {len(diff_xrefs)} ({[hex(x) for x in diff_xrefs]})"
        )
    if rating_max_xrefs != EXPECTED_RATING_MAX_XREFS:
        errors.append(
            f"g_rating_max xref mismatch: got {[hex(x) for x in rating_max_xrefs]}"
        )
    if rating_earned_xrefs != EXPECTED_RATING_EARNED_XREFS:
        errors.append(
            f"g_rating_earned xref mismatch: got {[hex(x) for x in rating_earned_xrefs]}"
        )

    spellbox_forbidden_xrefs: dict[str, list[str]] = {}
    for label, va in (
        ("g_difficulty", G_DIFFICULTY_VA),
        ("g_rating_max", G_RATING_MAX_VA),
        ("g_rating_earned", G_RATING_EARNED_VA),
        ("g_char_price_cfg", G_CHAR_PRICE_CFG_VA),
    ):
        hits = _find_imm32_xrefs(data, va, SPELLBOX_VA_START, SPELLBOX_VA_END)
        spellbox_forbidden_xrefs[label] = [f"0x{x:08x}" for x in hits]
        if hits:
            errors.append(f"unexpected SpellBox.CPP xref to {label}: {hits}")

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_size": len(data),
        "exe_sha256": sha256,
        "anchors": anchor_results,
        "xref_counts": {
            "g_difficulty": len(diff_xrefs),
            "g_rating_max": len(rating_max_xrefs),
            "g_rating_earned": len(rating_earned_xrefs),
        },
        "spellbox_forbidden_xrefs": spellbox_forbidden_xrefs,
    }


def verify_installed_configs(media_root: Path) -> dict[str, Any]:
    """Decode chaos.cfg, inspect CharacterScreen/interface text CFGs and Wizards/*.wzd."""
    errors: list[str] = []
    decode_cfg = _load_decode_cfg()

    chaos_cfg_path = media_root / "CFG/Encrypted/chaos.cfg"
    if not chaos_cfg_path.is_file():
        return {"ok": False, "errors": [f"missing {chaos_cfg_path}"]}
    _, plain_chaos = decode_cfg.decode(chaos_cfg_path.read_bytes())
    chaos_sections = _parse_ini_sections(plain_chaos.decode("latin1"))

    diff_sec = chaos_sections.get("DIFFICULTY", {})
    parsed_diff: dict[str, list[int]] = {}
    for prefix, expected_vals in INSTALLED_DIFFICULTY_TABLE.items():
        vals: list[int] = []
        for idx in range(4):
            key = f"{prefix}{idx}"
            if key not in diff_sec:
                errors.append(f"chaos.cfg [DIFFICULTY] missing {key}")
                vals.append(0)
            else:
                vals.append(int(diff_sec[key]))
        parsed_diff[prefix] = vals
        if tuple(vals) != expected_vals:
            errors.append(
                f"chaos.cfg [DIFFICULTY] {prefix} mismatch: got {vals}, expected {list(expected_vals)}"
            )

    mana_sec = chaos_sections.get("MANA_SYSTEM", {})
    mana_system = {
        k: int(mana_sec[k])
        for k in (
            "ManaGeneration",
            "ManaRecoveryDelay",
            "ManaRecovery",
            "HealthReduction",
            "LordBooster",
            "KingBooster",
            "DamagePoints",
        )
        if k in mana_sec
    }
    expected_mana = {
        "ManaGeneration": 20,
        "ManaRecoveryDelay": 30,
        "ManaRecovery": 1,
        "HealthReduction": 0,
        "LordBooster": 50,
        "KingBooster": 100,
        "DamagePoints": 1,
    }
    if mana_system != expected_mana:
        errors.append(
            f"chaos.cfg [MANA_SYSTEM] mismatch: got {mana_system}, expected {expected_mana}"
        )

    level_sec = chaos_sections.get("WIZARD_LEVEL", {})
    sp_levels = [int(x.strip()) for x in level_sec.get("SPUpgradeLevel", "").split(",") if x.strip()]
    mp_levels = [int(x.strip()) for x in level_sec.get("MPUpgradeLevel", "").split(",") if x.strip()]
    if sp_levels != [4, 8, 14, 20, 28]:
        errors.append(f"SPUpgradeLevel mismatch: {sp_levels}")
    if mp_levels != [1, 2, 3, 4, 5]:
        errors.append(f"MPUpgradeLevel mismatch: {mp_levels}")

    # Interface text strings STR_79..STR_82 and STR_93
    text_cfg_path = media_root / "CFG/interface screens text.cfg"
    text_sec = _parse_ini_sections(text_cfg_path.read_text(encoding="latin1")).get("STRINGS", {})
    rating_strings = {
        "prefix": text_sec.get("STR_93", ""),
        "tiers": [text_sec.get(f"STR_{i}", "") for i in (79, 80, 81, 82)],
    }
    if rating_strings["prefix"] != "Rating:" or tuple(rating_strings["tiers"]) != RATING_TIER_NAMES:
        errors.append(f"interface screens text.cfg rating strings mismatch: {rating_strings}")

    # Character Screen [STEPS_COSTS] and bar caps
    char_cfg_path = media_root / "Interface/CharacterScreen/screen (Character Screen).cfg"
    char_sections = _parse_ini_sections(char_cfg_path.read_text(encoding="latin1"))
    steps_sec = char_sections.get("STEPS_COSTS", {})
    bar_map = {
        "Mana": ("STATBAR_1", "Mana"),
        "Health": ("STATBAR_2", "Health"),
        "Control": ("STATBAR_3", "Control"),
        "Law": ("SPRITEBAR_1", "Talisman"),
        "Neutral": ("SPRITEBAR_2", "Talisman"),
        "Chaos": ("SPRITEBAR_3", "Talisman"),
    }
    parsed_char_specs: dict[str, dict[str, Any]] = {}
    for key, (bar_sec_name, step_prefix) in bar_map.items():
        bar_sec = char_sections.get(bar_sec_name, {})
        spec = CharacterUpgradeSpec(
            name=key,
            minimum=int(bar_sec.get("minValue", "-1")),
            maximum=int(bar_sec.get("maxValue", "-1")),
            increment=int(steps_sec.get(f"{step_prefix}_IncrementAmount", "0")),
            initial=float(steps_sec.get(f"{step_prefix}_InitialCost", "-1")),
            linear=float(steps_sec.get(f"{step_prefix}_LinearComponent", "-1")),
            exponential=float(steps_sec.get(f"{step_prefix}_ExponentialComponent", "-1")),
        )
        parsed_char_specs[key] = asdict(spec)
        if spec != INSTALLED_CHARACTER_UPGRADE_SPECS[key]:
            errors.append(
                f"CharacterScreen {key} mismatch: got {spec}, expected {INSTALLED_CHARACTER_UPGRADE_SPECS[key]}"
            )

    # Census Wizards/*.wzd DifficultyModifier values
    wzd_dir = media_root / "Wizards"
    wzd_counts: dict[str, int] = {}
    allied_minus_50: list[str] = []
    wzd_files = sorted(wzd_dir.glob("*.wzd"))
    if not wzd_files:
        errors.append(f"no .wzd files found in {wzd_dir}")
    for wzd_path in wzd_files:
        txt = wzd_path.read_text(encoding="latin1", errors="replace")
        m = re.search(r"(?im)^\s*DifficultyModifier\s*=\s*(-?\d+)", txt)
        val = int(m.group(1)) if m else 0
        wzd_counts[str(val)] = wzd_counts.get(str(val), 0) + 1
        if val == -50:
            allied_minus_50.append(wzd_path.stem)

    if len(allied_minus_50) != 24:
        errors.append(
            f"expected 24 allied wizards with DifficultyModifier=-50, found {len(allied_minus_50)}"
        )

    return {
        "ok": not errors,
        "errors": errors,
        "difficulty_table": parsed_diff,
        "mana_system": mana_system,
        "wizard_levels": {"SPUpgradeLevel": sp_levels, "MPUpgradeLevel": mp_levels},
        "rating_strings": rating_strings,
        "character_upgrade_specs": parsed_char_specs,
        "wizard_difficulty_modifier_census": {
            "total_wzd_files": len(wzd_files),
            "counts_by_value": wzd_counts,
            "allied_minus_50_count": len(allied_minus_50),
            "allied_minus_50": allied_minus_50,
        },
    }


def run_verification(media_root: Path) -> dict[str, Any]:
    binary_report = verify_pe32_binary(media_root / "Chaos.exe")
    config_report = verify_installed_configs(media_root)
    return {
        "ok": binary_report["ok"] and config_report["ok"],
        "media_root": str(media_root),
        "binary": binary_report,
        "configs": config_report,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 progression formulas against installed Chaos.exe and CFGs."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to installed No-CD game directory (default: working/game-nocd)",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any binary or config verification check fails",
    )
    parser.add_argument(
        "--stdout-json",
        action="store_true",
        help="Emit full JSON report to stdout",
    )
    parser.add_argument(
        "--json",
        type=Path,
        help="Optional path to write JSON report",
    )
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
        wzd_census = report["configs"].get("wizard_difficulty_modifier_census", {})
        print(
            f"PE32 progression formula verification: {status} "
            f"(anchors {anchors_ok}/{anchors_total}, "
            f"g_difficulty xrefs {report['binary']['xref_counts']['g_difficulty']}/24, "
            f"allied -50 wizards {wzd_census.get('allied_minus_50_count', 0)}/24)"
        )
        for err in report["binary"]["errors"] + report["configs"]["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
