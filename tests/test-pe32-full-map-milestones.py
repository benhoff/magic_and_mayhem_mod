#!/usr/bin/env python3
"""Automated regression tests for end-to-end full-map campaign milestone verification."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
TOOL_PATH = ROOT / "tools" / "verify-pe32-full-map-milestones.py"


def load_verifier():
    spec = importlib.util.spec_from_file_location("verify_pe32_full_map_milestones", TOOL_PATH)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


class TestFullMapMilestones(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.mod = load_verifier()

    def test_evaluator_detects_missing_milestones_and_mismatches(self) -> None:
        spec = self.mod.MAP_SPECS[0]
        good = {
            "outcome": "victory",
            "victory": True,
            "defeat": False,
            "victoryTick": 970,
            "defeatTick": None,
            "totalExperience": 50,
            "completedEvts": list(spec.required_evts),
            "completedEvtCount": len(spec.required_evts),
            "bossName": spec.boss_name,
            "bossSpawned": True,
            "bossFirstTick": 500,
            "bossLastTick": 815,
            "bossMinHp": 0,
            "bossDeadOrExited": True,
            "portalOpened": True,
            "portalOpenedTick": 791,
            "portalExited": True,
            "portalVfxCount": 6,
            "observedItems": [],
            "worldObjectSpawns": [],
            "worldObjectDespawns": [],
            "terrainDeltaCount": 0,
            "playerAirborneTicks": 0,
            "playerAirborne": False,
            "soundIds": [10, 11, 71, 1040, 1041],
            "soundEventCount": 20,
            "effectEventCount": 10,
        }
        res_ok = self.mod.evaluate_milestones(spec, good, good)
        self.assertTrue(res_ok["passed"], res_ok["failures"])
        self.assertTrue(res_ok["evtDiff"]["exactMatch"])

        bad_xp = dict(good, totalExperience=10)
        res_bad = self.mod.evaluate_milestones(spec, bad_xp, good)
        self.assertFalse(res_bad["passed"])
        self.assertTrue(any("XP" in f for f in res_bad["failures"]))

        bad_sfx = dict(good, soundIds=[10, 11, 71])
        res_sfx = self.mod.evaluate_milestones(spec, bad_sfx, good)
        self.assertFalse(res_sfx["passed"])
        self.assertTrue(any("SFX" in f for f in res_sfx["failures"]))

        # Verify tightened worldObject / terrain / airborne milestone checks
        greek2 = next(s for s in self.mod.MAP_SPECS if s.name == "greek2_thessaly")
        g2_good = dict(
            good,
            totalExperience=greek2.expected_xp,
            completedEvts=list(greek2.required_evts),
            completedEvtCount=len(greek2.required_evts),
            bossName=greek2.boss_name,
            observedItems=[19],
            worldObjectDespawns=[19],
            terrainDeltaCount=14,
            playerAirborneTicks=120,
            playerAirborne=True,
        )
        self.assertTrue(self.mod.evaluate_milestones(greek2, g2_good, g2_good)["passed"])
        g2_no_air = dict(g2_good, playerAirborneTicks=0, playerAirborne=False)
        res_air = self.mod.evaluate_milestones(greek2, g2_no_air, g2_good)
        self.assertFalse(res_air["passed"])
        self.assertTrue(any("airborne" in f.lower() for f in res_air["failures"]))
        g2_no_terr = dict(g2_good, terrainDeltaCount=0)
        res_terr = self.mod.evaluate_milestones(greek2, g2_no_terr, g2_good)
        self.assertFalse(res_terr["passed"])
        self.assertTrue(any("terrainDeltas" in f for f in res_terr["failures"]))
        g2_no_dsp = dict(g2_good, worldObjectDespawns=[])
        res_dsp = self.mod.evaluate_milestones(greek2, g2_no_dsp, g2_good)
        self.assertFalse(res_dsp["passed"])
        self.assertTrue(any("despawns" in f for f in res_dsp["failures"]))

        # Verify bossless fortress-escape spec (Medieval 15 Anglesey)
        m15 = next(s for s in self.mod.MAP_SPECS if s.name == "medieval15_anglesey")
        m15_good = dict(
            good,
            totalExperience=m15.expected_xp,
            completedEvts=list(m15.required_evts),
            completedEvtCount=len(m15.required_evts),
            bossName=m15.boss_name,
            bossSpawned=False,
            bossFirstTick=None,
            bossLastTick=None,
            bossMinHp=None,
            bossDeadOrExited=True,
            observedItems=[19],
            worldObjectDespawns=[19],
            terrainDeltaCount=19,
            playerAirborneTicks=162,
            playerAirborne=True,
            soundIds=[1019, 1040, 1041],
        )
        self.assertTrue(self.mod.evaluate_milestones(m15, m15_good, m15_good)["passed"])

    def test_native_full_map_milestones_all_maps(self) -> None:
        rc = self.mod.main(["native-only"])
        self.assertEqual(rc, 0, "Pure Native full-map milestone verification failed")


if __name__ == "__main__":
    unittest.main()
