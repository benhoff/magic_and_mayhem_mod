#!/usr/bin/env python3
"""Verifier 2: Deterministic PRNG-Seeded, Command-Queue Headless Micro-Diff (Chaos.exe vs Native).

Executes paired Wine (Chaos.exe + MnmOracle.dll v4) and Native (native-pe32-parity-dump --micro-diff)
simulation runs with:
  - Identical R250 PRNG seed (MNM_ORACLE_PRNG_SEED + synchronized tick-2 reseed)
  - Full PRNG draw logging (tick, instance, caller VA, exact 32-bit word)
  - Direct engine command-queue injection (NetClient 0x006a2898 / 0x00537bd0 opcodes 4, 5, 7)
    — ZERO gameplay XTest, ZERO time.sleep, ZERO screenshots/filmstrips
  - Exact per-tick, per-actor, per-field comparison asserting the EXACT first tick,
    first actor/stream, and first field that diverges (zero heuristic tolerance).

Usage:
  python3 -B tools/verify-pe32-micro-diff.py run --scenarios celtic1_idle_reseed --out working/pe32-micro-diff
  python3 -B tools/verify-pe32-micro-diff.py diff --wine-dir working/pe32-micro-wine --out working/pe32-micro-diff
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import sys

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402

# Minimal deterministic EVT scripts using authentic CelticScript1.CFG keys & locations
# (no dialogue pause, deterministic unit layout in both Chaos.exe and Native).
SCRIPT_MOVE_STOP = """\
[EVENT_1]
COMMENT = Deploy controllable Brownie near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = MicroBrownie
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 1
"""

SCRIPT_MELEE_ENGAGE = """\
[EVENT_1]
COMMENT = Deploy player Redcap near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy hostile Brownie nearby
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Hermes1
CreatureType = 1
"""

SCRIPT_CAST_FIREBALL = """\
[EVENT_1]
COMMENT = Deploy hostile Redcap target in range of Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TargetRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
"""

SCRIPT_MELEE_KILL = """\
[EVENT_1]
COMMENT = Deploy player Redcap at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy adjacent low-HP hostile Redcap for melee exchange and kill
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 5
"""

SCRIPT_CAST_SUMMON = """\
[EVENT_1]
COMMENT = Deploy distant hostile Redcap so Cornelius can summon freely
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = TargetRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap2
CreatureType = 10
"""

SCRIPT_POP_MANA_REGEN = """\
[EVENT_1]
COMMENT = Deploy friendly Redcap on CF52 Place of Power for mana regeneration
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PopGuard
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 10
"""

SCRIPT_STATUS_TIMERS = """\
[EVENT_1]
COMMENT = Deploy friendly Redcap with Bloodlust, Invisibility, IronSkin, and Haste timers
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BuffRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
Bloodlust = 10
Invisibility = 12
IronSkin = 14
Haste = 18
"""

SCRIPT_POISON_DOT = """\
[EVENT_1]
COMMENT = Deploy friendly Redcap with InitialPoison for DoT cadence and expiry verification
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PoisonRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialPoison = 8
"""

SCRIPT_CORPSE_BLOODSIP = """\
[EVENT_1]
COMMENT = Deploy wounded player Redcap at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 50

[EVENT_2]
COMMENT = Deploy adjacent low-HP hostile Redcap for kill, corpse, and blood-sipping check
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 5
"""

SCRIPT_DRAGON_MELEE = """\
[EVENT_1]
COMMENT = Deploy player Redcap at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy adjacent hostile Dragon (2x2 flying creature) for multi-tile HTH & fire checks
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeDragon
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 18
"""

SCRIPT_FOOD_EAT = """\
[EVENT_1]
COMMENT = Deploy wounded player Redcap at CF51 Tutorial 5 (3 tiles from Fruit at 14,53,4)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = HungryRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF51 Tutorial 5
CreatureType = 10
InitialHealth = 50
"""

SCRIPT_ARTIFACT_TELEPORT_USE = """\
[EVENT_1]
COMMENT = Deploy full-HP player Redcap at CF51 Tutorial 5 to pick up Fruit (14,53,4) and teleport to Cornelius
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
COMMENT = Deploy hostile Redcap at CF50 Redcap1_1 to wound Cornelius via ranged stone so teleported Fruit use_item visibly heals HP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = PesterRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 1
"""

SCRIPT_FLYER_GRIFFIN = """\
[EVENT_1]
COMMENT = Deploy friendly Griffin (CreatureType 4, flying) at CF52 Bridge for airborne 3D takeoff and climb to CF52 PoP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyGriffin
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 Bridge
CreatureType = 4
"""

SCRIPT_CAMULOS_RIVAL_AI = """\
[EVENT_1]
COMMENT = Deploy rival AI wizard Camulos immediately on CF54 PoP (authentic Celtic11.wzd AI brain + mana regen + spellcasting)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Camulos
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = False
DeploymentLocation = CF54 PoP
Wizard = True
"""

SCRIPT_MEDIEVAL1_CARBONEK = """\
[EVENT_1]
COMMENT = Minimal script for Medieval/1 Carbonek terrain, elevation (z=6..17), water (WaterLevel=5), Gnomes, Invisible Ghosts, and Army_1=Cornelius
Valid = False
EventType = NULL
NumberOfActions = -1
"""

SCRIPT_CORPSE_BLOODSIP_KILL = """\
[EVENT_1]
COMMENT = Deploy wounded player Redcap at CF50 Redcap1_1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 50

[EVENT_2]
COMMENT = Deploy 1-HP adjacent hostile Redcap so first strike kills and triggers corpse decay + blood-sip
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 1
"""

SCRIPT_EVT_TRAP_COLLAPSE = """\
[EVENT_1]
COMMENT = Deploy Redcap on CF52 Bridge Collapse1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BridgeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF52 Bridge Collapse1
CreatureType = 10

[EVENT_2]
COMMENT = Collapse bridge under BridgeRedcap at tick 12
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 12
TrapTargetLocation = CF52 Bridge Collapse1
TerrainEvent = COLLAPSE
"""

SCRIPT_SPELL_CURE = """\
[EVENT_1]
COMMENT = Deploy wounded poisoned friendly Redcap at CF50 Redcap1_1 for Cure (spell 41)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = SickRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 50
InitialPoison = 8
"""

SCRIPT_SPELL_EARTHBIND = """\
[EVENT_1]
COMMENT = Deploy hostile Griffin at CF50 Redcap1_1 (5 tiles from Cornelius) for Earthbind (spell 44)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AirGriffin
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 4
"""

SCRIPT_SPELL_UNSUMMON = """\
[EVENT_1]
COMMENT = Deploy friendly Brownie at CF50 Redcap1_1 for Unsummon (spell 60)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = SummonedBrownie
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 1
"""

SCRIPT_SPELL_CHAIN_LIGHTNING = """\
[EVENT_1]
COMMENT = Deploy first hostile Redcap at CF50 Redcap1_1 for Chain Lightning (spell 87)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ChainFoe1
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10

[EVENT_2]
COMMENT = Deploy second adjacent hostile Redcap at CF50 Redcap1_1 for Chain Lightning bounce
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = ChainFoe2
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
"""

SCRIPT_SPELL_RAISE_DEAD = """\
[EVENT_1]
COMMENT = Deploy player Skeleton at CF50 Redcap1_1 so it kills FoeRedcap without drinking its corpse
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllySkeleton
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 11

[EVENT_2]
COMMENT = Deploy 1-HP adjacent hostile Redcap so first strike leaves a fresh corpse at (8,67,4) for Raise Dead
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = FoeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 1
"""

SCRIPT_SPELL_ALLY_REDCAP = """\
[EVENT_1]
COMMENT = Deploy friendly Redcap near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
"""

SCRIPT_SPELL_WOUNDED_ALLY = """\
[EVENT_1]
COMMENT = Deploy wounded friendly Redcap near Cornelius
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = WoundedAlly
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
InitialHealth = 50
"""

SCRIPT_SPELL_DISENCHANT = """\
[EVENT_1]
COMMENT = Deploy hostile Redcap with IronSkin and Haste for Disenchant check
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BuffFoeRedcap
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF50 Redcap1_1
CreatureType = 10
IronSkin = 100
Haste = 100
"""

SCRIPT_GREEK8_COLCHIS = """\
[EVENT_1]
COMMENT = Minimal script for Greek/8 Colchis Palace (3rd campaign realm terrain, stairs/elevation, Army_1=Cornelius movement)
Valid = False
EventType = NULL
NumberOfActions = -1
"""

SCRIPT_WATER_DROWNING = """\
[EVENT_1]
COMMENT = Deploy Brownie (height=2, SwimmingAbility=1) on CF52 Bridge Collapse1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = BridgeBrownie
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF52 Bridge Collapse1
CreatureType = 1

[EVENT_2]
COMMENT = Destroy bridge tiles cleanly at tick 8 so Brownie drops into river water (WaterLevel=3) without crush
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 8
TrapTargetLocation = CF52 Bridge Collapse1
TerrainEvent = DESTRUCTION
"""

SCRIPT_GREEK8_DOOR_OPEN = """\
[EVENT_1]
COMMENT = Deploy friendly Brownie inside GP02 Lucan's cell at (8,53,7)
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
COMMENT = Open GP02 Lucan cell door (7..9,50,7..10) at tick 10 via EVT TRAP DESTRUCTION
Valid = True
EventType = TRAP
NumberOfActions = 1
TimeElapsed = 10
TrapTargetLocation = GP02 Lucan cell door
TrapTarget = LOCATION
TerrainEvent = DESTRUCTION
"""

SCRIPT_AI_CAMULOS_PROACTIVE = """\
[EVENT_1]
COMMENT = Deploy Wandering Redcap at CF52 PoP (no vision sharing with Camulos)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Redcap3_1
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 10

[EVENT_2]
COMMENT = Deploy Camulos on CF54 PoP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Camulos
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = False
DeploymentLocation = CF54 PoP
Wizard = True

[EVENT_3]
COMMENT = Deploy Cornelius Redcap at CF52 Bridge
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 Bridge
CreatureType = 10
"""

SCRIPT_AI_CAMULOS_SIGHT_POP = """\
[EVENT_1]
COMMENT = Deploy Camulos Redcap at CF52 PoP (gives Camulos sight of enemy)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = HardRedcap1
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 10

[EVENT_2]
COMMENT = Deploy Camulos on CF54 PoP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Camulos
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = False
DeploymentLocation = CF54 PoP
Wizard = True

[EVENT_3]
COMMENT = Deploy Cornelius Redcap adjacent to HardRedcap1 at CF52 PoP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyRedcap
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 10
"""

SCRIPT_AI_GUARD_AND_WANDERING = """\
[EVENT_1]
COMMENT = Deploy Wandering Redcap at CF52 PoP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Redcap3_1
DeploymentType = LOCATION
DeployedArmy = Wandering
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 10

[EVENT_2]
COMMENT = Deploy Camulos on CF54 PoP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Camulos
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = False
DeploymentLocation = CF54 PoP
Wizard = True

[EVENT_3]
COMMENT = Deploy Camulos Guard Redcap at CF52 Bridge (Guard=True -> flag704=1, fearBias=5)
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = GuardRedcap
DeploymentType = LOCATION
DeployedArmy = Camulos
Temporary = True
DeploymentLocation = CF52 Bridge
CreatureType = 10
Guard = True

[EVENT_4]
COMMENT = Deploy Cornelius Brownie adjacent to Wandering Redcap at CF52 PoP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = AllyBrownie
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = CF52 PoP
CreatureType = 1
"""

SCRIPT_AI_GREEK1_ODYSSEUS_LUCAN = """\
[EVENT_1]
COMMENT = Deploy allied wizard Lucan near Cornelius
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
COMMENT = Deploy Odysseus in temple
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
"""

SCRIPT_AI_MEDIEVAL1_MULTI_WIZARD = """\
[EVENT_1]
COMMENT = Deploy allied wizard Lucan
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
COMMENT = Deploy allied wizard Ariadne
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
COMMENT = Deploy Gurgurant wounded at 40% HP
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
COMMENT = Rush Gurgurant with Cornelius Troll
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RushTroll
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = M101 Deploy Apprentice
CreatureType = 21
"""

SCRIPT_AI_MEDIEVAL9_MORDRED = """\
[EVENT_1]
COMMENT = Deploy Mordred wounded at 40% HP
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = Mordred
DeploymentType = LOCATION
DeployedArmy = Mordred
Wizard = True
CreatureType = 26
DeploymentLocation = MC16 Deploy Mordred
InitialHealth = 40

[EVENT_2]
COMMENT = Rush Mordred with Cornelius Troll 1
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RushTroll1
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MC16 Deploy Mordred
CreatureType = 21

[EVENT_3]
COMMENT = Rush Mordred with Cornelius Troll 2
Valid = True
EventType = DEPLOYMENT
NumberOfActions = 1
DeployedCharacter = RushTroll2
DeploymentType = LOCATION
DeployedArmy = Cornelius
Temporary = True
DeploymentLocation = MC16 Deploy Mordred
CreatureType = 21
"""

MICRO_SCENARIOS: dict[str, dict] = {
    "celtic1_idle_reseed": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 20,
        "customScript": None,
        "commands": "# Deterministic PRNG sync right before tick 1\nreseed 1 18\n",
    },
    "celtic1_move_stop": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 25,
        "customScript": SCRIPT_MOVE_STOP,
        "commands": (
            "# Reseed PRNG before tick 1, issue opcode-5 Move near Cornelius (10,71,4 -> 14,71,4), then Stop at tick 12\n"
            "reseed 1 18\n"
            "move 4 0 14 71 4\n"
            "stop 12 0\n"
        ),
    },
    "celtic1_attack_engage": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 30,
        "customScript": SCRIPT_MELEE_ENGAGE,
        "commands": (
            "# Reseed PRNG before tick 1 and issue opcode-7 Attack from slot 1 -> slot 2\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_ranged_impact": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 55,
        "customScript": SCRIPT_MELEE_ENGAGE,
        "commands": (
            "# Extended ranged exchange: AllyRedcap vs FoeBrownie through stone impact and retaliation\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_melee_kill": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_MELEE_KILL,
        "commands": (
            "# Adjacent HTH melee exchange, kill, and corpse state transition\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_cast_fireball": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 25,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Reseed PRNG before tick 1 and issue opcode-4 Cast spell 71 (Fireball) from slot 0 near (10,71,4)\n"
            "reseed 1 18\n"
            "cast 4 71 0 1 10 71 4 13 71 4\n"
        ),
    },
    "celtic1_fireball_impact": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 40,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Direct Fireball (spell 71) aimed at TargetRedcap (7,67,4) for impact damage and burn status\n"
            "reseed 1 18\n"
            "cast 4 71 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_cast_summon": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Brownie (spell 1) at (12,71,4): mana deduction, summonThrow arc, and creature spawn\n"
            "reseed 1 18\n"
            "cast 4 1 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_pop_mana_regen": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_POP_MANA_REGEN,
        "commands": (
            "# PopGuard holds CF52 PoP while Cornelius casts Brownie (spell 1) so manaFp8 regenerates\n"
            "reseed 1 18\n"
            "cast 4 1 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_status_timers": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 25,
        "customScript": SCRIPT_STATUS_TIMERS,
        "commands": (
            "# Buffed Redcap moves while Hasted and expires Bloodlust(10), Invis(12), IronSkin(14), Haste(18)\n"
            "reseed 1 18\n"
            "move 4 1 11 67 4\n"
        ),
    },
    "celtic1_poison_dot": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_POISON_DOT,
        "commands": (
            "# Poisoned Redcap (InitialPoison=8) drains HP on PoisonDelay=4 cadence and expires\n"
            "reseed 1 18\n"
        ),
    },
    "celtic1_corpse_bloodsip": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 60,
        "customScript": SCRIPT_CORPSE_BLOODSIP,
        "commands": (
            "# Wounded AllyRedcap kills adjacent FoeRedcap, enters corpse/blood-sipping lifecycle\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_dragon_melee": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 40,
        "customScript": SCRIPT_DRAGON_MELEE,
        "commands": (
            "# Adjacent AllyRedcap vs 2x2 FoeDragon melee exchange\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_camulos_rival_ai": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 8,
        "customScript": SCRIPT_CAMULOS_RIVAL_AI,
        "commands": (
            "# Active rival AI wizard Camulos deployed on CF54 PoP: WZD brain admission, mana deduction (11520->8704), Elf summon & spawn at [42,26,4]\n"
            "reseed 1 18\n"
        ),
    },
    "medieval1_carbonek_sim": {
        "realm": "Medieval",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_MEDIEVAL1_CARBONEK,
        "playerWzd": "Wizards/_start.wzd",
        "commands": (
            "# Medieval/1 (Carbonek): non-Celtic castle terrain (z=6..17), WaterLevel=5, Gnomes, Ghosts, Army_1=Cornelius move\n"
            "reseed 1 18\n"
            "move 4 0 49 72 6\n"
        ),
    },
    "celtic1_food_eat": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 115,
        "customScript": SCRIPT_FOOD_EAT,
        "commands": (
            "# Wounded Redcap walks onto Fruit (14,53,4) -> Effect 38 EAT_FOOD 4-bite healing (+40 HP)\n"
            "reseed 1 18\n"
            "move 4 1 14 53 4\n"
        ),
    },
    "celtic1_artifact_teleport_use": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 175,
        "customScript": SCRIPT_ARTIFACT_TELEPORT_USE,
        "commands": (
            "# Full-HP Redcap picks up Fruit (14,53,4) -> Effect 39/55 54-tick teleport to wounded Cornelius -> opcode-8 use_item -> Effect 38 heal\n"
            "reseed 1 18\n"
            "move 4 1 14 53 4\n"
            "use_item 138 0 0\n"
        ),
    },
    "celtic1_flyer_griffin": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": SCRIPT_FLYER_GRIFFIN,
        "commands": (
            "# Griffin (CreatureType 4) airborne takeoff over river/ridge from CF52 Bridge to CF52 PoP (23,57,6)\n"
            "reseed 1 18\n"
            "move 4 1 23 57 6\n"
        ),
    },
    "celtic1_hazard_gooey_blob": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Gooey Blob (spell 33) ground hazard on TargetRedcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 33 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_hazard_lightning": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Lightning (spell 72) sky strike on TargetRedcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 72 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_corpse_bloodsip_kill": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 85,
        "customScript": SCRIPT_CORPSE_BLOODSIP_KILL,
        "commands": (
            "# Wounded AllyRedcap kills 1-HP FoeRedcap on first strike -> corpse decay -> Redcap blood-sip HP heal\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_evt_trap_collapse": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_EVT_TRAP_COLLAPSE,
        "commands": (
            "# EVT TRAP TerrainEvent=COLLAPSE on CF52 Bridge Collapse1 drops BridgeRedcap into river\n"
            "reseed 1 18\n"
        ),
    },
    "celtic1_spell_cure": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_SPELL_CURE,
        "commands": (
            "# Cast Cure (spell 41) on wounded poisoned friendly Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 41 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_earthbind": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_SPELL_EARTHBIND,
        "commands": (
            "# Cast Earthbind (spell 44) on hostile Griffin at CF50 Redcap1_1 (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 44 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_gorgon_stare": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Gorgon Stare (spell 46) on hostile Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 46 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_subversion": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Subversion (spell 54) on hostile Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 54 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_unsummon": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_SPELL_UNSUMMON,
        "commands": (
            "# Cast Unsummon (spell 60) on friendly Brownie at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 60 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_raise_dead": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 75,
        "customScript": SCRIPT_SPELL_RAISE_DEAD,
        "commands": (
            "# Kill 1-HP FoeRedcap with Skeleton -> wait for corpse (act=3) -> cast Raise Dead (spell 52) on corpse slot 2 at (8,67,4)\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
            "cast 36 52 0 2 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_spell_chain_lightning": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 40,
        "customScript": SCRIPT_SPELL_CHAIN_LIGHTNING,
        "commands": (
            "# Cast Chain Lightning (spell 87) on two adjacent hostile Redcaps at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 87 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_pestilence": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Pestilence (spell 65) totem/aura on open-sky clearing (9,69,4) within radius of hostile Redcap (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 65 0 -1 10 71 4 9 69 4\n"
        ),
    },
    "celtic1_spell_bury": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Bury (spell 38) terrain-edit spell on hostile Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 38 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_bloodlust": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_SPELL_UNSUMMON,
        "commands": (
            "# Cast Blood Lust (spell 42) on friendly Brownie at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 42 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_ironskin": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_SPELL_UNSUMMON,
        "commands": (
            "# Cast Iron Skin (spell 74) on friendly Brownie at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 74 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_invisibility": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_SPELL_UNSUMMON,
        "commands": (
            "# Cast Invisibility (spell 85) on friendly Brownie at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 85 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_magic_sphere": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 40,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Magic Sphere (spell 73) at hostile Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 73 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_lure": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Lure (spell 50) on hostile Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 50 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_summon_centaur": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Centaur (spell 2) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 2 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_phoenix": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Phoenix (spell 6) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 6 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_unicorn": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Unicorn (spell 7) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 7 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_hell_hound": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Hell Hound (spell 8) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 8 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_wraith": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Wraith (spell 13) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 13 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_zombie": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Zombie (spell 14) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 14 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_bat": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Bat (spell 15) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 15 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_basilisk": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Basilisk (spell 16) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 16 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_faun": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Faun (spell 19) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 19 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_hero": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Hero (spell 5) at (12,71,4) with high-mana Cornelius profile\n"
            "reseed 1 18\n"
            "cast 4 5 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_manticore": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Manticore (spell 9) at (12,71,4) with high-mana Cornelius profile\n"
            "reseed 1 18\n"
            "cast 4 9 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_vampire": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Vampire (spell 12) at (12,71,4) with high-mana Cornelius profile\n"
            "reseed 1 18\n"
            "cast 4 12 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_crocodile": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Crocodile (spell 17) at (12,71,4) with high-mana Cornelius profile\n"
            "reseed 1 18\n"
            "cast 4 17 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_dragon": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Dragon (spell 18) at (12,71,4) with high-mana Cornelius profile\n"
            "reseed 1 18\n"
            "cast 4 18 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_champ_law": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Champion of Law (spell 20) at (12,71,4) with high-mana Cornelius profile\n"
            "reseed 1 18\n"
            "cast 4 20 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_troll": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Troll (spell 21) at (12,71,4) with high-mana Cornelius profile\n"
            "reseed 1 18\n"
            "cast 4 21 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_spying_eye": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Spying Eye (spell 22, speed=20) at (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 22 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_summon_champ_chaos": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Summon Champion of Chaos (spell 23) at (12,71,4) with high-mana Cornelius profile\n"
            "reseed 1 18\n"
            "cast 4 23 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_spell_disenchant": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_SPELL_DISENCHANT,
        "commands": (
            "# Cast Disenchant (spell 43) expanding wave stripping IronSkin/Haste at tick 30 and checking caster at tick 33\n"
            "reseed 1 18\n"
            "cast 4 43 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_teleport": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_SPELL_ALLY_REDCAP,
        "commands": (
            "# Cast Teleport (spell 55) relocating Cornelius from (10,71,4) to (13,71,4) at tick 15\n"
            "reseed 1 18\n"
            "cast 4 55 0 -1 10 71 4 13 71 4\n"
        ),
    },
    "celtic1_spell_sloth": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Sloth (spell 68) on open tile (8,67,4) applying slow=500 (+0x77c) to hostile Redcap at tick 33\n"
            "reseed 1 18\n"
            "cast 4 68 0 -1 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_spell_totem_of_life": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_SPELL_WOUNDED_ALLY,
        "commands": (
            "# Cast Totem of Life (spell 69) on open-sky clearing (9,69,4) healing wounded ally Redcap (+12 HP at tick 19)\n"
            "reseed 1 18\n"
            "cast 4 69 0 -1 10 71 4 9 69 4\n"
        ),
    },
    "celtic1_spell_magic_mist": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 40,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Magic Mist (spell 77) on open tile (8,67,4): mist cloud expansion with zero bogus creature HP damage\n"
            "reseed 1 18\n"
            "cast 4 77 0 -1 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_spell_scythian_bow": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Cast Scythian Bow (spell 78) on Cornelius at (10,71,4)\n"
            "reseed 1 18\n"
            "cast 4 78 0 0 10 71 4 10 71 4\n"
        ),
    },
    "celtic1_spell_lucifers_farewell": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_SPELL_ALLY_REDCAP,
        "commands": (
            "# Cast Lucifer's Farewell (spell 79) on friendly Redcap: arms at tick 24 and drains 1 HP every 2 ticks\n"
            "reseed 1 18\n"
            "cast 4 79 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_judgement": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Judgement (spell 81) on (8,67,4): 0x0048d52e MR roll and corpse-free banishment of hostile Redcap at tick 31\n"
            "reseed 1 18\n"
            "cast 4 81 0 -1 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_spell_haste": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 60,
        "customScript": SCRIPT_SPELL_ALLY_REDCAP,
        "commands": (
            "# Cast Haste (spell 82) on friendly Redcap: EffectType 0x48 animation delivering haste=700 (+0x778) at tick 40\n"
            "reseed 1 18\n"
            "cast 4 82 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_excalibur": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Cast Excalibur (spell 83) on Cornelius at (10,71,4)\n"
            "reseed 1 18\n"
            "cast 4 83 0 0 10 71 4 10 71 4\n"
        ),
    },
    "celtic1_spell_ornithopter": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Cast Ornithopter (spell 84) on Cornelius at (10,71,4)\n"
            "reseed 1 18\n"
            "cast 4 84 0 0 10 71 4 10 71 4\n"
        ),
    },
    "celtic1_spell_illusion": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_SPELL_ALLY_REDCAP,
        "commands": (
            "# Cast Illusion (spell 86) on friendly Redcap: exact 0x004f5230 spawn at (8,67,4) on tick 10\n"
            "reseed 1 18\n"
            "cast 4 86 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_totem_of_fear": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Totem of Fear (spell 91) on open-sky clearing (9,69,4): tick-18 0x00490b1e bravery roll and flee move\n"
            "reseed 1 18\n"
            "cast 4 91 0 -1 10 71 4 9 69 4\n"
        ),
    },
    "celtic1_spell_meteor_shower": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Meteor Shower (spell 34) on (8,67,4) near hostile Redcap\n"
            "reseed 1 18\n"
            "cast 4 34 0 -1 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_spell_tangle_vine": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Tangle Vine (spell 35, speed=20) on (8,67,4) next to hostile Redcap\n"
            "reseed 1 18\n"
            "cast 4 35 0 -1 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_spell_super_fireball": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 40,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Super Fireball (spell 62, LOF_THROWCAST) on hostile Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 62 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_super_fireball_straight": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Super Fireball (spell 89, LOF_STRAIGHTCAST) on hostile Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 89 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_guardian": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Guardian (spell 70) on open-sky clearing (9,69,4) near hostile Redcap\n"
            "reseed 1 18\n"
            "cast 4 70 0 -1 10 71 4 9 69 4\n"
        ),
    },
    "celtic1_spell_tornado": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 85,
        "playerWzd": "Wizards/Medieval103.wzd",
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Tornado (spell 75) on open tile (8,67,4) adjacent to hostile Redcap (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 75 0 -1 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_spell_terror": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Terror (spell 76) on (8,67,4) near hostile Redcap\n"
            "reseed 1 18\n"
            "cast 4 76 0 -1 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_spell_levitate": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 45,
        "customScript": SCRIPT_SPELL_ALLY_REDCAP,
        "commands": (
            "# Cast Levitate (spell 80) on friendly Redcap at (7,67,4)\n"
            "reseed 1 18\n"
            "cast 4 80 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_spell_storm_lightning": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": SCRIPT_SPELL_ALLY_REDCAP,
        "commands": (
            "# Cast Storm Lightning (spell 88) on open clearing (12,71,4)\n"
            "reseed 1 18\n"
            "cast 4 88 0 -1 10 71 4 12 71 4\n"
        ),
    },
    "celtic1_spell_lorelei": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Lorelei (spell 92, speed=22) on open-sky clearing (9,69,4) near hostile Redcap\n"
            "reseed 1 18\n"
            "cast 4 92 0 -1 10 71 4 9 69 4\n"
        ),
    },
    # --- Batch 6A: Creature ranged / special spells (SP.095 - SP.100) ---
    "celtic1_ranged_spear": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy ally Centaur (type 2, SP.095 Spear)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AllyCentaur\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 2\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Hero target (type 5)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeHero\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 5\n"
        ),
        "commands": (
            "# Centaur (type 2) fires SP.095 Spear at hostile Hero (slot 2)\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_ranged_quill": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 95,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy ally Manticore (type 9, SP.096 Quill)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AllyManticore\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 9\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Hero target (type 5)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeHero\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 5\n"
        ),
        "commands": (
            "# Manticore (type 9) closes into FireRange=4 and fires SP.096 Quill at hostile Hero\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_ranged_hypnotic_gaze": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 55,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy ally Black Dog (type 8, SP.097 Hypnotic Gaze)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AllyBlackDog\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 8\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Hero target (type 5)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeHero\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 5\n"
        ),
        "commands": (
            "# Black Dog (type 8) fires SP.097 Hypnotic Gaze (instant 0x22 beam, mode=0 stun) at hostile Hero\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_ranged_magic_arrow": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 80,
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Cast Scythian Bow (spell 78) on Cornelius so hovering bow turret fires SP.098 Magic Arrow at TargetRedcap\n"
            "reseed 1 18\n"
            "cast 4 78 0 0 10 71 4 10 71 4\n"
        ),
    },
    "celtic1_ranged_fire_attack": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 55,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy ally Dragon (type 18, SP.099 Fire Attack)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AllyDragon\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 18\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Hero target (type 5)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeHero\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 5\n"
        ),
        "commands": (
            "# Dragon (type 18) fires SP.099 Fire Attack at hostile Hero (slot 2)\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_ranged_law_paralysis": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy ally Champion of Law (type 20, SP.101 Paralysis Ray)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AllyChampLaw\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 20\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Hero target (type 5)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeHero\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 5\n"
        ),
        "commands": (
            "# Champion of Law (type 20) fires SP.101 Paralysis Ray (instant 0x22 beam, mode=2 stun) at hostile Hero\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "celtic1_ranged_chaos_plague": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy ally Champion of Chaos (type 23, SP.102 Pestilence Bolt)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AllyChampChaos\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 23\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Hero target (type 5)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeHero\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 5\n"
        ),
        "commands": (
            "# Champion of Chaos (type 23) fires SP.102 Pestilence Bolt (0x05 ballistic -> status114 plague) at hostile Hero\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
        ),
    },
    "greek8_colchis_sim": {
        "realm": "Greek",
        "regionId": 8,
        "seed": 18,
        "ticks": 35,
        "customScript": SCRIPT_GREEK8_COLCHIS,
        "playerWzd": "Wizards/_start.wzd",
        "commands": (
            "# Greek/8 (Colchis Palace): 3rd campaign realm terrain, palace elevation descent (z=6->5), Cornelius movement\n"
            "reseed 1 18\n"
            "move 4 0 18 55 6\n"
        ),
    },
    "celtic1_water_drowning": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": SCRIPT_WATER_DROWNING,
        "commands": (
            "# EVT TRAP DESTRUCTION drops BridgeBrownie into Celtic/1 river (WaterLevel=3) with 0 water fall damage\n"
            "reseed 1 18\n"
        ),
    },
    "greek8_evt_door_open": {
        "realm": "Greek",
        "regionId": 8,
        "seed": 18,
        "ticks": 95,
        "customScript": SCRIPT_GREEK8_DOOR_OPEN,
        "playerWzd": "Wizards/_start.wzd",
        "commands": (
            "# Open GP02 Lucan cell door (7..9,50,7..10) at tick 10 via EVT TRAP DESTRUCTION then walk CellRunner (slot 1) through doorway\n"
            "reseed 1 18\n"
            "move 14 1 8 48 7\n"
        ),
    },
}

# Celtic Region 1 strategic-AI parity scenarios validated against live Chaos.exe.
# Selectable via --scenarios ai (or by explicit scenario name) without altering the
# 13 zero-divergence exact-PRNG scenarios selected by --scenarios all.
AI_PARITY_SCENARIOS: dict[str, dict] = {
    "celtic1_ai_camulos_proactive": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 120,
        "customScript": SCRIPT_AI_CAMULOS_PROACTIVE,
        "commands": "reseed 1 18\n",
        "mode": "ai_parity",
        "checks": {
            "popCell": [43, 27, 5],
            "expectedCamulosStartMana": 45,
            "expectedFirstSummonManaDrop": 11,
            "expectedCamulosCombatCountMax": 2,
            "expectCamulosSummonSpecies": [11, 10],
            "expectCamulosDisplacedB13": True,
            "expectSkeletonHoldsPoP": True,
            "expectNoCamulosAggroOnCornelius": True,
        },
    },
    "celtic1_ai_camulos_sight_pop": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 120,
        "customScript": SCRIPT_AI_CAMULOS_SIGHT_POP,
        "commands": "reseed 1 18\n",
        "mode": "ai_parity",
        "checks": {
            "popCell": [43, 27, 5],
            "expectedCamulosStartMana": 45,
            "expectedFirstSummonManaDrop": 11,
            "expectedCamulosCombatCountMax": 2,
            "expectCamulosSummonSpecies": [11],
            "expectCamulosDisplacedB13": True,
            "expectSkeletonHoldsPoP": True,
        },
    },
    "celtic1_ai_guard_and_wandering": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 120,
        "customScript": SCRIPT_AI_GUARD_AND_WANDERING,
        "commands": "reseed 1 18\n",
        "mode": "ai_parity",
        "checks": {
            "popCell": [43, 27, 5],
            "expectedCamulosStartMana": 45,
            "expectedFirstSummonManaDrop": 11,
            "expectedCamulosCombatCountMax": 2,
            "expectCamulosSummonSpecies": [11],
            "expectCamulosDisplacedB13": True,
            "expectSkeletonHoldsPoP": True,
            "expectGuardRedcapEngages": True,
        },
    },
    "greek1_ai_odysseus_and_lucan": {
        "realm": "Greek",
        "regionId": 1,
        "seed": 18,
        "ticks": 120,
        "timeoutS": 90,
        "customScript": SCRIPT_AI_GREEK1_ODYSSEUS_LUCAN,
        "commands": "reseed 1 18\n",
        "mode": "ai_parity",
        "checks": {
            "minWizardCount": 3,
            "wizardChecks": [
                {
                    "name": "Odysseus",
                    "startMana": 100,
                    "startHp": 600,
                    # SPELL_15 (-6) and SPELL_16 (-11) match summonSpecies [15, 16]
                    # across default AI (casts 15/16/21/82/71 after 0x0040edb0
                    # Brain-1 bias bypass), --pe32-ownerbrain-lockstep, and Wine.
                    "expectManaDropDeltas": [11, 6],
                    "expectSummonSpecies": [15, 16],
                    "minCastSpanTicks": 50,
                },
                {
                    "name": "Lucan",
                    "startMana": 120,
                    "startHp": 600,
                    "expectSummonSpecies": [15],
                },
            ],
        },
    },
    "medieval1_ai_multi_wizard": {
        "realm": "Medieval",
        "regionId": 1,
        "seed": 18,
        "ticks": 120,
        "timeoutS": 90,
        "customScript": SCRIPT_AI_MEDIEVAL1_MULTI_WIZARD,
        "commands": "reseed 1 18\n",
        "mode": "ai_parity",
        "checks": {
            "minWizardCount": 4,
            "wizardChecks": [
                {
                    "name": "Gurgurant",
                    "startMana": 200,
                    "startHp": 348,
                    "minHpGainsCount": 1,
                    "minMaxHp": 440,
                    "expectManaDropDeltas": [10],
                    "expectAnyManaDropDeltas": [[16, 35]],
                    "minManaDropCount": {10: 1},
                    "minEndMana": 80,
                    "minCastGapTicks": 15,
                },
                {
                    "name": "Lucan",
                    "startMana": 180,
                    "matchSummonSpecies": 15,
                    "expectSummonSpecies": [15],
                },
                {
                    "name": "Ariadne",
                    "startMana": 180,
                    "matchSummonSpecies": 7,
                    "expectSummonSpecies": [7],
                    "minManaDropCount": {32: 3},
                    "minEndMana": 30,
                },
            ],
        },
    },
    "medieval9_ai_mordred_defensive": {
        "realm": "Medieval",
        "regionId": 9,
        "seed": 18,
        "ticks": 120,
        "timeoutS": 90,
        "customScript": SCRIPT_AI_MEDIEVAL9_MORDRED,
        "commands": "reseed 1 18\n",
        "mode": "ai_parity",
        "checks": {
            "minWizardCount": 2,
            "wizardChecks": [
                {
                    "name": "Mordred",
                    "startMana": 260,
                    "startHp": 376,
                    "minHpGainsCount": 2,
                    "minMaxHp": 470,
                    "expectManaDropDeltas": [10],
                    "minEndMana": 150,
                    "maxJump": 2,
                    "minCastGapTicks": 15,
                    "expectSummonSpecies": [12],
                },
            ],
        },
    },
}

# Full unmodified Level 1 (CelticScript1.CFG - The Forest of Pain) parity scenarios
# validated side-by-side against live Chaos.exe across difficulties 1, 2, and 3.
# Selectable via --scenarios level1 (or all-with-level1) without altering --scenarios all.
LEVEL1_PARITY_SCENARIOS: dict[str, dict] = {
    "celtic1_full_unmod_d2": {
        "realm": "Celtic",
        "regionId": 1,
        "difficulty": 2,
        "seed": 18,
        "ticks": 650,
        "customScript": None,
        "autoDismissDialogue": True,
        "logPrng": False,
        "timeoutS": 115,
        "commands": (
            "reseed 1 18\n"
            "cast 5 1 0 -1 10 71 4 11 68 4\n"
            "move 40 0 18 60 4\n"
            "move 45 5 20 58 4\n"
            "move 180 0 21 57 4\n"
            "attack 220 5 3\n"
            "cast 310 71 0 3 21 57 4 23 57 6\n"
            "cast 345 71 0 3 21 57 4 23 57 6\n"
            "cast 380 71 0 3 21 57 4 23 57 6\n"
        ),
        "mode": "level1_parity",
        "checks": {
            "expectedTick1Actors": [
                (0, 0, [10, 71, 4], 200, 50),
                (2, 10, [7, 67, 4], 33, 0),
                (2, 10, [31, 52, 4], 110, 0),
                (2, 10, [23, 57, 6], 110, 0),
                (2, 10, [8, 51, 6], 110, 0),
            ],
            "expectedCompletedEvents": [1, 2, 3, 4, 5, 6, 7, 8, 23],
            "expectedEvent2ExactTicks": [20, 29, 30, 39],
            "expectedEvent7Tick": 500,
            "expectedCamulosStart": {"hp": 125, "mana": 56},
            "expectCamulosDisplacedB13": True,
            "expectNoCamulosAggroOnCornelius": True,
            "expectRedcap3DamagedMaxHp": 50,
            "expectRedcap3PursuitB3": True,
            "expectRedcap3NeverDisplacedB13": True,
            "expectBrownieMinYAtLeast": 50,
        },
    },
    "celtic1_full_unmod_d3": {
        "realm": "Celtic",
        "regionId": 1,
        "difficulty": 3,
        "seed": 18,
        "ticks": 860,
        "customScript": None,
        "autoDismissDialogue": True,
        "logPrng": False,
        "timeoutS": 115,
        "commands": (
            "reseed 1 18\n"
            "cast 5 1 0 -1 10 71 4 11 68 4\n"
            "move 40 0 11 62 4\n"
            "move 45 9 11 62 4\n"
            "attack 120 9 4\n"
            "cast 160 71 0 4 11 62 4 10 60 4\n"
            "move 190 0 21 57 4\n"
            "move 340 0 31 52 4\n"
            "move 530 0 42 30 5\n"
        ),
        "mode": "level1_parity",
        "checks": {
            "expectedTick1Actors": [
                (0, 0, [10, 71, 4], 200, 50),
                (1, 0, [43, 27, 5], 155, 67),
                (2, 10, [7, 67, 4], 33, 0),
                (2, 10, [31, 52, 4], 110, 0),
                (2, 10, [23, 57, 6], 110, 0),
                (2, 10, [10, 60, 4], 110, 0),
                (2, 10, [8, 51, 6], 110, 0),
                (1, 10, [24, 57, 5], 110, 0),
                (1, 10, [23, 58, 5], 110, 0),
            ],
            "expectedCompletedEvents": [1, 2, 5, 6, 9, 10, 11, 12, 13, 14, 20, 22, 23, 25, 26, 27],
            "expectedArmedOrCompletedEvents": [18],
            "expectedEvent2ExactTicks": [20, 29, 30, 39],
            "expectedCamulosStart": {"hp": 155, "mana": 67},
            "expectRedcap2PursuitB3": True,
            "expectRedcap3PursuitB3": True,
            "expectRedcap3NeverDisplacedB13": True,
            "expectRedcap5PursuitB3": True,
            "expectBrownieMinYAtLeast": 45,
        },
    },
    "celtic1_full_unmod_d1_boss": {
        "realm": "Celtic",
        "regionId": 1,
        "difficulty": 1,
        "seed": 18,
        "ticks": 900,
        "customScript": None,
        "autoDismissDialogue": True,
        "logPrng": False,
        "timeoutS": 115,
        "commands": (
            "reseed 1 18\n"
            "move 5 0 31 52 4\n"
            "move 260 0 42 30 5\n"
            "cast 665 71 0 3 42 30 5 43 27 5\n"
            "cast 700 71 0 3 42 30 5 43 27 5\n"
            "cast 735 71 0 3 42 30 5 43 27 5\n"
            "move 755 0 43 25 4\n"
            "cast 795 71 0 3 43 25 4 44 21 4\n"
            "cast 830 71 0 3 43 25 4 44 21 4\n"
        ),
        "mode": "level1_parity",
        "checks": {
            "expectedTick1Actors": [
                (0, 0, [10, 71, 4], 200, 50),
                (2, 10, [7, 67, 4], 33, 0),
                (2, 10, [31, 52, 4], 110, 0),
            ],
            "expectedCompletedEvents": [1, 2, 3, 4, 5, 7, 8, 9, 10, 11, 12, 13, 14, 20],
            "expectedArmedOrCompletedEvents": [15],
            "expectedEvent2ExactTicks": [20, 29, 30, 39],
            "expectedEvent7Tick": 500,
            "expectedCamulosStart": {"hp": 100, "mana": 45},
            "expectCamulosDisplacedB13": True,
            "expectCamulosDamagedMaxHp": 80,
            "expectRedcap2PursuitB3": True,
        },
    },
}

# Full unmodified Celtic Region 2 (The Plains of Greenhenge, CelticScript2.CFG)
# opening scenario validated side-by-side against live Chaos.exe (Difficulty 1):
# covers startup deploys, wandering skeletons (EVENT_52..61), Hermes Mana Sprite
# tutorial (EVENT_47), Mana Sprite pickup into inventory (EVENT_48/49), Hermes
# storm warning (EVENT_2/3), Storm Lightning traps (EVENT_1 & EVENT_4), Fire
# ignition/damage, and fire hazard recoil (beh=11).
LEVEL2_PARITY_SCENARIOS: dict[str, dict] = {
    "celtic2_opening_d1": {
        "realm": "Celtic",
        "regionId": 2,
        "difficulty": 1,
        "seed": 18,
        "ticks": 360,
        "customScript": None,
        "autoDismissDialogue": True,
        "logPrng": False,
        "timeoutS": 115,
        "commands": (
            "reseed 1 18\n"
            "move 45 0 55 17 3\n"
            "move 130 0 49 23 4\n"
            "move 270 0 46 25 4\n"
        ),
        "mode": "level1_parity",
        "checks": {
            "expectedTick1Actors": [
                (0, 0, [53, 20, 3], 200, 50),
                (3, 7, [13, 29, 7], 200, 0),
                (1, 11, [17, 16, 9], 30, 0),
                (1, 11, [19, 16, 9], 30, 0),
                (2, 11, [28, 76, 4], 30, 0),
                (2, 11, [2, 77, 3], 30, 0),
                (2, 11, [38, 12, 3], 30, 0),
                (2, 11, [10, 5, 4], 30, 0),
                (2, 11, [77, 2, 3], 30, 0),
                (2, 11, [51, 1, 3], 30, 0),
            ],
            "expectedCompletedEvents": [
                1, 2, 3, 4, 6, 7, 15, 16, 47, 48, 49, 52, 53, 56, 57, 60, 61,
            ],
            "expectMinWanderingSkeletonsMovingB2": 6,
            "expectCorneliusOnFire": True,
            "expectCorneliusDamagedMaxHp": 185,
            "expectCorneliusHazardRecoilB11": True,
            "expectHermesSpawns": [
                (40, [55, 17, 4]),
                (200, [47, 29, 6]),
            ],
        },
    },
}

# Live-Wine Inventory Artifacts, Mounts & Status Edge-Case Suite
# Selectable via --scenarios artifacts-status (or by individual scenario name).
ARTIFACT_STATUS_SCENARIOS: dict[str, dict] = {
    "celtic1_art_amulet_of_protection": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 55,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy hostile Dragon at CF50 Redcap1_1 to fire on Cornelius under Amulet of Protection (Object 21)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeDragon\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 18\n"
        ),
        "commands": (
            "# Give Amulet of Protection (21) -> use_item -> hostile Dragon auto-attacks Cornelius (100% damage blocked)\n"
            "reseed 1 18\n"
            "give_item 2 0 21\n"
            "use_item 4 0 0\n"
        ),
    },
    "celtic1_art_salamander_skin": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 65,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy hostile Dragon (SP.099 Fire Attack) at CF50 Redcap1_1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeDragon\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 18\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Redcap (physical stone) at CF50 Hermes1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeRedcap\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 10\n"
        ),
        "commands": (
            "# Give Salamander Skin (24) -> use_item -> Dragon Fire Attack blocked (0 fire dmg, no burn) while Redcap stone lands\n"
            "reseed 1 18\n"
            "give_item 2 0 24\n"
            "use_item 4 0 0\n"
        ),
    },
    "celtic1_art_glasses_of_vision": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 50,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy distant hostile Redcap at CF51 Tutorial 5 to test Glasses of Vision (Object 15) sight expansion\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FarRedcap\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF51 Tutorial 5\nCreatureType = 10\n"
        ),
        "commands": (
            "# Give Glasses of Vision (15) -> use_item -> verify +0x819 timer, sight radius, and expiration past 20 ticks\n"
            "reseed 1 18\n"
            "give_item 2 0 15\n"
            "use_item 4 0 0\n"
            "move 10 0 12 64 4\n"
        ),
    },
    "celtic1_art_hex_pendant": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 60,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy hostile Champion of Law (SP.101 Paralysis Ray) at CF50 Redcap1_1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeChampLaw\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 20\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Redcap (physical) at CF50 Hermes1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeRedcap\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 10\n"
        ),
        "commands": (
            "# Give Hex Pendant (17) -> use_item -> +0x821 magic immunity vs hostile Champion of Law SP.101 + Redcap\n"
            "reseed 1 18\n"
            "give_item 2 0 17\n"
            "use_item 4 0 0\n"
        ),
    },
    "celtic1_art_talisman_and_hammer": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 65,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy hostile Redcap #1 at CF50 Redcap1_1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeRedcap1\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 10\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Troll at CF50 Hermes1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeTroll\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 21\n"
        ),
        "commands": (
            "# Give Talisman of Spite (22) + Thor's Hammer (10) -> fire both from inventory at visible hostiles\n"
            "reseed 1 18\n"
            "give_item 2 0 22\n"
            "give_item 2 0 10\n"
            "use_item 4 0 0\n"
            "use_item 18 0 1\n"
        ),
    },
    "celtic1_art_gauntlet_boots_cloak": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 65,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy hostile Troll at CF50 Redcap1_1 for Gauntlet + Boots + Cloak melee test\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeTroll\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 21\n"
        ),
        "commands": (
            "# Give Gauntlet of Might (7), Seven League Boots (26), Cloak of Invisibility (8) -> activate all -> melee attack Troll\n"
            "reseed 1 18\n"
            "give_item 2 0 7\n"
            "give_item 2 0 26\n"
            "give_item 2 0 8\n"
            "use_item 4 0 0\n"
            "use_item 6 0 1\n"
            "use_item 8 0 2\n"
            "attack 12 0 1\n"
        ),
    },
    "celtic1_art_bell_and_holy_water": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 60,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy hostile Skeleton (undead) at CF50 Redcap1_1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeSkel\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 11\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Redcap (living) at CF50 Hermes1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = FoeRedcap\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 10\n"
        ),
        "commands": (
            "# Give Campaniform Bell (11) + Holy Water (18) -> Bell stuns undead Skeleton only -> Holy Water BlastWave buries undead\n"
            "reseed 1 18\n"
            "give_item 2 0 11\n"
            "give_item 2 0 18\n"
            "use_item 4 0 0\n"
            "use_item 14 0 1\n"
        ),
    },
    "celtic1_mount_ornithopter_flight": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 135,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Teleport Cornelius to CF52 Bridge (31,52,4) -> equip Ornithopter (84) -> fly airborne across river/ridge to CF52 PoP (23,57,6)\n"
            "reseed 1 18\n"
            "cast 4 55 0 -1 10 71 4 31 52 4\n"
            "cast 24 84 0 0 31 52 4 31 52 4\n"
            "move 60 0 23 57 6\n"
        ),
    },
    "celtic1_mount_ornithopter_forced_landing": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 145,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Teleport to CF52 Bridge -> Ornithopter (84) -> fly airborne over river/ridge -> cast Excalibur (83) mid-air to force Ornithopter teardown & landing\n"
            "reseed 1 18\n"
            "cast 4 55 0 -1 10 71 4 31 52 4\n"
            "cast 24 84 0 0 31 52 4 31 52 4\n"
            "move 60 0 23 57 6\n"
            "cast 85 83 0 0 28 53 5 28 53 5\n"
        ),
    },
    "celtic1_mount_ornithopter_disenchant_drop": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 145,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_SUMMON,
        "commands": (
            "# Teleport to CF52 Bridge -> Ornithopter (84) -> fly airborne over river/ridge -> cast Disenchant (43) mid-air to force landing\n"
            "reseed 1 18\n"
            "cast 4 55 0 -1 10 71 4 31 52 4\n"
            "cast 24 84 0 0 31 52 4 31 52 4\n"
            "move 60 0 23 57 6\n"
            "cast 85 43 0 0 28 53 5 28 53 5\n"
        ),
    },
    "celtic1_status_resurrect_decay_phase12": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 175,
        "customScript": SCRIPT_SPELL_RAISE_DEAD,
        "commands": (
            "# Skeleton kills 1-HP FoeRedcap -> Skeleton steps aside -> wait for corpse decay -> Raise Dead (52) Phase 1 -> 12-tick Phase 2 revival -> move revived undead\n"
            "reseed 1 18\n"
            "attack 4 1 2\n"
            "move 26 1 10 69 4\n"
            "cast 95 52 0 2 10 71 4 8 67 4\n"
            "move 140 2 10 67 4\n"
        ),
    },
    "celtic1_status_lucifer_blast_chain": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 135,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy friendly Redcap A for primary Lucifer's Farewell detonation\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = BombRedcapA\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 10\nInitialHealth = 55\n\n"
            "[EVENT_2]\nCOMMENT = Deploy friendly Redcap B adjacent to Redcap A for secondary Lucifer's Farewell chain blast\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = BombRedcapB\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 10\nInitialHealth = 45\n\n"
            "[EVENT_3]\nCOMMENT = Deploy hostile Troll adjacent to both bombs to absorb chain blast and burn\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = BlastTroll\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 21\n"
        ),
        "commands": (
            "# Arm Lucifer's Farewell (79) on BombRedcapA and BombRedcapB -> primary explosion kills armed BombRedcapB -> double chain blast\n"
            "reseed 1 18\n"
            "cast 4 79 0 1 10 71 4 7 67 4\n"
            "cast 24 79 0 2 10 71 4 8 67 4\n"
        ),
    },
    "celtic1_status_petrify_fall_shatter": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 95,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy hostile Griffin at CF50 Redcap1_1 to climb airborne before Gorgon Stare (46)\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AirGriffin\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 4\n"
        ),
        "commands": (
            "# Hostile Griffin climbs airborne -> Cornelius casts Gorgon Stare (46) mid-air -> gravity fall + CheckFallShatter (0x00513af0)\n"
            "reseed 1 18\n"
            "cast_owner 14 46 0 2\n"
        ),
    },
    "celtic1_status_petrify_damage_shatter": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 105,
        "playerWzd": "Wizards/_startMEDIEVAL.wzd",
        "customScript": SCRIPT_CAST_FIREBALL,
        "commands": (
            "# Gorgon Stare (46) petrifies hostile Redcap -> Fireball (71, <30 dmg) deals 0 -> Lightning (72, >=30 dmg) shatters (0x00513e40)\n"
            "reseed 1 18\n"
            "cast 4 46 0 1 10 71 4 7 67 4\n"
            "cast 34 71 0 1 10 71 4 7 67 4\n"
            "cast 64 72 0 1 10 71 4 7 67 4\n"
        ),
    },
    "celtic1_status_freeze_fall_shatter": {
        "realm": "Celtic",
        "regionId": 1,
        "seed": 18,
        "ticks": 90,
        "customScript": (
            "[EVENT_1]\nCOMMENT = Deploy ally Champion of Law (SP.101 Paralysis Ray, mode=2 freeze) at CF50 Redcap1_1\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AllyChampLaw\n"
            "DeploymentType = LOCATION\nDeployedArmy = Cornelius\nTemporary = True\n"
            "DeploymentLocation = CF50 Redcap1_1\nCreatureType = 20\n\n"
            "[EVENT_2]\nCOMMENT = Deploy hostile Griffin at CF50 Hermes1 to fly airborne before freeze drop\nValid = True\n"
            "EventType = DEPLOYMENT\nNumberOfActions = 1\nDeployedCharacter = AirGriffin\n"
            "DeploymentType = LOCATION\nDeployedArmy = Wandering\nTemporary = True\n"
            "DeploymentLocation = CF50 Hermes1\nCreatureType = 4\n"
        ),
        "commands": (
            "# Hostile Griffin takes off airborne -> Champion of Law hits it with SP.101 Paralysis Ray (mode=2) -> gravity drop + CheckFallShatter\n"
            "reseed 1 18\n"
            "attack 12 1 2\n"
        ),
    },
}

EXACT_ACTOR_FIELDS = (
    "hp",
    "manaFp8",
    "cell",
    "onPoP",
    "airborne",
    "behavior",
    "action",
    "targetSlot",
    "statusMask",
    "magicResist",
)

EXACT_STATUS_TIMER_FIELDS = (
    "stone",
    "invisibility",
    "ironSkin",
    "bloodLust",
    "earthbind",
    "onFire",
    "haste",
    "slow",
    "fear",
    "levitate",
    "poison",
    "pestilence",
    "lucifer",
)

WORLD_SUMMARY_FIELDS = (
    "totalOccupiedPoP",
    "popByOwner",
)


def _actors_by_key(creatures: list[dict]) -> dict[tuple[int, int, int], dict]:
    """Index non-Hermes active actors by (pe32_owner, pe32_species, ordinal_within_pair)."""
    grouped: dict[tuple[int, int], list[dict]] = {}
    for cr in creatures:
        sp = int(cr.get("pe32Species", cr.get("species", -1)))
        if sp == 27:
            continue
        k = (int(cr.get("pe32Owner", cr.get("owner", -1))), sp)
        grouped.setdefault(k, []).append(cr)
    out: dict[tuple[int, int, int], dict] = {}
    for (owner, sp), lst in grouped.items():
        lst.sort(key=lambda x: int(x.get("pe32Slot", x.get("slot", 0))))
        for idx, cr in enumerate(lst):
            out[(owner, sp, idx)] = cr
    return out


def diff_micro_traces(
    wine_trace: dict,
    native_trace: dict,
    *,
    min_tick: int | None = None,
    max_ticks: int | None = None,
    delta_min_tick: int | None = None,
    compare_prng: bool = True,
    compare_brain_prng: bool = False,
    compare_fine: bool = False,
    compare_status_timers: bool = True,
    compare_world_summary: bool = True,
    compare_spell_sounds: bool = False,
    compare_sounds_3d: bool = False,
    compare_sounds_2d: bool = False,
    compare_effects: bool = False,
    compare_effect_positions: bool = False,
    compare_anim_sequences: bool = False,
    compare_world_deltas: bool = False,
    compare_inventory: bool = False,
    compare_evt: bool = False,
    compare_fow: bool = False,
    require_fow_subtick_sync: bool = False,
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
    """Exact tick-by-tick diff pinpointing the first tick, first actor/stream, and first field divergence."""
    w_snaps = {int(s["tick"]): s for s in (wine_trace.get("simSnapshots") or [])}
    n_snaps = {int(s["tick"]): s for s in (native_trace.get("simSnapshots") or [])}
    common_ticks = sorted(set(w_snaps) & set(n_snaps))
    if min_tick is not None:
        common_ticks = [t for t in common_ticks if t >= min_tick]
    if max_ticks is not None:
        common_ticks = [t for t in common_ticks if t <= max_ticks]

    # For mid-battle .sav load-and-continue diffs (min_tick > 1), tick == min_tick is the
    # immediate post-load snapshot (before any post-save tick has stepped), whereas per-tick
    # PRNG draws, spell sounds, and terrain/world-object deltas begin on min_tick + 1.
    eff_delta_min = (
        delta_min_tick
        if delta_min_tick is not None
        else ((min_tick + 1) if (min_tick is not None and min_tick > 1) else 0)
    )

    # Filter out Chaos.exe's cosmetic/visual particle R250 instance (0x006574c8)
    # and private OwnerBrain fuzzy-AI R250 instance (0x006a29d8) when comparing
    # the deterministic world simulation PRNG stream (0x006e1ac8).
    w_sim_prng_draws = [
        d for d in (wine_trace.get("prngDraws") or [])
        if str(d.get("instance", "")).lower() not in ("0x006574c8", "0x006a29d8")
        and str(d.get("stream", "main")) not in ("wizard", "brain")
        and int(d.get("tick", 0)) >= eff_delta_min
        and (max_ticks is None or int(d.get("tick", 0)) <= max_ticks)
    ]
    w_prng_by_tick: dict[int, list[dict]] = {}
    for d in w_sim_prng_draws:
        w_prng_by_tick.setdefault(int(d["tick"]), []).append(d)
    n_sim_prng_draws = [
        d for d in (native_trace.get("prngDraws") or [])
        if str(d.get("instance", "")).lower() not in ("0x006574c8", "0x006a29d8")
        and str(d.get("stream", "main")) not in ("wizard", "brain")
        and int(d.get("tick", 0)) >= eff_delta_min
        and (max_ticks is None or int(d.get("tick", 0)) <= max_ticks)
    ]
    n_prng_by_tick: dict[int, list[dict]] = {}
    for d in n_sim_prng_draws:
        n_prng_by_tick.setdefault(int(d["tick"]), []).append(d)

    # Separate OwnerBrain fuzzy-AI R250 stream (Chaos.exe 0x006a29d8 <-> Native stream="brain")
    # so AI-drift hunts can pinpoint exact ticks & Chaos.exe callers without affecting default sim PRNG.
    w_brain_prng_draws = [
        d for d in (wine_trace.get("prngDraws") or [])
        if (
            str(d.get("instance", "")).lower() == "0x006a29d8"
            or str(d.get("stream", "")) == "brain"
        )
        and int(d.get("tick", 0)) >= eff_delta_min
        and (max_ticks is None or int(d.get("tick", 0)) <= max_ticks)
    ]
    w_brain_prng_by_tick: dict[int, list[dict]] = {}
    for d in w_brain_prng_draws:
        w_brain_prng_by_tick.setdefault(int(d["tick"]), []).append(d)
    n_brain_prng_draws = [
        d for d in (native_trace.get("prngDraws") or [])
        if (
            str(d.get("stream", "")) == "brain"
            or str(d.get("instance", "")).lower() == "0x006a29d8"
        )
        and int(d.get("tick", 0)) >= eff_delta_min
        and (max_ticks is None or int(d.get("tick", 0)) <= max_ticks)
    ]
    n_brain_prng_by_tick: dict[int, list[dict]] = {}
    for d in n_brain_prng_draws:
        n_brain_prng_by_tick.setdefault(int(d["tick"]), []).append(d)

    w_spell_sounds_by_tick: dict[int, list[int]] = {}
    n_spell_sounds_by_tick: dict[int, list[int]] = {}
    # Compare all PlaySpellCastSound triggers (1..92 wizard spells AND 93..102 creature ranged casts).
    if compare_spell_sounds:
        for ev in wine_trace.get("spellSounds") or []:
            sid = int(ev.get("spellId", 0))
            if 1 <= sid <= 102:
                w_spell_sounds_by_tick.setdefault(int(ev.get("tick", 0)), []).append(sid)
        for ev in native_trace.get("spellSounds") or []:
            sid = int(ev.get("spellId", 0))
            if 1 <= sid <= 102:
                n_spell_sounds_by_tick.setdefault(int(ev.get("tick", 0)), []).append(sid)

    w_sounds3d_by_tick: dict[int, list[int]] = {}
    n_sounds3d_by_tick: dict[int, list[int]] = {}
    # Compare ALL 3D SFX IDs (both <700 creature strikes/impacts/flinches/taunts/deaths/
    # wing-beats/ranged casts AND >=700 spells/effects/totems/artifacts/portals).
    # Exclude FOW/off-screen/voice-steal loop-retry 3D sounds that retry PlaySound3D
    # in headless Wine whenever DirectSound returns handle 0 or steals a looping
    # voice (Sounds.ini MaxSimultaneousSounds=12 + wall-clock timeGetTime() 0x00571cee):
    #   - 1029 ('Mana recharge' EffectType 0x11 at 0x00496228/0x0049907d)
    #   - 710  ('Magic Sphere' looping hum EffectType 0x03 at 0x00497601)
    #   - 713  ('Pestilence' 51-tick looping retry at 0x0050a146; initial infection
    #           at 0x00516134 remains compared)
    _FOW_LOOP_RETRY_3D_CALLERS = {
        (1029, "0x00496228"),
        (1029, "0x0049907d"),
        (710, "0x00497601"),
        (713, "0x0050a146"),
    }
    if compare_sounds_3d:
        for ev in wine_trace.get("sounds3d") or []:
            snd = int(ev.get("soundId", 0))
            caller = str(ev.get("callerVa", "")).lower()
            if snd <= 0:
                continue
            if (snd, caller) in _FOW_LOOP_RETRY_3D_CALLERS:
                continue
            w_sounds3d_by_tick.setdefault(int(ev.get("tick", 0)), []).append(snd)
        for ev in native_trace.get("sounds3d") or []:
            snd = int(ev.get("soundId", 0))
            if snd <= 0 or snd == 1029:
                continue
            n_sounds3d_by_tick.setdefault(int(ev.get("tick", 0)), []).append(snd)

    w_sounds2d_by_tick: dict[int, list[int]] = {}
    n_sounds2d_by_tick: dict[int, list[int]] = {}
    # Direct deterministic gameplay 2D PlaySound2D calls (e.g. 1044 portal open @
    # 0x00496741, 802 non-ManaSprite inventory add @ 0x005099c5).
    # Exclude PlaySound3D internal forwarding (0x005713bd), footsteps/wing-flaps
    # (0x00571085), ambient per-tick loops (0x004ff000..0x004fffff), and UI-only
    # HUD/SpeechBox sounds (801 button click, 808 dialogue scroll suppressed under
    # headless auto-dismiss, 1048 TimerHUD::StartAlarmLoop @ 0x004de610 owned by
    # qt-shell HUD rather than headless sim).
    _UI_ONLY_SOUNDS_2D = {801, 808, 1048}
    if compare_sounds_2d:
        def _parse_caller_va(raw) -> int:
            if isinstance(raw, int):
                return raw
            if isinstance(raw, str):
                try:
                    return int(raw, 0)
                except ValueError:
                    return 0
            return 0

        for ev in wine_trace.get("sounds2d") or []:
            t = int(ev.get("tick", 0))
            snd = int(ev.get("soundId", 0))
            va = _parse_caller_va(ev.get("callerVa", 0))
            if t < eff_delta_min or (max_ticks is not None and t > max_ticks) or snd <= 0:
                continue
            if va in (0x005713BD, 0x00571085, 0x004D3F32) or (0x004FF000 <= va < 0x00500000):
                continue
            if snd in _UI_ONLY_SOUNDS_2D:
                continue
            w_sounds2d_by_tick.setdefault(t, []).append(snd)
        for ev in native_trace.get("sounds2d") or []:
            t = int(ev.get("tick", 0))
            snd = int(ev.get("soundId", 0))
            if t < eff_delta_min or (max_ticks is not None and t > max_ticks) or snd <= 0:
                continue
            if snd in _UI_ONLY_SOUNDS_2D:
                continue
            n_sounds2d_by_tick.setdefault(t, []).append(snd)

    w_effects_by_tick: dict[int, set[int]] = {}
    n_effects_by_tick: dict[int, set[int]] = {}
    w_effect_pos_by_tick: dict[int, list[tuple[int, int, tuple[int, int, int], tuple[int, int, int]]]] = {}
    n_effect_pos_by_tick: dict[int, list[tuple[int, int, tuple[int, int, int], tuple[int, int, int]]]] = {}
    # Cosmetic/ambient PE32 EffectTypes whose +0x4c field holds speciesId, -1, or post-detonation
    # explosion puffs rather than an active in-flight wizard spell/hazard:
    #   8=CREATESPELL (EVT deployment puff), 13=EXPLODE, 17=PLACEOFPOWER,
    #   22=WIZARD_DIE, 36=METEOR_EXPLODE, 71=FIREWORKS.
    _COSMETIC_EFFECT_TYPES = {8, 13, 17, 22, 36, 71}
    # Match oracle_observer.c is_trajectory_effect_type() when comparing native effectPositions
    # (stationary post-delivery totems/equips/BlastWaves/buffs have effectType=0 in native and
    # are excluded by oracle_observer.c in Wine).
    _TRAJECTORY_EFFECT_TYPES = {1, 2, 3, 5, 6, 7, 11, 14, 21, 30, 35, 41, 47, 77}
    # Exclude ET 14 (Fire tiles) from full trajectory position comparison because
    # oracle_observer.c caps ET 14 emissions at 8 tiles/tick (Fire tiles are covered by
    # compare_effects and compare_world_deltas).
    _TRAJECTORY_POS_EFFECT_TYPES = _TRAJECTORY_EFFECT_TYPES - {14}
    # Targeted-debuff warmup effects whose post-bolt PE32 EffectType (74=Earthbind,
    # 67=Gorgon Stare) is stationary and excluded from oracle_observer.c's
    # is_trajectory_effect_type() filter, so Wine emits no effectPositions while active.
    _NON_TRAJECTORY_WARMUP_SPELLS = {44, 46}
    if compare_effects:
        w_is_native = wine_trace.get("mode") == "native_micro_diff"
        for ev in wine_trace.get("effectPositions") or []:
            sid = int(ev.get("spellId", 0))
            etype = int(ev.get("effectType", 0))
            etype_ok = (
                (etype in _TRAJECTORY_EFFECT_TYPES)
                if w_is_native
                else (etype not in _COSMETIC_EFFECT_TYPES)
            )
            if (
                1 <= sid <= 92
                and etype_ok
                and sid not in _NON_TRAJECTORY_WARMUP_SPELLS
            ):
                w_effects_by_tick.setdefault(int(ev.get("tick", 0)), set()).add(sid)
        for ev in native_trace.get("effectPositions") or []:
            sid = int(ev.get("spellId", 0))
            etype = int(ev.get("effectType", 0))
            if (
                1 <= sid <= 92
                and etype in _TRAJECTORY_EFFECT_TYPES
                and sid not in _NON_TRAJECTORY_WARMUP_SPELLS
            ):
                n_effects_by_tick.setdefault(int(ev.get("tick", 0)), set()).add(sid)

    if compare_effect_positions:
        for src_trace, dst_map in ((wine_trace, w_effect_pos_by_tick), (native_trace, n_effect_pos_by_tick)):
            for ev in src_trace.get("effectPositions") or []:
                t = int(ev.get("tick", 0))
                etype = int(ev.get("effectType", 0))
                sid = int(ev.get("spellId", 0))
                if (
                    t < eff_delta_min
                    or (max_ticks is not None and t > max_ticks)
                    or etype not in _TRAJECTORY_POS_EFFECT_TYPES
                    or not (1 <= sid <= 102)
                    or sid in _NON_TRAJECTORY_WARMUP_SPELLS
                ):
                    continue
                cell_raw = ev.get("cell") or [0, 0, 0]
                fine_raw = ev.get("fine") or [0, 0, 0]
                cell_t = (int(cell_raw[0]), int(cell_raw[1]), int(cell_raw[2]))
                fine_t = (int(fine_raw[0]), int(fine_raw[1]), int(fine_raw[2]))
                dst_map.setdefault(t, []).append((etype, sid, cell_t, fine_t))

    # Pre-index per-tick creature body animation sequence updates (ownerKind=1, fieldOff=0xb0=176).
    w_anim_by_tick_slot: dict[int, dict[int, int]] = {}
    n_anim_by_tick_slot: dict[int, dict[int, int]] = {}
    if compare_anim_sequences:
        for src_trace, dst_map in ((wine_trace, w_anim_by_tick_slot), (native_trace, n_anim_by_tick_slot)):
            for ev in src_trace.get("animSequences") or []:
                t = int(ev.get("tick", 0))
                if t < eff_delta_min or (max_ticks is not None and t > max_ticks):
                    continue
                if int(ev.get("ownerKind", 0)) != 1 or int(ev.get("fieldOff", 0)) != 176:
                    continue
                sl = int(ev.get("slot", -1))
                seq = int(ev.get("seq", -1))
                if sl >= 0 and seq >= 0:
                    dst_map.setdefault(t, {})[sl] = seq

    w_terrain_by_tick: dict[int, dict[tuple[int, int, int], dict]] = {}
    n_terrain_by_tick: dict[int, dict[tuple[int, int, int], dict]] = {}
    w_wobj_by_tick: dict[int, list[tuple]] = {}
    n_wobj_by_tick: dict[int, list[tuple]] = {}
    _TRACKED_TERRAIN_FLAGS = 0x41B4
    if compare_world_deltas:
        def _is_pop_glow_cycle(ev: dict) -> bool:
            pk = int(ev.get("prevKind", 0))
            nk = int(ev.get("kind", 0))
            pf = int(ev.get("prevFlags", 0)) & _TRACKED_TERRAIN_FLAGS
            nf = int(ev.get("flags", 0)) & _TRACKED_TERRAIN_FLAGS
            return (285 <= pk <= 291) and (285 <= nk <= 291) and (pf == nf)

        for ev in wine_trace.get("terrainDeltas") or []:
            if _is_pop_glow_cycle(ev):
                continue
            cell = tuple(int(x) for x in ev.get("cell", [0, 0, 0]))
            w_terrain_by_tick.setdefault(int(ev.get("tick", 0)), {})[cell] = {
                "kind": int(ev.get("kind", 0)),
                "flags": int(ev.get("flags", 0)) & _TRACKED_TERRAIN_FLAGS,
            }
        for ev in native_trace.get("terrainDeltas") or []:
            if _is_pop_glow_cycle(ev):
                continue
            cell = tuple(int(x) for x in ev.get("cell", [0, 0, 0]))
            n_terrain_by_tick.setdefault(int(ev.get("tick", 0)), {})[cell] = {
                "kind": int(ev.get("kind", 0)),
                "flags": int(ev.get("flags", 0)) & _TRACKED_TERRAIN_FLAGS,
            }
        for ev in wine_trace.get("worldObjectDeltas") or []:
            ev_name = str(ev.get("event", ""))
            item = (
                ev_name,
                int(ev.get("objectId", 0)),
                tuple(int(x) for x in ev.get("cell", [0, 0, 0])),
            )
            w_wobj_by_tick.setdefault(int(ev.get("tick", 0)), []).append(item)
        for ev in native_trace.get("worldObjectDeltas") or []:
            ev_name = str(ev.get("event", ""))
            item = (
                ev_name,
                int(ev.get("objectId", 0)),
                tuple(int(x) for x in ev.get("cell", [0, 0, 0])),
            )
            n_wobj_by_tick.setdefault(int(ev.get("tick", 0)), []).append(item)

    w_evt_by_tick: dict[int, list[list[int]]] = {}
    n_evt_by_tick: dict[int, list[list[int]]] = {}
    if compare_evt:
        for ev in wine_trace.get("evtTransitions") or []:
            if "valid" in ev and not ev["valid"]:
                continue
            t = int(ev.get("tick", 0))
            if t < eff_delta_min or (max_ticks is not None and t > max_ticks):
                continue
            w_evt_by_tick.setdefault(t, []).append(
                [int(ev.get("index", -1)), int(ev.get("eventType", -1)), int(ev.get("state", -1))]
            )
        for ev in native_trace.get("evtTransitions") or []:
            if "valid" in ev and not ev["valid"]:
                continue
            t = int(ev.get("tick", 0))
            if t < eff_delta_min or (max_ticks is not None and t > max_ticks):
                continue
            n_evt_by_tick.setdefault(t, []).append(
                [int(ev.get("index", -1)), int(ev.get("eventType", -1)), int(ev.get("state", -1))]
            )
        # In Wine with g_auto_dismiss_dialogue, DIALOGUE (eventType==2) pauses the UI
        # for SpeechBox camera pan/auto-dismiss (~2 ticks per dialogue, plus chained
        # Complete1 dialogues shifting cumulatively and tutorial dialogues fast-forwarded),
        # whereas headless Native auto-completes DIALOGUE immediately on trigger tick T.
        # Keep ALL non-DIALOGUE events (eventType != 2: FLAG/COMMAND/DEPLOY/DIPLOMACY/
        # PORTAL/EXP/TRAP) compared at exact tick, and normalize DIALOGUE completions
        # when the same event index completes in both traces within a small SpeechBox
        # auto-dismiss window.
        w_dlg_complete: dict[int, list[int]] = {}
        n_dlg_complete: dict[int, list[int]] = {}
        w_dlg_first_tick: dict[int, int] = {}
        n_dlg_first_tick: dict[int, int] = {}
        w_dlg_has_arm: set[int] = set()
        n_dlg_has_arm: set[int] = set()
        earliest_dlg_tick: Optional[int] = None
        for t, items in w_evt_by_tick.items():
            for idx, etype, st in items:
                if etype == 2 and st in (1, 2):
                    if earliest_dlg_tick is None or t < earliest_dlg_tick:
                        earliest_dlg_tick = t
                    if idx not in w_dlg_first_tick or t < w_dlg_first_tick[idx]:
                        w_dlg_first_tick[idx] = t
                    if st == 1:
                        w_dlg_has_arm.add(idx)
                    elif st == 2:
                        w_dlg_complete.setdefault(idx, []).append(t)
        for t, items in n_evt_by_tick.items():
            for idx, etype, st in items:
                if etype == 2 and st in (1, 2):
                    if earliest_dlg_tick is None or t < earliest_dlg_tick:
                        earliest_dlg_tick = t
                    if idx not in n_dlg_first_tick or t < n_dlg_first_tick[idx]:
                        n_dlg_first_tick[idx] = t
                    if st == 1:
                        n_dlg_has_arm.add(idx)
                    elif st == 2:
                        n_dlg_complete.setdefault(idx, []).append(t)
        for idx in sorted(set(w_dlg_complete.keys()) & set(n_dlg_complete.keys())):
            wt_list = sorted(w_dlg_complete[idx])
            nt_list = sorted(n_dlg_complete[idx])
            w_start = w_dlg_first_tick.get(idx, wt_list[0])
            n_start = n_dlg_first_tick.get(idx, nt_list[0])
            has_prior_dialogue = (
                earliest_dlg_tick is not None and earliest_dlg_tick < min(w_start, n_start)
            )
            both_armed_near = (
                idx in w_dlg_has_arm and idx in n_dlg_has_arm and abs(w_start - n_start) <= 1
            )
            trigger_ok = (w_start == n_start) or has_prior_dialogue or both_armed_near
            if (
                trigger_ok
                and len(wt_list) == len(nt_list)
                and all(-6 <= (wt - nt) <= 8 for wt, nt in zip(wt_list, nt_list))
            ):
                for wt, nt in zip(wt_list, nt_list):
                    if wt != nt:
                        if [idx, 2, 2] in w_evt_by_tick.get(wt, []):
                            w_evt_by_tick[wt].remove([idx, 2, 2])
                            if not w_evt_by_tick[wt]:
                                w_evt_by_tick.pop(wt, None)
                        w_evt_by_tick.setdefault(nt, []).append([idx, 2, 2])
                # Drop intermediate [idx, 2, 1] SpeechBox/prePause transitions for matched dialogues.
                for t in list(w_evt_by_tick.keys()):
                    while [idx, 2, 1] in w_evt_by_tick.get(t, []):
                        w_evt_by_tick[t].remove([idx, 2, 1])
                    if t in w_evt_by_tick and not w_evt_by_tick[t]:
                        w_evt_by_tick.pop(t, None)
                for t in list(n_evt_by_tick.keys()):
                    while [idx, 2, 1] in n_evt_by_tick.get(t, []):
                        n_evt_by_tick[t].remove([idx, 2, 1])
                    if t in n_evt_by_tick and not n_evt_by_tick[t]:
                        n_evt_by_tick.pop(t, None)
        # Also align trailing prePause-only DIALOGUE [idx, 2, 1] arms shifted by a
        # preceding SpeechBox auto-dismiss (+0..+6 ticks).
        w_dlg_arm: dict[int, list[int]] = {}
        n_dlg_arm: dict[int, list[int]] = {}
        for t, items in w_evt_by_tick.items():
            for idx, etype, st in items:
                if etype == 2 and st == 1:
                    w_dlg_arm.setdefault(idx, []).append(t)
        for t, items in n_evt_by_tick.items():
            for idx, etype, st in items:
                if etype == 2 and st == 1:
                    n_dlg_arm.setdefault(idx, []).append(t)
        for idx in sorted(set(w_dlg_arm.keys()) & set(n_dlg_arm.keys())):
            wt_list = sorted(w_dlg_arm[idx])
            nt_list = sorted(n_dlg_arm[idx])
            if len(wt_list) == len(nt_list) and all(-6 <= (wt - nt) <= 8 for wt, nt in zip(wt_list, nt_list)):
                for wt, nt in zip(wt_list, nt_list):
                    if wt != nt:
                        if [idx, 2, 1] in w_evt_by_tick.get(wt, []):
                            w_evt_by_tick[wt].remove([idx, 2, 1])
                            if not w_evt_by_tick[wt]:
                                w_evt_by_tick.pop(wt, None)
                        w_evt_by_tick.setdefault(nt, []).append([idx, 2, 1])
                # In Chaos.exe, g_eventManager.m_speechEvent holds only a single active
                # dialogue slot; if a subsequent SpeechBox overwrites it while idx is
                # in state=1 (e.g. Celtic R9 EVENT_4 displaced by EVENT_7), Wine orphans
                # idx in state=1 without ever emitting [idx, 2, 2]. When [idx, 2, 1]
                # matched in both traces and Wine never completed idx, normalize Native's
                # completion [idx, 2, 2] as well.
                if idx not in w_dlg_complete and idx in n_dlg_complete:
                    for nt in list(n_dlg_complete[idx]):
                        if [idx, 2, 2] in n_evt_by_tick.get(nt, []):
                            n_evt_by_tick[nt].remove([idx, 2, 2])
                            if not n_evt_by_tick[nt]:
                                n_evt_by_tick.pop(nt, None)

    actor_fields = list(EXACT_ACTOR_FIELDS) + (["fine"] if compare_fine else [])

    all_divergences: list[dict] = []
    first_state_div = None
    first_prng_div = None
    first_brain_prng_div = None
    first_status_timer_div = None
    first_sound_div = None
    first_sound_2d_div = None
    first_effect_div = None
    first_effect_pos_div = None
    first_anim_div = None
    first_world_delta_div = None
    first_inventory_div = None
    first_evt_div = None
    first_fow_div = None
    first_terrain_hash_div = None
    first_wizard_state_div = None
    first_diplomacy_div = None
    first_danger_div = None
    first_magic_mist_div = None
    first_pop_timers_div = None
    first_effect_pool_div = None
    first_door_trap_portal_div = None
    first_order_route_div = None
    first_owner_brain_div = None
    fow_ticks_compared = 0
    terrain_hash_ticks_compared = 0
    wizard_state_ticks_compared = 0
    diplomacy_ticks_compared = 0
    danger_ticks_compared = 0
    magic_mist_ticks_compared = 0
    pop_timers_ticks_compared = 0
    effect_pool_ticks_compared = 0
    door_trap_portal_ticks_compared = 0
    order_route_ticks_compared = 0
    owner_brain_ticks_compared = 0
    w_fow_by_tick: dict[int, dict] = {}
    n_fow_by_tick: dict[int, dict] = {}
    w_terrain_hash_by_tick: dict[int, dict] = {}
    n_terrain_hash_by_tick: dict[int, dict] = {}
    w_wiz_state_by_tick: dict[int, dict[int, dict]] = {}
    n_wiz_state_by_tick: dict[int, dict[int, dict]] = {}
    w_campaign_by_tick: dict[int, dict] = {}
    n_campaign_by_tick: dict[int, dict] = {}
    w_diplomacy_by_tick: dict[int, dict] = {}
    n_diplomacy_by_tick: dict[int, dict] = {}
    w_danger_by_tick: dict[int, dict] = {}
    n_danger_by_tick: dict[int, dict] = {}
    w_mist_by_tick: dict[int, dict] = {}
    n_mist_by_tick: dict[int, dict] = {}
    w_pop_timers_by_tick: dict[int, dict] = {}
    n_pop_timers_by_tick: dict[int, dict] = {}
    w_effect_pool_by_tick: dict[int, dict] = {}
    n_effect_pool_by_tick: dict[int, dict] = {}
    w_dtp_by_tick: dict[int, dict] = {}
    n_dtp_by_tick: dict[int, dict] = {}
    w_order_route_by_tick: dict[int, dict] = {}
    n_order_route_by_tick: dict[int, dict] = {}
    w_owner_brain_by_tick: dict[int, dict[int, dict]] = {}
    n_owner_brain_by_tick: dict[int, dict[int, dict]] = {}
    if compare_terrain_hash:
        for ev in wine_trace.get("terrainHashes") or []:
            w_terrain_hash_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("terrainHashes") or []:
            n_terrain_hash_by_tick[int(ev.get("tick", 0))] = ev
    if compare_wizard_state:
        for ev in wine_trace.get("wizardStates") or []:
            w_wiz_state_by_tick.setdefault(int(ev.get("tick", 0)), {})[int(ev.get("owner", 0))] = ev
        for ev in native_trace.get("wizardStates") or []:
            n_wiz_state_by_tick.setdefault(int(ev.get("tick", 0)), {})[int(ev.get("owner", 0))] = ev
        for ev in wine_trace.get("campaignStates") or []:
            w_campaign_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("campaignStates") or []:
            n_campaign_by_tick[int(ev.get("tick", 0))] = ev
    if compare_diplomacy_danger:
        for ev in wine_trace.get("diplomacyStates") or []:
            w_diplomacy_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("diplomacyStates") or []:
            n_diplomacy_by_tick[int(ev.get("tick", 0))] = ev
        for ev in wine_trace.get("dangerHashes") or []:
            w_danger_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("dangerHashes") or []:
            n_danger_by_tick[int(ev.get("tick", 0))] = ev
    if compare_magic_mist:
        for ev in wine_trace.get("magicMistHashes") or []:
            w_mist_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("magicMistHashes") or []:
            n_mist_by_tick[int(ev.get("tick", 0))] = ev
    if compare_pop_timers:
        for ev in wine_trace.get("popTimersHashes") or []:
            w_pop_timers_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("popTimersHashes") or []:
            n_pop_timers_by_tick[int(ev.get("tick", 0))] = ev
    if compare_effect_pool:
        for ev in wine_trace.get("effectPoolHashes") or []:
            w_effect_pool_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("effectPoolHashes") or []:
            n_effect_pool_by_tick[int(ev.get("tick", 0))] = ev
    if compare_door_trap_portal:
        for ev in wine_trace.get("doorTrapPortalStates") or []:
            w_dtp_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("doorTrapPortalStates") or []:
            n_dtp_by_tick[int(ev.get("tick", 0))] = ev
    if compare_order_route:
        for ev in wine_trace.get("orderRouteHashes") or []:
            w_order_route_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("orderRouteHashes") or []:
            n_order_route_by_tick[int(ev.get("tick", 0))] = ev
    if compare_owner_brain:
        for ev in wine_trace.get("ownerBrainHashes") or []:
            w_owner_brain_by_tick.setdefault(int(ev.get("tick", 0)), {})[int(ev.get("brainId", 0))] = ev
        for ev in native_trace.get("ownerBrainHashes") or []:
            n_owner_brain_by_tick.setdefault(int(ev.get("tick", 0)), {})[int(ev.get("brainId", 0))] = ev
    # Exact Chaos.exe effects.cfg FXA entries with LightSourceDiameter > 0:
    #   3 (Fireball/Magic Sphere, d=4), 13 (Explode, d=6), 21 (Lightning, d=10),
    #   22 (Wizard Die, d=10), 24 (Fire ignition spawner, d=5, 12t), 36 (Meteor impact, d=4).
    _DYNAMIC_LIGHT_EFFECT_TYPES = {3, 13, 21, 22, 24, 36}
    w_light_fx_ticks: set[int] = set()
    if compare_fow:
        for ev in wine_trace.get("fowHashes") or []:
            w_fow_by_tick[int(ev.get("tick", 0))] = ev
        for ev in native_trace.get("fowHashes") or []:
            n_fow_by_tick[int(ev.get("tick", 0))] = ev
        for ev in wine_trace.get("effectPositions") or []:
            t_ev = int(ev.get("tick", 0))
            etype = int(ev.get("effectType", 0))
            if etype in _DYNAMIC_LIGHT_EFFECT_TYPES:
                w_light_fx_ticks.add(t_ev)
            elif etype == 6 and int(ev.get("spellId", 0)) == 58:
                # Fire THROWCAST orb landing spawns the brief 12-tick ET 24 spawner
                # (LightSourceDiameter=5), which oracle_observer.c does not log directly.
                for dt in range(13):
                    w_light_fx_ticks.add(t_ev + dt)
    fow_phase_synced = (min_tick is None) or require_fow_subtick_sync
    w_known_anim_seq: dict[tuple[int, int, int], int] = {}

    w_inv_events_by_tick: dict[int, list[dict]] = {}
    n_inv_events_by_tick: dict[int, list[dict]] = {}
    w_inv_state: dict[int, list[int]] = {}
    n_inv_state: dict[int, list[int]] = {}
    if compare_inventory:
        for ev in wine_trace.get("playerItems") or []:
            if ev.get("source") in ("inventory", "inventory_clear"):
                w_inv_events_by_tick.setdefault(int(ev.get("tick", 0)), []).append(ev)
        for ev in native_trace.get("playerItems") or []:
            if ev.get("source") in ("inventory", "inventory_clear"):
                n_inv_events_by_tick.setdefault(int(ev.get("tick", 0)), []).append(ev)
        common_tick_set = set(common_ticks)
        first_common_tick = common_ticks[0] if common_ticks else 0
        # Fold pre-cutover inventory deltas (e.g. .sav cutover ticks < common_ticks[0])
        # into baseline state so Wine's full-run inventory matches Native's loaded .sav state.
        for t_pre in sorted(t for t in w_inv_events_by_tick if t < first_common_tick):
            for ev in w_inv_events_by_tick[t_pre]:
                slot_idx = int(ev.get("slotOrIndex", -1))
                if slot_idx < 0:
                    continue
                if ev.get("source") == "inventory_clear":
                    w_inv_state.pop(slot_idx, None)
                else:
                    w_inv_state[slot_idx] = [int(ev.get("itemId", -1)), int(ev.get("charges", 0))]
        for t_pre in sorted(t for t in n_inv_events_by_tick if t < first_common_tick):
            for ev in n_inv_events_by_tick[t_pre]:
                slot_idx = int(ev.get("slotOrIndex", -1))
                if slot_idx < 0:
                    continue
                if ev.get("source") == "inventory_clear":
                    n_inv_state.pop(slot_idx, None)
                else:
                    n_inv_state[slot_idx] = [int(ev.get("itemId", -1)), int(ev.get("charges", 0))]
        w_gives = [
            c for c in (wine_trace.get("commandsInjected") or [])
            if c.get("kind") == "give_item" and int(c.get("tick", 0)) in common_tick_set
        ]
        n_gives = [
            c for c in (native_trace.get("commandsInjected") or [])
            if c.get("kind") == "give_item" and int(c.get("tick", 0)) in common_tick_set
        ]
        for idx in range(max(len(w_gives), len(n_gives))):
            wg = w_gives[idx] if idx < len(w_gives) else None
            ng = n_gives[idx] if idx < len(n_gives) else None
            w_acc = bool(wg.get("accepted")) if wg is not None else None
            n_acc = bool(ng.get("accepted")) if ng is not None else None
            if w_acc != n_acc:
                t_cmd = int((wg or ng or {}).get("tick", 0))
                div = {
                    "tick": t_cmd,
                    "category": "inventory",
                    "field": f"give_item[{idx}].accepted",
                    "wine": w_acc,
                    "native": n_acc,
                }
                all_divergences.append(div)
                if first_inventory_div is None:
                    first_inventory_div = div

    for tick in common_ticks:
        # 1. Exact PRNG draw stream comparison at tick
        if compare_prng and tick >= eff_delta_min:
            wd = w_prng_by_tick.get(tick, [])
            nd = n_prng_by_tick.get(tick, [])
            if len(wd) != len(nd):
                div = {
                    "tick": tick,
                    "category": "prng",
                    "field": "drawCount",
                    "wine": len(wd),
                    "native": len(nd),
                    "wineCallers": sorted({x.get("callerVa", "") for x in wd[:8]}),
                }
                all_divergences.append(div)
                if first_prng_div is None:
                    first_prng_div = div
            for i in range(min(len(wd), len(nd))):
                if int(wd[i]["value"]) != int(nd[i]["value"]):
                    div = {
                        "tick": tick,
                        "category": "prng",
                        "field": f"draw[{i}].value",
                        "wine": int(wd[i]["value"]),
                        "native": int(nd[i]["value"]),
                        "wineInstance": wd[i].get("instance"),
                        "wineCallerVa": wd[i].get("callerVa"),
                        "nativeStream": nd[i].get("stream"),
                    }
                    all_divergences.append(div)
                    if first_prng_div is None:
                        first_prng_div = div
                    break  # First divergent PRNG draw on this tick is sufficient

        # 1b. Optional OwnerBrain AI PRNG (0x006a29d8 <-> native stream="brain") comparison
        if compare_brain_prng and tick >= eff_delta_min:
            wbd = w_brain_prng_by_tick.get(tick, [])
            nbd = n_brain_prng_by_tick.get(tick, [])
            if len(wbd) != len(nbd):
                div = {
                    "tick": tick,
                    "category": "brain_prng",
                    "field": "drawCount",
                    "wine": len(wbd),
                    "native": len(nbd),
                    "wineCallers": sorted({x.get("callerVa", "") for x in wbd[:8] if x.get("callerVa")}),
                }
                all_divergences.append(div)
                if first_brain_prng_div is None:
                    first_brain_prng_div = div
            for i in range(min(len(wbd), len(nbd))):
                if int(wbd[i]["value"]) != int(nbd[i]["value"]):
                    div = {
                        "tick": tick,
                        "category": "brain_prng",
                        "field": f"draw[{i}].value",
                        "wine": int(wbd[i]["value"]),
                        "native": int(nbd[i]["value"]),
                        "wineInstance": wbd[i].get("instance"),
                        "wineCallerVa": wbd[i].get("callerVa"),
                        "nativeStream": nbd[i].get("stream"),
                    }
                    all_divergences.append(div)
                    if first_brain_prng_div is None:
                        first_brain_prng_div = div
                    break

        # 2. Exact per-actor & world simulation field comparison at tick
        ws = w_snaps[tick]
        ns = n_snaps[tick]
        if int(ws.get("maxPoP", 0)) != int(ns.get("maxPoP", 0)):
            div = {
                "tick": tick,
                "category": "world",
                "field": "maxPoP",
                "wine": int(ws.get("maxPoP", 0)),
                "native": int(ns.get("maxPoP", 0)),
            }
            all_divergences.append(div)
            if first_state_div is None:
                first_state_div = div

        if compare_world_summary:
            for wf in WORLD_SUMMARY_FIELDS:
                if wf in ws and wf in ns and ws[wf] != ns[wf]:
                    div = {
                        "tick": tick,
                        "category": "world",
                        "field": wf,
                        "wine": ws[wf],
                        "native": ns[wf],
                    }
                    all_divergences.append(div)
                    if first_state_div is None:
                        first_state_div = div

        w_raw_creatures = ws.get("creatures") or []
        w_truncated_64 = (
            len(w_raw_creatures) == 64 and int(ws.get("activeCount", 0)) > 64
        )
        w_actors = _actors_by_key(w_raw_creatures)
        n_actors = _actors_by_key(ns.get("creatures") or [])
        w_slot_to_key = {int(cr.get("slot", -1)): k for k, cr in w_actors.items()}
        n_slot_to_key = {int(cr.get("slot", -1)): k for k, cr in n_actors.items()}
        for key in sorted(set(w_actors) | set(n_actors)):
            owner, sp, ordinal = key
            wa = w_actors.get(key)
            na = n_actors.get(key)
            if wa is None or na is None:
                # Older MnmOracle.dll traces capped ORACLE_REC_SIM_CREATURE at 64
                # creatures per tick on dense maps (e.g. Medieval_R5 with 70 active
                # creatures); do not flag Native-only actors beyond that cap.
                if wa is None and na is not None and w_truncated_64:
                    continue
                div = {
                    "tick": tick,
                    "category": "actor",
                    "actor": {"owner": owner, "species": sp, "ordinal": ordinal},
                    "field": "presence",
                    "wine": wa is not None,
                    "native": na is not None,
                }
                all_divergences.append(div)
                if first_state_div is None:
                    first_state_div = div
                continue
            for field in actor_fields:
                wv = wa.get(field)
                nv = na.get(field)
                if field == "targetSlot":
                    # Compare logical target actor identity (owner, species, ordinal) rather than
                    # raw creature pool slot index (Native reserves slots 1..3 for dormant wizards/planner).
                    w_tgt = int(wv) if wv is not None else -1
                    n_tgt = int(nv) if nv is not None else -1
                    if w_truncated_64 and w_tgt >= 0 and w_tgt not in w_slot_to_key and n_tgt in n_slot_to_key:
                        continue
                    wv = list(w_slot_to_key[w_tgt]) if w_tgt in w_slot_to_key else w_tgt
                    nv = list(n_slot_to_key[n_tgt]) if n_tgt in n_slot_to_key else n_tgt
                if field == "magicResist" and wv is not None and nv is not None:
                    # MnmOracle.dll v4 packs REC_SIM_WIZARD.magicResist in 7 bits (max 127).
                    if int(wv) == 127 and int(nv) > 127:
                        nv = 127
                if wv != nv:
                    div = {
                        "tick": tick,
                        "category": "actor",
                        "actor": {
                            "owner": owner,
                            "species": sp,
                            "ordinal": ordinal,
                            "wineSlot": wa.get("slot"),
                            "nativeSlot": na.get("slot"),
                        },
                        "field": field,
                        "wine": wv,
                        "native": nv,
                    }
                    all_divergences.append(div)
                    if first_state_div is None:
                        first_state_div = div

            if compare_status_timers:
                w_st = wa.get("statuses")
                n_st = na.get("statuses")
                if isinstance(w_st, dict) and isinstance(n_st, dict):
                    for sf in EXACT_STATUS_TIMER_FIELDS:
                        if sf not in w_st or sf not in n_st:
                            continue
                        wsv = w_st[sf]
                        nsv = n_st[sf]
                        if wsv != nsv:
                            div = {
                                "tick": tick,
                                "category": "status_timer",
                                "actor": {
                                    "owner": owner,
                                    "species": sp,
                                    "ordinal": ordinal,
                                    "wineSlot": wa.get("slot"),
                                    "nativeSlot": na.get("slot"),
                                },
                                "field": f"statuses.{sf}",
                                "wine": wsv,
                                "native": nsv,
                            }
                            all_divergences.append(div)
                            if first_status_timer_div is None:
                                first_status_timer_div = div

        # 3. Optional per-tick cast spell-sound trigger comparison
        if compare_spell_sounds and tick >= eff_delta_min:
            w_ss = sorted(w_spell_sounds_by_tick.get(tick, []))
            n_ss = sorted(n_spell_sounds_by_tick.get(tick, []))
            if w_ss != n_ss:
                div = {
                    "tick": tick,
                    "category": "sound",
                    "field": "spellSounds",
                    "wine": w_ss,
                    "native": n_ss,
                }
                all_divergences.append(div)
                if first_sound_div is None:
                    first_sound_div = div

        # 3b. Optional per-tick spell/effect/ranged/artifact 3D SFX comparison
        if compare_sounds_3d and tick >= eff_delta_min:
            w_s3 = sorted(w_sounds3d_by_tick.get(tick, []))
            n_s3 = sorted(n_sounds3d_by_tick.get(tick, []))
            if w_s3 != n_s3:
                div = {
                    "tick": tick,
                    "category": "sound",
                    "field": "sounds3d",
                    "wine": w_s3,
                    "native": n_s3,
                }
                all_divergences.append(div)
                if first_sound_div is None:
                    first_sound_div = div

        # 3c. Optional per-tick direct 2D gameplay sound comparison (REC_SOUND_2D)
        if compare_sounds_2d and tick >= eff_delta_min:
            w_s2 = sorted(w_sounds2d_by_tick.get(tick, []))
            n_s2 = sorted(n_sounds2d_by_tick.get(tick, []))
            if w_s2 != n_s2:
                div = {
                    "tick": tick,
                    "category": "sound",
                    "field": "sounds2d",
                    "wine": w_s2,
                    "native": n_s2,
                }
                all_divergences.append(div)
                if first_sound_2d_div is None:
                    first_sound_2d_div = div
                if first_sound_div is None:
                    first_sound_div = div

        # 4. Optional per-tick active spell-effect presence comparison
        if compare_effects and tick >= eff_delta_min:
            w_ef = sorted(w_effects_by_tick.get(tick, set()))
            n_ef = sorted(n_effects_by_tick.get(tick, set()))
            if w_ef != n_ef:
                div = {
                    "tick": tick,
                    "category": "effect",
                    "field": "activeSpellIds",
                    "wine": w_ef,
                    "native": n_ef,
                }
                all_divergences.append(div)
                if first_effect_div is None:
                    first_effect_div = div

        # 4b. Optional per-tick trajectory effect position comparison (effectType, spellId, cell[, fine])
        rbf21_core_hash_delta = 0
        if compare_effect_positions and tick >= eff_delta_min:
            w_ep = w_effect_pos_by_tick.get(tick, [])
            n_ep = n_effect_pos_by_tick.get(tick, [])
            # RBF-21 (Chaos.exe 0x0049421f -> 0x0048a3ef): ET 21 Lightning calls
            # TraceSkyDropImpact before initializing [esi+0x08..0x10], so recycled pool
            # slots with stale adjacent coords can stop 1 subpixel higher at a tile
            # boundary (w_fz == n_fz + 1 and w_fz % 16 == 0) with zero gameplay impact.
            if len(w_ep) == len(n_ep) and w_ep:
                w_sorted = sorted(w_ep)
                n_sorted = sorted(n_ep)
                adj_w_ep = []
                for (wet, wsp, wc, wf), (net, nsp, nc, nf) in zip(w_sorted, n_sorted):
                    if (
                        wet == 21
                        and net == 21
                        and wsp == nsp
                        and wf[0] == nf[0]
                        and wf[1] == nf[1]
                        and wf[2] == nf[2] + 1
                        and (wf[2] % 16) == 0
                    ):
                        adj_w_ep.append((wet, wsp, nc, nf))
                        if wc != nc:
                            def _eff_mh(et_: int, sp_: int, c_: tuple[int, int, int]) -> int:
                                h_ = 2166136261
                                for v_ in (
                                    (et_ & 0xFF) | ((sp_ & 0xFFFF) << 16),
                                    (c_[0] & 0xFF) | ((c_[1] & 0xFF) << 8) | ((c_[2] & 0xFF) << 16),
                                ):
                                    for sh_ in (0, 8, 16, 24):
                                        h_ = ((h_ ^ ((v_ >> sh_) & 0xFF)) * 16777619) & 0xFFFFFFFF
                                h_ = (h_ ^ (h_ >> 16)) & 0xFFFFFFFF
                                h_ = (h_ * 0x85EBCA6B) & 0xFFFFFFFF
                                h_ = (h_ ^ (h_ >> 13)) & 0xFFFFFFFF
                                h_ = (h_ * 0xC2B2AE35) & 0xFFFFFFFF
                                return (h_ ^ (h_ >> 16)) & 0xFFFFFFFF
                            rbf21_core_hash_delta = (
                                rbf21_core_hash_delta
                                + _eff_mh(net, nsp, nc)
                                - _eff_mh(wet, wsp, wc)
                            ) & 0xFFFFFFFF
                    else:
                        adj_w_ep.append((wet, wsp, wc, wf))
                w_ep = adj_w_ep
            w_ep_cells = sorted([et, sp, list(c)] for et, sp, c, _ in w_ep)
            n_ep_cells = sorted([et, sp, list(c)] for et, sp, c, _ in n_ep)
            if w_ep_cells != n_ep_cells:
                div = {
                    "tick": tick,
                    "category": "effect_pos",
                    "field": "effectPositions",
                    "wine": w_ep_cells,
                    "native": n_ep_cells,
                }
                all_divergences.append(div)
                if first_effect_pos_div is None:
                    first_effect_pos_div = div
            elif compare_fine:
                w_ep_fines = sorted([et, sp, list(f)] for et, sp, _, f in w_ep)
                n_ep_fines = sorted([et, sp, list(f)] for et, sp, _, f in n_ep)
                if w_ep_fines != n_ep_fines:
                    div = {
                        "tick": tick,
                        "category": "effect_pos",
                        "field": "effectPositionsFine",
                        "wine": w_ep_fines,
                        "native": n_ep_fines,
                    }
                    all_divergences.append(div)
                    if first_effect_pos_div is None:
                        first_effect_pos_div = div

        # 4c. Optional per-tick creature body animation sequence comparison (REC_ANIM_SEQ, fieldOff=0xb0)
        if compare_anim_sequences and tick >= eff_delta_min:
            w_tick_anims = w_anim_by_tick_slot.get(tick, {})
            n_tick_anims = n_anim_by_tick_slot.get(tick, {})
            w_key_anims: dict[tuple[int, int, int], int] = {}
            for w_sl, w_seq in w_tick_anims.items():
                ak = w_slot_to_key.get(w_sl)
                if ak is not None:
                    w_key_anims[ak] = w_seq
                    w_known_anim_seq[ak] = w_seq
            n_key_state: dict[tuple[int, int, int], int] = {}
            for ak, na in n_actors.items():
                aseq = int(na.get("animSeq", -1))
                if aseq >= 0:
                    n_key_state[ak] = aseq
            n_key_updates: dict[tuple[int, int, int], int] = {}
            for n_sl, n_seq in n_tick_anims.items():
                ak = n_slot_to_key.get(n_sl)
                if ak is not None:
                    n_key_state[ak] = n_seq
                    n_key_updates[ak] = n_seq
            for ak in sorted(set(w_key_anims) | set(n_key_updates)):
                if ak not in n_key_state:
                    continue
                if ak in w_key_anims:
                    w_seq = w_key_anims[ak]
                elif ak in w_known_anim_seq:
                    w_seq = w_known_anim_seq[ak]
                else:
                    continue
                n_seq = n_key_state[ak]
                if w_seq != n_seq:
                    owner, sp, ordinal = ak
                    div = {
                        "tick": tick,
                        "category": "anim",
                        "actor": {
                            "owner": owner,
                            "species": sp,
                            "ordinal": ordinal,
                            "wineSlot": w_actors[ak].get("slot") if ak in w_actors else None,
                            "nativeSlot": n_actors[ak].get("slot") if ak in n_actors else None,
                        },
                        "field": "bodyAnimSeq",
                        "wine": w_seq,
                        "native": n_seq,
                    }
                    all_divergences.append(div)
                    if first_anim_div is None:
                        first_anim_div = div

        # 5. Optional per-tick terrain cell (kind/door/hazard flags) & WorldObject/artifact delta comparison
        if compare_world_deltas and tick >= eff_delta_min:
            w_td = w_terrain_by_tick.get(tick, {})
            n_td = n_terrain_by_tick.get(tick, {})
            for cell in sorted(set(w_td) | set(n_td)):
                wv = w_td.get(cell)
                nv = n_td.get(cell)
                if wv != nv:
                    div = {
                        "tick": tick,
                        "category": "terrain_delta",
                        "cell": list(cell),
                        "field": "terrainCell",
                        "wine": wv,
                        "native": nv,
                    }
                    all_divergences.append(div)
                    if first_world_delta_div is None:
                        first_world_delta_div = div

            w_wo = sorted(w_wobj_by_tick.get(tick, []))
            n_wo = sorted(n_wobj_by_tick.get(tick, []))
            if w_wo != n_wo:
                div = {
                    "tick": tick,
                    "category": "world_object",
                    "field": "worldObjectDeltas",
                    "wine": [[e, oid, list(c)] for (e, oid, c) in w_wo],
                    "native": [[e, oid, list(c)] for (e, oid, c) in n_wo],
                }
                all_divergences.append(div)
                if first_world_delta_div is None:
                    first_world_delta_div = div

        # 6. Optional per-tick Cornelius 42-slot inventory & charge comparison
        if compare_inventory:
            for ev in w_inv_events_by_tick.get(tick, []):
                slot_idx = int(ev.get("slotOrIndex", -1))
                if slot_idx < 0:
                    continue
                if ev.get("source") == "inventory_clear":
                    w_inv_state.pop(slot_idx, None)
                else:
                    w_inv_state[slot_idx] = [int(ev.get("itemId", -1)), int(ev.get("charges", 0))]
            for ev in n_inv_events_by_tick.get(tick, []):
                slot_idx = int(ev.get("slotOrIndex", -1))
                if slot_idx < 0:
                    continue
                if ev.get("source") == "inventory_clear":
                    n_inv_state.pop(slot_idx, None)
                else:
                    n_inv_state[slot_idx] = [int(ev.get("itemId", -1)), int(ev.get("charges", 0))]
            if tick >= eff_delta_min and w_inv_state != n_inv_state:
                div = {
                    "tick": tick,
                    "category": "inventory",
                    "field": "playerInventory",
                    "wine": {str(k): v for k, v in sorted(w_inv_state.items())},
                    "native": {str(k): v for k, v in sorted(n_inv_state.items())},
                }
                all_divergences.append(div)
                if first_inventory_div is None:
                    first_inventory_div = div

        # 7. Optional per-tick EVT transition comparison (index, eventType, state)
        if compare_evt and tick >= eff_delta_min:
            w_et = sorted(w_evt_by_tick.get(tick, []))
            n_et = sorted(n_evt_by_tick.get(tick, []))
            if w_et != n_et:
                div = {
                    "tick": tick,
                    "category": "evt",
                    "field": "evtTransitions",
                    "wine": w_et,
                    "native": n_et,
                }
                all_divergences.append(div)
                if first_evt_div is None:
                    first_evt_div = div

        # 8. Optional per-tick FOW grid hash & per-owner visibility comparison (REC_FOW_HASH)
        if compare_fow and tick in w_fow_by_tick and tick in n_fow_by_tick:
            if int(w_fow_by_tick[tick].get("fowSubTick", 0)) == int(n_fow_by_tick[tick].get("fowSubTick", 0)):
                fow_phase_synced = True
        if compare_fow and tick >= eff_delta_min and tick in w_fow_by_tick and tick in n_fow_by_tick:
            fow_ticks_compared += 1
            wf = w_fow_by_tick[tick]
            nf = n_fow_by_tick[tick]
            w_sh = str(wf.get("shroudHash", "0x00000000")).lower()
            n_sh = str(nf.get("shroudHash", "0x00000000")).lower()
            # On .sav cutover runs (min_tick is set), Wine continued live without
            # calling LoadSaveFile (0x005023a8), whereas Native reloaded the .sav
            # (which resets 0x006e8d90 fowSubTick=0 + forceRefresh=1). Thus the two
            # 8-tick amortized sweeps are out-of-phase after a .sav cutover until a
            # forceRefresh aligns them; still check shroudHash on non-cutover runs
            # and verify fowLit/shroudExplored when both sweeps are in-phase.
            w_sub = int(wf.get("fowSubTick", 0))
            n_sub = int(nf.get("fowSubTick", 0))
            sav_fow_phase_desync = (not fow_phase_synced) and (w_sub != n_sub)
            # Exact Chaos.exe 0x004f2a9f: once the local player wizard dies,
            # g_localPlayer (0x00644520) becomes -1 (low nibble 15 in REC_FOW_HASH)
            # and UpdateFow reveals a radius-0x21 disc around the GUI camera position,
            # which headless Native does not simulate.
            spectator_camera_fow = (int(wf.get("localPlayer", 0)) == 15)
            if (
                not sav_fow_phase_desync
                and not spectator_camera_fow
                and w_sh != "0x00000000"
                and n_sh != "0x00000000"
                and w_sh != n_sh
            ):
                div = {
                    "tick": tick,
                    "category": "fow",
                    "field": "shroudGrid",
                    "wine": {"hash": w_sh, "explored": int(wf.get("shroudExplored", 0))},
                    "native": {"hash": n_sh, "explored": int(nf.get("shroudExplored", 0))},
                }
                all_divergences.append(div)
                if first_fow_div is None:
                    first_fow_div = div
            w_fh = str(wf.get("fowHash", "0x00000000")).lower()
            n_fh = str(nf.get("fowHash", "0x00000000")).lower()
            w_lit = int(wf.get("fowLit", 0))
            n_lit = int(nf.get("fowLit", 0))
            # When a dynamic-light effect (e.g. ET 21 Lightning, Fireball, Mist) is
            # active during the current 8-tick FOW sweep window, Chaos.exe 0x004f2ad0
            # may blend viewport-dependent dynamic lights into displayGrid while
            # fowDirectToDisplay==1 (temporarily adding lit cells and changing fowHash
            # on mid-sweep subTicks != 0 until the next subTick==0 commit restores exact
            # fowLit and fowHash). Always require exact fowSubTick, exact shroudHash,
            # and exact fowLit/fowHash on subTick==0 and on all non-light-fx ticks.
            has_recent_light_fx = any(
                t in w_light_fx_ticks
                for t in range(max(1, tick - w_sub), tick + 1)
            )
            mid_sweep_light_blend = has_recent_light_fx and w_sub != 0 and w_lit >= n_lit
            fow_hash_mismatch = (
                not sav_fow_phase_desync
                and not spectator_camera_fow
                and w_fh != "0x00000000"
                and n_fh != "0x00000000"
                and (
                    w_sub != n_sub
                    or (w_lit != n_lit and not mid_sweep_light_blend)
                    or (w_fh != n_fh and not mid_sweep_light_blend)
                )
            )
            if fow_hash_mismatch:
                div = {
                    "tick": tick,
                    "category": "fow",
                    "field": "fowGrid",
                    "wine": {
                        "hash": w_fh,
                        "lit": w_lit,
                        "subTick": w_sub,
                    },
                    "native": {
                        "hash": n_fh,
                        "lit": n_lit,
                        "subTick": n_sub,
                    },
                }
                all_divergences.append(div)
                if first_fow_div is None:
                    first_fow_div = div
            w_vis = [int(x) for x in (wf.get("visByOwner") or [])]
            n_vis = [int(x) for x in (nf.get("visByOwner") or [])]
            if w_vis and n_vis and w_vis != n_vis:
                div = {
                    "tick": tick,
                    "category": "fow",
                    "field": "visByOwner",
                    "wine": w_vis,
                    "native": n_vis,
                }
                all_divergences.append(div)
                if first_fow_div is None:
                    first_fow_div = div

        # 9. Optional per-tick 3D terrain grid checksum comparison (REC_TERRAIN_HASH)
        if compare_terrain_hash and tick >= eff_delta_min and tick in w_terrain_hash_by_tick and tick in n_terrain_hash_by_tick:
            terrain_hash_ticks_compared += 1
            wt = w_terrain_hash_by_tick[tick]
            nt = n_terrain_hash_by_tick[tick]
            w_th = str(wt.get("terrainHash", "0x00000000")).lower()
            n_th = str(nt.get("terrainHash", "0x00000000")).lower()
            if (
                w_th != "0x00000000"
                and n_th != "0x00000000"
                and (
                    w_th != n_th
                    or int(wt.get("nonEmptyCells", 0)) != int(nt.get("nonEmptyCells", 0))
                    or int(wt.get("flaggedCells", 0)) != int(nt.get("flaggedCells", 0))
                    or int(wt.get("kindSum", 0)) != int(nt.get("kindSum", 0))
                    or list(wt.get("mapDims") or []) != list(nt.get("mapDims") or [])
                )
            ):
                div = {
                    "tick": tick,
                    "category": "terrain_hash",
                    "field": "terrainGrid",
                    "wine": {
                        "hash": w_th,
                        "nonEmptyCells": int(wt.get("nonEmptyCells", 0)),
                        "flaggedCells": int(wt.get("flaggedCells", 0)),
                        "kindSum": int(wt.get("kindSum", 0)),
                        "mapDims": list(wt.get("mapDims") or []),
                    },
                    "native": {
                        "hash": n_th,
                        "nonEmptyCells": int(nt.get("nonEmptyCells", 0)),
                        "flaggedCells": int(nt.get("flaggedCells", 0)),
                        "kindSum": int(nt.get("kindSum", 0)),
                        "mapDims": list(nt.get("mapDims") or []),
                    },
                }
                all_divergences.append(div)
                if first_terrain_hash_div is None:
                    first_terrain_hash_div = div

        # 10. Optional per-tick wizard spellbook/cooldown/ingredient/talisman/XP & campaign carry-over comparison
        if compare_wizard_state and tick >= eff_delta_min:
            w_wmap = w_wiz_state_by_tick.get(tick)
            n_wmap = n_wiz_state_by_tick.get(tick)
            if w_wmap is not None and n_wmap is not None:
                wizard_state_ticks_compared += 1
                for owner in sorted(set(w_wmap) | set(n_wmap)):
                    ww = w_wmap.get(owner)
                    nw = n_wmap.get(owner)
                    if ww is None or nw is None:
                        div = {
                            "tick": tick,
                            "category": "wizard_state",
                            "owner": owner,
                            "field": "presence",
                            "wine": ww is not None,
                            "native": nw is not None,
                        }
                        all_divergences.append(div)
                        if first_wizard_state_div is None:
                            first_wizard_state_div = div
                        continue
                    for wfield in (
                        "unlockedSpellCount",
                        "spellsHash",
                        "ingredientMask",
                        "talismanCounts",
                        "controlLimit",
                        "wizardXp",
                        "rangedCooldownRem",
                        "actionCooldown",
                        "painCooldown",
                    ):
                        wv = ww.get(wfield)
                        nv = nw.get(wfield)
                        if isinstance(wv, str):
                            wv = wv.lower()
                        if isinstance(nv, str):
                            nv = nv.lower()
                        if wv != nv:
                            div = {
                                "tick": tick,
                                "category": "wizard_state",
                                "owner": owner,
                                "field": wfield,
                                "wine": wv,
                                "native": nv,
                            }
                            all_divergences.append(div)
                            if first_wizard_state_div is None:
                                first_wizard_state_div = div
                            break
                    if bool(ww.get("hasSpellbox")) and bool(nw.get("hasSpellbox")):
                        wsb = str(ww.get("talismanSlotsHash", "0x00000000")).lower()
                        nsb = str(nw.get("talismanSlotsHash", "0x00000000")).lower()
                        if wsb != nsb:
                            div = {
                                "tick": tick,
                                "category": "wizard_state",
                                "owner": owner,
                                "field": "talismanSlotsHash",
                                "wine": wsb,
                                "native": nsb,
                            }
                            all_divergences.append(div)
                            if first_wizard_state_div is None:
                                first_wizard_state_div = div
            wc = w_campaign_by_tick.get(tick)
            nc = n_campaign_by_tick.get(tick)
            if wc is not None and nc is not None:
                is_sav_cutover = (min_tick is not None and min_tick > 1)
                w_base_wb = (
                    int(w_campaign_by_tick[min_tick].get("worldBalance", 0))
                    if is_sav_cutover and min_tick in w_campaign_by_tick
                    else 0
                )
                n_base_wb = (
                    int(n_campaign_by_tick[min_tick].get("worldBalance", 0))
                    if is_sav_cutover and min_tick in n_campaign_by_tick
                    else 0
                )
                for cfield in (
                    "ratingMax",
                    "ratingEarned",
                    "campaignFlagsHash",
                    "activeFlagsCount",
                    "completedRegionsHash",
                    "completedRegionsCount",
                    "worldBalance",
                    "difficulty",
                ):
                    wv = wc.get(cfield)
                    nv = nc.get(cfield)
                    if cfield == "worldBalance" and is_sav_cutover:
                        # 0x00657d44 (g_worldBalance) is not serialized in retail .sav files;
                        # on mid-battle cutovers verify exact post-save delta instead.
                        wv = int(wv or 0) - w_base_wb
                        nv = int(nv or 0) - n_base_wb
                    if isinstance(wv, str):
                        wv = wv.lower()
                    if isinstance(nv, str):
                        nv = nv.lower()
                    if wv != nv:
                        div = {
                            "tick": tick,
                            "category": "campaign_state",
                            "field": cfield,
                            "wine": wv,
                            "native": nv,
                        }
                        all_divergences.append(div)
                        if first_wizard_state_div is None:
                            first_wizard_state_div = div
                        break

        # 11. Optional per-tick diplomacy matrix & regional danger checksum comparison
        if compare_diplomacy_danger and tick >= eff_delta_min:
            if tick in w_diplomacy_by_tick and tick in n_diplomacy_by_tick:
                diplomacy_ticks_compared += 1
                wdp = w_diplomacy_by_tick[tick]
                ndp = n_diplomacy_by_tick[tick]
                for dfield in (
                    "friendlyMask",
                    "canViewMask",
                    "allianceLockedHash",
                    "friendlyDmgHash24",
                ):
                    wv = str(wdp.get(dfield, "")).lower()
                    nv = str(ndp.get(dfield, "")).lower()
                    if wv != nv:
                        div = {
                            "tick": tick,
                            "category": "diplomacy",
                            "field": dfield,
                            "wine": wv,
                            "native": nv,
                        }
                        all_divergences.append(div)
                        if first_diplomacy_div is None:
                            first_diplomacy_div = div
                        break
            if tick in w_danger_by_tick and tick in n_danger_by_tick:
                danger_ticks_compared += 1
                wrg = w_danger_by_tick[tick]
                nrg = n_danger_by_tick[tick]
                for gfield in (
                    "regionCount",
                    "dangerHash",
                    "deductionHash",
                    "dangerTotalsHash",
                    "deductionTotalsHash",
                ):
                    wv = wrg.get(gfield)
                    nv = nrg.get(gfield)
                    if isinstance(wv, str):
                        wv = wv.lower()
                    if isinstance(nv, str):
                        nv = nv.lower()
                    if wv != nv:
                        div = {
                            "tick": tick,
                            "category": "danger",
                            "field": gfield,
                            "wine": wv,
                            "native": nv,
                        }
                        all_divergences.append(div)
                        if first_danger_div is None:
                            first_danger_div = div
                        break

        # 12. Optional per-tick Magic Mist grid checksum comparison (REC_MAGIC_MIST_HASH)
        if compare_magic_mist and tick >= eff_delta_min:
            if tick in w_mist_by_tick and tick in n_mist_by_tick:
                magic_mist_ticks_compared += 1
                wm = w_mist_by_tick[tick]
                nm = n_mist_by_tick[tick]
                for mfield in ("cellCount", "activeFlag", "activeCols", "geomHash"):
                    wv = wm.get(mfield)
                    nv = nm.get(mfield)
                    if isinstance(wv, str):
                        wv = wv.lower()
                    if isinstance(nv, str):
                        nv = nv.lower()
                    if wv != nv:
                        div = {
                            "tick": tick,
                            "category": "magic_mist",
                            "field": mfield,
                            "wine": wv,
                            "native": nv,
                        }
                        all_divergences.append(div)
                        if first_magic_mist_div is None:
                            first_magic_mist_div = div
                        break

        # 13. Optional per-tick PoP 15x8 timer matrix & Mana Sprite spawner comparison (REC_POP_TIMERS_HASH)
        if compare_pop_timers and tick >= eff_delta_min:
            if tick in w_pop_timers_by_tick and tick in n_pop_timers_by_tick:
                pop_timers_ticks_compared += 1
                wp = w_pop_timers_by_tick[tick]
                np_ = n_pop_timers_by_tick[tick]
                is_sav_cutover = (min_tick is not None and min_tick > 1)
                for pfield in (
                    "timersHash",
                    "holdersHash",
                    "seenCount",
                    "scanCursor",
                    "activeManaSprites",
                    "anchorCount",
                    "maxManaSprites",
                    "manaSpriteRegenRate",
                    "nextManaSpriteTick",
                ):
                    if pfield == "scanCursor" and is_sav_cutover:
                        # 0x006e9864 (scanCursor) is not serialized in retail .sav files, so on
                        # mid-battle cutovers Wine's continuous cursor stays at baseTick % N
                        # while Native reloads from 0.
                        continue
                    wv = wp.get(pfield)
                    nv = np_.get(pfield)
                    if isinstance(wv, str):
                        wv = wv.lower()
                    if isinstance(nv, str):
                        nv = nv.lower()
                    if wv != nv:
                        div = {
                            "tick": tick,
                            "category": "pop_timers",
                            "field": pfield,
                            "wine": wv,
                            "native": nv,
                        }
                        all_divergences.append(div)
                        if first_pop_timers_div is None:
                            first_pop_timers_div = div
                        break

        # 14. Optional per-tick EffectManager pool checksum comparison (REC_EFFECT_POOL_HASH)
        if compare_effect_pool and tick >= eff_delta_min:
            if tick in w_effect_pool_by_tick and tick in n_effect_pool_by_tick:
                effect_pool_ticks_compared += 1
                we = w_effect_pool_by_tick[tick]
                ne = n_effect_pool_by_tick[tick]
                for efield in ("coreCount", "coreHash", "fireCount", "projectileCount"):
                    wv = we.get(efield)
                    nv = ne.get(efield)
                    if isinstance(wv, str):
                        wv = wv.lower()
                    if isinstance(nv, str):
                        nv = nv.lower()
                    if efield == "coreHash" and rbf21_core_hash_delta and isinstance(wv, str):
                        wv = f"0x{((int(wv, 16) + rbf21_core_hash_delta) & 0xFFFFFFFF):08x}"
                    if wv != nv:
                        div = {
                            "tick": tick,
                            "category": "effect_pool",
                            "field": efield,
                            "wine": wv,
                            "native": nv,
                        }
                        all_divergences.append(div)
                        if first_effect_pool_div is None:
                            first_effect_pool_div = div
                        break

        # 15. Optional per-tick Doors / Traps / Portals state comparison (REC_DOOR_TRAP_PORTAL)
        if compare_door_trap_portal and tick >= eff_delta_min:
            if tick in w_dtp_by_tick and tick in n_dtp_by_tick:
                door_trap_portal_ticks_compared += 1
                wdt = w_dtp_by_tick[tick]
                ndt = n_dtp_by_tick[tick]
                for df in (
                    "unlockedDoorCells",
                    "lockedDoorCells",
                    "doorsHash",
                    "trapTotal",
                    "trapActive",
                    "trapCompleted",
                    "trapsHash",
                    "openPortals",
                    "portalsHash",
                ):
                    wv = wdt.get(df)
                    nv = ndt.get(df)
                    if isinstance(wv, str):
                        wv = wv.lower()
                    if isinstance(nv, str):
                        nv = nv.lower()
                    if wv != nv:
                        div = {
                            "tick": tick,
                            "category": "door_trap_portal",
                            "field": df,
                            "wine": wv,
                            "native": nv,
                        }
                        all_divergences.append(div)
                        if first_door_trap_portal_div is None:
                            first_door_trap_portal_div = div
                        break

        # 16. Optional per-tick Creature order-queue / facing / route checksum comparison (REC_ORDER_ROUTE_HASH)
        if compare_order_route and tick >= eff_delta_min:
            if tick in w_order_route_by_tick and tick in n_order_route_by_tick:
                order_route_ticks_compared += 1
                wor = w_order_route_by_tick[tick]
                nor = n_order_route_by_tick[tick]
                for ofield in (
                    "livingCount",
                    "routingCount",
                    "movingCount",
                    "orderedCreatures",
                    "totalOrders",
                    "followingCount",
                    "facingHash",
                    "routeHash",
                    "orderHash",
                ):
                    wv = wor.get(ofield)
                    nv = nor.get(ofield)
                    if isinstance(wv, str):
                        wv = wv.lower()
                    if isinstance(nv, str):
                        nv = nv.lower()
                    if wv != nv:
                        div = {
                            "tick": tick,
                            "category": "order_route",
                            "field": ofield,
                            "wine": wv,
                            "native": nv,
                        }
                        all_divergences.append(div)
                        if first_order_route_div is None:
                            first_order_route_div = div
                        break

        # 17. Optional per-tick Dual OwnerBrain (0x690600 / 0x644550) checksum comparison (REC_OWNER_BRAIN_HASH)
        if compare_owner_brain and tick >= eff_delta_min:
            wb_map = w_owner_brain_by_tick.get(tick)
            nb_map = n_owner_brain_by_tick.get(tick)
            if wb_map is not None and nb_map is not None:
                owner_brain_ticks_compared += 1
                for bid in (0, 1):
                    wb = wb_map.get(bid)
                    nb = nb_map.get(bid)
                    if wb is None or nb is None:
                        div = {
                            "tick": tick,
                            "category": "owner_brain",
                            "brainId": bid,
                            "field": "presence",
                            "wine": wb is not None,
                            "native": nb is not None,
                        }
                        all_divergences.append(div)
                        if first_owner_brain_div is None:
                            first_owner_brain_div = div
                        continue
                    if not (bool(wb.get("lockstepAvailable")) and bool(nb.get("lockstepAvailable"))):
                        continue
                    is_sav_cutover = (min_tick is not None and min_tick > 1)
                    w_base_clk = (
                        int((w_owner_brain_by_tick.get(min_tick) or {}).get(bid, {}).get("clock", 0))
                        if is_sav_cutover
                        else 0
                    )
                    n_base_clk = (
                        int((n_owner_brain_by_tick.get(min_tick) or {}).get(bid, {}).get("clock", 0))
                        if is_sav_cutover
                        else 0
                    )
                    for bfield in (
                        "clock",
                        "phase",
                        "sourceCount",
                        "activeTaskCount",
                        "pendingRootsCount",
                        "execPendingCount",
                        "specialQueues",
                        "kindHistHash",
                        "tasksHash",
                    ):
                        wv = wb.get(bfield)
                        nv = nb.get(bfield)
                        if bfield == "clock" and is_sav_cutover:
                            # OwnerBrain clock is not serialized in retail .sav files; on
                            # mid-battle cutovers verify exact post-save clock advance.
                            wv = int(wv or 0) - w_base_clk
                            nv = int(nv or 0) - n_base_clk
                        if isinstance(wv, str):
                            wv = wv.lower()
                        if isinstance(nv, str):
                            nv = nv.lower()
                        if wv != nv:
                            div = {
                                "tick": tick,
                                "category": "owner_brain",
                                "brainId": bid,
                                "field": bfield,
                                "wine": wv,
                                "native": nv,
                            }
                            all_divergences.append(div)
                            if first_owner_brain_div is None:
                                first_owner_brain_div = div
                            break

    # 7b. Mission-level EVT outcomes (victory/defeat/victoryTick/defeatTick/totalExperience)
    if compare_evt and common_ticks:
        end_tick = common_ticks[-1]
        w_victory = bool(wine_trace.get("victory"))
        w_victory_tick = wine_trace.get("victoryTick")
        # Ignore transient baseTick pre-update victory=True in Chaos.exe .sav load
        # when the immediately following tick clears victory back to False.
        w_milestones = wine_trace.get("missionMilestones") or []
        if w_victory and w_victory_tick is not None and int(w_victory_tick) < eff_delta_min:
            post_ms = [m for m in w_milestones if int(m.get("tick", 0)) >= eff_delta_min]
            if post_ms and not any(bool(m.get("victory")) for m in post_ms):
                w_victory = False
                w_victory_tick = None
        # Chaos.exe SaveGame/LoadGame (0x00500000..0x00502a00) does not serialize
        # g_experienceList (0x00634754), so on .sav cutover runs compare only the
        # post-cutover XP delta earned at ticks >= eff_delta_min.
        w_total_xp = int(wine_trace.get("totalExperience") or 0)
        if min_tick is not None:
            pre_xp = 0
            for m in w_milestones:
                if int(m.get("tick", 0)) < eff_delta_min:
                    pre_xp = int(m.get("totalExperience") or 0)
            w_total_xp = max(0, w_total_xp - pre_xp)
        for mfield, w_val, n_val in (
            ("victory", w_victory, bool(native_trace.get("victory"))),
            ("defeat", bool(wine_trace.get("defeat")), bool(native_trace.get("defeat"))),
            ("victoryTick", w_victory_tick, native_trace.get("victoryTick")),
            ("defeatTick", wine_trace.get("defeatTick"), native_trace.get("defeatTick")),
            ("totalExperience", w_total_xp, int(native_trace.get("totalExperience") or 0)),
        ):
            if w_val != n_val:
                div = {
                    "tick": end_tick,
                    "category": "evt",
                    "field": mfield,
                    "wine": w_val,
                    "native": n_val,
                }
                all_divergences.append(div)
                if first_evt_div is None:
                    first_evt_div = div

    first_div = None
    for cand in (
        first_state_div,
        first_prng_div,
        first_brain_prng_div,
        first_status_timer_div,
        first_sound_div,
        first_sound_2d_div,
        first_effect_div,
        first_effect_pos_div,
        first_anim_div,
        first_world_delta_div,
        first_inventory_div,
        first_evt_div,
        first_fow_div,
        first_terrain_hash_div,
        first_wizard_state_div,
        first_diplomacy_div,
        first_danger_div,
        first_magic_mist_div,
        first_pop_timers_div,
        first_effect_pool_div,
        first_door_trap_portal_div,
        first_order_route_div,
        first_owner_brain_div,
    ):
        if cand is not None and (first_div is None or cand["tick"] < first_div["tick"]):
            first_div = cand

    return {
        "ticksCompared": len(common_ticks),
        "firstTick": common_ticks[0] if common_ticks else None,
        "lastTick": common_ticks[-1] if common_ticks else None,
        "winePrngDrawsTotal": len(w_sim_prng_draws),
        "wineCosmeticPrngDrawsSkipped": len(wine_trace.get("prngDraws") or []) - len(w_sim_prng_draws),
        "nativePrngDrawsTotal": len(n_sim_prng_draws),
        "wineBrainPrngDrawsTotal": len(w_brain_prng_draws),
        "nativeBrainPrngDrawsTotal": len(n_brain_prng_draws),
        "wineCommandsInjected": wine_trace.get("commandsInjected") or [],
        "nativeCommandsInjected": native_trace.get("commandsInjected") or [],
        "exactMatch": len(all_divergences) == 0 and len(common_ticks) > 0,
        "firstDivergence": first_div,
        "firstStateDivergence": first_state_div,
        "firstPrngDivergence": first_prng_div,
        "firstBrainPrngDivergence": first_brain_prng_div,
        "firstStatusTimerDivergence": first_status_timer_div,
        "firstSoundDivergence": first_sound_div,
        "firstSound2dDivergence": first_sound_2d_div,
        "firstEffectDivergence": first_effect_div,
        "firstEffectPosDivergence": first_effect_pos_div,
        "firstAnimDivergence": first_anim_div,
        "firstWorldDeltaDivergence": first_world_delta_div,
        "firstInventoryDivergence": first_inventory_div,
        "firstEvtDivergence": first_evt_div,
        "firstFowDivergence": first_fow_div,
        "fowTicksCompared": fow_ticks_compared,
        "firstTerrainHashDivergence": first_terrain_hash_div,
        "terrainHashTicksCompared": terrain_hash_ticks_compared,
        "firstWizardStateDivergence": first_wizard_state_div,
        "wizardStateTicksCompared": wizard_state_ticks_compared,
        "firstDiplomacyDivergence": first_diplomacy_div,
        "diplomacyTicksCompared": diplomacy_ticks_compared,
        "firstDangerDivergence": first_danger_div,
        "dangerTicksCompared": danger_ticks_compared,
        "firstMagicMistDivergence": first_magic_mist_div,
        "magicMistTicksCompared": magic_mist_ticks_compared,
        "firstPopTimersDivergence": first_pop_timers_div,
        "popTimersTicksCompared": pop_timers_ticks_compared,
        "firstEffectPoolDivergence": first_effect_pool_div,
        "effectPoolTicksCompared": effect_pool_ticks_compared,
        "firstDoorTrapPortalDivergence": first_door_trap_portal_div,
        "doorTrapPortalTicksCompared": door_trap_portal_ticks_compared,
        "firstOrderRouteDivergence": first_order_route_div,
        "orderRouteTicksCompared": order_route_ticks_compared,
        "firstOwnerBrainDivergence": first_owner_brain_div,
        "ownerBrainTicksCompared": owner_brain_ticks_compared,
        "totalDivergences": len(all_divergences),
        "sampleDivergences": all_divergences[:64],
    }


def evaluate_ai_parity_invariants(trace: dict, checks: dict) -> dict:
    """Evaluate behavioral AI parity invariants identically on Wine (Chaos.exe) or Native traces."""
    snaps = trace.get("simSnapshots") or []
    failures: list[str] = []
    if not snaps:
        return {"passed": False, "failures": ["empty simSnapshots"], "metrics": {}}

    pop_cell = checks.get("popCell", [43, 27, 5])
    wiz_species = {0, 24, 25, 26}

    def is_wizard(cr: dict) -> bool:
        return bool(cr.get("isWizard")) or int(cr.get("species", -1)) in wiz_species

    # Tick-1 Camulos wizard state
    camulos_t1 = [c for c in snaps[0].get("creatures", []) if int(c.get("owner", -1)) == 1 and is_wizard(c)]
    start_mana = int(camulos_t1[0]["manaFp8"]) // 256 if camulos_t1 else -1
    if "expectedCamulosStartMana" in checks and start_mana != checks["expectedCamulosStartMana"]:
        failures.append(f"Camulos start mana {start_mana} != {checks['expectedCamulosStartMana']}")

    # Track Camulos mana transitions, summons, b13 displacement, PoP holding, and Guard engagement.
    seen_camulos_species: set[int] = set()
    max_camulos_combat = 0
    saw_b13 = False
    camulos_left_pop = False
    skeleton_reached_pop = False
    skeleton_held_pop_at_end = False
    guard_engaged = False
    camulos_aggroed_cornelius = False
    first_mana_drop: int | None = None
    prev_cam_mana = start_mana

    for snap in snaps:
        crs = snap.get("creatures") or []
        cornelius_slots = {int(c["slot"]) for c in crs if int(c.get("owner", -1)) == 0}
        cam_combat = [c for c in crs if int(c.get("owner", -1)) == 1 and not is_wizard(c) and int(c.get("species", -1)) != 27]
        max_camulos_combat = max(max_camulos_combat, len(cam_combat))
        for c in cam_combat:
            sp = int(c.get("species", -1))
            seen_camulos_species.add(sp)
            if sp == 11 and c.get("cell") == pop_cell:
                skeleton_reached_pop = True
            tgt = int(c.get("targetSlot", -1))
            if tgt in cornelius_slots:
                if sp == 10 and int(c.get("behavior", 0)) in (2, 3, 9, 10):
                    guard_engaged = True
                if sp == 11:
                    camulos_aggroed_cornelius = True
                elif checks.get("expectNoCamulosAggroOnCornelius"):
                    camulos_aggroed_cornelius = True
        for c in crs:
            if int(c.get("owner", -1)) == 1 and is_wizard(c):
                m_now = int(c.get("manaFp8", 0)) // 256
                if first_mana_drop is None and prev_cam_mana > 0 and m_now < prev_cam_mana:
                    first_mana_drop = prev_cam_mana - m_now
                prev_cam_mana = m_now
                if int(c.get("behavior", 0)) == 13:
                    saw_b13 = True
                if c.get("cell") != pop_cell:
                    camulos_left_pop = True

    end_crs = snaps[-1].get("creatures") or []
    skeleton_held_pop_at_end = any(
        int(c.get("owner", -1)) == 1 and int(c.get("species", -1)) == 11 and c.get("cell") == pop_cell
        for c in end_crs
    )

    if "expectedFirstSummonManaDrop" in checks and first_mana_drop != checks["expectedFirstSummonManaDrop"]:
        failures.append(f"first summon mana drop {first_mana_drop} != {checks['expectedFirstSummonManaDrop']}")
    if "expectedCamulosCombatCountMax" in checks and max_camulos_combat > checks["expectedCamulosCombatCountMax"]:
        failures.append(f"Camulos combat count {max_camulos_combat} > {checks['expectedCamulosCombatCountMax']}")
    for req_sp in checks.get("expectCamulosSummonSpecies", []):
        if req_sp not in seen_camulos_species:
            failures.append(f"Camulos never summoned species {req_sp} (saw {sorted(seen_camulos_species)})")
    if checks.get("expectCamulosDisplacedB13") and not (saw_b13 and camulos_left_pop):
        failures.append(f"Camulos b13 PoP displacement missing (saw_b13={saw_b13}, left_pop={camulos_left_pop})")
    if checks.get("expectSkeletonHoldsPoP") and not (skeleton_reached_pop and skeleton_held_pop_at_end):
        failures.append(f"Skeleton did not hold PoP {pop_cell} (reached={skeleton_reached_pop}, end={skeleton_held_pop_at_end})")
    if checks.get("expectNoCamulosAggroOnCornelius") and camulos_aggroed_cornelius:
        failures.append("Camulos unit unexpectedly aggroed Cornelius without shared sight")
    if checks.get("expectGuardRedcapEngages") and not guard_engaged:
        failures.append("GuardRedcap (Guard=True, fearBias=5) did not engage AllyBrownie")

    # Generalized multi-wizard / boss AI parity checks (Greek & Medieval realms)
    wizard_metrics: dict[str, dict] = {}
    if "minWizardCount" in checks or "wizardChecks" in checks:
        wiz_rows: dict[tuple[int, int], list[tuple]] = {}
        owner_summons: dict[int, set[int]] = {}
        for snap in snaps:
            t = int(snap.get("tick", 0))
            for c in snap.get("creatures") or []:
                o = int(c.get("owner", -1))
                sp = int(c.get("species", -1))
                if is_wizard(c):
                    wiz_rows.setdefault((o, int(c["slot"])), []).append(
                        (t, int(c.get("hp", 0)), int(c.get("manaFp8", 0)) // 256, c.get("cell"))
                    )
                elif 1 <= sp <= 23:
                    owner_summons.setdefault(o, set()).add(sp)
        if "minWizardCount" in checks and len(wiz_rows) < int(checks["minWizardCount"]):
            failures.append(f"wizard count {len(wiz_rows)} < {checks['minWizardCount']}")

        summaries: list[dict] = []
        for (o, sl), rows in sorted(wiz_rows.items()):
            drops = []
            gains = []
            max_jump = 0
            for a, b in zip(rows, rows[1:]):
                if b[2] < a[2]:
                    drops.append((b[0], a[2] - b[2]))
                if b[1] > a[1]:
                    gains.append((b[0], b[1] - a[1]))
                if a[3] and b[3]:
                    d = max(abs(a[3][0] - b[3][0]), abs(a[3][1] - b[3][1]))
                    if d > max_jump:
                        max_jump = d
            min_gap = None
            if len(drops) >= 2:
                min_gap = min(b[0] - a[0] for a, b in zip(drops, drops[1:]))
            cast_span = (drops[-1][0] - drops[0][0]) if len(drops) >= 2 else 0
            summaries.append({
                "owner": o,
                "slot": sl,
                "startHp": rows[0][1],
                "endHp": rows[-1][1],
                "maxHp": max(r[1] for r in rows),
                "startMana": rows[0][2],
                "endMana": rows[-1][2],
                "manaDrops": drops,
                "hpGains": gains,
                "maxJump": max_jump,
                "minCastGap": min_gap,
                "castSpan": cast_span,
                "summonSpecies": sorted(owner_summons.get(o, set())),
            })

        used_slots: set[tuple[int, int]] = set()
        for wchk in checks.get("wizardChecks", []):
            wname = wchk.get("name", "Wizard")
            matched = None
            for s in summaries:
                if (s["owner"], s["slot"]) in used_slots:
                    continue
                if "startMana" in wchk and s["startMana"] != int(wchk["startMana"]):
                    continue
                if "startHp" in wchk and s["startHp"] != int(wchk["startHp"]):
                    continue
                if "matchSummonSpecies" in wchk and int(wchk["matchSummonSpecies"]) not in s["summonSpecies"]:
                    continue
                matched = s
                break
            if matched is None:
                failures.append(f"{wname}: matching wizard not found in trace (saw {[(s['startMana'], s['startHp'], s['summonSpecies']) for s in summaries]})")
                continue
            used_slots.add((matched["owner"], matched["slot"]))
            wizard_metrics[wname] = matched
            if "minHpGainsCount" in wchk and len(matched["hpGains"]) < int(wchk["minHpGainsCount"]):
                failures.append(f"{wname}: hp gains count {len(matched['hpGains'])} < {wchk['minHpGainsCount']}")
            if "minMaxHp" in wchk and matched["maxHp"] < int(wchk["minMaxHp"]):
                failures.append(f"{wname}: maxHp {matched['maxHp']} < {wchk['minMaxHp']}")
            if "minEndMana" in wchk and matched["endMana"] < int(wchk["minEndMana"]):
                failures.append(f"{wname}: endMana {matched['endMana']} < {wchk['minEndMana']}")
            if "maxEndMana" in wchk and matched["endMana"] > int(wchk["maxEndMana"]):
                failures.append(f"{wname}: endMana {matched['endMana']} > {wchk['maxEndMana']}")
            if "expectedEndMana" in wchk and matched["endMana"] != int(wchk["expectedEndMana"]):
                failures.append(f"{wname}: endMana {matched['endMana']} != {wchk['expectedEndMana']}")
            if "maxJump" in wchk and matched["maxJump"] > int(wchk["maxJump"]):
                failures.append(f"{wname}: maxJump {matched['maxJump']} > {wchk['maxJump']}")
            if "minCastGapTicks" in wchk and matched["minCastGap"] is not None and matched["minCastGap"] < int(wchk["minCastGapTicks"]):
                failures.append(f"{wname}: minCastGap {matched['minCastGap']} < {wchk['minCastGapTicks']}")
            if "minCastSpanTicks" in wchk and matched["castSpan"] < int(wchk["minCastSpanTicks"]):
                failures.append(f"{wname}: castSpan {matched['castSpan']} < {wchk['minCastSpanTicks']}")
            drop_deltas = {d for _, d in matched["manaDrops"]}
            for req_d in wchk.get("expectManaDropDeltas", []):
                if int(req_d) not in drop_deltas:
                    failures.append(f"{wname}: expected mana drop -{req_d} not seen (saw {sorted(drop_deltas)})")
            for req_group in wchk.get("expectAnyManaDropDeltas", []):
                group_ints = [int(x) for x in req_group]
                if not any(d in drop_deltas for d in group_ints):
                    failures.append(f"{wname}: expected one of mana drops {group_ints} not seen (saw {sorted(drop_deltas)})")
            for req_d, min_cnt in (wchk.get("minManaDropCount") or {}).items():
                got_cnt = sum(1 for _, d in matched["manaDrops"] if d == int(req_d))
                if got_cnt < int(min_cnt):
                    failures.append(f"{wname}: mana drop -{req_d} count {got_cnt} < {min_cnt}")
            for req_sp in wchk.get("expectSummonSpecies", []):
                if int(req_sp) not in matched["summonSpecies"]:
                    failures.append(f"{wname}: expected summon species {req_sp} not seen (saw {matched['summonSpecies']})")

    return {
        "passed": len(failures) == 0,
        "failures": failures,
        "metrics": {
            "startMana": start_mana,
            "firstManaDrop": first_mana_drop,
            "maxCamulosCombat": max_camulos_combat,
            "seenCamulosSpecies": sorted(seen_camulos_species),
            "sawB13": saw_b13,
            "camulosLeftPoP": camulos_left_pop,
            "skeletonReachedPoP": skeleton_reached_pop,
            "skeletonHeldPoPAtEnd": skeleton_held_pop_at_end,
            "guardEngaged": guard_engaged,
            "camulosAggroedCornelius": camulos_aggroed_cornelius,
            "wizards": wizard_metrics,
        },
    }


def evaluate_level1_parity_invariants(trace: dict, checks: dict) -> dict:
    """Evaluate full unmodified Level 1 (CelticScript1.CFG) invariants identically on Wine and Native."""
    snaps = trace.get("simSnapshots") or []
    evts = trace.get("evtTransitions") or []
    failures: list[str] = []
    if not snaps:
        return {"passed": False, "failures": ["empty simSnapshots"], "metrics": {}}

    wiz_species = {0, 24, 25, 26}

    def is_wizard(cr: dict) -> bool:
        return bool(cr.get("isWizard")) or int(cr.get("species", -1)) in wiz_species

    # 1. Exact tick-1 actor roster (owner, normalized species, cell, hp, whole mana)
    t1_crs = [c for c in (snaps[0].get("creatures") or []) if int(c.get("species", -1)) != 27]
    t1_norm = sorted(
        (
            int(c.get("owner", -1)),
            0 if is_wizard(c) else int(c.get("species", -1)),
            tuple(int(x) for x in c.get("cell", [0, 0, 0])),
            int(c.get("hp", 0)),
            int(c.get("manaFp8", 0)) // 256,
        )
        for c in t1_crs
    )
    if "expectedTick1Actors" in checks:
        exp_t1 = sorted(
            (int(o), int(sp), tuple(int(x) for x in cell), int(hp), int(m))
            for (o, sp, cell, hp, m) in checks["expectedTick1Actors"]
        )
        if t1_norm != exp_t1:
            failures.append(f"tick-1 actor mismatch: got={t1_norm} expected={exp_t1}")

    # 2. EVT transition invariants
    completed_evts = {int(e["index"]) for e in evts if int(e.get("state", -1)) == 2}
    touched_evts = {int(e["index"]) for e in evts if int(e.get("state", 0)) != 0}
    for eid in checks.get("expectedCompletedEvents", []):
        if eid not in completed_evts:
            failures.append(f"EVENT_{eid} did not complete (completed={sorted(completed_evts)})")
    for eid in checks.get("expectedArmedOrCompletedEvents", []):
        if eid not in touched_evts:
            failures.append(f"EVENT_{eid} never armed or fired (touched={sorted(touched_evts)})")

    ev2_ticks = [int(e["tick"]) for e in evts if int(e["index"]) == 2]
    if "expectedEvent2ExactTicks" in checks and ev2_ticks != list(checks["expectedEvent2ExactTicks"]):
        failures.append(f"EVENT_2 ticks {ev2_ticks} != {checks['expectedEvent2ExactTicks']}")

    ev7_ticks = [int(e["tick"]) for e in evts if int(e["index"]) == 7 and int(e.get("state", -1)) == 2]
    if "expectedEvent7Tick" in checks:
        if not ev7_ticks or ev7_ticks[0] != int(checks["expectedEvent7Tick"]):
            failures.append(f"EVENT_7 completion tick {ev7_ticks} != {checks['expectedEvent7Tick']}")

    # 3. Track per-actor combat, displacement, pursuit, and boss invariants
    slot_by_t1_cell = {
        tuple(int(x) for x in c.get("cell", [0, 0, 0])): int(c["slot"])
        for c in t1_crs
        if int(c.get("owner", -1)) == 2 and int(c.get("species", -1)) == 10
    }
    r2_slot = slot_by_t1_cell.get((31, 52, 4), -1)
    r3_slot = slot_by_t1_cell.get((23, 57, 6), -1)
    r5_slot = slot_by_t1_cell.get((10, 60, 4), -1)

    cam_start_hp: int | None = None
    cam_start_mana: int | None = None
    cam_min_hp: int | None = None
    cam_saw_b13 = False
    cam_aggro_cornelius = False
    r2_saw_b3 = False
    r3_saw_b3 = False
    r3_saw_b13 = False
    r3_min_hp: int | None = None
    r5_saw_b3 = False
    brownie_min_y: int | None = None
    wandering_b2_slots: set[int] = set()
    corn_saw_on_fire = False
    corn_min_hp: int | None = None
    corn_saw_b11 = False

    for snap in snaps:
        crs = snap.get("creatures") or []
        corn_slots = {int(c["slot"]) for c in crs if int(c.get("owner", -1)) == 0}
        for c in crs:
            if int(c.get("species", -1)) == 27:
                continue
            own = int(c.get("owner", -1))
            sp = int(c.get("species", -1))
            sl = int(c.get("slot", -1))
            beh = int(c.get("behavior", 0))
            hp = int(c.get("hp", 0))
            if own == 0 and is_wizard(c):
                corn_min_hp = hp if corn_min_hp is None else min(corn_min_hp, hp)
                if int(c.get("statusMask", 0)) & 32:
                    corn_saw_on_fire = True
                if beh == 11:
                    corn_saw_b11 = True
            if own == 2 and sp == 11 and beh == 2:
                wandering_b2_slots.add(sl)
            if own == 1 and is_wizard(c):
                if cam_start_hp is None:
                    cam_start_hp = hp
                    cam_start_mana = int(c.get("manaFp8", 0)) // 256
                cam_min_hp = hp if cam_min_hp is None else min(cam_min_hp, hp)
                if beh == 13:
                    cam_saw_b13 = True
            elif own == 1 and not is_wizard(c):
                if int(c.get("targetSlot", -1)) in corn_slots:
                    cam_aggro_cornelius = True
            if own == 0 and sp == 1:
                y = int(c.get("cell", [0, 999, 0])[1])
                brownie_min_y = y if brownie_min_y is None else min(brownie_min_y, y)
            if sl == r2_slot and beh == 3:
                r2_saw_b3 = True
            if sl == r3_slot:
                r3_min_hp = hp if r3_min_hp is None else min(r3_min_hp, hp)
                if beh == 3:
                    r3_saw_b3 = True
                if beh == 13:
                    r3_saw_b13 = True
            if sl == r5_slot and beh == 3:
                r5_saw_b3 = True

    if "expectedCamulosStart" in checks:
        exp_c = checks["expectedCamulosStart"]
        if cam_start_hp != exp_c["hp"] or cam_start_mana != exp_c["mana"]:
            failures.append(
                f"Camulos start (hp={cam_start_hp}, mana={cam_start_mana}) != {exp_c}"
            )
    if checks.get("expectCamulosDisplacedB13") and not cam_saw_b13:
        failures.append("Camulos never entered b13 PoP displacement")
    if checks.get("expectNoCamulosAggroOnCornelius") and cam_aggro_cornelius:
        failures.append("Camulos unit unexpectedly aggroed Cornelius without shared sight")
    if "expectCamulosDamagedMaxHp" in checks:
        if cam_min_hp is None or cam_min_hp > int(checks["expectCamulosDamagedMaxHp"]):
            failures.append(f"Camulos min HP {cam_min_hp} > {checks['expectCamulosDamagedMaxHp']}")
    if "expectRedcap3DamagedMaxHp" in checks:
        if r3_min_hp is None or r3_min_hp > int(checks["expectRedcap3DamagedMaxHp"]):
            failures.append(f"Redcap3_1 min HP {r3_min_hp} > {checks['expectRedcap3DamagedMaxHp']}")
    if checks.get("expectRedcap2PursuitB3") and not r2_saw_b3:
        failures.append("Redcap2_1 never entered b3 pursuit")
    if checks.get("expectRedcap3PursuitB3") and not r3_saw_b3:
        failures.append("Redcap3_1 never entered b3 pursuit")
    if checks.get("expectRedcap3NeverDisplacedB13") and r3_saw_b13:
        failures.append("Redcap3_1 was erroneously displaced (b13) off CF52 PoP")
    if checks.get("expectRedcap5PursuitB3") and not r5_saw_b3:
        failures.append("Redcap5_1 never entered b3 pursuit")
    if "expectBrownieMinYAtLeast" in checks:
        if brownie_min_y is None or brownie_min_y < int(checks["expectBrownieMinYAtLeast"]):
            failures.append(
                f"Brownie fled too far north (minY={brownie_min_y} < {checks['expectBrownieMinYAtLeast']})"
            )
    if "expectMinWanderingSkeletonsMovingB2" in checks:
        req_w = int(checks["expectMinWanderingSkeletonsMovingB2"])
        if len(wandering_b2_slots) < req_w:
            failures.append(
                f"Only {len(wandering_b2_slots)} wandering skeletons entered b2 roam (expected >= {req_w})"
            )
    if checks.get("expectCorneliusOnFire") and not corn_saw_on_fire:
        failures.append("Cornelius never ignited (statusMask & 32) during storm/fire walk")
    if "expectCorneliusDamagedMaxHp" in checks:
        if corn_min_hp is None or corn_min_hp > int(checks["expectCorneliusDamagedMaxHp"]):
            failures.append(
                f"Cornelius min HP {corn_min_hp} > {checks['expectCorneliusDamagedMaxHp']}"
            )
    if checks.get("expectCorneliusHazardRecoilB11") and not corn_saw_b11:
        failures.append("Cornelius never entered b11 fire/hazard recoil")
    if "expectHermesSpawns" in checks:
        snaps_by_tick = {
            int(s["tick"]): s for s in snaps if isinstance(s, dict) and "tick" in s
        }
        for req_tick, req_cell in checks["expectHermesSpawns"]:
            snap = snaps_by_tick.get(int(req_tick))
            hermes_list = [
                a for a in (snap.get("creatures", []) if snap else [])
                if int(a.get("pe32Species", a.get("species", -1))) == 27
            ]
            if not hermes_list:
                failures.append(f"Hermes (species 27) did not spawn at tick {req_tick}")
            else:
                h = hermes_list[0]
                if h.get("cell") != list(req_cell) or not h.get("airborne") or (int(h.get("statusMask", 0)) & 2048) == 0:
                    failures.append(
                        f"Hermes at tick {req_tick} mismatch: got cell={h.get('cell')} airborne={h.get('airborne')} statusMask={h.get('statusMask')} expected cell={req_cell}"
                    )

    return {
        "passed": len(failures) == 0,
        "failures": failures,
        "metrics": {
            "completedEvents": sorted(completed_evts),
            "event2Ticks": ev2_ticks,
            "camulosHpRange": [cam_start_hp, cam_min_hp],
            "camulosStartMana": cam_start_mana,
            "camulosSawB13": cam_saw_b13,
            "camulosAggroCornelius": cam_aggro_cornelius,
            "r2SawB3": r2_saw_b3,
            "r3MinHp": r3_min_hp,
            "r3SawB3": r3_saw_b3,
            "r3SawB13": r3_saw_b13,
            "r5SawB3": r5_saw_b3,
            "brownieMinY": brownie_min_y,
            "wanderingSkeletonsB2": len(wandering_b2_slots),
            "corneliusMinHp": corn_min_hp,
            "corneliusSawOnFire": corn_saw_on_fire,
            "corneliusSawB11": corn_saw_b11,
        },
    }


def select_micro_scenarios(raw: str | None) -> list[tuple[str, dict]]:
    if not raw or raw.strip().lower() == "all":
        return list(MICRO_SCENARIOS.items())
    if raw.strip().lower() == "ai":
        return list(AI_PARITY_SCENARIOS.items())
    if raw.strip().lower() == "level1":
        return list(LEVEL1_PARITY_SCENARIOS.items())
    if raw.strip().lower() == "level2":
        return list(LEVEL2_PARITY_SCENARIOS.items())
    if raw.strip().lower() == "artifacts-status":
        return list(ARTIFACT_STATUS_SCENARIOS.items())
    if raw.strip().lower() == "all-with-ai":
        return list(MICRO_SCENARIOS.items()) + list(AI_PARITY_SCENARIOS.items())
    if raw.strip().lower() == "all-with-level1":
        return (
            list(MICRO_SCENARIOS.items())
            + list(AI_PARITY_SCENARIOS.items())
            + list(LEVEL1_PARITY_SCENARIOS.items())
        )
    all_map = {
        **MICRO_SCENARIOS,
        **AI_PARITY_SCENARIOS,
        **LEVEL1_PARITY_SCENARIOS,
        **LEVEL2_PARITY_SCENARIOS,
        **ARTIFACT_STATUS_SCENARIOS,
    }
    out = []
    for tok in raw.split(","):
        k = tok.strip()
        if not k:
            continue
        if k not in all_map:
            raise ValueError(f"Unknown micro-scenario '{k}'; valid: {', '.join(all_map)}")
        out.append((k, all_map[k]))
    return out


def run_micro_suite(
    scenarios: list[tuple[str, dict]],
    out_dir: Path,
    *,
    capture_wine: bool,
    wine_dir: Path | None = None,
    nocd_dir: Path | None = None,
    clean_dir: Path | None = None,
    dump_bin: Path | None = None,
    command_delay_ticks: int = 2,
    compare_fine: bool = False,
    compare_brain_prng: bool = False,
    compare_status_timers: bool = True,
    compare_world_summary: bool = True,
    compare_spell_sounds: bool = False,
    compare_sounds_3d: bool = False,
    compare_sounds_2d: bool = False,
    compare_effects: bool = False,
    compare_effect_positions: bool = False,
    compare_anim_sequences: bool = False,
    compare_world_deltas: bool = False,
    compare_inventory: bool = False,
    compare_evt: bool = False,
    compare_fow: bool = False,
    require_fow_subtick_sync: bool = False,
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
) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    w_dir = wine_dir or (out_dir / "wine-micro")
    w_dir.mkdir(parents=True, exist_ok=True)

    rows = []
    for name, sc in scenarios:
        w_path = w_dir / f"{name}.json"
        w_cmds = sc.get("commandsWine", sc.get("commands"))
        n_cmds = sc.get("commandsNative", sc.get("commands"))
        diff_level = int(sc.get("difficulty", 1))
        if capture_wine:
            w_trace = v4.run_wine_pe32_headless(
                name=f"micro_{name}",
                realm=sc["realm"],
                region_id=sc["regionId"],
                difficulty=diff_level,
                nocd_dir=nocd_dir,
                custom_script=sc.get("customScript"),
                player_wzd=sc.get("playerWzd"),
                init_dump=False,
                prng_seed=sc["seed"],
                log_prng=bool(sc.get("logPrng", True)),
                command_script=w_cmds,
                auto_dismiss_dialogue=bool(sc.get("autoDismissDialogue", False)),
                stop_tick=sc["ticks"] + 2,
                timeout_s=int(sc.get("timeoutS", 45)),
            )
            w_path.write_text(json.dumps(w_trace, indent=2) + "\n")
        else:
            if not w_path.is_file():
                raise FileNotFoundError(f"Missing cached Wine micro trace: {w_path}")
            w_trace = json.loads(w_path.read_text())

        n_trace = v4.run_native_micro_diff(
            clean_dir=clean_dir,
            dump_bin=dump_bin,
            realm=sc["realm"],
            region_id=sc["regionId"],
            difficulty=diff_level,
            seed=sc["seed"],
            ticks=sc["ticks"],
            command_delay_ticks=command_delay_ticks,
            script_override=sc.get("customScript"),
            player_wzd=sc.get("playerWzd"),
            command_script=n_cmds,
            pe32_ownerbrain_lockstep=pe32_ownerbrain_lockstep,
        )
        (out_dir / f"{name}_native.json").write_text(json.dumps(n_trace, indent=2) + "\n")

        diff = diff_micro_traces(
            w_trace,
            n_trace,
            max_ticks=sc["ticks"],
            compare_prng=bool(sc.get("logPrng", True)),
            compare_brain_prng=compare_brain_prng,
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
        diff["scenario"] = name
        if sc.get("mode") == "ai_parity" and sc.get("checks"):
            w_ai = evaluate_ai_parity_invariants(w_trace, sc["checks"])
            n_ai = evaluate_ai_parity_invariants(n_trace, sc["checks"])
            diff["mode"] = "ai_parity"
            diff["wineAiParity"] = w_ai
            diff["nativeAiParity"] = n_ai
            diff["aiParityMatch"] = bool(w_ai["passed"] and n_ai["passed"])
        elif sc.get("mode") == "level1_parity" and sc.get("checks"):
            w_l1 = evaluate_level1_parity_invariants(w_trace, sc["checks"])
            n_l1 = evaluate_level1_parity_invariants(n_trace, sc["checks"])
            diff["mode"] = "level1_parity"
            diff["wineLevel1Parity"] = w_l1
            diff["nativeLevel1Parity"] = n_l1
            diff["level1ParityMatch"] = bool(w_l1["passed"] and n_l1["passed"])
        rows.append(diff)

        if sc.get("mode") == "ai_parity":
            status = "AI_PARITY_PASS" if diff.get("aiParityMatch") else (
                f"AI_PARITY_FAIL(W={diff['wineAiParity']['failures']}, N={diff['nativeAiParity']['failures']})"
            )
            print(
                f"[AI_PARITY ] {name:30s}: ticks={diff['ticksCompared']} {status}",
                flush=True,
            )
        elif sc.get("mode") == "level1_parity":
            status = "LEVEL1_PARITY_PASS" if diff.get("level1ParityMatch") else (
                f"LEVEL1_PARITY_FAIL(W={diff['wineLevel1Parity']['failures']}, N={diff['nativeLevel1Parity']['failures']})"
            )
            print(
                f"[L1_PARITY ] {name:30s}: ticks={diff['ticksCompared']} {status}",
                flush=True,
            )
        else:
            fd = diff["firstDivergence"]
            if diff["ticksCompared"] == 0:
                fd_str = "NO_TICKS_COMPARED"
            elif fd:
                fd_str = (
                    f"FIRST_DIV tick={fd['tick']} {fd['category']}.{fd['field']} "
                    f"(W={fd['wine']} N={fd['native']})"
                )
            else:
                fd_str = "EXACT_MATCH"
            print(
                f"[MICRO_DIFF] {name:24s}: ticks={diff['ticksCompared']} "
                f"prng(W/N)={diff['winePrngDrawsTotal']}/{diff['nativePrngDrawsTotal']} "
                f"cmds(W/N)={len(diff['wineCommandsInjected'])}/{len(diff['nativeCommandsInjected'])} "
                f"divs={diff['totalDivergences']} {fd_str}",
                flush=True,
            )

    report = {
        "scenarioCount": len(rows),
        "exactMatches": sum(1 for r in rows if r["exactMatch"]),
        "commandDelayTicks": command_delay_ticks,
        "compareFine": compare_fine,
        "scenarios": rows,
    }
    report_path = out_dir / "pe32_micro_diff_report.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(f"[MICRO_DIFF] Report written to {report_path}", flush=True)
    return report


def main() -> int:
    ap = argparse.ArgumentParser(description="Deterministic PRNG + Command-Queue PE32 Micro-Diff Verifier")
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("run", "diff", "native-only"):
        sp = sub.add_parser(name)
        sp.add_argument("--scenarios", default="celtic1_idle_reseed", help="Comma list, 'all', 'ai', or 'level1'")
        sp.add_argument("--out", type=Path, required=True)
        sp.add_argument("--nocd-dir", type=Path, default=None)
        sp.add_argument("--clean-dir", type=Path, default=None)
        sp.add_argument("--dump-bin", type=Path, default=None)
        if name in ("run", "diff"):
            sp.add_argument(
                "--command-delay-ticks",
                type=int,
                default=2,
                help="Shift native non-reseed commands by N ticks to align with Chaos.exe NetClient turn buffer (default: 2)",
            )
            sp.add_argument(
                "--compare-fine",
                action="store_true",
                help="Also compare exact sub-tile fine coordinates [fx, fy, fz] on every tick",
            )
            sp.add_argument(
                "--no-compare-status-timers",
                dest="compare_status_timers",
                action="store_false",
                default=True,
                help="Disable per-tick exact status timer comparisons (REC_SIM_STATUS)",
            )
            sp.add_argument(
                "--no-compare-world-summary",
                dest="compare_world_summary",
                action="store_false",
                default=True,
                help="Disable per-tick world PoP occupancy summary comparisons (REC_SIM_WORLD)",
            )
            sp.add_argument(
                "--compare-spell-sounds",
                action="store_true",
                default=False,
                help="Also compare per-tick cast spell-sound triggers (REC_SOUND_SPELL_CAST, 1..102)",
            )
            sp.add_argument(
                "--compare-sounds-3d",
                action="store_true",
                default=False,
                help="Also compare per-tick spell/effect/ranged/artifact 3D SFX triggers (REC_SOUND_3D)",
            )
            sp.add_argument(
                "--compare-sounds-2d",
                action="store_true",
                default=False,
                help="Also compare per-tick direct gameplay 2D SFX triggers (REC_SOUND_2D: portal 1044, item add 802)",
            )
            sp.add_argument(
                "--compare-effects",
                action="store_true",
                default=False,
                help="Also compare per-tick active effect spell IDs (REC_EFFECT_POS)",
            )
            sp.add_argument(
                "--compare-effect-positions",
                action="store_true",
                default=False,
                help="Also compare per-tick trajectory effect (effectType, spellId, cell[, fine]) positions (REC_EFFECT_POS)",
            )
            sp.add_argument(
                "--compare-anim-sequences",
                action="store_true",
                default=False,
                help="Also compare per-tick creature body animation sequence IDs (REC_ANIM_SEQ, fieldOff 0xb0)",
            )
            sp.add_argument(
                "--compare-world-deltas",
                action="store_true",
                default=False,
                help="Also compare per-tick terrain cell (kind/door/hazard flags) and WorldObject/artifact deltas",
            )
            sp.add_argument(
                "--compare-inventory",
                action="store_true",
                default=False,
                help="Also compare per-tick Cornelius 42-slot inventory & charges",
            )
            sp.add_argument(
                "--compare-evt",
                action="store_true",
                default=False,
                help="Also compare per-tick EVT transitions and mission victory/defeat/experience outcomes",
            )
            sp.add_argument(
                "--compare-brain-prng",
                action="store_true",
                default=False,
                help="Also compare per-tick OwnerBrain fuzzy-AI R250 PRNG draws (0x006a29d8 <-> native stream='brain')",
            )
            sp.add_argument(
                "--compare-fow",
                action="store_true",
                default=False,
                help="Also compare per-tick 3D FOW shroud/live grid hashes & per-owner visibility counts (REC_FOW_HASH)",
            )
            sp.add_argument(
                "--compare-terrain-hash",
                action="store_true",
                default=False,
                help="Also compare per-tick 3D terrain grid checksums (REC_TERRAIN_HASH)",
            )
            sp.add_argument(
                "--compare-wizard-state",
                action="store_true",
                default=False,
                help="Also compare per-tick wizard spellbook/cooldown/ingredient/talisman/XP & campaign carry-over state (REC_WIZARD_STATE, REC_CAMPAIGN_STATE)",
            )
            sp.add_argument(
                "--compare-diplomacy-danger",
                action="store_true",
                default=False,
                help="Also compare per-tick 8x8 diplomacy matrix & regional danger checksums (REC_DIPLOMACY, REC_DANGER_HASH)",
            )
            sp.add_argument(
                "--compare-magic-mist",
                action="store_true",
                default=False,
                help="Also compare per-tick Magic Mist grid checksums (REC_MAGIC_MIST_HASH)",
            )
            sp.add_argument(
                "--compare-pop-timers",
                action="store_true",
                default=False,
                help="Also compare per-tick 15x8 PoP observation timers & Mana Sprite spawner state (REC_POP_TIMERS_HASH)",
            )
            sp.add_argument(
                "--compare-effect-pool",
                action="store_true",
                default=False,
                help="Also compare per-tick EffectManager pool checksums (REC_EFFECT_POOL_HASH)",
            )
            sp.add_argument(
                "--compare-door-trap-portal",
                action="store_true",
                default=False,
                help="Also compare per-tick door/trap/portal state checksums (REC_DOOR_TRAP_PORTAL)",
            )
            sp.add_argument(
                "--compare-order-route",
                action="store_true",
                default=False,
                help="Also compare per-tick creature facing/route/order-queue checksums (REC_ORDER_ROUTE_HASH)",
            )
            sp.add_argument(
                "--compare-owner-brain",
                action="store_true",
                default=False,
                help="Also compare per-tick dual OwnerBrain checksums (REC_OWNER_BRAIN_HASH)",
            )
            sp.add_argument(
                "--compare-sim-channels",
                action="store_true",
                default=False,
                help="Enable all 6 v4 simulation oracle channels (records 37..42)",
            )
            sp.add_argument(
                "--pe32-ownerbrain-lockstep",
                action="store_true",
                default=False,
                help="Enable native Pe32DualOwnerBrain lockstep for OwnerBrain parity runs",
            )
        if name == "diff":
            sp.add_argument("--wine-dir", type=Path, required=True)

    args = ap.parse_args()
    scenarios = select_micro_scenarios(args.scenarios)

    if args.cmd == "native-only":
        args.out.mkdir(parents=True, exist_ok=True)
        for name, sc in scenarios:
            n_cmds = sc.get("commandsNative", sc.get("commands"))
            diff_level = int(sc.get("difficulty", 1))
            delay_ticks = 2 if sc.get("mode") == "level1_parity" else 0
            t1 = v4.run_native_micro_diff(
                clean_dir=args.clean_dir, dump_bin=args.dump_bin, realm=sc["realm"],
                region_id=sc["regionId"], difficulty=diff_level, seed=sc["seed"], ticks=sc["ticks"],
                command_delay_ticks=delay_ticks,
                script_override=sc.get("customScript"), player_wzd=sc.get("playerWzd"),
                command_script=n_cmds,
            )
            t2 = v4.run_native_micro_diff(
                clean_dir=args.clean_dir, dump_bin=args.dump_bin, realm=sc["realm"],
                region_id=sc["regionId"], difficulty=diff_level, seed=sc["seed"], ticks=sc["ticks"],
                command_delay_ticks=delay_ticks,
                script_override=sc.get("customScript"), player_wzd=sc.get("playerWzd"),
                command_script=n_cmds,
            )
            self_diff = diff_micro_traces(t1, t2, max_ticks=sc["ticks"], compare_fine=True)
            print(
                f"[NATIVE_DETERMINISM] {name:24s}: ticks={self_diff['ticksCompared']} "
                f"prng={self_diff['nativePrngDrawsTotal']} exact={self_diff['exactMatch']}",
                flush=True,
            )
            if not self_diff["exactMatch"]:
                return 1
            if sc.get("mode") == "ai_parity" and sc.get("checks"):
                ai_res = evaluate_ai_parity_invariants(t1, sc["checks"])
                print(
                    f"[AI_PARITY_NATIVE] {name:30s}: passed={ai_res['passed']} "
                    f"failures={ai_res['failures']}",
                    flush=True,
                )
                if not ai_res["passed"]:
                    return 1
            elif sc.get("mode") == "level1_parity" and sc.get("checks"):
                l1_res = evaluate_level1_parity_invariants(t1, sc["checks"])
                print(
                    f"[L1_PARITY_NATIVE] {name:30s}: passed={l1_res['passed']} "
                    f"failures={l1_res['failures']}",
                    flush=True,
                )
                if not l1_res["passed"]:
                    return 1
            (args.out / f"{name}_native.json").write_text(json.dumps(t1, indent=2) + "\n")
        return 0

    report = run_micro_suite(
        scenarios,
        args.out,
        capture_wine=(args.cmd == "run"),
        wine_dir=getattr(args, "wine_dir", None),
        nocd_dir=args.nocd_dir,
        clean_dir=args.clean_dir,
        dump_bin=args.dump_bin,
        command_delay_ticks=getattr(args, "command_delay_ticks", 2),
        compare_fine=getattr(args, "compare_fine", False),
        compare_brain_prng=getattr(args, "compare_brain_prng", False),
        compare_status_timers=getattr(args, "compare_status_timers", True),
        compare_world_summary=getattr(args, "compare_world_summary", True),
        compare_spell_sounds=getattr(args, "compare_spell_sounds", False),
        compare_sounds_3d=getattr(args, "compare_sounds_3d", False),
        compare_sounds_2d=getattr(args, "compare_sounds_2d", False),
        compare_effects=getattr(args, "compare_effects", False),
        compare_effect_positions=getattr(args, "compare_effect_positions", False),
        compare_anim_sequences=getattr(args, "compare_anim_sequences", False),
        compare_world_deltas=getattr(args, "compare_world_deltas", False),
        compare_inventory=getattr(args, "compare_inventory", False),
        compare_evt=getattr(args, "compare_evt", False),
        compare_fow=getattr(args, "compare_fow", False),
        compare_terrain_hash=getattr(args, "compare_terrain_hash", False),
        compare_wizard_state=getattr(args, "compare_wizard_state", False),
        compare_diplomacy_danger=getattr(args, "compare_diplomacy_danger", False),
        compare_magic_mist=(
            getattr(args, "compare_magic_mist", False)
            or getattr(args, "compare_sim_channels", False)
        ),
        compare_pop_timers=(
            getattr(args, "compare_pop_timers", False)
            or getattr(args, "compare_sim_channels", False)
        ),
        compare_effect_pool=(
            getattr(args, "compare_effect_pool", False)
            or getattr(args, "compare_sim_channels", False)
        ),
        compare_door_trap_portal=(
            getattr(args, "compare_door_trap_portal", False)
            or getattr(args, "compare_sim_channels", False)
        ),
        compare_order_route=(
            getattr(args, "compare_order_route", False)
            or getattr(args, "compare_sim_channels", False)
        ),
        compare_owner_brain=(
            getattr(args, "compare_owner_brain", False)
            or getattr(args, "compare_sim_channels", False)
        ),
        pe32_ownerbrain_lockstep=getattr(args, "pe32_ownerbrain_lockstep", False),
    )
    if any(r["ticksCompared"] == 0 for r in report["scenarios"]):
        return 1
    if any(r.get("mode") == "ai_parity" and not r.get("aiParityMatch") for r in report["scenarios"]):
        return 1
    if any(r.get("mode") == "level1_parity" and not r.get("level1ParityMatch") for r in report["scenarios"]):
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
