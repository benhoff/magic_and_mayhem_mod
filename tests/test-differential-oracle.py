#!/usr/bin/env python3
"""Unit tests for the PE32 Differential Oracle (MnmOracle.dll, MNMORCL1 decoder, diff engines)."""
import importlib.util
from pathlib import Path
import struct
import tempfile

REPO = Path(__file__).resolve().parents[1]
MAIN_REPO = Path("/home/hoff/swdev/magic_and_mayhem_mod")


def load_mod(name: str, rel: str):
    spec = importlib.util.spec_from_file_location(name, REPO / rel)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def find_media(subdir: str) -> Path:
    for base in (REPO, MAIN_REPO):
        p = base / "working" / subdir
        if p.is_dir():
            return p
    raise FileNotFoundError(subdir)


def test_build_and_prologues(oracle, builder):
    with tempfile.TemporaryDirectory() as tmp:
        dll = Path(builder.build(Path(tmp) / "build"))
        assert dll.is_file() and dll.stat().st_size > 1024
        # MZ + PE header check
        raw = dll.read_bytes()
        assert raw[:2] == b"MZ"
        pe = struct.unpack_from("<I", raw, 0x3C)[0]
        assert raw[pe : pe + 4] == b"PE\x00\x00"
        machine = struct.unpack_from("<H", raw, pe + 4)[0]
        assert machine == 0x014C  # i386

    nocd = find_media("game-nocd")
    verified = oracle.verify_hook_prologues(nocd / "Chaos.exe")
    assert len(verified) == 8
    assert "R250::Seed" in verified and "R250::Next" in verified
    smoke = oracle.select_scenarios(oracle.ORACLE_SCENARIOS, suite="visual-smoke")
    assert 6 <= len(smoke) <= 8
    names = oracle.read_pe32_effect_names(nocd / "Chaos.exe")
    assert len(names) == 89
    assert names[13] == "EXPLODE"
    assert names[22] == "WIZARD_DIE"
    assert names[41] == "SUMMON_CREATURE"
    assert names[71] == "FIREWORKS"


def test_decode_and_diffs(oracle):
    clean = find_media("game-clean")
    nocd = find_media("game-nocd")
    eff_names = oracle.read_pe32_effect_names(nocd / "Chaos.exe")
    snd_names, snd_groups = oracle.parse_sounds_ini(clean)
    assert 1026 in snd_groups and 1013 in snd_groups[1026]

    # Build a synthetic MNMORCL1 binary stream with all 6 record kinds
    buf = bytearray(b"MNMORCL1" + struct.pack("<II", 1, 32))
    buf += struct.pack("<8I", oracle.REC_INIT, 0, 0x1F, 5, 0x40209CA7, 1234, 0, 0)
    buf += struct.pack("<8I", oracle.REC_WORLD_TICK, 10, 1, 0, 5, 12, 400, 10 | (20 << 8) | (3 << 16))
    buf += struct.pack("<8I", oracle.REC_EFFECT_SET_TYPE, 10, 22, 0, 320, 640, 48, 39)
    buf += struct.pack("<8I", oracle.REC_EFFECT_SET_TYPE, 11, 71, 0, 320, 640, 48, 20)
    buf += struct.pack("<8I", oracle.REC_SOUND_2D, 0, 800, 0, 0, 0, 0x401000, 100)  # menu UI (tick=0)
    buf += struct.pack("<8I", oracle.REC_SOUND_3D, 10, 1013, 320, 640, 48, 0, 0x490000)  # member of 1026!
    buf += struct.pack("<8I", oracle.REC_SOUND_SPELL_CAST, 12, 71, 320, 640, 48, 0, 0x48b0f0)

    dec = oracle.decode_oracle_bin(bytes(buf), eff_names, snd_names)
    assert dec["init"]["installedMask"] == 0x1F
    assert len(dec["worldTicks"]) == 1 and dec["worldTicks"][0]["playerCell"] == [10, 20, 3]
    assert [e["effectType"] for e in dec["effects"]] == [22, 71]
    assert len(dec["sounds"]) == 3

    # Effect diff: native has 22 & 13 -> 22 matched, 71 wineOnly, 13 nativeOnly
    ed = oracle.diff_effects(dec["effects"], [{"effectType": 22}, {"effectType": 13}], eff_names)
    assert [x["id"] for x in ed["matched"]] == [22]
    assert [x["id"] for x in ed["wineOnly"]] == [71]
    assert [x["id"] for x in ed["nativeOnly"]] == [13]

    # Sound diff: Wine played concrete 1013 (member of group 1026), native played group 1026 -> MATCH!
    # Also tick=0 menu sound 800 is filtered out in gameplay_only mode.
    sd = oracle.diff_sounds(dec["sounds"], [{"soundId": 1026}], snd_names, snd_groups, gameplay_only=True)
    assert [x["id"] for x in sd["matched"]] == [1026]
    assert sd["wineOnly"] == [] and sd["nativeOnly"] == []


def test_contact_sheet(oracle):
    from PIL import Image
    with tempfile.TemporaryDirectory() as tmp:
        tp = Path(tmp)
        w = tp / "wine.png"
        n = tp / "native.png"
        Image.new("RGB", (800, 600), (40, 80, 50)).save(w)
        Image.new("RGB", (800, 600), (44, 82, 52)).save(n)
        m = oracle.compute_image_metrics(w, n)
        assert m["meanAbsRgbDiff"] < 5.0
        assert m["wineNonBlackPct"] == 100.0
        sheet = tp / "sheet.png"
        oracle.render_comparison_sheet(
            [{
                "scenario": "celtic1_opening",
                "winePng": str(w),
                "nativePng": str(n),
                "effectDiff": {"matchedCount": 2, "wineCount": 2, "nativeCount": 2, "matched": [], "wineOnly": [], "nativeOnly": []},
                "soundDiff": {"matchedCount": 1, "wineCount": 1, "nativeCount": 1, "matched": [], "wineOnly": [], "nativeOnly": []},
                "visualMetrics": m,
            }],
            sheet,
        )
        assert sheet.is_file() and sheet.stat().st_size > 1000


def main():
    oracle = load_mod("run_oracle", "tools/run-differential-oracle.py")
    builder = load_mod("build_oracle", "tools/build-differential-oracle.py")
    test_build_and_prologues(oracle, builder)
    test_decode_and_diffs(oracle)
    test_contact_sheet(oracle)
    print("test-differential-oracle: PASS (build, 8 prologues, visual-smoke, MNMORCL1, effect/sound diffs, contact sheet)")


if __name__ == "__main__":
    main()
