#!/usr/bin/env python3
"""Unit tests for the multi-frame filmstrip & animated GIF differential oracle pipeline."""
import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest

from PIL import Image, ImageDraw

REPO = Path(__file__).resolve().parents[1]


def load_oracle_module():
    spec = importlib.util.spec_from_file_location(
        "run_differential_oracle", REPO / "tools/run-differential-oracle.py"
    )
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def make_synthetic_frame(path: Path, bg: tuple[int, int, int], box_x: int | None = None) -> Path:
    im = Image.new("RGB", (800, 600), bg)
    if box_x is not None:
        draw = ImageDraw.Draw(im)
        draw.rectangle([box_x, 180, box_x + 120, 300], fill=(255, 220, 40))
    path.parent.mkdir(parents=True, exist_ok=True)
    im.save(path)
    return path


class DifferentialOracleFilmstripTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mod = load_oracle_module()

    def test_catalog_covers_core_player_verbs(self):
        names = {sc["name"] for sc in self.mod.ORACLE_SCENARIOS}
        required = {
            "celtic1_opening",
            "celtic1_roof_cut",
            "celtic1_summon_range",
            "celtic1_fireball_impact",
            "celtic1_lightning_cure",
            "celtic1_bury_terrain",
            "celtic1_gooey_blob",
            "celtic1_totem_subversion",
            "celtic1_teleport",
            "celtic1_hermes_dialogue",
            "celtic1_melee_fight",
            "celtic1_ranged_volley",
            "celtic1_pop_charge",
            "celtic1_swimming_water",
            "celtic1_door_portal",
            "celtic1_wizard_death",
            "greek1_palette",
            "medieval1_palette",
            "celtic1_player_journey",
            "tutorial_island_20s",
            "celtic1_playthrough_20s",
            "celtic1_spell_cast_cancel",
            "celtic1_pause_menu_save_load",
            "celtic1_camera_rotation",
            "multi_wizard_combat",
        }
        self.assertTrue(required.issubset(names), f"Missing scenarios: {required - names}")
        self.assertEqual(len(self.mod.ORACLE_HOOKS), 8)
        self.assertEqual(self.mod.parse_offsets("0,3,6,10,16,25"), (0, 3, 6, 10, 16, 25))
        self.assertEqual(self.mod.parse_offsets("25,0,10,3,3"), (0, 3, 10, 25))

        interactive = self.mod.select_scenarios(self.mod.ORACLE_SCENARIOS, suite="interactive")
        interactive_names = {sc["name"] for sc in interactive}
        self.assertEqual(
            interactive_names,
            {
                "celtic1_player_journey",
                "tutorial_island_20s",
                "celtic1_playthrough_20s",
                "celtic1_spell_cast_cancel",
                "celtic1_pause_menu_save_load",
                "celtic1_camera_rotation",
                "multi_wizard_combat",
            },
        )
        scripted = self.mod.select_scenarios(self.mod.ORACLE_SCENARIOS, suite="scripted")
        self.assertTrue(interactive_names.isdisjoint({sc["name"] for sc in scripted}))
        self.assertEqual(len(interactive) + len(scripted), len(self.mod.ORACLE_SCENARIOS))
        narrow = self.mod.select_scenarios(
            self.mod.ORACLE_SCENARIOS,
            suite="interactive",
            requested="celtic1_camera_rotation,celtic1_opening",
        )
        self.assertEqual([sc["name"] for sc in narrow], ["celtic1_camera_rotation"])

    def test_interactive_journey_telemetry_diff(self):
        # Spell select / consecutive cast / cancel
        ok_spell = self.mod.diff_journey_telemetry(
            "celtic1_spell_cast_cancel",
            {
                "spellClicksSucceeded": 2,
                "castCursorObserved": True,
                "aimCastsIssued": 2,
                "consecutiveCastKeptArmed": True,
                "leftClickCancelSucceeded": True,
                "escapeCancelSucceeded": True,
                "postCancelOrderSucceeded": True,
            },
        )
        self.assertTrue(ok_spell["checked"])
        self.assertEqual(ok_spell["flags"], [])
        bad_spell = self.mod.diff_journey_telemetry(
            "celtic1_spell_cast_cancel",
            {
                "spellClicksSucceeded": 1,
                "castCursorObserved": False,
                "aimCastsIssued": 1,
                "consecutiveCastKeptArmed": False,
                "leftClickCancelSucceeded": False,
                "escapeCancelSucceeded": False,
                "postCancelOrderSucceeded": False,
            },
        )
        self.assertEqual(
            set(bad_spell["flags"]),
            {
                "JOURNEY_SPELL_HUD_CLICK_FAILED",
                "JOURNEY_CAST_CURSOR_MISSING",
                "JOURNEY_CONSECUTIVE_CAST_NOT_ARMED",
                "JOURNEY_LEFT_CLICK_CANCEL_FAILED",
                "JOURNEY_ESCAPE_CANCEL_FAILED",
                "JOURNEY_POST_CANCEL_ORDER_FAILED",
            },
        )

        # Pause / menu / Preferences / save-load tick restoration
        ok_pause = self.mod.diff_journey_telemetry(
            "celtic1_pause_menu_save_load",
            {
                "spacePauseToggled": True,
                "menuOpenedByEscape": True,
                "campaignMiniMenuButtonsVisible": True,
                "routerSuspendedInMenu": True,
                "preferencesOpenedFromMenu": True,
                "menuClosedAndResumed": True,
                "quickSaveOk": True,
                "quickLoadOk": True,
                "saveLoadTickRestored": True,
            },
        )
        self.assertEqual(ok_pause["flags"], [])
        bad_pause = self.mod.diff_journey_telemetry(
            "celtic1_pause_menu_save_load",
            {
                "spacePauseToggled": False,
                "menuOpenedByEscape": True,
                "campaignMiniMenuButtonsVisible": False,
                "routerSuspendedInMenu": False,
                "preferencesOpenedFromMenu": False,
                "menuClosedAndResumed": False,
                "quickSaveOk": True,
                "quickLoadOk": True,
                "saveLoadTickRestored": False,
            },
        )
        self.assertIn("JOURNEY_SPACE_PAUSE_TOGGLE_FAILED", bad_pause["flags"])
        self.assertIn("JOURNEY_CAMPAIGN_MINI_MENU_MODE_MISMATCH", bad_pause["flags"])
        self.assertIn("JOURNEY_ROUTER_NOT_SUSPENDED_IN_MENU", bad_pause["flags"])
        self.assertIn("JOURNEY_PREFERENCES_FROM_MENU_FAILED", bad_pause["flags"])
        self.assertIn("JOURNEY_MENU_RESUME_FAILED", bad_pause["flags"])
        self.assertIn("JOURNEY_SAVE_LOAD_TICK_MISMATCH", bad_pause["flags"])

        # Full 4-view camera rotation + minimap orientation sync + rotated cast
        ok_rot = self.mod.diff_journey_telemetry(
            "celtic1_camera_rotation",
            {
                "distinctCameraViewsVisited": 4,
                "minimapOrientationSynced": True,
                "rotatedCastSucceeded": True,
                "cameraPanned": True,
                "counterClockwiseRotated": True,
            },
        )
        self.assertEqual(ok_rot["flags"], [])
        bad_rot = self.mod.diff_journey_telemetry(
            "celtic1_camera_rotation",
            {
                "distinctCameraViewsVisited": 2,
                "minimapOrientationSynced": False,
                "rotatedCastSucceeded": False,
                "cameraPanned": False,
                "counterClockwiseRotated": False,
            },
        )
        self.assertEqual(
            set(bad_rot["flags"]),
            {
                "JOURNEY_CAMERA_4VIEW_INCOMPLETE",
                "JOURNEY_MINIMAP_ORIENTATION_DESYNC",
                "JOURNEY_ROTATED_CAST_FAILED",
                "JOURNEY_ROTATED_PAN_FAILED",
                "JOURNEY_CCW_ROTATE_FAILED",
            },
        )

        # Multi-wizard combat + rival HUD + control groups
        ok_mw = self.mod.diff_journey_telemetry(
            "multi_wizard_combat",
            {
                "rivalWizardsVisible": 2,
                "rivalHudReadoutPresent": True,
                "aimCastsIssued": 3,
                "controlGroupRoundTripOk": True,
                "cameraRotated": True,
            },
        )
        self.assertEqual(ok_mw["flags"], [])
        bad_mw = self.mod.diff_journey_telemetry(
            "multi_wizard_combat",
            {
                "rivalWizardsVisible": 1,
                "rivalHudReadoutPresent": False,
                "aimCastsIssued": 1,
                "controlGroupRoundTripOk": False,
                "cameraRotated": False,
            },
        )
        self.assertEqual(
            set(bad_mw["flags"]),
            {
                "JOURNEY_MULTI_WIZARD_RIVAL_HUD_MISSING",
                "JOURNEY_MULTI_WIZARD_CASTS_MISSING",
                "JOURNEY_CONTROL_GROUP_FAILED",
                "JOURNEY_COMBAT_ROTATE_FAILED",
            },
        )

        # Full-rotation parity flag in diff_camera_dialogue
        cd_rot = self.mod.diff_camera_dialogue(
            [
                {"tick": 1, "column": 10, "row": 70, "view": 0, "cutLevel": 2, "speechActive": False},
                {"tick": 4, "column": 10, "row": 70, "view": 1, "cutLevel": 2, "speechActive": False},
                {"tick": 8, "column": 10, "row": 70, "view": 2, "cutLevel": 2, "speechActive": False},
                {"tick": 12, "column": 10, "row": 70, "view": 3, "cutLevel": 2, "speechActive": False},
            ],
            [
                {"tick": 1, "column": 10, "row": 70, "view": 0, "cutLevel": 2, "speechActive": False},
                {"tick": 4, "column": 10, "row": 70, "view": 1, "cutLevel": 2, "speechActive": False},
            ],
        )
        self.assertIn("CAMERA_FULL_ROTATE_MISMATCH", cd_rot["flags"])

    def test_v2_binary_decoder_and_telemetry_diffs(self):
        # Build a synthetic MNMORCL1 v2 binary stream with INIT + ANIM_SEQ + EFFECT_POS + CAMERA_DIALOGUE
        buf = bytearray(b"MNMORCL1" + struct.pack("<II", 2, 32))
        buf += struct.pack("<8I", 1, 0, 0x3F, 6, 0x40209CA7, 1000, 0, 0)
        # Creature slot 0 species 255 playing block 32 (seq 0x100 = 256)
        buf += struct.pack("<8I", 7, 10, (1 << 24) | (255 << 16) | 0, 0x100, (25 << 16) | 0, 0x180, 0x004A1234, 0x01000000)
        # Standalone Hermes perched block 36 (seq 0x125 = 293)
        buf += struct.pack("<8I", 7, 12, (0 << 24) | (255 << 16) | 0, 0x125, 0, 0, 0x0056781B, 0x02000000)
        # Parabolic THROWCAST (type 6) trajectory across 3 ticks: z = 16 -> 52 -> 18 (zArcPeak = 34)
        buf += struct.pack("<8I", 8, 10, (6 << 16) | 1, 1, 320, 320, 16, 10 | (10 << 8) | (1 << 16))
        buf += struct.pack("<8I", 8, 13, (6 << 16) | 1, 1, 384, 320, 52, 12 | (10 << 8) | (3 << 16))
        buf += struct.pack("<8I", 8, 16, (6 << 16) | 1, 1, 448, 320, 18, 14 | (10 << 8) | (1 << 16))
        # Camera/dialogue records: dialogue opens, camera pans & rotates view 0 -> 1, dialogue closes
        buf += struct.pack("<8I", 9, 10, 100, 200, 0 | (0 << 8) | (1 << 16), 5, 1, 2000)
        buf += struct.pack("<8I", 9, 14, 120, 210, 1 | (1 << 8) | (1 << 16), 0, 0, 2400)

        dec = self.mod.decode_oracle_bin(bytes(buf), {6: "THROWCAST"}, {})
        self.assertEqual(dec["init"]["installedMask"], 0x3F)
        self.assertEqual(dec["init"]["version"], 2)
        self.assertEqual(len(dec["animSequences"]), 2)
        self.assertEqual(dec["animSequences"][0]["block"], 32)
        self.assertEqual(dec["animSequences"][1]["block"], 36)
        self.assertEqual(len(dec["effectTrajectories"]), 3)
        self.assertEqual(len(dec["cameraDialogue"]), 2)

        # Matching parabolic native trajectory -> 0 flags
        native_arc = [
            {"tick": 10, "effectType": 6, "slot": 1, "spellId": 1, "fine": [320, 320, 16], "cell": [10, 10, 1]},
            {"tick": 13, "effectType": 6, "slot": 1, "spellId": 1, "fine": [384, 320, 48], "cell": [12, 10, 3]},
            {"tick": 16, "effectType": 6, "slot": 1, "spellId": 1, "fine": [448, 320, 16], "cell": [14, 10, 1]},
        ]
        td_ok = self.mod.diff_trajectories(dec["effectTrajectories"], native_arc, {6: "THROWCAST"})
        self.assertEqual(td_ok["flags"], [])

        # Flat native trajectory -> flags FLAT_VS_ARC_MISMATCH
        native_flat = [
            {"tick": 10, "effectType": 6, "slot": 1, "spellId": 1, "fine": [320, 320, 16], "cell": [10, 10, 1]},
            {"tick": 13, "effectType": 6, "slot": 1, "spellId": 1, "fine": [384, 320, 16], "cell": [12, 10, 1]},
            {"tick": 16, "effectType": 6, "slot": 1, "spellId": 1, "fine": [448, 320, 16], "cell": [14, 10, 1]},
        ]
        td_flat = self.mod.diff_trajectories(dec["effectTrajectories"], native_flat, {6: "THROWCAST"})
        self.assertTrue(any(f.startswith("FLAT_VS_ARC_MISMATCH") for f in td_flat["flags"]))

        # Instant teleport (1 sample) -> flags MISSING_TRAVEL_PHASE
        native_instant = [
            {"tick": 10, "effectType": 6, "slot": 1, "spellId": 1, "fine": [448, 320, 16], "cell": [14, 10, 1]},
        ]
        td_inst = self.mod.diff_trajectories(dec["effectTrajectories"], native_instant, {6: "THROWCAST"})
        self.assertTrue(any(f.startswith("MISSING_TRAVEL_PHASE") for f in td_inst["flags"]))

        # Anim block diff: Hermes missing block 36 triggers HERMES_MISSING_PERCH_BLOCK_36
        ad_bad = self.mod.diff_anim_blocks(
            dec["animSequences"],
            [{"ownerKind": "hermes", "speciesOrType": 255, "block": 1, "sequence": 13}],
        )
        self.assertIn("HERMES_MISSING_PERCH_BLOCK_36", ad_bad["flags"])

        # Camera/dialogue diff flags missing rotation/roof-cut/dialogue pause
        cd_bad = self.mod.diff_camera_dialogue(
            dec["cameraDialogue"],
            [{"tick": 10, "column": 100, "row": 200, "view": 0, "cutLevel": 0, "speechActive": False}],
        )
        self.assertIn("CAMERA_ROTATE_MISMATCH", cd_bad["flags"])
        self.assertIn("ROOF_CUT_MISMATCH", cd_bad["flags"])
        self.assertIn("DIALOGUE_PAUSE_MISMATCH", cd_bad["flags"])

        # Reused effect pool slot across two consecutive Fireball casts must split tracks and retain travel
        wine_fb = [
            {"tick": 20, "effectType": 2, "slot": 0, "spellId": 71, "fine": [300, 2200, 86]},
            {"tick": 22, "effectType": 2, "slot": 0, "spellId": 71, "fine": [260, 2150, 82]},
        ]
        native_fb_reused = [
            {"tick": 21, "effectType": 2, "slot": 0, "spellId": 71, "fine": [288, 2232, 86]},
            {"tick": 23, "effectType": 2, "slot": 0, "spellId": 71, "fine": [256, 2184, 82]},
            {"tick": 32, "effectType": 2, "slot": 0, "spellId": 71, "fine": [288, 2232, 86]},
        ]
        td_reused = self.mod.diff_trajectories(wine_fb, native_fb_reused, {2: "EXPLODINGMISSILE"})
        self.assertEqual(td_reused["flags"], [])
        self.assertEqual(td_reused["byEffectType"]["2"]["native"]["trackCount"], 2)
        self.assertTrue(td_reused["byEffectType"]["2"]["native"]["hasTravel"])

        # Speech-only cutLevel shifts during Hermes focus scroll must not false-positive ROOF_CUT_MISMATCH
        cd_speech_cut = self.mod.diff_camera_dialogue(
            [
                {"tick": 0, "column": 10, "row": 71, "view": 0, "cutLevel": 2, "speechActive": False},
                {"tick": 6, "column": 11, "row": 71, "view": 0, "cutLevel": 1, "speechActive": True},
            ],
            [
                {"tick": 0, "column": 10, "row": 71, "view": 0, "cutLevel": 6, "speechActive": False},
                {"tick": 6, "column": 11, "row": 71, "view": 0, "cutLevel": 6, "speechActive": True},
            ],
        )
        self.assertEqual(cd_speech_cut["flags"], [])

    def test_cadence_detection_and_renderers(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            offsets = (0, 3, 6, 10, 16, 25)
            wine_frames = []
            native_frames = []
            frozen_frames = []
            for idx, off in enumerate(offsets):
                wp = make_synthetic_frame(root / f"w/f{idx}.png", (30, 50, 40), box_x=120 + idx * 45)
                np_ = make_synthetic_frame(root / f"n/f{idx}.png", (32, 52, 42), box_x=120 + idx * 45)
                fp = make_synthetic_frame(root / f"f/f{idx}.png", (32, 52, 42), box_x=120)
                wine_frames.append({"index": idx, "offset": off, "label": f"t+{off}", "tick": 10 + off, "png": str(wp)})
                native_frames.append({"index": idx, "offset": off, "label": f"t+{off}", "tick": 10 + off, "png": str(np_)})
                frozen_frames.append({"index": idx, "offset": off, "label": f"t+{off}", "tick": 10 + off, "png": str(fp)})

            cad_ok = self.mod.analyze_filmstrip_cadence("celtic1_summon_range", wine_frames, native_frames)
            self.assertEqual(cad_ok["flags"], [])
            self.assertGreater(cad_ok["wineTotalMotionPct"], 5.0)
            self.assertGreater(cad_ok["nativeTotalMotionPct"], 5.0)

            cad_frozen = self.mod.analyze_filmstrip_cadence("celtic1_summon_range", wine_frames, frozen_frames)
            self.assertIn("WINE_MOVED_NATIVE_FROZEN", cad_frozen["flags"])

            # Verify Hermes perched stillness flag triggers if perched_a -> perched_b moves
            hermes_bad = [dict(fr) for fr in native_frames]
            cad_hermes = self.mod.analyze_filmstrip_cadence("celtic1_hermes_dialogue", wine_frames, hermes_bad)
            self.assertTrue(
                any(f.startswith("NATIVE_HERMES_PERCHED_MOTION") for f in cad_hermes["flags"]),
                f"Expected perched motion flag, got {cad_hermes['flags']}",
            )

            row = {
                "scenario": "celtic1_summon_range",
                "wineFrames": wine_frames,
                "nativeFrames": native_frames,
                "cadence": cad_ok,
                "effectDiff": {"matchedCount": 2, "wineCount": 2, "nativeCount": 2},
                "soundDiff": {"matchedCount": 1, "wineCount": 1, "nativeCount": 1},
            }
            strip_png = root / "out/strip.png"
            self.assertTrue(self.mod.render_scenario_filmstrip(row, strip_png))
            with Image.open(strip_png) as im:
                self.assertEqual(im.size, (6 * 300 + 7 * 8, 46 + 2 * (22 + 225 + 8) + 8))

            out_gif = root / "out/anim.gif"
            self.assertTrue(self.mod.render_scenario_gif(row, out_gif, duration_ms=400))
            with Image.open(out_gif) as gim:
                self.assertEqual(gim.format, "GIF")
                self.assertEqual(getattr(gim, "n_frames", 1), 6)

            overview_png = root / "out/overview.png"
            self.mod.render_filmstrip_overview_sheet([row], overview_png)
            self.assertTrue(overview_png.is_file() and overview_png.stat().st_size > 1000)

    def test_v3_sim_state_snapshot_decode_and_diffs(self):
        # Build a synthetic MNMORCL1 v3 binary stream with SIM_WORLD (10), SIM_WIZARD (11),
        # SIM_CREATURE (12), and SIM_STATUS (13) across 4 ticks.
        buf = bytearray(b"MNMORCL1" + struct.pack("<II", 3, 32))
        buf += struct.pack("<8I", 1, 0, 0x3F, 6, 0x40209CA7, 1000, 0, 0)

        for idx, tick in enumerate((10, 11, 12, 13)):
            # Wizard slot 0 (species 0, owner 0): flat mana (20 << 8 = 5120), HP 200, PoP=0
            buf += struct.pack(
                "<8I",
                11,
                tick,
                0 | (0 << 16) | (0 << 24),
                200,
                5120,
                50 | (1 << 16) | (15 << 24),
                12 | (14 << 8) | (2 << 16) | (0 << 24) | (30 << 25),
                0 | (0xFFFF << 16),
            )
            # Wizard creature record (slot 0)
            buf += struct.pack(
                "<8I",
                12,
                tick,
                0 | (0 << 16) | (0 << 24),
                200 | (1 << 16) | (15 << 24),
                12 | (14 << 8) | (2 << 16) | (1 << 26),
                384 | (448 << 16),
                32 | (0xFFFF << 16),
                0,
            )
            # Enemy Redcap (slot 1, species 10, owner 1): moving, targeting slot 0, burning + stone=-1
            fx = 640 + idx * 32
            on_fire = 20 - idx
            status_mask = (1 << 5) | (1 << 11)  # onFire + stone
            buf += struct.pack(
                "<8I",
                12,
                tick,
                1 | (10 << 16) | (1 << 24),
                80 | (3 << 16) | (12 << 24),
                (20 + idx) | (14 << 8) | (2 << 16),
                fx | (448 << 16),
                32 | (0 << 16),
                status_mask | (on_fire << 16),
            )
            buf += struct.pack(
                "<8I",
                13,
                tick,
                1 | (25 << 16) | (0xFF << 24),  # stone_raw=0xFF -> -1 permanent
                0,
                0,
                on_fire | (0 << 16),
                0,
                0,
            )
            # SIM_WORLD: maxPoP=2, totalOccupiedPoP=0, livingCount=2, owners 0&1 each have 1 living
            buf += struct.pack(
                "<8I",
                10,
                tick,
                2 | (0 << 8) | (2 << 16),
                0,
                0,
                1 | (1 << 8),
                0,
                2 | (1 << 16),
            )

        dec = self.mod.decode_oracle_bin(bytes(buf), {}, {})
        self.assertEqual(dec["init"]["version"], 3)
        snaps = dec["simSnapshots"]
        self.assertEqual(len(snaps), 4)
        self.assertEqual(snaps[0]["maxPoP"], 2)
        self.assertEqual(snaps[0]["livingCount"], 2)
        self.assertEqual(snaps[0]["wizards"][0]["manaFp8"], 5120)
        self.assertEqual(snaps[0]["wizards"][0]["manaWhole"], 20)
        redcap0 = [c for c in snaps[0]["creatures"] if c["slot"] == 1][0]
        self.assertEqual(redcap0["targetSlot"], 0)
        self.assertEqual(redcap0["statuses"]["onFire"], 20)
        self.assertEqual(redcap0["statuses"]["gorgonStone"], -1)

        # Identical native snapshots -> 0 flags
        ok_diff = self.mod.diff_sim_snapshots(snaps, snaps)
        self.assertEqual(ok_diff["flags"], [])

        # Inject 374074b1d-style bogus passive mana regen (+8 fp8/tick with 0 PoP),
        # wrong maxPoP, stuck onFire timer, missing target, and frozen Redcap position
        bad_native = []
        for idx, sn in enumerate(snaps):
            ns = {
                "tick": sn["tick"],
                "maxPoP": 5,
                "totalOccupiedPoP": 0,
                "livingCount": sn["livingCount"],
                "activeCount": sn["activeCount"],
                "wizardCount": sn["wizardCount"],
                "popByOwner": [0] * 8,
                "livingByOwner": list(sn["livingByOwner"]),
                "wizards": [
                    dict(
                        sn["wizards"][0],
                        manaFp8=5120 + idx * 8,
                        manaWhole=(5120 + idx * 8) >> 8,
                        maxMana=150,
                        magicResist=1,
                        hp=200 - idx * 15,
                    )
                ],
                "creatures": [
                    dict(sn["creatures"][0]),
                    {
                        "slot": 1,
                        "species": 10,
                        "owner": 1,
                        "hp": 80,
                        "behavior": 1,
                        "action": 15,
                        "cell": [20, 14, 2],
                        "fine": [640, 448, 32],
                        "onPowerPoint": False,
                        "airborne": False,
                        "isWizard": False,
                        "targetSlot": -1,
                        "statusMask": (1 << 5),  # missing stone bit
                        "primaryStatusTimer": 20,
                        "statuses": {
                            "magicResist": 25,
                            "gorgonStone": 0,
                            "invisibility": 0,
                            "ironSkin": 0,
                            "bloodLust": 0,
                            "earthbind": 0,
                            "onFire": 20,  # stuck!
                            "haste": 0,
                            "slow": 0,
                            "fear": 0,
                            "levitate": 0,
                            "poison": 0,
                            "pestilence": False,
                            "lucifer": False,
                        },
                    },
                ],
            }
            bad_native.append(ns)

        bad_diff = self.mod.diff_sim_snapshots(snaps, bad_native)
        flags = bad_diff["flags"]
        self.assertTrue(any(f.startswith("PASSIVE_MANA_REGEN_BUG") for f in flags), flags)
        self.assertTrue(any(f.startswith("WIZARD_MAX_MANA_MISMATCH") for f in flags), flags)
        self.assertTrue(any(f.startswith("WIZARD_MR_MISMATCH") for f in flags), flags)
        self.assertTrue(any(f.startswith("POP_MAX_MISMATCH") for f in flags), flags)
        self.assertTrue(any(f.startswith("WIZARD_HP_DIVERGENCE") for f in flags), flags)
        self.assertTrue(any(f.startswith("STATUS_EFFECT_MISMATCH") for f in flags), flags)
        self.assertTrue(any(f.startswith("STATUS_TIMER_STUCK") for f in flags), flags)
        self.assertTrue(any(f.startswith("AI_TARGET_MISMATCH") for f in flags), flags)
        self.assertIn("AI_BEHAVIOR_STUCK_IDLE", flags)
        self.assertTrue(any(f.startswith("CREATURE_POSITION_FROZEN") for f in flags), flags)


if __name__ == "__main__":
    unittest.main()
