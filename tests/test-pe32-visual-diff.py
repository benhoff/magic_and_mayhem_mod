#!/usr/bin/env python3
"""Unit tests for tools/verify-pe32-visual-diff.py metrics, HUD masking, and triptychs."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile

from PIL import Image, ImageDraw

REPO = Path(__file__).resolve().parents[1]
MOD_PATH = REPO / "tools" / "verify-pe32-visual-diff.py"
spec = importlib.util.spec_from_file_location("verify_pe32_visual_diff", MOD_PATH)
assert spec is not None and spec.loader is not None
vdiff = importlib.util.module_from_spec(spec)
sys.modules[spec.name] = vdiff
spec.loader.exec_module(vdiff)


def make_synthetic_scene(w: int = 800, h: int = 600) -> Image.Image:
    im = Image.new("RGB", (w, h), (32, 48, 28))
    draw = ImageDraw.Draw(im)
    for y in range(0, h, 32):
        for x in range(0, w, 32):
            col = (40 + (x * 7) % 90, 60 + (y * 5) % 80, 30 + ((x + y) * 3) % 60)
            draw.rectangle([x, y, x + 31, y + 31], fill=col)
    return im


def test_identical_frames_with_hud_difference() -> None:
    wine = make_synthetic_scene()
    native = wine.copy()
    # Paint bright HUD widgets inside Chaos.exe's minimap & bottom-right spellbar corners.
    draw = ImageDraw.Draw(wine)
    draw.rectangle([620, 10, 795, 165], fill=(255, 220, 0))
    draw.rectangle([400, 440, 795, 595], fill=(240, 30, 200))

    with tempfile.TemporaryDirectory(prefix="mnm_vdiff_hud_") as td:
        tdp = Path(td)
        wp, np, tp = tdp / "w.png", tdp / "n.png", tdp / "t.png"
        wine.save(wp)
        native.save(np)
        res = vdiff.analyze_frame_pair(
            wp,
            np,
            tp,
            title="hud_masked",
            camera={"tick": 10, "column": 12, "row": 34, "tileZ": 4, "view": 0, "cutLevel": 24},
        )
        assert res["maeRgb"] == 0.0, f"expected 0.0 MAE outside HUD mask, got {res['maeRgb']}"
        assert res["rmseRgb"] == 0.0, f"expected 0.0 RMSE outside HUD mask, got {res['rmseRgb']}"
        assert abs(res["ssim"] - 1.0) < 1e-6, f"expected 1.0 SSIM, got {res['ssim']}"
        assert res["pctDiffGt32"] == 0.0
        assert res["topHotspots"][0]["mae"] == 0.0
        assert tp.is_file()


def test_localized_hotspot_detection_and_triptych() -> None:
    wine = make_synthetic_scene()
    native = wine.copy()
    # Inject a bright white difference block in the world center (224..288, 224..288).
    draw = ImageDraw.Draw(native)
    draw.rectangle([224, 224, 287, 287], fill=(255, 255, 255))

    with tempfile.TemporaryDirectory(prefix="mnm_vdiff_hot_") as td:
        tdp = Path(td)
        wp, np, tp = tdp / "w.png", tdp / "n.png", tdp / "t.png"
        wine.save(wp)
        native.save(np)
        res = vdiff.analyze_frame_pair(
            wp,
            np,
            tp,
            title="hotspot_test",
            camera={"tick": 10, "column": 12, "row": 34, "tileZ": 4, "view": 0, "cutLevel": 24},
        )
        assert res["maeRgb"] > 0.5, f"expected positive MAE, got {res['maeRgb']}"
        assert res["ssim"] < 0.999, f"expected SSIM drop, got {res['ssim']}"
        assert res["pctDiffGt32"] > 0.5
        top = res["topHotspots"][0]
        assert 224 <= top["x"] < 288 and 224 <= top["y"] < 288, f"wrong hotspot box: {top}"
        assert tp.is_file()
        trip = Image.open(tp)
        assert trip.size[0] >= 2400 and trip.size[1] >= 600, f"unexpected triptych size: {trip.size}"


def test_midbattle_sav_catalog_and_semantic_checks() -> None:
    specs = vdiff.all_scene_specs("midbattle-sav")
    assert len(specs) == 6, f"expected 6 midbattle-sav scenes, got {len(specs)}"
    realms = {s.realm for s in specs}
    assert realms == {"Celtic", "Greek", "Medieval"}, f"missing realms: {realms}"
    for s in specs:
        assert s.sav_mode, f"scene {s.name} must have sav_mode=True"
        assert "save " in s.command_script and "capture " in s.command_script

    anglesey = [s for s in specs if s.name == "sav_medieval15_anglesey_doors_portal"][0]
    save_tick = vdiff.extract_actual_save_tick(
        {"commandsInjected": [{"kind": "save", "tick": 168}]},
        anglesey.command_script,
    )
    assert save_tick == 168
    fallback_tick = vdiff.extract_actual_save_tick({}, anglesey.command_script)
    assert fallback_tick == 164

    good_meta = {
        "savImport": {
            "restoredWizards": 2,
            "restoredCreatures": 43,
            "skippedUnplacedCreatures": 0,
            "restoredOpenDoors": 1,
            "restoredPortals": 1,
            "restoredWorldObjects": 15,
        },
        "worldState": {"livingCount": 45, "playerActive": True},
    }
    res_ok = vdiff.evaluate_sav_semantic_checks(anglesey, good_meta, {"livingCount": 44})
    assert res_ok["ok"], f"expected semantic PASS, got {res_ok}"

    bad_meta = {
        "savImport": {
            "restoredWizards": 0,
            "restoredCreatures": 10,
            "skippedUnplacedCreatures": 2,
            "restoredOpenDoors": 0,
            "restoredPortals": 0,
        },
        "worldState": {"livingCount": 10, "playerActive": False},
    }
    res_bad = vdiff.evaluate_sav_semantic_checks(anglesey, bad_meta, {"livingCount": 44})
    assert not res_bad["ok"] and len(res_bad["issues"]) == 5


def test_sweep_scene_catalog_and_filter() -> None:
    sweep_scenes = [s for s in vdiff.SCENE_SPECS if s.name.startswith("sweep")]
    assert len(sweep_scenes) == 12, f"expected 12 sweep scenes, got {len(sweep_scenes)}"
    names = [s.name for s in vdiff.SCENE_SPECS]
    assert len(names) == len(set(names)), "duplicate visual diff scene names"
    # Verify all 23 summonable creature species (1..23) are covered across the sweep scenes.
    summoned = set()
    for sc in sweep_scenes:
        assert sc.tag_labels, f"scene {sc.name} has no capture tags"
        for line in sc.command_script.splitlines():
            parts = line.split()
            if len(parts) >= 3 and parts[0] == "cast" and parts[2].isdigit():
                sp = int(parts[2])
                if 1 <= sp <= 23:
                    summoned.add(sp)
    assert summoned == set(range(1, 24)), f"missing creature species in sweep: {set(range(1, 24)) - summoned}"


def test_spell_vfx_suite_catalog() -> None:
    specs = vdiff.all_scene_specs("spell-vfx")
    assert len(specs) == 4, f"expected 4 spell-vfx scenes, got {len(specs)}"
    realms = {s.realm for s in specs}
    assert realms == {"Celtic", "Greek", "Medieval"}, f"missing realms: {realms}"
    names = {s.name for s in specs}
    assert "vfx_medieval9_camelot_cutaways" in names
    assert "vfx_greek2_meteor_tornado_bury" in names
    for s in specs:
        assert not s.sav_mode
        assert "capture " in s.command_script
    all_specs = vdiff.all_scene_specs("all")
    assert len(all_specs) == len(vdiff.SCENE_SPECS) + len(vdiff.MIDBATTLE_SAV_SCENE_SPECS) + len(specs)


def test_edge_case_scene_catalog() -> None:
    edge_scenes = [s for s in vdiff.SCENE_SPECS if s.name.startswith("edge")]
    assert len(edge_scenes) == 5, f"expected 5 edge-case scenes, got {len(edge_scenes)}"
    views_seen: set[int] = set()
    cutaways_seen: set[int] = set()
    for sc in edge_scenes:
        assert sc.tag_labels, f"scene {sc.name} has no capture tags"
        for line in sc.command_script.splitlines():
            parts = line.split()
            if len(parts) >= 7 and parts[0] == "cam":
                v = int(parts[5])
                c = int(parts[6])
                if 0 <= v <= 3:
                    views_seen.add(v)
                if 0 <= c < 16:
                    cutaways_seen.add(c)
    assert views_seen == {0, 1, 2, 3}, f"edge scenes must exercise views 0..3, got {views_seen}"
    assert {5, 7, 9}.issubset(cutaways_seen), f"expected cutaway heights 5/7/9, got {cutaways_seen}"


def main() -> int:
    test_identical_frames_with_hud_difference()
    test_localized_hotspot_detection_and_triptych()
    test_midbattle_sav_catalog_and_semantic_checks()
    test_sweep_scene_catalog_and_filter()
    test_spell_vfx_suite_catalog()
    test_edge_case_scene_catalog()
    print("test-pe32-visual-diff: PASS")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
