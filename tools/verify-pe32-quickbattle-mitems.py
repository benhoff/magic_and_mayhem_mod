#!/usr/bin/env python3
"""Verify static PE32 QuickBattleSetup.cfg bounds/defaults and mitems.cfg spell-table & weighted selection anchors against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import sys
from pathlib import Path
from typing import Any, Callable

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000

# Exact mitems.cfg constants recovered from Chaos.exe (40209ca7)
MITEMS_SPELL_TABLE_VA = 0x006F4C08
MITEMS_SPELL_TABLE_SLOTS = 25          # 0x19 slots, stride 0x0c (Law, Neutral, Chaos)
MITEMS_INGREDIENT_COUNT = 21           # 0x15 ingredients (Item_0..Item_20)
MITEMS_NO_SPELL_SENTINEL = 92          # 0x5c sentinel for invalid/missing spell IDs
MITEMS_WEIGHT_MAX = 100                # 0x64 SelectionWeight clamp ceiling
SPELL_DESCRIPTOR_TABLE_VA = 0x006B1270
SPELL_DESCRIPTOR_STRIDE = 721          # 0x2d1 bytes = (((c*5)*9)<<4) + c

# Exact expected installed CFG/Encrypted/mitems.cfg table (Item_0..Item_20)
EXPECTED_MITEMS_TABLE: dict[int, tuple[int, int, int, int]] = {
    # index: (LawSpell, NeutralSpell, ChaosSpell, RawSelectionWeight)
    0: (6, 17, 8, 100),
    1: (41, 71, 52, 150),   # clamped to 100 in Chaos.exe
    2: (74, 73, 46, 50),
    3: (1, 15, 10, 200),    # clamped to 100 in Chaos.exe
    4: (3, 19, 14, 150),    # clamped to 100 in Chaos.exe
    5: (83, 34, 35, 50),
    6: (54, 82, 79, 50),
    7: (69, 72, 65, 50),
    8: (68, 80, 75, 50),
    9: (7, 16, 11, 100),
    10: (2, 22, 13, 100),
    11: (4, 21, 9, 100),
    12: (43, 85, 86, 50),
    13: (50, 44, 42, 50),
    14: (84, 88, 58, 50),
    15: (92, 70, 91, 50),   # LawSpell == 92 (NO_SPELL sentinel)
    16: (81, 55, 62, 40),
    17: (78, 87, 33, 50),
    18: (38, 77, 76, 50),
    19: (5, 60, 12, 100),
    20: (20, 18, 23, 100),
}

EXPECTED_RAW_TOTAL_WEIGHT = 1690
EXPECTED_CLAMPED_TOTAL_WEIGHT = 1490

# Exact expected QuickBattleSetup.cfg defaults (SP and MP)
EXPECTED_QB_SINGLE: dict[str, int] = {
    "mana": 120,
    "health": 400,
    "magicItems": 15,
    "selectionTime": 200,
    "lawTalisman": 3,
    "neutralTalisman": 3,
    "chaosTalisman": 3,
    "gameTime": 45,
    "lives": 1,
    "placesOfPower": 4,
    "manaSprites": 5,
    "Artefacts": 5,
    "ControlLimit": 20,
    "regionIndex": 1,
}
EXPECTED_QB_MULTIPLAYER: dict[str, int] = {
    "mana": 120,
    "health": 400,
    "magicItems": 10,
    "selectionTime": 100,
    "lawTalisman": 2,
    "neutralTalisman": 2,
    "chaosTalisman": 2,
    "gameTime": 45,
    "lives": 1,
    "placesOfPower": 4,
    "manaSprites": 5,
    "Artefacts": 5,
    "ControlLimit": 15,
    "regionIndex": 1,
}

# Exact slider min/max/step bounds from SP & MP screen CFGs
EXPECTED_SLIDER_BOUNDS: dict[str, tuple[int, int, int]] = {
    # QuickBattleSetup key -> (minValue, maxValue, step)
    "mana": (50, 200, 10),
    "health": (100, 800, 20),
    "magicItems": (0, 21, 1),
    "selectionTime": (30, 3000, 10),
    "lawTalisman": (0, 7, 1),
    "chaosTalisman": (0, 7, 1),
    "neutralTalisman": (0, 7, 1),
    "gameTime": (0, 240, 5),
    "lives": (1, 20, 1),
    "placesOfPower": (0, 15, 1),
    "manaSprites": (0, 50, 1),
    "Artefacts": (0, 50, 5),
    "ControlLimit": (0, 30, 1),
}
SLIDER_TO_QB_KEY: dict[str, str] = {
    "SLIDERBAR_1": "mana",
    "SLIDERBAR_2": "health",
    "SLIDERBAR_3": "magicItems",
    "SLIDERBAR_4": "selectionTime",
    "SLIDERBAR_5": "lawTalisman",
    "SLIDERBAR_6": "chaosTalisman",
    "SLIDERBAR_7": "neutralTalisman",
    "SLIDERBAR_8": "gameTime",
    "SLIDERBAR_9": "lives",
    "SLIDERBAR_10": "placesOfPower",
    "SLIDERBAR_11": "manaSprites",
    "SLIDERBAR_12": "Artefacts",
    "SLIDERBAR_13": "ControlLimit",
}
SP_HANDICAP_SLIDER_BOUNDS = (0, 50, 5)

DATA_STRING_ANCHORS: list[tuple[str, int, str]] = [
    ("str_chaos_spell_5f1098", 0x005F1098, "ChaosSpell"),
    ("str_neutral_spell_5f10a4", 0x005F10A4, "NeutralSpell"),
    ("str_law_spell_5f10b4", 0x005F10B4, "LawSpell"),
    ("str_selection_weight_5f10c0", 0x005F10C0, "SelectionWeight"),
    ("str_mitems_cfg_5f10d0", 0x005F10D0, "cfg/mitems.cfg"),
    ("str_qb_cfg_5e0958", 0x005E0958, "cfg\\QuickBattleSetup.cfg"),
    ("str_qb_single_5e093c", 0x005E093C, "DEFAULTS-SINGLE"),
    ("str_qb_multiplayer_5e10fc", 0x005E10FC, "DEFAULTS-MULTIPLAYER"),
    ("str_qb_mana_5e094c", 0x005E094C, "mana"),
    ("str_qb_health_5e0934", 0x005E0934, "health"),
    ("str_qb_region_index_5e0894", 0x005E0894, "regionIndex"),
]

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "mitems_law_spell_clamp92_574db0",
        0x00574DB0,
        "68b4105f0068ec496f00ffd385c0741f686c506f00e8da77020083c40483f8ff7e0583f85c7205b85c0000008945",
    ),
    (
        "mitems_neutral_spell_clamp92_574df3",
        0x00574DF3,
        "68a4105f0068ec496f00ffd385c0741f686c506f00e89777020083c40483f8ff7e0583f85c7205b85c0000008945",
    ),
    (
        "mitems_chaos_spell_clamp92_574e36",
        0x00574E36,
        "6898105f0068ec496f00ffd385c0741f686c506f00e85477020083c40483f8ff7e0583f85c7205b85c0000008945",
    ),
    ("mitems_spell_table_25slots_574e65", 0x00574E65, "83c50c8b4424104083f819894424100f"),
    ("mitems_cfg_path_load_574f9b", 0x00574F9B, "b9d0105f0089442434e867edf6ff"),
    ("mitems_weight_key_574fda", 0x00574FDA, "68c0105f0051ff157c505c00"),
    (
        "mitems_weight_clamp100_574ff6",
        0x00574FF6,
        "33c985c00f9ec14923c183f864894424107c08c744241064000000",
    ),
    ("mitems_weight_loop21_57518f", 0x0057518F, "834608044383fb15895c24140f8c0efeffff"),
    (
        "mitems_sampler_init_575218",
        0x00575218,
        "e833fdffff84c0750c8b542428891e52e9890100",
    ),
    (
        "mitems_sampler_spell721_filter_57528a",
        0x0057528A,
        "8b088bac24f00000008d14898d14d2c1e20439ac0a70126b000f87ef",
    ),
    (
        "mitems_sampler_rng_draw_57532f",
        0x0057532F,
        "b9c8746500e8c78efdff8b5c241425ffffff7f99f7fd33c933c0",
    ),
    (
        "mitems_sampler_mark_used_575371",
        0x00575371,
        "8a4cc438c744c438ffffffff880c178b5424108b4cc43c8b06474a2be93bf8",
    ),
    ("qb_sp_save_path_4adaf3", 0x004ADAF3, "bf58095e0083c9ff33c0f2aef7d12bf98bf7"),
    (
        "qb_sp_read_mana_4adf08",
        0x004ADF08,
        "a35c376c006878386400680001000068742e64006828af5f006834095e00683c095e00ffd7",
    ),
    (
        "qb_sp_clamp_slider_4adf3c",
        0x004ADF3C,
        "8b7265e860e60e0083c4043bc67e0f68742e6400e84f",
    ),
    (
        "qb_sp_region_index_4ae628",
        0x004AE628,
        "a38c376c006878386400680001000068742e64006828af5f006894085e00683c095e00ff",
    ),
    (
        "qb_spellbox_skip_gate_4ae670",
        0x004AE670,
        "83ec24a164376c00535533ed8bd9563bc557895c24180f8497010000392d6c376c007514392d70376c00750c392d7437",
    ),
    (
        "qb_mp_read_health_4ba9a9",
        0x004BA9A9,
        "68742f6400680001000068743664006828af5f006834095e0068fc105e00ffd785c00f84",
    ),
    (
        "qb_mp_region_index_4bb184",
        0x004BB184,
        "a38c376c0068742f6400680001000068743664006828af5f006894085e0068fc105e00ff",
    ),
    (
        "qb_deploy_artefacts_4eff00",
        0x004EFF00,
        "6aff6800235c0064a100000000506489250000000083ec705355568be933f657",
    ),
    (
        "qb_weight_sum_97_4eff4c",
        0x004EFF4C,
        "8b3d50126b008b1554126b008bc68bcec1e005463bca730403c7eb0233c08b481c03d983fe617ce4",
    ),
    (
        "qb_door_wall_c9cc_4f00ee",
        0x004F00EE,
        "668b4500663dc900720b663dcc00770583442414088d4c24",
    ),
    (
        "qb_mana_sprite_backfill_4f02b0",
        0x004F02B0,
        "8b7c24188b0d90286a008b87f80700008bb7800000003bc17d1f85f6741b8bcfe86b72000085",
    ),
]


# ---------------------------------------------------------------------------
# Pure PE32 reference formulas
# ---------------------------------------------------------------------------


def clamp_mitem_spell_id(spell_id: int) -> int:
    """Exact spell-ID sentinel clamp at 0x00574dcd..0x00574ddc: valid [0, 91], else 92."""
    if spell_id <= -1 or spell_id >= MITEMS_NO_SPELL_SENTINEL:
        return MITEMS_NO_SPELL_SENTINEL
    return spell_id


def clamp_mitem_selection_weight(weight: int) -> int:
    """Exact SelectionWeight clamp at 0x00574ff6..0x00575010: [0, 100]."""
    if weight <= 0:
        return 0
    if weight >= MITEMS_WEIGHT_MAX:
        return MITEMS_WEIGHT_MAX
    return weight


def filter_eligible_mitems(
    spell_triples: list[tuple[int, int, int]],
    clamped_weights: list[int],
    spell_casting_costs: dict[int, int],
    mana_limit: int,
) -> list[tuple[int, int]]:
    """Exact mana-eligibility filter at 0x00575284..0x005752fe."""
    eligible: list[tuple[int, int]] = []
    limit = mana_limit & 0xFFFFFFFF
    for idx, weight in enumerate(clamped_weights):
        if weight <= 0 or idx >= len(spell_triples):
            continue
        law_s, neut_s, chaos_s = spell_triples[idx]
        if (
            (spell_casting_costs.get(law_s, 0) & 0xFFFFFFFF) > limit
            or (spell_casting_costs.get(neut_s, 0) & 0xFFFFFFFF) > limit
            or (spell_casting_costs.get(chaos_s, 0) & 0xFFFFFFFF) > limit
        ):
            continue
        eligible.append((idx, weight))
    return eligible


def sample_weighted_mitems_without_replacement(
    eligible: list[tuple[int, int]],
    requested_count: int,
    next_rng_u32: Callable[[], int],
) -> list[int]:
    """Exact weighted without-replacement sampler at 0x00575313..0x005753b1."""
    if requested_count <= 0 or not eligible:
        return []
    pool = [[item_id, weight] for item_id, weight in eligible]
    remaining = len(pool)
    total_weight = sum(w for _, w in pool)
    picked: list[int] = []

    for _ in range(requested_count):
        if remaining == 0 or total_weight <= 0:
            break
        roll = (next_rng_u32() & 0x7FFFFFFF) % total_weight
        cum = 0
        chosen_idx = 0
        for i, entry in enumerate(pool):
            if entry[0] == -1:
                continue
            cum += entry[1]
            if roll < cum:
                chosen_idx = i
                break
        item_id, weight = pool[chosen_idx]
        pool[chosen_idx][0] = -1
        picked.append(item_id)
        total_weight -= weight
        remaining -= 1
    return picked


def clamp_quickbattle_slider(key: str, value: int) -> int:
    """Exact QuickBattleSetup slider clamp [minValue, maxValue] at 0x004adf3c / 0x004ba9d1."""
    bounds = EXPECTED_SLIDER_BOUNDS.get(key)
    if bounds is None:
        return value
    lo, hi, _ = bounds
    if value <= lo:
        return lo
    if value >= hi:
        return hi
    return value


def quickbattle_skips_spellbox(
    magic_items: int, law_talisman: int, neutral_talisman: int, chaos_talisman: int
) -> bool:
    """Exact Spellbox skip gate at 0x004ae670..0x004ae6a8."""
    return magic_items == 0 or (
        law_talisman == 0 and neutral_talisman == 0 and chaos_talisman == 0
    )


# ---------------------------------------------------------------------------
# Binary and config verification
# ---------------------------------------------------------------------------


def _load_decode_cfg_module():
    tool_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg_qb", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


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
        if "=" in line and current:
            k, v = (part.strip() for part in line.split("=", 1))
            sections[current][k] = v
    return sections


def _read_cstr_data(pe: bytes, va: int) -> str | None:
    off = DATA_RAW_START + (va - DATA_VA_START)
    if off < 0 or off >= len(pe):
        return None
    end = pe.find(b"\x00", off)
    if end < 0:
        return None
    return pe[off:end].decode("latin1", "replace")


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    errors: list[str] = []
    anchors_report: list[dict[str, Any]] = []
    if not exe_path.is_file():
        return {
            "ok": False,
            "path": str(exe_path),
            "sha256": None,
            "anchor_verified_count": 0,
            "anchor_total_count": len(ANCHOR_SPECS),
            "anchors": anchors_report,
            "errors": [f"Missing executable: {exe_path}"],
        }

    pe = exe_path.read_bytes()
    sha256 = hashlib.sha256(pe).hexdigest()
    if sha256 != EXPECTED_CHAOS_EXE_SHA256:
        errors.append(
            f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
        )

    verified = 0
    for name, va, expected_hex in ANCHOR_SPECS:
        expected = bytes.fromhex(expected_hex)
        raw = TEXT_RAW_START + (va - TEXT_VA_START)
        actual = pe[raw : raw + len(expected)]
        ok = actual == expected
        if ok:
            verified += 1
        else:
            errors.append(
                f"Anchor {name} @ 0x{va:08x} mismatch: got {actual.hex()}, expected {expected_hex}"
            )
        anchors_report.append(
            {"name": name, "va": f"0x{va:08x}", "ok": ok, "bytes": len(expected)}
        )

    for name, va, expected_str in DATA_STRING_ANCHORS:
        actual_str = _read_cstr_data(pe, va)
        if actual_str != expected_str:
            errors.append(
                f"String anchor {name} @ 0x{va:08x} mismatch: got {actual_str!r}, expected {expected_str!r}"
            )

    return {
        "ok": len(errors) == 0,
        "path": str(exe_path),
        "sha256": sha256,
        "anchor_verified_count": verified,
        "anchor_total_count": len(ANCHOR_SPECS),
        "anchors": anchors_report,
        "errors": errors,
    }


def verify_installed_configs(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []

    # 1. CFG/QuickBattleSetup.cfg
    qb_path = media_root / "CFG" / "QuickBattleSetup.cfg"
    if not qb_path.is_file():
        errors.append(f"Missing QuickBattleSetup.cfg: {qb_path}")
    else:
        qb_sec = _parse_ini_sections(qb_path.read_text(encoding="latin1"))
        for sec_name, expected_map in (
            ("DEFAULTS-SINGLE", EXPECTED_QB_SINGLE),
            ("DEFAULTS-MULTIPLAYER", EXPECTED_QB_MULTIPLAYER),
        ):
            actual = qb_sec.get(sec_name, {})
            for k, exp_v in expected_map.items():
                if k not in actual:
                    errors.append(f"QuickBattleSetup.cfg [{sec_name}] missing key {k}")
                elif int(actual[k]) != exp_v:
                    errors.append(
                        f"QuickBattleSetup.cfg [{sec_name}].{k} mismatch: got {actual[k]}, expected {exp_v}"
                    )

    # 2. SP & MP screen slider bounds
    sp_screen = media_root / "Interface" / "SinglePlayerBattle" / "screen (Single Player Battle).cfg"
    mp_screen = (
        media_root
        / "Interface"
        / "MultiplayerBattleSetup"
        / "screen (MultiPlayer Battle Create).cfg"
    )
    for label, screen_path, check_handicaps in (
        ("SP", sp_screen, True),
        ("MP", mp_screen, False),
    ):
        if not screen_path.is_file():
            errors.append(f"Missing {label} setup screen CFG: {screen_path}")
            continue
        sec = _parse_ini_sections(screen_path.read_text(encoding="latin1"))
        for slider_name, qb_key in SLIDER_TO_QB_KEY.items():
            s = sec.get(slider_name)
            if s is None:
                errors.append(f"{label} screen missing [{slider_name}]")
                continue
            got = (int(s["minValue"]), int(s["maxValue"]), int(s["step"]))
            exp = EXPECTED_SLIDER_BOUNDS[qb_key]
            if got != exp:
                errors.append(f"{label} [{slider_name}] ({qb_key}) mismatch: got {got}, expected {exp}")
        if check_handicaps:
            for idx in range(14, 18):
                sname = f"SLIDERBAR_{idx}"
                s = sec.get(sname)
                if s is None:
                    errors.append(f"SP screen missing [{sname}]")
                else:
                    got = (int(s["minValue"]), int(s["maxValue"]), int(s["step"]))
                    if got != SP_HANDICAP_SLIDER_BOUNDS:
                        errors.append(
                            f"SP [{sname}] handicap mismatch: got {got}, expected {SP_HANDICAP_SLIDER_BOUNDS}"
                        )

    # 3. CFG/Encrypted/mitems.cfg (21 ingredients) + CFG/mitt.cfg (21 names)
    mitems_path = media_root / "CFG" / "Encrypted" / "mitems.cfg"
    raw_total_weight = 0
    clamped_total_weight = 0
    if not mitems_path.is_file():
        errors.append(f"Missing encrypted mitems.cfg: {mitems_path}")
    else:
        decode_mod = _load_decode_cfg_module()
        _, plain = decode_mod.decode(mitems_path.read_bytes())
        m_sec = _parse_ini_sections(plain.decode("latin1"))
        for idx, exp_tuple in EXPECTED_MITEMS_TABLE.items():
            sec_name = f"Item_{idx}"
            item = m_sec.get(sec_name)
            if item is None:
                errors.append(f"mitems.cfg missing [{sec_name}]")
                continue
            got_tuple = (
                int(item["LawSpell"]),
                int(item["NeutralSpell"]),
                int(item["ChaosSpell"]),
                int(item["SelectionWeight"]),
            )
            if got_tuple != exp_tuple:
                errors.append(f"mitems.cfg [{sec_name}] mismatch: got {got_tuple}, expected {exp_tuple}")
            raw_total_weight += got_tuple[3]
            clamped_total_weight += clamp_mitem_selection_weight(got_tuple[3])
        if raw_total_weight != EXPECTED_RAW_TOTAL_WEIGHT:
            errors.append(
                f"mitems.cfg raw total weight mismatch: got {raw_total_weight}, expected {EXPECTED_RAW_TOTAL_WEIGHT}"
            )
        if clamped_total_weight != EXPECTED_CLAMPED_TOTAL_WEIGHT:
            errors.append(
                f"mitems.cfg clamped total weight mismatch: got {clamped_total_weight}, "
                f"expected {EXPECTED_CLAMPED_TOTAL_WEIGHT}"
            )

    mitt_path = media_root / "CFG" / "mitt.cfg"
    if not mitt_path.is_file():
        errors.append(f"Missing mitt.cfg: {mitt_path}")
    else:
        mitt_sec = _parse_ini_sections(mitt_path.read_text(encoding="latin1"))
        strings = mitt_sec.get("STRINGS", {})
        if len(strings) != MITEMS_INGREDIENT_COUNT:
            errors.append(
                f"mitt.cfg [STRINGS] count mismatch: got {len(strings)}, expected {MITEMS_INGREDIENT_COUNT}"
            )

    return {
        "ok": len(errors) == 0,
        "raw_total_weight": raw_total_weight,
        "clamped_total_weight": clamped_total_weight,
        "errors": errors,
    }


def run_verification(media_root: Path) -> dict[str, Any]:
    pe32 = verify_pe32_binary(media_root / "Chaos.exe")
    configs = verify_installed_configs(media_root)
    errors = list(pe32["errors"]) + list(configs["errors"])
    return {
        "ok": len(errors) == 0,
        "pe32": pe32,
        "configs": configs,
        "errors": errors,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 QuickBattleSetup.cfg & mitems.cfg anchors against Chaos.exe."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem installation containing Chaos.exe, CFG/, Interface/.",
    )
    parser.add_argument("--json", action="store_true", help="Emit JSON report.")
    parser.add_argument("--strict", action="store_true", help="Exit non-zero on any mismatch.")
    args = parser.parse_args(argv)

    report = run_verification(args.media)
    if args.json:
        print(json.dumps(report, indent=2))
    else:
        status = "PASS" if report["ok"] else "FAIL"
        pe32 = report["pe32"]
        print(
            f"[{status}] verify-pe32-quickbattle-mitems: "
            f"{pe32['anchor_verified_count']}/{pe32['anchor_total_count']} .text anchors, "
            f"{len(report['errors'])} errors"
        )
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
