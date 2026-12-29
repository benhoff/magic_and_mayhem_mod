#!/usr/bin/env python3
"""Differential Command-Stream Fuzzer & Delta-Minimizer for Chaos.exe vs Native.

Builds directly on tools/pe32_oracle_v4.py and tools/verify-pe32-micro-diff.py:
  - Generates deterministic, PRNG-seeded multi-unit / multi-spell interactive
    command streams (move, stop, attack, retarget, cast across summons, direct
    projectiles, AoE/totems, buffs, debuffs, terrain edits, teleport, self-forms)
    and high-yield compound motifs (cast-during-move, buff-mid-combat,
    double-cast cooldown, debuff+disenchant, retarget-mid-motion, etc.).
  - Runs paired Wine (Chaos.exe + MnmOracle.dll v4) and Native
    (native-pe32-parity-dump --micro-diff) executions with identical R250 PRNG
    seeds and exact per-tick / per-actor / per-field comparison (--compare-fine).
  - Automatically delta-minimizes any failing stream to the shortest tick window
    and smallest subset of commands that still reproduces the divergence.

Usage:
  python3 -B tools/fuzz-pe32-micro-diff.py run --count 10 --start-seed 100 --out working/pe32-fuzz
  python3 -B tools/fuzz-pe32-micro-diff.py run --suite motifs --minimize --out working/pe32-fuzz
  python3 -B tools/fuzz-pe32-micro-diff.py native-only --count 20 --out working/pe32-fuzz-native
"""
from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import random
import re
import subprocess
import sys
import tempfile
from typing import Callable

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402
import importlib.util  # noqa: E402


def _ensure_local_storage_policy() -> None:
    """Default MNM_WORKING_STORAGE_POLICY to main checkout's storage-policy-local.json when present."""
    if os.environ.get("MNM_WORKING_STORAGE_POLICY"):
        return
    candidates = [REPO / "working" / "storage-policy-local.json"]
    try:
        common = subprocess.check_output(
            ["git", "rev-parse", "--git-common-dir"], cwd=REPO, text=True, stderr=subprocess.DEVNULL
        ).strip()
        if common:
            common_path = (REPO / common).resolve()
            candidates.append(common_path.parent / "working" / "storage-policy-local.json")
    except Exception:
        pass
    for p in candidates:
        if p.is_file():
            os.environ["MNM_WORKING_STORAGE_POLICY"] = str(p)
            return


def _load_micro_diff_module():
    spec = importlib.util.spec_from_file_location(
        "verify_pe32_micro_diff", REPO / "tools" / "verify-pe32-micro-diff.py"
    )
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


# ---------------------------------------------------------------------------
# Proven CelticScript1.CFG arenas (exact deterministic deployment in Chaos.exe & Native)
# Cornelius always starts at slot 0, cell (10, 71, 4).
# CF50 Redcap1_1 resolves around (7, 67, 4); CF50 Hermes1 around (11, 64, 4);
# CF52 PoP around (24, 69, 4).
# ---------------------------------------------------------------------------

CORNELIUS_CELL = (10, 71, 4)

# Walkable local tiles near Cornelius (10, 71, 4) and CF50 combat zone.
LOCAL_WALKABLE_TILES: tuple[tuple[int, int, int], ...] = (
    (10, 71, 4),
    (11, 71, 4),
    (12, 71, 4),
    (13, 71, 4),
    (14, 71, 4),
    (9, 71, 4),
    (9, 70, 4),
    (10, 70, 4),
    (11, 70, 4),
    (12, 70, 4),
    (9, 69, 4),
    (10, 69, 4),
    (11, 69, 4),
    (8, 68, 4),
    (9, 68, 4),
    (7, 67, 4),
    (8, 67, 4),
    (9, 67, 4),
    (10, 66, 4),
    (11, 65, 4),
)


@dataclass(frozen=True)
class ArenaSpec:
    name: str
    realm: str
    region_id: int
    player_wzd: str
    script: str
    ally_slots: tuple[int, ...]
    hostile_slots: tuple[int, ...]
    slot_anchor: dict[int, tuple[int, int, int]]
    wizard_cell: tuple[int, int, int] = CORNELIUS_CELL
    walkable_tiles: tuple[tuple[int, int, int], ...] = LOCAL_WALKABLE_TILES
    summon_tiles: tuple[tuple[int, int, int], ...] = (
        (12, 71, 4),
        (11, 70, 4),
        (9, 70, 4),
        (13, 71, 4),
    )
    ground_tiles: tuple[tuple[int, int, int], ...] = (
        (8, 67, 4),
        (9, 69, 4),
        (11, 65, 4),
        (12, 71, 4),
        (13, 71, 4),
    )
    artifact_tiles: tuple[tuple[int, int, int], ...] = ()
    ai_duel: bool = False
    exact_opening_ticks: int = 0
    fixed_map_seed: int | None = None
    auto_dismiss_dialogue: bool = False


ARENAS: dict[str, ArenaSpec] = {
    "skirmish_mixed": ArenaSpec(
        name="skirmish_mixed",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Redcap near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzAlly1
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy allied Brownie near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzAlly2
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 1

[EVENT_3]
COMMENT = Deploy hostile Redcap nearby
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzFoe1
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10

[EVENT_4]
COMMENT = Deploy hostile Brownie nearby
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzFoe2
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 1
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
        },
    ),
    "spell_combo_lab": ArenaSpec(
        name="spell_combo_lab",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Hero (tough melee) near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = LabAllyHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 5

[EVENT_2]
COMMENT = Deploy hostile Troll (tough target for spell stacking)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = LabFoeTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 21

[EVENT_3]
COMMENT = Deploy hostile Griffin (airborne flying creature target)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = LabFoeGriffin
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 4
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
        },
    ),
    "crowd_ranged_flyer": ArenaSpec(
        name="crowd_ranged_flyer",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Centaur (ranged spear, 2x2)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzCentaur
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 2

[EVENT_2]
COMMENT = Deploy allied Griffin (flyer)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzGriffin
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 12

[EVENT_3]
COMMENT = Deploy hostile Manticore (ranged quill, flyer)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzManticore
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 9

[EVENT_4]
COMMENT = Deploy hostile Black Dog (gaze)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzBlackDog
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 8
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (9, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
        },
    ),
    "undead_necro_clash": ArenaSpec(
        name="undead_necro_clash",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Vampire (undead flyer)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzVampire
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 12

[EVENT_2]
COMMENT = Deploy allied Wraith (undead)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzWraith
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 13

[EVENT_3]
COMMENT = Deploy hostile Dragon (2x2 flying fire breath)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 18

[EVENT_4]
COMMENT = Deploy hostile Zombie (undead)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzZombie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 14
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
        },
    ),
    "ranged_status_storm": ArenaSpec(
        name="ranged_status_storm",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Elf (ranged bow)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzElf
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 3

[EVENT_2]
COMMENT = Deploy allied Skeleton (undead)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzSkel
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 11

[EVENT_3]
COMMENT = Deploy hostile Basilisk (petrify gaze)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzBasilisk
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 16

[EVENT_4]
COMMENT = Deploy hostile Troll (high HP tank)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FuzzTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
        },
    ),
    "medieval1_carbonek_castle": ArenaSpec(
        name="medieval1_carbonek_castle",
        realm="Medieval",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Hero next to Cornelius on Carbonek terrace (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedAllyHero
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 5

[EVENT_2]
COMMENT = Deploy hostile Skeleton at M101 Deploy Lucan on castle courtyard (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedFoeSkel
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M101 Deploy Lucan
CreatureType = 11

[EVENT_3]
COMMENT = Deploy hostile Griffin at M101 Deploy Lucan (flyer on multi-Z castle)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedFoeGriffin
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M101 Deploy Lucan
CreatureType = 4
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3),
        slot_anchor={
            0: (49, 76, 6),
            1: (50, 76, 6),
            2: (48, 73, 6),
            3: (49, 73, 6),
        },
        wizard_cell=(49, 76, 6),
        walkable_tiles=(
            (49, 76, 6),
            (50, 76, 6),
            (49, 75, 6),
            (49, 74, 6),
            (49, 73, 6),
            (49, 72, 6),
            (48, 75, 6),
            (48, 74, 6),
            (48, 73, 6),
            (50, 75, 6),
        ),
        summon_tiles=((49, 74, 6), (48, 75, 6), (50, 75, 6), (49, 73, 6)),
        ground_tiles=((48, 73, 6), (49, 73, 6), (49, 72, 6), (48, 74, 6)),
    ),
    "greek8_colchis_doors": ArenaSpec(
        name="greek8_colchis_doors",
        realm="Greek",
        region_id=8,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy friendly Brownie inside GP02 Lucan cell (behind locked door)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CellRunner
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP02 Lucan deployment
CreatureType = 1

[EVENT_2]
COMMENT = Deploy hostile Manticore (native Greek R8 species) next to Cornelius in Colchis Palace courtyard (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PalaceGuard
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = WANDERING
Temporary = True
CreatureType = 9

[EVENT_3]
COMMENT = Open GP02 Lucan cell door at tick 10 via EVT TRAP DESTRUCTION
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 10
TrapTargetLocation = GP02 Lucan cell door
TrapTarget = LOCATION
TerrainEvent = DESTRUCTION
""",
        ally_slots=(0, 1),
        hostile_slots=(2,),
        slot_anchor={
            0: (18, 59, 6),
            1: (8, 53, 7),
            2: (19, 59, 6),
        },
        wizard_cell=(18, 59, 6),
        walkable_tiles=(
            (18, 59, 6),
            (18, 58, 6),
            (18, 57, 6),
            (18, 56, 6),
            (18, 55, 6),
            (17, 57, 6),
            (19, 57, 6),
            (8, 53, 7),
            (8, 51, 7),
            (8, 48, 7),
        ),
        summon_tiles=((18, 57, 6), (17, 58, 6), (19, 58, 6), (18, 56, 6)),
        ground_tiles=((18, 55, 6), (17, 56, 6), (19, 59, 6), (8, 48, 7)),
    ),
    "celtic1_river_bridge_hazards": ArenaSpec(
        name="celtic1_river_bridge_hazards",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Redcap on CF52 Place of Power (mana regen + high ground)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PopGuard
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 10

[EVENT_2]
COMMENT = Deploy hostile Brownie on destructible river bridge (WaterLevel=3)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BridgeBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF52 Bridge Collapse1
CreatureType = 1

[EVENT_3]
COMMENT = Deploy hostile Redcap near CF50 Hermes1 within Cornelius cast range
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RiverFoe
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10

[EVENT_4]
COMMENT = Destroy bridge tiles at tick 12 so BridgeBrownie drops into river water
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 12
TrapTargetLocation = CF52 Bridge Collapse1
TerrainEvent = DESTRUCTION
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3),
        slot_anchor={
            0: (10, 71, 4),
            1: (23, 57, 6),
            2: (30, 52, 4),
            3: (11, 64, 4),
        },
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES + ((23, 57, 6), (24, 57, 6), (22, 57, 6)),
    ),
    "celtic1_artifact_courier_clash": ArenaSpec(
        name="celtic1_artifact_courier_clash",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy full-HP allied Redcap courier 3 tiles from Fruit at (14,53,4)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CourierRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF51 Tutorial 5
CreatureType = 10

[EVENT_2]
COMMENT = Deploy hostile Redcap near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ArtifactFoe
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
""",
        ally_slots=(0, 1),
        hostile_slots=(2,),
        slot_anchor={
            0: (10, 71, 4),
            1: (14, 56, 4),
            2: (7, 67, 4),
        },
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES + ((14, 56, 4), (14, 55, 4), (14, 54, 4), (14, 53, 4)),
        artifact_tiles=((14, 53, 4),),
    ),
    "celtic1_enemy_wizard_duel": ArenaSpec(
        name="celtic1_enemy_wizard_duel",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy autonomous hostile enemy AI wizard Camulos within engagement range
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Camulos
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = False
DeploymentLocation = CF50 Hermes1
Wizard = True

[EVENT_2]
COMMENT = Deploy allied Hero escort near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DuelAllyHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 5

[EVENT_3]
COMMENT = Deploy hostile Redcap escort for Camulos
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DuelFoeRedcap
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10
""",
        ally_slots=(0, 2),
        hostile_slots=(1, 3),
        slot_anchor={
            0: (10, 71, 4),
            1: (11, 64, 4),
            2: (7, 67, 4),
            3: (12, 64, 4),
        },
        wizard_cell=(10, 71, 4),
        ai_duel=True,
        exact_opening_ticks=10,
    ),
    "greek1_multi_wizard_duel": ArenaSpec(
        name="greek1_multi_wizard_duel",
        realm="Greek",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied AI wizard Lucan next to Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Lucan
DeploymentType = CHARACTER
DeployedArmy = Lucan
Temporary = True
DeployNextToCharacter = Cornelius
Wizard = True
CanCastOnAllies = True
CreatureType = 24

[EVENT_2]
COMMENT = Deploy hostile AI wizard Odysseus in temple
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Odysseus
DeploymentType = LOCATION
DeployedArmy = Odysseus
Temporary = True
DeploymentLocation = GM00 Odysseus Deploy
Wizard = True

[EVENT_3]
COMMENT = Rush Odysseus with player Redcap 1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RushRedcap1
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GM00 Odysseus Deploy
CreatureType = 10

[EVENT_4]
COMMENT = Rush Odysseus with player Redcap 2
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RushRedcap2
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GM00 Odysseus Deploy
CreatureType = 10
""",
        ally_slots=(0, 3, 4),
        hostile_slots=(1,),
        slot_anchor={
            0: (32, 47, 2),
            1: (12, 10, 7),
            2: (33, 47, 2),
            3: (12, 11, 7),
            4: (13, 10, 7),
        },
        wizard_cell=(32, 47, 2),
        walkable_tiles=(
            (32, 47, 2),
            (32, 48, 2),
            (31, 47, 2),
            (31, 48, 2),
            (32, 46, 2),
            (33, 48, 2),
        ),
        summon_tiles=((31, 47, 2), (32, 48, 2), (31, 48, 2), (33, 48, 2)),
        ground_tiles=((31, 47, 2), (32, 48, 2), (33, 47, 2), (32, 46, 2)),
        ai_duel=True,
        exact_opening_ticks=3,
    ),
    "medieval1_castle_wizard_duel": ArenaSpec(
        name="medieval1_castle_wizard_duel",
        realm="Medieval",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied AI wizard Lucan on Carbonek courtyard
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Lucan
DeploymentType = LOCATION
DeployedArmy = Lucan
Wizard = True
CanCastOnAllies = True
CreatureType = 24
DeploymentLocation = M101 Deploy Lucan

[EVENT_2]
COMMENT = Deploy allied AI wizard Ariadne
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Ariadne
DeploymentType = LOCATION
DeployedArmy = Ariadne
Wizard = True
CanCastOnAllies = True
CreatureType = 25
DeploymentLocation = M101 Deploy Ariadne

[EVENT_3]
COMMENT = Deploy hostile AI wizard Gurgurant wounded at 40% HP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Gurgurant
DeploymentType = LOCATION
DeployedArmy = Gurgurant
Wizard = True
CanCastOnAllies = True
CreatureType = 26
DeploymentLocation = M101 Deploy Apprentice
InitialHealth = 40

[EVENT_4]
COMMENT = Rush Gurgurant with player Troll
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RushTroll
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = M101 Deploy Apprentice
CreatureType = 21
""",
        ally_slots=(0, 4),
        hostile_slots=(3,),
        slot_anchor={
            0: (49, 76, 6),
            1: (48, 73, 6),
            2: (49, 73, 6),
            3: (48, 72, 6),
            4: (49, 72, 6),
        },
        wizard_cell=(49, 76, 6),
        walkable_tiles=(
            (49, 76, 6),
            (50, 76, 6),
            (49, 75, 6),
            (49, 74, 6),
            (48, 75, 6),
            (48, 74, 6),
        ),
        summon_tiles=((49, 74, 6), (48, 75, 6), (50, 75, 6), (49, 75, 6)),
        ground_tiles=((48, 74, 6), (49, 74, 6), (49, 75, 6), (50, 75, 6)),
        ai_duel=True,
        exact_opening_ticks=3,
    ),
    "ranged_ballistic_gallery": ArenaSpec(
        name="ranged_ballistic_gallery",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Elf (SPELL_93 Arrow, direct throw)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GalElf
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 3

[EVENT_2]
COMMENT = Deploy allied Centaur (SPELL_95 Spear, direct throw)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GalCentaur
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 2

[EVENT_3]
COMMENT = Deploy allied Brownie (SPELL_94 Stone, indirect throw)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GalBrownie
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 1

[EVENT_4]
COMMENT = Deploy allied Manticore (SPELL_96 Quill, flying indirect throw)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GalManticore
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 9

[EVENT_5]
COMMENT = Deploy hostile Black Dog (SPELL_97 Hypnotic Gaze)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GalFoeDog
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 8

[EVENT_6]
COMMENT = Deploy hostile Redcap (SPELL_94 Stone)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GalFoeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10

[EVENT_7]
COMMENT = Deploy hostile Troll (durable ranged target)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GalFoeTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21
""",
        ally_slots=(0, 1, 2, 3, 4),
        hostile_slots=(5, 6, 7),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (9, 67, 4),
            4: (7, 68, 4),
            5: (11, 64, 4),
            6: (12, 64, 4),
            7: (11, 65, 4),
        },
    ),
    "champions_and_dragon_clash": ArenaSpec(
        name="champions_and_dragon_clash",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Champion of Law (SPELL_101 Paralysis Ray)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ClashChampLaw
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 20

[EVENT_2]
COMMENT = Deploy allied Griffin (flying melee)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ClashGriffin
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 4

[EVENT_3]
COMMENT = Deploy hostile Champion of Chaos (SPELL_102 Pestilence Bolt)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ClashChampChaos
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 23

[EVENT_4]
COMMENT = Deploy hostile Dragon (SPELL_99 Fire Attack, flying)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ClashDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 18
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
        },
    ),
    "medieval1_castle_ballistic_crossfire": ArenaSpec(
        name="medieval1_castle_ballistic_crossfire",
        realm="Medieval",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Elf on Carbonek terrace (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedCrossElf
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 3

[EVENT_2]
COMMENT = Deploy allied Centaur on Carbonek terrace (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedCrossCentaur
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 2

[EVENT_3]
COMMENT = Deploy hostile Redcap at M101 Deploy Lucan (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedCrossRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M101 Deploy Lucan
CreatureType = 10

[EVENT_4]
COMMENT = Deploy hostile Manticore at M101 Deploy Lucan (flying quill)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedCrossManticore
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M101 Deploy Lucan
CreatureType = 9

[EVENT_5]
COMMENT = Deploy hostile Troll at M101 Deploy Lucan (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedCrossTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M101 Deploy Lucan
CreatureType = 21
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4, 5),
        slot_anchor={
            0: (49, 76, 6),
            1: (50, 76, 6),
            2: (48, 76, 6),
            3: (48, 73, 6),
            4: (49, 73, 6),
            5: (48, 72, 6),
        },
        wizard_cell=(49, 76, 6),
        walkable_tiles=(
            (49, 76, 6),
            (50, 76, 6),
            (49, 75, 6),
            (49, 74, 6),
            (49, 73, 6),
            (49, 72, 6),
            (48, 75, 6),
            (48, 74, 6),
            (48, 73, 6),
            (50, 75, 6),
        ),
        summon_tiles=((49, 74, 6), (48, 75, 6), (50, 75, 6), (49, 73, 6)),
        ground_tiles=((48, 73, 6), (49, 73, 6), (49, 72, 6), (48, 74, 6)),
    ),
    "celtic1_difficulty_gated_skirmish": ArenaSpec(
        name="celtic1_difficulty_gated_skirmish",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Always deploy allied Redcap near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DiffAllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Novice-only (difficulty <= 0) weak Brownie opponent
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
MaximumDifficulty = 0
DeployedCharacter = DiffNoviceBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 1

[EVENT_3]
COMMENT = Apprentice+ (difficulty >= 1) hostile Redcap opponent
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
MinimumDifficulty = 1
DeployedCharacter = DiffStdRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10

[EVENT_4]
COMMENT = Adept+ (difficulty >= 2) extra hostile Skeleton
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
MinimumDifficulty = 2
DeployedCharacter = DiffAdeptSkel
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 11

[EVENT_5]
COMMENT = Wizard-only (difficulty >= 3) extra hostile Troll
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
MinimumDifficulty = 3
DeployedCharacter = DiffWizardTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21
""",
        ally_slots=(0, 1),
        hostile_slots=(2,),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (11, 64, 4),
        },
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "medieval3_chest_pickup": ArenaSpec(
        name="medieval3_chest_pickup",
        realm="Medieval",
        region_id=3,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy non-OpenChest Crocodile beside Dead-End Chest [51,36,7] (Mana Sprite 1019)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedChestCroc
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = M200 Cornelius by Dead-End Chest
CreatureType = 17

[EVENT_2]
COMMENT = Deploy OpenChest Hero north of Dead-End Chest [51,36,7]
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedChestHeroA
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = M200 Initial Skeleton 3
CreatureType = 5

[EVENT_3]
COMMENT = Deploy OpenChest Hero near Campaniform Bell Chest [51,52,7] (1011) and Mana Chest [50,50,7] (1019)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MedChestHeroB
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = M200 Bell Zombie 2
CreatureType = 5
""",
        ally_slots=(0, 1, 2, 3),
        hostile_slots=(),
        slot_anchor={
            0: (59, 34, 7),
            1: (51, 35, 7),
            2: (51, 30, 7),
            3: (55, 49, 7),
        },
        wizard_cell=(59, 34, 7),
        walkable_tiles=(
            (59, 34, 7),
            (57, 34, 7),
            (55, 34, 7),
            (53, 35, 7),
            (51, 35, 7),
            (51, 36, 7),
            (51, 30, 7),
            (55, 49, 7),
            (51, 51, 7),
            (51, 52, 7),
            (50, 50, 7),
        ),
        summon_tiles=((58, 34, 7), (59, 33, 7)),
        ground_tiles=((57, 34, 7), (51, 35, 7), (51, 51, 7)),
        artifact_tiles=((51, 36, 7), (51, 52, 7), (50, 50, 7)),
    ),
    "celtic1_ally_ff_unlocked": ArenaSpec(
        name="celtic1_ally_ff_unlocked",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Make Camulos army friendly to Cornelius (unlocked alliance)
Valid = True
EventType = DIPLOMACY
NumberOfActions = 1
DiplomacyArmy = Camulos
FriendlyArmy = Cornelius

[EVENT_2]
COMMENT = Make Cornelius army friendly to Camulos
Valid = True
EventType = DIPLOMACY
NumberOfActions = 1
DiplomacyArmy = Cornelius
FriendlyArmy = Camulos

[EVENT_3]
COMMENT = Deploy allied Camulos Troll near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyCamulosTroll
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 21

[EVENT_4]
COMMENT = Deploy allied Camulos Redcap nearby
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyCamulosRedcap
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10

[EVENT_5]
COMMENT = Deploy player Redcap beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PlayerEscortRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
""",
        ally_slots=(0, 3),
        hostile_slots=(1, 2),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (11, 64, 4),
            3: (8, 67, 4),
        },
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "medieval1_ally_ff_key_locked": ArenaSpec(
        name="medieval1_ally_ff_key_locked",
        realm="Medieval",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy KeyCharacter allied Lucan Troll near Cornelius (locked alliance test)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = KeyLucanTroll
DeploymentType = LOCATION
DeployedArmy = Lucan
Temporary = True
KeyCharacter = True
DeploymentLocation = M101 Deploy Lucan
CreatureType = 21

[EVENT_2]
COMMENT = Deploy unlocked allied Ariadne Troll near Cornelius (unlocked alliance test)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = UnlockedAriadneTroll
DeploymentType = LOCATION
DeployedArmy = Ariadne
Temporary = True
DeploymentLocation = M101 Deploy Ariadne
CreatureType = 21
""",
        ally_slots=(0,),
        hostile_slots=(1, 2),
        slot_anchor={
            0: (49, 76, 6),
            1: (48, 73, 6),
            2: (51, 75, 6),
        },
        wizard_cell=(49, 76, 6),
        walkable_tiles=(
            (49, 76, 6),
            (50, 76, 6),
            (49, 75, 6),
            (49, 74, 6),
            (48, 75, 6),
            (48, 74, 6),
            (48, 73, 6),
            (51, 75, 6),
        ),
        summon_tiles=((49, 75, 6), (50, 76, 6)),
        ground_tiles=((48, 73, 6), (51, 75, 6)),
    ),
    "celtic1_artifact_lab": ArenaSpec(
        name="celtic1_artifact_lab",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Redcap near Cornelius for Drum/Bell/Effigy parity
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ArtLabAllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy hostile Redcap at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ArtLabHostileRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10

[EVENT_3]
COMMENT = Deploy hostile undead Skeleton at CF50 Hermes1 for Holy Water & Effigy parity
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ArtLabHostileSkel
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 11

[EVENT_4]
COMMENT = Deploy hostile Troll at CF50 Hermes1 for Gauntlet/Amulet/Hammer/Spite parity
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ArtLabHostileTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (11, 64, 4),
            3: (12, 64, 4),
            4: (10, 64, 4),
        },
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    # --- Live-Wine All-23 Summoning Statue Ground-Pickup & Activation Arenas ---
    "celtic1_statue_ground_batch1": ArenaSpec(
        name="celtic1_statue_ground_batch1",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Drop Brownie Summoning Statue (28 -> species 1) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 28

[EVENT_2]
COMMENT = Drop Elf Summoning Statue (29 -> species 2) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 29

[EVENT_3]
COMMENT = Drop Dwarf Summoning Statue (30 -> species 3) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 30

[EVENT_4]
COMMENT = Drop Centaur Summoning Statue (31 -> species 4) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 31
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={0: (10, 71, 4)},
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "celtic1_statue_ground_batch2": ArenaSpec(
        name="celtic1_statue_ground_batch2",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Drop Hero Summoning Statue (32 -> species 5) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 32

[EVENT_2]
COMMENT = Drop Unicorn Summoning Statue (33 -> species 6) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 33

[EVENT_3]
COMMENT = Drop Pegasus Summoning Statue (34 -> species 7 flyer) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 34

[EVENT_4]
COMMENT = Drop Black Dog Summoning Statue (35 -> species 8) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 35
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={0: (10, 71, 4)},
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "celtic1_statue_ground_batch3": ArenaSpec(
        name="celtic1_statue_ground_batch3",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Drop Goblin Summoning Statue (36 -> species 9) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 36

[EVENT_2]
COMMENT = Drop Redcap Summoning Statue (37 -> species 10) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 37

[EVENT_3]
COMMENT = Drop Skeleton Summoning Statue (38 -> species 11) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 38

[EVENT_4]
COMMENT = Drop Zombie Summoning Statue (39 -> species 12) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 39
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={0: (10, 71, 4)},
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "celtic1_statue_ground_batch4": ArenaSpec(
        name="celtic1_statue_ground_batch4",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Drop Wraith Summoning Statue (40 -> species 13 flyer) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 40

[EVENT_2]
COMMENT = Drop Giant Spider Summoning Statue (41 -> species 14) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 41

[EVENT_3]
COMMENT = Drop Vampire Bat Summoning Statue (42 -> species 15 flyer) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 42

[EVENT_4]
COMMENT = Drop Giant Wasp Summoning Statue (43 -> species 16 flyer) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 43
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={0: (10, 71, 4)},
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "celtic1_statue_ground_batch5": ArenaSpec(
        name="celtic1_statue_ground_batch5",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Drop Crocodile Summoning Statue (44 -> species 17) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 44

[EVENT_2]
COMMENT = Drop Vampire Summoning Statue (45 -> species 18 flyer) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 45

[EVENT_3]
COMMENT = Drop Basilisk Summoning Statue (46 -> species 19) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 46

[EVENT_4]
COMMENT = Drop Dragon's Teeth (12 -> 6 charges Skeleton 11) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 12
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={0: (10, 71, 4)},
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "celtic1_statue_ground_batch6_2x2": ArenaSpec(
        name="celtic1_statue_ground_batch6_2x2",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Drop Dragon Summoning Statue (47 -> species 20 2x2 flyer) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 47

[EVENT_2]
COMMENT = Drop Troll Summoning Statue (48 -> species 21 2x2) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 48

[EVENT_3]
COMMENT = Drop Champion of Law Summoning Statue (49 -> species 22 2x2) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 49

[EVENT_4]
COMMENT = Drop Champion of Chaos Summoning Statue (58 -> species 23 2x2) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 58
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={0: (10, 71, 4)},
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "celtic1_statue_courier_and_refusal": ArenaSpec(
        name="celtic1_statue_courier_and_refusal",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy pickup-capable allied Redcap courier at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StatueCourier
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy non-pickup allied Vampire Bat at CF50 Redcap1_1 to verify pickup refusal
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = NonPickupBat
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 15

[EVENT_3]
COMMENT = Drop Dwarf Summoning Statue (30) near CF50 Redcap1_1 for Bat refusal then Courier pickup
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = LOCATION
DeploymentLocation = CF50 Redcap1_1
DeployedArtefact = 30

[EVENT_4]
COMMENT = Drop Pegasus Summoning Statue (34) near CF50 Redcap1_1 for Courier Effect 39 pickup
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = LOCATION
DeploymentLocation = CF50 Redcap1_1
DeployedArtefact = 34

[EVENT_5]
COMMENT = Drop Dragon Summoning Statue (47) near CF50 Redcap1_1 for Courier Effect 39 pickup
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = LOCATION
DeploymentLocation = CF50 Redcap1_1
DeployedArtefact = 47

[EVENT_6]
COMMENT = Drop Champion of Chaos Summoning Statue (58) near CF50 Redcap1_1 for Courier pickup
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = LOCATION
DeploymentLocation = CF50 Redcap1_1
DeployedArtefact = 58
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(),
        slot_anchor={0: (10, 71, 4), 1: (7, 67, 4), 2: (8, 67, 4)},
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "celtic1_statue_duplicate_and_reuse": ArenaSpec(
        name="celtic1_statue_duplicate_and_reuse",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Drop first Hero Summoning Statue (32) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 32

[EVENT_2]
COMMENT = Drop second Hero Summoning Statue (32) beside Cornelius at TimeElapsed = 30
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
TimeElapsed = 30
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 32

[EVENT_3]
COMMENT = Drop Skeleton Summoning Statue (38) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 38

[EVENT_4]
COMMENT = Drop Dragon's Teeth (12) beside Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArtefact = 12
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={0: (10, 71, 4)},
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    # --- Live-Wine EVT Scripts, Diplomacy, Traps, Doors & Portals Arenas ---
    "celtic1_evt_diplomacy_flip": ArenaSpec(
        name="celtic1_evt_diplomacy_flip",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Hero near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DipAllyHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 5

[EVENT_2]
COMMENT = Deploy allied Redcap near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DipAllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_3]
COMMENT = Deploy Camulos Troll (initially hostile to Cornelius)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DipCamTroll
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21

[EVENT_4]
COMMENT = Deploy Camulos Redcap (initially hostile to Cornelius)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DipCamRedcap
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10

[EVENT_5]
COMMENT = Mid-combat DIPLOMACY ceasefire: Camulos becomes Friendly to Cornelius at tick 28
Valid = True
EventType = DIPLOMACY
NumberOfActions = 1
TimeElapsed = 28
DiplomacyArmy = Camulos
FriendlyArmy = Cornelius

[EVENT_6]
COMMENT = Shared vision DIPLOMACY: Cornelius sees through Camulos eyes
Valid = True
EventType = DIPLOMACY
NumberOfActions = 1
Complete1 = 5
PrePause = 4
DiplomacyArmy = Cornelius
ViewArmy = Camulos
CanView = True

[EVENT_7]
COMMENT = Mid-mission DIPLOMACY betrayal: Camulos flips back to Hostile
Valid = True
EventType = DIPLOMACY
NumberOfActions = 1
Complete1 = 6
PrePause = 26
DiplomacyArmy = Camulos
HostileArmy = Cornelius

[EVENT_8]
COMMENT = Award experience after betrayal event fires
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
Complete1 = 7
ExperienceText = Camulos betrayed the truce
ExperiencePoints = 25
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
        },
    ),
    "celtic1_evt_chains_flags_health_waves": ArenaSpec(
        name="celtic1_evt_chains_flags_health_waves",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy player scout Redcap
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = WaveScout
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy hostile GateKeeper Troll at 75% HP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GateKeeper
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21
InitialHealth = 75

[EVENT_3]
COMMENT = Set Flag 3 when GateKeeper drops to <= 60% HP
Valid = True
EventType = FLAG
NumberOfActions = 1
DependentCharacter = GateKeeper
DependentCharacterStatus = ALIVE_IN_BATTLE
MaximumHealth = 60
SetFlag = 3

[EVENT_4]
COMMENT = Repeating wave DEPLOYMENT (2 waves, PrePause=6, PostPause=18) gated on Flag 3
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 2
PrePause = 6
PostPause = 18
FlagSet = 3
DeployedCharacter = WaveBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 1

[EVENT_5]
COMMENT = Clear Flag 3 when GateKeeper dies in battle
Valid = True
EventType = FLAG
NumberOfActions = 1
DependentCharacter = GateKeeper
DependentCharacterStatus = DEAD_IN_BATTLE
ClearFlag = 3

[EVENT_6]
COMMENT = Award experience upon clearing Flag 3
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
Complete1 = 5
ExperienceText = Defeated GateKeeper
ExperiencePoints = 35
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius

[EVENT_7]
COMMENT = Location-triggered allied Brownie reinforcement at CF50 Tutorial 1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
TriggerTarget = CREATURE_TYPE
TriggerLocation = CF50 Tutorial 1
TriggerArmy = Cornelius
DeployedCharacter = TriggerAllyBrownie
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 1
""",
        ally_slots=(0, 1),
        hostile_slots=(2,),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (11, 64, 4),
        },
    ),
    "celtic1_evt_command_and_spell_traps": ArenaSpec(
        name="celtic1_evt_command_and_spell_traps",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy hostile Troll subject to EVT COMMAND directives
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CmdTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21

[EVENT_2]
COMMENT = Deploy allied Hero tank targeted by Fireball & auto-Cure TRAPs
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TrapTank
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 5

[EVENT_3]
COMMENT = Repeating Fireball spell TRAP targeting TrapTank from CF50 Fireball Source
Valid = True
EventType = TRAP
NumberOfActions = 2
TimeElapsed = 14
PostPause = 18
TrapTargetCharacter = TrapTank
TrapSpell = 71
SourceLocation = CF50 Fireball Source
TrapTarget = CHARACTER

[EVENT_4]
COMMENT = Reactive Cure spell TRAP when TrapTank drops <= 90% HP
Valid = True
EventType = TRAP
NumberOfActions = 1
DependentCharacter = TrapTank
DependentCharacterStatus = ALIVE_IN_BATTLE
MaximumHealth = 90
TrapTargetCharacter = TrapTank
TrapSpell = 41
TrapTarget = CHARACTER

[EVENT_5]
COMMENT = EVT COMMAND forcing CmdTroll to pursue/attack Cornelius
Valid = True
EventType = COMMAND
NumberOfActions = 1
TimeElapsed = 20
CommandCharacter = CmdTroll
Interrupt = False
Threshold = 0
Rating = 100
DestinationType = CHARACTER
DestinationCharacter = Cornelius
TargetCharacter = Cornelius

[EVENT_6]
COMMENT = Chained EVT COMMAND recalling CmdTroll to CF50 Hermes1 after PrePause
Valid = True
EventType = COMMAND
NumberOfActions = 1
Complete1 = 5
PrePause = 30
CommandCharacter = CmdTroll
Rating = 100
DestinationType = LOCATION
DestinationLocation = CF50 Hermes1
""",
        ally_slots=(0, 2),
        hostile_slots=(1,),
        slot_anchor={
            0: (10, 71, 4),
            1: (11, 64, 4),
            2: (7, 67, 4),
        },
    ),
    "celtic5_evt_terrain_creation_destruction_doors": ArenaSpec(
        name="celtic5_evt_terrain_creation_destruction_doors",
        realm="Celtic",
        region_id=5,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Create NorthSouth pit terrain (1334)
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 4
TrapTargetLocation = CF01 NorthSouth Pit
TrapTarget = LOCATION
TerrainEvent = CREATION
CreatedTerrain = 1334

[EVENT_2]
COMMENT = Create EastWest pit terrain (1333)
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 4
TrapTargetLocation = CF01 EastWest Pit
TrapTarget = LOCATION
TerrainEvent = CREATION
CreatedTerrain = 1333

[EVENT_3]
COMMENT = Create pressed Floor Switch terrain (1746)
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 12
TrapTargetLocation = CF01 Floor Switch
TrapTarget = LOCATION
TerrainEvent = CREATION
CreatedTerrain = 1746

[EVENT_4]
COMMENT = Destroy NorthSouth pit after Floor Switch pressed + PrePause
Valid = True
EventType = TRAP
NumberOfActions = 1
Complete1 = 3
PrePause = 8
TrapTargetLocation = CF01 NorthSouth Pit
TrapTarget = LOCATION
TerrainEvent = DESTRUCTION

[EVENT_5]
COMMENT = Destroy EastWest pit chained after NorthSouth pit
Valid = True
EventType = TRAP
NumberOfActions = 1
Complete1 = 4
PrePause = 4
TrapTargetLocation = CF01 EastWest Pit
TrapTarget = LOCATION
TerrainEvent = DESTRUCTION

[EVENT_6]
COMMENT = Destroy Cornelius hut door to let Cornelius exit
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 16
TrapTargetLocation = CF01 Cornelius's Door
TrapTarget = LOCATION
TerrainEvent = DESTRUCTION

[EVENT_7]
COMMENT = Award experience after hut door opens
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
Complete1 = 6
ExperienceText = Opened hut door
ExperiencePoints = 20
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={
            0: (9, 9, 2),
        },
        wizard_cell=(9, 9, 2),
        walkable_tiles=(
            (9, 9, 2),
            (9, 10, 2),
            (9, 11, 2),
            (9, 12, 2),
            (10, 9, 2),
            (8, 9, 2),
        ),
        summon_tiles=((9, 10, 2), (10, 9, 2)),
        ground_tiles=((9, 10, 2), (9, 11, 2)),
    ),
    "greek10_evt_collapse_doors_and_portal_exit": ArenaSpec(
        name="greek10_evt_collapse_doors_and_portal_exit",
        realm="Greek",
        region_id=10,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy hostile Redcap behind Cell Two Door
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CellTwoBeast
DeploymentType = LOCATION
DeployedArmy = Heracles
Temporary = True
DeploymentLocation = GV62 Deploy Heracles
CreatureType = 10

[EVENT_2]
COMMENT = Deploy allied Centaur behind Cell One Door
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CellOneAlly
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GV62 Deploy Ixion
CreatureType = 2

[EVENT_3]
COMMENT = Collapse Cell Two Door at tick 10
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 10
Sound = 1030
TrapTargetLocation = GV62 Cell Two Door
TrapTarget = LOCATION
TerrainEvent = COLLAPSE

[EVENT_4]
COMMENT = Collapse Cell One Door chained after Cell Two Door
Valid = True
EventType = TRAP
NumberOfActions = 1
Complete1 = 3
PrePause = 6
Sound = 1030
TrapTargetLocation = GV62 Cell One Door
TrapTarget = LOCATION
TerrainEvent = COLLAPSE

[EVENT_5]
COMMENT = Open location PORTAL right next to Cornelius at GV62 Deploy Portal
Valid = True
EventType = PORTAL
NumberOfActions = 1
Complete1 = 4
PrePause = 12
PortalPosition = LOCATION
PortalLocation = GV62 Deploy Portal

[EVENT_6]
COMMENT = Award experience when portal opens
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
Complete1 = 5
ExperienceText = Arena portal opened
ExperiencePoints = 50
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={
            0: (40, 38, 6),
        },
        wizard_cell=(40, 38, 6),
        walkable_tiles=(
            (40, 38, 6),
            (40, 37, 6),
            (39, 38, 6),
            (41, 38, 6),
            (40, 36, 6),
            (39, 37, 6),
        ),
        summon_tiles=((40, 37, 6), (39, 38, 6), (41, 38, 6)),
        ground_tiles=((40, 37, 6), (39, 37, 6), (41, 37, 6)),
    ),
    "celtic1_evt_boss_death_portal_exit": ArenaSpec(
        name="celtic1_evt_boss_death_portal_exit",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy wounded hostile PortalBoss near Cornelius (low HP so single Fireball kills it)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PortalBoss
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 10

[EVENT_2]
COMMENT = Open character-anchored PORTAL on PortalBoss death
Valid = True
EventType = PORTAL
NumberOfActions = 1
DependentCharacter = PortalBoss
DependentCharacterStatus = DEAD_IN_BATTLE
PortalPosition = CHARACTER
PortalCharacter = PortalBoss
RangeFromCharacter = 0

[EVENT_3]
COMMENT = Award experience when death portal opens
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
Complete1 = 2
ExperienceText = Defeated PortalBoss
ExperiencePoints = 40
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0,),
        hostile_slots=(1,),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
        },
    ),
    "medieval1_evt_drawbridge_collapse_and_gates": ArenaSpec(
        name="medieval1_evt_drawbridge_collapse_and_gates",
        realm="Medieval",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy Lucan allied Troll on castle courtyard
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GateLucanTroll
DeploymentType = LOCATION
DeployedArmy = Lucan
Temporary = True
DeploymentLocation = M101 Deploy Lucan
CreatureType = 21

[EVENT_2]
COMMENT = Deploy Cornelius allied Hero escort on castle terrace
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GateAllyHero
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 5

[EVENT_3]
COMMENT = Collapse castle Main Gate (outer) at tick 10
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 10
Sound = 1019
TrapTargetLocation = M100 Main Gate (outer)
TrapTarget = LOCATION
TerrainEvent = COLLAPSE

[EVENT_4]
COMMENT = Collapse castle Main Gate (inner) chained after outer gate
Valid = True
EventType = TRAP
NumberOfActions = 1
Complete1 = 3
PrePause = 4
Sound = 1019
TrapTargetLocation = G100 Main Gate (inner)
TrapTarget = LOCATION
TerrainEvent = COLLAPSE

[EVENT_5]
COMMENT = Collapse castle Draw Bridge chained after inner gate
Valid = True
EventType = TRAP
NumberOfActions = 1
Complete1 = 4
PrePause = 8
Sound = 1030
TrapTargetLocation = M100 Draw Bridge
TrapTarget = LOCATION
TerrainEvent = COLLAPSE

[EVENT_6]
COMMENT = DIPLOMACY flip: Lucan becomes Hostile to Cornelius after drawbridge collapses
Valid = True
EventType = DIPLOMACY
NumberOfActions = 1
Complete1 = 5
PrePause = 6
DiplomacyArmy = Lucan
HostileArmy = Cornelius

[EVENT_7]
COMMENT = Award experience after drawbridge collapses and Lucan flips hostile
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
Complete1 = 6
ExperienceText = Castle drawbridge fallen and Lucan betrayed
ExperiencePoints = 30
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0, 2),
        hostile_slots=(1,),
        slot_anchor={
            0: (49, 76, 6),
            1: (48, 73, 6),
            2: (50, 76, 6),
        },
        wizard_cell=(49, 76, 6),
        walkable_tiles=(
            (49, 76, 6),
            (50, 76, 6),
            (49, 75, 6),
            (49, 74, 6),
            (48, 75, 6),
            (48, 74, 6),
            (50, 75, 6),
        ),
        summon_tiles=((49, 75, 6), (50, 75, 6), (48, 75, 6)),
        ground_tiles=((48, 73, 6), (49, 74, 6), (50, 75, 6)),
    ),
    # --- Live-Wine Water, Drowning, Swimming, Flying & 3D Elevation Arenas ---
    "celtic1_river_collapse_swim_fly": ArenaSpec(
        name="celtic1_river_collapse_swim_fly",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied amphibious Crocodile on destructible river bridge (WaterLevel=3)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RiverCroc
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 Bridge Collapse1
CreatureType = 17

[EVENT_2]
COMMENT = Deploy hostile non-swimming Brownie on destructible river bridge
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RiverBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF52 Bridge Collapse1
CreatureType = 1

[EVENT_3]
COMMENT = Deploy allied flying Griffin (2x2x4) beside river bridge for takeoff & climb
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RiverGriffin
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 Bridge
CreatureType = 4

[EVENT_4]
COMMENT = Deploy hostile Redcap on elevated CF52 PoP hill (Z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = HillRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 10

[EVENT_5]
COMMENT = Deploy allied undead Skeleton on destructible river bridge
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RiverSkeleton
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 Bridge Collapse1
CreatureType = 11

[EVENT_6]
COMMENT = Collapse bridge tiles at tick 12 dropping Crocodile, Brownie, and Skeleton into river
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 12
TrapTargetLocation = CF52 Bridge Collapse1
TerrainEvent = COLLAPSE
""",
        ally_slots=(0, 1, 3, 5),
        hostile_slots=(2, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (30, 52, 4),
            2: (30, 51, 4),
            3: (31, 52, 4),
            4: (23, 57, 6),
            5: (29, 52, 4),
        },
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES + ((23, 57, 6), (24, 57, 6), (31, 52, 4)),
    ),
    "medieval1_moat_drawbridge_and_battlements": ArenaSpec(
        name="medieval1_moat_drawbridge_and_battlements",
        realm="Medieval",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied ranged Elf on high castle battlement (Z=17)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = HighAllyElf
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = M100 Elf 1
CreatureType = 3

[EVENT_2]
COMMENT = Deploy hostile ranged Elf on opposite castle battlement (Z=17)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = HighFoeElf
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M100 Elf 2
CreatureType = 3

[EVENT_3]
COMMENT = Deploy hostile Brownie on M100 Draw Bridge over deep moat (WaterLevel=5)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MoatBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M100 Draw Bridge
CreatureType = 1

[EVENT_4]
COMMENT = Deploy allied amphibious Crocodile on M100 Draw Bridge over deep moat
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MoatCroc
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = M100 Draw Bridge
CreatureType = 17

[EVENT_5]
COMMENT = Deploy hostile Troll in lower courtyard (Z=7, 10 tiles below battlements)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CourtyardTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = G100 Main Gate (inner)
CreatureType = 21

[EVENT_6]
COMMENT = Collapse M100 Draw Bridge at tick 12 dropping Brownie and Crocodile into moat
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 12
TrapTargetLocation = M100 Draw Bridge
TerrainEvent = COLLAPSE
""",
        ally_slots=(0, 1, 4),
        hostile_slots=(2, 3, 5),
        slot_anchor={
            0: (49, 76, 6),
            1: (56, 25, 17),
            2: (62, 28, 17),
            3: (59, 33, 7),
            4: (59, 34, 7),
            5: (59, 23, 7),
        },
        wizard_cell=(49, 76, 6),
        walkable_tiles=(
            (49, 76, 6),
            (50, 76, 6),
            (49, 75, 6),
            (49, 74, 6),
            (48, 75, 6),
            (50, 75, 6),
        ),
        summon_tiles=((49, 75, 6), (50, 75, 6), (48, 75, 6)),
        ground_tiles=((48, 73, 6), (49, 74, 6), (50, 75, 6)),
    ),
    "medieval1_airspace_earthbind_ornithopter": ArenaSpec(
        name="medieval1_airspace_earthbind_ornithopter",
        realm="Medieval",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Griffin (2x2x4 flyer) next to Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AirGriffin
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 4

[EVENT_2]
COMMENT = Deploy allied Vampire (1x1x3 undead flyer) next to Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AirVampire
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 12

[EVENT_3]
COMMENT = Deploy allied Giant Bat (1x1x1 fast flyer) next to Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AirBat
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 15

[EVENT_4]
COMMENT = Deploy hostile Manticore (2x2x3 ranged flyer) at M101 Deploy Lucan
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AirManticore
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M101 Deploy Lucan
CreatureType = 6

[EVENT_5]
COMMENT = Deploy hostile Dragon (2x2x4 fire-breath flyer) at M101 Deploy Ariadne
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AirDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = M101 Deploy Ariadne
CreatureType = 18
""",
        ally_slots=(0, 1, 2, 3),
        hostile_slots=(4, 5),
        slot_anchor={
            0: (49, 76, 6),
            1: (50, 76, 6),
            2: (49, 75, 6),
            3: (48, 76, 6),
            4: (48, 73, 6),
            5: (51, 75, 6),
        },
        wizard_cell=(49, 76, 6),
        walkable_tiles=(
            (49, 76, 6),
            (50, 76, 6),
            (49, 75, 6),
            (49, 74, 6),
            (48, 75, 6),
            (51, 75, 6),
            (52, 72, 6),
            (46, 72, 6),
        ),
        summon_tiles=((49, 75, 6), (50, 75, 6), (48, 75, 6)),
        ground_tiles=((48, 73, 6), (49, 74, 6), (51, 75, 6)),
    ),
    "celtic6_marsh_water_drowning_crocs": ArenaSpec(
        name="celtic6_marsh_water_drowning_crocs",
        realm="Celtic",
        region_id=6,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy hostile Crocodile in deep marsh water right next to Cornelius (Z=3)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MarshAttackCroc
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CS01 Deploy Attack Crocodile
CreatureType = 17

[EVENT_2]
COMMENT = Deploy hostile Brownie in deep marsh water for live drowning check
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MarshDrownBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CS01 Deploy Attack Crocodile
CreatureType = 1

[EVENT_3]
COMMENT = Deploy allied Crocodile at CS01 Deploy Crocodile 1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MarshAllyCroc
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CS01 Deploy Crocodile 1
CreatureType = 17

[EVENT_4]
COMMENT = Deploy hostile Brownie on CS02 Collapse Walkway
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = WalkwayBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CS02 Collapse Walkway
CreatureType = 1

[EVENT_5]
COMMENT = Destroy CS02 Collapse Walkway at tick 16 dropping Brownie into marsh water
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 16
TrapTargetLocation = CS02 Collapse Walkway
TerrainEvent = DESTRUCTION
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={
            0: (51, 67, 5),
        },
        wizard_cell=(51, 67, 5),
        walkable_tiles=(
            (51, 67, 5),
            (52, 67, 5),
            (51, 66, 5),
            (52, 66, 5),
            (50, 67, 5),
            (53, 66, 5),
        ),
        summon_tiles=((52, 67, 5), (51, 66, 5), (52, 66, 5)),
        ground_tiles=((53, 66, 5), (54, 65, 4), (55, 64, 3)),
    ),
    "greek11_collapsing_roof_and_bridges": ArenaSpec(
        name="greek11_collapsing_roof_and_bridges",
        realm="Greek",
        region_id=11,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy hostile Redcap on GF06 Collapsing Roof
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RoofRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = GF06 Collapsing Roof
CreatureType = 10

[EVENT_2]
COMMENT = Deploy allied Hero on GF06 Collapsing Roof
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RoofHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GF06 Collapsing Roof
CreatureType = 5

[EVENT_3]
COMMENT = Deploy hostile Troll on high Z=10 bridge (GF03 Bridge Deploy 1)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = HighBridgeTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = GF03 Bridge Deploy 1
CreatureType = 21

[EVENT_4]
COMMENT = Deploy allied Griffin next to Cornelius on Sparta hillside (Z=7)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = SpartaGriffin
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 4

[EVENT_5]
COMMENT = Collapse GF06 Collapsing Roof at tick 10
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 10
TrapTargetLocation = GF06 Collapsing Roof
TerrainEvent = COLLAPSE
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={
            0: (47, 9, 7),
        },
        wizard_cell=(47, 9, 7),
        walkable_tiles=(
            (47, 9, 7),
            (48, 9, 7),
            (47, 10, 7),
            (46, 9, 7),
            (48, 10, 7),
        ),
        summon_tiles=((48, 9, 7), (47, 10, 7), (46, 9, 7)),
        ground_tiles=((48, 10, 7), (46, 10, 7), (49, 9, 7)),
    ),
    "greek6_styx_water_and_bridges": ArenaSpec(
        name="greek6_styx_water_and_bridges",
        realm="Greek",
        region_id=6,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Crocodile on River Styx bridge (WaterLevel=5)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxCroc
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP51 Bridge1
CreatureType = 17

[EVENT_2]
COMMENT = Deploy hostile Wraith on River Styx island
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxIslandWraith
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = GP04 Creature on island
CreatureType = 14

[EVENT_3]
COMMENT = Deploy allied Vampire flyer next to Cornelius near Styx shoreline
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxVampire
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 12

[EVENT_4]
COMMENT = Deploy hostile Skeleton on GP51 Bridge2
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxBridgeSkel
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = GP51 Bridge2
CreatureType = 11
""",
        ally_slots=(0,),
        hostile_slots=(),
        slot_anchor={
            0: (95, 38, 6),
        },
        wizard_cell=(95, 38, 6),
        walkable_tiles=(
            (95, 38, 6),
            (94, 38, 6),
            (95, 37, 6),
            (94, 37, 6),
            (93, 38, 6),
        ),
        summon_tiles=((94, 38, 6), (95, 37, 6), (94, 37, 6)),
        ground_tiles=((93, 38, 6), (94, 37, 6), (93, 37, 6)),
    ),
    "celtic4_water_croc_flyer_nav": ArenaSpec(
        name="celtic4_water_croc_flyer_nav",
        realm="Celtic",
        region_id=4,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied 2x2 amphibious Crocodile near village river bank
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = NavCroc
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CV5 Redcap1
CreatureType = 17

[EVENT_2]
COMMENT = Deploy allied 2x2 ground Unicorn near village road
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = NavUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CV5 Redcap2
CreatureType = 7

[EVENT_3]
COMMENT = Deploy allied 2x2 flying Griffin near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = NavGriffin
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CV5 Redcap3
CreatureType = 4

[EVENT_4]
COMMENT = Deploy allied 1x1 Redcap near Tavern door
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = NavRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CV00 Multi Open Tavern Door
CreatureType = 10

[EVENT_5]
COMMENT = Deploy hostile 2x2 Crocodile across river/meadow
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeCroc
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CV5 Redcap5
CreatureType = 17

[EVENT_6]
COMMENT = Deploy hostile Troll on elevated Tavern PoP hill (z=7)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeHillTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CV0 PoP
CreatureType = 21

[EVENT_7]
COMMENT = Deploy hostile Brownie inside Tavern yard
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeTavernBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CV0 Tavern1
CreatureType = 1
""",
        ally_slots=(0, 14, 15, 16, 17),
        hostile_slots=(18, 19, 20),
        slot_anchor={
            0: (29, 49, 5),
            14: (24, 52, 5),
            15: (25, 44, 5),
            16: (34, 47, 5),
            17: (29, 10, 5),
            18: (30, 41, 5),
            19: (43, 11, 7),
            20: (38, 12, 5),
        },
        wizard_cell=(29, 49, 5),
        walkable_tiles=(
            (29, 49, 5),
            (25, 52, 5),
            (25, 44, 5),
            (34, 48, 5),
            (30, 41, 5),
            (30, 58, 5),
            (41, 36, 5),
            (30, 10, 5),
            (30, 8, 5),
            (38, 12, 5),
            (37, 15, 5),
            (43, 11, 7),
        ),
        summon_tiles=((28, 49, 5), (30, 49, 5), (29, 48, 5), (29, 50, 5)),
        ground_tiles=((30, 41, 5), (25, 44, 5), (34, 48, 5), (38, 12, 5)),
        fixed_map_seed=7101,
    ),
    "medieval9_camelot_stairs_and_gates": ArenaSpec(
        name="medieval9_camelot_stairs_and_gates",
        realm="Medieval",
        region_id=9,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied 1x1 Hero at MC14 lower button platform (z=6) facing z=8 stairs
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CamelotHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MC14 On Pop Button 2
CreatureType = 5

[EVENT_2]
COMMENT = Deploy allied 2x2 Centaur at Round Table outer courtyard (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CamelotCentaur
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MC00 Corny Near RndTable
CreatureType = 2

[EVENT_3]
COMMENT = Deploy allied 1x1 flying Vampire at MC14 lower platform (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CamelotVamp
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MC14 On Pop Button 3
CreatureType = 12

[EVENT_4]
COMMENT = Deploy allied 1x1 tiny flying Bat near Combat Room gate (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CamelotBat
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MC23 Deploy Pallamiedes
CreatureType = 15

[EVENT_5]
COMMENT = Deploy allied 2x2 Crocodile in Prison moat (z=1)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MoatCroc
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MC01 Deploy Croc 1
CreatureType = 17

[EVENT_6]
COMMENT = Deploy hostile Champion of Law on upper MC14 battlement (z=8)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BattlementChamp
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = MC14 POP Law Champ1
CreatureType = 20

[EVENT_7]
COMMENT = Deploy hostile Skeleton on Round Table upper dais (z=7)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DaisSkel
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = MC00 Next to RndTable
CreatureType = 11

[EVENT_8]
COMMENT = Deploy hostile 2x2 flying Dragon inside Combat Room behind gate (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GateDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = MC23 In Combat Room
CreatureType = 18

[EVENT_9]
COMMENT = Deploy hostile Hero behind Prison Gates (z=1)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PrisonGuard
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = MC01 Deploy Ariadne
CreatureType = 5

[EVENT_10]
COMMENT = Open Combat Gates at tick 14 via TRAP DESTRUCTION
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 14
TrapTargetLocation = MC23 Open Combat Gates
TrapTarget = LOCATION
TerrainEvent = DESTRUCTION
""",
        ally_slots=(0, 21, 22, 23, 24, 25),
        hostile_slots=(26, 27, 28, 29),
        slot_anchor={
            0: (32, 9, 6),
            21: (13, 63, 6),
            22: (14, 49, 6),
            23: (13, 76, 6),
            24: (29, 69, 6),
            25: (5, 98, 1),
            26: (16, 66, 8),
            27: (95, 39, 7),
            28: (37, 69, 6),
            29: (2, 15, 1),
        },
        wizard_cell=(32, 9, 6),
        walkable_tiles=(
            (32, 9, 6),
            (13, 63, 6),
            (13, 76, 6),
            (16, 66, 8),
            (16, 73, 8),
            (14, 49, 6),
            (95, 39, 7),
            (29, 69, 6),
            (37, 69, 6),
            (5, 98, 1),
            (2, 15, 1),
        ),
        summon_tiles=((31, 9, 6), (32, 10, 6), (31, 10, 6)),
        ground_tiles=((16, 66, 8), (95, 39, 7), (37, 69, 6)),
        fixed_map_seed=7103,
    ),
    "greek6_styx_island_bridges_wraiths": ArenaSpec(
        name="greek6_styx_island_bridges_wraiths",
        realm="Greek",
        region_id=6,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied invisible Wraith on Styx island (z=6)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxWraithAlly
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP51 Cornelius On Island
CreatureType = 13

[EVENT_2]
COMMENT = Deploy allied 2x2 flying Phoenix on Styx island
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxPhoenix
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP51 Summon Wraith 1
CreatureType = 6

[EVENT_3]
COMMENT = Deploy allied Faun near northern bridge approach
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxFaun
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP51 Summon Wraith 3
CreatureType = 19

[EVENT_4]
COMMENT = Deploy allied 60-dmg Basilisk near island house
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxBasilisk
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP51 In House
CreatureType = 16

[EVENT_5]
COMMENT = Deploy hostile invisible Wraith on southern bridge side
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxWraithFoe
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = GP51 Lucan near wings
CreatureType = 13

[EVENT_6]
COMMENT = Deploy hostile 2x2 Manticore on northern bridge
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxManticore
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = GP51 Bridge1
CreatureType = 9

[EVENT_7]
COMMENT = Deploy hostile Zombie on southern bridge
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StyxZombie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = GP51 Bridge2
CreatureType = 14
""",
        ally_slots=(0, 19, 20, 21, 22),
        hostile_slots=(23, 24, 25),
        slot_anchor={
            0: (95, 38, 6),
            19: (9, 29, 6),
            20: (9, 32, 6),
            21: (10, 25, 6),
            22: (13, 29, 7),
            23: (7, 38, 6),
            24: (9, 23, 6),
            25: (8, 33, 6),
        },
        wizard_cell=(95, 38, 6),
        walkable_tiles=(
            (9, 29, 6),
            (9, 32, 6),
            (8, 32, 6),
            (10, 25, 6),
            (9, 25, 6),
            (9, 23, 6),
            (8, 33, 6),
            (7, 38, 6),
            (13, 29, 7),
        ),
        summon_tiles=((94, 38, 6), (95, 37, 6), (94, 37, 6)),
        ground_tiles=((9, 23, 6), (8, 33, 6), (9, 29, 6)),
        fixed_map_seed=7105,
    ),
    "celtic1_melee_surround_special_traits": ArenaSpec(
        name="celtic1_melee_surround_special_traits",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Vampire (life-drain flyer) near CF50
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BrawlVampire
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 12
InitialHealth = 70

[EVENT_2]
COMMENT = Deploy allied Troll (HP regen) next to Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BrawlTroll
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 21
InitialHealth = 220

[EVENT_3]
COMMENT = Deploy allied Basilisk (60-dmg melee) near CF50
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BrawlBasilisk
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 16

[EVENT_4]
COMMENT = Deploy allied Hero (high bravery melee) near CF50
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BrawlHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 5

[EVENT_5]
COMMENT = Deploy allied cowardly Brownie (bravery=3) near combat
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BrawlCoward
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 1
InitialHealth = 12

[EVENT_6]
COMMENT = Deploy hostile Troll tank at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeTankTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21

[EVENT_7]
COMMENT = Deploy hostile 2x2 Black Dog at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeBlackDog
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 8

[EVENT_8]
COMMENT = Deploy hostile Zombie at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeZombie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 14

[EVENT_9]
COMMENT = Deploy hostile 2x2 Unicorn at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeUnicorn
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 7
""",
        ally_slots=(0, 1, 2, 3, 4, 5),
        hostile_slots=(6, 7, 8, 9),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (11, 71, 4),
            3: (8, 67, 4),
            4: (7, 66, 4),
            5: (8, 66, 4),
            6: (11, 64, 4),
            7: (12, 64, 4),
            8: (10, 64, 4),
            9: (11, 63, 4),
        },
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "celtic1_2x2_crowd_bottleneck": ArenaSpec(
        name="celtic1_2x2_crowd_bottleneck",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied 2x2 Centaur near CF50
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CrowdCentaur
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 2

[EVENT_2]
COMMENT = Deploy allied 2x2 Unicorn near CF50
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CrowdUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 7

[EVENT_3]
COMMENT = Deploy allied 2x2 Crocodile next to Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CrowdCroc
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 17

[EVENT_4]
COMMENT = Deploy allied 2x2 Black Dog next to Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CrowdDog
DeploymentType = CHARACTER
DeployNextToCharacter = Cornelius
DeployedArmy = Cornelius
Temporary = True
CreatureType = 8

[EVENT_5]
COMMENT = Deploy allied 1x1 ranged Elf near CF50
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CrowdElf
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 3

[EVENT_6]
COMMENT = Deploy hostile 2x2 Centaur at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeCentaur
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 2

[EVENT_7]
COMMENT = Deploy hostile 1x1 ranged Elf at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeElf
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 3

[EVENT_8]
COMMENT = Deploy hostile 2x2 Manticore at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeManticore
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 9
""",
        ally_slots=(0, 1, 2, 3, 4, 5),
        hostile_slots=(6, 7, 8),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (9, 67, 4),
            3: (11, 71, 4),
            4: (13, 71, 4),
            5: (7, 65, 4),
            6: (11, 64, 4),
            7: (10, 64, 4),
            8: (13, 64, 4),
        },
        wizard_cell=(10, 71, 4),
        walkable_tiles=LOCAL_WALKABLE_TILES,
    ),
    "greek8_door_chokepoint_crowd": ArenaSpec(
        name="greek8_door_chokepoint_crowd",
        realm="Greek",
        region_id=8,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        fixed_map_seed=7111,
        script="""\
[EVENT_1]
COMMENT = Deploy allied 1x1 Hero inside locked GP02 Lucan cell
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DoorHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP02 Lucan deployment
CreatureType = 5

[EVENT_2]
COMMENT = Deploy allied 1x1 Faun inside locked GP02 Lucan cell
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DoorFaun
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP02 Lucan deployment
CreatureType = 19

[EVENT_3]
COMMENT = Deploy allied 2x2 Centaur in Colchis courtyard (GP02 Manticore 2)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DoorCentaur
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP02 Manticore 2
CreatureType = 2

[EVENT_4]
COMMENT = Deploy allied 1x1 Redcap at GP02 mana sprite location
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DoorRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = GP02 mana sprite location
CreatureType = 10

[EVENT_5]
COMMENT = Deploy hostile 2x2 Manticore at GP02 Manticore 3
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DoorManticore
DeploymentType = LOCATION
DeployedArmy = WANDERING
Temporary = True
DeploymentLocation = GP02 Manticore 3
CreatureType = 9

[EVENT_6]
COMMENT = Deploy hostile Skeleton at GP02 Medea deployment
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = DoorSkel
DeploymentType = LOCATION
DeployedArmy = WANDERING
Temporary = True
DeploymentLocation = GP02 Medea deployment
CreatureType = 11

[EVENT_7]
COMMENT = Open GP02 Lucan cell door at tick 12 via EVT TRAP DESTRUCTION
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 12
TrapTargetLocation = GP02 Lucan cell door
TrapTarget = LOCATION
TerrainEvent = DESTRUCTION
""",
        ally_slots=(0, 1, 2, 3, 4),
        hostile_slots=(5, 6),
        slot_anchor={
            0: (18, 59, 6),
            1: (8, 53, 7),
            2: (8, 54, 7),
            3: (19, 42, 5),
            4: (8, 45, 7),
            5: (19, 36, 5),
            6: (29, 45, 7),
        },
        wizard_cell=(18, 59, 6),
        walkable_tiles=(
            (18, 59, 6),
            (18, 57, 6),
            (19, 42, 5),
            (19, 36, 5),
            (8, 53, 7),
            (8, 51, 7),
            (8, 48, 7),
            (8, 45, 7),
            (29, 45, 7),
        ),
        summon_tiles=((18, 58, 6), (17, 58, 6), (19, 58, 6)),
        ground_tiles=((19, 42, 5), (8, 51, 7), (8, 48, 7)),
    ),
    # --- Live-Wine Spells, Totems, Summons & Special Species Arenas ---
    "celtic1_summon_menagerie_law_neutral": ArenaSpec(
        name="celtic1_summon_menagerie_law_neutral",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Unicorn (species 7) near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = LawUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 7

[EVENT_2]
COMMENT = Deploy allied Faun (species 19) near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = NeutralFaun
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 19

[EVENT_3]
COMMENT = Deploy hostile Hero (species 5) across clearing
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeHero
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 5

[EVENT_4]
COMMENT = Deploy hostile Centaur (species 2) across clearing
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeCentaur
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 2
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
        },
        summon_tiles=((12, 71, 4), (11, 70, 4), (9, 70, 4), (13, 71, 4), (10, 69, 4), (9, 69, 4)),
    ),
    "celtic1_summon_menagerie_chaos_undead": ArenaSpec(
        name="celtic1_summon_menagerie_chaos_undead",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Phoenix (species 6, fire death-burst)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyPhoenix
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 6

[EVENT_2]
COMMENT = Deploy allied Unicorn (species 7, swift vs undead)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 7

[EVENT_3]
COMMENT = Deploy allied Vampire (species 12, blood-suck & bat morph)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyVampire
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 12

[EVENT_4]
COMMENT = Deploy allied Basilisk (species 16, poison bite)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyBasilisk
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 16

[EVENT_5]
COMMENT = Deploy hostile Black Dog (species 8, Hypnotic Gaze 97 + explosive corpse)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeBlackDog
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 8

[EVENT_6]
COMMENT = Deploy hostile Manticore (species 9, Quill 96)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeManticore
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 9

[EVENT_7]
COMMENT = Deploy hostile Wraith (species 13, naturally invisible + specialVision=100)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeWraith
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 13

[EVENT_8]
COMMENT = Deploy hostile Faun (species 19)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeFaun
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 19
""",
        ally_slots=(0, 1, 2, 3, 4),
        hostile_slots=(5, 6, 7, 8),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (7, 68, 4),
            4: (8, 68, 4),
            5: (11, 64, 4),
            6: (12, 64, 4),
            7: (11, 65, 4),
            8: (12, 65, 4),
        },
        summon_tiles=((12, 71, 4), (11, 70, 4), (9, 70, 4), (13, 71, 4), (10, 69, 4), (9, 69, 4)),
    ),
    "celtic1_totem_stack_and_disenchant": ArenaSpec(
        name="celtic1_totem_stack_and_disenchant",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy wounded allied Hero (50% HP) in Totem of Life range
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = WoundedHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 5
InitialHealth = 50

[EVENT_2]
COMMENT = Deploy wounded allied Unicorn (60% HP) in Totem of Life range
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = WoundedUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 7
InitialHealth = 60

[EVENT_3]
COMMENT = Deploy hostile Troll in Guardian/Pestilence/Fear/Lorelei range
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TotemTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21

[EVENT_4]
COMMENT = Deploy hostile Faun in totem range
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TotemFaun
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 19

[EVENT_5]
COMMENT = Deploy hostile Vampire in totem range
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TotemVampire
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 12
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4, 5),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
            5: (11, 65, 4),
        },
        ground_tiles=((11, 70, 4), (9, 69, 4), (10, 68, 4), (11, 66, 4), (9, 68, 4)),
    ),
    "celtic1_spying_eye_and_wraith_vision": ArenaSpec(
        name="celtic1_spying_eye_and_wraith_vision",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Spying Eye (species 22, sees invisible & Tornado-immune)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyEye
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 22

[EVENT_2]
COMMENT = Deploy allied Unicorn (species 7)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = VisionUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 7

[EVENT_3]
COMMENT = Deploy hostile Wraith (species 13, naturally invisible & specialVision=100)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ShadowWraith
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 13

[EVENT_4]
COMMENT = Deploy hostile Spying Eye (species 22)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeEye
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 22

[EVENT_5]
COMMENT = Deploy hostile Faun (species 19)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = VisionFaun
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 19
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4, 5),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
            5: (11, 65, 4),
        },
    ),
    "celtic1_necromancy_illusion_sacrifice": ArenaSpec(
        name="celtic1_necromancy_illusion_sacrifice",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Unicorn for buff/illusion/sacrifice interactions
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = NecroUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 7

[EVENT_2]
COMMENT = Deploy low-HP hostile Faun (15% HP) for quick corpse creation + Raise Dead (52)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CorpseFaun
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 19
InitialHealth = 15

[EVENT_3]
COMMENT = Deploy low-HP hostile Black Dog (15% HP, explosive corpse!)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = CorpseBlackDog
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 8
InitialHealth = 15

[EVENT_4]
COMMENT = Deploy full-HP hostile Vampire for Illusion (86) / Subversion (54) / Lure (50)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TargetVampire
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 12

[EVENT_5]
COMMENT = Deploy full-HP hostile Basilisk for Unsummon (60) / Lucifer's Farewell (79)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TargetBasilisk
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 16
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3, 4, 5),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (11, 64, 4),
            3: (12, 64, 4),
            4: (11, 65, 4),
            5: (12, 65, 4),
        },
    ),
    # --- Live-Wine Late-Game Progression, XP/Ranks, Alignment & Multi-Wizard Boss Arenas ---
    "celtic1_rank_lord_king_progression": ArenaSpec(
        name="celtic1_rank_lord_king_progression",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Rank=KING Redcap at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyKingRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
Rank = KING

[EVENT_2]
COMMENT = Deploy allied Rank=LORD Redcap (successor candidate) at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyLordRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
Rank = LORD

[EVENT_3]
COMMENT = Deploy ordinary allied Brownie (Law, LordXP=108) for Promotion=LORD trap & combat XP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RookieBrownie
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 1

[EVENT_4]
COMMENT = Deploy ordinary allied Goblin (Chaos) for Promotion=KING trap
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RookieGoblin
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 3

[EVENT_5]
COMMENT = Deploy hostile Rank=KING Troll boss at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BossKingTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21
Rank = KING

[EVENT_6]
COMMENT = Deploy hostile Rank=LORD Dragon (high mana-cost death refund) at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BossLordDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 18
Rank = LORD
InitialHealth = 120

[EVENT_7]
COMMENT = Deploy hostile Rank=LORD Redcap at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeLordRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 10
Rank = LORD

[EVENT_8]
COMMENT = TRAP promote Law creature at CF50 Redcap1_1 to LORD (IsAligned=LAW)
Valid = True
EventType = TRAP
NumberOfActions = 1
TriggerTarget = CREATURE_TYPE
TriggerLocation = CF50 Redcap1_1
TriggerArmy = Cornelius
IsAligned = LAW
TrapTargetLocation = CF50 Redcap1_1
TrapTarget = ACTIVE
Promotion = LORD

[EVENT_9]
COMMENT = TRAP promote Chaos creature reaching CF50 Hermes1 to KING (IsAligned=CHAOS)
Valid = True
EventType = TRAP
NumberOfActions = 1
TriggerTarget = CREATURE_TYPE
TriggerLocation = CF50 Hermes1
TriggerArmy = Cornelius
IsAligned = CHAOS
TrapTargetLocation = CF50 Hermes1
TrapTarget = ACTIVE
Promotion = KING

[EVENT_10]
COMMENT = EXPERIENCE award for slaying BossLordDragon
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
DependentCharacter = BossLordDragon
DependentCharacterStatus = DEAD_IN_BATTLE
ExperienceText = Slain Lord Dragon
ExperiencePoints = 50
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0, 1, 2, 3, 4),
        hostile_slots=(5, 6, 7),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (7, 68, 4),
            4: (8, 68, 4),
            5: (11, 64, 4),
            6: (12, 64, 4),
            7: (11, 65, 4),
        },
    ),
    "celtic1_alignment_gates_and_high_tier_spells": ArenaSpec(
        name="celtic1_alignment_gates_and_high_tier_spells",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy Law allied Unicorn (species 7) at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = LawUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 7

[EVENT_2]
COMMENT = Deploy Neutral allied Hero (species 5, Rank=LORD) at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = NeutralLordHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 5
Rank = LORD

[EVENT_3]
COMMENT = Deploy Chaos allied Black Dog (species 8) at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ChaosBlackDog
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 8

[EVENT_4]
COMMENT = Deploy hostile Rank=KING Dragon (18) at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BossKingDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 18
Rank = KING

[EVENT_5]
COMMENT = Deploy hostile Rank=LORD Minotaur (20) at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BossLordMinotaur
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 20
Rank = LORD

[EVENT_6]
COMMENT = Deploy hostile Rank=LORD Hydra (17) at CF50 Hermes1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BossLordHydra
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 17
Rank = LORD

[EVENT_7]
COMMENT = TRAP NotAligned=LAW creature entering CF50 Hermes1 gets TrapSpell=90 (Creature Explode)
Valid = True
EventType = TRAP
NumberOfActions = 1
TriggerTarget = CREATURE_TYPE
TriggerLocation = CF50 Hermes1
TriggerArmy = Cornelius
NotAligned = LAW
TrapTargetLocation = CF50 Hermes1
TrapSpell = 90
TrapTarget = ACTIVE

[EVENT_8]
COMMENT = EXPERIENCE award when BossLordMinotaur dies
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
DependentCharacter = BossLordMinotaur
DependentCharacterStatus = DEAD_IN_BATTLE
ExperienceText = Vanquished Lord Minotaur
ExperiencePoints = 35
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0, 1, 2, 3),
        hostile_slots=(4, 5, 6),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (7, 68, 4),
            4: (11, 64, 4),
            5: (12, 64, 4),
            6: (11, 65, 4),
        },
    ),
    "medieval16_dinas_emrys_boss_and_ranks": ArenaSpec(
        name="medieval16_dinas_emrys_boss_and_ranks",
        realm="Medieval",
        region_id=16,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Rank=KING Gargantua Troll at MM06 Ariadne
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Gargantua
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MM06 Ariadne
CreatureType = 21
Rank = KING

[EVENT_2]
COMMENT = Deploy allied Rank=LORD Hero at MM06 Ariadne
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PaladinHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MM06 Ariadne
CreatureType = 5
Rank = LORD

[EVENT_3]
COMMENT = Deploy hostile Rank=KING Dragon of ChaosOverlord at MM06 Twigkindle
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = OverlordKingDragon
DeploymentType = LOCATION
DeployedArmy = ChaosOverlord
Temporary = True
DeploymentLocation = MM06 Twigkindle
CreatureType = 18
Rank = KING

[EVENT_4]
COMMENT = Deploy hostile Rank=LORD Manticore of ChaosOverlord at MM06 Twigkindle
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = OverlordLordManticore
DeploymentType = LOCATION
DeployedArmy = ChaosOverlord
Temporary = True
DeploymentLocation = MM06 Twigkindle
CreatureType = 9
Rank = LORD

[EVENT_5]
COMMENT = Deploy hostile Rank=LORD Minotaur of ChaosOverlord at MM06 Gargantua
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = OverlordLordMinotaur
DeploymentType = LOCATION
DeployedArmy = ChaosOverlord
Temporary = True
DeploymentLocation = MM06 Gargantua
CreatureType = 20
Rank = LORD

[EVENT_6]
COMMENT = EXPERIENCE award for defeating OverlordLordManticore
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
DependentCharacter = OverlordLordManticore
DependentCharacterStatus = DEAD_IN_BATTLE
ExperienceText = Slain Overlord Manticore
ExperiencePoints = 100
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4, 5),
        slot_anchor={
            0: (87, 22, 7),
            1: (89, 24, 7),
            2: (88, 24, 7),
            3: (85, 28, 7),
            4: (86, 28, 7),
            5: (78, 24, 7),
        },
        wizard_cell=(87, 22, 7),
        walkable_tiles=(
            (87, 22, 7),
            (86, 23, 7),
            (88, 23, 7),
            (87, 24, 7),
            (85, 24, 7),
        ),
        summon_tiles=((86, 23, 7), (88, 23, 7), (87, 24, 7)),
        ground_tiles=((85, 28, 7), (86, 26, 7), (83, 25, 7)),
    ),
    "medieval16_overlord_multi_wizard_boss_duel": ArenaSpec(
        name="medieval16_overlord_multi_wizard_boss_duel",
        realm="Medieval",
        region_id=16,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied AI wizard Ariadne at MM06 Ariadne
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Ariadne
DeploymentType = LOCATION
DeployedArmy = Ariadne
Temporary = True
DeploymentLocation = MM06 Ariadne
Wizard = True
CanCastOnAllies = True

[EVENT_2]
COMMENT = DIPLOMACY to share Ariadne vision with Cornelius
Valid = True
EventType = DIPLOMACY
NumberOfActions = 1
Complete1 = 1
ViewArmy = Cornelius
DiplomacyArmy = Ariadne

[EVENT_3]
COMMENT = Deploy hostile Undead ChaosOverlord boss wizard at MM06 Twigkindle
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ChaosOverlord
DeploymentType = LOCATION
DeployedArmy = ChaosOverlord
Temporary = True
DeploymentLocation = MM06 Twigkindle
Wizard = True
Undead = True

[EVENT_4]
COMMENT = Deploy ChaosOverlord Rank=KING Troll bodyguard at MM06 Gargantua
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = OverlordKingTroll
DeploymentType = LOCATION
DeployedArmy = ChaosOverlord
Temporary = True
DeploymentLocation = MM06 Gargantua
CreatureType = 21
Rank = KING

[EVENT_5]
COMMENT = Re-deploy ChaosOverlord in place with InitialMana=50 after PrePause=24
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
Complete1 = 3
PrePause = 24
DependentCharacter = ChaosOverlord
DependentCharacterStatus = ALIVE_IN_BATTLE
DeployedCharacter = ChaosOverlord
DeploymentType = CHARACTER
DeployedArmy = ChaosOverlord
Temporary = True
DeployNextToCharacter = ChaosOverlord
Wizard = True
InitialMana = 50

[EVENT_6]
COMMENT = EXPERIENCE award for defeating OverlordKingTroll
Valid = True
EventType = EXPERIENCE
NumberOfActions = 1
DependentCharacter = OverlordKingTroll
DependentCharacterStatus = DEAD_IN_BATTLE
ExperienceText = Defeated Overlord Guard
ExperiencePoints = 150
ExperienceType = CHARACTER
ExperienceCharacter = Cornelius
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3),
        slot_anchor={
            0: (87, 22, 7),
            1: (89, 24, 7),
            2: (85, 28, 7),
            3: (78, 24, 7),
        },
        wizard_cell=(87, 22, 7),
        walkable_tiles=(
            (87, 22, 7),
            (86, 23, 7),
            (88, 23, 7),
            (87, 24, 7),
        ),
        summon_tiles=((86, 23, 7), (88, 23, 7), (87, 24, 7)),
        ground_tiles=((85, 28, 7), (86, 26, 7), (83, 25, 7)),
        ai_duel=True,
        exact_opening_ticks=4,
    ),
    # --- Live-Wine Late-Game Progression, XP/Ranks, Alignment & Multi-Wizard Boss Arenas ---
    "celtic1_xp_rank_king_succession": ArenaSpec(
        name="celtic1_xp_rank_king_succession",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy RedcapKing (species 10, wounded to 25% HP for easy kill after King promotion)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RedcapKing
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 25

[EVENT_2]
COMMENT = Deploy RedcapHeirA (will exceed King XP while RedcapKing lives)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RedcapHeirA
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_3]
COMMENT = Deploy RedcapHeirB (will stay Lord with lower XP than HeirA)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RedcapHeirB
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_4]
COMMENT = Deploy wounded hostile Brownie 1 for organic combat XP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = XpFodder1
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 1
InitialHealth = 30

[EVENT_5]
COMMENT = Deploy wounded hostile Brownie 2 for organic combat XP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = XpFodder2
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 1
InitialHealth = 30

[EVENT_6]
COMMENT = Deploy wounded hostile Dragon (10% HP) for massive XP & death mana refund
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = WoundedBossDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 18
InitialHealth = 10

[EVENT_7]
COMMENT = TRAP promote RedcapKing to KING at tick 6
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 6
TrapTarget = CHARACTER
TrapTargetCharacter = RedcapKing
Promotion = KING

[EVENT_8]
COMMENT = TRAP promote RedcapHeirA to KING at tick 10 (unique-King guard caps to Lord with XP > kingXp)
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 10
TrapTarget = CHARACTER
TrapTargetCharacter = RedcapHeirA
Promotion = KING

[EVENT_9]
COMMENT = TRAP promote RedcapHeirB to LORD at tick 12
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 12
TrapTarget = CHARACTER
TrapTargetCharacter = RedcapHeirB
Promotion = LORD
""",
        ally_slots=(0, 1, 2, 3),
        hostile_slots=(4, 5, 6),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (7, 68, 4),
            4: (11, 64, 4),
            5: (12, 64, 4),
            6: (11, 65, 4),
        },
        ground_tiles=((11, 64, 4), (11, 65, 4), (8, 67, 4), (9, 69, 4), (10, 68, 4)),
    ),
    "celtic1_xp_combat_and_mana_refund": ArenaSpec(
        name="celtic1_xp_combat_and_mana_refund",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Brownie (low LordXP=108, KingXP=270 for organic melee rank-up)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = XpBrownie
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 1

[EVENT_2]
COMMENT = Deploy allied Elf (ranged archer for LRC XP & rank damage scaling)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = XpElf
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 3

[EVENT_3]
COMMENT = Deploy allied Champion of Law (high-HP tank)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyChampLaw
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 20

[EVENT_4]
COMMENT = Deploy wounded hostile Zombie (30% HP)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RefundZombie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 14
InitialHealth = 30

[EVENT_5]
COMMENT = Deploy wounded hostile Centaur (20% HP, cost 39 -> mana refund)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RefundCentaur
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 2
InitialHealth = 20

[EVENT_6]
COMMENT = Deploy wounded hostile Dragon (12% HP, cost 175 -> big mana refund)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RefundDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 18
InitialHealth = 12
""",
        ally_slots=(0, 1, 2, 3),
        hostile_slots=(4, 5, 6),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (7, 68, 4),
            4: (11, 64, 4),
            5: (12, 64, 4),
            6: (11, 65, 4),
        },
        ground_tiles=((11, 64, 4), (12, 64, 4), (11, 65, 4), (9, 69, 4), (10, 68, 4)),
    ),
    "celtic1_alignment_law_chaos_storm": ArenaSpec(
        name="celtic1_alignment_law_chaos_storm",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy wounded allied Hero (60% HP) for Law Cure/Totem of Life
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = LawHero
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 5
InitialHealth = 60

[EVENT_2]
COMMENT = Deploy allied Unicorn
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = LawUnicorn
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 7

[EVENT_3]
COMMENT = Deploy hostile Troll
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StormTroll
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 21

[EVENT_4]
COMMENT = Deploy hostile Vampire
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StormVampire
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 12

[EVENT_5]
COMMENT = Deploy hostile Griffin (flyer for Earthbind 44 & Storm/Chain Lightning)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StormGriffin
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 4

[EVENT_6]
COMMENT = Deploy hostile Manticore
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = StormManticore
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 9
""",
        ally_slots=(0, 1, 2),
        hostile_slots=(3, 4, 5, 6),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (8, 67, 4),
            3: (11, 64, 4),
            4: (12, 64, 4),
            5: (11, 65, 4),
            6: (12, 65, 4),
        },
        ground_tiles=((11, 64, 4), (12, 64, 4), (11, 65, 4), (9, 68, 4), (10, 68, 4)),
    ),
    "celtic1_hermes_and_high_tier_spells": ArenaSpec(
        name="celtic1_hermes_and_high_tier_spells",
        realm="Celtic",
        region_id=1,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Champion of Law
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = HermesChamp
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 20

[EVENT_2]
COMMENT = Deploy hostile Dragon
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BossDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 18

[EVENT_3]
COMMENT = Deploy hostile Champion of Chaos
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BossChampChaos
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 23

[EVENT_4]
COMMENT = Deploy hostile Griffin
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BossGriffin
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 4

[EVENT_5]
COMMENT = Spawn Hermes (species 27) via authentic non-modal DIALOGUE
Valid = True
EventType = DIALOGUE
TimeElapsed = 2
SpeakingCharacter = Hermes
SpeechLocation = CF50 Hermes1
ScrollType = 4
Portrait = Hermes
Illuminate = True
HermesWait = True
SpeakerName = Hermes
Speech = Beware the high-tier spells!
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3, 4),
        slot_anchor={
            0: (10, 71, 4),
            1: (7, 67, 4),
            2: (13, 63, 7),
            3: (12, 63, 4),
            4: (13, 61, 7),
        },
        ground_tiles=((12, 63, 4), (11, 64, 4), (13, 63, 4), (9, 68, 4), (10, 68, 4)),
        auto_dismiss_dialogue=True,
    ),
    "greek12_labyrinth_boss_trio": ArenaSpec(
        name="greek12_labyrinth_boss_trio",
        realm="Greek",
        region_id=8,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Hero next to Cornelius in Greek R8 Colchis (fixed GP03)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GreekAllyHero
DeploymentType = CHARACTER
DeployedArmy = Cornelius
Temporary = True
DeployNextToCharacter = Cornelius
CreatureType = 5

[EVENT_2]
COMMENT = Deploy hostile Aeetes (Greek81.wzd) near Cornelius in fixed GP03
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Aeetes
DeploymentType = CHARACTER
DeployedArmy = Aeetes
Temporary = True
DeployNextToCharacter = Cornelius
Wizard = True

[EVENT_3]
COMMENT = Deploy hostile Medea (Greek82.wzd) near Aeetes in fixed GP03
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Medea
DeploymentType = CHARACTER
DeployedArmy = Medea
Temporary = True
DeployNextToCharacter = Aeetes
Wizard = True

[EVENT_4]
COMMENT = Deploy hostile Champion of Chaos guarding Aeetes
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GreekBossChamp
DeploymentType = CHARACTER
DeployedArmy = Aeetes
Temporary = True
DeployNextToCharacter = Aeetes
CreatureType = 23

[EVENT_5]
COMMENT = Deploy hostile Griffin guarding Medea
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GreekBossGriffin
DeploymentType = CHARACTER
DeployedArmy = Medea
Temporary = True
DeployNextToCharacter = Medea
CreatureType = 4
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3, 4, 5),
        slot_anchor={
            0: (18, 59, 6),
            1: (19, 59, 6),
            2: (20, 59, 6),
            3: (21, 59, 6),
            4: (21, 60, 6),
            5: (22, 59, 6),
        },
        wizard_cell=(18, 59, 6),
        walkable_tiles=(
            (18, 59, 6),
            (17, 59, 6),
            (18, 58, 6),
            (17, 58, 6),
            (19, 58, 6),
            (17, 60, 6),
        ),
        summon_tiles=((17, 59, 6), (18, 58, 6), (17, 58, 6), (19, 58, 6)),
        ground_tiles=((20, 59, 6), (21, 59, 6), (21, 60, 6), (22, 59, 6), (20, 60, 6)),
        ai_duel=True,
        exact_opening_ticks=2,
    ),
    "medieval16_overlord_finale_clash": ArenaSpec(
        name="medieval16_overlord_finale_clash",
        realm="Medieval",
        region_id=16,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        script="""\
[EVENT_1]
COMMENT = Deploy allied Champion of Law next to Cornelius in Medieval R16
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FinaleChampLaw
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MM06 Ariadne
CreatureType = 20

[EVENT_2]
COMMENT = Deploy hostile ChaosOverlord (Medieval161.wzd, Undead boss) at Twigkindle
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ChaosOverlord
DeploymentType = LOCATION
DeployedArmy = ChaosOverlord
Temporary = True
DeploymentLocation = MM06 Twigkindle
Wizard = True
Undead = True
InitialMana = 0

[EVENT_3]
COMMENT = Deploy hostile LawOverlord (Medieval163.wzd) at Gargantua
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = LawOverlord
DeploymentType = LOCATION
DeployedArmy = LawOverlord
Temporary = True
DeploymentLocation = MM06 Gargantua
Wizard = True
InitialMana = 0

[EVENT_4]
COMMENT = Deploy hostile Dragon serving ChaosOverlord
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = OverlordDragon
DeploymentType = LOCATION
DeployedArmy = ChaosOverlord
Temporary = True
DeploymentLocation = MM06 Twigkindle
CreatureType = 18

[EVENT_5]
COMMENT = Deploy hostile Vampire serving ChaosOverlord
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = OverlordVampire
DeploymentType = LOCATION
DeployedArmy = ChaosOverlord
Temporary = True
DeploymentLocation = MM06 Twigkindle
CreatureType = 12
""",
        ally_slots=(0, 1),
        hostile_slots=(2, 3, 4, 5),
        slot_anchor={
            0: (87, 22, 7),
            1: (89, 24, 7),
            2: (85, 28, 7),
            3: (78, 24, 7),
            4: (86, 28, 7),
            5: (85, 27, 7),
        },
        wizard_cell=(87, 22, 7),
        walkable_tiles=(
            (87, 22, 7),
            (86, 22, 7),
            (87, 23, 7),
            (86, 23, 7),
            (88, 22, 7),
            (88, 23, 7),
        ),
        summon_tiles=((86, 22, 7), (87, 23, 7), (86, 23, 7), (88, 23, 7)),
        ground_tiles=((85, 28, 7), (86, 28, 7), (85, 27, 7), (78, 24, 7), (86, 25, 7)),
        ai_duel=True,
        exact_opening_ticks=2,
    ),
}

# Verified PE32 spell pools grouped by targeting semantics (all 23 playable summons 1..23).
SUMMON_SPELLS: tuple[int, ...] = tuple(range(1, 24))
ENEMY_SPELLS: tuple[int, ...] = (33, 38, 43, 44, 46, 50, 54, 62, 71, 72, 73, 87, 89)
ALLY_SPELLS: tuple[int, ...] = (41, 42, 43, 53, 60, 74, 79, 80, 82, 85, 86, 90)
SELF_SPELLS: tuple[int, ...] = (78, 83, 84)
GROUND_SPELLS: tuple[int, ...] = (34, 35, 52, 55, 58, 65, 68, 69, 70, 75, 76, 77, 81, 88, 91, 92)

# Verified active/passive artifact object IDs safe for give_item + use_item fuzzing.
ACTIVE_ARTIFACT_POOL: tuple[int, ...] = (
    0, 2, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 24, 26, 27,
    28, 37, 42, 51, 52, 58, 60, 71, 72, 82, 84, 97, 105,
)

# Progression-tier player wizard profiles (early Celtic, mid Greek, late Medieval).
MIXED_PLAYER_WZDS: tuple[str, ...] = (
    "Wizards/_start.wzd",
    "Wizards/_startGREEK.wzd",
    "Wizards/_startMEDIEVAL.wzd",
)


@dataclass(frozen=True)
class FuzzCase:
    name: str
    arena: str
    seed: int
    ticks: int
    commands: tuple[str, ...]
    sav_save_tick: int | None = None
    difficulty: int = 1
    realm: str | None = None
    region_id: int | None = None
    load_sav_path: str | None = None
    base_tick: int = 1
    real_mission: bool = False
    player_wzd: str | None = None

    def command_script(self) -> str:
        sav_note = f" savTick={self.sav_save_tick}" if self.sav_save_tick is not None else ""
        wzd_note = f" wzd={self.player_wzd}" if self.player_wzd is not None else ""
        rm_note = ""
        if self.real_mission:
            rm_note = (
                f" realm={self.realm} region={self.region_id} "
                f"baseTick={self.base_tick} loadSav={Path(self.load_sav_path).name if self.load_sav_path else ''}"
            )
        header = (
            f"# Fuzz case {self.name} (arena={self.arena} difficulty={self.difficulty} "
            f"seed={self.seed} ticks={self.ticks}{sav_note}{wzd_note}{rm_note})\n"
        )
        return header + "\n".join(self.commands) + "\n"


@dataclass(frozen=True)
class RealMissionAnchor:
    realm: str
    region_id: int
    sav_path: Path
    base_tick: int
    difficulty: int
    slot_id: int
    source: str
    map_dims: tuple[int, int, int] = (80, 80, 24)

    @property
    def region_key(self) -> str:
        return f"{self.realm}_R{self.region_id}"


@dataclass(frozen=True)
class RealMissionState:
    base_tick: int
    player_owner: int
    wizard_slot: int
    wizard_cell: tuple[int, int, int]
    wizard_mana: int
    ally_slots: tuple[int, ...]
    hostile_slots: tuple[int, ...]
    slot_cells: dict[int, tuple[int, int, int]]
    hostile_wizard_slots: tuple[int, ...]
    object_cells: tuple[tuple[int, int, int], ...]
    inventory_count: int
    map_dims: tuple[int, int, int]


_REAL_MISSION_STATE_CACHE: dict[tuple[str, int], RealMissionState] = {}


def _fmt_cast(
    tick: int,
    spell_id: int,
    source_slot: int,
    target_slot: int,
    src_cell: tuple[int, int, int],
    dst_cell: tuple[int, int, int],
) -> str:
    return (
        f"cast {tick} {spell_id} {source_slot} {target_slot} "
        f"{src_cell[0]} {src_cell[1]} {src_cell[2]} "
        f"{dst_cell[0]} {dst_cell[1]} {dst_cell[2]}"
    )


def generate_random_case(
    seed: int,
    *,
    arena_name: str | None = None,
    ticks: int = 70,
    num_commands: int = 7,
    include_ai_duel: bool = True,
    sav_cutover_prob: float = 0.25,
    artifact_seed_prob: float = 0.35,
    live_targeting: bool = False,
    mix_player_wzds: bool = False,
) -> FuzzCase:
    """Deterministically generate a multi-command interactive fuzz stream.

    Covers all arenas (including ai_duel arenas by default), multi-actor /
    multi-slot give_item + use_item inventory exercise, and randomized
    mid-fuzz .sav save-and-continue cutovers.
    When live_targeting=True, casts use live -1/-1/-1 source/target coords,
    -2 nearest living foe, relative ground offsets, and move_nearest_item on
    ground-artifact arenas so late-tick commands stay engaged with moving actors.
    When mix_player_wzds=True, rotates early/mid/late player wizard profiles
    (_start.wzd, _startGREEK.wzd, _startMEDIEVAL.wzd) across random seeds.
    """
    rng = random.Random(seed * 0x9E3779B1 ^ 0x517CC1B7)
    if include_ai_duel:
        arena_names = sorted(ARENAS.keys())
    else:
        arena_names = sorted(k for k, a in ARENAS.items() if not a.ai_duel)
    chosen_arena = arena_name or rng.choice(arena_names)
    arena = ARENAS[chosen_arena]

    chosen_wzd: str | None = None
    if mix_player_wzds:
        chosen_wzd = rng.choice(MIXED_PLAYER_WZDS)
        if chosen_wzd == arena.player_wzd:
            chosen_wzd = None

    arena_ground_obj_ids: tuple[int, ...] = tuple(
        int(line.split("=", 1)[1].strip())
        for line in arena.script.splitlines()
        if line.strip().startswith("DeployedArtefact")
    )
    arena_has_portal = "EventType = PORTAL" in arena.script

    prng_seed = (seed * 1103515245 + 12345) & 0x7FFF
    if prng_seed == 0:
        prng_seed = 18

    wiz_cell = arena.wizard_cell
    non_wiz_allies = [s for s in arena.ally_slots if s != 0]

    # Decide whether to inject a mid-fuzz .sav save-and-continue cutover.
    sav_save_tick: int | None = None
    post_seed: int | None = None
    if sav_cutover_prob > 0.0 and ticks >= 48 and rng.random() < sav_cutover_prob:
        lo_save = 18
        hi_save = max(lo_save, min(ticks - 24, ticks // 2))
        sav_save_tick = rng.randint(lo_save, hi_save)
        post_seed = ((seed * 214013 + 2531011) >> 4) & 0x7FFF
        if post_seed == 0:
            post_seed = 29

    # Optionally seed randomized artifacts across wizard and/or allied slots so
    # use_item exercises non-zero actor slots and non-zero inventory indices.
    cmds: list[str] = [f"reseed 1 {prng_seed}"]
    seeded_inv_counts: dict[int, int] = {}
    should_seed_items = (
        artifact_seed_prob > 0.0
        and bool(arena.ally_slots)
        and (bool(arena.artifact_tiles) or rng.random() < artifact_seed_prob)
    )
    if should_seed_items:
        recipients: list[int] = [0] if 0 in arena.ally_slots else [arena.ally_slots[0]]
        if non_wiz_allies and rng.random() < 0.55:
            extra_actor = rng.choice(non_wiz_allies)
            if extra_actor not in recipients:
                recipients.append(extra_actor)
        for recipient in recipients:
            n_items = rng.randint(2, 4) if recipient == 0 else rng.randint(1, 3)
            for _ in range(n_items):
                oid = rng.choice(ACTIVE_ARTIFACT_POOL)
                cmds.append(f"give_item 2 {recipient} {oid}")
            seeded_inv_counts[recipient] = n_items

    # Partition action ticks around sav_save_tick (draining NetClient's 2-tick delay
    # cleanly before save_tick) or sample across [4, ticks - 8].
    if sav_save_tick is not None:
        pre_count = max(1, num_commands // 2)
        post_count = max(1, num_commands - pre_count)
        pre_hi = max(6, sav_save_tick - 4)
        post_lo = sav_save_tick + 2
        post_hi = max(post_lo + 2, ticks - 8)
        pre_ticks = sorted(rng.randint(4, pre_hi) for _ in range(pre_count))
        post_ticks = sorted(rng.randint(post_lo, post_hi) for _ in range(post_count))
    else:
        hi_tick = max(8, ticks - 8)
        pre_ticks = sorted(rng.randint(4, hi_tick) for _ in range(num_commands))
        post_ticks = []

    def _emit_action(idx_cmd: int, t: int) -> str:
        nonlocal wiz_cell
        roll = rng.random()
        has_item_context = bool(seeded_inv_counts) or bool(arena.artifact_tiles)
        if live_targeting and arena_ground_obj_ids and roll < 0.14:
            actor = rng.choice(arena.ally_slots)
            oid = rng.choice(arena_ground_obj_ids)
            return f"move_nearest_item {t} {actor} {oid}"
        if live_targeting and arena_has_portal and idx_cmd >= max(1, num_commands // 2) and roll < 0.12:
            actor = 0 if 0 in arena.ally_slots else arena.ally_slots[0]
            return f"move_portal {t} {actor}"
        if arena.artifact_tiles and non_wiz_allies and idx_cmd == 0 and roll < 0.55:
            # Send courier onto an artifact tile early so pickup/teleport can resolve.
            actor = non_wiz_allies[0]
            dest = rng.choice(arena.artifact_tiles)
            return f"move {t} {actor} {dest[0]} {dest[1]} {dest[2]}"
        if has_item_context and roll < (0.24 if seeded_inv_counts else 0.16):
            # Exercise opcode-8 use_item across varying actor slots and inventory indices.
            if seeded_inv_counts and rng.random() < 0.85:
                actor = rng.choice(sorted(seeded_inv_counts.keys()))
                inv_cap = seeded_inv_counts[actor]
                if rng.random() < 0.85:
                    inv_slot = rng.randrange(inv_cap)
                else:
                    inv_slot = rng.randint(0, max(3, inv_cap))
            else:
                actor = rng.choice(arena.ally_slots)
                inv_slot = rng.randint(0, max(2, len(arena.artifact_tiles)))
            return f"use_item {t} {actor} {inv_slot}"
        if roll < 0.34:
            # Move an ally or Cornelius.
            actor = rng.choice(arena.ally_slots)
            dest = rng.choice(arena.walkable_tiles)
            if actor == 0:
                wiz_cell = dest
            return f"move {t} {actor} {dest[0]} {dest[1]} {dest[2]}"
        if roll < 0.44:
            # Stop an ally or Cornelius (interrupts motion or cast).
            actor = rng.choice(arena.ally_slots)
            return f"stop {t} {actor}"
        if roll < 0.58 and non_wiz_allies and arena.hostile_slots:
            # Attack / retarget command.
            attacker = rng.choice(non_wiz_allies)
            target = rng.choice(arena.hostile_slots)
            return f"attack {t} {attacker} {target}"
        # Cast from Cornelius (slot 0) across all spell families.
        cat = rng.choices(
            ["enemy", "ally", "ground", "summon", "self"],
            weights=[0.34, 0.24, 0.22, 0.12, 0.08],
            k=1,
        )[0]
        if cat == "enemy" and arena.hostile_slots:
            sp = rng.choice(ENEMY_SPELLS)
            if live_targeting:
                if not arena.ai_duel and rng.random() < 0.45:
                    return f"cast {t} {sp} 0 -2 -1 -1 -1 -1 -1 -1"
                tgt = rng.choice(arena.hostile_slots)
                return f"cast {t} {sp} 0 {tgt} -1 -1 -1 -1 -1 -1"
            tgt = rng.choice(arena.hostile_slots)
            dst = arena.slot_anchor[tgt]
            return _fmt_cast(t, sp, 0, tgt, wiz_cell, dst)
        if cat == "ally" and non_wiz_allies:
            sp = rng.choice(ALLY_SPELLS)
            tgt = rng.choice(non_wiz_allies)
            if live_targeting:
                return f"cast {t} {sp} 0 {tgt} -1 -1 -1 -1 -1 -1"
            dst = arena.slot_anchor[tgt]
            return _fmt_cast(t, sp, 0, tgt, wiz_cell, dst)
        if cat == "self":
            sp = rng.choice(SELF_SPELLS)
            if live_targeting:
                return f"cast {t} {sp} 0 0 -1 -1 -1 -1 -1 -1"
            return _fmt_cast(t, sp, 0, 0, wiz_cell, wiz_cell)
        if cat == "summon":
            sp = rng.choice(SUMMON_SPELLS)
            if live_targeting:
                dx = rng.choice((-2, -1, 0, 1, 2))
                dy = rng.choice((-2, -1, 1, 2)) if dx == 0 else rng.choice((-2, -1, 0, 1, 2))
                return f"cast {t} {sp} 0 -1 -1 -1 -1 -1 {dx} {dy}"
            dst = rng.choice(arena.summon_tiles)
            return _fmt_cast(t, sp, 0, -1, wiz_cell, dst)
        sp = rng.choice(GROUND_SPELLS)
        if live_targeting and rng.random() < 0.55:
            dx = rng.randint(-4, 4)
            dy = rng.randint(-4, 4)
            if dx == 0 and dy == 0:
                dx = 2
            return f"cast {t} {sp} 0 -1 -1 -1 -1 -1 {dx} {dy}"
        dst = rng.choice(arena.ground_tiles)
        if sp == 55:
            wiz_cell = dst
        if live_targeting:
            return f"cast {t} {sp} 0 -1 -1 -1 -1 {dst[0]} {dst[1]} {dst[2]}"
        return _fmt_cast(t, sp, 0, -1, wiz_cell, dst)

    for idx_cmd, t in enumerate(pre_ticks):
        cmds.append(_emit_action(idx_cmd, t))
    if sav_save_tick is not None and post_seed is not None:
        cmds.append(f"save {sav_save_tick} 0 0 1")
        cmds.append(f"reseed {sav_save_tick} {post_seed}")
        for idx_off, t in enumerate(post_ticks):
            cmds.append(_emit_action(len(pre_ticks) + idx_off, t))

    name_suffix = f"_sav{sav_save_tick}" if sav_save_tick is not None else ""
    if chosen_wzd is not None:
        wtag = Path(chosen_wzd).stem.lstrip("_").lower()
        name_suffix += f"_{wtag}"
    return FuzzCase(
        name=f"fuzz_s{seed}_{chosen_arena}{name_suffix}",
        arena=chosen_arena,
        seed=arena.fixed_map_seed if arena.fixed_map_seed is not None else prng_seed,
        ticks=ticks,
        commands=tuple(cmds),
        sav_save_tick=sav_save_tick,
        player_wzd=chosen_wzd,
    )


def generate_motif_cases() -> list[FuzzCase]:
    """Curated high-yield interactive command motifs targeting cross-system edge cases."""
    return [
        FuzzCase(
            name="motif_move_cancel_cast_recast",
            arena="skirmish_mixed",
            seed=101,
            ticks=60,
            commands=(
                "reseed 1 101",
                # Start casting Fireball at foe, immediately move Cornelius mid-windup, then cast Lightning.
                _fmt_cast(4, 71, 0, 3, (10, 71, 4), (11, 64, 4)),
                "move 6 0 12 71 4",
                "stop 12 0",
                _fmt_cast(16, 72, 0, 3, (12, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_buff_stack_mid_melee",
            arena="spell_combo_lab",
            seed=202,
            ticks=75,
            commands=(
                "reseed 1 202",
                "attack 4 1 2",
                # Stack Bloodlust (42) + Haste (82) + Ironskin (74) while Hero fights Troll, then Disenchant (43).
                _fmt_cast(6, 42, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(22, 82, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(38, 74, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(54, 43, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_petrify_disenchant_mid_combat",
            arena="spell_combo_lab",
            seed=303,
            ticks=70,
            commands=(
                "reseed 1 303",
                "attack 4 1 2",
                # Gorgon Stare (46) on Troll, then Fireball (71), then Disenchant (43) on Troll.
                _fmt_cast(6, 46, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(24, 71, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(42, 43, 0, 2, (10, 71, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_teleport_while_moving_and_cast",
            arena="skirmish_mixed",
            seed=404,
            ticks=65,
            commands=(
                "reseed 1 404",
                "move 4 0 14 71 4",
                "attack 4 1 3",
                # Teleport Cornelius mid-walk, then immediately summon Brownie + cast Fireball.
                _fmt_cast(8, 55, 0, -1, (10, 71, 4), (9, 69, 4)),
                _fmt_cast(24, 1, 0, -1, (9, 69, 4), (10, 69, 4)),
                _fmt_cast(42, 71, 0, 3, (9, 69, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_retarget_stop_reengage_crowd",
            arena="crowd_ranged_flyer",
            seed=505,
            ticks=75,
            commands=(
                "reseed 1 505",
                "attack 4 1 3",
                "attack 4 2 4",
                # Retarget mid-flight / mid-motion, stop, move, re-attack + Earthbind (44) on flying Manticore.
                _fmt_cast(8, 44, 0, 3, (10, 71, 4), (11, 64, 4)),
                "attack 14 1 4",
                "stop 20 2",
                "move 24 2 10 69 4",
                "attack 34 2 3",
                _fmt_cast(38, 87, 0, 4, (10, 71, 4), (12, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_subversion_and_illusion_clash",
            arena="skirmish_mixed",
            seed=606,
            ticks=75,
            commands=(
                "reseed 1 606",
                "attack 4 1 3",
                "attack 4 2 4",
                # Subvert foe (54), create Illusion of ally (86), cast Cure (41) on ally.
                _fmt_cast(6, 54, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(26, 86, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(46, 41, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_fire_and_totem_overlap",
            arena="spell_combo_lab",
            seed=707,
            ticks=75,
            commands=(
                "reseed 1 707",
                "move 4 1 9 69 4",
                # Cast Fire (58) at (9,69,4), then place Totem of Life (69) on top (PE32 cancels Fire!), then Gooey Blob (33).
                _fmt_cast(6, 58, 0, -1, (10, 71, 4), (9, 69, 4)),
                _fmt_cast(24, 69, 0, -1, (10, 71, 4), (9, 69, 4)),
                _fmt_cast(44, 33, 0, 2, (10, 71, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_self_form_switch_combat",
            arena="skirmish_mixed",
            seed=808,
            ticks=75,
            commands=(
                "reseed 1 808",
                "attack 4 1 3",
                # Equip Scythian Bow (78), move Cornelius, then switch to Excalibur (83) and cast Invisibility (85) on ally.
                _fmt_cast(6, 78, 0, 0, (10, 71, 4), (10, 71, 4)),
                "move 20 0 11 70 4",
                _fmt_cast(32, 83, 0, 0, (11, 70, 4), (11, 70, 4)),
                _fmt_cast(52, 85, 0, 2, (11, 70, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_undead_dragon_judgement_fireball",
            arena="undead_necro_clash",
            seed=909,
            ticks=75,
            commands=(
                "reseed 1 909",
                "attack 4 1 3",
                "attack 4 2 4",
                # Super Fireball (89) at Dragon, Judgement (81) AoE, Pestilence (65) on undead/living mix.
                _fmt_cast(6, 89, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(26, 81, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(46, 65, 0, -1, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_ranged_elf_basilisk_tornado_mist",
            arena="ranged_status_storm",
            seed=1010,
            ticks=75,
            commands=(
                "reseed 1 1010",
                "attack 4 1 3",
                "attack 4 2 4",
                # Cast Magic Mist (77) + Tornado (75) + Sloth (68) mid ranged-vs-gaze clash.
                _fmt_cast(6, 77, 0, -1, (10, 71, 4), (10, 66, 4)),
                _fmt_cast(26, 75, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(46, 68, 0, -1, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_levitate_ornithopter_bury",
            arena="ranged_status_storm",
            seed=1111,
            ticks=75,
            commands=(
                "reseed 1 1111",
                "attack 4 2 4",
                # Ornithopter (84) on Cornelius, Levitate (80) on Elf, Bury (38) on Troll.
                _fmt_cast(6, 84, 0, 0, (10, 71, 4), (10, 71, 4)),
                _fmt_cast(24, 80, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(44, 38, 0, 4, (10, 71, 4), (12, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_medieval1_castle_elevation_cast",
            arena="medieval1_carbonek_castle",
            seed=1212,
            ticks=65,
            commands=(
                "reseed 1 1212",
                "move 4 0 49 74 6",
                "attack 4 1 2",
                # Multi-Z castle terrace: cast Fireball (71) & Earthbind (44) against courtyard Skeleton & flying Griffin.
                _fmt_cast(12, 71, 0, 2, (49, 75, 6), (48, 73, 6)),
                _fmt_cast(32, 44, 0, 3, (49, 74, 6), (49, 73, 6)),
            ),
        ),
        FuzzCase(
            name="motif_greek8_door_breach_combat",
            arena="greek8_colchis_doors",
            seed=1313,
            ticks=90,
            commands=(
                "reseed 1 1313",
                # Move Cornelius on palace stairs (z=6->5), cast Fireball (71) at PalaceGuard, summon Brownie, and sprint CellRunner through opened door at tick 14.
                "move 4 0 18 55 6",
                _fmt_cast(10, 71, 0, 2, (18, 57, 6), (19, 59, 6)),
                "move 14 1 8 48 7",
                _fmt_cast(30, 1, 0, -1, (18, 55, 6), (17, 56, 6)),
            ),
        ),
        FuzzCase(
            name="motif_river_bridge_collapse_cast",
            arena="celtic1_river_bridge_hazards",
            seed=1414,
            ticks=65,
            commands=(
                "reseed 1 1414",
                # Bridge collapses at tick 12 dropping BridgeBrownie into river while PopGuard holds PoP & Cornelius casts Lightning (72) + Fire (58).
                _fmt_cast(6, 72, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(26, 58, 0, -1, (10, 71, 4), (11, 64, 4)),
                "move 36 1 24 57 6",
            ),
        ),
        FuzzCase(
            name="motif_artifact_pickup_teleport_use_item",
            arena="celtic1_artifact_courier_clash",
            seed=1515,
            ticks=165,
            commands=(
                "reseed 1 1515",
                # Courier picks up Fruit at (14,53,4) -> 54-tick teleport to Cornelius -> Fireball duel -> opcode-8 use_item heal.
                "move 4 1 14 53 4",
                _fmt_cast(8, 71, 0, 2, (10, 71, 4), (7, 67, 4)),
                "use_item 138 0 0",
            ),
        ),
        FuzzCase(
            name="motif_tangle_vine_fire_super_fireball",
            arena="spell_combo_lab",
            seed=1616,
            ticks=125,
            commands=(
                "reseed 1 1616",
                "attack 4 1 2",
                # Cast Tangle Vine (35) wall, ignite with Fire (58), then blast terrain & vines with Super Fireball (62).
                _fmt_cast(6, 35, 0, -1, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(26, 58, 0, -1, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(52, 62, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(86, 41, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_lucifer_unsummon_raise_dead_cycle",
            arena="skirmish_mixed",
            seed=1717,
            ticks=130,
            commands=(
                "reseed 1 1717",
                "attack 4 1 3",
                "attack 4 2 4",
                # Arm Lucifer's Farewell (79) on ally Redcap, Unsummon (60) ally Brownie, kill foe with Lightning (72), then Raise Dead (52) & Creature Explode (90).
                _fmt_cast(6, 79, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(24, 60, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(44, 72, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(68, 52, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(94, 90, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_totem_trio_storm_meteor_long",
            arena="undead_necro_clash",
            seed=1818,
            ticks=145,
            commands=(
                "reseed 1 1818",
                "attack 4 1 3",
                "attack 4 2 4",
                # Place Guardian (70), Totem of Fear (91), Lorelei (92), then Storm Lightning (88) + Meteor Shower (34).
                _fmt_cast(6, 70, 0, -1, (10, 71, 4), (9, 69, 4)),
                _fmt_cast(26, 91, 0, -1, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(46, 92, 0, -1, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(68, 88, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(96, 34, 0, -1, (10, 71, 4), (12, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_terror_lure_mindbolt_clone_medieval",
            arena="medieval1_carbonek_castle",
            seed=1919,
            ticks=120,
            commands=(
                "reseed 1 1919",
                "attack 4 1 2",
                # Multi-Z castle terrace: Terror (76) flee + Lure (50) ballistic orb + Mind Bolt (73) + Clone (53) of Hero.
                _fmt_cast(6, 76, 0, -1, (49, 76, 6), (48, 73, 6)),
                _fmt_cast(28, 50, 0, 2, (49, 76, 6), (48, 73, 6)),
                _fmt_cast(50, 73, 0, 3, (49, 76, 6), (49, 73, 6)),
                _fmt_cast(74, 53, 0, 1, (49, 76, 6), (50, 76, 6)),
            ),
        ),
        FuzzCase(
            name="motif_greek8_palace_tornado_mist_subversion",
            arena="greek8_colchis_doors",
            seed=2020,
            ticks=135,
            commands=(
                "reseed 1 2020",
                # Door opens at tick 10; cast Magic Mist (77), Tornado (75) on palace stairs, Subversion (54) on Manticore, Teleport (55), and move CellRunner.
                _fmt_cast(6, 77, 0, -1, (18, 59, 6), (18, 57, 6)),
                "move 14 1 8 48 7",
                _fmt_cast(28, 75, 0, -1, (18, 59, 6), (18, 56, 6)),
                _fmt_cast(56, 54, 0, 2, (18, 59, 6), (19, 59, 6)),
                _fmt_cast(88, 55, 0, -1, (18, 59, 6), (17, 56, 6)),
            ),
        ),
        FuzzCase(
            name="motif_long_horizon_expiry_river_bridge",
            arena="celtic1_river_bridge_hazards",
            seed=2121,
            ticks=180,
            commands=(
                "reseed 1 2121",
                # 180-tick horizon: bridge collapses at tick 12 while Gorgon Stare (46) + Levitate (80) + Earthbind (44) + Fire (58) + Disenchant (43) run to expiry.
                _fmt_cast(6, 46, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(28, 80, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(56, 44, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(84, 58, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(120, 43, 0, 3, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_lh_castle_siege_spell_marathon",
            arena="medieval1_carbonek_castle",
            seed=3101,
            ticks=260,
            commands=(
                "reseed 1 3101",
                # 260-tick Medieval multi-Z castle siege: Hero melee vs Skeleton & flying Griffin, Iron Skin, Brownie summon, Earthbind drop, Lightning, Fireball, Tornado, Disenchant.
                "attack 4 1 2",
                _fmt_cast(6, 74, 0, 1, (49, 76, 6), (50, 76, 6)),
                _fmt_cast(28, 1, 0, -1, (49, 76, 6), (48, 75, 6)),
                _fmt_cast(56, 44, 0, 3, (49, 76, 6), (49, 73, 6)),
                _fmt_cast(88, 72, 0, 3, (49, 76, 6), (49, 73, 6)),
                _fmt_cast(124, 71, 0, 2, (49, 76, 6), (48, 73, 6)),
                _fmt_cast(160, 75, 0, -1, (49, 76, 6), (48, 73, 6)),
                _fmt_cast(198, 43, 0, -1, (49, 76, 6), (48, 73, 6)),
                "move 230 0 49 74 6",
            ),
        ),
        FuzzCase(
            name="motif_lh_combat_corpse_illusion_marathon",
            arena="ranged_status_storm",
            seed=3102,
            ticks=280,
            commands=(
                "reseed 1 3102",
                # 280-tick combat + Illusion + Scythian Bow + Excalibur + corpse decay + Raise Dead + Lucifer's Farewell + Unsummon.
                "attack 4 1 3",
                "attack 4 2 4",
                _fmt_cast(6, 86, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(26, 78, 0, 0, (10, 71, 4), (10, 71, 4)),
                _fmt_cast(52, 83, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(96, 72, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(148, 52, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(192, 79, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(232, 60, 0, 2, (10, 71, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_lh_artifact_courier_buff_disenchant",
            arena="celtic1_artifact_courier_clash",
            seed=3103,
            ticks=240,
            commands=(
                "reseed 1 3103",
                # 240-tick artifact courier pickup -> teleport -> buff-stacking (Iron Skin, Haste, Invisibility, Scythian Bow) -> use_item -> multi-wave Disenchant.
                "move 4 1 14 53 4",
                _fmt_cast(8, 74, 0, 0, (10, 71, 4), (10, 71, 4)),
                _fmt_cast(28, 82, 0, 0, (10, 71, 4), (10, 71, 4)),
                _fmt_cast(52, 85, 0, 0, (10, 71, 4), (10, 71, 4)),
                _fmt_cast(76, 78, 0, 0, (10, 71, 4), (10, 71, 4)),
                _fmt_cast(108, 71, 0, 2, (10, 71, 4), (7, 67, 4)),
                "use_item 138 0 0",
                _fmt_cast(160, 43, 0, 0, (10, 71, 4), (10, 71, 4)),
                _fmt_cast(196, 1, 0, -1, (10, 71, 4), (9, 70, 4)),
            ),
        ),
        FuzzCase(
            name="motif_lh_terrain_fire_collapse_cascade",
            arena="celtic1_river_bridge_hazards",
            seed=3104,
            ticks=260,
            commands=(
                "reseed 1 3104",
                # 260-tick terrain/fire/collapse cascade: bridge collapses at t=12, Tangle Vine + Fire + Super Fireball (1875-slot overflow + ET 49 shielding) + Fireball (89) + Meteor Shower (34) + Gooey Blob (33).
                _fmt_cast(6, 35, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(34, 58, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(76, 62, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(124, 89, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(156, 34, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(196, 33, 0, -1, (10, 71, 4), (11, 64, 4)),
                "move 226 1 24 57 6",
            ),
        ),
        FuzzCase(
            name="motif_ai_duel_celtic_camulos_clash",
            arena="celtic1_enemy_wizard_duel",
            seed=4101,
            ticks=180,
            commands=(
                "reseed 1 4101",
                # 180-tick live enemy-wizard duel vs Camulos (Celtic11.wzd): Super Fireball (89)
                # intercept on Camulos's summoned Skeleton, Hero buffs (Iron Skin + Haste),
                # Redcap escort clash, and follow-up Fireball (71) / Lightning (72).
                _fmt_cast(9, 89, 0, 1, (10, 71, 4), (11, 64, 4)),
                "attack 24 2 3",
                _fmt_cast(38, 74, 0, 2, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(62, 82, 0, 2, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(92, 71, 0, 1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(126, 72, 0, 1, (10, 71, 4), (11, 64, 4)),
                "move 152 0 11 70 4",
            ),
        ),
        FuzzCase(
            name="motif_ai_duel_greek_three_wizards",
            arena="greek1_multi_wizard_duel",
            seed=4102,
            ticks=160,
            commands=(
                "reseed 1 4102",
                # 160-tick 3-wizard Greek R1 duel (Cornelius at (7,32,2) + allied AI Lucan vs hostile AI Odysseus)
                # with Cornelius buffs, summons, and movement while Odysseus & Lucan cast autonomously.
                _fmt_cast(8, 74, 0, 0, (7, 32, 2), (7, 32, 2)),
                _fmt_cast(30, 82, 0, 0, (7, 32, 2), (7, 32, 2)),
                _fmt_cast(56, 1, 0, -1, (7, 32, 2), (7, 33, 2)),
                "move 84 0 7 33 2",
                _fmt_cast(112, 78, 0, 0, (7, 33, 2), (7, 33, 2)),
            ),
        ),
        FuzzCase(
            name="motif_ai_duel_medieval_castle_wizards",
            arena="medieval1_castle_wizard_duel",
            seed=4103,
            ticks=160,
            commands=(
                "reseed 1 4103",
                # 160-tick 4-wizard Medieval R1 multi-Z castle duel (Cornelius + allied Lucan & Ariadne
                # vs wounded hostile Gurgurant) with Cornelius spells & movement.
                _fmt_cast(8, 74, 0, 0, (49, 76, 6), (49, 76, 6)),
                _fmt_cast(32, 1, 0, -1, (49, 76, 6), (49, 75, 6)),
                _fmt_cast(64, 58, 0, -1, (49, 76, 6), (48, 74, 6)),
                "move 96 0 49 75 6",
                _fmt_cast(124, 82, 0, 0, (49, 75, 6), (49, 75, 6)),
            ),
        ),
        FuzzCase(
            name="motif_gap_ranged_ballistic_gallery",
            arena="ranged_ballistic_gallery",
            seed=5101,
            ticks=105,
            commands=(
                "reseed 1 5101",
                # Ranged projectile gallery: Elf (93 Arrow), Centaur (95 Spear), Brownie (94 Stone),
                # Manticore (96 Quill, flying + moving), vs Black Dog (97 Hypnotic Gaze), Redcap (94), Troll.
                "attack 4 1 7",
                "attack 4 2 7",
                "attack 4 3 5",
                "attack 4 4 6",
                "move 26 4 10 68 4",
                "attack 40 4 7",
                _fmt_cast(52, 41, 0, 1, (10, 71, 4), (7, 67, 4)),
                "attack 70 1 5",
            ),
        ),
        FuzzCase(
            name="motif_gap_champions_and_dragon_ranged",
            arena="champions_and_dragon_clash",
            seed=5102,
            ticks=115,
            commands=(
                "reseed 1 5102",
                # Heavy ranged & champion clash: Champ of Law (101 Paralysis Ray) vs Dragon (99 Fire Attack),
                # Griffin (4) vs Champ of Chaos (102 Pestilence Bolt), plus Cure (41) & Disenchant (43).
                "attack 4 1 4",
                "attack 4 2 3",
                _fmt_cast(32, 41, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(62, 43, 0, 1, (10, 71, 4), (7, 67, 4)),
                "attack 80 1 3",
            ),
        ),
        FuzzCase(
            name="motif_gap_summon_elf_redcap_skel_griffin",
            arena="skirmish_mixed",
            seed=5103,
            ticks=115,
            commands=(
                "reseed 1 5103",
                # Directly cast the 4 affordable uncovered summons: Elf (3), Redcap (10), Skeleton (11), Griffin (4),
                # then order freshly summoned Elf (slot 5) & Redcap (slot 6) to fire ranged attacks at hostiles.
                _fmt_cast(4, 3, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(22, 10, 0, -1, (10, 71, 4), (9, 70, 4)),
                _fmt_cast(40, 11, 0, -1, (10, 71, 4), (12, 71, 4)),
                _fmt_cast(58, 4, 0, -1, (10, 71, 4), (13, 71, 4)),
                "attack 78 5 3",
                "attack 82 6 4",
            ),
        ),
        FuzzCase(
            name="motif_gap_summon_dragon_fire_attack",
            arena="spell_combo_lab",
            seed=5104,
            ticks=110,
            commands=(
                "reseed 1 5104",
                # Directly cast Dragon (18, 175 mana) and engage hostile Troll (2) & Griffin (3) with Fire Attack (99).
                _fmt_cast(4, 18, 0, -1, (10, 71, 4), (11, 70, 4)),
                "attack 30 4 2",
                "attack 68 4 3",
            ),
        ),
        FuzzCase(
            name="motif_gap_summon_champ_law_paralysis",
            arena="spell_combo_lab",
            seed=5105,
            ticks=110,
            commands=(
                "reseed 1 5105",
                # Directly cast Champion of Law (20, 175 mana) and attack hostile Troll (2) & Griffin (3) with Paralysis Ray (101).
                _fmt_cast(4, 20, 0, -1, (10, 71, 4), (11, 70, 4)),
                "attack 30 4 2",
                "attack 68 4 3",
            ),
        ),
        FuzzCase(
            name="motif_gap_summon_champ_chaos_pestilence",
            arena="spell_combo_lab",
            seed=5106,
            ticks=110,
            commands=(
                "reseed 1 5106",
                # Directly cast Champion of Chaos (23, 175 mana) and attack hostile Troll (2) & Griffin (3) with Pestilence Bolt (102).
                _fmt_cast(4, 23, 0, -1, (10, 71, 4), (11, 70, 4)),
                "attack 30 4 2",
                "attack 68 4 3",
            ),
        ),
        FuzzCase(
            name="motif_gap_scythian_bow_excalibur_guardian",
            arena="spell_combo_lab",
            seed=5107,
            ticks=140,
            commands=(
                "reseed 1 5107",
                # Equip Scythian Bow (78) and fire Magic Arrow (98) at hostile Troll (2),
                # drop Guardian Totem (70) to fire Bolt Lightning (100), then equip Excalibur (83) and melee.
                _fmt_cast(4, 78, 0, 0, (10, 71, 4), (10, 71, 4)),
                "attack 36 0 2",
                _fmt_cast(66, 70, 0, -1, (10, 71, 4), (9, 69, 4)),
                _fmt_cast(94, 83, 0, 0, (10, 71, 4), (10, 71, 4)),
                "attack 124 0 2",
            ),
        ),
        FuzzCase(
            name="motif_gap_castle_elevation_ballistic",
            arena="medieval1_castle_ballistic_crossfire",
            seed=5108,
            ticks=115,
            commands=(
                "reseed 1 5108",
                # Multi-Z Carbonek castle terrace ranged crossfire: Elf (93), Centaur (95), Redcap (94),
                # Manticore (96), plus Ornithopter (84) flight and Earthbind (44) on flying Manticore.
                "attack 4 1 5",
                "attack 4 2 3",
                _fmt_cast(12, 44, 0, 4, (49, 76, 6), (49, 73, 6)),
                _fmt_cast(38, 84, 0, 0, (49, 76, 6), (49, 76, 6)),
                "move 66 0 49 74 6",
                "attack 78 1 4",
            ),
        ),
        # --- Live-Wine Difficulty (0/2/3), Artifact/Chest Pickup & Friendly-Fire Alliance-Breaking ---
        FuzzCase(
            name="motif_dpa_diff0_skirmish",
            arena="celtic1_difficulty_gated_skirmish",
            seed=6101,
            ticks=110,
            difficulty=0,
            commands=(
                "reseed 1 6101",
                # Difficulty 0 (Novice/Initiate): MaximumDifficulty=0 Brownie deploys instead of Redcap/Skel/Troll.
                "attack 4 1 2",
                _fmt_cast(10, 71, 0, 2, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(42, 42, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(70, 72, 0, 2, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_diff2_skirmish",
            arena="celtic1_difficulty_gated_skirmish",
            seed=6102,
            ticks=110,
            difficulty=2,
            commands=(
                "reseed 1 6102",
                # Difficulty 2 (Adept/Sorcerer): Redcap (slot 2) + Skeleton (slot 3) deploy; test enemy damage & combat parity.
                "attack 4 1 2",
                _fmt_cast(10, 71, 0, 2, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(44, 72, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(74, 41, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_diff3_skirmish",
            arena="celtic1_difficulty_gated_skirmish",
            seed=6103,
            ticks=110,
            difficulty=3,
            commands=(
                "reseed 1 6103",
                # Difficulty 3 (Wizard): Redcap (slot 2) + Skeleton (slot 3) + Troll (slot 4) deploy; test heavy combat & spell damage.
                "attack 4 1 4",
                _fmt_cast(10, 89, 0, 4, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(46, 74, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(76, 71, 0, 2, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_diff0_enemy_wizard_duel",
            arena="celtic1_enemy_wizard_duel",
            seed=6104,
            ticks=160,
            difficulty=0,
            commands=(
                "reseed 1 6104",
                # Difficulty 0 autonomous enemy wizard Camulos duel (checks Novice HP/mana/AI scaling).
                _fmt_cast(9, 89, 0, 1, (10, 71, 4), (11, 64, 4)),
                "attack 24 2 3",
                _fmt_cast(42, 74, 0, 2, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(86, 71, 0, 1, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_diff3_enemy_wizard_duel",
            arena="celtic1_enemy_wizard_duel",
            seed=6105,
            ticks=160,
            difficulty=3,
            commands=(
                "reseed 1 6105",
                # Difficulty 3 autonomous enemy wizard Camulos duel (checks Wizard HP/mana/AI scaling).
                _fmt_cast(9, 89, 0, 1, (10, 71, 4), (11, 64, 4)),
                "attack 24 2 3",
                _fmt_cast(42, 74, 0, 2, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(86, 71, 0, 1, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_chest_creature_and_bell_use",
            arena="medieval3_chest_pickup",
            seed=6106,
            ticks=190,
            difficulty=1,
            commands=(
                "reseed 1 6106",
                # Slot 1 Crocodile (no OpenChest) steps onto Dead-End Chest [51,36,7] (cannot open), then clears east;
                # Slot 2 Hero (OpenChest) walks onto [51,36,7] to open Mana Sprite chest [51,36,7];
                # Slot 3 Hero (OpenChest) walks onto [51,52,7] to open Campaniform Bell chest [51,52,7];
                # Cornelius activates delivered items with use_item.
                "move 4 1 51 36 7",
                "move 36 1 55 34 7",
                "move 56 2 51 36 7",
                "move 8 3 51 52 7",
                "use_item 155 0 0",
                "use_item 175 0 0",
            ),
        ),
        FuzzCase(
            name="motif_dpa_chest_wizard_direct_open",
            arena="medieval3_chest_pickup",
            seed=6107,
            ticks=180,
            difficulty=1,
            commands=(
                "reseed 1 6107",
                # Cornelius walks directly from [59,34,7] onto Dead-End Chest [51,36,7] to open it himself
                # (receives Mana Sprite 19 on tick 143), spends mana with Magic Sphere (73), then consumes
                # the chest's Mana Sprite via use_item!
                "move 4 1 51 30 7",
                "move 4 0 51 36 7",
                _fmt_cast(150, 73, 0, 1, (51, 36, 7), (51, 30, 7)),
                "use_item 160 0 0",
            ),
        ),
        FuzzCase(
            name="motif_dpa_wounded_food_eat_vs_courier",
            arena="celtic1_artifact_courier_clash",
            seed=6108,
            ticks=150,
            difficulty=1,
            commands=(
                "reseed 1 6108",
                # Wound allied courier Redcap (slot 1) with homing Magic Sphere (73) so it hits even while
                # moving, then walk wounded Redcap onto Fruit [14,53,4] to exercise EAT_FOOD (Effect 38)
                # 4-bite healing vs full-HP courier teleport-to-wizard!
                _fmt_cast(4, 73, 0, 1, (10, 71, 4), (14, 56, 4)),
                "move 28 1 14 53 4",
                "move 95 0 11 70 4",
            ),
        ),
        FuzzCase(
            name="motif_dpa_ff_below_100_holds",
            arena="celtic1_ally_ff_unlocked",
            seed=6109,
            ticks=110,
            difficulty=1,
            commands=(
                "reseed 1 6109",
                # Single Magic Sphere (~30 dmg) + single Fireball (~40 dmg) < 100 cumulative friendly-fire on
                # allied Camulos Troll (slot 1): alliance must HOLD and Camulos units must NOT retaliate.
                _fmt_cast(6, 73, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(38, 71, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_ff_direct_spells_break_alliance",
            arena="celtic1_ally_ff_unlocked",
            seed=6110,
            ticks=130,
            difficulty=1,
            commands=(
                "reseed 1 6110",
                # 3 direct Fireballs + Lightning cross >= 100 cumulative friendly-fire damage on allied
                # Camulos Troll (slot 1): alliance must break on the exact tick and Camulos units retaliate.
                _fmt_cast(6, 71, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(34, 71, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(62, 71, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(90, 72, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_ff_aoe_fire_breaks_alliance",
            arena="celtic1_ally_ff_unlocked",
            seed=6111,
            ticks=140,
            difficulty=1,
            commands=(
                "reseed 1 6111",
                # AoE Super Fireball (62) + Fire (58) + Lightning (72) friendly-fire on allied Camulos Troll.
                _fmt_cast(6, 62, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(44, 58, 0, -1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(84, 72, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_ff_illusion_exempt",
            arena="celtic1_ally_ff_unlocked",
            seed=6112,
            ticks=120,
            difficulty=1,
            commands=(
                "reseed 1 6112",
                # Cast Illusion (86) on player Redcap (slot 3), then order Illusion (slot 4) to attack allied
                # Camulos Troll (slot 1) and also test direct friendly-fire on an Illusion.
                _fmt_cast(4, 86, 0, 3, (10, 71, 4), (8, 67, 4)),
                "attack 28 4 1",
                _fmt_cast(56, 71, 0, 4, (10, 71, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_dpa_ff_key_locked_vs_unlocked",
            arena="medieval1_ally_ff_key_locked",
            seed=6113,
            ticks=140,
            difficulty=1,
            commands=(
                "reseed 1 6113",
                # Blast KeyCharacter=True allied Lucan Troll (slot 1) past 100 damage, then blast unlocked
                # allied Ariadne Troll (slot 2) past 100 damage to compare locked vs unlocked alliance behavior.
                _fmt_cast(6, 89, 0, 1, (49, 76, 6), (48, 73, 6)),
                _fmt_cast(38, 89, 0, 1, (49, 76, 6), (48, 73, 6)),
                _fmt_cast(72, 89, 0, 2, (49, 76, 6), (51, 75, 6)),
                _fmt_cast(104, 89, 0, 2, (49, 76, 6), (51, 75, 6)),
            ),
        ),
        # --- Live-Wine Active Artifact & Inventory Edge-Case Sweep (use_item / give_item) ---
        FuzzCase(
            name="motif_art_gauntlet_amulet_combat",
            arena="celtic1_artifact_lab",
            seed=7101,
            ticks=125,
            difficulty=1,
            commands=(
                "reseed 1 7101",
                # Gauntlet of Might (7, 3 charges: 4x melee, /4 incoming) + Amulet of Protection (21, 3 charges: invulnerable).
                "give_item 2 0 7",
                "give_item 2 0 21",
                "use_item 4 0 0",
                "attack 6 0 4",
                "use_item 52 0 1",
                "attack 56 0 4",
                "use_item 92 0 0",
            ),
        ),
        FuzzCase(
            name="motif_art_cloak_boots_glasses",
            arena="celtic1_artifact_lab",
            seed=7102,
            ticks=110,
            difficulty=1,
            commands=(
                "reseed 1 7102",
                # Cloak of Invisibility (8), Seven League Boots (26, haste), Glasses of Vision (15).
                "give_item 2 0 8",
                "give_item 2 0 26",
                "give_item 2 0 15",
                "use_item 4 0 0",
                "use_item 12 0 1",
                "move 18 0 10 65 4",
                "use_item 26 0 2",
                "move 48 0 8 69 4",
            ),
        ),
        FuzzCase(
            name="motif_art_hex_salamander_immunities",
            arena="celtic1_artifact_lab",
            seed=7103,
            ticks=125,
            difficulty=1,
            commands=(
                "reseed 1 7103",
                # Salamander Skin (24, fire immunity) + Hex Pendant (17, magic immunity) against self-Fire (58),
                # self-Lightning (72), and hostile combat.
                "give_item 2 0 24",
                "give_item 2 0 17",
                "use_item 4 0 0",
                _fmt_cast(10, 58, 0, -1, (10, 71, 4), (10, 70, 4)),
                "move 16 0 10 70 4",
                "use_item 38 0 1",
                _fmt_cast(46, 72, 0, 0, (10, 70, 4), (10, 70, 4)),
                "move 66 0 10 66 4",
            ),
        ),
        FuzzCase(
            name="motif_art_thors_hammer_and_spite",
            arena="celtic1_artifact_lab",
            seed=7104,
            ticks=120,
            difficulty=1,
            commands=(
                "reseed 1 7104",
                # Thor's Hammer (10, 1 charge -> Effect 0x39) + Talisman of Spite (22, 6 charges -> Fireballs <= 8 tiles).
                "give_item 2 0 10",
                "give_item 2 0 22",
                "move 4 0 10 68 4",
                "use_item 22 0 0",
                "use_item 38 0 1",
                "use_item 74 0 1",
            ),
        ),
        FuzzCase(
            name="motif_art_bell_drum_pipes",
            arena="celtic1_artifact_lab",
            seed=7105,
            ticks=125,
            difficulty=1,
            commands=(
                "reseed 1 7105",
                # Campaniform Bell (11, 200t AoE stun), Drum of Convocation (13, recall friendlies), Syrinx Pipes (27, charm).
                "give_item 2 0 11",
                "give_item 2 0 13",
                "give_item 2 0 27",
                "move 4 1 6 72 4",
                "move 4 0 10 66 4",
                "use_item 30 0 0",
                "use_item 48 0 1",
                "use_item 68 0 2",
                "use_item 92 0 2",
            ),
        ),
        FuzzCase(
            name="motif_art_teeth_statues_summon",
            arena="celtic1_artifact_lab",
            seed=7106,
            ticks=125,
            difficulty=1,
            commands=(
                "reseed 1 7106",
                # Dragon's Teeth (12 -> Skeleton 11), Brownie Statue (28 -> 1), Redcap Statue (37 -> 10), Chaos Champ Statue (58 -> 23).
                "give_item 2 0 12",
                "give_item 2 0 28",
                "give_item 2 0 37",
                "give_item 2 0 58",
                "use_item 5 0 0",
                "use_item 24 0 1",
                "use_item 44 0 2",
                "use_item 64 0 3",
                "use_item 84 0 0",
            ),
        ),
        FuzzCase(
            name="motif_art_creature_effigies",
            arena="celtic1_artifact_lab",
            seed=7107,
            ticks=115,
            difficulty=1,
            commands=(
                "reseed 1 7107",
                # Redcap Effigy (71, 35.66->35), Skeleton Effigy (72, 9), Troll Effigy (82, 139),
                # and Champion of Chaos Statue (58) + Champion of Chaos Effigy (84, 3 charges -> tests 0x54 slot clear).
                "give_item 2 0 71",
                "give_item 2 0 72",
                "give_item 2 0 82",
                "give_item 2 0 58",
                "give_item 2 0 84",
                "use_item 5 0 0",
                "use_item 16 0 1",
                "use_item 28 0 2",
                "use_item 40 0 3",
                "use_item 66 0 4",
                "use_item 76 0 4",
                "use_item 86 0 4",
            ),
        ),
        FuzzCase(
            name="motif_art_sands_seed_holywater_buzzers",
            arena="celtic1_artifact_lab",
            seed=7108,
            ticks=120,
            difficulty=1,
            commands=(
                "reseed 1 7108",
                # Shifting Sands (9), Tangle Seed (60), Holy Water (18), Skull of Baaal (14), Golden Wishbone (20).
                "give_item 2 0 14",
                "give_item 2 0 20",
                "give_item 2 0 18",
                "give_item 2 0 60",
                "give_item 2 0 9",
                "use_item 5 0 0",
                "use_item 12 0 1",
                "move 14 0 11 66 4",
                "use_item 44 0 2",
                "use_item 58 0 3",
                "use_item 74 0 4",
            ),
        ),
        FuzzCase(
            name="motif_art_food_mana_scroll_keys",
            arena="celtic1_artifact_lab",
            seed=7109,
            ticks=115,
            difficulty=1,
            commands=(
                "reseed 1 7109",
                # Food (0 Meat, 6 Pie), Mana Sprite (19), Door Key (51), Chest Key (52), Hand of Glory (16).
                # Note: Scroll (53) opens a blocking UI modal in Chaos.exe and is verified separately by unit tests.
                "give_item 2 0 0",
                "give_item 2 0 6",
                "give_item 2 0 19",
                "give_item 2 0 51",
                "give_item 2 0 52",
                "give_item 2 0 16",
                _fmt_cast(4, 71, 0, 2, (10, 71, 4), (11, 64, 4)),
                "move 6 0 10 66 4",
                "use_item 42 0 2",
                "use_item 52 0 0",
                "use_item 62 0 1",
                "use_item 74 0 3",
                "use_item 84 0 4",
                "use_item 94 0 5",
            ),
        ),
        FuzzCase(
            name="motif_art_inventory_caps_and_ingredients",
            arena="celtic1_artifact_lab",
            seed=7110,
            ticks=40,
            difficulty=1,
            commands=(
                "reseed 1 7110",
                # _startMEDIEVAL.wzd has 9 known spells (Creature+0x56c == 9), so 17 unique regular items
                # fill the 26-unique-item cap (9 + 17 = 26, slots 0..16, with Mana Sprite 19 in slot 16):
                "give_item 2 0 0",
                "give_item 2 0 1",
                "give_item 2 0 2",
                "give_item 2 0 3",
                "give_item 2 0 4",
                "give_item 2 0 6",
                "give_item 2 0 7",
                "give_item 2 0 8",
                "give_item 2 0 9",
                "give_item 2 0 10",
                "give_item 3 0 11",
                "give_item 3 0 12",
                "give_item 3 0 13",
                "give_item 3 0 14",
                "give_item 3 0 15",
                "give_item 3 0 16",
                "give_item 3 0 19",
                # 18th unique regular item (17, 18, 29) MUST be rejected by 26-unique cap (9 + 17 = 26):
                "give_item 4 0 17",
                "give_item 4 0 29",
                # Duplicate existing item (7) MUST be accepted into distinct slot 17 (invCount=18):
                "give_item 5 0 7",
                # 24 ingredients/relics (>= 97) bypass 26-unique cap and fill slots 18..41 (invCount=42):
                "give_item 6 0 97",
                "give_item 6 0 98",
                "give_item 6 0 99",
                "give_item 6 0 100",
                "give_item 6 0 101",
                "give_item 6 0 102",
                "give_item 6 0 103",
                "give_item 6 0 104",
                "give_item 7 0 105",
                "give_item 7 0 106",
                "give_item 7 0 107",
                "give_item 7 0 108",
                "give_item 7 0 109",
                "give_item 7 0 110",
                "give_item 7 0 111",
                "give_item 7 0 112",
                "give_item 8 0 113",
                "give_item 8 0 114",
                "give_item 8 0 115",
                "give_item 8 0 116",
                "give_item 8 0 117",
                "give_item 8 0 118",
                "give_item 8 0 119",
                "give_item 8 0 120",
                # 43rd item (ingredient 121 AND duplicate 7) MUST be rejected by 42-slot hard cap:
                "give_item 9 0 121",
                "give_item 9 0 7",
                # Consume 1-charge Mana Sprite in slot 16 -> frees slot 16 (invCount=41), then 121 fits:
                "use_item 12 0 16",
                "give_item 18 0 121",
            ),
        ),
        # --- Live-Wine All-23 Summoning Statue Ground-Pickup & Activation Motifs ---
        FuzzCase(
            name="motif_statue_wiz_batch1",
            arena="celtic1_statue_ground_batch1",
            seed=7601,
            ticks=145,
            difficulty=1,
            commands=(
                "reseed 1 7601",
                # Wizard physically walks over and picks up Statues 28 (Brownie), 29 (Elf),
                # 30 (Dwarf), 31 (Centaur) from ground (Switch 1 + Effect 88 + 0x322), then summons all 4.
                "move_item 4 0 28",
                "move_item 22 0 29",
                "move_item 40 0 30",
                "move_item 58 0 31",
                "use_item 76 0 0",
                "use_item 92 0 1",
                "use_item 108 0 2",
                "use_item 124 0 3",
            ),
        ),
        FuzzCase(
            name="motif_statue_wiz_batch2",
            arena="celtic1_statue_ground_batch2",
            seed=7602,
            ticks=145,
            difficulty=1,
            commands=(
                "reseed 1 7602",
                # Wizard physically picks up Statues 32 (Hero), 33 (Unicorn), 34 (Pegasus flyer),
                # 35 (Black Dog) from ground, then activates all 4 from inventory.
                "move_item 4 0 32",
                "move_item 22 0 33",
                "move_item 40 0 34",
                "move_item 58 0 35",
                "use_item 76 0 0",
                "use_item 92 0 1",
                "use_item 108 0 2",
                "use_item 124 0 3",
            ),
        ),
        FuzzCase(
            name="motif_statue_wiz_batch3",
            arena="celtic1_statue_ground_batch3",
            seed=7603,
            ticks=145,
            difficulty=1,
            commands=(
                "reseed 1 7603",
                # Wizard physically picks up Statues 36 (Goblin), 37 (Redcap), 38 (Skeleton),
                # 39 (Zombie) from ground, then activates all 4 from inventory.
                "move_item 4 0 36",
                "move_item 22 0 37",
                "move_item 40 0 38",
                "move_item 58 0 39",
                "use_item 76 0 0",
                "use_item 92 0 1",
                "use_item 108 0 2",
                "use_item 124 0 3",
            ),
        ),
        FuzzCase(
            name="motif_statue_wiz_batch4",
            arena="celtic1_statue_ground_batch4",
            seed=7604,
            ticks=145,
            difficulty=1,
            commands=(
                "reseed 1 7604",
                # Wizard physically picks up Statues 40 (Wraith flyer/invis), 41 (Giant Spider),
                # 42 (Vampire Bat flyer), 43 (Giant Wasp flyer) from ground, then activates all 4.
                "move_item 4 0 40",
                "move_item 22 0 41",
                "move_item 40 0 42",
                "move_item 58 0 43",
                "use_item 76 0 0",
                "use_item 92 0 1",
                "use_item 108 0 2",
                "use_item 124 0 3",
            ),
        ),
        FuzzCase(
            name="motif_statue_wiz_batch5",
            arena="celtic1_statue_ground_batch5",
            seed=7605,
            ticks=160,
            difficulty=1,
            commands=(
                "reseed 1 7605",
                # Wizard physically picks up Statues 44 (Crocodile), 45 (Vampire flyer),
                # 46 (Basilisk), and Dragon's Teeth (12 -> 6 charges Skeleton 11), then summons 5 creatures.
                "move_item 4 0 44",
                "move_item 22 0 45",
                "move_item 40 0 46",
                "move_item 58 0 12",
                "use_item 76 0 0",
                "use_item 92 0 1",
                "use_item 108 0 2",
                "use_item 124 0 3",
                "use_item 140 0 3",
            ),
        ),
        FuzzCase(
            name="motif_statue_wiz_batch6_2x2",
            arena="celtic1_statue_ground_batch6_2x2",
            seed=7606,
            ticks=165,
            difficulty=1,
            commands=(
                "reseed 1 7606",
                # Wizard physically picks up all four 2x2 Summoning Statues:
                # 47 (Dragon 2x2 flyer), 48 (Troll 2x2), 49 (Champion of Law 2x2), 58 (Champion of Chaos 2x2),
                # then activates all 4 so 2x2 footprints settle cleanly.
                "move_item 4 0 47",
                "move_item 22 0 48",
                "move_item 40 0 49",
                "move_item 58 0 58",
                "use_item 76 0 0",
                "use_item 98 0 1",
                "use_item 120 0 2",
                "use_item 142 0 3",
            ),
        ),
        FuzzCase(
            name="motif_statue_courier_and_refusal",
            arena="celtic1_statue_courier_and_refusal",
            seed=7607,
            ticks=210,
            difficulty=1,
            commands=(
                "reseed 1 7607",
                # 1. Non-pickup Vampire Bat (slot 2) walks over Statue 30 first -> MUST NOT pick it up.
                "move_item 4 2 30",
                # 2. Pickup-capable allied Redcap courier (slot 1) walks over Statues 30, 34, 47, 58
                #    triggering Effect 39 (risingOnCarrier -> teleportOut 1022 -> teleportIn -> descendingOnWizard).
                "move_item 24 1 30",
                "move_item 54 1 34",
                "move_item 84 1 47",
                "move_item 114 1 58",
                # 3. Cornelius activates all 4 courier-delivered statues from inventory.
                "use_item 144 0 0",
                "use_item 160 0 1",
                "use_item 176 0 2",
                "use_item 192 0 3",
            ),
        ),
        FuzzCase(
            name="motif_statue_duplicate_and_reuse",
            arena="celtic1_statue_duplicate_and_reuse",
            seed=7608,
            ticks=165,
            difficulty=1,
            commands=(
                "reseed 1 7608",
                # Pick up first Hero Statue (32 -> slot 0), Skeleton Statue (38 -> slot 1),
                # Dragon's Teeth (12 -> slot 2, 6 charges), then pick up second Hero Statue (32 -> distinct slot 3),
                # use slot 0 (frees slot 0), use slot 3 (second Hero), use slot 1 (Skeleton), use slot 2 twice.
                "move_item 4 0 32",
                "move_item 20 0 38",
                "move_item 36 0 12",
                "move_item 52 0 32",
                "use_item 72 0 0",
                "use_item 88 0 3",
                "use_item 104 0 1",
                "use_item 120 0 2",
                "use_item 136 0 2",
            ),
        ),
        # --- Live-Wine EVT Scripts, Diplomacy, Traps, Doors & Portals Motifs ---
        FuzzCase(
            name="motif_evt_diplomacy_ceasefire_and_betrayal",
            arena="celtic1_evt_diplomacy_flip",
            seed=7101,
            ticks=110,
            commands=(
                "reseed 1 7101",
                # Phase 1 (ticks 1..27): Cornelius + Hero/Redcap fight hostile Camulos Troll/Redcap.
                "attack 4 1 3",
                "attack 4 2 4",
                _fmt_cast(8, 71, 0, 3, (10, 71, 4), (11, 64, 4)),
                # Tick 28: EVENT_5 DIPLOMACY ceasefire + EVENT_6 shared vision -> combat must halt!
                "move 36 0 11 70 4",
                # Tick ~59: EVENT_7 DIPLOMACY betrayal -> combat resumes + EVENT_8 EXPERIENCE +25.
                _fmt_cast(72, 72, 0, 3, (11, 70, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_evt_chained_flags_health_waves",
            arena="celtic1_evt_chains_flags_health_waves",
            seed=7102,
            ticks=120,
            commands=(
                "reseed 1 7102",
                # Wound GateKeeper past 60% HP to set Flag 3 -> triggers 2 repeating Brownie waves;
                # kill GateKeeper to clear Flag 3 + award XP; march scout through CF50 Tutorial 1 trigger.
                "attack 4 1 2",
                _fmt_cast(6, 71, 0, 2, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(32, 89, 0, 2, (10, 71, 4), (11, 64, 4)),
                # Chain Lightning (87) follows up on moving GateKeeper without
                # depending on Chaos.exe ET 21 uninitialized slot-126 pool reuse.
                _fmt_cast(62, 87, 0, 2, (10, 71, 4), (11, 64, 4)),
                "move 74 0 12 68 4",
            ),
        ),
        FuzzCase(
            name="motif_evt_command_directives_and_spell_traps",
            arena="celtic1_evt_command_and_spell_traps",
            seed=7103,
            ticks=105,
            commands=(
                "reseed 1 7103",
                # Fireball spell trap (ticks 14 & 33) hits TrapTank -> reactive Cure spell trap fires;
                # EVT COMMAND sends CmdTroll after Cornelius (tick 20), then recalls to CF50 Hermes1.
                _fmt_cast(8, 74, 0, 2, (10, 71, 4), (7, 67, 4)),
                "move 28 0 11 70 4",
                _fmt_cast(60, 71, 0, 1, (11, 70, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_evt_terrain_creation_destruction_doors",
            arena="celtic5_evt_terrain_creation_destruction_doors",
            seed=7104,
            ticks=90,
            commands=(
                "reseed 1 7104",
                # Pit CREATION (tick 4), Floor Switch CREATION (tick 12), hut door DESTRUCTION (tick 16),
                # chained pit DESTRUCTION (ticks 20/24), then Cornelius walks out of the opened hut!
                _fmt_cast(6, 74, 0, 0, (9, 9, 2), (9, 9, 2)),
                "move 24 0 9 12 2",
                "move 52 0 10 12 2",
            ),
        ),
        FuzzCase(
            name="motif_evt_collapse_doors_and_portal_exit",
            arena="greek10_evt_collapse_doors_and_portal_exit",
            seed=7105,
            ticks=110,
            commands=(
                "reseed 1 7105",
                # Cell Two Door COLLAPSE (tick 10), Cell One Door COLLAPSE (tick 16),
                # PORTAL opens at GV62 Deploy Portal (tick 28) + XP 50; Cornelius enters portal -> Victory!
                _fmt_cast(6, 74, 0, 0, (40, 38, 6), (40, 38, 6)),
                "move_portal 36 0",
            ),
        ),
        FuzzCase(
            name="motif_evt_boss_death_portal_exit",
            arena="celtic1_evt_boss_death_portal_exit",
            seed=7106,
            ticks=140,
            commands=(
                "reseed 1 7106",
                # Cornelius kills PortalBoss with Fireball -> character-anchored death PORTAL opens + XP 40;
                # move_portal sends Cornelius onto the portal cell -> exact mission Victory!
                _fmt_cast(4, 71, 0, 1, (10, 71, 4), (7, 67, 4)),
                "move_portal 28 0",
            ),
        ),
        FuzzCase(
            name="motif_evt_drawbridge_collapse_and_gates",
            arena="medieval1_evt_drawbridge_collapse_and_gates",
            seed=7107,
            ticks=95,
            commands=(
                "reseed 1 7107",
                # Chained castle Main Gate (outer/inner) + Draw Bridge COLLAPSE, followed by Lucan
                # DIPLOMACY betrayal + disembodied Illuminated DIALOGUE, then combat with Lucan's Troll!
                _fmt_cast(6, 74, 0, 2, (49, 76, 6), (50, 76, 6)),
                "attack 38 2 1",
                _fmt_cast(46, 72, 0, 1, (49, 76, 6), (48, 73, 6)),
            ),
        ),
        FuzzCase(
            name="motif_evt_greek8_door_navigation_and_combat",
            arena="greek8_colchis_doors",
            seed=7108,
            ticks=95,
            commands=(
                "reseed 1 7108",
                # GP02 Lucan cell door opens at tick 10 via EVT TRAP DESTRUCTION; CellRunner navigates
                # through the doorway while Cornelius battles PalaceGuard under full --compare-evt.
                "move 4 0 18 57 6",
                "move 14 1 8 50 7",
                "move 36 1 8 48 7",
                _fmt_cast(18, 71, 0, 2, (18, 57, 6), (19, 59, 6)),
                _fmt_cast(48, 72, 0, 2, (18, 57, 6), (19, 59, 6)),
            ),
        ),
        # --- Live-Wine Water, Drowning, Swimming, Flying & 3D Elevation Motifs ---
        FuzzCase(
            name="motif_twf_celtic1_bridge_collapse_swim_and_fly",
            arena="celtic1_river_collapse_swim_fly",
            seed=8101,
            ticks=110,
            commands=(
                "reseed 1 8101",
                # Griffin (slot 3) flies across river & up to CF52 PoP hill (Z=6) to attack HillRedcap (slot 4);
                # T12 collapses bridge under Crocodile (slot 1), Brownie (slot 2), Skeleton (slot 5);
                # Crocodile swims out toward shore, Cornelius casts Ornithopter (84) & flies north!
                "attack 4 3 4",
                "move 20 1 26 55 4",
                _fmt_cast(24, 84, 0, 0, (10, 71, 4), (10, 71, 4)),
                "move 38 0 12 64 4",
                "move 56 3 23 57 6",
            ),
        ),
        FuzzCase(
            name="motif_twf_medieval1_drawbridge_moat_and_battlements",
            arena="medieval1_moat_drawbridge_and_battlements",
            seed=8102,
            ticks=110,
            commands=(
                "reseed 1 8102",
                # High-ground Z=17 Elf (slot 1) attacks opposite Z=17 Elf (slot 2), then fires 10 tiles down
                # at Z=7 CourtyardTroll (slot 5); T12 collapses M100 Draw Bridge dropping Brownie (3) & Croc (4)
                # into deep moat (WaterLevel=5); Cornelius casts Tornado (75) & BlastWave (38) near castle ledge!
                "attack 4 1 2",
                "attack 28 1 5",
                "move 22 4 59 38 5",
                _fmt_cast(10, 75, 0, -1, (49, 76, 6), (48, 73, 6)),
                _fmt_cast(44, 38, 0, -1, (49, 76, 6), (49, 74, 6)),
            ),
        ),
        FuzzCase(
            name="motif_twf_medieval1_all_flyers_earthbind_ornithopter",
            arena="medieval1_airspace_earthbind_ornithopter",
            seed=8103,
            ticks=115,
            commands=(
                "reseed 1 8103",
                # Multi-shape 3D airspace melee & ranged: Griffin (2x2x4), Vampire (1x1x3), Bat (1x1x1)
                # vs Manticore (2x2x3) and Dragon (2x2x4); Earthbind (44) mid-flight drop, Levitate (80), Ornithopter (84)!
                "attack 4 1 4",
                "attack 4 2 5",
                "attack 4 3 4",
                _fmt_cast(12, 44, 0, 4, (49, 76, 6), (48, 73, 6)),
                _fmt_cast(38, 44, 0, 5, (49, 76, 6), (51, 75, 6)),
                _fmt_cast(64, 84, 0, 0, (49, 76, 6), (49, 76, 6)),
                "move 78 0 46 72 6",
            ),
        ),
        FuzzCase(
            name="motif_twf_celtic6_marsh_crocs_drowning_walkway",
            arena="celtic6_marsh_water_drowning_crocs",
            seed=8104,
            ticks=100,
            commands=(
                "reseed 1 8104",
                # Misty Marshes: deep water Crocodiles (Z=2..3), drowning Brownie in marsh water,
                # CS02 Collapse Walkway DESTRUCTION at T16, Cornelius moves along marsh edge & casts Tornado/Fire!
                "move 4 0 53 66 5",
                _fmt_cast(18, 58, 0, -1, (53, 66, 5), (54, 65, 4)),
                _fmt_cast(44, 84, 0, 0, (53, 66, 5), (53, 66, 5)),
                "move 62 0 50 67 5",
            ),
        ),
        FuzzCase(
            name="motif_twf_greek11_collapsing_roof_elevation",
            arena="greek11_collapsing_roof_and_bridges",
            seed=8105,
            ticks=100,
            commands=(
                "reseed 1 8105",
                # Sparta: GF06 Collapsing Roof COLLAPSE at T10 dropping Redcap & Hero, Z=10 bridge Troll,
                # Griffin & Cornelius flight/elevation movement on Z=7 hillside.
                "move 4 0 48 10 7",
                _fmt_cast(16, 84, 0, 0, (48, 10, 7), (48, 10, 7)),
                "move 36 0 46 9 7",
                _fmt_cast(56, 75, 0, -1, (46, 9, 7), (48, 10, 7)),
            ),
        ),
        FuzzCase(
            name="motif_twf_greek6_styx_bridges_and_flyers",
            arena="greek6_styx_water_and_bridges",
            seed=8106,
            ticks=100,
            commands=(
                "reseed 1 8106",
                # River Styx (WaterLevel=5): swimming Crocodile on GP51 Bridge1, island Wraith,
                # flying Vampire, and Cornelius Ornithopter + Fire near river shoreline.
                "move 4 0 94 37 6",
                _fmt_cast(14, 84, 0, 0, (94, 37, 6), (94, 37, 6)),
                "move 32 0 93 38 6",
                _fmt_cast(52, 58, 0, -1, (93, 38, 6), (94, 37, 6)),
            ),
        ),
        FuzzCase(
            name="motif_twf_celtic1_earthbind_over_river_and_hill",
            arena="celtic1_river_collapse_swim_fly",
            seed=8107,
            ticks=105,
            commands=(
                "reseed 1 8107",
                # Order Griffin to fly across river toward Cornelius, hit with Levitate/Earthbind & Meteor on hill!
                "move 4 3 10 68 4",
                "move 4 5 23 57 6",
                _fmt_cast(16, 80, 0, 0, (10, 71, 4), (10, 71, 4)),
                _fmt_cast(44, 44, 0, 3, (10, 71, 4), (12, 68, 4)),
                _fmt_cast(70, 89, 0, 4, (10, 71, 4), (23, 57, 6)),
            ),
        ),
        FuzzCase(
            name="motif_twf_greek10_regional_detour_probe",
            arena="greek10_evt_collapse_doors_and_portal_exit",
            seed=8108,
            ticks=60,
            commands=(
                "reseed 1 8108",
                # Reproduces Greek 10 multi-level arena navigation & wandering Redcap tick-32 detour.
                _fmt_cast(6, 74, 0, 0, (40, 38, 6), (40, 38, 6)),
            ),
        ),
        # ------------------------------------------------------------------
        # Creature-AI, Melee & 3D Pathfinding Differential Motifs
        # ------------------------------------------------------------------
        FuzzCase(
            name="motif_nav_celtic4_water_croc_vs_ground",
            arena="celtic4_water_croc_flyer_nav",
            seed=7101,
            ticks=110,
            commands=(
                "reseed 1 7101",
                # Order amphibious 2x2 Crocodile (14), 2x2 Unicorn (15), 2x2 flying Griffin (16),
                # and 1x1 Redcap (17) across water/meadow toward hostile Crocodile (18) & Troll (19).
                "move 4 14 30 41 5",
                "move 5 15 34 48 5",
                "attack 6 16 18",
                "move 8 17 38 12 5",
                "attack 22 14 18",
                "attack 26 15 18",
                _fmt_cast(32, 80, 0, 15, (29, 49, 5), (25, 44, 5)),  # Levitate on 2x2 Unicorn
                _fmt_cast(54, 44, 0, 16, (29, 49, 5), (34, 47, 5)),  # Earthbind on flying Griffin
            ),
        ),
        FuzzCase(
            name="motif_nav_celtic4_tavern_door_and_hill_z7",
            arena="celtic4_water_croc_flyer_nav",
            seed=7101,
            ticks=120,
            commands=(
                "reseed 1 7102",
                # Route 1x1 Redcap (17) through Tavern door & up z=7 PoP hill against hostile Brownie (20)
                # and Troll (19); fly Griffin (16) directly onto z=7 hill; march Crocodile (14) & Unicorn (15).
                "attack 4 17 20",
                "attack 6 16 19",
                "move 10 14 41 36 5",
                "move 12 15 30 10 5",
                "attack 36 17 19",
                "move 56 16 38 12 5",
            ),
        ),
        FuzzCase(
            name="motif_nav_camelot_stairs_z6_to_z8",
            arena="medieval9_camelot_stairs_and_gates",
            seed=7103,
            ticks=120,
            commands=(
                "reseed 1 7103",
                # 1x1 Hero (21) & flying Vampire (23) ascend MC14 z=6->z=8 stairs vs Champion of Law (26);
                # 2x2 Centaur (22) climbs Round Table dais z=6->z=7 vs Skeleton (27).
                "attack 4 21 26",
                "attack 5 23 26",
                "attack 6 22 27",
                "move 30 21 16 73 8",
                "attack 44 21 26",
                "move 58 22 95 39 7",
            ),
        ),
        FuzzCase(
            name="motif_nav_camelot_gates_moat_flyer_dragon",
            arena="medieval9_camelot_stairs_and_gates",
            seed=7103,
            ticks=120,
            commands=(
                "reseed 1 7104",
                # Tiny 1x1 Bat (24) engages 2x2 flying Dragon (28) across Combat Gates (opens at t=14);
                # Moat Crocodile (25) navigates z=1 moat toward Prison Guard (29) behind closed Prison Gates.
                "attack 4 24 28",
                "attack 6 25 29",
                "move 16 24 37 69 6",
                "attack 24 24 28",
                "move 34 25 2 15 1",
                "move 40 22 14 49 6",
            ),
        ),
        FuzzCase(
            name="motif_nav_styx_bridge_headon_wraiths",
            arena="greek6_styx_island_bridges_wraiths",
            seed=7105,
            ticks=120,
            commands=(
                "reseed 1 7105",
                # Head-on narrow bridge clashes: Faun (21) charges Manticore (24) across Bridge1;
                # invisible Wraith (19) & 60-dmg Basilisk (22) push across Bridge2 vs Zombie (25) & Wraith (23);
                # flying Phoenix (20) leaps directly over River Styx.
                "attack 4 21 24",
                "attack 5 20 23",
                "attack 6 19 25",
                "move 8 22 8 33 6",
                "attack 28 22 23",
                "attack 42 19 23",
                "move 48 20 9 29 6",
            ),
        ),
        FuzzCase(
            name="motif_nav_styx_island_repath_flyer_ground",
            arena="greek6_styx_island_bridges_wraiths",
            seed=7105,
            ticks=110,
            commands=(
                "reseed 1 7106",
                # Rapid cross-island move/retarget orders across both bridges and Styx water.
                "move 4 19 7 38 6",
                "move 5 21 8 33 6",
                "move 6 22 9 23 6",
                "attack 8 20 24",
                "stop 22 21",
                "attack 26 21 25",
                "attack 34 22 24",
                "move 50 20 13 29 7",
            ),
        ),
        FuzzCase(
            name="motif_nav_melee_surround_vampire_troll_basilisk",
            arena="celtic1_melee_surround_special_traits",
            seed=7107,
            ticks=120,
            commands=(
                "reseed 1 7107",
                # 4-on-1 melee surround against Troll (6): Vampire (1) life-drain, Troll (2) regen,
                # Basilisk (3) 60-dmg hit, Hero (4) high-bravery melee; then auto/retarget onto Black Dog (7).
                "attack 4 1 6",
                "attack 4 2 6",
                "attack 5 3 6",
                "attack 5 4 6",
                _fmt_cast(14, 82, 0, 1, (10, 71, 4), (7, 67, 4)),  # Haste on Vampire
                _fmt_cast(28, 42, 0, 4, (10, 71, 4), (7, 66, 4)),  # Bloodlust on Hero
                "attack 52 1 7",
                "attack 52 4 7",
            ),
        ),
        FuzzCase(
            name="motif_nav_melee_bravery_flee_and_terror",
            arena="celtic1_melee_surround_special_traits",
            seed=7108,
            ticks=120,
            commands=(
                "reseed 1 7108",
                # Wounded low-bravery Brownie (5, hp=12, brv=3) sent into Black Dog (7) & Zombie (8),
                # plus Terror (76) on hostile Unicorn (9) and Totem of Fear (91) to test flee pathing & recovery.
                "attack 4 5 7",
                "attack 6 4 8",
                _fmt_cast(10, 76, 0, -1, (10, 71, 4), (11, 64, 4)),  # Terror AoE
                _fmt_cast(32, 91, 0, -1, (10, 71, 4), (10, 66, 4)),  # Totem of Fear
                "attack 40 2 9",
                "attack 54 1 8",
            ),
        ),
        FuzzCase(
            name="motif_nav_2x2_crossing_paths_and_retarget",
            arena="celtic1_2x2_crowd_bottleneck",
            seed=7109,
            ticks=110,
            commands=(
                "reseed 1 7109",
                # Four 2x2 units (Centaur 1, Unicorn 2, Crocodile 3, Black Dog 4) ordered on intersecting
                # X-crossing paths and converging onto identical destination cells + moving targets.
                "move 4 1 13 71 4",
                "move 4 2 11 71 4",
                "move 4 3 7 67 4",
                "move 4 4 9 67 4",
                "attack 20 1 6",
                "attack 22 2 8",
                "attack 24 3 6",
                "attack 26 4 7",
                "move 46 1 10 69 4",
                "move 46 2 10 69 4",
                "move 46 3 10 69 4",
            ),
        ),
        FuzzCase(
            name="motif_nav_ranged_vs_melee_engage_and_kite",
            arena="celtic1_2x2_crowd_bottleneck",
            seed=7110,
            ticks=120,
            commands=(
                "reseed 1 7110",
                # Ranged units (Centaur 1, Black Dog 4, Elf 5) vs hostile Centaur (6), Elf (7), Manticore (8):
                # test autonomous ranged firing, forced close-in attack, stop/retarget, and Tangle Vine path block.
                "attack 4 5 7",
                "attack 5 1 6",
                "attack 6 4 8",
                _fmt_cast(16, 35, 0, -1, (10, 71, 4), (10, 66, 4)),  # Tangle Vine obstacle mid-path
                "move 30 5 11 70 4",
                "attack 42 5 8",
                "attack 44 2 7",
                "stop 60 1",
                "attack 66 1 8",
            ),
        ),
        FuzzCase(
            name="motif_nav_greek8_closed_door_crowd_breach",
            arena="greek8_door_chokepoint_crowd",
            seed=7111,
            ticks=120,
            commands=(
                "reseed 1 7111",
                # Order 1x1 Hero (1) & Faun (2) INSIDE locked cell toward courtyard BEFORE tick-12 door breach,
                # while outside 2x2 Centaur (3) & 1x1 Redcap (4) fight Manticore (5) & Skeleton (6) and push in.
                "move 4 1 18 57 6",
                "move 5 2 18 57 6",
                "attack 6 3 5",
                "attack 7 4 6",
                "attack 18 1 5",
                "attack 20 2 6",
                "move 44 3 8 53 7",
                "move 46 4 8 51 7",
            ),
        ),
        FuzzCase(
            name="motif_nav_flyer_earthbind_levitate_mid_chase",
            arena="medieval1_carbonek_castle",
            seed=7112,
            ticks=120,
            commands=(
                "reseed 1 7112",
                # Carbonek multi-Z castle: Levitate (80) ground Hero (1) mid-charge toward Skeleton (2) & Griffin (3),
                # Earthbind (44) flying Griffin (3) mid-air, Haste (82) Hero, then Disenchant (43) mid-flight!
                "attack 4 1 3",
                _fmt_cast(8, 80, 0, 1, (49, 76, 6), (50, 76, 6)),   # Levitate Hero
                _fmt_cast(22, 44, 0, 3, (49, 76, 6), (49, 73, 6)),  # Earthbind flying Griffin
                "attack 34 1 2",
                _fmt_cast(44, 82, 0, 1, (49, 76, 6), (49, 74, 6)),  # Haste Hero
                _fmt_cast(64, 43, 0, 1, (49, 76, 6), (49, 74, 6)),  # Disenchant Levitate mid-flight
                "move 74 1 49 72 6",
            ),
        ),
        # --- Live-Wine Uncovered Summons, Totems, Special Species & Necromancy Motifs ---
        FuzzCase(
            name="motif_sts_summon_law_neutral_batch",
            arena="celtic1_summon_menagerie_law_neutral",
            seed=9101,
            ticks=120,
            commands=(
                "reseed 1 9101",
                # Summon 5 previously un-cast Law/Neutral species: Centaur (2,39), Hero (5,61),
                # Phoenix (6,18), Unicorn (7,32), Faun (19,15) = 165 mana, then buff & engage!
                _fmt_cast(4, 2, 0, -1, (10, 71, 4), (12, 71, 4)),
                _fmt_cast(20, 5, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(36, 6, 0, -1, (10, 71, 4), (9, 70, 4)),
                _fmt_cast(52, 7, 0, -1, (10, 71, 4), (13, 71, 4)),
                _fmt_cast(68, 19, 0, -1, (10, 71, 4), (10, 69, 4)),
                "attack 26 1 3",
                "attack 26 2 4",
                _fmt_cast(84, 82, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_sts_summon_beasts_troll_croc_bat",
            arena="celtic1_summon_menagerie_law_neutral",
            seed=9102,
            ticks=115,
            commands=(
                "reseed 1 9102",
                # Summon 4 previously un-cast beasts: Bat (15,6), Basilisk (16,11),
                # Crocodile (17,51), Troll (21,62) = 130 mana, plus Creature Explode (90) & Iron Skin (74)!
                _fmt_cast(4, 15, 0, -1, (10, 71, 4), (12, 71, 4)),
                _fmt_cast(20, 16, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(36, 17, 0, -1, (10, 71, 4), (9, 70, 4)),
                _fmt_cast(54, 21, 0, -1, (10, 71, 4), (13, 71, 4)),
                "attack 24 1 3",
                "attack 30 2 4",
                _fmt_cast(74, 74, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(90, 90, 0, 2, (10, 71, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_sts_summon_undead_chaos_eye",
            arena="celtic1_summon_menagerie_chaos_undead",
            seed=9103,
            ticks=125,
            commands=(
                "reseed 1 9103",
                # Summon all 6 remaining Chaos/Undead/Scout species: Black Dog (8,33), Manticore (9,79),
                # Vampire (12,80), Wraith (13,38), Zombie (14,17), Spying Eye (22,9) = 256 mana!
                _fmt_cast(4, 8, 0, -1, (10, 71, 4), (12, 71, 4)),
                _fmt_cast(20, 9, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(38, 12, 0, -1, (10, 71, 4), (9, 70, 4)),
                _fmt_cast(56, 13, 0, -1, (10, 71, 4), (13, 71, 4)),
                _fmt_cast(72, 14, 0, -1, (10, 71, 4), (10, 69, 4)),
                _fmt_cast(88, 22, 0, -1, (10, 71, 4), (9, 69, 4)),
                "attack 12 2 5",
                "attack 12 1 6",
            ),
        ),
        FuzzCase(
            name="motif_sts_totem_life_guardian_pestilence_overlap",
            arena="celtic1_totem_stack_and_disenchant",
            seed=9104,
            ticks=115,
            commands=(
                "reseed 1 9104",
                # Totem of Life (69,90) heals wounded Hero & Unicorn, Guardian (70,90) zaps hostiles,
                # Pestilence (65,30) poisons area, then duplicate Pestilence (65,30) on same cell
                # exercises 0x0048fdd0 overlap cancellation, followed by Disenchant (43) & Bury (38) demolition!
                _fmt_cast(4, 69, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(20, 70, 0, -1, (10, 71, 4), (9, 69, 4)),
                _fmt_cast(36, 65, 0, -1, (10, 71, 4), (10, 68, 4)),
                _fmt_cast(56, 65, 0, -1, (10, 71, 4), (10, 68, 4)),
                _fmt_cast(76, 43, 0, -1, (10, 71, 4), (10, 68, 4)),
                _fmt_cast(92, 38, 0, -1, (10, 71, 4), (9, 69, 4)),
            ),
        ),
        FuzzCase(
            name="motif_sts_totem_fear_lorelei_and_judgement",
            arena="celtic1_totem_stack_and_disenchant",
            seed=9105,
            ticks=115,
            commands=(
                "reseed 1 9105",
                # Totem of Fear (91,70) + Lorelei (92,70) + Judgement (81,100) + Cure (41,10) + Disenchant (43,12) = 262 mana!
                _fmt_cast(4, 91, 0, -1, (10, 71, 4), (10, 68, 4)),
                _fmt_cast(22, 92, 0, -1, (10, 71, 4), (9, 68, 4)),
                _fmt_cast(42, 81, 0, -1, (10, 71, 4), (11, 66, 4)),
                _fmt_cast(66, 41, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(84, 43, 0, -1, (10, 71, 4), (10, 68, 4)),
            ),
        ),
        FuzzCase(
            name="motif_sts_spying_eye_wraith_invis_and_tornado",
            arena="celtic1_spying_eye_and_wraith_vision",
            seed=9106,
            ticks=110,
            commands=(
                "reseed 1 9106",
                # Summon Spying Eye (22), cast Tornado (75) onto Eye (verifying Spying Eye Tornado immunity),
                # cast Invisibility (85) near Wraith (specialVision=100) & FoeEye, Earthbind (44) & Levitate (80)!
                _fmt_cast(4, 22, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(18, 75, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(36, 85, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(54, 44, 0, 4, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(72, 80, 0, 2, (10, 71, 4), (8, 67, 4)),
                "attack 12 2 5",
            ),
        ),
        FuzzCase(
            name="motif_sts_necromancy_illusion_disenchant_chain",
            arena="celtic1_necromancy_illusion_sacrifice",
            seed=9107,
            ticks=115,
            commands=(
                "reseed 1 9107",
                # Kill low-HP Faun (2) & explosive-corpse Black Dog (3) with Fireball/Lightning,
                # raise fresh corpses via Raise Dead (52), clone Vampire via Illusion (86),
                # shatter illusions with Disenchant (43), then Lucifer's Farewell (79) + Unsummon (60)!
                _fmt_cast(4, 71, 0, 2, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(18, 72, 0, 3, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(38, 52, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(56, 86, 0, 4, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(74, 43, 0, 4, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(90, 79, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(102, 60, 0, 5, (10, 71, 4), (12, 65, 4)),
            ),
        ),
        FuzzCase(
            name="motif_sts_vampire_phoenix_basilisk_blackdog_abilities",
            arena="celtic1_summon_menagerie_chaos_undead",
            seed=9108,
            ticks=120,
            commands=(
                "reseed 1 9108",
                # Special creature trait clash: Phoenix (6) fire death-burst, Unicorn (7) vs Wraith (13),
                # Vampire (12) blood-suck/bat-morph, Basilisk (16) poison bite vs Black Dog (8) gaze/explode
                # & Manticore (9) quills, with Subversion (54), Lure (50), Sloth (68), Terror (76), Blood Lust (42)!
                "attack 4 1 5",
                "attack 4 2 7",
                "attack 4 3 8",
                "attack 4 4 6",
                _fmt_cast(10, 42, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(26, 54, 0, 8, (10, 71, 4), (12, 65, 4)),
                _fmt_cast(46, 50, 0, 6, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(66, 68, 0, -1, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(86, 76, 0, -1, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        # --- Live-Wine Late-Game Progression, XP/Ranks, Alignment & Multi-Wizard Boss Motifs ---
        FuzzCase(
            name="motif_bpx_rank_lord_king_combat_and_traps",
            arena="celtic1_rank_lord_king_progression",
            seed=9301,
            ticks=120,
            commands=(
                "reseed 1 9301",
                # Law Brownie (3) triggers Promotion=LORD trap at CF50 Redcap1_1;
                # Chaos Goblin (4) marches to CF50 Hermes1 to trigger Promotion=KING trap;
                # King Redcap (1) & Lord Redcap (2) engage King Troll (5) & Lord Dragon (6);
                # Cornelius blasts Lord Dragon (6) with Lightning (72) + Meteor (89) to earn
                # 20% ManaGeneration death refund & EventType=EXPERIENCE (+50 XP)!
                "attack 4 1 5",
                "attack 4 2 7",
                "move 6 4 11 64 4",
                _fmt_cast(10, 72, 0, 6, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(28, 89, 0, 6, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(52, 72, 0, 5, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(76, 87, 0, 5, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_bpx_king_death_promotion_and_mana_refund",
            arena="celtic1_rank_lord_king_progression",
            seed=9302,
            ticks=115,
            commands=(
                "reseed 1 9302",
                # Sacrifice King Redcap (1) with Creature Explode (90) / Unsummon (60) after
                # Lord Redcap (2) accumulates combat hits, while nuking BossLordDragon (6) &
                # FoeLordRedcap (7) with Super Fireball (62) + Chain Lightning (87) for mana refunds.
                "attack 4 2 5",
                "attack 4 3 7",
                _fmt_cast(8, 62, 0, 6, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(32, 90, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(54, 87, 0, 7, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(80, 41, 0, 2, (10, 71, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_bpx_alignment_traps_and_law_chaos_swing",
            arena="celtic1_alignment_gates_and_high_tier_spells",
            seed=9303,
            ticks=120,
            commands=(
                "reseed 1 9303",
                # March Chaos Black Dog (3) into CF50 Hermes1 to trigger NotAligned=LAW TrapSpell=90;
                # swing alignment Law -> Chaos with Law Unicorn (7) + Judgement (81) + Cure (41),
                # then Chaos Storm Lightning (88) + Meteor Shower (34) + Bury (38)!
                "move 4 3 11 64 4",
                "attack 6 1 5",
                "attack 6 2 6",
                _fmt_cast(8, 81, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(28, 7, 0, -1, (10, 71, 4), (9, 69, 4)),
                _fmt_cast(48, 34, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(74, 88, 0, -1, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(96, 38, 0, 5, (10, 71, 4), (12, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_bpx_high_tier_bombardment_and_control",
            arena="celtic1_alignment_gates_and_high_tier_spells",
            seed=9304,
            ticks=120,
            commands=(
                "reseed 1 9304",
                # Full late-game high-tier control & bombardment rotation against King Dragon (4),
                # Lord Minotaur (5), Lord Hydra (6): Earthbind (44) on King Dragon, Tangle Vine (35),
                # Magic Mist (77), Super Fireball (62), Chain Lightning (87), Meteor (89).
                "attack 4 1 4",
                "attack 4 2 5",
                _fmt_cast(6, 44, 0, 4, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(24, 35, 0, -1, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(42, 77, 0, -1, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(62, 62, 0, 5, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(82, 87, 0, 4, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(100, 89, 0, 5, (10, 71, 4), (12, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_bpx_medieval16_dinas_emrys_rank_boss_clash",
            arena="medieval16_dinas_emrys_boss_and_ranks",
            seed=9305,
            ticks=115,
            commands=(
                "reseed 1 9305",
                # Final-realm Dinas Emrys (ChaosLawOffset=120): King Gargantua (1) & Lord Hero (2)
                # clash with ChaosOverlord King Dragon (3), Lord Manticore (4), Lord Minotaur (5);
                # Cornelius fires Earthbind (44), Lightning (72), Chain Lightning (87), Meteor Shower (34).
                "attack 4 1 3",
                "attack 4 2 4",
                _fmt_cast(8, 44, 0, 3, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(26, 72, 0, 4, (87, 22, 7), (86, 28, 7)),
                _fmt_cast(48, 87, 0, 3, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(72, 34, 0, -1, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(94, 41, 0, 1, (87, 22, 7), (89, 24, 7)),
            ),
        ),
        FuzzCase(
            name="motif_bpx_medieval16_law_summons_and_judgement",
            arena="medieval16_dinas_emrys_boss_and_ranks",
            seed=9306,
            ticks=110,
            commands=(
                "reseed 1 9306",
                # Dinas Emrys Law-offset alignment test: summon Unicorn (7) & Phoenix (6),
                # cast Iron Skin (74) + Haste (82) on King Gargantua (1), cast Judgement (81) &
                # Storm Lightning (88) into Overlord forces.
                _fmt_cast(6, 7, 0, -1, (87, 22, 7), (86, 23, 7)),
                _fmt_cast(22, 74, 0, 1, (87, 22, 7), (89, 24, 7)),
                _fmt_cast(38, 82, 0, 1, (87, 22, 7), (89, 24, 7)),
                "attack 42 1 4",
                _fmt_cast(54, 81, 0, -1, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(78, 88, 0, -1, (87, 22, 7), (85, 28, 7)),
            ),
        ),
        FuzzCase(
            name="motif_bpx_medieval16_overlord_ariadne_boss_duel",
            arena="medieval16_overlord_multi_wizard_boss_duel",
            seed=9307,
            ticks=100,
            commands=(
                "reseed 1 9307",
                # Live 3-wizard final-boss clash on Dinas Emrys: Cornelius + allied AI wizard Ariadne (1)
                # vs hostile Undead AI wizard ChaosOverlord (2, with T24 InitialMana=50 re-deploy)
                # and King Troll bodyguard (3)!
                _fmt_cast(6, 18, 0, -1, (87, 22, 7), (86, 23, 7)),
                _fmt_cast(24, 72, 0, 2, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(46, 87, 0, 2, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(68, 34, 0, -1, (87, 22, 7), (85, 28, 7)),
            ),
        ),
        # --- Live-Wine Late-Game Progression, XP/Ranks, Alignment & Multi-Wizard Boss Motifs ---
        FuzzCase(
            name="motif_bp_king_death_next_king_promotion",
            arena="celtic1_xp_rank_king_succession",
            seed=9301,
            ticks=115,
            commands=(
                "reseed 1 9301",
                # Wait for TRAP promotions (t=6 RedcapKing->KING, t=10 RedcapHeirA->Lord with XP>kingXp,
                # t=12 RedcapHeirB->LORD), send HeirA to gain extra melee XP, then kill RedcapKing (slot 1)
                # with Lightning (72) + Fireball (71) to trigger 0x0052ae60 next-King promotion on HeirA!
                "attack 14 2 4",
                "attack 14 3 5",
                _fmt_cast(24, 72, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(38, 71, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(54, 89, 0, 6, (10, 71, 4), (11, 65, 4)),
                "attack 62 2 6",
            ),
        ),
        FuzzCase(
            name="motif_bp_organic_xp_and_mana_refunds",
            arena="celtic1_xp_combat_and_mana_refund",
            seed=9302,
            ticks=115,
            commands=(
                "reseed 1 9302",
                # Spend mana first so Cornelius has headroom for creature-death mana refunds,
                # kill wounded Dragon (cost 175) & Centaur (cost 39) & Zombie via Brownie/Elf/spells,
                # summon Troll (21, cost 62), then self-Unsummon (60) vs Lucifer's Farewell (79)!
                _fmt_cast(4, 21, 0, -1, (10, 71, 4), (12, 71, 4)),
                "attack 8 1 4",
                "attack 8 2 5",
                "attack 8 3 6",
                _fmt_cast(22, 72, 0, 6, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(40, 71, 0, 5, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(62, 60, 0, 7, (10, 71, 4), (12, 71, 4)),
                _fmt_cast(80, 79, 0, 1, (10, 71, 4), (7, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_bp_law_alignment_chain_and_judgement",
            arena="celtic1_alignment_law_chaos_storm",
            seed=9303,
            ticks=115,
            commands=(
                "reseed 1 9303",
                # Heavy Law alignment shift chain: Cure (41), Unicorn (7), Totem of Life (69),
                # Hero (5), Judgement (81) while Unicorn/Hero engage Troll/Vampire!
                _fmt_cast(4, 41, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(18, 7, 0, -1, (10, 71, 4), (12, 71, 4)),
                _fmt_cast(36, 69, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(54, 5, 0, -1, (10, 71, 4), (9, 70, 4)),
                _fmt_cast(74, 81, 0, -1, (10, 71, 4), (11, 64, 4)),
                "attack 12 1 3",
                "attack 12 2 4",
            ),
        ),
        FuzzCase(
            name="motif_bp_chaos_alignment_meteor_storm_chain",
            arena="celtic1_alignment_law_chaos_storm",
            seed=9304,
            ticks=120,
            commands=(
                "reseed 1 9304",
                # Heavy Chaos alignment & high-tier AoE barrage: Super Fireball straight (89),
                # Super Fireball lobbed (62), Meteor Shower (34), Storm Lightning (88), Chain Lightning (87)!
                _fmt_cast(4, 89, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(22, 62, 0, 4, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(40, 34, 0, -1, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(64, 88, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(88, 87, 0, 5, (10, 71, 4), (11, 65, 4)),
                "attack 10 1 3",
            ),
        ),
        FuzzCase(
            name="motif_bp_bury_tangle_earthbind_mist_control",
            arena="celtic1_alignment_law_chaos_storm",
            seed=9305,
            ticks=115,
            commands=(
                "reseed 1 9305",
                # High-tier control combo: Earthbind (44) flying Griffin (5), Tangle Vine (35) on hostiles,
                # Bury (38) terrain pit, Magic Mist (77) cloud, then Super Fireball (62) into pit!
                _fmt_cast(4, 44, 0, 5, (10, 71, 4), (11, 65, 4)),
                _fmt_cast(20, 35, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(38, 38, 0, -1, (10, 71, 4), (12, 64, 4)),
                _fmt_cast(58, 77, 0, -1, (10, 71, 4), (10, 68, 4)),
                _fmt_cast(78, 62, 0, 3, (10, 71, 4), (11, 64, 4)),
                "attack 12 2 6",
            ),
        ),
        FuzzCase(
            name="motif_bp_hermes_and_endgame_barrage",
            arena="celtic1_hermes_and_high_tier_spells",
            seed=9306,
            ticks=115,
            commands=(
                "reseed 1 9306",
                # Authentic non-modal DIALOGUE Hermes (species 27, spawns tick 2) present on the
                # battlefield while Champion of Law engages and Cornelius unleashes Earthbind (44)
                # on Griffin, Chain Lightning (87) on Dragon, Meteor Shower (34), Tangle Vine (35),
                # and Bury (38) on Champion of Chaos!
                "attack 6 1 3",
                _fmt_cast(8, 44, 0, 4, (10, 71, 4), (13, 61, 7)),
                _fmt_cast(24, 87, 0, 2, (10, 71, 4), (13, 63, 7)),
                _fmt_cast(46, 34, 0, -1, (10, 71, 4), (12, 63, 4)),
                _fmt_cast(70, 35, 0, -1, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(88, 38, 0, 3, (10, 71, 4), (12, 63, 4)),
            ),
        ),
        FuzzCase(
            name="motif_bp_greek12_boss_trio_barrage",
            arena="greek12_labyrinth_boss_trio",
            seed=9311,
            ticks=110,
            difficulty=2,
            commands=(
                "reseed 1 9311",
                # Greek R8 Colchis multi-wizard boss clash (Aeetes + Medea + Champion + Griffin):
                # Chain Lightning (87) on Aeetes, Earthbind (44) on Griffin, Meteor Shower (34),
                # Magic Mist (77), and Super Fireball (89)!
                "attack 4 1 4",
                _fmt_cast(6, 87, 0, 2, (18, 59, 6), (20, 59, 6)),
                _fmt_cast(24, 44, 0, 5, (18, 59, 6), (22, 59, 6)),
                _fmt_cast(42, 34, 0, -1, (18, 59, 6), (21, 59, 6)),
                _fmt_cast(66, 77, 0, -1, (18, 59, 6), (20, 59, 6)),
                _fmt_cast(84, 89, 0, 2, (18, 59, 6), (20, 59, 6)),
            ),
        ),
        FuzzCase(
            name="motif_bp_greek12_boss_storm_vine_bury",
            arena="greek12_labyrinth_boss_trio",
            seed=9308,
            ticks=110,
            difficulty=2,
            commands=(
                "reseed 1 9308",
                # Greek R8 Colchis Storm Lightning (88), Tangle Vine (35), Bury (38),
                # Super Fireball lobbed (62) against Champion of Chaos, and Cure (41) on Hero!
                "attack 4 1 2",
                _fmt_cast(6, 88, 0, -1, (18, 59, 6), (21, 59, 6)),
                _fmt_cast(28, 35, 0, -1, (18, 59, 6), (21, 60, 6)),
                _fmt_cast(48, 38, 0, -1, (18, 59, 6), (20, 59, 6)),
                _fmt_cast(68, 62, 0, 4, (18, 59, 6), (21, 60, 6)),
                _fmt_cast(88, 41, 0, 1, (18, 59, 6), (19, 59, 6)),
            ),
        ),
        FuzzCase(
            name="motif_bp_medieval16_overlords_chaos_law",
            arena="medieval16_overlord_finale_clash",
            seed=9309,
            ticks=110,
            commands=(
                "reseed 1 9309",
                # Medieval R16 Final Boss clash (Undead ChaosOverlord + LawOverlord + Dragon + Vampire):
                # Meteor Shower (34), Storm Lightning (88), Chain Lightning (87), Super Fireball (89)!
                "attack 4 1 4",
                _fmt_cast(6, 34, 0, -1, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(30, 88, 0, -1, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(54, 87, 0, 2, (87, 22, 7), (85, 28, 7)),
                _fmt_cast(78, 89, 0, 3, (87, 22, 7), (78, 24, 7)),
            ),
        ),
        FuzzCase(
            name="motif_bp_medieval16_overlords_control_mist",
            arena="medieval16_overlord_finale_clash",
            seed=9310,
            ticks=110,
            commands=(
                "reseed 1 9310",
                # Medieval R16 Final Boss control & Law alignment finale:
                # Magic Mist (77), Tangle Vine (35) on Dragon, Bury (38), Earthbind (44) on Dragon,
                # and Judgement (81) against Undead ChaosOverlord!
                "attack 4 1 5",
                _fmt_cast(6, 44, 0, 4, (87, 22, 7), (86, 28, 7)),
                _fmt_cast(22, 35, 0, -1, (87, 22, 7), (86, 28, 7)),
                _fmt_cast(40, 77, 0, -1, (87, 22, 7), (86, 25, 7)),
                _fmt_cast(58, 38, 0, -1, (87, 22, 7), (85, 27, 7)),
                _fmt_cast(76, 81, 0, -1, (87, 22, 7), (85, 28, 7)),
            ),
        ),
    ]


def generate_native_to_wine_sav_motifs() -> list[FuzzCase]:
    """Mid-battle Native->Wine .sav cutover motifs under active combat.

    Each case runs Native (`native-sav-export-live`) through active pre-cutover
    combat, spells, statuses, artifacts/inventories, summons, and live effects,
    exports Native's live mid-battle `.sav` at `sav_save_tick`, and loads that
    Native-written `.sav` into BOTH live Wine `Chaos.exe` and Native to verify
    exact load fidelity (statuses, inventories, summons, live effects) and
    tick-by-tick forward lockstep through `ticks`.
    """
    return [
        FuzzCase(
            name="motif_n2w_combat_buffs_statuses",
            arena="skirmish_mixed",
            seed=6201,
            ticks=88,
            sav_save_tick=44,
            commands=(
                "reseed 1 6201",
                _fmt_cast(4, 74, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(12, 82, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(20, 42, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(28, 85, 0, 0, (10, 71, 4), (10, 71, 4)),
                "save 44 0 0 1",
                "reseed 44 16201",
                "attack 48 1 3",
                _fmt_cast(56, 41, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(66, 71, 0, 3, (10, 71, 4), (11, 64, 4)),
            ),
        ),
        FuzzCase(
            name="motif_n2w_debuffs_status_combat",
            arena="spell_combo_lab",
            seed=6202,
            ticks=88,
            sav_save_tick=44,
            commands=(
                "reseed 1 6202",
                _fmt_cast(4, 44, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(14, 46, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(24, 65, 0, -1, (10, 71, 4), (8, 67, 4)),
                "save 44 0 0 1",
                "reseed 44 16202",
                _fmt_cast(48, 43, 0, 2, (10, 71, 4), (8, 67, 4)),
                "attack 56 1 2",
                _fmt_cast(66, 71, 0, 2, (10, 71, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_n2w_inventory_and_artifacts",
            arena="skirmish_mixed",
            seed=6203,
            ticks=82,
            sav_save_tick=36,
            commands=(
                "reseed 1 6203",
                "give_item 2 0 0",
                "give_item 4 0 1",
                "give_item 6 0 2",
                _fmt_cast(8, 74, 0, 0, (10, 71, 4), (10, 71, 4)),
                "use_item 16 0 0",
                "attack 20 1 3",
                "save 36 0 0 1",
                "reseed 36 16203",
                "use_item 42 0 1",
                _fmt_cast(52, 71, 0, 3, (10, 71, 4), (11, 64, 4)),
                "attack 62 2 4",
            ),
        ),
        FuzzCase(
            name="motif_n2w_effects_and_summons",
            arena="skirmish_mixed",
            seed=6204,
            ticks=92,
            sav_save_tick=48,
            commands=(
                "reseed 1 6204",
                _fmt_cast(4, 10, 0, -1, (10, 71, 4), (12, 71, 4)),
                _fmt_cast(16, 33, 0, -1, (10, 71, 4), (11, 70, 4)),
                _fmt_cast(28, 69, 0, -1, (10, 71, 4), (9, 71, 4)),
                _fmt_cast(38, 74, 0, 0, (10, 71, 4), (10, 71, 4)),
                "save 48 0 0 1",
                "reseed 48 16204",
                _fmt_cast(54, 72, 0, 3, (10, 71, 4), (11, 64, 4)),
                "attack 64 1 3",
            ),
        ),
    ]


def generate_sav_continue_motifs() -> list[FuzzCase]:
    """Mid-battle retail Chaos.exe .sav load-and-continue parity motifs.

    Each case runs Chaos.exe live through active pre-save combat/spells, invokes
    `save <T_save> 0 0` + `reseed <T_save> <post_seed>` on tick T_save, continues
    Chaos.exe to `ticks`, and loads the resulting retail `.sav` into Native
    (`--micro-diff --sav`) to assert tick-by-tick parity across T_save..ticks.
    """
    return [
        FuzzCase(
            name="motif_sav_mid_march_and_buffs",
            arena="skirmish_mixed",
            seed=6101,
            ticks=108,
            sav_save_tick=56,
            commands=(
                "reseed 1 6101",
                # Pre-save: apply Iron Skin (74) + Haste (82) + Blood Lust (42) + Invisibility (85),
                # then start marching Cornelius + Redcap mid-stride before saving at tick 56 (after all 4 buffs land).
                _fmt_cast(4, 74, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(10, 82, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(16, 42, 0, 1, (10, 71, 4), (7, 67, 4)),
                _fmt_cast(22, 85, 0, 0, (10, 71, 4), (10, 71, 4)),
                "move 51 0 14 71 4",
                "move 52 1 9 69 4",
                "save 56 0 0 1",
                "reseed 56 16101",
                # Post-save: continue mid-stride march + cast Cure (41) + attack enemy.
                "attack 62 1 3",
                _fmt_cast(72, 41, 0, 1, (14, 71, 4), (9, 69, 4)),
                "move 84 0 10 71 4",
            ),
        ),
        FuzzCase(
            name="motif_sav_debuffs_status_and_corpses",
            arena="spell_combo_lab",
            seed=6102,
            ticks=98,
            sav_save_tick=42,
            commands=(
                "reseed 1 6102",
                # Pre-save: Earthbind (44) flying Griffin (3) so it falls and takes fall damage,
                # Petrify (46) Troll (2) + Poison (65), then save with active status debuffs at tick 42.
                _fmt_cast(4, 44, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(14, 46, 0, 2, (10, 71, 4), (8, 67, 4)),
                _fmt_cast(24, 65, 0, -1, (10, 71, 4), (8, 67, 4)),
                "move 36 0 12 71 4",
                "save 42 0 0 1",
                "reseed 42 16102",
                # Post-save: Disenchant (43) Troll (2) + attack + Fireball (71).
                _fmt_cast(48, 43, 0, 2, (12, 71, 4), (8, 67, 4)),
                "attack 56 1 2",
                _fmt_cast(66, 71, 0, 2, (12, 71, 4), (8, 67, 4)),
            ),
        ),
        FuzzCase(
            name="motif_sav_terrain_crater_and_summons",
            arena="skirmish_mixed",
            seed=6104,
            ticks=96,
            sav_save_tick=40,
            commands=(
                "reseed 1 6104",
                # Pre-save: carve terrain crater & create enemy corpse with Super Fireball (62),
                # summon Redcap (10) at (12,71,4), then save after crater blast & summon settle at tick 40.
                _fmt_cast(4, 62, 0, 3, (10, 71, 4), (11, 64, 4)),
                _fmt_cast(20, 10, 0, -1, (10, 71, 4), (12, 71, 4)),
                "move 36 0 11 70 4",
                "save 40 0 0 1",
                "reseed 40 16104",
                # Post-save: Raise Dead (52) on the restored corpse + move + attack with summon.
                _fmt_cast(46, 52, 0, -1, (11, 70, 4), (14, 63, 4)),
                "attack 54 5 3",
                _fmt_cast(68, 72, 0, 3, (11, 70, 4), (13, 63, 4)),
            ),
        ),
        FuzzCase(
            name="motif_sav_doors_and_navigation",
            arena="greek8_colchis_doors",
            seed=6105,
            ticks=84,
            sav_save_tick=22,
            commands=(
                "reseed 1 6105",
                # Pre-save: EVT TRAP DESTRUCTION opens GP02 cell door at tick 10; move Brownie (1)
                # mid-stride toward doorway and move Cornelius away from PalaceGuard, then save at tick 22.
                "move 4 0 18 57 6",
                "move 14 1 8 50 7",
                "save 22 0 0 1",
                "reseed 22 16105",
                # Post-save: continue through opened doorway + summon Brownie (1) + attack PalaceGuard (2).
                "move 28 1 8 48 7",
                _fmt_cast(34, 1, 0, -1, (18, 57, 6), (19, 57, 6)),
                "attack 54 3 2",
            ),
        ),
        FuzzCase(
            name="motif_sav_artifact_courier_and_inventory",
            arena="celtic1_artifact_courier_clash",
            seed=6107,
            ticks=112,
            sav_save_tick=60,
            commands=(
                "reseed 1 6107",
                # Pre-save: send CourierRedcap (1) to pick up Fruit at (14,53,4) and teleport it
                # into Cornelius's carried inventory (+0x17c), then save at tick 60 (outside Redcap repeats loop).
                "move 4 1 14 53 4",
                "move 54 0 12 71 4",
                "save 60 0 0 1",
                "reseed 60 16107",
                # Post-save: use restored Fruit item from inventory (slot 0) + Fireball hostile Redcap (2).
                "use_item 66 0 0",
                _fmt_cast(74, 71, 0, 2, (12, 71, 4), (7, 67, 4)),
                "attack 84 1 2",
            ),
        ),
        FuzzCase(
            name="motif_sav_flyer_and_castle_elevation",
            arena="medieval1_carbonek_castle",
            seed=6106,
            ticks=90,
            sav_save_tick=34,
            commands=(
                "reseed 1 6106",
                # Pre-save: cast Iron Skin (74) on Hero (1) & Ornithopter (84) on Cornelius on multi-Z
                # Carbonek castle terrace (z=6), then march mid-stride & save at tick 34.
                _fmt_cast(4, 74, 0, 1, (49, 76, 6), (50, 76, 6)),
                _fmt_cast(12, 84, 0, 0, (49, 76, 6), (49, 76, 6)),
                "move 28 0 49 74 6",
                "move 30 1 50 75 6",
                "save 34 0 0 1",
                "reseed 34 16106",
                # Post-save: cast Lightning (72) at hostile Skeleton (2) & attack.
                _fmt_cast(42, 72, 0, 2, (49, 74, 6), (48, 73, 6)),
                "attack 54 1 2",
            ),
        ),
    ]


def generate_random_sav_continue_case(
    seed: int,
    *,
    arena_name: str | None = None,
    ticks: int = 86,
    num_commands: int = 6,
) -> FuzzCase:
    """Deterministically generate a mid-battle save-and-continue differential fuzz case."""
    rng = random.Random(seed * 0x517CC1B7 ^ 0x9E3779B1)
    sav_arenas = (
        "skirmish_mixed",
        "spell_combo_lab",
        "crowd_ranged_flyer",
        "ranged_status_storm",
        "medieval1_carbonek_castle",
        "greek8_colchis_doors",
        "celtic1_artifact_courier_clash",
    )
    chosen_arena = arena_name or rng.choice(sav_arenas)
    arena = ARENAS[chosen_arena]

    save_tick = rng.randint(22, max(24, min(34, ticks - 40)))
    prng_seed = (seed * 1103515245 + 12345) & 0x7FFF
    if prng_seed == 0:
        prng_seed = 18
    post_seed = ((seed * 214013 + 2531011) >> 4) & 0x7FFF
    if post_seed == 0:
        post_seed = 29

    pre_count = max(2, num_commands // 2)
    post_count = max(2, num_commands - pre_count)
    # Keep pre-save commands <= save_tick - 4 so NetClient's 2-tick delay buffer drains cleanly
    # before save_tick, and post-save commands >= save_tick + 2 so Phase 1 executes >= save_tick + 4.
    pre_ticks = sorted(rng.randint(4, max(6, save_tick - 4)) for _ in range(pre_count))
    post_ticks = sorted(rng.randint(save_tick + 2, max(save_tick + 4, ticks - 10)) for _ in range(post_count))

    wiz_cell = arena.wizard_cell
    non_wiz_allies = [s for s in arena.ally_slots if s != 0]

    def _emit_action(t: int) -> str:
        nonlocal wiz_cell
        roll = rng.random()
        if roll < 0.28:
            actor = rng.choice(arena.ally_slots)
            dest = rng.choice(arena.walkable_tiles)
            if actor == 0:
                wiz_cell = dest
            return f"move {t} {actor} {dest[0]} {dest[1]} {dest[2]}"
        if roll < 0.52 and non_wiz_allies and arena.hostile_slots:
            return f"attack {t} {rng.choice(non_wiz_allies)} {rng.choice(arena.hostile_slots)}"
        cat = rng.choices(["enemy", "ally", "ground", "summon"], weights=[0.38, 0.24, 0.24, 0.14], k=1)[0]
        if cat == "enemy" and arena.hostile_slots:
            sp = rng.choice(ENEMY_SPELLS)
            tgt = rng.choice(arena.hostile_slots)
            return _fmt_cast(t, sp, 0, tgt, wiz_cell, arena.slot_anchor[tgt])
        if cat == "ally" and non_wiz_allies:
            sp = rng.choice(ALLY_SPELLS)
            tgt = rng.choice(non_wiz_allies)
            return _fmt_cast(t, sp, 0, tgt, wiz_cell, arena.slot_anchor[tgt])
        if cat == "summon":
            sp = rng.choice(SUMMON_SPELLS)
            return _fmt_cast(t, sp, 0, -1, wiz_cell, rng.choice(arena.summon_tiles))
        sp = rng.choice(GROUND_SPELLS)
        dst = rng.choice(arena.ground_tiles)
        if sp == 55:
            wiz_cell = dst
        return _fmt_cast(t, sp, 0, -1, wiz_cell, dst)

    cmds: list[str] = [f"reseed 1 {prng_seed}"]
    for t in pre_ticks:
        cmds.append(_emit_action(t))
    cmds.append(f"save {save_tick} 0 0 1")
    cmds.append(f"reseed {save_tick} {post_seed}")
    for t in post_ticks:
        cmds.append(_emit_action(t))

    return FuzzCase(
        name=f"sav_seed_{seed:04d}_{chosen_arena}",
        arena=chosen_arena,
        seed=prng_seed,
        ticks=ticks,
        commands=tuple(cmds),
        sav_save_tick=save_tick,
    )


def generate_random_artifact_case(
    seed: int,
    *,
    arena_name: str | None = None,
    ticks: int = 100,
    num_commands: int = 8,
) -> FuzzCase:
    """Generate a reproducible randomized active-artifact give_item/use_item + combat case."""
    rng = random.Random(seed ^ 0x5A17A47F)
    chosen_arena = arena_name or rng.choice(
        ("celtic1_artifact_lab", "skirmish_mixed")
    )
    arena = ARENAS[chosen_arena]
    prng_seed = 7200 + (seed * 131) % 60000
    artifact_pool = ACTIVE_ARTIFACT_POOL
    cmds: list[str] = [f"reseed 1 {prng_seed}"]
    num_items = rng.randint(3, 5)
    given = [rng.choice(artifact_pool) for _ in range(num_items)]
    for oid in given:
        cmds.append(f"give_item 2 0 {oid}")

    cur_tick = 5
    for idx in range(num_commands):
        cur_tick += rng.randint(4, 11)
        if cur_tick > ticks - 10:
            break
        roll = rng.random()
        if roll < 0.55:
            inv_slot = rng.randrange(num_items)
            cmds.append(f"use_item {cur_tick} 0 {inv_slot}")
        elif roll < 0.78:
            actor = rng.choice(arena.ally_slots)
            x, y, z = rng.choice(arena.walkable_tiles)
            cmds.append(f"move {cur_tick} {actor} {x} {y} {z}")
        elif roll < 0.90 and arena.hostile_slots:
            actor = rng.choice(arena.ally_slots)
            tgt = rng.choice(arena.hostile_slots)
            cmds.append(f"attack {cur_tick} {actor} {tgt}")
        else:
            tgt = rng.choice(arena.hostile_slots) if arena.hostile_slots else -1
            spell = rng.choice((71, 72, 73, 58))
            tx, ty, tz = arena.slot_anchor.get(tgt, arena.wizard_cell)
            cmds.append(_fmt_cast(cur_tick, spell, 0, tgt, arena.wizard_cell, (tx, ty, tz)))

    return FuzzCase(
        name=f"art_seed{seed:03d}_{chosen_arena}",
        arena=chosen_arena,
        seed=prng_seed,
        ticks=ticks,
        commands=tuple(cmds),
    )


def generate_random_evt_traps_diplomacy_case(
    seed: int,
    *,
    arena_name: str | None = None,
    ticks: int = 95,
    num_commands: int = 6,
) -> FuzzCase:
    """Deterministically generate a live EVT/diplomacy/traps/doors/portals fuzz case."""
    rng = random.Random(seed * 0x7F4A7C15 ^ 0xA24BAED5)
    evt_arenas = (
        "celtic1_evt_diplomacy_flip",
        "celtic1_evt_chains_flags_health_waves",
        "celtic1_evt_command_and_spell_traps",
        "celtic5_evt_terrain_creation_destruction_doors",
        "greek10_evt_collapse_doors_and_portal_exit",
        "celtic1_evt_boss_death_portal_exit",
        "medieval1_evt_drawbridge_collapse_and_gates",
        "greek8_colchis_doors",
        "celtic1_river_bridge_hazards",
    )
    chosen_arena = arena_name or evt_arenas[(seed - 1) % len(evt_arenas)]
    arena = ARENAS[chosen_arena]
    prng_seed = (seed * 1103515245 + 12345) & 0x7FFF
    if prng_seed == 0:
        prng_seed = 23

    is_portal_arena = chosen_arena in (
        "greek10_evt_collapse_doors_and_portal_exit",
        "celtic1_evt_boss_death_portal_exit",
    )
    hi_tick = max(12, ticks - 12)
    raw_ticks = sorted(rng.randint(4, hi_tick) for _ in range(max(2, num_commands)))
    cmds: list[str] = [f"reseed 1 {prng_seed}"]
    wiz_cell = arena.wizard_cell
    non_wiz_allies = [s for s in arena.ally_slots if s != 0]

    for idx_cmd, t in enumerate(raw_ticks):
        if is_portal_arena and idx_cmd == len(raw_ticks) - 1:
            portal_tick = max(t, 38)
            cmds.append(f"move_portal {min(portal_tick, ticks - 10)} 0")
            continue
        if chosen_arena == "celtic1_evt_boss_death_portal_exit" and idx_cmd == 0:
            cmds.append(_fmt_cast(max(4, min(t, 12)), 71, 0, 1, wiz_cell, arena.slot_anchor[1]))
            continue
        roll = rng.random()
        if roll < 0.30:
            actor = rng.choice(arena.ally_slots)
            dest = rng.choice(arena.walkable_tiles)
            cmds.append(f"move {t} {actor} {dest[0]} {dest[1]} {dest[2]}")
            if actor == 0:
                wiz_cell = dest
        elif roll < 0.50 and non_wiz_allies and arena.hostile_slots:
            cmds.append(f"attack {t} {rng.choice(non_wiz_allies)} {rng.choice(arena.hostile_slots)}")
        elif arena.hostile_slots and roll < 0.78:
            sp = rng.choice(ENEMY_SPELLS)
            tgt = rng.choice(arena.hostile_slots)
            cmds.append(_fmt_cast(t, sp, 0, tgt, wiz_cell, arena.slot_anchor[tgt]))
        elif non_wiz_allies and roll < 0.90:
            sp = rng.choice(ALLY_SPELLS)
            tgt = rng.choice(non_wiz_allies)
            cmds.append(_fmt_cast(t, sp, 0, tgt, wiz_cell, arena.slot_anchor[tgt]))
        else:
            sp = rng.choice(GROUND_SPELLS)
            dst = rng.choice(arena.ground_tiles)
            if sp == 55:
                wiz_cell = dst
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))

    return FuzzCase(
        name=f"evt_seed_{seed:04d}_{chosen_arena}",
        arena=chosen_arena,
        seed=prng_seed,
        ticks=ticks,
        commands=tuple(cmds),
    )


def generate_random_terrain_water_flying_case(
    seed: int,
    *,
    arena_name: str | None = None,
    ticks: int = 95,
    num_commands: int = 6,
) -> FuzzCase:
    """Deterministically generate a live water/drowning/swimming/flying/elevation fuzz case."""
    rng = random.Random(seed * 0x517CC1B7 ^ 0x9E3779B9)
    twf_arenas = (
        "celtic1_river_collapse_swim_fly",
        "medieval1_moat_drawbridge_and_battlements",
        "medieval1_airspace_earthbind_ornithopter",
        "celtic6_marsh_water_drowning_crocs",
        "greek11_collapsing_roof_and_bridges",
        "greek6_styx_water_and_bridges",
        "celtic1_river_bridge_hazards",
    )
    chosen_arena = arena_name or twf_arenas[(seed - 1) % len(twf_arenas)]
    arena = ARENAS[chosen_arena]
    prng_seed = (seed * 1664525 + 1013904223) & 0x7FFF
    if prng_seed == 0:
        prng_seed = 41

    hi_tick = max(14, ticks - 12)
    raw_ticks = sorted(rng.randint(4, hi_tick) for _ in range(max(2, num_commands)))
    cmds: list[str] = [f"reseed 1 {prng_seed}"]
    wiz_cell = arena.wizard_cell
    non_wiz_allies = [s for s in arena.ally_slots if s != 0]
    twf_enemy_spells = (38, 44, 71, 72, 73, 87, 89)
    twf_ground_spells = (58, 75, 77, 81, 88)

    for idx_cmd, t in enumerate(raw_ticks):
        roll = rng.random()
        if idx_cmd == 1 and roll < 0.45:
            sp = rng.choice((84, 80))
            cmds.append(_fmt_cast(t, sp, 0, 0, wiz_cell, wiz_cell))
            continue
        if roll < 0.35:
            actor = rng.choice(arena.ally_slots)
            dest = rng.choice(arena.walkable_tiles)
            cmds.append(f"move {t} {actor} {dest[0]} {dest[1]} {dest[2]}")
            if actor == 0:
                wiz_cell = dest
        elif roll < 0.58 and non_wiz_allies and arena.hostile_slots:
            cmds.append(f"attack {t} {rng.choice(non_wiz_allies)} {rng.choice(arena.hostile_slots)}")
        elif arena.hostile_slots and roll < 0.80:
            sp = rng.choice(twf_enemy_spells)
            tgt = rng.choice(arena.hostile_slots)
            cmds.append(_fmt_cast(t, sp, 0, tgt, wiz_cell, arena.slot_anchor[tgt]))
        else:
            sp = rng.choice(twf_ground_spells)
            dst = rng.choice(arena.ground_tiles)
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))

    return FuzzCase(
        name=f"twf_seed_{seed:04d}_{chosen_arena}",
        arena=chosen_arena,
        seed=prng_seed,
        ticks=ticks,
        commands=tuple(cmds),
    )


def generate_random_spells_totems_summons_case(
    seed: int,
    *,
    arena_name: str | None = None,
    ticks: int = 100,
    num_commands: int = 6,
) -> FuzzCase:
    """Deterministically generate a live uncovered-summons/totems/species/necromancy fuzz case."""
    rng = random.Random(seed * 0x2545F491 ^ 0xA5A5A5A5)
    sts_arenas = (
        "celtic1_summon_menagerie_law_neutral",
        "celtic1_summon_menagerie_chaos_undead",
        "celtic1_totem_stack_and_disenchant",
        "celtic1_spying_eye_and_wraith_vision",
        "celtic1_necromancy_illusion_sacrifice",
    )
    chosen_arena = arena_name or sts_arenas[(seed - 1) % len(sts_arenas)]
    arena = ARENAS[chosen_arena]
    prng_seed = (seed * 1664525 + 1013904223) & 0x7FFF
    if prng_seed == 0:
        prng_seed = 53

    hi_tick = max(16, ticks - 14)
    raw_ticks = sorted(rng.randint(4, hi_tick) for _ in range(max(3, num_commands)))
    cmds: list[str] = [f"reseed 1 {prng_seed}"]
    wiz_cell = arena.wizard_cell
    non_wiz_allies = [s for s in arena.ally_slots if s != 0]
    uncovered_summons = (2, 5, 6, 7, 8, 9, 12, 13, 14, 15, 16, 17, 19, 21, 22)
    totem_and_zone_spells = (65, 68, 69, 70, 75, 76, 81, 91, 92, 52)
    sts_target_spells = (38, 41, 42, 43, 44, 50, 54, 60, 71, 72, 74, 79, 80, 82, 85, 86, 90)

    for idx_cmd, t in enumerate(raw_ticks):
        roll = rng.random()
        if idx_cmd == 0:
            sp = rng.choice(uncovered_summons)
            dst = rng.choice(arena.summon_tiles)
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))
            continue
        if roll < 0.25:
            sp = rng.choice(uncovered_summons)
            dst = rng.choice(arena.summon_tiles)
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))
        elif roll < 0.52:
            sp = rng.choice(totem_and_zone_spells)
            dst = rng.choice(arena.ground_tiles)
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))
        elif roll < 0.78 and arena.hostile_slots:
            sp = rng.choice(sts_target_spells)
            if sp in (41, 42, 74, 79, 80, 82, 85, 90) and non_wiz_allies:
                tgt = rng.choice(non_wiz_allies)
            else:
                tgt = rng.choice(arena.hostile_slots)
            cmds.append(_fmt_cast(t, sp, 0, tgt, wiz_cell, arena.slot_anchor[tgt]))
        elif non_wiz_allies and arena.hostile_slots:
            cmds.append(f"attack {t} {rng.choice(non_wiz_allies)} {rng.choice(arena.hostile_slots)}")
        else:
            dest = rng.choice(arena.walkable_tiles)
            cmds.append(f"move {t} 0 {dest[0]} {dest[1]} {dest[2]}")
            wiz_cell = dest

    return FuzzCase(
        name=f"sts_seed_{seed:04d}_{chosen_arena}",
        arena=chosen_arena,
        seed=prng_seed,
        ticks=ticks,
        commands=tuple(cmds),
    )


def generate_random_boss_progression_xp_case(
    seed: int,
    *,
    arena_name: str | None = None,
    ticks: int = 105,
    num_commands: int = 6,
) -> FuzzCase:
    """Deterministically generate a live progression/XP/rank/alignment/boss fuzz case."""
    rng = random.Random(seed * 0x517CC1B7 ^ 0x3C6EF372)
    bpx_arenas = (
        "celtic1_rank_lord_king_progression",
        "celtic1_alignment_gates_and_high_tier_spells",
        "medieval16_dinas_emrys_boss_and_ranks",
    )
    chosen_arena = arena_name or bpx_arenas[(seed - 1) % len(bpx_arenas)]
    arena = ARENAS[chosen_arena]
    prng_seed = (seed * 1664525 + 1013904223) & 0x7FFF
    if prng_seed == 0:
        prng_seed = 71

    hi_tick = max(18, ticks - 16)
    raw_ticks = sorted(rng.randint(4, hi_tick) for _ in range(max(3, num_commands)))
    cmds: list[str] = [f"reseed 1 {prng_seed}"]
    wiz_cell = arena.wizard_cell
    non_wiz_allies = [s for s in arena.ally_slots if s != 0]
    high_tier_ground = (34, 35, 65, 69, 70, 75, 77, 81, 88)
    high_tier_target = (38, 41, 42, 43, 44, 62, 72, 74, 82, 87, 89)
    rank_summons = (6, 7, 9, 10, 12, 18, 20, 21)

    for idx_cmd, t in enumerate(raw_ticks):
        roll = rng.random()
        if idx_cmd == 0 and non_wiz_allies and arena.hostile_slots:
            cmds.append(f"attack {t} {rng.choice(non_wiz_allies)} {rng.choice(arena.hostile_slots)}")
            continue
        if roll < 0.30 and arena.hostile_slots:
            sp = rng.choice(high_tier_target)
            if sp in (41, 42, 74, 82) and non_wiz_allies:
                tgt = rng.choice(non_wiz_allies)
            else:
                tgt = rng.choice(arena.hostile_slots)
            cmds.append(_fmt_cast(t, sp, 0, tgt, wiz_cell, arena.slot_anchor[tgt]))
        elif roll < 0.58:
            sp = rng.choice(high_tier_ground)
            dst = rng.choice(arena.ground_tiles)
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))
        elif roll < 0.78:
            sp = rng.choice(rank_summons)
            dst = rng.choice(arena.summon_tiles)
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))
        elif non_wiz_allies and arena.hostile_slots:
            cmds.append(f"attack {t} {rng.choice(non_wiz_allies)} {rng.choice(arena.hostile_slots)}")
        else:
            dest = rng.choice(arena.walkable_tiles)
            cmds.append(f"move {t} 0 {dest[0]} {dest[1]} {dest[2]}")
            wiz_cell = dest

    return FuzzCase(
        name=f"bpx_seed_{seed:04d}_{chosen_arena}",
        arena=chosen_arena,
        seed=prng_seed,
        ticks=ticks,
        commands=tuple(cmds),
    )




def generate_random_boss_progression_case(
    seed: int,
    *,
    arena_name: str | None = None,
    ticks: int = 110,
    num_commands: int = 6,
) -> FuzzCase:
    """Deterministically generate a live progression/XP/rank/alignment/boss fuzz case."""
    rng = random.Random(seed * 0x51F15E5D ^ 0x3C6EF372)
    bp_arenas = (
        "celtic1_xp_rank_king_succession",
        "celtic1_xp_combat_and_mana_refund",
        "celtic1_alignment_law_chaos_storm",
        "celtic1_hermes_and_high_tier_spells",
        "greek12_labyrinth_boss_trio",
        "medieval16_overlord_finale_clash",
    )
    chosen_arena = arena_name or bp_arenas[(seed - 1) % len(bp_arenas)]
    arena = ARENAS[chosen_arena]
    prng_seed = (seed * 1664525 + 1013904223) & 0x7FFF
    if prng_seed == 0:
        prng_seed = 79

    hi_tick = max(18, ticks - 16)
    raw_ticks = sorted(rng.randint(6, hi_tick) for _ in range(max(4, num_commands)))
    cmds: list[str] = [f"reseed 1 {prng_seed}"]
    wiz_cell = arena.wizard_cell
    non_wiz_allies = [s for s in arena.ally_slots if s != 0]
    high_tier_ground = (34, 35, 38, 69, 77, 81, 88)
    high_tier_target = (38, 41, 44, 60, 62, 71, 72, 79, 87, 89)
    law_chaos_summons = (5, 7, 12, 18, 20, 21, 23)

    for idx_cmd, t in enumerate(raw_ticks):
        roll = rng.random()
        if idx_cmd == 0 and non_wiz_allies and arena.hostile_slots:
            cmds.append(f"attack {t} {rng.choice(non_wiz_allies)} {rng.choice(arena.hostile_slots)}")
        elif roll < 0.38:
            sp = rng.choice(high_tier_ground)
            dst = rng.choice(arena.ground_tiles)
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))
        elif roll < 0.74 and arena.hostile_slots:
            sp = rng.choice(high_tier_target)
            if sp in (41, 60, 79) and non_wiz_allies:
                tgt = rng.choice(non_wiz_allies)
            else:
                tgt = rng.choice(arena.hostile_slots)
            cmds.append(_fmt_cast(t, sp, 0, tgt, wiz_cell, arena.slot_anchor[tgt]))
        elif roll < 0.90:
            sp = rng.choice(law_chaos_summons)
            dst = rng.choice(arena.summon_tiles)
            cmds.append(_fmt_cast(t, sp, 0, -1, wiz_cell, dst))
        else:
            dest = rng.choice(arena.walkable_tiles)
            cmds.append(f"move {t} 0 {dest[0]} {dest[1]} {dest[2]}")
            wiz_cell = dest

    return FuzzCase(
        name=f"bp_seed_{seed:04d}_{chosen_arena}",
        arena=chosen_arena,
        seed=prng_seed,
        ticks=ticks,
        commands=tuple(cmds),
    )


def parse_cmd_tick(cmd_line: str) -> int:
    toks = cmd_line.split()
    return int(toks[1]) if len(toks) >= 2 else 0


_TRIPLE_CHECK_MOD = None


def _load_triple_check_module():
    global _TRIPLE_CHECK_MOD
    if _TRIPLE_CHECK_MOD is None:
        _TRIPLE_CHECK_MOD = v4.load_tool_module(
            "verify_pe32_triple_check_37", "tools/verify-pe32-triple-check-37.py"
        )
    return _TRIPLE_CHECK_MOD


def parse_regions_filter(regions_arg: str | None) -> list[tuple[str, int]]:
    """Parse --regions ('all', 'Celtic:8,Greek:4,Medieval:16', or 'Celtic_R8')."""
    if not regions_arg or regions_arg.strip().lower() == "all":
        return list(v4.ALL_CAMPAIGN_REGIONS)
    realm_canonical = {"celtic": "Celtic", "greek": "Greek", "medieval": "Medieval"}
    out: list[tuple[str, int]] = []
    seen: set[tuple[str, int]] = set()
    for raw in regions_arg.split(","):
        tok = raw.strip()
        if not tok:
            continue
        if ":" in tok:
            r_raw, rid_raw = tok.split(":", 1)
        elif "_r" in tok.lower():
            idx = tok.lower().rfind("_r")
            r_raw, rid_raw = tok[:idx], tok[idx + 2 :]
        else:
            raise ValueError(f"Invalid region selector {tok!r}; expected Realm:N or Realm_RN")
        r_name = realm_canonical.get(r_raw.strip().lower())
        if not r_name:
            raise ValueError(f"Unknown realm {r_raw!r} in {tok!r}")
        rid = int(rid_raw.strip())
        key = (r_name, rid)
        if key not in v4.ALL_CAMPAIGN_REGIONS:
            raise ValueError(f"Region {r_name}:{rid} is not in the 37 campaign regions")
        if key not in seen:
            seen.add(key)
            out.append(key)
    return out


def discover_real_mission_anchors(
    *,
    extra_roots: list[Path] | None = None,
    regions: list[tuple[str, int]] | None = None,
    prefer_mid_mission: bool = True,
    all_per_region: bool = False,
) -> list[RealMissionAnchor]:
    """Discover real mid-mission .sav anchors across the 37 campaign regions.

    Searches optional extra_roots first, then canonical milestone-sav (tier-1
    multi-milestone saves including mid-mission ms_1.sav) and
    triple-check-37/sav-corpus (covering all remaining regions).
    """
    main_repo = v4.find_main_repo()
    search_roots: list[tuple[str, Path]] = []
    for idx, root in enumerate(extra_roots or []):
        rp = Path(root).resolve()
        if rp.is_dir():
            search_roots.append((f"extra_{idx}", rp))
    for label, rel in (
        ("milestone-sav", "working/milestone-sav"),
        ("sav-corpus", "working/triple-check-37/sav-corpus"),
    ):
        cand = main_repo / rel
        if cand.is_dir():
            search_roots.append((label, cand))

    target_regions = regions if regions is not None else list(v4.ALL_CAMPAIGN_REGIONS)
    anchors: list[RealMissionAnchor] = []
    ms_re = re.compile(r"^ms_(\d+)\.sav$", re.IGNORECASE)

    for realm, rid in target_regions:
        rk = f"{realm}_R{rid}"
        reg_cands: list[RealMissionAnchor] = []
        seen_paths: set[Path] = set()
        for src_label, root in search_roots:
            rdir = root / rk
            sdir = rdir / "saves"
            if not sdir.is_dir():
                continue
            manifest: dict = {}
            mpath = rdir / "manifest.json"
            if mpath.is_file():
                try:
                    manifest = json.loads(mpath.read_text(encoding="utf-8"))
                except Exception:
                    manifest = {}
            default_diff = int(
                manifest.get("difficulty", 0 if (realm == "Celtic" and rid == 9) else 1)
            )
            dims_raw = manifest.get("mapDims")
            if isinstance(dims_raw, list) and len(dims_raw) >= 3:
                map_dims = (int(dims_raw[0]), int(dims_raw[1]), int(dims_raw[2]))
            else:
                map_dims = (80, 80, 24)
            tick_by_slot: dict[int, int] = {}
            for ms in manifest.get("milestones") or []:
                try:
                    sid = int(ms.get("slotId", 0))
                    tick_by_slot[sid] = int(ms.get("actualSaveTick", ms.get("requestedSaveTick", 25)))
                except (TypeError, ValueError):
                    pass
            for sav_p in sorted(sdir.glob("*.sav")):
                m = ms_re.match(sav_p.name)
                if not m:
                    continue
                resolved = sav_p.resolve()
                if resolved in seen_paths:
                    continue
                seen_paths.add(resolved)
                slot_id = int(m.group(1))
                est_tick = tick_by_slot.get(slot_id, 25 if slot_id == 0 else slot_id * 200)
                reg_cands.append(
                    RealMissionAnchor(
                        realm=realm,
                        region_id=rid,
                        sav_path=resolved,
                        base_tick=est_tick,
                        difficulty=default_diff,
                        slot_id=slot_id,
                        source=src_label,
                        map_dims=map_dims,
                    )
                )
        if not reg_cands:
            continue
        if prefer_mid_mission:
            # Prefer deeper mid-mission saves (higher base_tick / slot_id) first.
            reg_cands.sort(key=lambda a: (-a.base_tick, -a.slot_id, str(a.sav_path)))
        else:
            reg_cands.sort(key=lambda a: (a.base_tick, a.slot_id, str(a.sav_path)))
        if all_per_region:
            anchors.extend(reg_cands)
        else:
            anchors.append(reg_cands[0])
    return anchors


def probe_sav_anchor_state(
    anchor: RealMissionAnchor,
    *,
    clean_dir: Path | None = None,
    dump_bin: Path | None = None,
) -> RealMissionState:
    """Inspect a real campaign .sav anchor via Native to extract its live roster and map state."""
    cache_key = (str(anchor.sav_path), anchor.difficulty)
    cached = _REAL_MISSION_STATE_CACHE.get(cache_key)
    if cached is not None:
        return cached

    trace = v4.run_native_micro_diff(
        clean_dir=clean_dir,
        dump_bin=dump_bin,
        realm=anchor.realm,
        region_id=anchor.region_id,
        difficulty=anchor.difficulty,
        seed=18,
        ticks=1,
        command_delay_ticks=0,
        sav_path=anchor.sav_path,
        sav_base_tick=None,
    )
    base_tick = int(trace.get("savBaseTick") or anchor.base_tick)
    snaps = trace.get("simSnapshots") or []
    snap0 = snaps[0] if snaps else {}
    creatures = snap0.get("creatures") or []

    wiz = next((c for c in creatures if int(c.get("slot", -1)) == 0), None)
    if wiz is None:
        wiz = next((c for c in creatures if c.get("isWizard") and int(c.get("hp", 0)) > 0), None)
    if wiz is None:
        wiz = creatures[0] if creatures else {"slot": 0, "owner": 0, "cell": [10, 10, 4], "manaFp8": 0}

    wiz_slot = int(wiz.get("slot", 0))
    player_owner = int(wiz.get("owner", 0))
    wc_raw = wiz.get("cell") or [10, 10, 4]
    wiz_cell = (int(wc_raw[0]), int(wc_raw[1]), int(wc_raw[2]))
    wiz_mana = int(wiz.get("manaFp8", 0)) // 256

    slot_cells: dict[int, tuple[int, int, int]] = {}
    ally_slots: list[int] = []
    hostile_entries: list[tuple[int, int, bool]] = []  # (dist, slot, is_wizard)

    for cr in creatures:
        if int(cr.get("hp", 0)) <= 0:
            continue
        sl = int(cr.get("slot", -1))
        if sl < 0:
            continue
        owner = int(cr.get("owner", -1))
        sp = int(cr.get("pe32Species", cr.get("species", 0)))
        c_raw = cr.get("cell") or [wiz_cell[0], wiz_cell[1], wiz_cell[2]]
        cell = (int(c_raw[0]), int(c_raw[1]), int(c_raw[2]))
        slot_cells[sl] = cell
        if owner == player_owner:
            ally_slots.append(sl)
        elif sp != 27:
            dist = max(abs(cell[0] - wiz_cell[0]), abs(cell[1] - wiz_cell[1]))
            hostile_entries.append((dist, sl, bool(cr.get("isWizard", False))))

    if wiz_slot not in ally_slots:
        ally_slots.insert(0, wiz_slot)
        slot_cells.setdefault(wiz_slot, wiz_cell)
    ally_slots = sorted(set(ally_slots))
    hostile_entries.sort(key=lambda item: (item[0], item[1]))
    hostile_slots = tuple(sl for _, sl, _ in hostile_entries)
    hostile_wizard_slots = tuple(sl for _, sl, is_w in hostile_entries if is_w)

    obj_cells_set: list[tuple[int, int, int]] = []
    seen_obj_cells: set[tuple[int, int, int]] = set()
    for wo in trace.get("worldObjectDeltas") or []:
        c_raw = wo.get("cell")
        if isinstance(c_raw, list) and len(c_raw) >= 3:
            oc = (int(c_raw[0]), int(c_raw[1]), int(c_raw[2]))
            if oc not in seen_obj_cells:
                seen_obj_cells.add(oc)
                obj_cells_set.append(oc)

    inv_slots = {
        int(it.get("slotOrIndex", 0))
        for it in (trace.get("playerItems") or [])
        if it.get("source") == "inventory" and int(it.get("charges", 0)) > 0
    }

    state = RealMissionState(
        base_tick=base_tick,
        player_owner=player_owner,
        wizard_slot=wiz_slot,
        wizard_cell=wiz_cell,
        wizard_mana=wiz_mana,
        ally_slots=tuple(ally_slots),
        hostile_slots=hostile_slots,
        slot_cells=slot_cells,
        hostile_wizard_slots=hostile_wizard_slots,
        object_cells=tuple(obj_cells_set),
        inventory_count=len(inv_slots),
        map_dims=anchor.map_dims,
    )
    _REAL_MISSION_STATE_CACHE[cache_key] = state
    return state


def generate_perturbed_real_mission_case(
    seed: int,
    *,
    anchor: RealMissionAnchor,
    state: RealMissionState,
    ticks: int = 75,
    num_commands: int = 8,
    sav_cutover_prob: float = 0.25,
    artifact_seed_prob: float = 0.35,
) -> FuzzCase:
    """Deterministically generate randomized player commands on top of a real mid-mission .sav anchor.

    Targets the live campaign roster (allies, hostiles, rival wizards), live map
    geometry (perturbed nearby cells and live world objects), EVTs, inventory,
    and optional mid-fuzz .sav cutovers.
    """
    region_mix = (
        sum(ord(ch) * (i + 1) for i, ch in enumerate(anchor.realm)) * 131
        + anchor.region_id * 977
        + anchor.slot_id * 37
    )
    rng = random.Random((seed * 0x9E3779B1) ^ (region_mix * 0x517CC1B7))
    prng_seed = ((seed * 1103515245 + region_mix * 17 + 12345) & 0x7FFF) or 18

    base_tick = state.base_tick
    end_tick = base_tick + max(20, ticks)
    map_w, map_h, _ = state.map_dims
    wiz_slot = state.wizard_slot
    non_wiz_allies = [s for s in state.ally_slots if s != wiz_slot]
    near_hostiles = list(state.hostile_slots[:8])

    def _clamp_cell(cx: int, cy: int, cz: int) -> tuple[int, int, int]:
        return (
            max(1, min(max(2, map_w - 2), cx)),
            max(1, min(max(2, map_h - 2), cy)),
            max(0, cz),
        )

    def _perturb_cell(origin: tuple[int, int, int], radius: int = 4) -> tuple[int, int, int]:
        dx = rng.randint(-radius, radius)
        dy = rng.randint(-radius, radius)
        if dx == 0 and dy == 0:
            dx = rng.choice((-2, -1, 1, 2))
        return _clamp_cell(origin[0] + dx, origin[1] + dy, origin[2])

    # Optional mid-fuzz .sav cutover on top of the loaded real-mission .sav anchor.
    sav_save_tick: int | None = None
    post_seed: int | None = None
    if sav_cutover_prob > 0.0 and ticks >= 48 and rng.random() < sav_cutover_prob:
        lo_off = 18
        hi_off = max(lo_off, min(ticks - 24, ticks // 2))
        sav_save_tick = base_tick + rng.randint(lo_off, hi_off)
        post_seed = (((seed * 214013 + region_mix + 2531011) >> 4) & 0x7FFF) or 29

    cmds: list[str] = [f"reseed {base_tick} {prng_seed}"]
    seeded_inv_counts: dict[int, int] = {}
    if state.inventory_count > 0:
        seeded_inv_counts[wiz_slot] = state.inventory_count

    if artifact_seed_prob > 0.0 and rng.random() < artifact_seed_prob:
        recipients: list[int] = [wiz_slot]
        if non_wiz_allies and rng.random() < 0.50:
            extra_actor = rng.choice(non_wiz_allies)
            if extra_actor not in recipients:
                recipients.append(extra_actor)
        for recipient in recipients:
            n_items = rng.randint(2, 3) if recipient == wiz_slot else rng.randint(1, 2)
            for _ in range(n_items):
                oid = rng.choice(ACTIVE_ARTIFACT_POOL)
                cmds.append(f"give_item {base_tick + 1} {recipient} {oid}")
            seeded_inv_counts[recipient] = seeded_inv_counts.get(recipient, 0) + n_items

    if sav_save_tick is not None:
        pre_count = max(1, num_commands // 2)
        post_count = max(1, num_commands - pre_count)
        pre_lo = base_tick + 3
        pre_hi = max(pre_lo + 1, sav_save_tick - 4)
        post_lo = sav_save_tick + 2
        post_hi = max(post_lo + 2, end_tick - 8)
        pre_ticks = sorted(rng.randint(pre_lo, pre_hi) for _ in range(pre_count))
        post_ticks = sorted(rng.randint(post_lo, post_hi) for _ in range(post_count))
    else:
        lo_t = base_tick + 3
        hi_t = max(lo_t + 4, end_tick - 8)
        pre_ticks = sorted(rng.randint(lo_t, hi_t) for _ in range(num_commands))
        post_ticks = []

    live_cells = dict(state.slot_cells)

    def _emit_real_action(t: int) -> str:
        roll = rng.random()
        if seeded_inv_counts and roll < 0.18:
            actor = rng.choice(sorted(seeded_inv_counts.keys()))
            inv_cap = max(1, seeded_inv_counts[actor])
            inv_slot = rng.randrange(inv_cap) if rng.random() < 0.85 else rng.randint(0, max(3, inv_cap))
            return f"use_item {t} {actor} {inv_slot}"
        if roll < 0.36:
            actor = rng.choice(state.ally_slots)
            origin = live_cells.get(actor, state.wizard_cell)
            if state.object_cells and rng.random() < 0.25:
                dest = rng.choice(state.object_cells)
            else:
                dest = _perturb_cell(origin, radius=4)
            live_cells[actor] = dest
            return f"move {t} {actor} {dest[0]} {dest[1]} {dest[2]}"
        if roll < 0.45:
            actor = rng.choice(state.ally_slots)
            return f"stop {t} {actor}"
        if roll < 0.60 and non_wiz_allies and near_hostiles:
            attacker = rng.choice(non_wiz_allies)
            target = rng.choice(near_hostiles)
            return f"attack {t} {attacker} {target}"
        # Cast using live -1/-1/-1 source coords (and live target slot or -2 nearest hostile).
        cat = rng.choices(
            ["enemy", "summon", "ground", "ally", "self"],
            weights=[0.34, 0.22, 0.20, 0.14, 0.10],
            k=1,
        )[0]
        if cat == "enemy" and near_hostiles:
            sp = rng.choice(ENEMY_SPELLS)
            if rng.random() < 0.40:
                return f"cast {t} {sp} {wiz_slot} -2 -1 -1 -1 -1 -1 -1"
            tgt = rng.choice(near_hostiles)
            return f"cast {t} {sp} {wiz_slot} {tgt} -1 -1 -1 -1 -1 -1"
        if cat == "ally" and non_wiz_allies:
            sp = rng.choice(ALLY_SPELLS)
            tgt = rng.choice(non_wiz_allies)
            return f"cast {t} {sp} {wiz_slot} {tgt} -1 -1 -1 -1 -1 -1"
        if cat == "self":
            sp = rng.choice(SELF_SPELLS)
            return f"cast {t} {sp} {wiz_slot} {wiz_slot} -1 -1 -1 -1 -1 -1"
        if cat == "summon":
            sp = rng.choice(SUMMON_SPELLS)
            dx = rng.choice((-2, -1, 0, 1, 2))
            dy = rng.choice((-2, -1, 1, 2)) if dx == 0 else rng.choice((-2, -1, 0, 1, 2))
            return f"cast {t} {sp} {wiz_slot} -1 -1 -1 -1 -1 {dx} {dy}"
        sp = rng.choice(GROUND_SPELLS)
        if near_hostiles and rng.random() < 0.45:
            tgt_cell = state.slot_cells[rng.choice(near_hostiles)]
            return f"cast {t} {sp} {wiz_slot} -1 -1 -1 -1 {tgt_cell[0]} {tgt_cell[1]} {tgt_cell[2]}"
        dx = rng.randint(-4, 4)
        dy = rng.randint(-4, 4)
        if dx == 0 and dy == 0:
            dx = 2
        return f"cast {t} {sp} {wiz_slot} -1 -1 -1 -1 -1 {dx} {dy}"

    for t in pre_ticks:
        cmds.append(_emit_real_action(t))
    if sav_save_tick is not None and post_seed is not None:
        cmds.append(f"save {sav_save_tick} 0 0 1")
        cmds.append(f"reseed {sav_save_tick} {post_seed}")
        for t in post_ticks:
            cmds.append(_emit_real_action(t))

    sav_tag = f"_sav{sav_save_tick}" if sav_save_tick is not None else ""
    return FuzzCase(
        name=f"rm_s{seed}_{anchor.region_key}_ms{anchor.slot_id}{sav_tag}",
        arena=f"real_mission:{anchor.region_key}",
        seed=prng_seed,
        ticks=end_tick,
        commands=tuple(cmds),
        sav_save_tick=sav_save_tick,
        difficulty=anchor.difficulty,
        realm=anchor.realm,
        region_id=anchor.region_id,
        load_sav_path=str(anchor.sav_path),
        base_tick=base_tick,
        real_mission=True,
    )


def _align_native_tape_for_speechbox(
    cmd_text: str,
    world_ticks: list[dict],
    base_tick: int,
) -> str:
    """Apply exact SpeechBox -1 tick alignment for real-mission Wine traces with duplicate world ticks."""
    wt_counts: dict[int, int] = {}
    for wt in world_ticks:
        t = int(wt.get("tick", -1))
        if t >= 0:
            wt_counts[t] = wt_counts.get(t, 0) + 1
    out_lines: list[str] = []
    for raw_line in cmd_text.splitlines():
        s = raw_line.strip()
        if not s or s.startswith("#"):
            out_lines.append(raw_line)
            continue
        parts = s.split()
        if len(parts) >= 2 and parts[0] not in ("reseed", "iface", "iface_evt", "give_item", "save"):
            try:
                ct = int(parts[1])
                if ct > base_tick and wt_counts.get(ct, 0) >= 2:
                    parts[1] = str(ct - 1)
                    out_lines.append(" ".join(parts))
                    continue
            except ValueError:
                pass
        out_lines.append(raw_line)
    return "\n".join(out_lines) + "\n"


def evaluate_real_mission_parity(
    w_trace: dict,
    n_trace: dict,
    *,
    micro_mod,
    core_diff: dict,
    base_tick: int,
    end_tick: int,
    compare_spell_sounds: bool = False,
    compare_sounds_3d: bool = False,
    compare_effect_positions: bool = False,
    compare_anim_sequences: bool = False,
    compare_sounds_2d: bool = False,
    compare_terrain_hash: bool = False,
    compare_wizard_state: bool = False,
    compare_diplomacy_danger: bool = False,
    compare_magic_mist: bool = False,
    compare_pop_timers: bool = False,
    compare_effect_pool: bool = False,
    compare_door_trap_portal: bool = False,
    compare_order_route: bool = False,
    compare_owner_brain: bool = False,
) -> dict:
    """Classify a perturbed real-mission run: EXACT vs AI_DRIFT_ONLY vs real FAIL.

    Reuses triple-check's rival-AI classifier (requiring 100% exact .sav load at
    base_tick and flagging any player/neutral/EVT/world-delta/inventory mismatch)
    and checks optional extra channels on the bit-locked prefix [base_tick+1..locked_end].
    """
    tc = _load_triple_check_module()
    window_len = max(1, end_tick - base_tick)
    d2 = tc.classify_sim_prng_diff(w_trace, core_diff, base_tick, window_len)
    first_div_t = d2.get("firstDivergingTick")
    sav_load_exact = (first_div_t != base_tick) and (core_diff.get("ticksCompared", 0) > 0)

    extra_passed = True
    extra_first_div = None
    extra_checked = 0
    any_extra = (
        compare_spell_sounds
        or compare_sounds_3d
        or compare_effect_positions
        or compare_anim_sequences
        or compare_sounds_2d
        or compare_terrain_hash
        or compare_wizard_state
        or compare_diplomacy_danger
        or compare_magic_mist
        or compare_pop_timers
        or compare_effect_pool
        or compare_door_trap_portal
        or compare_order_route
        or compare_owner_brain
    )
    locked_end = (int(first_div_t) - 1) if first_div_t is not None else end_tick
    if any_extra and sav_load_exact and locked_end >= (base_tick + 1):
        ex_diff = micro_mod.diff_micro_traces(
            w_trace,
            n_trace,
            min_tick=base_tick,
            delta_min_tick=base_tick + 1,
            max_ticks=locked_end,
            compare_prng=False,
            compare_fine=True,
            compare_status_timers=False,
            compare_world_summary=False,
            compare_spell_sounds=compare_spell_sounds,
            compare_sounds_3d=compare_sounds_3d,
            compare_sounds_2d=compare_sounds_2d,
            compare_effects=False,
            compare_effect_positions=compare_effect_positions,
            compare_anim_sequences=compare_anim_sequences,
            compare_world_deltas=False,
            compare_inventory=False,
            compare_evt=False,
            compare_terrain_hash=compare_terrain_hash,
            compare_wizard_state=compare_wizard_state,
            compare_diplomacy_danger=compare_diplomacy_danger,
            compare_magic_mist=compare_magic_mist,
            compare_pop_timers=compare_pop_timers,
            compare_effect_pool=compare_effect_pool,
            compare_door_trap_portal=compare_door_trap_portal,
            compare_order_route=compare_order_route,
            compare_owner_brain=compare_owner_brain,
        )
        for cand in (
            ex_diff.get("firstSoundDivergence"),
            ex_diff.get("firstEffectPosDivergence"),
            ex_diff.get("firstAnimDivergence"),
            ex_diff.get("firstSound2dDivergence"),
            ex_diff.get("firstTerrainHashDivergence"),
            ex_diff.get("firstWizardStateDivergence"),
            ex_diff.get("firstDiplomacyDivergence"),
            ex_diff.get("firstDangerDivergence"),
            ex_diff.get("firstMagicMistDivergence"),
            ex_diff.get("firstPopTimersDivergence"),
            ex_diff.get("firstEffectPoolDivergence"),
            ex_diff.get("firstDoorTrapPortalDivergence"),
            ex_diff.get("firstOrderRouteDivergence"),
            ex_diff.get("firstOwnerBrainDivergence"),
        ):
            if cand is not None and (
                extra_first_div is None or int(cand["tick"]) < int(extra_first_div["tick"])
            ):
                extra_first_div = cand
        extra_passed = extra_first_div is None
        extra_checked = max(0, locked_end - base_tick)

    status = d2["status"]
    if not sav_load_exact:
        status = "SAV_LOAD_FAIL"
    elif not extra_passed and status in ("PASS", "AI_DRIFT_ONLY"):
        status = "EXTRA_CHANNEL_FAIL"

    eff_first_div = extra_first_div if status == "EXTRA_CHANNEL_FAIL" else d2.get("firstDivergence")
    passed = status in ("PASS", "AI_DRIFT_ONLY")
    return {
        "passed": passed,
        "status": status,
        "savLoadExact": sav_load_exact,
        "baseTick": base_tick,
        "endTick": end_tick,
        "lockedTicks": int(d2.get("lockedTicks", 0)),
        "windowTicks": window_len,
        "firstDivergingTick": int(eff_first_div["tick"]) if eff_first_div else None,
        "firstDivergence": eff_first_div,
        "extraChannelsPassed": extra_passed,
        "extraChannelsCheckedTicks": extra_checked,
        "extraFirstDivergence": extra_first_div,
    }


def _case_is_failing(diff: dict) -> bool:
    if diff.get("ticksCompared", 0) <= 0:
        return False
    mode = diff.get("mode")
    if mode == "real_mission":
        return not bool(diff.get("realMissionParity", {}).get("passed"))
    if mode == "ai_duel":
        return not bool(diff.get("aiDuelParity", {}).get("passed"))
    return not bool(diff.get("exactMatch", True))


def minimize_fuzz_case(
    case: FuzzCase,
    first_div_tick: int,
    evaluator: Callable[[FuzzCase], dict],
    *,
    max_steps: int = 24,
) -> tuple[FuzzCase, dict, int]:
    """Delta-minimize a diverging FuzzCase to minimal ticks & command subset.

    Supports standard arenas, mid-fuzz .sav cutovers, and real-mission .sav cases.
    evaluator(candidate) must return a diff dict with 'exactMatch' and 'firstDivergence'.
    Returns (minimized_case, minimized_diff, evaluations_used).
    """
    evals = 0
    min_horizon = max(
        6,
        case.base_tick + 4 if case.real_mission else 6,
        (case.sav_save_tick + 2) if case.sav_save_tick is not None else 6,
    )
    clamped_ticks = max(min_horizon, min(case.ticks, first_div_tick + 2))
    pinned_cmds = [c for c in case.commands if c.startswith("reseed ") or c.startswith("save ")]
    action_cmds = [
        c for c in case.commands
        if not (c.startswith("reseed ") or c.startswith("save "))
        and parse_cmd_tick(c) <= first_div_tick
    ]

    def _assemble_cmds(actions: list[str]) -> tuple[str, ...]:
        combined = pinned_cmds + actions
        if case.sav_save_tick is not None:
            # Preserve chronological order around mid-fuzz save/reseed cutover.
            def _sort_key(line: str) -> tuple[int, int]:
                t = parse_cmd_tick(line)
                if line.startswith("save "):
                    prio = 1
                elif line.startswith("reseed "):
                    prio = 0 if t <= case.base_tick else 2
                else:
                    prio = 3
                return (t, prio)
            combined = sorted(combined, key=_sort_key)
        return tuple(combined)

    def _clone(ticks_val: int, actions: list[str]) -> FuzzCase:
        return FuzzCase(
            name=f"{case.name}_min",
            arena=case.arena,
            seed=case.seed,
            ticks=ticks_val,
            commands=_assemble_cmds(actions),
            sav_save_tick=case.sav_save_tick,
            difficulty=case.difficulty,
            realm=case.realm,
            region_id=case.region_id,
            load_sav_path=case.load_sav_path,
            base_tick=case.base_tick,
            real_mission=case.real_mission,
            player_wzd=case.player_wzd,
        )

    best_case = _clone(clamped_ticks, action_cmds)
    best_diff = evaluator(best_case)
    evals += 1
    if not _case_is_failing(best_diff):
        # Horizon clamp lost the repro; fall back to original tick count and action list.
        action_cmds = [
            c for c in case.commands
            if not (c.startswith("reseed ") or c.startswith("save "))
        ]
        best_case = _clone(case.ticks, action_cmds)
        best_diff = evaluator(best_case)
        evals += 1
        if not _case_is_failing(best_diff):
            return case, best_diff, evals

    # Step 2: greedy 1-minimal command removal (try removing from the end first).
    idx = len(action_cmds) - 1
    while idx >= 0 and evals < max_steps:
        trial_actions = action_cmds[:idx] + action_cmds[idx + 1 :]
        trial_case = _clone(best_case.ticks, trial_actions)
        trial_diff = evaluator(trial_case)
        evals += 1
        if _case_is_failing(trial_diff):
            action_cmds = trial_actions
            fd = trial_diff.get("firstDivergence") or {}
            new_ticks = best_case.ticks
            if "tick" in fd:
                new_ticks = max(min_horizon, min(best_case.ticks, int(fd["tick"]) + 2))
            best_case = _clone(new_ticks, action_cmds)
            best_diff = trial_diff
        idx -= 1

    return best_case, best_diff, evals


def summarize_ai_duel_wizards(trace: dict, *, min_tick: int | None = None) -> dict[str, dict]:
    """Extract per-AI-wizard (non-player slot != 0) telemetry keyed by start cell."""
    snaps = sorted(trace.get("simSnapshots") or [], key=lambda s: int(s.get("tick", 0)))
    if min_tick is not None:
        snaps = [s for s in snaps if int(s.get("tick", 0)) >= min_tick]
    base_t = int(snaps[0].get("tick", 1)) if snaps else (min_tick if min_tick is not None else 1)
    ai_wiz: dict[str, dict] = {}
    owner_to_key: dict[int, str] = {}
    seen_slots_by_owner: dict[int, set[int]] = {}
    prev_mana: dict[str, int] = {}
    first_pos: dict[str, tuple[int, int, int]] = {}
    player_owner: int | None = None

    for snap in snaps:
        t = int(snap.get("tick", 0))
        wiz_by_owner = {
            int(w["owner"]): w
            for w in (snap.get("wizards") or [])
        }
        for cr in snap.get("creatures") or []:
            slot = int(cr.get("slot", -1))
            owner = int(cr.get("owner", -1))
            if slot == 0:
                if player_owner is None:
                    player_owner = owner
                continue
            if player_owner is not None and owner == player_owner:
                continue
            species = int(cr.get("species", -1))
            seen = seen_slots_by_owner.setdefault(owner, set())
            is_new = slot not in seen
            if is_new:
                seen.add(slot)
            is_wizard = species in (0, 24, 25, 26)
            if is_wizard:
                fine = tuple(int(v) for v in (cr.get("fine") or [0, 0, 0])[:3])
                hp = int(cr.get("hp", 0))
                mana_fp8 = cr.get("manaFp8")
                if mana_fp8 is None and owner in wiz_by_owner:
                    mana_fp8 = wiz_by_owner[owner].get("manaFp8")
                mana_int = int(mana_fp8) // 256 if mana_fp8 is not None else None
                key = owner_to_key.get(owner)
                if key is None:
                    key = f"({fine[0] // 32},{fine[1] // 32})"
                    owner_to_key[owner] = key
                    ai_wiz[key] = {
                        "key": key,
                        "owner": owner,
                        "startTick": t,
                        "startHp": hp,
                        "endHp": hp,
                        "startMana": mana_int,
                        "endMana": mana_int,
                        "manaDrops": [],
                        "summons": [],
                        "moved": False,
                        "acted": False,
                        "_firstBeh": int(cr.get("behavior", 0)),
                    }
                    first_pos[key] = fine
                entry = ai_wiz[key]
                entry["endHp"] = hp
                if mana_int is not None:
                    entry["endMana"] = mana_int
                    if key in prev_mana and int(mana_fp8) < prev_mana[key] - 128:
                        entry["manaDrops"].append((t, (prev_mana[key] - int(mana_fp8)) // 256))
                        entry["acted"] = True
                    prev_mana[key] = int(mana_fp8)
                if fine != first_pos[key]:
                    entry["moved"] = True
                    entry["acted"] = True
                if int(cr.get("behavior", 0)) != entry["_firstBeh"]:
                    entry["acted"] = True
            elif is_new and t > base_t and owner in owner_to_key:
                ai_wiz[owner_to_key[owner]]["summons"].append((t, species))
    return ai_wiz


def evaluate_ai_duel_parity(
    w_trace: dict,
    n_trace: dict,
    *,
    micro_mod,
    arena: ArenaSpec,
    case: FuzzCase,
    min_tick: int | None = None,
    compare_fine: bool = True,
    compare_status_timers: bool = True,
    compare_world_summary: bool = True,
    compare_world_deltas: bool = True,
    compare_effect_positions: bool = False,
    compare_anim_sequences: bool = False,
    compare_sounds_2d: bool = False,
    compare_brain_prng: bool = False,
    compare_fow: bool = False,
    compare_terrain_hash: bool = False,
    compare_wizard_state: bool = False,
    compare_diplomacy_danger: bool = False,
    compare_magic_mist: bool = False,
    compare_pop_timers: bool = False,
    compare_effect_pool: bool = False,
    compare_door_trap_portal: bool = False,
    compare_order_route: bool = False,
    compare_owner_brain: bool = False,
) -> dict:
    """Evaluate strict opening exact-match + full-horizon AI duel parity invariants."""
    failures: list[str] = []
    start_t = min_tick if min_tick is not None else 1
    avail_ticks = max(0, case.ticks - start_t + 1)
    opening_ticks = min(avail_ticks, max(0, int(arena.exact_opening_ticks)))
    if min_tick is not None:
        # After a mid-fuzz .sav cutover on an AI duel arena, verify exact .sav
        # restoration on min_tick itself (AI may immediately resume thinking on min_tick+1).
        opening_ticks = min(avail_ticks, 1)
    elif case.difficulty in (0, 1):
        # Exact Chaos.exe 0x006e200c AIRandomness = [60, 15, 0, 0]: Initiate (60%)
        # and Apprentice (15%) draw Chaos.exe's unseeded AI PRNG (0x006a29d8) via
        # 0x0040ed48 (AiScoreSpellCast random jitter) as soon as an AI wizard
        # thinks (typically tick 2..4); verify exact scaled init & pre-jitter
        # ticks + full-horizon AI duel invariants (Adept/Wizard remain 0%).
        jitter_ticks = [
            int(d.get("tick", 0))
            for d in w_trace.get("prngDraws", [])
            if d.get("instance") == "0x006a29d8"
            and d.get("callerVa") == "0x0040ed48"
            and int(d.get("tick", 0)) >= start_t
        ]
        if jitter_ticks:
            opening_ticks = min(opening_ticks, max(1, min(jitter_ticks) - start_t))
        else:
            opening_ticks = min(opening_ticks, 3)
    opening_exact = True
    opening_first_div = None
    if opening_ticks > 0:
        open_max_tick = start_t + opening_ticks - 1
        opening_diff = micro_mod.diff_micro_traces(
            w_trace,
            n_trace,
            min_tick=min_tick,
            delta_min_tick=(min_tick + 1) if min_tick is not None else None,
            max_ticks=open_max_tick,
            compare_prng=True,
            compare_fine=compare_fine,
            compare_status_timers=compare_status_timers,
            compare_world_summary=compare_world_summary,
            compare_world_deltas=compare_world_deltas,
            compare_effect_positions=compare_effect_positions,
            compare_anim_sequences=compare_anim_sequences,
            compare_sounds_2d=compare_sounds_2d,
            compare_brain_prng=compare_brain_prng,
            compare_fow=compare_fow,
            compare_terrain_hash=compare_terrain_hash,
            compare_wizard_state=compare_wizard_state,
            compare_diplomacy_danger=compare_diplomacy_danger,
            compare_magic_mist=compare_magic_mist,
            compare_pop_timers=compare_pop_timers,
            compare_effect_pool=compare_effect_pool,
            compare_door_trap_portal=compare_door_trap_portal,
            compare_order_route=compare_order_route,
            compare_owner_brain=compare_owner_brain,
        )
        opening_exact = bool(opening_diff.get("exactMatch")) and opening_diff.get("ticksCompared", 0) >= opening_ticks
        opening_first_div = opening_diff.get("firstDivergence")
        if not opening_exact:
            failures.append(f"opening_{start_t}..{open_max_tick}_div={opening_first_div}")

    w_wiz = summarize_ai_duel_wizards(w_trace, min_tick=min_tick)
    n_wiz = summarize_ai_duel_wizards(n_trace, min_tick=min_tick)
    if set(w_wiz.keys()) != set(n_wiz.keys()):
        failures.append(f"ai_wizards_mismatch(W={sorted(w_wiz)}, N={sorted(n_wiz)})")
    else:
        for key in sorted(w_wiz):
            ww = w_wiz[key]
            nw = n_wiz[key]
            if ww["startHp"] != nw["startHp"]:
                failures.append(f"{key}_startHp(W={ww['startHp']}, N={nw['startHp']})")
            if ww["startMana"] is not None and nw["startMana"] is not None and ww["startMana"] != nw["startMana"]:
                failures.append(f"{key}_startMana(W={ww['startMana']}, N={nw['startMana']})")
            if len(ww["manaDrops"]) > 0 and len(nw["manaDrops"]) == 0:
                failures.append(f"{key}_cast_lockout(W={len(ww['manaDrops'])}, N=0)")
            max_allowed_drops = max(4, 2 * len(ww["manaDrops"]) + 2)
            if len(nw["manaDrops"]) > max_allowed_drops:
                failures.append(
                    f"{key}_cast_spam(W={len(ww['manaDrops'])}, N={len(nw['manaDrops'])}, max={max_allowed_drops})"
                )
            if len(ww["summons"]) > 0 and len(nw["summons"]) == 0:
                failures.append(f"{key}_missing_summons(W={ww['summons']}, N=[])")
            max_allowed_sums = max(2, len(ww["summons"]) + 2)
            if len(nw["summons"]) > max_allowed_sums:
                failures.append(
                    f"{key}_over_summon(W={len(ww['summons'])}, N={len(nw['summons'])}, max={max_allowed_sums})"
                )
            if ww["acted"] and not nw["acted"]:
                failures.append(f"{key}_frozen_wizard")

    return {
        "passed": len(failures) == 0,
        "openingStartTick": start_t,
        "openingTicks": opening_ticks,
        "openingExact": opening_exact,
        "openingFirstDivergence": opening_first_div,
        "wineWizards": w_wiz,
        "nativeWizards": n_wiz,
        "failures": failures,
    }


def _pick_saved_milestone_sav(saved_files: list[str]) -> Path | None:
    """Pick the mid-fuzz ms_*.sav saved by Chaos.exe (excluding loaded anchor.sav)."""
    ms_files = [Path(p) for p in saved_files if Path(p).name.lower().startswith("ms_")]
    if ms_files:
        return ms_files[0]
    non_anchor = [Path(p) for p in saved_files if Path(p).name.lower() != "anchor.sav"]
    return non_anchor[0] if non_anchor else None


def _merge_pre_cutover_diff(pre_diff: dict, post_diff: dict) -> dict:
    """Attach pre-cutover [1..sav_tick] exact diff onto a .sav cutover post-diff."""
    merged = dict(post_diff)
    merged["preCutoverDiff"] = pre_diff
    merged["preCutoverExactMatch"] = bool(pre_diff.get("exactMatch")) and pre_diff.get("ticksCompared", 0) > 0
    if not merged["preCutoverExactMatch"]:
        merged["exactMatch"] = False
        merged["totalDivergences"] = int(merged.get("totalDivergences", 0)) + int(
            pre_diff.get("totalDivergences", 0)
        )
        pre_fd = pre_diff.get("firstDivergence")
        post_fd = merged.get("firstDivergence")
        if pre_fd is not None and (
            post_fd is None or int(pre_fd.get("tick", 0)) <= int(post_fd.get("tick", 0))
        ):
            merged["firstDivergence"] = dict(pre_fd, phase="pre_cutover")
        elif post_fd is None:
            merged["firstDivergence"] = {
                "tick": 1,
                "category": "pre_cutover",
                "field": "ticksCompared",
                "wine": pre_diff.get("ticksCompared", 0),
                "native": 0,
                "phase": "pre_cutover",
            }
    return merged


def _resolve_export_bin(explicit: Path | None) -> Path:
    if explicit is not None:
        p = explicit.resolve()
        if not p.is_file():
            raise FileNotFoundError(f"native-sav-export-live not found: {p}")
        return p
    for base in (REPO, v4.find_main_repo(), v4.MAIN_REPO):
        cand = base / "working" / "build" / "native-encounter" / "native-sav-export-live"
        if cand.is_file():
            return cand
    raise FileNotFoundError("Could not locate native-sav-export-live; pass --export-bin")


def _partition_commands_at_cutover(
    commands: tuple[str, ...],
    save_tick: int,
    fallback_post_seed: int,
) -> tuple[str, str]:
    """Split a FuzzCase command list into pre-cutover Native export commands and
    post-cutover Wine/Native continuation commands around `save_tick`."""
    pre: list[str] = []
    post: list[str] = []
    has_post_reseed = False
    for line in commands:
        s = line.strip()
        if not s or s.startswith("#"):
            continue
        toks = s.split()
        if len(toks) < 2:
            continue
        kind = toks[0]
        try:
            t = int(toks[1])
        except ValueError:
            continue
        if kind == "save":
            continue
        if t < save_tick:
            pre.append(s)
        else:
            if kind == "reseed" and t == save_tick:
                has_post_reseed = True
            post.append(s)
    if not has_post_reseed:
        post.insert(0, f"reseed {save_tick} {fallback_post_seed}")
    return ("\n".join(pre) + ("\n" if pre else ""), "\n".join(post) + "\n")


def run_paired_case(
    case: FuzzCase,
    *,
    micro_mod,
    nocd_dir: Path | None,
    clean_dir: Path | None,
    dump_bin: Path | None,
    command_delay_ticks: int,
    compare_fine: bool,
    compare_status_timers: bool = True,
    compare_world_summary: bool = True,
    compare_spell_sounds: bool = False,
    compare_sounds_3d: bool = False,
    compare_sounds_2d: bool = False,
    compare_effects: bool = False,
    compare_effect_positions: bool = False,
    compare_anim_sequences: bool = False,
    compare_world_deltas: bool = True,
    compare_inventory: bool = False,
    compare_evt: bool = False,
    compare_brain_prng: bool = False,
    compare_fow: bool = False,
    compare_terrain_hash: bool = False,
    compare_wizard_state: bool = False,
    compare_diplomacy_danger: bool = False,
    compare_magic_mist: bool = False,
    compare_pop_timers: bool = False,
    compare_effect_pool: bool = False,
    compare_door_trap_portal: bool = False,
    compare_order_route: bool = False,
    compare_owner_brain: bool = False,
    pe32_ownerbrain_lockstep: bool = False,
    sav_direction: str = "wine-to-native",
    export_bin: Path | None = None,
    timeout_s: int = 120,
    out_dir: Path | None = None,
) -> dict:
    cmd_text = case.command_script()
    is_real_mission = bool(case.real_mission and case.load_sav_path)
    arena = None if is_real_mission else ARENAS[case.arena]
    realm = case.realm if is_real_mission else arena.realm
    region_id = int(case.region_id) if is_real_mission else arena.region_id
    eff_player_wzd = None if is_real_mission else (case.player_wzd or arena.player_wzd)

    sav_file: Path | None = None
    actual_save_tick: int | None = None
    n_pre_trace: dict | None = None
    n2w_meta: dict | None = None
    n2w_load_check: dict | None = None
    tmp_sav_dir_obj = None
    try:
        if sav_direction == "native-to-wine" and case.sav_save_tick is not None:
            if out_dir is not None:
                save_out_dir = out_dir / "n2w_saves" / case.name
                save_out_dir.mkdir(parents=True, exist_ok=True)
            else:
                tmp_sav_dir_obj = tempfile.TemporaryDirectory(prefix="pe32-n2w-sav-")
                save_out_dir = Path(tmp_sav_dir_obj.name)

            eff_export_bin = _resolve_export_bin(export_bin)
            eff_clean_dir = v4.resolve_media_dir(clean_dir, "game-nocd")
            actual_save_tick = int(case.sav_save_tick)

            template_sav: Path | None = None
            if is_real_mission:
                assert case.load_sav_path is not None
                template_sav = Path(case.load_sav_path).resolve()
            else:
                # 100% template-free synthesis: Native synthesizes the entire Version-20
                # retail .sav from scratch with ZERO Wine bootstrap template!
                assert arena is not None

            pre_cmd_text, post_cmd_text = _partition_commands_at_cutover(
                case.commands,
                actual_save_tick,
                fallback_post_seed=((case.seed ^ 0x2222) & 0x7FFF) or 29,
            )
            pre_cmd_file = save_out_dir / "pre_commands.txt"
            pre_cmd_file.write_text(pre_cmd_text, encoding="utf-8")
            exported_sav = save_out_dir / f"native_cutover_t{actual_save_tick}.sav"

            exp_cmd = [
                str(eff_export_bin),
                "--install", str(eff_clean_dir),
                "--realm", realm,
                "--region", str(region_id),
                "--difficulty", str(case.difficulty),
                "--out", str(exported_sav),
                "--seed", str(case.seed),
                "--until-tick", str(actual_save_tick),
                "--commands", str(pre_cmd_file),
                "--command-delay", str(command_delay_ticks),
            ]
            if template_sav is not None:
                exp_cmd += ["--load-sav", str(template_sav)]
            if not is_real_mission and arena is not None:
                script_file = save_out_dir / "arena_script.cfg"
                script_file.write_text(arena.script, encoding="utf-8")
                exp_cmd += ["--script", str(script_file)]
                if eff_player_wzd:
                    exp_cmd += ["--player-wzd", eff_player_wzd]

            exp_res = subprocess.run(exp_cmd, capture_output=True, text=True)
            if exp_res.returncode != 0:
                raise RuntimeError(
                    f"[{case.name}] native-sav-export-live failed: {exp_res.stderr or exp_res.stdout}"
                )
            n2w_meta = json.loads(exp_res.stdout.strip().splitlines()[-1])
            actual_save_tick = int(n2w_meta["exportTick"])
            sav_file = exported_sav

            # Load Native's live mid-battle .sav in BOTH live Wine Chaos.exe and Native!
            w_trace = v4.run_wine_pe32_headless(
                name=f"n2w_wine_{case.name}",
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                nocd_dir=nocd_dir,
                custom_script=None if is_real_mission else arena.script,
                player_wzd=None if is_real_mission else eff_player_wzd,
                init_dump=False,
                prng_seed=None,
                log_prng=True,
                unbounded_log=True,
                command_script=post_cmd_text,
                auto_dismiss_dialogue=True if is_real_mission else arena.auto_dismiss_dialogue,
                load_sav_path=exported_sav,
                stop_tick=case.ticks + 2,
                timeout_s=timeout_s,
            )
            n_trace = v4.run_native_micro_diff(
                clean_dir=clean_dir,
                dump_bin=dump_bin,
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                seed=case.seed,
                ticks=case.ticks,
                command_delay_ticks=command_delay_ticks,
                script_override=None if is_real_mission else arena.script,
                player_wzd=None if is_real_mission else eff_player_wzd,
                command_script=post_cmd_text,
                sav_path=exported_sav,
                sav_base_tick=actual_save_tick,
                pe32_ownerbrain_lockstep=pe32_ownerbrain_lockstep,
            )
            rt_mod = v4.load_tool_module("verify_pe32_sav_roundtrip", "tools/verify-pe32-sav-roundtrip.py")
            n2w_load_check = rt_mod.verify_wine_loaded_native_export(
                n2w_meta,
                w_trace,
                export_tick=actual_save_tick,
                expect_inventory_check=("inventory" in case.name),
                expect_summon_check=("summon" in case.name),
                expect_effect_check=("effects" in case.name),
            )
        elif is_real_mission:
            assert case.load_sav_path is not None
            anchor_sav = Path(case.load_sav_path).resolve()
            save_out_dir: Path | None = None
            if case.sav_save_tick is not None:
                if out_dir is not None:
                    save_out_dir = out_dir / "saves" / case.name
                    save_out_dir.mkdir(parents=True, exist_ok=True)
                else:
                    tmp_sav_dir_obj = tempfile.TemporaryDirectory(prefix="pe32-rm-sav-fuzz-")
                    save_out_dir = Path(tmp_sav_dir_obj.name)

            w_trace = v4.run_wine_pe32_headless(
                name=f"fuzz_{case.name}",
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                nocd_dir=nocd_dir,
                custom_script=None,
                player_wzd=None,
                init_dump=False,
                prng_seed=None,
                log_prng=True,
                command_script=cmd_text,
                auto_dismiss_dialogue=True,
                load_sav_path=anchor_sav,
                stop_tick=case.ticks + 2,
                timeout_s=timeout_s,
                save_out_dir=save_out_dir,
            )

            eff_sav_path = anchor_sav
            eff_base_tick = case.base_tick
            if case.sav_save_tick is not None:
                picked = _pick_saved_milestone_sav(w_trace.get("savedFiles") or [])
                if picked is None:
                    raise RuntimeError(
                        f"[{case.name}] Chaos.exe did not produce a mid-fuzz ms_*.sav at tick {case.sav_save_tick}"
                    )
                eff_sav_path = picked
                eff_base_tick = case.sav_save_tick
                for ci in w_trace.get("commandsInjected") or []:
                    if ci.get("kind") == "save" and ci.get("accepted"):
                        eff_base_tick = int(ci["tick"])
                        break
            sav_file = eff_sav_path
            actual_save_tick = eff_base_tick

            native_cmd_text = _align_native_tape_for_speechbox(
                cmd_text, w_trace.get("worldTicks") or [], eff_base_tick
            )
            n_trace = v4.run_native_micro_diff(
                clean_dir=clean_dir,
                dump_bin=dump_bin,
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                seed=case.seed,
                ticks=case.ticks,
                command_delay_ticks=command_delay_ticks,
                script_override=None,
                player_wzd=None,
                command_script=native_cmd_text,
                sav_path=eff_sav_path,
                sav_base_tick=eff_base_tick,
                pe32_ownerbrain_lockstep=pe32_ownerbrain_lockstep,
            )
        elif case.sav_save_tick is not None:
            if out_dir is not None:
                save_out_dir = out_dir / "saves" / case.name
                save_out_dir.mkdir(parents=True, exist_ok=True)
            else:
                tmp_sav_dir_obj = tempfile.TemporaryDirectory(prefix="pe32-sav-fuzz-")
                save_out_dir = Path(tmp_sav_dir_obj.name)

            w_trace = v4.run_wine_pe32_headless(
                name=f"fuzz_{case.name}",
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                nocd_dir=nocd_dir,
                custom_script=arena.script,
                player_wzd=eff_player_wzd,
                init_dump=False,
                prng_seed=case.seed,
                log_prng=True,
                command_script=cmd_text,
                auto_dismiss_dialogue=arena.auto_dismiss_dialogue,
                stop_tick=case.ticks + 2,
                timeout_s=timeout_s,
                save_out_dir=save_out_dir,
            )
            picked = _pick_saved_milestone_sav(w_trace.get("savedFiles") or [])
            if picked is None:
                raise RuntimeError(
                    f"[{case.name}] Chaos.exe did not produce a .sav file at tick {case.sav_save_tick}"
                )
            sav_file = picked
            actual_save_tick = case.sav_save_tick
            for ci in w_trace.get("commandsInjected") or []:
                if ci.get("kind") == "save" and ci.get("accepted"):
                    actual_save_tick = int(ci["tick"])
                    break

            # Verify BOTH pre-cutover prefix [1..actual_save_tick] (with in-phase FOW)
            # AND post-cutover .sav reload [actual_save_tick..ticks] against the single Wine trace.
            n_pre_trace = v4.run_native_micro_diff(
                clean_dir=clean_dir,
                dump_bin=dump_bin,
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                seed=case.seed,
                ticks=actual_save_tick,
                command_delay_ticks=command_delay_ticks,
                script_override=arena.script,
                player_wzd=eff_player_wzd,
                command_script=cmd_text,
                pe32_ownerbrain_lockstep=pe32_ownerbrain_lockstep,
            )
            n_trace = v4.run_native_micro_diff(
                clean_dir=clean_dir,
                dump_bin=dump_bin,
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                seed=case.seed,
                ticks=case.ticks,
                command_delay_ticks=command_delay_ticks,
                script_override=arena.script,
                player_wzd=eff_player_wzd,
                command_script=cmd_text,
                sav_path=sav_file,
                sav_base_tick=actual_save_tick,
                sav_continuous_commands=True,
                pe32_ownerbrain_lockstep=pe32_ownerbrain_lockstep,
            )
        else:
            n_trace = v4.run_native_micro_diff(
                clean_dir=clean_dir,
                dump_bin=dump_bin,
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                seed=case.seed,
                ticks=case.ticks,
                command_delay_ticks=command_delay_ticks,
                script_override=arena.script,
                player_wzd=eff_player_wzd,
                command_script=cmd_text,
                pe32_ownerbrain_lockstep=pe32_ownerbrain_lockstep,
            )
            w_trace = v4.run_wine_pe32_headless(
                name=f"fuzz_{case.name}",
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                nocd_dir=nocd_dir,
                custom_script=arena.script,
                player_wzd=eff_player_wzd,
                init_dump=False,
                prng_seed=case.seed,
                log_prng=True,
                command_script=cmd_text,
                auto_dismiss_dialogue=arena.auto_dismiss_dialogue,
                stop_tick=case.ticks + 2,
                timeout_s=timeout_s,
            )
    finally:
        if tmp_sav_dir_obj is not None:
            tmp_sav_dir_obj.cleanup()
    if out_dir is not None:
        out_dir.mkdir(parents=True, exist_ok=True)
        (out_dir / f"{case.name}_wine.json").write_text(json.dumps(w_trace, indent=2) + "\n")
        (out_dir / f"{case.name}_native.json").write_text(json.dumps(n_trace, indent=2) + "\n")
        if n_pre_trace is not None:
            (out_dir / f"{case.name}_native_pre.json").write_text(json.dumps(n_pre_trace, indent=2) + "\n")
        (out_dir / f"{case.name}_commands.txt").write_text(cmd_text)

    eff_delta_min_tick = (actual_save_tick + 1) if (is_real_mission and actual_save_tick is not None) else None
    diff = micro_mod.diff_micro_traces(
        w_trace,
        n_trace,
        min_tick=actual_save_tick,
        delta_min_tick=eff_delta_min_tick,
        max_ticks=case.ticks,
        compare_prng=True,
        compare_fine=compare_fine,
        compare_status_timers=compare_status_timers,
        compare_world_summary=compare_world_summary,
        compare_spell_sounds=compare_spell_sounds if not is_real_mission else False,
        compare_sounds_3d=compare_sounds_3d if not is_real_mission else False,
        compare_sounds_2d=compare_sounds_2d if not is_real_mission else False,
        compare_effects=compare_effects or is_real_mission,
        compare_effect_positions=compare_effect_positions if not is_real_mission else False,
        compare_anim_sequences=compare_anim_sequences if not is_real_mission else False,
        compare_world_deltas=compare_world_deltas,
        compare_inventory=compare_inventory or is_real_mission,
        compare_evt=compare_evt or is_real_mission,
        compare_brain_prng=compare_brain_prng,
        compare_fow=compare_fow,
        compare_terrain_hash=compare_terrain_hash if not is_real_mission else False,
        compare_wizard_state=compare_wizard_state if not is_real_mission else False,
        compare_diplomacy_danger=compare_diplomacy_danger if not is_real_mission else False,
        compare_magic_mist=compare_magic_mist if not is_real_mission else False,
        compare_pop_timers=compare_pop_timers if not is_real_mission else False,
        compare_effect_pool=compare_effect_pool if not is_real_mission else False,
        compare_door_trap_portal=compare_door_trap_portal if not is_real_mission else False,
        compare_order_route=compare_order_route if not is_real_mission else False,
        compare_owner_brain=compare_owner_brain if not is_real_mission else False,
    )
    if n_pre_trace is not None and actual_save_tick is not None and not (arena is not None and arena.ai_duel):
        # Stop pre-cutover diff at actual_save_tick - 1 because Chaos.exe's ORACLE_CMD_SAVE
        # re-seeks Creature Anims & reseeds PRNG at end of actual_save_tick (after SaveGame).
        pre_max_tick = max(1, actual_save_tick - 1)
        pre_diff = micro_mod.diff_micro_traces(
            w_trace,
            n_pre_trace,
            min_tick=None,
            max_ticks=pre_max_tick,
            compare_prng=True,
            compare_fine=compare_fine,
            compare_status_timers=compare_status_timers,
            compare_world_summary=compare_world_summary,
            compare_spell_sounds=compare_spell_sounds,
            compare_sounds_3d=compare_sounds_3d,
            compare_sounds_2d=compare_sounds_2d,
            compare_effects=compare_effects,
            compare_effect_positions=compare_effect_positions,
            compare_anim_sequences=compare_anim_sequences,
            compare_world_deltas=compare_world_deltas,
            compare_inventory=compare_inventory,
            compare_evt=compare_evt,
            compare_brain_prng=compare_brain_prng,
            compare_fow=compare_fow,
            compare_terrain_hash=compare_terrain_hash,
            compare_wizard_state=compare_wizard_state,
            compare_diplomacy_danger=compare_diplomacy_danger,
            compare_magic_mist=compare_magic_mist,
            compare_pop_timers=compare_pop_timers,
            compare_effect_pool=compare_effect_pool,
            compare_door_trap_portal=compare_door_trap_portal,
            compare_order_route=compare_order_route,
            compare_owner_brain=compare_owner_brain,
        )
        diff = _merge_pre_cutover_diff(pre_diff, diff)
    diff["case"] = case.name
    diff["arena"] = case.arena
    diff["difficulty"] = case.difficulty
    diff["seed"] = case.seed
    diff["ticks"] = case.ticks
    diff["commands"] = list(case.commands)
    if eff_player_wzd is not None:
        diff["playerWzd"] = eff_player_wzd
    if actual_save_tick is not None:
        diff["savBaseTick"] = actual_save_tick
        if sav_file is not None:
            diff["savPath"] = str(sav_file)
        if "savImport" in n_trace:
            diff["savImport"] = n_trace["savImport"]
    if n2w_meta is not None and n2w_load_check is not None:
        diff["nativeToWineSav"] = {
            "exportTick": actual_save_tick,
            "commandsExecuted": n2w_meta.get("commandsExecuted", 0),
            "activeCreaturesCount": n2w_meta.get("activeCreaturesCount", 0),
            "activeEffectsCount": n2w_meta.get("activeEffectsCount", 0),
            "activeWorldObjectsCount": n2w_meta.get("activeWorldObjectsCount", 0),
            "loadCheck": n2w_load_check,
        }
        if not n2w_load_check.get("passed", False):
            diff["exactMatch"] = False
            if diff.get("firstDivergence") is None:
                diff["firstDivergence"] = {
                    "tick": actual_save_tick,
                    "category": "native_to_wine_sav_load",
                    "field": "loadCheck",
                    "wine": n2w_load_check.get("failures", [])[:3],
                    "native": "exact_export",
                }
            diff["totalDivergences"] = int(diff.get("totalDivergences", 0)) + len(
                n2w_load_check.get("failures") or []
            )
    if is_real_mission:
        diff["mode"] = "real_mission"
        diff["realm"] = realm
        diff["regionId"] = region_id
        diff["loadSavPath"] = case.load_sav_path
        diff["realMissionParity"] = evaluate_real_mission_parity(
            w_trace,
            n_trace,
            micro_mod=micro_mod,
            core_diff=diff,
            base_tick=actual_save_tick if actual_save_tick is not None else case.base_tick,
            end_tick=case.ticks,
            compare_spell_sounds=compare_spell_sounds,
            compare_sounds_3d=compare_sounds_3d,
            compare_effect_positions=compare_effect_positions,
            compare_anim_sequences=compare_anim_sequences,
            compare_sounds_2d=compare_sounds_2d,
            compare_terrain_hash=compare_terrain_hash,
            compare_wizard_state=compare_wizard_state,
            compare_diplomacy_danger=compare_diplomacy_danger,
            compare_magic_mist=compare_magic_mist,
            compare_pop_timers=compare_pop_timers,
            compare_effect_pool=compare_effect_pool,
            compare_door_trap_portal=compare_door_trap_portal,
            compare_order_route=compare_order_route,
            compare_owner_brain=compare_owner_brain,
        )
    elif arena is not None and arena.ai_duel:
        diff["mode"] = "ai_duel"
        diff["aiDuelParity"] = evaluate_ai_duel_parity(
            w_trace,
            n_trace,
            micro_mod=micro_mod,
            arena=arena,
            case=case,
            min_tick=actual_save_tick,
            compare_fine=compare_fine,
            compare_status_timers=compare_status_timers,
            compare_world_summary=compare_world_summary,
            compare_world_deltas=compare_world_deltas,
            compare_effect_positions=compare_effect_positions,
            compare_anim_sequences=compare_anim_sequences,
            compare_sounds_2d=compare_sounds_2d,
            compare_brain_prng=compare_brain_prng,
            compare_fow=compare_fow,
            compare_terrain_hash=compare_terrain_hash,
            compare_wizard_state=compare_wizard_state,
            compare_diplomacy_danger=compare_diplomacy_danger,
            compare_magic_mist=compare_magic_mist,
            compare_pop_timers=compare_pop_timers,
            compare_effect_pool=compare_effect_pool,
            compare_door_trap_portal=compare_door_trap_portal,
            compare_order_route=compare_order_route,
            compare_owner_brain=compare_owner_brain,
        )
        if n_pre_trace is not None and actual_save_tick is not None:
            pre_ai = evaluate_ai_duel_parity(
                w_trace,
                n_pre_trace,
                micro_mod=micro_mod,
                arena=arena,
                case=FuzzCase(
                    name=case.name,
                    arena=case.arena,
                    seed=case.seed,
                    ticks=max(1, actual_save_tick - 1),
                    commands=case.commands,
                    sav_save_tick=None,
                    difficulty=case.difficulty,
                    player_wzd=case.player_wzd,
                ),
                min_tick=None,
                compare_fine=compare_fine,
                compare_status_timers=compare_status_timers,
                compare_world_summary=compare_world_summary,
                compare_world_deltas=compare_world_deltas,
                compare_effect_positions=compare_effect_positions,
                compare_anim_sequences=compare_anim_sequences,
                compare_sounds_2d=compare_sounds_2d,
                compare_brain_prng=compare_brain_prng,
                compare_fow=compare_fow,
                compare_terrain_hash=compare_terrain_hash,
                compare_wizard_state=compare_wizard_state,
                compare_diplomacy_danger=compare_diplomacy_danger,
                compare_magic_mist=compare_magic_mist,
                compare_pop_timers=compare_pop_timers,
                compare_effect_pool=compare_effect_pool,
                compare_door_trap_portal=compare_door_trap_portal,
                compare_order_route=compare_order_route,
                compare_owner_brain=compare_owner_brain,
            )
            diff["aiDuelPreCutoverParity"] = pre_ai
            if not pre_ai["passed"]:
                diff["aiDuelParity"]["passed"] = False
                diff["aiDuelParity"]["failures"].extend(
                    f"pre_cutover:{f}" for f in pre_ai["failures"]
                )
    return diff


def main() -> int:
    _ensure_local_storage_policy()
    ap = argparse.ArgumentParser(description="Differential PE32 Command-Stream Fuzzer & Minimizer")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for mode in ("run", "native-only"):
        sp = sub.add_parser(mode)
        sp.add_argument(
            "--suite",
            choices=(
                "random",
                "motifs",
                "both",
                "real-mission",
                "ai-duels",
                "spell-gaps",
                "sav-continue",
                "native-to-wine-sav",
                "diff-pickup-ally",
                "artifact-use",
                "statue-pickup",
                "evt-traps-diplomacy",
                "terrain-water-flying",
                "creature-nav-melee",
                "spells-totems-summons",
                "boss-progression-xp",
                "boss-progression",
            ),
            default="both",
        )
        sp.add_argument(
            "--difficulty",
            type=int,
            choices=(0, 1, 2, 3),
            default=None,
            help="Override difficulty (0=Novice, 1=Apprentice, 2=Adept, 3=Wizard) for random/selected cases",
        )
        sp.add_argument("--filter", default="", help="Substring filter for motif names")
        sp.add_argument("--count", type=int, default=8, help="Number of random seeds (for random/both/real-mission)")
        sp.add_argument("--start-seed", type=int, default=1)
        sp.add_argument("--arena", choices=sorted(ARENAS.keys()), default=None)
        sp.add_argument(
            "--regions",
            default="all",
            help="Campaign regions for --suite real-mission ('all' or comma list e.g. Celtic:8,Greek:4,Medieval:16)",
        )
        sp.add_argument(
            "--sav-roots",
            type=Path,
            action="append",
            default=None,
            help="Optional additional root directory containing <Realm>_R<id>/saves/ms_*.sav anchors",
        )
        sp.add_argument(
            "--no-ai-duel",
            dest="include_ai_duel",
            action="store_false",
            default=True,
            help="Exclude ai_duel arenas from generate_random_case() sampling",
        )
        sp.add_argument(
            "--sav-cutover-prob",
            type=float,
            default=0.25,
            help="Probability of injecting a mid-fuzz .sav cutover in random / real-mission cases (default: 0.25)",
        )
        sp.add_argument(
            "--artifact-seed-prob",
            type=float,
            default=0.35,
            help="Probability of seeding randomized artifacts for multi-slot use_item in random / real-mission cases (default: 0.35)",
        )
        sp.add_argument(
            "--live-targeting",
            action="store_true",
            default=False,
            help="Use live -1/-1/-1 source/target coords, -2 nearest foe, relative ground offsets, and move_nearest_item/move_portal in random cases",
        )
        sp.add_argument(
            "--mix-player-wzds",
            action="store_true",
            default=False,
            help="Rotate early/mid/late player wizard profiles (_start.wzd, _startGREEK.wzd, _startMEDIEVAL.wzd) in random cases",
        )
        sp.add_argument("--ticks", type=int, default=65)
        sp.add_argument("--commands", type=int, default=7)
        sp.add_argument("--out", type=Path, required=True)
        sp.add_argument("--nocd-dir", type=Path, default=None)
        sp.add_argument("--clean-dir", type=Path, default=None)
        sp.add_argument("--dump-bin", type=Path, default=None)
        sp.add_argument("--export-bin", type=Path, default=None, help="Path to native-sav-export-live for --sav-direction native-to-wine")
        sp.add_argument(
            "--sav-direction",
            choices=("wine-to-native", "native-to-wine"),
            default="wine-to-native",
            help="Direction of mid-battle .sav cutover (default: wine-to-native)",
        )
        sp.add_argument("--command-delay-ticks", type=int, default=2)
        sp.add_argument("--compare-fine", action="store_true", default=True)
        sp.add_argument("--no-compare-fine", dest="compare_fine", action="store_false")
        sp.add_argument("--no-compare-status-timers", dest="compare_status_timers", action="store_false", default=True)
        sp.add_argument("--no-compare-world-summary", dest="compare_world_summary", action="store_false", default=True)
        sp.add_argument("--compare-spell-sounds", action="store_true", default=False)
        sp.add_argument("--compare-sounds-3d", action="store_true", default=False)
        sp.add_argument("--compare-sounds-2d", action="store_true", default=False)
        sp.add_argument("--no-compare-sounds-2d", dest="compare_sounds_2d", action="store_false")
        sp.add_argument("--compare-effects", action="store_true", default=False)
        sp.add_argument("--compare-effect-positions", action="store_true", default=False)
        sp.add_argument("--no-compare-effect-positions", dest="compare_effect_positions", action="store_false")
        sp.add_argument("--compare-anim-sequences", action="store_true", default=False)
        sp.add_argument("--no-compare-anim-sequences", dest="compare_anim_sequences", action="store_false")
        sp.add_argument("--compare-brain-prng", action="store_true", default=False)
        sp.add_argument("--no-compare-brain-prng", dest="compare_brain_prng", action="store_false")
        sp.add_argument("--compare-fow", action="store_true", default=False)
        sp.add_argument("--no-compare-fow", dest="compare_fow", action="store_false")
        sp.add_argument("--compare-terrain-hash", action="store_true", default=False)
        sp.add_argument("--compare-wizard-state", action="store_true", default=False)
        sp.add_argument("--compare-diplomacy-danger", action="store_true", default=False)
        sp.add_argument("--compare-oracle-channels", action="store_true", default=False, help="Enable v4 oracle channels 32..36 (terrain_hash, wizard_state, diplomacy_danger)")
        sp.add_argument("--compare-magic-mist", action="store_true", default=False)
        sp.add_argument("--compare-pop-timers", action="store_true", default=False)
        sp.add_argument("--compare-effect-pool", action="store_true", default=False)
        sp.add_argument("--compare-door-trap-portal", action="store_true", default=False)
        sp.add_argument("--compare-order-route", action="store_true", default=False)
        sp.add_argument("--compare-owner-brain", action="store_true", default=False)
        sp.add_argument("--compare-sim-channels", action="store_true", default=False, help="Enable all 6 v4 simulation oracle channels (records 37..42)")
        sp.add_argument("--pe32-ownerbrain-lockstep", action="store_true", default=False, help="Enable native Pe32DualOwnerBrain lockstep")
        sp.add_argument("--shard-index", type=int, default=0, help="0-based shard index for parallel sweeps")
        sp.add_argument("--shard-count", type=int, default=1, help="Total shard count for parallel sweeps")
        sp.add_argument(
            "--compare-all-channels",
            action="store_true",
            default=False,
            help="Enable all optional diff channels (spell_sounds, sounds_3d, sounds_2d, effects, effect_positions, anim_sequences, world_deltas)",
        )
        sp.add_argument("--compare-world-deltas", action="store_true", default=True)
        sp.add_argument("--no-compare-world-deltas", dest="compare_world_deltas", action="store_false")
        sp.add_argument("--compare-inventory", action="store_true", default=None)
        sp.add_argument("--no-compare-inventory", dest="compare_inventory", action="store_false")
        sp.add_argument("--compare-evt", action="store_true", default=False)
        sp.add_argument("--no-compare-evt", dest="compare_evt", action="store_false")
        if mode == "run":
            sp.add_argument("--minimize", action="store_true")
            sp.add_argument("--max-minimize-steps", type=int, default=16)
            sp.add_argument("--timeout-s", type=int, default=90)

    args = ap.parse_args()
    if args.compare_all_channels:
        args.compare_spell_sounds = True
        args.compare_sounds_3d = True
        args.compare_sounds_2d = True
        args.compare_effects = True
        args.compare_effect_positions = True
        args.compare_anim_sequences = True
        args.compare_world_deltas = True
    if args.compare_oracle_channels:
        args.compare_terrain_hash = True
        args.compare_wizard_state = True
        args.compare_diplomacy_danger = True
    if args.compare_sim_channels:
        args.compare_magic_mist = True
        args.compare_pop_timers = True
        args.compare_effect_pool = True
        args.compare_door_trap_portal = True
        args.compare_order_route = True
        args.compare_owner_brain = True
    micro_mod = _load_micro_diff_module()

    cases: list[FuzzCase] = []
    if args.suite in ("motifs", "both"):
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if not filter_terms or any(t in mc.name for t in filter_terms):
                cases.append(mc)
    if args.suite == "real-mission":
        selected_regions = parse_regions_filter(args.regions)
        anchors = discover_real_mission_anchors(
            extra_roots=args.sav_roots,
            regions=selected_regions,
            prefer_mid_mission=True,
            all_per_region=False,
        )
        if not anchors:
            raise RuntimeError(
                f"No real-mission .sav anchors found for --regions {args.regions!r}"
            )
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for i in range(args.count):
            anchor = anchors[i % len(anchors)]
            state = probe_sav_anchor_state(
                anchor, clean_dir=args.clean_dir, dump_bin=args.dump_bin
            )
            rmc = generate_perturbed_real_mission_case(
                args.start_seed + i,
                anchor=anchor,
                state=state,
                ticks=args.ticks,
                num_commands=args.commands,
                sav_cutover_prob=args.sav_cutover_prob,
                artifact_seed_prob=args.artifact_seed_prob,
            )
            if not filter_terms or any(t in rmc.name for t in filter_terms):
                cases.append(rmc)
    if args.suite == "ai-duels":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if ARENAS[mc.arena].ai_duel and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            duel_arena = args.arena or "celtic1_enemy_wizard_duel"
            for i in range(args.count):
                cases.append(
                    generate_random_case(
                        args.start_seed + i,
                        arena_name=duel_arena,
                        ticks=args.ticks,
                        num_commands=args.commands,
                        sav_cutover_prob=args.sav_cutover_prob,
                        artifact_seed_prob=args.artifact_seed_prob,
                    )
                )
    if args.suite == "spell-gaps":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_gap_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            gap_arenas = (
                "ranged_ballistic_gallery",
                "champions_and_dragon_clash",
                "medieval1_castle_ballistic_crossfire",
            )
            for i in range(args.count):
                arena_name = args.arena or gap_arenas[i % len(gap_arenas)]
                cases.append(
                    generate_random_case(
                        args.start_seed + i,
                        arena_name=arena_name,
                        ticks=args.ticks,
                        num_commands=args.commands,
                        sav_cutover_prob=args.sav_cutover_prob,
                        artifact_seed_prob=args.artifact_seed_prob,
                    )
                )
    if args.suite == "native-to-wine-sav":
        args.sav_direction = "native-to-wine"
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_native_to_wine_sav_motifs():
            if not filter_terms or any(t in mc.name for t in filter_terms):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            for i in range(args.count):
                cases.append(
                    generate_random_sav_continue_case(
                        args.start_seed + i,
                        arena_name=args.arena,
                        ticks=max(args.ticks, 80),
                        num_commands=args.commands,
                    )
                )
    if args.suite == "sav-continue":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_sav_continue_motifs():
            if not filter_terms or any(t in mc.name for t in filter_terms):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            for i in range(args.count):
                cases.append(
                    generate_random_sav_continue_case(
                        args.start_seed + i,
                        arena_name=args.arena,
                        ticks=max(args.ticks, 80),
                        num_commands=args.commands,
                    )
                )
    if args.suite == "diff-pickup-ally":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_dpa_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            dpa_arenas = (
                ("celtic1_difficulty_gated_skirmish", 0),
                ("celtic1_difficulty_gated_skirmish", 2),
                ("celtic1_difficulty_gated_skirmish", 3),
                ("medieval3_chest_pickup", 1),
                ("celtic1_ally_ff_unlocked", 1),
                ("medieval1_ally_ff_key_locked", 1),
            )
            for i in range(args.count):
                aname, adiff = dpa_arenas[i % len(dpa_arenas)]
                rc = generate_random_case(
                    args.start_seed + i,
                    arena_name=args.arena or aname,
                    ticks=args.ticks,
                    num_commands=args.commands,
                    sav_cutover_prob=args.sav_cutover_prob,
                    artifact_seed_prob=args.artifact_seed_prob,
                )
                cases.append(
                    FuzzCase(
                        name=f"{rc.name}_d{adiff}",
                        arena=rc.arena,
                        seed=rc.seed,
                        ticks=rc.ticks,
                        commands=rc.commands,
                        sav_save_tick=rc.sav_save_tick,
                        difficulty=args.difficulty if args.difficulty is not None else adiff,
                    )
                )
    if args.suite == "artifact-use":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_art_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            for i in range(args.count):
                cases.append(
                    generate_random_artifact_case(
                        args.start_seed + i,
                        arena_name=args.arena,
                        ticks=max(args.ticks, 95),
                        num_commands=args.commands,
                    )
                )
    if args.suite == "statue-pickup":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_statue_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
    if args.suite == "evt-traps-diplomacy":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_evt_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            for i in range(args.count):
                cases.append(
                    generate_random_evt_traps_diplomacy_case(
                        args.start_seed + i,
                        arena_name=args.arena,
                        ticks=max(args.ticks, 95),
                        num_commands=args.commands,
                    )
                )
    if args.suite == "terrain-water-flying":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_twf_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            for i in range(args.count):
                cases.append(
                    generate_random_terrain_water_flying_case(
                        args.start_seed + i,
                        arena_name=args.arena,
                        ticks=max(args.ticks, 95),
                        num_commands=args.commands,
                    )
                )
    if args.suite == "creature-nav-melee":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_nav_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0:
            nav_arenas = (
                "celtic4_water_croc_flyer_nav",
                "medieval9_camelot_stairs_and_gates",
                "greek6_styx_island_bridges_wraiths",
                "celtic1_melee_surround_special_traits",
                "celtic1_2x2_crowd_bottleneck",
                "greek8_door_chokepoint_crowd",
            )
            for i in range(args.count):
                aname = args.arena or nav_arenas[i % len(nav_arenas)]
                rc = generate_random_case(
                    args.start_seed + i,
                    arena_name=aname,
                    ticks=max(args.ticks, 90),
                    num_commands=max(args.commands, 8),
                    sav_cutover_prob=args.sav_cutover_prob,
                    artifact_seed_prob=args.artifact_seed_prob,
                )
                if not filter_terms or any(t in rc.name for t in filter_terms):
                    cases.append(rc)
    if args.suite == "spells-totems-summons":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_sts_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            for i in range(args.count):
                cases.append(
                    generate_random_spells_totems_summons_case(
                        args.start_seed + i,
                        arena_name=args.arena,
                        ticks=max(args.ticks, 100),
                        num_commands=args.commands,
                    )
                )
    if args.suite == "boss-progression-xp":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_bpx_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            for i in range(args.count):
                cases.append(
                    generate_random_boss_progression_xp_case(
                        args.start_seed + i,
                        arena_name=args.arena,
                        ticks=max(args.ticks, 105),
                        num_commands=args.commands,
                    )
                )
    if args.suite == "boss-progression":
        filter_terms = [t.strip() for t in args.filter.split(",") if t.strip()]
        for mc in generate_motif_cases():
            if mc.name.startswith("motif_bp_") and (
                not filter_terms or any(t in mc.name for t in filter_terms)
            ):
                cases.append(mc)
        if args.count > 0 and not filter_terms:
            for i in range(args.count):
                cases.append(
                    generate_random_boss_progression_case(
                        args.start_seed + i,
                        arena_name=args.arena,
                        ticks=max(args.ticks, 110),
                        num_commands=args.commands,
                    )
                )
    if args.suite in ("random", "both"):
        for i in range(args.count):
            rc = generate_random_case(
                args.start_seed + i,
                arena_name=args.arena,
                ticks=args.ticks,
                num_commands=args.commands,
                include_ai_duel=args.include_ai_duel,
                sav_cutover_prob=args.sav_cutover_prob,
                artifact_seed_prob=args.artifact_seed_prob,
                live_targeting=args.live_targeting,
                mix_player_wzds=args.mix_player_wzds,
            )
            if args.difficulty is not None:
                rc = FuzzCase(
                    name=f"{rc.name}_d{args.difficulty}",
                    arena=rc.arena,
                    seed=rc.seed,
                    ticks=rc.ticks,
                    commands=rc.commands,
                    sav_save_tick=rc.sav_save_tick,
                    difficulty=args.difficulty,
                    player_wzd=rc.player_wzd,
                )
            cases.append(rc)

    if args.difficulty is not None and args.suite not in ("random", "both", "diff-pickup-ally"):
        cases = [
            FuzzCase(
                name=c.name,
                arena=c.arena,
                seed=c.seed,
                ticks=c.ticks,
                commands=c.commands,
                sav_save_tick=c.sav_save_tick,
                difficulty=args.difficulty,
                realm=c.realm,
                region_id=c.region_id,
                load_sav_path=c.load_sav_path,
                base_tick=c.base_tick,
                real_mission=c.real_mission,
                player_wzd=c.player_wzd,
            )
            for c in cases
        ]

    args.out.mkdir(parents=True, exist_ok=True)
    if args.shard_count > 1:
        if args.shard_index < 0 or args.shard_index >= args.shard_count:
            raise SystemExit(f"invalid --shard-index {args.shard_index} for --shard-count {args.shard_count}")
        cases = [c for idx, c in enumerate(cases) if (idx % args.shard_count) == args.shard_index]

    compare_evt = bool(
        args.compare_evt or args.suite in ("evt-traps-diplomacy", "boss-progression-xp", "real-mission")
    )

    if args.cmd == "native-only":
        failures = 0
        for case in cases:
            cmd_text = case.command_script()
            if case.real_mission and case.load_sav_path:
                realm = case.realm
                region_id = int(case.region_id)
                script_override = None
                player_wzd = None
                sav_path = Path(case.load_sav_path)
                sav_base_tick = case.base_tick
            else:
                arena = ARENAS[case.arena]
                realm = arena.realm
                region_id = arena.region_id
                script_override = arena.script
                player_wzd = case.player_wzd or arena.player_wzd
                sav_path = None
                sav_base_tick = None
            t1 = v4.run_native_micro_diff(
                clean_dir=args.clean_dir,
                dump_bin=args.dump_bin,
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                seed=case.seed,
                ticks=case.ticks,
                command_delay_ticks=args.command_delay_ticks,
                script_override=script_override,
                player_wzd=player_wzd,
                command_script=cmd_text,
                sav_path=sav_path,
                sav_base_tick=sav_base_tick,
                pe32_ownerbrain_lockstep=args.pe32_ownerbrain_lockstep,
            )
            t2 = v4.run_native_micro_diff(
                clean_dir=args.clean_dir,
                dump_bin=args.dump_bin,
                realm=realm,
                region_id=region_id,
                difficulty=case.difficulty,
                seed=case.seed,
                ticks=case.ticks,
                command_delay_ticks=args.command_delay_ticks,
                script_override=script_override,
                player_wzd=player_wzd,
                command_script=cmd_text,
                sav_path=sav_path,
                sav_base_tick=sav_base_tick,
                pe32_ownerbrain_lockstep=args.pe32_ownerbrain_lockstep,
            )
            sd = micro_mod.diff_micro_traces(
                t1,
                t2,
                min_tick=sav_base_tick,
                delta_min_tick=(sav_base_tick + 1) if sav_base_tick is not None else None,
                max_ticks=case.ticks,
                compare_fine=True,
                compare_status_timers=args.compare_status_timers,
                compare_world_summary=args.compare_world_summary,
                compare_spell_sounds=args.compare_spell_sounds,
                compare_sounds_3d=args.compare_sounds_3d,
                compare_sounds_2d=args.compare_sounds_2d,
                compare_effects=args.compare_effects,
                compare_effect_positions=args.compare_effect_positions,
                compare_anim_sequences=args.compare_anim_sequences,
                compare_world_deltas=args.compare_world_deltas,
                compare_brain_prng=args.compare_brain_prng,
                compare_fow=args.compare_fow,
                compare_terrain_hash=args.compare_terrain_hash,
                compare_wizard_state=args.compare_wizard_state,
                compare_diplomacy_danger=args.compare_diplomacy_danger,
                compare_magic_mist=args.compare_magic_mist,
                compare_pop_timers=args.compare_pop_timers,
                compare_effect_pool=args.compare_effect_pool,
                compare_door_trap_portal=args.compare_door_trap_portal,
                compare_order_route=args.compare_order_route,
                compare_owner_brain=args.compare_owner_brain,
                compare_inventory=(
                    args.compare_inventory
                    if args.compare_inventory is not None
                    else (args.suite in ("artifact-use", "statue-pickup", "real-mission"))
                ),
                compare_evt=compare_evt,
            )
            ok = bool(sd["exactMatch"]) and sd["ticksCompared"] > 0
            print(
                f"[FUZZ_NATIVE] {case.name:36s}: ticks={sd['ticksCompared']} "
                f"prng={sd['nativePrngDrawsTotal']} exact={ok}",
                flush=True,
            )
            if not ok:
                failures += 1
        return 1 if failures else 0

    rows = []
    minimized = []
    signatures: dict[str, list[str]] = {}

    eff_compare_inventory = (
        args.compare_inventory
        if args.compare_inventory is not None
        else (args.suite in ("artifact-use", "statue-pickup", "real-mission", "native-to-wine-sav"))
    )

    for case in cases:
        diff = run_paired_case(
            case,
            micro_mod=micro_mod,
            nocd_dir=args.nocd_dir,
            clean_dir=args.clean_dir,
            dump_bin=args.dump_bin,
            command_delay_ticks=args.command_delay_ticks,
            compare_fine=args.compare_fine,
            compare_status_timers=args.compare_status_timers,
            compare_world_summary=args.compare_world_summary,
            compare_spell_sounds=args.compare_spell_sounds,
            compare_sounds_3d=args.compare_sounds_3d,
            compare_sounds_2d=args.compare_sounds_2d,
            compare_effects=args.compare_effects,
            compare_effect_positions=args.compare_effect_positions,
            compare_anim_sequences=args.compare_anim_sequences,
            compare_world_deltas=args.compare_world_deltas,
            compare_brain_prng=args.compare_brain_prng,
            compare_fow=args.compare_fow,
            compare_terrain_hash=args.compare_terrain_hash,
            compare_wizard_state=args.compare_wizard_state,
            compare_diplomacy_danger=args.compare_diplomacy_danger,
            compare_magic_mist=args.compare_magic_mist,
            compare_pop_timers=args.compare_pop_timers,
            compare_effect_pool=args.compare_effect_pool,
            compare_door_trap_portal=args.compare_door_trap_portal,
            compare_order_route=args.compare_order_route,
            compare_owner_brain=args.compare_owner_brain,
            pe32_ownerbrain_lockstep=args.pe32_ownerbrain_lockstep,
            compare_inventory=eff_compare_inventory,
            compare_evt=compare_evt,
            sav_direction=args.sav_direction,
            export_bin=args.export_bin,
            timeout_s=args.timeout_s,
            out_dir=args.out / "traces",
        )
        rows.append(diff)
        fd = diff.get("firstDivergence")
        is_ai_duel = diff.get("mode") == "ai_duel"
        is_real_mission = diff.get("mode") == "real_mission"
        if diff.get("ticksCompared", 0) == 0:
            status = "NO_TICKS_COMPARED"
        elif is_real_mission:
            rm_res = diff["realMissionParity"]
            rm_fd = rm_res.get("firstDivergence")
            if rm_res["passed"]:
                if rm_res["status"] == "PASS":
                    status = f"REAL_MISSION_EXACT({rm_res['lockedTicks']}/{rm_res['windowTicks']})"
                else:
                    status = (
                        f"REAL_MISSION_AI_DRIFT_PASS(lock={rm_res['lockedTicks']}/{rm_res['windowTicks']})"
                    )
            else:
                sig = f"real_mission.{rm_res['status']}"
                if rm_fd:
                    sig = f"{rm_fd.get('category', 'real_mission')}.{rm_fd.get('field', rm_res['status'])}"
                signatures.setdefault(sig, []).append(case.name)
                status = (
                    f"REAL_MISSION_FAIL({rm_res['status']} tick={rm_res['firstDivergingTick']} {sig})"
                )
        elif is_ai_duel:
            ap_res = diff["aiDuelParity"]
            w_drops = sum(len(w["manaDrops"]) for w in ap_res["wineWizards"].values())
            n_drops = sum(len(w["manaDrops"]) for w in ap_res["nativeWizards"].values())
            w_sums = sum(len(w["summons"]) for w in ap_res["wineWizards"].values())
            n_sums = sum(len(w["summons"]) for w in ap_res["nativeWizards"].values())
            open_start = ap_res.get("openingStartTick", 1)
            open_end = open_start + max(0, ap_res["openingTicks"] - 1)
            if ap_res["passed"]:
                status = (
                    f"AI_DUEL_PASS(open={open_start}..{open_end} EXACT "
                    f"casts={w_drops}/{n_drops} sums={w_sums}/{n_sums})"
                )
            else:
                signatures.setdefault("ai_duel.parity", []).append(case.name)
                status = f"AI_DUEL_FAIL({ap_res['failures']})"
        elif fd:
            sig = f"{fd['category']}.{fd['field']}"
            signatures.setdefault(sig, []).append(case.name)
            status = (
                f"FIRST_DIV tick={fd['tick']} {sig} "
                f"(W={fd['wine']} N={fd['native']})"
            )
        else:
            status = "EXACT_MATCH"
        print(
            f"[PE32_FUZZ] {case.name:36s}: ticks={diff['ticksCompared']} "
            f"prng(W/N)={diff['winePrngDrawsTotal']}/{diff['nativePrngDrawsTotal']} "
            f"divs={diff['totalDivergences']} {status}",
            flush=True,
        )

        min_fd_target = (
            diff.get("realMissionParity", {}).get("firstDivergence")
            if is_real_mission
            else fd
        )
        should_minimize = (
            args.minimize
            and not is_ai_duel
            and _case_is_failing(diff)
            and min_fd_target is not None
        )
        if should_minimize:
            def _eval(cand: FuzzCase) -> dict:
                return run_paired_case(
                    cand,
                    micro_mod=micro_mod,
                    nocd_dir=args.nocd_dir,
                    clean_dir=args.clean_dir,
                    dump_bin=args.dump_bin,
                    command_delay_ticks=args.command_delay_ticks,
                    compare_fine=args.compare_fine,
                    compare_status_timers=args.compare_status_timers,
                    compare_world_summary=args.compare_world_summary,
                    compare_spell_sounds=args.compare_spell_sounds,
                    compare_sounds_3d=args.compare_sounds_3d,
                    compare_sounds_2d=args.compare_sounds_2d,
                    compare_effects=args.compare_effects,
                    compare_effect_positions=args.compare_effect_positions,
                    compare_anim_sequences=args.compare_anim_sequences,
                    compare_world_deltas=args.compare_world_deltas,
                    compare_brain_prng=args.compare_brain_prng,
                    compare_fow=args.compare_fow,
                    compare_inventory=eff_compare_inventory,
                    compare_evt=compare_evt,
                    timeout_s=args.timeout_s,
                    out_dir=None,
                )

            min_case, min_diff, evals = minimize_fuzz_case(
                case,
                int(min_fd_target["tick"]),
                _eval,
                max_steps=args.max_minimize_steps,
            )
            min_fd = min_diff.get("firstDivergence")
            entry = {
                "originalCase": case.name,
                "arena": min_case.arena,
                "seed": min_case.seed,
                "ticks": min_case.ticks,
                "commands": list(min_case.commands),
                "evalsUsed": evals,
                "firstDivergence": min_fd,
            }
            minimized.append(entry)
            print(
                f"  [MINIMIZED] {case.name}: cmds {len(case.commands)}->{len(min_case.commands)} "
                f"ticks={min_case.ticks} evals={evals} fd={min_fd}",
                flush=True,
            )

    def _row_passed(r: dict) -> bool:
        if r.get("mode") == "real_mission":
            return bool(r.get("realMissionParity", {}).get("passed")) and r.get("ticksCompared", 0) > 0
        if r.get("mode") == "ai_duel":
            return bool(r.get("aiDuelParity", {}).get("passed")) and r.get("ticksCompared", 0) > 0
        return bool(r.get("exactMatch")) and r.get("ticksCompared", 0) > 0

    report = {
        "caseCount": len(rows),
        "exactMatches": sum(1 for r in rows if r.get("exactMatch")),
        "aiDuelPasses": sum(1 for r in rows if r.get("mode") == "ai_duel" and _row_passed(r)),
        "realMissionPasses": sum(1 for r in rows if r.get("mode") == "real_mission" and _row_passed(r)),
        "passed": sum(1 for r in rows if _row_passed(r)),
        "divergences": sum(1 for r in rows if not _row_passed(r)),
        "uniqueSignatures": signatures,
        "cases": rows,
        "minimized": minimized,
    }
    report_path = args.out / "fuzz_report.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(
        f"[PE32_FUZZ] Summary: {report['passed']}/{report['caseCount']} PASSED "
        f"({report['exactMatches']} EXACT_MATCH, {report['aiDuelPasses']} AI_DUEL_PASS, "
        f"{report['realMissionPasses']} REAL_MISSION_PASS), "
        f"{len(signatures)} unique divergence signatures -> {report_path}",
        flush=True,
    )
    return 0 if report["divergences"] == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
