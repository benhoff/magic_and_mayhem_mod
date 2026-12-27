#!/usr/bin/env python3
"""End-to-end full-map milestone differential verifier: live PE32 Chaos.exe vs Pure Native.

Plays 7 representative full campaign maps across all 3 realms all the way to Victory using
identical deterministic NetClient / ScriptManager command scripts and compares milestones
(not tick-by-tick RNG trajectories):
  1. celtic1_forest_of_pain      — Celtic 1 (Diff 1): trap, Redcaps, Camulos boss death,
                                   Death Portal EVENT_16, +10/+40 = 50 XP, portal exit -> Victory.
  2. celtic9_tutorial_island     — Celtic 9 (Diff 1): TutorialCommand / InterfaceCommand
                                   progression, Mana Sprite (19) & Bottle (4) pickups, Skeleton One,
                                   Redcap One, Tutus Magus boss death, Portal EVENT_89 -> Victory.
  3. medieval6_broceliande       — Medieval 6 (Diff 0): bridge destruction EVENT_73,
                                   rival wizards Esclados & Mange + ally Ariadne, Esclados
                                   boss death (EVENT_68 +50 XP) + Death Portal EVENT_67,
                                   Tower Door trigger EVENT_38..42 (Sound 1046), Portal exit -> Victory.
  4. celtic2_plains_of_greenhenge — Celtic 2 (Diff 0): Storm Lightning traps, Regus Unicorn
                                   (+10 XP), Brownie summon, Camulos death (+60 XP) & Tincal (99)
                                   loot drop + pickup (+40 XP, ItemGained=2), Portal EVENT_28 -> Victory.
  5. celtic4_fiddlers_green      — Celtic 4 (Diff 0): Mana Sprite (19) pickup & use_item refill,
                                   scripted Syrinx Pipes (27) gift (+10 XP), Tavern Door collapse
                                   EVENT_58 (Sound 1046), Yeorick death (+60 XP), Portal EVENT_35 -> Victory.
  6. greek2_thessaly             — Greek 2 (Diff 0, fixed layout): Ornithopter (84) airborne
                                   flight across map X-wrap, 2x Mana Sprite (19) pickups & stacked
                                   use_item refills, Super Fireball (89) AoE + terrainDeltas, key
                                   ally Lucan, rival wizard Aeolus death (+50 XP), Portal EVENT_37 -> Victory.
  7. medieval15_anglesey         — Medieval 15 (Diff 0): late-game fortress with 20 simultaneous
                                   tick-1 totems, pressure-plate East Door (EVT 154/155, Sound 1019),
                                   Mana Sprite (19) pickup, IronSkin + Ornithopter + Invisibility +
                                   Haste flight escape, Portal EVENT_2 -> Victory.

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
    boss_pe32_owner: int | None
    boss_name: str
    expected_items: tuple[int, ...]
    required_sfx: tuple[int, ...]
    required_portal_effect_types: tuple[int, ...] = (62, 65, 78)
    required_world_obj_spawns: tuple[int, ...] = ()
    required_world_obj_despawns: tuple[int, ...] = ()
    min_terrain_deltas: int = 0
    require_player_airborne: bool = False
    player_pe32_owner: int = 0
    expected_xp_is_min: bool = False


CELTIC1_COMMANDS = """\
reseed 1 18
move 5 0 31 52 5
move 260 0 44 27 4
move_owner 680 0 1
cast_owner 700 71 0 1
cast_owner 715 71 0 1
cast_owner 730 71 0 1
cast_owner 745 71 0 1
move_owner 755 0 1
cast_owner 770 71 0 1
cast_owner 785 71 0 1
cast_owner 800 71 0 1
cast_owner 815 71 0 1
attack_owner 830 0 1
move_portal 855 0
move_portal 915 0
move_portal 975 0
move_portal 1035 0
move_portal 1095 0
move_portal 1155 0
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
        # Step 4 tiles west at t=975 so point-blank Super Fireball (89) at Esclados (~[54,5,7])
        # never self-splashes Cornelius in live Wine, then cast IronSkin (74) + 28x Super
        # Fireball (89) with mid-burst Cure (41) sustain -> Esclados dies by ~t=1230, then walk
        # directly west to MF57 Door Trigger [11, 8, 7] (E38..42, SFX 1046), Cure (41), and enter
        # Esclados's Death Portal (E67, SFX 1040/1041).
        "move 975 0 49 4 7",
        "cast_owner 995 74 0 1",
    ]
    t = 1005
    for i in range(28):
        if i == 12:
            lines.append(f"cast_owner {t} 41 0 1")
            t += 10
        if i == 10:
            lines.append(f"move_owner {t} 0 2")
            t += 12
        lines.append(f"cast_owner {t} 89 0 2")
        t += 8
    lines.extend([
        f"attack_owner {t} 0 2",
        f"cast_owner {t+30} 41 0 1",
        f"move {t+42} 0 11 8 7",
        f"move {t+260} 0 11 8 7",
        f"move {t+460} 0 11 8 7",
        f"cast_owner {t+585} 41 0 1",
        f"move_portal {t+595} 0",
        f"move_portal {t+735} 0",
        f"move_portal {t+875} 0",
        f"move_portal {t+1015} 0",
        f"move_portal {t+1155} 0",
    ])
    return "\n".join(lines) + "\n"


def _build_celtic2_commands() -> str:
    lines = [
        "reseed 1 18",
        # Grab Mana Sprite [55,17,3], visit CP1 PoP1 [18,16,10] (E22 Storm + E25 Camulos)
        # and Regus [13,29,7] (E38 +10 XP), then head south to Camulos [20,55,3], summon
        # Brownie (1), defeat Camulos (drops Tincal 99!), pick up Tincal (E40 +40 XP + ItemGained=2),
        # and exit through Portal E28.
        "move 5 0 55 17 3",
        "move 45 0 18 16 10",
        "move 260 0 18 16 10",
        "move 430 0 13 29 7",
        "move 580 0 20 50 3",
        "move 760 0 20 55 3",
        "cast 850 1 0 -1 -1 -1 -1 -1 2 0",
        "move_owner 900 0 1",
        "attack_owner 920 -1 1",
    ]
    t = 930
    for i in range(14):
        if i == 5:
            lines.append(f"stop {t} 0")
            lines.append(f"use_item {t+4} 0 0")
            t += 10
        if i % 2 == 0:
            lines.append(f"move_owner {t} 0 1")
            t += 8
        lines.append(f"cast_owner {t} 71 0 1")
        t += 12
    lines.append(f"attack_owner {t} 0 1")
    for it in range(t + 15, t + 195, 45):
        lines.append(f"move_item {it} 0 99")
    for pt in range(t + 205, t + 860, 60):
        lines.append(f"move_portal {pt} 0")
    return "\n".join(lines) + "\n"


def _build_celtic4_commands() -> str:
    lines = [
        "reseed 1 18",
        # Walk to Mana Sprite [53,5,7], close on Yeorick inside the Tavern (triggers E29 Syrinx
        # Pipes 27 gift + E42 +10 XP), then burst kill 190-HP Yeorick indoors using Fireball (71)
        # + use_item Mana Sprite (+30 mana; Lightning 72 is authentically blocked by the Tavern
        # roof at z=13 per Chaos.exe 0x00494221 -> 0x0048a270), collapsing Tavern Door E58
        # (SFX 1046) and opening Exit Portal E35 -> Victory.
        "move 5 0 45 25 5",
        "move 220 0 53 5 7",
        "move_item 420 0 19",
        "move_owner 560 0 1",
        "move_owner 760 0 1",
        "move_owner 960 0 1",
        "move_owner 1100 0 1",
        "cast_owner 1152 71 0 1",
        "cast_owner 1154 71 0 1",
        "cast_owner 1156 71 0 1",
        "cast_owner 1158 71 0 1",
        "cast_owner 1160 71 0 1",
        "cast_owner 1162 71 0 1",
        "cast_owner 1164 71 0 1",
        "cast_owner 1166 71 0 1",
        "use_item 1167 0 0",
        "use_item 1168 0 1",
        "cast_owner 1170 71 0 1",
        "cast_owner 1172 71 0 1",
        "cast_owner 1174 71 0 1",
        "cast_owner 1176 71 0 1",
        "cast_owner 1178 71 0 1",
        "attack_owner 1185 0 1",
    ]
    for pt in range(1200, 1980, 75):
        lines.append(f"move_portal {pt} 0")
    return "\n".join(lines) + "\n"


def _build_greek2_commands() -> str:
    lines = [
        "reseed 1 18",
        # Greek 2 (Thessaly, Difficulty 0, prng_seed=18 -> bit-identical Wine & Native map!):
        # Cornelius is slot 0 (PE32 owner 1) at [5,41,3]; Aeolus is PE32 owner 0 at [70,50,3].
        # 1. Equip Ornithopter (84) (115 -> 85 mana) and collect all three Mana Sprites (19)
        #    under authentic PE32 Ornithopter default_scalar flight speed (picked up @ t=486,
        #    t=1204, t=1534) -> consume #1 (@ t=500, 85 -> 115) and bank #2 & #3 (+60 mana).
        "cast_owner 5 84 0 1",
        "move_item 15 0 19",
        "stop 495 0",
        "use_item 500 0 0",
        "use_item 506 0 0",
        "move_item 515 0 19",
        # Move explicitly to Sprite #3's cell [77,61,7] (rather than move_item 19) so Cornelius
        # still flies south next to Aeolus even when Aeolus collects Sprite #3 at ~t=300 in Wine.
        "move 1215 0 77 61 7",
        # 2. Approach Aeolus from [77,61,7], breach the x=70 ridge with 1x Super Fireball (89)
        #    (1596), step through at t=1612 into [71,64,3], dump 10x Super Fireball (89),
        #    consume banked Mana Sprite(s) (+30/+60 mana), then finish with high-efficiency
        #    Fireball (71, 6 dmg/mana -> +40 dmg over Super Fireball from 40 mana) + melee!
        "move_owner 1540 0 0",
        "cast_owner 1596 89 0 0",
        "move_owner 1612 0 0",
        "cast_owner 1630 89 0 0",
        "cast_owner 1638 89 0 0",
        "cast_owner 1646 89 0 0",
        "cast_owner 1654 89 0 0",
        "cast_owner 1662 89 0 0",
        "cast_owner 1670 89 0 0",
        "cast_owner 1678 89 0 0",
        "cast_owner 1686 89 0 0",
        "cast_owner 1694 89 0 0",
        "cast_owner 1702 89 0 0",
        "stop 1710 0",
        "use_item 1714 0 0",
        "use_item 1722 0 0",
        "use_item 1730 0 1",
        "cast_owner 1738 71 0 0",
        "cast_owner 1745 71 0 0",
        "cast_owner 1752 71 0 0",
        "cast_owner 1759 71 0 0",
        "cast_owner 1766 71 0 0",
        "cast_owner 1773 71 0 0",
        "cast_owner 1780 71 0 0",
        "cast_owner 1787 71 0 0",
        "cast_owner 1794 71 0 0",
        "cast_owner 1801 71 0 0",
        "cast_owner 1808 71 0 0",
        "cast_owner 1815 71 0 0",
        "attack_owner 1825 0 0",
        "attack_owner 1890 0 0",
        "attack_owner 1960 0 0",
        "attack_owner 2040 0 0",
        "attack_owner 2120 0 0",
        "attack_owner 2200 0 0",
    ]
    for pt in range(1750, 2620, 45):
        lines.append(f"move_portal {pt} 0")
    return "\n".join(lines) + "\n"


def _build_medieval15_commands() -> str:
    # Medieval 15 (Anglesey / Caer Llewelyn, Difficulty 0):
    # Late-game fortress with 20 simultaneous tick-1 totems, pressure-plate East Door
    # (MM00 At B East Door [49,43,1] -> EVT 154/155 + SFX 1019), Mana Sprite (19) pickup,
    # IronSkin (74) + Ornithopter (84) + Invisibility (85) + Haste (82) flight escape with
    # Cure (41) sustain into Portal EVENT_2 -> Victory.
    return "\n".join([
        "reseed 1 18",
        "cast_owner 5 74 0 1",
        "cast_owner 15 84 0 1",
        "cast_owner 25 85 0 1",
        "cast_owner 35 82 0 1",
        "move 45 0 49 47 2",
        "move 95 0 49 43 1",
        "move 155 0 59 18 2",
        "move_portal 240 0",
        "cast_owner 320 41 0 1",
        "move_portal 350 0",
        "cast_owner 450 41 0 1",
        "move_portal 480 0",
        "cast_owner 580 41 0 1",
        "move_portal 610 0",
        "move_portal 720 0",
        "move_portal 840 0",
    ]) + "\n"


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
        required_world_obj_despawns=(4, 19),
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
        min_terrain_deltas=10,
    ),
    FullMapMilestoneSpec(
        name="celtic2_plains_of_greenhenge",
        title="Celtic 2 — The Plains of Greenhenge (Storm Traps + Regus + Camulos Tincal Drop)",
        realm="Celtic",
        region_id=2,
        difficulty=0,
        seed=18,
        max_ticks=2200,
        wine_timeout_s=480,
        respect_tutorial_dialogue=False,
        wine_filename="celtic2_wine.json",
        command_script=_build_celtic2_commands(),
        required_evts=(1, 2, 3, 25, 28, 38, 39, 40),
        expected_xp=110,
        expected_portal_event_id=28,
        boss_pe32_owner=1,
        boss_name="Camulos",
        expected_items=(19, 99),
        required_sfx=(1040, 1041),
        required_world_obj_spawns=(99,),
        required_world_obj_despawns=(19, 99),
        min_terrain_deltas=1,
    ),
    FullMapMilestoneSpec(
        name="celtic4_fiddlers_green",
        title="Celtic 4 — Fiddlers Green (Mana Sprite Refill + Syrinx Pipes + Tavern Door + Yeorick)",
        realm="Celtic",
        region_id=4,
        difficulty=0,
        seed=18,
        max_ticks=2000,
        wine_timeout_s=480,
        respect_tutorial_dialogue=False,
        wine_filename="celtic4_wine.json",
        command_script=_build_celtic4_commands(),
        required_evts=(2, 3, 29, 35, 42, 44),
        expected_xp=70,
        expected_portal_event_id=35,
        boss_pe32_owner=1,
        boss_name="Yeorick",
        expected_items=(19, 27),
        required_sfx=(1040, 1041),
        required_world_obj_despawns=(19,),
        min_terrain_deltas=1,
    ),
    FullMapMilestoneSpec(
        name="greek2_thessaly",
        title="Greek 2 — Thessaly (Ornithopter Flight + Mana Sprites + Aeolus + Death Portal)",
        realm="Greek",
        region_id=2,
        difficulty=0,
        seed=18,
        max_ticks=2650,
        wine_timeout_s=720,
        respect_tutorial_dialogue=False,
        wine_filename="greek2_wine.json",
        command_script=_build_greek2_commands(),
        required_evts=(1, 2, 3, 37, 42),
        expected_xp=50,
        expected_portal_event_id=37,
        boss_pe32_owner=0,
        boss_name="Aeolus",
        expected_items=(19,),
        required_sfx=(1040, 1041),
        required_world_obj_despawns=(19,),
        min_terrain_deltas=8,
        require_player_airborne=True,
        player_pe32_owner=1,
    ),
    FullMapMilestoneSpec(
        name="medieval15_anglesey",
        title="Medieval 15 — Anglesey (20 Totems + East Pressure-Plate Door + Invisible Hasted Escape)",
        realm="Medieval",
        region_id=15,
        difficulty=0,
        seed=18,
        max_ticks=950,
        wine_timeout_s=420,
        respect_tutorial_dialogue=False,
        wine_filename="medieval15_wine.json",
        command_script=_build_medieval15_commands(),
        required_evts=(2, 154, 155),
        expected_xp=0,
        expected_portal_event_id=2,
        boss_pe32_owner=None,
        boss_name="(none)",
        expected_items=(19,),
        required_sfx=(1019, 1040, 1041),
        required_world_obj_despawns=(19,),
        min_terrain_deltas=5,
        require_player_airborne=True,
        player_pe32_owner=1,
    ),
)


def extract_milestones(trace: dict[str, Any], spec: FullMapMilestoneSpec, *, is_wine: bool) -> dict[str, Any]:
    """Extract normalized campaign milestones from a Wine or Native oracle trace."""
    completed_evts = sorted({
        int(e["index"])
        for e in trace.get("evtTransitions", [])
        if int(e.get("state", 0)) == 2
    })

    # Boss wizard & player flight tracking
    boss_first_tick: int | None = None
    boss_last_tick: int | None = None
    boss_min_hp: int | None = None
    boss_exited = False
    player_airborne_ticks = 0
    for snap in trace.get("simSnapshots", []):
        t = int(snap.get("tick", 0))
        if is_wine:
            wiz_list = snap.get("wizards", [])
            owner_key = "owner"
            cr_list = snap.get("creatures", [])
        else:
            wiz_list = [c for c in snap.get("creatures", []) if c.get("isWizard")]
            owner_key = "pe32Owner"
            cr_list = wiz_list
        for c in cr_list:
            if (
                c.get("isWizard")
                and int(c.get(owner_key, -1)) == spec.player_pe32_owner
                and bool(c.get("airborne", False))
            ):
                player_airborne_ticks += 1
                break
        if spec.boss_pe32_owner is not None:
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
        spec.boss_pe32_owner is None
        or (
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

    # Sounds, world-object loot/pickup deltas, and terrain mutation deltas
    sound_ids = sorted({
        int(s["id"])
        for s in trace.get("sounds", [])
        if "id" in s and int(s["id"]) >= 0
    })
    world_obj_spawns = sorted({
        int(d["objectId"])
        for d in trace.get("worldObjectDeltas", [])
        if d.get("event") == "spawn" and "objectId" in d
    })
    world_obj_despawns = sorted({
        int(d["objectId"])
        for d in trace.get("worldObjectDeltas", [])
        if d.get("event") == "despawn" and "objectId" in d
    })
    terrain_delta_count = len(trace.get("terrainDeltas", []))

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
        "worldObjectSpawns": world_obj_spawns,
        "worldObjectDespawns": world_obj_despawns,
        "terrainDeltaCount": terrain_delta_count,
        "playerAirborneTicks": player_airborne_ticks,
        "playerAirborne": player_airborne_ticks > 0,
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
        if spec.expected_xp_is_min:
            if m["totalExperience"] < spec.expected_xp:
                failures.append(f"{label}: expected XP>={spec.expected_xp}, got {m['totalExperience']}")
        elif m["totalExperience"] != spec.expected_xp:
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
        missing_spawns = sorted(set(spec.required_world_obj_spawns) - set(m.get("worldObjectSpawns", ())))
        if missing_spawns:
            failures.append(
                f"{label}: missing required worldObject spawns {missing_spawns} "
                f"(spawns={m.get('worldObjectSpawns', [])})"
            )
        missing_despawns = sorted(set(spec.required_world_obj_despawns) - set(m.get("worldObjectDespawns", ())))
        if missing_despawns:
            failures.append(
                f"{label}: missing required worldObject despawns {missing_despawns} "
                f"(despawns={m.get('worldObjectDespawns', [])})"
            )
        if spec.min_terrain_deltas > 0 and int(m.get("terrainDeltaCount", 0)) < spec.min_terrain_deltas:
            failures.append(
                f"{label}: expected >= {spec.min_terrain_deltas} terrainDeltas, "
                f"got {m.get('terrainDeltaCount', 0)}"
            )
        if spec.require_player_airborne and not bool(m.get("playerAirborne", False)):
            failures.append(
                f"{label}: expected player airborne flight (Ornithopter), "
                f"got playerAirborneTicks={m.get('playerAirborneTicks', 0)}"
            )

    check_side("native", native_m)

    evt_diff: dict[str, Any] | None = None
    if wine_m is not None:
        check_side("wine", wine_m)
        if native_m["outcome"] != wine_m["outcome"]:
            failures.append(f"outcome mismatch: wine={wine_m['outcome']} native={native_m['outcome']}")
        if not spec.expected_xp_is_min and native_m["totalExperience"] != wine_m["totalExperience"]:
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
        if spec.require_player_airborne and bool(native_m.get("playerAirborne")) != bool(wine_m.get("playerAirborne")):
            failures.append(
                f"playerAirborne mismatch: wine={wine_m.get('playerAirborne')} native={native_m.get('playerAirborne')}"
            )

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
            print(
                f"  WorldObj: Wine(sp={w.get('worldObjectSpawns', [])}, dsp={w.get('worldObjectDespawns', [])}) | "
                f"Native(sp={n.get('worldObjectSpawns', [])}, dsp={n.get('worldObjectDespawns', [])})"
            )
            print(
                f"  Terrain:  Wine={w.get('terrainDeltaCount', 0)} deltas | "
                f"Native={n.get('terrainDeltaCount', 0)} deltas | "
                f"Airborne(W={w.get('playerAirborneTicks', 0)}t, N={n.get('playerAirborneTicks', 0)}t)"
            )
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
            print(
                f"  WorldObj: spawns={n.get('worldObjectSpawns', [])} despawns={n.get('worldObjectDespawns', [])} | "
                f"Terrain={n.get('terrainDeltaCount', 0)} deltas | Airborne={n.get('playerAirborneTicks', 0)}t"
            )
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
                    prng_seed=spec.seed,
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
