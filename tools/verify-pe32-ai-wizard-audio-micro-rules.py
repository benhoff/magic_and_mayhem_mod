#!/usr/bin/env python3
"""Verify static PE32 recovery of Section 2.3 AI, Wizard & Audio Micro-Rules (7 functions, 837 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
import math
import struct
from pathlib import Path
from typing import Any, Callable, Sequence

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

WIZARD_SPECIES_IDS: frozenset[int] = frozenset({0, 24, 25, 26})
AI_ABANDON_EPSILON = 0.001
AI_ABANDON_THRESHOLD = struct.unpack("<f", struct.pack("<I", 0x3A83126F))[0]  # 0.001f
AI_EXP_UNIFORM_SCALE = struct.unpack("<f", struct.pack("<I", 0x30000000))[0]  # 2^-31
WIZARD_SPELLBOOK_SLOT_COUNT = 42
WIZARD_MAX_UNIQUE_SPELLS = 26

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("abandon_0x0040a600_entry", 0x0040A600, "51568bf1b9803a64008b462750e85ec2050085c074178b8826090000db802209"),
    ("abandon_0x0040a65d_pow_cmp", 0x0040A65D, "d9462bdc0578535c00dec9d9c9dc0578535c00def9d9542404db44240c894c240cda74240ce839161900d81d58865d00"),
    ("ai_attack_exec_0x0043ef20_entry", 0x0043EF20, "568bf1578b4e08e8f489fcff8b4e0850e8bb8afcff8bf885ff74418b86490300"),
    ("ai_attack_exec_0x0043ef5c_vis_rng", 0x0043EF5C, "8bb6490300008b4c862485c974128b86e400000085c07408568bcfe894bd0c00b9d8296a00e87af2100025ffffff7fb96400000099f7f95f5e8bc283c032c3"),
    ("ai_move_exec_0x0043fed0_entry", 0x0043FED0, "568bf1578b4e08e8447afcff8b4e0850e80b7bfcff8bf885ff74548bcfe87ee50d0085c07549"),
    ("ai_move_exec_0x0043ff12_wander_exp", 0x0043FF12, "8b87a80000008d0cc08d0c88518d1489db84d005656a00d91c24e8bfb4fcffda866b010000e8a4bf15005f5ec38b866b0100005f5ec3"),
    ("exp_delay_0x0040b3f0", 0x0040B3F0, "51b9d8296a00e8052e140025ffffff7f89442400db442400d80d98535c00d9edd9c9d9f1d9442408d9e0dec959c2"),
    ("sole_wizard_group_0x0040a860_entry", 0x0040A860, "5356578bf133dbe8b4d0ffff8bf88bce57e87ad1ffff85c0744e578bce43e86d"),
    ("sole_wizard_group_0x0040a8a7_species", 0x0040A8A7, "8b9bac0000008b0385c0740f83f818740a83f819740583f81a75065f5eb0015bc35f5e32c05bc3"),
    ("count_unique_spells_0x00509dd0_entry", 0x00509DD0, "81ecac0000005355565733f68d6c24148db97c010000c74424102a0000008b471485c074"),
    ("count_unique_spells_0x00509e24_cap26", 0x00509E24, "8b896c0500005f8d04315e5d83f81a5b7205b81a00000081c4ac000000c3"),
    ("special_order_sound_0x00570e10", 0x00570E10, "a1b4016b0085c0745d8b4424048b15204564008b88740100003bca7549c705483c6f00000000008b88a800000083f905740c83f913752fb907010000eb05b91c010000890d483c6f008b50106a006a006a00528b500c8b4008525051b978816500e89a040000c20400"),
    ("find_first_object_0x0056bf90", 0x0056BF90, "a148126b00565733ffb948126b00893d58126b00a35c126b00e8b28dfdff3bc774178b74240c3b702a7415b948126b00e89b8dfdff3bc775ed8bc75f5ec210008b5424108b48085f5e890a8b54240c8b480c890a8b4c24108b40108901b801000000c21000"),
]


def _pe_sections(data: bytes) -> list[tuple[str, int, int, int, int]]:
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = struct.unpack_from("<H", data, pe + 20)[0]
    imgbase = struct.unpack_from("<I", data, pe + 24 + 28)[0]
    secs = []
    for i in range(nsec):
        off = pe + 24 + opt + i * 40
        name = data[off : off + 8].rstrip(b"\x00").decode("ascii", errors="replace")
        vsz, rva, rsz, raw = struct.unpack_from("<IIII", data, off + 8)
        secs.append((name, imgbase + rva, vsz, raw, rsz))
    return secs


def _va_to_raw(secs: list[tuple[str, int, int, int, int]], va: int) -> int:
    for _, vstart, vsz, raw, rsz in secs:
        if vstart <= va < vstart + max(vsz, rsz):
            return raw + (va - vstart)
    raise ValueError(f"VA 0x{va:08x} outside PE sections")


def ai_task_abandon_probability(
    *,
    has_owner_wizard: bool,
    wizard_numerator: int,
    wizard_denominator: int,
    task_baseline: float,
    task_successes: int,
    task_attempts: int,
    start_tick: int,
    end_tick: int,
    now_tick: int,
) -> float:
    """Exact 0x0040a600 probability term before `< 0.001f` comparison."""
    wiz_ratio = (wizard_numerator / (wizard_denominator + 1)) if has_owner_wizard else 0.0
    base = (
        ((task_successes + 1) / (task_attempts + 1)) * (task_baseline + AI_ABANDON_EPSILON)
    ) / (wiz_ratio + AI_ABANDON_EPSILON)
    elapsed = (now_tick - start_tick) / (end_tick - start_tick)
    return math.pow(base, elapsed)


def ai_task_should_abandon(**kwargs: Any) -> bool:
    """Exact 0x0040a600 abandonment test (`prob < 0.001f`)."""
    return ai_task_abandon_probability(**kwargs) < AI_ABANDON_THRESHOLD


def ai_execute_attack_task(
    *,
    has_creature: bool,
    same_actor: bool,
    attacker_owner: int,
    owners_allied: bool,
    target_visible_to_owner: bool,
    target_health: int,
    ai_rng_raw: int,
) -> tuple[bool, int]:
    """Exact 0x0043ef20 attack execution + AI PRNG (0x6a29d8) delay `50 + (raw & 0x7fffffff) % 100`."""
    issued = (
        has_creature
        and not same_actor
        and not owners_allied
        and 0 <= attacker_owner < 8
        and target_visible_to_owner
        and target_health != 0
    )
    delay = 50 + ((ai_rng_raw & 0x7FFFFFFF) % 100)
    return issued, delay


def ai_exponential_delay(mean: float, ai_rng_raw: int) -> float:
    """Exact 0x0040b3f0 exponential delay `-mean * ln((raw & 0x7fffffff) * 2^-31)`."""
    masked = ai_rng_raw & 0x7FFFFFFF
    if masked == 0:
        return 0.0
    return -mean * math.log(masked * AI_EXP_UNIFORM_SCALE)


def ai_execute_move_task(
    *,
    has_creature: bool,
    creature_busy: bool,
    base_delay: int,
    species_wander_delay: int,
    ai_rng_next: Callable[[], int],
) -> tuple[bool, bool, int]:
    """Exact 0x0043fed0 move execution: if idle, issues move and returns trunc(base + exp(wanderDelay))."""
    if not has_creature or creature_busy:
        return False, False, base_delay
    raw = ai_rng_next()
    total = base_delay + ai_exponential_delay(float(species_wander_delay), raw)
    return True, True, int(math.trunc(total))


def ai_group_is_sole_wizard(member_species: Sequence[int]) -> bool:
    """Exact 0x0040a860 sole-wizard observation-group predicate."""
    return len(member_species) == 1 and member_species[0] in WIZARD_SPECIES_IDS


def wizard_count_unique_active_spells_plus_base(
    slots: Sequence[tuple[int, bool]],
    base_count: int = 0,
) -> int:
    """Exact 0x00509dd0 Wizard::CountUniqueActiveSpellsPlusBase (42 slots, cap 26)."""
    seen: list[int] = []
    for spell_id, active in slots[:WIZARD_SPELLBOOK_SLOT_COUNT]:
        if active and spell_id not in seen:
            seen.append(spell_id)
    total = base_count + len(seen)
    return WIZARD_MAX_UNIQUE_SPELLS if total >= WIZARD_MAX_UNIQUE_SPELLS else total


def pe32_special_order_sound_id(
    species_id: int,
    creature_owner: int = 0,
    local_player_owner: int = 0,
) -> int | None:
    """Exact 0x00570e10 player-owned special order sound (Hero 5->284, Faun 19->263)."""
    if creature_owner != local_player_owner:
        return None
    if species_id == 5:
        return 284
    if species_id == 19:
        return 263
    return None


def find_first_world_object_of_type(
    objects: Sequence[tuple[bool, int, int, int, int]],
    target_type: int,
) -> tuple[int, int, int] | None:
    """Exact 0x0056bf90 WorldObjectManager::FindFirstObjectOfType."""
    for active, obj_type, x, y, z in objects:
        if active and obj_type == target_type:
            return (x, y, z)
    return None


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    secs = _pe_sections(data)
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

    # Verify exact float/double constants and vtable slots in .rdata/.data.
    c_eps = struct.unpack_from("<d", data, _va_to_raw(secs, 0x005C5378))[0]
    c_zero = struct.unpack_from("<d", data, _va_to_raw(secs, 0x005C5380))[0]
    c_scale = struct.unpack_from("<f", data, _va_to_raw(secs, 0x005C5398))[0]
    c_thresh = struct.unpack_from("<f", data, _va_to_raw(secs, 0x005D8658))[0]
    vt_atk = struct.unpack_from("<I", data, _va_to_raw(secs, 0x005C5928))[0]
    vt_mov = struct.unpack_from("<I", data, _va_to_raw(secs, 0x005C5960))[0]

    if c_eps != 0.001:
        errors.append(f"0x005c5378 expected 0.001, got {c_eps!r}")
    if c_zero != 0.0:
        errors.append(f"0x005c5380 expected 0.0, got {c_zero!r}")
    if c_scale != AI_EXP_UNIFORM_SCALE:
        errors.append(f"0x005c5398 expected 2^-31, got {c_scale!r}")
    if c_thresh != AI_ABANDON_THRESHOLD:
        errors.append(f"0x005d8658 expected 0.001f, got {c_thresh!r}")
    if vt_atk != 0x0043EF20:
        errors.append(f"vtable 0x005c5928 expected 0x0043ef20, got 0x{vt_atk:08x}")
    if vt_mov != 0x0043FED0:
        errors.append(f"vtable 0x005c5960 expected 0x0043fed0, got 0x{vt_mov:08x}")

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "constants": {
            "0x005c5378": c_eps,
            "0x005c5380": c_zero,
            "0x005c5398": c_scale,
            "0x005d8658": c_thresh,
            "vtable_0x005c5928": f"0x{vt_atk:08x}",
            "vtable_0x005c5960": f"0x{vt_mov:08x}",
        },
    }


def verify_sounds_ini(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    ini_path = media_root / "Sounds" / "Sounds.ini"
    entries: dict[int, str] = {}
    section = ""
    for raw in ini_path.read_text(encoding="latin1").splitlines():
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip().lower()
            continue
        if section == "sounds" and "=" in line:
            k, v = line.split("=", 1)
            k = k.strip()
            if k.isdigit():
                entries[int(k)] = v.strip().strip("'")

    expected = {284: "Hero ok", 263: "Faun OK"}
    verified: dict[str, Any] = {}
    for sid, label in expected.items():
        actual = entries.get(sid)
        wav_exists = (media_root / "Sounds" / f"{label}.wav").is_file()
        verified[str(sid)] = {"name": actual, "wav_exists": wav_exists}
        if actual != label:
            errors.append(f"Sounds.ini [{sid}]: expected {label!r}, got {actual!r}")
        if not wav_exists:
            errors.append(f"Missing WAV file: Sounds/{label}.wav")

    return {"ok": not errors, "errors": errors, "verified": verified}


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 anchors & constants for AI, Wizard & Audio Micro-Rules (7 functions, 837 B)."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem media directory",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any binary anchor, constant, or Sounds.ini check fails",
    )
    args = parser.parse_args(argv)

    pe_report = verify_pe32_binary(args.media / "Chaos.exe")
    sounds_report = verify_sounds_ini(args.media)
    report = {
        "ok": pe_report["ok"] and sounds_report["ok"],
        "pe32": pe_report,
        "sounds_ini": sounds_report,
    }
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
