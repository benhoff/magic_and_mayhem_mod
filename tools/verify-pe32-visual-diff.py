#!/usr/bin/env python3
"""Camera-locked Visual / Screenshot Differential Oracle: live Chaos.exe vs Pure Native OpenGL.

Captures exact, tick-aligned, camera-locked viewport frames from:
  - Live Wine Chaos.exe (MnmOracle.dll v4 capture handshake + Xvfb lossless PNG)
  - Pure Native OpenGL (EncounterScene via native-visual-parity-capture)

Using the exact 15-field Chaos.exe TerrainCamera (0x00689930) read at capture time,
then computes per-frame visual fidelity metrics (MAE, RMSE, windowed SSIM, RGB bias,
FOW black-pixel fraction, top 32x32 error hotspots) and renders side-by-side triptychs:
  [ Wine Chaos.exe | Pure Native OpenGL | 4x Amplified Diff Heatmap + Hotspot Boxes ]

Usage:
  python3 -B tools/verify-pe32-visual-diff.py run --out-dir working/visual-diff [--scene NAME] [--force-wine]
  python3 -B tools/verify-pe32-visual-diff.py diff --out-dir working/visual-diff [--scene NAME] [--auto-cut-level]
"""
from __future__ import annotations

import argparse
import dataclasses
import json
import math
import os
from pathlib import Path
import subprocess
import sys
from typing import Any

from PIL import Image, ImageChops, ImageDraw, ImageStat

TOOLS_DIR = Path(__file__).resolve().parent
REPO = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pe32_oracle_v4 as oracle_v4


@dataclasses.dataclass(frozen=True)
class VisualSceneSpec:
    name: str
    title: str
    realm: str
    region_id: int
    difficulty: int
    seed: int
    stop_tick: int
    command_script: str
    tag_labels: dict[int, str]
    timeout_s: int = 120
    auto_dismiss_dialogue: bool = True
    sav_mode: bool = False
    min_restored_wizards: int = 1
    min_restored_doors: int = 0
    min_restored_portals: int = 0
    player_wzd: str | None = None


SCENE_SPECS: tuple[VisualSceneSpec, ...] = (
    VisualSceneSpec(
        name="celtic1_forest_views",
        title="Celtic 1 — Forest of Pain (Views 0..3 + Fire/Summon VFX + FOW)",
        realm="Celtic",
        region_id=1,
        difficulty=1,
        seed=18,
        stop_tick=62,
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            "cam 14 -1 -1 -1 1 -1",
            "capture 18 2",
            "cam 22 -1 -1 -1 2 -1",
            "capture 26 3",
            "cam 30 -1 -1 -1 3 -1",
            "capture 34 4",
            "cam 38 -1 -1 -1 0 -1",
            "cast 40 58 0 -1 -1 -1 -1 -1 2 0",
            "cast 44 1 0 -1 -1 -1 -1 -1 0 2",
            "capture 56 5",
        ]) + "\n",
        tag_labels={
            1: "t10_view0_initial_forest_fow",
            2: "t18_view1_rot90",
            3: "t26_view2_rot180",
            4: "t34_view3_rot270",
            5: "t56_view0_fire58_brownie1",
        },
    ),
    VisualSceneSpec(
        name="celtic4_tavern_roof_and_water",
        title="Celtic 4 — Fiddlers Green (Village/Water/ManaSprite + Tavern Roof Cutaway)",
        realm="Celtic",
        region_id=4,
        difficulty=0,
        seed=18,
        stop_tick=46,
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            # Pan to Tavern building with roof intact vs cut open
            "cam 14 26 36 5 0 16",
            "capture 20 2",
            "cam 24 26 36 5 0 8",
            "capture 30 3",
            # Pan to Mana Sprite & village huts
            "cam 34 53 5 7 0 16",
            "capture 40 4",
        ]) + "\n",
        tag_labels={
            1: "t10_start_village",
            2: "t20_tavern_roof_closed_cut16",
            3: "t30_tavern_roof_cut8",
            4: "t40_mana_sprite_village",
        },
    ),
    VisualSceneSpec(
        name="greek2_ornithopter_vfx",
        title="Greek 2 — Thessaly (Greek Palette + Ornithopter Flight + Lightning/Meteor)",
        realm="Greek",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=52,
        command_script="\n".join([
            "reseed 1 18",
            "capture 8 1",
            "cast_owner 10 84 0 1",
            "move 14 0 12 41 3",
            "capture 26 2",
            "cast 30 34 0 -1 -1 -1 -1 -1 3 0",
            "cast 34 89 0 -1 -1 -1 -1 -1 4 1",
            "capture 46 3",
        ]) + "\n",
        tag_labels={
            1: "t08_greek_start",
            2: "t26_ornithopter_airborne",
            3: "t46_meteor34_superfireball89",
        },
    ),
    VisualSceneSpec(
        name="medieval6_castle_totem_mist",
        title="Medieval 6 — Broceliande (Medieval Palette + Water/Bridge + Totem/IronSkin/Mist)",
        realm="Medieval",
        region_id=6,
        difficulty=0,
        seed=18,
        stop_tick=48,
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            "cast_owner 14 74 0 1",
            "cast 18 69 0 -1 -1 -1 -1 -1 2 0",
            "cast 24 77 0 -1 -1 -1 -1 -1 2 2",
            "capture 40 2",
        ]) + "\n",
        tag_labels={
            1: "t10_medieval_start",
            2: "t40_ironskin74_totem69_mist77",
        },
    ),
    # --- Sweep 1..12: Full Spell, PrintFX, 23-Species & Multi-Biome Visual Diff Sweep ---
    VisualSceneSpec(
        name="sweep1_zones_hazards",
        title="Sweep 1 — Celtic 2 Plains (GooeyBlob33/TangleVine35/Bury38/Pestilence65/Tornado75)",
        realm="Celtic",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=64,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            "cast 12 33 0 -1 -1 -1 -1 -1 -3 0",
            "cast 16 35 0 -1 -1 -1 -1 -1 3 0",
            "cast 20 38 0 -1 -1 -1 -1 -1 0 3",
            "capture 28 2",
            "cast 32 65 0 -1 -1 -1 -1 -1 -2 2",
            "cast 38 75 0 -1 -1 -1 -1 -1 2 -2",
            "capture 56 3",
        ]) + "\n",
        tag_labels={
            1: "t10_plains_greenhenge_start",
            2: "t28_gooey33_vine35_bury38",
            3: "t56_pestilence65_tornado75",
        },
    ),
    VisualSceneSpec(
        name="sweep2_totems_and_luts",
        title="Sweep 2 — Celtic 2 Plains (Guardian70/Fear91/Lorelei92 + Invis85/Levitate80/Bow78/Haste82)",
        realm="Celtic",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=74,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "cast 10 70 0 -1 -1 -1 -1 -1 -2 0",
            "cast 14 91 0 -1 -1 -1 -1 -1 2 0",
            "cast 18 92 0 -1 -1 -1 -1 -1 0 2",
            "capture 30 1",
            "cast_owner 32 85 0 1",
            "cast_owner 36 80 0 1",
            "capture 48 2",
            "cast_owner 50 78 0 1",
            "cast_owner 54 82 0 1",
            "cast_owner 58 42 0 1",
            "cast_owner 60 41 0 1",
            "capture 68 3",
        ]) + "\n",
        tag_labels={
            1: "t30_guardian70_fear91_lorelei92",
            2: "t48_invis85_levitate80",
            3: "t68_bow78_haste82_bloodlust42_cure41",
        },
    ),
    VisualSceneSpec(
        name="sweep3_debuffs_lightning_greek",
        title="Sweep 3 — Greek 2 Thessaly (Illusion86/Excalibur83/Gorgon46 + Judgement81/Storm88/Lightning72/Chain87)",
        realm="Greek",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=72,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "cast_owner 10 86 0 1",
            "cast_owner 16 83 0 1",
            "cast 22 46 0 -2 -1 -1 -1 -1 0 0",
            "capture 32 1",
            "cast 34 81 0 -1 -1 -1 -1 -1 0 -3",
            "cast 38 88 0 -1 -1 -1 -1 -1 3 1",
            "cast 44 72 0 -2 -1 -1 -1 -1 0 0",
            "cast 50 87 0 -2 -1 -1 -1 -1 0 0",
            "cast 54 62 0 -1 -1 -1 -1 -1 3 -1",
            "cast 58 71 0 -1 -1 -1 -1 -1 -3 1",
            "capture 64 2",
        ]) + "\n",
        tag_labels={
            1: "t32_illusion86_excalibur83_gorgon46",
            2: "t64_judge81_storm88_bolt72_chain87_arcfb62",
        },
    ),
    VisualSceneSpec(
        name="sweep4_creatures_batch1",
        title="Sweep 4 — Celtic 2 Species 2..7 (Centaur/Elf/Griffin/Hero/Phoenix/Unicorn)",
        realm="Celtic",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=64,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "cast 8 2 0 -1 -1 -1 -1 -1 -3 -2",
            "cast 14 3 0 -1 -1 -1 -1 -1 0 -3",
            "cast 20 4 0 -1 -1 -1 -1 -1 3 -2",
            "capture 32 1",
            "cast 34 5 0 -1 -1 -1 -1 -1 3 1",
            "cast 40 6 0 -1 -1 -1 -1 -1 0 3",
            "cast 46 7 0 -1 -1 -1 -1 -1 -3 2",
            "capture 58 2",
        ]) + "\n",
        tag_labels={
            1: "t32_centaur2_elf3_griffin4",
            2: "t58_hero5_phoenix6_unicorn7",
        },
    ),
    VisualSceneSpec(
        name="sweep5_creatures_batch2",
        title="Sweep 5 — Celtic 2 Species 8..13 (BlackDog/Manticore/Redcap/Skeleton/Vampire/Wraith)",
        realm="Celtic",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=64,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "cast 8 8 0 -1 -1 -1 -1 -1 -3 -2",
            "cast 14 9 0 -1 -1 -1 -1 -1 0 -3",
            "cast 20 10 0 -1 -1 -1 -1 -1 3 -2",
            "capture 32 1",
            "cast 34 11 0 -1 -1 -1 -1 -1 3 1",
            "cast 40 12 0 -1 -1 -1 -1 -1 0 3",
            "cast 46 13 0 -1 -1 -1 -1 -1 -3 2",
            "capture 58 2",
        ]) + "\n",
        tag_labels={
            1: "t32_dog8_manticore9_redcap10",
            2: "t58_skel11_vamp12_wraith13",
        },
    ),
    VisualSceneSpec(
        name="sweep6_creatures_batch3",
        title="Sweep 6 — Celtic 2 Species 14..18 (Zombie/Bat/Basilisk/Crocodile/Dragon)",
        realm="Celtic",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=58,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "cast 8 14 0 -1 -1 -1 -1 -1 -3 -2",
            "cast 14 15 0 -1 -1 -1 -1 -1 0 -3",
            "cast 20 16 0 -1 -1 -1 -1 -1 3 -2",
            "capture 32 1",
            "cast 34 17 0 -1 -1 -1 -1 -1 3 2",
            "cast 40 18 0 -1 -1 -1 -1 -1 -2 3",
            "capture 52 2",
        ]) + "\n",
        tag_labels={
            1: "t32_zombie14_bat15_basilisk16",
            2: "t52_croc17_dragon18",
        },
    ),
    VisualSceneSpec(
        name="sweep7_creatures_batch4_water",
        title="Sweep 7 — Greek 8 Colchis (Water + Faun19/Law20/Troll21/Eye22/Chaos23/Brownie1)",
        realm="Greek",
        region_id=8,
        difficulty=0,
        seed=18,
        stop_tick=64,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "cast 8 19 0 -1 -1 -1 -1 -1 -3 -2",
            "cast 14 20 0 -1 -1 -1 -1 -1 0 -3",
            "cast 20 21 0 -1 -1 -1 -1 -1 3 -2",
            "capture 32 1",
            "cast 34 22 0 -1 -1 -1 -1 -1 3 1",
            "cast 40 23 0 -1 -1 -1 -1 -1 0 3",
            "cast 46 1 0 -1 -1 -1 -1 -1 -3 2",
            "capture 58 2",
        ]) + "\n",
        tag_labels={
            1: "t32_faun19_law20_troll21",
            2: "t58_eye22_chaos23_brownie1",
        },
    ),
    VisualSceneSpec(
        name="sweep8_styx_underworld",
        title="Sweep 8 — Greek 6 Styx (Underworld River/Water Palette + Earthbind44/Sloth68/Disenchant43)",
        realm="Greek",
        region_id=6,
        difficulty=0,
        seed=18,
        stop_tick=44,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            "cast 14 44 0 -2 -1 -1 -1 -1 0 0",
            "cast 20 68 0 -2 -1 -1 -1 -1 0 0",
            "cast 26 43 0 -1 -1 -1 -1 -1 2 0",
            "capture 36 2",
        ]) + "\n",
        tag_labels={
            1: "t10_styx_underworld_start",
            2: "t36_earthbind44_sloth68_disenchant43",
        },
    ),
    VisualSceneSpec(
        name="sweep9_swamp_marshes",
        title="Sweep 9 — Celtic 6 Misty Marshes (Swamp Water/Marsh + Animated Tiles)",
        realm="Celtic",
        region_id=6,
        difficulty=0,
        seed=18,
        stop_tick=34,
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            "capture 26 2",
        ]) + "\n",
        tag_labels={
            1: "t10_swamp_marshes_start",
            2: "t26_swamp_marshes_anim",
        },
    ),
    VisualSceneSpec(
        name="sweep10_knossos_labyrinth_cut",
        title="Sweep 10 — Greek 12 Knossos Labyrinth (Indoor Dungeon Walls/Torches/Doors + Lit Cutaway)",
        realm="Greek",
        region_id=12,
        difficulty=0,
        seed=18,
        stop_tick=34,
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            "cam 16 -1 -1 -1 -1 5",
            "capture 24 2",
        ]) + "\n",
        tag_labels={
            1: "t10_knossos_labyrinth_full",
            2: "t24_knossos_labyrinth_cut5",
        },
    ),
    VisualSceneSpec(
        name="sweep11_camelot_castle",
        title="Sweep 11 — Medieval 9 Camelot (Castle Walls/Moat Water/Towers + Lit Roof Cutaway)",
        realm="Medieval",
        region_id=9,
        difficulty=0,
        seed=18,
        stop_tick=34,
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            "cam 16 -1 -1 -1 -1 5",
            "capture 24 2",
        ]) + "\n",
        tag_labels={
            1: "t10_camelot_castle_full",
            2: "t24_camelot_castle_cut5",
        },
    ),
    VisualSceneSpec(
        name="sweep12_tutorial_island",
        title="Sweep 12 — Celtic 9 Tutorial Island (Coastal Ocean Water=5, Beach, Bridge, Village Huts)",
        realm="Celtic",
        region_id=9,
        difficulty=0,
        seed=18,
        stop_tick=30,
        command_script="\n".join([
            "reseed 1 18",
            "capture 10 1",
            "capture 22 2",
        ]) + "\n",
        tag_labels={
            1: "t10_tutorial_island_coastal_water",
            2: "t22_tutorial_island_water_anim",
        },
    ),
    # ------------------------------------------------------------------
    # Focused visual/renderer edge-case suite (edge1..edge5):
    #   - 4-view camera rotation (views 0..3) with totems, Tornado, Fire, water & roofs
    #   - Indoor dungeon cutaways (cut=16, cut=9, cut=5 across views 0 & 1)
    #   - Deep-water fogged underwater shading (Styx water=5, Swamp water=4)
    #   - PRT_TRANSPARENT 4-pass sprite blending (Mana Sprites ANI_121, Fire, Mist)
    # ------------------------------------------------------------------
    VisualSceneSpec(
        name="edge1_views_0123_celtic2_vfx",
        title="Edge 1 — Celtic 2 Views 0..3 (Totem70 + Tornado75 + Fire58 + Mana Sprite)",
        realm="Celtic",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=72,
        timeout_s=150,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "cast 8 70 0 -1 -1 -1 -1 -1 -2 -1",   # Guardian Totem (3D pillar)
            "cast 18 58 0 -1 -1 -1 -1 -1 2 1",    # Fire (ANI_6 TRANSPARENT)
            "cast 28 75 0 -1 -1 -1 -1 -1 2 -2",   # Tornado (36-piece 4-quadrant funnel)
            "cam 40 -1 -1 -1 0 -1",
            "capture 44 1",
            "cam 48 -1 -1 -1 1 -1",
            "capture 52 2",
            "cam 56 -1 -1 -1 2 -1",
            "capture 60 3",
            "cam 64 -1 -1 -1 3 -1",
            "capture 68 4",
        ]) + "\n",
        tag_labels={
            1: "t44_view0_totem_fire_tornado",
            2: "t52_view1_totem_fire_tornado",
            3: "t60_view2_totem_fire_tornado",
            4: "t68_view3_totem_fire_tornado",
        },
    ),
    VisualSceneSpec(
        name="edge2_views_0123_camelot_cut",
        title="Edge 2 — Medieval 9 Camelot Views 0..3 (Castle Roofs/Moat Water + Cutaway=5)",
        realm="Medieval",
        region_id=9,
        difficulty=0,
        seed=18,
        stop_tick=46,
        timeout_s=150,
        command_script="\n".join([
            "reseed 1 18",
            "cam 12 -1 -1 -1 0 5",
            "capture 16 1",
            "cam 20 -1 -1 -1 1 5",
            "capture 24 2",
            "cam 28 -1 -1 -1 2 5",
            "capture 32 3",
            "cam 36 -1 -1 -1 3 5",
            "capture 40 4",
        ]) + "\n",
        tag_labels={
            1: "t16_camelot_view0_cut5",
            2: "t24_camelot_view1_cut5",
            3: "t32_camelot_view2_cut5",
            4: "t40_camelot_view3_cut5",
        },
    ),
    VisualSceneSpec(
        name="edge3_knossos_cutaways",
        title="Edge 3 — Greek 12 Knossos Cutaways (cut=16/9/7 across Views 0 & 1)",
        realm="Greek",
        region_id=12,
        difficulty=0,
        seed=18,
        stop_tick=64,
        timeout_s=150,
        command_script="\n".join([
            "reseed 1 18",
            "capture 16 1",
            "cam 20 -1 -1 -1 0 9",
            "capture 26 2",
            "cam 30 -1 -1 -1 0 7",
            "capture 36 3",
            "cam 40 -1 -1 -1 1 9",
            "capture 46 4",
            "cam 50 -1 -1 -1 1 7",
            "capture 56 5",
        ]) + "\n",
        tag_labels={
            1: "t16_knossos_v0_full",
            2: "t26_knossos_v0_cut9",
            3: "t36_knossos_v0_cut7",
            4: "t46_knossos_v1_cut9",
            5: "t56_knossos_v1_cut7",
        },
    ),
    VisualSceneSpec(
        name="edge4_styx_deepwater",
        title="Edge 4 — Greek 6 Styx Deep-Water FOW Lighting (Post-Teleport Views 0 & 2)",
        realm="Greek",
        region_id=6,
        difficulty=0,
        seed=18,
        stop_tick=44,
        timeout_s=150,
        command_script="\n".join([
            "reseed 1 18",
            "capture 24 1",
            "cam 30 -1 -1 -1 2 -1",
            "capture 36 2",
        ]) + "\n",
        tag_labels={
            1: "t24_styx_view0_settled",
            2: "t36_styx_view2_settled",
        },
    ),
    VisualSceneSpec(
        name="edge5_swamp_transparent",
        title="Edge 5 — Celtic 6 Swamp (Deep Marsh Water + Mana Sprites ANI_121 + Fire/Mist)",
        realm="Celtic",
        region_id=6,
        difficulty=0,
        seed=18,
        stop_tick=52,
        timeout_s=150,
        player_wzd="Wizards/_startMEDIEVAL.wzd",
        command_script="\n".join([
            "reseed 1 18",
            "cast 12 58 0 -1 -1 -1 -1 -1 1 1",   # Fire (ANI_6 TRANSPARENT)
            "cast 20 77 0 -1 -1 -1 -1 -1 -1 1",  # Magic Mist (ANI_28 TRANSPARENT)
            "capture 26 1",
            "cam 36 -1 -1 -1 1 -1",
            "capture 44 2",
        ]) + "\n",
        tag_labels={
            1: "t26_swamp_view0_sprites_vfx",
            2: "t44_swamp_view1_sprites_vfx",
        },
    ),
)

# End-to-End Mid-Battle .sav + Camera-Locked Visual Diff Sweep across Celtic, Greek, and Medieval.
# Each scene plays forward in live Wine Chaos.exe (opening doors, flipping diplomacy, casting spells,
# marching across water/bridges/castles), writes an authentic encrypted retail mid-battle .sav, and
# captures camera-locked frames right after save and after subsequent gameplay commands. Pure Native
# imports that exact retail .sav via importOriginalBattleCheckpoint -> EncounterScene::openMissionFromBytes
# and renders camera-locked frames for pixel + semantic parity comparison.
MIDBATTLE_SAV_SCENE_SPECS: tuple[VisualSceneSpec, ...] = (
    VisualSceneSpec(
        name="sav_celtic1_ambush_bridge",
        title="Celtic 1 — Forest of Pain Mid-Battle .sav (Boss Active + Ambush/Bridge + View Rot)",
        realm="Celtic",
        region_id=1,
        difficulty=3,
        seed=101,
        stop_tick=180,
        timeout_s=180,
        sav_mode=True,
        min_restored_wizards=2,
        command_script="\n".join([
            "reseed 1 101",
            "cast 24 71 0 -2 -1 -1 -1 -1 -1 -1",
            "cast 38 1 0 -1 -1 -1 -1 -1 1 0",
            "move 56 0 23 57 6",
            "move 98 0 30 52 4",
            "save 130 0 8",
            "capture 144 1",
            "cast 148 41 0 0 -1 -1 -1 -1 -1 -1",
            "cast 156 1 0 -1 -1 -1 -1 -1 0 1",
            "cam 166 -1 -1 -1 1 -1",
            "capture 174 2",
        ]) + "\n",
        tag_labels={
            1: "t144_post_sav_bridge_ambush",
            2: "t174_post_sav_cast_rot90",
        },
    ),
    VisualSceneSpec(
        name="sav_celtic6_marsh_portals",
        title="Celtic 6 — The Misty Marshes Mid-Battle .sav (Marsh/Water + 4 Portals + Fire VFX)",
        realm="Celtic",
        region_id=6,
        difficulty=1,
        seed=106,
        stop_tick=142,
        timeout_s=180,
        sav_mode=True,
        min_restored_wizards=1,
        command_script="\n".join([
            "reseed 1 106",
            "cast 24 1 0 -1 -1 -1 -1 -1 1 0",
            "move 44 0 53 67 5",
            "cast 72 71 0 -2 -1 -1 -1 -1 -1 -1",
            "save 92 0 8",
            "capture 106 1",
            "cast 112 58 0 -1 -1 -1 -1 -1 2 0",
            "cam 126 -1 -1 -1 2 -1",
            "capture 134 2",
        ]) + "\n",
        tag_labels={
            1: "t106_post_sav_marsh_water",
            2: "t134_post_sav_fire58_rot180",
        },
    ),
    VisualSceneSpec(
        name="sav_greek4_delphi_diplomacy",
        title="Greek 4 — Delphi Mid-Battle .sav (Greek Village/Temple + Doors + Roof Cutaway)",
        realm="Greek",
        region_id=4,
        difficulty=1,
        seed=204,
        stop_tick=184,
        timeout_s=180,
        sav_mode=True,
        min_restored_wizards=1,
        command_script="\n".join([
            "reseed 1 204",
            "move 22 0 26 52 9",
            "move 86 0 26 52 9",
            "save 132 0 8",
            "capture 146 1",
            "cast 152 74 0 0 -1 -1 -1 -1 -1 -1",
            "cast 162 1 0 -1 -1 -1 -1 -1 0 1",
            "cam 170 -1 -1 -1 0 8",
            "capture 178 2",
        ]) + "\n",
        tag_labels={
            1: "t146_post_sav_delphi_village",
            2: "t178_post_sav_buff_cut8",
        },
    ),
    VisualSceneSpec(
        name="sav_greek10_attica_door_boss",
        title="Greek 10 — Attica Mid-Battle .sav (Boss Heracles + Cell Door Collapse + Sky-Ring)",
        realm="Greek",
        region_id=10,
        difficulty=1,
        seed=210,
        stop_tick=212,
        timeout_s=180,
        sav_mode=True,
        min_restored_wizards=2,
        min_restored_doors=1,
        command_script="\n".join([
            "reseed 1 210",
            "cast 28 74 0 0 -1 -1 -1 -1 -1 -1",
            "cast 42 1 0 -1 -1 -1 -1 -1 -1 0",
            "move 56 0 70 19 6",
            "cast 96 71 0 -2 -1 -1 -1 -1 -1 -1",
            "cast 124 73 0 -2 -1 -1 -1 -1 -1 -1",
            "save 158 0 10",
            "capture 174 1",
            "cast 180 41 0 0 -1 -1 -1 -1 -1 -1",
            "cam 196 -1 -1 -1 1 -1",
            "capture 204 2",
        ]) + "\n",
        tag_labels={
            1: "t174_post_sav_door_collapsed",
            2: "t204_post_sav_combat_rot90",
        },
    ),
    VisualSceneSpec(
        name="sav_medieval15_anglesey_doors_portal",
        title="Medieval 15 — Anglesey Mid-Battle .sav (20 Totems + Open Doors + Open Exit Portal)",
        realm="Medieval",
        region_id=15,
        difficulty=1,
        seed=315,
        stop_tick=218,
        timeout_s=180,
        sav_mode=True,
        min_restored_wizards=1,
        min_restored_doors=1,
        min_restored_portals=1,
        command_script="\n".join([
            "reseed 1 315",
            "move 22 0 49 55 1",
            "cast 58 74 0 0 -1 -1 -1 -1 -1 -1",
            "move 84 0 55 49 1",
            "move 120 0 55 49 1",
            "save 164 0 8",
            "capture 178 1",
            "cast 184 41 0 0 -1 -1 -1 -1 -1 -1",
            "cam 200 -1 -1 -1 0 10",
            "capture 210 2",
        ]) + "\n",
        tag_labels={
            1: "t178_post_sav_doors_portal_totems",
            2: "t210_post_sav_cut10",
        },
    ),
    VisualSceneSpec(
        name="sav_medieval9_camelot_castle",
        title="Medieval 9 — Camelot Mid-Battle .sav (Castle Roof Cutaway + Multi-Wizard + Portals)",
        realm="Medieval",
        region_id=9,
        difficulty=1,
        seed=309,
        stop_tick=180,
        timeout_s=180,
        sav_mode=True,
        min_restored_wizards=2,
        command_script="\n".join([
            "reseed 1 309",
            "cast 26 1 0 -1 -1 -1 -1 -1 1 0",
            "cast 42 74 0 0 -1 -1 -1 -1 -1 -1",
            "move 58 0 16 9 6",
            "cast 92 71 0 -2 -1 -1 -1 -1 -1 -1",
            "save 128 0 8",
            "capture 142 1",
            "cam 152 -1 -1 -1 0 8",
            "capture 160 2",
            "cam 166 -1 -1 -1 1 -1",
            "capture 174 3",
        ]) + "\n",
        tag_labels={
            1: "t142_post_sav_camelot_roof16",
            2: "t160_post_sav_camelot_cut8",
            3: "t174_post_sav_camelot_rot90",
        },
    ),
)

# Active-Spell VFX & Multi-View Roof Cutaway Visual Diff Suite across Celtic, Greek, and Medieval.
# Captures in-flight projectiles, 3D lightning bolts, persistent hazards (Fire, Gooey Blob, Tangle Vine,
# Tornado, Meteor Shower, Magic Mist, Totems), buff PrintFX, summon swirls, and all 4 rotated roof cutaways.
SPELL_VFX_SCENE_SPECS: tuple[VisualSceneSpec, ...] = (
    VisualSceneSpec(
        name="vfx_celtic1_fireball_lightning_summons",
        title="Celtic 1 — Active VFX (Fireball/Sphere/Summons, Lightning/Storm/Cure, Fire/Blob/Vine)",
        realm="Celtic",
        region_id=1,
        difficulty=1,
        seed=18,
        stop_tick=58,
        command_script="\n".join([
            "reseed 1 18",
            "cast 8 1 0 -1 -1 -1 -1 -1 2 0",
            "cast 10 11 0 -1 -1 -1 -1 -1 -2 0",
            "cast 14 71 0 -1 -1 -1 -1 -1 4 0",
            "cast 16 73 0 -1 -1 -1 -1 -1 0 4",
            "capture 20 1",
            "cast 26 72 0 -1 -1 -1 -1 -1 3 2",
            "cast 28 88 0 -1 -1 -1 -1 -1 2 2",
            "cast 30 41 0 0 -1 -1 -1 -1 -1 -1",
            "capture 33 2",
            "cast 38 58 0 -1 -1 -1 -1 -1 2 1",
            "cast 40 33 0 -1 -1 -1 -1 -1 -1 2",
            "cast 42 35 0 -1 -1 -1 -1 -1 1 -2",
            "capture 52 3",
        ]) + "\n",
        tag_labels={
            1: "t20_summons_fireball_sphere",
            2: "t33_lightning_storm_cure",
            3: "t52_fire_blob_tanglevine",
        },
    ),
    VisualSceneSpec(
        name="vfx_greek2_meteor_tornado_bury",
        title="Greek 2 — Active VFX (Meteor/SuperFireball, Tornado/Bury, Judgement/Haste/IronSkin)",
        realm="Greek",
        region_id=2,
        difficulty=0,
        seed=18,
        stop_tick=56,
        command_script="\n".join([
            "reseed 1 18",
            "cast 8 34 0 -1 -1 -1 -1 -1 2 0",
            "cast 12 89 0 -1 -1 -1 -1 -1 4 1",
            "capture 20 1",
            "cast 24 75 0 -1 -1 -1 -1 -1 -2 1",
            "cast 28 38 0 -1 -1 -1 -1 -1 1 2",
            "capture 36 2",
            "cast 40 81 0 -1 -1 -1 -1 -1 2 -1",
            "cast 42 82 0 0 -1 -1 -1 -1 -1 -1",
            "cast 44 74 0 0 -1 -1 -1 -1 -1 -1",
            "capture 50 3",
        ]) + "\n",
        tag_labels={
            1: "t20_meteor34_superfireball89",
            2: "t36_tornado75_bury38",
            3: "t50_judgement81_haste82_iron74",
        },
    ),
    VisualSceneSpec(
        name="vfx_medieval6_totems_mist_buffs",
        title="Medieval 6 — Active VFX (3 Totems + Magic Mist + Chain Lightning + Pestilence)",
        realm="Medieval",
        region_id=6,
        difficulty=0,
        seed=18,
        stop_tick=48,
        command_script="\n".join([
            "reseed 1 18",
            "cast 8 69 0 -1 -1 -1 -1 -1 2 0",
            "cast 10 70 0 -1 -1 -1 -1 -1 0 2",
            "cast 12 91 0 -1 -1 -1 -1 -1 -2 0",
            "cast 14 77 0 -1 -1 -1 -1 -1 1 1",
            "capture 24 1",
            "cast 28 65 0 -1 -1 -1 -1 -1 2 2",
            "cast 30 42 0 0 -1 -1 -1 -1 -1 -1",
            "cast 34 87 0 -1 -1 -1 -1 -1 3 0",
            "capture 42 2",
        ]) + "\n",
        tag_labels={
            1: "t24_totems69_70_91_mist77",
            2: "t42_pestilence65_bloodlust42_chain87",
        },
    ),
    VisualSceneSpec(
        name="vfx_medieval9_camelot_cutaways",
        title="Medieval 9 — Camelot Multi-View Roof Cutaway Sweep (Views 0..3 @ cut=8 vs cut=16)",
        realm="Medieval",
        region_id=9,
        difficulty=1,
        seed=309,
        stop_tick=48,
        command_script="\n".join([
            "reseed 1 309",
            "cam 6 16 9 6 0 16",
            "capture 10 1",
            "cam 14 16 9 6 0 8",
            "capture 18 2",
            "cam 22 16 9 6 1 8",
            "capture 26 3",
            "cam 30 16 9 6 2 8",
            "capture 34 4",
            "cam 38 16 9 6 3 8",
            "capture 42 5",
        ]) + "\n",
        tag_labels={
            1: "t10_camelot_v0_cut16",
            2: "t18_camelot_v0_cut8",
            3: "t26_camelot_v1_cut8",
            4: "t34_camelot_v2_cut8",
            5: "t42_camelot_v3_cut8",
        },
    ),
)


def all_scene_specs(suite: str = "all") -> tuple[VisualSceneSpec, ...]:
    if suite == "fresh":
        return SCENE_SPECS
    if suite == "midbattle-sav":
        return MIDBATTLE_SAV_SCENE_SPECS
    if suite == "spell-vfx":
        return SPELL_VFX_SCENE_SPECS
    return SCENE_SPECS + MIDBATTLE_SAV_SCENE_SPECS + SPELL_VFX_SCENE_SPECS


def find_native_capture_binary(explicit: Path | None = None) -> Path:
    if explicit is not None:
        if explicit.is_file():
            return explicit.resolve()
        raise FileNotFoundError(f"Specified --native-bin not found: {explicit}")
    candidates = [
        REPO / "working/build/vfx-vdiff/native-visual-parity-capture",
        REPO / "working/build/sav-vdiff/native-visual-parity-capture",
        REPO / "working/build/qt-shell/native-visual-parity-capture",
        oracle_v4.find_main_repo() / "working/build/qt-shell/native-visual-parity-capture",
    ]
    for p in candidates:
        if p.is_file():
            return p
    raise FileNotFoundError(
        "native-visual-parity-capture binary not found; build target "
        "'native-visual-parity-capture' in apps/qt-shell first"
    )


def compute_windowed_ssim_luma(im_a: Image.Image, im_b: Image.Image, block: int = 8) -> float:
    """Fast 8x8 non-overlapping block SSIM on 8-bit luminance [0..255]."""
    ga = im_a.convert("L")
    gb = im_b.convert("L")
    w, h = ga.size
    ba = ga.tobytes()
    bb = gb.tobytes()
    c1 = (0.01 * 255.0) ** 2
    c2 = (0.03 * 255.0) ** 2
    n_blocks = 0
    ssim_sum = 0.0
    n_px = block * block
    for y0 in range(0, h - block + 1, block):
        for x0 in range(0, w - block + 1, block):
            sa = sb = saa = sbb = sab = 0.0
            for dy in range(block):
                row = (y0 + dy) * w + x0
                for dx in range(block):
                    va = ba[row + dx]
                    vb = bb[row + dx]
                    sa += va
                    sb += vb
                    saa += va * va
                    sbb += vb * vb
                    sab += va * vb
            ma = sa / n_px
            mb = sb / n_px
            va_var = max(0.0, saa / n_px - ma * ma)
            vb_var = max(0.0, sbb / n_px - mb * mb)
            cov = sab / n_px - ma * mb
            num = (2.0 * ma * mb + c1) * (2.0 * cov + c2)
            den = (ma * ma + mb * mb + c1) * (va_var + vb_var + c2)
            ssim_sum += num / den if den > 0.0 else 1.0
            n_blocks += 1
    return ssim_sum / n_blocks if n_blocks > 0 else 1.0


def _in_chaos_hud_region(x: int, y: int, w: int, h: int) -> bool:
    """True for Chaos.exe's fixed HUD overlay corners (minimap, alert portraits, spellbar)."""
    # Top-left allied/enemy wizard alert portrait badges
    if x < 62 and y < 240:
        return True
    # Top-right minimap parchment diamond + compass button
    if x >= w - 236 and y < 176:
        return True
    # Right-edge summoned creature/wizard alert icons below minimap
    if x >= w - 58 and y < 296:
        return True
    # Bottom-right wizard portrait, health/mana orb, and full spellbar slots
    if x >= w - 540 and y >= h - 168:
        return True
    return False


def analyze_frame_pair(
    wine_png: Path,
    native_png: Path,
    triptych_png: Path,
    *,
    title: str,
    camera: dict[str, Any],
    native_meta: dict[str, Any] | None = None,
) -> dict[str, Any]:
    with Image.open(wine_png) as im_w_raw, Image.open(native_png) as im_n_raw:
        im_w = im_w_raw.convert("RGB")
        im_n = im_n_raw.convert("RGB")
        if im_w.size != im_n.size:
            im_n = im_n.resize(im_w.size, Image.Resampling.NEAREST)
        w, h = im_w.size

        # Mask out Chaos.exe's HUD corners when computing world-only metrics & hotspots
        # (EncounterScene::present() renders the pure world viewport without HUD).
        im_w_world = im_w.copy()
        im_n_world = im_n.copy()
        wdraw = ImageDraw.Draw(im_w_world)
        ndraw = ImageDraw.Draw(im_n_world)
        for rect in [
            (0, 0, 62, 240),
            (w - 236, 0, w, 176),
            (w - 58, 0, w, 296),
            (w - 540, h - 168, w, h),
        ]:
            wdraw.rectangle(rect, fill=(0, 0, 0))
            ndraw.rectangle(rect, fill=(0, 0, 0))

        diff = ImageChops.difference(im_w_world, im_n_world)

        wb = im_w.tobytes()
        nb = im_n.tobytes()
        world_px = 0
        sum_abs = [0, 0, 0]
        sum_sq = [0, 0, 0]
        sum_w = [0, 0, 0]
        sum_n = [0, 0, 0]
        wine_black = 0
        native_black = 0
        diff_gt_16 = 0
        diff_gt_32 = 0
        diff_gt_64 = 0
        for y in range(h):
            row_off = y * w * 3
            for x in range(w):
                if _in_chaos_hud_region(x, y, w, h):
                    continue
                i = row_off + x * 3
                wr, wg, wbv = wb[i], wb[i + 1], wb[i + 2]
                nr, ng, nbv = nb[i], nb[i + 1], nb[i + 2]
                world_px += 1
                sum_w[0] += wr; sum_w[1] += wg; sum_w[2] += wbv
                sum_n[0] += nr; sum_n[1] += ng; sum_n[2] += nbv
                dr = abs(wr - nr); dg = abs(wg - ng); db = abs(wbv - nbv)
                sum_abs[0] += dr; sum_abs[1] += dg; sum_abs[2] += db
                sum_sq[0] += dr * dr; sum_sq[1] += dg * dg; sum_sq[2] += db * db
                if wr <= 4 and wg <= 4 and wbv <= 4:
                    wine_black += 1
                if nr <= 4 and ng <= 4 and nbv <= 4:
                    native_black += 1
                md = max(dr, dg, db)
                if md > 16:
                    diff_gt_16 += 1
                    if md > 32:
                        diff_gt_32 += 1
                        if md > 64:
                            diff_gt_64 += 1

        total_px = max(1, world_px)
        mae_channels = [round(sum_abs[c] / total_px, 3) for c in range(3)]
        mae_rgb = round(sum(sum_abs) / (3.0 * total_px), 3)
        rmse_rgb = round(math.sqrt(sum(sum_sq) / (3.0 * total_px)), 3)
        color_bias = [round((sum_n[c] - sum_w[c]) / total_px, 3) for c in range(3)]
        ssim = round(compute_windowed_ssim_luma(im_w_world, im_n_world, block=8), 4)

        # 32x32 hotspot grid (world pixels only)
        tile = 32
        hotspots: list[dict[str, Any]] = []
        for ty in range(0, h, tile):
            for tx in range(0, w, tile):
                if _in_chaos_hud_region(tx + tile // 2, ty + tile // 2, w, h):
                    continue
                box = (tx, ty, min(w, tx + tile), min(h, ty + tile))
                patch_mae = sum(ImageStat.Stat(diff.crop(box)).mean) / 3.0
                hotspots.append({"x": tx, "y": ty, "w": box[2] - box[0], "h": box[3] - box[1], "mae": round(patch_mae, 2)})
        hotspots.sort(key=lambda item: item["mae"], reverse=True)
        top_hotspots = hotspots[:5]

        # Build 4x amplified false-color diff heatmap
        diff_l = diff.convert("L")
        amp = diff_l.point(lambda v: min(255, v * 4))
        amp_bytes = amp.tobytes()
        heat_bytes = bytearray(len(amp_bytes) * 3)
        for idx, v in enumerate(amp_bytes):
            # Black -> Blue -> Green -> Yellow -> Red
            if v < 64:
                r, g, b = 0, 0, v * 4
            elif v < 128:
                r, g, b = 0, (v - 64) * 4, 255 - (v - 64) * 4
            elif v < 192:
                r, g, b = (v - 128) * 4, 255, 0
            else:
                r, g, b = 255, 255 - (v - 192) * 4, 0
            o = idx * 3
            heat_bytes[o] = r
            heat_bytes[o + 1] = g
            heat_bytes[o + 2] = b
        heat_im = Image.frombytes("RGB", (w, h), bytes(heat_bytes))
        hdraw = ImageDraw.Draw(heat_im)
        for rank, hs in enumerate(top_hotspots[:3], start=1):
            hdraw.rectangle(
                [hs["x"], hs["y"], hs["x"] + hs["w"] - 1, hs["y"] + hs["h"] - 1],
                outline=(255, 255, 255),
                width=2,
            )
            hdraw.text((hs["x"] + 2, hs["y"] + 2), f"#{rank}", fill=(255, 255, 255))

        # Assemble triptych: [Wine | Native | 4x Diff Heatmap] with compact header
        hdr_h = 34
        gap = 4
        trip = Image.new("RGB", (w * 3 + gap * 2, h + hdr_h), (24, 24, 28))
        trip.paste(im_w, (0, hdr_h))
        trip.paste(im_n, (w + gap, hdr_h))
        trip.paste(heat_im, (w * 2 + gap * 2, hdr_h))
        draw = ImageDraw.Draw(trip)
        cam_str = (
            f"t={camera.get('renderedTick')} col={camera.get('column')},{camera.get('row')},"
            f"z={camera.get('tileZ')} view={camera.get('view')} cut={camera.get('cutLevel')} "
            f"vp={w}x{h}"
        )
        hdr1 = f"{title} | {cam_str}"
        hdr2 = (
            f"MAE={mae_rgb:.2f} RMSE={rmse_rgb:.2f} SSIM={ssim:.4f} "
            f"Bias(RGB)={color_bias} >32px={100.0*diff_gt_32/total_px:.1f}% "
            f"Black(W={100.0*wine_black/total_px:.1f}%,N={100.0*native_black/total_px:.1f}%)"
        )
        draw.text((6, 2), hdr1, fill=(240, 240, 240))
        draw.text((6, 17), hdr2, fill=(180, 235, 255))
        draw.text((w + gap + 6, hdr_h + 4), "PURE NATIVE (OpenGL)", fill=(255, 255, 160))
        draw.text((6, hdr_h + 4), "WINE CHAOS.EXE", fill=(255, 255, 160))
        draw.text((w * 2 + gap * 2 + 6, hdr_h + 4), "4x DIFF HEATMAP", fill=(255, 255, 160))
        triptych_png.parent.mkdir(parents=True, exist_ok=True)
        trip.save(triptych_png)

        auto_cut_mismatch = None
        if native_meta is not None and "autoCutLevel" in native_meta:
            auto_cut_mismatch = {
                "wineCutLevel": int(camera.get("cutLevel", 0)),
                "nativeAutoCutLevel": int(native_meta["autoCutLevel"]),
            }

        return {
            "size": [w, h],
            "maeRgb": mae_rgb,
            "maeChannels": mae_channels,
            "rmseRgb": rmse_rgb,
            "ssim": ssim,
            "colorBiasRgb": color_bias,
            "wineBlackFrac": round(wine_black / total_px, 4),
            "nativeBlackFrac": round(native_black / total_px, 4),
            "pctDiffGt16": round(100.0 * diff_gt_16 / total_px, 2),
            "pctDiffGt32": round(100.0 * diff_gt_32 / total_px, 2),
            "pctDiffGt64": round(100.0 * diff_gt_64 / total_px, 2),
            "topHotspots": top_hotspots,
            "autoCutComparison": auto_cut_mismatch,
            "triptychPng": str(triptych_png),
        }


def extract_actual_save_tick(trace: dict[str, Any], command_script: str) -> int:
    for ci in trace.get("commandsInjected", []):
        if ci.get("kind") == "save":
            return int(ci["tick"])
    for raw in command_script.splitlines():
        parts = raw.split("#", 1)[0].split()
        if len(parts) >= 2 and parts[0] == "save":
            return int(parts[1])
    return 0


def evaluate_sav_semantic_checks(
    spec: VisualSceneSpec,
    native_meta: dict[str, Any],
    wine_snap: dict[str, Any] | None = None,
) -> dict[str, Any]:
    issues: list[str] = []
    sav = native_meta.get("savImport") or {}
    ws = native_meta.get("worldState") or {}
    if spec.sav_mode:
        if not sav:
            issues.append("missing savImport report")
        else:
            if int(sav.get("skippedUnplacedCreatures", 0)) > 0:
                issues.append(f"skippedUnplacedCreatures={sav['skippedUnplacedCreatures']}")
            if int(sav.get("restoredWizards", 0)) < spec.min_restored_wizards:
                issues.append(
                    f"restoredWizards={sav.get('restoredWizards', 0)} < {spec.min_restored_wizards}"
                )
            if int(sav.get("restoredOpenDoors", 0)) < spec.min_restored_doors:
                issues.append(
                    f"restoredOpenDoors={sav.get('restoredOpenDoors', 0)} < {spec.min_restored_doors}"
                )
            if int(sav.get("restoredPortals", 0)) < spec.min_restored_portals:
                issues.append(
                    f"restoredPortals={sav.get('restoredPortals', 0)} < {spec.min_restored_portals}"
                )
        if not ws.get("playerActive", False):
            issues.append("player wizard inactive after .sav load")
    wine_living = int(wine_snap["livingCount"]) if wine_snap and "livingCount" in wine_snap else None
    native_living = int(ws.get("livingCount", 0)) if ws else None
    return {
        "ok": len(issues) == 0,
        "issues": issues,
        "savImport": sav,
        "worldState": ws,
        "wineLivingCount": wine_living,
        "nativeLivingCount": native_living,
    }


def run_native_captures(
    spec: VisualSceneSpec,
    wine_captures: list[dict[str, Any]],
    scene_dir: Path,
    *,
    native_bin: Path | None = None,
    sav_path: Path | None = None,
    sav_base_tick: int = 0,
    auto_cut_level: bool = False,
    disable_weather: bool = False,
    disable_fow: bool = False,
) -> dict[int, dict[str, Any]]:
    bin_path = find_native_capture_binary(native_bin)
    install_dir = oracle_v4.resolve_media_dir(None, "game-clean")
    cmd_file = scene_dir / "commands.txt"
    cmd_file.write_text(spec.command_script, encoding="ascii")
    cap_file = scene_dir / "captures.txt"
    lines: list[str] = []
    for cap in wine_captures:
        cm = cap["camera"]
        lines.append(
            " ".join(
                str(int(cm.get(k, 0)))
                for k in (
                    "tag",
                    "renderedTick",
                    "viewLeft",
                    "viewTop",
                    "viewRight",
                    "viewBottom",
                    "view",
                    "column",
                    "row",
                    "tileZ",
                    "offX",
                    "offY",
                    "offZ",
                    "viewW",
                    "viewH",
                    "cutLevel",
                    "cutMode",
                )
            )
        )
    cap_file.write_text("\n".join(lines) + "\n", encoding="ascii")

    cmd = [
        "xvfb-run",
        "-a",
        "-s",
        "-screen 0 1280x800x24",
        str(bin_path),
        "--install",
        str(install_dir),
        "--realm",
        spec.realm,
        "--region",
        str(spec.region_id),
        "--difficulty",
        str(spec.difficulty),
        "--seed",
        str(spec.seed),
        "--commands",
        str(cmd_file),
        "--captures-file",
        str(cap_file),
        "--out-dir",
        str(scene_dir),
    ]
    if sav_path is not None:
        cmd.extend(["--sav", str(sav_path), "--sav-base-tick", str(sav_base_tick)])
    if auto_cut_level:
        cmd.append("--auto-cut-level")
    if disable_weather:
        cmd.append("--disable-weather")
    if disable_fow:
        cmd.append("--disable-fow")
    if spec.player_wzd:
        cmd.extend(["--player-wzd", spec.player_wzd])

    env = dict(os.environ)
    env.pop("WAYLAND_DISPLAY", None)
    env.pop("DBUS_SESSION_BUS_ADDRESS", None)
    env.update(
        QT_QPA_PLATFORM="xcb",
        QT_QPA_PLATFORMTHEME="generic",
        LIBGL_ALWAYS_SOFTWARE="1",
    )
    res = subprocess.run(cmd, env=env, capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(
            f"native-visual-parity-capture failed (rc={res.returncode}):\n"
            f"STDOUT:\n{res.stdout}\nSTDERR:\n{res.stderr}"
        )

    out: dict[int, dict[str, Any]] = {}
    for cap in wine_captures:
        tag = int(cap["tag"])
        jpath = scene_dir / f"native_{tag}.json"
        out[tag] = json.loads(jpath.read_text(encoding="utf-8"))
    return out


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("run", "diff"))
    parser.add_argument("--out-dir", type=Path, required=True, help="Output directory for Wine/Native PNGs & triptychs")
    parser.add_argument("--suite", choices=("fresh", "midbattle-sav", "spell-vfx", "all"), default="fresh", help="Scene suite to run")
    parser.add_argument("--scene", action="append", default=[], help="Restrict to specific scene name(s)")
    parser.add_argument("--native-bin", type=Path, default=None, help="Explicit path to native-visual-parity-capture")
    parser.add_argument("--force-wine", action="store_true", help="Re-capture Wine frames even if cached")
    parser.add_argument("--auto-cut-level", action="store_true", help="Do not lock Native cutLevel to Wine's cutLevel")
    parser.add_argument("--disable-weather", action="store_true", help="Disable Native ambient weather particles")
    parser.add_argument("--disable-fow", action="store_true", help="Disable Native FOW overlay for diagnostic isolation")
    args = parser.parse_args(argv)

    pool = all_scene_specs("all" if args.scene else args.suite)
    selected = [
        s for s in pool
        if not args.scene
        or any(
            (tok.endswith("*") and s.name.startswith(tok[:-1])) or s.name == tok
            for tok in args.scene
        )
    ]
    if not selected:
        parser.error(f"No scenes matched {args.scene}; available: {[s.name for s in all_scene_specs('all')]}")

    args.out_dir.mkdir(parents=True, exist_ok=True)
    report: dict[str, Any] = {"suite": args.suite, "scenes": []}

    for spec in selected:
        scene_dir = (args.out_dir / spec.name).resolve()
        scene_dir.mkdir(parents=True, exist_ok=True)
        wine_meta_path = scene_dir / "wine_captures.json"
        sav_meta_path = scene_dir / "wine_sav_meta.json"
        saves_dir = scene_dir / "saves"
        sav_meta: dict[str, Any] = {}

        if args.mode == "run" and (args.force_wine or not wine_meta_path.is_file() or (spec.sav_mode and not sav_meta_path.is_file())):
            print(f"[wine] Capturing {spec.name} ({len(spec.tag_labels)} frames, sav_mode={spec.sav_mode})...", flush=True)
            trace = oracle_v4.run_wine_pe32_headless(
                name=f"vis_{spec.name}",
                realm=spec.realm,
                region_id=spec.region_id,
                difficulty=spec.difficulty,
                player_wzd=spec.player_wzd,
                prng_seed=spec.seed,
                stop_tick=spec.stop_tick,
                timeout_s=spec.timeout_s,
                auto_dismiss_dialogue=spec.auto_dismiss_dialogue,
                command_script=spec.command_script,
                capture_dir=scene_dir,
                save_out_dir=saves_dir if spec.sav_mode else None,
            )
            wine_captures = trace.get("visualCaptures", [])
            print(
                f"[wine] {spec.name} done: captures={len(wine_captures)}/{len(spec.tag_labels)} "
                f"maxTick={trace.get('maxTick')} rc={trace.get('exitCode')}",
                flush=True,
            )
            if not wine_captures:
                raise RuntimeError(f"[{spec.name}] Wine run produced 0 visual captures")
            wine_meta_path.write_text(json.dumps(wine_captures, indent=2) + "\n", encoding="utf-8")
            if spec.sav_mode:
                saved_files = trace.get("savedFiles", [])
                if not saved_files:
                    raise RuntimeError(f"[{spec.name}] Wine run produced 0 .sav files")
                actual_save_tick = extract_actual_save_tick(trace, spec.command_script)
                sim_snaps_by_tick: dict[str, Any] = {}
                for snap in trace.get("simSnapshots", []):
                    t = int(snap.get("tick", 0))
                    if any(abs(int(c["renderedTick"]) - t) <= 2 for c in wine_captures):
                        sim_snaps_by_tick[str(t)] = {
                            "tick": t,
                            "livingCount": snap.get("livingCount", 0),
                        }
                sav_meta = {
                    "savPath": saved_files[0],
                    "actualSaveTick": actual_save_tick,
                    "savedFiles": saved_files,
                    "simSnapshots": sim_snaps_by_tick,
                }
                sav_meta_path.write_text(json.dumps(sav_meta, indent=2) + "\n", encoding="utf-8")
        else:
            if not wine_meta_path.is_file():
                raise FileNotFoundError(f"Missing cached Wine captures: {wine_meta_path}")
            wine_captures = json.loads(wine_meta_path.read_text(encoding="utf-8"))
            if spec.sav_mode:
                if not sav_meta_path.is_file():
                    raise FileNotFoundError(f"Missing cached Wine .sav metadata: {sav_meta_path}")
                sav_meta = json.loads(sav_meta_path.read_text(encoding="utf-8"))

        sav_path = Path(sav_meta["savPath"]) if spec.sav_mode else None
        sav_base_tick = int(sav_meta.get("actualSaveTick", 0)) if spec.sav_mode else 0
        print(
            f"[native] Rendering {spec.name} ({len(wine_captures)} frames"
            + (f", sav={sav_path.name}@t{sav_base_tick}" if sav_path else "")
            + ")...",
            flush=True,
        )
        native_map = run_native_captures(
            spec,
            wine_captures,
            scene_dir,
            native_bin=args.native_bin,
            sav_path=sav_path,
            sav_base_tick=sav_base_tick,
            auto_cut_level=args.auto_cut_level,
            disable_weather=args.disable_weather,
            disable_fow=args.disable_fow,
        )

        scene_results: list[dict[str, Any]] = []
        print(f"\n=== {spec.title} ===", flush=True)
        for cap in sorted(wine_captures, key=lambda c: int(c["tag"])):
            tag = int(cap["tag"])
            label = spec.tag_labels.get(tag, f"tag_{tag}")
            wine_png = Path(cap["viewportPng"])
            native_meta = native_map[tag]
            native_png = Path(native_meta["viewportPng"])
            triptych_png = scene_dir / f"triptych_{tag}_{label}.png"
            metrics = analyze_frame_pair(
                wine_png,
                native_png,
                triptych_png,
                title=f"{spec.name}/{label}",
                camera=cap["camera"],
                native_meta=native_meta,
            )
            wine_snap = None
            if spec.sav_mode:
                snaps = sav_meta.get("simSnapshots", {})
                rt = int(cap["renderedTick"])
                for dt in (0, -1, 1, -2, 2):
                    if str(rt + dt) in snaps:
                        wine_snap = snaps[str(rt + dt)]
                        break
            sem = evaluate_sav_semantic_checks(spec, native_meta, wine_snap)
            entry = {
                "tag": tag,
                "label": label,
                "renderedTick": cap["renderedTick"],
                "camera": cap["camera"],
                "metrics": metrics,
                "semantic": sem,
            }
            scene_results.append(entry)
            ac = metrics["autoCutComparison"]
            ac_str = (
                f" autoCut(W={ac['wineCutLevel']},N={ac['nativeAutoCutLevel']})"
                if ac is not None
                else ""
            )
            sem_str = ""
            if spec.sav_mode:
                si = sem["savImport"]
                ws = sem["worldState"]
                sem_str = (
                    f" | SAV[{'OK' if sem['ok'] else 'FAIL:' + ','.join(sem['issues'])} "
                    f"wiz={si.get('restoredWizards',0)} cr={si.get('restoredCreatures',0)} "
                    f"doors={si.get('restoredOpenDoors',0)} port={si.get('restoredPortals',0)} "
                    f"obj={si.get('restoredWorldObjects',0)} live(W={sem['wineLivingCount']},N={ws.get('livingCount',0)})]"
                )
            print(
                f"  [{tag}] {label:32s} | MAE={metrics['maeRgb']:5.2f} "
                f"SSIM={metrics['ssim']:.4f} >32px={metrics['pctDiffGt32']:5.1f}% "
                f"Bias={metrics['colorBiasRgb']} "
                f"Black(W={metrics['wineBlackFrac']*100:.1f}%,N={metrics['nativeBlackFrac']*100:.1f}%)"
                f"{ac_str}{sem_str}",
                flush=True,
            )
        report["scenes"].append({
            "name": spec.name,
            "title": spec.title,
            "savMode": spec.sav_mode,
            "savBaseTick": sav_base_tick if spec.sav_mode else None,
            "frames": scene_results,
        })

    (args.out_dir / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(f"\nReport written to {args.out_dir / 'report.json'}", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
