#!/usr/bin/env python3
"""Unit tests for static PE32 DirectPlay multiplayer and lockstep protocol verifier."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-multiplayer-lockstep.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_multiplayer_lockstep", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32MultiplayerLockstep(unittest.TestCase):
    def test_message_delay_clamp_and_latency(self) -> None:
        self.assertEqual(V.clamp_message_delay_frames(-5), 0)
        self.assertEqual(V.clamp_message_delay_frames(0), 0)
        self.assertEqual(V.clamp_message_delay_frames(3), 3)
        self.assertEqual(V.clamp_message_delay_frames(6), 6)
        self.assertEqual(V.clamp_message_delay_frames(10), 10)
        self.assertEqual(V.clamp_message_delay_frames(25), 10)

        self.assertEqual(V.lockstep_delay_ms(V.DEFAULT_LAN_DELAY_FRAMES), 150)
        self.assertEqual(V.lockstep_delay_ms(V.DEFAULT_NET_DELAY_FRAMES), 300)
        self.assertEqual(V.lockstep_delay_ms(V.DEFAULT_SERIAL_DELAY_FRAMES), 300)

    def test_prng_validation_and_playback_desync(self) -> None:
        self.assertTrue(V.prng_validation_matches(0x12345678, 0x12345678))
        self.assertFalse(V.prng_validation_matches(0x12345678, 0x12345679))

        self.assertEqual(V.playback_frame_state(9, 10), "out_of_synch")
        self.assertEqual(V.playback_frame_state(10, 10), "execute_now")
        self.assertEqual(V.playback_frame_state(11, 10), "wait_future")

    def test_wire_opcode_partition(self) -> None:
        self.assertEqual(V.classify_wire_opcode(0), "session_setup")
        self.assertEqual(V.classify_wire_opcode(1), "lockstep_frame_bundle")
        self.assertEqual(V.classify_wire_opcode(2), "session_start_client")
        self.assertEqual(V.classify_wire_opcode(3), "battle_event_prng_validation")
        self.assertEqual(V.classify_wire_opcode(4), "battle_event_order")
        self.assertEqual(V.classify_wire_opcode(14), "battle_event_order")
        self.assertEqual(V.classify_wire_opcode(15), "unused_or_reserved")
        self.assertEqual(V.classify_wire_opcode(17), "client_lobby_chat_resend")
        self.assertEqual(V.classify_wire_opcode(19), "host_resend_lobby_control")
        self.assertEqual(V.classify_wire_opcode(23), "client_session_control")
        self.assertEqual(V.classify_wire_opcode(25), "battle_event_world_control")
        self.assertEqual(V.classify_wire_opcode(27), "battle_event_world_control")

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
        corrupt_off = V.TEXT_RAW_START + (0x00539140 - V.TEXT_VA_START)
        orig[corrupt_off] ^= 0xFF
        idx_off = V.TEXT_RAW_START + (V.BATTLE_EVENT_INDEX_VA - V.TEXT_VA_START)
        orig[idx_off] ^= 0x01

        with tempfile.TemporaryDirectory() as tmpdir:
            bad_exe = Path(tmpdir) / "Chaos.exe"
            bad_exe.write_bytes(bytes(orig))
            report = V.verify_pe32_binary(bad_exe)
            self.assertFalse(report["ok"])
            self.assertFalse(report["anchors"]["prng_validation_desync_abort"]["ok"])
            self.assertGreaterEqual(len(report["errors"]), 3)

    def test_live_installed_media_strict(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").exists():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").exists():
                media_root = alt
            else:
                self.skipTest("Prepared game-nocd installation not available")

        pe_report = V.verify_pe32_binary(media_root / "Chaos.exe")
        self.assertTrue(pe_report["ok"], pe_report["errors"])
        self.assertEqual(pe_report["anchor_verified_count"], len(V.ANCHOR_SPECS))
        self.assertEqual(pe_report["host_recv_handlers"], 7)
        self.assertEqual(pe_report["client_recv_handlers"], 9)
        self.assertEqual(pe_report["battle_event_handlers"], 16)

        cfg_report = V.verify_network_config(media_root)
        self.assertTrue(cfg_report["ok"], cfg_report["errors"])


if __name__ == "__main__":
    unittest.main()
