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
        self.x11.XMoveResizeWindow.argtypes = [
            ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_int, ctypes.c_uint, ctypes.c_uint
        ]
        self.x11.XRaiseWindow.argtypes = [ctypes.c_void_p, ctypes.c_ulong]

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

    def move_resize_window(self, wid_hex: str, x: int, y: int, w: int, h: int) -> None:
        win = ctypes.c_ulong(int(wid_hex, 16))
        self.x11.XMoveResizeWindow(self.dpy, win, int(x), int(y), ctypes.c_uint(int(w)), ctypes.c_uint(int(h)))
        self.x11.XSync(self.dpy, 0)

    def raise_window(self, wid_hex: str) -> None:
        win = ctypes.c_ulong(int(wid_hex, 16))
        self.x11.XRaiseWindow(self.dpy, win)
        self.x11.XSync(self.dpy, 0)

    def click(self, x: int, y: int, button: int = 1, hold_s: float = 0.05) -> None:
        self.move(x, y)
        time.sleep(0.04)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 1, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(hold_s)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 0, 0)
        self.x11.XSync(self.dpy, 0)

    def click_with_mod(
        self, mod_keysym: str, x: int, y: int, button: int = 1, hold_s: float = 0.05
    ) -> None:
        mks = self.x11.XStringToKeysym(mod_keysym.encode("ascii"))
        if not mks:
            raise RuntimeError(f"Unknown X11 modifier keysym: {mod_keysym!r}")
        mkc = self.x11.XKeysymToKeycode(self.dpy, mks)
        if not mkc:
            raise RuntimeError(f"No keycode for modifier keysym: {mod_keysym!r}")
        self.move(x, y)
        time.sleep(0.04)
        self.xtst.XTestFakeKeyEvent(self.dpy, mkc, 1, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(0.03)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 1, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(hold_s)
        self.xtst.XTestFakeButtonEvent(self.dpy, button, 0, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(0.03)
        self.xtst.XTestFakeKeyEvent(self.dpy, mkc, 0, 0)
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

    def key_combo(self, mod_keysym: str, keysym_name: str, hold_s: float = 0.05) -> None:
        mks = self.x11.XStringToKeysym(mod_keysym.encode("ascii"))
        ks = self.x11.XStringToKeysym(keysym_name.encode("ascii"))
        if not mks or not ks:
            raise RuntimeError(f"Unknown X11 keysym combo: {mod_keysym!r}+{keysym_name!r}")
        mkc = self.x11.XKeysymToKeycode(self.dpy, mks)
        kc = self.x11.XKeysymToKeycode(self.dpy, ks)
        if not mkc or not kc:
            raise RuntimeError(f"No keycode for combo: {mod_keysym!r}+{keysym_name!r}")
        self.xtst.XTestFakeKeyEvent(self.dpy, mkc, 1, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(0.02)
        self.xtst.XTestFakeKeyEvent(self.dpy, kc, 1, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(hold_s)
        self.xtst.XTestFakeKeyEvent(self.dpy, kc, 0, 0)
        self.x11.XSync(self.dpy, 0)
        time.sleep(0.02)
        self.xtst.XTestFakeKeyEvent(self.dpy, mkc, 0, 0)
        self.x11.XSync(self.dpy, 0)

    def type_text(self, text: str) -> None:
        for ch in text:
            if ch == " ":
                self.key("space")
            elif ch == "_":
                self.key_combo("Shift_L", "minus")
            elif ch == "-":
                self.key("minus")
            elif ch == ".":
                self.key("period")
            elif ch == "/":
                self.key("slash")
            elif "A" <= ch <= "Z":
                self.key_combo("Shift_L", ch.lower())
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


def region_mae(a_path: Path, b_path: Path, rel_box: tuple[float, float, float, float]) -> float:
    """Compute RGB MAE inside a normalized (rx0, ry0, rx1, ry1) sub-rectangle."""
    with Image.open(a_path) as ia, Image.open(b_path) as ib:
        ra = ia.convert("RGB")
        rb = ib.convert("RGB")
        if ra.size != rb.size:
            rb = rb.resize(ra.size, Image.Resampling.NEAREST)
        w, h = ra.size
        box = (
            max(0, min(w - 1, int(round(w * rel_box[0])))),
            max(0, min(h - 1, int(round(h * rel_box[1])))),
            max(1, min(w, int(round(w * rel_box[2])))),
            max(1, min(h, int(round(h * rel_box[3])))),
        )
        diff = ImageChops.difference(ra.crop(box), rb.crop(box))
        return round(sum(ImageStat.Stat(diff).mean) / 3.0, 3)


def find_mnm_window_rect(
    display: str,
    title_substr: str = "Magic & Mayhem",
    timeout_s: float = 20.0,
    min_w: int = 600,
    min_h: int = 440,
) -> tuple[str, tuple[int, int, int, int]]:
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
                    if w >= min_w and h >= min_h:
                        return m_id.group(1), (abs_x, abs_y, abs_x + w, abs_y + h)
        time.sleep(0.25)
    raise RuntimeError(f"Window containing {title_substr!r} not found on {display} within {timeout_s}s")


def get_mnm_window_title(display: str, title_prefix: str = "Magic & Mayhem") -> str:
    """Query the current title of the active Magic & Mayhem main window (survives GLX wid recreation)."""
    env = os.environ.copy()
    env["DISPLAY"] = display
    res = subprocess.run(["xwininfo", "-root", "-tree"], env=env, capture_output=True, text=True, timeout=10)
    for line in res.stdout.splitlines():
        if title_prefix in line:
            m_geo = re.search(r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)\s+\+(-?\d+)\+(-?\d+)", line)
            m_title = re.search(r'"([^"]*)"', line)
            if m_geo and m_title:
                w, h = int(m_geo.group(1)), int(m_geo.group(2))
                if w >= 600 and h >= 440:
                    return m_title.group(1)
    return ""


def list_mnm_windows(
    display: str,
    title_prefix: str = "Magic & Mayhem",
    min_w: int = 500,
    min_h: int = 400,
) -> list[tuple[str, str, tuple[int, int, int, int]]]:
    """List all top-level Magic & Mayhem windows as (wid, title, (x0, y0, x1, y1))."""
    env = os.environ.copy()
    env["DISPLAY"] = display
    res = subprocess.run(["xwininfo", "-root", "-tree"], env=env, capture_output=True, text=True, timeout=10)
    found: list[tuple[str, str, tuple[int, int, int, int]]] = []
    for line in res.stdout.splitlines():
        if title_prefix in line:
            m_id = re.search(r"(0x[0-9a-fA-F]+)", line)
            m_geo = re.search(r"(\d+)x(\d+)\+(-?\d+)\+(-?\d+)\s+\+(-?\d+)\+(-?\d+)", line)
            m_title = re.search(r'"([^"]*)"', line)
            if m_id and m_geo and m_title:
                w, h = int(m_geo.group(1)), int(m_geo.group(2))
                abs_x, abs_y = int(m_geo.group(5)), int(m_geo.group(6))
                if w >= min_w and h >= min_h:
                    found.append((m_id.group(1), m_title.group(1), (abs_x, abs_y, abs_x + w, abs_y + h)))
    return found


def wait_for_window_side_title(
    display: str,
    side: str,
    substrs: str | tuple[str, ...],
    timeout_s: float = 15.0,
) -> tuple[str, str, tuple[int, int, int, int]]:
    """Wait until the window on 'left' (x0 < 500) or 'right' (x0 >= 500) matches substrs."""
    wanted = (substrs,) if isinstance(substrs, str) else substrs
    deadline = time.monotonic() + timeout_s
    last_seen: list[tuple[str, str, tuple[int, int, int, int]]] = []
    while time.monotonic() < deadline:
        last_seen = list_mnm_windows(display)
        for wid, title, rect in last_seen:
            is_left = rect[0] < 500
            if (side == "left" and is_left) or (side == "right" and not is_left):
                if any(s in title for s in wanted):
                    return wid, title, rect
        time.sleep(0.2)
    raise RuntimeError(
        f"Window on {side!r} did not match {wanted!r} within {timeout_s}s; seen={last_seen!r}"
    )


def get_window_wm_state(display: str, wid: str) -> str:
    env = os.environ.copy()
    env["DISPLAY"] = display
    res = subprocess.run(
        ["xprop", "-id", wid, "_NET_WM_STATE"],
        env=env, capture_output=True, text=True, timeout=10,
    )
    return res.stdout.strip()


def wait_for_title(
    display: str,
    _wid: str,
    substrs: str | tuple[str, ...],
    timeout_s: float = 12.0,
) -> str:
    wanted = (substrs,) if isinstance(substrs, str) else substrs
    deadline = time.monotonic() + timeout_s
    last_title = ""
    while time.monotonic() < deadline:
        last_title = get_mnm_window_title(display)
        if any(s in last_title for s in wanted):
            return last_title
        time.sleep(0.2)
    raise RuntimeError(
        f"Main window title did not match {wanted!r} within {timeout_s}s (last title: {last_title!r})"
    )


def resolve_default_sav_fixture(explicit: str) -> Path | None:
    if explicit:
        p = Path(explicit).resolve()
        return p if p.is_file() else None
    here = Path(__file__).resolve()
    roots = [here.parent.parent]
    # Also inspect main checkout root when running from working/worktrees/<name>/tools/...
    for idx, parent in enumerate(here.parents):
        if parent.name == "worktrees" and idx + 2 < len(here.parents):
            roots.append(here.parents[idx + 2])
            break
    rel_candidates = [
        "working/forest-post-load-presentation-custody/live-roundtrip/forest-post-load-presentation.sav",
        "working/milestone-sav/Celtic_R6/saves/ms_1.sav",
        "working/milestone-sav/Medieval_R15/saves/ms_1.sav",
    ]
    for r in roots:
        for rel in rel_candidates:
            cand = r / rel
            if cand.is_file():
                return cand
    return None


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

    report: dict[str, Any] = {"mode": args.mode, "part": args.part, "steps": [], "checks": [], "errors": []}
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
    replay_bin = build_dir / "pure-native-battle-replay-test"
    sheet_path = out_dir / "ui_contact_sheet.png"
    dump_dir = out_dir / "ui_dumps"
    dump_dir.mkdir(parents=True, exist_ok=True)

    suites = [
        ("pure-native-ui-audit", [str(audit_bin), str(assets_dir), "--ui-sheet", str(sheet_path), "--dump-dir", str(dump_dir)]),
        ("pure-native-campaign-test", [str(camp_bin), str(assets_dir)]),
    ]
    if replay_bin.is_file():
        suites.append(("pure-native-battle-replay-test", [str(replay_bin), str(assets_dir)]))

    rc = 0
    for name, cmd in suites:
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
        """Poll until the dark 'Loading battlefield...' viewport transitions to live GL terrain."""
        probe = shots_dir / f"_probe_{label}.png"
        deadline = time.monotonic() + timeout_s
        last_meta: dict[str, Any] = {}
        while time.monotonic() < deadline:
            last_meta = capture_root_png(display, probe, crop=rect)
            # Sample the central 3D GL viewport (excluding top toolbar & bottom HUD)
            with Image.open(probe) as im:
                rgb = im.convert("RGB")
                w, h = rgb.size
                vp = rgb.crop((int(w * 0.12), int(h * 0.24), int(w * 0.88), int(h * 0.66)))
                vp_mean = sum(ImageStat.Stat(vp).mean) / 3.0
            if vp_mean > 11.0:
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
        """Focus the campaign window and skip Intro0.avi + Intro1.avi until Main Menu is active."""
        time.sleep(0.5)
        deadline = time.monotonic() + 12.0
        while time.monotonic() < deadline:
            cur_t = get_mnm_window_title(display)
            if "Pure Native Campaign" in cur_t:
                return
            x11.click(*win_pt(rect, 0.5, 0.5))
            time.sleep(0.35)
            cur_t = get_mnm_window_title(display)
            if "Pure Native Campaign" in cur_t:
                return
            x11.key("Escape")
            time.sleep(0.45)

    def stop_proc(proc: subprocess.Popen[str], label: str) -> dict[str, Any]:
        if proc.poll() is None:
            proc.terminate()
            try:
                proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait(timeout=5)
        return {"label": label, "returncode": proc.returncode}

    def modal_btn_pt(rect: tuple[int, int, int, int], button_idx: int = 0) -> tuple[int, int]:
        """Exact center of NativeConfirmModal button0 (Yes/Resume) or button1 (No/Cancel)."""
        x0, y0, x1, y1 = rect
        w = x1 - x0
        h = y1 - y0
        max_w = max(280, w - 64)
        max_h = max(180, h - 64)
        # Bitmaps/dlgback 800x600.bmp is 416x280
        scale = min(1.15, max_w / 416.0, max_h / 280.0)
        pw = max(260, int(round(416 * scale)))
        ph = max(170, int(round(280 * scale)))
        pl = x0 + (w - pw) // 2
        pt = y0 + (h - ph) // 2
        btn_y = pt + ph - int(round(ph * 0.22))
        btn_x = pl + int(round(pw * (0.30 if button_idx == 0 else 0.70)))
        return btn_x, btn_y

    def sb_menu_pt(
        rect: tuple[int, int, int, int],
        x800: float,
        y600: float,
        top_bar_h: int = 86,
        status_h: int = 26,
    ) -> tuple[int, int]:
        """Map 800x600 SinglePlayerBattleWidget coords below quickBattleSkirmishBar."""
        x0, y0, x1, y1 = rect
        sub_rect = (x0, y0 + top_bar_h, x1, y1 - status_h)
        return menu_pt(sub_rect, x800, y600, status_h=0)

    def check(name: str, ok: bool, detail: str) -> None:
        report["checks"].append({"name": name, "ok": bool(ok), "detail": detail})
        tag = "PASS" if ok else "FAIL"
        print(f"[CHECK] {tag:4s} {name}: {detail}", flush=True)
        if not ok:
            report["errors"].append(f"Check {name} failed: {detail}")

    def launch_mnm(
        extra_args: list[str],
        log_path: Path,
        saves_root: Path | None = None,
    ) -> tuple[subprocess.Popen[str], Any]:
        lf = open(log_path, "w", encoding="utf-8")
        cmd = [
            str(mnm_bin),
            *extra_args,
            "--battle-assets", str(assets_dir),
            "--silent-audio",
        ]
        if saves_root is not None:
            cmd += ["--campaign-saves", str(saves_root)]
        p = subprocess.Popen(
            cmd,
            stdout=lf,
            stderr=subprocess.STDOUT,
            text=True,
        )
        return p, lf

    def audit_logs(log_paths: list[Path]) -> None:
        for lp in log_paths:
            if not lp.exists():
                continue
            txt = lp.read_text(encoding="utf-8", errors="replace")
            bad = [
                ln
                for ln in txt.splitlines()
                if any(
                    k in ln
                    for k in (
                        "FATAL",
                        "ASSERT",
                        "Segmentation",
                        "Abort",
                        "GL_INVALID",
                        "QOpenGL",
                        "QWidget::",
                        "error:",
                        "Warning:",
                    )
                )
            ]
            report.setdefault("logAudit", {})[lp.name] = {
                "totalLines": len(txt.splitlines()),
                "flaggedLines": bad[:40],
            }

    audited_logs: list[Path] = []
    run_part1 = args.part in ("all", "1")
    run_part2 = args.part in ("all", "2")
    run_part3 = args.part in ("all", "3")
    run_part4 = args.part in ("all", "4")
    run_part5 = args.part in ("all", "5")
    run_part6 = args.part in ("all", "6")
    run_part7 = args.part in ("all", "7")

    # ==================================================================
    # PART 1: Campaign UI, Live Battle Controls & Tutorial Island
    # ==================================================================
    if run_part1:
        log_path = out_dir / "mnm_native_campaign.log"
        audited_logs.append(log_path)
        proc, log_file = launch_mnm(["--native-campaign"], log_path, save_dir)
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
            record("14_battle_roof_toggle", "14_battle_roof_toggle", rect)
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
            record("16_battle_commander_off_and_f3", "16_battle_commander_off_and_f3", rect)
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

        # Tutorial Island (--native-tutorial) with live Hermes
        tut_log_path = out_dir / "mnm_native_tutorial.log"
        audited_logs.append(tut_log_path)
        tut_proc, tut_log_file = launch_mnm(["--native-tutorial"], tut_log_path, save_dir)
        try:
            _, trect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            wait_for_battle_loaded(trect, "tutorial_hermes", timeout_s=12.0)
            time.sleep(1.5)
            p_tut1 = record("20_tutorial_hermes_opening", "20_tutorial_hermes_opening", trect)
            x11.key("space")
            time.sleep(1.0)
            p_tut2 = record("21_tutorial_hermes_next", "21_tutorial_hermes_next", trect)
            report["steps"][-1]["diffFromTut1"] = image_mae(p_tut1, p_tut2)
        finally:
            report["tutorialExit"] = stop_proc(tut_proc, "mnm-native-tutorial")
            tut_log_file.close()

    # ==================================================================
    # PART 2: Persistence, .sav Resume Battle Modal, MNMREP01 Replay
    # Browser, and Quick Battle Portmanteau -> Live Battle -> Outcome
    # ==================================================================
    if run_part2:
        p2_save_dir = out_dir / "part2_saves"
        if p2_save_dir.exists():
            shutil.rmtree(p2_save_dir)
        p2_save_dir.mkdir(parents=True, exist_ok=True)

        # --------------------------------------------------------------
        # JOURNEY 4A: Save Campaign -> Clean Quit via GUI Confirm Modal
        # --------------------------------------------------------------
        p2_save_log = out_dir / "mnm_native_p2_save.log"
        audited_logs.append(p2_save_log)
        p2_proc1, p2_lf1 = launch_mnm(["--native-campaign"], p2_save_log, p2_save_dir)
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(rect)
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)

            # New Game -> skip Celtic.avi -> dismiss Realm Map tutorial
            x11.click(*menu_pt(rect, 400, 330))
            time.sleep(0.8)
            x11.key("space")
            wait_for_title(display, wid, "Realm Viewer", timeout_s=12.0)
            time.sleep(0.5)
            x11.key("Escape")
            time.sleep(0.5)

            # Open Spell Box -> assign Brimstone (item 0) to Law talisman 0 -> OK
            x11.click(*win_pt(rect, 0.935, 0.045))
            wait_for_title(display, wid, "Spell Box", timeout_s=8.0)
            time.sleep(0.4)
            x11.click(*menu_pt(rect, 332, 136))  # Pick up Item 0
            time.sleep(0.25)
            x11.click(*menu_pt(rect, 240, 50))   # Place on Law Talisman 0
            time.sleep(0.35)
            x11.click(*menu_pt(rect, 636, 76))   # Click OK
            wait_for_title(display, wid, "Realm Viewer", timeout_s=8.0)
            time.sleep(0.4)

            # Open Save Campaign via Realm Viewer's Options -> MiniMenu -> Save Game
            # (or direct status bar 'Save Campaign' button; test the status bar button!)
            # Permanent status bar right-to-left: Music On (~82), Replays (~68), Save Library (~92),
            # Tutorial (~66), Save Campaign (~106)
            x0, y0, x1, y1 = rect
            save_campaign_btn = (x1 - 365, y1 - 13)
            x11.click(*save_campaign_btn)
            wait_for_title(display, wid, "Save Campaign", timeout_s=8.0)
            time.sleep(0.4)
            p_save_scr = record("p2_01_save_campaign_screen", "p2_01_save_campaign_screen", rect)

            # Type save name 'part2-hero' into EDITBOX_1 (center 400, 171) and click Save (145, 555)
            x11.click(*menu_pt(rect, 400, 171))
            time.sleep(0.2)
            x11.type_text("part2-hero")
            time.sleep(0.25)
            p_save_typed = record("p2_02_save_campaign_named", "p2_02_save_campaign_named", rect)
            report["steps"][-1]["diffFromBlank"] = image_mae(p_save_scr, p_save_typed)
            x11.click(*menu_pt(rect, 145, 555))
            wait_for_title(display, wid, "Realm Viewer", timeout_s=8.0)
            time.sleep(0.4)

            saved_json = p2_save_dir / "part2-hero.json"
            saved_mnmc = p2_save_dir / "part2-hero.mnmc"
            json_ok = False
            loadout_len = 0
            if saved_json.is_file():
                jdata = json.loads(saved_json.read_text(encoding="utf-8"))
                loadout_len = len(jdata.get("talisman_loadout", []))
                json_ok = loadout_len >= 1
            check(
                "campaign_save_files_persisted",
                saved_json.is_file() and saved_mnmc.is_file() and json_ok,
                f"json={saved_json.is_file()} mnmc={saved_mnmc.is_file()} talisman_loadout={loadout_len}",
            )

            # Return to Main Menu (Escape) -> Quit (400, 530) -> Confirm Yes (clean exit rc=0!)
            x11.key("Escape")
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=8.0)
            time.sleep(0.4)
            x11.click(*menu_pt(rect, 400, 530))
            time.sleep(0.5)
            p_quit_modal = record("p2_03_quit_confirm_modal", "p2_03_quit_confirm_modal", rect)
            x11.click(*modal_btn_pt(rect, 0))
            try:
                rc_quit = p2_proc1.wait(timeout=10.0)
            except subprocess.TimeoutExpired:
                rc_quit = -999
            check("campaign_clean_gui_quit", rc_quit == 0, f"returncode={rc_quit}")
        finally:
            report["p2SaveExit"] = stop_proc(p2_proc1, "mnm-native-p2-save")
            p2_lf1.close()

        # --------------------------------------------------------------
        # JOURNEY 4B + 5 + 6: Relaunch -> Load Game -> Save Library ->
        # .sav Resume Battle Modal -> Save MNMREP01 Replay -> Replay Browser
        # --------------------------------------------------------------
        sav_src = resolve_default_sav_fixture(args.sav_fixture)
        check(
            "sav_fixture_available",
            sav_src is not None and sav_src.is_file(),
            f"fixture={sav_src}",
        )
        if sav_src is not None and sav_src.is_file():
            shutil.copy2(sav_src, p2_save_dir / "forest_midbattle.sav")

        p2_load_log = out_dir / "mnm_native_p2_load_sav_replay.log"
        audited_logs.append(p2_load_log)
        p2_proc2, p2_lf2 = launch_mnm(["--native-campaign"], p2_load_log, p2_save_dir)
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(rect)
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)

            # Open Load Game from Main Menu (TEXTBUTTON_2: 150,360,650,400 -> center 400, 380)
            x11.click(*menu_pt(rect, 400, 380))
            wait_for_title(display, wid, "Load Campaign", timeout_s=8.0)
            time.sleep(0.5)
            p_load_scr = record("p2_04_load_game_screen", "p2_04_load_game_screen", rect)

            # Click Load (TEXTBUTTON_1: 70,530,220,580 -> center 145, 555)
            x11.click(*menu_pt(rect, 145, 555))
            wait_for_title(display, wid, "Realm Viewer", timeout_s=10.0)
            time.sleep(0.6)
            p_loaded_realm = record("p2_05_loaded_realm_viewer", "p2_05_loaded_realm_viewer", rect)
            check(
                "load_game_restores_realm_viewer",
                image_mae(p_load_scr, p_loaded_realm) > 5.0,
                f"MAE={image_mae(p_load_scr, p_loaded_realm)}",
            )

            # Open Save Library via status bar 'Save Library' button
            x0, y0, x1, y1 = rect
            save_lib_btn = (x1 - 196, y1 - 13)
            x11.click(*save_lib_btn)
            wait_for_title(display, wid, "Save Library", timeout_s=8.0)
            time.sleep(0.5)
            p_savelib_all = record("p2_06_save_library_all", "p2_06_save_library_all", rect)

            # Filter Save Library to "Legacy .sav" (index 5 in saveLibraryFilterCombo at top-right)
            filter_combo_pt = (x1 - 75, y0 + 30)
            x11.click(*filter_combo_pt)
            time.sleep(0.3)
            for _ in range(5):
                x11.key("Down")
                time.sleep(0.08)
            x11.key("Return")
            time.sleep(0.5)
            p_savelib_sav = record("p2_07_save_library_legacy_sav", "p2_07_save_library_legacy_sav", rect)
            check(
                "save_library_filter_legacy_sav",
                image_mae(p_savelib_all, p_savelib_sav) > 0.5,
                f"MAE={image_mae(p_savelib_all, p_savelib_sav)}",
            )

            # Click 'Import .sav' (first bottom button: saveLibraryOpenButton)
            import_btn_pt = (x0 + 75, y1 - 26 - 30)
            x11.click(*import_btn_pt)
            time.sleep(0.8)
            p_sav_modal = record("p2_08_sav_resume_battle_modal", "p2_08_sav_resume_battle_modal", rect)
            modal_mae = image_mae(p_savelib_sav, p_sav_modal)
            check(
                "sav_resume_battle_modal_displayed",
                modal_mae > 2.0,
                f"MAE={modal_mae}",
            )

            # Click 'Resume Battle' (button0 on NativeConfirmModal)
            x11.click(*modal_btn_pt(rect, 0))
            t_ckpt = wait_for_title(display, wid, "Checkpoint", timeout_s=20.0)
            _, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            wait_for_battle_loaded(rect, "sav_resume", timeout_s=15.0)
            time.sleep(0.7)
            p_sav_live = record("p2_09_sav_resumed_battle_gl", "p2_09_sav_resumed_battle_gl", rect)

            # Verify converted .mnm checkpoint + imported campaign JSON on disk
            ckpt_file = p2_save_dir / "checkpoints" / "forest_midbattle-battle.mnm"
            imp_json = p2_save_dir / "forest_midbattle.json"
            check(
                "sav_resume_battle_loaded_and_persisted",
                "Checkpoint" in t_ckpt and ckpt_file.is_file() and imp_json.is_file(),
                f"title={t_ckpt!r} ckpt={ckpt_file.is_file()} json={imp_json.is_file()}",
            )

            # Dismiss resumed mission dialogue (F12 skips chain) so simulation ticks live,
            # then issue live move + spell cast orders + camera rotation (recording MNMREP01 commands!)
            x11.key("F12")
            time.sleep(0.5)
            x11.click(*win_pt(rect, 0.58, 0.46), button=3)
            time.sleep(1.0)
            x11.key("1")
            time.sleep(0.25)
            x11.click(*win_pt(rect, 0.46, 0.50), button=3)
            time.sleep(1.4)
            x11.key("q")
            time.sleep(0.5)
            p_sav_rot = record("p2_10_sav_resumed_battle_rotated", "p2_10_sav_resumed_battle_rotated", rect)
            sav_rot_mae = image_mae(p_sav_live, p_sav_rot)
            check(
                "sav_resumed_battle_interactive_gl",
                sav_rot_mae > 2.0,
                f"MAE={sav_rot_mae}",
            )

            # JOURNEY 6: Save MNMREP01 Replay from live battle via 'Save Replay' button
            x0, y0, x1, y1 = rect
            # Top HUD leading buttons: [SFX Off] [Save Replay] [Menu] [Return to Realm] ...
            save_replay_btn_pt = (x0 + 92, y0 + 14)
            x11.click(*save_replay_btn_pt)
            dlg_wid, dlg_rect = find_mnm_window_rect(
                display, "Save Battle Replay", timeout_s=10.0, min_w=250, min_h=150
            )
            time.sleep(0.4)
            record("p2_11_save_replay_dialog", "p2_11_save_replay_dialog", dlg_rect)
            # Press Return to accept default filename inside p2_save_dir/replays/
            x11.key("Return")
            time.sleep(0.8)

            replays_dir = p2_save_dir / "replays"
            mnr_files = sorted(replays_dir.glob("*.mnr")) if replays_dir.is_dir() else []
            mnr_magic_ok = False
            mnr_size = 0
            if mnr_files:
                raw_hdr = mnr_files[-1].read_bytes()[:8]
                mnr_magic_ok = raw_hdr == b"MNMREP01"
                mnr_size = mnr_files[-1].stat().st_size
            check(
                "mnmrep01_replay_saved_from_gui",
                bool(mnr_files) and mnr_magic_ok and mnr_size > 64,
                f"files={[f.name for f in mnr_files]} magic_ok={mnr_magic_ok} bytes={mnr_size}",
            )

            # Click 'Return to Realm' on top HUD (checkpoint battle returns directly to Save Library!)
            x11.click(x0 + 225, y0 + 14)
            wait_for_title(display, wid, "Save Library", timeout_s=10.0)
            time.sleep(0.5)

            # Open Replay Browser via status bar 'Replays' button
            replays_btn_pt = (x1 - 115, y1 - 13)
            x11.click(*replays_btn_pt)
            wait_for_title(display, wid, "Battle Replays", timeout_s=8.0)
            time.sleep(0.5)
            p_rep_browser = record("p2_12_replay_browser", "p2_12_replay_browser", rect)

            # Click 'Watch Replay' (first bottom button in Replay Browser: x0 + 90, y1 - 26 - 36)
            x11.click(x0 + 90, y1 - 62)
            t_rep = wait_for_title(display, wid, ("Replay —", "Replay -"), timeout_s=15.0)
            _, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            wait_for_battle_loaded(rect, "replay_playback", timeout_s=20.0)
            time.sleep(0.5)
            p_rep_start = record("p2_13_replay_playback_start", "p2_13_replay_playback_start", rect)
            check(
                "replay_browser_launched_playback",
                "Replay —" in t_rep or "Replay -" in t_rep,
                f"title={t_rep!r}",
            )

            # Test Replay Observer controls: Reveal Map (F), Cycle Perspective (V), Follow (C), Speed (])
            x11.key("f")
            time.sleep(0.6)
            p_rep_fow = record("p2_13b_replay_reveal_map", "p2_13b_replay_reveal_map", rect)
            rep_fow_mae = image_mae(p_rep_start, p_rep_fow)

            x11.key("v")
            time.sleep(0.6)
            p_rep_pov = record("p2_13c_replay_enemy_pov", "p2_13c_replay_enemy_pov", rect)
            rep_pov_mae = image_mae(p_rep_fow, p_rep_pov)

            x11.key("c")
            time.sleep(0.3)
            x11.key("bracketright")
            time.sleep(0.3)

            # Start live playback (Space) + let replay play through recorded ticks + test free camera (Q)
            x11.key("space")
            time.sleep(4.2)
            p_rep_play = record("p2_14_replay_playback_playing", "p2_14_replay_playback_playing", rect)
            rep_play_mae = image_mae(p_rep_pov, p_rep_play)
            x11.key("q")
            time.sleep(0.5)
            p_rep_rot = record("p2_15_replay_free_camera", "p2_15_replay_free_camera", rect)
            rep_rot_mae = image_mae(p_rep_play, p_rep_rot)
            check(
                "replay_observer_controls",
                rep_fow_mae > 1.0 and rep_pov_mae > 1.0,
                f"fowMAE={rep_fow_mae} povMAE={rep_pov_mae}",
            )
            check(
                "replay_playback_and_free_camera",
                rep_play_mae > 0.2 and rep_rot_mae > 2.0,
                f"playMAE={rep_play_mae} rotMAE={rep_rot_mae}",
            )

            # Return cleanly to Replay Browser via Escape
            x11.key("Escape")
            wait_for_title(display, wid, "Battle Replays", timeout_s=10.0)
            time.sleep(0.4)
        finally:
            report["p2LoadSavReplayExit"] = stop_proc(p2_proc2, "mnm-native-p2-load-sav-replay")
            p2_lf2.close()

        # --------------------------------------------------------------
        # JOURNEY 7: Quick Battle Portmanteau -> Live Battle ->
        # Victory/Defeat Outcome Screen (Full Round-Trip!)
        # --------------------------------------------------------------
        p2_qb_log = out_dir / "mnm_native_p2_quickbattle.log"
        audited_logs.append(p2_qb_log)
        p2_qb_saves = out_dir / "part2_qb_saves"
        if p2_qb_saves.exists():
            shutil.rmtree(p2_qb_saves)
        p2_qb_saves.mkdir(parents=True, exist_ok=True)
        qb_proc, qb_lf = launch_mnm(["--native-campaign"], p2_qb_log, p2_qb_saves)
        try:
            qwid, qrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(qrect)
            wait_for_title(display, qwid, "Pure Native Campaign", timeout_s=10.0)

            # Click Quick Battle on Main Menu (400, 430) -> Create Single Player Game (400, 375)
            x11.click(*menu_pt(qrect, 400, 430))
            wait_for_title(display, qwid, "Quick Battle", timeout_s=10.0)
            time.sleep(0.35)
            x11.click(*menu_pt(qrect, 400, 375))
            wait_for_title(display, qwid, "Quick Battle Setup", timeout_s=10.0)
            time.sleep(0.6)
            p_qb_setup = record("p2_16_quick_battle_setup", "p2_16_quick_battle_setup", qrect)

            # Configure fast, decisive 1v3 50-HP Quick Battle on an open 1-section arena (Celtic Plains):
            # 1) Open Map Selection (TEXTBUTTON_3: 400,100,460,135 -> center 430,117; top_bar_h=102)
            x11.click(*sb_menu_pt(qrect, 430, 117, top_bar_h=102))
            wait_for_title(display, qwid, "Map Selection", timeout_s=8.0)
            time.sleep(0.5)
            # Filter Realm -> Celtic (index 1 in top filter bar) -> pick Celtic Plains — Standing Stones (row 1)
            qx0, qy0, qx1, qy1 = qrect
            x11.click(qx0 + 160, qy0 + 18)
            time.sleep(0.25)
            x11.key("Down")
            time.sleep(0.1)
            x11.key("Return")
            time.sleep(0.35)
            # Focus map listbox (center 400, 310) and select row 1 (Celtic Plains — Standing Stones)
            x11.click(*sb_menu_pt(qrect, 400, 220, top_bar_h=34))
            time.sleep(0.15)
            x11.key("Down")
            time.sleep(0.2)
            p_qb_maps = record("p2_17_quick_battle_maps", "p2_17_quick_battle_maps", qrect)
            # Click OK (TEXTBUTTON_1: 70,530,220,580 -> center 145,555, below ~34px filter bar)
            x11.click(*sb_menu_pt(qrect, 145, 555, top_bar_h=34))
            wait_for_title(display, qwid, "Quick Battle Setup", timeout_s=8.0)
            time.sleep(0.4)

            # 2) Top Skirmish bar (~102px tall, 3 rows at y=18, 50, 82):
            # Row 0 Difficulty combo -> Wizard (Down x2)
            x11.click(qx0 + 890, qy0 + 18)
            time.sleep(0.2)
            for _ in range(2):
                x11.key("Down")
                time.sleep(0.08)
            x11.key("Return")
            time.sleep(0.25)

            # Row 2 Wizards spinbox (x=150, y=82) -> Up x2 (2 -> 4 wizards)
            x11.click(qx0 + 150, qy0 + 82)
            time.sleep(0.15)
            x11.key("Up")
            time.sleep(0.08)
            x11.key("Up")
            time.sleep(0.2)

            # Row 2 Teams combo (x=500, y=82) -> Down x2 (Free-for-All -> 1 vs All AI)
            x11.click(qx0 + 500, qy0 + 82)
            time.sleep(0.2)
            x11.key("Down")
            time.sleep(0.08)
            x11.key("Down")
            time.sleep(0.08)
            x11.key("Return")
            time.sleep(0.25)

            # 3) Health slider (SLIDERBAR_2: 600,175,775,200) -> focus + Home key sets 100 HP!
            x11.click(*sb_menu_pt(qrect, 687, 187, top_bar_h=102))
            time.sleep(0.15)
            x11.key("Home")
            time.sleep(0.2)
            # 4) Player 1 Handicap slider (SLIDERBAR_14: 125,50,325,75) -> focus + End key sets 50% (50 HP)!
            x11.click(*sb_menu_pt(qrect, 225, 62, top_bar_h=102))
            time.sleep(0.15)
            x11.key("End")
            time.sleep(0.3)
            p_qb_cfg = record("p2_18_quick_battle_configured", "p2_18_quick_battle_configured", qrect)

            # 5) Click Start (TEXTBUTTON_2: 600,490,775,525 -> center 687,507) -> Opens Portmanteau!
            x11.click(*sb_menu_pt(qrect, 687, 507, top_bar_h=102))
            t_pm = wait_for_title(display, qwid, "Quick Battle Spell Box", timeout_s=10.0)
            time.sleep(0.5)
            p_pm_open = record("p2_19_qb_portmanteau_open", "p2_19_qb_portmanteau_open", qrect)
            check("qb_portmanteau_opened", "Quick Battle Spell Box" in t_pm, f"title={t_pm!r}")

            # 6) Slot 3 sampled ingredients into Law, Neutral, and Chaos talismans in Portmanteau!
            for item_idx, tal_pos in [
                (0, (240, 50)),   # Law talisman 0
                (1, (146, 50)),   # Neutral talisman 0
                (2, (52, 50)),    # Chaos talisman 0
            ]:
                ix = 332 + item_idx * 83
                x11.click(*menu_pt(qrect, ix, 136))
                time.sleep(0.2)
                x11.click(*menu_pt(qrect, *tal_pos))
                time.sleep(0.25)
            p_pm_slotted = record("p2_20_qb_portmanteau_slotted", "p2_20_qb_portmanteau_slotted", qrect)
            pm_mae = image_mae(p_pm_open, p_pm_slotted)
            check("qb_portmanteau_spells_slotted", pm_mae > 0.4, f"MAE={pm_mae}")

            # 7) Click 'Start battle' (actions_[3]: center 636, 76 in 800x600 Portmanteau coords)
            x11.click(*menu_pt(qrect, 636, 76))
            t_qblive = wait_for_title(display, qwid, "Quick Battle —", timeout_s=15.0)
            _, qrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            wait_for_battle_loaded(qrect, "p2_qb_live", timeout_s=15.0)
            time.sleep(0.6)
            p_qb_live = record("p2_21_qb_live_battle", "p2_21_qb_live_battle", qrect)
            check("qb_live_battle_launched", "Quick Battle —" in t_qblive, f"title={t_qblive!r}")

            # 8) Cast spell 1, rotate camera Q, enable 2x speed, and march wizard toward center via minimap!
            x11.key("1")
            time.sleep(0.25)
            x11.click(*win_pt(qrect, 0.55, 0.48), button=3)
            time.sleep(0.5)
            x11.key("q")
            time.sleep(0.45)
            p_qb_act = record("p2_22_qb_live_battle_action", "p2_22_qb_live_battle_action", qrect)
            check(
                "qb_live_battle_interactive",
                image_mae(p_qb_live, p_qb_act) > 2.0,
                f"MAE={image_mae(p_qb_live, p_qb_act)}",
            )

            # Click '2x' speed button on top MissionOverlay bar (x=479, y=14)
            qx0, qy0, qx1, qy1 = qrect
            x11.click(qx0 + 479, qy0 + 14)
            time.sleep(0.25)
            # Right-click center of minimap (x=84, y=616) to engage the 3 enemy wizards in the open plains!
            x11.click(qx0 + 84, qy0 + 616, button=3)
            time.sleep(0.25)

            # 9) Wait for Quick Battle to naturally finish (Victory or Defeat -> auto-saved .mnr!)
            qb_replays_dir = p2_qb_saves / "replays"
            outcome_reached = False
            deadline = time.monotonic() + 85.0
            while time.monotonic() < deadline:
                if qb_replays_dir.is_dir() and any(qb_replays_dir.glob("*.mnr")):
                    outcome_reached = True
                    break
                cur_t = get_mnm_window_title(display)
                if "Quick Battle Victory" in cur_t or "Quick Battle Defeat" in cur_t:
                    outcome_reached = True
                    break
                time.sleep(0.8)
            check("qb_battle_reached_outcome", outcome_reached, f"replays={list(qb_replays_dir.glob('*.mnr')) if qb_replays_dir.is_dir() else []}")

            # Wait ~2.2s for death finale visual effect to complete so OutcomeBanner appears
            time.sleep(2.2)
            p_qb_banner = record("p2_23_qb_outcome_banner", "p2_23_qb_outcome_banner", qrect)

            # 10) Click 'Continue' button on OutcomeBannerWidget (centered over viewport) if still in battle
            cur_t = get_mnm_window_title(display)
            if "Quick Battle Victory" not in cur_t and "Quick Battle Defeat" not in cur_t:
                # OutcomeBannerWidget Continue button sits at ~(0.38, 0.34) of the 1024x740 window
                for cx_frac, cy_frac in [(0.38, 0.34), (0.39, 0.36), (0.40, 0.38), (0.42, 0.44)]:
                    x11.click(*win_pt(qrect, cx_frac, cy_frac))
                    time.sleep(0.45)
                    cur_t = get_mnm_window_title(display)
                    if "Quick Battle Victory" in cur_t or "Quick Battle Defeat" in cur_t:
                        break
            t_res = wait_for_title(
                display, qwid, ("Quick Battle Victory", "Quick Battle Defeat"), timeout_s=8.0
            )
            time.sleep(0.5)
            p_qb_res = record("p2_24_qb_outcome_screen", "p2_24_qb_outcome_screen", qrect)
            check(
                "qb_outcome_result_screen_displayed",
                "Quick Battle Victory" in t_res or "Quick Battle Defeat" in t_res,
                f"title={t_res!r} MAE_from_banner={image_mae(p_qb_banner, p_qb_res)}",
            )

            # 11) Click Quit on QuickBattleResultWidget (TEXTBUTTON_3: 425,525,650,575 -> center 537, 550)
            x11.click(*menu_pt(qrect, 537, 550))
            t_back = wait_for_title(display, qwid, "Pure Native Campaign", timeout_s=8.0)
            time.sleep(0.4)
            record("p2_25_qb_returned_main_menu", "p2_25_qb_returned_main_menu", qrect)
            check("qb_roundtrip_returned_main_menu", "Pure Native Campaign" in t_back, f"title={t_back!r}")
        finally:
            report["p2QuickBattleExit"] = stop_proc(qb_proc, "mnm-native-p2-quickbattle")
            qb_lf.close()

    # ==================================================================
    # PART 3: Preferences Persistence & F9 Fullscreen, Save Library
    # Rename/Export/Delete, Campaign Progression (Spell Research +
    # Character XP Spend + Grimoire/Spellbox), & Campaign Battle Outcome
    # ==================================================================
    if run_part3:
        p3_prefs_dir = out_dir / "part3_prefs_saves"
        if p3_prefs_dir.exists():
            shutil.rmtree(p3_prefs_dir)
        p3_prefs_dir.mkdir(parents=True, exist_ok=True)
        p3_export_dir = out_dir / "part3_exports"
        if p3_export_dir.exists():
            shutil.rmtree(p3_export_dir)
        p3_export_dir.mkdir(parents=True, exist_ok=True)

        # --------------------------------------------------------------
        # JOURNEY 8: Preferences Persistence & Live F9 Fullscreen Toggle
        # --------------------------------------------------------------
        p3_prefs_log1 = out_dir / "mnm_native_p3_prefs1.log"
        audited_logs.append(p3_prefs_log1)
        p3_proc1, p3_lf1 = launch_mnm(["--native-campaign"], p3_prefs_log1, p3_prefs_dir)
        p_prefs_mod: Path | None = None
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(rect)
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)

            # Open Preferences (MainMenu TEXTBUTTON_4: center 400, 480)
            x11.click(*menu_pt(rect, 400, 480))
            wait_for_title(display, wid, "Preferences", timeout_s=8.0)
            time.sleep(0.5)
            p_prefs_init = record("p3_01_preferences_initial", "p3_01_preferences_initial", rect)

            # Modify: Game Speed = Fast (RADIOBUTTON_8: 500,150,800,175 -> 540,162)
            x11.click(*menu_pt(rect, 540, 162))
            time.sleep(0.2)
            # Scaling = Smooth (112,468,84,20 -> 154,478, Down x1 + Return)
            x11.click(*menu_pt(rect, 154, 478))
            time.sleep(0.2)
            x11.key("Down")
            time.sleep(0.1)
            x11.key("Return")
            time.sleep(0.2)
            # Difficulty = Adept (280,468,98,20 -> 329,478, Down x2 + Return)
            x11.click(*menu_pt(rect, 329, 478))
            time.sleep(0.2)
            x11.key("Down")
            time.sleep(0.1)
            x11.key("Down")
            time.sleep(0.1)
            x11.key("Return")
            time.sleep(0.2)
            # SP1 (v1.1) Balance checkbox (516,468,234,20 -> 530,478)
            x11.click(*menu_pt(rect, 530, 478))
            time.sleep(0.2)
            # FPS / Frame HUD (F3) checkbox (290,510,234,18 -> 304,519)
            x11.click(*menu_pt(rect, 304, 519))
            time.sleep(0.3)
            p_prefs_mod = record("p3_02_preferences_modified", "p3_02_preferences_modified", rect)
            check(
                "prefs_controls_modified",
                image_mae(p_prefs_init, p_prefs_mod) > 0.08,
                f"MAE={image_mae(p_prefs_init, p_prefs_mod)}",
            )

            # Click OK (TEXTBUTTON_1: 40,530,280,570 -> center 160, 550)
            x11.click(*menu_pt(rect, 160, 550))
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=8.0)
            time.sleep(0.5)

            prefs_path = p3_prefs_dir / "preferences.json"
            prefs_data = json.loads(prefs_path.read_text(encoding="utf-8")) if prefs_path.is_file() else {}
            prefs_ok = (
                prefs_data.get("gameSpeed") == 0
                and prefs_data.get("scaling") == 1
                and prefs_data.get("difficulty") == 2
                and prefs_data.get("sp1Balance") is True
                and prefs_data.get("showPerformanceHud") is True
            )
            check(
                "prefs_persisted_to_json",
                prefs_ok,
                f"gameSpeed={prefs_data.get('gameSpeed')} scaling={prefs_data.get('scaling')} "
                f"difficulty={prefs_data.get('difficulty')} sp1={prefs_data.get('sp1Balance')} "
                f"perfHud={prefs_data.get('showPerformanceHud')}",
            )

            # Live F9 Fullscreen Toggle round-trip:
            # 1) Press F9 on Main Menu -> fullscreen=True persisted in preferences.json
            # 2) Open Preferences -> Fullscreen checkbox visibly synced (checked)
            # 3) Press F9 live on Preferences -> fullscreen=False persisted & checkbox unchecked!
            x11.key("F9")
            time.sleep(0.55)
            fs_wid, fs_rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=8.0)
            wm_state_fs = get_window_wm_state(display, fs_wid)
            prefs_fs = json.loads(prefs_path.read_text(encoding="utf-8")) if prefs_path.is_file() else {}

            x11.click(*menu_pt(fs_rect, 400, 480))
            wait_for_title(display, fs_wid, "Preferences", timeout_s=8.0)
            time.sleep(0.45)
            p_fs_prefs = record("p3_03_fullscreen_f9", "p3_03_fullscreen_f9", fs_rect)

            x11.key("F9")
            time.sleep(0.55)
            rest_wid, rest_rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=8.0)
            wm_state_rest = get_window_wm_state(display, rest_wid)
            prefs_rest = json.loads(prefs_path.read_text(encoding="utf-8")) if prefs_path.is_file() else {}
            p_fs_rest = record("p3_03b_fullscreen_f9_restored", "p3_03b_fullscreen_f9_restored", rest_rect)
            fs_ui_diff = image_mae(p_fs_prefs, p_fs_rest)
            check(
                "prefs_f9_fullscreen_roundtrip",
                prefs_fs.get("fullscreen") is True
                and prefs_rest.get("fullscreen") is False
                and fs_ui_diff > 0.005,
                f"fs_json={prefs_fs.get('fullscreen')} rest_json={prefs_rest.get('fullscreen')} "
                f"checkboxMAE={fs_ui_diff} wm_fs={wm_state_fs!r} wm_rest={wm_state_rest!r}",
            )
            # Cancel back to Main Menu before clean GUI quit
            x11.click(*menu_pt(rest_rect, 645, 550))
            wait_for_title(display, rest_wid, "Pure Native Campaign", timeout_s=8.0)
            time.sleep(0.35)

            # Clean GUI Quit -> Relaunch to verify persisted Preferences reload cleanly
            rect = rest_rect
            x11.click(*menu_pt(rect, 400, 530))
            time.sleep(0.45)
            x11.click(*modal_btn_pt(rect, 0))
            try:
                rc_p3_quit = p3_proc1.wait(timeout=10.0)
            except subprocess.TimeoutExpired:
                rc_p3_quit = -999
            check("prefs_clean_quit_before_relaunch", rc_p3_quit == 0, f"returncode={rc_p3_quit}")
        finally:
            report["p3Prefs1Exit"] = stop_proc(p3_proc1, "mnm-native-p3-prefs1")
            p3_lf1.close()

        # Relaunch -> Open Preferences -> Verify persisted UI matches p3_02_preferences_modified,
        # then run JOURNEY 9: Save Library Rename, Export, Delete!
        p3_prefs_log2 = out_dir / "mnm_native_p3_prefs2_savelib.log"
        audited_logs.append(p3_prefs_log2)
        p3_proc2, p3_lf2 = launch_mnm(["--native-campaign"], p3_prefs_log2, p3_prefs_dir)
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(rect)
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)

            x11.click(*menu_pt(rect, 400, 480))
            wait_for_title(display, wid, "Preferences", timeout_s=8.0)
            time.sleep(0.5)
            p_prefs_reloaded = record("p3_04_preferences_reloaded", "p3_04_preferences_reloaded", rect)
            reload_mae = image_mae(p_prefs_mod, p_prefs_reloaded) if p_prefs_mod else 999.0
            check(
                "prefs_reloaded_after_relaunch",
                reload_mae < 1.5,
                f"MAE_vs_before_quit={reload_mae}",
            )
            # Cancel back to Main Menu
            x11.click(*menu_pt(rect, 645, 550))
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=8.0)
            time.sleep(0.4)

            # ----------------------------------------------------------
            # JOURNEY 9: Save Library Rename, Export & Delete (Confirm)
            # ----------------------------------------------------------
            # Start New Game -> skip Celtic.avi -> dismiss tutorial -> Save Campaign 'mgmt-slot'
            x11.click(*menu_pt(rect, 400, 330))
            time.sleep(0.8)
            x11.key("space")
            wait_for_title(display, wid, "Realm Viewer", timeout_s=12.0)
            time.sleep(0.5)
            x11.key("Escape")
            time.sleep(0.4)

            x0, y0, x1, y1 = rect
            x11.click(x1 - 365, y1 - 13)  # Status bar 'Save Campaign'
            wait_for_title(display, wid, "Save Campaign", timeout_s=8.0)
            time.sleep(0.35)
            x11.click(*menu_pt(rect, 400, 171))
            time.sleep(0.15)
            x11.type_text("mgmt-slot")
            time.sleep(0.2)
            x11.click(*menu_pt(rect, 145, 555))
            wait_for_title(display, wid, "Realm Viewer", timeout_s=8.0)
            time.sleep(0.4)

            # Open Save Library
            x11.click(x1 - 196, y1 - 13)
            wait_for_title(display, wid, "Save Library", timeout_s=8.0)
            time.sleep(0.45)
            record("p3_05_savelib_initial", "p3_05_savelib_initial", rect)

            # 1) Rename 'mgmt-slot' -> 'mgmt-renamed'
            x11.click(x0 + 260, y1 - 102)
            time.sleep(0.15)
            x11.key_combo("Control_L", "a")
            time.sleep(0.1)
            x11.type_text("mgmt-renamed")
            time.sleep(0.2)
            x11.click(x1 - 58, y1 - 102)  # 'Rename' button
            time.sleep(0.55)
            p_renamed = record("p3_06_savelib_renamed", "p3_06_savelib_renamed", rect)
            renamed_ok = (
                (p3_prefs_dir / "mgmt-renamed.json").is_file()
                and (p3_prefs_dir / "mgmt-renamed.mnmc").is_file()
                and not (p3_prefs_dir / "mgmt-slot.json").exists()
            )
            check(
                "savelib_rename_persisted",
                renamed_ok,
                f"renamed_json={(p3_prefs_dir / 'mgmt-renamed.json').is_file()} "
                f"old_removed={not (p3_prefs_dir / 'mgmt-slot.json').exists()}",
            )

            # 2) Export 'mgmt-renamed' -> part3_exports/exported-hero.json
            x11.click(x0 + 290, y1 - 58)  # 'Export...' button
            _, exp_rect = find_mnm_window_rect(
                display, "Export Save Entry", timeout_s=10.0, min_w=250, min_h=150
            )
            time.sleep(0.35)
            record("p3_07_savelib_export_dialog", "p3_07_savelib_export_dialog", exp_rect)
            export_target = p3_export_dir / "exported-hero.json"
            x11.key_combo("Control_L", "a")
            time.sleep(0.1)
            x11.type_text(str(export_target))
            time.sleep(0.25)
            x11.key("Return")
            time.sleep(0.7)
            export_ok = export_target.is_file() and export_target.stat().st_size > 200
            check(
                "savelib_export_created_file",
                export_ok,
                f"path={export_target} exists={export_target.is_file()} "
                f"bytes={export_target.stat().st_size if export_target.is_file() else 0}",
            )

            # 3) Delete 'mgmt-renamed' via Delete button + NativeConfirmModal 'Yes'
            x11.click(x0 + 375, y1 - 58)  # 'Delete' button
            time.sleep(0.55)
            p_del_modal = record("p3_08_savelib_delete_modal", "p3_08_savelib_delete_modal", rect)
            check(
                "savelib_delete_confirm_modal",
                image_mae(p_renamed, p_del_modal) > 2.0,
                f"MAE={image_mae(p_renamed, p_del_modal)}",
            )
            x11.click(*modal_btn_pt(rect, 0))  # Confirm 'Yes'
            time.sleep(0.6)
            record("p3_09_savelib_after_delete", "p3_09_savelib_after_delete", rect)
            del_ok = (
                not (p3_prefs_dir / "mgmt-renamed.json").exists()
                and not (p3_prefs_dir / "mgmt-renamed.mnmc").exists()
            )
            check(
                "savelib_delete_removed_files",
                del_ok,
                f"json_gone={not (p3_prefs_dir / 'mgmt-renamed.json').exists()} "
                f"mnmc_gone={not (p3_prefs_dir / 'mgmt-renamed.mnmc').exists()}",
            )
        finally:
            report["p3Prefs2SaveLibExit"] = stop_proc(p3_proc2, "mnm-native-p3-prefs2-savelib")
            p3_lf2.close()

        # --------------------------------------------------------------
        # JOURNEY 10 + 11: Campaign Progression (Spell Research +
        # Character XP Spend + Grimoire/Spell Box) & Campaign Battle
        # Outcome (BattleResultWidget -> Realm Viewer)
        # --------------------------------------------------------------
        p3_prog_dir = out_dir / "part3_prog_saves"
        if p3_prog_dir.exists():
            shutil.rmtree(p3_prog_dir)
        p3_prog_dir.mkdir(parents=True, exist_ok=True)

        # Stage a valid schema-v1 progressed campaign save (Celtic R1 cleared, 450 XP,
        # starter ingredients Brimstone/Mandrake/Holly) for GUI Load Game -> Spell Research ->
        # Character XP Spend -> Grimoire -> Spell Box -> Save Campaign!
        prog_seed_save = {
            "schema": 1,
            "campaign_id": "part3-progression",
            "wizard_name": "Cornelius",
            "active_realm": 0,
            "default_difficulty": 1,
            "selected_regions": ["celtic-region-2", "greek-region-1", "medieval-region-1"],
            "player_locations": [1, 1, 1],
            "experience_points": 450,
            "total_experience_earned": 450,
            "stats": [50, 200, 15, 1, 1, 1],
            "region_difficulties": {"celtic-region-1": 1},
            "region_progress": {
                "celtic-region-1": {
                    "best_experience": 150,
                    "max_experience": 200,
                    "highest_difficulty": 1,
                    "victories": 1,
                    "attempts": 1,
                    "best_rating_max": 200,
                    "best_rating_earned": 150,
                }
            },
            "talisman_loadout": [],
            "tutorial_completed": True,
            "realm_tutorial_seen": True,
            "imported_ingredients": [1, 3, 4],
            "spell_discovery_mode": "native_xp",
        }
        (p3_prog_dir / "prog-hero.json").write_text(
            json.dumps(prog_seed_save, indent=2) + "\n", encoding="utf-8"
        )
        sav_src = resolve_default_sav_fixture(args.sav_fixture)
        if sav_src is not None and sav_src.is_file():
            shutil.copy2(sav_src, p3_prog_dir / "battle_outcome.sav")

        p3_prog_log = out_dir / "mnm_native_p3_progression.log"
        audited_logs.append(p3_prog_log)
        p3_proc3, p3_lf3 = launch_mnm(["--native-campaign"], p3_prog_log, p3_prog_dir)
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(rect)
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)

            # Load 'prog-hero.json' via Load Game -> Realm Viewer
            x11.click(*menu_pt(rect, 400, 380))
            wait_for_title(display, wid, "Load Campaign", timeout_s=8.0)
            time.sleep(0.45)
            x11.click(*menu_pt(rect, 145, 555))
            wait_for_title(display, wid, "Realm Viewer", timeout_s=10.0)
            time.sleep(0.6)
            p_prog_realm = record("p3_10_prog_realm_viewer", "p3_10_prog_realm_viewer", rect)

            # 1) Open Spell Research (RealmViewer top bar auxiliary_[4]: {468,6,118,28} -> 527, 20)
            x11.click(*menu_pt(rect, 527, 20))
            wait_for_title(display, wid, "Spell Research", timeout_s=8.0)
            time.sleep(0.55)
            p_res_before = record("p3_11_spell_research_before", "p3_11_spell_research_before", rect)
            # Research the auto-selected available spell (Return triggers research() cleanly)
            x11.key("Return")
            time.sleep(0.6)
            p_res_after = record("p3_12_spell_research_after", "p3_12_spell_research_after", rect)
            res_mae = image_mae(p_res_before, p_res_after)
            check("spell_research_learned_spell", res_mae > 0.25, f"MAE={res_mae}")
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer", timeout_s=8.0)
            time.sleep(0.45)

            # 2) Open Character Screen -> Upgrade Mana (+) & Health (+) -> OK
            x11.click(*win_pt(rect, 0.825, 0.045))
            wait_for_title(display, wid, "Character Screen", timeout_s=8.0)
            time.sleep(0.5)
            p_char_before = record("p3_13_character_before", "p3_13_character_before", rect)
            x11.click(*menu_pt(rect, 675, 240))  # Mana + (STANDARDBUTTON_1: 660,225,690,255)
            time.sleep(0.3)
            x11.click(*menu_pt(rect, 675, 290))  # Health + (STANDARDBUTTON_3: 660,275,690,305)
            time.sleep(0.35)
            p_char_draft = record("p3_14_character_draft_upgrade", "p3_14_character_draft_upgrade", rect)
            char_mae = image_mae(p_char_before, p_char_draft)
            check("character_xp_upgrade_draft", char_mae > 0.3, f"MAE={char_mae}")
            x11.click(*menu_pt(rect, 160, 550))  # OK
            wait_for_title(display, wid, "Realm Viewer", timeout_s=8.0)
            time.sleep(0.45)

            # 3) Inspect updated Grimoire & Spell Box
            x11.click(*win_pt(rect, 0.875, 0.045))
            wait_for_title(display, wid, "Grimoire", timeout_s=8.0)
            time.sleep(0.5)
            record("p3_15_grimoire_updated", "p3_15_grimoire_updated", rect)
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer", timeout_s=8.0)
            time.sleep(0.4)

            x11.click(*win_pt(rect, 0.935, 0.045))
            wait_for_title(display, wid, "Spell Box", timeout_s=8.0)
            time.sleep(0.5)
            record("p3_16_spellbox_updated", "p3_16_spellbox_updated", rect)
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer", timeout_s=8.0)
            time.sleep(0.4)

            # 4) Save progressed campaign as 'prog-after' and verify upgraded stats & spent XP on disk
            x0, y0, x1, y1 = rect
            x11.click(x1 - 365, y1 - 13)  # Status bar 'Save Campaign'
            wait_for_title(display, wid, "Save Campaign", timeout_s=8.0)
            time.sleep(0.35)
            x11.click(*menu_pt(rect, 400, 171))
            time.sleep(0.15)
            x11.key_combo("Control_L", "a")
            time.sleep(0.08)
            x11.type_text("prog-after")
            time.sleep(0.2)
            x11.click(*menu_pt(rect, 145, 555))
            wait_for_title(display, wid, "Realm Viewer", timeout_s=8.0)
            time.sleep(0.4)

            after_json = p3_prog_dir / "prog-after.json"
            after_data = json.loads(after_json.read_text(encoding="utf-8")) if after_json.is_file() else {}
            after_stats = after_data.get("stats", [])
            after_xp = after_data.get("experience_points", 999)
            prog_ok = (
                len(after_stats) == 6
                and after_stats[0] > 50
                and after_stats[1] > 200
                and after_xp < 450
            )
            check(
                "progression_upgrades_persisted",
                prog_ok,
                f"stats={after_stats} xp={after_xp} (started 50/200, 450 XP)",
            )

            # ----------------------------------------------------------
            # JOURNEY 11: Campaign Battle Outcome (BattleResultWidget)
            # -> Continue -> Realm Viewer
            # ----------------------------------------------------------
            x11.click(x1 - 196, y1 - 13)  # Open Save Library
            wait_for_title(display, wid, "Save Library", timeout_s=8.0)
            time.sleep(0.4)
            # Filter Legacy .sav -> Import .sav -> Resume Battle
            x11.click(x1 - 75, y0 + 30)
            time.sleep(0.25)
            for _ in range(5):
                x11.key("Down")
                time.sleep(0.08)
            x11.key("Return")
            time.sleep(0.45)
            x11.click(x0 + 75, y1 - 56)  # Import .sav
            time.sleep(0.7)
            x11.click(*modal_btn_pt(rect, 0))  # Resume Battle
            wait_for_title(display, wid, "Checkpoint", timeout_s=20.0)
            _, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            wait_for_battle_loaded(rect, "p3_camp_outcome", timeout_s=15.0)
            time.sleep(0.5)

            # Skip dialogue (F12), enable 2x speed, and send Cornelius into enemy cluster to reach real Defeat!
            x0, y0, x1, y1 = rect
            x11.key("F12")
            time.sleep(0.4)
            x11.click(x0 + 472, y0 + 14)  # 2x speed
            time.sleep(0.25)

            camp_replays_dir = p3_prog_dir / "replays"
            camp_outcome = False
            deadline = time.monotonic() + 75.0
            nudge_pts = [(0.44, 0.42), (0.38, 0.40), (0.50, 0.48), (0.34, 0.44)]
            step_i = 0
            while time.monotonic() < deadline:
                if camp_replays_dir.is_dir() and any(camp_replays_dir.glob("*.mnr")):
                    camp_outcome = True
                    break
                cur_t = get_mnm_window_title(display)
                if "Victory" in cur_t or "Defeat" in cur_t:
                    camp_outcome = True
                    break
                # Dismiss any mid-battle Hermes dialogue & keep Cornelius moving into foes
                x11.key("F12")
                time.sleep(0.15)
                nx, ny = nudge_pts[step_i % len(nudge_pts)]
                x11.click(*win_pt(rect, nx, ny), button=3)
                step_i += 1
                time.sleep(1.2)
            check(
                "campaign_battle_reached_outcome",
                camp_outcome,
                f"replays={list(camp_replays_dir.glob('*.mnr')) if camp_replays_dir.is_dir() else []}",
            )

            time.sleep(2.2)
            p_camp_banner = record("p3_17_campaign_outcome_banner", "p3_17_campaign_outcome_banner", rect)
            cur_t = get_mnm_window_title(display)
            if "Victory" not in cur_t and "Defeat" not in cur_t:
                for cx_frac, cy_frac in [(0.38, 0.34), (0.39, 0.36), (0.40, 0.38), (0.42, 0.44)]:
                    x11.click(*win_pt(rect, cx_frac, cy_frac))
                    time.sleep(0.45)
                    cur_t = get_mnm_window_title(display)
                    if "Victory" in cur_t or "Defeat" in cur_t:
                        break
            t_bres = wait_for_title(
                display, wid, ("Magic & Mayhem • Victory", "Magic & Mayhem • Defeat", "Campaign Complete"),
                timeout_s=10.0,
            )
            time.sleep(0.5)
            p_camp_res = record("p3_18_campaign_battle_result", "p3_18_campaign_battle_result", rect)
            check(
                "campaign_battle_result_screen_displayed",
                "Victory" in t_bres or "Defeat" in t_bres or "Campaign Complete" in t_bres,
                f"title={t_bres!r} MAE_from_banner={image_mae(p_camp_banner, p_camp_res)}",
            )

            # Click OK on BattleResultWidget (TEXTBUTTON_1: 325,545,475,590 -> center 400, 567) -> Realm Viewer
            x11.click(*menu_pt(rect, 400, 567))
            t_realm_back = wait_for_title(display, wid, "Realm Viewer", timeout_s=10.0)
            time.sleep(0.5)
            record("p3_19_campaign_returned_realm_viewer", "p3_19_campaign_returned_realm_viewer", rect)
            check(
                "campaign_outcome_returned_realm_viewer",
                "Realm Viewer" in t_realm_back,
                f"title={t_realm_back!r}",
            )
        finally:
            report["p3ProgressionExit"] = stop_proc(p3_proc3, "mnm-native-p3-progression")
            p3_lf3.close()

    # ==================================================================
    # PART 4: Real In-Battle Combat, Spell Casting, Commander Controls,
    # Control Groups, Idle Cycling, Camera/Roof & F5/F8 Quick-Save Loop
    # ==================================================================
    if run_part4:
        import struct

        p4_save_dir = out_dir / "part4_battle_saves"
        if p4_save_dir.exists():
            shutil.rmtree(p4_save_dir)
        p4_save_dir.mkdir(parents=True, exist_ok=True)

        # Normalized HUD regions inside the 1024x740 battle window:
        MANA_ORB_BOX = (0.89, 0.78, 0.995, 0.96)
        FEEDBACK_BOX = (0.01, 0.06, 0.99, 0.10)
        COMMANDER_BOX = (0.16, 0.72, 0.88, 0.77)
        SELECTION_BOX = (0.16, 0.76, 0.88, 0.85)
        VITALS_BOX = (0.16, 0.84, 0.88, 0.97)
        VIEWPORT_BOX = (0.02, 0.11, 0.98, 0.71)

        # --------------------------------------------------------------
        # PART 4A: Uninterrupted Live Quick Battle on Celtic Forest
        # (Armed spell mana-orb preview, Escape cancel, Summoning,
        # Hover tooltip, Box-drag multi-selection, Shift+Right-Click
        # queued order lines, Commander Wedge/Defensive/Stop, Ctrl+1 /
        # Alt+1 control groups, Tab/F2 idle cycling, WASD/Q/E/Minimap/
        # Home/R roof removal, and F5/F8 .mnw quick-save round-trip)
        # --------------------------------------------------------------
        p4_qb_log = out_dir / "mnm_native_p4_combat.log"
        audited_logs.append(p4_qb_log)
        p4_proc, p4_lf = launch_mnm(["--native-campaign"], p4_qb_log, p4_save_dir)
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(rect)
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)

            # Main Menu -> Quick Battle Menu -> Single Player Setup -> Start (opens Portmanteau on Celtic Forest)
            x11.click(*menu_pt(rect, 400, 430))
            wait_for_title(display, wid, "Quick Battle", timeout_s=10.0)
            time.sleep(0.35)
            x11.click(*menu_pt(rect, 400, 375))
            wait_for_title(display, wid, "Quick Battle Setup", timeout_s=10.0)
            time.sleep(0.5)
            # Open Map Selection -> Filter Celtic -> pick row 0 (Celtic Forest — Corned Woods) -> OK
            x11.click(*sb_menu_pt(rect, 430, 117, top_bar_h=102))
            wait_for_title(display, wid, "Map Selection", timeout_s=8.0)
            time.sleep(0.4)
            qx0, qy0, qx1, qy1 = rect
            x11.click(qx0 + 160, qy0 + 18)
            time.sleep(0.2)
            x11.key("Down")
            time.sleep(0.1)
            x11.key("Return")
            time.sleep(0.3)
            x11.click(*sb_menu_pt(rect, 145, 555, top_bar_h=34))
            wait_for_title(display, wid, "Quick Battle Setup", timeout_s=8.0)
            time.sleep(0.35)
            # Click Start -> Portmanteau -> Start battle immediately (default full spellbook!)
            x11.click(*sb_menu_pt(rect, 687, 507, top_bar_h=102))
            wait_for_title(display, wid, "Quick Battle Spell Box", timeout_s=10.0)
            time.sleep(0.4)
            x11.click(*menu_pt(rect, 636, 76))
            wait_for_title(display, wid, "Quick Battle —", timeout_s=15.0)
            _, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            wait_for_battle_loaded(rect, "p4_qb_forest", timeout_s=15.0)
            time.sleep(0.6)

            p4_start = record("p4_01_battle_start", "p4_01_battle_start", rect)

            # 4.1 Armed spell 3-zone Mana Orb preview ([1] Summon Brownie · 7) + Escape cancel!
            x11.key("1")
            time.sleep(0.35)
            p4_armed = record("p4_02_spell_armed_preview", "p4_02_spell_armed_preview", rect)
            orb_arm_mae = region_mae(p4_start, p4_armed, MANA_ORB_BOX)
            vitals_arm_mae = region_mae(p4_start, p4_armed, VITALS_BOX)
            check(
                "p4_armed_spell_mana_orb_preview",
                orb_arm_mae > 1.2 and vitals_arm_mae > 0.3,
                f"orbMAE={orb_arm_mae} vitalsMAE={vitals_arm_mae}",
            )

            # Pressing Escape while a spell is armed must cancel aiming without opening MiniMenu
            x11.key("Escape")
            time.sleep(0.35)
            p4_canceled = record("p4_03_spell_canceled", "p4_03_spell_canceled", rect)
            orb_cancel_mae = region_mae(p4_armed, p4_canceled, MANA_ORB_BOX)
            vp_cancel_mae = region_mae(p4_start, p4_canceled, VIEWPORT_BOX)
            check(
                "p4_escape_cancels_armed_spell_cleanly",
                orb_cancel_mae > 1.2 and vp_cancel_mae < 25.0,
                f"orbCancelMAE={orb_cancel_mae} vpMAE={vp_cancel_mae}",
            )

            # 4.2 Summon 3 allied creatures along the open dirt path beside wizard
            # (hotkey + right-click ground). Capture channeling windup on cast 1!
            x11.key("1")
            time.sleep(0.2)
            x11.click(*win_pt(rect, 0.45, 0.47), button=3)
            time.sleep(0.12)
            record("p4_04_summon_cast_windup", "p4_04_summon_cast_windup", rect)
            time.sleep(1.1)

            x11.key("3")
            time.sleep(0.2)
            x11.click(*win_pt(rect, 0.48, 0.52), button=3)
            time.sleep(1.3)

            x11.key("1")
            time.sleep(0.2)
            x11.click(*win_pt(rect, 0.43, 0.49), button=3)
            time.sleep(1.3)

            # Left-click empty corner to disarm any sticky armed spell before box-dragging
            x11.click(*win_pt(rect, 0.16, 0.22), button=1)
            time.sleep(0.25)
            p4_summoned = record("p4_05_creatures_summoned", "p4_05_creatures_summoned", rect)
            summon_orb_mae = region_mae(p4_canceled, p4_summoned, MANA_ORB_BOX)
            summon_vp_mae = region_mae(p4_canceled, p4_summoned, VIEWPORT_BOX)
            check(
                "p4_summon_creatures_spent_mana_and_spawned",
                summon_orb_mae > 1.0 and summon_vp_mae > 1.0,
                f"orbMAE={summon_orb_mae} vpMAE={summon_vp_mae}",
            )

            # 4.3 Hover tooltip over summoned allies / wizard
            x11.move(*win_pt(rect, 0.46, 0.47))
            time.sleep(0.4)
            record("p4_06_hover_tooltip", "p4_06_hover_tooltip", rect)

            # 4.4 Box-drag multi-selection across wizard + summoned creatures
            dx0, dy0 = win_pt(rect, 0.28, 0.22)
            dx1, dy1 = win_pt(rect, 0.70, 0.65)
            x11.drag(dx0, dy0, dx1, dy1, button=1, steps=12)
            time.sleep(0.35)
            p4_boxsel = record("p4_07_box_drag_multi_select", "p4_07_box_drag_multi_select", rect)
            boxsel_mae = region_mae(p4_summoned, p4_boxsel, SELECTION_BOX)
            check(
                "p4_box_drag_multi_selection",
                boxsel_mae > 0.8,
                f"selectionPanelMAE={boxsel_mae}",
            )

            # 4.5 Right-click move order + Shift+Right-click queued waypoint along open dirt clearing!
            x11.click(*win_pt(rect, 0.46, 0.40), button=3)
            time.sleep(0.10)
            x11.click_with_mod("Shift_L", *win_pt(rect, 0.39, 0.45), button=3)
            time.sleep(0.12)
            p4_orders = record("p4_08_shift_queued_order_lines", "p4_08_shift_queued_order_lines", rect)
            orders_vp_mae = region_mae(p4_boxsel, p4_orders, VIEWPORT_BOX)
            orders_fb_mae = region_mae(p4_boxsel, p4_orders, FEEDBACK_BOX)
            check(
                "p4_shift_queued_move_order_lines",
                orders_vp_mae > 0.35 and orders_fb_mae > 0.2,
                f"vpMAE={orders_vp_mae} fbMAE={orders_fb_mae}",
            )

            # 4.6 Commander controls: click Wedge formation + Defensive stance + H (Stop directive)
            x0, y0, x1, y1 = rect
            cmd_y = y0 + 551
            x11.click(x0 + 352, cmd_y)  # Wedge
            time.sleep(0.25)
            x11.click(x0 + 525, cmd_y)  # Defensive
            time.sleep(0.25)
            p4_cmd = record("p4_09_commander_wedge_defensive", "p4_09_commander_wedge_defensive", rect)
            cmd_mae = region_mae(p4_boxsel, p4_cmd, COMMANDER_BOX)
            check(
                "p4_commander_formation_and_stance",
                cmd_mae > 0.4,
                f"commanderBarMAE={cmd_mae}",
            )
            x11.key("h")  # Stop directive -> makes all summoned creatures idle for Tab/F2 cycling!
            time.sleep(0.35)
            p4_stop = record("p4_10_commander_stop", "p4_10_commander_stop", rect)

            # 4.7 Control Group assign (Ctrl+1) -> clear selection -> recall (Alt+1) + Idle cycling (Tab / F2)
            x11.key_combo("Control_L", "1")
            time.sleep(0.35)
            p4_grp_set = record("p4_11_ctrl1_group_assigned", "p4_11_ctrl1_group_assigned", rect)
            grp_set_mae = region_mae(p4_stop, p4_grp_set, SELECTION_BOX)
            grp_fb_mae = region_mae(p4_stop, p4_grp_set, FEEDBACK_BOX)
            check(
                "p4_control_group_ctrl1_assigned",
                grp_set_mae > 0.2 or grp_fb_mae > 0.2,
                f"selMAE={grp_set_mae} fbMAE={grp_fb_mae}",
            )

            # Click empty map area to clear selection, then recall group 1 via Alt+1
            x11.click(*win_pt(rect, 0.14, 0.22), button=1)
            time.sleep(0.25)
            p4_cleared = record("p4_12_selection_cleared", "p4_12_selection_cleared", rect)
            x11.key_combo("Alt_L", "1")
            time.sleep(0.35)
            p4_grp_rec = record("p4_13_alt1_group_recalled", "p4_13_alt1_group_recalled", rect)
            grp_rec_mae = region_mae(p4_cleared, p4_grp_rec, SELECTION_BOX)
            check(
                "p4_control_group_alt1_recalled",
                grp_rec_mae > 0.5,
                f"selRecallMAE={grp_rec_mae}",
            )

            # Cycle idle friendly creatures with Tab and F2
            x11.key("Tab")
            time.sleep(0.35)
            p4_tab = record("p4_14_idle_cycle_tab", "p4_14_idle_cycle_tab", rect)
            x11.key("F2")
            time.sleep(0.35)
            p4_f2 = record("p4_15_idle_cycle_f2", "p4_15_idle_cycle_f2", rect)
            idle_mae = max(
                region_mae(p4_grp_rec, p4_tab, SELECTION_BOX),
                region_mae(p4_tab, p4_f2, SELECTION_BOX),
                region_mae(p4_grp_rec, p4_f2, VIEWPORT_BOX),
            )
            check(
                "p4_idle_creature_cycling_tab_f2",
                idle_mae > 0.4,
                f"maxIdleMAE={idle_mae}",
            )

            # 4.8 Camera controls: WASD pan, Q/E rotate, Minimap click-drag pan, Home recenter, R roof removal
            for _ in range(3):
                x11.key("d")
                time.sleep(0.1)
            for _ in range(2):
                x11.key("s")
                time.sleep(0.1)
            time.sleep(0.3)
            p4_wasd = record("p4_16_camera_wasd_pan", "p4_16_camera_wasd_pan", rect)
            wasd_mae = region_mae(p4_f2, p4_wasd, VIEWPORT_BOX)
            check("p4_camera_wasd_pan", wasd_mae > 1.5, f"vpMAE={wasd_mae}")

            x11.key("q")
            time.sleep(0.45)
            p4_rot = record("p4_17_camera_rotate_q", "p4_17_camera_rotate_q", rect)
            rot_mae = region_mae(p4_wasd, p4_rot, VIEWPORT_BOX)
            check("p4_camera_rotate_q", rot_mae > 1.5, f"vpMAE={rot_mae}")
            x11.key("e")
            time.sleep(0.35)

            # Minimap click-drag pan inside bottom-left minimap box
            x11.drag(x0 + 50, y0 + 610, x0 + 115, y0 + 590, button=1, steps=8)
            time.sleep(0.4)
            p4_mmpan = record("p4_18_minimap_drag_pan", "p4_18_minimap_drag_pan", rect)
            mm_mae = region_mae(p4_rot, p4_mmpan, VIEWPORT_BOX)
            check("p4_minimap_drag_pan", mm_mae > 1.5, f"vpMAE={mm_mae}")

            x11.key("Home")
            time.sleep(0.4)
            p4_home = record("p4_19_camera_home_recenter", "p4_19_camera_home_recenter", rect)

            # Toggle roof/canopy removal (R) and verify both viewport & feedback strip update, then restore
            x11.key("r")
            time.sleep(0.35)
            p4_roof = record("p4_20_roof_removal_on", "p4_20_roof_removal_on", rect)
            roof_fb_mae = region_mae(p4_home, p4_roof, FEEDBACK_BOX)
            roof_vp_mae = region_mae(p4_home, p4_roof, VIEWPORT_BOX)
            check(
                "p4_roof_removal_toggle",
                roof_fb_mae > 0.2 and roof_vp_mae > 0.3,
                f"fbMAE={roof_fb_mae} vpMAE={roof_vp_mae}",
            )
            x11.key("r")
            time.sleep(0.3)

            # 4.9 Mid-battle F5 Quick Save (.mnw) -> diverge -> F8 Quick Load round-trip!
            x11.key("F5")
            time.sleep(0.75)
            p4_f5 = record("p4_21_after_f5_quicksave", "p4_21_after_f5_quicksave", rect)
            qs_mnw = p4_save_dir / "checkpoints" / "quicksave.mnw"
            qs_mnw_ok = qs_mnw.is_file() and qs_mnw.stat().st_size > 1024
            check(
                "p4_f5_quicksave_persisted_mnw",
                qs_mnw_ok,
                f"exists={qs_mnw.is_file()} bytes={qs_mnw.stat().st_size if qs_mnw.is_file() else 0}",
            )

            # Diverge camera & state before F8 reload
            x11.key("q")
            time.sleep(0.3)
            x11.click(*win_pt(rect, 0.35, 0.42), button=3)
            time.sleep(0.8)
            p4_div = record("p4_22_diverged_before_f8", "p4_22_diverged_before_f8", rect)

            x11.key("F8")
            time.sleep(0.8)
            wait_for_battle_loaded(rect, "p4_f8_reload", timeout_s=12.0)
            wait_until_screen_changes(rect, p4_div, "p4_f8_done", min_mae=1.0, timeout_s=8.0)
            time.sleep(0.5)
            p4_f8 = record("p4_23_after_f8_quickload", "p4_23_after_f8_quickload", rect)
            f8_mae = region_mae(p4_div, p4_f8, VIEWPORT_BOX)
            check(
                "p4_f8_quickload_restored_mnw",
                f8_mae > 1.5,
                f"vpMAE_vs_diverged={f8_mae}",
            )

            # 4.10 Open Pause MiniMenu cleanly via Escape
            x11.key("Escape")
            time.sleep(0.6)
            p4_mini = record("p4_24_pause_minimenu", "p4_24_pause_minimenu", rect)
            check(
                "p4_escape_opens_pause_minimenu",
                image_mae(p4_f8, p4_mini) > 2.0,
                f"MAE={image_mae(p4_f8, p4_mini)}",
            )
        finally:
            report["p4CombatExit"] = stop_proc(p4_proc, "mnm-native-p4-combat")
            p4_lf.close()

        # --------------------------------------------------------------
        # PART 4B: Campaign Mission MNMMIS01 v11 F5 Quick-Save -> F8
        # Quick-Load Round-Trip Verification (regression check for
        # save_library.cpp MNMMIS01 v11 inspection!)
        # --------------------------------------------------------------
        p4_mis_saves = out_dir / "part4_mission_saves"
        if p4_mis_saves.exists():
            shutil.rmtree(p4_mis_saves)
        p4_mis_saves.mkdir(parents=True, exist_ok=True)
        p4_mis_log = out_dir / "mnm_native_p4_mission_quicksave.log"
        audited_logs.append(p4_mis_log)
        p4m_proc, p4m_lf = launch_mnm(["--native-campaign"], p4_mis_log, p4_mis_saves)
        try:
            mwid, mrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(mrect)
            wait_for_title(display, mwid, "Pure Native Campaign", timeout_s=10.0)
            x11.click(*menu_pt(mrect, 400, 330))  # New Game
            time.sleep(0.8)
            x11.key("space")
            wait_for_title(display, mwid, "Realm Viewer", timeout_s=12.0)
            time.sleep(0.45)
            x11.key("Escape")
            time.sleep(0.4)
            x11.click(*win_pt(mrect, 0.635, 0.925))  # Enter -> Region Entry
            wait_for_title(display, mwid, "Forest of Pain", timeout_s=8.0)
            time.sleep(0.4)
            x11.click(*menu_pt(mrect, 187, 535))  # Enter Region -> Celtic R1
            wait_for_title(
                display, mwid, ("(Initiate)", "(Apprentice)", "(Adept)", "(Wizard)"), timeout_s=15.0
            )
            _, mrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            time.sleep(0.5)  # allow 'Loading battlefield...' to paint before polling
            wait_for_battle_loaded(mrect, "p4b_celtic_r1", timeout_s=15.0)
            time.sleep(0.5)

            # Dismiss Tick-0 opening Hermes dialogue so battle input router is active (LIVE 1x)
            x11.key("space")
            time.sleep(0.45)

            # F5 Quick Save -> writes MNMMIS01 v11 quicksave.mis and verifies via inspectSaveFile
            x11.key("F5")
            time.sleep(0.6)
            p4m_f5 = record("p4_25_mission_after_f5", "p4_25_mission_after_f5", mrect)
            qs_mis = p4_mis_saves / "checkpoints" / "quicksave.mis"
            mis_ok = False
            mis_ver = 0
            mis_bytes = 0
            if qs_mis.is_file():
                hdr = qs_mis.read_bytes()[:12]
                mis_bytes = qs_mis.stat().st_size
                if len(hdr) == 12 and hdr[:8] == b"MNMMIS01":
                    mis_ver = struct.unpack("<I", hdr[8:12])[0]
                    mis_ok = mis_ver >= 11 and mis_bytes > 1024
            check(
                "p4_mission_f5_quicksave_mnmmis01_v11",
                mis_ok,
                f"exists={qs_mis.is_file()} version={mis_ver} bytes={mis_bytes}",
            )

            # Rotate camera (q) so orientation diverges before Tick 70, then F8 reloads quicksave.mis
            x11.key("q")
            time.sleep(0.35)
            p4m_div = record("p4_26_mission_diverged_before_f8", "p4_26_mission_diverged_before_f8", mrect)
            x11.key("F8")
            # Wait through 'Loading checkpoint...' until viewport restores to the un-rotated F5 state
            f8_probe = shots_dir / "_probe_p4b_f8_restored.png"
            f8_deadline = time.monotonic() + 15.0
            while time.monotonic() < f8_deadline:
                time.sleep(0.35)
                capture_root_png(display, f8_probe, crop=mrect)
                if (
                    region_mae(p4m_div, f8_probe, VIEWPORT_BOX) > 5.0
                    and region_mae(p4m_f5, f8_probe, VIEWPORT_BOX) < 6.5
                ):
                    break
            f8_probe.unlink(missing_ok=True)
            p4m_f8 = record("p4_27_mission_after_f8_quickload", "p4_27_mission_after_f8_quickload", mrect)
            m_f8_mae = region_mae(p4m_div, p4m_f8, VIEWPORT_BOX)
            m_f8_vs_f5 = region_mae(p4m_f5, p4m_f8, VIEWPORT_BOX)
            check(
                "p4_mission_f8_quickload_restored_v11",
                mis_ok and m_f8_mae > 5.0 and m_f8_vs_f5 < 6.5,
                f"vpMAE_vs_diverged={m_f8_mae} vpMAE_vs_f5={m_f8_vs_f5}",
            )
        finally:
            report["p4MissionQuickSaveExit"] = stop_proc(p4m_proc, "mnm-native-p4-mission-qs")
            p4m_lf.close()

    # ==================================================================
    # PART 5: Real 2-Window TCP Multiplayer Lobby & Live Lockstep Battle
    # + Interactive Tutorial (Celtic R9), F3 Perf HUD & In-Battle Modals
    # ==================================================================
    if run_part5:
        # --------------------------------------------------------------
        # PART 5A: Real 2-Window Side-by-Side TCP Multiplayer
        # Host (left half) + Guest (right half) on Apple M1 OpenGL:
        # QuickBattleMenu -> Create/Join TCP -> Live Lobby Roster Sync ->
        # Live Bidirectional TCP Chat -> Host Map Select Sync -> Guest
        # Ready -> Host Start -> Live 2-Player Lockstep OpenGL Battle ->
        # Synchronized Move/Cast Orders -> Clean Guest Disconnect!
        # --------------------------------------------------------------
        p5_host_saves = out_dir / "part5_mp_host_saves"
        p5_guest_saves = out_dir / "part5_mp_guest_saves"
        for d in (p5_host_saves, p5_guest_saves):
            if d.exists():
                shutil.rmtree(d)
            d.mkdir(parents=True, exist_ok=True)
        p5_host_log = out_dir / "mnm_native_p5_mp_host.log"
        p5_guest_log = out_dir / "mnm_native_p5_mp_guest.log"
        audited_logs.extend([p5_host_log, p5_guest_log])

        host_proc, host_lf = launch_mnm(["--native-campaign"], p5_host_log, p5_host_saves)
        guest_proc: subprocess.Popen[str] | None = None
        guest_lf = None
        try:
            def skip_intro_for_side(side: str, r: tuple[int, int, int, int]) -> None:
                dl = time.monotonic() + 15.0
                while time.monotonic() < dl:
                    wins = list_mnm_windows(display)
                    matched = [
                        t
                        for _, t, wr in wins
                        if (side == "left" and wr[0] < 500) or (side == "right" and wr[0] >= 500)
                    ]
                    if matched and "Pure Native Campaign" in matched[0]:
                        return
                    x11.click(*win_pt(r, 0.04, 0.04))
                    time.sleep(0.55)

            # 1) Launch Host window, tile onto LEFT half (8, 40, 704, 580)
            hwid, hrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            x11.move_resize_window(hwid, 8, 40, 704, 580)
            time.sleep(0.45)
            _, _, hrect = wait_for_window_side_title(display, "left", "Magic & Mayhem", timeout_s=10.0)
            skip_intro_for_side("left", hrect)
            hwid, _, hrect = wait_for_window_side_title(display, "left", "Pure Native Campaign", timeout_s=10.0)

            # Open Quick Battle Menu -> Create Multiplayer Game -> OK -> Host Lobby
            x11.click(*menu_pt(hrect, 400, 430))
            hwid, _, hrect = wait_for_window_side_title(display, "left", "Quick Battle", timeout_s=8.0)
            time.sleep(0.4)
            record("p5_01_quick_battle_menu", "p5_01_quick_battle_menu", hrect)

            x11.click(*menu_pt(hrect, 400, 225))  # Create Multiplayer Game
            hwid, _, hrect = wait_for_window_side_title(display, "left", "Create Multiplayer Game", timeout_s=8.0)
            time.sleep(0.4)
            record("p5_02_mp_create_setup", "p5_02_mp_create_setup", hrect)

            x11.click(*sb_menu_pt(hrect, 175, 542, top_bar_h=34))  # OK -> Host TCP Lobby
            hwid, _, hrect = wait_for_window_side_title(display, "left", "Multiplayer Lobby (Host)", timeout_s=10.0)
            time.sleep(0.55)
            p5_host_wait = record("p5_03_mp_host_lobby_waiting", "p5_03_mp_host_lobby_waiting", hrect)
            check("p5_mp_host_lobby_opened", True, f"rect={hrect}")

            # 2) Launch Guest window, tile onto RIGHT half (728, 40, 704, 580)
            known_wids = {w for w, _, _ in list_mnm_windows(display)}
            guest_proc, guest_lf = launch_mnm(["--native-campaign"], p5_guest_log, p5_guest_saves)
            gwid = ""
            g_deadline = time.monotonic() + 25.0
            while time.monotonic() < g_deadline:
                for w, t, r in list_mnm_windows(display):
                    if w not in known_wids:
                        gwid = w
                        break
                if gwid:
                    break
                time.sleep(0.25)
            if not gwid:
                raise RuntimeError("Second mnm-native (Guest) window did not appear")
            x11.move_resize_window(gwid, 728, 40, 704, 580)
            time.sleep(0.45)
            gwid, _, grect = wait_for_window_side_title(display, "right", "Magic & Mayhem", timeout_s=10.0)
            skip_intro_for_side("right", grect)
            gwid, _, grect = wait_for_window_side_title(display, "right", "Pure Native Campaign", timeout_s=10.0)

            # Guest: Quick Battle Menu -> Join Multiplayer Game -> OK -> Join TCP Lobby
            x11.click(*menu_pt(grect, 400, 430))
            gwid, _, grect = wait_for_window_side_title(display, "right", "Quick Battle", timeout_s=8.0)
            time.sleep(0.35)
            x11.click(*menu_pt(grect, 400, 300))  # Join Multiplayer Game
            gwid, _, grect = wait_for_window_side_title(display, "right", "Join Multiplayer Game", timeout_s=8.0)
            time.sleep(0.4)
            record("p5_04_mp_join_setup", "p5_04_mp_join_setup", grect)

            x11.click(*sb_menu_pt(grect, 175, 490, top_bar_h=34))  # OK -> Connect to 127.0.0.1:27960
            gwid, _, grect = wait_for_window_side_title(display, "right", "Multiplayer Lobby (Guest)", timeout_s=10.0)
            time.sleep(0.85)  # allow TCP SessionSetup + ClientSessionControl sync

            # Verify Guest appeared in Host Lobby roster!
            p5_host_joined = record("p5_05a_mp_host_after_join", "p5_05a_mp_host_after_join", hrect)
            p5_guest_joined = record("p5_05b_mp_guest_after_join", "p5_05b_mp_guest_after_join", grect)
            record("p5_05_mp_lobbies_side_by_side", "p5_05_mp_lobbies_side_by_side", (0, 30, 1440, 640))
            host_join_mae = image_mae(p5_host_wait, p5_host_joined)
            check(
                "p5_mp_guest_joined_host_tcp_lobby",
                host_join_mae > 0.35,
                f"hostLobbyMAE={host_join_mae}",
            )

            # 3) Live bidirectional TCP lobby chat!
            x11.click(*menu_pt(hrect, 400, 557))  # Host chat composer
            time.sleep(0.15)
            x11.type_text("Hello Guest")
            x11.key("Return")
            time.sleep(0.35)

            x11.click(*menu_pt(grect, 400, 557))  # Guest chat composer
            time.sleep(0.15)
            x11.type_text("Ready to duel")
            x11.key("Return")
            time.sleep(0.45)

            p5_host_chat = record("p5_06a_mp_host_chat", "p5_06a_mp_host_chat", hrect)
            p5_guest_chat = record("p5_06b_mp_guest_chat", "p5_06b_mp_guest_chat", grect)
            record("p5_06_mp_lobbies_chat_synced", "p5_06_mp_lobbies_chat_synced", (0, 30, 1440, 640))
            CHAT_BOX = (0.02, 0.50, 0.50, 0.88)
            host_chat_mae = region_mae(p5_host_joined, p5_host_chat, CHAT_BOX)
            guest_chat_mae = region_mae(p5_guest_joined, p5_guest_chat, CHAT_BOX)
            check(
                "p5_mp_bidirectional_tcp_lobby_chat",
                host_chat_mae > 0.25 and guest_chat_mae > 0.25,
                f"hostChatMAE={host_chat_mae} guestChatMAE={guest_chat_mae}",
            )

            # 4) Host Map Selection -> pick a different map -> verify Guest lobby syncs!
            x11.click(*menu_pt(hrect, 430, 117))  # Host 'Map' button
            hwid, _, hrect = wait_for_window_side_title(display, "left", "Map Selection", timeout_s=8.0)
            time.sleep(0.35)
            x11.key("Down")
            time.sleep(0.15)
            x11.click(*sb_menu_pt(hrect, 145, 555, top_bar_h=34))  # OK
            hwid, _, hrect = wait_for_window_side_title(display, "left", "Multiplayer Lobby (Host)", timeout_s=8.0)
            time.sleep(0.5)
            p5_guest_map = record("p5_07b_mp_guest_map_synced", "p5_07b_mp_guest_map_synced", grect)
            MAP_LABEL_BOX = (0.45, 0.12, 0.96, 0.26)
            map_sync_mae = region_mae(p5_guest_chat, p5_guest_map, MAP_LABEL_BOX)
            check(
                "p5_mp_host_map_selection_synced_to_guest",
                map_sync_mae > 0.1,
                f"guestMapRegionMAE={map_sync_mae}",
            )

            # 5) Guest Ready + Host Start -> Simultaneous 2-Window Live Apple M1 OpenGL Lockstep Battle!
            x11.click(*menu_pt(grect, 687, 507))  # Guest 'Ready' toggle
            time.sleep(0.4)
            x11.click(*menu_pt(hrect, 687, 507))  # Host 'Start'
            hwid, h_bt, hrect = wait_for_window_side_title(display, "left", "Multiplayer (Host)", timeout_s=15.0)
            gwid, g_bt, grect = wait_for_window_side_title(display, "right", "Multiplayer (Guest)", timeout_s=15.0)
            time.sleep(0.5)
            wait_for_battle_loaded(hrect, "p5_mp_host_loaded", timeout_s=15.0)
            wait_for_battle_loaded(grect, "p5_mp_guest_loaded", timeout_s=15.0)
            time.sleep(0.6)

            p5_host_b1 = record("p5_08a_mp_host_battle_live", "p5_08a_mp_host_battle_live", hrect)
            p5_guest_b1 = record("p5_08b_mp_guest_battle_live", "p5_08b_mp_guest_battle_live", grect)
            record("p5_08_mp_battle_live_side_by_side", "p5_08_mp_battle_live_side_by_side", (0, 30, 1440, 640))
            persp_mae = image_mae(p5_host_b1, p5_guest_b1)
            check(
                "p5_mp_both_windows_entered_distinct_lockstep_battle",
                "Multiplayer (Host)" in h_bt
                and "Multiplayer (Guest)" in g_bt
                and persp_mae > 3.0,
                f"hostTitle={h_bt!r} guestTitle={g_bt!r} perspectiveMAE={persp_mae}",
            )

            # 6) Issue live lockstep Move + Spell Cast orders on BOTH Host and Guest over TCP!
            x11.click(*win_pt(hrect, 0.50, 0.44), button=3)  # Host move order
            time.sleep(0.2)
            x11.key("1")
            time.sleep(0.15)
            x11.click(*win_pt(hrect, 0.46, 0.46), button=3)  # Host summon cast
            time.sleep(0.25)

            x11.click(*win_pt(grect, 0.50, 0.44), button=3)  # Guest move order
            time.sleep(0.2)
            x11.key("1")
            time.sleep(0.15)
            x11.click(*win_pt(grect, 0.54, 0.46), button=3)  # Guest summon cast
            time.sleep(1.5)  # ~30 synchronized 20 Hz lockstep ticks across TCP!

            p5_host_b2 = record("p5_09a_mp_host_after_orders", "p5_09a_mp_host_after_orders", hrect)
            p5_guest_b2 = record("p5_09b_mp_guest_after_orders", "p5_09b_mp_guest_after_orders", grect)
            record("p5_09_mp_battle_after_lockstep_orders", "p5_09_mp_battle_after_lockstep_orders", (0, 30, 1440, 640))
            h_adv_mae = image_mae(p5_host_b1, p5_host_b2)
            g_adv_mae = image_mae(p5_guest_b1, p5_guest_b2)
            host_log_txt = p5_host_log.read_text(encoding="utf-8", errors="replace") if p5_host_log.is_file() else ""
            guest_log_txt = p5_guest_log.read_text(encoding="utf-8", errors="replace") if p5_guest_log.is_file() else ""
            no_desync = ("desync" not in host_log_txt.lower()) and ("desync" not in guest_log_txt.lower())
            check(
                "p5_mp_lockstep_orders_advanced_zero_desync",
                h_adv_mae > 0.5 and g_adv_mae > 0.5 and no_desync,
                f"hostAdvMAE={h_adv_mae} guestAdvMAE={g_adv_mae} noDesync={no_desync}",
            )

            # 7) Clean Guest Disconnect via top-bar 'Leave Match' button + NativeConfirmModal 'Yes'
            gx0, gy0, gx1, gy1 = grect
            x11.click(gx0 + 235, gy0 + 14)  # 'Leave Match' button in battle toolbar
            time.sleep(0.45)
            x11.click(*modal_btn_pt(grect, 0))  # Confirm 'Yes'
            _, g_left_t, grect = wait_for_window_side_title(display, "right", "Quick Battle", timeout_s=10.0)
            time.sleep(0.4)
            record("p5_10_mp_after_guest_disconnect", "p5_10_mp_after_guest_disconnect", (0, 30, 1440, 640))
            check(
                "p5_mp_clean_guest_disconnect",
                "Quick Battle" in g_left_t and host_proc.poll() is None,
                f"guestTitle={g_left_t!r} hostAlive={host_proc.poll() is None}",
            )
        finally:
            if guest_proc is not None:
                report["p5MpGuestExit"] = stop_proc(guest_proc, "mnm-native-p5-mp-guest")
            if guest_lf is not None:
                guest_lf.close()
            report["p5MpHostExit"] = stop_proc(host_proc, "mnm-native-p5-mp-host")
            host_lf.close()

        # --------------------------------------------------------------
        # PART 5B: Interactive Tutorial (Celtic Region 9), F3 Performance
        # HUD, In-Battle MiniMenu -> Preferences -> Resume, & Exit Modal
        # --------------------------------------------------------------
        p5_tut_saves = out_dir / "part5_tutorial_saves"
        if p5_tut_saves.exists():
            shutil.rmtree(p5_tut_saves)
        p5_tut_saves.mkdir(parents=True, exist_ok=True)
        p5_tut_log = out_dir / "mnm_native_p5_tutorial_modals.log"
        audited_logs.append(p5_tut_log)
        tut_proc, tut_lf = launch_mnm(["--native-campaign"], p5_tut_log, p5_tut_saves)
        try:
            twid, trect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(trect)
            wait_for_title(display, twid, "Pure Native Campaign", timeout_s=10.0)

            # New Game -> skip Celtic.avi -> dismiss Realm Map tutorial -> click 'Tutorial' status bar button
            x11.click(*menu_pt(trect, 400, 330))
            time.sleep(0.8)
            x11.key("space")
            wait_for_title(display, twid, "Realm Viewer", timeout_s=12.0)
            time.sleep(0.5)
            x11.key("Escape")
            time.sleep(0.4)

            tx0, ty0, tx1, ty1 = trect
            x11.click(tx1 - 280, ty1 - 13)  # Status bar 'Tutorial' button
            t_tut = wait_for_title(display, twid, "Tutorial (Celtic Region 9)", timeout_s=15.0)
            _, trect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            time.sleep(0.5)
            wait_for_battle_loaded(trect, "p5_tutorial_loaded", timeout_s=15.0)
            time.sleep(0.7)
            p5_tut_start = record("p5_11_tutorial_celtic_r9", "p5_11_tutorial_celtic_r9", trect)
            check(
                "p5_tutorial_celtic_r9_launched",
                "Tutorial (Celtic Region 9)" in t_tut,
                f"title={t_tut!r}",
            )

            # Advance/skip opening Hermes tutorial prompt
            x11.key("F12")
            time.sleep(0.55)
            p5_tut_live = record("p5_12_tutorial_live", "p5_12_tutorial_live", trect)

            # Toggle F3 Performance HUD ON and verify top-right viewport overlay renders, then OFF!
            PERF_HUD_BOX = (0.35, 0.10, 0.99, 0.18)
            x11.key("F3")
            time.sleep(0.45)
            p5_perf_on = record("p5_13_f3_perf_hud_on", "p5_13_f3_perf_hud_on", trect)
            perf_on_mae = region_mae(p5_tut_live, p5_perf_on, PERF_HUD_BOX)
            x11.key("F3")
            time.sleep(0.35)
            p5_perf_off = record("p5_14_f3_perf_hud_off", "p5_14_f3_perf_hud_off", trect)
            perf_off_mae = region_mae(p5_perf_on, p5_perf_off, PERF_HUD_BOX)
            check(
                "p5_f3_performance_hud_toggle",
                perf_on_mae > 1.0 and perf_off_mae > 1.0,
                f"onMAE={perf_on_mae} offMAE={perf_off_mae}",
            )

            # Open Pause MiniMenu (Escape) -> Preferences -> Cancel -> MiniMenu -> Resume (Cancel)!
            x11.key("Escape")
            wait_for_title(display, twid, "Battle Menu", timeout_s=8.0)
            time.sleep(0.45)
            p5_mini = record("p5_15_inbattle_minimenu", "p5_15_inbattle_minimenu", trect)

            # Click 'Preferences' on Campaign MiniMenu (with Restart Level inserted -> slot 3: y=318)
            x11.click(*menu_pt(trect, 400, 318))
            t_mprefs = wait_for_title(display, twid, "Preferences", timeout_s=8.0)
            time.sleep(0.45)
            record("p5_16_inbattle_preferences", "p5_16_inbattle_preferences", trect)
            # Cancel Preferences -> back to MiniMenu -> Cancel MiniMenu -> Resume Battle!
            x11.click(*menu_pt(trect, 645, 550))
            wait_for_title(display, twid, "Battle Menu", timeout_s=8.0)
            time.sleep(0.35)
            x11.click(*menu_pt(trect, 400, 398))  # Cancel / Resume Battle
            t_resumed = wait_for_title(display, twid, "Tutorial (Celtic Region 9)", timeout_s=8.0)
            time.sleep(0.45)
            record("p5_17_tutorial_resumed_from_minimenu", "p5_17_tutorial_resumed_from_minimenu", trect)
            check(
                "p5_inbattle_minimenu_preferences_resume_roundtrip",
                "Preferences" in t_mprefs and "Tutorial (Celtic Region 9)" in t_resumed,
                f"prefsTitle={t_mprefs!r} resumedTitle={t_resumed!r}",
            )

            # Test MiniMenu 'Restart Level' -> Confirm Modal -> Cancel ('No') -> Resume -> 'Exit Tutorial' -> 'Yes' -> Realm Viewer!
            x11.key("Escape")
            wait_for_title(display, twid, "Battle Menu", timeout_s=8.0)
            time.sleep(0.35)
            x11.click(*menu_pt(trect, 400, 278))  # Restart Level (slot 2)
            time.sleep(0.45)
            p5_restart_modal = record("p5_18_restart_confirm_modal", "p5_18_restart_confirm_modal", trect)
            check(
                "p5_restart_level_confirm_modal",
                image_mae(p5_mini, p5_restart_modal) > 1.5,
                f"MAE={image_mae(p5_mini, p5_restart_modal)}",
            )
            x11.click(*modal_btn_pt(trect, 1))  # 'No' -> stay on MiniMenu
            time.sleep(0.35)
            x11.key("Escape")  # Resume Tutorial
            wait_for_title(display, twid, "Tutorial (Celtic Region 9)", timeout_s=8.0)
            time.sleep(0.4)

            # Click top-bar 'Exit Tutorial' button -> NativeConfirmModal 'Yes' -> Realm Viewer!
            tx0, ty0, tx1, ty1 = trect
            x11.click(tx0 + 235, ty0 + 14)  # 'Exit Tutorial'
            time.sleep(0.45)
            p5_exit_modal = record("p5_19_exit_tutorial_confirm_modal", "p5_19_exit_tutorial_confirm_modal", trect)
            x11.click(*modal_btn_pt(trect, 0))  # 'Yes' -> return to Realm Viewer
            t_back_rv = wait_for_title(display, twid, "Realm Viewer", timeout_s=10.0)
            time.sleep(0.45)
            record("p5_20_returned_realm_viewer", "p5_20_returned_realm_viewer", trect)
            check(
                "p5_exit_tutorial_returned_realm_viewer",
                "Realm Viewer" in t_back_rv,
                f"title={t_back_rv!r}",
            )
        finally:
            report["p5TutorialExit"] = stop_proc(tut_proc, "mnm-native-p5-tutorial")
            tut_lf.close()

    # ==================================================================
    # PART 6: Multi-Realm Campaign (Celtic -> Classical/Greek -> Medieval),
    # Real FMV Cutscenes (Intro0/Intro1/Celtic/Greek/Medieval), Portrait Aging,
    # Cross-Realm Carryover, Greek/Medieval Live Battles & Campaign Complete
    # ==================================================================
    if run_part6:
        def fmv_mean_luma(png_path: Path) -> float:
            im = Image.open(png_path).convert("L")
            w, h = im.size
            crop = im.crop((int(w * 0.12), int(h * 0.12), int(w * 0.88), int(h * 0.80)))
            vals = list(crop.getdata())
            return round(sum(vals) / max(1, len(vals)), 3)

        def make_multirealm_save(complete_all: bool) -> dict[str, Any]:
            reg_prog: dict[str, Any] = {}
            reg_diffs: dict[str, int] = {}
            for i in range(1, 9):
                rid = f"celtic-region-{i}"
                reg_diffs[rid] = 1
                reg_prog[rid] = {
                    "best_experience": 180,
                    "max_experience": 220,
                    "highest_difficulty": 1,
                    "victories": 1,
                    "attempts": 1,
                    "best_rating_max": 220,
                    "best_rating_earned": 180,
                }
            for i in range(1, 13):
                rid = f"greek-region-{i}"
                reg_diffs[rid] = 2
                reg_prog[rid] = {
                    "best_experience": 240,
                    "max_experience": 280,
                    "highest_difficulty": 2,
                    "victories": 1,
                    "attempts": 1,
                    "best_rating_max": 280,
                    "best_rating_earned": 240,
                }
            med_limit = 17 if complete_all else 16
            for i in range(1, med_limit):
                rid = f"medieval-region-{i}"
                reg_diffs[rid] = 2
                reg_prog[rid] = {
                    "best_experience": 260,
                    "max_experience": 300,
                    "highest_difficulty": 2,
                    "victories": 1,
                    "attempts": 1,
                    "best_rating_max": 300,
                    "best_rating_earned": 260,
                }
            return {
                "schema": 1,
                "campaign_id": "part6-complete" if complete_all else "part6-multirealm",
                "wizard_name": "Cornelius",
                "active_realm": 2 if complete_all else 0,
                "default_difficulty": 2,
                "selected_regions": [
                    "celtic-region-8" if complete_all else "celtic-ship-9",
                    "greek-region-1",
                    "medieval-region-16",
                ],
                "player_locations": [8, 1, 16 if complete_all else 15],
                "experience_points": 2450 if complete_all else 1850,
                "total_experience_earned": 6400 if complete_all else 5600,
                "stats": [140, 420, 26, 4, 4, 4],
                "region_difficulties": reg_diffs,
                "region_progress": reg_prog,
                "talisman_loadout": [
                    {"talisman_id": "talisman-0-0", "item_id": "ingredient-mandrake", "spell_id": "ingredient-mandrake-a0", "alignment": 0},
                    {"talisman_id": "talisman-0-1", "item_id": "ingredient-laurel", "spell_id": "ingredient-laurel-a0", "alignment": 0},
                    {"talisman_id": "talisman-1-0", "item_id": "ingredient-brimstone", "spell_id": "ingredient-brimstone-a1", "alignment": 1},
                    {"talisman_id": "talisman-1-1", "item_id": "ingredient-clover", "spell_id": "ingredient-clover-a1", "alignment": 1},
                    {"talisman_id": "talisman-2-0", "item_id": "ingredient-holly", "spell_id": "ingredient-holly-a2", "alignment": 2},
                    {"talisman_id": "talisman-2-1", "item_id": "ingredient-sardonyx", "spell_id": "ingredient-sardonyx-a2", "alignment": 2},
                ],
                "tutorial_completed": True,
                "realm_tutorial_seen": True,
                "imported_ingredients": [0, 1, 2, 3, 4, 5, 7, 9, 10, 11, 14, 19],
                "spell_discovery_mode": "native_xp",
            }

        # --------------------------------------------------------------
        # PART 6A: Live FMV Cutscenes (Intro0.avi -> Intro1.avi ->
        # Main Menu -> New Game -> Celtic.avi -> Celtic Realm Viewer)
        # --------------------------------------------------------------
        p6_fmv_dir = out_dir / "part6_fmv_saves"
        if p6_fmv_dir.exists():
            shutil.rmtree(p6_fmv_dir)
        p6_fmv_dir.mkdir(parents=True, exist_ok=True)
        p6_fmv_log = out_dir / "mnm_native_p6_cutscenes.log"
        audited_logs.append(p6_fmv_log)
        p6_fmv_proc, p6_fmv_lf = launch_mnm(["--native-campaign"], p6_fmv_log, p6_fmv_dir)
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            t_intro = wait_for_title(display, wid, "Introduction", timeout_s=10.0)
            time.sleep(2.2)
            p6_intro0 = record("p6_01_intro0_fmv", "p6_01_intro0_fmv", rect)
            luma_intro0 = fmv_mean_luma(p6_intro0)

            # Skip Intro0 -> Intro1
            x11.click(*win_pt(rect, 0.5, 0.5))
            time.sleep(2.0)
            p6_intro1 = record("p6_02_intro1_fmv", "p6_02_intro1_fmv", rect)
            luma_intro1 = fmv_mean_luma(p6_intro1)
            intro_diff = image_mae(p6_intro0, p6_intro1)
            check(
                "p6_intro_fmvs_rendered",
                "Introduction" in t_intro and (luma_intro0 > 2.0 or luma_intro1 > 2.0) and intro_diff > 1.0,
                f"title={t_intro!r} luma0={luma_intro0} luma1={luma_intro1} diffMAE={intro_diff}",
            )

            # Skip Intro1 -> Main Menu
            x11.key("Escape")
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)
            time.sleep(0.45)

            # Click New Game -> Celtic.avi cutscene -> skip to Celtic Realm Viewer
            x11.click(*menu_pt(rect, 400, 330))
            t_celtic_fmv = wait_for_title(display, wid, "The Celtic Realm", timeout_s=10.0)
            time.sleep(2.2)
            p6_celtic_fmv = record("p6_03_celtic_fmv", "p6_03_celtic_fmv", rect)
            luma_celtic = fmv_mean_luma(p6_celtic_fmv)
            x11.key("space")
            t_celtic_rv = wait_for_title(display, wid, "Realm Viewer — Celtic", timeout_s=12.0)
            check(
                "p6_celtic_realm_fmv_rendered",
                "The Celtic Realm" in t_celtic_fmv and luma_celtic > 2.0 and "Realm Viewer — Celtic" in t_celtic_rv,
                f"fmvTitle={t_celtic_fmv!r} luma={luma_celtic} rvTitle={t_celtic_rv!r}",
            )
        finally:
            report["p6CutscenesExit"] = stop_proc(p6_fmv_proc, "mnm-native-p6-cutscenes")
            p6_fmv_lf.close()

        # --------------------------------------------------------------
        # PART 6B: Multi-Realm Journey (Celtic -> Greek.avi -> Greek
        # Realm + Adult Portrait + Greek Battle -> Medieval.avi ->
        # Medieval Realm + Elder Portrait + Dinas Emrys Final Battle)
        # --------------------------------------------------------------
        p6_mr_dir = out_dir / "part6_multirealm_saves"
        if p6_mr_dir.exists():
            shutil.rmtree(p6_mr_dir)
        p6_mr_dir.mkdir(parents=True, exist_ok=True)
        (p6_mr_dir / "multirealm_hero.json").write_text(
            json.dumps(make_multirealm_save(False), indent=2) + "\n", encoding="utf-8"
        )

        p6_mr_log = out_dir / "mnm_native_p6_multirealm.log"
        audited_logs.append(p6_mr_log)
        p6_mr_proc, p6_mr_lf = launch_mnm(["--native-campaign"], p6_mr_log, p6_mr_dir)
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(rect)
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)
            time.sleep(0.4)

            # Load multirealm_hero.json -> Realm Viewer — Celtic
            x11.click(*menu_pt(rect, 400, 380))
            wait_for_title(display, wid, "Load Campaign", timeout_s=8.0)
            time.sleep(0.4)
            x11.click(*menu_pt(rect, 145, 555))
            t_rv_celtic = wait_for_title(display, wid, "Realm Viewer — Celtic", timeout_s=10.0)
            time.sleep(0.6)
            p6_celtic_rv = record("p6_04_celtic_realm", "p6_04_celtic_realm", rect)

            # Character Screen in Celtic -> Young Cornelius (WizardFace0)
            x11.click(*win_pt(rect, 0.825, 0.045))
            wait_for_title(display, wid, "Character Screen", timeout_s=8.0)
            time.sleep(0.5)
            p6_char_young = record("p6_05_char_celtic_young", "p6_05_char_celtic_young", rect)
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer — Celtic", timeout_s=8.0)
            time.sleep(0.4)

            # Sail Celtic Exit Ship (celtic-ship-9 is pre-selected -> Return triggers shipTravelRequested -> Greek.avi!)
            x11.key("Return")
            t_greek_fmv = wait_for_title(display, wid, "The Greek Realm", timeout_s=15.0)
            time.sleep(2.2)
            p6_greek_fmv = record("p6_06_greek_fmv", "p6_06_greek_fmv", rect)
            luma_greek = fmv_mean_luma(p6_greek_fmv)
            x11.key("space")
            t_rv_greek = wait_for_title(display, wid, "Realm Viewer — Greek", timeout_s=12.0)
            time.sleep(0.6)
            p6_greek_rv = record("p6_07_greek_realm", "p6_07_greek_realm", rect)
            check(
                "p6_celtic_to_greek_ship_and_fmv",
                "Realm Viewer — Celtic" in t_rv_celtic
                and "The Greek Realm" in t_greek_fmv
                and luma_greek > 2.0
                and "Realm Viewer — Greek" in t_rv_greek
                and image_mae(p6_celtic_rv, p6_greek_rv) > 10.0,
                f"fmvTitle={t_greek_fmv!r} luma={luma_greek} rvTitle={t_rv_greek!r} mapMAE={image_mae(p6_celtic_rv, p6_greek_rv)}",
            )

            # Character Screen in Greek -> Adult Cornelius (WizardFace1)
            CHAR_PORTRAIT_BOX = (0.04, 0.06, 0.48, 0.56)
            x11.click(*win_pt(rect, 0.825, 0.045))
            wait_for_title(display, wid, "Character Screen", timeout_s=8.0)
            time.sleep(0.5)
            p6_char_adult = record("p6_08_char_greek_adult", "p6_08_char_greek_adult", rect)
            young_vs_adult_mae = region_mae(p6_char_young, p6_char_adult, CHAR_PORTRAIT_BOX)
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer — Greek", timeout_s=8.0)
            time.sleep(0.4)

            # Verify cross-realm Grimoire & Spellbox (Portmanteau) carryover
            x11.click(*win_pt(rect, 0.875, 0.045))
            t_grim = wait_for_title(display, wid, "Grimoire", timeout_s=8.0)
            time.sleep(0.45)
            record("p6_09_grimoire_multirealm", "p6_09_grimoire_multirealm", rect)
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer — Greek", timeout_s=8.0)
            time.sleep(0.35)

            x11.click(*win_pt(rect, 0.935, 0.045))
            t_sb = wait_for_title(display, wid, "Spell Box", timeout_s=8.0)
            time.sleep(0.45)
            record("p6_10_spellbox_multirealm", "p6_10_spellbox_multirealm", rect)
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer — Greek", timeout_s=8.0)
            time.sleep(0.4)
            check(
                "p6_greek_adult_portrait_and_carryover",
                young_vs_adult_mae > 3.0 and "Grimoire" in t_grim and "Spell Box" in t_sb,
                f"youngVsAdultMAE={young_vs_adult_mae} grim={t_grim!r} sb={t_sb!r}",
            )

            # Launch live Greek Region 1 (The Base Of Olumpus) on Apple M1 OpenGL!
            x11.key("Return")
            t_gr_entry = wait_for_title(display, wid, ("Olumpus", "Olympus"), timeout_s=10.0)
            time.sleep(0.45)
            record("p6_11_greek_region_entry", "p6_11_greek_region_entry", rect)
            x11.click(*menu_pt(rect, 187, 535))  # Play
            t_gr_battle = wait_for_title(display, wid, ("(Adept)", "(Apprentice)", "(Wizard)", "(Initiate)"), timeout_s=15.0)
            _, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            wait_for_battle_loaded(rect, "p6_greek_battle", timeout_s=20.0)
            time.sleep(0.6)
            x11.key("F12")
            time.sleep(0.4)
            x11.key("space")
            time.sleep(0.7)
            p6_gr_gl = record("p6_12_greek_battle_gl", "p6_12_greek_battle_gl", rect)
            x11.key("q")
            time.sleep(0.6)
            p6_gr_rot = record("p6_13_greek_battle_action", "p6_13_greek_battle_action", rect)
            gr_rot_mae = image_mae(p6_gr_gl, p6_gr_rot)
            check(
                "p6_greek_live_battle_gl",
                ("Olumpus" in t_gr_entry or "Olympus" in t_gr_entry)
                and "(" in t_gr_battle
                and gr_rot_mae > 2.0,
                f"entry={t_gr_entry!r} title={t_gr_battle!r} rotMAE={gr_rot_mae}",
            )

            # Return to Greek Realm Viewer via top-bar 'Return to Realm' -> Confirm 'Yes'
            gx0, gy0, _, _ = rect
            x11.click(gx0 + 235, gy0 + 14)
            time.sleep(0.45)
            x11.click(*modal_btn_pt(rect, 0))
            wait_for_title(display, wid, "Realm Viewer — Greek", timeout_s=10.0)
            time.sleep(0.6)

            # Sail Greek Exit Ship (greek-ship-14 at 800x600 flagPos0=(737,205) -> click (737,180)) -> Medieval.avi!
            x11.click(*menu_pt(rect, 737, 180))
            t_med_fmv = wait_for_title(display, wid, "The Medieval Realm", timeout_s=18.0)
            time.sleep(2.2)
            p6_med_fmv = record("p6_14_medieval_fmv", "p6_14_medieval_fmv", rect)
            luma_med = fmv_mean_luma(p6_med_fmv)
            x11.key("space")
            t_rv_med = wait_for_title(display, wid, "Realm Viewer — Medieval", timeout_s=12.0)
            time.sleep(0.6)
            p6_med_rv = record("p6_15_medieval_realm", "p6_15_medieval_realm", rect)
            check(
                "p6_greek_to_medieval_ship_and_fmv",
                "The Medieval Realm" in t_med_fmv
                and luma_med > 2.0
                and "Realm Viewer — Medieval" in t_rv_med
                and image_mae(p6_greek_rv, p6_med_rv) > 10.0,
                f"fmvTitle={t_med_fmv!r} luma={luma_med} rvTitle={t_rv_med!r} mapMAE={image_mae(p6_greek_rv, p6_med_rv)}",
            )

            # Character Screen in Medieval -> Elder Cornelius (WizardFace2)
            x11.click(*win_pt(rect, 0.825, 0.045))
            wait_for_title(display, wid, "Character Screen", timeout_s=8.0)
            time.sleep(0.5)
            p6_char_elder = record("p6_16_char_medieval_elder", "p6_16_char_medieval_elder", rect)
            adult_vs_elder_mae = region_mae(p6_char_adult, p6_char_elder, CHAR_PORTRAIT_BOX)
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer — Medieval", timeout_s=8.0)
            time.sleep(0.4)

            # Open Spell Research in Medieval
            x11.click(*menu_pt(rect, 527, 20))
            t_med_sr = wait_for_title(display, wid, "Spell Research", timeout_s=8.0)
            time.sleep(0.45)
            record("p6_17_spell_research_medieval", "p6_17_spell_research_medieval", rect)
            x11.key("Escape")
            wait_for_title(display, wid, "Realm Viewer — Medieval", timeout_s=8.0)
            time.sleep(0.4)
            check(
                "p6_medieval_elder_portrait_and_research",
                adult_vs_elder_mae > 3.0 and "Spell Research" in t_med_sr,
                f"adultVsElderMAE={adult_vs_elder_mae} srTitle={t_med_sr!r}",
            )

            # Launch Medieval Region 16 (Dinas Emrys — Final 4v3 Showdown!) on Apple M1 OpenGL!
            x11.key("Return")
            t_dinas_entry = wait_for_title(display, wid, "Dinas Emrys", timeout_s=12.0)
            time.sleep(0.45)
            record("p6_18_medieval_dinas_entry", "p6_18_medieval_dinas_entry", rect)
            x11.click(*menu_pt(rect, 187, 535))  # Play
            t_dinas_battle = wait_for_title(display, wid, ("(Adept)", "(Apprentice)", "(Wizard)", "(Initiate)"), timeout_s=20.0)
            _, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            wait_for_battle_loaded(rect, "p6_dinas_battle", timeout_s=25.0)
            time.sleep(0.6)
            x11.key("F12")
            time.sleep(0.4)
            x11.key("space")
            time.sleep(0.8)
            p6_dinas_gl = record("p6_19_medieval_dinas_gl", "p6_19_medieval_dinas_gl", rect)
            x11.key("q")
            time.sleep(0.6)
            p6_dinas_rot = record("p6_20_medieval_dinas_action", "p6_20_medieval_dinas_action", rect)
            dinas_rot_mae = image_mae(p6_dinas_gl, p6_dinas_rot)
            # Compare in-battle Mana Orb portrait between Greek (Adult) and Medieval (Elder)!
            MANA_ORB_BOX = (0.88, 0.72, 0.99, 0.92)
            battle_orb_age_mae = region_mae(p6_gr_gl, p6_dinas_gl, MANA_ORB_BOX)
            check(
                "p6_medieval_dinas_emrys_live_battle_gl",
                "Dinas Emrys" in t_dinas_entry
                and "Dinas Emrys" in t_dinas_battle
                and "(" in t_dinas_battle
                and dinas_rot_mae > 2.0
                and battle_orb_age_mae > 1.5,
                f"entry={t_dinas_entry!r} title={t_dinas_battle!r} rotMAE={dinas_rot_mae} orbAgeMAE={battle_orb_age_mae}",
            )

            # Return cleanly to Medieval Realm Viewer
            dx0, dy0, _, _ = rect
            x11.click(dx0 + 235, dy0 + 14)
            time.sleep(0.45)
            x11.click(*modal_btn_pt(rect, 0))
            wait_for_title(display, wid, "Realm Viewer — Medieval", timeout_s=10.0)
            time.sleep(0.4)
        finally:
            report["p6MultiRealmExit"] = stop_proc(p6_mr_proc, "mnm-native-p6-multirealm")
            p6_mr_lf.close()

        # --------------------------------------------------------------
        # PART 6C: Campaign Complete (36/36 conquered) Save & Instant
        # Post-Campaign Multi-Realm Switching (Medieval -> Greek -> Celtic)
        # --------------------------------------------------------------
        p6_cc_dir = out_dir / "part6_complete_saves"
        if p6_cc_dir.exists():
            shutil.rmtree(p6_cc_dir)
        p6_cc_dir.mkdir(parents=True, exist_ok=True)
        (p6_cc_dir / "campaign_complete.json").write_text(
            json.dumps(make_multirealm_save(True), indent=2) + "\n", encoding="utf-8"
        )
        p6_cc_log = out_dir / "mnm_native_p6_complete.log"
        audited_logs.append(p6_cc_log)
        p6_cc_proc, p6_cc_lf = launch_mnm(["--native-campaign"], p6_cc_log, p6_cc_dir)
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(rect)
            wait_for_title(display, wid, "Pure Native Campaign", timeout_s=10.0)
            time.sleep(0.4)

            x11.click(*menu_pt(rect, 400, 380))
            wait_for_title(display, wid, "Load Campaign", timeout_s=8.0)
            time.sleep(0.4)
            x11.click(*menu_pt(rect, 145, 555))
            t_cc_med = wait_for_title(display, wid, "Realm Viewer — Medieval", timeout_s=10.0)
            time.sleep(0.55)
            p6_cc_med = record("p6_21_campaign_complete_medieval", "p6_21_campaign_complete_medieval", rect)

            # PageUp -> Greek, PageUp -> Celtic
            x11.key("Prior")
            t_cc_gr = wait_for_title(display, wid, "Realm Viewer — Greek", timeout_s=8.0)
            time.sleep(0.5)
            p6_cc_gr = record("p6_22_campaign_complete_greek", "p6_22_campaign_complete_greek", rect)

            x11.key("Prior")
            t_cc_cel = wait_for_title(display, wid, "Realm Viewer — Celtic", timeout_s=8.0)
            time.sleep(0.5)
            p6_cc_cel = record("p6_23_campaign_complete_celtic", "p6_23_campaign_complete_celtic", rect)
            check(
                "p6_campaign_complete_all_realms_navigation",
                "Realm Viewer — Medieval" in t_cc_med
                and "Realm Viewer — Greek" in t_cc_gr
                and "Realm Viewer — Celtic" in t_cc_cel
                and image_mae(p6_cc_med, p6_cc_gr) > 10.0
                and image_mae(p6_cc_gr, p6_cc_cel) > 10.0,
                f"titles={[t_cc_med, t_cc_gr, t_cc_cel]}",
            )
        finally:
            report["p6CompleteExit"] = stop_proc(p6_cc_proc, "mnm-native-p6-complete")
            p6_cc_lf.close()

    # ==================================================================
    # PART 7: Unified Pure-Native UX Polish Lock-In
    #   7A: Live Battle PAUSED Banner, Ctrl+M Mute Toast, F1 Controls
    #       (1280x920 + 800x600 scrollable), F4 Grimoire Context-Jump,
    #       Minimap Order Ping & Control-Group Health Pill
    #   7B: Live Quick Battle -> Match Stats & One-Click Watch Replay
    #   7C: Direct `--replay <file.mnr>` & Positional `.mnr` Launch +
    #       Replay Observer Mode F1 Overlay
    # ==================================================================
    if run_part7:
        # --------------------------------------------------------------
        # PART 7A: Standalone Live Battle Tactical QoL & Overlays
        # --------------------------------------------------------------
        p7_battle_saves = out_dir / "part7_battle_saves"
        if p7_battle_saves.exists():
            shutil.rmtree(p7_battle_saves)
        p7_battle_saves.mkdir(parents=True, exist_ok=True)
        p7a_log = out_dir / "mnm_native_p7a_battle.log"
        audited_logs.append(p7a_log)
        p7a_proc, p7a_lf = launch_mnm(
            ["--native-battle", "spellbook", "--battle-commander"],
            p7a_log,
            None,
        )
        try:
            wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            x0, y0, x1, y1 = rect
            wait_for_battle_loaded(rect, "p7a_live_battle", timeout_s=25.0)
            time.sleep(0.6)
            p7_base = record("p7_01_battle_base", "p7_01_battle_base", rect)

            # 1) Space -> Pause -> non-blocking PAUSED viewport banner at top-center
            x11.key("space")
            time.sleep(0.4)
            p7_paused = record("p7_02_paused_banner", "p7_02_paused_banner", rect)
            paused_top_mae = region_mae(p7_base, p7_paused, (0.35, 0.08, 0.65, 0.20))
            check(
                "p7_paused_banner_visible",
                paused_top_mae > 1.5,
                f"pausedTopMAE={paused_top_mae}",
            )

            # 2) Ctrl+M -> instant audio mute + bottom-center viewport toast, then unmute
            x11.key_combo("Control_L", "m")
            time.sleep(0.3)
            p7_muted = record("p7_03_ctrl_m_muted_toast", "p7_03_ctrl_m_muted_toast", rect)
            toast_mae = region_mae(p7_paused, p7_muted, (0.38, 0.70, 0.62, 0.80))
            x11.key_combo("Control_L", "m")
            time.sleep(0.25)
            check(
                "p7_ctrl_m_mute_toast",
                toast_mae > 0.8,
                f"toastMAE={toast_mae}",
            )

            # 3) F1 -> Controls & Hotkeys overlay (1280x920) -> Esc dismisses cleanly
            x11.key("F1")
            time.sleep(0.45)
            p7_f1 = record("p7_04_f1_controls_1280", "p7_04_f1_controls_1280", rect)
            f1_open_mae = image_mae(p7_paused, p7_f1)
            x11.key("Escape")
            time.sleep(0.45)
            p7_f1_closed = record("p7_04b_f1_closed", "p7_04b_f1_closed", rect)
            f1_close_mae = image_mae(p7_f1, p7_f1_closed)
            f1_rt_mae = image_mae(p7_paused, p7_f1_closed)
            check(
                "p7_f1_controls_overlay_1280",
                f1_open_mae > 3.0 and f1_close_mae > 3.0 and f1_rt_mae < 12.0,
                f"openMAE={f1_open_mae} closeMAE={f1_close_mae} roundtripMAE={f1_rt_mae}",
            )

            # 4) Arm [1] (Summon Brownie) + F4 -> In-battle Grimoire context-smart jump -> F4 closes
            x11.key("1")
            time.sleep(0.3)
            x11.key("F4")
            time.sleep(0.6)
            p7_grim = record("p7_05_f4_grimoire_context_jump", "p7_05_f4_grimoire_context_jump", rect)
            grim_open_mae = image_mae(p7_paused, p7_grim)
            x11.key("F4")
            time.sleep(0.5)
            p7_grim_closed = record("p7_05b_grimoire_closed", "p7_05b_grimoire_closed", rect)
            grim_close_mae = image_mae(p7_grim, p7_grim_closed)
            x11.key("Escape")  # Cancel armed spell
            time.sleep(0.25)
            check(
                "p7_f4_grimoire_context_jump",
                grim_open_mae > 15.0 and grim_close_mae > 15.0,
                f"openMAE={grim_open_mae} closeMAE={grim_close_mae}",
            )

            # 5) Resume live sim -> Select all + Ctrl+1 control group + Minimap right-click order ping
            x11.key("space")
            time.sleep(0.35)
            x11.click(x0 + 205, y1 - 188)  # 'Select all' button in Commander bar
            time.sleep(0.25)
            x11.key_combo("Control_L", "1")
            time.sleep(0.25)
            x11.click(x0 + 82, y1 - 110, button=3)  # Right-click minimap -> cyan order ping
            time.sleep(0.22)
            p7_mm = record("p7_06_minimap_ping_and_group", "p7_06_minimap_ping_and_group", rect)
            mm_group_mae = region_mae(p7_base, p7_mm, (0.0, 0.78, 0.35, 0.98))
            check(
                "p7_minimap_order_ping_and_group_pill",
                mm_group_mae > 0.6,
                f"minimapAndGroupMAE={mm_group_mae}",
            )

            # 6) Pause & resize window to tight 800x600 -> verify PAUSED tuck & scrollable F1 overlay
            x11.key("space")
            time.sleep(0.3)
            x11.move_resize_window(wid, 0, 0, 800, 600)
            time.sleep(0.5)
            _, rect800 = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=8.0, min_w=700, min_h=500)
            p7_800_paused = record("p7_07_800x600_paused", "p7_07_800x600_paused", rect800)
            x11.key("F1")
            time.sleep(0.45)
            p7_800_f1 = record("p7_08_800x600_f1_scrollable", "p7_08_800x600_f1_scrollable", rect800)
            f1_800_mae = image_mae(p7_800_paused, p7_800_f1)
            x11.key("Escape")
            time.sleep(0.25)
            check(
                "p7_800x600_overlays_responsive",
                (rect800[2] - rect800[0]) <= 820
                and (rect800[3] - rect800[1]) <= 620
                and f1_800_mae > 4.0,
                f"rect800={rect800} f1_800_MAE={f1_800_mae}",
            )
        finally:
            report["p7aBattleExit"] = stop_proc(p7a_proc, "mnm-native-p7a-battle")
            p7a_lf.close()

        # --------------------------------------------------------------
        # PART 7B: Live Quick Battle -> Match Stats & One-Click Watch Replay
        # --------------------------------------------------------------
        p7_qb_saves = out_dir / "part7_qb_saves"
        if p7_qb_saves.exists():
            shutil.rmtree(p7_qb_saves)
        p7_qb_saves.mkdir(parents=True, exist_ok=True)
        p7b_log = out_dir / "mnm_native_p7b_quickbattle.log"
        audited_logs.append(p7b_log)
        p7b_proc, p7b_lf = launch_mnm(["--native-campaign"], p7b_log, p7_qb_saves)
        p7_saved_mnr: Path | None = None
        try:
            qwid, qrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=25.0)
            skip_intro_fmvs(qrect)
            wait_for_title(display, qwid, "Pure Native Campaign", timeout_s=10.0)
            time.sleep(0.4)

            # Main Menu -> Quick Battle -> Create Single Player Game
            x11.click(*menu_pt(qrect, 400, 430))
            wait_for_title(display, qwid, "Quick Battle", timeout_s=10.0)
            time.sleep(0.35)
            x11.click(*menu_pt(qrect, 400, 375))
            wait_for_title(display, qwid, "Quick Battle Setup", timeout_s=10.0)
            time.sleep(0.5)
            _, qrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            qx0, qy0, qx1, qy1 = qrect

            # Select Celtic Plains — Standing Stones + Wizard 1v3 50-HP for fast real combat outcome
            x11.click(*sb_menu_pt(qrect, 430, 117, top_bar_h=102))
            wait_for_title(display, qwid, "Map Selection", timeout_s=8.0)
            time.sleep(0.4)
            x11.click(qx0 + 160, qy0 + 18)
            time.sleep(0.2)
            x11.key("Down")
            time.sleep(0.1)
            x11.key("Return")
            time.sleep(0.3)
            x11.click(*sb_menu_pt(qrect, 400, 220, top_bar_h=34))
            time.sleep(0.15)
            x11.key("Down")
            time.sleep(0.2)
            x11.click(*sb_menu_pt(qrect, 145, 555, top_bar_h=34))
            wait_for_title(display, qwid, "Quick Battle Setup", timeout_s=8.0)
            time.sleep(0.4)

            x11.click(qx0 + 890, qy0 + 18)
            time.sleep(0.2)
            for _ in range(2):
                x11.key("Down")
                time.sleep(0.08)
            x11.key("Return")
            time.sleep(0.2)
            x11.click(qx0 + 150, qy0 + 82)
            time.sleep(0.15)
            x11.key("Up")
            time.sleep(0.08)
            x11.key("Up")
            time.sleep(0.15)
            x11.click(qx0 + 500, qy0 + 82)
            time.sleep(0.2)
            for _ in range(2):
                x11.key("Down")
                time.sleep(0.08)
            x11.key("Return")
            time.sleep(0.2)
            x11.click(*sb_menu_pt(qrect, 687, 187, top_bar_h=102))
            time.sleep(0.15)
            x11.key("Home")
            time.sleep(0.15)
            x11.click(*sb_menu_pt(qrect, 225, 62, top_bar_h=102))
            time.sleep(0.15)
            x11.key("End")
            time.sleep(0.25)

            # Start -> Portmanteau -> slot 3 ingredients -> Start battle
            x11.click(*sb_menu_pt(qrect, 687, 507, top_bar_h=102))
            wait_for_title(display, qwid, "Quick Battle Spell Box", timeout_s=10.0)
            time.sleep(0.4)
            for item_idx, tal_pos in [(0, (240, 50)), (1, (146, 50)), (2, (52, 50))]:
                x11.click(*menu_pt(qrect, 332 + item_idx * 83, 136))
                time.sleep(0.18)
                x11.click(*menu_pt(qrect, *tal_pos))
                time.sleep(0.2)
            x11.click(*menu_pt(qrect, 636, 76))
            wait_for_title(display, qwid, "Quick Battle —", timeout_s=15.0)
            _, qrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)
            qx0, qy0, qx1, qy1 = qrect
            wait_for_battle_loaded(qrect, "p7b_qb_live", timeout_s=20.0)
            time.sleep(0.5)

            # Cast spell [1], enable 2x speed, march to center via minimap for fast combat outcome
            x11.key("1")
            time.sleep(0.25)
            x11.click(*win_pt(qrect, 0.55, 0.48), button=3)
            time.sleep(0.4)
            x11.key("Escape")
            time.sleep(0.2)
            x11.click(qx0 + 479, qy0 + 14)  # 2x speed
            time.sleep(0.25)
            x11.click(qx0 + 84, qy0 + 616, button=3)  # minimap center

            qb_replays = p7_qb_saves / "replays"
            outcome_reached = False
            deadline = time.monotonic() + 85.0
            while time.monotonic() < deadline:
                if qb_replays.is_dir():
                    mnrs = sorted(qb_replays.glob("*.mnr"))
                    if mnrs:
                        p7_saved_mnr = mnrs[-1]
                        outcome_reached = True
                        break
                cur_t = get_mnm_window_title(display)
                if "Quick Battle Victory" in cur_t or "Quick Battle Defeat" in cur_t:
                    outcome_reached = True
                    break
                time.sleep(0.8)
            check("p7_qb_outcome_and_autosaved_replay", outcome_reached and p7_saved_mnr is not None, f"mnr={p7_saved_mnr}")
            time.sleep(2.2)

            cur_t = get_mnm_window_title(display)
            if "Quick Battle Victory" not in cur_t and "Quick Battle Defeat" not in cur_t:
                for cx_frac, cy_frac in [(0.38, 0.34), (0.39, 0.36), (0.40, 0.38), (0.42, 0.44)]:
                    x11.click(*win_pt(qrect, cx_frac, cy_frac))
                    time.sleep(0.45)
                    cur_t = get_mnm_window_title(display)
                    if "Quick Battle Victory" in cur_t or "Quick Battle Defeat" in cur_t:
                        break
            t_res = wait_for_title(display, qwid, ("Quick Battle Victory", "Quick Battle Defeat"), timeout_s=10.0)
            time.sleep(0.5)
            p7_qb_res = record("p7_09_qb_result_stats_replay", "p7_09_qb_result_stats_replay", qrect)

            # Click one-click 'Watch Replay' button (800x600 rect 578..764, 480..516 -> center 671, 498)
            x11.click(*menu_pt(qrect, 671, 498))
            t_rep = wait_for_title(display, qwid, "Replay", timeout_s=15.0)
            wait_for_battle_loaded(qrect, "p7b_watch_replay", timeout_s=20.0)
            time.sleep(0.5)
            p7_watch = record("p7_10_watch_replay_from_result", "p7_10_watch_replay_from_result", qrect)
            check(
                "p7_one_click_watch_replay_from_result",
                ("Quick Battle Victory" in t_res or "Quick Battle Defeat" in t_res)
                and "Replay" in t_rep
                and image_mae(p7_qb_res, p7_watch) > 15.0,
                f"resTitle={t_res!r} replayTitle={t_rep!r}",
            )
        finally:
            report["p7bQuickBattleExit"] = stop_proc(p7b_proc, "mnm-native-p7b-qb")
            p7b_lf.close()

        # --------------------------------------------------------------
        # PART 7C: Direct `--replay <file.mnr>` & Positional `.mnr` Launch
        #          + Replay Observer Mode F1 Overlay
        # --------------------------------------------------------------
        if p7_saved_mnr and p7_saved_mnr.is_file():
            p7c_flag_log = out_dir / "mnm_native_p7c_direct_replay.log"
            audited_logs.append(p7c_flag_log)
            p7c_proc, p7c_lf = launch_mnm(["--replay", str(p7_saved_mnr)], p7c_flag_log, None)
            try:
                rwid, rrect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=20.0)
                t_direct = wait_for_title(display, rwid, "Replay", timeout_s=15.0)
                wait_for_battle_loaded(rrect, "p7c_direct_replay", timeout_s=20.0)
                time.sleep(0.5)
                p7_rep_base = record("p7_11_direct_replay_flag", "p7_11_direct_replay_flag", rrect)

                x11.key("F1")
                time.sleep(0.45)
                p7_rep_f1 = record("p7_12_direct_replay_f1_observer", "p7_12_direct_replay_f1_observer", rrect)
                rep_open_mae = image_mae(p7_rep_base, p7_rep_f1)
                x11.key("F1")
                time.sleep(0.45)
                p7_rep_closed = record("p7_12b_direct_replay_f1_closed", "p7_12b_direct_replay_f1_closed", rrect)
                rep_rt_mae = image_mae(p7_rep_base, p7_rep_closed)
                check(
                    "p7_direct_replay_flag_and_f1_observer",
                    "Replay" in t_direct and rep_open_mae > 3.0 and rep_rt_mae < 2.0,
                    f"title={t_direct!r} openMAE={rep_open_mae} roundtripMAE={rep_rt_mae}",
                )
            finally:
                report["p7cDirectReplayExit"] = stop_proc(p7c_proc, "mnm-native-p7c-direct-replay")
                p7c_lf.close()

            # Positional `.mnr` file shortcut (no `--replay` flag)
            p7c_pos_log = out_dir / "mnm_native_p7c_positional_mnr.log"
            audited_logs.append(p7c_pos_log)
            p7pos_proc, p7pos_lf = launch_mnm([str(p7_saved_mnr)], p7c_pos_log, None)
            try:
                pwid, prect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=20.0)
                t_pos = wait_for_title(display, pwid, "Replay", timeout_s=15.0)
                wait_for_battle_loaded(prect, "p7c_positional_mnr", timeout_s=20.0)
                time.sleep(0.5)
                p7_pos = record("p7_13_positional_mnr_launch", "p7_13_positional_mnr_launch", prect)
                check(
                    "p7_positional_mnr_launch",
                    "Replay" in t_pos and p7_pos.is_file(),
                    f"title={t_pos!r}",
                )
            finally:
                report["p7cPositionalMnrExit"] = stop_proc(p7pos_proc, "mnm-native-p7c-positional-mnr")
                p7pos_lf.close()
        else:
            check("p7_direct_replay_skipped_no_mnr", False, "Part 7B did not produce an .mnr replay")

    audit_logs(audited_logs)
    return 1 if report["errors"] else 0


# ---------------------------------------------------------------------------
# Outer launcher: spawns private dbus-run-session + kwin_wayland
# ---------------------------------------------------------------------------
def main() -> int:
    ap = argparse.ArgumentParser(description="Live mnm-native GUI walkthrough on real Apple M1 OpenGL")
    ap.add_argument("--mode", choices=("ui-audit", "live-walkthrough"), required=True)
    ap.add_argument("--part", choices=("all", "1", "2", "3", "4", "5", "6", "7"), default="all")
    ap.add_argument("--build-dir", required=True)
    ap.add_argument("--assets", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--sav-fixture", default="")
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
            "--part", args.part,
            "--build-dir", str(Path(args.build_dir).resolve()),
            "--assets", str(Path(args.assets).resolve()),
            "--out", str(out_dir),
        ]
        if args.sav_fixture:
            inner_cmd += ["--sav-fixture", str(Path(args.sav_fixture).resolve())]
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
                timeout=600,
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
