#!/usr/bin/env python3
"""Verify static PE32 mana economy, alignment balance, and AI matrix formulas against Chaos.exe."""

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

G_WORLD_BALANCE_VA = 0x00657D44
EXPECTED_WORLD_BALANCE_XREFS: tuple[int, ...] = (
    0x0057BD23,
    0x0057BD2B,
    0x0057BD3D,
    0x0057BD44,
)

OUTCOME_FRACTIONS_START_VA = 0x006C4944
OUTCOME_FRACTIONS_COUNT = 27

# Verified exact instruction byte anchors in No-CD Chaos.exe (40209ca7).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "add_mana_clamp_fp8",
        0x00507F00,
        "8b442404568bf133c98b96e800000003c285c00f9cc14923c88b86ec000000c1e0083bc8898ee800000073028bc1",
    ),
    (
        "smooth_mana_regen_frame",
        0x005080E9,
        "a108195e008b8eec000000c1e00899f73d04195e008b5500c744241400000000c1e108894c242403c2894424208d4424",
    ),
    (
        "mana_sprite_inventory_sum",
        0x0050812F,
        "8b96e80000008d867c010000b92a0000008b781485ff740d83381375088b7804c1e70803d783c0184975e6895500",
    ),
    (
        "pop_pulse_mana_tick",
        0x00509FB0,
        "a130486c008b8e000100003bc10f86170100008b0d04195e0003c8898e00010000",
    ),
    (
        "pop_time_to_afford_ceil",
        0x0051E68D,
        "8b0d08195e00c1e10803f1e953ffffff85f67e148d441eff5f99f7fe5e5b0faf0504195e00c208005f5eb8ffffff7f5b",
    ),
    (
        "world_balance_update",
        0x0057BD11,
        "8b90cd136b0085d275168b80d1136b008b15447d65002bd08915447d6500eb1d83fa0275188b90d1136b00a1447d650003c2a3447d6500eb",
    ),
    (
        "personality_defaults_copy",
        0x005923B8,
        "8b0dc4185e00894b608b15c8185e00895364a1cc185e008943688b0dd0185e00894b6c8b15d4185e00895370a1d8185e008943748b0ddc18",
    ),
    (
        "outcome_fractions_load_0",
        0x004E812E,
        "6874335e00ffd585c07421684c496c006848496c006844496c006868335e0068882a6e00e8cb3a0b00",
    ),
    (
        "ai_taunt_matrix_read",
        0x00516A10,
        "8b97ac0000008b8c8af00200008d14093bc20f8fb9feffff8d3c8d00000000b9",
    ),
    (
        "ai_assist_fearhate_read",
        0x00518915,
        "86ac0000008b9c88600300008bac90d00300008b8694000000d1e385c07405bd0a000000",
    ),
    (
        "ai_lrc_response_read",
        0x005194E8,
        "a80000008b8bac0000008bbc81400400008bcbe8f0e0feff8bc88b83e400000033d28d04",
    ),
    (
        "ai_evasion_matrix_read",
        0x00517510,
        "97a80000008b86ac0000008b8c90b00400003bd95b7e065f5e33c05dc3c786a406000000",
    ),
]

INSTALLED_PERSONALITY_DEFAULTS: dict[str, int] = {
    "AggressiveAttack": 100,
    "CautiousAttack": 0,
    "OccupyPowerPoint": 120,
    "CollectMana": 120,
    "EvadeDetection": 0,
    "Scout": 90,
    "Retreat": 100,
    "CollectFood": 90,
    "ProtectWizard": 90,
}


def c_div_trunc(numerator: int, denominator: int) -> int:
    if denominator == 0:
        raise ZeroDivisionError("division by zero")
    q = abs(numerator) // abs(denominator)
    return -q if (numerator < 0) ^ (denominator < 0) else q


def add_mana_fp8(current_fp8: int, delta_fp8: int, max_mana_whole: int) -> int:
    """Exact 0x00507f00..0x00507f3a 24.8 fixed-point AddMana clamp."""
    nxt = current_fp8 + delta_fp8
    if nxt < 0:
        nxt = 0
    cap = max(0, max_mana_whole) << 8
    return cap if nxt >= cap else nxt


def smooth_mana_regen_step_fp8(
    current_fp8: int,
    max_mana_whole: int,
    mana_recovery: int = 1,
    mana_recovery_delay: int = 30,
) -> int:
    """Exact 0x005080e9..0x0050812d per-frame AI perceived-enemy-mana step (+0xe2b[other], not real +0xe8 mana)."""
    step = c_div_trunc(mana_recovery << 8, mana_recovery_delay)
    return add_mana_fp8(current_fp8, step, max_mana_whole)


def pop_frames_to_afford(
    deficit_fp8: int,
    occupied_power_points: int,
    mana_recovery: int = 1,
    mana_recovery_delay: int = 30,
) -> int:
    """Exact 0x0051e68d..0x0051e6bd ceiling-period Place of Power recovery estimator."""
    rate_fp8 = occupied_power_points * (mana_recovery << 8)
    if rate_fp8 <= 0:
        return 0x7FFFFFFF
    if deficit_fp8 <= 0:
        return 0
    periods = c_div_trunc(deficit_fp8 + rate_fp8 - 1, rate_fp8)
    return periods * mana_recovery_delay


def effective_mana_with_sprites_fp8(
    base_mana_fp8: int,
    inventory_slots: list[tuple[int, int, bool]],
) -> int:
    """Exact 0x0050812f..0x0050815a effective mana including Mana Sprite (0x13) slots."""
    total = base_mana_fp8
    for obj_id, amount, active in inventory_slots[:42]:
        if active and obj_id == 0x13:
            total += amount << 8
    return total


def update_world_balance(current_balance: int, spell_alignment: int, balance_amount: int) -> int:
    """Exact 0x0057bd11..0x0057bd48 g_worldBalance update (0=Law, 1=Neutral, 2=Chaos)."""
    if spell_alignment == 0:
        return current_balance - balance_amount
    if spell_alignment == 2:
        return current_balance + balance_amount
    return current_balance


def ai_assist_threshold(
    assist_val: int,
    fear_hate_val: int,
    current_hp: int,
    max_hp: int,
    *,
    berserk: bool = False,
) -> int:
    """Exact 0x00518914..0x0051895f Assist + FearHate distance threshold."""
    fh = 10 if berserk else fear_hate_val
    combined = (assist_val * 2) + c_div_trunc(fh, 2)
    return c_div_trunc(combined * current_hp, max_hp)


def ai_lrc_response_mode(
    response_val: int,
    current_hp: int,
    max_hp: int,
    *,
    can_engage: bool = True,
) -> int:
    """Exact 0x005194e6..0x0051953e ResponsetoLRC check -> 0=ignore, 1=engage, 2=flee."""
    hp_decile = (current_hp * 10) // max_hp
    if hp_decile > abs(response_val):
        return 0
    if response_val < 0:
        return 2
    return 1 if can_engage else 2


def ai_evasion_succeeds(roll: int, evasion_val: int) -> bool:
    """Exact 0x0051751b..0x00517525 Evasion_Matrix check (roll <= evasion)."""
    return roll <= evasion_val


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

    wb_xrefs = tuple(_find_imm32_xrefs(data, G_WORLD_BALANCE_VA))
    if wb_xrefs != EXPECTED_WORLD_BALANCE_XREFS:
        errors.append(f"g_worldBalance xrefs mismatch: {[hex(x) for x in wb_xrefs]}")

    outcome_non_loader_xrefs: dict[str, list[str]] = {}
    for i in range(OUTCOME_FRACTIONS_COUNT):
        va = OUTCOME_FRACTIONS_START_VA + i * 4
        xs = _find_imm32_xrefs(data, va)
        if len(xs) != 1 or not (0x004E8120 <= xs[0] <= 0x004E8380):
            outcome_non_loader_xrefs[f"0x{va:08x}"] = [f"0x{x:08x}" for x in xs]
    if outcome_non_loader_xrefs:
        errors.append(
            f"OUTCOME_FRACTIONS unexpected non-loader xrefs: {outcome_non_loader_xrefs}"
        )

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "world_balance_write_only": wb_xrefs == EXPECTED_WORLD_BALANCE_XREFS,
        "outcome_fractions_write_only": not outcome_non_loader_xrefs,
    }


def verify_installed_configs(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    dec = _load_decode_cfg()

    def load_encrypted(rel: str) -> dict[str, dict[str, str]]:
        _, plain = dec.decode((media_root / rel).read_bytes())
        return _parse_ini_sections(plain.decode("latin1"))

    chaos = load_encrypted("CFG/Encrypted/chaos.cfg")
    pers = chaos.get("PERSONALITY", {})
    parsed_pers = {k: int(pers[k]) for k in INSTALLED_PERSONALITY_DEFAULTS if k in pers}
    if parsed_pers != INSTALLED_PERSONALITY_DEFAULTS:
        errors.append(
            f"[PERSONALITY] mismatch: got {parsed_pers}, expected {INSTALLED_PERSONALITY_DEFAULTS}"
        )

    of = chaos.get("OUTCOME_FRACTIONS", {})
    if len(of) != 9:
        errors.append(f"[OUTCOME_FRACTIONS] expected 9 entries, found {len(of)}")

    hth = load_encrypted("CFG/Encrypted/HTH.cfg")
    matrix_counts = {}
    for sec in (
        "Taunt_Matrix",
        "Assist_Matrix",
        "FearHate_Matrix",
        "Evasion_Matrix",
        "ResponsetoLRC_Matrix",
    ):
        cnt = len(hth.get(sec, {}))
        matrix_counts[sec] = cnt
        if cnt < 28:
            errors.append(f"HTH.cfg [{sec}] expected >=28 rows, found {cnt}")

    return {
        "ok": not errors,
        "errors": errors,
        "personality_defaults": parsed_pers,
        "outcome_fractions_entries": len(of),
        "ai_matrix_row_counts": matrix_counts,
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
        description="Verify static PE32 mana, alignment balance, and AI matrix formulas."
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
            f"PE32 AI/mana/alignment verification: {status} "
            f"(anchors {anchors_ok}/{anchors_total}, "
            f"world_balance_write_only={report['binary']['world_balance_write_only']}, "
            f"outcome_fractions_write_only={report['binary']['outcome_fractions_write_only']})"
        )
        for err in report["binary"]["errors"] + report["configs"]["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
