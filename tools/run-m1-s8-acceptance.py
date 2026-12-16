#!/usr/bin/env python3
"""Run the full Stage S8 Apple M1 hardware OpenGL acceptance suite.

Launches a private KWin virtual output + Xwayland display + isolated D-Bus/XDG
session with desktop portals disabled (per AGENTS.local.md), verifies hardware
OpenGL acceleration, runs:
  1. tools/audit-s8-readiness.py --strict (with compiled ELF binary linkage checks)
  2. all-regions-scene-sweep-test (37/37 Celtic + Greek + Medieval regions)
  3. realm-battle-scene-test (multi-realm, weather/water, PrintFX/LUT/FXA, doors, interpolation)
  4. pure-native-battle-test (battle shell, cursors, audio mix, doors, 60/120Hz VSync/cap)
  5. pure-native-campaign-test (full campaign loop, Grimoire, FMV, Preferences, saves)
  6. tools/benchmark-native-engine-loop.py (4-arm uncapped + 20Hz + 60Hz paced arms)
  7. tools/original-manifest.sh verify
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any


def parse_glxinfo(text: str) -> dict[str, str]:
    info: dict[str, str] = {}
    for key, pat in (
        ("direct_rendering", r"direct rendering:\s*(.+)"),
        ("accelerated", r"Accelerated:\s*(.+)"),
        ("vendor", r"OpenGL vendor string:\s*(.+)"),
        ("renderer", r"OpenGL renderer string:\s*(.+)"),
        ("version", r"OpenGL version string:\s*(.+)"),
    ):
        m = re.search(pat, text)
        if m:
            info[key] = m.group(1).strip()
    return info


def resolve_manifest_root(repo_root: Path) -> Path:
    if (repo_root / "original").is_dir():
        return repo_root
    # Linked sparse worktrees omit original/; resolve the main checkout via git.
    proc = subprocess.run(
        ["git", "-C", str(repo_root), "worktree", "list", "--porcelain"],
        text=True,
        capture_output=True,
        check=False,
    )
    if proc.returncode == 0:
        for line in proc.stdout.splitlines():
            if line.startswith("worktree "):
                candidate = Path(line.split(" ", 1)[1].strip())
                if (candidate / "original").is_dir():
                    return candidate
    return repo_root


def run_step(name: str, cmd: list[str], env: dict[str, str], cwd: Path) -> dict[str, Any]:
    t0 = time.monotonic()
    proc = subprocess.run(cmd, env=env, cwd=str(cwd), text=True, capture_output=True, check=False)
    elapsed_ms = (time.monotonic() - t0) * 1000.0
    stdout_lines = [ln.strip() for ln in (proc.stdout or "").splitlines() if ln.strip()]
    stderr_lines = [ln.strip() for ln in (proc.stderr or "").splitlines() if ln.strip()]
    tail_lines = (stdout_lines[-8:] if stdout_lines else stderr_lines[-8:])
    return {
        "name": name,
        "command": cmd,
        "returncode": proc.returncode,
        "passed": proc.returncode == 0,
        "elapsed_ms": round(elapsed_ms, 1),
        "stdout": proc.stdout,
        "tail": tail_lines,
    }


def run_inside_session(args: argparse.Namespace) -> int:
    out_dir = Path(os.environ["M1_S8_OUT"])
    repo_root = Path(args.root).resolve()
    media = Path(args.media).resolve()
    scene_build = Path(args.scene_build).resolve()
    qt_build = Path(args.qt_build).resolve()

    # Start rootful Xwayland inside private KWin virtual output.
    r_fd, w_fd = os.pipe()
    xw = subprocess.Popen(
        [
            "Xwayland",
            "-displayfd",
            str(w_fd),
            "-fullscreen",
            "-geometry",
            "1440x1000",
            "-nolisten",
            "tcp",
        ],
        pass_fds=(w_fd,),
        stdout=subprocess.DEVNULL,
        stderr=open(out_dir / "xwayland.log", "w", encoding="utf-8"),
    )
    os.close(w_fd)
    try:
        screen_num = ""
        deadline = time.monotonic() + 30.0
        with os.fdopen(r_fd, "r", encoding="utf-8") as reader:
            while time.monotonic() < deadline:
                line = reader.readline()
                if line:
                    screen_num = line.strip()
                    break
        if not screen_num:
            raise RuntimeError("Xwayland did not publish display number within 30s")

        env = os.environ.copy()
        env["DISPLAY"] = f":{screen_num}"
        env["QT_QPA_PLATFORM"] = "xcb"
        env["QT_XCB_GL_INTEGRATION"] = "xcb_glx"
        env["QT_QPA_PLATFORMTHEME"] = "generic"
        env.pop("LIBGL_ALWAYS_SOFTWARE", None)

        act_vars = ["WAYLAND_DISPLAY", "DISPLAY"]
        if env.get("XAUTHORITY"):
            act_vars.append("XAUTHORITY")
        subprocess.run(
            ["dbus-update-activation-environment", *act_vars],
            env=env,
            check=False,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
        )

        glx_proc = subprocess.run(
            ["glxinfo", "-B"], env=env, text=True, capture_output=True, check=False
        )
        glx = parse_glxinfo(glx_proc.stdout)
        is_software = "llvmpipe" in glx.get("renderer", "").lower() or "softpipe" in glx.get("renderer", "").lower()
        glx_ok = (
            glx_proc.returncode == 0
            and glx.get("direct_rendering") == "Yes"
            and glx.get("accelerated") == "yes"
            and (args.allow_software_gl or not is_software)
        )

        binaries = [
            scene_build / "all-regions-scene-sweep-test",
            scene_build / "realm-battle-scene-test",
            scene_build / "native-engine-loop-benchmark",
            qt_build / "pure-native-battle-test",
            qt_build / "pure-native-campaign-test",
            qt_build / "mnm-native",
            qt_build / "mnm-qt-shell",
        ]
        for b in binaries:
            if not b.is_file():
                raise FileNotFoundError(f"Required compiled binary missing: {b}")

        s8_cmd = [
            sys.executable,
            "-B",
            str(repo_root / "tools/audit-s8-readiness.py"),
            "--root",
            str(repo_root),
            "--media",
            str(media),
            "--strict",
        ]
        for b in binaries:
            s8_cmd += ["--binary", str(b)]

        bench_uncapped_json = out_dir / "bench_uncapped.json"
        bench_20hz_json = out_dir / "bench_20hz.json"
        bench_60hz_json = out_dir / "bench_60hz.json"
        bench_decoupled_60_uncapped_json = out_dir / "bench_decoupled_60_uncapped.json"
        bench_decoupled_60_paced_json = out_dir / "bench_decoupled_60_paced.json"
        bench_decoupled_120_uncapped_json = out_dir / "bench_decoupled_120_uncapped.json"
        bench_visible_60_vsync1_json = out_dir / "bench_visible_60_vsync1.json"
        bench_visible_60_vsync0_json = out_dir / "bench_visible_60_vsync0.json"
        bench_visible_120_vsync0_json = out_dir / "bench_visible_120_vsync0.json"
        live_battle_report_json = out_dir / "mnm_native_live_battle_report.json"
        staged_bundle_dir = out_dir / "staged-mnm-native"
        staged_saves_dir = out_dir / "staged-saves"

        steps: list[dict[str, Any]] = []
        steps.append(run_step("s8_readiness_audit", s8_cmd, env, repo_root))
        steps.append(
            run_step(
                "mnm_native_cli_help",
                [str(qt_build / "mnm-native"), "--help"],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "all_regions_scene_sweep_37",
                [str(scene_build / "all-regions-scene-sweep-test"), str(media)],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "realm_battle_scene_test",
                [str(scene_build / "realm-battle-scene-test"), str(media)],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "pure_native_battle_test",
                [str(qt_build / "pure-native-battle-test"), str(media)],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "pure_native_campaign_test",
                [str(qt_build / "pure-native-campaign-test"), str(media)],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_uncapped_4arm",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    str(args.bench_ticks),
                    "--warmup",
                    "4",
                    "--pace-hz",
                    "0",
                    "--use-current-display",
                    "--json-out",
                    str(bench_uncapped_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_paced_20hz",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    "20",
                    "--warmup",
                    "2",
                    "--pace-hz",
                    "20",
                    "--arm",
                    "celtic_forest_full_vfx",
                    "--use-current-display",
                    "--json-out",
                    str(bench_20hz_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_paced_60hz",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    "30",
                    "--warmup",
                    "2",
                    "--pace-hz",
                    "60",
                    "--arm",
                    "celtic_forest_full_vfx",
                    "--use-current-display",
                    "--json-out",
                    str(bench_60hz_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_decoupled_20sim_60render_uncapped",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    "24",
                    "--warmup",
                    "3",
                    "--sim-hz",
                    "20",
                    "--render-hz",
                    "60",
                    "--pace-hz",
                    "0",
                    "--arm",
                    "celtic_forest_full_vfx",
                    "--use-current-display",
                    "--json-out",
                    str(bench_decoupled_60_uncapped_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_decoupled_20sim_60render_paced",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    "20",
                    "--warmup",
                    "2",
                    "--sim-hz",
                    "20",
                    "--render-hz",
                    "60",
                    "--pace-hz",
                    "60",
                    "--arm",
                    "celtic_forest_full_vfx",
                    "--use-current-display",
                    "--json-out",
                    str(bench_decoupled_60_paced_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_decoupled_20sim_120render_uncapped",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    "15",
                    "--warmup",
                    "2",
                    "--sim-hz",
                    "20",
                    "--render-hz",
                    "120",
                    "--pace-hz",
                    "0",
                    "--arm",
                    "celtic_forest_full_vfx",
                    "--use-current-display",
                    "--json-out",
                    str(bench_decoupled_120_uncapped_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_visible_swapchain_20sim_60render_vsync1",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    "20",
                    "--warmup",
                    "2",
                    "--sim-hz",
                    "20",
                    "--render-hz",
                    "60",
                    "--pace-hz",
                    "0",
                    "--visible-window",
                    "--swap-interval",
                    "1",
                    "--arm",
                    "celtic_forest_full_vfx",
                    "--use-current-display",
                    "--json-out",
                    str(bench_visible_60_vsync1_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_visible_swapchain_20sim_60render_vsync0",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    "20",
                    "--warmup",
                    "2",
                    "--sim-hz",
                    "20",
                    "--render-hz",
                    "60",
                    "--pace-hz",
                    "0",
                    "--visible-window",
                    "--swap-interval",
                    "0",
                    "--arm",
                    "celtic_forest_full_vfx",
                    "--use-current-display",
                    "--json-out",
                    str(bench_visible_60_vsync0_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "benchmark_visible_swapchain_20sim_120render_vsync0",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/benchmark-native-engine-loop.py"),
                    "--binary",
                    str(scene_build / "native-engine-loop-benchmark"),
                    "--install-root",
                    str(media),
                    "--ticks",
                    "15",
                    "--warmup",
                    "2",
                    "--sim-hz",
                    "20",
                    "--render-hz",
                    "120",
                    "--pace-hz",
                    "0",
                    "--visible-window",
                    "--swap-interval",
                    "0",
                    "--arm",
                    "celtic_forest_full_vfx",
                    "--use-current-display",
                    "--json-out",
                    str(bench_visible_120_vsync0_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "mnm_native_live_battle_report",
                [
                    str(qt_build / "mnm-native"),
                    "--native-battle",
                    "realm",
                    "--battle-realm",
                    "Celtic/Forest/CFsec01",
                    "--battle-assets",
                    str(media),
                    "--no-battle-audio",
                    "--native-battle-ticks",
                    "40",
                    "--native-battle-report",
                    str(live_battle_report_json),
                ],
                env,
                repo_root,
            )
        )
        steps.append(
            run_step(
                "package_mnm_native_bundle",
                [
                    sys.executable,
                    "-B",
                    str(repo_root / "tools/package-mnm-native.py"),
                    "--binary",
                    str(qt_build / "mnm-native"),
                    "--dest",
                    str(staged_bundle_dir),
                    "--allow-external-dest",
                    "--assets",
                    str(media),
                    "--saves",
                    str(staged_saves_dir),
                    "--json",
                ],
                env,
                repo_root,
            )
        )
        launcher_path = staged_bundle_dir / "play-mnm-native.sh"
        if launcher_path.is_file():
            steps.append(
                run_step(
                    "packaged_mnm_native_campaign_smoke",
                    [
                        str(launcher_path),
                        "--no-battle-audio",
                        "--smoke-test",
                    ],
                    env,
                    repo_root,
                )
            )
        else:
            steps.append(
                {
                    "name": "packaged_mnm_native_campaign_smoke",
                    "cmd": [str(launcher_path), "--no-battle-audio", "--smoke-test"],
                    "returncode": 127,
                    "passed": False,
                    "elapsed_ms": 0.0,
                    "tail": [f"Launcher missing because bundle staging failed: {launcher_path}"],
                    "stdout": "",
                }
            )
        manifest_root = resolve_manifest_root(repo_root)
        steps.append(
            run_step(
                "original_manifest_verify",
                [str(manifest_root / "tools/original-manifest.sh"), "verify"],
                env,
                manifest_root,
            )
        )

        benchmarks: dict[str, Any] = {}
        for key, path in (
            ("uncapped_4arm", bench_uncapped_json),
            ("paced_20hz", bench_20hz_json),
            ("paced_60hz", bench_60hz_json),
            ("decoupled_20sim_60render_uncapped", bench_decoupled_60_uncapped_json),
            ("decoupled_20sim_60render_paced", bench_decoupled_60_paced_json),
            ("decoupled_20sim_120render_uncapped", bench_decoupled_120_uncapped_json),
            ("visible_swapchain_20sim_60render_vsync1", bench_visible_60_vsync1_json),
            ("visible_swapchain_20sim_60render_vsync0", bench_visible_60_vsync0_json),
            ("visible_swapchain_20sim_120render_vsync0", bench_visible_120_vsync0_json),
        ):
            if path.is_file():
                benchmarks[key] = json.loads(path.read_text(encoding="utf-8"))

        live_battle_report: dict[str, Any] | None = None
        if live_battle_report_json.is_file():
            live_battle_report = json.loads(live_battle_report_json.read_text(encoding="utf-8"))
            if not (
                live_battle_report.get("ok") is True
                and live_battle_report.get("wine_processes_spawned") == 0
                and live_battle_report.get("gpu_direct") is True
                and live_battle_report.get("render_stats", {}).get("rgba_readbacks") == 0
                and int(live_battle_report.get("benchmark_swaps", 0)) > 0
            ):
                for st in steps:
                    if st["name"] == "mnm_native_live_battle_report":
                        st["passed"] = False
                        st["tail"].append(
                            "Live battle report failed gpu_direct/zero-readback/swap validation"
                        )

        all_passed = glx_ok and all(s["passed"] for s in steps)
        # Strip bulky full stdout from saved JSON except concise tail lines.
        compact_steps = [
            {k: v for k, v in s.items() if k != "stdout"} for s in steps
        ]
        summary = {
            "schema": 1,
            "ok": all_passed,
            "glx_ok": glx_ok,
            "glx": glx,
            "binaries_audited": [str(b) for b in binaries],
            "steps": compact_steps,
            "benchmarks": benchmarks,
            "live_battle_report": live_battle_report,
            "scope_limitations": [
                "Live Apple M1 hardware OpenGL acceptance covers pure-native simulation, rendering, visible compositor swapchains (vsync=1 and vsync=0 under KWin virtual Xwayland), QWidget HUD live battle report, staged standalone mnm-native bundle smoke launch, 37/37 installed regions, and compiled ELF Wine-free linkage.",
                "KWin --virtual / Xwayland compositor VSync cadence reflects virtual-output presentation rather than physical display panel scanout.",
                "Original Chaos.exe live_equivalence and live_replacement remain unpromoted.",
            ],
        }
        (out_dir / "summary.json").write_text(
            json.dumps(summary, indent=2) + "\n", encoding="utf-8"
        )
        return 0 if all_passed else 1
    finally:
        xw.terminate()
        try:
            xw.wait(timeout=5)
        except subprocess.TimeoutExpired:
            xw.kill()
            xw.wait(timeout=5)


def render_markdown(summary: dict[str, Any]) -> str:
    glx = summary.get("glx", {})
    lines = [
        "# Stage S8 Apple M1 Hardware OpenGL Acceptance Report",
        "",
        f"- **Overall verdict:** `{'PASS' if summary.get('ok') else 'FAIL'}`",
        f"- **OpenGL renderer:** `{glx.get('renderer', 'unknown')}` ({glx.get('vendor', '')} / {glx.get('version', '')})",
        f"- **Direct rendering / Accelerated:** `{glx.get('direct_rendering', '?')}` / `{glx.get('accelerated', '?')}`",
        f"- **Compiled ELF binaries audited:** `{len(summary.get('binaries_audited', []))}`",
        "",
        "## Acceptance Gates",
        "",
        "| Gate | Result | Elapsed (ms) | Notes |",
        "| --- | --- | ---: | --- |",
    ]
    for st in summary.get("steps", []):
        tail = st.get("tail", [])
        note = tail[-1] if tail else ""
        if len(note) > 110:
            note = note[:107] + "..."
        lines.append(
            f"| `{st['name']}` | `{'PASS' if st['passed'] else 'FAIL'}` | {st['elapsed_ms']:.1f} | {note} |"
        )

    benches = summary.get("benchmarks", {})
    if benches:
        lines += [
            "",
            "## Hardware Engine-Loop Time-to-Pacer Summary",
            "",
            "| Run / Arm | n | Time-to-Pacer p50 / p95 (ms) | Pacer Wait p50 / p95 (ms) | Swap p50 / p95 (ms) | Sim p50 (ms) | Prep p50 (ms) | Render p50 / p95 (ms) | GPU Present p50 (ms) | Readbacks |",
            "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
        ]
        for run_key, report in benches.items():
            for arm in report.get("arms", []):
                ttp = arm["time_to_pacer_ms"]
                pw = arm["pacer_wait_ms"]
                sw = arm.get("swap_buffers_ms")
                swap_txt = (
                    f"{sw['median_ms']:.2f} / {sw['p95_ms']:.2f}"
                    if arm.get("visible_window") and isinstance(sw, dict)
                    else "n/a (offscreen)"
                )
                sub = arm["subsystems_ms"]
                cnt = arm["counters"]
                lines.append(
                    f"| `{run_key}:{arm['arm_id']}` | {arm['accepted_advancing_samples']} "
                    f"| {ttp['median_ms']:.2f} / {ttp['p95_ms']:.2f} "
                    f"| {pw['median_ms']:.2f} / {pw['p95_ms']:.2f} "
                    f"| {swap_txt} "
                    f"| {sub['simulation']['median_ms']:.2f} "
                    f"| {sub['prepare']['median_ms']:.2f} "
                    f"| {sub['render']['median_ms']:.2f} / {sub['render']['p95_ms']:.2f} "
                    f"| {sub['present_gpu']['median_ms']:.2f} "
                    f"| {cnt['total_rgba_readbacks']} |"
                )

    live_rep = summary.get("live_battle_report")
    if isinstance(live_rep, dict):
        tm = live_rep.get("timings_ms", {})
        rs = live_rep.get("render_stats", {})
        lines += [
            "",
            "## Live `mnm-native` Visible Window + QWidget HUD Battle Report",
            "",
            f"- **Mode / Driver:** `{live_rep.get('mode')}` / `{live_rep.get('driver', {}).get('renderer', '')}`",
            f"- **GPU Direct / Readbacks / Swaps:** `{live_rep.get('gpu_direct')}` / `{rs.get('rgba_readbacks')}` / `{live_rep.get('benchmark_swaps')}`",
            f"- **Timings p50 / p95 (ms):** total_tick `{tm.get('total_tick', {}).get('median', 0):.2f} / {tm.get('total_tick', {}).get('p95', 0):.2f}`, "
            f"render `{tm.get('render', {}).get('median', 0):.2f} / {tm.get('render', {}).get('p95', 0):.2f}`, "
            f"present `{tm.get('present', {}).get('median', 0):.2f} / {tm.get('present', {}).get('p95', 0):.2f}`, "
            f"hud `{tm.get('hud', {}).get('median', 0):.2f} / {tm.get('hud', {}).get('p95', 0):.2f}`",
        ]

    lines += ["", "**Scope limitations:**"]
    for note in summary.get("scope_limitations", []):
        lines.append(f"- {note}")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    repo_default = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=repo_default)
    parser.add_argument("--media", type=Path, default=repo_default / "working/game-nocd")
    parser.add_argument(
        "--scene-build",
        type=Path,
        default=repo_default / "working/build/scene-session",
    )
    parser.add_argument(
        "--qt-build",
        type=Path,
        default=repo_default / "working/build/qt-shell",
    )
    parser.add_argument("--bench-ticks", type=int, default=36)
    parser.add_argument("--json-out", type=Path, default=None)
    parser.add_argument("--markdown-out", type=Path, default=None)
    parser.add_argument("--allow-software-gl", action="store_true")
    parser.add_argument("--inside-session", action="store_true", help=argparse.SUPPRESS)
    args = parser.parse_args()

    if args.inside_session:
        return run_inside_session(args)

    out_dir = Path(tempfile.mkdtemp(prefix="mnm-m1-s8-out-"))
    private_dir = Path(tempfile.mkdtemp(prefix="mnm-m1-s8-priv-"))
    try:
        xdg_run = private_dir / "run"
        xdg_cfg = private_dir / "config"
        xdg_data = private_dir / "data"
        xdg_cache = private_dir / "cache"
        for d in (xdg_run, xdg_cfg, xdg_data, xdg_cache):
            d.mkdir(mode=0o700, parents=True, exist_ok=True)
        portal_dir = xdg_cfg / "xdg-desktop-portal"
        portal_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
        (portal_dir / "portals.conf").write_text(
            "[preferred]\ndefault=none\n", encoding="utf-8"
        )

        env = os.environ.copy()
        for key in (
            "DISPLAY",
            "WAYLAND_DISPLAY",
            "XAUTHORITY",
            "DBUS_SESSION_BUS_ADDRESS",
            "SESSION_MANAGER",
        ):
            env.pop(key, None)
        env["TMPDIR"] = str(private_dir)
        env["XDG_RUNTIME_DIR"] = str(xdg_run)
        env["XDG_CONFIG_HOME"] = str(xdg_cfg)
        env["XDG_DATA_HOME"] = str(xdg_data)
        env["XDG_CACHE_HOME"] = str(xdg_cache)
        env["M1_S8_OUT"] = str(out_dir)

        self_path = Path(__file__).resolve()
        inner_cmd = [
            sys.executable,
            "-B",
            str(self_path),
            "--inside-session",
            "--root",
            str(args.root.resolve()),
            "--media",
            str(args.media.resolve()),
            "--scene-build",
            str(args.scene_build.resolve()),
            "--qt-build",
            str(args.qt_build.resolve()),
            "--bench-ticks",
            str(args.bench_ticks),
        ]
        if args.allow_software_gl:
            inner_cmd.append("--allow-software-gl")

        # kwin_wayland --exit-with-session accepts a single command string or executable.
        wrapper = out_dir / "driver.sh"
        quoted = " ".join(subprocess.list2cmdline([tok]) for tok in inner_cmd)
        wrapper.write_text(f"#!/usr/bin/env bash\nexec {quoted}\n", encoding="utf-8")
        wrapper.chmod(0o755)

        kwin_log = out_dir / "kwin.log"
        with open(kwin_log, "w", encoding="utf-8") as log_f:
            subprocess.run(
                [
                    "dbus-run-session",
                    "--",
                    "kwin_wayland",
                    "--virtual",
                    "--width",
                    "1440",
                    "--height",
                    "1000",
                    "--no-lockscreen",
                    "--no-global-shortcuts",
                    "--socket",
                    f"m1-s8-{os.getpid()}",
                    "--exit-with-session",
                    str(wrapper),
                ],
                env=env,
                stdout=log_f,
                stderr=subprocess.STDOUT,
                check=False,
            )

        summary_path = out_dir / "summary.json"
        if not summary_path.is_file():
            sys.stderr.write("M1 S8 acceptance driver did not produce summary.json\n")
            if kwin_log.is_file():
                sys.stderr.write(kwin_log.read_text(encoding="utf-8"))
            return 1

        summary = json.loads(summary_path.read_text(encoding="utf-8"))
        markdown = render_markdown(summary)
        if args.json_out is not None:
            args.json_out.parent.mkdir(parents=True, exist_ok=True)
            args.json_out.write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
        if args.markdown_out is not None:
            args.markdown_out.parent.mkdir(parents=True, exist_ok=True)
            args.markdown_out.write_text(markdown, encoding="utf-8")

        sys.stdout.write(markdown)
        return 0 if summary.get("ok") else 1
    finally:
        for _ in range(20):
            try:
                shutil.rmtree(private_dir)
                break
            except OSError:
                time.sleep(0.25)
        shutil.rmtree(private_dir, ignore_errors=True)
        shutil.rmtree(out_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
