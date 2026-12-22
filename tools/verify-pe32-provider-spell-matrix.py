#!/usr/bin/env python3
"""Verify top-down Chaos.exe VA matrix for combat.cpp providers and 104-spell catalog."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import re
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

DISPATCH_INDEX_VA = 0x0048EAD0  # 103-byte index table for SPELL_0..SPELL_102
DISPATCH_TABLE_VA = 0x0048EA2C  # 32-bit handler VA table
DISPATCH_SPELL_COUNT = 103

# Exact Chaos.exe byte anchors for every audited noop/no provider VA in combat.cpp.
PROVIDER_VA_ANCHORS: list[tuple[str, int, str]] = [
    ("movementRenewal_516fd0", 0x00516FD0, "83ec0853558be933d233db8954240c8a"),
    ("adjustDuplicate_514630", 0x00514630, "83ec38538bd955568b83040100005785"),
    ("duplicateMove_517e80", 0x00517E80, "518b442414535533ed565785c0894c24"),
    ("notifyHit_49d310", 0x0049D310, "81ecfc000000535657b998946800e88d"),
    ("updateOrders_5120c0", 0x005120C0, "81ecfc000000568bf18b0d204564008b"),
    ("deliverQueue_512220", 0x00512220, "81ecfc000000558be98b0d2045640056"),
    ("motion_response_517580", 0x00517580, "53558be933c0565739858c000000741c"),
    ("motion_visualFacing_5109ea", 0x005109EA, "e8b142f5ff8b068b950c06000003c26a"),
    ("segment_precheck_516ee0", 0x00516EE0, "55568bf133ed8b86a000000085c00f85"),
    ("segment_immediate_516d60", 0x00516D60, "5355568bf15733c08bbea406000085ff"),
    ("segment_fallback_514360", 0x00514360, "83ec385355568bd957518b4c24508bc4"),
    ("segment_visualFacing_510f94", 0x00510F94, "e8073df5ff8b8e0c0600008b550003ca"),
    ("completion_env_51a8f0", 0x0051A8F0, "568bf1578b86e400000085c00f841e01"),
    ("completion_doors_50f850", 0x0050F850, "83ec145355568bf1c7442414ffffffff"),
    ("completion_terrain_51aa30", 0x0051AA30, "83ec245355568bf157897424108b86e4"),
    ("movement_fallback_50ed80", 0x0050ED80, "83ec0c5355568bf15733ed8b9e6f0900"),
    ("movement_clearOverlay_464c80", 0x00464C80, "33c089410c8941108941148941048941"),
    ("maint_repairAnim_509e59", 0x00509E59, "8b8ecc0000008b9eb00000008dbeb000"),
    ("maint_refresh_508040", 0x00508040, "83ec18568bf18b86ac0000008b0085c0"),
    ("maint_repairStatus_514040", 0x00514040, "538bd9558b2d469f6b008b83e4000000"),
    ("maint_repairFlight_51ef60", 0x0051EF60, "83ec2453568bf133db578b4610895c24"),
    ("maint_activate_49d070", 0x0049D070, "81ecfc00000057b998946800e82ffdff"),
    ("maint_diagnostic_485b10", 0x00485B10, "568bf157803e0074496850c85d0056e8"),
    ("maint_removeFromWorld_51f5e0", 0x0051F5E0, "5355568bf133ed578b8eac00000089ae"),
    ("maint_ornithopterVfx_49d400", 0x0049D400, "81ecfc000000535657b998946800e89d"),
    ("death_releaseReference_52af60", 0x0052AF60, "83ec0c5356578bf9897c24108b8f9400"),
    ("death_releaseUpkeep_50d695", 0x0050D695, "8b86fc0000005385c0577458c786fc00"),
    ("lureSight_515270", 0x00515270, "8b4424045355568b58188bf18b88ac00"),
    ("duplicateLine_517db0", 0x00517DB0, "8a812307000083ec3084c05657750d83"),
    ("terrainMorph_4eb820", 0x004EB820, "a1086665008b542404563b500c776833"),
]


def _load_decode_cfg(repo_root: Path):
    decode_path = repo_root / "tools" / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg_matrix", decode_path)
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


def parse_spell_table_from_source(spell_catalog_cpp: Path) -> dict[int, int]:
    """Extract spellId -> pe32EffectHandlerVa mapping directly from buildPe32SpellTable()."""
    text = spell_catalog_cpp.read_text(encoding="utf-8")
    start = text.find("buildPe32SpellTable()")
    end = text.find("return tbl;", start)
    if start == -1 or end == -1:
        raise RuntimeError("buildPe32SpellTable() not found in spell_catalog.cpp")
    body = text[start:end]

    # Defaults initialized in buildPe32SpellTable()
    mapping: dict[int, int] = {i: 0x0048EA10 for i in range(103)}
    mapping[103] = 0x00000000

    # Loop 0..26 summons -> 0x0048b4ee
    if re.search(r"for\s*\(unsigned i = 0;\s*i <= 26u;\s*\+\+i\)", body):
        for i in range(27):
            mapping[i] = 0x0048B4EE

    # Explicit loop registrations: for (unsigned id : {a, b, ...}) { ... reg(id, 0xVAu, ...) }
    for m in re.finditer(
        r"for\s*\(unsigned id\s*:\s*\{([^}]+)\}\)\s*\{[^}]*?reg\(id,\s*0x([0-9a-fA-F]+)u",
        body,
        re.DOTALL,
    ):
        va = int(m.group(2), 16)
        for tok in m.group(1).split(","):
            tok = tok.strip().rstrip("uU")
            if tok:
                mapping[int(tok)] = va

    # Single literal registrations: reg(71u, 0x0048b191u, ...)
    for m in re.finditer(r"reg\((\d+)u,\s*0x([0-9a-fA-F]+)u", body):
        mapping[int(m.group(1))] = int(m.group(2), 16)

    return mapping


def verify_source_structure(repo_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    spell_cpp = repo_root / "apps/native-encounter/spell_catalog.cpp"
    combat_cpp = repo_root / "apps/native-encounter/combat.cpp"
    spell_text = spell_cpp.read_text(encoding="utf-8")
    combat_text = combat_cpp.read_text(encoding="utf-8")

    if "switch (spell)" in spell_text:
        errors.append("spell_catalog.cpp still contains a switch (spell) chain")

    # Verify the duplicate Gooey Blob block is absent from case totem:
    totem_pos = spell_text.find("case cs::NativeExtendedEffectKind::totem:")
    terrain_pos = spell_text.find("case cs::NativeExtendedEffectKind::terrainEdit:", totem_pos)
    if totem_pos == -1 or terrain_pos == -1:
        errors.append("Unable to locate case totem: / case terrainEdit: in spell_catalog.cpp")
    else:
        totem_block = spell_text[totem_pos:terrain_pos]
        if "GOOEY_BLOBSTART" in totem_block or "33u" in totem_block or "35u" in totem_block:
            errors.append("Duplicate Gooey Blob / Tangle Vine block found inside case totem:")

    # Verify all 27 provider VAs are documented in combat.cpp
    missing_combat_vas = []
    for name, va, _ in PROVIDER_VA_ANCHORS:
        va_hex = f"0x{va:08x}"
        if va_hex not in combat_text.lower():
            # Allow native_providers.cpp/combat.cpp coverage for inline sub-range VAs
            if name in ("motion_visualFacing_5109ea", "segment_visualFacing_510f94", "death_releaseUpkeep_50d695"):
                # Range comments reference 0x005109b0 / 0x00510f70 / 0x0050d695
                if name == "motion_visualFacing_5109ea" and "0x005109b0" in combat_text.lower():
                    continue
                if name == "segment_visualFacing_510f94" and "0x00510f70" in combat_text.lower():
                    continue
            missing_combat_vas.append(f"{name} ({va_hex})")
    if missing_combat_vas:
        errors.append(f"combat.cpp missing VA annotations: {missing_combat_vas}")

    if "// [GAP]" in combat_text:
        errors.append("combat.cpp still contains unresolved // [GAP] provider callbacks")

    return {"ok": not errors, "errors": errors}


def verify_binary_and_tables(repo_root: Path, media_root: Path) -> dict[str, Any]:
    exe_path = media_root / "Chaos.exe"
    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    errors: list[str] = []

    if sha256 != EXPECTED_CHAOS_EXE_SHA256:
        errors.append(
            f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
        )

    provider_ok = 0
    for name, va, expected_hex in PROVIDER_VA_ANCHORS:
        expected = bytes.fromhex(expected_hex)
        off = TEXT_RAW_START + (va - TEXT_VA_START)
        actual = data[off : off + len(expected)]
        if actual == expected:
            provider_ok += 1
        else:
            errors.append(
                f"provider anchor {name} at 0x{va:08x} mismatch: got {actual.hex()}, expected {expected_hex}"
            )

    # Read 103-spell dispatch table from Chaos.exe and compare against spell_catalog.cpp
    idx_off = TEXT_RAW_START + (DISPATCH_INDEX_VA - TEXT_VA_START)
    tbl_off = TEXT_RAW_START + (DISPATCH_TABLE_VA - TEXT_VA_START)
    exe_spells: dict[int, int] = {}
    for sid in range(DISPATCH_SPELL_COUNT):
        slot = data[idx_off + sid]
        exe_spells[sid] = struct.unpack_from("<I", data, tbl_off + slot * 4)[0]

    cpp_spells = parse_spell_table_from_source(
        repo_root / "apps/native-encounter/spell_catalog.cpp"
    )
    spell_mismatches: list[str] = []
    for sid in range(DISPATCH_SPELL_COUNT):
        if cpp_spells.get(sid) != exe_spells[sid]:
            spell_mismatches.append(
                f"SPELL_{sid}: cpp=0x{cpp_spells.get(sid, 0):08x} vs exe=0x{exe_spells[sid]:08x}"
            )
    if spell_mismatches:
        errors.append(f"spell VA mismatches: {spell_mismatches}")

    # Verify SPELLS.CFG Data1 & MITEMS.CFG recipes parse cleanly
    dec = _load_decode_cfg(repo_root)
    _, spells_plain = dec.decode((media_root / "CFG/Encrypted/spells.cfg").read_bytes())
    spells_cfg = _parse_ini_sections(spells_plain.decode("latin1"))
    _, mitems_plain = dec.decode((media_root / "CFG/Encrypted/mitems.cfg").read_bytes())
    mitems_cfg = _parse_ini_sections(mitems_plain.decode("latin1"))

    if len([k for k in spells_cfg if k.startswith("SPELL_")]) != 104:
        errors.append("Expected 104 SPELL_0..SPELL_103 sections in spells.cfg")
    if len([k for k in mitems_cfg if k.startswith("Item_")]) != 21:
        errors.append("Expected 21 Item_0..Item_20 sections in mitems.cfg")
    if spells_cfg.get("SPELL_46", {}).get("Data1") != "30":
        errors.append("SPELL_46 (Gorgon Stare) Data1 expected 30")

    return {
        "ok": not errors,
        "errors": errors,
        "exe_sha256": sha256,
        "provider_anchors_verified": provider_ok,
        "provider_anchors_expected": len(PROVIDER_VA_ANCHORS),
        "spell_table_matched": DISPATCH_SPELL_COUNT - len(spell_mismatches),
        "spell_table_expected": DISPATCH_SPELL_COUNT,
        "unique_handler_vas": len(set(exe_spells.values())),
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify Chaos.exe VA anchors for combat.cpp providers and 104-spell catalog."
    )
    parser.add_argument(
        "--repo-root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository/worktree root containing apps/native-encounter/",
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Prepared Magic & Mayhem media directory containing Chaos.exe and CFG/Encrypted/",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any verification fails",
    )
    args = parser.parse_args(argv)

    struct_res = verify_source_structure(args.repo_root)
    bin_res = verify_binary_and_tables(args.repo_root, args.media)
    report = {
        "ok": struct_res["ok"] and bin_res["ok"],
        "structure": struct_res,
        "pe32_and_cfg": bin_res,
    }
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
