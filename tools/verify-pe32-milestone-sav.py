#!/usr/bin/env python3
"""Milestone .sav Checkpoints + Semantic Assertions harness (Chaos.exe vs Pure Native).

Covers Tier 1 (4 highest-complexity boss regions) and Tier 2 (9 edge-case mechanic
regions) across all three Magic & Mayhem realms:
  - Captures real encrypted Chaos.exe mid-level .sav files at quiet milestones
    (via MnmOracle.dll's SaveSystem::WriteNamedSave 0x004ea5a0 hook, deferring
    until in-flight projectiles clear when possible).
  - Loads each real retail .sav in pure native (`native-pe32-parity-dump --sav-replay`),
    battle-testing `decodeSavedGame` / `decodeSavedCampaign` / `decodeSavedWorld`
    and `CampaignMissionSession::applyOriginalSavedWorld`.
  - Replays the same high-level player commands for each milestone window and
    evaluates semantic assertions (NOT tick-exact coordinate lockstep):
      1. Retail .sav import integrity (wizards/creatures placed, HP/mana preserved)
      2. No soft-locks / crashes / unexpected player death
      3. EVT events, dialogues, doors, and portals
      4. Deaths & roster progression
      5. Pickups, XP, and ingredient grants
      6. Comparable player wizard HP & mana deltas

Usage:
  # Run Wine capture + Pure Native replay + semantic assertions for Tier 1:
  python3 -B tools/verify-pe32-milestone-sav.py run --tier 1 --out working/milestone-sav

  # Run all Tier 1 + Tier 2 regions (13 regions):
  python3 -B tools/verify-pe32-milestone-sav.py run --tier all --out working/milestone-sav

  # Fast offline re-check of Pure Native against cached Wine milestone .savs:
  python3 -B tools/verify-pe32-milestone-sav.py diff --tier all --out working/milestone-sav

  # Test an organic human-played retail .sav file directly in Pure Native:
  python3 -B tools/verify-pe32-milestone-sav.py replay-sav --sav path/to/MySave.sav --ticks 120
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
from typing import Any

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402


@dataclass(frozen=True)
class MilestoneRegionSpec:
    tier: int
    realm: str
    region_id: int
    name: str
    focus: str
    difficulty: int = 1
    seed: int = 18
    # Optional per-region milestone/window override (e.g. Tutorial Island pauses on
    # interactive UI TutorialCommand gates around tick 21 in Wine).
    milestone_ticks_override: tuple[int, ...] | None = None
    quiet_wait_override: int | None = None
    window_ticks_override: int | None = None
    # Relative high-level actions inside each milestone window:
    # tuples of (offset_tick, kind, params) where kind in:
    #   {"move_rel", "move_toward_hostile", "move_toward_pop",
    #    "summon_near", "cast_buff", "cast_hostile", "cast_self", "stop"}
    window_actions: tuple[tuple[int, str, tuple[Any, ...]], ...] = (
        (10, "move_rel", (2, 0)),
        (45, "move_rel", (0, 2)),
        (80, "stop", ()),
    )
    active_window_actions: tuple[tuple[int, str, tuple[Any, ...]], ...] = (
        (8, "summon_near", (1, 1, 0)),
        (22, "cast_buff", (74,)),
        (36, "move_toward_hostile", (4,)),
        (60, "cast_hostile", (71,)),
        (86, "move_toward_pop", (3,)),
        (106, "stop", ()),
    )
    # Optional per-slot action schedules & objective assertions used by --profile objectives.
    objective_slot_actions: tuple[tuple[tuple[int, str, tuple[Any, ...]], ...], ...] = ()
    objective_slot_checks: tuple[dict[str, Any], ...] = ()

    @property
    def key(self) -> str:
        return f"{self.realm}_R{self.region_id}"

    @property
    def spec_str(self) -> str:
        return f"{self.realm}:{self.region_id}"


# Tier 1 (4 highest-complexity boss regions) + Tier 2 (9 edge-case mechanic regions)
TIER1_REGIONS: tuple[MilestoneRegionSpec, ...] = (
    MilestoneRegionSpec(
        tier=1,
        realm="Greek",
        region_id=12,
        name="Knossos",
        focus="largest script (188 ev), 75 traps, 5 wizards, 19 door refs",
        seed=212,
        window_actions=((12, "move_rel", (2, 0)), (50, "move_rel", (-1, 2)), (90, "stop", ())),
        active_window_actions=(
            (8, "summon_near", (1, 1, 0)),
            (22, "cast_buff", (74,)),
            (38, "move_toward_hostile", (4,)),
            (62, "cast_hostile", (71,)),
            (88, "summon_near", (1, 0, 1)),
            (108, "stop", ()),
        ),
    ),
    MilestoneRegionSpec(
        tier=1,
        realm="Medieval",
        region_id=15,
        name="Anglesey",
        focus="76 traps, 20 simultaneous tick-1 totems, effect pool stress",
        seed=315,
        window_actions=((12, "move_rel", (1, 1)), (55, "move_rel", (-1, 1)), (95, "stop", ())),
        active_window_actions=(
            (8, "cast_buff", (74,)),
            (24, "summon_near", (1, 1, 0)),
            (42, "move_toward_hostile", (3,)),
            (66, "cast_hostile", (73,)),
            (90, "cast_buff", (41,)),
            (108, "stop", ()),
        ),
    ),
    MilestoneRegionSpec(
        tier=1,
        realm="Medieval",
        region_id=16,
        name="Dinas Emrys",
        focus="9 wizard deploys, 74 dialogues, 12 diplomacy flips (finale)",
        seed=316,
        window_actions=((15, "move_rel", (2, 0)), (60, "move_rel", (0, -2)), (95, "stop", ())),
        active_window_actions=(
            (8, "summon_near", (1, 1, 0)),
            (22, "cast_buff", (74,)),
            (38, "move_toward_hostile", (4,)),
            (62, "cast_hostile", (72,)),
            (86, "cast_buff", (41,)),
            (106, "stop", ()),
        ),
    ),
    MilestoneRegionSpec(
        tier=1,
        realm="Celtic",
        region_id=8,
        name="Joyous Garde",
        focus="174 ev, 36 traps, 31 door refs, 4 wizards, 2 portals",
        seed=108,
        window_actions=((12, "move_rel", (2, 1)), (50, "move_rel", (0, 2)), (88, "stop", ())),
        active_window_actions=(
            (8, "summon_near", (1, 1, 0)),
            (28, "move_toward_hostile", (4,)),
            (54, "cast_hostile", (71,)),
            (80, "move_toward_pop", (3,)),
            (104, "stop", ()),
        ),
    ),
)

TIER2_REGIONS: tuple[MilestoneRegionSpec, ...] = (
    MilestoneRegionSpec(
        tier=2,
        realm="Medieval",
        region_id=14,
        name="Carleon",
        focus="88 door refs, 8 wizards, 8 key characters, 34 traps",
        seed=314,
    ),
    MilestoneRegionSpec(
        tier=2,
        realm="Medieval",
        region_id=12,
        name="The Gaste Forest",
        focus="24 diplomacy events, FLAG events, 36 traps",
        seed=312,
    ),
    MilestoneRegionSpec(
        tier=2,
        realm="Greek",
        region_id=4,
        name="Delphi",
        focus="23 diplomacy events, 75 dialogues, 4 wizards, 10 door refs",
        seed=204,
    ),
    MilestoneRegionSpec(
        tier=2,
        realm="Medieval",
        region_id=9,
        name="Camelot",
        focus="161 ev, 5 wizards, 40 traps, 10 diplomacy flips, 2 portals",
        seed=309,
    ),
    MilestoneRegionSpec(
        tier=2,
        realm="Medieval",
        region_id=8,
        name="Salisbury Plain",
        focus="6 wizards, 4 portals, 28 traps, 4 key characters",
        seed=308,
    ),
    MilestoneRegionSpec(
        tier=2,
        realm="Celtic",
        region_id=6,
        name="The Misty Marshes",
        focus="4 portals, 24 commands, marsh/aquatic terrain",
        seed=106,
        active_window_actions=(
            (10, "summon_near", (1, 1, 0)),
            (32, "move_rel", (2, 0)),
            (58, "cast_hostile", (71,)),
            (88, "stop", ()),
        ),
    ),
    MilestoneRegionSpec(
        tier=2,
        realm="Greek",
        region_id=9,
        name="Mount Erymanthos",
        focus="28 traps, creature-only floor buttons (ExcludeCreatureType)",
        seed=209,
        active_window_actions=(
            (6, "cast_buff", (74,)),
            (20, "summon_near", (1, 1, 0)),
            (38, "cast_hostile", (71,)),
            (62, "cast_buff", (41,)),
            (86, "cast_hostile", (73,)),
            (106, "stop", ()),
        ),
    ),
    MilestoneRegionSpec(
        tier=2,
        realm="Greek",
        region_id=10,
        name="Attica",
        focus="sky-ring 3D strictAreaZ Earthbind traps, 10 door refs",
        seed=210,
    ),
    MilestoneRegionSpec(
        tier=2,
        realm="Celtic",
        region_id=9,
        name="Tutorial Island",
        focus="101 ev, 18 TutorialCommand/InterfaceCommand UI gates",
        difficulty=0,
        seed=109,
        milestone_ticks_override=(2,),
        quiet_wait_override=0,
        window_ticks_override=12,
        window_actions=((2, "move_rel", (1, 0)), (8, "stop", ())),
        active_window_actions=((2, "move_rel", (1, 0)), (8, "stop", ())),
    ),
)

ALL_MILESTONE_REGIONS: tuple[MilestoneRegionSpec, ...] = TIER1_REGIONS + TIER2_REGIONS

# Deep flagship objective scenarios (doors, open portals, arena boss collapse,
# mid-battle diplomacy flip, boss active + ambush/bridge progression).
OBJECTIVE_REGIONS: tuple[MilestoneRegionSpec, ...] = (
    MilestoneRegionSpec(
        tier=0,
        realm="Medieval",
        region_id=15,
        name="Anglesey (Doors + Open Portal)",
        focus="pressure-plate South & East doors (EVT 156/154) + open exit portal (EVT 2)",
        difficulty=1,
        seed=315,
        milestone_ticks_override=(15, 80, 235),
        quiet_wait_override=8,
        window_ticks_override=50,
        objective_slot_actions=(
            (
                (2, "move_area_cell", ("MM00 At B South Door",)),
                (40, "cast_buff", (74,)),
            ),
            (
                (2, "move_area_cell", ("MM00 At B East Door",)),
                (38, "move_area_cell", ("MM00 At B East Door",)),
            ),
            (
                (6, "cast_buff", (41,)),
                (22, "cast_hostile", (71,)),
                (42, "stop", ()),
            ),
        ),
        objective_slot_checks=(
            {"minRestoredPortals": 1},
            {
                "minRestoredOpenDoors": 1,
                "minRestoredPortals": 1,
                "forbidRefireEvtsIfPrior": [2, 156],
            },
            {
                "minRestoredOpenDoors": 2,
                "minRestoredPortals": 1,
                "forbidRefireEvtsIfPrior": [2, 154, 156],
            },
        ),
    ),
    MilestoneRegionSpec(
        tier=0,
        realm="Greek",
        region_id=10,
        name="Attica (Boss + Cell Door Collapse)",
        focus="GV62 Cell Two Door collapse (EVT 15) + Heracles arena combat + strictAreaZ",
        difficulty=1,
        seed=210,
        milestone_ticks_override=(25, 190),
        quiet_wait_override=15,
        window_ticks_override=120,
        objective_slot_actions=(
            (
                (4, "cast_buff", (74,)),
                (16, "summon_near", (1, -1, 0)),
                (28, "move_area_cell", ("GV62 Cell Two Door",)),
                (50, "cast_hostile", (71,)),
                (76, "cast_hostile", (73,)),
                (100, "cast_hostile", (71,)),
            ),
            (
                (8, "cast_buff", (41,)),
                (22, "summon_near", (1, 0, -1)),
                (42, "cast_hostile", (71,)),
                (72, "cast_hostile", (73,)),
                (105, "stop", ()),
            ),
        ),
        objective_slot_checks=(
            {"minRestoredWizards": 2},
            {
                "minRestoredOpenDoors": 1,
                "forbidRefireEvtsIfPrior": [15],
            },
        ),
    ),
    MilestoneRegionSpec(
        tier=0,
        realm="Greek",
        region_id=4,
        name="Delphi (Mid-Battle Diplomacy Flip)",
        focus="march onto GV09 Redcap Pop (EVT 38) flipping Redcap_King friendly -> hostile",
        difficulty=1,
        seed=204,
        milestone_ticks_override=(15, 340),
        quiet_wait_override=6,
        window_ticks_override=95,
        objective_slot_actions=(
            (
                (2, "move_area_cell", ("GV09 Redcap Pop",)),
                (80, "move_area_cell", ("GV09 Redcap Pop",)),
            ),
            (
                (8, "cast_buff", (74,)),
                (26, "cast_hostile", (71,)),
                (52, "summon_near", (1, 0, 1)),
                (82, "stop", ()),
            ),
        ),
        objective_slot_checks=(
            {
                "minRestoredDiplomacyPairs": 20,
                "expectStartFriendlyPair": "Cornelius:Redcap_King",
            },
            {
                "minRestoredDiplomacyPairs": 20,
                "expectHostilePairIfPriorEvt": [38, "Cornelius:Redcap_King"],
                "forbidRefireEvtsIfPrior": [38],
            },
        ),
    ),
    MilestoneRegionSpec(
        tier=0,
        realm="Celtic",
        region_id=1,
        name="Forest of Pain (Boss Active + Ambush/Bridge)",
        focus="difficulty-3 Camulos live (EVT 25) + Redcap ambush clear + CF52 PoP/Bridge",
        difficulty=3,
        seed=101,
        milestone_ticks_override=(20, 170),
        quiet_wait_override=12,
        window_ticks_override=120,
        objective_slot_actions=(
            (
                (4, "cast_hostile", (71,)),
                (18, "summon_near", (1, -1, -1)),
                (36, "cast_hostile", (71,)),
                (54, "move_area_cell", ("CF52 PoP",)),
                (96, "move_area_cell", ("CF52 Bridge Trigger",)),
            ),
            (
                (8, "cast_buff", (41,)),
                (22, "summon_near", (1, 1, 0)),
                (44, "cast_hostile", (71,)),
                (68, "move_area_cell", ("CF54 PoP",)),
                (108, "stop", ()),
            ),
        ),
        objective_slot_checks=(
            {"minRestoredWizards": 2},
            {"minRestoredWizards": 2, "minCompletedEvents": 3},
        ),
    ),
)

REGION_BY_PAIR: dict[tuple[str, int], MilestoneRegionSpec] = {
    (r.realm.lower(), r.region_id): r for r in ALL_MILESTONE_REGIONS
}
OBJECTIVE_BY_PAIR: dict[tuple[str, int], MilestoneRegionSpec] = {
    (r.realm.lower(), r.region_id): r for r in OBJECTIVE_REGIONS
}


def resolve_region_specs(
    tier: str, explicit_regions: str | None, profile: str = "active"
) -> list[MilestoneRegionSpec]:
    t = tier.strip().lower()
    use_obj = (t == "objectives") or (profile == "objectives")
    if explicit_regions:
        out: list[MilestoneRegionSpec] = []
        for tok in explicit_regions.split(","):
            tok = tok.strip()
            if not tok:
                continue
            if ":" not in tok:
                raise ValueError(f"Invalid region '{tok}'; expected Realm:Id (e.g. Greek:12)")
            realm_s, rid_s = tok.split(":", 1)
            realm = realm_s.strip().capitalize()
            rid = int(rid_s.strip())
            spec = (
                OBJECTIVE_BY_PAIR.get((realm.lower(), rid))
                if use_obj
                else None
            ) or REGION_BY_PAIR.get((realm.lower(), rid))
            if spec is None:
                spec = MilestoneRegionSpec(
                    tier=0, realm=realm, region_id=rid, name=f"{realm} R{rid}", focus="custom"
                )
            out.append(spec)
        return out
    if t == "objectives":
        return list(OBJECTIVE_REGIONS)
    if t == "1":
        return list(TIER1_REGIONS)
    if t == "2":
        return list(TIER2_REGIONS)
    if t == "all":
        return list(ALL_MILESTONE_REGIONS)
    raise ValueError(f"Unsupported --tier '{tier}'; expected 1, 2, all, or objectives")


def _clamp_cell(x: int, y: int, z: int, dims: list[int]) -> tuple[int, int, int]:
    mx = max(1, int(dims[0])) if len(dims) >= 1 else 64
    my = max(1, int(dims[1])) if len(dims) >= 2 else 64
    mz = max(1, int(dims[2])) if len(dims) >= 3 else 16
    return (
        max(1, min(mx - 2, int(x))),
        max(1, min(my - 2, int(y))),
        max(0, min(mz - 1, int(z))),
    )


def _step_toward(
    origin: tuple[int, int, int],
    target: tuple[int, int, int] | None,
    step_dist: int,
    dims: list[int],
) -> tuple[int, int, int]:
    px, py, pz = origin
    if target is None:
        return _clamp_cell(px + step_dist, py, pz, dims)
    dx = target[0] - px
    dy = target[1] - py
    dist = max(abs(dx), abs(dy))
    if dist <= 0:
        return _clamp_cell(px + min(2, step_dist), py, pz, dims)
    scale = min(1.0, float(step_dist) / float(dist))
    return _clamp_cell(
        px + int(round(dx * scale)),
        py + int(round(dy * scale)),
        pz,
        dims,
    )


def build_wine_command_script(
    spec: MilestoneRegionSpec,
    *,
    player_cell: tuple[int, int, int],
    map_dims: list[int],
    milestone_ticks: list[int],
    quiet_wait: int,
    window_ticks: int,
    profile: str = "active",
    nearest_hostile_cell: tuple[int, int, int] | None = None,
    nearest_pop_cell: tuple[int, int, int] | None = None,
    areas: dict[str, list[int]] | None = None,
) -> tuple[str, list[dict[str, Any]]]:
    """Generate a Wine MnmOracle command script with quiet milestone saves and window actions.

    profile="objectives" runs per-slot objective schedules targeting named EVT areas/doors/bosses;
    profile="active" issues region-tailored combat/summon/buff/movement orders using live
    `-1`/`-2` coord resolution; profile="walk" issues lightweight movement + stop orders.
    """
    lines = [
        f"# Milestone .sav capture script ({profile}) for {spec.realm} R{spec.region_id} ({spec.name})",
        f"reseed 1 {spec.seed}",
    ]
    px, py, pz = player_cell
    scheduled: list[dict[str, Any]] = []
    areas_lower: dict[str, list[int]] = {k.lower(): v for k, v in (areas or {}).items()}
    default_actions = spec.active_window_actions if profile in ("active", "objectives") else spec.window_actions

    for slot_id, base_tick in enumerate(milestone_ticks):
        lines.append(f"save {base_tick} {slot_id} {max(0, quiet_wait)}")
        action_base = base_tick + max(2, quiet_wait + 2)
        win_cmds: list[dict[str, Any]] = []
        if profile == "objectives" and slot_id < len(spec.objective_slot_actions):
            actions = spec.objective_slot_actions[slot_id]
        else:
            actions = default_actions
        obj_checks = (
            dict(spec.objective_slot_checks[slot_id])
            if profile == "objectives" and slot_id < len(spec.objective_slot_checks)
            else {}
        )
        for offset, kind, params in actions:
            if offset >= window_ticks:
                continue
            abs_tick = action_base + offset
            if kind == "move_rel":
                dx, dy = int(params[0]), int(params[1])
                tx, ty, tz = _clamp_cell(px + dx, py + dy, pz, map_dims)
                lines.append(f"move {abs_tick} 0 {tx} {ty} {tz}")
                win_cmds.append({"absTick": abs_tick, "kind": "move", "args": [0, tx, ty, tz]})
            elif kind == "move_area_cell":
                area_name = str(params[0])
                cell = areas_lower.get(area_name.lower())
                if cell and len(cell) >= 3:
                    tx, ty, tz = _clamp_cell(int(cell[0]), int(cell[1]), int(cell[2]), map_dims)
                else:
                    tx, ty, tz = _clamp_cell(px + 2, py, pz, map_dims)
                lines.append(f"move {abs_tick} 0 {tx} {ty} {tz}")
                win_cmds.append({"absTick": abs_tick, "kind": "move", "args": [0, tx, ty, tz]})
            elif kind == "move_toward_hostile":
                step_d = int(params[0]) if params else 4
                tx, ty, tz = _step_toward(player_cell, nearest_hostile_cell, step_d, map_dims)
                lines.append(f"move {abs_tick} 0 {tx} {ty} {tz}")
                win_cmds.append({"absTick": abs_tick, "kind": "move", "args": [0, tx, ty, tz]})
            elif kind == "move_toward_pop":
                step_d = int(params[0]) if params else 3
                tx, ty, tz = _step_toward(player_cell, nearest_pop_cell, step_d, map_dims)
                lines.append(f"move {abs_tick} 0 {tx} {ty} {tz}")
                win_cmds.append({"absTick": abs_tick, "kind": "move", "args": [0, tx, ty, tz]})
            elif kind == "stop":
                lines.append(f"stop {abs_tick} 0")
                win_cmds.append({"absTick": abs_tick, "kind": "stop", "args": [0]})
            elif kind == "cast_buff" or kind == "cast_self":
                spell_id = int(params[0])
                args_list = [spell_id, 0, 0, -1, -1, -1, -1, -1, -1]
                lines.append(f"cast {abs_tick} " + " ".join(str(x) for x in args_list))
                win_cmds.append({"absTick": abs_tick, "kind": "cast", "args": args_list})
            elif kind == "summon_near":
                spell_id = int(params[0])
                dx = int(params[1]) if len(params) > 1 else 1
                dy = int(params[2]) if len(params) > 2 else 0
                args_list = [spell_id, 0, -1, -1, -1, -1, -1, dx, dy]
                lines.append(f"cast {abs_tick} " + " ".join(str(x) for x in args_list))
                win_cmds.append({"absTick": abs_tick, "kind": "cast", "args": args_list})
            elif kind == "cast_hostile":
                spell_id = int(params[0])
                args_list = [spell_id, 0, -2, -1, -1, -1, -1, -1, -1]
                lines.append(f"cast {abs_tick} " + " ".join(str(x) for x in args_list))
                win_cmds.append({"absTick": abs_tick, "kind": "cast", "args": args_list})
        scheduled.append(
            {
                "slotId": slot_id,
                "requestedSaveTick": base_tick,
                "quietWait": quiet_wait,
                "windowTicks": window_ticks,
                "profile": profile,
                "objectiveChecks": obj_checks,
                "commands": win_cmds,
            }
        )
    return "\n".join(lines) + "\n", scheduled


def rebase_window_commands(
    commands: list[dict[str, Any]], actual_save_tick: int, window_ticks: int
) -> str:
    """Rebase Wine absolute-tick commands to 1-based ticks relative to actual_save_tick."""
    lines = [f"# Rebased window commands relative to save tick {actual_save_tick}"]
    for cmd in commands:
        rel_tick = int(cmd["absTick"]) - int(actual_save_tick)
        if rel_tick < 1 or rel_tick > window_ticks:
            continue
        kind = cmd["kind"]
        if kind == "move_area":
            lines.append(f"move_area {rel_tick} {cmd.get('textArg', '')}")
        else:
            args_str = " ".join(str(a) for a in cmd.get("args", []))
            lines.append(f"{kind} {rel_tick}" + (f" {args_str}" if args_str else ""))
    return "\n".join(lines) + "\n"


def extract_wine_window_summary(
    wine_trace: dict[str, Any], start_tick: int, end_tick: int
) -> dict[str, Any]:
    """Extract semantic state & deltas from a Wine oracle trace over [start_tick, end_tick]."""
    snaps = sorted(
        wine_trace.get("simSnapshots") or [], key=lambda s: int(s.get("tick", 0))
    )
    in_win = [s for s in snaps if start_tick <= int(s.get("tick", 0)) <= end_tick]
    if not in_win:
        # Fallback: nearest snapshot at or before start_tick and at or before end_tick
        before = [s for s in snaps if int(s.get("tick", 0)) <= start_tick]
        upto = [s for s in snaps if int(s.get("tick", 0)) <= end_tick]
        if before:
            in_win.append(before[-1])
        if upto and (not in_win or upto[-1] is not in_win[-1]):
            in_win.append(upto[-1])

    def _player_from_snap(s: dict[str, Any] | None) -> dict[str, Any]:
        if not s:
            return {"active": False, "hp": 0, "manaFp8": 0, "maxMana": 0, "cell": [0, 0, 0]}
        for cr in s.get("creatures") or []:
            if int(cr.get("slot", -1)) == 0:
                return {
                    "active": int(cr.get("hp", 0)) > 0,
                    "hp": int(cr.get("hp", 0)),
                    "manaFp8": int(cr.get("manaFp8", 0)),
                    "maxMana": int(cr.get("maxMana", 0)),
                    "cell": list(cr.get("cell") or [0, 0, 0]),
                }
        for w in s.get("wizards") or []:
            if int(w.get("slot", -1)) == 0:
                return {
                    "active": int(w.get("hp", 0)) > 0,
                    "hp": int(w.get("hp", 0)),
                    "manaFp8": int(w.get("manaFp8", 0)),
                    "maxMana": int(w.get("maxMana", 0)),
                    "cell": list(w.get("cell") or [0, 0, 0]),
                }
        return {"active": False, "hp": 0, "manaFp8": 0, "maxMana": 0, "cell": [0, 0, 0]}

    def _living_map(s: dict[str, Any]) -> dict[int, dict[str, Any]]:
        out: dict[int, dict[str, Any]] = {}
        for cr in s.get("creatures") or []:
            if int(cr.get("hp", 0)) > 0:
                out[int(cr["slot"])] = {
                    "species": int(cr.get("species", 0)),
                    "owner": int(cr.get("owner", 0)),
                    "isWizard": bool(cr.get("isWizard", False)),
                }
        return out

    start_snap = in_win[0] if in_win else None
    end_snap = in_win[-1] if in_win else None
    p_start = _player_from_snap(start_snap)
    p_end = _player_from_snap(end_snap)

    deaths: list[dict[str, Any]] = []
    if len(in_win) >= 2:
        prev_liv = _living_map(in_win[0])
        for s in in_win[1:]:
            cur_liv = _living_map(s)
            t = int(s.get("tick", 0))
            for slot, rec in prev_liv.items():
                if slot not in cur_liv:
                    deaths.append({"tick": t, "slot": slot, **rec})
            prev_liv = cur_liv

    prior_evts: set[int] = set()
    window_evts: set[int] = set()
    window_portals: set[int] = set()
    window_dialogues: set[int] = set()
    for ev in wine_trace.get("evtTransitions") or []:
        t = int(ev.get("tick", 0))
        idx = int(ev.get("index", -1))
        if idx < 0:
            continue
        etype = int(ev.get("eventType", -1))
        if t < start_tick:
            if int(ev.get("state", 0)) == 2:
                prior_evts.add(idx)
        elif start_tick <= t <= end_tick:
            window_evts.add(idx)
            if etype == 4:  # PORTAL
                window_portals.add(idx)
            elif etype == 2:  # DIALOGUE
                window_dialogues.add(idx)

    return {
        "startTick": int(start_snap["tick"]) if start_snap else start_tick,
        "endTick": int(end_snap["tick"]) if end_snap else end_tick,
        "snapshotCount": len(in_win),
        "startPlayer": p_start,
        "endPlayer": p_end,
        "startLivingCount": int(start_snap.get("livingCount", 0)) if start_snap else 0,
        "endLivingCount": int(end_snap.get("livingCount", 0)) if end_snap else 0,
        "playerHpDelta": int(p_end["hp"]) - int(p_start["hp"]),
        "playerManaFp8Delta": int(p_end["manaFp8"]) - int(p_start["manaFp8"]),
        "deaths": deaths,
        "priorCompletedEvts": sorted(prior_evts),
        "windowEvts": sorted(window_evts),
        "windowPortals": sorted(window_portals),
        "windowDialogues": sorted(window_dialogues),
    }


def evaluate_semantic_assertions(
    wine_win: dict[str, Any] | None,
    native_rep: dict[str, Any],
    *,
    hp_abs_tol: int = 40,
    hp_rel_tol: float = 0.30,
    mana_abs_tol: int = 45,
    mana_rel_tol: float = 0.35,
    objective_checks: dict[str, Any] | None = None,
) -> dict[str, Any]:
    """Evaluate semantic (non-tick-exact) assertions on a milestone .sav replay window.

    When `wine_win` is None (organic human-played .sav mode), runs the pure-native
    import integrity, soft-lock, progression, and sanity assertions standalone.
    """
    checks: list[dict[str, Any]] = []

    def add_check(name: str, status: str, detail: str, metrics: dict[str, Any] | None = None):
        checks.append(
            {"name": name, "status": status, "detail": detail, "metrics": metrics or {}}
        )

    imp = native_rep.get("savImport") or {}
    start_st = native_rep.get("startState") or {}
    end_st = native_rep.get("endState") or {}
    deltas = native_rep.get("deltas") or {}
    health = native_rep.get("healthChecks") or {}

    # 1. Retail .sav import integrity
    sav_living = int(imp.get("savLivingCount", 0))
    sav_wiz = int(imp.get("savWizardCount", 0))
    restored_total = int(imp.get("restoredWizards", 0)) + int(imp.get("restoredCreatures", 0))
    unplaced = int(imp.get("skippedUnplacedCreatures", 0))
    import_issues: list[str] = []
    if sav_wiz > 0 and int(imp.get("restoredWizards", 0)) < 1:
        import_issues.append("player/wizard not restored from .sav")
    if unplaced > 0:
        import_issues.append(f"skippedUnplacedCreatures={unplaced}")
    if sav_living > 0 and restored_total == 0:
        import_issues.append("zero living creatures restored")
    if wine_win and wine_win["startPlayer"]["active"]:
        w_hp = int(wine_win["startPlayer"]["hp"])
        n_hp = int(start_st.get("playerHp", 0))
        if abs(w_hp - n_hp) > 2:
            import_issues.append(f"start player HP mismatch (wine={w_hp}, native={n_hp})")
        w_mana = int(wine_win["startPlayer"]["manaFp8"]) >> 8
        n_mana = int(start_st.get("playerManaFp8", 0)) >> 8
        if abs(w_mana - n_mana) > 2:
            import_issues.append(f"start player mana mismatch (wine={w_mana}, native={n_mana})")
    add_check(
        "sav_import_integrity",
        "FAIL" if import_issues else "PASS",
        "; ".join(import_issues)
        if import_issues
        else (
            f"restored {imp.get('restoredWizards', 0)} wiz + "
            f"{imp.get('restoredCreatures', 0)} creatures, "
            f"{imp.get('restoredWorldObjects', 0)} objs, "
            f"{imp.get('restoredPortals', 0)} portals, "
            f"{imp.get('restoredOpenDoors', 0)} openDoors, "
            f"{imp.get('restoredCompletedEvents', 0)} doneEvts "
            f"(savLiving={sav_living}, unplaced=0)"
        ),
        {
            "savLiving": sav_living,
            "restoredTotal": restored_total,
            "restoredWorldObjects": imp.get("restoredWorldObjects", 0),
            "restoredPortals": imp.get("restoredPortals", 0),
            "restoredOpenDoors": imp.get("restoredOpenDoors", 0),
            "restoredUnlockedDoors": imp.get("restoredUnlockedDoors", 0),
            "restoredCompletedEvents": imp.get("restoredCompletedEvents", 0),
            "restoredActiveEvents": imp.get("restoredActiveEvents", 0),
            "restoredInventoryItems": imp.get("restoredInventoryItems", 0),
            "restoredDiplomacyPairs": imp.get("restoredDiplomacyPairs", 0),
            "unplaced": unplaced,
            "restoredFlags": imp.get("restoredFlags", 0),
        },
    )

    # 2. No soft-locks / crashes / unexpected player wizard death
    soft_issues: list[str] = []
    if health.get("softLocked"):
        soft_issues.append(f"softLocked: {health.get('stepError', '')}")
    ticks_req = int(native_rep.get("ticksRequested", 0))
    ticks_done = int(native_rep.get("ticksCompleted", 0))
    outcome = str(health.get("outcome", "inProgress"))
    if ticks_done < ticks_req and outcome == "inProgress":
        soft_issues.append(f"stopped early at tick {ticks_done}/{ticks_req}")
    if wine_win and wine_win["endPlayer"]["active"] and not end_st.get("playerActive", False):
        soft_issues.append(
            f"player died unexpectedly in native (outcome={outcome}, reason={health.get('defeatReason', '')})"
        )
    add_check(
        "no_soft_lock",
        "FAIL" if soft_issues else "PASS",
        "; ".join(soft_issues)
        if soft_issues
        else f"ran {ticks_done}/{ticks_req} ticks cleanly (outcome={outcome})",
        {"ticksCompleted": ticks_done, "ticksRequested": ticks_req, "outcome": outcome},
    )

    # 3. EVT events / objectives / doors / portals
    native_evts = sorted({int(e["index"]) for e in (native_rep.get("evtTransitions") or [])})
    native_portals = [p for p in (native_rep.get("portals") or []) if p.get("open")]
    native_dlgs = native_rep.get("dialogues") or []
    doors_opened = int(deltas.get("doorsOpenedDelta", 0))
    if wine_win is not None:
        w_evts = set(wine_win.get("windowEvts") or [])
        n_evts = set(native_evts)
        # Events newly triggered in Wine during this window that never fired in native
        missed_evts = sorted(w_evts - n_evts)
        w_portals = set(wine_win.get("windowPortals") or [])
        n_portal_ids = {int(p["eventId"]) for p in native_portals}
        missed_portals = sorted(w_portals - n_portal_ids)
        if missed_portals:
            status = "FAIL"
            detail = f"missed Wine window portal events {missed_portals}"
        elif missed_evts and len(missed_evts) > max(2, len(w_evts) // 2):
            status = "WARN"
            detail = f"wine window evts={sorted(w_evts)}, missed={missed_evts}, native={native_evts[:12]}"
        else:
            status = "PASS"
            detail = (
                f"wineWinEvts={len(w_evts)}, nativeWinEvts={len(n_evts)}, "
                f"missed={len(missed_evts)}, portalsOpen={len(native_portals)}, doorsDelta={doors_opened}"
            )
        add_check(
            "evt_objectives_parity",
            status,
            detail,
            {
                "wineWindowEvts": sorted(w_evts),
                "nativeWindowEvts": native_evts,
                "missedWindowEvts": missed_evts,
                "missedPortals": missed_portals,
                "dialoguesCount": len(native_dlgs),
                "doorsOpenedDelta": doors_opened,
                "openPortals": len(native_portals),
            },
        )
    else:
        add_check(
            "evt_objectives_parity",
            "PASS",
            f"nativeEvts={len(native_evts)}, dialogues={len(native_dlgs)}, "
            f"openPortals={len(native_portals)}, doorsDelta={doors_opened}",
            {
                "nativeWindowEvts": native_evts,
                "dialoguesCount": len(native_dlgs),
                "doorsOpenedDelta": doors_opened,
                "openPortals": len(native_portals),
            },
        )

    # 4. Deaths & combat progression
    n_deaths = native_rep.get("deaths") or []
    n_wiz_deaths = sum(1 for d in n_deaths if d.get("isWizard"))
    if wine_win is not None:
        w_deaths = wine_win.get("deaths") or []
        w_wiz_deaths = sum(1 for d in w_deaths if d.get("isWizard"))
        death_diff = abs(len(w_deaths) - len(n_deaths))
        death_tol = max(4, int(0.6 * max(len(w_deaths), len(n_deaths))))
        if w_wiz_deaths != n_wiz_deaths and n_wiz_deaths > w_wiz_deaths:
            status = "WARN"
            detail = f"wizard deaths differ (wine={w_wiz_deaths}, native={n_wiz_deaths}); total deaths wine={len(w_deaths)} native={len(n_deaths)}"
        elif death_diff > death_tol:
            status = "WARN"
            detail = f"creature death count diverged (wine={len(w_deaths)}, native={len(n_deaths)}, tol={death_tol})"
        else:
            status = "PASS"
            detail = f"deaths comparable (wine={len(w_deaths)}, native={len(n_deaths)}, wizDeaths={w_wiz_deaths}/{n_wiz_deaths})"
        add_check(
            "combat_deaths_parity",
            status,
            detail,
            {
                "wineDeaths": len(w_deaths),
                "nativeDeaths": len(n_deaths),
                "wineWizardDeaths": w_wiz_deaths,
                "nativeWizardDeaths": n_wiz_deaths,
            },
        )
    else:
        add_check(
            "combat_deaths_parity",
            "PASS",
            f"deaths={len(n_deaths)} (wizardDeaths={n_wiz_deaths})",
            {"nativeDeaths": len(n_deaths), "nativeWizardDeaths": n_wiz_deaths},
        )

    # 5. Pickups, XP, and ingredient grants
    xp_delta = int(deltas.get("experienceDelta", 0))
    pickups = native_rep.get("pickups") or {}
    new_items = pickups.get("newItems") or []
    new_ings = pickups.get("newIngredients") or []
    bad_ing = [i for i in new_ings if int(i) < 0 or int(i) > 20]
    if xp_delta < 0 or bad_ing:
        add_check(
            "pickups_xp_ingredients",
            "FAIL",
            f"invalid progression (xpDelta={xp_delta}, badIngredients={bad_ing})",
            {"xpDelta": xp_delta, "newItems": new_items, "newIngredients": new_ings},
        )
    else:
        add_check(
            "pickups_xp_ingredients",
            "PASS",
            f"xpDelta={xp_delta}, newItems={len(new_items)}, newIngredients={len(new_ings)}",
            {"xpDelta": xp_delta, "newItems": new_items, "newIngredients": new_ings},
        )

    # 6. Comparable HP & mana deltas
    n_hp_delta = int(deltas.get("playerHpDelta", 0))
    n_mana_delta = int(deltas.get("playerManaFp8Delta", 0)) >> 8
    max_hp = max(1, int(start_st.get("playerMaxHp", 100)))
    max_mana = max(1, int(start_st.get("playerMaxMana", 100)))
    if wine_win is not None:
        w_hp_delta = int(wine_win.get("playerHpDelta", 0))
        w_mana_delta = int(wine_win.get("playerManaFp8Delta", 0)) >> 8
        hp_tol = max(hp_abs_tol, int(hp_rel_tol * max_hp))
        mana_tol = max(mana_abs_tol, int(mana_rel_tol * max_mana))
        hp_diff = abs(w_hp_delta - n_hp_delta)
        mana_diff = abs(w_mana_delta - n_mana_delta)
        issues = []
        if hp_diff > hp_tol:
            issues.append(f"HP delta wine={w_hp_delta:+d} vs native={n_hp_delta:+d} (tol={hp_tol})")
        if mana_diff > mana_tol:
            issues.append(f"Mana delta wine={w_mana_delta:+d} vs native={n_mana_delta:+d} (tol={mana_tol})")
        add_check(
            "hp_mana_deltas",
            "WARN" if issues else "PASS",
            "; ".join(issues)
            if issues
            else f"HP delta wine={w_hp_delta:+d}/native={n_hp_delta:+d}, mana delta wine={w_mana_delta:+d}/native={n_mana_delta:+d}",
            {
                "wineHpDelta": w_hp_delta,
                "nativeHpDelta": n_hp_delta,
                "wineManaDelta": w_mana_delta,
                "nativeManaDelta": n_mana_delta,
                "hpTol": hp_tol,
                "manaTol": mana_tol,
            },
        )
    else:
        end_hp = int(end_st.get("playerHp", 0))
        end_mana = int(end_st.get("playerManaFp8", 0)) >> 8
        out_of_bounds = end_hp > max_hp or end_mana > max_mana + 1
        add_check(
            "hp_mana_deltas",
            "FAIL" if out_of_bounds else "PASS",
            f"HP delta={n_hp_delta:+d} (end={end_hp}/{max_hp}), mana delta={n_mana_delta:+d} (end={end_mana}/{max_mana})",
            {"nativeHpDelta": n_hp_delta, "nativeManaDelta": n_mana_delta},
        )

    # 7. Active command execution parity (moves/casts/summons accepted)
    n_cmds = native_rep.get("commandsInjected") or []
    n_casts = [c for c in n_cmds if c.get("kind") == "cast"]
    n_casts_ok = sum(1 for c in n_casts if c.get("accepted"))
    n_cmds_ok = sum(1 for c in n_cmds if c.get("accepted"))
    s_own0 = int((start_st.get("livingByOwner") or [0])[0])
    e_own0 = int((end_st.get("livingByOwner") or [0])[0])
    start_mana_whole = int(start_st.get("playerManaFp8", 0)) >> 8
    wine_spent_mana = bool(wine_win and int(wine_win.get("playerManaFp8Delta", 0)) < 0)
    all_oom = bool(n_casts) and all("mana" in str(c.get("error", "")).lower() for c in n_casts)
    expected_oom = all_oom and start_mana_whole < 10 and not wine_spent_mana
    cmd_status = "WARN" if (n_casts and n_casts_ok == 0 and not expected_oom) else "PASS"
    add_check(
        "active_commands_parity",
        cmd_status,
        f"cmdsAccepted={n_cmds_ok}/{len(n_cmds)}, castsAccepted={n_casts_ok}/{len(n_casts)}, playerArmy={s_own0}->{e_own0}"
        + (" (0-mana start, matches Wine)" if expected_oom else ""),
        {
            "commandsAccepted": n_cmds_ok,
            "commandsTotal": len(n_cmds),
            "castsAccepted": n_casts_ok,
            "castsTotal": len(n_casts),
            "playerArmyStart": s_own0,
            "playerArmyEnd": e_own0,
            "expectedOom": expected_oom,
        },
    )

    # 8. Flagship objective-milestone assertions (doors, portals, diplomacy flips, no EVT refire)
    if objective_checks:
        obj_issues: list[str] = []
        obj_notes: list[str] = []
        prior_evts = set((wine_win or {}).get("priorCompletedEvts") or [])
        n_win_evts = set(native_evts)
        dip_info = native_rep.get("diplomacy") or {}
        start_hostile = {
            tuple(sorted(p.lower().split(":", 1)))
            for p in (dip_info.get("startHostile") or [])
            if ":" in p
        }

        def _norm_pair(pair_str: str) -> tuple[str, ...]:
            parts = pair_str.lower().split(":", 1)
            return tuple(sorted(parts))

        if "minRestoredOpenDoors" in objective_checks:
            want = int(objective_checks["minRestoredOpenDoors"])
            got = int(imp.get("restoredOpenDoors", 0))
            if got < want:
                obj_issues.append(f"restoredOpenDoors={got} < {want}")
            else:
                obj_notes.append(f"openDoors={got}")
        if "minRestoredPortals" in objective_checks:
            want = int(objective_checks["minRestoredPortals"])
            got = int(imp.get("restoredPortals", 0))
            if got < want:
                obj_issues.append(f"restoredPortals={got} < {want}")
            else:
                obj_notes.append(f"portals={got}")
        if "minRestoredWizards" in objective_checks:
            want = int(objective_checks["minRestoredWizards"])
            got = int(imp.get("restoredWizards", 0))
            if got < want:
                obj_issues.append(f"restoredWizards={got} < {want}")
            else:
                obj_notes.append(f"wizards={got}")
        if "minRestoredDiplomacyPairs" in objective_checks:
            want = int(objective_checks["minRestoredDiplomacyPairs"])
            got = int(imp.get("restoredDiplomacyPairs", 0))
            if got < want:
                obj_issues.append(f"restoredDiplomacyPairs={got} < {want}")
            else:
                obj_notes.append(f"dipPairs={got}")
        if "minCompletedEvents" in objective_checks:
            want = int(objective_checks["minCompletedEvents"])
            got = int(imp.get("restoredCompletedEvents", 0))
            if got < want:
                obj_issues.append(f"restoredCompletedEvents={got} < {want}")
            else:
                obj_notes.append(f"doneEvts={got}")
        if "expectStartFriendlyPair" in objective_checks:
            pair_s = str(objective_checks["expectStartFriendlyPair"])
            if _norm_pair(pair_s) in start_hostile:
                obj_issues.append(f"expected {pair_s} friendly at save start, got hostile")
            else:
                obj_notes.append(f"friendly({pair_s})")
        if "expectHostilePairIfPriorEvt" in objective_checks:
            ev_id, pair_s = objective_checks["expectHostilePairIfPriorEvt"]
            ev_id = int(ev_id)
            if ev_id in prior_evts:
                if _norm_pair(str(pair_s)) not in start_hostile:
                    obj_issues.append(
                        f"Wine fired EVT {ev_id} before save, expected {pair_s} hostile on restore"
                    )
                else:
                    obj_notes.append(f"flippedHostile({pair_s}, EVT {ev_id})")
            else:
                obj_notes.append(f"EVT {ev_id} not yet prior")
        if "forbidRefireEvtsIfPrior" in objective_checks:
            refired = [
                int(e)
                for e in objective_checks["forbidRefireEvtsIfPrior"]
                if int(e) in prior_evts and int(e) in n_win_evts
            ]
            if refired:
                obj_issues.append(f"prior Wine events re-fired after .sav restore: {refired}")
            else:
                obj_notes.append("noPriorRefire")

        add_check(
            "objective_state_parity",
            "FAIL" if obj_issues else "PASS",
            "; ".join(obj_issues) if obj_issues else (", ".join(obj_notes) or "ok"),
            {
                "objectiveChecks": objective_checks,
                "issues": obj_issues,
                "notes": obj_notes,
            },
        )

    fail_count = sum(1 for c in checks if c["status"] == "FAIL")
    warn_count = sum(1 for c in checks if c["status"] == "WARN")
    return {
        "ok": fail_count == 0,
        "failCount": fail_count,
        "warnCount": warn_count,
        "checks": checks,
    }


def run_native_sav_roundtrip(
    *,
    clean_dir: Path | None,
    dump_bin: Path | None,
    sav_path: Path,
    realm: str | None = None,
    region_id: int | None = None,
    difficulty: int | None = None,
    step_a: int = 40,
    step_b: int = 20,
    chaos_spells: bool = False,
    reload_every: int = 7,
    chaos_seed: int = 20261224,
    windup: int = 0,
) -> dict[str, Any]:
    bin_path = v4.resolve_native_dump_binary(dump_bin)
    media = v4.resolve_media_dir(clean_dir, "game-clean")
    with tempfile.TemporaryDirectory(prefix="native-sav-roundtrip-") as tmp:
        out_json = Path(tmp) / "roundtrip.json"
        cmd = [
            str(bin_path),
            "--sav-roundtrip-stress",
            str(media),
            "--sav",
            str(sav_path),
            "--step-a",
            str(step_a),
            "--step-b",
            str(step_b),
            "--out",
            str(out_json),
        ]
        if chaos_spells:
            cmd += [
                "--chaos-spells",
                "--reload-every",
                str(reload_every),
                "--chaos-seed",
                str(chaos_seed),
                "--windup",
                str(windup),
            ]
        if realm is not None:
            cmd += ["--realm", realm]
        if region_id is not None:
            cmd += ["--region", str(region_id)]
        if difficulty is not None:
            cmd += ["--difficulty", str(difficulty)]
        proc = subprocess.run(cmd, capture_output=True, text=True)
        if out_json.is_file():
            res = json.loads(out_json.read_text())
            if proc.returncode != 0 and res.get("ok", True):
                res["ok"] = False
                res.setdefault("diffs", []).append(proc.stderr.strip() or f"exit={proc.returncode}")
            return res
        return {
            "mode": "sav_roundtrip_stress",
            "ok": False,
            "savPath": str(sav_path),
            "realm": realm or "",
            "regionId": region_id or 0,
            "diffs": [proc.stderr.strip() or proc.stdout.strip() or f"exit={proc.returncode}"],
        }


def run_roundtrip_sweep(
    sav_roots: list[Path],
    *,
    clean_dir: Path | None,
    dump_bin: Path | None,
    step_a: int = 40,
    step_b: int = 20,
    chaos_spells: bool = False,
    reload_every: int = 7,
    chaos_seed: int = 20261224,
    windup: int = 0,
) -> dict[str, Any]:
    items: list[tuple[Path, str | None, int | None, int | None]] = []
    def _meta_for_sav(sav: Path) -> tuple[Path, str | None, int | None, int | None]:
        realm: str | None = None
        region_id: int | None = None
        difficulty: int | None = None
        manifest_path = sav.parent.parent / "manifest.json"
        if manifest_path.is_file():
            try:
                m = json.loads(manifest_path.read_text())
                realm = m.get("realm")
                region_id = int(m["regionId"]) if "regionId" in m else None
                difficulty = int(m["difficulty"]) if "difficulty" in m else None
            except Exception:
                pass
        return (sav, realm, region_id, difficulty)

    for root in sav_roots:
        if root.is_file() and root.suffix.lower() == ".sav":
            items.append(_meta_for_sav(root))
            continue
        if not root.is_dir():
            continue
        for sav in sorted(root.rglob("*.sav")):
            items.append(_meta_for_sav(sav))
    results: list[dict[str, Any]] = []
    for sav, realm, region_id, difficulty in items:
        res = run_native_sav_roundtrip(
            clean_dir=clean_dir,
            dump_bin=dump_bin,
            sav_path=sav,
            realm=realm,
            region_id=region_id,
            difficulty=difficulty,
            step_a=step_a,
            step_b=step_b,
            chaos_spells=chaos_spells,
            reload_every=reload_every,
            chaos_seed=chaos_seed,
            windup=windup,
        )
        results.append(res)
    passed = sum(1 for r in results if r.get("ok"))
    byte_exact = sum(1 for r in results if r.get("byteExactFinalCheckpoint"))
    return {
        "ok": bool(results) and passed == len(results),
        "total": len(results),
        "passed": passed,
        "failed": len(results) - passed,
        "byteExact": byte_exact,
        "results": results,
    }


def run_native_sav_replay(
    *,
    clean_dir: Path | None,
    dump_bin: Path | None,
    sav_path: Path,
    realm: str | None,
    region_id: int | None,
    difficulty: int | None,
    ticks: int,
    command_script: str | None,
) -> dict[str, Any]:
    bin_path = v4.resolve_native_dump_binary(dump_bin)
    media = v4.resolve_media_dir(clean_dir, "game-clean")
    with tempfile.TemporaryDirectory(prefix="native-sav-replay-") as tmp:
        tp = Path(tmp)
        out_json = tp / "sav_replay.json"
        cmd = [
            str(bin_path),
            "--sav-replay",
            str(media),
            "--sav",
            str(sav_path),
            "--ticks",
            str(ticks),
            "--out",
            str(out_json),
        ]
        if realm is not None:
            cmd += ["--realm", realm]
        if region_id is not None:
            cmd += ["--region", str(region_id)]
        if difficulty is not None:
            cmd += ["--difficulty", str(difficulty)]
        if command_script:
            cpath = tp / "commands.txt"
            cpath.write_text(command_script, encoding="ascii")
            cmd += ["--commands", str(cpath)]
        subprocess.run(cmd, check=True)
        return json.loads(out_json.read_text())


def _find_region_init_layout(
    spec: MilestoneRegionSpec, clean_dir: Path | None, dump_bin: Path | None
) -> dict[str, Any]:
    init = v4.run_native_init_dump(
        clean_dir=clean_dir,
        dump_bin=dump_bin,
        realm=spec.realm,
        region_id=spec.region_id,
        difficulty=spec.difficulty,
        seed=spec.seed,
        dump_tick=1,
    )
    reg = (init.get("regions") or [{}])[0]
    dims = [int(d) for d in ((reg.get("header") or {}).get("mapDims") or [64, 64, 16])]
    player_cell = (8, 8, 2)
    player_owner = 0
    creatures = reg.get("creatures") or []
    for cr in creatures:
        if int(cr.get("slot", -1)) == 0:
            c = cr.get("cell") or [8, 8, 2]
            player_cell = (int(c[0]), int(c[1]), int(c[2]))
            player_owner = int(cr.get("owner", 0))
            break
    nearest_hostile = None
    best_hd = 10**9
    for cr in creatures:
        if int(cr.get("slot", -1)) == 0 or int(cr.get("hp", 0)) <= 0:
            continue
        if int(cr.get("species", 0)) == 27 or int(cr.get("owner", 0)) == player_owner:
            continue
        c = cr.get("cell") or [0, 0, 0]
        d = max(abs(int(c[0]) - player_cell[0]), abs(int(c[1]) - player_cell[1]))
        if d < best_hd:
            best_hd = d
            nearest_hostile = (int(c[0]), int(c[1]), int(c[2]))
    nearest_pop = None
    best_pd = 10**9
    for pp in reg.get("powerPoints") or []:
        if len(pp) >= 3:
            d = max(abs(int(pp[0]) - player_cell[0]), abs(int(pp[1]) - player_cell[1]))
            if d < best_pd:
                best_pd = d
                nearest_pop = (int(pp[0]), int(pp[1]), int(pp[2]))
    return {
        "playerCell": player_cell,
        "mapDims": dims,
        "nearestHostileCell": nearest_hostile,
        "nearestPopCell": nearest_pop,
        "areas": reg.get("areas") or {},
        "doors": reg.get("doors") or [],
    }


def capture_wine_milestones_for_region(
    spec: MilestoneRegionSpec,
    *,
    out_dir: Path,
    milestone_ticks: list[int],
    quiet_wait: int,
    window_ticks: int,
    profile: str,
    clean_dir: Path | None,
    nocd_dir: Path | None,
    dump_bin: Path | None,
    timeout_s: int,
) -> dict[str, Any]:
    reg_dir = out_dir / spec.key
    sav_dir = reg_dir / "saves"
    reg_dir.mkdir(parents=True, exist_ok=True)
    sav_dir.mkdir(parents=True, exist_ok=True)

    eff_milestones = list(spec.milestone_ticks_override) if spec.milestone_ticks_override else milestone_ticks
    eff_quiet_wait = spec.quiet_wait_override if spec.quiet_wait_override is not None else quiet_wait
    eff_window_ticks = spec.window_ticks_override if spec.window_ticks_override is not None else window_ticks

    layout = _find_region_init_layout(spec, clean_dir, dump_bin)
    player_cell = layout["playerCell"]
    map_dims = layout["mapDims"]
    cmd_script, scheduled = build_wine_command_script(
        spec,
        player_cell=player_cell,
        map_dims=map_dims,
        milestone_ticks=eff_milestones,
        quiet_wait=eff_quiet_wait,
        window_ticks=eff_window_ticks,
        profile=profile,
        nearest_hostile_cell=layout["nearestHostileCell"],
        nearest_pop_cell=layout["nearestPopCell"],
        areas=layout.get("areas"),
    )
    (reg_dir / "wine_commands.txt").write_text(cmd_script, encoding="ascii")

    last_start = eff_milestones[-1] + max(2, eff_quiet_wait + 2)
    stop_tick = last_start + eff_window_ticks + 2

    wine_trace = v4.run_wine_pe32_headless(
        name=f"ms-{spec.key}",
        realm=spec.realm,
        region_id=spec.region_id,
        difficulty=spec.difficulty,
        nocd_dir=nocd_dir,
        prng_seed=spec.seed,
        command_script=cmd_script,
        auto_dismiss_dialogue=True,
        save_out_dir=sav_dir,
        stop_tick=stop_tick,
        timeout_s=max(1, min(120, int(timeout_s))),
    )
    (reg_dir / "wine_trace.json").write_text(json.dumps(wine_trace, indent=2) + "\n")

    # Map actual save ticks from REC_CMD_INJECTED (kind == "save")
    save_records: dict[int, dict[str, Any]] = {}
    for cmd in wine_trace.get("commandsInjected") or []:
        if cmd.get("kind") == "save":
            slot_id = int(cmd.get("a0", 0))
            save_records[slot_id] = {
                "actualTick": int(cmd.get("tick", 0)),
                "inFlightProjectiles": int(cmd.get("a1", 0)),
                "accepted": bool(cmd.get("accepted", False)),
            }

    manifest = {
        "tier": spec.tier,
        "realm": spec.realm,
        "regionId": spec.region_id,
        "name": spec.name,
        "focus": spec.focus,
        "difficulty": spec.difficulty,
        "seed": spec.seed,
        "playerInitCell": list(player_cell),
        "mapDims": map_dims,
        "stopTick": stop_tick,
        "milestones": [],
    }
    for entry in scheduled:
        slot_id = int(entry["slotId"])
        srec = save_records.get(slot_id, {})
        actual_tick = int(srec.get("actualTick", entry["requestedSaveTick"]))
        sav_file = sav_dir / f"ms_{slot_id}.sav"
        manifest["milestones"].append(
            {
                **entry,
                "actualSaveTick": actual_tick,
                "inFlightProjectiles": int(srec.get("inFlightProjectiles", -1)),
                "saveAccepted": bool(srec.get("accepted", False)) and sav_file.is_file(),
                "savFile": f"saves/ms_{slot_id}.sav" if sav_file.is_file() else "",
            }
        )
    (reg_dir / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return manifest


def verify_cached_region(
    spec: MilestoneRegionSpec,
    *,
    out_dir: Path,
    clean_dir: Path | None,
    dump_bin: Path | None,
) -> dict[str, Any]:
    reg_dir = out_dir / spec.key
    manifest_path = reg_dir / "manifest.json"
    wine_trace_path = reg_dir / "wine_trace.json"
    if not manifest_path.is_file() or not wine_trace_path.is_file():
        return {
            "region": spec.key,
            "tier": spec.tier,
            "name": spec.name,
            "ok": False,
            "error": f"Missing cached Wine milestone data in {reg_dir}; run 'run' subcommand first",
            "milestones": [],
        }

    manifest = json.loads(manifest_path.read_text())
    wine_trace = json.loads(wine_trace_path.read_text())
    ms_results: list[dict[str, Any]] = []
    region_ok = True

    for ms in manifest.get("milestones") or []:
        slot_id = int(ms["slotId"])
        sav_str = ms.get("savFile") or ""
        cand_local = reg_dir / "saves" / f"ms_{slot_id}.sav"
        if sav_str:
            p_cand = Path(sav_str)
            if not p_cand.is_absolute():
                p_cand = reg_dir / p_cand
            sav_path = p_cand if p_cand.is_file() else cand_local
        else:
            sav_path = cand_local
        actual_tick = int(ms.get("actualSaveTick", ms["requestedSaveTick"]))
        window_ticks = int(ms.get("windowTicks", 120))
        if not sav_path.is_file():
            region_ok = False
            ms_results.append(
                {
                    "slotId": slot_id,
                    "actualSaveTick": actual_tick,
                    "ok": False,
                    "error": f"Missing retail .sav file: {sav_path}",
                }
            )
            continue

        rebased_script = rebase_window_commands(
            ms.get("commands") or [], actual_tick, window_ticks
        )
        (reg_dir / f"ms_{slot_id}_native_commands.txt").write_text(
            rebased_script, encoding="ascii"
        )
        native_rep = run_native_sav_replay(
            clean_dir=clean_dir,
            dump_bin=dump_bin,
            sav_path=sav_path,
            realm=spec.realm,
            region_id=spec.region_id,
            difficulty=spec.difficulty,
            ticks=window_ticks,
            command_script=rebased_script,
        )
        (reg_dir / f"ms_{slot_id}_native_replay.json").write_text(
            json.dumps(native_rep, indent=2) + "\n"
        )
        wine_win = extract_wine_window_summary(
            wine_trace, actual_tick, actual_tick + window_ticks
        )
        ms_obj_checks = ms.get("objectiveChecks") or (
            dict(spec.objective_slot_checks[slot_id])
            if ms.get("profile") == "objectives" and slot_id < len(spec.objective_slot_checks)
            else None
        )
        eval_res = evaluate_semantic_assertions(
            wine_win, native_rep, objective_checks=ms_obj_checks
        )
        if not eval_res["ok"]:
            region_ok = False
        ms_results.append(
            {
                "slotId": slot_id,
                "savFile": str(sav_path),
                "requestedSaveTick": int(ms["requestedSaveTick"]),
                "actualSaveTick": actual_tick,
                "inFlightProjectiles": int(ms.get("inFlightProjectiles", -1)),
                "windowTicks": window_ticks,
                "wineWindow": wine_win,
                "savImport": native_rep.get("savImport"),
                "evaluation": eval_res,
                "ok": eval_res["ok"],
            }
        )

    report = {
        "region": spec.key,
        "tier": spec.tier,
        "realm": spec.realm,
        "regionId": spec.region_id,
        "name": spec.name,
        "focus": spec.focus,
        "ok": region_ok and bool(ms_results),
        "milestones": ms_results,
    }
    (reg_dir / "semantic_report.json").write_text(json.dumps(report, indent=2) + "\n")
    return report


def print_summary(reports: list[dict[str, Any]]) -> None:
    print("\n=== MILESTONE .SAV SEMANTIC VERIFICATION SUMMARY ===")
    total_ms = 0
    passed_ms = 0
    warn_ms = 0
    for rep in reports:
        tag = "PASS" if rep.get("ok") else "FAIL"
        print(f"[{tag}] T{rep.get('tier', 0)} {rep['region']:<12} ({rep.get('name', '')})")
        if rep.get("error"):
            print(f"       ERROR: {rep['error']}")
            continue
        for ms in rep.get("milestones") or []:
            total_ms += 1
            ev = ms.get("evaluation") or {}
            if ms.get("ok"):
                passed_ms += 1
            if int(ev.get("warnCount", 0)) > 0:
                warn_ms += 1
            ms_tag = "PASS" if ms.get("ok") else "FAIL"
            warns = int(ev.get("warnCount", 0))
            fails = int(ev.get("failCount", 0))
            print(
                f"       ms_{ms['slotId']} @tick={ms.get('actualSaveTick')} "
                f"(inflight={ms.get('inFlightProjectiles', -1)}, win={ms.get('windowTicks')}t): "
                f"{ms_tag} (fails={fails}, warns={warns})"
            )
            for chk in ev.get("checks") or []:
                if chk["status"] != "PASS":
                    print(f"         - [{chk['status']}] {chk['name']}: {chk['detail']}")
    regions_ok = sum(1 for r in reports if r.get("ok"))
    print(
        f"\nTOTAL: regions={regions_ok}/{len(reports)} passed, "
        f"milestones={passed_ms}/{total_ms} passed ({warn_ms} with semantic warnings)\n"
    )


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(
        description="Milestone .sav checkpoints + semantic assertions (Chaos.exe vs Pure Native)"
    )
    sub = ap.add_subparsers(dest="cmd", required=True)

    for sub_name in ("run", "diff"):
        sp = sub.add_parser(sub_name)
        sp.add_argument("--tier", default="all", choices=("1", "2", "all", "objectives"))
        sp.add_argument("--regions", default=None, help="Override regions, e.g. Greek:12,Medieval:15")
        sp.add_argument("--out", type=Path, default=Path("working/milestone-sav"))
        sp.add_argument("--clean-dir", type=Path, default=None)
        sp.add_argument("--dump-bin", type=Path, default=None)
        if sub_name == "run":
            sp.add_argument("--nocd-dir", type=Path, default=None)
            sp.add_argument(
                "--milestones",
                default="25,240",
                help="Comma-separated earliest tick(s) for quiet milestone saves (default: 25,240)",
            )
            sp.add_argument(
                "--quiet-wait",
                type=int,
                default=35,
                help="Max ticks to wait for 0 in-flight projectiles before saving (default: 35)",
            )
            sp.add_argument(
                "--window-ticks",
                type=int,
                default=120,
                help="Replay window length after each milestone save (default: 120)",
            )
            sp.add_argument(
                "--profile",
                default="active",
                choices=("active", "walk", "objectives"),
                help="Action profile: 'active', 'walk', or 'objectives' (flagship doors/bosses/diplomacy/portals)",
            )
            sp.add_argument("--timeout", type=int, default=120, help="Wine run timeout in seconds (1..120)")
            sp.add_argument("--workers", type=int, default=1, help="Parallel Wine workers (1..2)")

    rp = sub.add_parser("replay-sav", help="Replay any organic retail .sav file in Pure Native")
    rp.add_argument("--sav", type=Path, required=True)
    rp.add_argument("--realm", default=None)
    rp.add_argument("--region", type=int, default=None)
    rp.add_argument("--difficulty", type=int, default=None)
    rp.add_argument("--ticks", type=int, default=120)
    rp.add_argument("--commands", type=Path, default=None)
    rp.add_argument("--clean-dir", type=Path, default=None)
    rp.add_argument("--dump-bin", type=Path, default=None)
    rp.add_argument("--out", type=Path, default=None)

    rt = sub.add_parser(
        "roundtrip",
        help="Offline checkpoint round-trip stress (import->resume->stepA->export->resume->stepB vs continuous)",
    )
    rt.add_argument(
        "--roots",
        type=Path,
        nargs="+",
        default=[Path("working/milestone-sav"), Path("working/milestone-sav-objectives")],
        help="Directories or .sav files to sweep",
    )
    rt.add_argument("--step-a", type=int, default=40)
    rt.add_argument("--step-b", type=int, default=20)
    rt.add_argument("--chaos-spells", action="store_true", help="Cast all 73 playable spells & reload mid-flight")
    rt.add_argument("--reload-every", type=int, default=7, help="Cold reload cadence in --chaos-spells mode")
    rt.add_argument("--chaos-seed", type=int, default=20261224)
    rt.add_argument("--windup", type=int, default=0, help="Cast windup ticks in --chaos-spells mode")
    rt.add_argument("--clean-dir", type=Path, default=None)
    rt.add_argument("--dump-bin", type=Path, default=None)
    rt.add_argument("--out", type=Path, default=None)

    args = ap.parse_args(argv)

    if args.cmd == "roundtrip":
        summary = run_roundtrip_sweep(
            list(args.roots),
            clean_dir=args.clean_dir,
            dump_bin=args.dump_bin,
            step_a=args.step_a,
            step_b=args.step_b,
            chaos_spells=args.chaos_spells,
            reload_every=args.reload_every,
            chaos_seed=args.chaos_seed,
            windup=args.windup,
        )
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(json.dumps(summary, indent=2) + "\n")
        print("\n=== OFFLINE .SAV CHECKPOINT ROUND-TRIP STRESS SUMMARY ===")
        for r in summary["results"]:
            tag = "PASS" if r.get("ok") else "FAIL"
            be = "BYTE-EXACT" if r.get("byteExactFinalCheckpoint") else "DIFF"
            extra = (
                f", casts={r.get('chaosCastsAccepted', 0)}, distinct={r.get('chaosSpellsDistinct', 0)}, "
                f"reloads={r.get('midReloads', 0)}(midFlight={r.get('midFlightActiveReloads', 0)})"
                if r.get("chaosSpells")
                else ""
            )
            print(
                f"[{tag}] {r.get('realm', '?')}_R{r.get('regionId', '?')} "
                f"{Path(r['savPath']).name} ({be}, cp1={r.get('cp1Bytes', 0)}B, "
                f"cp2={r.get('cp2Bytes', 0)}B, tick={r.get('finalSimTick', 0)}{extra})"
            )
            for d in r.get("diffs") or []:
                print(f"       - {d}")
        print(
            f"\nTOTAL: {summary['passed']}/{summary['total']} passed "
            f"(byteExact={summary['byteExact']}/{summary['total']})\n"
        )
        return 0 if summary["ok"] else 1

    if args.cmd == "replay-sav":
        cmd_text = args.commands.read_text(encoding="ascii") if args.commands else None
        native_rep = run_native_sav_replay(
            clean_dir=args.clean_dir,
            dump_bin=args.dump_bin,
            sav_path=args.sav,
            realm=args.realm,
            region_id=args.region,
            difficulty=args.difficulty,
            ticks=args.ticks,
            command_script=cmd_text,
        )
        eval_res = evaluate_semantic_assertions(None, native_rep)
        payload = {"replay": native_rep, "evaluation": eval_res}
        if args.out:
            args.out.parent.mkdir(parents=True, exist_ok=True)
            args.out.write_text(json.dumps(payload, indent=2) + "\n")
        print(json.dumps(eval_res, indent=2))
        return 0 if eval_res["ok"] else 1

    eff_profile = getattr(args, "profile", "objectives" if args.tier == "objectives" else "active")
    if args.tier == "objectives" and args.cmd == "run" and eff_profile == "active":
        eff_profile = "objectives"
    specs = resolve_region_specs(args.tier, args.regions, profile=eff_profile)
    args.out.mkdir(parents=True, exist_ok=True)

    if args.cmd == "run":
        milestone_ticks = [int(t.strip()) for t in args.milestones.split(",") if t.strip()]
        if not milestone_ticks:
            raise ValueError("--milestones must specify at least one tick")
        milestone_ticks.sort()

        def _do_one(sp: MilestoneRegionSpec) -> dict[str, Any]:
            try:
                capture_wine_milestones_for_region(
                    sp,
                    out_dir=args.out,
                    milestone_ticks=milestone_ticks,
                    quiet_wait=args.quiet_wait,
                    window_ticks=args.window_ticks,
                    profile=eff_profile,
                    clean_dir=args.clean_dir,
                    nocd_dir=args.nocd_dir,
                    dump_bin=args.dump_bin,
                    timeout_s=args.timeout,
                )
                return verify_cached_region(
                    sp, out_dir=args.out, clean_dir=args.clean_dir, dump_bin=args.dump_bin
                )
            except Exception as ex:
                return {
                    "region": sp.key,
                    "tier": sp.tier,
                    "name": sp.name,
                    "ok": False,
                    "error": str(ex),
                    "milestones": [],
                }

        reports: list[dict[str, Any]] = []
        workers = max(1, min(2, int(args.workers)))
        if workers > 1 and len(specs) > 1:
            with ThreadPoolExecutor(max_workers=workers) as pool:
                futs = {pool.submit(_do_one, sp): sp for sp in specs}
                by_key: dict[str, dict[str, Any]] = {}
                for fut in as_completed(futs):
                    r = fut.result()
                    by_key[r["region"]] = r
                reports = [by_key[sp.key] for sp in specs]
        else:
            for sp in specs:
                reports.append(_do_one(sp))
    else:
        reports = [
            verify_cached_region(
                sp, out_dir=args.out, clean_dir=args.clean_dir, dump_bin=args.dump_bin
            )
            for sp in specs
        ]

    (args.out / "summary.json").write_text(json.dumps(reports, indent=2) + "\n")
    print_summary(reports)
    return 0 if all(r.get("ok") for r in reports) else 1


if __name__ == "__main__":
    raise SystemExit(main())
