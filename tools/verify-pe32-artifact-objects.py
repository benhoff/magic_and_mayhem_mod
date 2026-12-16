#!/usr/bin/env python3
"""Verify static PE32 objects.cfg loader and runtime artifact/object dispatch tables against Chaos.exe."""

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

OBJECT_COUNT = 123
OBJECT_SPEC_STRIDE = 0x20  # 32 bytes

# Switch 1: Wizard World Pickup (0x00468582), object IDs 0..122
WIZARD_PICKUP_INDEX_VA = 0x00468A08
WIZARD_PICKUP_TABLE_VA = 0x004689F0
WIZARD_PICKUP_COUNT = 123

# Switch 2: Creature World Pickup (0x00468778), object IDs 0..50
CREATURE_PICKUP_INDEX_VA = 0x00468A90
CREATURE_PICKUP_TABLE_VA = 0x00468A84
CREATURE_PICKUP_COUNT = 51

# Switch 3: Inventory UseItem (0x00468b35), object IDs 0..84
USE_ITEM_INDEX_VA = 0x00468FA8
USE_ITEM_TABLE_VA = 0x00468F48
USE_ITEM_COUNT = 85

# Switch 4: Direct/Scripted Trigger (0x00469329), object IDs 8..60 (base offset 8)
DIRECT_TRIGGER_INDEX_VA = 0x004694A4
DIRECT_TRIGGER_TABLE_VA = 0x00469484
DIRECT_TRIGGER_START_ID = 8
DIRECT_TRIGGER_COUNT = 53


def _build_expected_wizard_pickup() -> dict[int, int]:
    out = {oid: 0x0046873D for oid in range(WIZARD_PICKUP_COUNT)}
    for oid in (0, 1, 2, 3, 4, 6):
        out[oid] = 0x004686D2  # Food (Data1 * 4 HP)
    out[19] = 0x00468597  # Mana Sprite
    out[50] = 0x00468589  # Chest
    for oid in range(53, 57):
        out[oid] = 0x00468680  # 4 Scrolls
    for oid in range(97, 123):
        out[oid] = 0x0046869B  # 26 Campaign Relics / Special Pickups
    return out


def _build_expected_creature_pickup() -> dict[int, int]:
    out = {oid: 0x004689A6 for oid in range(CREATURE_PICKUP_COUNT)}
    for oid in (0, 1, 2, 3, 4, 6):
        out[oid] = 0x0046877F  # Food (Eat bit 0x2 -> Data1 * 4 HP)
    out[50] = 0x0046897B  # Chest (Open bit 0x8)
    return out


def _build_expected_use_item() -> dict[int, int]:
    out = {oid: 0x00468F3C for oid in range(USE_ITEM_COUNT)}
    for oid in (0, 1, 2, 3, 4, 6):
        out[oid] = 0x00468B3C  # Food
    out[7] = 0x00468DF7   # Gauntlet of Might (+0x81d)
    out[8] = 0x00468D0E   # Cloak of Invisibility (+0x8c)
    out[9] = 0x00468D1E   # Shifting Sands (random teleport)
    out[10] = 0x00468F0E  # Thor's Hammer (Data2 range)
    out[11] = 0x00468D4A  # Campaniform Bell (Data1 radius, Data2 stun ticks)
    out[12] = 0x00468C33  # Dragon's Teeth (summon Skeleton species 11)
    out[13] = 0x00468C4D  # Drum of Convocation (recall friendly creatures)
    out[14] = 0x00468F21  # Skull of Baaal (error buzzer 0x3f3)
    out[15] = 0x00468D2D  # Glasses of Vision (+0x819 = Data1)
    for oid in (16, 51, 52):
        out[oid] = 0x00468D5D  # Hand of Glory / Door Key / Chest Key
    out[17] = 0x00468DE7  # Hex Pendant (+0x821 spell immunity)
    out[18] = 0x00468E48  # Holy Water (effect 0x0b param 0x26)
    out[19] = 0x00468BFA  # Mana Sprite (Data1 << 8 fp8 mana)
    out[20] = 0x00468F21  # Golden Wishbone (error buzzer 0x3f3)
    out[21] = 0x00468E28  # Amulet of Protection (+0x8c5 full invulnerability)
    out[22] = 0x00468F02  # Talisman of Spite (up to 8 Fireballs within Data1)
    out[24] = 0x00468E38  # Salamander Skin (+0x8c9 fire immunity)
    out[26] = 0x00468CFE  # Seven League Boots (+0x778 haste)
    out[27] = 0x00468CEB  # Syrinx Pipes (Data1 radius, Data2 hyperbolic charm)
    for oid in (*range(28, 50), 58):
        out[oid] = 0x00468C3F  # 23 Summoning Statues
    for oid in range(53, 57):
        out[oid] = 0x00468BE9  # 4 Scrolls
    out[60] = 0x00468D3B  # Tangle Seed (behind-caster Tangle Vine trap)
    for oid in range(62, 85):
        out[oid] = 0x00468D6B  # 23 Creature Effigies (species = oid - 61)
    return out


def _build_expected_direct_trigger() -> dict[int, int]:
    out = {
        DIRECT_TRIGGER_START_ID + idx: 0x0046947E
        for idx in range(DIRECT_TRIGGER_COUNT)
    }
    out[8] = 0x004693B2   # Cloak of Invisibility
    out[9] = 0x004693E2   # Shifting Sands
    out[11] = 0x0046943A  # Campaniform Bell
    out[12] = 0x00469378  # Dragon's Teeth
    out[26] = 0x00469382  # Seven League Boots
    out[27] = 0x00469330  # Syrinx Pipes
    out[60] = 0x0046940E  # Tangle Seed
    return out


EXPECTED_WIZARD_PICKUP: dict[int, int] = _build_expected_wizard_pickup()
EXPECTED_CREATURE_PICKUP: dict[int, int] = _build_expected_creature_pickup()
EXPECTED_USE_ITEM: dict[int, int] = _build_expected_use_item()
EXPECTED_DIRECT_TRIGGER: dict[int, int] = _build_expected_direct_trigger()

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "objects_cfg_data1_clamp_1000",
        0x005448B5,
        "3de80300007d24684c1c6f00e8de7c05",
    ),
    (
        "objects_cfg_data2_clamp_1000",
        0x0054493F,
        "3de80300007d24684c1c6f00e8547c05",
    ),
    (
        "objects_cfg_data3_clamp_100",
        0x005449CA,
        "83f8647d24684c1c6f00e8cb7b050083",
    ),
    (
        "objects_cfg_data4_clamp_1_6",
        0x00544A42,
        "83f8017e12684c1c6f00e8537b050083c40483f8067d2868",
    ),
    (
        "objects_cfg_occurance_clamp_1_100",
        0x00544AE2,
        "83f8647d28684c1c6f00e8b37a050083",
    ),
    (
        "objects_cfg_usedby_enum",
        0x00544B67,
        "8943146854b15e00684c1c6f00e8c78f050083c40885c07507c74314",
    ),
    (
        "objects_cfg_animnum_clamp_1_999",
        0x00544BFD,
        "3de70300007d28684c1c6f00e89679050083c40483f8017e",
    ),
    (
        "wizard_pickup_switch",
        0x00468571,
        "83fb7a0f87c301000033c08a83088a4600ff2485f0894600",
    ),
    (
        "wizard_pickup_food_x4",
        0x004686D2,
        "8b4d6a8b86e4000000c1e1022bc133d285c00f9ec24a8bce",
    ),
    (
        "creature_pickup_switch",
        0x0046875D,
        "837814020f857c02000083fb320f873602000033c98a8b908a4600ff248d848a4600",
    ),
    (
        "use_item_switch",
        0x00468B1E,
        "83fd548bf1896c24100f870f04000033c08a85a88f4600ff2485488f4600",
    ),
    (
        "use_item_charge_dec_event7",
        0x00468BB9,
        "8b431033d2486aff85c00f9ec26aff4a6a005523c2566a07b9703a6f00894310e8b2c20f00",
    ),
    (
        "use_item_scroll_open",
        0x00468BE9,
        "8b4b044951b968526c00e888240700ebbf",
    ),
    (
        "use_item_mana_sprite_fp8",
        0x00468BFA,
        "833d54126b0013761f8b1550126b008bce8d82600200008b8260020000c1e00850e8e0",
    ),
    (
        "use_item_effigy_loop",
        0x00468D9F,
        "8b4424108b8fa800000083c0c33bc875228b87e400000085c074188b8e740100006a0051558bcfe895ba0a00",
    ),
    (
        "use_item_gauntlet_call",
        0x00468DF7,
        "8b46108b4e0c8b56088b7b046a006a006a0050515268eb020000b978816500e8f58410008bce57e8dd930b00e991",
    ),
    (
        "use_item_spite_hammer_calls",
        0x00468F02,
        "8b53048bcee804e7ffffeb0a8b53088bcee828e0ffff85c0",
    ),
    (
        "direct_trigger_switch",
        0x00469314,
        "5683f834578be90f875d01000033c98a88a4944600ff248d84944600",
    ),
    (
        "gauntlet_apply_damage_div4",
        0x005148C7,
        "8b871d08000085c0740d8bc69983e20303c2c1f8028bf0",
    ),
    (
        "amulet_apply_damage_immune",
        0x00514884,
        "8b87c508000085c00f85ab000000",
    ),
    (
        "gauntlet_melee_x4",
        0x0050C67E,
        "8b861d08000085c0740b8d0c9500000000894c2410",
    ),
    (
        "hex_pendant_magic_immune",
        0x004937B0,
        "8b8121080000c3",
    ),
    (
        "salamander_fire_immune",
        0x004938C0,
        "8b81c9080000c3",
    ),
    (
        "summon_statue_species_map",
        0x00467C31,
        "83fb3a8944241c89442410750ac744242817000000eb0783c3e5895c2428",
    ),
    (
        "talisman_spite_fireball_71",
        0x0046775A,
        "c74424184700000089542434",
    ),
    (
        "syrinx_pipes_hyperbolic_charm",
        0x0046799C,
        "8b8f840000008b44244803c833d28d04808d0480c1e002f7f13be80f8769010000",
    ),
    (
        "chest_key_unlock_check",
        0x0046823D,
        "8b0883f93474043bcb75078b481485c9750d8b86",
    ),
]


def pe32_atoi(raw: str) -> int:
    """Exact C atoi() behavior used by Chaos.exe 0x0059c5a4 on objects.cfg fields."""
    s = raw.lstrip()
    if not s:
        return 0
    sign = 1
    idx = 0
    if s[0] in ("+", "-"):
        sign = -1 if s[0] == "-" else 1
        idx = 1
    digits = []
    while idx < len(s) and s[idx].isdigit():
        digits.append(s[idx])
        idx += 1
    if not digits:
        return 0
    return sign * int("".join(digits))


def clamp_object_field(field: str, raw: str) -> int:
    """Exact objects.cfg loader clamping at 0x00544881..0x00544cbc."""
    val = pe32_atoi(raw)
    bounds = {
        "Data1": (0, 1000),
        "Data2": (0, 1000),
        "Data3": (0, 100),
        "Data4": (1, 6),
        "Occurance": (1, 100),
        "AnimNum": (1, 999),
        "Weighting": (0, 999),
    }
    lo, hi = bounds[field]
    return max(lo, min(hi, val))


def food_pickup_heal_hp(object_id: int, data1: int) -> int:
    """Exact 0x004686d2 / 0x0046877f Food world pickup heal (Data1 * 4 HP)."""
    if object_id not in (0, 1, 2, 3, 4, 6):
        return 0
    return max(0, data1) << 2


def summon_statue_species_id(object_id: int) -> int | None:
    """Exact 0x00467c31..0x00467c4e Summoning Statue object ID -> species ID (1..23)."""
    if object_id == 58:
        return 23
    if 28 <= object_id <= 49:
        return object_id - 27
    return None


def effigy_target_species_id(object_id: int) -> int | None:
    """Exact 0x00468d9f..0x00468dae Effigy object ID -> target species ID (1..23)."""
    if 62 <= object_id <= 84:
        return object_id - 61
    return None


def syrinx_pipes_charm_chance_pct(data2_strength: int, actor_stat_0x84: int) -> int:
    """Exact 0x0046799c..0x004679b5 Syrinx Pipes hyperbolic charm threshold."""
    denom = data2_strength + actor_stat_0x84
    if denom <= 0:
        return 0
    return (data2_strength * 100) // denom


def gauntlet_outgoing_melee(base_damage: int, gauntlet_active: bool) -> int:
    """Exact 0x0050c67e..0x0050c693 Gauntlet of Might 4x melee multiplier."""
    return base_damage * 4 if gauntlet_active else base_damage


def artifact_incoming_damage(
    raw_damage: int,
    *,
    amulet_active: bool = False,
    gauntlet_active: bool = False,
) -> int:
    """Exact 0x00514884..0x005148de ApplyDamage Amulet invulnerability + Gauntlet /4."""
    if raw_damage <= 0 or amulet_active:
        return 0
    if gauntlet_active:
        return raw_damage // 4
    return raw_damage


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


def _verify_switch_table(
    data: bytes,
    name: str,
    idx_va: int,
    tbl_va: int,
    start_id: int,
    count: int,
    expected: dict[int, int],
) -> tuple[dict[str, Any], list[str]]:
    idx_off = TEXT_RAW_START + (idx_va - TEXT_VA_START)
    tbl_off = TEXT_RAW_START + (tbl_va - TEXT_VA_START)
    actual_map: dict[int, int] = {}
    mismatches: list[str] = []
    for i in range(count):
        oid = start_id + i
        slot = data[idx_off + i]
        target_va = struct.unpack_from("<I", data, tbl_off + slot * 4)[0]
        actual_map[oid] = target_va
        exp_va = expected.get(oid)
        if exp_va is not None and target_va != exp_va:
            mismatches.append(
                f"{name} OBJECT_{oid}: got 0x{target_va:08x}, expected 0x{exp_va:08x}"
            )
    summary = {
        "verified_count": len(expected) - len(mismatches),
        "expected_count": len(expected),
        "unique_handler_count": len(set(actual_map.values())),
        "ok": not mismatches,
    }
    return summary, mismatches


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

    switches: dict[str, dict[str, Any]] = {}
    for name, idx_va, tbl_va, start_id, count, expected_map in (
        (
            "wizard_pickup",
            WIZARD_PICKUP_INDEX_VA,
            WIZARD_PICKUP_TABLE_VA,
            0,
            WIZARD_PICKUP_COUNT,
            EXPECTED_WIZARD_PICKUP,
        ),
        (
            "creature_pickup",
            CREATURE_PICKUP_INDEX_VA,
            CREATURE_PICKUP_TABLE_VA,
            0,
            CREATURE_PICKUP_COUNT,
            EXPECTED_CREATURE_PICKUP,
        ),
        (
            "use_item",
            USE_ITEM_INDEX_VA,
            USE_ITEM_TABLE_VA,
            0,
            USE_ITEM_COUNT,
            EXPECTED_USE_ITEM,
        ),
        (
            "direct_trigger",
            DIRECT_TRIGGER_INDEX_VA,
            DIRECT_TRIGGER_TABLE_VA,
            DIRECT_TRIGGER_START_ID,
            DIRECT_TRIGGER_COUNT,
            EXPECTED_DIRECT_TRIGGER,
        ),
    ):
        sw_summary, sw_mismatches = _verify_switch_table(
            data, name, idx_va, tbl_va, start_id, count, expected_map
        )
        switches[name] = sw_summary
        if sw_mismatches:
            errors.append(
                f"{name} jump table mismatches ({len(sw_mismatches)}): {sw_mismatches[:5]}"
            )

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "switches": switches,
    }


def verify_installed_configs(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    dec = _load_decode_cfg()
    _, plain = dec.decode((media_root / "CFG/Encrypted/objects.cfg").read_bytes())
    sections = _parse_ini_sections(plain.decode("latin1"))

    header = sections.get("HEADER", {})
    declared_count = int(header.get("NumberOfObjects", "-1"))
    if declared_count != OBJECT_COUNT:
        errors.append(
            f"objects.cfg NumberOfObjects mismatch: got {declared_count}, expected {OBJECT_COUNT}"
        )

    missing_sections = [
        oid for oid in range(OBJECT_COUNT) if f"OBJECT_{oid}" not in sections
    ]
    if missing_sections:
        errors.append(f"objects.cfg missing sections: {missing_sections[:10]}")

    # Spot-check key objects and loader clamping effects against installed objects.cfg
    expected_checks: list[tuple[int, str, str, int]] = [
        (0, "Data1", "25", 25),       # Meat -> 100 HP on pickup
        (6, "Data1", "50", 50),       # Pie -> 200 HP on pickup
        (7, "Data1", "1200", 1000),   # Gauntlet of Might clamped to 1000
        (8, "Data1", "1200", 1000),   # Cloak of Invisibility clamped to 1000
        (10, "Data2", "20", 20),      # Thor's Hammer range 20 tiles
        (10, "Data3", "10", 10),      # Thor's Hammer effect param 10
        (11, "Data1", "20", 20),      # Campaniform Bell radius 20
        (11, "Data2", "200", 200),    # Campaniform Bell stun 200 ticks
        (17, "Data1", "1200", 1000),  # Hex Pendant clamped to 1000
        (19, "Data1", "30", 30),      # Mana Sprite 30 mana
        (21, "Data1", "1200", 1000),  # Amulet of Protection clamped to 1000
        (22, "Data1", "8", 8),        # Talisman of Spite range 8 tiles
        (24, "Data1", "1200", 1000),  # Salamander Skin clamped to 1000
        (26, "Data1", "1200", 1000),  # Seven League Boots clamped to 1000
        (27, "Data1", "5", 5),        # Syrinx Pipes radius 5
        (27, "Data2", "80", 80),      # Syrinx Pipes charm strength 80
        (50, "Data1", "-1", 0),       # Chest -1 clamped to 0
        (58, "Data1", "1", 1),        # Summon Champion of Chaos statue
        (60, "Data1", "100", 100),    # Tangle Seed duration 100
        (62, "Data1", "15.6666666666667", 15),  # Brownie effigy atoi truncation
        (120, "Data4", "0", 1),       # Grail Data4=0 clamped to 1
    ]
    verified_fields: dict[str, dict[str, Any]] = {}
    for oid, field, exp_raw, exp_clamped in expected_checks:
        sec = sections.get(f"OBJECT_{oid}", {})
        raw = sec.get(field, "")
        clamped = clamp_object_field(field, raw) if raw != "" else -999
        ok = raw == exp_raw and clamped == exp_clamped
        verified_fields[f"OBJECT_{oid}.{field}"] = {
            "raw": raw,
            "clamped": clamped,
            "ok": ok,
        }
        if not ok:
            errors.append(
                f"OBJECT_{oid}.{field} mismatch: got (raw={raw!r}, clamped={clamped}), "
                f"expected (raw={exp_raw!r}, clamped={exp_clamped})"
            )

    used_by_counts: dict[str, int] = {}
    for oid in range(OBJECT_COUNT):
        ub = sections.get(f"OBJECT_{oid}", {}).get("UsedBy", "")
        used_by_counts[ub] = used_by_counts.get(ub, 0) + 1

    return {
        "ok": not errors,
        "errors": errors,
        "declared_count": declared_count,
        "used_by_counts": used_by_counts,
        "verified_fields": verified_fields,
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
        description="Verify static PE32 objects.cfg loader and runtime artifact/object dispatch tables."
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
        sw = report["binary"]["switches"]
        sw_desc = ", ".join(
            f"{k}={v['verified_count']}/{v['expected_count']}"
            for k, v in sw.items()
        )
        print(
            f"PE32 artifact/object dispatch verification: {status} "
            f"(anchors {anchors_ok}/{anchors_total}, {sw_desc}, "
            f"objects={report['configs']['declared_count']})"
        )
        for err in report["binary"]["errors"] + report["configs"]["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
