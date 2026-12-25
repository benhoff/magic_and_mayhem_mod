#!/usr/bin/env python3
"""Live mnm-native GUI End-to-End Walkthrough & Apple M1 OpenGL Audit Driver.

Strictly follows AGENTS.local.md for private KWin + Xwayland + D-Bus sessions:
- Unsets DISPLAY, WAYLAND_DISPLAY, XAUTHORITY, DBUS_SESSION_BUS_ADDRESS before KWin
- Private XDG_RUNTIME_DIR (short /tmp/mnm-gui-* path for 108-byte socket limit),
  private XDG_CONFIG_HOME/xdg-desktop-portal/portals.conf (default=none)
- Verifies glxinfo -B reports direct rendering: Yes, Accelerated: yes, Apple M1
- Verifies XTest pointer positioning via XTestFakeMotionEvent + XQueryPointer
- Runs clients with QT_QPA_PLATFORM=xcb and QT_XCB_GL_INTEGRATION=xcb_glx
- Stops clients before Xwayland and lets kwin_wayland exit with the driver
"""

from __future__ import annotations

import argparse
import ctypes
import ctypes.util
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

from PIL import Image, ImageChops, ImageStat


# ---------------------------------------------------------------------------
# X11 / XTest ctypes bindings (zero external xdotool dependency)
# ---------------------------------------------------------------------------
class X11Controller:
    def __init__(self, display_name: str) -> None:
        x11_name = ctypes.util.find_library("X11") or "libX11.so.6"
        xtst_name = ctypes.util.find_library("Xtst") or "libXtst.so.6"
        self.x11 = ctypes.CDLL(x11_name)
        self.xtst = ctypes.CDLL(xtst_name)

        self.x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
        self.x11.XFlush.argtypes = [ctypes.c_void_p]
        self.x11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
        self.x11.XDefaultRootWindow.argtypes = [ctypes.c_void_p]
        self.x11.XDefaultRootWindow.restype = ctypes.c_ulong
        self.x11.XQueryPointer.argtypes = [
            ctypes.c_void_p, ctypes.c_ulong,
            ctypes.POINTER(ctypes.c_ulong), ctypes.POINTER(ctypes.c_ulong),
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_int), ctypes.POINTER(ctypes.c_int),
            ctypes.POINTER(ctypes.c_uint),
        ]
        self.x11.XQueryPointer.restype = ctypes.c_int
        self.x11.XStringToKeysym.argtypes = [ctypes.c_char_p]
        self.x11.XStringToKeysym.restype = ctypes.c_ulong
        self.x11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        self.x11.XKeysymToKeycode.restype = ctypes.c_ubyte

        self.xtst.XTestFakeMotionEvent.argtypes = [
            ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong
        ]
        self.xtst.XTestFakeButtonEvent.argtypes = [
            ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong
        ]
        self.xtst.XTestFakeKeyEvent.argtypes = [
            ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong
        ]

        self.dpy = self.x11.XOpenDisplay(display_name.encode("ascii"))
        if not self.dpy:
            raise RuntimeError(f"XOpenDisplay({display_name!r}) failed")
        self.root = self.x11.XDefaultRootWindow(self.dpy)

    def close(self) -> None:
        if self.dpy:
            self.x11.XCloseDisplay(self.dpy)
            self.dpy = None

    def query_pointer(self) -> tuple[int, int]:
        root_ret = ctypes.c_ulong()
        child_ret = ctypes.c_ulong()
        rx = ctypes.c_int()
        ry = ctypes.c_int()
        wx = ctypes.c_int()
        wy = ctypes.c_int()
        mask = ctypes.c_uint()
        ok = self.x11.XQueryPointer(
            self.dpy, self.root,
            ctypes.byref(root_ret), ctypes.byref(child_ret),
            ctypes.byref(rx), ctypes.byref(ry),
            ctypes.byref(wx), ctypes.byref(wy),
            ctypes.byref(mask),
        )
        if not ok:
            raise RuntimeError("XQueryPointer failed")
        return int(rx.value), int(ry.value)

    def move(self, x: int, y: int) -> tuple[int, int]:
        self.xtst.XTestFakeMotionEvent(self.dpy, -1, int(x), int(y), 0)
        self.x11.XSync(self.dpy, 0)
        return self.query_pointer()

    def click(self, x: int, y: int, button: int = 1, hold_s: float = 0.05) -> None:
        self.move(x, y)
        time.sleep(0.04)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 1, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(hold_s)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 0, 0)
        self.x11.XSync(self.dpy, 0)

    def drag(self, x0: int, y0: int, x1: int, y1: int, button: int = 1, steps: int = 12) -> None:
        self.move(x0, y0)
        time.sleep(0.04)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 1, 0)
        self.x11.XSync(self.dpy, 0)
        for i in range(1, steps + 1):
            ix = int(round(x0 + (x1 - x0) * (i / steps)))
            iy = int(round(y0 + (y1 - y0) * (i / steps)))
            self.xtst.XTestFakeMotionEvent(self.dpy, -1, ix, iy, 0)
            self.x11.XSync(self.dpy, 0)
            time.sleep(0.02)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 0, 0)
        self.x11.XSync(self.dpy, 0)

    def key(self, keysym_name: str, hold_s: float = 0.05) -> None:
        ks = self.x11.XStringToKeysym(keysym_name.encode("ascii"))
        if not ks:
            raise RuntimeError(f"Unknown X11 keysym: {keysym_name!r}")
        kc = self.x11.XKeysymToKeycode(self.dpy, ks)
        if not kc:
            raise RuntimeError(f"No keycode for keysym: {keysym_name!r}")
        self.xtst.XTestFakeKeyEvent(self.dpy, kc, 1, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(hold_s)
        self.xtst.XTestFakeKeyEvent(self.dpy, kc, 0, 0)
        self.x11.XSync(self.dpy, 0)

    def type_text(self, text: str) -> None:
        for ch in text:
            if ch == " ":
                self.key("space")
            elif ch == "_":
                self.key("underscore")
            elif ch == "-":
                self.key("minus")
            else:
                self.key(ch)
            time.sleep(0.03)


def verify_glx(display: str) -> dict[str, Any]:
    env = os.environ.copy()
    env["DISPLAY"] = display
    res = subprocess.run(["glxinfo", "-B"], env=env, capture_output=True, text=True, timeout=15)
    out = res.stdout + "\n" + res.stderr
    direct = "direct rendering: Yes" in out
    accel = "Accelerated: yes" in out
    m = re.search(r"OpenGL renderer string:\s*(.+)", out)
    renderer = m.group(1).strip() if m else ""
    if not (direct and accel and "Apple M1" in renderer):
        raise RuntimeError(
            f"GL verification failed on {display}: direct={direct} accel={accel} renderer={renderer!r}\n{out}"
        )
    return {"display": display, "direct": direct, "accelerated": accel, "renderer": renderer}


def capture_root_png(display: str, out_path: Path, crop: tuple[int, int, int, int] | None = None) -> dict[str, Any]:
    env = os.environ.copy()
    env["DISPLAY"] = display
    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp_path = out_path.with_suffix(".raw.png")
    res = subprocess.run(
        ["import", "-window", "root", str(tmp_path)],
        env=env, capture_output=True, text=True, timeout=15,
    )
    if res.returncode != 0 or not tmp_path.exists():
        raise RuntimeError(f"import screenshot failed: rc={res.returncode} stderr={res.stderr}")
    with Image.open(tmp_path) as im:
        rgb = im.convert("RGB")
        if crop is not None:
            rgb = rgb.crop(crop)
        rgb.save(out_path)
        st = ImageStat.Stat(rgb)
        mean_rgb = [round(v, 2) for v in st.mean]
        stddev_rgb = [round(v, 2) for v in st.stddev]
        size = list(rgb.size)
    tmp_path.unlink(missing_ok=True)
    return {"path": str(out_path), "size": size, "meanRgb": mean_rgb, "stddevRgb": stddev_rgb}


def image_mae(a_path: Path, b_path: Path) -> float:
    with Image.open(a_path) as ia, Image.open(b_path) as ib:
        ra = ia.convert("RGB")
        rb = ib.convert("RGB")
        if ra.size != rb.size:
            rb = rb.resize(ra.size, Image.Resampling.NEAREST)
        diff = ImageChops.difference(ra, rb)
        return round(sum(ImageStat.Stat(diff).mean) / 3.0, 3)


def find_mnm_window_rect(display: str, title_substr: str = "Magic & Mayhem", timeout_s: float = 20.0) -> tuple[str, tuple[int, int, int, int]]:
    env = os.environ.copy()
    env["DISPLAY"] = display
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        res = subprocess.run(["xwininfo", "-root", "-tree"], env=env, capture_output=True, text=True, timeout=10)
        for line in res.stdout.splitlines():
            if title_substr in line:
                m_id = re.search(r"(0x[0-9a-fA-F]+)", line)
                m_geo = re.search(r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)\s+\+(-?\d+)\+(-?\d+)", line)
                if m_id and m_geo:
                    w, h = int(m_geo.group(1)), int(m_geo.group(2))
                    abs_x, abs_y = int(m_geo.group(5)), int(m_geo.group(6))
                    if w >= 600 and h >= 440:
                        return m_id.group(1), (abs_x, abs_y, abs_x + w, abs_y + h)
        time.sleep(0.25)
    raise RuntimeError(f"Window containing {title_substr!r} not found on {display} within {timeout_s}s")


# ---------------------------------------------------------------------------
# Inner driver (executed inside kwin_wayland --exit-with-session)
# ---------------------------------------------------------------------------
def run_inside_kwin(args: argparse.Namespace) -> int:
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    # Start private Xwayland with -displayfd
    r_fd, w_fd = os.pipe()
    os.set_inheritable(w_fd, True)
    xw_log = open(out_dir / "xwayland.log", "w", encoding="utf-8")
    xw_proc = subprocess.Popen(
        [
            "Xwayland",
            "-displayfd", str(w_fd),
            "-fullscreen",
            "-geometry", "1440x1000",
            "-nolisten", "tcp",
        ],
        pass_fds=(w_fd,),
        stdout=xw_log,
        stderr=subprocess.STDOUT,
    )
    os.close(w_fd)
    disp_bytes = b""
    deadline = time.monotonic() + 15.0
    while time.monotonic() < deadline and b"\n" not in disp_bytes:
        chunk = os.read(r_fd, 64)
        if not chunk:
            break
        disp_bytes += chunk
    os.close(r_fd)
    disp_num = disp_bytes.decode("ascii", errors="replace").strip()
    if not disp_num:
        xw_proc.terminate()
        raise RuntimeError("Xwayland did not report a display number")
    display = f":{disp_num}"
    os.environ["DISPLAY"] = display
    os.environ["QT_QPA_PLATFORM"] = "xcb"
    os.environ["QT_XCB_GL_INTEGRATION"] = "xcb_glx"

    # Update D-Bus activation environment without --systemd or --all (per AGENTS.local.md)
    subprocess.run(
        ["dbus-update-activation-environment", "WAYLAND_DISPLAY", "DISPLAY"],
        check=False, capture_output=True,
    )

    report: dict[str, Any] = {"mode": args.mode, "steps": [], "errors": []}
    try:
        # 1. Verify Apple M1 OpenGL
        gl_info = verify_glx(display)
        report["gl"] = gl_info
        print(f"[GL] Verified: {gl_info}", flush=True)

        # 2. Verify XTest pointer positioning
        x11 = X11Controller(display)
        try:
            px, py = x11.move(321, 234)
            if (px, py) != (321, 234):
                raise RuntimeError(f"XTest pointer check failed: requested (321,234), got ({px},{py})")
            report["xtestVerified"] = {"requested": [321, 234], "actual": [px, py]}
            print(f"[XTEST] Verified pointer tracking: ({px}, {py})", flush=True)

            if args.mode == "ui-audit":
                rc = run_ui_audit_mode(args, out_dir, report)
            elif args.mode == "live-walkthrough":
                rc = run_live_walkthrough_mode(args, out_dir, display, x11, report)
            else:
                raise RuntimeError(f"Unknown mode: {args.mode}")
        finally:
            x11.close()
    except Exception as exc:
        report["errors"].append(str(exc))
        print(f"[FATAL] {exc}", file=sys.stderr, flush=True)
        rc = 1
    finally:
        (out_dir / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        # Stop Xwayland cleanly before letting kwin_wayland exit
        if xw_proc.poll() is None:
            xw_proc.terminate()
            try:
                xw_proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                xw_proc.kill()
        xw_log.close()
    return rc


def run_ui_audit_mode(args: argparse.Namespace, out_dir: Path, report: dict[str, Any]) -> int:
    build_dir = Path(args.build_dir).resolve()
    assets_dir = Path(args.assets).resolve()
    audit_bin = build_dir / "pure-native-ui-audit"
    camp_bin = build_dir / "pure-native-campaign-test"
    sheet_path = out_dir / "ui_contact_sheet.png"
    dump_dir = out_dir / "ui_dumps"
    dump_dir.mkdir(parents=True, exist_ok=True)

    rc = 0
    for name, cmd in [
        ("pure-native-ui-audit", [str(audit_bin), str(assets_dir), "--ui-sheet", str(sheet_path), "--dump-dir", str(dump_dir)]),
        ("pure-native-campaign-test", [str(camp_bin), str(assets_dir)]),
    ]:
        t0 = time.monotonic()
        res = subprocess.run(cmd, capture_output=True, text=True, timeout=240)
        dt = round(time.monotonic() - t0, 2)
        (out_dir / f"{name}.stdout.log").write_text(res.stdout, encoding="utf-8")
        (out_dir / f"{name}.stderr.log").write_text(res.stderr, encoding="utf-8")
        step = {
            "name": name,
            "returncode": res.returncode,
            "wallSeconds": dt,
            "stdoutTail": res.stdout.splitlines()[-10:],
            "stderrLines": len(res.stderr.splitlines()),
            "stderrSample": res.stderr.splitlines()[:25],
        }
        report["steps"].append(step)
        print(f"[AUDIT] {name}: rc={res.returncode} ({dt}s) stderrLines={step['stderrLines']}", flush=True)
        for line in res.stdout.splitlines()[-5:]:
            print(f"  {line}", flush=True)
        if res.returncode != 0:
            rc = 1
    return rc


def run_live_walkthrough_mode(
    args: argparse.Namespace,
    out_dir: Path,
    display: str,
    x11: X11Controller,
    report: dict[str, Any],
) -> int:
    build_dir = Path(args.build_dir).resolve()
    assets_dir = Path(args.assets).resolve()
    mnm_bin = build_dir / "mnm-native"
    save_dir = out_dir / "live_saves"
    if save_dir.exists():
        shutil.rmtree(save_dir)
    save_dir.mkdir(parents=True, exist_ok=True)
    shots_dir = out_dir / "shots"
    shots_dir.mkdir(parents=True, exist_ok=True)

    def record(step_name: str, shot_name: str, crop: tuple[int, int, int, int] | None, extra: dict[str, Any] | None = None) -> Path:
        p = shots_dir / f"{shot_name}.png"
        meta = capture_root_png(display, p, crop=crop)
        rec = {"step": step_name, "shot": meta}
        if extra:
            rec.update(extra)
        report["steps"].append(rec)
        print(f"[STEP] {step_name:34s} meanRGB={meta['meanRgb']} std={meta['stddevRgb']} -> {p.name}", flush=True)
        return p

    def win_pt(rect: tuple[int, int, int, int], rx: float, ry: float) -> tuple[int, int]:
        x0, y0, x1, y1 = rect
        return int(round(x0 + (x1 - x0) * rx)), int(round(y0 + (y1 - y0) * ry))

    def menu_pt(rect: tuple[int, int, int, int], x800: float, y600: float, status_h: int = 26) -> tuple[int, int]:
        """Map authentic 800x600 interface coordinates through menuContentRect(size)."""
        x0, y0, x1, y1 = rect
        w = x1 - x0
        h = max(1, (y1 - y0) - status_h)
        if w * 3 >= h * 4:
            cw = int(round(h * 4 / 3))
            ch = h
        else:
            cw = w
            ch = int(round(w * 3 / 4))
        cx0 = x0 + (w - cw) // 2
        cy0 = y0 + (h - ch) // 2
        return int(round(cx0 + cw * (x800 / 800.0))), int(round(cy0 + ch * (y600 / 600.0)))

    def wait_for_battle_loaded(rect: tuple[int, int, int, int], label: str, timeout_s: float = 10.0) -> dict[str, Any]:
        """Poll until the dark 'Loading battlefield...' screen transitions to live GL terrain."""
        probe = shots_dir / f"_probe_{label}.png"
        deadline = time.monotonic() + timeout_s
        last_meta: dict[str, Any] = {}
        while time.monotonic() < deadline:
            last_meta = capture_root_png(display, probe, crop=rect)
            mr = last_meta["meanRgb"]
            # Loading overlay is near-black (~[7.8, 9.9, 12.8]); live GL terrain is brighter
            if (mr[0] + mr[1] + mr[2]) / 3.0 > 14.5:
                break
            time.sleep(0.35)
        probe.unlink(missing_ok=True)
        return last_meta

    def wait_until_screen_changes(
        rect: tuple[int, int, int, int], ref_path: Path, label: str, min_mae: float = 2.0, timeout_s: float = 8.0
    ) -> float:
        probe = shots_dir / f"_chg_{label}.png"
        deadline = time.monotonic() + timeout_s
        mae = 0.0
        while time.monotonic() < deadline:
            capture_root_png(display, probe, crop=rect)
            mae = image_mae(ref_path, probe)
            if mae >= min_mae:
                break
            time.sleep(0.35)
        probe.unlink(missing_ok=True)
        return mae

    def skip_intro_fmvs(rect: tuple[int, int, int, int]) -> None:
        """Skip Intro0.avi + Intro1.avi if playing, waiting briefly for Main Menu."""
        time.sleep(0.8)
        x11.key("space")
        time.sleep(0.45)
        x11.key("space")
        time.sleep(0.6)

    def stop_proc(proc: subprocess.Popen[str], label: str) -> dict[str, Any]:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)
        return {"label": label, "returncode": proc.returncode}

    # ------------------------------------------------------------------
    # JOURNEY 1: Main Menu -> Preferences -> Campaign -> RealmViewer ->
    # Character / Spellbox / Grimoire -> Region Entry -> Live Battle
    # (Live unpaused ticking, Move Pick, Spell Cast + Brownie spawn,
    # Drag Box, Camera Rotate Q/E, Roof Cut R, Minimap Pan + Home,
    # Commander C toggle, Perf HUD F3, QuickSave F5 -> QuickLoad F8,
    # Pause MiniMenu via Escape)
    # ------------------------------------------------------------------
    log_path = out_dir / "mnm_native_campaign.log"
    log_file = open(log_path, "w", encoding="utf-8")
    proc = subprocess.Popen(
        [
            str(mnm_bin),
            "--native-campaign",
            "--battle-assets", str(assets_dir),
            "--campaign-saves", str(save_dir),
            "--silent-audio",
        ],
        stdout=log_file,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
        report["campaignWindow"] = {"windowId": wid, "rect": list(rect)}
        print(f"[WIN] Found mnm-native window {wid} rect={rect}", flush=True)
        skip_intro_fmvs(rect)

        # 01. Main Menu (authentic 800x600 rects mapped through menuContentRect)
        p_main = record("01_main_menu", "01_main_menu", rect)

        # 02. Open Preferences (MainMenu TEXTBUTTON_4: 150,460,650,500) -> Cancel (530,530,760,570)
        x11.click(*menu_pt(rect, 400, 480))
        time.sleep(0.7)
        p_opts = record("02_preferences", "02_preferences", rect)
        report["steps"][-1]["diffFromMain"] = image_mae(p_main, p_opts)
        x11.click(*menu_pt(rect, 645, 550))
        time.sleep(0.6)

        # 03. Open New Game (MainMenu TEXTBUTTON_1: 150,310,650,350) -> skip Celtic.avi -> Realm Viewer
        x11.click(*menu_pt(rect, 400, 330))
        time.sleep(0.8)
        x11.key("space")  # Skip Celtic.avi realm intro FMV
        time.sleep(0.8)
        p_realm_tut = record("03_realm_viewer_tutorial", "03_realm_viewer_tutorial", rect)
        report["steps"][-1]["diffFromMain"] = image_mae(p_main, p_realm_tut)

        # Dismiss Realm Map tutorial card via Escape (guaranteed on RealmViewer!)
        x11.key("Escape")
        time.sleep(0.6)
        p_realm = record("04_realm_viewer_clean", "04_realm_viewer_clean", rect)
        report["steps"][-1]["diffFromTut"] = image_mae(p_realm_tut, p_realm)

        # 05. Open Character screen (RealmViewer top-right portrait icon) -> OK (160,550)
        x11.click(*win_pt(rect, 0.825, 0.045))
        time.sleep(0.7)
        p_char = record("05_character_screen", "05_character_screen", rect)
        report["steps"][-1]["diffFromRealm"] = image_mae(p_realm, p_char)
        x11.click(*menu_pt(rect, 160, 550))
        time.sleep(0.6)

        # 06. Open Spellbox (RealmViewer top-right chest icon) -> Escape back
        x11.click(*win_pt(rect, 0.935, 0.045))
        time.sleep(0.7)
        p_sb_before = record("06_spellbox_open", "06_spellbox_open", rect)
        report["steps"][-1]["diffFromRealm"] = image_mae(p_realm, p_sb_before)
        x11.key("Escape")
        time.sleep(0.6)

        # 07. Open Grimoire (RealmViewer top-right book icon) -> Escape back
        x11.click(*win_pt(rect, 0.875, 0.045))
        time.sleep(0.7)
        p_grim = record("07_grimoire", "07_grimoire", rect)
        report["steps"][-1]["diffFromRealm"] = image_mae(p_realm, p_grim)
        x11.key("Escape")
        time.sleep(0.6)

        # 08. Click Enter on Realm Viewer (bottom bar Enter button) -> Region Entry
        x11.click(*win_pt(rect, 0.635, 0.925))
        time.sleep(0.8)
        p_reg = record("08_region_entry", "08_region_entry", rect)
        report["steps"][-1]["diffFromRealm"] = image_mae(p_realm, p_reg)

        # 09. Click Enter Region (RegionEntry TEXTBUTTON_1: 50,510,325,560 -> center 187,535)
        x11.click(*menu_pt(rect, 187, 535))
        time.sleep(0.6)
        _, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
        # Wait dynamically for synchronous scene load to complete (do NOT send Space during load!)
        wait_for_battle_loaded(rect, "campaign_r1", timeout_s=12.0)
        time.sleep(0.6)
        p_battle_live = record("09_battle_live_unpaused", "09_battle_live_unpaused", rect)

        # 10. Real Right-click on terrain to move Cornelius + wait 1.0s (LIVE ticking!)
        mx, my = win_pt(rect, 0.58, 0.45)
        x11.click(mx, my, button=3)
        time.sleep(1.0)
        p_after_move = record("10_battle_after_move_rclick", "10_battle_after_move_rclick", rect)
        report["steps"][-1]["diffFromLive"] = image_mae(p_battle_live, p_after_move)

        # 11. Select Spell 1 (Summon Brownie) via '1' key + Right-click terrain to cast & complete!
        x11.key("1")
        time.sleep(0.35)
        cx_cast, cy_cast = win_pt(rect, 0.46, 0.50)
        x11.click(cx_cast, cy_cast, button=3)
        time.sleep(1.2)
        p_after_cast = record("11_battle_after_spell_cast", "11_battle_after_spell_cast", rect)
        report["steps"][-1]["diffFromMove"] = image_mae(p_after_move, p_after_cast)

        # 12. Real Left-drag box selection across center viewport
        dx0, dy0 = win_pt(rect, 0.35, 0.28)
        dx1, dy1 = win_pt(rect, 0.65, 0.60)
        x11.drag(dx0, dy0, dx1, dy1, button=1, steps=10)
        time.sleep(0.35)
        p_after_drag = record("12_battle_after_box_select", "12_battle_after_box_select", rect)

        # 13. Camera rotation (Q/E) + Roof cutaway (R) + Minimap pan + Home recenter
        x11.key("q")
        time.sleep(0.5)
        p_rot1 = record("13_battle_rotate_q", "13_battle_rotate_q", rect)
        report["steps"][-1]["diffFromDrag"] = image_mae(p_after_drag, p_rot1)
        x11.key("e")
        time.sleep(0.45)

        x11.key("r")
        time.sleep(0.4)
        p_roof = record("14_battle_roof_toggle", "14_battle_roof_toggle", rect)
        x11.key("r")
        time.sleep(0.35)

        x11.click(*win_pt(rect, 0.06, 0.80))
        time.sleep(0.5)
        p_pan = record("15_battle_minimap_pan", "15_battle_minimap_pan", rect)
        report["steps"][-1]["diffFromCast"] = image_mae(p_after_cast, p_pan)
        x11.key("Home")
        time.sleep(0.45)

        # 16. Toggle Commander bar (C) + Perf HUD (F3)
        x11.key("c")
        time.sleep(0.35)
        x11.key("F3")
        time.sleep(0.5)
        p_cmd_f3 = record("16_battle_commander_off_and_f3", "16_battle_commander_off_and_f3", rect)
        x11.key("c")
        time.sleep(0.3)
        x11.key("F3")
        time.sleep(0.3)

        # 17. QuickSave (F5) -> wait -> QuickLoad (F8) -> wait dynamically for checkpoint reload!
        x11.key("F5")
        time.sleep(0.7)
        p_f5 = record("17_battle_after_f5_save", "17_battle_after_f5_save", rect)
        x11.key("F8")
        time.sleep(0.8)
        wait_for_battle_loaded(rect, "f8_reload", timeout_s=10.0)
        wait_until_screen_changes(rect, p_f5, "f8_done", min_mae=0.5, timeout_s=6.0)
        time.sleep(0.5)
        p_f8 = record("18_battle_after_f8_reload", "18_battle_after_f8_reload", rect)
        report["steps"][-1]["diffFromF5"] = image_mae(p_f5, p_f8)

        # 19. Open Pause MiniMenu via Escape!
        x11.key("Escape")
        time.sleep(0.7)
        p_mini = record("19_battle_pause_minimenu", "19_battle_pause_minimenu", rect)
        report["steps"][-1]["diffFromF8"] = image_mae(p_f8, p_mini)
    finally:
        report["campaignExit"] = stop_proc(proc, "mnm-native-campaign")
        log_file.close()

    # ------------------------------------------------------------------
    # JOURNEY 2: Quick Battle (Main Menu -> Quick Battle -> Single Player ->
    # Map Selection -> Start -> Live Battle + Rotate)
    # ------------------------------------------------------------------
    qb_log_path = out_dir / "mnm_native_quickbattle.log"
    qb_log_file = open(qb_log_path, "w", encoding="utf-8")
    qb_proc = subprocess.Popen(
        [
            str(mnm_bin),
            "--native-campaign",
            "--battle-assets", str(assets_dir),
            "--campaign-saves", str(save_dir),
            "--silent-audio",
        ],
        stdout=qb_log_file,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        _, qrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
        skip_intro_fmvs(qrect)
        # MainMenu TEXTBUTTON_3 = Quick Battle (150,410,650,450 -> center 400,430)
        x11.click(*menu_pt(qrect, 400, 430))
        time.sleep(0.8)
        p_qb_setup = record("20_quick_battle_setup", "20_quick_battle_setup", qrect)

        # SinglePlayerBattle Map button (below top native toolbar!)
        x11.click(*win_pt(qrect, 0.525, 0.30))
        time.sleep(0.7)
        p_qb_maps = record("21_quick_battle_maps", "21_quick_battle_maps", qrect)
        report["steps"][-1]["diffFromQbSetup"] = image_mae(p_qb_setup, p_qb_maps)
        x11.key("Escape")
        time.sleep(0.6)

        # SinglePlayerBattle Start button (bottom-right of parchment panel)
        x11.click(*win_pt(qrect, 0.785, 0.84))
        time.sleep(0.6)
        _, qrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
        wait_for_battle_loaded(qrect, "quick_battle", timeout_s=12.0)
        time.sleep(0.6)
        p_qb_live = record("22_quick_battle_live_gl", "22_quick_battle_live_gl", qrect)
        x11.key("q")
        time.sleep(0.5)
        p_qb_rot = record("23_quick_battle_rotated", "23_quick_battle_rotated", qrect)
        report["steps"][-1]["diffFromQbLive"] = image_mae(p_qb_live, p_qb_rot)
    finally:
        report["quickBattleExit"] = stop_proc(qb_proc, "mnm-native-quickbattle")
        qb_log_file.close()

    # ------------------------------------------------------------------
    # JOURNEY 3: Tutorial Island (--native-tutorial) with live Hermes!
    # ------------------------------------------------------------------
    tut_log_path = out_dir / "mnm_native_tutorial.log"
    tut_log_file = open(tut_log_path, "w", encoding="utf-8")
    tut_proc = subprocess.Popen(
        [
            str(mnm_bin),
            "--native-tutorial",
            "--battle-assets", str(assets_dir),
            "--campaign-saves", str(save_dir),
            "--silent-audio",
        ],
        stdout=tut_log_file,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        _, trect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
        wait_for_battle_loaded(trect, "tutorial_hermes", timeout_s=12.0)
        # Wait 1.5s for live ticking + Hermes's opening dialogue card to appear!
        time.sleep(1.5)
        p_tut1 = record("24_tutorial_hermes_opening", "24_tutorial_hermes_opening", trect)
        x11.key("space")
        time.sleep(1.0)
        p_tut2 = record("25_tutorial_hermes_next", "25_tutorial_hermes_next", trect)
        report["steps"][-1]["diffFromTut1"] = image_mae(p_tut1, p_tut2)
    finally:
        report["tutorialExit"] = stop_proc(tut_proc, "mnm-native-tutorial")
        tut_log_file.close()

    # Check logs for unexpected crashes/warnings
    for lp in (log_path, qb_log_path, tut_log_path):
        txt = lp.read_text(encoding="utf-8", errors="replace")
        bad = [ln for ln in txt.splitlines() if any(k in ln for k in ("FATAL", "ASSERT", "Segmentation", "Abort", "GL_INVALID", "QOpenGL", "QWidget::", "error:", "Warning:"))]
        report.setdefault("logAudit", {})[lp.name] = {
            "totalLines": len(txt.splitlines()),
            "flaggedLines": bad[:40],
        }
    return 0


# ---------------------------------------------------------------------------
# Outer launcher: spawns private dbus-run-session + kwin_wayland
# ---------------------------------------------------------------------------
def main() -> int:
    ap = argparse.ArgumentParser(description="Live mnm-native GUI walkthrough on real Apple M1 OpenGL")
    ap.add_argument("--mode", choices=("ui-audit", "live-walkthrough"), required=True)
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--assets", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--coords-json", default="")
    ap.add_argument("--inside-kwin", action="store_true", help=argparse.SUPPRESS)
    args = ap.parse_args()

    if args.inside_kwin:
        return run_inside_kwin(args)

    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    sess_dir = Path(tempfile.mkdtemp(prefix="mnm-gui-", dir="/tmp"))
    try:
        runtime_dir = sess_dir / "rt"
        cfg_dir = sess_dir / "cfg"
        cache_dir = sess_dir / "cache"
        data_dir = sess_dir / "data"
        for d in (runtime_dir, cfg_dir, cache_dir, data_dir):
            d.mkdir(parents=True, exist_ok=True)
        os.chmod(runtime_dir, 0o700)

        portal_dir = cfg_dir / "xdg-desktop-portal"
        portal_dir.mkdir(parents=True, exist_ok=True)
        (portal_dir / "portals.conf").write_text("[preferred]\ndefault=none\n", encoding="utf-8")

        env = os.environ.copy()
        for k in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS"):
            env.pop(k, None)
        env["XDG_RUNTIME_DIR"] = str(runtime_dir)
        env["XDG_CONFIG_HOME"] = str(cfg_dir)
        env["XDG_CACHE_HOME"] = str(cache_dir)
        env["XDG_DATA_HOME"] = str(data_dir)

        # Write tiny wrapper script for --exit-with-session (takes single executable path)
        driver_sh = sess_dir / "driver.sh"
        inner_cmd = [
            sys.executable, "-B", str(Path(__file__).resolve()),
            "--inside-kwin",
            "--mode", args.mode,
            "--build-dir", str(Path(args.build_dir).resolve()),
            "--assets", str(Path(args.assets).resolve()),
            "--out", str(out_dir),
        ]
        if args.coords_json:
            inner_cmd += ["--coords-json", str(Path(args.coords_json).resolve())]
        import shlex
        driver_sh.write_text(
            "#!/usr/bin/env bash\nset -Eeuo pipefail\n"
            + "exec " + " ".join(shlex.quote(c) for c in inner_cmd) + "\n",
            encoding="utf-8",
        )
        os.chmod(driver_sh, 0o755)

        kwin_log = open(out_dir / "kwin.log", "w", encoding="utf-8")
        try:
            res = subprocess.run(
                [
                    "dbus-run-session", "--",
                    "kwin_wayland",
                    "--virtual",
                    "--width", "1440",
                    "--height", "1000",
                    "--no-lockscreen",
                    "--no-global-shortcuts",
                    "--socket", "mnm-gui-wl",
                    "--exit-with-session", str(driver_sh),
                ],
                env=env,
                stdout=kwin_log,
                stderr=subprocess.STDOUT,
                timeout=360,
            )
        finally:
            kwin_log.close()

        # Check kwin_wayland exit & report.json
        rep_path = out_dir / "report.json"
        if rep_path.exists():
            rep = json.loads(rep_path.read_text(encoding="utf-8"))
            print(f"[DONE] mode={args.mode} kwin_rc={res.returncode} errors={len(rep.get('errors', []))}", flush=True)
            if rep.get("errors"):
                for e in rep["errors"]:
                    print(f"  ERROR: {e}", file=sys.stderr)
                return 1
        return res.returncode
    finally:
        shutil.rmtree(sess_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
