#!/usr/bin/env python3
"""Live-Wine Chaos.exe vs Native Quick Battle Differential Parity Suite.

Exercises multi-wizard skirmishes (2-4 wizards), Places of Power, Mana Sprites,
Artefacts, Game Time, Lives, Health/Mana/ControlLimit + Handicap scaling,
Multiplayer.cfg stitched maps, and SP1 (v1.1) balance against live Wine Chaos.exe
instrumented with MnmOracle.dll v4.

Usage:
  python3 -B tools/verify-pe32-quickbattle-diff.py probe --scenario qb_4wiz_default
  python3 -B tools/verify-pe32-quickbattle-diff.py run --scenarios all --out working/pe32-qb-diff
"""
from __future__ import annotations

import argparse
import configparser
import ctypes as c
import hashlib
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
import time
from typing import Any

REPO = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / "tools"))
import pe32_oracle_v4 as v4  # noqa: E402


# ---------------------------------------------------------------------------
# Exact Chaos.exe packed container codec (mode 0) + SP1 balance patching
# ---------------------------------------------------------------------------
class _R250Packer:
    def __init__(self, seed: int) -> None:
        self.state = [0] * 250
        self.left = 0
        self.right = 103
        s = seed & 0xFFFFFFFF
        for i in range(249, -1, -1):
            prod = s * 0x41C64E6D
            old = prod & 0xFFFFFFFF
            s = (old + 0x3039) & 0xFFFFFFFF
            high = (((prod >> 32) << 16) + 0xFFFF + (1 if s < old else 0)) & 0xFFFFFFFF
            self.state[i] = ((s >> 16) | (high & 0xFFFF0000)) & 0xFFFFFFFF
        bit = 0x80000000
        keep = 0xFFFFFFFF
        for i in range(3, 224, 7):
            self.state[i] = (self.state[i] & keep) | bit
            bit >>= 1
            keep >>= 1

    def next(self) -> int:
        val = (self.state[self.left] ^ self.state[self.right]) & 0xFFFFFFFF
        self.state[self.left] = val
        self.left = (self.left + 1) % 250
        self.right = (self.right + 1) % 250
        return val


def _packed_checksum(buf: bytes) -> int:
    val = 0
    for idx, off in enumerate(range(0, len(buf) - (len(buf) % 4), 4)):
        w = struct.unpack_from("<I", buf, off)[0]
        if idx & 1:
            val = (val + w) & 0xFFFFFFFF
        else:
            val = (val ^ w) & 0xFFFFFFFF
    return val


def decode_packed_cfg(raw: bytes) -> bytes:
    """Decode a Chaos.exe packed container (mode 0/1/2) into plain text bytes."""
    if len(raw) < 20:
        return raw
    clear = bytearray(raw)
    seed = struct.unpack_from("<I", clear, 0)[0]
    rng = _R250Packer(seed)
    p = 4
    while p + 4 <= len(clear):
        w = struct.unpack_from("<I", clear, p)[0] ^ rng.next()
        struct.pack_into("<I", clear, p, w)
        p += 4
    while p < len(clear):
        clear[p] ^= rng.next() & 0xFF
        p += 1
    size, pck_cs, dec_cs, mode = struct.unpack_from("<4I", clear, 4)
    payload = bytes(clear[20:])
    if _packed_checksum(payload) != pck_cs:
        return raw
    if mode == 0:
        out = payload[:size]
    elif mode == 1:
        out_ba = bytearray()
        i = 0
        while len(out_ba) < size and i < len(payload):
            ctrl = payload[i]
            i += 1
            if ctrl == 0:
                continue
            if ctrl < 128:
                out_ba.extend(bytes([payload[i]]) * ctrl)
                i += 1
            else:
                cnt = 256 - ctrl
                out_ba.extend(payload[i : i + cnt])
                i += cnt
        out = bytes(out_ba)
    elif mode == 2:
        out_ba = bytearray()
        ring = bytearray(4096)
        wr = 1
        byte_i = 0
        bit_i = 0

        def get_bits(n: int) -> int:
            nonlocal byte_i, bit_i
            v = 0
            for _ in range(n):
                v = (v << 1) | ((payload[byte_i] >> (7 - bit_i)) & 1)
                bit_i += 1
                if bit_i == 8:
                    bit_i = 0
                    byte_i += 1
            return v

        while len(out_ba) < size:
            if get_bits(1):
                b = get_bits(8)
                out_ba.append(b)
                ring[wr] = b
                wr = (wr + 1) & 4095
            else:
                rd = get_bits(12)
                if rd == 0:
                    break
                cnt = get_bits(4) + 2
                for k in range(cnt):
                    b = ring[(rd + k) & 4095]
                    out_ba.append(b)
                    ring[wr] = b
                    wr = (wr + 1) & 4095
        out = bytes(out_ba)
    else:
        raise ValueError(f"Unsupported packed container mode {mode}")
    assert len(out) == size and _packed_checksum(out) == dec_cs
    return out


def encode_packed_cfg(plain: bytes, seed: int = 0x13572468) -> bytes:
    """Encode plain CFG bytes into a valid Chaos.exe mode-0 packed container."""
    cs = _packed_checksum(plain)
    hdr = struct.pack("<5I", seed & 0xFFFFFFFF, len(plain), cs, cs, 0)
    buf = bytearray(hdr + plain)
    rng = _R250Packer(seed)
    p = 4
    while p + 4 <= len(buf):
        w = struct.unpack_from("<I", buf, p)[0] ^ rng.next()
        struct.pack_into("<I", buf, p, w)
        p += 4
    while p < len(buf):
        buf[p] ^= rng.next() & 0xFF
        p += 1
    return bytes(buf)


def _patch_ini_keys(text: str, patches: list[tuple[str, str, str]]) -> str:
    """Apply (section_lower, key_lower, new_value) updates preserving INI structure."""
    patch_map: dict[tuple[str, str], str] = {(s.lower(), k.lower()): v for s, k, v in patches}
    out_lines: list[str] = []
    cur_sec = ""
    sec_re = re.compile(r"^\s*\[([^\]]+)\]")
    kv_re = re.compile(r"^(\s*)([A-Za-z0-9_]+)(\s*=\s*)([^;\r\n]*)(.*)$")
    for line in text.splitlines(keepends=True):
        ms = sec_re.match(line)
        if ms:
            cur_sec = ms.group(1).strip().lower()
            out_lines.append(line)
            continue
        mk = kv_re.match(line)
        if mk and (cur_sec, mk.group(2).lower()) in patch_map:
            new_val = patch_map[(cur_sec, mk.group(2).lower())]
            eol = "\r\n" if line.endswith("\r\n") else ("\n" if line.endswith("\n") else "")
            trailing = mk.group(5).rstrip("\r\n")
            out_lines.append(f"{mk.group(1)}{mk.group(2)}{mk.group(3)}{new_val}{trailing}{eol}")
        else:
            out_lines.append(line)
    return "".join(out_lines)


# Exact UK SP1 (v1.1) deltas mirroring assets/sp1_balance.cpp
SP1_CREATURE_PATCHES = [
    ("creature_3", "health", "75"),
    ("creature_3", "lordexperiencelevel", "176.5"),
    ("creature_3", "kingexperiencelevel", "441.25"),
    ("creature_12", "health", "120"),
    ("creature_12", "lordexperiencelevel", "400"),
    ("creature_12", "kingexperiencelevel", "1000"),
    ("creature_22", "health", "170"),
]

SP1_SPELL_PATCHES = [
    ("spell_0", "manacost", "39"),
    ("spell_1", "manacost", "6"),
    ("spell_2", "manacost", "40"),
    ("spell_4", "manacost", "112"),
    ("spell_5", "manacost", "55"),
    ("spell_6", "manacost", "24"),
    ("spell_8", "manacost", "30"),
    ("spell_9", "manacost", "75"),
    ("spell_10", "manacost", "13"),
    ("spell_12", "manacost", "89"),
    ("spell_13", "manacost", "34"),
    ("spell_14", "manacost", "16"),
    ("spell_15", "manacost", "10"),
    ("spell_15", "ai_adjustment", "0.9"),
    ("spell_17", "manacost", "50"),
    ("spell_18", "manacost", "186"),
    ("spell_19", "manacost", "14"),
    ("spell_20", "manacost", "197"),
    ("spell_23", "manacost", "194"),
    ("spell_34", "duration", "220"),
    ("spell_35", "duration", "2000"),
    ("spell_38", "manacost", "27"),
    ("spell_43", "manacost", "10"),
    ("spell_50", "duration", "150"),
    ("spell_55", "manacost", "45"),
    ("spell_62", "manacost", "55"),
    ("spell_65", "manacost", "25"),
    ("spell_65", "ai_adjustment", "1.2"),
    ("spell_69", "manacost", "45"),
    ("spell_69", "damage", "10"),
    ("spell_69", "ai_adjustment", "1.2"),
    ("spell_70", "manacost", "65"),
    ("spell_70", "damage", "20"),
    ("spell_70", "ai_adjustment", "1.2"),
    ("spell_71", "manacost", "7"),
    ("spell_72", "manacost", "35"),
    ("spell_74", "duration", "1000"),
    ("spell_75", "manacost", "40"),
    ("spell_77", "duration", "800"),
    ("spell_78", "manacost", "30"),
    ("spell_80", "manacost", "15"),
    ("spell_82", "manacost", "20"),
    ("spell_82", "duration", "550"),
    ("spell_83", "manacost", "30"),
    ("spell_84", "manacost", "25"),
    ("spell_85", "manacost", "50"),
    ("spell_85", "duration", "500"),
    ("spell_91", "manacost", "50"),
    ("spell_91", "spellstrength", "10"),
    ("spell_91", "duration", "7"),
    ("spell_91", "ai_adjustment", "1.2"),
    ("spell_92", "manacost", "40"),
    ("spell_92", "spellstrength", "10"),
    ("spell_92", "duration", "7"),
    ("spell_99", "range", "12"),
    ("spell_101", "range", "12"),
    ("spell_102", "range", "12"),
]


def apply_sp1_balance_to_game_dir(game_dir: Path) -> None:
    enc_dir = game_dir / "CFG/Encrypted"
    for fname, patches in (("creature.cfg", SP1_CREATURE_PATCHES), ("spells.cfg", SP1_SPELL_PATCHES)):
        p = v4._find_case_insensitive(enc_dir, fname)
        if p is None:
            raise FileNotFoundError(f"Missing {enc_dir / fname}")
        plain = decode_packed_cfg(p.read_bytes()).decode("latin1")
        patched = _patch_ini_keys(plain, patches).encode("latin1")
        p.write_bytes(encode_packed_cfg(patched))


# ---------------------------------------------------------------------------
# Live Wine Chaos.exe Quick Battle runner (MnmOracle.dll v4)
# ---------------------------------------------------------------------------
def run_wine_quick_battle(
    *,
    name: str,
    region_index: int = 1,
    wizard_count: int = 4,
    mana: int = 120,
    health: int = 400,
    magic_items: int = 0,
    selection_time: int = 200,
    law_talisman: int = 3,
    neutral_talisman: int = 3,
    chaos_talisman: int = 3,
    game_time: int = 45,
    lives: int = 1,
    places_of_power: int = 4,
    mana_sprites: int = 5,
    artefacts: int = 5,
    control_limit: int = 20,
    handicaps: tuple[int, int, int, int] = (0, 0, 0, 0),
    sp1_balance: bool = False,
    prng_seed: int = 18,
    log_prng: bool = False,
    command_script: str | None = None,
    mana_sprite_regen_rate: int | None = None,
    stop_tick: int = 25,
    timeout_s: int = 75,
) -> dict[str, Any]:
    """Launch Chaos.exe Quick Battle under Wine + MnmOracle.dll v4 and return decoded trace."""
    oracle_mod = v4.load_tool_module("run_oracle_mod", "tools/run-differential-oracle.py")
    builder_mod = v4.load_tool_module("build_oracle_mod", "tools/build-differential-oracle.py")
    prep_menu = v4.load_tool_module("prep_menu_v4", "tools/prepare-menu-observer.py")
    prep_shadow = v4.load_tool_module("prep_shadow_v4", "tools/prepare-shadow-experiment.py")
    observer_dec = v4.load_tool_module("obs_dec_v4", "tools/test-menu-observer.py")

    nocd_path = v4.resolve_media_dir(None, "game-nocd")
    oracle_dll = Path(builder_mod.build())
    oracle_dll_sha = hashlib.sha256(oracle_dll.read_bytes()).hexdigest()
    with v4._PREP_LOCK:
        cached = v4._STAGED_SOURCE_CACHE.get(nocd_path)
        if cached is None or not cached[0].is_dir():
            cached = oracle_mod.ensure_staged_source_game(nocd_path)
            v4._STAGED_SOURCE_CACHE[nocd_path] = cached
        staged_source = cached[0]
        experiment = prep_menu.prepare(campaign_observe=True, source_game=str(staged_source))

    base_wineprefix = v4.find_main_repo() / "working/wineprefix"
    if not base_wineprefix.is_dir():
        base_wineprefix = None
    game_dir = experiment / "game"

    # Inject MnmOracle.dll v4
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

    # Write exact QuickBattleSetup.cfg [DEFAULTS-SINGLE]
    qb_cfg = (
        "[DEFAULTS-SINGLE]\r\n"
        f"mana={int(mana)}\r\n"
        f"health={int(health)}\r\n"
        f"magicItems={int(magic_items)}\r\n"
        f"selectionTime={int(selection_time)}\r\n"
        f"lawTalisman={int(law_talisman)}\r\n"
        f"neutralTalisman={int(neutral_talisman)}\r\n"
        f"chaosTalisman={int(chaos_talisman)}\r\n"
        f"gameTime={int(game_time)}\r\n"
        f"lives={int(lives)}\r\n"
        f"placesOfPower={int(places_of_power)}\r\n"
        f"manaSprites={int(mana_sprites)}\r\n"
        f"Artefacts={int(artefacts)}\r\n"
        f"ControlLimit={int(control_limit)}\r\n"
        f"regionIndex={int(region_index)}\r\n"
        "\r\n[DEFAULTS-MULTIPLAYER]\r\n"
        f"mana={int(mana)}\r\n"
        f"health={int(health)}\r\n"
        f"magicItems={int(magic_items)}\r\n"
        f"selectionTime={int(selection_time)}\r\n"
        f"lawTalisman={int(law_talisman)}\r\n"
        f"neutralTalisman={int(neutral_talisman)}\r\n"
        f"chaosTalisman={int(chaos_talisman)}\r\n"
        f"gameTime={int(game_time)}\r\n"
        f"lives={int(lives)}\r\n"
        f"placesOfPower={int(places_of_power)}\r\n"
        f"manaSprites={int(mana_sprites)}\r\n"
        f"Artefacts={int(artefacts)}\r\n"
        f"ControlLimit={int(control_limit)}\r\n"
        f"regionIndex={int(region_index)}\r\n"
    )
    (game_dir / "CFG/QuickBattleSetup.cfg").write_text(qb_cfg, encoding="latin1")
    if sp1_balance:
        apply_sp1_balance_to_game_dir(game_dir)
    (game_dir / "Save").mkdir(parents=True, exist_ok=True)

    tests_root = REPO / "working/tests"
    tests_root.mkdir(parents=True, exist_ok=True)
    run_root = Path(tempfile.mkdtemp(prefix=f"wine-qb-{name}-", dir=tests_root))
    prefix = run_root / "wineprefix"
    if base_wineprefix is not None:
        subprocess.run(["cp", "-a", "--reflink=auto", str(base_wineprefix), str(prefix)], check=True)

    oracle_bin = experiment / "oracle.bin"
    events_bin = experiment / "events.bin"
    cmd_file = experiment / "oracle_commands.txt"
    if command_script is not None:
        cmd_file.write_text(command_script, encoding="ascii")

    server = launcher = display = None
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
                time.sleep(0.05)
            else:
                raise RuntimeError("Xvfb display timed out")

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
            MNM_ORACLE_INIT_DUMP="1",
            MNM_ORACLE_INIT_DUMP_TICK="1",
            MNM_ORACLE_PRNG_SEED=str(int(prng_seed)),
            MNM_ORACLE_STOP_TICK=str(int(stop_tick)),
        )
        if log_prng:
            env["MNM_ORACLE_LOG_PRNG"] = "1"
        if command_script is not None:
            env["MNM_ORACLE_CMD_SCRIPT"] = "Z:" + str(cmd_file).replace("/", "\\")
        if mana_sprite_regen_rate is not None and mana_sprite_regen_rate > 0:
            env["MNM_ORACLE_MANASPRITE_REGEN_RATE"] = str(int(mana_sprite_regen_rate))

        with (run_root / "launcher.log").open("w") as llog:
            launcher = subprocess.Popen(
                [
                    str(REPO / "tools/run-menu-observer.py"),
                    str(experiment),
                    "--seconds",
                    str(timeout_s),
                    "--prefix",
                    str(prefix),
                ],
                env=env,
                stdout=llog,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )

        def wait_menu(menu_id: int, wait_s: float = 45.0) -> None:
            dl = time.monotonic() + wait_s
            last_rows: list[dict[str, Any]] = []
            while time.monotonic() < dl:
                rows = (
                    observer_dec.decode(events_bin.read_bytes())
                    if events_bin.exists() and (events_bin.stat().st_size - 16) % 64 == 0
                    else []
                )
                last_rows = rows
                if any(
                    r["event"] in (1, 4, 9, 10)
                    and r["menu_id"] == menu_id
                    and r["initialized"] == 1
                    and not r["next_screen"]
                    and not r["returning"]
                    and not r["fade_active"]
                    for r in rows[-12:]
                ):
                    time.sleep(0.25)
                    return
                if launcher.poll() is not None:
                    raise RuntimeError(f"[{name}] launcher exited waiting for menu {menu_id}")
                time.sleep(0.06)
            tail = [(r["event"], r["menu_id"], r["initialized"], r["next_screen"], r["returning"], r["fade_active"], r["result"]) for r in last_rows[-12:]]
            raise RuntimeError(f"[{name}] timed out waiting for menu {menu_id}; tail={tail}")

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
            raise RuntimeError("Failed to open Xvfb display")

        def click_xy(px: int, py: int) -> None:
            xt.XTestFakeMotionEvent(display, -1, px, py, 0)
            x11.XFlush(display)
            time.sleep(0.09)
            xt.XTestFakeButtonEvent(display, 1, 1, 0)
            x11.XFlush(display)
            time.sleep(0.07)
            xt.XTestFakeButtonEvent(display, 1, 0, 0)
            x11.XFlush(display)
            time.sleep(0.10)

        def press_key(keysym: int) -> None:
            kc = x11.XKeysymToKeycode(display, keysym)
            if kc:
                xt.XTestFakeKeyEvent(display, kc, 1, 0)
                x11.XFlush(display)
                time.sleep(0.05)
                xt.XTestFakeKeyEvent(display, kc, 0, 0)
                x11.XFlush(display)
                time.sleep(0.05)

        def rect_center(cfg: configparser.ConfigParser, sec: str) -> tuple[int, int]:
            r = list(map(int, cfg[sec]["Rect2"].split(",")))
            return (r[0] + r[2]) // 2, (r[1] + r[3]) // 2

        # 1. MainMenu (3) -> Quick Battle (TEXTBUTTON_3)
        wait_menu(3, 75.0)
        cfg_main = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
        cfg_main.read(game_dir / "Interface/MainScreen/screen (MainMenu).cfg")
        click_xy(*rect_center(cfg_main, "TEXTBUTTON_3"))

        # 2. QuickBattleMainMenu (22) -> Create Single Player Game (TEXTBUTTON_3 -> 0x658970)
        wait_menu(22, 20.0)
        cfg_qbm = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
        cfg_qbm.read(game_dir / "Interface/QuickBattleMainMenu/Screen (Quick Battle Main Menu).cfg")
        click_xy(*rect_center(cfg_qbm, "TEXTBUTTON_3"))

        # Wait for Menu 22 to finish transitioning out to SinglePlayerBattle (0x658970),
        # then let SinglePlayerBattle finish its fade-in (MenuObserver hooks menus 3/18/22).
        dl_sp = time.monotonic() + 20.0
        while time.monotonic() < dl_sp:
            rows = (
                observer_dec.decode(events_bin.read_bytes())
                if events_bin.exists() and (events_bin.stat().st_size - 16) % 64 == 0
                else []
            )
            if any(
                r["event"] == 4 and r["menu_id"] == 22 and r["initialized"] == 0 and r["next_screen"] == 0x658970
                for r in rows
            ):
                break
            time.sleep(0.05)
        time.sleep(1.35)

        # 3. SinglePlayerBattle (0x658970): boot excess AI wizards, apply handicaps, click Start
        cfg_sp = configparser.ConfigParser(inline_comment_prefixes=(";",), interpolation=None)
        cfg_sp.read(game_dir / "Interface/SinglePlayerBattle/screen (Single Player Battle).cfg")
        if wizard_count <= 3:
            click_xy(*rect_center(cfg_sp, "STANDARDBUTTON_4"))
        if wizard_count <= 2:
            click_xy(*rect_center(cfg_sp, "STANDARDBUTTON_3"))
        for p_idx, h_pct in enumerate(handicaps):
            if h_pct <= 0 or p_idx >= wizard_count:
                continue
            r = list(map(int, cfg_sp[f"SLIDERBAR_{14 + p_idx}"]["Rect2"].split(",")))
            frac = max(0.0, min(1.0, float(h_pct) / 50.0))
            sx = int(round(r[0] + 6 + frac * max(1, (r[2] - r[0] - 12))))
            sy = (r[1] + r[3]) // 2
            click_xy(sx, sy)
        click_xy(*rect_center(cfg_sp, "TEXTBUTTON_2"))

        # 4. If magicItems > 0, SpellBox opens before battle; press Escape after fade-in
        #    and retry periodically until MNMORCL1 initDump appears (handles slow software GL).
        last_esc = 0.0
        if magic_items > 0:
            time.sleep(2.5)
            press_key(0xFF1B)  # XK_Escape
            last_esc = time.monotonic()
            time.sleep(0.4)

        # 5. Wait for MNMORCL1 initDump + target stop_tick
        target_wait = max(1, stop_tick - 1) if stop_tick > 1 else 1
        deadline = time.monotonic() + max(30.0, timeout_s)
        decoded = None
        scan_offset = 16
        max_t = 0
        have_init_hdr = False
        esc_retries = 0
        while time.monotonic() < deadline:
            if magic_items > 0 and not have_init_hdr and esc_retries < 8 and (time.monotonic() - last_esc) >= 2.5:
                press_key(0xFF1B)  # XK_Escape
                last_esc = time.monotonic()
                esc_retries += 1
            if oracle_bin.exists():
                fsize = oracle_bin.stat().st_size
                aligned_end = 16 + ((max(0, fsize - 16)) // 32) * 32
                if aligned_end > scan_offset:
                    with oracle_bin.open("rb") as fh:
                        fh.seek(scan_offset)
                        chunk = fh.read(aligned_end - scan_offset)
                    for off in range(0, len(chunk), 32):
                        r_kind, r_tick, *_ = struct.unpack_from("<8I", chunk, off)
                        if r_kind in (v4.REC_SIM_WORLD, v4.REC_SIM_WIZARD, v4.REC_SIM_CREATURE) and r_tick > max_t:
                            max_t = r_tick
                        elif r_kind == v4.REC_INIT_HEADER:
                            have_init_hdr = True
                    scan_offset = aligned_end
                if have_init_hdr and max_t >= target_wait:
                    time.sleep(0.25)
                    decoded = v4.decode_oracle_v4_bin(oracle_bin.read_bytes())
                    break
            if launcher.poll() is not None:
                if oracle_bin.exists() and oracle_bin.stat().st_size >= 48:
                    decoded = v4.decode_oracle_v4_bin(oracle_bin.read_bytes())
                break
            time.sleep(0.08)
        if decoded is None and oracle_bin.exists() and oracle_bin.stat().st_size >= 48:
            decoded = v4.decode_oracle_v4_bin(oracle_bin.read_bytes())
        if decoded is None or not have_init_hdr:
            raise RuntimeError(f"[{name}] No MNMORCL1 initDump produced by Chaos.exe Quick Battle (max_t={max_t})")
        decoded["oracleDllSha256"] = oracle_dll_sha
        return decoded
    except Exception:
        for log_name in ("launcher.log", "xvfb.log"):
            lp = run_root / log_name
            if lp.exists():
                tail = lp.read_text(errors="replace").splitlines()[-20:]
                if tail:
                    print(f"--- [{name}] {log_name} ---", file=sys.stderr)
                    print("\n".join(tail), file=sys.stderr)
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
            with v4._PREP_LOCK:
                sys.path.insert(0, str(v4.find_main_repo() / "tools"))
                from experiment_environment import release as release_env
                release_env(experiment / "game")
        except Exception:
            pass
        shutil.rmtree(experiment, ignore_errors=True)


def summarize_wine_qb(trace: dict[str, Any]) -> dict[str, Any]:
    idump = trace.get("initDump") or {}
    hdr = idump.get("header") or {}
    wos = idump.get("worldObjects") or []
    crs = idump.get("creatures") or []
    snaps = trace.get("simSnapshots") or []
    by_obj: dict[int, int] = {}
    for wo in wos:
        oid = int(wo.get("objectId", -1))
        by_obj[oid] = by_obj.get(oid, 0) + 1
    wizards = [
        {
            "slot": cr.get("slot"),
            "owner": cr.get("owner"),
            "species": cr.get("species"),
            "hp": cr.get("hp"),
            "maxHealth": cr.get("maxHealth"),
            "maxHealthOverride": cr.get("maxHealthOverride"),
            "manaFp8": cr.get("manaFp8"),
            "maxMana": cr.get("maxMana"),
            "onPoP": cr.get("onPoP"),
            "cell": cr.get("cell"),
        }
        for cr in crs
        if cr.get("species") in (0, 24, 25, 26)
    ]
    last_snap = snaps[-1] if snaps else {}
    return {
        "mapDims": hdr.get("mapDims"),
        "maxPoP": hdr.get("maxPoP"),
        "maxManaSprites": hdr.get("maxManaSprites"),
        "manaSpriteRegenRate": hdr.get("manaSpriteRegenRate"),
        "activeCreaturesTick1": hdr.get("activeCreatures"),
        "activeWorldObjectsTick1": hdr.get("activeWorldObjects"),
        "popCount": by_obj.get(61, 0),
        "manaSpritesCount": by_obj.get(19, 0),
        "artefactCount": sum(v for k, v in by_obj.items() if k not in (19, 61)),
        "artefactObjectIds": {str(k): v for k, v in sorted(by_obj.items()) if k not in (19, 61)},
        "wizardCount": len(wizards),
        "wizards": wizards,
        "tickCount": len(snaps),
        "lastTick": last_snap.get("tick"),
        "lastTickCreatureCount": len(last_snap.get("creatures", [])),
        "spell71ManaCost": next((s.get("manaCost") for s in (idump.get("spellDefs") or []) if s.get("spellId") == 71), None),
        "creature3Health": next((d.get("health") for d in (idump.get("creatureDefs") or []) if d.get("species") == 3), None),
        "worldObjectDeltas": len(trace.get("worldObjectDeltas") or []),
    }


SCENARIOS: dict[str, dict[str, Any]] = {
    "qb_2wiz_celtic_forest": {
        "region": 1, "wizards": 2, "mana": 120, "health": 400, "pops": 4,
        "manaSprites": 5, "artefacts": 5, "controlLimit": 20, "magicItems": 0,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 20,
    },
    "qb_4wiz_celtic_plains_large": {
        "region": 5, "wizards": 4, "mana": 160, "health": 500, "pops": 6,
        "manaSprites": 10, "artefacts": 15, "controlLimit": 25, "magicItems": 0,
        "lives": 1, "gameTime": 30, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 20,
    },
    "qb_3wiz_greek_handicap": {
        "region": 13, "wizards": 3, "mana": 160, "health": 400, "pops": 4,
        "manaSprites": 6, "artefacts": 10, "controlLimit": 20, "magicItems": 0,
        "lives": 1, "gameTime": 45, "handicaps": (25, 0, 50, 0), "sp1": False, "stopTick": 20,
    },
    "qb_2wiz_medieval_sp1": {
        "region": 36, "wizards": 2, "mana": 60, "health": 300, "pops": 3,
        "manaSprites": 6, "artefacts": 10, "controlLimit": 15, "magicItems": 15,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": True, "stopTick": 20,
    },
    "qb_4wiz_pop_zero": {
        "region": 4, "wizards": 4, "mana": 100, "health": 400, "pops": 0,
        "manaSprites": 0, "artefacts": 0, "controlLimit": 20, "magicItems": 0,
        "lives": 1, "gameTime": 0, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 20,
    },
    "qb_3wiz_heavy_sprites_artefacts": {
        "region": 6, "wizards": 3, "mana": 140, "health": 600, "pops": 5,
        "manaSprites": 15, "artefacts": 20, "controlLimit": 20, "magicItems": 0,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 20,
    },
    "qb_2wiz_lives3_gametime5": {
        "region": 4, "wizards": 2, "mana": 120, "health": 100, "pops": 2,
        "manaSprites": 4, "artefacts": 5, "controlLimit": 15, "magicItems": 0,
        "lives": 3, "gameTime": 5, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 20,
    },
    # 120-tick multi-wizard AI simulation parity scenarios (casts, summons, PoP regen, SP1, zero-items)
    "qb_2wiz_celtic_ai15": {
        "region": 1, "wizards": 2, "mana": 120, "health": 400, "pops": 4,
        "manaSprites": 5, "artefacts": 5, "controlLimit": 20, "magicItems": 15,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 120,
    },
    "qb_4wiz_celtic_ai15": {
        "region": 5, "wizards": 4, "mana": 160, "health": 500, "pops": 6,
        "manaSprites": 10, "artefacts": 15, "controlLimit": 25, "magicItems": 15,
        "lives": 1, "gameTime": 30, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 120,
    },
    "qb_2wiz_medieval_sp1_120": {
        "region": 36, "wizards": 2, "mana": 60, "health": 300, "pops": 3,
        "manaSprites": 6, "artefacts": 10, "controlLimit": 15, "magicItems": 15,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": True, "stopTick": 120,
    },
    "qb_2wiz_celtic_zero_items": {
        "region": 1, "wizards": 2, "mana": 120, "health": 400, "pops": 4,
        "manaSprites": 5, "artefacts": 5, "controlLimit": 20, "magicItems": 0,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 120,
    },
    # Long-run (180-240 tick) multi-wizard Quick Battle differential scenarios
    "qb_4wiz_celtic_long240": {
        "region": 1, "wizards": 4, "mana": 160, "health": 400, "pops": 4,
        "manaSprites": 8, "artefacts": 12, "controlLimit": 20, "magicItems": 15,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 240,
    },
    "qb_3wiz_greek_handicap_long200": {
        "region": 13, "wizards": 3, "mana": 160, "health": 400, "pops": 4,
        "manaSprites": 6, "artefacts": 10, "controlLimit": 20, "magicItems": 15,
        "lives": 2, "gameTime": 45, "handicaps": (25, 0, 50, 0), "sp1": False, "stopTick": 200,
    },
    "qb_4wiz_medieval_sp1_long200": {
        "region": 36, "wizards": 4, "mana": 140, "health": 350, "pops": 4,
        "manaSprites": 8, "artefacts": 12, "controlLimit": 18, "magicItems": 15,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": True, "stopTick": 200,
    },
    "qb_3wiz_pop_zero_long180": {
        "region": 4, "wizards": 3, "mana": 120, "health": 300, "pops": 0,
        "manaSprites": 10, "artefacts": 10, "controlLimit": 15, "magicItems": 15,
        "lives": 1, "gameTime": 30, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 180,
    },
    "qb_2wiz_lives3_skirmish200": {
        "region": 4, "wizards": 2, "mana": 140, "health": 100, "pops": 2,
        "manaSprites": 6, "artefacts": 8, "controlLimit": 15, "magicItems": 15,
        "lives": 3, "gameTime": 5, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 200,
    },
    "qb_4wiz_all21_items_long220": {
        "region": 6, "wizards": 4, "mana": 200, "health": 500, "pops": 6,
        "manaSprites": 12, "artefacts": 15, "controlLimit": 25, "magicItems": 21,
        "lives": 2, "gameTime": 30, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 220,
    },
    # Scripted Quick Battle death, 50-tick respawn, scoring, catch-up Mana Sprites & sprite regen
    "qb_scripted_kill_respawn_3lives": {
        "region": 4, "wizards": 2, "mana": 120, "health": 200, "pops": 2,
        "manaSprites": 4, "artefacts": 4, "controlLimit": 15, "magicItems": 15,
        "lives": 3, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 120,
        "commandScript": "damage_owner 20 1 0 9999\ndamage_owner 85 1 0 9999\n",
    },
    "qb_scripted_final_life_elimination": {
        "region": 4, "wizards": 3, "mana": 120, "health": 200, "pops": 4,
        "manaSprites": 4, "artefacts": 4, "controlLimit": 15, "magicItems": 15,
        "lives": 2, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 130,
        "commandScript": "damage_owner 15 2 1 9999\ndamage_owner 80 2 0 9999\n",
    },
    "qb_scripted_last_enemy_victory": {
        "region": 4, "wizards": 2, "mana": 120, "health": 200, "pops": 2,
        "manaSprites": 4, "artefacts": 4, "controlLimit": 15, "magicItems": 15,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 45,
        "commandScript": "damage_owner 15 1 0 9999\n",
    },
    "qb_scripted_mana_sprite_regen": {
        "region": 4, "wizards": 2, "mana": 120, "health": 400, "pops": 2,
        "manaSprites": 12, "artefacts": 4, "controlLimit": 15, "magicItems": 0,
        "lives": 1, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 240,
        "manaSpriteRegenRate": 20,
        "commandScript": "move_nearest_item 2 0 19\n",
    },
    # Quick Battle edge-mechanics live-Wine suite (GameTime expiry/tie, self/env kill, drop-artefact/skip-sprite)
    "qb_edge_gametime_expiry_win": {
        "region": 4, "wizards": 2, "mana": 120, "health": 200, "pops": 2,
        "manaSprites": 4, "artefacts": 4, "controlLimit": 15, "magicItems": 0,
        "lives": 3, "gameTime": 5, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 55,
        "expectedOutcome": "victory", "expectedWinner": 0,
        "commandScript": "damage_owner 15 1 0 50\nqb_expire_timer 30\n",
    },
    "qb_edge_gametime_expiry_tie": {
        "region": 4, "wizards": 2, "mana": 120, "health": 200, "pops": 2,
        "manaSprites": 4, "artefacts": 4, "controlLimit": 15, "magicItems": 0,
        "lives": 2, "gameTime": 5, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 45,
        "expectedOutcome": "draw", "expectedWinner": -1,
        "commandScript": "qb_expire_timer 20\n",
    },
    "qb_edge_self_and_env_kill": {
        "region": 4, "wizards": 2, "mana": 120, "health": 200, "pops": 2,
        "manaSprites": 4, "artefacts": 4, "controlLimit": 15, "magicItems": 0,
        "lives": 3, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 145,
        "commandScript": "damage_owner 15 1 1 9999\ndamage_owner 85 1 -1 9999\n",
    },
    "qb_edge_drop_artefact_skip_sprite": {
        "region": 4, "wizards": 2, "mana": 120, "health": 200, "pops": 2,
        "manaSprites": 4, "artefacts": 4, "controlLimit": 15, "magicItems": 0,
        "lives": 2, "gameTime": 45, "handicaps": (0, 0, 0, 0), "sp1": False, "stopTick": 85,
        "expectArtefactDropTick": 20, "expectDroppedObjId": 15,
        "commandScript": "give_item_owner 10 1 19\ngive_item_owner 12 1 15\ndamage_owner 20 1 0 9999\n",
    },
}

SCENARIO_SUITES: dict[str, list[str]] = {
    "setup": [
        "qb_2wiz_celtic_forest",
        "qb_4wiz_celtic_plains_large",
        "qb_3wiz_greek_handicap",
        "qb_2wiz_medieval_sp1",
        "qb_4wiz_pop_zero",
        "qb_3wiz_heavy_sprites_artefacts",
        "qb_2wiz_lives3_gametime5",
    ],
    "ai120": [
        "qb_2wiz_celtic_ai15",
        "qb_4wiz_celtic_ai15",
        "qb_2wiz_medieval_sp1_120",
        "qb_2wiz_celtic_zero_items",
    ],
    "longrun": [
        "qb_4wiz_celtic_long240",
        "qb_3wiz_greek_handicap_long200",
        "qb_4wiz_medieval_sp1_long200",
        "qb_3wiz_pop_zero_long180",
        "qb_2wiz_lives3_skirmish200",
        "qb_4wiz_all21_items_long220",
    ],
    "scripted": [
        "qb_scripted_kill_respawn_3lives",
        "qb_scripted_final_life_elimination",
        "qb_scripted_last_enemy_victory",
        "qb_scripted_mana_sprite_regen",
    ],
    "qb-edge": [
        "qb_edge_gametime_expiry_win",
        "qb_edge_gametime_expiry_tie",
        "qb_edge_self_and_env_kill",
        "qb_edge_drop_artefact_skip_sprite",
    ],
}


def run_native_quick_battle(sc: dict[str, Any], *, dump_bin: Path | None = None,
                            actual_handicaps: tuple[int, int, int, int] | None = None,
                            pe32_ownerbrain_lockstep: bool = False) -> dict[str, Any]:
    bin_path = dump_bin or (REPO / "working/build/native-encounter/native-pe32-parity-dump")
    media = v4.resolve_media_dir(None, "game-clean")
    hc = actual_handicaps if actual_handicaps is not None else sc["handicaps"]
    with tempfile.TemporaryDirectory(prefix="native-qb-") as tmp:
        out_json = Path(tmp) / "native_qb.json"
        cmd = [
            str(bin_path),
            "--quick-battle", str(media),
            "--region", str(sc["region"]),
            "--wizards", str(sc["wizards"]),
            "--mana", str(sc["mana"]),
            "--health", str(sc["health"]),
            "--pops", str(sc["pops"]),
            "--mana-sprites", str(sc["manaSprites"]),
            "--artefacts", str(sc["artefacts"]),
            "--control-limit", str(sc["controlLimit"]),
            "--magic-items", str(sc["magicItems"]),
            "--lives", str(sc["lives"]),
            "--game-time", str(sc["gameTime"]),
            "--handicaps", ",".join(str(x) for x in hc),
            "--seed", "18",
            "--ticks", str(sc["stopTick"]),
            "--out", str(out_json),
        ]
        if sc["sp1"]:
            cmd.append("--sp1")
        if pe32_ownerbrain_lockstep:
            cmd.append("--pe32-ownerbrain-lockstep")
        if sc.get("manaSpriteRegenRate"):
            cmd.extend(["--mana-sprite-regen-rate", str(sc["manaSpriteRegenRate"])])
        if sc.get("commandScript"):
            cmd_path = Path(tmp) / "qb_commands.txt"
            cmd_path.write_text(sc["commandScript"], encoding="ascii")
            cmd.extend(["--commands", str(cmd_path)])
        subprocess.run(cmd, check=True)
        return json.loads(out_json.read_text())


def infer_wine_handicaps(wine_summary: dict[str, Any], sc: dict[str, Any]) -> tuple[int, int, int, int]:
    """Infer exact integer handicap percentages clicked on Wine slider from Wine maxHealth."""
    out = [0, 0, 0, 0]
    base_hp = sc["health"]
    for i, w in enumerate(wine_summary.get("wizards", [])[:4]):
        hp = w.get("maxHealthOverride") or w.get("hp") or base_hp
        if base_hp > 0 and hp < base_hp:
            # Solve hp = base_hp - (base_hp * h) // 100
            best_h = 0
            best_err = 10**9
            for h in range(0, 51):
                pred = base_hp - (base_hp * h) // 100
                err = abs(pred - hp)
                if err < best_err:
                    best_err = err
                    best_h = h
            out[i] = best_h
    return tuple(out)  # type: ignore[return-value]


def summarize_qb_sim_ai(snaps: list[dict[str, Any]], start_wizards: list[dict[str, Any]],
                        *, is_wine: bool,
                        control_limits: dict[int, int] | None = None) -> dict[str, Any]:
    """Summarize multi-tick Quick Battle AI wizard behavior (casts, summons, PoP regen, spikes, bounds)."""
    prev_mana: dict[int, int] = {}
    max_mana_by_owner: dict[int, int] = {}
    max_hp_by_owner: dict[int, int] = {}
    prev_alive: dict[int, bool] = {}
    real_wizard_slots: set[int] = set()
    for w in start_wizards:
        owner = int(w["owner"])
        if "slot" in w and w["slot"] is not None:
            real_wizard_slots.add(int(w["slot"]))
        max_m = int(w.get("maxMana", 0))
        max_h = int(w.get("maxHealthOverride") or w.get("maxHealth") or w.get("hp") or 0)
        max_mana_by_owner[owner] = max_m
        max_hp_by_owner[owner] = max_h
        prev_alive[owner] = True
        # Wine initDump fires at end of tick 1, so pre-tick-1 baseline is maxMana * 256.
        prev_mana[owner] = max_m * 256 if is_wine else int(w.get("manaFp8", max_m * 256))

    ai_stats: dict[int, dict[str, Any]] = {
        o: {
            "casts": [],
            "summons": [],
            "popRegenPulses": 0,
            "largeManaSpikes": [],
            "unexplainedManaSpikes": [],
            "manaBoundsViolations": 0,
            "hpBoundsViolations": 0,
            "controlLimitViolations": 0,
            "maxOwnedCreatures": 0,
            "deaths": 0,
            "respawns": 0,
            "lateCasts": 0,
            "lateSummons": 0,
            "maxSecondHalfManaPct": 0.0,
        }
        for o in prev_mana
        if o > 0
    }
    prev_slots: set[tuple[int, int, int]] = {
        (int(w["slot"]), int(w["owner"]), int(w.get("species", 0)))
        for w in start_wizards
        if "slot" in w and w["slot"] is not None
    }
    prev_owned_count: dict[int, int] = {}
    max_occ_pop = 0
    pop_sum_mismatches = 0
    min_active_objects = 10**9
    max_active_objects = 0
    max_active_mana_sprites = 0
    half_horizon = max(1, len(snaps) // 2)

    for idx, snap in enumerate(snaps):
        t = int(snap.get("tick", idx + 1))
        occ_pop = int(snap.get("totalOccupiedPoP", 0))
        if occ_pop > max_occ_pop:
            max_occ_pop = occ_pop
        pop_by_owner = snap.get("popByOwner")
        if isinstance(pop_by_owner, list) and sum(int(x) for x in pop_by_owner) != occ_pop:
            pop_sum_mismatches += 1
        if "activeWorldObjects" in snap:
            ao = int(snap["activeWorldObjects"])
            if ao < min_active_objects:
                min_active_objects = ao
            if ao > max_active_objects:
                max_active_objects = ao
        if "activeManaSpriteCount" in snap:
            ms = int(snap["activeManaSpriteCount"])
            if ms > max_active_mana_sprites:
                max_active_mana_sprites = ms

        crs = snap.get("creatures") or []
        cur_slots = {(int(c["slot"]), int(c["owner"]), int(c["species"])) for c in crs}
        owned_non_wiz: dict[int, int] = {}
        for c in crs:
            owner = int(c["owner"])
            slot_id = int(c["slot"])
            is_real_wiz = bool(c.get("isWizard")) and (
                not real_wizard_slots or slot_id in real_wizard_slots
            )
            if not is_real_wiz:
                owned_non_wiz[owner] = owned_non_wiz.get(owner, 0) + 1
            key = (slot_id, owner, int(c["species"]))
            if key not in prev_slots and not is_real_wiz and owner in ai_stats:
                ai_stats[owner]["summons"].append((t, int(c["species"])))
                if t > half_horizon:
                    ai_stats[owner]["lateSummons"] += 1
        prev_slots = cur_slots

        for o, st in ai_stats.items():
            cnt = owned_non_wiz.get(o, 0)
            if cnt > st["maxOwnedCreatures"]:
                st["maxOwnedCreatures"] = cnt
            if control_limits and o in control_limits and cnt > control_limits[o]:
                st["controlLimitViolations"] += 1

        if is_wine:
            wiz_rows = [
                c for c in crs
                if c.get("isWizard") and (not real_wizard_slots or int(c["slot"]) in real_wizard_slots)
            ]
        else:
            wiz_rows = [
                w for w in (snap.get("wizards") or [])
                if not real_wizard_slots or int(w.get("slot", -1)) in real_wizard_slots
            ]
        seen_alive: set[int] = set()
        for w in wiz_rows:
            owner = int(w["owner"])
            if owner not in prev_mana:
                continue
            hp = int(w.get("hp", 0))
            if hp > 0:
                seen_alive.add(owner)
            m = int(w.get("manaFp8", 0))
            pm = prev_mana[owner]
            if owner in ai_stats:
                max_m = max_mana_by_owner[owner]
                if t > half_horizon and max_m > 0:
                    pct = (100.0 * m) / float(max_m * 256)
                    if pct > ai_stats[owner]["maxSecondHalfManaPct"]:
                        ai_stats[owner]["maxSecondHalfManaPct"] = pct
                if max_hp_by_owner[owner] > 0 and (hp < 0 or hp > max_hp_by_owner[owner]):
                    ai_stats[owner]["hpBoundsViolations"] += 1
                if m < 0 or m > max_m * 256:
                    ai_stats[owner]["manaBoundsViolations"] += 1
                if m <= pm - 256:
                    ai_stats[owner]["casts"].append((t, (pm - m) // 256))
                    if t > half_horizon:
                        ai_stats[owner]["lateCasts"] += 1
                elif m > pm:
                    delta = m - pm
                    if delta == 256:
                        ai_stats[owner]["popRegenPulses"] += 1
                    elif delta >= 2048:
                        ai_stats[owner]["largeManaSpikes"].append((t, delta))
                        delta_mana = delta // 256
                        # Authentic Chaos.exe 0x0048e1a0 failed-summon/illusion/teleport refund
                        # restores the exact cast mana cost within ~20 ticks of the cast, and
                        # 0x00507730 creature death refunds mana when an owned creature dies.
                        recent_exact_refund = (delta % 256 == 0) and any(
                            0 < (t - ct) <= 24 and cc == delta_mana
                            for ct, cc in ai_stats[owner]["casts"]
                        )
                        owned_died = owned_non_wiz.get(owner, 0) < prev_owned_count.get(owner, 0)
                        just_respawned = not prev_alive.get(owner, True)
                        if not recent_exact_refund and not owned_died and not just_respawned:
                            ai_stats[owner]["unexplainedManaSpikes"].append((t, delta))
            prev_mana[owner] = m

        for o in ai_stats:
            prev_owned_count[o] = owned_non_wiz.get(o, 0)
            alive_now = o in seen_alive
            if prev_alive.get(o, True) and not alive_now:
                ai_stats[o]["deaths"] += 1
            elif not prev_alive.get(o, True) and alive_now:
                ai_stats[o]["respawns"] += 1
            prev_alive[o] = alive_now

    return {
        "ticks": len(snaps),
        "maxOccupiedPoP": max_occ_pop,
        "popSumMismatches": pop_sum_mismatches,
        "minActiveWorldObjects": 0 if min_active_objects == 10**9 else min_active_objects,
        "maxActiveWorldObjects": max_active_objects,
        "maxActiveManaSprites": max_active_mana_sprites,
        "endCreatures": len(snaps[-1].get("creatures") or []) if snaps else 0,
        "aiWizards": {str(o): v for o, v in sorted(ai_stats.items())},
    }


def evaluate_qb_oracle_channels(
    sc: dict[str, Any],
    wine_trace: dict[str, Any],
    native_out: dict[str, Any],
    *,
    require_records: bool = False,
    require_sim_channels: bool = False,
    require_ownerbrain_lockstep: bool = False,
    actual_handicaps: tuple[int, int, int, int] | None = None,
) -> dict[str, Any]:
    """Compare MnmOracle.dll channels (core 5 + optional sim 6) in Quick Battle.

    Quick Battle map section stitching and magic-item sampling use independent PRNG
    streams in Wine vs Native, so exact bit-for-bit invariants are enforced on:
      - terrainHashes: mapDims, nonEmptyCells > 0, and static-map invariance when magicItems == 0
      - wizardStates: per-owner controlLimit (with handicaps), talismanCounts, hasSpellbox,
        zero-item spell/ingredient lock, and magicItems > 0 ingredient popcount & AI spells
      - campaignStates: difficulty, gameMode, regionId, realmCode, flags/regions hashes,
        and zero worldBalance when magicItems == 0
      - diplomacyStates: 100% bit-exact 8x8 matrix (friendlyMask, canViewMask,
        allianceLockedHash, activeOwnersMask, friendlyDmgHash24) across all common ticks
      - dangerHashes: positive regionCount, non-zero hashes, and tick-1 zero totals parity
      - sim 6 channels (37..42, checked when present in Wine trace or require_sim_channels=True):
        magicMistHashes (cellCount & empty-mist lock when magicItems == 0),
        popTimersHashes (maxManaSprites, manaSpriteRegenRate, tick-1 nextManaSpriteTick),
        effectPoolHashes (zero core/fire/projectile effects when magicItems == 0),
        doorTrapPortalStates (zero traps & zero exit portals across all common ticks),
        orderRouteHashes (tick-1 livingCount == wizardCount & valid hashes),
        ownerBrainHashes (Brain 0 & Brain 1 present per tick with valid non-negative state).
    """
    diffs: list[str] = []
    w_th = wine_trace.get("terrainHashes") or []
    n_th = native_out.get("terrainHashes") or []
    w_ws = wine_trace.get("wizardStates") or []
    n_ws = native_out.get("wizardStates") or []
    w_cs = wine_trace.get("campaignStates") or []
    n_cs = native_out.get("campaignStates") or []
    w_dp = wine_trace.get("diplomacyStates") or []
    n_dp = native_out.get("diplomacyStates") or []
    w_dg = wine_trace.get("dangerHashes") or []
    n_dg = native_out.get("dangerHashes") or []

    w_mm = wine_trace.get("magicMistHashes") or []
    n_mm = native_out.get("magicMistHashes") or []
    w_pt = wine_trace.get("popTimersHashes") or []
    n_pt = native_out.get("popTimersHashes") or []
    w_ep = wine_trace.get("effectPoolHashes") or []
    n_ep = native_out.get("effectPoolHashes") or []
    w_dtp = wine_trace.get("doorTrapPortalStates") or []
    n_dtp = native_out.get("doorTrapPortalStates") or []
    w_or = wine_trace.get("orderRouteHashes") or []
    n_or = native_out.get("orderRouteHashes") or []
    w_ob = wine_trace.get("ownerBrainHashes") or []
    n_ob = native_out.get("ownerBrainHashes") or []

    has_wine_channels = bool(w_th or w_ws or w_cs or w_dp or w_dg)
    has_wine_sim_channels = bool(w_mm or w_pt or w_ep or w_dtp or w_or or w_ob)
    check_sim = bool(has_wine_sim_channels or require_sim_channels)
    if not has_wine_channels and not require_records and not check_sim:
        return {"checked": False, "simChannelsChecked": False, "diffs": [], "ticksCompared": {}}

    for label, wa, na in (
        ("terrainHashes", w_th, n_th),
        ("wizardStates", w_ws, n_ws),
        ("campaignStates", w_cs, n_cs),
        ("diplomacyStates", w_dp, n_dp),
        ("dangerHashes", w_dg, n_dg),
    ):
        if not wa:
            diffs.append(f"oracle.{label}: missing in wine trace")
        if not na:
            diffs.append(f"oracle.{label}: missing in native output")

    # 1. terrainHashes
    w_th_by_t = {int(r["tick"]): r for r in w_th if "tick" in r}
    n_th_by_t = {int(r["tick"]): r for r in n_th if "tick" in r}
    th_common = sorted(set(w_th_by_t) & set(n_th_by_t))
    for t in th_common:
        wt = w_th_by_t[t]
        nt = n_th_by_t[t]
        if list(wt.get("mapDims") or []) != list(nt.get("mapDims") or []):
            diffs.append(f"oracle.terrainHash@t{t}.mapDims: wine={wt.get('mapDims')} native={nt.get('mapDims')}")
            break
        if int(wt.get("nonEmptyCells", 0)) <= 0 or int(nt.get("nonEmptyCells", 0)) <= 0:
            diffs.append(f"oracle.terrainHash@t{t}.nonEmptyCells: wine={wt.get('nonEmptyCells')} native={nt.get('nonEmptyCells')}")
            break
    if int(sc.get("magicItems", 0)) == 0 and len(th_common) >= 2:
        # With zero magic items no terrain-mutating spells can be cast, so cell counts,
        # flag counts, and spell-mutation flags must remain invariant. Walking through a
        # building door (e.g. Quick Battle region 4) legitimately flips door-cell kind
        # bytes (changing terrainHash and kindSum slightly without altering nonEmptyCells
        # or flaggedCells), so allow small kind-only door transitions while still failing
        # structural cell/flag drift, spell-mutation flags, or non-door hash corruption.
        for by_t, tag in ((w_th_by_t, "wineStaticDrift"), (n_th_by_t, "nativeStaticDrift")):
            base = by_t[th_common[0]]
            base_hash = str(base.get("terrainHash", "")).lower()
            base_non_empty = int(base.get("nonEmptyCells", 0))
            base_flagged = int(base.get("flaggedCells", 0))
            base_kind_sum = int(base.get("kindSum", 0))
            for t in th_common:
                row = by_t[t]
                ne = int(row.get("nonEmptyCells", 0))
                fl = int(row.get("flaggedCells", 0))
                ks = int(row.get("kindSum", 0))
                mut = int(row.get("mutatedThisTick", 0))
                if ne != base_non_empty or fl != base_flagged or mut > 8:
                    diffs.append(
                        f"oracle.terrainHash.{tag}@t{t}: nonEmpty={ne}/{base_non_empty} flagged={fl}/{base_flagged} mut={mut}"
                    )
                    break
                cur_hash = str(row.get("terrainHash", "")).lower()
                if cur_hash != base_hash and (ks == base_kind_sum or abs(ks - base_kind_sum) > 512):
                    diffs.append(
                        f"oracle.terrainHash.{tag}@t{t}: hash={cur_hash} kindSum={ks}/{base_kind_sum}"
                    )
                    break

    # 2. wizardStates (tick 1 exact loadout/talisman/controlLimit parity)
    w_ws_t1 = {int(r["owner"]): r for r in w_ws if int(r.get("tick", 0)) == 1}
    n_ws_t1 = {int(r["owner"]): r for r in n_ws if int(r.get("tick", 0)) == 1}
    wiz_cnt = int(sc["wizards"])
    expected_items = min(21, max(0, int(sc.get("magicItems", 0))))
    hc_vec = actual_handicaps if actual_handicaps is not None else tuple(sc.get("handicaps") or (0, 0, 0, 0))
    if w_ws and n_ws:
      for o in range(wiz_cnt):
        ww = w_ws_t1.get(o)
        nw = n_ws_t1.get(o)
        if ww is None or nw is None:
            diffs.append(f"oracle.wizardState@t1.owner[{o}]: missing in {'wine' if ww is None else 'native'}")
            continue
        if int(ww.get("controlLimit", -1)) != int(nw.get("controlLimit", -1)):
            diffs.append(
                f"oracle.wizardState@t1.owner[{o}].controlLimit: wine={ww.get('controlLimit')} native={nw.get('controlLimit')}"
            )
        if list(ww.get("talismanCounts") or []) != list(nw.get("talismanCounts") or []):
            diffs.append(
                f"oracle.wizardState@t1.owner[{o}].talismanCounts: wine={ww.get('talismanCounts')} native={nw.get('talismanCounts')}"
            )
        if bool(ww.get("hasSpellbox")) != bool(nw.get("hasSpellbox")):
            diffs.append(
                f"oracle.wizardState@t1.owner[{o}].hasSpellbox: wine={ww.get('hasSpellbox')} native={nw.get('hasSpellbox')}"
            )
        if expected_items == 0:
            for fld in ("unlockedSpellCount", "spellsHash", "ingredientMask"):
                wv = str(ww.get(fld)).lower() if isinstance(ww.get(fld), str) else ww.get(fld)
                nv = str(nw.get(fld)).lower() if isinstance(nw.get(fld), str) else nw.get(fld)
                if wv != nv:
                    diffs.append(f"oracle.wizardState@t1.owner[{o}].{fld}: wine={wv} native={nv}")
        else:
            # Exact Chaos.exe 0x004ae710..0x004ae749: each wizard receives
            # magicItems - (magicItems * handicap[o]) // 100 ingredients.
            hc_o = int(hc_vec[o]) if o < len(hc_vec) else 0
            expected_o = expected_items - (expected_items * hc_o) // 100
            w_pop = bin(int(ww.get("ingredientMask", 0)) & 0x1FFFFF).count("1")
            n_pop = bin(int(nw.get("ingredientMask", 0)) & 0x1FFFFF).count("1")
            if w_pop != expected_o or n_pop != expected_o:
                diffs.append(
                    f"oracle.wizardState@t1.owner[{o}].ingredientCount: expected={expected_o} wine={w_pop} native={n_pop}"
                )
            if o > 0 and expected_o > 0 and (int(ww.get("unlockedSpellCount", 0)) == 0 or int(nw.get("unlockedSpellCount", 0)) == 0):
                diffs.append(
                    f"oracle.wizardState@t1.owner[{o}].aiUnlockedSpells: wine={ww.get('unlockedSpellCount')} native={nw.get('unlockedSpellCount')}"
                )

    # 3. campaignStates
    w_cs_by_t = {int(r["tick"]): r for r in w_cs if "tick" in r}
    n_cs_by_t = {int(r["tick"]): r for r in n_cs if "tick" in r}
    cs_common = sorted(set(w_cs_by_t) & set(n_cs_by_t))
    if cs_common:
        t1 = cs_common[0]
        wc = w_cs_by_t[t1]
        nc = n_cs_by_t[t1]
        for fld in (
            "ratingMax",
            "ratingEarned",
            "campaignFlagsHash",
            "completedRegionsHash",
            "regionId",
            "difficulty",
            "gameMode",
            "activeFlagsCount",
            "completedRegionsCount",
            "realmCode",
        ):
            wv = str(wc.get(fld)).lower() if isinstance(wc.get(fld), str) else wc.get(fld)
            nv = str(nc.get(fld)).lower() if isinstance(nc.get(fld), str) else nc.get(fld)
            if wv != nv:
                diffs.append(f"oracle.campaignState@t{t1}.{fld}: wine={wv} native={nv}")
    if expected_items == 0:
        for t in cs_common:
            if int(w_cs_by_t[t].get("worldBalance", 0)) != 0 or int(n_cs_by_t[t].get("worldBalance", 0)) != 0:
                diffs.append(
                    f"oracle.campaignState@t{t}.worldBalance: wine={w_cs_by_t[t].get('worldBalance')} native={n_cs_by_t[t].get('worldBalance')}"
                )
                break

    # 4. diplomacyStates (100% bit-exact tick-for-tick)
    w_dp_by_t = {int(r["tick"]): r for r in w_dp if "tick" in r}
    n_dp_by_t = {int(r["tick"]): r for r in n_dp if "tick" in r}
    dp_common = sorted(set(w_dp_by_t) & set(n_dp_by_t))
    for t in dp_common:
        wdp = w_dp_by_t[t]
        ndp = n_dp_by_t[t]
        for fld in ("friendlyMask", "canViewMask", "allianceLockedHash", "activeOwnersMask", "friendlyDmgHash24"):
            wv = str(wdp.get(fld)).lower() if isinstance(wdp.get(fld), str) else wdp.get(fld)
            nv = str(ndp.get(fld)).lower() if isinstance(ndp.get(fld), str) else ndp.get(fld)
            if wv != nv:
                diffs.append(f"oracle.diplomacy@t{t}.{fld}: wine={wv} native={nv}")
                break
        if diffs and diffs[-1].startswith("oracle.diplomacy@"):
            break

    # 5. dangerHashes
    w_dg_by_t = {int(r["tick"]): r for r in w_dg if "tick" in r}
    n_dg_by_t = {int(r["tick"]): r for r in n_dg if "tick" in r}
    dg_common = sorted(set(w_dg_by_t) & set(n_dg_by_t))
    if dg_common:
        t1 = dg_common[0]
        wdg = w_dg_by_t[t1]
        ndg = n_dg_by_t[t1]
        if int(wdg.get("regionCount", 0)) <= 0 or int(ndg.get("regionCount", 0)) <= 0:
            diffs.append(
                f"oracle.danger@t{t1}.regionCount: wine={wdg.get('regionCount')} native={ndg.get('regionCount')}"
            )
        for fld in ("dangerTotalsHash", "deductionTotalsHash"):
            wv = str(wdg.get(fld, "")).lower()
            nv = str(ndg.get(fld, "")).lower()
            if wv != nv:
                diffs.append(f"oracle.danger@t{t1}.{fld}: wine={wv} native={nv}")

    # 6..11. New simulation channels (37..42)
    mm_common: list[int] = []
    pt_common: list[int] = []
    ep_common: list[int] = []
    dtp_common: list[int] = []
    or_common: list[int] = []
    ob_common: list[int] = []
    if check_sim:
        for label, wa, na in (
            ("magicMistHashes", w_mm, n_mm),
            ("popTimersHashes", w_pt, n_pt),
            ("effectPoolHashes", w_ep, n_ep),
            ("doorTrapPortalStates", w_dtp, n_dtp),
            ("orderRouteHashes", w_or, n_or),
            ("ownerBrainHashes", w_ob, n_ob),
        ):
            if not wa:
                diffs.append(f"oracle.{label}: missing in wine trace")
            if not na:
                diffs.append(f"oracle.{label}: missing in native output")

        # 6. magicMistHashes
        w_mm_by_t = {int(r["tick"]): r for r in w_mm if "tick" in r}
        n_mm_by_t = {int(r["tick"]): r for r in n_mm if "tick" in r}
        mm_common = sorted(set(w_mm_by_t) & set(n_mm_by_t))
        for t in mm_common:
            wm = w_mm_by_t[t]
            nm = n_mm_by_t[t]
            if int(wm.get("cellCount", 0)) != int(nm.get("cellCount", 0)) or int(wm.get("cellCount", 0)) <= 0:
                diffs.append(
                    f"oracle.magicMist@t{t}.cellCount: wine={wm.get('cellCount')} native={nm.get('cellCount')}"
                )
                break
            if expected_items == 0:
                for fld, exp in (("activeCols", 0), ("activeFlag", False), ("geomHash", "0x00000000")):
                    wv = str(wm.get(fld)).lower() if isinstance(wm.get(fld), str) else wm.get(fld)
                    nv = str(nm.get(fld)).lower() if isinstance(nm.get(fld), str) else nm.get(fld)
                    if wv != exp or nv != exp:
                        diffs.append(
                            f"oracle.magicMist@t{t}.{fld}: expected={exp} wine={wv} native={nv}"
                        )
                        break
                if diffs and diffs[-1].startswith("oracle.magicMist@"):
                    break

        # 7. popTimersHashes
        w_pt_by_t = {int(r["tick"]): r for r in w_pt if "tick" in r}
        n_pt_by_t = {int(r["tick"]): r for r in n_pt if "tick" in r}
        pt_common = sorted(set(w_pt_by_t) & set(n_pt_by_t))
        for t in pt_common:
            wp = w_pt_by_t[t]
            np = n_pt_by_t[t]
            for fld in ("maxManaSprites", "manaSpriteRegenRate"):
                if int(wp.get(fld, -1)) != int(np.get(fld, -1)):
                    diffs.append(
                        f"oracle.popTimers@t{t}.{fld}: wine={wp.get(fld)} native={np.get(fld)}"
                    )
                    break
            if diffs and diffs[-1].startswith("oracle.popTimers@"):
                break
        if pt_common:
            t1 = pt_common[0]
            w_nms = int(w_pt_by_t[t1].get("nextManaSpriteTick", -1))
            n_nms = int(n_pt_by_t[t1].get("nextManaSpriteTick", -1))
            tol = 1 if sc.get("manaSpriteRegenRate") is not None else 0
            if abs(w_nms - n_nms) > tol:
                diffs.append(
                    f"oracle.popTimers@t{t1}.nextManaSpriteTick: "
                    f"wine={w_nms} native={n_nms}"
                )

        # 8. effectPoolHashes
        w_ep_by_t = {int(r["tick"]): r for r in w_ep if "tick" in r}
        n_ep_by_t = {int(r["tick"]): r for r in n_ep if "tick" in r}
        ep_common = sorted(set(w_ep_by_t) & set(n_ep_by_t))
        if expected_items == 0:
            for t in ep_common:
                we = w_ep_by_t[t]
                ne = n_ep_by_t[t]
                for fld, exp in (
                    ("coreCount", 0),
                    ("fireCount", 0),
                    ("projectileCount", 0),
                    ("coreHash", "0x00000000"),
                ):
                    wv = str(we.get(fld)).lower() if isinstance(we.get(fld), str) else we.get(fld)
                    nv = str(ne.get(fld)).lower() if isinstance(ne.get(fld), str) else ne.get(fld)
                    if wv != exp or nv != exp:
                        diffs.append(
                            f"oracle.effectPool@t{t}.{fld}: expected={exp} wine={wv} native={nv}"
                        )
                        break
                if diffs and diffs[-1].startswith("oracle.effectPool@"):
                    break

        # 9. doorTrapPortalStates (compare MultiplayerScript<regionId>.CFG traps
        # bit-for-bit Wine-vs-Native; Quick Battle has zero campaign exit portals).
        w_dtp_by_t = {int(r["tick"]): r for r in w_dtp if "tick" in r}
        n_dtp_by_t = {int(r["tick"]): r for r in n_dtp if "tick" in r}
        dtp_common = sorted(set(w_dtp_by_t) & set(n_dtp_by_t))
        for t in dtp_common:
            wd = w_dtp_by_t[t]
            nd = n_dtp_by_t[t]
            mismatch = False
            for fld in ("trapTotal", "trapActive", "trapCompleted", "trapsHash"):
                wv = str(wd.get(fld)).lower() if isinstance(wd.get(fld), str) else wd.get(fld)
                nv = str(nd.get(fld)).lower() if isinstance(nd.get(fld), str) else nd.get(fld)
                if wv != nv:
                    diffs.append(
                        f"oracle.doorTrapPortal@t{t}.{fld}: wine={wv} native={nv}"
                    )
                    mismatch = True
                    break
            if mismatch:
                break
            for fld, exp in (
                ("openPortals", 0),
                ("portalActiveFlag", False),
                ("portalsHash", "0x00000000"),
            ):
                wv = str(wd.get(fld)).lower() if isinstance(wd.get(fld), str) else wd.get(fld)
                nv = str(nd.get(fld)).lower() if isinstance(nd.get(fld), str) else nd.get(fld)
                if wv != exp or nv != exp:
                    diffs.append(
                        f"oracle.doorTrapPortal@t{t}.{fld}: expected={exp} wine={wv} native={nv}"
                    )
                    mismatch = True
                    break
            if mismatch:
                break

        # 10. orderRouteHashes
        w_or_by_t = {int(r["tick"]): r for r in w_or if "tick" in r}
        n_or_by_t = {int(r["tick"]): r for r in n_or if "tick" in r}
        or_common = sorted(set(w_or_by_t) & set(n_or_by_t))
        if or_common:
            t1 = or_common[0]
            wo = w_or_by_t[t1]
            no = n_or_by_t[t1]
            if int(wo.get("livingCount", -1)) != int(no.get("livingCount", -1)) or int(wo.get("livingCount", 0)) != wiz_cnt:
                diffs.append(
                    f"oracle.orderRoute@t{t1}.livingCount: expected={wiz_cnt} wine={wo.get('livingCount')} native={no.get('livingCount')}"
                )

        # 11. ownerBrainHashes
        w_ob_by_t: dict[int, dict[int, dict[str, Any]]] = {}
        for r in w_ob:
            if "tick" in r and "brainId" in r:
                w_ob_by_t.setdefault(int(r["tick"]), {})[int(r["brainId"])] = r
        n_ob_by_t: dict[int, dict[int, dict[str, Any]]] = {}
        for r in n_ob:
            if "tick" in r and "brainId" in r:
                n_ob_by_t.setdefault(int(r["tick"]), {})[int(r["brainId"])] = r
        ob_common = sorted(set(w_ob_by_t) & set(n_ob_by_t))
        check_lockstep = bool(require_ownerbrain_lockstep or native_out.get("pe32OwnerBrainLockstep"))
        prev_clock: dict[int, int] = {}
        for idx_t, t in enumerate(ob_common):
            wb_ids = sorted(w_ob_by_t[t].keys())
            nb_ids = sorted(n_ob_by_t[t].keys())
            if wb_ids != [0, 1] or nb_ids != [0, 1]:
                diffs.append(
                    f"oracle.ownerBrain@t{t}.brainIds: wine={wb_ids} native={nb_ids}"
                )
                break
            if check_lockstep:
                lock_bad = False
                for bid in (0, 1):
                    nb = n_ob_by_t[t][bid]
                    if not nb.get("lockstepAvailable"):
                        diffs.append(
                            f"oracle.ownerBrain@t{t}.b{bid}.lockstepAvailable: expected=True native={nb.get('lockstepAvailable')}"
                        )
                        lock_bad = True
                        break
                    clk = int(nb.get("clock", -1))
                    if clk < 1 or (bid in prev_clock and clk < prev_clock[bid]):
                        diffs.append(
                            f"oracle.ownerBrain@t{t}.b{bid}.clock: non-monotonic native={clk} prev={prev_clock.get(bid)}"
                        )
                        lock_bad = True
                        break
                    prev_clock[bid] = clk
                    if idx_t == 0 and wiz_cnt > 1 and int(nb.get("sourceCount", 0)) < (wiz_cnt - 1):
                        diffs.append(
                            f"oracle.ownerBrain@t{t}.b{bid}.sourceCount: expected>={wiz_cnt - 1} native={nb.get('sourceCount')}"
                        )
                        lock_bad = True
                        break
                if lock_bad:
                    break

    ticks_compared: dict[str, int] = {
        "terrainHash": len(th_common),
        "wizardStateOwnersT1": len(set(w_ws_t1) & set(n_ws_t1)),
        "campaignState": len(cs_common),
        "diplomacy": len(dp_common),
        "danger": len(dg_common),
    }
    if check_sim:
        ticks_compared.update({
            "magicMist": len(mm_common),
            "popTimers": len(pt_common),
            "effectPool": len(ep_common),
            "doorTrapPortal": len(dtp_common),
            "orderRoute": len(or_common),
            "ownerBrain": len(ob_common),
        })

    return {
        "checked": True,
        "simChannelsChecked": check_sim,
        "diffs": diffs,
        "ticksCompared": ticks_compared,
    }


def diff_scenario(
    name: str,
    sc: dict[str, Any],
    wine_trace: dict[str, Any],
    native_out: dict[str, Any],
    *,
    require_oracle_channels: bool = False,
    require_sim_channels: bool = False,
    require_ownerbrain_lockstep: bool = False,
) -> dict[str, Any]:
    ws = summarize_wine_qb(wine_trace)
    nhdr = native_out["header"]
    n_wos = native_out["worldObjects"]
    n_mana_sprites = sum(1 for wo in n_wos if wo["objectId"] == 19)
    n_artefacts = sum(1 for wo in n_wos if wo["objectId"] not in (19, 61))
    n_wiz = native_out["wizards"]
    diffs: list[str] = []

    if ws["mapDims"] and ws["mapDims"] != nhdr["mapDims"]:
        diffs.append(f"mapDims: wine={ws['mapDims']} native={nhdr['mapDims']}")
    if ws["popCount"] != nhdr["popCount"]:
        diffs.append(f"popCount: wine={ws['popCount']} native={nhdr['popCount']}")
    if ws["manaSpritesCount"] != n_mana_sprites:
        diffs.append(f"manaSpritesCount: wine={ws['manaSpritesCount']} native={n_mana_sprites}")
    if ws["artefactCount"] != n_artefacts:
        diffs.append(f"artefactCount: wine={ws['artefactCount']} native={n_artefacts}")
    if ws["activeCreaturesTick1"] != nhdr["activeCreatures"]:
        diffs.append(f"activeCreaturesTick1: wine={ws['activeCreaturesTick1']} native={nhdr['activeCreatures']}")
    if ws["wizardCount"] != len(n_wiz):
        diffs.append(f"wizardCount: wine={ws['wizardCount']} native={len(n_wiz)}")
    for i in range(min(len(ws["wizards"]), len(n_wiz))):
        ww = ws["wizards"][i]
        nw = n_wiz[i]
        w_hp = ww.get("maxHealthOverride") or ww.get("hp")
        if w_hp != nw["maxHealth"]:
            diffs.append(f"wizard[{i}].maxHealth: wine={w_hp} native={nw['maxHealth']}")
        if ww["maxMana"] != nw["maxMana"]:
            diffs.append(f"wizard[{i}].maxMana: wine={ww['maxMana']} native={nw['maxMana']}")
        # Wine initDump fires at end of tick 1, so when magicItems > 0 an AI wizard
        # (i > 0) may have already spent mana casting on tick 1. Always verify full
        # starting mana on wizard 0 and whenever Wine wizard hasn't cast yet, plus
        # native starting mana == maxMana * 256.
        if nw["manaFp8"] != nw["maxMana"] * 256:
            diffs.append(f"wizard[{i}].nativeStartManaFp8: expected={nw['maxMana'] * 256} native={nw['manaFp8']}")
        if (i == 0 or ww["manaFp8"] == ww["maxMana"] * 256) and ww["manaFp8"] != nw["manaFp8"]:
            diffs.append(f"wizard[{i}].manaFp8: wine={ww['manaFp8']} native={nw['manaFp8']}")
        if ws["popCount"] >= ws["wizardCount"] and nw["onPoP"] != 1:
            diffs.append(f"wizard[{i}].onPoP: expected=1 (popCount={ws['popCount']} >= wizards={ws['wizardCount']}) native={nw['onPoP']}")
        expected_cl = sc["controlLimit"] - (sc["controlLimit"] * infer_wine_handicaps(ws, sc)[i]) // 100
        if nw["controlLimit"] != expected_cl:
            diffs.append(f"wizard[{i}].controlLimit: expected={expected_cl} native={nw['controlLimit']}")

    # SP1 / SpellDef & CreatureDef parity check across ALL spells (0..102) and creatures (0..23)
    w_idump = wine_trace.get("initDump") or {}
    w_spells = {s["spellId"]: s for s in (w_idump.get("spellDefs") or [])}
    for ns in native_out.get("spellDefs", []):
        sid = ns["spellId"]
        if sid in w_spells:
            wsp = w_spells[sid]
            for fld in ("manaCost", "damage", "duration", "spellStrength"):
                if wsp.get(fld) != ns.get(fld):
                    diffs.append(f"spell[{sid}].{fld}: wine={wsp.get(fld)} native={ns.get(fld)}")
    w_cdefs = {d["species"]: d for d in (w_idump.get("creatureDefs") or [])}
    for nc in native_out.get("creatureDefs", []):
        sp = nc["species"]
        if sp in w_cdefs and sp >= 1 and w_cdefs[sp].get("health") != nc.get("health"):
            diffs.append(f"creatureDef[{sp}].health: wine={w_cdefs[sp].get('health')} native={nc.get('health')}")

    # Check ManaSprite respawn wiring when manaSprites > 0
    if ws["manaSpritesCount"] > 0 and nhdr.get("activeManaSpriteCount", 0) != n_mana_sprites:
        diffs.append(f"activeManaSpriteCount_tracking: placed={n_mana_sprites} tracked={nhdr.get('activeManaSpriteCount')}")

    # Multi-tick AI wizard simulation parity checks (casts, summons, PoP regen, zero-items/zero-PoP, bounds)
    w_snaps = wine_trace.get("simSnapshots") or []
    n_snaps = native_out.get("simSnapshots") or []
    sim_horizon = min(len(w_snaps), len(n_snaps))
    sim_summary: dict[str, Any] | None = None
    if sim_horizon >= 15 and n_snaps and "creatures" in n_snaps[0]:
        inferred_hc = infer_wine_handicaps(ws, sc)
        ctrl_limits = {
            i: sc["controlLimit"] - (sc["controlLimit"] * inferred_hc[i]) // 100
            for i in range(sc["wizards"])
        }
        w_sim = summarize_qb_sim_ai(w_snaps[:sim_horizon], ws["wizards"], is_wine=True, control_limits=ctrl_limits)
        n_sim = summarize_qb_sim_ai(n_snaps[:sim_horizon], n_wiz, is_wine=False, control_limits=ctrl_limits)
        sim_summary = {"horizon": sim_horizon, "wine": w_sim, "native": n_sim}
        if n_sim["maxOccupiedPoP"] > ws["popCount"]:
            diffs.append(f"sim.maxOccupiedPoP: native={n_sim['maxOccupiedPoP']} > popCount={ws['popCount']}")
        if n_sim["popSumMismatches"] > 0:
            diffs.append(f"sim.popSumMismatches={n_sim['popSumMismatches']}")
        if n_sim["maxActiveWorldObjects"] > int(nhdr["activeWorldObjects"]) + max(0, int(sc["manaSprites"])):
            diffs.append(
                f"sim.worldObjectInflation: max={n_sim['maxActiveWorldObjects']} start={nhdr['activeWorldObjects']} sprites={sc['manaSprites']}"
            )
        if n_sim["maxActiveManaSprites"] > int(sc["manaSprites"]):
            diffs.append(
                f"sim.manaSpriteCapExceeded: max={n_sim['maxActiveManaSprites']} cap={sc['manaSprites']}"
            )
        w_post_wods = sum(1 for d in (wine_trace.get("worldObjectDeltas") or []) if int(d.get("tick", 0)) > 1)
        n_end_objs = int(n_snaps[sim_horizon - 1].get("activeWorldObjects", nhdr["activeWorldObjects"]))
        n_objs_picked = max(
            0,
            int(nhdr["activeWorldObjects"]) - min(n_end_objs, int(n_sim["minActiveWorldObjects"])),
        )
        for o_str in sorted(set(w_sim["aiWizards"]) | set(n_sim["aiWizards"])):
            wa = w_sim["aiWizards"].get(o_str)
            na = n_sim["aiWizards"].get(o_str)
            if wa is None or na is None:
                diffs.append(f"sim.aiWizard[{o_str}]: missing in {'wine' if wa is None else 'native'}")
                continue
            if na["manaBoundsViolations"] > 0:
                diffs.append(f"sim.aiWizard[{o_str}].manaBoundsViolations={na['manaBoundsViolations']}")
            if na["hpBoundsViolations"] > 0:
                diffs.append(f"sim.aiWizard[{o_str}].hpBoundsViolations={na['hpBoundsViolations']}")
            if na["controlLimitViolations"] > 0:
                diffs.append(
                    f"sim.aiWizard[{o_str}].controlLimitViolations={na['controlLimitViolations']} (max={na['maxOwnedCreatures']}, lim={ctrl_limits.get(int(o_str))})"
                )
            if sc["lives"] <= 1 and na["respawns"] > 0:
                diffs.append(f"sim.aiWizard[{o_str}].illegalRespawnOnSingleLife={na['respawns']}")
            if sc["pops"] == 0 and na["popRegenPulses"] > 0:
                diffs.append(f"sim.aiWizard[{o_str}].zeroPopRegenLeak={na['popRegenPulses']}")
            if n_objs_picked == 0 and na["unexplainedManaSpikes"]:
                diffs.append(f"sim.aiWizard[{o_str}].phantomManaSpikes={na['unexplainedManaSpikes']}")
            if sc["magicItems"] == 0:
                if len(wa["casts"]) == 0 and len(na["casts"]) > 0:
                    diffs.append(f"sim.aiWizard[{o_str}].zeroItemsCastLeak: native_casts={na['casts'][:4]}")
                if len(wa["summons"]) == 0 and len(na["summons"]) > 0:
                    diffs.append(f"sim.aiWizard[{o_str}].zeroItemsSummonLeak: native_summons={na['summons'][:4]}")
            else:
                if len(wa["casts"]) > 0 and len(na["casts"]) == 0:
                    diffs.append(f"sim.aiWizard[{o_str}].castLockout: wine={len(wa['casts'])} native=0")
                max_casts = max(4, 2 * len(wa["casts"]) + 3)
                if len(na["casts"]) > max_casts:
                    diffs.append(f"sim.aiWizard[{o_str}].castSpam: wine={len(wa['casts'])} native={len(na['casts'])}")
                if len(wa["summons"]) > 0 and len(na["summons"]) == 0:
                    diffs.append(f"sim.aiWizard[{o_str}].missingSummons: wine={wa['summons'][:4]} native=[]")
                # Tick-1 bootstrap verification: when Wine spawns its opening summon on T<=4,
                # Native must also cast on T1 and spawn its opening summon promptly (T<=6).
                if wa["summons"] and wa["summons"][0][0] <= 4 and na["summons"] and na["summons"][0][0] > 6:
                    diffs.append(
                        f"sim.aiWizard[{o_str}].slowOpeningSummon: wine_t={wa['summons'][0][0]} native_t={na['summons'][0][0]}"
                    )
                if sim_horizon >= 60 and sc["pops"] > 0 and wa["popRegenPulses"] > 0 and na["popRegenPulses"] == 0 and w_post_wods == 0 and na["deaths"] == 0:
                    diffs.append(f"sim.aiWizard[{o_str}].missingPopRegen: wine={wa['popRegenPulses']} native=0")
                # Long-run sustained AI activity (horizon >= 180): if Wine keeps casting
                # in the second half (t > horizon/2) and Native has ample mana (>= 35% of
                # maxMana, well above Kind-59 Mana Reserve 0x0044B6D0), Native shouldn't
                # stall with 0 second-half casts while alive.
                if (
                    sim_horizon >= 180
                    and sc["pops"] > 0
                    and wa["lateCasts"] >= 2
                    and na["lateCasts"] == 0
                    and na["deaths"] == 0
                    and na["maxSecondHalfManaPct"] >= 35.0
                ):
                    diffs.append(
                        f"sim.aiWizard[{o_str}].longRunStall: wine_late_casts={wa['lateCasts']} native_late_casts=0 maxManaPct={na['maxSecondHalfManaPct']:.1f}"
                    )

    # Scripted Quick Battle death, 50-tick respawn, scoring, catch-up Mana Sprites,
    # game-over flag, and ManaSpriteRegenRate parity checks.
    scripted_summary: dict[str, Any] | None = None
    if sc.get("commandScript") or sc.get("manaSpriteRegenRate"):
        w_qbs = wine_trace.get("qbPlayerStates") or []
        n_qbs = native_out.get("qbPlayerStates") or []

        def summarize_qb_states(rows: list[dict[str, Any]], snaps: list[dict[str, Any]]) -> dict[str, Any]:
            by_owner: dict[int, list[dict[str, Any]]] = {}
            for r in rows:
                by_owner.setdefault(int(r["owner"]), []).append(r)
            out_owners: dict[str, Any] = {}
            any_ended = any(bool(r.get("qbEnded")) for r in rows)
            first_ended_tick = next((int(r["tick"]) for r in rows if r.get("qbEnded")), None)
            sprite_counts = [int(r.get("activeManaSprites", 0)) for r in rows]
            for o in range(sc["wizards"]):
                orows = by_owner.get(o, [])
                last = orows[-1] if orows else {}
                death_ticks: list[int] = []
                respawn_events: list[dict[str, Any]] = []
                prev_alive = True
                for r in orows:
                    cur_alive = bool(r.get("alive", True))
                    if prev_alive and not cur_alive:
                        death_ticks.append(int(r["tick"]))
                    elif not prev_alive and cur_alive:
                        respawn_events.append({
                            "tick": int(r["tick"]),
                            "hp": int(r.get("wizHp", 0)),
                            "invManaSprites": int(r.get("invManaSprites", 0)),
                            "remainingLives": int(r.get("remainingLives", 0)),
                        })
                    prev_alive = cur_alive
                # Verify owned non-wizard creatures are wiped on every wizard death tick
                survivors_after_death: list[tuple[int, int]] = []
                for dt in death_ticks:
                    snap_dt = next((s for s in snaps if int(s.get("tick", 0)) == dt), None)
                    if snap_dt is not None:
                        surv = sum(
                            1 for c in (snap_dt.get("creatures") or [])
                            if int(c.get("owner", -1)) == o and not c.get("isWizard")
                        )
                        if surv > 0:
                            survivors_after_death.append((dt, surv))
                out_owners[str(o)] = {
                    "kills": int(last.get("kills", 0)),
                    "deaths": int(last.get("deaths", 0)),
                    "score": int(last.get("score", 0)),
                    "remainingLives": int(last.get("remainingLives", sc["lives"])),
                    "deathTicks": death_ticks,
                    "respawns": respawn_events,
                    "survivorsAfterDeath": survivors_after_death,
                }
            # Detect Mana Sprite drop & subsequent regeneration
            sprite_drops = 0
            sprite_regens = 0
            last_ms = None
            for r in rows:
                if int(r["owner"]) != 0:
                    continue
                ms = int(r.get("activeManaSprites", 0))
                if last_ms is not None:
                    if ms < last_ms:
                        sprite_drops += 1
                    elif ms > last_ms:
                        sprite_regens += 1
                last_ms = ms
            return {
                "qbEnded": any_ended,
                "firstEndedTick": first_ended_tick,
                "minActiveManaSprites": min(sprite_counts) if sprite_counts else 0,
                "maxActiveManaSprites": max(sprite_counts) if sprite_counts else 0,
                "spriteDrops": sprite_drops,
                "spriteRegens": sprite_regens,
                "owners": out_owners,
            }

        w_sc = summarize_qb_states(w_qbs, w_snaps)
        n_sc = summarize_qb_states(n_qbs, n_snaps)
        scripted_summary = {"wine": w_sc, "native": n_sc}

        if w_sc["qbEnded"] != n_sc["qbEnded"]:
            diffs.append(
                f"scripted.qbEnded: wine={w_sc['qbEnded']} (t={w_sc['firstEndedTick']}) native={n_sc['qbEnded']} (t={n_sc['firstEndedTick']})"
            )
        for o in range(sc["wizards"]):
            o_str = str(o)
            wo = w_sc["owners"][o_str]
            no = n_sc["owners"][o_str]
            for fld in ("kills", "deaths", "score", "remainingLives"):
                if wo[fld] != no[fld]:
                    diffs.append(f"scripted.owner[{o_str}].{fld}: wine={wo[fld]} native={no[fld]}")
            if len(wo["deathTicks"]) != len(no["deathTicks"]):
                diffs.append(f"scripted.owner[{o_str}].deathTicks: wine={wo['deathTicks']} native={no['deathTicks']}")
            if len(wo["respawns"]) != len(no["respawns"]):
                diffs.append(f"scripted.owner[{o_str}].respawns: wine={wo['respawns']} native={no['respawns']}")
            else:
                for idx_r, (wr, nr) in enumerate(zip(wo["respawns"], no["respawns"])):
                    # Compare respawn delay relative to corresponding death tick
                    if idx_r < len(wo["deathTicks"]) and idx_r < len(no["deathTicks"]):
                        w_delay = wr["tick"] - wo["deathTicks"][idx_r]
                        n_delay = nr["tick"] - no["deathTicks"][idx_r]
                        if abs(w_delay - n_delay) > 1:
                            diffs.append(
                                f"scripted.owner[{o_str}].respawn[{idx_r}].delay: wine={w_delay} (t={wr['tick']}) native={n_delay} (t={nr['tick']})"
                            )
                    if wr["hp"] != nr["hp"]:
                        diffs.append(
                            f"scripted.owner[{o_str}].respawn[{idx_r}].hp: wine={wr['hp']} native={nr['hp']}"
                        )
                    if wr["invManaSprites"] != nr["invManaSprites"]:
                        diffs.append(
                            f"scripted.owner[{o_str}].respawn[{idx_r}].invManaSprites: wine={wr['invManaSprites']} native={nr['invManaSprites']}"
                        )
            if no["survivorsAfterDeath"]:
                diffs.append(
                    f"scripted.owner[{o_str}].survivorsAfterDeath={no['survivorsAfterDeath']}"
                )
        if sc.get("manaSpriteRegenRate"):
            if w_sc["spriteDrops"] == 0:
                diffs.append("scripted.spriteDrops: wine=0 (expected >=1 pickup)")
            if n_sc["spriteDrops"] == 0:
                diffs.append("scripted.spriteDrops: native=0 (expected >=1 pickup)")
            if w_sc["spriteRegens"] == 0:
                diffs.append("scripted.spriteRegens: wine=0 (expected >=1 regen)")
            if n_sc["spriteRegens"] == 0:
                diffs.append("scripted.spriteRegens: native=0 (expected >=1 regen)")
        if sc.get("expectedOutcome"):
            n_out = native_out.get("battleOutcome") or {}
            if n_out.get("result") != sc["expectedOutcome"]:
                diffs.append(
                    f"scripted.nativeOutcome: expected={sc['expectedOutcome']} got={n_out.get('result')}"
                )
            if "expectedWinner" in sc and n_out.get("winningOwner") != sc["expectedWinner"]:
                diffs.append(
                    f"scripted.nativeWinner: expected={sc['expectedWinner']} got={n_out.get('winningOwner')}"
                )
        if sc.get("expectArtefactDropTick"):
            dt = int(sc["expectArtefactDropTick"])
            exp_oid = int(sc.get("expectDroppedObjId", 15))
            # Wine: verify worldObjectDeltas shows a spawned object of exp_oid near death tick
            # and NO extra Mana Sprite (19) spawned on death.
            w_wods = wine_trace.get("worldObjectDeltas") or []
            w_dropped_art = [
                d for d in w_wods
                if dt <= int(d.get("tick", 0)) <= dt + 3 and int(d.get("objectId", 0)) == exp_oid and d.get("event") == "spawn"
            ]
            w_dropped_sprite = [
                d for d in w_wods
                if dt <= int(d.get("tick", 0)) <= dt + 3 and int(d.get("objectId", 0)) == 19 and d.get("event") == "spawn"
            ]
            # Native: verify activeWorldObjects increased by +1 across death tick while
            # activeManaSpriteCount stayed unchanged (artefact dropped, Mana Sprite skipped).
            n_before = next((s for s in n_snaps if int(s.get("tick", 0)) == dt - 1), None)
            n_after = next((s for s in n_snaps if int(s.get("tick", 0)) == dt + 1), None)
            if not w_dropped_art:
                diffs.append(f"scripted.wineDropArtefact: no objectId={exp_oid} spawned near T{dt}")
            if w_dropped_sprite:
                diffs.append(f"scripted.wineSkipSpriteOnDeath: unexpected Mana Sprite dropped near T{dt}")
            if n_before and n_after:
                n_wo_delta = int(n_after.get("activeWorldObjects", 0)) - int(n_before.get("activeWorldObjects", 0))
                n_ms_delta = int(n_after.get("activeManaSpriteCount", 0)) - int(n_before.get("activeManaSpriteCount", 0))
                if n_wo_delta < 1:
                    diffs.append(f"scripted.nativeDropArtefact: activeWorldObjects delta={n_wo_delta} (expected >=1)")
                if n_ms_delta != 0:
                    diffs.append(f"scripted.nativeSkipSpriteOnDeath: activeManaSpriteCount delta={n_ms_delta} (expected 0)")

    oracle_channels = evaluate_qb_oracle_channels(
        sc,
        wine_trace,
        native_out,
        require_records=require_oracle_channels,
        require_sim_channels=require_sim_channels,
        require_ownerbrain_lockstep=require_ownerbrain_lockstep,
        actual_handicaps=infer_wine_handicaps(ws, sc),
    )
    diffs.extend(oracle_channels["diffs"])

    return {
        "scenario": name,
        "status": "EXACT_MATCH" if not diffs else "DIVERGED",
        "diffCount": len(diffs),
        "diffs": diffs,
        "wineSummary": ws,
        "simParity": sim_summary,
        "scriptedParity": scripted_summary,
        "oracleChannels": oracle_channels,
        "nativeHeader": nhdr,
        "nativeWizards": n_wiz,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["probe", "run", "diff"])
    ap.add_argument("--scenarios", default="all")
    ap.add_argument("--suite", choices=["all", "setup", "ai120", "longrun", "scripted", "qb-edge"], default=None)
    ap.add_argument("--cache-dir", default=str(REPO / "working/tests/qb-wine-cache"))
    ap.add_argument("--dump-bin", default=None)
    ap.add_argument("--region", type=int, default=1)
    ap.add_argument("--wizards", type=int, default=4)
    ap.add_argument("--mana", type=int, default=120)
    ap.add_argument("--health", type=int, default=400)
    ap.add_argument("--pops", type=int, default=4)
    ap.add_argument("--mana-sprites", type=int, default=5)
    ap.add_argument("--artefacts", type=int, default=5)
    ap.add_argument("--magic-items", type=int, default=0)
    ap.add_argument("--game-time", type=int, default=45)
    ap.add_argument("--lives", type=int, default=1)
    ap.add_argument("--handicap0", type=int, default=0)
    ap.add_argument("--sp1", action="store_true")
    ap.add_argument("--stop-tick", type=int, default=20)
    ap.add_argument(
        "--require-oracle-channels",
        action="store_true",
        help="Fail if Wine/Native Quick Battle traces lack any of the 5 core MnmOracle.dll channels",
    )
    ap.add_argument(
        "--require-sim-channels",
        action="store_true",
        help="Fail if Wine/Native Quick Battle traces lack any of the 6 simulation MnmOracle.dll channels (37..42)",
    )
    ap.add_argument(
        "--pe32-ownerbrain-lockstep",
        action="store_true",
        help="Run native Quick Battle under Pe32DualOwnerBrain lockstep and enforce Channel 42 lockstepAvailable/clock/sourceCount",
    )
    args = ap.parse_args()

    if args.cmd == "probe":
        trace = run_wine_quick_battle(
            name=f"probe_r{args.region}_w{args.wizards}",
            region_index=args.region,
            wizard_count=args.wizards,
            mana=args.mana,
            health=args.health,
            places_of_power=args.pops,
            mana_sprites=args.mana_sprites,
            artefacts=args.artefacts,
            magic_items=args.magic_items,
            game_time=args.game_time,
            lives=args.lives,
            handicaps=(args.handicap0, 0, 0, 0),
            sp1_balance=args.sp1,
            stop_tick=args.stop_tick,
        )
        print(json.dumps(summarize_wine_qb(trace), indent=2))
        return 0

    if args.suite is not None:
        names = list(SCENARIOS.keys()) if args.suite == "all" else list(SCENARIO_SUITES[args.suite])
    else:
        names = list(SCENARIOS.keys()) if args.scenarios == "all" else [s.strip() for s in args.scenarios.split(",") if s.strip()]
    cache_dir = Path(args.cache_dir)
    cache_dir.mkdir(parents=True, exist_ok=True)
    dump_bin = Path(args.dump_bin) if args.dump_bin else None

    results = []
    exact = 0
    for name in names:
        sc = SCENARIOS[name]
        wine_cache = cache_dir / f"{name}.wine.json"
        if args.cmd == "run" or not wine_cache.exists():
            print(f"=== Running LIVE Wine Chaos.exe Quick Battle: {name} ===", flush=True)
            wine_trace = None
            for attempt in range(2):
                wine_trace = run_wine_quick_battle(
                    name=name,
                    region_index=sc["region"],
                    wizard_count=sc["wizards"],
                    mana=sc["mana"],
                    health=sc["health"],
                    places_of_power=sc["pops"],
                    mana_sprites=sc["manaSprites"],
                    artefacts=sc["artefacts"],
                    control_limit=sc["controlLimit"],
                    magic_items=sc["magicItems"],
                    lives=sc["lives"],
                    game_time=sc["gameTime"],
                    handicaps=sc["handicaps"],
                    sp1_balance=sc["sp1"],
                    command_script=sc.get("commandScript"),
                    mana_sprite_regen_rate=sc.get("manaSpriteRegenRate"),
                    stop_tick=sc["stopTick"],
                    timeout_s=max(90, 60 + sc["stopTick"] // 2),
                )
                got_wiz = summarize_wine_qb(wine_trace)["wizardCount"]
                if got_wiz == sc["wizards"] or attempt == 1:
                    break
                print(
                    f"  [RETRY] {name}: Wine lobby dropped a wizard-boot click "
                    f"(got {got_wiz} wizards, expected {sc['wizards']}); retrying once...",
                    flush=True,
                )
            assert wine_trace is not None
            wine_cache.write_text(json.dumps(wine_trace), encoding="utf-8")
        else:
            wine_trace = json.loads(wine_cache.read_text(encoding="utf-8"))

        ws = summarize_wine_qb(wine_trace)
        inferred_hc = infer_wine_handicaps(ws, sc)
        native_out = run_native_quick_battle(
            sc,
            dump_bin=dump_bin,
            actual_handicaps=inferred_hc,
            pe32_ownerbrain_lockstep=args.pe32_ownerbrain_lockstep,
        )
        res = diff_scenario(
            name,
            sc,
            wine_trace,
            native_out,
            require_oracle_channels=args.require_oracle_channels,
            require_sim_channels=args.require_sim_channels,
            require_ownerbrain_lockstep=args.pe32_ownerbrain_lockstep,
        )
        results.append(res)
        if res["status"] == "EXACT_MATCH":
            exact += 1
        print(f"  [{res['status']}] {name}: diffs={res['diffCount']} (inferred_handicaps={inferred_hc})", flush=True)
        for d in res["diffs"][:12]:
            print(f"      - {d}", flush=True)

    summary = {"total": len(results), "exactMatch": exact, "diverged": len(results) - exact}
    (cache_dir / "summary.json").write_text(json.dumps({"summary": summary, "results": results}, indent=2) + "\n")
    print(f"\nSUMMARY: {exact}/{len(results)} EXACT_MATCH", flush=True)
    return 0 if exact == len(results) else 1


if __name__ == "__main__":
    raise SystemExit(main())
