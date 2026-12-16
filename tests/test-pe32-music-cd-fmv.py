#!/usr/bin/env python3
"""Unit tests for static PE32 Redbook CD audio, music.cfg scheduler, and FMV disc verifier."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-music-cd-fmv.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_music_cd_fmv", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32MusicCdFmv(unittest.TestCase):
    def test_music_cfg_clamping_and_quirk(self) -> None:
        self.assertEqual(V.clamp_general_track(-5), 0)
        self.assertEqual(V.clamp_general_track(0), 0)
        self.assertEqual(V.clamp_general_track(2), 2)
        self.assertEqual(V.clamp_general_track(13), 13)
        self.assertEqual(V.clamp_general_track(99), 13)

        self.assertEqual(V.clamp_battle_track_token(-1), 0)
        self.assertEqual(V.clamp_battle_track_token(0), 0)
        self.assertEqual(V.clamp_battle_track_token(11), 11)

        sample = """
; comment
[GENERAL]
mainTrack=2
realmTrack=4
battleEndTrack=25
[BATTLE_TRACKS]
Celtic=3,4,9,10
Law=-1
LongList=1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16
"""
        parsed = V.parse_music_cfg(sample)
        self.assertEqual(parsed["general"], {"mainTrack": 2, "realmTrack": 4, "battleEndTrack": 13})
        self.assertEqual(parsed["raw_battle_tracks"]["Celtic"], [3, 4, 9, 10])
        self.assertEqual(parsed["clamped_battle_tracks"]["Law"], [0])
        self.assertEqual(len(parsed["raw_battle_tracks"]["LongList"]), 14)

    def test_cd_volume_16level_scaling_and_fade_delay(self) -> None:
        self.assertEqual(V.cd_volume_to_mixer_raw(-3), (0, False))
        self.assertEqual(V.cd_volume_to_mixer_raw(0), (0, False))
        for level in range(1, 16):
            raw, enabled = V.cd_volume_to_mixer_raw(level)
            self.assertTrue(enabled)
            self.assertEqual(raw, level * 0x1111)
            self.assertEqual(V.mixer_raw_to_cd_volume(raw), level)
        self.assertEqual(V.cd_volume_to_mixer_raw(25), (0xFFFF, True))
        self.assertEqual(V.mixer_raw_to_cd_volume(0xFFFF), 15)
        self.assertEqual(V.mixer_raw_to_cd_volume(0), 0)

        # Fade step delay: (1000 // V_init) // 2 -> 33 ms at V=15 (~495 ms total), 50 ms at V=10
        self.assertEqual(V.cd_fade_step_delay_ms(15), 33)
        self.assertEqual(V.cd_fade_step_delay_ms(10), 50)
        self.assertEqual(V.cd_fade_step_delay_ms(0), 0)

    def test_playlist_advance_loop_and_single_track_last_fallback(self) -> None:
        self.assertEqual(V.cd_playlist_next_index([3, 4, 9], 0, loop=False), 1)
        self.assertEqual(V.cd_playlist_next_index([3, 4, 9], 1, loop=False), 2)
        self.assertEqual(V.cd_playlist_next_index([3, 4, 9], 2, loop=False), -3)
        self.assertEqual(V.cd_playlist_next_index([3, 4, 9], 2, loop=True), 0)
        # Non-positive next track triggers end-of-playlist wrap/stop
        self.assertEqual(V.cd_playlist_next_index([3, 0, 9], 0, loop=True), 0)

        self.assertEqual(V.cd_play_single_track_flags(4, 13), (V.MCI_PLAY_FROM_TO_NOTIFY, 4, 5))
        self.assertEqual(V.cd_play_single_track_flags(13, 13), (V.MCI_PLAY_FROM_NOTIFY, 13, 0))

    def test_battle_region_selector_and_fmv_sizes(self) -> None:
        self.assertEqual(V.select_battle_music_region_key("Celtic", "Greek\\arena.map"), "Celtic")
        self.assertEqual(
            V.select_battle_music_region_key("Multiplayer", "Medieval\\castle01.map"),
            "Medieval",
        )
        self.assertEqual(V.select_battle_music_region_key("Multiplayer", "Law"), "Law")

        self.assertEqual(V.expected_fmv_byte_size("Intro0.avi", 0), 0x02411400)
        self.assertEqual(V.expected_fmv_byte_size("Intro1.avi", 0), 0x01423A00)
        self.assertEqual(V.expected_fmv_byte_size("Medieval.avi", 0), 0x00D88200)
        self.assertEqual(V.expected_fmv_byte_size("Greek.avi", 0), 0x00546E00)
        self.assertIsNone(V.expected_fmv_byte_size("Greek.avi", 6))

    def test_negative_control_rejects_corrupted_binary(self) -> None:
        with tempfile.TemporaryDirectory() as tmpdir:
            fake = Path(tmpdir) / "Chaos.exe"
            fake.write_bytes(b"\x00" * 0x200000)
            res = V.verify_pe32_binary(fake)
            self.assertFalse(res["ok"])
            self.assertEqual(res["anchor_verified_count"], 0)
            self.assertGreaterEqual(len(res["errors"]), len(V.ANCHOR_SPECS))

    def test_live_installed_media_all_21_anchors_and_fmv_pass(self) -> None:
        repo_root = Path(__file__).resolve().parents[1]
        media_root = repo_root / "working" / "game-nocd"
        if not (media_root / "Chaos.exe").is_file():
            alt = Path("/home/hoff/swdev/magic_and_mayhem_mod/working/game-nocd")
            if (alt / "Chaos.exe").is_file():
                media_root = alt
            else:
                self.skipTest("Prepared working/game-nocd installation not available")

        report = V.run_verification(media_root)
        self.assertTrue(report["ok"], report["errors"])
        self.assertEqual(report["pe32"]["anchor_verified_count"], 21)
        self.assertEqual(report["pe32"]["max_tracks_plus_one"], 14)


if __name__ == "__main__":
    unittest.main()
