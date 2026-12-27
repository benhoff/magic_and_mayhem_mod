#!/usr/bin/env python3
"""Every-Tick Streaming Visual Parity Trial: Live Wine Chaos.exe vs Apple M1 OpenGL.

Streams raw Xvfb -fbdir mmap framebuffers (zero ImageMagick subprocesses, zero
Wine PNG writes) over a binary pipe straight into `native-visual-parity-capture
--stream-diff`, computing world-only MAE / RMSE / SSIM / RGB bias / step-flicker
in C++ on every tick, hot-reanchoring Native from live retail Wine `.sav`
checkpoints periodically, and saving triptych PNGs only for periodic samples and
flagged outliers.

Usage:
  python3 -B tools/verify-pe32-stream-visual-4000.py \
      --realm Medieval --region 12 --ticks 4000 \
      --reanchor-every 500 --out working/stream-visual-4000/medieval12
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import queue
import re
import shlex
import shutil
import signal
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
REPO = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pe32_oracle_v4 as oracle_v4  # noqa: E402

HEADER_STRUCT = struct.Struct("<8s2I19i4I")
assert HEADER_STRUCT.size == 108


def resolve_sav_anchor(realm: str, region_id: int) -> tuple[Path, dict[str, Any]]:
    main_repo = oracle_v4.find_main_repo()
    rk = f"{realm}_R{region_id}"
    for base in (main_repo / "working/milestone-sav", main_repo / "working/triple-check-37/sav-corpus"):
        rdir = base / rk
        sav = rdir / "saves" / "ms_0.sav"
        if sav.is_file():
            mpath = rdir / "manifest.json"
            manifest = json.loads(mpath.read_text(encoding="utf-8")) if mpath.is_file() else {}
            return sav.resolve(), manifest
    raise FileNotFoundError(f"Missing .sav anchor for {rk}")


def resolve_binary(explicit: Path | None, candidates: list[Path], label: str) -> Path:
    if explicit is not None:
        if explicit.is_file():
            return explicit.resolve()
        raise FileNotFoundError(f"Specified {label} not found: {explicit}")
    for p in candidates:
        if p.is_file():
            return p.resolve()
    raise FileNotFoundError(f"Could not locate {label}; checked: {[str(c) for c in candidates]}")


def inject_periodic_saves(
    tape_raw: str,
    base_tick: int,
    total_ticks: int,
    reanchor_every: int,
    max_cmds: int = 32000,
) -> tuple[str, list[tuple[int, int]]]:
    """Keep up to max_cmds bot commands and insert periodic `save <tick> <slot> 10` anchors."""
    save_specs: list[tuple[int, int]] = []
    if reanchor_every > 0:
        slot = 10
        t = base_tick + reanchor_every
        end_t = base_tick + total_ticks - 20
        while t <= end_t:
            save_specs.append((t, slot))
            slot += 1
            t += reanchor_every

    cmd_budget = max(0, max_cmds - len(save_specs))
    kept: list[str] = []
    for raw in tape_raw.splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("#"):
            kept.append(line)
            continue
        if len(kept) < cmd_budget:
            kept.append(line)

    for save_tick, slot in save_specs:
        kept.append(f"save {save_tick} {slot} 10")
    return "\n".join(kept) + "\n", save_specs


def build_kwin_driver_script(
    session_dir: Path,
    native_cmd: list[str],
    glx_report_path: Path,
    ready_flag_path: Path,
    native_log_path: Path,
) -> Path:
    """Create the private KWin/Xwayland session driver following AGENTS.local.md."""
    driver = session_dir / "display_driver.sh"
    cmd_quoted = " ".join(shlex.quote(a) for a in native_cmd)
    script = f"""#!/usr/bin/env bash
set -euo pipefail

READY_FILE={shlex.quote(str(session_dir / 'xwayland.display'))}
XWAYLAND_LOG={shlex.quote(str(session_dir / 'xwayland.log'))}
GLX_OUT={shlex.quote(str(glx_report_path))}
READY_FLAG={shlex.quote(str(ready_flag_path))}
NATIVE_LOG={shlex.quote(str(native_log_path))}

rm -f "$READY_FILE" "$READY_FLAG"
exec 3>"$READY_FILE"
Xwayland -displayfd 3 -fullscreen -geometry 1440x1000 -nolisten tcp >"$XWAYLAND_LOG" 2>&1 &
XW_PID=$!
exec 3>&-

cleanup() {{
  if kill -0 "$XW_PID" 2>/dev/null; then
    kill "$XW_PID" 2>/dev/null || true
    wait "$XW_PID" 2>/dev/null || true
  fi
}}
trap cleanup EXIT

DISP_NUM=""
for _ in $(seq 1 200); do
  if [ -s "$READY_FILE" ]; then
    DISP_NUM="$(tr -d '\\r\\n' < "$READY_FILE")"
    if [ -n "$DISP_NUM" ]; then
      break
    fi
  fi
  if ! kill -0 "$XW_PID" 2>/dev/null; then
    echo "Xwayland exited prematurely" >&2
    exit 1
  fi
  sleep 0.05
done

if [ -z "$DISP_NUM" ]; then
  echo "Timed out waiting for Xwayland displayfd" >&2
  exit 1
fi

export DISPLAY=":$DISP_NUM"
dbus-update-activation-environment WAYLAND_DISPLAY DISPLAY

glxinfo -B >"$GLX_OUT" 2>&1
if ! grep -q "direct rendering: Yes" "$GLX_OUT"; then
  echo "GLX check failed: missing 'direct rendering: Yes'" >&2
  cat "$GLX_OUT" >&2
  exit 1
fi
if ! grep -qi "Accelerated: yes" "$GLX_OUT"; then
  echo "GLX check failed: missing 'Accelerated: yes'" >&2
  cat "$GLX_OUT" >&2
  exit 1
fi
if ! grep -q "Apple M1" "$GLX_OUT"; then
  echo "GLX check failed: expected Apple M1 OpenGL renderer" >&2
  cat "$GLX_OUT" >&2
  exit 1
fi

echo "$DISPLAY" >"$READY_FLAG"

export QT_QPA_PLATFORM=xcb
export QT_XCB_GL_INTEGRATION=xcb_glx
export QT_QPA_PLATFORMTHEME=generic
unset LIBGL_ALWAYS_SOFTWARE || true

set +e
{cmd_quoted} >"$NATIVE_LOG" 2>&1
RC=$?
set -e
exit "$RC"
"""
    driver.write_text(script, encoding="utf-8")
    driver.chmod(driver.stat().st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    return driver


def percentile(sorted_vals: list[float], pct: float) -> float:
    if not sorted_vals:
        return 0.0
    idx = min(len(sorted_vals) - 1, max(0, int(round((pct / 100.0) * (len(sorted_vals) - 1)))))
    return sorted_vals[idx]


def summarize_metrics(
    out_dir: Path,
    *,
    realm: str,
    region_id: int,
    base_tick: int,
    requested_ticks: int,
    stride: int,
    reanchor_every: int,
    gl_renderer: str,
    wine_wall_s: float,
    total_wall_s: float,
    bot_victory: bool = False,
    bot_victory_ticks: int = 0,
    wine_max_tick: int = 0,
    wine_exit_reason: str = "",
    wine_outcome: bool = False,
) -> dict[str, Any]:
    metrics_path = out_dir / "metrics.jsonl"
    rows: list[dict[str, Any]] = []
    if metrics_path.is_file():
        for line in metrics_path.read_text(encoding="utf-8").splitlines():
            line = line.strip()
            if line:
                rows.append(json.loads(line))

    maes = sorted(float(r["mae"]) for r in rows)
    ssims = sorted(float(r["ssim"]) for r in rows)
    render_ms = sorted(float(r["renderMs"]) for r in rows)
    diff_ms = sorted(float(r["diffMs"]) for r in rows)

    reanchor_rows = [r for r in rows if r.get("reanchored")]
    speech_rows = [r for r in rows if r.get("speechActive")]
    outliers = [r for r in rows if r.get("outlier")]
    flickers = [r for r in rows if r.get("flicker")]
    non_speech_maes = sorted(float(r["mae"]) for r in rows if not r.get("speechActive"))

    # Group into 500-tick buckets from base_tick
    buckets: dict[int, list[dict[str, Any]]] = {}
    bucket_sz = reanchor_every if reanchor_every > 0 else 500
    for r in rows:
        b = max(0, (int(r["tick"]) - base_tick - 1) // bucket_sz)
        buckets.setdefault(b, []).append(r)

    segment_stats: list[dict[str, Any]] = []
    for b in sorted(buckets):
        brows = buckets[b]
        bmaes = sorted(float(x["mae"]) for x in brows)
        bssims = sorted(float(x["ssim"]) for x in brows)
        segment_stats.append({
            "segment": b,
            "tickStart": int(brows[0]["tick"]),
            "tickEnd": int(brows[-1]["tick"]),
            "frames": len(brows),
            "reanchored": any(x.get("reanchored") for x in brows),
            "firstMae": round(float(brows[0]["mae"]), 3),
            "meanMae": round(sum(bmaes) / len(bmaes), 3),
            "medianMae": round(percentile(bmaes, 50.0), 3),
            "p95Mae": round(percentile(bmaes, 95.0), 3),
            "maxMae": round(bmaes[-1], 3),
            "minSsim": round(bssims[0], 4),
            "outliers": sum(1 for x in brows if x.get("outlier")),
            "flickers": sum(1 for x in brows if x.get("flicker")),
        })

    # Compute total output directory disk usage
    total_bytes = 0
    for root, _, files in os.walk(out_dir):
        for fn in files:
            try:
                total_bytes += (Path(root) / fn).stat().st_size
            except OSError:
                pass

    max_row = max(rows, key=lambda r: float(r["mae"])) if rows else None
    summary = {
        "region": f"{realm}_R{region_id}",
        "baseTick": base_tick,
        "requestedTicks": requested_ticks,
        "stride": stride,
        "reanchorEvery": reanchor_every,
        "glRenderer": gl_renderer,
        "botVictory": bot_victory,
        "botVictoryTicks": bot_victory_ticks,
        "wineMaxTick": wine_max_tick,
        "wineExitReason": wine_exit_reason,
        "wineOutcome": wine_outcome,
        "framesCompared": len(rows),
        "reanchorCount": len(reanchor_rows),
        "speechFrames": len(speech_rows),
        "outlierCount": len(outliers),
        "outlierPct": round(100.0 * len(outliers) / max(1, len(rows)), 2),
        "flickerCount": len(flickers),
        "meanMaeRgb": round(sum(maes) / max(1, len(maes)), 3),
        "medianMaeRgb": round(percentile(maes, 50.0), 3),
        "p95MaeRgb": round(percentile(maes, 95.0), 3),
        "nonSpeechMeanMaeRgb": round(sum(non_speech_maes) / max(1, len(non_speech_maes)), 3),
        "nonSpeechMedianMaeRgb": round(percentile(non_speech_maes, 50.0), 3),
        "nonSpeechP95MaeRgb": round(percentile(non_speech_maes, 95.0), 3),
        "maxMaeRgb": round(maes[-1], 3) if maes else 0.0,
        "maxMaeTick": int(max_row["tick"]) if max_row else 0,
        "meanSsim": round(sum(ssims) / max(1, len(ssims)), 4),
        "minSsim": round(ssims[0], 4) if ssims else 1.0,
        "medianRenderMs": round(percentile(render_ms, 50.0), 2),
        "p95RenderMs": round(percentile(render_ms, 95.0), 2),
        "medianDiffMs": round(percentile(diff_ms, 50.0), 2),
        "p95DiffMs": round(percentile(diff_ms, 95.0), 2),
        "wineWallSeconds": round(wine_wall_s, 2),
        "totalWallSeconds": round(total_wall_s, 2),
        "effectiveTicksPerSec": round(len(rows) * stride / max(0.001, wine_wall_s), 2),
        "outputDiskMb": round(total_bytes / (1024.0 * 1024.0), 2),
        "segments": segment_stats,
    }
    (out_dir / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")

    md = [
        f"# Streaming Every-Tick Visual Parity Report — {summary['region']}",
        "",
        f"- **OpenGL Renderer:** `{gl_renderer}`",
        f"- **Victory / Stop Status:** botVictory={bot_victory} (botTicks={bot_victory_ticks}), wineMaxTick={wine_max_tick}, wineExitReason=`{wine_exit_reason}`, wineOutcome={wine_outcome}",
        f"- **Frames Compared:** {summary['framesCompared']} (requested {requested_ticks} ticks, stride={stride}, re-anchor every {reanchor_every} ticks, {summary['reanchorCount']} re-anchors executed)",
        f"- **Wall Time:** {summary['totalWallSeconds']}s total ({summary['wineWallSeconds']}s Wine stream, **{summary['effectiveTicksPerSec']} ticks/s**)",
        f"- **Native Per-Frame Latency:** render median={summary['medianRenderMs']}ms (p95={summary['p95RenderMs']}ms), C++ diff median={summary['medianDiffMs']}ms (p95={summary['p95DiffMs']}ms)",
        f"- **Visual Fidelity (World-Only, HUD-Masked):** mean MAE={summary['meanMaeRgb']}, median={summary['medianMaeRgb']}, p95={summary['p95MaeRgb']}, max={summary['maxMaeRgb']} (@t{summary['maxMaeTick']}); non-speech mean={summary['nonSpeechMeanMaeRgb']}, median={summary['nonSpeechMedianMaeRgb']}, p95={summary['nonSpeechP95MaeRgb']}; mean SSIM={summary['meanSsim']}, min SSIM={summary['minSsim']}",
        f"- **Outliers / Speech / Flickers:** {summary['outlierCount']}/{summary['framesCompared']} world outliers ({summary['outlierPct']}%), {summary['speechFrames']} transient speech-card frames, {summary['flickerCount']} flicker spikes",
        f"- **Output Disk Usage:** {summary['outputDiskMb']} MB",
        "",
        "| Segment | Ticks | Frames | Re-anchored | First MAE | Mean MAE | Median MAE | p95 MAE | Max MAE | Min SSIM | Outliers | Flickers |",
        "| ---: | --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for s in segment_stats:
        md.append(
            f"| {s['segment']} | {s['tickStart']}..{s['tickEnd']} | {s['frames']} | "
            f"{'yes' if s['reanchored'] else 'no'} | {s['firstMae']} | {s['meanMae']} | "
            f"{s['medianMae']} | {s['p95Mae']} | {s['maxMae']} | {s['minSsim']} | "
            f"{s['outliers']} | {s['flickers']} |"
        )
    (out_dir / "report.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    return summary


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--realm", default="Medieval")
    ap.add_argument("--region", type=int, default=12)
    ap.add_argument("--ticks", type=int, default=4000, help="Ticks to run (0 = run bot all the way to victory)")
    ap.add_argument("--to-victory", action="store_true", help="Run bot and Wine stream all the way to mission victory")
    ap.add_argument("--stride", type=int, default=1)
    ap.add_argument("--reanchor-every", type=int, default=500)
    ap.add_argument("--sample-every", type=int, default=500)
    ap.add_argument("--max-outlier-triptychs", type=int, default=30)
    ap.add_argument("--seed", type=int, default=18)
    ap.add_argument("--timeout-s", type=int, default=0, help="Wine timeout in seconds (0 = auto-scale by ticks, up to 14400s)")
    ap.add_argument("--clean-reanchor-savs", action="store_true", help="Delete disposable reanchor_savs/ after writing report")
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--bot-bin", type=Path, default=None)
    ap.add_argument("--visual-bin", type=Path, default=None)
    ap.add_argument("--software-gl", action="store_true")
    args = ap.parse_args(argv)

    t_total0 = time.monotonic()
    main_repo = oracle_v4.find_main_repo()
    install_dir = oracle_v4.resolve_media_dir(None, "game-clean")
    sav_path, manifest = resolve_sav_anchor(args.realm, args.region)
    difficulty = int(manifest.get("difficulty", 1))
    rk = f"{args.realm}_R{args.region}"

    bot_bin = resolve_binary(
        args.bot_bin,
        [
            REPO / "working/build/native-encounter/native-campaign-37region-completion-test",
            main_repo / "working/build/native-encounter/native-campaign-37region-completion-test",
        ],
        "native-campaign-37region-completion-test",
    )
    visual_bin = resolve_binary(
        args.visual_bin,
        [
            REPO / "working/build/qt-shell/native-visual-parity-capture",
            main_repo / "working/build/qt-shell/native-visual-parity-capture",
        ],
        "native-visual-parity-capture",
    )

    out_dir = args.out.resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    reanchor_dir = out_dir / "reanchor_savs"
    reanchor_dir.mkdir(parents=True, exist_ok=True)

    # 1. Generate realistic bot command tape from the frozen .sav anchor
    to_victory = args.to_victory or (args.ticks <= 0)
    tape_raw_path = out_dir / "tape_raw.txt"
    bot_cmd = [
        str(bot_bin),
        str(install_dir),
        "--realm", args.realm,
        "--region", str(args.region),
        "--difficulty", str(difficulty),
        "--load-sav", str(sav_path),
        "--reseed", str(args.seed),
        "--strict-pe32",
    ]
    if not to_victory:
        bot_cmd.extend(["--max-ticks", str(args.ticks)])
    bot_cmd.extend(["--dump-oracle-script", str(tape_raw_path), "--quiet"])
    mode_label = "to-victory" if to_victory else f"{args.ticks}-tick"
    print(f"[bot] Generating {mode_label} tape for {rk} from {sav_path.name}...", flush=True)
    bot_res = subprocess.run(bot_cmd, capture_output=True, text=True)
    if bot_res.returncode != 0 or not tape_raw_path.is_file():
        raise RuntimeError(
            f"Bot tape generation failed (rc={bot_res.returncode}):\n"
            f"STDOUT:\n{bot_res.stdout}\nSTDERR:\n{bot_res.stderr}"
        )
    m_base = re.search(r"baseTick=(\d+)", bot_res.stdout)
    base_tick = int(m_base.group(1)) if m_base else 25
    bot_victory = "[VICTORY]" in bot_res.stdout
    m_bticks = re.search(r"ticks=\s*(\d+)", bot_res.stdout)
    bot_ticks = int(m_bticks.group(1)) if m_bticks else (args.ticks if args.ticks > 0 else 18000)
    run_ticks = (bot_ticks + 60) if to_victory else args.ticks
    effective_timeout_s = (
        args.timeout_s
        if args.timeout_s > 0
        else max(1200, min(14400, int(run_ticks / 1.5) + 600))
    )
    tape_raw_text = tape_raw_path.read_text(encoding="ascii")
    tape_wine_text, save_specs = inject_periodic_saves(
        tape_raw_text, base_tick, run_ticks, args.reanchor_every
    )
    (out_dir / "tape_wine.txt").write_text(tape_wine_text, encoding="ascii")
    cmd_lines = sum(1 for l in tape_wine_text.splitlines() if l.strip() and not l.strip().startswith("#"))
    print(
        f"[bot] Ready: baseTick={base_tick}, botVictory={bot_victory}, botTicks={bot_ticks}, "
        f"runTicks={run_ticks}, timeout={effective_timeout_s}s, commands={cmd_lines}, "
        f"scheduled_reanchors={len(save_specs)}",
        flush=True,
    )

    # 2. Set up disposable session dir in /tmp (short path for UNIX sockets & FIFO)
    session_dir = Path(tempfile.mkdtemp(prefix="mnm-svp-", dir="/tmp"))
    fifo_path = session_dir / "frames.fifo"
    os.mkfifo(fifo_path)
    capture_dir = session_dir / "cap"
    capture_dir.mkdir(parents=True, exist_ok=True)
    glx_report_path = session_dir / "glxinfo.txt"
    ready_flag_path = session_dir / "display.ready"
    native_log_path = out_dir / "native_stream.log"

    native_cmd = [
        str(visual_bin),
        "--install", str(install_dir),
        "--realm", args.realm,
        "--region", str(args.region),
        "--difficulty", str(difficulty),
        "--seed", str(args.seed),
        "--sav", str(sav_path),
        "--sav-base-tick", str(base_tick),
        "--strict-pe32",
        "--commands", str(tape_raw_path),
        "--stream-diff", str(fifo_path),
        "--sample-every", str(args.sample_every),
        "--max-outlier-triptychs", str(args.max_outlier_triptychs),
        "--stream-title", rk,
        "--out-dir", str(out_dir),
    ]

    kwin_proc: subprocess.Popen[str] | None = None
    gl_renderer = "software-xvfb"
    fifo_writer_err: list[BaseException] = []
    frame_queue: queue.Queue[bytes | None] = queue.Queue(maxsize=16)

    def fifo_writer_worker() -> None:
        try:
            with fifo_path.open("wb", buffering=0) as wf:
                while True:
                    payload = frame_queue.get()
                    if payload is None:
                        break
                    mv = memoryview(payload)
                    sent = 0
                    while sent < len(mv):
                        n = wf.write(mv[sent:])
                        if not n:
                            raise BrokenPipeError("FIFO write returned 0 bytes")
                        sent += n
        except BaseException as exc:
            fifo_writer_err.append(exc)

    writer_thread = threading.Thread(target=fifo_writer_worker, daemon=True)
    try:
        if args.software_gl:
            env = dict(os.environ)
            env.pop("WAYLAND_DISPLAY", None)
            env.pop("DBUS_SESSION_BUS_ADDRESS", None)
            env.update(
                QT_QPA_PLATFORM="xcb",
                QT_QPA_PLATFORMTHEME="generic",
                LIBGL_ALWAYS_SOFTWARE="1",
            )
            native_log_fh = native_log_path.open("w", encoding="utf-8")
            kwin_proc = subprocess.Popen(
                ["xvfb-run", "-a", "-s", "-screen 0 1440x1000x24", *native_cmd],
                env=env,
                stdout=native_log_fh,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )
            time.sleep(0.5)
        else:
            # Strict AGENTS.local.md private KWin + Xwayland Apple M1 OpenGL session
            runtime_dir = session_dir / "rt"
            config_dir = session_dir / "cfg"
            cache_dir = session_dir / "cache"
            data_dir = session_dir / "data"
            for d in (runtime_dir, config_dir, cache_dir, data_dir):
                d.mkdir(mode=0o700, parents=True, exist_ok=True)
            portal_dir = config_dir / "xdg-desktop-portal"
            portal_dir.mkdir(parents=True, exist_ok=True)
            (portal_dir / "portals.conf").write_text("[preferred]\ndefault=none\n", encoding="utf-8")

            driver_path = build_kwin_driver_script(
                session_dir, native_cmd, glx_report_path, ready_flag_path, native_log_path
            )
            kwin_env = dict(os.environ)
            for k in ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS"):
                kwin_env.pop(k, None)
            kwin_env["XDG_RUNTIME_DIR"] = str(runtime_dir)
            kwin_env["XDG_CONFIG_HOME"] = str(config_dir)
            kwin_env["XDG_CACHE_HOME"] = str(cache_dir)
            kwin_env["XDG_DATA_HOME"] = str(data_dir)
            sock_name = f"wayland-svp-{os.getpid()}"
            kwin_log_fh = (session_dir / "kwin.log").open("w", encoding="utf-8")
            kwin_proc = subprocess.Popen(
                [
                    "dbus-run-session",
                    "--",
                    "kwin_wayland",
                    "--virtual",
                    "--width", "1440",
                    "--height", "1000",
                    "--no-lockscreen",
                    "--no-global-shortcuts",
                    "--socket", sock_name,
                    "--exit-with-session", str(driver_path),
                ],
                env=kwin_env,
                stdout=kwin_log_fh,
                stderr=subprocess.STDOUT,
                start_new_session=True,
            )

            deadline = time.monotonic() + 25.0
            while time.monotonic() < deadline:
                if ready_flag_path.is_file():
                    break
                if kwin_proc.poll() is not None:
                    klog = (session_dir / "kwin.log").read_text(errors="replace")[-1500:]
                    raise RuntimeError(f"kwin_wayland exited prematurely (rc={kwin_proc.returncode}):\n{klog}")
                time.sleep(0.1)
            else:
                klog = (session_dir / "kwin.log").read_text(errors="replace")[-1500:]
                raise RuntimeError(f"Timed out waiting for Apple M1 OpenGL KWin session:\n{klog}")

            glx_txt = glx_report_path.read_text(errors="replace")
            (out_dir / "glxinfo.txt").write_text(glx_txt, encoding="utf-8")
            for line in glx_txt.splitlines():
                if "OpenGL renderer string:" in line:
                    gl_renderer = line.split(":", 1)[1].strip()
                    break
            print(
                f"[GL] Verified private Apple M1 OpenGL display={ready_flag_path.read_text().strip()} "
                f"renderer='{gl_renderer}'",
                flush=True,
            )

        writer_thread.start()

        streamed = 0
        t_wine0 = time.monotonic()
        last_log_wall = t_wine0

        def on_stream_frame(
            meta: dict[str, int],
            bgrx: bytes,
            fb_w: int,
            fb_h: int,
            reanchor_sav: Path | None,
        ) -> None:
            nonlocal streamed, last_log_wall
            if fifo_writer_err:
                raise RuntimeError(f"Native stream consumer failed: {fifo_writer_err[0]}")
            sav_bytes = str(reanchor_sav).encode("utf-8") if reanchor_sav is not None else b""
            hdr = HEADER_STRUCT.pack(
                b"MNMFRM01",
                int(meta.get("tag", streamed + 1)),
                int(meta.get("renderedTick", 0)),
                int(meta.get("viewLeft", 0)),
                int(meta.get("viewTop", 0)),
                int(meta.get("viewRight", fb_w)),
                int(meta.get("viewBottom", fb_h)),
                int(meta.get("view", 0)),
                int(meta.get("column", 0)),
                int(meta.get("row", 0)),
                int(meta.get("tileZ", 0)),
                int(meta.get("offX", 0)),
                int(meta.get("offY", 0)),
                int(meta.get("offZ", 0)),
                int(meta.get("viewW", fb_w)),
                int(meta.get("viewH", fb_h)),
                int(meta.get("cutLevel", 16)),
                int(meta.get("cutMode", 0)),
                int(meta.get("detailLevel", 0)),
                int(meta.get("speechActive", 0)),
                fb_w,
                fb_h,
                0,  # BGRX32
                int(meta.get("savedTick", 0)),
                len(sav_bytes),
                len(bgrx),
            )
            payload = hdr + sav_bytes + bgrx
            while True:
                if fifo_writer_err:
                    raise RuntimeError(f"Native stream consumer failed: {fifo_writer_err[0]}")
                try:
                    frame_queue.put(payload, timeout=0.5)
                    break
                except queue.Full:
                    if kwin_proc is not None and kwin_proc.poll() is not None:
                        raise RuntimeError(
                            f"Native/KWin session exited early (rc={kwin_proc.returncode})"
                        )
            streamed += 1
            now = time.monotonic()
            if streamed == 1 or reanchor_sav is not None or (now - last_log_wall) >= 15.0:
                rate = streamed / max(0.001, now - t_wine0)
                print(
                    f"[wine-stream] frames={streamed}/{run_ticks // max(1, args.stride)} "
                    f"tick={meta.get('renderedTick')} rate={rate:.2f} fps "
                    f"elapsed={now - t_wine0:.1f}s"
                    + (f" REANCHOR={reanchor_sav.name}" if reanchor_sav else ""),
                    flush=True,
                )
                last_log_wall = now

        capture_start = base_tick + 4
        print(
            f"[wine] Starting live {run_ticks}-tick stream (stride={args.stride}, "
            f"startTick={capture_start}, stopTick={capture_start + run_ticks})...",
            flush=True,
        )
        wine_res = oracle_v4.run_wine_pe32_headless(
            name=f"svp_{rk}",
            realm=args.realm,
            region_id=args.region,
            difficulty=difficulty,
            prng_seed=None,
            log_prng=False,
            command_script=tape_wine_text,
            auto_dismiss_dialogue=True,
            load_sav_path=sav_path,
            save_out_dir=reanchor_dir,
            capture_dir=capture_dir,
            capture_every_tick=args.stride,
            capture_start_tick=capture_start,
            on_stream_frame=on_stream_frame,
            decode_trace=False,
            stop_on_outcome=False,
            stop_tick=capture_start + run_ticks,
            timeout_s=effective_timeout_s,
        )
        wine_wall_s = time.monotonic() - t_wine0
        print(
            f"[wine] Finished: frames={wine_res.get('streamFrameCount')} "
            f"maxTick={wine_res.get('maxTick')} reason={wine_res.get('exitReason')} "
            f"outcome={wine_res.get('outcomeReached')} wall={wine_wall_s:.1f}s",
            flush=True,
        )

        # Signal EOF to Native consumer and wait cleanly
        frame_queue.put(None)
        writer_thread.join(timeout=60.0)
        if fifo_writer_err:
            raise RuntimeError(f"FIFO writer failed: {fifo_writer_err[0]}")

        if kwin_proc is not None:
            rc = kwin_proc.wait(timeout=120)
            if rc != 0:
                nlog = native_log_path.read_text(errors="replace")[-1500:] if native_log_path.is_file() else ""
                raise RuntimeError(f"Native/KWin session failed (rc={rc}):\n{nlog}")
            kwin_proc = None

        # Check KWin session log for crashes
        kwin_log_path = session_dir / "kwin.log"
        if kwin_log_path.is_file():
            klog = kwin_log_path.read_text(errors="replace")
            (out_dir / "kwin.log").write_text(klog, encoding="utf-8")

        if args.clean_reanchor_savs:
            shutil.rmtree(reanchor_dir, ignore_errors=True)

        summary = summarize_metrics(
            out_dir,
            realm=args.realm,
            region_id=args.region,
            base_tick=base_tick,
            requested_ticks=run_ticks,
            stride=args.stride,
            reanchor_every=args.reanchor_every,
            gl_renderer=gl_renderer,
            wine_wall_s=wine_wall_s,
            total_wall_s=time.monotonic() - t_total0,
            bot_victory=bot_victory,
            bot_victory_ticks=bot_ticks,
            wine_max_tick=int(wine_res.get("maxTick") or 0),
            wine_exit_reason=str(wine_res.get("exitReason") or ""),
            wine_outcome=bool(wine_res.get("outcomeReached")),
        )
        print(
            f"\nSTREAM SUMMARY ({summary['region']}): {summary['framesCompared']} frames, "
            f"reanchors={summary['reanchorCount']}, meanMAE={summary['meanMaeRgb']}, "
            f"medianMAE={summary['medianMaeRgb']}, p95MAE={summary['p95MaeRgb']}, "
            f"maxMAE={summary['maxMaeRgb']}@t{summary['maxMaeTick']}, "
            f"minSSIM={summary['minSsim']}, outliers={summary['outlierCount']} ({summary['outlierPct']}%), "
            f"flickers={summary['flickerCount']}, disk={summary['outputDiskMb']}MB, "
            f"wall={summary['totalWallSeconds']}s ({summary['effectiveTicksPerSec']} ticks/s)",
            flush=True,
        )
        print(f"Report: {out_dir / 'report.md'}", flush=True)
        return 0
    finally:
        try:
            frame_queue.put_nowait(None)
        except Exception:
            pass
        if kwin_proc is not None and kwin_proc.poll() is None:
            try:
                os.killpg(kwin_proc.pid, signal.SIGTERM)
                kwin_proc.wait(timeout=10)
            except Exception:
                try:
                    os.killpg(kwin_proc.pid, signal.SIGKILL)
                    kwin_proc.wait(timeout=3)
                except Exception:
                    pass
        shutil.rmtree(session_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
