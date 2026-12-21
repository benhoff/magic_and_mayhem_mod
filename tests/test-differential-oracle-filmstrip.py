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
        }
        self.assertTrue(required.issubset(names), f"Missing scenarios: {required - names}")
        self.assertEqual(len(self.mod.ORACLE_HOOKS), 6)
        self.assertEqual(self.mod.parse_offsets("0,3,6,10,16,25"), (0, 3, 6, 10, 16, 25))
        self.assertEqual(self.mod.parse_offsets("25,0,10,3,3"), (0, 3, 10, 25))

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


if __name__ == "__main__":
    unittest.main()
