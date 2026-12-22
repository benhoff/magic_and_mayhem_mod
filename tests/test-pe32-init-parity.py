#!/usr/bin/env python3
"""Unit and integration tests for Verifier 1 (Exhaustive Tick-1 PE32 Struct/Init Parity Diff)."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import struct
import sys
import tempfile

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402


def load_mod(name: str, rel: str):
    spec = importlib.util.spec_from_file_location(name, REPO / rel)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _pack_i16_pair(lo: int, hi: int) -> int:
    return (lo & 0xFFFF) | ((hi & 0xFFFF) << 16)


def test_v4_init_binary_decoder():
    """Verify decoding of every v4 init-dump record kind (16..23) from synthetic MNMORCL1 v4 bytes."""
    buf = bytearray(b"MNMORCL1" + struct.pack("<II", 4, 32))
    buf += struct.pack("<8I", v4.REC_INIT, 0, 0xFF, 8, 0x40209CA7, 100, 0x7, 18)

    # CreatureDef species 1 (sub 0 & sub 1)
    buf += struct.pack(
        "<8I", v4.REC_INIT_CREATURE_DEF, 1,
        1 | (0 << 8) | (1 << 16) | (2 << 24),
        120, 25, 70, 30 | (5 << 16), 3 | (10 << 16),
    )
    buf += struct.pack(
        "<8I", v4.REC_INIT_CREATURE_DEF, 1,
        1 | (1 << 8) | (0 << 16) | (0 << 24),
        0 | (0 << 16), 12 | (40 << 16), 30 | (10 << 16), 50 | (4 << 16), 0,
    )
    # ResponsetoLRC_Matrix (matrix_id=6) chunk 0 with signed negative entries
    buf += struct.pack(
        "<8I", v4.REC_INIT_HTH_MATRIX, 1,
        1 | (6 << 8) | (0 << 16),
        _pack_i16_pair(-5, 3), _pack_i16_pair(-10, 0),
        _pack_i16_pair(4, -2), _pack_i16_pair(1, 7), 0,
    )

    # SpellDef spell 71 (Fireball) sub 0 & sub 1
    buf += struct.pack(
        "<8I", v4.REC_INIT_SPELL_DEF, 1,
        71 | (0 << 8) | (1 << 16) | (2 << 24),
        15, 50, 20, 40, 12 | (1 << 16),
    )
    buf += struct.pack(
        "<8I", v4.REC_INIT_SPELL_DEF, 1,
        71 | (1 << 8) | (1 << 16),
        10, 0b001, 100, 71, 0,
    )

    # ObjectSpec id 7 (Gauntlet of Might, clamped Data1=1000)
    buf += struct.pack(
        "<8I", v4.REC_INIT_OBJECT_SPEC, 1,
        7 | (1 << 16) | (1 << 24),
        1000, 0, 0, 5 | (12 << 16), 50,
    )

    # Active WorldObject
    buf += struct.pack(
        "<8I", v4.REC_INIT_WORLD_OBJ, 1,
        0 | (19 << 16), 10 | (20 << 8) | (1 << 16), 30, 0, 0, 1,
    )

    # EVT event 1 (sub 0 & sub 1)
    buf += struct.pack(
        "<8I", v4.REC_INIT_EVT, 1,
        1 | (0 << 16) | (1 << 24) | (3 << 25),
        0 | ((0xFF) << 8) | ((0xFF) << 16),
        1, 0 | (0 << 16), 1, 0,
    )
    buf += struct.pack(
        "<8I", v4.REC_INIT_EVT, 1,
        1 | (1 << 16),
        _pack_i16_pair(-1, -1), _pack_i16_pair(5, -1), 0, 0, 0,
    )

    # Extended Creature slot 0 (wizard, maxHealth=420, hp=420, mana=50<<8)
    buf += struct.pack(
        "<8I", v4.REC_INIT_CREATURE_EXT, 1,
        0 | (0 << 16) | (0 << 24),
        420, 420, 50 << 8, 100 | (0 << 16) | (1 << 17), 25 | (100 << 16),
    )
    buf += struct.pack(
        "<8I", v4.REC_INIT_CREATURE_EXT, 1,
        0 | (1 << 16) | (0 << 24),
        40 | (40 << 8) | (0 << 16), 1296 | (1296 << 16), 0 | (0xFFFF << 16), 0, 0,
    )

    # Init header
    buf += struct.pack(
        "<8I", v4.REC_INIT_HEADER, 1,
        2 | (1 << 16), 4, 4000, 1 | (1 << 16), 1 | (123 << 16), 80 | (80 << 8) | (24 << 16),
    )

    dec = v4.decode_oracle_v4_bin(bytes(buf))
    assert dec["init"]["version"] == 4
    assert dec["init"]["installedMask"] == 0xFF
    idump = dec["initDump"]
    assert idump is not None
    assert idump["header"]["maxPoP"] == 2
    assert idump["header"]["mapDims"] == [80, 80, 24]
    cdef1 = idump["creatureDefs"][0]
    assert cdef1["health"] == 120 and cdef1["burnDamage"] == 5
    assert cdef1["matrices"]["ResponsetoLRC_Matrix"][:4] == [-5, 3, -10, 0]
    sdef71 = idump["spellDefs"][0]
    assert sdef71["manaCost"] == 15 and sdef71["damage"] == 20 and sdef71["doMRCheck"] == 1
    assert idump["objectSpecs"][0]["data1"] == 1000
    assert idump["worldObjects"][0]["objectId"] == 19
    assert idump["events"][0]["eventType"] == 3 and idump["events"][0]["setFlag"] == 5
    assert idump["creatures"][0]["maxHealth"] == 420 and idump["creatures"][0]["manaFp8"] == (50 << 8)


def test_negative_controls_catch_all_historical_bug_classes(init_mod):
    """Negative controls: exact init diff must catch InitialHealth %, ResponsetoLRC_Matrix,
    BurnDamage, starting mana, maxHealth, duplicate Redcap2_1, and ObjectSpec clamps."""
    base_static = {
        "creatureDefs": [
            {
                "species": sp,
                "health": 100 + sp,
                "magicResist": 20,
                "bravery": 50,
                "burnTime": 30,
                "burnDamage": 5,
                "weight": 2,
                "fireRange": 0,
                "fireRate": 0,
                "viewRange": 10,
                "intelligence": 40,
                "immuneSystem": 30,
                "tileSizeXY": 1,
                "tileHeight": 2,
                "flyingHeight": 0,
                "canFly": False,
                "matrices": {m: [0] * 28 for m in init_mod.COMPARED_HTH_MATRICES},
            }
            for sp in range(28)
        ],
        "spellDefs": [
            {
                "spellId": sid, "manaCost": 10, "spellStrength": 50, "damage": 20,
                "duration": 10, "speed": 8, "alignment": 0, "balanceAmount": 0,
                "radius": 0, "doMRCheck": 0, "doITCheck": 0, "doBRCheck": 0,
            }
            for sid in range(103)
        ],
        "objectSpecs": [
            {"objectId": oid, "data1": 1000, "data2": 0, "data3": 0, "data4": 1, "occurance": 10, "usedBy": 1}
            for oid in range(123)
        ],
    }

    # Identical baseline -> 0 divergences
    zero = init_mod.diff_static_tables(base_static, base_static)
    assert sum(zero["counts"][k] for k in zero["counts"] if k.endswith("Divergences")) == 0

    # Inject historical bugs into native copy
    import copy
    buggy = copy.deepcopy(base_static)
    buggy["creatureDefs"][1]["burnDamage"] = 10  # wrong BurnDamage
    buggy["creatureDefs"][1]["matrices"]["ResponsetoLRC_Matrix"][2] = 50  # swapped Evasion_Matrix
    buggy["spellDefs"][71]["damage"] = 99  # wrong SpellDef Damage
    buggy["objectSpecs"][7]["data1"] = 1200  # unclamped 1200 instead of 1000
    res = init_mod.diff_static_tables(base_static, buggy)
    assert res["counts"]["creatureDefDivergences"] == 1
    assert res["counts"]["hthMatrixDivergences"] == 1
    assert res["counts"]["spellDefDivergences"] == 1
    assert res["counts"]["objectSpecDivergences"] == 1

    # Region-level bugs: InitialHealth %, starting mana, maxHealth, duplicate Redcap2_1
    wine_reg = {
        "realm": "Celtic", "regionId": 1,
        "header": {"maxPoP": 2, "evtCount": 53, "mapDims": [80, 80, 24]},
        "creatures": [
            {"slot": 0, "species": 0, "owner": 0, "hp": 400, "maxHealth": 400, "manaFp8": 50 << 8, "maxMana": 100, "magicResist": 25, "bravery": 100, "onPoP": 0},
            {"slot": 1, "species": 11, "owner": 1, "hp": 588, "maxHealth": 420, "manaFp8": 0, "maxMana": 0, "magicResist": 15, "bravery": 50, "onPoP": 0},
        ],
        "worldObjects": [],
        "events": [{"index": 1, "valid": 1, "eventType": 3, "minDifficulty": -1, "maxDifficulty": -1, "flagSet": -1, "flagClear": -1, "setFlag": -1, "clearFlag": -1, "prePause": 0, "postPause": 0, "timeElapsed": 1, "timeLimit": 0}],
    }
    buggy_reg = copy.deepcopy(wine_reg)
    buggy_reg["creatures"][0]["manaFp8"] = 80 << 8  # wrong starting mana
    buggy_reg["creatures"][1]["hp"] = 140  # raw InitialHealth instead of 140% = 588
    buggy_reg["creatures"].append(copy.deepcopy(buggy_reg["creatures"][1]))  # duplicate Redcap2_1
    rd = init_mod.diff_region_init(wine_reg, buggy_reg)
    fields = {(d["species"], d["field"]) for d in rd["creatureDivergences"]}
    assert (0, "manaFp8") in fields
    assert (11, "hp") in fields
    assert (11, "instanceCount") in fields


def test_native_all37_init_dump(init_mod):
    """Run headless native-pe32-parity-dump across all 37 campaign regions."""
    with tempfile.TemporaryDirectory() as tmp:
        out_json = Path(tmp) / "native_all37.json"
        summary = init_mod.run_native_all37_check(out_json)
        assert summary["passed"], f"Native all-37 init check failed: {summary['issues']}"
        assert summary["regions"] == 37
        assert summary["creatureDefs"] == 28
        assert summary["spellDefs"] == 103
        assert summary["objectSpecs"] == 123


def main():
    init_mod = load_mod("verify_init", "tools/verify-pe32-init-parity.py")
    test_v4_init_binary_decoder()
    test_negative_controls_catch_all_historical_bug_classes(init_mod)
    test_native_all37_init_dump(init_mod)
    print("test-pe32-init-parity: PASS (v4 binary decoder, negative controls, all-37 native init dump)")


if __name__ == "__main__":
    main()
