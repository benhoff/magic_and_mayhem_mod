#!/usr/bin/env python3
"""Unit tests for Batch 6 <100 B Multiplayer Lockstep, NetClient Opcodes 0x1a/0x1b & AI Cast-or-MP Dispatcher verifier."""

from __future__ import annotations

import importlib.util
import struct
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = (
        Path(__file__).resolve().parents[1]
        / "tools"
        / "verify-pe32-mp-lockstep-lt100b-helpers.py"
    )
    spec = importlib.util.spec_from_file_location(
        "mnm_verify_pe32_mp_lockstep_lt100b", tool_path
    )
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


def _resolve_media_root() -> Path | None:
    repo_root = Path(__file__).resolve().parents[1]
    candidates = [
        repo_root / "working" / "game-nocd",
        Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd"),
    ]
    for c in candidates:
        if (c / "Chaos.exe").exists():
            return c
    return None


class TestPe32MpLockstepLt100bHelpers(unittest.TestCase):
    def test_packet_headers_exact_lengths(self) -> None:
        self.assertEqual(
            struct.unpack("<III", V.make_session_setup_header_0x00()),
            (0, 0x00, 0x10),
        )
        self.assertEqual(
            struct.unpack("<III", V.make_pause_header_0x1a()),
            (0, 0x1A, 0x0C),
        )
        self.assertEqual(
            struct.unpack("<III", V.make_resume_header_0x1b()),
            (0, 0x1B, 0x0C),
        )

    def test_packed_cast_offsets_and_roundtrip_parity(self) -> None:
        desc = [
            0x0000005A,  # word 0 -> +0x0c (1 B)
            0x11223344,  # word 1 -> +0x0d (2 B LE: 0x3344)
            0x00001234,  # word 2 -> +0x0f (2 B LE)
            0x00005678,  # word 3 -> +0x11 (2 B LE)
            0x00009ABC,  # word 4 -> +0x13 (2 B LE)
            0x0000DEF0,  # word 5 -> +0x15 (2 B LE)
            0x0000CAFE,  # word 6 -> +0x17 (2 B LE)
            0xFFFFFFFF,  # word 7 -> +0x19 (1 B: 0xff -> unpacks to 0xffffffff)
            0x00000007,  # word 8 -> +0x1a (1 B: 0x07)
            0xDEADBEEF,  # word 9 -> caller-owned, untouched
            0x87654321,  # word 10 -> +0x1c (4 B LE)
            0x000000A5,  # word 11 -> +0x20 (1 B)
        ]

        raw = bytearray([0xEE] * V.PACKED_CAST_TOTAL_LEN)
        V.pack_cast_command_payload(desc, raw)
        self.assertEqual(raw[0x0C], 0x5A)
        self.assertEqual(struct.unpack_from("<H", raw, 0x0D)[0], 0x3344)
        self.assertEqual(struct.unpack_from("<H", raw, 0x0F)[0], 0x1234)
        self.assertEqual(struct.unpack_from("<H", raw, 0x11)[0], 0x5678)
        self.assertEqual(struct.unpack_from("<H", raw, 0x13)[0], 0x9ABC)
        self.assertEqual(struct.unpack_from("<H", raw, 0x15)[0], 0xDEF0)
        self.assertEqual(struct.unpack_from("<H", raw, 0x17)[0], 0xCAFE)
        self.assertEqual(raw[0x19], 0xFF)
        self.assertEqual(raw[0x1A], 0x07)
        self.assertEqual(raw[0x1B], 0xEE)  # padding byte untouched by 0x00533fa0
        self.assertEqual(struct.unpack_from("<I", raw, 0x1C)[0], 0x87654321)
        self.assertEqual(raw[0x20], 0xA5)

        unpacked = [0] * 12
        unpacked[9] = 0x13572468
        V.unpack_cast_command_payload(raw, unpacked)
        self.assertEqual(unpacked[0], 0x5A)
        self.assertEqual(unpacked[1], 0x3344)
        self.assertEqual(unpacked[2], 0x1234)
        self.assertEqual(unpacked[3], 0x5678)
        self.assertEqual(unpacked[4], 0x9ABC)
        self.assertEqual(unpacked[5], 0xDEF0)
        self.assertEqual(unpacked[6], 0xCAFE)
        self.assertEqual(unpacked[7], 0xFFFFFFFF)
        self.assertEqual(unpacked[8], 0x00000007)
        self.assertEqual(unpacked[9], 0x13572468)
        self.assertEqual(unpacked[10], 0x87654321)
        self.assertEqual(unpacked[11], 0x000000A5)

        built = V.build_packed_cast_command(desc)
        self.assertEqual(len(built), 0x21)
        self.assertEqual(struct.unpack_from("<III", built, 0), (0, 0x04, 0x21))
        self.assertEqual(built[0x1B], 0x00)

    def test_dispatcher_and_control_state(self) -> None:
        self.assertFalse(V.should_enqueue_multiplayer_cast(-1))
        self.assertFalse(V.should_enqueue_multiplayer_cast(0))
        self.assertFalse(V.should_enqueue_multiplayer_cast(1))
        self.assertTrue(V.should_enqueue_multiplayer_cast(2))
        self.assertTrue(V.should_enqueue_multiplayer_cast(8))

        ctrl = V.LockstepControlModel(pending_lobby_wizard_sync=2)
        self.assertEqual(ctrl.request_pause(1), V.make_pause_header_0x1a())
        self.assertEqual(ctrl.pause_show_dialog_flag, 1)
        self.assertEqual(ctrl.request_resume(), V.make_resume_header_0x1b())
        self.assertFalse(ctrl.host_timer_armed)
        ctrl.arm_host_timer()
        self.assertTrue(ctrl.host_timer_armed)
        self.assertEqual(ctrl.decrement_pending_lobby_sync(), 1)
        self.assertEqual(ctrl.decrement_pending_lobby_sync(), 0)

    def test_negative_control_corrupted_anchor_detected(self) -> None:
        media_root = _resolve_media_root()
        if media_root is None:
            self.skipTest("Prepared Chaos.exe not available")

        orig = bytearray((media_root / "Chaos.exe").read_bytes())
        secs = V._pe_sections(bytes(orig))
        corrupt_raw = V._va_to_raw(secs, 0x00533FA0)
        orig[corrupt_raw] ^= 0xFF

        with tempfile.TemporaryDirectory() as tmpdir:
            tmp_dir = Path(tmpdir)
            (tmp_dir / "Chaos.exe").write_bytes(bytes(orig))
            report = V.verify_binary(tmp_dir)
            self.assertFalse(report["ok"])
            self.assertFalse(report["sha256_match"])
            self.assertFalse(report["anchors"]["packed_cast_cmd_pack_0x00533fa0"]["ok"])

    def test_live_installed_media_strict(self) -> None:
        media_root = _resolve_media_root()
        if media_root is None:
            self.skipTest("Prepared game-nocd installation not available")

        report = V.verify_binary(media_root)
        self.assertTrue(report["ok"], report)
        self.assertEqual(report["verified_function_count"], 9)
        self.assertEqual(report["verified_byte_count"], 339)
        self.assertEqual(report["packed_cast_payload_offset"], 0x0C)
        self.assertEqual(report["packed_cast_payload_bytes"], 21)
        self.assertEqual(report["packed_cast_total_len"], 0x21)
        self.assertEqual(
            report["header_lengths"],
            {"0x00": 0x10, "0x04": 0x21, "0x1a": 0x0C, "0x1b": 0x0C},
        )


if __name__ == "__main__":
    unittest.main()
