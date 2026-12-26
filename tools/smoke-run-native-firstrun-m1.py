#!/usr/bin/env python3
"""Real Apple M1 OpenGL First-Run ./run-native.sh Smoke & Clean-User Onboarding Verification.

Launches the actual player-facing ./run-native.sh entrypoint (Wine-free, zero game-nocd,
zero wine on PATH) inside a private KWin + Xwayland + D-Bus session per AGENTS.local.md:
- Verifies glxinfo -B reports direct rendering: Yes, Accelerated: yes, Apple M1
- Verifies XTest pointer tracking via XTestFakeMotionEvent + XQueryPointer
- Verifies ./run-native.sh --doctor --json (Wine-free, working/game-clean, unified working/pure-native-saves)
- Launch 1 (fresh player): ./run-native.sh --campaign-saves <dir> [--music-dir <catalog>] --no-battle-audio
  * Skips intro FMVs -> Main Menu renders on Apple M1 OpenGL
  * Opens Preferences -> updates Game Speed, Scaling, Difficulty, SP1 Balance, FPS HUD -> clicks OK
  * Verifies preferences.json written cleanly to disk
  * Starts New Game -> Realm Viewer -> Celtic Region 1 -> live 3D Apple M1 OpenGL battle
  * Rotates camera + executes F5 QuickSave -> verifies checkpoint file -> F8 QuickLoad -> live render
  * Clean SIGTERM exit with return code 0
- Launch 2 (persisted settings + CLI override):
  * Enables fullscreen: true in preferences.json and launches ./run-native.sh -- --scaling integer
  * Verifies persisted fullscreen activates (_NET_WM_STATE_FULLSCREEN or full virtual output rect)
  * Verifies clean SIGTERM exit with return code 0
- Audits logs for fatal/assert/segfault/GL errors.
"""

from __future__ import annotations

import argparse
import json
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

# Reuse the proven AGENTS.local.md X11/GL/window helpers from walkthrough-mnm-native-gui.py
SCRIPT_DIR = Path(__file__).resolve().parent
sys.path.insert(0, str(SCRIPT_DIR))
import importlib.util

_walk_spec = importlib.util.spec_from_file_location(
    "walkthrough_gui", SCRIPT_DIR / "walkthrough-mnm-native-gui.py"
)
_walk = importlib.util.module_from_spec(_walk_spec)
_walk_spec.loader.exec_module(_walk)

X11Controller = _walk.X11Controller
verify_glx = _walk.verify_glx
capture_root_png = _walk.capture_root_png
image_mae = _walk.image_mae
find_mnm_window_rect = _walk.find_mnm_window_rect
get_window_wm_state = _walk.get_window_wm_state
wait_for_title = _walk.wait_for_title


def make_wine_free_path(tmp_bin: Path) -> str:
    """Create a PATH string with no wine/wineserver/wineboot executables reachable."""
    tmp_bin.mkdir(parents=True, exist_ok=True)
    # Build a clean PATH shadowing wine* with nonexistent/non-executable check isn't enough if
    # shutil.which checks PATH dirs — instead filter/copy or exclude wine by symlinking needed
    # tools? Easier: keep standard PATH dirs only if they don't contain wine, or for dirs that
    # contain wine (like /usr/bin), symlink all non-wine entries into tmp_bin.
    orig_dirs = [d for d in os.environ.get("PATH", "/usr/bin:/bin").split(":") if d]
    clean_dirs: list[str] = []
    wine_names = {"wine", "wine64", "wineserver", "wineboot", "winecfg"}
    for idx, d in enumerate(orig_dirs):
        p = Path(d)
        if not p.is_dir():
            continue
        if any((p / w).exists() for w in wine_names):
            mirror = tmp_bin / f"d{idx}"
            mirror.mkdir(parents=True, exist_ok=True)
            for entry in p.iterdir():
                if entry.name in wine_names:
                    continue
                dest = mirror / entry.name
                if not dest.exists() and not dest.is_symlink():
                    try:
                        dest.symlink_to(entry)
                    except OSError:
                        pass
            clean_dirs.append(str(mirror))
        else:
            clean_dirs.append(d)
    return ":".join(clean_dirs)


def menu_pt(rect: tuple[int, int, int, int], x800: float, y600: float, status_h: int = 26) -> tuple[int, int]:
    x0, y0, x1, y1 = rect
    w = x1 - x0
    h = max(1, (y1 - y0) - status_h)
    scale = min(w / 800.0, h / 600.0)
    cw = 800.0 * scale
    ch = 600.0 * scale
    ox = x0 + (w - cw) * 0.5
    oy = y0 + (h - ch) * 0.5
    return int(round(ox + x800 * scale)), int(round(oy + y600 * scale))


def win_pt(rect: tuple[int, int, int, int], rx: float, ry: float) -> tuple[int, int]:
    x0, y0, x1, y1 = rect
    return int(round(x0 + (x1 - x0) * rx)), int(round(y0 + (y1 - y0) * ry))


def stop_proc_graceful(proc: subprocess.Popen[str], label: str) -> dict[str, Any]:
    if proc.poll() is None:
        proc.terminate()
        try:
            proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            proc.kill()
            proc.wait(timeout=5)
    return {"label": label, "returncode": proc.returncode}


def run_inside_kwin(args: argparse.Namespace) -> int:
    repo = Path(args.repo).resolve()
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    shots_dir = out_dir / "screenshots"
    shots_dir.mkdir(parents=True, exist_ok=True)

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

    subprocess.run(
        ["dbus-update-activation-environment", "WAYLAND_DISPLAY", "DISPLAY"],
        check=False, capture_output=True,
    )

    report: dict[str, Any] = {"repo": str(repo), "checks": [], "steps": [], "errors": []}

    def check(name: str, ok: bool, detail: str) -> None:
        report["checks"].append({"name": name, "ok": bool(ok), "detail": detail})
        tag = "PASS" if ok else "FAIL"
        print(f"[CHECK] {tag:4s} {name}: {detail}", flush=True)
        if not ok:
            report["errors"].append(f"{name}: {detail}")

    def record(name: str, rect: tuple[int, int, int, int]) -> Path:
        p = shots_dir / f"{name}.png"
        meta = capture_root_png(display, p, crop=rect)
        meta["step"] = name
        report["steps"].append(meta)
        print(f"[SHOT] {name}: meanRGB={meta['meanRgb']} stdRGB={meta['stddevRgb']} size={meta['size']}", flush=True)
        return p

    try:
        # 1. Verify Apple M1 OpenGL
        gl_info = verify_glx(display)
        report["gl"] = gl_info
        check(
            "apple_m1_glx_verified",
            gl_info["direct"] and gl_info["accelerated"] and "Apple M1" in gl_info["renderer"],
            str(gl_info),
        )

        # 2. Verify XTest pointer tracking
        x11 = X11Controller(display)
        try:
            px, py = x11.move(321, 234)
            check("xtest_pointer_verified", (px, py) == (321, 234), f"requested=(321,234) actual=({px},{py})")

            # Build Wine-free environment for ./run-native.sh (also test with storage policy set!)
            wine_free_bin = out_dir / "wine_free_path"
            launch_env = os.environ.copy()
            launch_env["PATH"] = make_wine_free_path(wine_free_bin)
            launch_env.pop("MNM_WORKING_STORAGE_POLICY", None)
            local_policy = repo / "working/storage-policy-local.json"
            if not local_policy.exists():
                local_policy.write_text('{"schema": 1}\n', encoding="utf-8")
            check(
                "wine_absent_from_path",
                shutil.which("wine", path=launch_env["PATH"]) is None,
                "shutil.which('wine') is None",
            )

            # 3. Verify ./run-native.sh --doctor --json (Wine-free)
            doc_res = subprocess.run(
                [str(repo / "run-native.sh"), "--doctor", "--json"],
                env=launch_env, capture_output=True, text=True, timeout=20,
            )
            doc = json.loads(doc_res.stdout) if doc_res.returncode == 0 else {}
            report["doctor"] = doc
            check(
                "run_native_doctor_ready_wine_free",
                doc_res.returncode == 0
                and doc.get("default_mode") == "pure-native"
                and doc.get("wine_required") is False
                and doc.get("pure_native_ready") is True
                and doc.get("assets_root", "").endswith("/working/game-clean")
                and doc.get("campaign_saves", {}).get("path", "").endswith("/working/pure-native-saves"),
                f"rc={doc_res.returncode} mode={doc.get('default_mode')} wine={doc.get('wine_required')} "
                f"assets={doc.get('assets_root')} saves={doc.get('campaign_saves')}",
            )

            # 4. Launch 1: Fresh first-run via ./run-native.sh
            saves_dir = out_dir / "fresh_saves"
            if saves_dir.exists():
                shutil.rmtree(saves_dir)
            saves_dir.mkdir(parents=True)

            cmd1 = [str(repo / "run-native.sh"), "--campaign-saves", str(saves_dir), "--no-battle-audio"]
            if args.music_dir:
                cmd1 += ["--music-dir", str(Path(args.music_dir).resolve())]

            log1_path = out_dir / "launch1.log"
            log1_f = open(log1_path, "w", encoding="utf-8")
            proc1 = subprocess.Popen(cmd1, env=launch_env, stdout=log1_f, stderr=subprocess.STDOUT, text=True)
            try:
                wid, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=45.0)
                print(f"[WIN] Launch 1 window {wid} rect={rect}", flush=True)
                time.sleep(0.8)
                x11.key("space")
                time.sleep(0.45)
                x11.key("space")
                time.sleep(0.6)
                t_main = wait_for_title(display, wid, "Pure Native Campaign", timeout_s=12.0)
                p_main = record("01_main_menu", rect)
                main_std = report["steps"][-1]["stddevRgb"]
                check(
                    "launch1_main_menu_rendered",
                    "Pure Native Campaign" in t_main and sum(main_std) / 3.0 > 15.0,
                    f"title={t_main!r} stdRGB={main_std}",
                )

                # Open Preferences -> modify Game Speed, Scaling=Smooth, Difficulty=Adept, SP1, FPS HUD -> OK
                x11.click(*menu_pt(rect, 400, 480))
                wait_for_title(display, wid, "Preferences", timeout_s=8.0)
                time.sleep(0.45)
                x11.click(*menu_pt(rect, 540, 162))  # Game Speed = Fast
                time.sleep(0.15)
                x11.click(*menu_pt(rect, 154, 478))  # Scaling = Smooth
                time.sleep(0.15)
                x11.key("Down")
                time.sleep(0.1)
                x11.key("Return")
                time.sleep(0.15)
                x11.click(*menu_pt(rect, 329, 478))  # Difficulty = Adept
                time.sleep(0.15)
                x11.key("Down")
                time.sleep(0.1)
                x11.key("Down")
                time.sleep(0.1)
                x11.key("Return")
                time.sleep(0.15)
                x11.click(*menu_pt(rect, 530, 478))  # SP1 Balance
                time.sleep(0.15)
                x11.click(*menu_pt(rect, 304, 519))  # FPS HUD
                time.sleep(0.25)
                record("02_preferences_modified", rect)
                x11.click(*menu_pt(rect, 160, 550))  # OK
                wait_for_title(display, wid, "Pure Native Campaign", timeout_s=8.0)
                time.sleep(0.4)

                prefs_path = saves_dir / "preferences.json"
                prefs = json.loads(prefs_path.read_text(encoding="utf-8")) if prefs_path.is_file() else {}
                check(
                    "launch1_preferences_persisted",
                    prefs.get("gameSpeed") == 0
                    and prefs.get("scaling") == 1
                    and prefs.get("difficulty") == 2
                    and prefs.get("sp1Balance") is True
                    and prefs.get("showPerformanceHud") is True,
                    f"prefs={prefs}",
                )

                # Start New Game -> Realm Viewer -> Celtic Region 1 -> Live Battle
                x11.click(*menu_pt(rect, 400, 330))
                time.sleep(0.8)
                x11.key("space")  # Skip Celtic.avi
                wait_for_title(display, wid, "Realm Viewer", timeout_s=12.0)
                time.sleep(0.5)
                x11.key("Escape")  # Dismiss realm tutorial card
                time.sleep(0.5)
                p_realm = record("03_realm_viewer", rect)
                check(
                    "launch1_realm_viewer_rendered",
                    image_mae(p_main, p_realm) > 10.0,
                    f"diffFromMainMAE={image_mae(p_main, p_realm)}",
                )

                # Enter Celtic Region 1 (The Forest of Pain) -> Enter Battle
                x11.click(*win_pt(rect, 0.635, 0.925))
                wait_for_title(display, wid, "Forest of Pain", timeout_s=10.0)
                time.sleep(0.5)
                record("04_region_entry", rect)
                x11.click(*menu_pt(rect, 187, 535))
                t_battle = wait_for_title(display, wid, "Forest of Pain (", timeout_s=15.0)
                _, rect = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=10.0)

                def wait_for_viewport_loaded(label: str, timeout_s: float = 20.0) -> None:
                    bx0, by0, bx1, by1 = rect
                    bw, bh = bx1 - bx0, by1 - by0
                    vp_crop = (
                        bx0 + int(bw * 0.12),
                        by0 + int(bh * 0.14),
                        bx0 + int(bw * 0.88),
                        by0 + int(bh * 0.68),
                    )
                    probe = shots_dir / f"_vp_{label}.png"
                    end = time.monotonic() + timeout_s
                    while time.monotonic() < end:
                        m = capture_root_png(display, probe, crop=vp_crop)
                        if (sum(m["meanRgb"]) / 3.0) > 18.0 and (sum(m["stddevRgb"]) / 3.0) > 14.0:
                            break
                        time.sleep(0.35)
                    probe.unlink(missing_ok=True)

                wait_for_viewport_loaded("initial", timeout_s=20.0)
                # Dismiss opening mission dialogue (F12 skips chain) and let sim advance a moment
                x11.key("F12")
                time.sleep(0.6)
                p_battle = record("05_battle_live_gl", rect)
                # Rotate camera with 'q' (Q/E rotate!) to confirm live interactive Apple M1 OpenGL rendering
                x11.key("q")
                time.sleep(0.6)
                p_rot = record("06_battle_after_rotate", rect)
                rot_mae = image_mae(p_battle, p_rot)
                check(
                    "launch1_live_battle_apple_m1_gl",
                    "Forest of Pain" in t_battle and rot_mae > 2.0,
                    f"title={t_battle!r} rotMAE={rot_mae}",
                )

                # Battle Quick-Save (F5) -> verify checkpoint (.mis or .mnm) -> Quick-Load (F8)
                x11.key("F5")
                time.sleep(0.9)
                ckpt_dir = saves_dir / "checkpoints"
                ckpts = (
                    sorted([*ckpt_dir.glob("*.mis"), *ckpt_dir.glob("*.mnm")])
                    if ckpt_dir.is_dir() else []
                )
                x11.key("F8")
                time.sleep(0.8)
                wait_for_viewport_loaded("after_f8", timeout_s=15.0)
                time.sleep(0.5)
                p_reload = record("07_battle_after_f8_reload", rect)
                reload_mean = report["steps"][-1]["meanRgb"]
                reload_std = report["steps"][-1]["stddevRgb"]
                check(
                    "launch1_battle_quicksave_quickload",
                    len(ckpts) >= 1 and (sum(reload_mean) / 3.0) > 18.0 and (sum(reload_std) / 3.0) > 15.0,
                    f"checkpoints={[c.name for c in ckpts]} meanRGB={reload_mean} stdRGB={reload_std}",
                )
            finally:
                exit1 = stop_proc_graceful(proc1, "run-native-launch1")
                log1_f.close()
                report["launch1Exit"] = exit1
                check("launch1_clean_exit", exit1["returncode"] == 0, str(exit1))

            # 5. Launch 2: Persisted fullscreen=true restores fullscreen + CLI --scaling integer overrides
            prefs = json.loads((saves_dir / "preferences.json").read_text(encoding="utf-8"))
            prefs["fullscreen"] = True
            (saves_dir / "preferences.json").write_text(json.dumps(prefs, indent=2) + "\n", encoding="utf-8")

            cmd2 = [
                str(repo / "run-native.sh"),
                "--campaign-saves", str(saves_dir),
                "--no-battle-audio",
                "--", "--scaling", "integer",
            ]
            log2_path = out_dir / "launch2.log"
            log2_f = open(log2_path, "w", encoding="utf-8")
            proc2 = subprocess.Popen(cmd2, env=launch_env, stdout=log2_f, stderr=subprocess.STDOUT, text=True)
            try:
                wid2, rect2 = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=30.0)
                time.sleep(0.8)
                x11.key("space")
                time.sleep(0.45)
                x11.key("space")
                time.sleep(0.5)
                wait_for_title(display, wid2, "Pure Native Campaign", timeout_s=10.0)
                wid2, rect2 = find_mnm_window_rect(display, "Magic & Mayhem", timeout_s=8.0)
                wm_state2 = get_window_wm_state(display, wid2)
                w2 = rect2[2] - rect2[0]
                h2 = rect2[3] - rect2[1]
                record("08_launch2_persisted_fullscreen", rect2)
                is_fs = ("_NET_WM_STATE_FULLSCREEN" in wm_state2) or (w2 >= 1400 and h2 >= 980)
                check(
                    "launch2_persisted_fullscreen_restored",
                    is_fs,
                    f"rect={rect2} size={w2}x{h2} wm_state={wm_state2!r}",
                )
            finally:
                exit2 = stop_proc_graceful(proc2, "run-native-launch2")
                log2_f.close()
                report["launch2Exit"] = exit2
                check("launch2_clean_exit", exit2["returncode"] == 0, str(exit2))

            # Audit logs
            bad_lines: dict[str, list[str]] = {}
            for lp in (log1_path, log2_path, out_dir / "xwayland.log"):
                if not lp.is_file():
                    continue
                txt = lp.read_text(encoding="utf-8", errors="replace")
                hits = [
                    ln for ln in txt.splitlines()
                    if any(k in ln for k in (
                        "FATAL",
                        "ASSERT",
                        "Segmentation",
                        "Abort",
                        "GL_INVALID",
                        "Native launch refused",
                        "verification failed",
                        "unsupported MNMMIS01",
                    ))
                ]
                if hits:
                    bad_lines[lp.name] = hits[:20]
            report["logAuditBadLines"] = bad_lines
            check("logs_clean_no_fatal_or_gl_errors", not bad_lines, f"flagged={bad_lines}")
        finally:
            x11.close()
    except Exception as exc:
        report["errors"].append(f"Unhandled exception: {exc!r}")
        print(f"[ERROR] {exc!r}", file=sys.stderr, flush=True)
    finally:
        if xw_proc.poll() is None:
            xw_proc.terminate()
            try:
                xw_proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                xw_proc.kill()
        xw_log.close()
        (out_dir / "report.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")

    return 1 if report["errors"] else 0


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--repo", default=str(SCRIPT_DIR.parent))
    ap.add_argument("--out", required=True)
    ap.add_argument("--music-dir", default="")
    ap.add_argument("--inside-kwin", action="store_true", help=argparse.SUPPRESS)
    args = ap.parse_args()

    if args.inside_kwin:
        return run_inside_kwin(args)

    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    sess_dir = Path(tempfile.mkdtemp(prefix="mnm-fr-", dir="/tmp"))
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

        driver_sh = sess_dir / "driver.sh"
        inner_cmd = [
            sys.executable, "-B", str(Path(__file__).resolve()),
            "--inside-kwin",
            "--repo", str(Path(args.repo).resolve()),
            "--out", str(out_dir),
        ]
        if args.music_dir:
            inner_cmd += ["--music-dir", str(Path(args.music_dir).resolve())]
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
                    "--socket", "mnm-fr-wl",
                    "--exit-with-session", str(driver_sh),
                ],
                env=env,
                stdout=kwin_log,
                stderr=subprocess.STDOUT,
                timeout=300,
            )
        finally:
            kwin_log.close()

        rep_path = out_dir / "report.json"
        if rep_path.exists():
            rep = json.loads(rep_path.read_text(encoding="utf-8"))
            print(f"[DONE] kwin_rc={res.returncode} checks={len(rep.get('checks', []))} errors={len(rep.get('errors', []))}", flush=True)
            for err in rep.get("errors", []):
                print(f"  ERROR: {err}", file=sys.stderr)
            return 1 if rep.get("errors") else res.returncode
        return res.returncode
    finally:
        shutil.rmtree(sess_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
