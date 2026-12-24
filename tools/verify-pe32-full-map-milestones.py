#!/usr/bin/env python3
"""End-to-end full-map milestone differential verifier: live PE32 Chaos.exe vs Pure Native.

Plays 3 representative full campaign maps all the way to Victory using identical
deterministic NetClient / ScriptManager command scripts and compares milestones
(not tick-by-tick RNG trajectories):
  1. celtic1_forest_of_pain  — Celtic 1 (Difficulty 1): trap, Redcaps, Camulos boss death,
                               Death Portal EVENT_16, +10/+40 = 50 XP, portal exit -> Victory.
  2. celtic9_tutorial_island — Celtic 9 (Difficulty 1): TutorialCommand / InterfaceCommand
                               progression, Mana Sprite (19) & Bottle (4) pickups, Skeleton One,
                               Redcap One, Tutus Magus boss death, Portal EVENT_89 -> Victory.
  3. medieval6_broceliande   — Medieval 6 (Difficulty 0): bridge destruction EVENT_73,
                               rival wizards Esclados & Mange + ally Ariadne, Esclados
                               boss death (EVENT_68 +50 XP) + Death Portal EVENT_67,
                               fixed Tower Door trigger EVENT_38..42 (COLLAPSE MF57 Tower
                               Door, Sound 1046), Portal exit (SFX 1040/1041) -> Victory.

Usage:
  python3 -B tools/verify-pe32-full-map-milestones.py native-only [--map NAME] [--out report.json]
  python3 -B tools/verify-pe32-full-map-milestones.py diff --wine-dir DIR [--map NAME] [--out report.json]
  python3 -B tools/verify-pe32-full-map-milestones.py run --wine-dir DIR [--map NAME] [--force-wine] [--out report.json]
"""

from __future__ import annotations

import argparse
import dataclasses
import json
import sys
from pathlib import Path
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pe32_oracle_v4 as oracle_v4


@dataclasses.dataclass(frozen=True)
class FullMapMilestoneSpec:
    name: str
    title: str
    realm: str
    region_id: int
    difficulty: int
    seed: int
    max_ticks: int
    wine_timeout_s: int
    respect_tutorial_dialogue: bool
    wine_filename: str
    command_script: str
    required_evts: tuple[int, ...]
    expected_xp: int
    expected_portal_event_id: int
    boss_pe32_owner: int
    boss_name: str
    expected_items: tuple[int, ...]
    required_sfx: tuple[int, ...]
    required_portal_effect_types: tuple[int, ...] = (62, 65, 78)


CELTIC1_COMMANDS = """\
reseed 1 18
move 5 0 31 52 5
move 260 0 42 30 5
cast_owner 610 71 0 1
cast_owner 645 71 0 1
cast_owner 680 71 0 1
cast_owner 715 71 0 1
cast_owner 750 71 0 1
cast_owner 785 71 0 1
cast_owner 820 71 0 1
move_owner 845 0 1
cast_owner 860 71 0 1
cast_owner 895 71 0 1
cast_owner 930 71 0 1
cast_owner 965 71 0 1
move_portal 865 0
move_portal 925 0
move_portal 985 0
move_portal 1045 0
move_portal 1105 0
"""

CELTIC9_COMMANDS = """\
reseed 1 18
iface_evt 2 1 14 -1
iface_evt 3 2 14 -1
iface_evt 5 3 -1 14
iface_evt 6 4 -1 14
iface_evt 10 7 -1 14
iface_evt 13 4 -1 -1
iface_evt 14 4 -1 -1
iface_evt 50 1 71 -1
iface_evt 69 2 14 -1
iface_evt 77 8 -1 -1
iface_evt 83 9 -1 -1
cast 30 14 0 -1 18 64 6 20 60 6
move 145 0 10 25 7
move_item 820 0 19
move 1140 0 56 18 9
cast_owner 1470 71 0 1
cast_owner 1505 71 0 1
cast_owner 1540 71 0 1
cast_owner 1575 71 0 1
cast_owner 1610 71 0 1
cast_owner 1645 71 0 1
cast_owner 1680 71 0 1
cast_owner 1715 71 0 1
cast_owner 1750 71 0 1
cast_owner 1785 71 0 1
cast_owner 1820 71 0 1
cast_owner 1855 71 0 1
move 1895 0 69 33 6
move 2035 0 60 57 7
move_item 2420 0 4
move_item 2500 0 4
use_item 2610 0 0
move 2625 0 56 57 7
cast_owner 2660 71 0 1
cast_owner 2695 71 0 1
cast_owner 2730 71 0 1
cast_owner 2765 71 0 1
cast_owner 2800 71 0 1
cast_owner 2835 71 0 1
move_owner 2855 0 1
cast_owner 2880 71 0 1
cast_owner 2915 71 0 1
move_portal 2780 0
move_portal 2860 0
move_portal 2940 0
move_portal 3020 0
move_portal 3100 0
"""


def _build_medieval6_commands() -> str:
    lines = [
        "reseed 1 18",
        "move_owner 10 0 2",
        "move_owner 140 0 2",
        "move_owner 270 0 2",
        "cast_owner 350 74 0 1",
    ]
    t = 370
    # IronSkin (74) + Cure (41) + 22x Lightning (72, zero splash self-damage!) with 5-tile
    # standoff move_owner kills Esclados by ~t=493 (Wine) / ~t=529 (Native) while keeping
    # Cornelius ~190+ HP, then walks cleanly to MF57 Door Trigger [11, 8, 7] (E38..42, SFX 1046)
    # with generous headroom before entering Esclados's Death Portal (E67, SFX 1040/1041).
    for i in range(22):
        if i == 14:
            lines.append(f"cast_owner {t} 41 0 1")
            t += 14
        if i % 8 == 0:
            lines.append(f"move_owner {t} 0 2")
            t += 10
        lines.append(f"cast_owner {t} 72 0 2")
        t += 12
    lines.extend([
        f"move {t+16} 0 11 24 7",
        f"move {t+200} 0 11 8 7",
        f"move {t+460} 0 11 8 7",
        f"move {t+720} 0 11 8 7",
        f"move {t+960} 0 11 8 7",
        f"cast_owner {t+1100} 41 0 1",
        f"move_portal {t+1130} 0",
        f"move_portal {t+1290} 0",
        f"move_portal {t+1450} 0",
        f"move_portal {t+1610} 0",
        f"move_portal {t+1770} 0",
        f"move_portal {t+1930} 0",
    ])
    return "\n".join(lines) + "\n"


MAP_SPECS: tuple[FullMapMilestoneSpec, ...] = (
    FullMapMilestoneSpec(
        name="celtic1_forest_of_pain",
        title="Celtic 1 — The Forest of Pain (Camulos + Death Portal)",
        realm="Celtic",
        region_id=1,
        difficulty=1,
        seed=18,
        max_ticks=1300,
        wine_timeout_s=240,
        respect_tutorial_dialogue=False,
        wine_filename="celtic1_wine.json",
        command_script=CELTIC1_COMMANDS,
        required_evts=(1, 2, 3, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 20, 21),
        expected_xp=50,
        expected_portal_event_id=16,
        boss_pe32_owner=1,
        boss_name="Camulos",
        expected_items=(),
        required_sfx=(1040, 1041),
    ),
    FullMapMilestoneSpec(
        name="celtic9_tutorial_island",
        title="Celtic 9 — Tutorial Island (TutorialCommands + Artefacts + Tutus Magus)",
        realm="Celtic",
        region_id=9,
        difficulty=1,
        seed=18,
        max_ticks=3250,
        wine_timeout_s=450,
        respect_tutorial_dialogue=True,
        wine_filename="celtic9_wine.json",
        command_script=CELTIC9_COMMANDS,
        required_evts=(1, 2, 3, 4, 6, 10, 29, 40, 50, 54, 69, 71, 77, 82, 83, 85, 87, 89),
        expected_xp=0,
        expected_portal_event_id=89,
        boss_pe32_owner=1,
        boss_name="Tutus_Magus",
        expected_items=(4, 19),
        required_sfx=(1040, 1041),
    ),
    FullMapMilestoneSpec(
        name="medieval6_broceliande",
        title="Medieval 6 — Broceliande (Tower Door + Esclados + Mange + Death Portal)",
        realm="Medieval",
        region_id=6,
        difficulty=0,
        seed=18,
        max_ticks=2650,
        wine_timeout_s=720,
        respect_tutorial_dialogue=False,
        wine_filename="medieval6_wine.json",
        command_script=_build_medieval6_commands(),
        required_evts=(
            1, 2, 3, 12, 14, 15, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26,
            39, 40, 41, 42, 67, 68, 69, 71, 73,
        ),
        expected_xp=50,
        expected_portal_event_id=67,
        boss_pe32_owner=2,
        boss_name="Esclados",
        expected_items=(),
        required_sfx=(1046, 1040, 1041),
    ),
)


def extract_milestones(trace: dict[str, Any], spec: FullMapMilestoneSpec, *, is_wine: bool) -> dict[str, Any]:
    """Extract normalized campaign milestones from a Wine or Native oracle trace."""
    completed_evts = sorted({
        int(e["index"])
        for e in trace.get("evtTransitions", [])
        if int(e.get("state", 0)) == 2
    })

    # Boss wizard tracking (spawned, min HP, died/exited)
    boss_first_tick: int | None = None
    boss_last_tick: int | None = None
    boss_min_hp: int | None = None
    boss_exited = False
    for snap in trace.get("simSnapshots", []):
        t = int(snap.get("tick", 0))
        if is_wine:
            wiz_list = snap.get("wizards", [])
            owner_key = "owner"
        else:
            wiz_list = [c for c in snap.get("creatures", []) if c.get("isWizard")]
            owner_key = "pe32Owner"
        for w in wiz_list:
            if int(w.get(owner_key, -1)) != spec.boss_pe32_owner:
                continue
            hp = int(w.get("hp", 0))
            if boss_first_tick is None:
                boss_first_tick = t
            boss_last_tick = t
            boss_min_hp = hp if boss_min_hp is None else min(boss_min_hp, hp)
            if int(w.get("statusMask", 0)) & 2048:
                boss_exited = True

    boss_dead_or_exited = (
        boss_first_tick is not None
        and (
            (boss_min_hp is not None and boss_min_hp <= 0)
            or boss_exited
            or (
                trace.get("victoryTick") is not None
                and boss_last_tick is not None
                and boss_last_tick < int(trace["victoryTick"])
            )
        )
    )

    # Portal spawn & exit
    if is_wine:
        portal_effs = [
            e for e in trace.get("effects", [])
            if int(e.get("effectType", -1)) in spec.required_portal_effect_types
        ]
        portal_rings = [
            e for e in trace.get("effects", [])
            if int(e.get("effectType", -1)) == 63
        ]
        portal_opened = (
            len(portal_effs) > 0
            or spec.expected_portal_event_id in completed_evts
            or any(int(m.get("portalCount", 0)) > 0 for m in trace.get("missionMilestones", []))
        )
        portal_opened_tick = (
            min((int(e["tick"]) for e in portal_effs), default=None)
            or next(
                (int(e["tick"]) for e in trace.get("evtTransitions", [])
                 if int(e["index"]) == spec.expected_portal_event_id and int(e["state"]) == 2),
                None,
            )
        )
        portal_exited = bool(trace.get("victory"))
        portal_vfx_count = len(portal_effs) + len(portal_rings)
    else:
        portals = trace.get("portals", [])
        portal_opened = len(portals) > 0 or spec.expected_portal_event_id in completed_evts
        portal_opened_tick = min((int(p["openedTick"]) for p in portals), default=None)
        portal_exited = any(
            bool(p.get("entryStarted")) and str(p.get("exitCharacter", "")).lower() == "cornelius"
            for p in portals
        ) or bool(trace.get("victory"))
        portal_vfx_count = len(portals)

    # Observed inventory items / ExperienceList ItemGained
    if is_wine:
        items_observed = sorted({
            int(it.get("itemId", it.get("objectId", -1)))
            for it in trace.get("playerItems", [])
            if int(it.get("itemId", it.get("objectId", -1))) >= 0
        })
    else:
        items_observed = sorted({
            int(x) for x in trace.get("observedPlayerItems", []) if int(x) >= 0
        })

    # Sounds
    sound_ids = sorted({
        int(s["id"])
        for s in trace.get("sounds", [])
        if "id" in s and int(s["id"]) >= 0
    })

    return {
        "outcome": str(trace.get("outcome", "unknown")),
        "victory": bool(trace.get("victory", False)),
        "defeat": bool(trace.get("defeat", False)),
        "victoryTick": trace.get("victoryTick"),
        "defeatTick": trace.get("defeatTick"),
        "totalExperience": int(trace.get("totalExperience", 0)),
        "completedEvts": completed_evts,
        "completedEvtCount": len(completed_evts),
        "bossName": spec.boss_name,
        "bossSpawned": boss_first_tick is not None,
        "bossFirstTick": boss_first_tick,
        "bossLastTick": boss_last_tick,
        "bossMinHp": boss_min_hp,
        "bossDeadOrExited": boss_dead_or_exited,
        "portalOpened": portal_opened,
        "portalOpenedTick": portal_opened_tick,
        "portalExited": portal_exited,
        "portalVfxCount": portal_vfx_count,
        "observedItems": items_observed,
        "soundIds": sound_ids,
        "soundEventCount": len(trace.get("sounds", [])),
        "effectEventCount": len(trace.get("effects", [])),
    }


def evaluate_milestones(
    spec: FullMapMilestoneSpec,
    native_m: dict[str, Any],
    wine_m: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Compare Native milestones against spec expectations and (when supplied) live Wine Chaos.exe."""
    failures: list[str] = []
    warnings: list[str] = []

    def check_side(label: str, m: dict[str, Any]) -> None:
        if m["outcome"] != "victory" or not m["victory"]:
            failures.append(f"{label}: expected outcome=victory, got {m['outcome']} (dTick={m['defeatTick']})")
        if m["totalExperience"] != spec.expected_xp:
            failures.append(f"{label}: expected XP={spec.expected_xp}, got {m['totalExperience']}")
        missing_req = sorted(set(spec.required_evts) - set(m["completedEvts"]))
        if missing_req:
            failures.append(f"{label}: missing required EVTs {missing_req}")
        if not m["bossDeadOrExited"]:
            failures.append(
                f"{label}: boss {spec.boss_name} did not die/exit "
                f"(spawned={m['bossSpawned']}, minHp={m['bossMinHp']}, lastTick={m['bossLastTick']})"
            )
        if not m["portalOpened"]:
            failures.append(f"{label}: portal EVENT_{spec.expected_portal_event_id} did not open")
        if not m["portalExited"]:
            failures.append(f"{label}: Cornelius did not exit through portal")
        missing_items = sorted(set(spec.expected_items) - set(m["observedItems"]))
        if missing_items:
            failures.append(f"{label}: missing expected items {missing_items} (observed={m['observedItems']})")
        missing_sfx = sorted(set(spec.required_sfx) - set(m["soundIds"]))
        if missing_sfx:
            failures.append(f"{label}: missing required SFX IDs {missing_sfx}")

    check_side("native", native_m)

    evt_diff: dict[str, Any] | None = None
    if wine_m is not None:
        check_side("wine", wine_m)
        if native_m["outcome"] != wine_m["outcome"]:
            failures.append(f"outcome mismatch: wine={wine_m['outcome']} native={native_m['outcome']}")
        if native_m["totalExperience"] != wine_m["totalExperience"]:
            failures.append(
                f"XP mismatch: wine={wine_m['totalExperience']} native={native_m['totalExperience']}"
            )
        w_ev = set(wine_m["completedEvts"])
        n_ev = set(native_m["completedEvts"])
        only_wine = sorted(w_ev - n_ev)
        only_native = sorted(n_ev - w_ev)
        req_only_wine = sorted((w_ev - n_ev) & set(spec.required_evts))
        req_only_native = sorted((n_ev - w_ev) & set(spec.required_evts))
        evt_diff = {
            "exactMatch": (only_wine == [] and only_native == []),
            "onlyWine": only_wine,
            "onlyNative": only_native,
            "requiredOnlyWine": req_only_wine,
            "requiredOnlyNative": req_only_native,
        }
        if only_wine or only_native:
            warnings.append(
                f"non-required EVT set delta: onlyWine={only_wine}, onlyNative={only_native}"
            )
        if sorted(set(native_m["observedItems"]) & set(spec.expected_items)) != sorted(
            set(wine_m["observedItems"]) & set(spec.expected_items)
        ):
            failures.append(
                f"item milestone mismatch: wine={wine_m['observedItems']} native={native_m['observedItems']}"
            )
        w_req_sfx = sorted(set(wine_m["soundIds"]) & set(spec.required_sfx))
        n_req_sfx = sorted(set(native_m["soundIds"]) & set(spec.required_sfx))
        if w_req_sfx != n_req_sfx:
            failures.append(f"key SFX mismatch: wine={w_req_sfx} native={n_req_sfx}")

    return {
        "map": spec.name,
        "title": spec.title,
        "realm": spec.realm,
        "regionId": spec.region_id,
        "difficulty": spec.difficulty,
        "passed": len(failures) == 0,
        "failures": failures,
        "warnings": warnings,
        "evtDiff": evt_diff,
        "native": native_m,
        "wine": wine_m,
    }


def print_summary(results: list[dict[str, Any]]) -> None:
    for r in results:
        status = "PASS" if r["passed"] else "FAIL"
        print(f"\n=== [{status}] {r['title']} ===")
        n = r["native"]
        w = r["wine"]
        if w is not None:
            print(
                f"  Outcome:  Wine={w['outcome']} (vTick={w['victoryTick']}) | "
                f"Native={n['outcome']} (vTick={n['victoryTick']})"
            )
            print(f"  XP:       Wine={w['totalExperience']} | Native={n['totalExperience']}")
            print(
                f"  Boss:     {n['bossName']} Wine(dead/exit={w['bossDeadOrExited']}, minHp={w['bossMinHp']}) | "
                f"Native(dead/exit={n['bossDeadOrExited']}, minHp={n['bossMinHp']})"
            )
            print(
                f"  Portal:   Wine(open={w['portalOpened']}@{w['portalOpenedTick']}, exit={w['portalExited']}) | "
                f"Native(open={n['portalOpened']}@{n['portalOpenedTick']}, exit={n['portalExited']})"
            )
            print(f"  Items:    Wine={w['observedItems']} | Native={n['observedItems']}")
            ed = r["evtDiff"]
            print(
                f"  EVTs:     Wine={w['completedEvtCount']} | Native={n['completedEvtCount']} | "
                f"exact={ed['exactMatch']} onlyWine={ed['onlyWine']} onlyNative={ed['onlyNative']}"
            )
            req_sfx_w = sorted(set(w["soundIds"]) & set(
                next(s.required_sfx for s in MAP_SPECS if s.name == r["map"])
            ))
            req_sfx_n = sorted(set(n["soundIds"]) & set(
                next(s.required_sfx for s in MAP_SPECS if s.name == r["map"])
            ))
            print(f"  Key SFX:  Wine={req_sfx_w} | Native={req_sfx_n}")
        else:
            print(f"  Outcome:  Native={n['outcome']} (vTick={n['victoryTick']})")
            print(f"  XP:       Native={n['totalExperience']}")
            print(f"  Boss:     {n['bossName']} dead/exit={n['bossDeadOrExited']} (minHp={n['bossMinHp']})")
            print(f"  Portal:   open={n['portalOpened']}@{n['portalOpenedTick']}, exit={n['portalExited']}")
            print(f"  Items:    {n['observedItems']}")
            print(f"  EVTs:     {n['completedEvtCount']} completed")
        for warn in r["warnings"]:
            print(f"  WARN: {warn}")
        for fail in r["failures"]:
            print(f"  FAIL: {fail}")


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("native-only", "diff", "run"))
    parser.add_argument("--wine-dir", type=Path, default=None, help="Directory holding cached Wine JSON traces")
    parser.add_argument("--map", action="append", default=[], help="Restrict to specific map name(s)")
    parser.add_argument("--force-wine", action="store_true", help="Re-capture Wine traces even if cached")
    parser.add_argument("--out", type=Path, default=None, help="Optional JSON report path")
    args = parser.parse_args(argv)

    if args.mode in ("diff", "run") and args.wine_dir is None:
        parser.error(f"mode '{args.mode}' requires --wine-dir")

    selected = [s for s in MAP_SPECS if not args.map or s.name in args.map]
    if not selected:
        parser.error(f"No maps matched {args.map}; available: {[s.name for s in MAP_SPECS]}")

    results: list[dict[str, Any]] = []
    for spec in selected:
        wine_m: dict[str, Any] | None = None
        if args.mode in ("diff", "run"):
            assert args.wine_dir is not None
            wine_path = args.wine_dir / spec.wine_filename
            if args.mode == "run" and (args.force_wine or not wine_path.is_file()):
                wine_trace = oracle_v4.run_wine_pe32_headless(
                    name=spec.name,
                    realm=spec.realm,
                    region_id=spec.region_id,
                    difficulty=spec.difficulty,
                    stop_tick=spec.max_ticks,
                    timeout_s=spec.wine_timeout_s,
                    auto_dismiss_dialogue=True,
                    command_script=spec.command_script,
                    stop_on_outcome=True,
                )
                wine_path.parent.mkdir(parents=True, exist_ok=True)
                wine_path.write_text(json.dumps(wine_trace), encoding="utf-8")
            else:
                if not wine_path.is_file():
                    raise FileNotFoundError(f"Missing cached Wine trace: {wine_path}")
                wine_trace = json.loads(wine_path.read_text(encoding="utf-8"))
            wine_m = extract_milestones(wine_trace, spec, is_wine=True)

        native_trace = oracle_v4.run_native_micro_diff(
            realm=spec.realm,
            region_id=spec.region_id,
            difficulty=spec.difficulty,
            seed=spec.seed,
            ticks=spec.max_ticks,
            command_delay_ticks=2,
            stop_on_outcome=True,
            respect_tutorial_dialogue=spec.respect_tutorial_dialogue,
            command_script=spec.command_script,
        )
        native_m = extract_milestones(native_trace, spec, is_wine=False)
        results.append(evaluate_milestones(spec, native_m, wine_m))

    print_summary(results)
    if args.out is not None:
        args.out.parent.mkdir(parents=True, exist_ok=True)
        args.out.write_text(json.dumps({"maps": results}, indent=2) + "\n", encoding="utf-8")

    return 0 if all(r["passed"] for r in results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
