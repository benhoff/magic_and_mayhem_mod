#!/usr/bin/env python3
"""Unit tests for the multi-frame filmstrip & animated GIF differential oracle pipeline."""
import importlib.util
from pathlib import Path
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
        }
        self.assertTrue(required.issubset(names), f"Missing scenarios: {required - names}")
        self.assertEqual(self.mod.parse_offsets("0,3,6,10,16,25"), (0, 3, 6, 10, 16, 25))
        self.assertEqual(self.mod.parse_offsets("25,0,10,3,3"), (0, 3, 10, 25))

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
