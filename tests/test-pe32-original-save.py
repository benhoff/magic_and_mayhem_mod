#!/usr/bin/env python3
"""Unit tests for static PE32 original 1998 .SAV serializer semantics and verifier."""

from __future__ import annotations

import importlib.util
import struct
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-original-save.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_original_save", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


def _build_synthetic_sav_stream(*, include_world: bool) -> bytes:
    out = bytearray()
    out += struct.pack("<4s2I", V.SAV_MAGIC, V.SAV_VERSION, 0)
    # 0x200 paths block: realm cfg path + realm name
    p0 = b"realms\\Greek\\Greek.CFG".ljust(256, b"\x00")
    p1 = b"greek".ljust(256, b"\x00")
    out += p0 + p1
    # 80 wizard records (slot 0 active Cornelius with 2 spells, no grimoire; slots 1..79 inactive)
    for wi in range(V.WIZARD_SLOT_COUNT):
        prefix = bytearray(V.WIZARD_PREFIX_BYTES)
        if wi == 0:
            struct.pack_into("<I", prefix, 0, 1)
            prefix[0x0C : 0x0C + 9] = b"Cornelius"
            out += prefix
            out += struct.pack("<I", 0)  # entryCount = 0
            out += bytes(V.WIZARD_RECORDS_BYTES)
            out += struct.pack("<3I", 0, 2, 2)  # listHeader: active=2, cap=2
            out += struct.pack("<2I", 1, 71)
            out += bytes([0])  # no extension
        else:
            out += prefix
            out += struct.pack("<I", 0)
            out += bytes(V.WIZARD_RECORDS_BYTES)
            out += struct.pack("<3I", 0, 0, 0)
            out += bytes([0])
    out += bytes(V.REALM_BYTES)
    out += bytes(V.CONTROLLER_BYTES)
    # globals 0x00689910: game_mode=5, difficulty=2 (Adept)
    out += struct.pack("<6i", 0, -1, 3, 0, 5, 2)
    # ScriptState: 200 * 0x40 + 60 flags + 44 region flags
    for ci in range(V.SCRIPT_CHAR_COUNT):
        rec = bytearray(V.SCRIPT_CHAR_STRIDE)
        if ci == 0:
            struct.pack_into("<I", rec, 0, 1)
            rec[4:13] = b"Cornelius"
            struct.pack_into("<2i", rec, 0x24, 1, 0)
        out += rec
    flags = bytearray(V.SCRIPT_FLAGS_COUNT)
    flags[3] = 1
    out += flags
    regions = bytearray(V.SCRIPT_REGIONS_COUNT)
    regions[V.mark_region_complete_index("greek", 2)] = 1  # index 10
    out += regions
    # Campaign rating accumulators + world marker
    marker = V.WORLD_PRESENT_MARKER if include_world else 0
    out += struct.pack("<3I", 4000, 1500, marker)
    if include_world:
        out += struct.pack("<6i", 2, 12345678, 0, 1, 1, 0)
        out += b"WORLDTAIL"
    return bytes(out)


class TestPe32OriginalSave(unittest.TestCase):
    def test_nocd_remainder_byte_quirk_roundtrip_all_mod4_lengths(self) -> None:
        # Exercise len % 4 in {0, 1, 2, 3} to verify exact self-inverse behavior of 0x004a1c99 quirk
        for extra in range(4):
            payload = bytes((i * 37 + 11) & 0xFF for i in range(20 + extra))
            enc = V.encrypt_nocd_sav_raw_container(payload, seed=0x5E75D6CB)
            plain, hdr = V.decrypt_nocd_sav_container(enc)
            self.assertEqual(plain, payload)
            self.assertEqual(hdr["mode"], 0)
            self.assertEqual(hdr["decoded_length"], len(payload))

    def test_mark_region_complete_realm_offsets(self) -> None:
        self.assertEqual(V.mark_region_complete_index("Celtic", 1), 1)
        self.assertEqual(V.mark_region_complete_index("Celtic", 8), 8)
        self.assertEqual(V.mark_region_complete_index("greek", 1), 9)
        self.assertEqual(V.mark_region_complete_index("greek", 12), 20)
        self.assertEqual(V.mark_region_complete_index("medieval", 1), 21)
        self.assertEqual(V.mark_region_complete_index("medieval", 16), 36)

    def test_campaign_rating_accumulator_step(self) -> None:
        m, e = V.accumulate_campaign_rating_globals(
            0, 0, region_max_xp=500, region_earned_xp=400, difficulty=2
        )
        self.assertEqual(m, 2000)  # 500 * 4
        self.assertEqual(e, 1200)  # 400 * (2 + 1)

    def test_synthetic_campaign_and_battle_sav_roundtrip(self) -> None:
        for include_world in (False, True):
            stream = _build_synthetic_sav_stream(include_world=include_world)
            enc = V.encrypt_nocd_sav_raw_container(stream, seed=0x12345678)
            plain, _ = V.decrypt_nocd_sav_container(enc)
            parsed = V.parse_decoded_sav_stream(plain)
            self.assertEqual(parsed["realm_name"], "greek")
            self.assertEqual(parsed["game_mode"], 5)
            self.assertEqual(parsed["difficulty"], 2)
            self.assertEqual(parsed["active_wizard_count"], 1)
            self.assertEqual(parsed["active_wizards"][0]["name"], "Cornelius")
            self.assertEqual(parsed["script_active_char_count"], 1)
            self.assertEqual(parsed["set_flags_60"], [3])
            self.assertEqual(parsed["completed_regions_44"], [10])
            self.assertEqual(parsed["campaign_max_xp_x4"], 4000)
            self.assertEqual(parsed["campaign_weighted_earned_xp"], 1500)
            self.assertEqual(parsed["has_active_battle"], include_world)
            if include_world:
                self.assertEqual(parsed["current_region_id"], 2)
                self.assertEqual(parsed["world_tail_bytes"], len(b"WORLDTAIL"))
            else:
                self.assertIsNone(parsed["current_region_id"])

    def test_negative_control_corrupted_binary_detected(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").exists():
                media_root = alt
            else:
                self.skipTest("Prepared Chaos.exe not available")

        orig = bytearray((media_root / "Chaos.exe").read_bytes())
        corrupt_off = V.TEXT_RAW_START + (0x004A1C90 - V.TEXT_VA_START)
        orig[corrupt_off] ^= 0xFF

        with tempfile.TemporaryDirectory() as tmpdir:
            bad_exe = Path(tmpdir) / "Chaos.exe"
            bad_exe.write_bytes(bytes(orig))
            report = V.verify_pe32_binary(bad_exe)
            self.assertFalse(report["ok"])
            self.assertFalse(report["anchors"]["nocd_remainder_quirk_4a1c99"]["ok"])

    def test_live_installed_media_and_real_sav_files(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        main_root = Path("/home/hoff/swdev/magic_and_mayhem_mod")
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            media_root = main_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            self.skipTest("Prepared Chaos.exe not available")

        pe_report = V.verify_pe32_binary(media_root / "Chaos.exe")
        self.assertTrue(pe_report["ok"], pe_report["errors"])
        self.assertEqual(pe_report["anchor_verified_count"], len(V.ANCHOR_SPECS))

        real_sav = (
            main_root
            / "working/forest-post-load-presentation-custody/live-roundtrip/forest-post-load-presentation.sav"
        )
        if real_sav.exists():
            plain, outer = V.decrypt_nocd_sav_container(real_sav.read_bytes())
            self.assertEqual(outer["mode"], 2)
            parsed = V.parse_decoded_sav_stream(plain)
            self.assertEqual(parsed["realm_name"], "Celtic")
            self.assertEqual(parsed["game_mode"], 5)
            self.assertEqual(parsed["difficulty"], 1)
            self.assertEqual(parsed["active_wizards"][0]["name"], "Cornelius")
            self.assertEqual(parsed["script_active_char_count"], 32)
            self.assertTrue(parsed["has_active_battle"])
            self.assertEqual(parsed["current_region_id"], 1)


if __name__ == "__main__":
    unittest.main()
