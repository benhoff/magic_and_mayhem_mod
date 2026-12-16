#!/usr/bin/env python3
"""Verify static PE32 sound-ID dispatch, 3D attenuation/pan math, and Sounds.ini parity against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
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

PLAY_SOUND_3D_VA = 0x00571310
SOUND_MGR_PLAY_VA = 0x0056F000
SPELL_SOUND_INDEX_VA = 0x00571298  # 102-byte index table for spellId 1..102
SPELL_SOUND_TABLE_VA = 0x00571258  # 16-entry handler table

SILENCE_CUTOFF_MB = -5000
MAX_PAN_MB = 3333
FALLBACK_MISSING_SOUND_ID = 410  # 0x19a ('Generic impact')
KNOWN_MISSING_PE32_SOUND_IDS: frozenset[int] = frozenset({1024})

EXPECTED_SPELL_CAST_SOUNDS: dict[int, list[int]] = {
    6: [97],
    35: [99],
    71: [95],
    95: [96],
    394: [102],
    415: [93],
    418: [94],
    701: [
        1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23,
        33, 35, 38, 43, 44, 46, 50, 52, 54, 58, 65, 68, 69, 70, 75, 76, 82, 86, 91,
    ],
    708: [62, 71, 89],
    715: [81],
    717: [92],
    738: [55],
    739: [77],
    749: [41, 42, 74, 78, 79, 80, 83, 84, 85],
    751: [98],
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "sound_mgr_play_group_bsearch",
        0x0056F036,
        "8b8d440200008b95400200008b74241468b0ff56006a04518d442420525089742428e836f5020083c414a370a76f0085c07440b96c436f00",
    ),
    (
        "sound_mgr_play_random_variant",
        0x0056F080,
        "8b9548020000a16c436f00b9b03d6f008b1cc28d34c2e865f1fdff25ffffff7f8b4e0499f7fb8b3491",
    ),
    (
        "sound_mgr_play_wav_bsearch_fallback410",
        0x0056F0A9,
        "8b953c0200008b853802000068b0ff56006a04528d4c2420505189742428e8c7f4020083c414a37ca76f0085c07419ba6c436f0085d274152b8538020000c1f802a36c436f00eb05be9a010000",
    ),
    (
        "play_spell_cast_sound_switch",
        0x00571180,
        "8b442404c705903d6f00000000004883f8650f87bd00000033c98a8898125700ff248d58125700b8bd020000",
    ),
    (
        "play_spell_cast_sound_dispatch",
        0x0057120E,
        "8b4c2414a3903d6f0085c9741a6aff6aff6a006a006a006a0050b998016b00e8ceddffffc214008b5424108b4c240c6a006a006a00528b542418515250b978816500e8bb",
    ),
    (
        "play_sound_3d_silence_cutoff_5000",
        0x00571371,
        "8b4c2420682c436f0068a83d6f005156578bcbe827020000a1a83d6f003d78ecffff750933c05f5e5d5bc21c00",
    ),
    (
        "sound_3d_distance_linear_db",
        0x00571773,
        "e89894f7ff992bc2d1f8a354436f008b77103bc60f8f810100008bce2bc88d04898d04808d04808d0480c1e00399f7fe8b7424202d881300008906",
    ),
    (
        "sound_3d_fow_muffling",
        0x005717DE,
        "8b4f183bc17d3b2bc1ba81ffffff894424202bd1db442420895424208b060588130000da74242089442420d82d88535c00da4c2420d82508775c00e8c2a602008906",
    ),
    (
        "sound_3d_isometric_pan_rot",
        0x0057182C,
        "a110426f0083f8037759ff248530195700a17c3d6f008b1d4c3c6f002bc3992bc2d1f8eb398b0d4c3c6f008b157c3d6f008d",
    ),
    (
        "sound_3d_pan_scale_3333",
        0x0057188F,
        "8b742424c706000000008b0d8c3d6f008b7f148bc19933c22bc23bc77d4485c97e1a8d14498d0491c1e00603c18d048199f7ff89065f5e5d5bc21400",
    ),
    (
        "sound_3d_pan_clamp_3333",
        0x005718F1,
        "33d285c90f9ec24a81e20a1a000081c2fbf2ffff89165f5e5d5bc214008b442420c700",
    ),
    (
        "sound_missing_1024_callsite",
        0x00513EBC,
        "8b46108b4e0c8b56086a006a006a005051526800040000b978816500e833d40500",
    ),
]


def _trunc_div(num: int, den: int) -> int:
    """C/x86 idiv truncation toward zero."""
    return int(num / den)


def sound_3d_distance_volume_mb(half_dist: int, max_range: int) -> int:
    """Exact 0x00571782..0x005717ac linear dB attenuation in hundredths of a dB."""
    if max_range <= 0 or half_dist > max_range:
        return SILENCE_CUTOFF_MB
    return _trunc_div((max_range - half_dist) * 5000, max_range) - 5000


def sound_3d_apply_fow_muffling_mb(
    vol_mb: int,
    fow_value: int,
    fow_threshold: int,
) -> int:
    """Exact 0x005717de..0x0057181e FOW muffling formula (int8 fow_value vs threshold)."""
    if fow_value >= fow_threshold:
        return vol_mb
    ratio = (fow_value - fow_threshold) / (-127 - fow_threshold)
    muffled = (1.0 - ratio) * (vol_mb + 5000) - 5000.0
    return math.trunc(muffled)


def sound_3d_isometric_screen_dx(dx: int, dy: int, camera_rotation: int) -> int:
    """Exact 0x0057182c..0x0057188a camera-rotation screen-X projection."""
    rot = camera_rotation & 3
    if rot == 0:
        return _trunc_div(dx - dy, 2)
    if rot == 1:
        return _trunc_div(dx + dy, 2)
    if rot == 2:
        return -_trunc_div(dx - dy, 2)
    return -_trunc_div(dx + dy, 2)


def sound_3d_stereo_pan_mb(screen_dx: int, pan_range: int) -> int:
    """Exact 0x0057188f..0x0057190b stereo pan clamped to [-3333, +3333] mB."""
    if pan_range <= 0:
        return 0
    if abs(screen_dx) >= pan_range:
        return MAX_PAN_MB if screen_dx > 0 else -MAX_PAN_MB
    if screen_dx > 0:
        return _trunc_div(MAX_PAN_MB * screen_dx, pan_range)
    return _trunc_div(-MAX_PAN_MB * abs(screen_dx), pan_range)


def resolve_sound_id_with_fallback(
    sound_id: int,
    wav_ids: set[int],
    randomised_groups: dict[int, list[int]],
    prng_val: int = 0,
) -> int:
    """Exact 0x0056f036..0x0056f0f6 [Randomised] expansion + WAV lookup + 410 fallback."""
    resolved = sound_id
    members = randomised_groups.get(sound_id)
    if members:
        resolved = members[(prng_val & 0x7FFFFFFF) % len(members)]
    if resolved in wav_ids:
        return resolved
    return FALLBACK_MISSING_SOUND_ID


def parse_sounds_ini(path: Path) -> tuple[dict[str, str], dict[int, str], dict[int, list[int]]]:
    opt: dict[str, str] = {}
    wav_ids: dict[int, str] = {}
    rand_groups: dict[int, list[int]] = {}
    sec = ""
    for raw_line in path.read_text(encoding="latin1").splitlines():
        line = raw_line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            sec = line[1:-1].strip()
            continue
        if "=" not in line:
            continue
        k, v = [p.strip() for p in line.split("=", 1)]
        if sec == "Optimisation":
            opt[k] = v
        elif sec == "Randomised":
            try:
                rand_groups[int(k)] = [int(x.strip()) for x in v.split(",") if x.strip()]
            except ValueError:
                pass
        else:
            try:
                wav_ids[int(k)] = v
            except ValueError:
                pass
    return opt, wav_ids, rand_groups


def _scan_immediate_call_ids(data: bytes, target_va: int) -> dict[int, list[int]]:
    text = data[TEXT_RAW_START : TEXT_RAW_START + 0x1C4000]
    found: dict[int, list[int]] = {}
    for off in range(len(text) - 5):
        if text[off] == 0xE8:
            va = TEXT_VA_START + off
            rel = struct.unpack_from("<i", text, off + 1)[0]
            if ((va + 5 + rel) & 0xFFFFFFFF) == target_va:
                win = data[TEXT_RAW_START + off - 18 : TEXT_RAW_START + off]
                for j in range(len(win) - 4):
                    if win[j] == 0x68:
                        val = struct.unpack_from("<I", win, j + 1)[0]
                        if 1 <= val <= 2000:
                            found.setdefault(val, []).append(va)
    return found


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

    # Verify float constants 1.0f at 0x005c5388 and 5000.0f at 0x005c7708 (.rdata at 0x1c5000)
    f_one = struct.unpack_from("<f", data, 0x1C5000 + (0x005C5388 - 0x005C5000))[0]
    f_5000 = struct.unpack_from("<f", data, 0x1C5000 + (0x005C7708 - 0x005C5000))[0]
    if f_one != 1.0 or f_5000 != 5000.0:
        errors.append(f"FOW float constants mismatch: got ({f_one}, {f_5000}), expected (1.0, 5000.0)")

    # Decode 0x00571180 spell-to-sound mapping (spellId 1..102)
    idx_off = TEXT_RAW_START + (SPELL_SOUND_INDEX_VA - TEXT_VA_START)
    tbl_off = TEXT_RAW_START + (SPELL_SOUND_TABLE_VA - TEXT_VA_START)
    actual_by_snd: dict[int, list[int]] = {}
    for sid in range(1, 103):
        slot = data[idx_off + (sid - 1)]
        va = struct.unpack_from("<I", data, tbl_off + slot * 4)[0]
        r = TEXT_RAW_START + (va - TEXT_VA_START)
        if data[r] == 0xB8:
            snd = struct.unpack_from("<I", data, r + 1)[0]
            actual_by_snd.setdefault(snd, []).append(sid)

    if actual_by_snd != EXPECTED_SPELL_CAST_SOUNDS:
        errors.append(
            f"0x00571180 PlaySpellCastSound table mismatch: got {actual_by_snd}, expected {EXPECTED_SPELL_CAST_SOUNDS}"
        )

    ids_3d = _scan_immediate_call_ids(data, PLAY_SOUND_3D_VA)
    ids_2d = _scan_immediate_call_ids(data, SOUND_MGR_PLAY_VA)
    all_imm_ids = sorted(set(actual_by_snd.keys()) | set(ids_3d.keys()) | set(ids_2d.keys()))

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "spell_cast_sound_count": len(actual_by_snd),
        "spell_cast_mapped_spells": sum(len(v) for v in actual_by_snd.values()),
        "immediate_3d_sound_count": len(ids_3d),
        "immediate_2d_sound_count": len(ids_2d),
        "unique_immediate_sound_ids": all_imm_ids,
    }


def verify_sounds_ini_parity(media_root: Path, pe_report: dict[str, Any]) -> dict[str, Any]:
    errors: list[str] = []
    ini_path = media_root / "Sounds" / "Sounds.ini"
    opt, wav_ids, rand_groups = parse_sounds_ini(ini_path)

    if opt.get("MaxSimultaneousSounds") != "12":
        errors.append(f"Expected MaxSimultaneousSounds=12, got {opt.get('MaxSimultaneousSounds')!r}")
    if FALLBACK_MISSING_SOUND_ID not in wav_ids:
        errors.append(f"Fallback sound ID {FALLBACK_MISSING_SOUND_ID} missing from Sounds.ini")

    # Ensure every Randomised group member exists in wav_ids
    bad_members: list[str] = []
    for gid, members in rand_groups.items():
        for m in members:
            if m not in wav_ids:
                bad_members.append(f"group {gid} -> missing member {m}")
    if bad_members:
        errors.append(f"Broken Randomised group members: {bad_members}")

    # Cross-check all immediate PE32 sound IDs
    pe_ids = pe_report["unique_immediate_sound_ids"]
    missing = sorted(i for i in pe_ids if i not in wav_ids and i not in rand_groups)
    unexpected_missing = [i for i in missing if i not in KNOWN_MISSING_PE32_SOUND_IDS]
    if unexpected_missing:
        errors.append(f"Unexpected PE32 sound IDs missing from Sounds.ini: {unexpected_missing}")

    return {
        "ok": not errors,
        "errors": errors,
        "optimisation": opt,
        "wav_id_count": len(wav_ids),
        "randomised_group_count": len(rand_groups),
        "fallback_410_name": wav_ids.get(FALLBACK_MISSING_SOUND_ID),
        "pe32_immediate_id_count": len(pe_ids),
        "resolved_pe32_id_count": len(pe_ids) - len(missing),
        "known_missing_pe32_ids": missing,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 sound-ID dispatch and 3D audio math against Chaos.exe and Sounds.ini."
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
        help="Exit non-zero if any check fails",
    )
    args = parser.parse_args(argv)

    pe_report = verify_pe32_binary(args.media / "Chaos.exe")
    ini_report = verify_sounds_ini_parity(args.media, pe_report)
    report = {
        "ok": pe_report["ok"] and ini_report["ok"],
        "pe32": pe_report,
        "sounds_ini": ini_report,
    }
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
