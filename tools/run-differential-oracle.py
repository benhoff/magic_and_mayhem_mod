#!/usr/bin/env python3
"""Automated Differential Oracle comparing Chaos.exe (Wine) vs pure-native (mnm-native).

Workflows:
  1. capture-wine : Cross-compile MnmOracle.dll, stage disposable Chaos.exe with
                    passive Effect::SetType + PlaySound* + World::Update hooks,
                    run live Wine under isolated Xvfb, and save golden screenshots
                    + decoded JSON traces under working/oracle-goldens/.
  2. diff         : Capture matched pure-native scenarios via
                    pure-native-campaign-auditor --oracle-capture, diff PE32 Effect
                    IDs (0..88), randomized-group-aware Sound IDs, and composite a
                    side-by-side Chaos.exe vs mnm-native contact sheet PNG + JSON
                    report.
  3. run          : Run capture-wine followed immediately by diff.
"""
import argparse
import configparser
import ctypes as c
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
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
    im_w = Image.open(wine_png).convert("RGB").resize((400, 300))
    im_n = Image.open(native_png).convert("RGB").resize((400, 300))
    get_px = lambda im: list(im.get_flattened_data() if hasattr(im, "get_flattened_data") else im.getdata())
    pw = get_px(im_w)
    pn = get_px(im_n)
    n = len(pw)
    abs_diff = 0
    w_nonblack = 0
    n_nonblack = 0
    w_luma = 0.0
    n_luma = 0.0
    for (r1, g1, b1), (r2, g2, b2) in zip(pw, pn):
        abs_diff += abs(r1 - r2) + abs(g1 - g2) + abs(b1 - b2)
        if r1 + g1 + b1 > 18:
            w_nonblack += 1
        if r2 + g2 + b2 > 18:
            n_nonblack += 1
        w_luma += 0.299 * r1 + 0.587 * g1 + 0.114 * b1
        n_luma += 0.299 * r2 + 0.587 * g2 + 0.114 * b2
    return {
        "meanAbsRgbDiff": round(abs_diff / (3.0 * n), 2),
        "wineNonBlackPct": round(100.0 * w_nonblack / n, 1),
        "nativeNonBlackPct": round(100.0 * n_nonblack / n, 1),
        "wineMeanLuma": round(w_luma / n, 1),
        "nativeMeanLuma": round(n_luma / n, 1),
    }


def render_comparison_sheet(rows: list[dict], out_png: Path) -> None:
    from PIL import Image, ImageDraw
    if not rows:
        return
    pw, ph = 520, 390
    pad = 12
    row_hdr = 42
    top_hdr = 48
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
            f"{row['scenario']} | Effects: matched={eff['matchedCount']} "
            f"wineOnly={eff['wineCount'] - eff['matchedCount']} "
            f"nativeOnly={eff['nativeCount'] - eff['matchedCount']} | "
            f"Sounds: matched={snd['matchedCount']} "
            f"wineOnly={snd['wineCount'] - snd['matchedCount']} "
            f"nativeOnly={snd['nativeCount'] - snd['matchedCount']}"
        )
        line2 = (
            f"Visual: wineNonBlack={vis.get('wineNonBlackPct', 0)}% "
            f"nativeNonBlack={vis.get('nativeNonBlackPct', 0)}% "
            f"luma(W/N)={vis.get('wineMeanLuma', 0)}/{vis.get('nativeMeanLuma', 0)} "
            f"meanRgbDiff={vis.get('meanAbsRgbDiff', 0)}"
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


def ensure_staged_source_game(nocd_dir: Path) -> tuple[Path, Path | None]:
    """Resolve a source game path accepted by prepare-menu-observer.py and run-game.sh.

    When running from a linked sparse worktree where working/game-nocd lives in
    the main checkout, create a disposable CoW/reflink copy inside this checkout's
    working/experiments/ directory and return it for cleanup after capture.
    """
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


def capture_wine_goldens(args) -> dict:
    nocd_dir = resolve_media_dir(args.nocd_dir, "game-nocd")
    clean_dir = resolve_media_dir(args.clean_dir, "game-clean")
    goldens_dir = args.goldens.resolve()
    goldens_dir.mkdir(parents=True, exist_ok=True)

    verify_originals()
    verified_hooks = verify_hook_prologues(nocd_dir / "Chaos.exe")
    effect_names = read_pe32_effect_names(nocd_dir / "Chaos.exe")
    sound_names, sound_groups = parse_sounds_ini(clean_dir)

    build_mod = load_module("build_oracle", "tools/build-differential-oracle.py")
    oracle_dll = Path(build_mod.build())
    oracle_dll_sha = hashlib.sha256(oracle_dll.read_bytes()).hexdigest()

    prep_menu = load_module("prep_menu", "tools/prepare-menu-observer.py")
    prep_shadow = load_module("prep_shadow", "tools/prepare-shadow-experiment.py")
    observer_dec = load_module("menu_dec", "tools/test-menu-observer.py")

    staged_source, staged_source_cleanup = ensure_staged_source_game(nocd_dir)
    local_policy = find_main_repo() / "working/storage-policy-local.json"
    if "MNM_WORKING_STORAGE_POLICY" not in os.environ and local_policy.is_file():
        os.environ["MNM_WORKING_STORAGE_POLICY"] = str(local_policy)
    experiment = None
    try:
        experiment = prep_menu.prepare(campaign_observe=True, source_game=str(staged_source))
    except Exception:
        if staged_source_cleanup is not None:
            shutil.rmtree(staged_source_cleanup, ignore_errors=True)
        raise
    game_dir = experiment / "game"

    # Inject MnmOracle.dll import into the disposable Chaos.exe copy
    shutil.copy2(oracle_dll, game_dir / "MnmOracle.dll")
    patched = prep_shadow.add_import(
        (game_dir / "Chaos.exe").read_bytes(), "MnmOracle.dll", "OracleAnchor", b".mnmorc"
    )
    (game_dir / "Chaos.exe").write_bytes(patched)
    # Update manifest staged_sha256 so run-menu-observer.py accepts our combined observer binary
    manifest_path = experiment / "manifest.json"
    manifest = json.loads(manifest_path.read_text())
    manifest["staged_sha256"] = hashlib.sha256(patched).hexdigest()
    manifest["oracle_dll_sha256"] = oracle_dll_sha
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n")

    tests_root = REPO / "working/tests"
    tests_root.mkdir(parents=True, exist_ok=True)
    run_root = Path(tempfile.mkdtemp(prefix="wine-oracle-", dir=tests_root))
    prefix = run_root / "wineprefix"
    oracle_bin = experiment / "oracle.bin"
    events_bin = experiment / "events.bin"
    server = launcher = display = None
    captured_scenarios = {}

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
                    str(args.wine_seconds),
                    "--prefix",
                    str(prefix),
                ],
                env=env,
                stdout=llog,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )

        # Wait for Main Menu readiness (same proven readiness predicate as test-live-campaign-entry.py)
        deadline = time.monotonic() + 75.0
        while time.monotonic() < deadline:
            rows = observer_dec.decode(events_bin.read_bytes()) if events_bin.exists() and (events_bin.stat().st_size - 16) % 64 == 0 else []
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
                raise RuntimeError(f"Wine launcher exited before Main Menu ready; log: {run_root / 'launcher.log'}")
            time.sleep(0.1)
        else:
            raise RuntimeError("Main Menu did not become ready within 75s")

        # Drive Main Menu -> New Game -> Region Entry -> Enter Celtic Region 1 via XTest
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
            time.sleep(0.15)
            xt.XTestFakeButtonEvent(display, 1, 1, 0)
            x11.XFlush(display)
            time.sleep(0.12)
            xt.XTestFakeButtonEvent(display, 1, 0, 0)
            x11.XFlush(display)
            time.sleep(0.15)

        def press_key(keysym: int):
            code = x11.XKeysymToKeycode(display, keysym)
            xt.XTestFakeKeyEvent(display, code, 1, 0)
            x11.XFlush(display)
            time.sleep(0.08)
            xt.XTestFakeKeyEvent(display, code, 0, 0)
            x11.XFlush(display)
            time.sleep(0.15)

        cfg_main = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
        cfg_main.read(game_dir / "Interface/MainScreen/screen (MainMenu).cfg")
        rect = list(map(int, cfg_main["TEXTBUTTON_1"]["Rect2"].split(",")))
        click_xy((rect[0] + rect[2]) // 2, (rect[1] + rect[3]) // 2)

        # Wait for Region Entry ready
        def entry_rows():
            if not events_bin.exists():
                return []
            return [r for r in observer_dec.decode(events_bin.read_bytes()) if r["event"] in (9, 10) and r["menu_id"] == 18]

        deadline = time.monotonic() + 20.0
        while time.monotonic() < deadline:
            er = entry_rows()
            if any(
                r["initialized"] == 1 and not r["fade_active"] and not r["next_screen"] and not r["returning"] and r["result"] == 4
                for r in er
            ):
                break
            time.sleep(0.05)
        else:
            raise RuntimeError("Region Entry screen did not become ready")

        cfg_entry = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
        cfg_entry.read(game_dir / "Interface/RegionEntry/screen (Region Entry).cfg")
        # Select Apprentice (RADIOBUTTON_2 = difficulty 1) to match native opts.difficulty = 1
        r_diff = list(map(int, cfg_entry["RADIOBUTTON_2"]["Rect2"].split(",")))
        click_xy((r_diff[0] + r_diff[2]) // 2, (r_diff[1] + r_diff[3]) // 2)
        # Click Enter (TEXTBUTTON_1)
        r_enter = list(map(int, cfg_entry["TEXTBUTTON_1"]["Rect2"].split(",")))
        click_xy((r_enter[0] + r_enter[2]) // 2, (r_enter[1] + r_enter[3]) // 2)

        # Wait for Celtic Region 1 gameplay ticks to begin and advance ~40 ticks (2 seconds at 20 Hz)
        deadline = time.monotonic() + 45.0
        while time.monotonic() < deadline:
            if oracle_bin.exists() and oracle_bin.stat().st_size >= 48:
                decoded_now = decode_oracle_bin(oracle_bin.read_bytes(), effect_names, sound_names)
                if len(decoded_now["worldTicks"]) >= 15:
                    break
            if launcher.poll() is not None:
                raise RuntimeError("Wine launcher exited while loading Celtic Region 1")
            time.sleep(0.15)
        else:
            raise RuntimeError("Chaos.exe did not reach 15 World::Update ticks in Celtic Region 1")

        # Dismiss opening dialogue if shown (Space / Enter / Click) and advance briefly
        press_key(0x0020)  # Space
        time.sleep(1.5)
        press_key(0x0020)
        time.sleep(1.5)

        from PIL import ImageGrab
        sc_dir = goldens_dir / "celtic1_opening"
        sc_dir.mkdir(parents=True, exist_ok=True)
        wine_png = sc_dir / "wine.png"
        ImageGrab.grab(xdisplay=env["DISPLAY"]).save(wine_png)

        # Snapshot oracle trace for celtic1_opening
        decoded = decode_oracle_bin(oracle_bin.read_bytes(), effect_names, sound_names)
        last_wt = decoded["worldTicks"][-1] if decoded["worldTicks"] else {}
        trace_out = {
            "scenario": "celtic1_opening",
            "realm": "Celtic",
            "regionId": 1,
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
        captured_scenarios["celtic1_opening"] = {
            "dir": str(sc_dir),
            "tick": trace_out["tick"],
            "effects": len(decoded["effects"]),
            "sounds": len(decoded["sounds"]),
            "installedMask": (decoded["init"] or {}).get("installedMask", 0),
        }
        print(
            f"[WINE_CAPTURE] celtic1_opening tick={trace_out['tick']} "
            f"hooksMask=0x{captured_scenarios['celtic1_opening']['installedMask']:x} "
            f"effects={len(decoded['effects'])} sounds={len(decoded['sounds'])} "
            f"saved={sc_dir}",
            flush=True,
        )
    except Exception:
        for log_name in ("launcher.log", "xvfb.log"):
            lp = run_root / log_name
            if lp.exists():
                lines = lp.read_text(errors="replace").splitlines()[-40:]
                if lines:
                    print(f"--- {log_name} tail ---", file=sys.stderr)
                    print("\n".join(lines), file=sys.stderr)
        print(
            f"oracle.bin={oracle_bin.stat().st_size if oracle_bin.exists() else 'missing'} "
            f"events.bin={events_bin.stat().st_size if events_bin.exists() else 'missing'}",
            file=sys.stderr,
            flush=True,
        )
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
            sys.path.insert(0, str(REPO / "tools"))
            from experiment_environment import release as release_env

            release_env(experiment / "game")
        except Exception:
            pass
        shutil.rmtree(experiment, ignore_errors=True)
        if staged_source_cleanup is not None:
            shutil.rmtree(staged_source_cleanup, ignore_errors=True)
        verify_originals()

    return {"captured": captured_scenarios, "goldensDir": str(goldens_dir)}


def run_diff(args) -> dict:
    nocd_dir = resolve_media_dir(args.nocd_dir, "game-nocd")
    clean_dir = resolve_media_dir(args.clean_dir, "game-clean")
    goldens_dir = args.goldens.resolve()
    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    effect_names = read_pe32_effect_names(nocd_dir / "Chaos.exe")
    sound_names, sound_groups = parse_sounds_ini(clean_dir)

    # Discover golden scenarios
    golden_scenarios = sorted(
        p.name for p in goldens_dir.iterdir() if p.is_dir() and (p / "wine_trace.json").exists()
    ) if goldens_dir.is_dir() else []

    if args.scenarios and args.scenarios.lower() != "all":
        req = {s.strip().lower() for s in args.scenarios.split(",") if s.strip()}
        golden_scenarios = [s for s in golden_scenarios if s.lower() in req]

    auditor_bin = Path(args.auditor).resolve()
    if not auditor_bin.is_file():
        raise FileNotFoundError(f"Auditor binary not found: {auditor_bin}")

    native_out = out_dir / "native-capture"
    sc_arg = ",".join(golden_scenarios) if golden_scenarios else (args.scenarios or "all")
    env = dict(os.environ)
    for k in ("DBUS_SESSION_BUS_ADDRESS", "SESSION_MANAGER", "XDG_CURRENT_DESKTOP", "KDE_FULL_SESSION"):
        env.pop(k, None)
    env.update(
        QT_QPA_PLATFORM="xcb",
        QT_QPA_PLATFORMTHEME="",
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
            f"[ORACLE_DIFF] {name}: effects(match={eff_diff['matchedCount']} wineOnly={len(eff_diff['wineOnly'])} "
            f"nativeOnly={len(eff_diff['nativeOnly'])}) sounds(match={snd_diff['matchedCount']} "
            f"wineOnly={len(snd_diff['wineOnly'])} nativeOnly={len(snd_diff['nativeOnly'])}) "
            f"vis={vis}",
            flush=True,
        )

    sheet_path = out_dir / "oracle_comparison_sheet.png"
    render_comparison_sheet(rows, sheet_path)
    report = {
        "goldensDir": str(goldens_dir),
        "nativeDir": str(native_out),
        "comparisonSheet": str(sheet_path),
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
        sp.add_argument("--wine-seconds", type=int, default=95)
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
