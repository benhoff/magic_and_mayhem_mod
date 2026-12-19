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

# Exact verified Chaos.exe (40209ca7) hook sites and prologue bytes
ORACLE_HOOKS = (
    ("World::Update", 0x0046AFC0, bytes.fromhex("83ec74535556")),
    ("Effect::SetType", 0x00494AB0, bytes.fromhex("8b44240481ec4c010000")),
    ("SoundManager::PlaySoundId", 0x0056F000, bytes.fromhex("53558be95657")),
    ("PlaySpellCastSound", 0x00571180, bytes.fromhex("8b442404c705903d6f0000000000")),
    ("PlaySound3D", 0x00571310, bytes.fromhex("a1b4016b0053")),
)

# Record kinds matching runtime/differential-oracle/oracle_observer.c
REC_INIT = 1
REC_WORLD_TICK = 2
REC_EFFECT_SET_TYPE = 3
REC_SOUND_2D = 4
REC_SOUND_SPELL_CAST = 5
REC_SOUND_3D = 6

# Sounds that belong purely to menu/UI navigation before gameplay begins
MENU_UI_SOUNDS = {800, 801, 802, 803, 804, 805, 806, 807, 808, 809, 810, 811, 812, 830, 831, 832, 833, 1000}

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

# Complete catalog of 11 targeted parity scenarios.
# Note: celtic1_roof_cut rides inside the celtic1_opening Wine launch (+2s) by
# clicking the HUD roof-cut icon + pressing R right after capturing celtic1_opening.
ORACLE_SCENARIOS = [
    {
        "name": "celtic1_opening",
        "realm": "Celtic",
        "regionId": 1,
        "settleSeconds": 2.4,
        "minTicks": 15,
        "alsoCaptureRoofCut": True,
    },
    {
        "name": "celtic1_roof_cut",
        "realm": "Celtic",
        "regionId": 1,
        "derivedFrom": "celtic1_opening",
    },
    {
        "name": "celtic1_melee_fight",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_MELEE_FIGHT,
        "settleSeconds": 2.6,
        "minTicks": 20,
    },
    {
        "name": "celtic1_ranged_volley",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_RANGED_VOLLEY,
        "settleSeconds": 2.4,
        "minTicks": 18,
    },
    {
        "name": "celtic1_fireball_impact",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_FIREBALL_IMPACT,
        "settleSeconds": 2.2,
        "minTicks": 18,
    },
    {
        "name": "celtic1_bury_terrain",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_BURY_TERRAIN,
        "settleSeconds": 2.2,
        "minTicks": 16,
    },
    {
        "name": "celtic1_pop_charge",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_POP_CHARGE,
        "settleSeconds": 2.6,
        "minTicks": 18,
    },
    {
        "name": "celtic1_swimming_water",
        "realm": "Medieval",
        "regionId": 1,
        "swapRegionFrom": ("Realms/Medieval/Medieval.cfg", 1, None),
        "customScript": SCRIPT_SWIMMING_WATER,
        "settleSeconds": 2.2,
        "minTicks": 15,
    },
    {
        "name": "celtic1_wizard_death",
        "realm": "Celtic",
        "regionId": 1,
        "customScript": SCRIPT_WIZARD_DEATH,
        "settleSeconds": 3.2,
        "minTicks": 20,
    },
    {
        "name": "greek1_palette",
        "realm": "Greek",
        "regionId": 1,
        "swapRegionFrom": ("Realms/Greek/Greek.cfg", 1, "Realms/Greek/GreekScript1.CFG"),
        "settleSeconds": 2.0,
        "minTicks": 12,
    },
    {
        "name": "medieval1_palette",
        "realm": "Medieval",
        "regionId": 1,
        "swapRegionFrom": ("Realms/Medieval/Medieval.cfg", 1, "Realms/Medieval/MedievalScript1.CFG"),
        "settleSeconds": 2.0,
        "minTicks": 12,
    },
]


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


def decode_oracle_bin(data: bytes, effect_names: dict[int, str] | None = None,
                      sound_names: dict[int, str] | None = None) -> dict:
    if len(data) < 16 or data[:8] != b"MNMORCL1":
        raise ValueError("Invalid MNMORCL1 oracle log header")
    version, rec_size = struct.unpack_from("<II", data, 8)
    if version != 1 or rec_size != 32:
        raise ValueError(f"Unsupported MNMORCL1 version={version} rec_size={rec_size}")
    effect_names = effect_names or {}
    sound_names = sound_names or {}

    init_info = None
    world_ticks = []
    effects = []
    sounds = []
    for off in range(16, len(data) - 31, 32):
        kind, tick, a, b, c_val, d, e, f = struct.unpack_from("<8I", data, off)
        if kind == REC_INIT:
            init_info = {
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
    return {
        "init": init_info,
        "worldTicks": world_ticks,
        "effects": effects,
        "sounds": sounds,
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
    wine_fams = set()
    for s in wine_sounds:
        sid = s.get("soundId")
        if sid is None or sid <= 0:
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

        def click_xy(px: int, py: int):
            xt.XTestFakeMotionEvent(display, -1, px, py, 0)
            x11.XFlush(display)
            time.sleep(0.12)
            xt.XTestFakeButtonEvent(display, 1, 1, 0)
            x11.XFlush(display)
            time.sleep(0.10)
            xt.XTestFakeButtonEvent(display, 1, 0, 0)
            x11.XFlush(display)
            time.sleep(0.12)

        def press_key(keysym: int):
            code = x11.XKeysymToKeycode(display, keysym)
            xt.XTestFakeKeyEvent(display, code, 1, 0)
            x11.XFlush(display)
            time.sleep(0.08)
            xt.XTestFakeKeyEvent(display, code, 0, 0)
            x11.XFlush(display)
            time.sleep(0.12)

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

        # Wait for target World::Update ticks
        min_ticks = int(sc.get("minTicks", 15))
        deadline = time.monotonic() + 45.0
        while time.monotonic() < deadline:
            if oracle_bin.exists() and oracle_bin.stat().st_size >= 48:
                decoded_now = decode_oracle_bin(oracle_bin.read_bytes(), effect_names, sound_names)
                if len(decoded_now["worldTicks"]) >= min_ticks:
                    break
            if launcher.poll() is not None:
                raise RuntimeError(f"[{sc['name']}] Wine launcher exited during gameplay load")
            time.sleep(0.15)
        else:
            raise RuntimeError(f"[{sc['name']}] Chaos.exe did not reach {min_ticks} ticks")

        # Dismiss any opening dialogue & let scenario action play out
        press_key(0x0020)  # Space
        settle = float(sc.get("settleSeconds", 2.2))
        time.sleep(settle * 0.5)
        press_key(0x0020)
        time.sleep(settle * 0.5)

        from PIL import ImageGrab

        def save_snapshot(snap_name: str, realm: str, region_id: int) -> dict:
            sc_dir = goldens_dir / snap_name
            sc_dir.mkdir(parents=True, exist_ok=True)
            wine_png = sc_dir / "wine.png"
            ImageGrab.grab(xdisplay=env["DISPLAY"]).save(wine_png)
            decoded = decode_oracle_bin(oracle_bin.read_bytes(), effect_names, sound_names)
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
                "effects": decoded["effects"],
                "sounds": decoded["sounds"],
                "winePngSha256": hashlib.sha256(wine_png.read_bytes()).hexdigest(),
            }
            (sc_dir / "wine_trace.json").write_text(json.dumps(trace_out, indent=2) + "\n")
            info = {
                "dir": str(sc_dir),
                "tick": trace_out["tick"],
                "playerHp": trace_out["playerHp"],
                "effects": len(decoded["effects"]),
                "sounds": len(decoded["sounds"]),
                "installedMask": (decoded["init"] or {}).get("installedMask", 0),
            }
            print(
                f"[WINE_CAPTURE] {snap_name} tick={trace_out['tick']} hp={trace_out['playerHp']} "
                f"hooksMask=0x{info['installedMask']:x} effects={info['effects']} "
                f"sounds={info['sounds']} saved={sc_dir}",
                flush=True,
            )
            return info

        out_summary[sc["name"]] = save_snapshot(sc["name"], sc["realm"], sc["regionId"])

        # Capture celtic1_roof_cut in the same Wine launch (+2s) by clicking roof toggle button
        if sc.get("alsoCaptureRoofCut"):
            click_xy(651, 526)  # Bottom-right house roof-cut button on Chaos.exe 800x600 HUD
            time.sleep(0.8)
            out_summary["celtic1_roof_cut"] = save_snapshot("celtic1_roof_cut", "Celtic", 1)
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

    # Filter requested scenarios
    wanted = None
    if args.scenarios and args.scenarios.lower() != "all":
        wanted = {s.strip().lower() for s in args.scenarios.split(",") if s.strip()}

    to_run = []
    for sc in ORACLE_SCENARIOS:
        if sc.get("derivedFrom"):
            continue
        if wanted is not None:
            names_here = {sc["name"].lower()}
            if sc.get("alsoCaptureRoofCut"):
                names_here.add("celtic1_roof_cut")
            if not (names_here & wanted):
                continue
        to_run.append(sc)

    captured_scenarios = {}
    errors = []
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

    golden_order = [sc["name"] for sc in ORACLE_SCENARIOS]
    discovered = {
        p.name for p in goldens_dir.iterdir() if p.is_dir() and (p / "wine_trace.json").exists()
    } if goldens_dir.is_dir() else set()
    golden_scenarios = [s for s in golden_order if s in discovered] + sorted(discovered - set(golden_order))

    if args.scenarios and args.scenarios.lower() != "all":
        req = {s.strip().lower() for s in args.scenarios.split(",") if s.strip()}
        golden_scenarios = [s for s in golden_scenarios if s.lower() in req]

    auditor_bin = Path(args.auditor).resolve()
    if not auditor_bin.is_file():
        raise FileNotFoundError(f"Auditor binary not found: {auditor_bin}")

    native_out = out_dir / "native-capture"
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
    subprocess.run(
        [
            "xvfb-run", "-a", "-s", "-screen 0 1280x800x24 +extension GLX",
            str(auditor_bin), str(clean_dir),
            "--oracle-capture", str(native_out),
            "--oracle-scenarios", sc_arg,
        ],
        env=env,
        check=True,
    )

    scenario_names = golden_scenarios or sorted(
        p.name for p in native_out.iterdir() if p.is_dir() and (p / "native_trace.json").exists()
    )

    rows = []
    for name in scenario_names:
        w_dir = goldens_dir / name
        n_dir = native_out / name
        w_trace = json.loads((w_dir / "wine_trace.json").read_text()) if (w_dir / "wine_trace.json").exists() else {}
        n_trace = json.loads((n_dir / "native_trace.json").read_text()) if (n_dir / "native_trace.json").exists() else {}
        eff_diff = diff_effects(w_trace.get("effects", []), n_trace.get("effects", []), effect_names)
        snd_diff = diff_sounds(w_trace.get("sounds", []), n_trace.get("sounds", []), sound_names, sound_groups)
        w_png = w_dir / "wine.png"
        n_png = n_dir / "native.png"
        vis = compute_image_metrics(w_png, n_png) if (w_png.exists() and n_png.exists()) else None
        row = {
            "scenario": name,
            "wineTick": w_trace.get("tick"),
            "nativeTick": n_trace.get("tick"),
            "winePlayerHp": w_trace.get("playerHp"),
            "nativePlayerHp": n_trace.get("playerHp"),
            "winePlayerCell": w_trace.get("playerCell"),
            "nativePlayerCell": n_trace.get("playerCell"),
            "winePng": str(w_png) if w_png.exists() else None,
            "nativePng": str(n_png) if n_png.exists() else None,
            "effectDiff": eff_diff,
            "soundDiff": snd_diff,
            "visualMetrics": vis,
        }
        rows.append(row)
        print(
            f"[ORACLE_DIFF] {name:24s}: fx(m={eff_diff['matchedCount']} w={len(eff_diff['wineOnly'])} "
            f"n={len(eff_diff['nativeOnly'])}) sfx(m={snd_diff['matchedCount']} "
            f"w={len(snd_diff['wineOnly'])} n={len(snd_diff['nativeOnly'])}) "
            f"hp(W/N)={w_trace.get('playerHp')}/{n_trace.get('playerHp')} "
            f"luma={vis.get('wineMeanLuma') if vis else '-'}/{vis.get('nativeMeanLuma') if vis else '-'} "
            f"palDelta={vis.get('paletteRgbDelta') if vis else '-'}",
            flush=True,
        )

    sheet_path = out_dir / "oracle_comparison_sheet.png"
    render_comparison_sheet(rows, sheet_path)
    report = {
        "goldensDir": str(goldens_dir),
        "nativeDir": str(native_out),
        "comparisonSheet": str(sheet_path),
        "scenarioCount": len(rows),
        "scenarios": rows,
    }
    report_path = out_dir / "oracle_diff_report.json"
    report_path.write_text(json.dumps(report, indent=2) + "\n")
    print(f"[ORACLE_DIFF] Report: {report_path}\n[ORACLE_DIFF] Sheet:  {sheet_path}", flush=True)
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
