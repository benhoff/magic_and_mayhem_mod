#!/usr/bin/env python3
"""Unit tests for static PE32 sound-ID dispatch, 3D attenuation/pan math, and verifier."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path


def _load_verifier():
    tool_path = Path(__file__).resolve().parents[1] / "tools" / "verify-pe32-sound-dispatch.py"
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_sound_dispatch", tool_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {tool_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


V = _load_verifier()


class TestPe32SoundDispatch(unittest.TestCase):
    def test_distance_linear_db_attenuation(self) -> None:
        self.assertEqual(V.sound_3d_distance_volume_mb(0, 20), 0)
        self.assertEqual(V.sound_3d_distance_volume_mb(10, 20), -2500)
        self.assertEqual(V.sound_3d_distance_volume_mb(20, 20), -5000)
        self.assertEqual(V.sound_3d_distance_volume_mb(21, 20), -5000)

    def test_fow_muffling_formula(self) -> None:
        # Visible tile (fow >= threshold): unchanged
        self.assertEqual(V.sound_3d_apply_fow_muffling_mb(-1000, 0, -10), -1000)
        self.assertEqual(V.sound_3d_apply_fow_muffling_mb(-1000, -10, -10), -1000)
        # Fully unexplored tile (fow == -127): ratio == 1.0 -> -5000 mB silence
        self.assertEqual(V.sound_3d_apply_fow_muffling_mb(0, -127, -27), -5000)
        # Halfway muffled: ratio == 0.5 -> (0.5 * 5000) - 5000 == -2500 mB
        self.assertEqual(V.sound_3d_apply_fow_muffling_mb(0, -77, -27), -2500)

    def test_isometric_rotation_and_pan_clamp_3333(self) -> None:
        self.assertEqual(V.sound_3d_isometric_screen_dx(10, 2, 0), 4)
        self.assertEqual(V.sound_3d_isometric_screen_dx(10, 2, 1), 6)
        self.assertEqual(V.sound_3d_isometric_screen_dx(10, 2, 2), -4)
        self.assertEqual(V.sound_3d_isometric_screen_dx(10, 2, 3), -6)

        self.assertEqual(V.sound_3d_stereo_pan_mb(0, 10), 0)
        self.assertEqual(V.sound_3d_stereo_pan_mb(5, 10), 1666)
        self.assertEqual(V.sound_3d_stereo_pan_mb(-5, 10), -1666)
        self.assertEqual(V.sound_3d_stereo_pan_mb(10, 10), 3333)
        self.assertEqual(V.sound_3d_stereo_pan_mb(-10, 10), -3333)
        self.assertEqual(V.sound_3d_stereo_pan_mb(999, 10), 3333)

    def test_randomised_group_expansion_and_fallback_410(self) -> None:
        wavs = {410, 740, 741, 742, 701}
        groups = {749: [740, 741, 742]}
        self.assertEqual(V.resolve_sound_id_with_fallback(701, wavs, groups), 701)
        self.assertEqual(V.resolve_sound_id_with_fallback(749, wavs, groups, prng_val=0), 740)
        self.assertEqual(V.resolve_sound_id_with_fallback(749, wavs, groups, prng_val=1), 741)
        self.assertEqual(V.resolve_sound_id_with_fallback(749, wavs, groups, prng_val=2), 742)
        # Missing ID 1024 -> deterministic fallback to 410 ('Generic impact')
        self.assertEqual(V.resolve_sound_id_with_fallback(1024, wavs, groups), 410)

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
        corrupt_off = V.TEXT_RAW_START + (0x005718F1 - V.TEXT_VA_START)
        orig[corrupt_off] ^= 0xFF
        idx_off = V.TEXT_RAW_START + (V.SPELL_SOUND_INDEX_VA - V.TEXT_VA_START)
        orig[idx_off] ^= 0x01

        with tempfile.TemporaryDirectory() as tmpdir:
            bad_exe = Path(tmpdir) / "Chaos.exe"
            bad_exe.write_bytes(bytes(orig))
            report = V.verify_pe32_binary(bad_exe)
            self.assertFalse(report["ok"])
            self.assertFalse(report["anchors"]["sound_3d_pan_clamp_3333"]["ok"])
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
        self.assertEqual(pe_report["spell_cast_sound_count"], 15)
        self.assertEqual(pe_report["spell_cast_mapped_spells"], 66)

        ini_report = V.verify_sounds_ini_parity(media_root, pe_report)
        self.assertTrue(ini_report["ok"], ini_report["errors"])
        self.assertEqual(ini_report["wav_id_count"], 412)
        self.assertEqual(ini_report["randomised_group_count"], 69)
        self.assertEqual(ini_report["known_missing_pe32_ids"], [1024])


if __name__ == "__main__":
    unittest.main()
