#!/usr/bin/env python3
"""Verify static PE32 Redbook CD audio, cfg/music.cfg scheduler, and FMV .AVI disc verification anchors against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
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
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000

# Exact MusicTracks & CDAudio constants recovered from Chaos.exe (40209ca7)
MAX_TRACKS_PLUS_ONE_VA = 0x005F1A90
MAX_TRACKS_PLUS_ONE = 14            # 0x0e -> [GENERAL] tracks clamped to [0, 13]
MAX_GENERAL_TRACK = 13              # MAX_TRACKS_PLUS_ONE - 1
CD_PLAYLIST_CAPACITY = 99           # 0x63 staged/active playlist slots
CD_PLAYLIST_LAST_ADVANCE_INDEX = 98 # 0x62 upper guard in OnNotifySuccess
CD_RANDOM_SWAP_COUNT = 100          # 0x64 pair swaps in CDPlayRandom
CD_VOLUME_MAX_LEVEL = 15            # 0x0f (0..15 levels)
CD_VOLUME_MIXER_STEP = 0x1111       # 4369 -> 15 * 4369 == 65535 (0xFFFF)
CD_VOLUME_RECIPROCAL = 0x78007801   # (raw * 0x78007801) >> 43 == raw // 4369
CD_FADE_MS_NUMERATOR = 1000         # (1000 // V_init) // 2 ms per step (~500 ms total)

MCI_OPEN = 0x0803
MCI_CLOSE = 0x0804
MCI_PLAY = 0x0806
MCI_STOP = 0x0808
MCI_PAUSE = 0x0809
MCI_SET = 0x080D
MCI_STATUS = 0x0814
MCI_RESUME = 0x0855
MCI_FORMAT_TMSF = 10
MCI_PLAY_FROM_TO_NOTIFY = 0x0D      # MCI_NOTIFY | MCI_FROM | MCI_TO
MCI_PLAY_FROM_NOTIFY = 0x05         # MCI_NOTIFY | MCI_FROM (last-track fallback)

EXPECTED_INSTALLED_GENERAL = {
    "mainTrack": 2,
    "realmTrack": 4,
    "battleEndTrack": 13,
}
EXPECTED_INSTALLED_BATTLE_TRACKS = {
    "Celtic": [3, 4, 9, 10],
    "Greek": [5, 6, 9, 10, 11],
    "Medieval": [7, 8, 9, 10, 11, 12],
    "Law": [-1],
    "Chaos": [-1],
}

# Language-keyed FMV byte-size tables at 0x004826a0..0x004826ff (lang 0..5)
FMV_EXPECTED_SIZES: dict[str, tuple[int, ...]] = {
    "Intro0.avi": (
        0x02411400, 0x02411400, 0x02412C00, 0x02412C00, 0x02411800, 0x0245F800,
    ),
    "Intro1.avi": (
        0x01423A00, 0x014B1400, 0x014AB000, 0x014A9800, 0x014B2200, 0x0146E000,
    ),
    "Medieval.avi": (
        0x00D88200, 0x00DEFA00, 0x00DF9400, 0x00DF9400, 0x00DF0600, 0x00A9B800,
    ),
    "Greek.avi": (
        0x00546E00, 0x00546E00, 0x00546E00, 0x00546E00, 0x00546E00, 0x0056E600,
    ),
}

FMV_JUMP_TABLES: dict[str, tuple[int, tuple[int, ...]]] = {
    "fmv_file_tbl_482690": (
        0x00482690,
        (0x00482433, 0x0048249E, 0x0048251D, 0x0048257F),
    ),
    "intro0_lang_tbl_4826a0": (
        0x004826A0,
        (0x00482480, 0x00482480, 0x0048248A, 0x0048248A, 0x00482494, 0x00482476),
    ),
    "intro1_lang_tbl_4826b8": (
        0x004826B8,
        (0x004824EB, 0x004824F5, 0x00482513, 0x004824FF, 0x00482509, 0x004824E1),
    ),
    "medieval_lang_tbl_4826d0": (
        0x004826D0,
        (0x00482563, 0x0048256A, 0x00482571, 0x00482571, 0x00482578, 0x0048255C),
    ),
    "greek_lang_tbl_4826e8": (
        0x004826E8,
        (0x004825C5, 0x004825C5, 0x004825C5, 0x004825C5, 0x004825C5, 0x004825BE),
    ),
}

DATA_STRING_ANCHORS: list[tuple[str, int, str]] = [
    ("str_music_cfg_5f1a94", 0x005F1A94, "cfg/music.cfg"),
    ("str_battle_tracks_5f1aa4", 0x005F1AA4, "BATTLE_TRACKS"),
    ("str_battle_end_track_5f1ab4", 0x005F1AB4, "battleEndTrack"),
    ("str_realm_track_5f1ac4", 0x005F1AC4, "realmTrack"),
    ("str_main_track_5f1ad0", 0x005F1AD0, "mainTrack"),
    ("str_cdaudio_5da798", 0x005DA798, "cdaudio"),
    ("str_fmv_greek_5da7a0", 0x005DA7A0, "fmv\\Greek.avi"),
    ("str_fmv_medieval_5da7b0", 0x005DA7B0, "fmv\\Medieval.avi"),
    ("str_fmv_intro1_5da7c4", 0x005DA7C4, "fmv\\intro1.avi"),
    ("str_fmv_intro0_5da7d4", 0x005DA7D4, "fmv\\intro0.avi"),
    ("str_multiplayer_5d9e58", 0x005D9E58, "Multiplayer"),
]

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("music_cfg_path_58f438", 0x0058F438, "bf941a5f0083c9ff33c08d54"),
    ("music_main_track_clamp_58f483", 0x0058F483, "68d01a5f006858015e00ffd6"),
    (
        "music_main_track_bound_58f4a3",
        0x0058F4A3,
        "33d23bc38945088b0d901a5f000f9ec24a23d0493bd17d0a",
    ),
    ("music_realm_track_58f4df", 0x0058F4DF, "68c41a5f006858015e00ffd6"),
    ("music_battle_end_track_58f53b", 0x0058F53B, "68b41a5f006858015e00ffd6"),
    ("music_battle_tracks_section_58f5a7", 0x0058F5A7, "68a41a5f00ffd685c0750f5f"),
    (
        "music_battle_track_loop_cap_58f676",
        0x0058F676,
        "8b4d04a1901a5f003bc87d2856e81ccf000083c40433d28b4d003bc30f9ec24a23d08b45",
    ),
    (
        "music_cursor_reset_next_58f6c0",
        0x0058F6C0,
        "c7411400000000c390909090909090908b51148b41043bd0",
    ),
    (
        "world_battle_music_region_46a374",
        0x0046A374,
        "e88795000068589e5d006858de6d008be8e8b637130083c4",
    ),
    (
        "world_battle_music_play_46a3fe",
        0x0046A3FE,
        "6a01b948796500e8067c0100b948796500e87c740100",
    ),
    ("cd_init_open_tmsf_4814de", 0x004814DE, "c7865003000098a75d00f2aef7d14983f902"),
    (
        "cd_init_tmsf_format_481550",
        0x00481550,
        "6802040000680d0800005089863c030000c786600300000a000000ff",
    ),
    (
        "cd_add_track_cap99_481860",
        0x00481860,
        "8b811c03000083f8637208b8feffffffc204008b54240489",
    ),
    (
        "cd_get_volume_div4369_4818f4",
        0x004818F4,
        "b801780078f76c24008b442408c1fa0b8bcac1e91f03d189",
    ),
    ("cd_pause_resume_mci_481960", 0x00481960, "685508000051ff15dc525c0085c0"),
    (
        "cd_play_random_100swaps_481afc",
        0x00481AFC,
        "c74424106400000085f6750633ff33d2eb26b9b0ce5f00e8",
    ),
    (
        "cd_play_single_lasttrack_481dfe",
        0x00481DFE,
        "6a0d81e1ff00000068060800005289866c030000898e70030000",
    ),
    (
        "cd_notify_loop_wrap_481fb0",
        0x00481FB0,
        "3bc1732883f86273238b8c869401000085c97618408bce89",
    ),
    (
        "cd_stop_fade_loop_4820f9",
        0x004820F9,
        "85db7e434b8bcf53e88a00000089442410e833b211008bf0b8e803000099f7fd992bc2d1",
    ),
    (
        "cd_set_volume_mul4369_4821be",
        0x004821BE,
        "83ff0f7e60bf0f00000039ab28030000750ac78328030000010000008b83400300003bc5765f8bf7c1e60403f7c1e604",
    ),
    ("cd_verify_nocd_nop_4825f0", 0x004825F0, "ff15a4505c003bc39090c64424130156ff15"),
]


# ---------------------------------------------------------------------------
# Pure PE32 reference formulas (0x0058f3c0..0x0058f6e8, 0x00481490..0x004826ff)
# ---------------------------------------------------------------------------


def clamp_general_track(value: int, max_tracks_plus_one: int = MAX_TRACKS_PLUS_ONE) -> int:
    """Exact [GENERAL] track clamp at 0x0058f4a3..0x0058f4c5: [0, max_tracks_plus_one - 1]."""
    clamped_low = value if value > 0 else 0
    upper = max(0, max_tracks_plus_one - 1)
    return upper if clamped_low >= upper else clamped_low


def clamp_battle_track_token(value: int) -> int:
    """Exact [BATTLE_TRACKS] token clamp at 0x0058f690..0x0058f69b: non-positive -> 0."""
    return value if value > 0 else 0


def cd_volume_to_mixer_raw(level: int) -> tuple[int, bool]:
    """Exact CDAudio::SetVolume (0x00482190): returns (mixer_raw_16bit, enabled)."""
    if level <= 0:
        return (0, False)
    clamped = CD_VOLUME_MAX_LEVEL if level > CD_VOLUME_MAX_LEVEL else level
    return (clamped * CD_VOLUME_MIXER_STEP, True)


def mixer_raw_to_cd_volume(raw_vol: int) -> int:
    """Exact CDAudio::GetVolume (0x004818f4): fixed-point reciprocal 0x78007801 >> 43."""
    if raw_vol < 0:
        raw_vol = 0
    prod = raw_vol * CD_VOLUME_RECIPROCAL
    return prod >> 43


def cd_fade_step_delay_ms(initial_level: int) -> int:
    """Exact CDAudio::Stop(fadeOut=True) step delay at 0x00482111..0x0048211c."""
    if initial_level <= 0:
        return 0
    return (CD_FADE_MS_NUMERATOR // initial_level) // 2


def cd_playlist_next_index(
    active_tracks: list[int], current_index: int, loop: bool
) -> int:
    """Exact CDAudio::OnNotifySuccess (0x00481f30): returns next index or -3 on stop."""
    count = len(active_tracks)
    if (
        current_index < count
        and current_index < CD_PLAYLIST_LAST_ADVANCE_INDEX
        and current_index + 1 < count
        and active_tracks[current_index + 1] > 0
    ):
        return current_index + 1
    if loop and count > 0:
        return 0
    return -3


def select_battle_music_region_key(region_override: str, map_path: str) -> str:
    """Exact World battle music region selector at 0x0046a374..0x0046a3f9."""
    if region_override == "Multiplayer":
        backslash = map_path.find("\\")
        return map_path[:backslash] if backslash >= 0 else map_path
    return region_override


def cd_play_single_track_flags(track: int, num_tracks: int) -> tuple[int, int, int]:
    """Exact CDAudio::PlaySingleTrack (0x00481dc0) primary + last-track fallback flags."""
    dw_from = track & 0xFF
    if track == num_tracks:
        return (MCI_PLAY_FROM_NOTIFY, dw_from, 0)
    return (MCI_PLAY_FROM_TO_NOTIFY, dw_from, (track + 1) & 0xFF)


def expected_fmv_byte_size(filename: str, language_id: int) -> int | None:
    """Exact CDAudio::VerifyDisc per-language byte-size lookup (0x004826a0..0x004826ff)."""
    sizes = FMV_EXPECTED_SIZES.get(filename)
    if sizes is None or not (0 <= language_id < len(sizes)):
        return None
    return sizes[language_id]


def parse_music_cfg(cfg_text: str) -> dict[str, Any]:
    """Parse CFG/music.cfg matching LoadMusicCfg (0x0058f3c0) semantics."""
    section = ""
    general: dict[str, int] = {"mainTrack": 0, "realmTrack": 0, "battleEndTrack": 0}
    raw_battle_tracks: dict[str, list[int]] = {}
    clamped_battle_tracks: dict[str, list[int]] = {}

    for raw_line in cfg_text.splitlines():
        line = raw_line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip().upper()
            continue
        if "=" not in line:
            continue
        key, val = (part.strip() for part in line.split("=", 1))
        if section == "GENERAL" and key in general:
            general[key] = clamp_general_track(int(val))
        elif section == "BATTLE_TRACKS":
            tokens = [tok.split("=", 1)[0].strip() for tok in val.split(",") if tok.strip()]
            raw_vals = [int(tok) for tok in tokens[:MAX_TRACKS_PLUS_ONE]]
            raw_battle_tracks[key] = raw_vals
            clamped_battle_tracks[key] = [clamp_battle_track_token(v) for v in raw_vals]

    return {
        "general": general,
        "raw_battle_tracks": raw_battle_tracks,
        "clamped_battle_tracks": clamped_battle_tracks,
    }


# ---------------------------------------------------------------------------
# Binary, config, and FMV media verification
# ---------------------------------------------------------------------------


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

    # Verify .data g_maxTracksPlusOne = 14 (0x5f1a90)
    max_tracks_off = DATA_RAW_START + (MAX_TRACKS_PLUS_ONE_VA - DATA_VA_START)
    max_tracks_val = (
        struct.unpack_from("<i", pe, max_tracks_off)[0]
        if 0 <= max_tracks_off + 4 <= len(pe)
        else None
    )
    if max_tracks_val != MAX_TRACKS_PLUS_ONE:
        errors.append(
            f"g_maxTracksPlusOne @ 0x{MAX_TRACKS_PLUS_ONE_VA:08x} mismatch: "
            f"got {max_tracks_val}, expected {MAX_TRACKS_PLUS_ONE}"
        )

    # Verify .data strings
    for name, va, expected_str in DATA_STRING_ANCHORS:
        actual_str = _read_cstr_data(pe, va)
        if actual_str != expected_str:
            errors.append(
                f"String anchor {name} @ 0x{va:08x} mismatch: got {actual_str!r}, expected {expected_str!r}"
            )

    # Verify FMV jump tables in .text
    for tbl_name, (tbl_va, expected_targets) in FMV_JUMP_TABLES.items():
        off = TEXT_RAW_START + (tbl_va - TEXT_VA_START)
        if off < 0 or off + 4 * len(expected_targets) > len(pe):
            errors.append(f"Jump table {tbl_name} out of range")
            continue
        actual_targets = struct.unpack_from(f"<{len(expected_targets)}I", pe, off)
        if actual_targets != expected_targets:
            errors.append(
                f"Jump table {tbl_name} @ 0x{tbl_va:08x} mismatch: "
                f"got {[hex(x) for x in actual_targets]}, expected {[hex(x) for x in expected_targets]}"
            )

    return {
        "ok": len(errors) == 0,
        "path": str(exe_path),
        "sha256": sha256,
        "anchor_verified_count": verified,
        "anchor_total_count": len(ANCHOR_SPECS),
        "anchors": anchors_report,
        "max_tracks_plus_one": max_tracks_val,
        "errors": errors,
    }


def verify_music_cfg_and_fmv(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    cfg_path = media_root / "CFG" / "music.cfg"
    parsed: dict[str, Any] | None = None
    if not cfg_path.is_file():
        errors.append(f"Missing CFG/music.cfg: {cfg_path}")
    else:
        parsed = parse_music_cfg(cfg_path.read_text(encoding="latin1"))
        if parsed["general"] != EXPECTED_INSTALLED_GENERAL:
            errors.append(
                f"music.cfg [GENERAL] mismatch: got {parsed['general']}, expected {EXPECTED_INSTALLED_GENERAL}"
            )
        if parsed["raw_battle_tracks"] != EXPECTED_INSTALLED_BATTLE_TRACKS:
            errors.append(
                f"music.cfg [BATTLE_TRACKS] mismatch: got {parsed['raw_battle_tracks']}, "
                f"expected {EXPECTED_INSTALLED_BATTLE_TRACKS}"
            )

    fmv_sizes: dict[str, int | None] = {}
    fmv_dir = media_root / "FMV"
    for filename, lang_sizes in FMV_EXPECTED_SIZES.items():
        fpath = fmv_dir / filename
        if not fpath.is_file():
            fmv_sizes[filename] = None
            errors.append(f"Missing FMV file: {fpath}")
            continue
        actual_sz = fpath.stat().st_size
        fmv_sizes[filename] = actual_sz
        if actual_sz != lang_sizes[0]:
            errors.append(
                f"FMV {filename} byte size mismatch: got {actual_sz} (0x{actual_sz:08x}), "
                f"expected {lang_sizes[0]} (0x{lang_sizes[0]:08x})"
            )

    return {
        "ok": len(errors) == 0,
        "music_cfg": parsed,
        "fmv_sizes": fmv_sizes,
        "errors": errors,
    }


def run_verification(media_root: Path) -> dict[str, Any]:
    pe32 = verify_pe32_binary(media_root / "Chaos.exe")
    media = verify_music_cfg_and_fmv(media_root)
    errors = list(pe32["errors"]) + list(media["errors"])
    return {
        "ok": len(errors) == 0,
        "pe32": pe32,
        "media": media,
        "errors": errors,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 music.cfg, Redbook CD audio, and FMV disc verification anchors."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem installation containing Chaos.exe, CFG/music.cfg, FMV/.",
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
            f"[{status}] verify-pe32-music-cd-fmv: "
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
