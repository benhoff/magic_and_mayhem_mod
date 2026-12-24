#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-milestone-sav.py (catalog, rebasing, semantic assertions)."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[1]


def _load_mod():
    path = REPO / "tools" / "verify-pe32-milestone-sav.py"
    spec = importlib.util.spec_from_file_location("verify_pe32_milestone_sav", path)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = mod
    spec.loader.exec_module(mod)
    return mod


def test_tier_catalog():
    m = _load_mod()
    t1 = m.resolve_region_specs("1", None)
    t2 = m.resolve_region_specs("2", None)
    all_r = m.resolve_region_specs("all", None)
    assert len(t1) == 4, f"expected 4 Tier 1 regions, got {len(t1)}"
    assert len(t2) == 9, f"expected 9 Tier 2 regions, got {len(t2)}"
    assert len(all_r) == 13, f"expected 13 combined regions, got {len(all_r)}"
    assert {(r.realm, r.region_id) for r in t1} == {
        ("Greek", 12),
        ("Medieval", 15),
        ("Medieval", 16),
        ("Celtic", 8),
    }
    custom = m.resolve_region_specs("all", "Greek:12,Medieval:14")
    assert [(r.realm, r.region_id) for r in custom] == [("Greek", 12), ("Medieval", 14)]


def test_command_script_and_rebasing():
    m = _load_mod()
    spec = m.resolve_region_specs("1", "Greek:12")[0]
    script, sched = m.build_wine_command_script(
        spec,
        player_cell=(10, 12, 4),
        map_dims=[64, 64, 16],
        milestone_ticks=[25, 240],
        quiet_wait=30,
        window_ticks=120,
        profile="walk",
    )
    assert "reseed 1 212" in script
    assert "save 25 0 30" in script
    assert "save 240 1 30" in script
    assert len(sched) == 2

    # Suppose MnmOracle waited 6 ticks (actual save tick = 31)
    rebased = m.rebase_window_commands(sched[0]["commands"], actual_save_tick=31, window_ticks=120)
    # First action absTick = 25 + 32 + 12 = 69 -> rel_tick = 38
    assert "move 38 0 12 12 4" in rebased
    assert "stop 116 0" in rebased

    # Active encounter profile emits live -1/-2 summon, buff, move-toward-hostile, and combat casts
    active_script, active_sched = m.build_wine_command_script(
        spec,
        player_cell=(10, 12, 4),
        map_dims=[64, 64, 16],
        milestone_ticks=[25, 220],
        quiet_wait=30,
        window_ticks=120,
        profile="active",
        nearest_hostile_cell=(20, 12, 4),
        nearest_pop_cell=(10, 18, 4),
    )
    assert "cast 65 1 0 -1 -1 -1 -1 -1 1 0" in active_script
    assert "cast 79 74 0 0 -1 -1 -1 -1 -1 -1" in active_script
    assert "move 95 0 14 12 4" in active_script
    assert "cast 119 71 0 -2 -1 -1 -1 -1 -1 -1" in active_script
    assert len(active_sched[0]["commands"]) == 6


def test_semantic_assertions_pass_and_fail():
    m = _load_mod()
    wine_trace = {
        "simSnapshots": [
            {
                "tick": 30,
                "livingCount": 6,
                "creatures": [
                    {"slot": 0, "species": 0, "owner": 0, "isWizard": True, "hp": 100, "manaFp8": 50 * 256, "maxMana": 100, "cell": [10, 10, 2]},
                    {"slot": 1, "species": 3, "owner": 1, "isWizard": False, "hp": 30, "manaFp8": 0, "maxMana": 0, "cell": [12, 10, 2]},
                ],
            },
            {
                "tick": 150,
                "livingCount": 5,
                "creatures": [
                    {"slot": 0, "species": 0, "owner": 0, "isWizard": True, "hp": 92, "manaFp8": 70 * 256, "maxMana": 100, "cell": [14, 11, 2]},
                ],
            },
        ],
        "evtTransitions": [
            {"tick": 1, "index": 1, "eventType": 3, "state": 2},
            {"tick": 65, "index": 7, "eventType": 2, "state": 2},
            {"tick": 110, "index": 12, "eventType": 4, "state": 2},
        ],
    }
    wine_win = m.extract_wine_window_summary(wine_trace, 30, 150)
    assert wine_win["playerHpDelta"] == -8
    assert len(wine_win["deaths"]) == 1
    assert wine_win["windowPortals"] == [12]

    native_good = {
        "ticksRequested": 120,
        "ticksCompleted": 120,
        "savImport": {
            "restoredWizards": 1,
            "restoredCreatures": 5,
            "skippedUnplacedCreatures": 0,
            "savLivingCount": 6,
            "savWizardCount": 1,
        },
        "startState": {"playerActive": True, "playerHp": 100, "playerMaxHp": 100, "playerManaFp8": 50 * 256, "playerMaxMana": 100},
        "endState": {"playerActive": True, "playerHp": 88, "playerMaxHp": 100, "playerManaFp8": 74 * 256, "playerMaxMana": 100},
        "deltas": {"playerHpDelta": -12, "playerManaFp8Delta": 24 * 256, "experienceDelta": 20, "doorsOpenedDelta": 1},
        "healthChecks": {"softLocked": False, "stepError": "", "outcome": "inProgress", "defeatReason": ""},
        "deaths": [{"tick": 80, "slot": 4, "species": 3, "owner": 1, "isWizard": False}],
        "pickups": {"newItems": [99], "newIngredients": [2]},
        "portals": [{"eventId": 12, "open": True}],
        "dialogues": [{"eventId": 7}],
        "evtTransitions": [{"tick": 40, "index": 7}, {"tick": 90, "index": 12}],
    }
    ev_good = m.evaluate_semantic_assertions(wine_win, native_good)
    assert ev_good["ok"], f"expected PASS, got {ev_good}"
    assert ev_good["warnCount"] == 0

    # Missing portal + unplaced creature + soft-lock must FAIL
    native_bad = dict(native_good)
    native_bad["savImport"] = dict(native_good["savImport"], skippedUnplacedCreatures=2)
    native_bad["portals"] = []
    native_bad["healthChecks"] = {"softLocked": True, "stepError": "frozen", "outcome": "inProgress", "defeatReason": ""}
    ev_bad = m.evaluate_semantic_assertions(wine_win, native_bad)
    assert not ev_bad["ok"]
    assert ev_bad["failCount"] == 3

    # Standalone (organic .sav without Wine trace) should PASS cleanly
    ev_organic = m.evaluate_semantic_assertions(None, native_good)
    assert ev_organic["ok"]


def main() -> int:
    test_tier_catalog()
    test_command_script_and_rebasing()
    test_semantic_assertions_pass_and_fail()
    print("test-verify-pe32-milestone-sav.py: ALL PASS (3/3)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
