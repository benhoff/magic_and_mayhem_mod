#!/usr/bin/env python3
"""Unit and live-media verification tests for static PE32 spell effect families."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
TOOL_PATH = REPO_ROOT / "tools" / "verify-pe32-spell-effects.py"


def _load_tool():
    spec = importlib.util.spec_from_file_location("mnm_verify_pe32_spell_effects", TOOL_PATH)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {TOOL_PATH}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


MOD = _load_tool()


class StaticPe32SpellEffectFamilyTests(unittest.TestCase):
    def test_unsummon_proportional_hp_mana_refund(self) -> None:
        # Full HP Dragon (40 mana) refunds full 40 << 8 fp8 mana.
        self.assertEqual(MOD.unsummon_mana_refund_fp8(40, 540, 540), 40 << 8)
        # Half HP creature refunds half mana.
        self.assertEqual(MOD.unsummon_mana_refund_fp8(40, 270, 540), 20 << 8)
        # Illusion Dragon uses SPELL_86 (12 mana), NOT Dragon's 40 mana!
        self.assertEqual(MOD.unsummon_mana_refund_fp8(40, 540, 540, is_illusion=True), 12 << 8)
        self.assertEqual(MOD.unsummon_mana_refund_fp8(40, 270, 540, is_illusion=True), 6 << 8)
        # Dead creature refunds 0.
        self.assertEqual(MOD.unsummon_mana_refund_fp8(40, 0, 540), 0)

    def test_storm_lightning_and_cure_heal(self) -> None:
        self.assertTrue(MOD.storm_lightning_strikes(0, 7))
        self.assertTrue(MOD.storm_lightning_strikes(6, 7))
        self.assertFalse(MOD.storm_lightning_strikes(7, 7))

        self.assertEqual(MOD.cure_heal_hp(50, 200, 100), 150)
        self.assertEqual(MOD.cure_heal_hp(150, 200, 100), 200)
        self.assertEqual(MOD.cure_heal_hp(0, 200, 100), 0)

    def test_negative_control_detects_corrupted_dispatch_and_anchor(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            fake = Path(tmp) / "Chaos.exe"
            buf = bytearray(MOD.TEXT_RAW_START + MOD.TEXT_RAW_SIZE)
            for _, va, hex_bytes in MOD.ANCHOR_SPECS:
                raw = MOD.TEXT_RAW_START + (va - MOD.TEXT_VA_START)
                b = bytes.fromhex(hex_bytes)
                buf[raw : raw + len(b)] = b
            buf[MOD.TEXT_RAW_START + (0x0048C589 - MOD.TEXT_VA_START)] ^= 0xFF
            fake.write_bytes(buf)

            res = MOD.verify_pe32_binary(fake)
            self.assertFalse(res["ok"])
            self.assertFalse(res["anchors"]["unsummon_hp_ratio_refund"]["ok"])
            self.assertTrue(any("dispatch jump table mismatches" in e for e in res["errors"]))

    def test_live_installed_game_nocd_verification(self) -> None:
        candidates = [
            REPO_ROOT / "working/game-nocd",
            REPO_ROOT.parent.parent / "game-nocd",
            REPO_ROOT.parent.parent.parent / "working/game-nocd",
        ]
        media = next((p for p in candidates if (p / "Chaos.exe").is_file()), None)
        if media is None:
            self.skipTest("working/game-nocd/Chaos.exe not present in this checkout")

        report = MOD.run_verification(media)
        self.assertTrue(
            report["ok"],
            f"live spell effects verification failed: {report['binary']['errors'] + report['configs']['errors']}",
        )
        self.assertEqual(
            report["binary"]["dispatch_verified_count"],
            report["binary"]["dispatch_expected_count"],
        )
        self.assertEqual(report["binary"]["unique_handler_count"], 41)


if __name__ == "__main__":
    unittest.main()
