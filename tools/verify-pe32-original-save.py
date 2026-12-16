#!/usr/bin/env python3
"""Verify static PE32 original 1998 .SAV serializer anchors, semantics, and offline .sav decoding."""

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
DATA_VA_START = 0x005D8000
DATA_RAW_START = 0x1D8000

SAV_MAGIC = b"SAV\x00"
SAV_VERSION = 20  # 0x14
WORLD_PRESENT_MARKER = 0x17
WIZARD_SLOT_COUNT = 80
WIZARD_PREFIX_BYTES = 0x14A
WIZARD_RECORDS_BYTES = 1000
WIZARD_EXTENSION_BYTES = 0x57C
REALM_BYTES = 0x13DC
CONTROLLER_BYTES = 0x16C
GLOBALS_BYTES = 0x18
SCRIPT_CHAR_COUNT = 200
SCRIPT_CHAR_STRIDE = 0x40
SCRIPT_FLAGS_COUNT = 60  # 0x3c at 0x006f3808
SCRIPT_REGIONS_COUNT = 44  # 0x2c at 0x006f3844
SCRIPT_STATE_TOTAL_BYTES = 0x3268  # 200*0x40 + 60 + 44

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "nocd_remainder_quirk_4a1c99",
        0x004A1C90,
        "4f83cffc4785ff7e128d4c2408e85ec50a008a0e32c84f880e75eeb801000000",
    ),
    (
        "load_sav_header_ver20",
        0x004EA3C0,
        "566a018d4c24186a0c51e88a1f0b0083c41083f8010f8501010000837c2414140f85f6000000566a",
    ),
    (
        "load_sav_globals_and_script_state",
        0x004EA440,
        "566a016a186810996800e80a1f0b0083c41083f8010f858100000056b9f8376f00e80a2e080083f8ff7471566a016a046834206e",
    ),
    (
        "load_sav_rating_and_world_marker17",
        0x004EA46B,
        "566a016a046834206e00e8df1e0b0083c41083f801755a56506a046838206e00e8c91e0b0083c41083f801754456508d5424146a0452e8b31e0b0083c41083f801752e837c240c177557566a016a186820666500e8",
    ),
    (
        "save_sav_rating_and_world_marker17",
        0x004EA79B,
        "6a016a046834206e00e8a61a0b0083c41083f8010f85a400000053506a046838206e00e88c1a0b0083c41083f8010f858a000000a1dc546c0053f7d81bc06a018d54241883e0176a04528d743e0889442420e85d1a0b0083",
    ),
    (
        "script_state_write_200_60_44",
        0x0056D200,
        "56578b7c240c8bf15768c80000008b066a4050e837f0020083c4103dc800000074085f83c8ff5ec20400576a3c8d4e106a0151e817f0020083c41083f83c74085f83c8ff5ec20400576a2c83c64c6a0156e8f9ef020083e82c83c410f7d81bc05f2597cdffff5e0568320000",
    ),
    (
        "script_state_read_alloc_0x3200",
        0x0056D270,
        "568bf1578b0685c0740950e8f0a5020083c4046800320000c74604c8000000e8bca5020083c404890685c074078bcee85cfcffff8b7c240c8b065768c80000006a4050e8a1f0020083c4103dc80000007408",
    ),
    (
        "mark_region_complete_greek_plus8",
        0x0056D160,
        "8b3d20666500be30195e00b858de6d008a108aca3a16751c3acb",
    ),
    (
        "mark_region_complete_medieval_plus20",
        0x0056D1B3,
        "be24195e00b858de6d008a108aca3a16751c3acb74148a50018aca3a5601750e83c00283c6023acb75e033c0eb051bc083d8ff3bc3750383c7148b442410c644074c",
    ),
    (
        "rating_accum_6e2034_6e2038",
        0x0047457B,
        "8b0d249968008b1534206e00410fafcd8d0482a334206e00a138206e0003c1a338206e00e8bc0500008b",
    ),
    (
        "globals_init_656620_and_689910",
        0x004BF740,
        "83c9ff33c0890d20666500a328666500a324666500a32c666500a330666500890d34666500c3",
    ),
    (
        "controller_read_0x16c",
        0x0057768E,
        "576a196a0453e8c04c020083c41083f8190f94c281e2ff00000089542410740b5f5eb86c0100005bc204005f5e83c8ff",
    ),
]


def _load_decode_cfg():
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def nocd_xor_transform(raw: bytes) -> bytes:
    """Exact 0x004a1c00 symmetric XOR transform including the 0x004a1c99 remainder-byte quirk."""
    if len(raw) < 4:
        raise ValueError("Container shorter than 4-byte seed")
    dec = _load_decode_cfg()
    buf = bytearray(raw)
    seed = struct.unpack_from("<I", buf, 0)[0]
    rng = dec.CipherGenerator(seed)
    n_dwords = (len(buf) - 4) // 4
    off = 4
    for _ in range(n_dwords):
        w = struct.unpack_from("<I", buf, off)[0] ^ rng.next()
        struct.pack_into("<I", buf, off, w)
        off += 4
    rem = (len(buf) - 4) % 4
    # Quirk at 0x004a1c99..0x004a1ca9: does NOT advance pointer; XORs buf[off] rem times.
    for _ in range(rem):
        buf[off] ^= rng.next() & 0xFF
    return bytes(buf)


def decrypt_nocd_sav_container(raw: bytes) -> tuple[bytes, dict[str, int]]:
    """Decrypt and unpack a No-CD Chaos.exe .sav container."""
    dec = _load_decode_cfg()
    unxored = nocd_xor_transform(raw)
    if len(unxored) < 20:
        raise ValueError("Container shorter than 20-byte header")
    seed, dec_len, packed_ck, dec_ck, mode = struct.unpack_from("<5I", unxored, 0)
    payload = unxored[20:]
    if mode == 0:
        plain = payload[:dec_len]
    elif mode == 1:
        plain = dec.decode_rle(payload, dec_len)
    elif mode == 2:
        plain = dec.decode_lzss(payload, dec_len)
    else:
        raise ValueError(f"Unsupported .sav packing mode: {mode}")
    return plain, {
        "seed": seed,
        "decoded_length": dec_len,
        "packed_checksum": packed_ck,
        "decoded_checksum": dec_ck,
        "mode": mode,
    }


def encrypt_nocd_sav_raw_container(plain: bytes, seed: int) -> bytes:
    """Wrap plain stream bytes in a mode-0 (uncompressed) No-CD .sav container."""
    dec = _load_decode_cfg()
    ck = dec.alternating_checksum(plain)
    header = struct.pack("<5I", seed & 0xFFFFFFFF, len(plain), ck, ck, 0)
    return nocd_xor_transform(header + plain)


def mark_region_complete_index(realm_name: str, region_id: int) -> int:
    """Exact 0x0056d160..0x0056d1fd MarkRegionComplete index into 44-byte array 0x006f3844."""
    if realm_name == "greek":
        return region_id + 8
    if realm_name == "medieval":
        return region_id + 20
    return region_id


def accumulate_campaign_rating_globals(
    max_xp_x4: int,
    weighted_earned_xp: int,
    *,
    region_max_xp: int,
    region_earned_xp: int,
    difficulty: int,
) -> tuple[int, int]:
    """Exact 0x0047457b..0x0047459a accumulation of 0x006e2034 and 0x006e2038."""
    return (
        max_xp_x4 + region_max_xp * 4,
        weighted_earned_xp + region_earned_xp * (difficulty + 1),
    )


def parse_decoded_sav_stream(plain: bytes) -> dict[str, Any]:
    """Parse all fixed and semantic campaign blocks from an unpacked SAV v20 stream."""
    if len(plain) < 0x20C:
        raise ValueError("Decoded SAV stream shorter than header + paths")
    magic = plain[0:4]
    version, accounting = struct.unpack_from("<2I", plain, 4)
    if magic != SAV_MAGIC:
        raise ValueError(f"Unexpected SAV magic: {magic!r}")
    if version != SAV_VERSION:
        raise ValueError(f"Unsupported SAV version: {version} (expected {SAV_VERSION})")

    realm_cfg_path = plain[0x0C:0x10C].split(b"\x00", 1)[0].decode("latin1", errors="ignore")
    realm_name = plain[0x10C:0x20C].split(b"\x00", 1)[0].decode("latin1", errors="ignore")

    off = 0x20C
    active_wizards: list[dict[str, Any]] = []
    for wi in range(WIZARD_SLOT_COUNT):
        prefix = plain[off : off + WIZARD_PREFIX_BYTES]
        off += WIZARD_PREFIX_BYTES
        entry_count = struct.unpack_from("<I", plain, off)[0]
        off += 4 + entry_count * 20
        off += WIZARD_RECORDS_BYTES
        lh0, active_spells, list_cap = struct.unpack_from("<3I", plain, off)
        off += 12 + list_cap * 4
        ext_present = plain[off]
        off += 1
        if ext_present:
            off += WIZARD_EXTENSION_BYTES
        if struct.unpack_from("<I", prefix, 0)[0] != 0:
            name = prefix[0x0C:0x1C].split(b"\x00", 1)[0].decode("latin1", errors="ignore")
            active_wizards.append(
                {
                    "slot": wi,
                    "name": name,
                    "entry_count": entry_count,
                    "active_spells": active_spells,
                    "spell_list_capacity": list_cap,
                    "has_grimoire": bool(ext_present),
                }
            )

    off += REALM_BYTES
    off += CONTROLLER_BYTES
    globals_6 = struct.unpack_from("<6i", plain, off)
    off += GLOBALS_BYTES

    script_chars: list[dict[str, Any]] = []
    for ci in range(SCRIPT_CHAR_COUNT):
        rec = plain[off : off + SCRIPT_CHAR_STRIDE]
        off += SCRIPT_CHAR_STRIDE
        if struct.unpack_from("<I", rec, 0)[0] != 0:
            cname = rec[4:36].split(b"\x00", 1)[0].decode("latin1", errors="ignore")
            status, creature_id = struct.unpack_from("<2i", rec, 0x24)
            script_chars.append(
                {"slot": ci, "name": cname, "status": status, "creature_id": creature_id}
            )

    flags60 = list(plain[off : off + SCRIPT_FLAGS_COUNT])
    off += SCRIPT_FLAGS_COUNT
    regions44 = list(plain[off : off + SCRIPT_REGIONS_COUNT])
    off += SCRIPT_REGIONS_COUNT

    max_xp_x4, weighted_earned_xp, world_marker = struct.unpack_from("<3I", plain, off)
    off += 12

    world_globals: tuple[int, ...] | None = None
    world_tail_bytes = 0
    if world_marker == WORLD_PRESENT_MARKER:
        world_globals = struct.unpack_from("<6i", plain, off)
        off += GLOBALS_BYTES
        world_tail_bytes = len(plain) - off
    elif world_marker != 0:
        raise ValueError(f"Invalid world marker: 0x{world_marker:x} (expected 0 or 0x17)")

    return {
        "version": version,
        "accounting": accounting,
        "realm_cfg_path": realm_cfg_path,
        "realm_name": realm_name,
        "active_wizard_count": len(active_wizards),
        "active_wizards": active_wizards,
        "globals_0x689910": list(globals_6),
        "game_mode": globals_6[4],
        "difficulty": globals_6[5],
        "script_active_char_count": len(script_chars),
        "script_chars_sample": script_chars[:8],
        "set_flags_60": [i for i, v in enumerate(flags60) if v],
        "completed_regions_44": [i for i, v in enumerate(regions44) if v],
        "campaign_max_xp_x4": max_xp_x4,
        "campaign_weighted_earned_xp": weighted_earned_xp,
        "world_marker": world_marker,
        "has_active_battle": world_marker == WORLD_PRESENT_MARKER,
        "world_globals_0x656620": list(world_globals) if world_globals is not None else None,
        "current_region_id": world_globals[0] if world_globals is not None else None,
        "world_tail_bytes": world_tail_bytes,
    }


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

    def _data_cstr(va: int) -> str:
        off = DATA_RAW_START + (va - DATA_VA_START)
        return data[off : off + 32].split(b"\x00", 1)[0].decode("latin1")

    str_checks = {
        "0x005e1930": ("greek", _data_cstr(0x005E1930)),
        "0x005e1924": ("medieval", _data_cstr(0x005E1924)),
        "0x005e4154": ("Save\\__temp.vas", _data_cstr(0x005E4154)),
        "0x005e4164": ("SAV", _data_cstr(0x005E4164)),
    }
    for va_s, (expected_s, actual_s) in str_checks.items():
        if actual_s != expected_s:
            errors.append(f".data string at {va_s}: got {actual_s!r}, expected {expected_s!r}")

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "data_strings": {k: v[1] for k, v in str_checks.items()},
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 original .SAV serializer anchors and optionally decode .sav files."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem media directory containing Chaos.exe",
    )
    parser.add_argument(
        "--sav",
        type=Path,
        action="append",
        default=[],
        help="Optional real Chaos.exe .sav file(s) to decrypt and semantically decode",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any check fails",
    )
    args = parser.parse_args(argv)

    pe_report = verify_pe32_binary(args.media / "Chaos.exe")
    sav_reports: list[dict[str, Any]] = []
    sav_errors: list[str] = []
    for sav_path in args.sav:
        try:
            plain, outer = decrypt_nocd_sav_container(sav_path.read_bytes())
            parsed = parse_decoded_sav_stream(plain)
            sav_reports.append({"path": str(sav_path), "outer": outer, "parsed": parsed})
        except Exception as exc:
            sav_errors.append(f"{sav_path}: {exc}")

    report = {
        "ok": pe_report["ok"] and not sav_errors,
        "pe32": pe_report,
        "sav_files": sav_reports,
        "sav_errors": sav_errors,
    }
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
