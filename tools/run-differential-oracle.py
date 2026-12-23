#!/usr/bin/env python3
"""Automated Differential Oracle comparing Chaos.exe (Wine) vs pure-native (mnm-native).

Workflows:
  1. capture-wine : Cross-compile MnmOracle.dll, stage disposable Chaos.exe with
                    passive Effect::SetType + PlaySound* + World::Update hooks,
                    run targeted scenarios live in Wine under isolated Xvfb (with
                    parallel workers and reflinked pre-warmed Wine prefix), and
                    save golden screenshots + decoded JSON traces under
                    working/oracle-goldens/.
  2. diff         : Capture matched pure-native scenarios via
                    pure-native-campaign-auditor --oracle-capture, diff PE32 Effect
                    IDs (0..88), randomized-group-aware Sound IDs, RGB/luminance
                    palette metrics, and composite a side-by-side Chaos.exe vs
                    mnm-native contact sheet PNG + JSON report.
  3. run          : Run capture-wine followed immediately by diff.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import configparser
import ctypes as c
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time

REPO = Path(__file__).resolve().parents[1]
MAIN_REPO = Path("/home/hoff/swdev/magic_and_mayhem_mod")
EXPECTED_NOCD_SHA256 = "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"

# Exact verified Chaos.exe (40209ca7) hook sites and prologue bytes (v4: 8 hooks)
ORACLE_HOOKS = (
    ("World::Update", 0x0046AFC0, bytes.fromhex("83ec74535556")),
    ("Effect::SetType", 0x00494AB0, bytes.fromhex("8b44240481ec4c010000")),
    ("SoundManager::PlaySoundId", 0x0056F000, bytes.fromhex("53558be95657")),
    ("PlaySpellCastSound", 0x00571180, bytes.fromhex("8b442404c705903d6f0000000000")),
    ("PlaySound3D", 0x00571310, bytes.fromhex("a1b4016b0053")),
    ("Animation::StartSequence", 0x00464CB0, bytes.fromhex("8b4424045356")),
    ("R250::Seed", 0x0054E170, bytes.fromhex("558bec8b4508")),
    ("R250::Next", 0x0054E200, bytes.fromhex("8b01568b148540b95e00")),
)

# Record kinds matching runtime/differential-oracle/oracle_observer.c
REC_INIT = 1
REC_WORLD_TICK = 2
REC_EFFECT_SET_TYPE = 3
REC_SOUND_2D = 4
REC_SOUND_SPELL_CAST = 5
REC_SOUND_3D = 6
REC_ANIM_SEQ = 7
REC_EFFECT_POS = 8
REC_CAMERA_DIALOGUE = 9
REC_SIM_WORLD = 10
REC_SIM_WIZARD = 11
REC_SIM_CREATURE = 12
REC_SIM_STATUS = 13

SIM_STATUS_BIT_NAMES = (
    (1 << 0, "invisibility"),
    (1 << 1, "ironSkin"),
    (1 << 2, "bloodLust"),
    (1 << 3, "earthbind"),
    (1 << 4, "pestilence"),
    (1 << 5, "onFire"),
    (1 << 6, "haste"),
    (1 << 7, "slow"),
    (1 << 8, "fear"),
    (1 << 9, "lucifer"),
    (1 << 10, "levitate"),
    (1 << 11, "stone"),
    (1 << 12, "poison"),
)

TIMED_STATUS_FIELDS = (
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
)

ANIM_OWNER_KIND_NAMES = {
    0: "other",
    1: "creature",
    2: "effect",
}

# PE32 effect types whose trajectories should travel / arc across the playfield
PROJECTILE_EFFECT_TYPES = {1, 2, 3, 5, 6, 7, 30, 35}

# Default relative tick offsets for multi-frame filmstrips & animated GIFs.
DEFAULT_FILMSTRIP_OFFSETS = (0, 3, 6, 10, 16, 25)

# Sounds that belong purely to menu/UI navigation before gameplay begins
MENU_UI_SOUNDS = {800, 801, 802, 803, 804, 805, 806, 807, 808, 809, 810, 811, 812, 830, 831, 832, 833, 1000}

SCRIPT_SUMMON_RANGE = """\r
[EVENT_1]\r
COMMENT = Oracle summon at range: launch Brownie (TrapSpell=1) THROWCAST orb from Cornelius area\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 1\r
TimeElapsed = 5\r
TrapTargetLocation = CF50 Redcap1_1\r
TrapSpell = 1\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = LOCATION\r
"""

SCRIPT_LIGHTNING_CURE = """\r
[EVENT_1]\r
COMMENT = Oracle lightning+cure: deploy target at CF50 Redcap1_1\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = BoltTarget\r
DeploymentType = LOCATION\r
DeploymentLocation = CF50 Redcap1_1\r
DeployedArmy = Wandering\r
Temporary = True\r
CreatureType = 21\r
InitialHealth = 150\r
\r
[EVENT_2]\r
COMMENT = Oracle lightning: strike BoltTarget (TrapSpell=72)\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 1\r
TimeElapsed = 5\r
TrapTargetCharacter = BoltTarget\r
TrapSpell = 72\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = CHARACTER\r
\r
[EVENT_3]\r
COMMENT = Oracle cure: heal Cornelius (TrapSpell=41)\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 1\r
TimeElapsed = 11\r
TrapTargetCharacter = Cornelius\r
TrapSpell = 41\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = CHARACTER\r
"""

SCRIPT_GOOEY_BLOB = """\r
[EVENT_1]\r
COMMENT = Oracle gooey blob: deploy target at CF50 Redcap1_1\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = BlobTarget\r
DeploymentType = LOCATION\r
DeploymentLocation = CF50 Redcap1_1\r
DeployedArmy = Wandering\r
Temporary = True\r
CreatureType = 10\r
InitialHealth = 80\r
\r
[EVENT_2]\r
COMMENT = Oracle gooey blob: throw Gooey Blob (TrapSpell=33, ANI_27 orb -> spreading blob)\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 1\r
TimeElapsed = 5\r
TrapTargetCharacter = BlobTarget\r
TrapSpell = 33\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = CHARACTER\r
"""

SCRIPT_TOTEM_SUBVERSION = """\r
[EVENT_1]\r
COMMENT = Oracle totem+subversion: deploy enemy Redcap at CF50 Redcap1_1\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = SubvertTarget\r
DeploymentType = LOCATION\r
DeploymentLocation = CF50 Redcap1_1\r
DeployedArmy = Wandering\r
Temporary = True\r
CreatureType = 10\r
InitialHealth = 90\r
\r
[EVENT_2]\r
COMMENT = Oracle totem: cast Totem of Life (TrapSpell=69)\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 1\r
TimeElapsed = 5\r
TrapTargetLocation = CF50 Redcap1_1\r
TrapSpell = 69\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = LOCATION\r
\r
[EVENT_3]\r
COMMENT = Oracle subversion: cast Subversion (TrapSpell=54) on Redcap\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 1\r
TimeElapsed = 11\r
TrapTargetCharacter = SubvertTarget\r
TrapSpell = 54\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = CHARACTER\r
"""

SCRIPT_TELEPORT = """\r
[EVENT_1]\r
COMMENT = Oracle teleport: cast Teleport (TrapSpell=55) toward CF50 Redcap1_1\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 1\r
TimeElapsed = 7\r
TrapTargetCharacter = Cornelius\r
TrapSpell = 55\r
SourceLocation = CF50 Redcap1_1\r
TrapTarget = CHARACTER\r
"""

SCRIPT_HERMES_DIALOGUE = """\r
[EVENT_1]\r
COMMENT = Oracle Hermes dialogue: opening Hermes arrival, perched card, and post-OK fly-off\r
Valid = True\r
EventType = DIALOGUE\r
NumberOfActions = 1\r
TimeElapsed = 4\r
SpeakingCharacter = Hermes\r
SpeechLocation = CF50 Redcap1_1\r
ScrollType = 4\r
Portrait = Hermes\r
Illuminate = True\r
SpeakerName = Hermes\r
Speech = Watch carefully as I land and take off again.\r
"""

SCRIPT_DOOR_PORTAL = """\r
[EVENT_1]\r
COMMENT = Oracle door+portal: open exit portal near Cornelius\r
Valid = True\r
EventType = PORTAL\r
NumberOfActions = 1\r
TimeElapsed = 7\r
PortalPosition = CHARACTER\r
PortalCharacter = Cornelius\r
"""

# Targeted disposable Chaos.exe EVT scripts (authentic plain-text .CFG syntax
# executed natively by unmodified Chaos.exe's EVT VM in disposable staging).
SCRIPT_MELEE_FIGHT = """\r
[EVENT_1]\r
COMMENT = Oracle melee fight: deploy friendly Brownie beside Cornelius\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = OracleBrownie\r
DeploymentType = CHARACTER\r
DeployNextToCharacter = Cornelius\r
DeployedArmy = Cornelius\r
Temporary = True\r
CreatureType = 1\r
\r
[EVENT_2]\r
COMMENT = Oracle melee fight: deploy hostile Redcap beside Cornelius\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = OracleRedcap\r
DeploymentType = LOCATION\r
DeploymentLocation = CF50 Redcap1_1\r
DeployedArmy = Wandering\r
Temporary = True\r
CreatureType = 10\r
InitialHealth = 80\r
\r
[EVENT_3]\r
COMMENT = Oracle melee fight: order Brownie to attack Redcap\r
Valid = True\r
EventType = COMMAND\r
NumberOfActions = 1\r
TimeElapsed = 4\r
CommandCharacter = OracleBrownie\r
DestinationType = CHARACTER\r
TargetCharacter = OracleRedcap\r
Rating = 100\r
\r
[EVENT_4]\r
COMMENT = Oracle melee fight: order Redcap to attack Brownie\r
Valid = True\r
EventType = COMMAND\r
NumberOfActions = 1\r
TimeElapsed = 4\r
CommandCharacter = OracleRedcap\r
DestinationType = CHARACTER\r
TargetCharacter = OracleBrownie\r
Rating = 100\r
"""

SCRIPT_RANGED_VOLLEY = """\r
[EVENT_1]\r
COMMENT = Oracle ranged volley: deploy friendly Elf archer beside Cornelius\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = OracleElf\r
DeploymentType = CHARACTER\r
DeployNextToCharacter = Cornelius\r
DeployedArmy = Cornelius\r
Temporary = True\r
CreatureType = 3\r
\r
[EVENT_2]\r
COMMENT = Oracle ranged volley: deploy hostile Redcap at CF50 Redcap1_1\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = OracleTarget\r
DeploymentType = LOCATION\r
DeploymentLocation = CF50 Redcap1_1\r
DeployedArmy = Wandering\r
Temporary = True\r
CreatureType = 10\r
InitialHealth = 90\r
\r
[EVENT_3]\r
COMMENT = Oracle ranged volley: order Elf to shoot target\r
Valid = True\r
EventType = COMMAND\r
NumberOfActions = 1\r
TimeElapsed = 4\r
CommandCharacter = OracleElf\r
DestinationType = CHARACTER\r
TargetCharacter = OracleTarget\r
Rating = 100\r
"""

SCRIPT_FIREBALL_IMPACT = """\r
[EVENT_1]\r
COMMENT = Oracle fireball: deploy sturdy target at CF50 Redcap1_1\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = FireballTarget\r
DeploymentType = LOCATION\r
DeploymentLocation = CF50 Redcap1_1\r
DeployedArmy = Wandering\r
Temporary = True\r
CreatureType = 21\r
InitialHealth = 140\r
\r
[EVENT_2]\r
COMMENT = Oracle fireball: launch Fireball volley (TrapSpell=71)\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 3\r
TimeElapsed = 6\r
PostPause = 8\r
TrapTargetCharacter = FireballTarget\r
TrapSpell = 71\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = CHARACTER\r
"""

SCRIPT_BURY_TERRAIN = """\r
[EVENT_1]\r
COMMENT = Oracle bury: deploy target at CF50 Redcap1_1\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = BuryTarget\r
DeploymentType = LOCATION\r
DeploymentLocation = CF50 Redcap1_1\r
DeployedArmy = Wandering\r
Temporary = True\r
CreatureType = 10\r
InitialHealth = 60\r
\r
[EVENT_2]\r
COMMENT = Oracle bury: trigger TrapSpell=38 (Bury terrain crater)\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 1\r
TimeElapsed = 8\r
TrapTargetCharacter = BuryTarget\r
TrapSpell = 38\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = CHARACTER\r
"""

SCRIPT_POP_CHARGE = """\r
[EVENT_1]\r
COMMENT = Oracle PoP charge: deploy friendly Brownie directly on CF52 PoP\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = PoPCharger\r
DeploymentType = LOCATION\r
DeploymentLocation = CF52 PoP\r
DeployedArmy = Cornelius\r
Temporary = True\r
CreatureType = 1\r
\r
[EVENT_2]\r
COMMENT = Oracle PoP charge: scroll camera to CF52 PoP\r
Valid = True\r
EventType = DIALOGUE\r
NumberOfActions = 1\r
TimeElapsed = 6\r
SpeakingCharacter = Hermes\r
SpeechLocation = CF52 PoP\r
ScrollType = 4\r
Portrait = Hermes\r
Illuminate = True\r
DontScrollBack = True\r
SpeakerName = Hermes\r
Speech = Charging Place of Power.\r
"""

SCRIPT_SWIMMING_WATER = """\r
[EVENT_1]\r
COMMENT = Oracle swimming/water: deploy Crocodile swimmer near Cornelius\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = OracleCroc\r
DeploymentType = CHARACTER\r
DeployNextToCharacter = Cornelius\r
DeployedArmy = Cornelius\r
Temporary = True\r
CreatureType = 17\r
"""

SCRIPT_WIZARD_DEATH = """\r
[EVENT_1]\r
COMMENT = Oracle wizard death: lethal Lightning + Fireball strike on Cornelius\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 12\r
TimeElapsed = 5\r
PostPause = 2\r
TrapTargetCharacter = Cornelius\r
TrapSpell = 72\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = CHARACTER\r
\r
[EVENT_2]\r
COMMENT = Oracle wizard death: companion Fireball strike on Cornelius\r
Valid = True\r
EventType = TRAP\r
NumberOfActions = 8\r
TimeElapsed = 6\r
PostPause = 2\r
TrapTargetCharacter = Cornelius\r
TrapSpell = 71\r
SourceLocation = CF50 Fireball Source\r
TrapTarget = CHARACTER\r
"""

# Non-TRAP multi-wizard deployment: spawns enemy wizard Camulos across the clearing
# from Cornelius so both wizards duel via real interactive inputs and wizard AI.
SCRIPT_MULTI_WIZARD = """\r
[EVENT_1]\r
COMMENT = Oracle multi-wizard combat: deploy rival wizard Camulos near Cornelius\r
Valid = True\r
EventType = DEPLOYMENT\r
NumberOfActions = 1\r
DeployedCharacter = Camulos\r
DeploymentType = LOCATION\r
DeploymentLocation = CF50 Redcap1_1\r
DeployedArmy = Camulos\r
Temporary = False\r
Wizard = True\r
InitialMana = 200\r
"""

# Complete catalog of targeted multi-frame parity scenarios:
# 18 scripted/baseline scenarios + 7 real-input interactive player journeys.
ORACLE_SCENARIOS = [
    {
        "name": "celtic1_opening",
        "realm": "Celtic",
        "regionId": 1,
        "minTicks": 4,
        "heroFrameIndex": 4,
        "alsoCaptureRoofCut": True,
    },
    {
        "name": "celtic1_roof_cut",
        "realm": "Celtic",
        "regionId": 1,
        "derivedFrom": "celtic1_opening",
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_summon_range",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_SUMMON_RANGE,
        "minTicks": 4,
        "heroFrameIndex": 2,
    },
    {
        "name": "celtic1_fireball_impact",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_FIREBALL_IMPACT,
        "minTicks": 5,
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_lightning_cure",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_LIGHTNING_CURE,
        "minTicks": 4,
        "heroFrameIndex": 2,
    },
    {
        "name": "celtic1_bury_terrain",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_BURY_TERRAIN,
        "minTicks": 6,
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_gooey_blob",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_GOOEY_BLOB,
        "minTicks": 4,
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_totem_subversion",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_TOTEM_SUBVERSION,
        "minTicks": 4,
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_teleport",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_TELEPORT,
        "minTicks": 4,
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_hermes_dialogue",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_HERMES_DIALOGUE,
        "minTicks": 3,
        "captureMode": "hermes_dialogue",
        "heroFrameIndex": 2,
    },
    {
        "name": "celtic1_melee_fight",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_MELEE_FIGHT,
        "minTicks": 5,
        "heroFrameIndex": 4,
    },
    {
        "name": "celtic1_ranged_volley",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_RANGED_VOLLEY,
        "minTicks": 5,
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_pop_charge",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_POP_CHARGE,
        "minTicks": 5,
        "heroFrameIndex": 4,
    },
    {
        "name": "celtic1_swimming_water",
        "realm": "Medieval",
        "regionId": 1,
        "swapRegionFrom": ("Realms/Medieval/Medieval.cfg", 1, None),
        "customScript": SCRIPT_SWIMMING_WATER,
        "minTicks": 4,
        "heroFrameIndex": 4,
    },
    {
        "name": "celtic1_door_portal",
        "realm": "Celtic",
        "regionId": 3,
        "swapRegionFrom": ("Realms/Celtic/Celtic.cfg", 3, None),
        "customScript": SCRIPT_DOOR_PORTAL,
        "minTicks": 4,
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_wizard_death",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_WIZARD_DEATH,
        "minTicks": 4,
        "heroFrameIndex": 2,
    },
    {
        "name": "greek1_palette",
        "realm": "Greek",
        "regionId": 1,
        "swapRegionFrom": ("Realms/Greek/Greek.cfg", 1, "Realms/Greek/GreekScript1.CFG"),
        "minTicks": 4,
        "heroFrameIndex": 3,
    },
    {
        "name": "medieval1_palette",
        "realm": "Medieval",
        "regionId": 1,
        "swapRegionFrom": ("Realms/Medieval/Medieval.cfg", 1, "Realms/Medieval/MedievalScript1.CFG"),
        "minTicks": 4,
        "heroFrameIndex": 3,
    },
    {
        "name": "celtic1_player_journey",
        "realm": "Celtic",
        "regionId": 1,
        "minTicks": 4,
        "captureMode": "player_journey",
        "interactive": True,
        "heroFrameIndex": 2,
    },
    {
        "name": "tutorial_island_20s",
        "realm": "Celtic",
        "regionId": 9,
        "swapRegionFrom": ("Realms/Celtic/Celtic.cfg", 9, "Realms/Celtic/CelticScript9.CFG"),
        "minTicks": 3,
        "captureMode": "tutorial_island_20s",
        "interactive": True,
        "heroFrameIndex": 4,
    },
    {
        "name": "celtic1_playthrough_20s",
        "realm": "Celtic",
        "regionId": 1,
        "minTicks": 4,
        "captureMode": "celtic1_playthrough_20s",
        "interactive": True,
        "heroFrameIndex": 5,
    },
    {
        "name": "celtic1_spell_cast_cancel",
        "realm": "Celtic",
        "regionId": 1,
        "minTicks": 4,
        "captureMode": "spell_cast_cancel",
        "interactive": True,
        "heroFrameIndex": 2,
    },
    {
        "name": "celtic1_pause_menu_save_load",
        "realm": "Celtic",
        "regionId": 1,
        "minTicks": 4,
        "captureMode": "pause_menu_save_load",
        "interactive": True,
        "heroFrameIndex": 2,
    },
    {
        "name": "celtic1_camera_rotation",
        "realm": "Celtic",
        "regionId": 1,
        "minTicks": 4,
        "captureMode": "camera_rotation",
        "interactive": True,
        "heroFrameIndex": 2,
    },
    {
        "name": "multi_wizard_combat",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_MULTI_WIZARD,
        "minTicks": 4,
        "captureMode": "multi_wizard_combat",
        "interactive": True,
        "heroFrameIndex": 5,
    },
]


# Curated visual/rendering/HUD/audio/UX smoke subset.
# Use tools/verify-pe32-init-parity.py and tools/verify-pe32-micro-diff.py for
# exhaustive deterministic simulation parity instead of expanding this filmstrip list.
VISUAL_SMOKE_SCENARIOS = frozenset({
    "celtic1_opening",
    "celtic1_roof_cut",
    "celtic1_hermes_dialogue",
    "greek1_palette",
    "medieval1_palette",
    "celtic1_camera_rotation",
    "celtic1_pause_menu_save_load",
})


def is_interactive_scenario(sc: dict) -> bool:
    return bool(sc.get("interactive"))


def select_scenarios(
    scenarios: list[dict], suite: str = "all", requested: str | None = None
) -> list[dict]:
    """Filter ORACLE_SCENARIOS by suite ('all'|'interactive'|'scripted'|'visual-smoke') and optional CSV names."""
    suite_norm = (suite or "all").strip().lower()
    if suite_norm not in ("all", "interactive", "scripted", "visual-smoke"):
        raise ValueError(f"Unsupported suite filter: {suite}")
    wanted = None
    if requested and requested.strip().lower() != "all":
        wanted = {s.strip().lower() for s in requested.split(",") if s.strip()}

    out = []
    for sc in scenarios:
        interactive = is_interactive_scenario(sc)
        if suite_norm == "interactive" and not interactive:
            continue
        if suite_norm == "scripted" and interactive:
            continue
        if suite_norm == "visual-smoke" and sc["name"].lower() not in VISUAL_SMOKE_SCENARIOS:
            continue
        if wanted is not None:
            names_here = {sc["name"].lower()}
            if sc.get("alsoCaptureRoofCut"):
                names_here.add("celtic1_roof_cut")
            if not (names_here & wanted):
                continue
        out.append(sc)
    return out


def find_main_repo() -> Path:
    if (REPO / "original").is_dir():
        return REPO
    try:
        out = subprocess.check_output(
            ["git", "-C", str(REPO), "worktree", "list", "--porcelain"],
            text=True,
        )
        for line in out.splitlines():
            if line.startswith("worktree "):
                cand = Path(line.split(" ", 1)[1].strip())
                if (cand / "original").is_dir():
                    return cand
    except Exception:
        pass
    if (MAIN_REPO / "original").is_dir():
        return MAIN_REPO
    return REPO


def verify_originals():
    main = find_main_repo()
    subprocess.run([str(main / "tools/original-manifest.sh"), "verify"], check=True)


def load_module(name: str, rel_path: str):
    spec = importlib.util.spec_from_file_location(name, REPO / rel_path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def resolve_media_dir(explicit: Path | None, subdir: str) -> Path:
    if explicit is not None:
        return explicit.resolve()
    for base in (REPO, MAIN_REPO):
        cand = base / "working" / subdir
        if cand.is_dir():
            return cand.resolve()
    raise FileNotFoundError(f"Could not locate working/{subdir}")


def read_pe_sections(exe_bytes: bytes):
    pe = struct.unpack_from("<I", exe_bytes, 0x3C)[0]
    nsec = struct.unpack_from("<H", exe_bytes, pe + 6)[0]
    optsz = struct.unpack_from("<H", exe_bytes, pe + 20)[0]
    secs = []
    for i in range(nsec):
        o = pe + 24 + optsz + i * 40
        vs, va, rs, ro = struct.unpack_from("<IIII", exe_bytes, o + 8)
        secs.append((va + 0x400000, vs, ro, rs))
    return secs


def va_to_off(secs, va: int) -> int:
    for sva, svs, sro, srs in secs:
        if sva <= va < sva + max(svs, srs):
            return sro + (va - sva)
    raise ValueError(f"VA 0x{va:08x} outside PE sections")


def verify_hook_prologues(exe_path: Path) -> dict:
    data = exe_path.read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    if digest != EXPECTED_NOCD_SHA256:
        raise ValueError(f"Chaos.exe SHA-256 mismatch: {digest} != {EXPECTED_NOCD_SHA256}")
    secs = read_pe_sections(data)
    verified = {}
    for name, va, expected in ORACLE_HOOKS:
        off = va_to_off(secs, va)
        actual = data[off : off + len(expected)]
        if actual != expected:
            raise ValueError(f"Prologue mismatch at {name} (0x{va:08x}): {actual.hex()} != {expected.hex()}")
        verified[name] = f"0x{va:08x}"
    return verified


def read_pe32_effect_names(exe_path: Path) -> dict[int, str]:
    data = exe_path.read_bytes()
    secs = read_pe_sections(data)
    base = va_to_off(secs, 0x005DC8D8)
    names = {}
    for i in range(89):
        raw = data[base + i * 50 : base + (i + 1) * 50]
        name = raw.split(b"\x00", 1)[0].decode("latin1", errors="replace").strip()
        names[i] = name or f"EFFECT_{i}"
    return names


def parse_sounds_ini(media_dir: Path) -> tuple[dict[int, str], dict[int, set[int]]]:
    """Return (id -> name, group_id -> member_ids) from Sounds/Sounds.ini."""
    ini_path = media_dir / "Sounds/Sounds.ini"
    names: dict[int, str] = {}
    groups: dict[int, set[int]] = {}
    if not ini_path.exists():
        return names, groups
    section = ""
    for line in ini_path.read_text(encoding="latin1", errors="replace").splitlines():
        s = line.split(";", 1)[0].strip()
        if not s:
            continue
        if s.startswith("[") and s.endswith("]"):
            section = s[1:-1].strip().lower()
            continue
        if "=" not in s:
            continue
        k, v = [p.strip() for p in s.split("=", 1)]
        if section == "randomised":
            if k.isdigit():
                gid = int(k)
                members = {int(tok.strip()) for tok in v.split(",") if tok.strip().isdigit()}
                if members:
                    groups[gid] = members
        else:
            if k.isdigit():
                names[int(k)] = v
    return names, groups


def _i32(val: int) -> int:
    return val - 0x100000000 if val >= 0x80000000 else val


def decode_oracle_bin(data: bytes, effect_names: dict[int, str] | None = None,
                      sound_names: dict[int, str] | None = None) -> dict:
    if len(data) < 16 or data[:8] != b"MNMORCL1":
        raise ValueError("Invalid MNMORCL1 oracle log header")
    version, rec_size = struct.unpack_from("<II", data, 8)
    if version not in (1, 2, 3, 4) or rec_size != 32:
        raise ValueError(f"Unsupported MNMORCL1 version={version} rec_size={rec_size}")
    effect_names = effect_names or {}
    sound_names = sound_names or {}

    init_info = None
    world_ticks = []
    effects = []
    sounds = []
    anim_sequences = []
    effect_trajectories = []
    camera_dialogue = []
    sim_by_tick: dict[int, dict] = {}

    def get_sim_tick(t: int) -> dict:
        entry = sim_by_tick.get(t)
        if entry is None:
            entry = {
                "tick": t,
                "maxPoP": 0,
                "totalOccupiedPoP": 0,
                "livingCount": 0,
                "activeCount": 0,
                "wizardCount": 0,
                "popByOwner": [0] * 8,
                "livingByOwner": [0] * 8,
                "wizards": [],
                "creatures": [],
                "_statusBySlot": {},
            }
            sim_by_tick[t] = entry
        return entry
    for off in range(16, len(data) - 31, 32):
        kind, tick, a, b, c_val, d, e, f = struct.unpack_from("<8I", data, off)
        if kind == REC_INIT:
            init_info = {
                "version": version,
                "installedMask": a,
                "expectedHooks": b,
                "targetBuild": f"0x{c_val:08x}",
                "tickCountMs": d,
            }
        elif kind == REC_WORLD_TICK:
            px = f & 0xFF
            py = (f >> 8) & 0xFF
            pz = (f >> 16) & 0xFF
            world_ticks.append({
                "tick": tick,
                "seq": a,
                "cameraView": b,
                "effectHighWater": c_val,
                "creatureCount": d,
                "playerHp": e,
                "playerCell": [px, py, pz],
            })
        elif kind == REC_EFFECT_SET_TYPE:
            effects.append({
                "tick": tick,
                "effectType": a,
                "effectName": effect_names.get(a, f"EFFECT_{a}"),
                "spellId": b,
                "pos": [c_val, d, e],
                "aniOrdinal": f,
            })
        elif kind == REC_SOUND_2D:
            sounds.append({
                "tick": tick,
                "site": "PlaySound2D",
                "soundId": a,
                "soundName": sound_names.get(a, f"SND_{a}"),
                "channel": b,
                "callerVa": f"0x{e:08x}",
            })
        elif kind == REC_SOUND_SPELL_CAST:
            sounds.append({
                "tick": tick,
                "site": "PlaySpellCastSound",
                "spellId": a,
                "pos": [b, c_val, d],
                "isGlobal": bool(e),
                "callerVa": f"0x{f:08x}",
            })
        elif kind == REC_SOUND_3D:
            sounds.append({
                "tick": tick,
                "site": "PlaySound3D",
                "soundId": a,
                "soundName": sound_names.get(a, f"SND_{a}"),
                "pos": [b, c_val, d],
                "dedupe": bool(e),
                "callerVa": f"0x{f:08x}",
            })
        elif kind == REC_ANIM_SEQ:
            owner_kind_id = (a >> 24) & 0xFF
            species_or_type = (a >> 16) & 0xFF
            slot = a & 0xFFFF
            anim_sequences.append({
                "tick": tick,
                "ownerKind": ANIM_OWNER_KIND_NAMES.get(owner_kind_id, f"kind_{owner_kind_id}"),
                "speciesOrType": species_or_type,
                "slot": slot,
                "sequence": b,
                "block": b >> 3,
                "dir": b & 7,
                "actionOrSpell": (c_val >> 16) & 0xFFFF,
                "flags": c_val & 0xFFFF,
                "fieldOffset": d,
                "callerVa": f"0x{e:08x}",
                "thisPtr": f"0x{f:08x}",
            })
        elif kind == REC_EFFECT_POS:
            etype = (a >> 16) & 0xFFFF
            slot = a & 0xFFFF
            effect_trajectories.append({
                "tick": tick,
                "effectType": etype,
                "effectName": effect_names.get(etype, f"EFFECT_{etype}"),
                "slot": slot,
                "spellId": b,
                "fine": [_i32(c_val), _i32(d), _i32(e)],
                "cell": [f & 0xFF, (f >> 8) & 0xFF, (f >> 16) & 0xFF],
            })
        elif kind == REC_CAMERA_DIALOGUE:
            camera_dialogue.append({
                "tick": tick,
                "column": _i32(a),
                "row": _i32(b),
                "view": c_val & 0xFF,
                "cutLevel": (c_val >> 8) & 0xFF,
                "gameMode": (c_val >> 16) & 0xFF,
                "speechActive": bool(d & 1),
                "speechClosing": bool(d & 2),
                "speechCardVisible": bool(d & 4),
                "speechEventId": e,
                "tickCountMs": f,
            })
        elif kind == REC_SIM_WORLD:
            sn = get_sim_tick(tick)
            sn["maxPoP"] = a & 0xFF
            sn["totalOccupiedPoP"] = (a >> 8) & 0xFF
            sn["livingCount"] = (a >> 16) & 0xFFFF
            sn["popByOwner"] = [
                b & 0xFF, (b >> 8) & 0xFF, (b >> 16) & 0xFF, (b >> 24) & 0xFF,
                c_val & 0xFF, (c_val >> 8) & 0xFF, (c_val >> 16) & 0xFF, (c_val >> 24) & 0xFF,
            ]
            sn["livingByOwner"] = [
                d & 0xFF, (d >> 8) & 0xFF, (d >> 16) & 0xFF, (d >> 24) & 0xFF,
                e & 0xFF, (e >> 8) & 0xFF, (e >> 16) & 0xFF, (e >> 24) & 0xFF,
            ]
            sn["activeCount"] = f & 0xFFFF
            sn["wizardCount"] = (f >> 16) & 0xFFFF
        elif kind == REC_SIM_WIZARD:
            sn = get_sim_tick(tick)
            owner_raw = (a >> 24) & 0xFF
            target_raw = (f >> 16) & 0xFFFF
            sn["wizards"].append({
                "slot": a & 0xFFFF,
                "species": (a >> 16) & 0xFF,
                "owner": -1 if owner_raw == 0xFF else owner_raw,
                "hp": b,
                "manaFp8": c_val,
                "manaWhole": c_val >> 8,
                "maxMana": d & 0xFFFF,
                "behavior": (d >> 16) & 0xFF,
                "action": (d >> 24) & 0xFF,
                "cell": [e & 0xFF, (e >> 8) & 0xFF, (e >> 16) & 0xFF],
                "onPowerPoint": bool((e >> 24) & 1),
                "magicResist": (e >> 25) & 0x7F,
                "statusMask": f & 0xFFFF,
                "targetSlot": -1 if target_raw == 0xFFFF else target_raw,
            })
        elif kind == REC_SIM_CREATURE:
            sn = get_sim_tick(tick)
            owner_raw = (a >> 24) & 0xFF
            target_raw = (e >> 16) & 0xFFFF
            sn["creatures"].append({
                "slot": a & 0xFFFF,
                "species": (a >> 16) & 0xFF,
                "owner": -1 if owner_raw == 0xFF else owner_raw,
                "hp": b & 0xFFFF,
                "behavior": (b >> 16) & 0xFF,
                "action": (b >> 24) & 0xFF,
                "cell": [c_val & 0xFF, (c_val >> 8) & 0xFF, (c_val >> 16) & 0xFF],
                "fine": [d & 0xFFFF, (d >> 16) & 0xFFFF, e & 0xFFFF],
                "onPowerPoint": bool((c_val >> 24) & 1),
                "airborne": bool((c_val >> 25) & 1),
                "isWizard": bool((c_val >> 26) & 1),
                "targetSlot": -1 if target_raw == 0xFFFF else target_raw,
                "statusMask": f & 0xFFFF,
                "primaryStatusTimer": (f >> 16) & 0xFFFF,
            })
        elif kind == REC_SIM_STATUS:
            sn = get_sim_tick(tick)
            slot = a & 0xFFFF
            stone_raw = (a >> 24) & 0xFF
            sn["_statusBySlot"][slot] = {
                "magicResist": (a >> 16) & 0xFF,
                "gorgonStone": -1 if stone_raw == 0xFF else stone_raw,
                "invisibility": b & 0xFFFF,
                "ironSkin": (b >> 16) & 0xFFFF,
                "bloodLust": c_val & 0xFFFF,
                "earthbind": (c_val >> 16) & 0xFFFF,
                "onFire": d & 0xFFFF,
                "haste": (d >> 16) & 0xFFFF,
                "slow": e & 0xFFFF,
                "fear": (e >> 16) & 0xFFFF,
                "levitate": f & 0xFFFF,
                "poison": (f >> 16) & 0xFF,
                "pestilence": bool((f >> 24) & 1),
                "lucifer": bool((f >> 25) & 1),
            }

    sim_snapshots = []
    for t in sorted(sim_by_tick.keys()):
        sn = sim_by_tick[t]
        status_by_slot = sn.pop("_statusBySlot")
        for cr in sn["creatures"]:
            sd = status_by_slot.get(cr["slot"])
            if sd is not None:
                cr["statuses"] = sd
        sim_snapshots.append(sn)

    return {
        "init": init_info,
        "worldTicks": world_ticks,
        "effects": effects,
        "sounds": sounds,
        "animSequences": anim_sequences,
        "effectTrajectories": effect_trajectories,
        "cameraDialogue": camera_dialogue,
        "simSnapshots": sim_snapshots,
    }


def canonical_sound_family(sound_id: int, groups: dict[int, set[int]]) -> int:
    """Collapse [Randomised] member WAV IDs to their parent group ID for fair diffing."""
    if sound_id in groups:
        return sound_id
    for gid, members in groups.items():
        if sound_id in members:
            return gid
    return sound_id


def diff_effects(wine_effects: list[dict], native_effects: list[dict],
                 effect_names: dict[int, str]) -> dict:
    wine_ids = {int(e["effectType"]) for e in wine_effects if 0 <= int(e["effectType"]) < 89}
    native_ids = {int(e["effectType"]) for e in native_effects if 0 <= int(e["effectType"]) < 89}
    matched = sorted(wine_ids & native_ids)
    wine_only = sorted(wine_ids - native_ids)
    native_only = sorted(native_ids - wine_ids)
    return {
        "matched": [{"id": i, "name": effect_names.get(i, f"EFFECT_{i}")} for i in matched],
        "wineOnly": [{"id": i, "name": effect_names.get(i, f"EFFECT_{i}")} for i in wine_only],
        "nativeOnly": [{"id": i, "name": effect_names.get(i, f"EFFECT_{i}")} for i in native_only],
        "wineCount": len(wine_ids),
        "nativeCount": len(native_ids),
        "matchedCount": len(matched),
    }


def diff_sounds(wine_sounds: list[dict], native_sounds: list[dict],
                sound_names: dict[int, str], groups: dict[int, set[int]],
                gameplay_only: bool = True) -> dict:
    # In Chaos.exe, every audible PlaySound3D call forwards to PlaySound2D (0x005713bd);
    # FOW- or distance-culled 3D calls never reach PlaySound2D. When real PlaySound2D
    # gameplay records are present, compare only audible PlaySound2D events so offscreen
    # culled PlaySound3D requests do not appear as phantom wineOnly audio gaps.
    has_gameplay_2d = any(
        s.get("site") == "PlaySound2D"
        and (s.get("soundId") or 0) > 0
        and (not gameplay_only or (s.get("tick", 0) > 0 and int(s.get("soundId")) not in MENU_UI_SOUNDS))
        for s in wine_sounds
    )
    wine_fams = set()
    for s in wine_sounds:
        sid = s.get("soundId")
        if sid is None or sid <= 0:
            continue
        if has_gameplay_2d and s.get("site") == "PlaySound3D":
            continue
        if gameplay_only and (s.get("tick", 0) == 0 or sid in MENU_UI_SOUNDS):
            continue
        wine_fams.add(canonical_sound_family(int(sid), groups))

    native_fams = set()
    for s in native_sounds:
        sid = s.get("soundId")
        if sid is None or sid <= 0:
            continue
        if gameplay_only and sid in MENU_UI_SOUNDS:
            continue
        native_fams.add(canonical_sound_family(int(sid), groups))

    matched = sorted(wine_fams & native_fams)
    wine_only = sorted(wine_fams - native_fams)
    native_only = sorted(native_fams - wine_fams)
    return {
        "matched": [{"id": i, "name": sound_names.get(i, f"SND_{i}")} for i in matched],
        "wineOnly": [{"id": i, "name": sound_names.get(i, f"SND_{i}")} for i in wine_only],
        "nativeOnly": [{"id": i, "name": sound_names.get(i, f"SND_{i}")} for i in native_only],
        "wineCount": len(wine_fams),
        "nativeCount": len(native_fams),
        "matchedCount": len(matched),
    }


def diff_anim_blocks(wine_anims: list[dict], native_anims: list[dict]) -> dict:
    """Compare creature/wizard/Hermes ANI block usage (sequence >> 3) between Wine and Native."""

    def collect_by_owner(rows: list[dict]) -> dict[str, set[int]]:
        out: dict[str, set[int]] = {}
        for r in rows:
            owner = str(r.get("ownerKind", "other"))
            sp = int(r.get("speciesOrType", 255))
            blk = int(r.get("block", int(r.get("sequence", 0)) >> 3))
            if owner == "creature":
                key = f"creature:{sp}"
            elif owner == "hermes":
                key = "hermes"
            elif owner == "other":
                key = "other"
            else:
                key = f"{owner}:{sp}"
            out.setdefault(key, set()).add(blk)
        return out

    w_map = collect_by_owner(wine_anims)
    n_map = collect_by_owner(native_anims)
    per_owner = {}
    matched_total = 0
    wine_only_total = 0
    native_only_total = 0
    flags = []

    for key in sorted(set(w_map.keys()) | set(n_map.keys())):
        wb = w_map.get(key, set())
        nb = n_map.get(key, set())
        m = sorted(wb & nb)
        wo = sorted(wb - nb)
        no = sorted(nb - wb)
        per_owner[key] = {"matched": m, "wineOnly": wo, "nativeOnly": no}
        if key.startswith("creature:"):
            matched_total += len(m)
            wine_only_total += len(wo)
            native_only_total += len(no)

    # Check Hermes perch/fly block parity when Hermes was recorded in native
    if "hermes" in n_map:
        # Authentic Hermes uses block 0/1 (fly) and block 36 (perched, seq 0x120..0x127)
        if 36 not in n_map["hermes"] and any(r.get("block") == 36 for r in wine_anims):
            flags.append("HERMES_MISSING_PERCH_BLOCK_36")

    return {
        "wineRecords": len(wine_anims),
        "nativeRecords": len(native_anims),
        "creatureMatchedBlocks": matched_total,
        "creatureWineOnlyBlocks": wine_only_total,
        "creatureNativeOnlyBlocks": native_only_total,
        "byOwner": per_owner,
        "flags": flags,
    }


def _summarize_effect_tracks(samples: list[dict]) -> dict[int, dict]:
    """Group per-tick effect fine (x,y,z) samples into tracks and compute travel + Z-arc metrics.

    Splits a reused (effectType, slot) pool slot into distinct tracks whenever the tick gap
    exceeds 3 ticks or the spellId changes so consecutive casts reusing the same slot never
    collapse horizontal displacement to zero.
    """
    import math

    grouped: dict[tuple[int, int], list[dict]] = {}
    for s in samples:
        et = int(s.get("effectType", 0))
        slot = int(s.get("slot", 0))
        grouped.setdefault((et, slot), []).append(s)

    by_type: dict[int, dict] = {}
    for (et, _slot), pts in grouped.items():
        pts_sorted = sorted(pts, key=lambda r: int(r.get("tick", 0)))
        if not pts_sorted:
            continue
        subtracks: list[list[dict]] = []
        cur: list[dict] = [pts_sorted[0]]
        for p in pts_sorted[1:]:
            prev = cur[-1]
            dt = int(p.get("tick", 0)) - int(prev.get("tick", 0))
            sp_prev = prev.get("spellId")
            sp_cur = p.get("spellId")
            if dt > 3 or (sp_prev is not None and sp_cur is not None and sp_cur != sp_prev):
                subtracks.append(cur)
                cur = [p]
            else:
                cur.append(p)
        subtracks.append(cur)

        for track in subtracks:
            f0 = track[0].get("fine") or [0, 0, 0]
            zs = [int((p.get("fine") or [0, 0, 0])[2]) for p in track]
            z_start, z_end, z_max = zs[0], zs[-1], max(zs)
            z_arc_peak = max(0, z_max - max(z_start, z_end))
            horiz_dist = round(
                max(
                    (
                        math.hypot(
                            float((p.get("fine") or [0, 0, 0])[0] - f0[0]),
                            float((p.get("fine") or [0, 0, 0])[1] - f0[1]),
                        )
                        for p in track
                    ),
                    default=0.0,
                ),
                1,
            )
            tick_span = max(0, int(track[-1].get("tick", 0)) - int(track[0].get("tick", 0)))
            has_travel = len(track) >= 2 and horiz_dist >= 16.0
            has_arc = z_arc_peak >= 12
            agg = by_type.setdefault(
                et,
                {
                    "trackCount": 0,
                    "maxSamples": 0,
                    "maxTickSpan": 0,
                    "maxHorizDist": 0.0,
                    "maxZArcPeak": 0,
                    "hasTravel": False,
                    "hasArc": False,
                },
            )
            agg["trackCount"] += 1
            agg["maxSamples"] = max(agg["maxSamples"], len(track))
            agg["maxTickSpan"] = max(agg["maxTickSpan"], tick_span)
            agg["maxHorizDist"] = max(agg["maxHorizDist"], horiz_dist)
            agg["maxZArcPeak"] = max(agg["maxZArcPeak"], z_arc_peak)
            agg["hasTravel"] = agg["hasTravel"] or has_travel
            agg["hasArc"] = agg["hasArc"] or has_arc
    return by_type


def diff_trajectories(
    wine_traj: list[dict], native_traj: list[dict], effect_names: dict[int, str]
) -> dict:
    """Compare per-tick Effect (x,y,z) travel & parabolic Z-arc peaks between Wine and Native."""
    w_by = _summarize_effect_tracks(wine_traj)
    n_by = _summarize_effect_tracks(native_traj)
    flags = []
    compared = {}
    for et in sorted(set(w_by.keys()) | set(n_by.keys())):
        ename = effect_names.get(et, f"EFFECT_{et}")
        wt = w_by.get(et)
        nt = n_by.get(et)
        compared[str(et)] = {"effectType": et, "effectName": ename, "wine": wt, "native": nt}
        if wt and nt and et in PROJECTILE_EFFECT_TYPES:
            if wt["hasTravel"] and not nt["hasTravel"]:
                flags.append(f"MISSING_TRAVEL_PHASE({ename})")
            if wt["maxZArcPeak"] >= 16 and nt["maxZArcPeak"] < 8:
                flags.append(f"FLAT_VS_ARC_MISMATCH({ename}:W={wt['maxZArcPeak']},N={nt['maxZArcPeak']})")
            elif nt["maxZArcPeak"] >= 16 and wt["maxZArcPeak"] < 8:
                flags.append(f"ARC_VS_FLAT_MISMATCH({ename}:W={wt['maxZArcPeak']},N={nt['maxZArcPeak']})")
    return {
        "wineSamples": len(wine_traj),
        "nativeSamples": len(native_traj),
        "byEffectType": compared,
        "flags": flags,
    }


def diff_camera_dialogue(wine_cam: list[dict], native_cam: list[dict]) -> dict:
    """Compare camera pans/rotations/roof-cuts and Hermes dialogue pause/dismiss cadence."""

    def summarize(rows: list[dict]) -> dict:
        if not rows:
            return {
                "samples": 0,
                "panSteps": 0,
                "totalPanDist": 0,
                "distinctViews": [],
                "cutLevels": [],
                "nonSpeechCutChanges": 0,
                "roofCutToggled": False,
                "dialogueOpens": 0,
                "dialogueDismissals": 0,
                "speechEventIds": [],
                "sawPausedDialogue": False,
            }
        pan_steps = 0
        total_dist = 0
        views = set()
        cuts = set()
        roof_cut_vals = set()
        non_speech_cut_changes = 0
        opens = 0
        dismissals = 0
        events = set()
        prev_col = prev_row = None
        prev_cut = None
        prev_speech = False
        saw_paused = False
        for r in rows:
            col = int(r.get("column", 0))
            row_v = int(r.get("row", 0))
            cut_v = int(r.get("cutLevel", 0))
            views.add(int(r.get("view", 0)))
            cuts.add(cut_v)
            if "roofCutActive" in r:
                roof_cut_vals.add(bool(r["roofCutActive"]))
            sp_on = bool(r.get("speechActive") or r.get("speechCardVisible"))
            if prev_cut is not None and cut_v != prev_cut and not sp_on:
                non_speech_cut_changes += 1
            prev_cut = cut_v
            if sp_on:
                saw_paused = True
                ev_id = int(r.get("speechEventId", 0))
                if ev_id > 0:
                    events.add(ev_id)
            if sp_on and not prev_speech:
                opens += 1
            elif not sp_on and prev_speech:
                dismissals += 1
            prev_speech = sp_on
            if prev_col is not None:
                d = abs(col - prev_col) + abs(row_v - prev_row)
                if d > 0:
                    pan_steps += 1
                    total_dist += d
            prev_col, prev_row = col, row_v
        return {
            "samples": len(rows),
            "panSteps": pan_steps,
            "totalPanDist": total_dist,
            "distinctViews": sorted(views),
            "cutLevels": sorted(cuts),
            "nonSpeechCutChanges": non_speech_cut_changes,
            "roofCutToggled": len(roof_cut_vals) > 1,
            "dialogueOpens": opens,
            "dialogueDismissals": dismissals,
            "speechEventIds": sorted(events),
            "sawPausedDialogue": saw_paused,
        }

    ws = summarize(wine_cam)
    ns = summarize(native_cam)
    flags = []
    if ws["samples"] > 0 and ns["samples"] > 0:
        if len(ws["distinctViews"]) > 1 and len(ns["distinctViews"]) <= 1:
            flags.append("CAMERA_ROTATE_MISMATCH")
        elif len(ws["distinctViews"]) >= 3 and len(ns["distinctViews"]) < 3:
            flags.append("CAMERA_FULL_ROTATE_MISMATCH")
        wine_roof_toggled = ws["nonSpeechCutChanges"] > 0 or (0 in ws["cutLevels"] and len(ws["cutLevels"]) > 1)
        native_roof_toggled = len(ns["cutLevels"]) > 1 or ns["roofCutToggled"]
        if wine_roof_toggled and not native_roof_toggled:
            flags.append("ROOF_CUT_MISMATCH")
        if ws["sawPausedDialogue"] and not ns["sawPausedDialogue"]:
            flags.append("DIALOGUE_PAUSE_MISMATCH")
    return {"wine": ws, "native": ns, "flags": flags}


def diff_journey_telemetry(scenario_name: str, journey: dict | None) -> dict:
    """Validate interactive apps/gameplay-hud and apps/qt-shell invariants for player journeys."""
    if not journey:
        return {"checked": False, "flags": []}
    flags: list[str] = []
    sc = scenario_name.lower()

    if sc == "celtic1_spell_cast_cancel":
        if int(journey.get("spellClicksSucceeded", 0)) < 2:
            flags.append("JOURNEY_SPELL_HUD_CLICK_FAILED")
        if not journey.get("castCursorObserved"):
            flags.append("JOURNEY_CAST_CURSOR_MISSING")
        if int(journey.get("aimCastsIssued", 0)) < 2 or not journey.get("consecutiveCastKeptArmed"):
            flags.append("JOURNEY_CONSECUTIVE_CAST_NOT_ARMED")
        if not journey.get("leftClickCancelSucceeded"):
            flags.append("JOURNEY_LEFT_CLICK_CANCEL_FAILED")
        if not journey.get("escapeCancelSucceeded"):
            flags.append("JOURNEY_ESCAPE_CANCEL_FAILED")
        if not journey.get("postCancelOrderSucceeded"):
            flags.append("JOURNEY_POST_CANCEL_ORDER_FAILED")
    elif sc == "celtic1_pause_menu_save_load":
        if not journey.get("spacePauseToggled"):
            flags.append("JOURNEY_SPACE_PAUSE_TOGGLE_FAILED")
        if not journey.get("menuOpenedByEscape"):
            flags.append("JOURNEY_ESCAPE_MENU_OPEN_FAILED")
        if not journey.get("campaignMiniMenuButtonsVisible"):
            flags.append("JOURNEY_CAMPAIGN_MINI_MENU_MODE_MISMATCH")
        if not journey.get("routerSuspendedInMenu"):
            flags.append("JOURNEY_ROUTER_NOT_SUSPENDED_IN_MENU")
        if not journey.get("preferencesOpenedFromMenu"):
            flags.append("JOURNEY_PREFERENCES_FROM_MENU_FAILED")
        if not journey.get("menuClosedAndResumed"):
            flags.append("JOURNEY_MENU_RESUME_FAILED")
        if not (journey.get("quickSaveOk") and journey.get("quickLoadOk")):
            flags.append("JOURNEY_SAVE_LOAD_FAILED")
        elif not journey.get("saveLoadTickRestored"):
            flags.append("JOURNEY_SAVE_LOAD_TICK_MISMATCH")
    elif sc == "celtic1_camera_rotation":
        if int(journey.get("distinctCameraViewsVisited", 0)) < 4:
            flags.append("JOURNEY_CAMERA_4VIEW_INCOMPLETE")
        if not journey.get("minimapOrientationSynced"):
            flags.append("JOURNEY_MINIMAP_ORIENTATION_DESYNC")
        if not journey.get("rotatedCastSucceeded"):
            flags.append("JOURNEY_ROTATED_CAST_FAILED")
        if not journey.get("cameraPanned"):
            flags.append("JOURNEY_ROTATED_PAN_FAILED")
        if not journey.get("counterClockwiseRotated"):
            flags.append("JOURNEY_CCW_ROTATE_FAILED")
    elif sc == "multi_wizard_combat":
        if int(journey.get("rivalWizardsVisible", 0)) < 2 or not journey.get("rivalHudReadoutPresent"):
            flags.append("JOURNEY_MULTI_WIZARD_RIVAL_HUD_MISSING")
        if int(journey.get("aimCastsIssued", 0)) < 2:
            flags.append("JOURNEY_MULTI_WIZARD_CASTS_MISSING")
        if not journey.get("controlGroupRoundTripOk"):
            flags.append("JOURNEY_CONTROL_GROUP_FAILED")
        if not journey.get("cameraRotated"):
            flags.append("JOURNEY_COMBAT_ROTATE_FAILED")
    return {"checked": True, "flags": flags}


def _status_names_from_mask(mask: int) -> list[str]:
    return [name for bit, name in SIM_STATUS_BIT_NAMES if (mask & bit) != 0]


def _summarize_sim_snapshots(snaps: list[dict]) -> dict:
    """Aggregate per-tick simulation snapshots into mana, HP, PoP, status, AI, and motion summaries."""
    import math

    if not snaps:
        return {
            "snapshotCount": 0,
            "firstTick": None,
            "lastTick": None,
            "maxPoP": 0,
            "maxTotalOccupiedPoP": 0,
            "maxPopByOwner": [0] * 8,
            "wizardsByOwner": {},
            "statusMaskUnion": 0,
            "statusesSeen": [],
            "timedStatusTracking": {},
            "nonWizardSummary": {
                "count": 0,
                "distinctBehaviors": [],
                "combatBehaviorsSeen": [],
                "sawNonNegativeTarget": False,
                "maxFineTravel": 0.0,
            },
            "maxCreatureFineTravel": 0.0,
            "playerSeries": [],
        }

    ordered = sorted(snaps, key=lambda s: int(s.get("tick", 0)))
    first_tick = int(ordered[0].get("tick", 0))
    last_tick = int(ordered[-1].get("tick", 0))
    max_pop = 0
    max_total_occ_pop = 0
    max_pop_by_owner = [0] * 8
    status_mask_union = 0

    wiz_by_owner: dict[int, dict] = {}
    prev_wiz_state: dict[int, tuple[int, int, int]] = {}  # owner -> (manaFp8, ownerPoP, ownerLiving)
    creature_first_fine: dict[tuple[int, int, int], tuple[int, int]] = {}
    creature_max_travel: dict[tuple[int, int, int], float] = {}
    non_wiz_behaviors: set[int] = set()
    non_wiz_saw_target = False
    non_wiz_keys: set[tuple[int, int, int]] = set()
    # status_name -> (owner, species, slot) -> list[int] of non-zero timer values
    timed_series: dict[str, dict[tuple[int, int, int], list[int]]] = {}
    player_series: list[dict] = []

    for sn in ordered:
        t = int(sn.get("tick", 0))
        rel_t = t - first_tick
        max_pop = max(max_pop, int(sn.get("maxPoP", 0)))
        occ_pop = int(sn.get("totalOccupiedPoP", 0))
        max_total_occ_pop = max(max_total_occ_pop, occ_pop)
        pbo = sn.get("popByOwner") or [0] * 8
        lbo = sn.get("livingByOwner") or [0] * 8
        for o in range(min(8, len(pbo))):
            max_pop_by_owner[o] = max(max_pop_by_owner[o], int(pbo[o]))

        for w in sn.get("wizards") or []:
            owner = int(w.get("owner", -1))
            if owner < 0 or owner >= 8:
                continue
            hp = int(w.get("hp", 0))
            mana_fp8 = int(w.get("manaFp8", 0))
            max_mana = int(w.get("maxMana", 0))
            owner_pop = int(pbo[owner]) if owner < len(pbo) else 0
            owner_liv = int(lbo[owner]) if owner < len(lbo) else 0
            st_mask = int(w.get("statusMask", 0))
            status_mask_union |= st_mask

            entry = wiz_by_owner.get(owner)
            if entry is None:
                entry = {
                    "owner": owner,
                    "species": int(w.get("species", 0)),
                    "samples": 0,
                    "startHp": hp,
                    "endHp": hp,
                    "minHp": hp,
                    "maxHp": hp,
                    "startManaFp8": mana_fp8,
                    "endManaFp8": mana_fp8,
                    "minManaFp8": mana_fp8,
                    "maxManaFp8": mana_fp8,
                    "maxMana": max_mana,
                    "startMagicResist": int(w.get("magicResist", 0)),
                    "endMagicResist": int(w.get("magicResist", 0)),
                    "manaTicksIncreasedWithoutPoP": 0,
                    "manaTicksIncreasedWithPoP": 0,
                    "maxOwnerPoP": owner_pop,
                    "startCell": list(w.get("cell") or [0, 0, 0]),
                    "endCell": list(w.get("cell") or [0, 0, 0]),
                    "behaviorsSeen": set(),
                    "sawTarget": False,
                }
                wiz_by_owner[owner] = entry
            entry["samples"] += 1
            entry["endHp"] = hp
            entry["minHp"] = min(entry["minHp"], hp)
            entry["maxHp"] = max(entry["maxHp"], hp)
            entry["endManaFp8"] = mana_fp8
            entry["minManaFp8"] = min(entry["minManaFp8"], mana_fp8)
            entry["maxManaFp8"] = max(entry["maxManaFp8"], mana_fp8)
            entry["maxMana"] = max(entry["maxMana"], max_mana)
            entry["endMagicResist"] = int(w.get("magicResist", 0))
            entry["maxOwnerPoP"] = max(entry["maxOwnerPoP"], owner_pop)
            entry["endCell"] = list(w.get("cell") or [0, 0, 0])
            entry["behaviorsSeen"].add(int(w.get("behavior", 0)))
            if int(w.get("targetSlot", -1)) >= 0:
                entry["sawTarget"] = True

            prev = prev_wiz_state.get(owner)
            if prev is not None:
                prev_mana, prev_pop, prev_liv = prev
                if mana_fp8 > prev_mana:
                    if owner_pop == 0 and prev_pop == 0 and owner_liv >= prev_liv:
                        entry["manaTicksIncreasedWithoutPoP"] += 1
                    elif owner_pop > 0 or prev_pop > 0:
                        entry["manaTicksIncreasedWithPoP"] += 1
            prev_wiz_state[owner] = (mana_fp8, owner_pop, owner_liv)

            if owner == 0:
                player_series.append({
                    "relTick": rel_t,
                    "tick": t,
                    "hp": hp,
                    "manaFp8": mana_fp8,
                    "manaWhole": mana_fp8 >> 8,
                    "ownerPoP": owner_pop,
                    "behavior": int(w.get("behavior", 0)),
                    "cell": list(w.get("cell") or [0, 0, 0]),
                    "statusMask": st_mask,
                })

        for cr in sn.get("creatures") or []:
            slot = int(cr.get("slot", 0))
            owner = int(cr.get("owner", -1))
            sp = int(cr.get("species", 0))
            if sp == 27:
                # Species 27 is Hermes (messenger bird), tracked separately via cameraDialogue/animSequences
                # and reusing +0x8cd as a hover countdown in Chaos.exe.
                continue
            is_wiz = bool(cr.get("isWizard", sp in (0, 24, 25, 26)))
            key = (slot, owner, sp)
            fine = cr.get("fine") or [0, 0, 0]
            fx, fy = int(fine[0]), int(fine[1])
            if key not in creature_first_fine:
                creature_first_fine[key] = (fx, fy)
                creature_max_travel[key] = 0.0
            else:
                fx0, fy0 = creature_first_fine[key]
                dist = math.hypot(float(fx - fx0), float(fy - fy0))
                if dist > creature_max_travel[key]:
                    creature_max_travel[key] = dist

            beh = int(cr.get("behavior", 0))
            tgt = int(cr.get("targetSlot", -1))
            st_mask = int(cr.get("statusMask", 0))
            status_mask_union |= st_mask

            if not is_wiz:
                non_wiz_keys.add(key)
                non_wiz_behaviors.add(beh)
                if tgt >= 0:
                    non_wiz_saw_target = True

            sd = cr.get("statuses")
            if isinstance(sd, dict):
                for sname in TIMED_STATUS_FIELDS:
                    val = int(sd.get(sname, 0))
                    if val > 0:
                        timed_series.setdefault(sname, {}).setdefault(key, []).append(val)

    wiz_out: dict[str, dict] = {}
    for owner, e in sorted(wiz_by_owner.items()):
        wiz_out[str(owner)] = {
            "owner": owner,
            "species": e["species"],
            "samples": e["samples"],
            "startHp": e["startHp"],
            "endHp": e["endHp"],
            "minHp": e["minHp"],
            "maxHp": e["maxHp"],
            "hpDelta": e["endHp"] - e["startHp"],
            "startManaFp8": e["startManaFp8"],
            "endManaFp8": e["endManaFp8"],
            "manaDeltaFp8": e["endManaFp8"] - e["startManaFp8"],
            "startManaWhole": e["startManaFp8"] >> 8,
            "endManaWhole": e["endManaFp8"] >> 8,
            "maxMana": e["maxMana"],
            "startMagicResist": e["startMagicResist"],
            "endMagicResist": e["endMagicResist"],
            "manaTicksIncreasedWithoutPoP": e["manaTicksIncreasedWithoutPoP"],
            "manaTicksIncreasedWithPoP": e["manaTicksIncreasedWithPoP"],
            "maxOwnerPoP": e["maxOwnerPoP"],
            "startCell": e["startCell"],
            "endCell": e["endCell"],
            "behaviorsSeen": sorted(e["behaviorsSeen"]),
            "sawTarget": e["sawTarget"],
        }

    timed_tracking: dict[str, dict] = {}
    for sname, by_key in sorted(timed_series.items()):
        max_len = 0
        decayed = False
        max_val = 0
        for vals in by_key.values():
            max_len = max(max_len, len(vals))
            max_val = max(max_val, max(vals))
            if any(vals[i] < vals[i - 1] for i in range(1, len(vals))):
                decayed = True
        timed_tracking[sname] = {
            "maxSamples": max_len,
            "maxValue": max_val,
            "decayed": decayed,
        }

    non_wiz_max_travel = round(
        max((creature_max_travel[k] for k in non_wiz_keys), default=0.0), 1
    )
    max_all_travel = round(max(creature_max_travel.values(), default=0.0), 1)
    combat_behaviors = sorted(b for b in non_wiz_behaviors if b in (3, 4, 9))

    return {
        "snapshotCount": len(ordered),
        "firstTick": first_tick,
        "lastTick": last_tick,
        "maxPoP": max_pop,
        "maxTotalOccupiedPoP": max_total_occ_pop,
        "maxPopByOwner": max_pop_by_owner,
        "wizardsByOwner": wiz_out,
        "statusMaskUnion": status_mask_union,
        "statusesSeen": _status_names_from_mask(status_mask_union),
        "timedStatusTracking": timed_tracking,
        "nonWizardSummary": {
            "count": len(non_wiz_keys),
            "distinctBehaviors": sorted(non_wiz_behaviors),
            "combatBehaviorsSeen": combat_behaviors,
            "sawNonNegativeTarget": non_wiz_saw_target,
            "maxFineTravel": non_wiz_max_travel,
        },
        "maxCreatureFineTravel": max_all_travel,
        "playerSeries": player_series[:16],
    }


def diff_sim_snapshots(wine_snaps: list[dict], native_snaps: list[dict]) -> dict:
    """Compare per-tick simulation state snapshots (mana, HP, PoP, statuses, AI, positions)."""
    ws = _summarize_sim_snapshots(wine_snaps)
    ns = _summarize_sim_snapshots(native_snaps)
    flags: list[str] = []

    if ws["snapshotCount"] == 0 or ns["snapshotCount"] == 0:
        return {"wine": ws, "native": ns, "flags": flags}

    # 1. Place of Power count & occupancy parity
    if ws["maxPoP"] > 0 and ns["maxPoP"] > 0 and ws["maxPoP"] != ns["maxPoP"]:
        flags.append(f"POP_MAX_MISMATCH(W={ws['maxPoP']},N={ns['maxPoP']})")

    common_owners = sorted(
        set(ws["wizardsByOwner"].keys()) & set(ns["wizardsByOwner"].keys()),
        key=lambda x: int(x),
    )
    for owner_key in common_owners:
        ww = ws["wizardsByOwner"][owner_key]
        nw = ns["wizardsByOwner"][owner_key]
        o = int(owner_key)

        # 2. Bogus passive mana regen (e.g. 374074b1d: mana rising continuously with 0 PoP)
        if nw["manaTicksIncreasedWithoutPoP"] >= 3 and ww["manaTicksIncreasedWithoutPoP"] == 0:
            flags.append(
                f"PASSIVE_MANA_REGEN_BUG(owner={o}:ticks={nw['manaTicksIncreasedWithoutPoP']})"
            )
        elif ww["manaTicksIncreasedWithoutPoP"] >= 3 and nw["manaTicksIncreasedWithoutPoP"] == 0:
            flags.append(
                f"WINE_MANA_INCREASED_NATIVE_FLAT(owner={o}:ticks={ww['manaTicksIncreasedWithoutPoP']})"
            )

        # 3. Wizard mana pool & delta divergence
        if ww["maxMana"] > 0 and nw["maxMana"] > 0 and ww["maxMana"] != nw["maxMana"]:
            flags.append(
                f"WIZARD_MAX_MANA_MISMATCH(owner={o}:W={ww['maxMana']},N={nw['maxMana']})"
            )
        if abs(ww["startManaWhole"] - nw["startManaWhole"]) >= 5:
            flags.append(
                f"WIZARD_START_MANA_MISMATCH(owner={o}:W={ww['startManaWhole']},N={nw['startManaWhole']})"
            )
        if ww["samples"] >= 2 and nw["samples"] >= 2:
            w_dm = ww["manaDeltaFp8"]
            n_dm = nw["manaDeltaFp8"]
            if abs(w_dm - n_dm) >= 1024:
                flags.append(
                    f"WIZARD_MANA_DRIFT(owner={o}:W_d={w_dm >> 8},N_d={n_dm >> 8})"
                )

        # 3b. Wizard magic resist divergence (>= 10 MR gap)
        w_mr = int(ww.get("startMagicResist", 0))
        n_mr = int(nw.get("startMagicResist", 0))
        if w_mr > 0 and n_mr > 0 and abs(w_mr - n_mr) >= 10:
            flags.append(f"WIZARD_MR_MISMATCH(owner={o}:W={w_mr},N={n_mr})")

        # 4. Per-owner Place of Power occupancy mismatch
        if (ww["maxOwnerPoP"] > 0) != (nw["maxOwnerPoP"] > 0):
            flags.append(
                f"POP_OCCUPANCY_MISMATCH(owner={o}:W={ww['maxOwnerPoP']},N={nw['maxOwnerPoP']})"
            )

        # 5. Wizard HP divergence (death mismatch or >= 25 HP delta divergence)
        if (ww["endHp"] == 0) != (nw["endHp"] == 0):
            flags.append(
                f"WIZARD_DEATH_MISMATCH(owner={o}:W_hp={ww['endHp']},N_hp={nw['endHp']})"
            )
        elif abs(ww["hpDelta"] - nw["hpDelta"]) >= 25:
            flags.append(
                f"WIZARD_HP_DIVERGENCE(owner={o}:W_d={ww['hpDelta']},N_d={nw['hpDelta']})"
            )

    # 6. Status effect application & timer decay parity
    w_mask = ws["statusMaskUnion"]
    n_mask = ns["statusMaskUnion"]
    if w_mask != n_mask:
        wine_only_st = _status_names_from_mask(w_mask & ~n_mask)
        native_only_st = _status_names_from_mask(n_mask & ~w_mask)
        parts = []
        if wine_only_st:
            parts.append("W=" + "+".join(wine_only_st))
        if native_only_st:
            parts.append("N=" + "+".join(native_only_st))
        flags.append(f"STATUS_EFFECT_MISMATCH({','.join(parts)})")

    for sname, wt in ws["timedStatusTracking"].items():
        nt = ns["timedStatusTracking"].get(sname)
        if wt["decayed"] and nt is not None and nt["maxSamples"] >= 4 and not nt["decayed"]:
            flags.append(f"STATUS_TIMER_STUCK({sname})")

    # 7. Non-wizard AI behavior & target acquisition parity
    wnw = ws["nonWizardSummary"]
    nnw = ns["nonWizardSummary"]
    if wnw["count"] > 0 and nnw["count"] > 0:
        if wnw["sawNonNegativeTarget"] and not nnw["sawNonNegativeTarget"]:
            flags.append("AI_TARGET_MISMATCH(W_targeted,N_none)")
        elif nnw["sawNonNegativeTarget"] and not wnw["sawNonNegativeTarget"]:
            flags.append("AI_TARGET_MISMATCH(W_none,N_targeted)")

        active_behaviors = {2, 3, 4, 9, 10, 13}
        w_active_ai = bool(set(wnw["distinctBehaviors"]) & active_behaviors)
        n_active_ai = bool(set(nnw["distinctBehaviors"]) & active_behaviors)
        if w_active_ai and not n_active_ai:
            flags.append("AI_BEHAVIOR_STUCK_IDLE")

    # 8. Creature position / motion parity
    if ws["maxCreatureFineTravel"] >= 64.0 and ns["maxCreatureFineTravel"] < 8.0:
        flags.append(
            f"CREATURE_POSITION_FROZEN(W={ws['maxCreatureFineTravel']},N={ns['maxCreatureFineTravel']})"
        )
    elif ns["maxCreatureFineTravel"] >= 64.0 and ws["maxCreatureFineTravel"] < 8.0:
        flags.append(
            f"WINE_POSITION_FROZEN(W={ws['maxCreatureFineTravel']},N={ns['maxCreatureFineTravel']})"
        )

    return {"wine": ws, "native": ns, "flags": flags}


def compute_image_metrics(wine_png: Path, native_png: Path) -> dict:
    from PIL import Image
    # Compare the HUD-free central 3D playfield (40..600, 30..460 on 800x600)
    # so Chaos.exe's top-right minimap and bottom-right portrait/HUD do not skew terrain luma/RGB.
    crop_box = (20, 15, 300, 230)
    im_w = Image.open(wine_png).convert("RGB").resize((400, 300)).crop(crop_box)
    im_n = Image.open(native_png).convert("RGB").resize((400, 300)).crop(crop_box)
    get_px = lambda im: list(im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata())
    pw = get_px(im_w)
    pn = get_px(im_n)
    n = len(pw)
    abs_diff = 0
    w_nonblack = 0
    n_nonblack = 0
    w_luma = 0.0
    n_luma = 0.0
    wr = wg = wb = nr = ng = nb = 0.0
    for (r1, g1, b1), (r2, g2, b2) in zip(pw, pn):
        abs_diff += abs(r1 - r2) + abs(g1 - g2) + abs(b1 - b2)
        wr += r1; wg += g1; wb += b1
        nr += r2; ng += g2; nb += b2
        if r1 + g1 + b1 > 18:
            w_nonblack += 1
        if r2 + g2 + b2 > 18:
            n_nonblack += 1
        w_luma += 0.299 * r1 + 0.587 * g1 + 0.114 * b1
        n_luma += 0.299 * r2 + 0.587 * g2 + 0.114 * b2
    w_rgb = [round(wr / n, 1), round(wg / n, 1), round(wb / n, 1)]
    n_rgb = [round(nr / n, 1), round(ng / n, 1), round(nb / n, 1)]
    pal_delta = round(sum(abs(a - b) for a, b in zip(w_rgb, n_rgb)) / 3.0, 1)
    return {
        "meanAbsRgbDiff": round(abs_diff / (3.0 * n), 2),
        "wineNonBlackPct": round(100.0 * w_nonblack / n, 1),
        "nativeNonBlackPct": round(100.0 * n_nonblack / n, 1),
        "wineMeanLuma": round(w_luma / n, 1),
        "nativeMeanLuma": round(n_luma / n, 1),
        "wineMeanRgb": w_rgb,
        "nativeMeanRgb": n_rgb,
        "paletteRgbDelta": pal_delta,
    }


def compute_frame_motion_pct(prev_png: Path, cur_png: Path, threshold: int = 18) -> float:
    """Percent of HUD-free central 3D playfield pixels whose RGB sum changed by > threshold."""
    from PIL import Image

    crop_box = (20, 15, 300, 230)
    im1 = Image.open(prev_png).convert("RGB").resize((400, 300)).crop(crop_box)
    im2 = Image.open(cur_png).convert("RGB").resize((400, 300)).crop(crop_box)
    get_px = lambda im: list(im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata())
    p1 = get_px(im1)
    p2 = get_px(im2)
    if not p1:
        return 0.0
    changed = 0
    for (r1, g1, b1), (r2, g2, b2) in zip(p1, p2):
        if abs(r1 - r2) + abs(g1 - g2) + abs(b1 - b2) > threshold:
            changed += 1
    return round(100.0 * changed / len(p1), 2)


def _resolve_frame_entries(base_dir: Path, trace: dict, fallback_png: Path) -> list[dict]:
    """Return normalized frame dicts with resolved absolute png paths."""
    frames = trace.get("frames") or []
    resolved = []
    for i, fr in enumerate(frames):
        rel = fr.get("png")
        p = (base_dir / rel) if rel else fallback_png
        resolved.append(
            {
                "index": int(fr.get("index", i)),
                "offset": int(fr.get("offset", i)),
                "label": str(fr.get("label", f"t+{fr.get('offset', i)}")),
                "tick": fr.get("tick"),
                "png": str(p) if p.exists() else None,
                "effectsCount": fr.get("effectsCount"),
                "soundsCount": fr.get("soundsCount"),
                "wizardAction": fr.get("wizardAction"),
            }
        )
    if not resolved and fallback_png.exists():
        resolved.append(
            {
                "index": 0,
                "offset": 0,
                "label": "t+0",
                "tick": trace.get("tick"),
                "png": str(fallback_png),
                "effectsCount": len(trace.get("effects", [])),
                "soundsCount": len(trace.get("sounds", [])),
                "wizardAction": None,
            }
        )
    return resolved


def analyze_filmstrip_cadence(
    scenario: str, wine_frames: list[dict], native_frames: list[dict]
) -> dict:
    """Compute inter-frame motion cadence & automated temporal parity flags."""

    def motion_series(frames: list[dict]) -> list[float]:
        out = [0.0] * len(frames)
        for i in range(1, len(frames)):
            p_prev = frames[i - 1].get("png")
            p_cur = frames[i].get("png")
            if p_prev and p_cur and Path(p_prev).exists() and Path(p_cur).exists():
                out[i] = compute_frame_motion_pct(Path(p_prev), Path(p_cur))
        return out

    w_mot = motion_series(wine_frames)
    n_mot = motion_series(native_frames)
    for fr, m in zip(wine_frames, w_mot):
        fr["motionPct"] = m
    for fr, m in zip(native_frames, n_mot):
        fr["motionPct"] = m

    w_total = round(sum(w_mot), 2)
    n_total = round(sum(n_mot), 2)
    w_peak = max(w_mot) if w_mot else 0.0
    n_peak = max(n_mot) if n_mot else 0.0
    flags = []
    if len(wine_frames) >= 2 and len(native_frames) >= 2:
        if w_peak >= 1.5 and n_peak < 0.05:
            flags.append("WINE_MOVED_NATIVE_FROZEN")
        elif n_peak >= 1.5 and w_peak < 0.05:
            flags.append("NATIVE_MOVED_WINE_FROZEN")
        if scenario == "celtic1_hermes_dialogue" and len(native_frames) >= 4:
            # Frame 2 (perched_a) -> Frame 3 (perched_b) must stay still while Hermes is perched
            if n_mot[3] > 0.25:
                flags.append(f"NATIVE_HERMES_PERCHED_MOTION({n_mot[3]}%)")
    return {
        "wineFrameCount": len(wine_frames),
        "nativeFrameCount": len(native_frames),
        "wineMotionPct": w_mot,
        "nativeMotionPct": n_mot,
        "wineTotalMotionPct": w_total,
        "nativeTotalMotionPct": n_total,
        "winePeakMotionPct": round(w_peak, 2),
        "nativePeakMotionPct": round(n_peak, 2),
        "flags": flags,
    }


def render_scenario_filmstrip(row: dict, out_png: Path) -> bool:
    """Render a 2-row x N-column side-by-side timestamped filmstrip PNG for one scenario."""
    from PIL import Image, ImageDraw

    w_frames = row.get("wineFrames") or []
    n_frames = row.get("nativeFrames") or []
    ncols = max(len(w_frames), len(n_frames))
    if ncols == 0:
        return False

    tw, th = (300, 225) if ncols <= 6 else (220, 165)
    pad = 8
    hdr_h = 46
    row_lbl_h = 22
    width = ncols * tw + (ncols + 1) * pad
    height = hdr_h + 2 * (row_lbl_h + th + pad) + pad
    img = Image.new("RGB", (width, height), (16, 20, 26))
    draw = ImageDraw.Draw(img)

    cad = row.get("cadence") or {}
    eff = row["effectDiff"]
    snd = row["soundDiff"]
    anim_d = row.get("animDiff") or {}
    traj_d = row.get("trajectoryDiff") or {}
    cam_d = row.get("cameraDialogueDiff") or {}
    flags = list(cad.get("flags") or []) + list(row.get("telemetryFlags") or [])
    hdr_fill = (68, 28, 28) if flags else (26, 38, 54)
    draw.rectangle([0, 0, width, hdr_h], fill=hdr_fill)
    telem_tag = ""
    if anim_d or traj_d or cam_d:
        telem_tag = (
            f" | ANI(W={anim_d.get('wineRecords', 0)}/N={anim_d.get('nativeRecords', 0)})"
            f" TRAJ(W={traj_d.get('wineSamples', 0)}/N={traj_d.get('nativeSamples', 0)})"
            f" CAM(W={cam_d.get('wine', {}).get('samples', 0)}/N={cam_d.get('native', {}).get('samples', 0)})"
        )
    line1 = (
        f"FILMSTRIP: {row['scenario']} | {ncols} frames | "
        f"FX(m={eff['matchedCount']} wOnly={eff['wineCount'] - eff['matchedCount']} "
        f"nOnly={eff['nativeCount'] - eff['matchedCount']}) | "
        f"SFX(m={snd['matchedCount']} wOnly={snd['wineCount'] - snd['matchedCount']} "
        f"nOnly={snd['nativeCount'] - snd['matchedCount']}){telem_tag}"
    )
    line2 = (
        f"Temporal Motion %: Wine total={cad.get('wineTotalMotionPct', 0)}% "
        f"(peak={cad.get('winePeakMotionPct', 0)}%) {cad.get('wineMotionPct', [])} | "
        f"Native total={cad.get('nativeTotalMotionPct', 0)}% "
        f"(peak={cad.get('nativePeakMotionPct', 0)}%) {cad.get('nativeMotionPct', [])}"
        + (f" | FLAGS: {', '.join(flags)}" if flags else " | CADENCE OK")
    )
    draw.text((pad, 6), line1, fill=(255, 244, 200))
    draw.text((pad, 24), line2, fill=(255, 175, 175) if flags else (180, 232, 255))

    for r_idx, (engine_label, frames, badge_col) in enumerate(
        [
            ("Chaos.exe (Wine)", w_frames, (55, 92, 138)),
            ("mnm-native (Pure Native)", n_frames, (44, 112, 78)),
        ]
    ):
        y_lbl = hdr_h + pad + r_idx * (row_lbl_h + th + pad)
        draw.rectangle([pad, y_lbl, width - pad, y_lbl + row_lbl_h], fill=badge_col)
        draw.text((pad + 8, y_lbl + 4), engine_label, fill=(255, 255, 255))
        y_img = y_lbl + row_lbl_h
        for c_idx in range(ncols):
            x0 = pad + c_idx * (tw + pad)
            fr = frames[c_idx] if c_idx < len(frames) else None
            p_str = fr.get("png") if fr else None
            if p_str and Path(p_str).exists():
                tile = Image.open(p_str).convert("RGB").resize((tw, th))
                img.paste(tile, (x0, y_img))
            else:
                draw.rectangle([x0, y_img, x0 + tw, y_img + th], fill=(38, 26, 26))
                draw.text((x0 + 18, y_img + th // 2), "Missing frame", fill=(255, 160, 160))
            if fr:
                lbl = fr.get("label", f"f{c_idx}")
                tk = fr.get("tick")
                mot = fr.get("motionPct", 0.0)
                badge = f"{lbl} (t={tk}) d={mot:.1f}%"
                draw.rectangle([x0, y_img, x0 + min(tw, 198), y_img + 18], fill=(10, 14, 20))
                draw.text((x0 + 5, y_img + 3), badge, fill=(255, 246, 200))

    out_png.parent.mkdir(parents=True, exist_ok=True)
    img.save(out_png)
    return True


def render_scenario_gif(row: dict, out_gif: Path, duration_ms: int = 450) -> bool:
    """Render a looping side-by-side animated GIF (Chaos.exe LEFT | mnm-native RIGHT)."""
    from PIL import Image, ImageDraw

    w_frames = row.get("wineFrames") or []
    n_frames = row.get("nativeFrames") or []
    ncols = max(len(w_frames), len(n_frames))
    if ncols == 0:
        return False

    pw, ph = 420, 315
    pad = 8
    hdr_h = 38
    bar_h = 10
    width = 2 * pw + 3 * pad
    height = hdr_h + ph + pad + bar_h + pad

    gif_frames = []
    for idx in range(ncols):
        canvas = Image.new("RGB", (width, height), (14, 18, 24))
        draw = ImageDraw.Draw(canvas)
        w_fr = w_frames[min(idx, len(w_frames) - 1)] if w_frames else None
        n_fr = n_frames[min(idx, len(n_frames) - 1)] if n_frames else None
        lbl = (n_fr or w_fr or {}).get("label", f"f{idx}")
        draw.rectangle([0, 0, width, hdr_h], fill=(26, 36, 52))
        draw.text(
            (pad, 6),
            f"{row['scenario']} | Frame {idx + 1}/{ncols} [{lbl}] | "
            f"W:t={w_fr.get('tick') if w_fr else '-'} d={w_fr.get('motionPct', 0):.1f}% | "
            f"N:t={n_fr.get('tick') if n_fr else '-'} d={n_fr.get('motionPct', 0):.1f}%",
            fill=(255, 245, 205),
        )
        draw.text(
            (pad, 22),
            "LEFT: Chaos.exe (Wine)                                              "
            "RIGHT: mnm-native (Pure Native)",
            fill=(185, 220, 255),
        )
        for col, (tag, fr) in enumerate([("Chaos.exe (Wine)", w_fr), ("mnm-native", n_fr)]):
            x0 = pad + col * (pw + pad)
            y0 = hdr_h + pad // 2
            p_str = fr.get("png") if fr else None
            if p_str and Path(p_str).exists():
                tile = Image.open(p_str).convert("RGB").resize((pw, ph))
                canvas.paste(tile, (x0, y0))
            else:
                draw.rectangle([x0, y0, x0 + pw, y0 + ph], fill=(40, 24, 24))
                draw.text((x0 + 20, y0 + ph // 2), f"Missing {tag}", fill=(255, 160, 160))
            draw.rectangle([x0, y0, x0 + 160, y0 + 18], fill=(10, 14, 20))
            draw.text((x0 + 5, y0 + 3), f"{tag} [{lbl}]", fill=(255, 255, 255))

        # Timeline progress bar at bottom
        by0 = hdr_h + ph + pad
        draw.rectangle([pad, by0, width - pad, by0 + bar_h], fill=(34, 42, 54))
        fill_w = int(((idx + 1) / max(1, ncols)) * (width - 2 * pad))
        draw.rectangle([pad, by0, pad + fill_w, by0 + bar_h], fill=(92, 185, 255))
        gif_frames.append(canvas.convert("P", palette=Image.ADAPTIVE, colors=256))

    out_gif.parent.mkdir(parents=True, exist_ok=True)
    # Pause slightly longer on the final frame before looping
    durations = [duration_ms] * len(gif_frames)
    if durations:
        durations[-1] = int(duration_ms * 1.8)
    gif_frames[0].save(
        out_gif,
        save_all=True,
        append_images=gif_frames[1:],
        duration=durations,
        loop=0,
        optimize=False,
    )
    return True


def render_filmstrip_overview_sheet(rows: list[dict], out_png: Path) -> None:
    """Stack compact 2-row x N-column filmstrips for every scenario into one scannable PNG."""
    from PIL import Image, ImageDraw

    valid_rows = [r for r in rows if (r.get("wineFrames") or r.get("nativeFrames"))]
    if not valid_rows:
        return
    ncols = max(
        max(len(r.get("wineFrames") or []), len(r.get("nativeFrames") or []))
        for r in valid_rows
    )
    tw, th = 220, 165
    pad = 6
    top_hdr = 42
    sc_hdr = 28
    row_h = sc_hdr + 2 * th + 3 * pad
    width = ncols * tw + (ncols + 1) * pad + 90
    height = top_hdr + len(valid_rows) * (row_h + pad) + pad
    sheet = Image.new("RGB", (width, height), (14, 18, 24))
    draw = ImageDraw.Draw(sheet)
    draw.rectangle([0, 0, width, top_hdr], fill=(26, 36, 52))
    draw.text(
        (pad, 13),
        f"Multi-Frame Differential Oracle Overview: Chaos.exe (TOP) vs mnm-native (BOTTOM) | "
        f"{len(valid_rows)} player-verb filmstrips x {ncols} timestamps",
        fill=(245, 248, 255),
    )

    for s_idx, row in enumerate(valid_rows):
        y0 = top_hdr + pad + s_idx * (row_h + pad)
        cad = row.get("cadence") or {}
        flags = cad.get("flags") or []
        draw.rectangle(
            [pad, y0, width - pad, y0 + sc_hdr],
            fill=(72, 30, 30) if flags else (32, 44, 60),
        )
        summary = (
            f"{row['scenario']} | W motion={cad.get('wineTotalMotionPct', 0)}% "
            f"(peak {cad.get('winePeakMotionPct', 0)}%) | "
            f"N motion={cad.get('nativeTotalMotionPct', 0)}% "
            f"(peak {cad.get('nativePeakMotionPct', 0)}%)"
            + (f" | FLAGS: {', '.join(flags)}" if flags else "")
        )
        draw.text((pad + 6, y0 + 7), summary, fill=(255, 242, 195))
        for r_idx, (short_lbl, frames, col_bg) in enumerate(
            [
                ("WINE", row.get("wineFrames") or [], (48, 82, 122)),
                ("NATIVE", row.get("nativeFrames") or [], (38, 98, 68)),
            ]
        ):
            ry = y0 + sc_hdr + pad + r_idx * (th + pad)
            draw.rectangle([pad, ry, pad + 82, ry + th], fill=col_bg)
            draw.text((pad + 10, ry + th // 2 - 6), short_lbl, fill=(255, 255, 255))
            for c_idx in range(ncols):
                x0 = pad + 88 + c_idx * (tw + pad)
                fr = frames[c_idx] if c_idx < len(frames) else None
                p_str = fr.get("png") if fr else None
                if p_str and Path(p_str).exists():
                    tile = Image.open(p_str).convert("RGB").resize((tw, th))
                    sheet.paste(tile, (x0, ry))
                else:
                    draw.rectangle([x0, ry, x0 + tw, ry + th], fill=(34, 24, 24))
                if fr:
                    lbl = fr.get("label", f"f{c_idx}")
                    mot = fr.get("motionPct", 0.0)
                    draw.rectangle([x0, ry, x0 + 132, ry + 16], fill=(10, 14, 20))
                    draw.text((x0 + 4, ry + 2), f"{lbl} d={mot:.1f}%", fill=(255, 245, 200))

    out_png.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_png)


def render_comparison_sheet(rows: list[dict], out_png: Path) -> None:
    from PIL import Image, ImageDraw
    if not rows:
        return
    pw, ph = 480, 360
    pad = 10
    row_hdr = 42
    top_hdr = 46
    width = 2 * pw + 3 * pad
    height = top_hdr + len(rows) * (row_hdr + ph + pad) + pad
    sheet = Image.new("RGB", (width, height), (18, 22, 28))
    draw = ImageDraw.Draw(sheet)
    draw.rectangle([0, 0, width, top_hdr], fill=(28, 38, 52))
    draw.text(
        (pad, 14),
        f"Differential Oracle Contact Sheet: Chaos.exe (Wine, LEFT) vs mnm-native (RIGHT) | {len(rows)} scenario(s)",
        fill=(245, 248, 255),
    )

    for idx, row in enumerate(rows):
        y0 = top_hdr + pad + idx * (row_hdr + ph + pad)
        draw.rectangle([pad, y0, width - pad, y0 + row_hdr], fill=(34, 46, 62))
        eff = row["effectDiff"]
        snd = row["soundDiff"]
        vis = row.get("visualMetrics") or {}
        line1 = (
            f"{row['scenario']} (W:t={row.get('wineTick')} hp={row.get('winePlayerHp')} / "
            f"N:t={row.get('nativeTick')} hp={row.get('nativePlayerHp')}) | "
            f"FX: m={eff['matchedCount']} wOnly={eff['wineCount'] - eff['matchedCount']} "
            f"nOnly={eff['nativeCount'] - eff['matchedCount']} | "
            f"SFX: m={snd['matchedCount']} wOnly={snd['wineCount'] - snd['matchedCount']} "
            f"nOnly={snd['nativeCount'] - snd['matchedCount']}"
        )
        line2 = (
            f"Visual: nonBlk(W/N)={vis.get('wineNonBlackPct', 0)}%/{vis.get('nativeNonBlackPct', 0)}% "
            f"luma={vis.get('wineMeanLuma', 0)}/{vis.get('nativeMeanLuma', 0)} "
            f"rgbW={vis.get('wineMeanRgb')} rgbN={vis.get('nativeMeanRgb')} "
            f"palDelta={vis.get('paletteRgbDelta', 0)}"
        )
        draw.text((pad + 8, y0 + 5), line1, fill=(255, 240, 190))
        draw.text((pad + 8, y0 + 22), line2, fill=(190, 225, 255))

        for col, (label, p_str) in enumerate([("Chaos.exe (Wine)", row.get("winePng")),
                                              ("mnm-native (Pure Native)", row.get("nativePng"))]):
            x0 = pad + col * (pw + pad)
            img_y = y0 + row_hdr
            if p_str and Path(p_str).exists():
                im = Image.open(p_str).convert("RGB").resize((pw, ph))
                sheet.paste(im, (x0, img_y))
            else:
                draw.rectangle([x0, img_y, x0 + pw, img_y + ph], fill=(40, 24, 24))
                draw.text((x0 + 20, img_y + ph // 2), f"Missing {label} screenshot", fill=(255, 160, 160))
            draw.rectangle([x0, img_y, x0 + 210, img_y + 20], fill=(12, 16, 22))
            draw.text((x0 + 6, img_y + 4), label, fill=(255, 255, 255))

    out_png.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_png)


def extract_region_section(cfg_text: str, region_id: int) -> str:
    pattern = re.compile(rf"(\[REGION{region_id}\][^\[]*)", re.IGNORECASE | re.DOTALL)
    m = pattern.search(cfg_text)
    if not m:
        raise ValueError(f"[REGION{region_id}] not found in realm cfg")
    return m.group(1).strip()


def replace_region1_in_celtic_cfg(celtic_cfg_path: Path, src_cfg_path: Path, src_region_id: int) -> None:
    src_text = src_cfg_path.read_text(encoding="latin1", errors="replace")
    src_sec = extract_region_section(src_text, src_region_id)
    # Rename header to [REGION1] so New Game -> Enter Region boots it directly
    src_sec = re.sub(rf"^\[REGION{src_region_id}\]", "[REGION1]", src_sec, count=1, flags=re.IGNORECASE)
    celtic_text = celtic_cfg_path.read_text(encoding="latin1", errors="replace")
    replaced, n = re.subn(
        r"\[REGION1\][^\[]*",
        lambda _m: src_sec + "\r\n\r\n",
        celtic_text,
        count=1,
        flags=re.IGNORECASE | re.DOTALL,
    )
    if n != 1:
        raise ValueError("Failed to replace [REGION1] in disposable Celtic.cfg")
    celtic_cfg_path.write_text(replaced, encoding="latin1")


def ensure_staged_source_game(nocd_dir: Path) -> tuple[Path, Path | None]:
    """Resolve a source game path accepted by prepare-menu-observer.py and run-game.sh."""
    nocd_resolved = nocd_dir.resolve()
    main_repo = find_main_repo()
    manifests_dir = REPO / "working/manifests"
    manifests_dir.mkdir(parents=True, exist_ok=True)
    main_manifest = main_repo / "working/manifests/game-nocd.tsv"
    if not (manifests_dir / "game-nocd.tsv").exists() and main_manifest.exists():
        shutil.copy2(main_manifest, manifests_dir / "game-nocd.tsv")

    if nocd_resolved.is_relative_to((REPO / "working").resolve()):
        return nocd_resolved, None

    exp_parent = REPO / "working/experiments"
    exp_parent.mkdir(parents=True, exist_ok=True)
    tmp_parent = Path(tempfile.mkdtemp(prefix="oracle-src-", dir=exp_parent))
    staged = tmp_parent / "game-nocd"
    subprocess.run(
        ["cp", "-a", "--reflink=auto", str(nocd_resolved), str(staged)],
        check=True,
    )
    return staged, tmp_parent


_PREP_LOCK = threading.Lock()


def parse_offsets(raw: str | None) -> tuple[int, ...]:
    if not raw:
        return DEFAULT_FILMSTRIP_OFFSETS
    vals = sorted({max(0, int(tok.strip())) for tok in raw.split(",") if tok.strip()})
    return tuple(vals) if vals else DEFAULT_FILMSTRIP_OFFSETS


def capture_single_wine_scenario(
    sc: dict,
    staged_source: Path,
    oracle_dll: Path,
    oracle_dll_sha: str,
    verified_hooks: dict,
    effect_names: dict,
    sound_names: dict,
    goldens_dir: Path,
    wine_seconds: int,
    base_wineprefix: Path | None,
    prep_menu,
    prep_shadow,
    observer_dec,
    offsets: tuple[int, ...] = DEFAULT_FILMSTRIP_OFFSETS,
) -> dict:
    with _PREP_LOCK:
        experiment = prep_menu.prepare(campaign_observe=True, source_game=str(staged_source))
    game_dir = experiment / "game"

    # Inject MnmOracle.dll import into the disposable Chaos.exe copy
    shutil.copy2(oracle_dll, game_dir / "MnmOracle.dll")
    patched = prep_shadow.add_import(
        (game_dir / "Chaos.exe").read_bytes(), "MnmOracle.dll", "OracleAnchor", b".mnmorc"
    )
    (game_dir / "Chaos.exe").write_bytes(patched)
    manifest_path = experiment / "manifest.json"
    manifest = json.loads(manifest_path.read_text())
    manifest["staged_sha256"] = hashlib.sha256(patched).hexdigest()
    manifest["oracle_dll_sha256"] = oracle_dll_sha
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")

    # Apply disposable data/config overrides (never touching original/ or working/game-nocd!)
    if "swapRegionFrom" in sc:
        src_cfg_rel, src_rid, src_script_rel = sc["swapRegionFrom"]
        replace_region1_in_celtic_cfg(
            game_dir / "Realms/Celtic/Celtic.cfg",
            game_dir / src_cfg_rel,
            src_rid,
        )
        if src_script_rel:
            shutil.copy2(game_dir / src_script_rel, game_dir / "Realms/Celtic/CelticScript1.CFG")
    if "customScript" in sc:
        (game_dir / "Realms/Celtic/CelticScript1.CFG").write_text(
            sc["customScript"], encoding="latin1"
        )

    tests_root = REPO / "working/tests"
    tests_root.mkdir(parents=True, exist_ok=True)
    run_root = Path(tempfile.mkdtemp(prefix=f"wine-oracle-{sc['name']}-", dir=tests_root))
    prefix = run_root / "wineprefix"
    if base_wineprefix is not None and base_wineprefix.is_dir():
        subprocess.run(["cp", "-a", "--reflink=auto", str(base_wineprefix), str(prefix)], check=True)
    oracle_bin = experiment / "oracle.bin"
    events_bin = experiment / "events.bin"
    server = launcher = display = None
    out_summary = {}

    try:
        with (run_root / "display").open("w+") as dfd, (run_root / "xvfb.log").open("w") as xlog:
            server = subprocess.Popen(
                ["Xvfb", "-displayfd", str(dfd.fileno()), "-screen", "0", "800x600x24", "-nolisten", "tcp"],
                pass_fds=(dfd.fileno(),),
                stdout=xlog,
                stderr=subprocess.STDOUT,
            )
            deadline = time.monotonic() + 10.0
            while time.monotonic() < deadline:
                dfd.seek(0)
                disp_num = dfd.read().strip()
                if disp_num:
                    break
                if server.poll() is not None:
                    raise RuntimeError("Xvfb exited unexpectedly")
                time.sleep(0.1)
            else:
                raise RuntimeError("Timed out waiting for Xvfb display")

        env = {k: v for k, v in os.environ.items() if not k.startswith("MNM_")}
        env.pop("WAYLAND_DISPLAY", None)
        env.pop("DBUS_SESSION_BUS_ADDRESS", None)
        env.pop("SESSION_MANAGER", None)
        env.update(
            DISPLAY=":" + disp_num,
            WINEDEBUG="-all",
            LIBGL_ALWAYS_SOFTWARE="1",
            MNM_VERIFY_ORIGINALS="0",
            MNM_MENU_CAMPAIGN_OBSERVE="Z:" + str(experiment / "campaign.bin").replace("/", "\\"),
            MNM_ORACLE_LOG="Z:" + str(oracle_bin).replace("/", "\\"),
        )
        with (run_root / "launcher.log").open("w") as llog:
            launcher = subprocess.Popen(
                [
                    str(REPO / "tools/run-menu-observer.py"),
                    str(experiment),
                    "--seconds",
                    str(wine_seconds),
                    "--prefix",
                    str(prefix),
                ],
                env=env,
                stdout=llog,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )

        # Wait for Main Menu readiness
        deadline = time.monotonic() + 75.0
        while time.monotonic() < deadline:
            rows = (
                observer_dec.decode(events_bin.read_bytes())
                if events_bin.exists() and (events_bin.stat().st_size - 16) % 64 == 0
                else []
            )
            if any(
                r["event"] in (1, 4)
                and r["menu_id"] == 3
                and r["initialized"] == 1
                and not r["next_screen"]
                and not r["returning"]
                and not r["fade_active"]
                for r in rows
            ):
                break
            if launcher.poll() is not None:
                raise RuntimeError(f"[{sc['name']}] Wine launcher exited before Main Menu ready")
            time.sleep(0.1)
        else:
            raise RuntimeError(f"[{sc['name']}] Main Menu did not become ready within 75s")

        x11 = c.CDLL("libX11.so.6")
        xt = c.CDLL("libXtst.so.6")
        x11.XOpenDisplay.argtypes = [c.c_char_p]
        x11.XOpenDisplay.restype = c.c_void_p
        x11.XFlush.argtypes = x11.XCloseDisplay.argtypes = [c.c_void_p]
        x11.XKeysymToKeycode.argtypes = [c.c_void_p, c.c_ulong]
        x11.XKeysymToKeycode.restype = c.c_uint
        xt.XTestFakeMotionEvent.argtypes = [c.c_void_p, c.c_int, c.c_int, c.c_int, c.c_ulong]
        xt.XTestFakeButtonEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]
        xt.XTestFakeKeyEvent.argtypes = [c.c_void_p, c.c_uint, c.c_int, c.c_ulong]

        display = x11.XOpenDisplay(env["DISPLAY"].encode())
        if not display:
            raise RuntimeError("Failed to open Xvfb display for XTest")

        def move_xy(px: int, py: int):
            xt.XTestFakeMotionEvent(display, -1, px, py, 0)
            x11.XFlush(display)
            time.sleep(0.10)

        def click_xy(px: int, py: int, button: int = 1):
            xt.XTestFakeMotionEvent(display, -1, px, py, 0)
            x11.XFlush(display)
            time.sleep(0.12)
            xt.XTestFakeButtonEvent(display, button, 1, 0)
            x11.XFlush(display)
            time.sleep(0.10)
            xt.XTestFakeButtonEvent(display, button, 0, 0)
            x11.XFlush(display)
            time.sleep(0.12)

        def right_click_xy(px: int, py: int):
            click_xy(px, py, button=3)

        def drag_xy(x0: int, y0: int, x1: int, y1: int, button: int = 1, steps: int = 6):
            xt.XTestFakeMotionEvent(display, -1, x0, y0, 0)
            x11.XFlush(display)
            time.sleep(0.10)
            xt.XTestFakeButtonEvent(display, button, 1, 0)
            x11.XFlush(display)
            time.sleep(0.08)
            for s in range(1, steps + 1):
                ix = x0 + ((x1 - x0) * s) // steps
                iy = y0 + ((y1 - y0) * s) // steps
                xt.XTestFakeMotionEvent(display, -1, ix, iy, 0)
                x11.XFlush(display)
                time.sleep(0.04)
            xt.XTestFakeButtonEvent(display, button, 0, 0)
            x11.XFlush(display)
            time.sleep(0.12)

        def press_key(keysym: int):
            code = x11.XKeysymToKeycode(display, keysym)
            if code == 0:
                return
            xt.XTestFakeKeyEvent(display, code, 1, 0)
            x11.XFlush(display)
            time.sleep(0.08)
            xt.XTestFakeKeyEvent(display, code, 0, 0)
            x11.XFlush(display)
            time.sleep(0.12)

        def rotate_camera_wine(clockwise: bool = True):
            """Try Chaos.exe camera-rotate keys ('.' / ',' and Delete / PageDown)."""
            before_views = {
                r.get("view", 0) for r in read_decoded().get("cameraDialogue", [])[-3:]
            }
            candidates = (0x002E, 0xFF56, 0x005D) if clockwise else (0x002C, 0xFFFF, 0x005B)
            for ks in candidates:
                press_key(ks)
                time.sleep(0.18)
                after_views = {
                    r.get("view", 0) for r in read_decoded().get("cameraDialogue", [])[-2:]
                }
                if after_views and after_views != before_views:
                    break

        cfg_main = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
        cfg_main.read(game_dir / "Interface/MainScreen/screen (MainMenu).cfg")
        rect = list(map(int, cfg_main["TEXTBUTTON_1"]["Rect2"].split(",")))
        click_xy((rect[0] + rect[2]) // 2, (rect[1] + rect[3]) // 2)

        def entry_rows():
            if not events_bin.exists():
                return []
            return [
                r
                for r in observer_dec.decode(events_bin.read_bytes())
                if r["event"] in (9, 10) and r["menu_id"] == 18
            ]

        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            if any(
                r["initialized"] == 1
                and not r["fade_active"]
                and not r["next_screen"]
                and not r["returning"]
                and r["result"] == 4
                for r in entry_rows()
            ):
                break
            time.sleep(0.05)
        else:
            raise RuntimeError(f"[{sc['name']}] Region Entry screen did not become ready")

        cfg_entry = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
        cfg_entry.read(game_dir / "Interface/RegionEntry/screen (Region Entry).cfg")
        r_diff = list(map(int, cfg_entry["RADIOBUTTON_2"]["Rect2"].split(",")))
        click_xy((r_diff[0] + r_diff[2]) // 2, (r_diff[1] + r_diff[3]) // 2)
        r_enter = list(map(int, cfg_entry["TEXTBUTTON_1"]["Rect2"].split(",")))
        click_xy((r_enter[0] + r_enter[2]) // 2, (r_enter[1] + r_enter[3]) // 2)

        # Wait for initial World::Update ticks so gameplay has booted
        min_ticks = int(sc.get("minTicks", 4))
        deadline = time.monotonic() + 45.0
        while time.monotonic() < deadline:
            if oracle_bin.exists() and oracle_bin.stat().st_size >= 48:
                decoded_now = decode_oracle_bin(oracle_bin.read_bytes(), effect_names, sound_names)
                if len(decoded_now["worldTicks"]) >= min_ticks:
                    break
            if launcher.poll() is not None:
                raise RuntimeError(f"[{sc['name']}] Wine launcher exited during gameplay load")
            time.sleep(0.08)
        else:
            raise RuntimeError(f"[{sc['name']}] Chaos.exe did not reach {min_ticks} ticks")

        from PIL import ImageGrab

        def read_decoded() -> dict:
            if oracle_bin.exists() and oracle_bin.stat().st_size >= 48:
                return decode_oracle_bin(oracle_bin.read_bytes(), effect_names, sound_names)
            return {
                "init": None,
                "worldTicks": [],
                "effects": [],
                "sounds": [],
                "animSequences": [],
                "effectTrajectories": [],
                "cameraDialogue": [],
            }

        def wait_for_tick(target_tick: int, max_wait_s: float = 4.0) -> dict:
            end = time.monotonic() + max_wait_s
            dec = read_decoded()
            while len(dec["worldTicks"]) < target_tick and time.monotonic() < end:
                if launcher.poll() is not None:
                    break
                time.sleep(0.025)
                dec = read_decoded()
            return dec

        def capture_filmstrip(
            snap_name: str,
            realm: str,
            region_id: int,
            hero_idx: int,
            mode: str = "ticks",
            roof_cut_toggle_at_idx: int | None = None,
        ) -> dict:
            sc_dir = goldens_dir / snap_name
            frames_dir = sc_dir / "frames"
            frames_dir.mkdir(parents=True, exist_ok=True)
            captured_frames = []
            t_start_wall = time.monotonic()

            def grab_frame(idx: int, offset: int, label: str, dec: dict) -> dict:
                rel_png = f"frames/wine_f{idx:02d}_t+{max(0, offset):02d}.png"
                abs_png = sc_dir / rel_png
                ImageGrab.grab(xdisplay=env["DISPLAY"]).save(abs_png)
                last_wt = dec["worldTicks"][-1] if dec["worldTicks"] else {}
                return {
                    "index": idx,
                    "offset": offset,
                    "label": label,
                    "tick": last_wt.get("tick", len(dec["worldTicks"])),
                    "worldTickSamples": len(dec["worldTicks"]),
                    "wallMs": int(round((time.monotonic() - t_start_wall) * 1000.0)),
                    "png": rel_png,
                    "sha256": hashlib.sha256(abs_png.read_bytes()).hexdigest(),
                    "effectsCount": len(dec["effects"]),
                    "soundsCount": len(dec["sounds"]),
                    "playerCell": last_wt.get("playerCell", [0, 0, 0]),
                    "playerHp": last_wt.get("playerHp", 0),
                }

            if mode == "hermes_dialogue":
                # Do NOT dismiss Hermes immediately: capture arrival -> swoop -> perched A ->
                # perched B (verifying stillness!), then click speech bubble / Return -> depart 1 -> depart 2.
                phases = [
                    (0, 0, "arrival", 0.25, False),
                    (1, 3, "swoop", 0.45, False),
                    (2, 6, "perched_a", 0.65, False),
                    (3, 10, "perched_b", 0.55, True),
                    (4, 16, "depart_1", 0.35, False),
                    (5, 25, "depart_2", 0.65, False),
                ]
                for idx, off, lbl, wait_s, dismiss_after in phases:
                    time.sleep(wait_s)
                    captured_frames.append(grab_frame(idx, off, lbl, read_decoded()))
                    if dismiss_after:
                        click_xy(400, 230)  # Click speech bubble card to dismiss Hermes
                        press_key(0xFF0D)   # Return fallback
                        press_key(0x0020)   # Space fallback
            elif mode == "player_journey":
                # Real player XTest journey on stock Celtic R1:
                # 0: Hermes card -> click OK | 1: select Brownie spell | 2: aim & right-click cast |
                # 3: drag-box select | 4: right-click move/attack | 5: hover/click skull chest |
                # 6: rotate camera | 7: roof-cut toggle + quick-save settle.
                time.sleep(0.55)
                captured_frames.append(grab_frame(0, 0, "01_hermes_ok", read_decoded()))
                click_xy(400, 230)
                press_key(0x0020)
                time.sleep(0.50)

                # Select Brownie icon in bottom-right SpellBox & hover target spot
                click_xy(574, 572)
                move_xy(470, 320)
                time.sleep(0.35)
                captured_frames.append(grab_frame(1, 4, "02_spell_select", read_decoded()))

                # Right-click open ground beside Cornelius to launch arcing THROWCAST summon
                right_click_xy(470, 320)
                time.sleep(0.45)
                captured_frames.append(grab_frame(2, 10, "03_aim_cast", read_decoded()))

                # Wait for summon to land, then drag-select Cornelius + Brownie
                time.sleep(0.85)
                drag_xy(300, 210, 540, 390)
                time.sleep(0.30)
                captured_frames.append(grab_frame(3, 20, "04_drag_select", read_decoded()))

                # Right-click north-east toward Redcap / road to issue move/attack order
                right_click_xy(445, 190)
                time.sleep(0.75)
                captured_frames.append(grab_frame(4, 30, "05_move_attack", read_decoded()))

                # Hover and interact with chest/object next to giant skull
                move_xy(245, 290)
                time.sleep(0.25)
                right_click_xy(245, 290)
                time.sleep(0.45)
                captured_frames.append(grab_frame(5, 40, "06_chest_door", read_decoded()))

                # Rotate camera clockwise and capture
                rotate_camera_wine(True)
                time.sleep(0.45)
                captured_frames.append(grab_frame(6, 50, "07_rotate_cam", read_decoded()))

                # Rotate back + toggle roof-cut HUD button (651, 526)
                rotate_camera_wine(False)
                click_xy(651, 526)
                time.sleep(0.55)
                captured_frames.append(grab_frame(7, 60, "08_save_load", read_decoded()))
            elif mode == "tutorial_island_20s":
                # 12-frame ~20s real playthrough of Tutorial Island (Celtic Region 9 / CelticScript9.CFG)
                time.sleep(1.4)
                captured_frames.append(grab_frame(0, 0, "t00_intro", read_decoded()))

                # Dismiss Event 1 Hermes welcome scroll -> triggers Event 2 (select Zombie 14)
                click_xy(400, 230)
                time.sleep(1.5)
                captured_frames.append(grab_frame(1, 2, "t02_hermes_2", read_decoded()))

                # Click Zombie icon on spell bar (525, 572 is highlighted in full color during Event 2)
                click_xy(525, 572)
                time.sleep(1.3)
                captured_frames.append(grab_frame(2, 4, "t04_select_zmb", read_decoded()))

                # Right-click open ground beside Cornelius to cast Zombie (Event 3 SPELL_CAST 14)
                right_click_xy(470, 315)
                time.sleep(0.45)
                captured_frames.append(grab_frame(3, 6, "t06_cast_arc", read_decoded()))

                time.sleep(1.4)
                captured_frames.append(grab_frame(4, 8, "t08_zmb_spawn", read_decoded()))

                # Dismiss Event 4 MANA explanation scroll
                click_xy(400, 230)
                time.sleep(1.6)
                captured_frames.append(grab_frame(5, 10, "t10_mana_ok", read_decoded()))

                # Drag-select Cornelius + Zombie and dismiss any follow-up scroll
                drag_xy(300, 210, 540, 390)
                time.sleep(1.4)
                captured_frames.append(grab_frame(6, 12, "t12_select", read_decoded()))

                # Order move east along tutorial path
                right_click_xy(520, 280)
                time.sleep(1.6)
                captured_frames.append(grab_frame(7, 14, "t14_march", read_decoded()))

                # Dismiss any triggered Hermes scroll and continue exploring
                click_xy(400, 230)
                time.sleep(1.6)
                captured_frames.append(grab_frame(8, 16, "t16_explore", read_decoded()))

                # Rotate camera clockwise to inspect Tutorial Island
                rotate_camera_wine(True)
                time.sleep(1.4)
                captured_frames.append(grab_frame(9, 17, "t17_rotate", read_decoded()))

                # Rotate back and cast another Zombie if mana allows
                rotate_camera_wine(False)
                right_click_xy(450, 330)
                time.sleep(1.5)
                captured_frames.append(grab_frame(10, 19, "t19_return", read_decoded()))

                time.sleep(1.5)
                captured_frames.append(grab_frame(11, 20, "t20_end", read_decoded()))
            elif mode == "celtic1_playthrough_20s":
                # 12-frame ~20s real playthrough of Celtic Region 1 (stock CelticScript1.CFG)
                time.sleep(0.8)
                captured_frames.append(grab_frame(0, 0, "t00_intro", read_decoded()))

                # Dismiss opening Hermes scroll
                click_xy(400, 230)
                press_key(0x0020)
                time.sleep(1.2)
                captured_frames.append(grab_frame(1, 2, "t02_ready", read_decoded()))

                # Select Brownie & right-click summon
                click_xy(574, 572)
                right_click_xy(470, 320)
                time.sleep(0.5)
                captured_frames.append(grab_frame(2, 4, "t04_cast_brn", read_decoded()))

                time.sleep(1.5)
                captured_frames.append(grab_frame(3, 6, "t06_brn_live", read_decoded()))

                # Select Zombie & cast second summon
                click_xy(525, 572)
                right_click_xy(345, 335)
                time.sleep(0.55)
                captured_frames.append(grab_frame(4, 8, "t08_cast_zmb", read_decoded()))

                time.sleep(1.5)
                captured_frames.append(grab_frame(5, 10, "t10_army_up", read_decoded()))

                # Drag-select warband and send north-east toward Redcap
                drag_xy(280, 200, 540, 400)
                right_click_xy(445, 185)
                time.sleep(1.5)
                captured_frames.append(grab_frame(6, 12, "t12_engage", read_decoded()))

                time.sleep(1.7)
                captured_frames.append(grab_frame(7, 14, "t14_combat_1", read_decoded()))

                time.sleep(1.7)
                captured_frames.append(grab_frame(8, 16, "t16_combat_2", read_decoded()))

                # Rotate camera + roof-cut inspection
                rotate_camera_wine(True)
                time.sleep(1.4)
                captured_frames.append(grab_frame(9, 17, "t17_rotate", read_decoded()))

                rotate_camera_wine(False)
                click_xy(651, 526)
                time.sleep(1.4)
                captured_frames.append(grab_frame(10, 19, "t19_roof_cut", read_decoded()))

                time.sleep(1.5)
                captured_frames.append(grab_frame(11, 20, "t20_end", read_decoded()))
            elif mode == "spell_cast_cancel":
                # Real player XTest journey exercising spell select, consecutive right-click casts,
                # left-click cancel, second spell arm + Escape cancel, and post-cancel move order.
                time.sleep(0.55)
                click_xy(400, 230)
                press_key(0x0020)
                time.sleep(0.45)

                # 0: Click Brownie icon (574, 572) & hover valid ground
                click_xy(574, 572)
                move_xy(470, 320)
                time.sleep(0.30)
                captured_frames.append(grab_frame(0, 0, "01_arm_brownie", read_decoded()))

                # 1: Right-click cast #1 (Chaos.exe mode 2 keeps Brownie armed)
                right_click_xy(470, 320)
                time.sleep(0.45)
                captured_frames.append(grab_frame(1, 5, "02_cast_1_arc", read_decoded()))

                # 2: Consecutive right-click cast #2 without re-clicking HUD icon
                right_click_xy(345, 335)
                time.sleep(0.45)
                captured_frames.append(grab_frame(2, 10, "03_cast_2_consec", read_decoded()))

                # 3: Left-click open terrain to cancel armed spell
                click_xy(300, 250)
                time.sleep(0.35)
                captured_frames.append(grab_frame(3, 14, "04_lclick_cancel", read_decoded()))

                # 4: Arm Zombie icon (525, 572)
                click_xy(525, 572)
                move_xy(455, 310)
                time.sleep(0.30)
                captured_frames.append(grab_frame(4, 18, "05_arm_hotkey", read_decoded()))

                # 5: Cancel armed spell (left-click empty ground so Escape does not open Battle MiniMenu)
                click_xy(300, 250)
                time.sleep(0.30)
                captured_frames.append(grab_frame(5, 22, "06_esc_cancel", read_decoded()))

                # 6: Drag-select warband & right-click move order after cancel
                drag_xy(290, 210, 540, 390)
                right_click_xy(455, 200)
                time.sleep(0.65)
                captured_frames.append(grab_frame(6, 30, "07_move_after", read_decoded()))

                # 7: Settle
                time.sleep(0.75)
                captured_frames.append(grab_frame(7, 40, "08_settle", read_decoded()))
            elif mode == "pause_menu_save_load":
                # Real player XTest journey exercising Chaos.exe Battle MiniMenu (Escape ->
                # Preferences -> Escape -> Cancel -> resumed simulation ticks).
                time.sleep(0.55)
                click_xy(400, 230)
                press_key(0x0020)
                time.sleep(0.40)
                captured_frames.append(grab_frame(0, 0, "01_playing", read_decoded()))

                # Cast Brownie before opening in-battle menu
                click_xy(574, 572)
                right_click_xy(470, 320)
                click_xy(300, 250)  # Left-click disarm before pressing Escape
                time.sleep(0.65)
                captured_frames.append(grab_frame(1, 10, "02_pre_pause", read_decoded()))

                # Press Escape to open Battle MiniMenu (pauses world ticks)
                press_key(0xFF1B)
                time.sleep(0.45)
                captured_frames.append(grab_frame(2, 12, "03_menu_open", read_decoded()))

                # Click Preferences in Campaign MiniMenu (TEXTBUTTON_3: Rect2=250,280,550,320 -> 400,300)
                click_xy(400, 300)
                time.sleep(0.45)
                captured_frames.append(grab_frame(3, 14, "04_preferences", read_decoded()))

                # Escape from Preferences back to MiniMenu
                press_key(0xFF1B)
                time.sleep(0.45)
                captured_frames.append(grab_frame(4, 16, "05_menu_return", read_decoded()))

                # Click Cancel in Campaign MiniMenu (TEXTBUTTON_5: Rect2=250,380,550,420 -> 400,400)
                click_xy(400, 400)
                time.sleep(0.55)
                captured_frames.append(grab_frame(5, 22, "06_resumed", read_decoded()))

                # Issue move order and let ticks advance post-resume
                right_click_xy(460, 220)
                time.sleep(0.85)
                captured_frames.append(grab_frame(6, 40, "07_diverged", read_decoded()))

                time.sleep(0.65)
                captured_frames.append(grab_frame(7, 46, "08_reloaded", read_decoded()))
            elif mode == "camera_rotation":
                # Real player XTest journey exercising full 4-view 360-degree camera rotation,
                # casting while rotated, arrow panning while rotated, and CCW reverse rotation.
                time.sleep(0.55)
                click_xy(400, 230)
                press_key(0x0020)
                time.sleep(0.40)
                captured_frames.append(grab_frame(0, 0, "01_view0_start", read_decoded()))

                # Rotate CW #1
                rotate_camera_wine(True)
                time.sleep(0.35)
                captured_frames.append(grab_frame(1, 4, "02_rot_cw_1", read_decoded()))

                # Arm Brownie & cast while rotated, then left-click cancel
                click_xy(574, 572)
                right_click_xy(460, 315)
                time.sleep(0.45)
                click_xy(300, 250)
                captured_frames.append(grab_frame(2, 10, "03_cast_rotated", read_decoded()))

                # Rotate CW #2
                rotate_camera_wine(True)
                time.sleep(0.35)
                captured_frames.append(grab_frame(3, 14, "04_rot_cw_2", read_decoded()))

                # Pan camera with arrow keys while rotated & right-click move order
                press_key(0xFF53)  # Right
                press_key(0xFF53)
                press_key(0xFF52)  # Up
                right_click_xy(440, 290)
                time.sleep(0.40)
                captured_frames.append(grab_frame(4, 20, "05_pan_rotated", read_decoded()))

                # Rotate CW #3
                rotate_camera_wine(True)
                time.sleep(0.35)
                captured_frames.append(grab_frame(5, 24, "06_rot_cw_3", read_decoded()))

                # Rotate CW #4 -> full 360 home
                rotate_camera_wine(True)
                time.sleep(0.35)
                captured_frames.append(grab_frame(6, 28, "07_rot_360_home", read_decoded()))

                # Rotate CCW once
                rotate_camera_wine(False)
                time.sleep(0.40)
                captured_frames.append(grab_frame(7, 32, "08_rot_ccw", read_decoded()))
            elif mode == "multi_wizard_combat":
                # Real player XTest journey on Celtic R1 with rival wizard Camulos deployed nearby
                # (no TRAPs: both wizards cast spells and fight interactively).
                time.sleep(0.55)
                click_xy(400, 230)
                press_key(0x0020)
                time.sleep(0.35)
                captured_frames.append(grab_frame(0, 0, "01_wizards_ready", read_decoded()))

                # Summon Brownie
                click_xy(574, 572)
                right_click_xy(470, 320)
                time.sleep(0.55)
                captured_frames.append(grab_frame(1, 6, "02_cast_brownie", read_decoded()))

                # Summon Zombie & let Camulos AI cast back
                click_xy(525, 572)
                right_click_xy(345, 335)
                click_xy(300, 250)  # Disarm
                time.sleep(1.10)
                captured_frames.append(grab_frame(2, 22, "03_army_summoned", read_decoded()))

                # Drag-select warband
                drag_xy(280, 200, 550, 400)
                time.sleep(0.35)
                captured_frames.append(grab_frame(3, 26, "04_ctrl_group", read_decoded()))

                # Right-click attack toward Camulos
                right_click_xy(445, 195)
                time.sleep(0.95)
                captured_frames.append(grab_frame(4, 40, "05_engage_rivals", read_decoded()))

                # Cast additional spell toward enemy position
                click_xy(574, 572)
                right_click_xy(445, 220)
                time.sleep(0.85)
                captured_frames.append(grab_frame(5, 50, "06_fireball_duel", read_decoded()))

                # Rotate camera mid-combat
                rotate_camera_wine(True)
                time.sleep(0.80)
                captured_frames.append(grab_frame(6, 62, "07_combat_rot", read_decoded()))

                # Rotate back & capture late clash
                rotate_camera_wine(False)
                time.sleep(1.00)
                captured_frames.append(grab_frame(7, 78, "08_clash_end", read_decoded()))
            else:
                # Dismiss any opening dialogue card (except roof_cut which already dismissed it)
                if roof_cut_toggle_at_idx is None:
                    press_key(0x0020)
                base_dec = read_decoded()
                base_tick = len(base_dec["worldTicks"])
                for idx, off in enumerate(offsets):
                    if roof_cut_toggle_at_idx is not None and idx == roof_cut_toggle_at_idx:
                        click_xy(651, 526)  # Bottom-right house roof-cut button on Chaos.exe 800x600 HUD
                        time.sleep(0.20)
                    dec = wait_for_tick(base_tick + off, max_wait_s=max(1.2, off * 0.14 + 0.8))
                    captured_frames.append(grab_frame(idx, off, f"t+{off}", dec))
                    if idx == 1 and roof_cut_toggle_at_idx is None:
                        # Second Space tap in case a mid-opening card popped up
                        press_key(0x0020)

            clamped_hero = max(0, min(hero_idx, len(captured_frames) - 1))
            hero_src = sc_dir / captured_frames[clamped_hero]["png"]
            wine_png = sc_dir / "wine.png"
            shutil.copy2(hero_src, wine_png)

            decoded = read_decoded()
            last_wt = decoded["worldTicks"][-1] if decoded["worldTicks"] else {}
            trace_out = {
                "scenario": snap_name,
                "realm": realm,
                "regionId": region_id,
                "sourceSha256": EXPECTED_NOCD_SHA256,
                "oracleDllSha256": oracle_dll_sha,
                "verifiedHooks": verified_hooks,
                "init": decoded["init"],
                "tick": last_wt.get("tick", 0),
                "cameraView": last_wt.get("cameraView", 0),
                "playerCell": last_wt.get("playerCell", [0, 0, 0]),
                "playerHp": last_wt.get("playerHp", 0),
                "creatureCount": last_wt.get("creatureCount", 0),
                "worldTickSamples": len(decoded["worldTicks"]),
                "frames": captured_frames,
                "effects": decoded["effects"],
                "sounds": decoded["sounds"],
                "animSequences": decoded["animSequences"],
                "effectTrajectories": decoded["effectTrajectories"],
                "cameraDialogue": decoded["cameraDialogue"],
                "simSnapshots": decoded["simSnapshots"],
                "winePngSha256": hashlib.sha256(wine_png.read_bytes()).hexdigest(),
            }
            (sc_dir / "wine_trace.json").write_text(json.dumps(trace_out, indent=2) + "\n")
            info = {
                "dir": str(sc_dir),
                "tick": trace_out["tick"],
                "playerHp": trace_out["playerHp"],
                "frames": len(captured_frames),
                "effects": len(decoded["effects"]),
                "sounds": len(decoded["sounds"]),
                "animSequences": len(decoded["animSequences"]),
                "effectTrajectories": len(decoded["effectTrajectories"]),
                "cameraDialogue": len(decoded["cameraDialogue"]),
                "simSnapshots": len(decoded["simSnapshots"]),
                "installedMask": (decoded["init"] or {}).get("installedMask", 0),
            }
            print(
                f"[WINE_CAPTURE] {snap_name} tick={trace_out['tick']} hp={trace_out['playerHp']} "
                f"frames={info['frames']} hooksMask=0x{info['installedMask']:x} "
                f"effects={info['effects']} sounds={info['sounds']} "
                f"anims={info['animSequences']} traj={info['effectTrajectories']} "
                f"camDlg={info['cameraDialogue']} sim={info['simSnapshots']} saved={sc_dir}",
                flush=True,
            )
            return info

        out_summary[sc["name"]] = capture_filmstrip(
            sc["name"],
            sc["realm"],
            sc["regionId"],
            int(sc.get("heroFrameIndex", 3)),
            mode=str(sc.get("captureMode", "ticks")),
        )

        # Capture celtic1_roof_cut multi-frame strip (before + toggle + after) in the same Wine launch
        if sc.get("alsoCaptureRoofCut"):
            out_summary["celtic1_roof_cut"] = capture_filmstrip(
                "celtic1_roof_cut",
                "Celtic",
                1,
                3,
                mode="ticks",
                roof_cut_toggle_at_idx=2,
            )
    except Exception:
        for log_name in ("launcher.log", "xvfb.log"):
            lp = run_root / log_name
            if lp.exists():
                lines = lp.read_text(errors="replace").splitlines()[-25:]
                if lines:
                    print(f"--- [{sc['name']}] {log_name} tail ---", file=sys.stderr)
                    print("\n".join(lines), file=sys.stderr)
        raise
    finally:
        if display:
            x11.XCloseDisplay(display)
        if launcher is not None and launcher.poll() is None:
            os.killpg(launcher.pid, signal.SIGTERM)
            try:
                launcher.wait(timeout=5)
            except subprocess.TimeoutExpired:
                os.killpg(launcher.pid, signal.SIGKILL)
                launcher.wait()
        if prefix.exists():
            subprocess.run(
                ["wineserver", "-k"],
                env=dict(os.environ, WINEPREFIX=str(prefix)),
                stdout=subprocess.DEVNULL,
                stderr=subprocess.DEVNULL,
                timeout=10,
                check=False,
            )
        if server is not None:
            server.terminate()
            try:
                server.wait(timeout=5)
            except subprocess.TimeoutExpired:
                server.kill()
                server.wait()
        shutil.rmtree(run_root, ignore_errors=True)
        try:
            with _PREP_LOCK:
                sys.path.insert(0, str(REPO / "tools"))
                from experiment_environment import release as release_env

                release_env(experiment / "game")
        except Exception:
            pass
        shutil.rmtree(experiment, ignore_errors=True)

    return out_summary


def capture_wine_goldens(args) -> dict:
    t0 = time.monotonic()
    nocd_dir = resolve_media_dir(args.nocd_dir, "game-nocd")
    clean_dir = resolve_media_dir(args.clean_dir, "game-clean")
    goldens_dir = args.goldens.resolve()
    goldens_dir.mkdir(parents=True, exist_ok=True)

    verify_originals()
    verified_hooks = verify_hook_prologues(nocd_dir / "Chaos.exe")
    effect_names = read_pe32_effect_names(nocd_dir / "Chaos.exe")
    sound_names, _ = parse_sounds_ini(clean_dir)

    build_mod = load_module("build_oracle", "tools/build-differential-oracle.py")
    oracle_dll = Path(build_mod.build())
    oracle_dll_sha = hashlib.sha256(oracle_dll.read_bytes()).hexdigest()

    prep_menu = load_module("prep_menu", "tools/prepare-menu-observer.py")
    prep_shadow = load_module("prep_shadow", "tools/prepare-shadow-experiment.py")
    observer_dec = load_module("menu_dec", "tools/test-menu-observer.py")

    staged_source, staged_source_cleanup = ensure_staged_source_game(nocd_dir)
    main_repo = find_main_repo()
    local_policy = main_repo / "working/storage-policy-local.json"
    if "MNM_WORKING_STORAGE_POLICY" not in os.environ and local_policy.is_file():
        os.environ["MNM_WORKING_STORAGE_POLICY"] = str(local_policy)

    # Reuse existing initialized working/wineprefix via reflink copy to avoid 15s cold wineboot per worker
    base_prefix = None
    for cand in (REPO / "working/wineprefix", main_repo / "working/wineprefix"):
        if (cand / "system.reg").is_file():
            base_prefix = cand
            break

    # Filter requested scenarios by suite and optional name list
    suite = getattr(args, "suite", "all")
    to_run = [
        sc
        for sc in select_scenarios(ORACLE_SCENARIOS, suite=suite, requested=args.scenarios)
        if not sc.get("derivedFrom")
    ]

    captured_scenarios = {}
    errors = []
    offsets = parse_offsets(getattr(args, "offsets", None))
    try:
        # experiment_environment enforces at most 2 concurrent game clones
        jobs = max(1, min(int(args.jobs), 2, len(to_run))) if to_run else 1
        with ThreadPoolExecutor(max_workers=jobs) as pool:
            futs = {
                pool.submit(
                    capture_single_wine_scenario,
                    sc,
                    staged_source,
                    oracle_dll,
                    oracle_dll_sha,
                    verified_hooks,
                    effect_names,
                    sound_names,
                    goldens_dir,
                    args.wine_seconds,
                    base_prefix,
                    prep_menu,
                    prep_shadow,
                    observer_dec,
                    offsets,
                ): sc["name"]
                for sc in to_run
            }
            for fut in as_completed(futs):
                sc_name = futs[fut]
                try:
                    captured_scenarios.update(fut.result())
                except Exception as exc:
                    errors.append(f"{sc_name}: {exc}")
                    print(f"[WINE_CAPTURE_ERR] {sc_name}: {exc}", file=sys.stderr, flush=True)
    finally:
        if staged_source_cleanup is not None:
            shutil.rmtree(staged_source_cleanup, ignore_errors=True)
        verify_originals()

    elapsed = round(time.monotonic() - t0, 1)
    print(
        f"[WINE_CAPTURE_SUMMARY] captured={len(captured_scenarios)} errors={len(errors)} "
        f"wallSec={elapsed}s goldens={goldens_dir}",
        flush=True,
    )
    if errors:
        raise RuntimeError(f"Wine oracle capture had {len(errors)} failure(s): " + "; ".join(errors))
    return {"captured": captured_scenarios, "goldensDir": str(goldens_dir), "wallSec": elapsed}


def run_diff(args) -> dict:
    nocd_dir = resolve_media_dir(args.nocd_dir, "game-nocd")
    clean_dir = resolve_media_dir(args.clean_dir, "game-clean")
    goldens_dir = args.goldens.resolve()
    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    effect_names = read_pe32_effect_names(nocd_dir / "Chaos.exe")
    sound_names, sound_groups = parse_sounds_ini(clean_dir)

    suite = getattr(args, "suite", "all")
    selected_defs = select_scenarios(ORACLE_SCENARIOS, suite=suite, requested=args.scenarios)
    selected_order = [sc["name"] for sc in selected_defs]
    discovered = {
        p.name for p in goldens_dir.iterdir() if p.is_dir() and (p / "wine_trace.json").exists()
    } if goldens_dir.is_dir() else set()
    explicit_selection = (suite != "all") or bool(args.scenarios and args.scenarios.lower() != "all")
    if explicit_selection:
        golden_scenarios = selected_order
    else:
        golden_scenarios = [s for s in selected_order if s in discovered] + sorted(
            discovered - set(selected_order)
        )
        if not golden_scenarios:
            golden_scenarios = selected_order

    auditor_bin = Path(args.auditor).resolve()
    if not auditor_bin.is_file():
        raise FileNotFoundError(f"Auditor binary not found: {auditor_bin}")

    native_out = out_dir / "native-capture"
    scripts_dir = native_out / "_scripts"
    scripts_dir.mkdir(parents=True, exist_ok=True)
    for sc in ORACLE_SCENARIOS:
        if sc.get("customScript"):
            (scripts_dir / f"{sc['name']}.cfg").write_text(sc["customScript"], encoding="latin-1")

    sc_arg = ",".join(golden_scenarios) if golden_scenarios else (args.scenarios or "all")
    env = dict(os.environ)
    for k in ("SESSION_MANAGER", "KDE_FULL_SESSION"):
        env.pop(k, None)
    env.update(
        DBUS_SESSION_BUS_ADDRESS="disabled:",
        XDG_CURRENT_DESKTOP="",
        QT_ACCESSIBILITY="0",
        QT_QPA_PLATFORM="xcb",
        QT_QPA_PLATFORMTHEME="generic",
        QT_XCB_GL_INTEGRATION="xcb_glx",
        LIBGL_ALWAYS_SOFTWARE="1",
    )
    offsets = parse_offsets(getattr(args, "offsets", None))
    offsets_arg = ",".join(str(x) for x in offsets)
    subprocess.run(
        [
            "xvfb-run", "-a", "-s", "-screen 0 1280x800x24 +extension GLX",
            str(auditor_bin), str(clean_dir),
            "--oracle-capture", str(native_out),
            "--oracle-scripts-dir", str(scripts_dir),
            "--oracle-scenarios", sc_arg,
            "--oracle-offsets", offsets_arg,
        ],
        env=env,
        check=True,
    )

    scenario_names = golden_scenarios or sorted(
        p.name for p in native_out.iterdir() if p.is_dir() and (p / "native_trace.json").exists()
    )

    filmstrips_dir = out_dir / "filmstrips"
    gifs_dir = out_dir / "gifs"
    emit_gifs = not getattr(args, "no_gifs", False)
    gif_duration_ms = int(getattr(args, "gif_duration_ms", 450))

    rows = []
    for name in scenario_names:
        w_dir = goldens_dir / name
        n_dir = native_out / name
        w_trace = json.loads((w_dir / "wine_trace.json").read_text()) if (w_dir / "wine_trace.json").exists() else {}
        n_trace = json.loads((n_dir / "native_trace.json").read_text()) if (n_dir / "native_trace.json").exists() else {}
        eff_diff = diff_effects(w_trace.get("effects", []), n_trace.get("effects", []), effect_names)
        snd_diff = diff_sounds(w_trace.get("sounds", []), n_trace.get("sounds", []), sound_names, sound_groups)
        anim_diff = diff_anim_blocks(w_trace.get("animSequences", []), n_trace.get("animSequences", []))
        traj_diff = diff_trajectories(
            w_trace.get("effectTrajectories", []), n_trace.get("effectTrajectories", []), effect_names
        )
        cam_diff = diff_camera_dialogue(
            w_trace.get("cameraDialogue", []), n_trace.get("cameraDialogue", [])
        )
        sim_diff = diff_sim_snapshots(
            w_trace.get("simSnapshots", []), n_trace.get("simSnapshots", [])
        )
        journey_diff = diff_journey_telemetry(name, n_trace.get("journeyTelemetry"))
        telem_flags = (
            anim_diff["flags"]
            + traj_diff["flags"]
            + cam_diff["flags"]
            + sim_diff["flags"]
            + journey_diff["flags"]
        )
        w_png = w_dir / "wine.png"
        n_png = n_dir / "native.png"
        vis = compute_image_metrics(w_png, n_png) if (w_png.exists() and n_png.exists()) else None
        w_frames = _resolve_frame_entries(w_dir, w_trace, w_png)
        n_frames = _resolve_frame_entries(n_dir, n_trace, n_png)
        cadence = analyze_filmstrip_cadence(name, w_frames, n_frames)

        row = {
            "scenario": name,
            "scriptAligned": bool(n_trace.get("scriptAligned", False)),
            "wineTick": w_trace.get("tick"),
            "nativeTick": n_trace.get("tick"),
            "winePlayerHp": w_trace.get("playerHp"),
            "nativePlayerHp": n_trace.get("playerHp"),
            "winePlayerCell": w_trace.get("playerCell"),
            "nativePlayerCell": n_trace.get("playerCell"),
            "winePng": str(w_png) if w_png.exists() else None,
            "nativePng": str(n_png) if n_png.exists() else None,
            "wineFrames": w_frames,
            "nativeFrames": n_frames,
            "cadence": cadence,
            "effectDiff": eff_diff,
            "soundDiff": snd_diff,
            "animDiff": anim_diff,
            "trajectoryDiff": traj_diff,
            "cameraDialogueDiff": cam_diff,
            "simStateDiff": sim_diff,
            "journeyDiff": journey_diff,
            "telemetryFlags": telem_flags,
            "journeyTelemetry": n_trace.get("journeyTelemetry"),
            "visualMetrics": vis,
        }
        strip_path = filmstrips_dir / f"{name}_filmstrip.png"
        if render_scenario_filmstrip(row, strip_path):
            row["filmstripPng"] = str(strip_path)
        if emit_gifs:
            gif_path = gifs_dir / f"{name}.gif"
            if render_scenario_gif(row, gif_path, duration_ms=gif_duration_ms):
                row["animatedGif"] = str(gif_path)

        rows.append(row)
        all_flags = cadence["flags"] + telem_flags
        flags_txt = f" FLAGS={all_flags}" if all_flags else ""
        print(
            f"[ORACLE_DIFF] {name:24s}: frames(W/N)={cadence['wineFrameCount']}/{cadence['nativeFrameCount']} "
            f"motion(W/N)={cadence['wineTotalMotionPct']}%/{cadence['nativeTotalMotionPct']}% "
            f"fx(m={eff_diff['matchedCount']} w={len(eff_diff['wineOnly'])} "
            f"n={len(eff_diff['nativeOnly'])}) sfx(m={snd_diff['matchedCount']} "
            f"w={len(snd_diff['wineOnly'])} n={len(snd_diff['nativeOnly'])}) "
            f"ani(W={anim_diff['wineRecords']}/N={anim_diff['nativeRecords']}) "
            f"traj(W={traj_diff['wineSamples']}/N={traj_diff['nativeSamples']}) "
            f"sim(W={sim_diff['wine']['snapshotCount']}/N={sim_diff['native']['snapshotCount']}) "
            f"palDelta={vis.get('paletteRgbDelta') if vis else '-'}{flags_txt}",
            flush=True,
        )

    sheet_path = out_dir / "oracle_comparison_sheet.png"
    render_comparison_sheet(rows, sheet_path)
    overview_path = out_dir / "oracle_filmstrip_overview.png"
    render_filmstrip_overview_sheet(rows, overview_path)
    report = {
        "goldensDir": str(goldens_dir),
        "nativeDir": str(native_out),
        "comparisonSheet": str(sheet_path),
        "filmstripOverviewSheet": str(overview_path),
        "filmstripsDir": str(filmstrips_dir),
        "gifsDir": str(gifs_dir) if emit_gifs else None,
        "offsets": list(offsets),
        "scenarioCount": len(rows),
        "flaggedScenarios": [
            r["scenario"] for r in rows if (r["cadence"]["flags"] or r.get("telemetryFlags"))
        ],
        "scenarios": rows,
    }
    report_path = out_dir / "oracle_diff_report.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(
        f"[ORACLE_DIFF] Report:    {report_path}\n"
        f"[ORACLE_DIFF] Sheet:     {sheet_path}\n"
        f"[ORACLE_DIFF] Overview:  {overview_path}\n"
        f"[ORACLE_DIFF] Filmstrips:{filmstrips_dir}\n"
        f"[ORACLE_DIFF] GIFs:      {gifs_dir if emit_gifs else 'disabled'}",
        flush=True,
    )
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="cmd", required=True)

    for name in ("capture-wine", "diff", "run"):
        sp = sub.add_parser(name)
        sp.add_argument("--nocd-dir", type=Path, default=None)
        sp.add_argument("--clean-dir", type=Path, default=None)
        sp.add_argument("--goldens", type=Path, default=REPO / "working/oracle-goldens")
        sp.add_argument("--out", type=Path, default=REPO / "working/oracle-diff")
        sp.add_argument("--scenarios", default="all")
        sp.add_argument(
            "--suite",
            choices=("all", "interactive", "scripted", "visual-smoke"),
            default="all",
            help="Filter scenario suite: all, interactive, scripted, or visual-smoke (curated visual/UX smoke set)",
        )
        sp.add_argument(
            "--offsets",
            default=",".join(str(x) for x in DEFAULT_FILMSTRIP_OFFSETS),
            help="Comma-separated relative tick offsets for filmstrips & GIFs (default: 0,3,6,10,16,25)",
        )
        sp.add_argument("--gif-duration-ms", type=int, default=450)
        sp.add_argument("--no-gifs", action="store_true")
        sp.add_argument("--wine-seconds", type=int, default=75)
        sp.add_argument("--jobs", type=int, default=2)
        sp.add_argument(
            "--auditor",
            type=Path,
            default=REPO / "working/build/qt-shell/pure-native-campaign-auditor",
        )

    args = parser.parse_args()
    if args.cmd == "capture-wine":
        capture_wine_goldens(args)
    elif args.cmd == "diff":
        run_diff(args)
    elif args.cmd == "run":
        capture_wine_goldens(args)
        run_diff(args)


if __name__ == "__main__":
    main()
