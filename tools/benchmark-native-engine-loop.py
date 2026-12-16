#!/usr/bin/env python3
"""Run and validate the pure-native Engine-Loop Time-to-Pacer & GPU Frame-Time benchmark.

Uses an isolated Xvfb session + disposable XDG_RUNTIME_DIR/XDG_CONFIG_HOME with
portals disabled (matching AGENTS.local.md), validates that time-to-pacer and
time-inside-pacer are reported separately with sample count, median, p95, zero
CPU readbacks, and explicit observation-boundary/scope-limitation metadata.
"""

from __future__ import annotations

import argparse
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any


def validate_report(report: dict[str, Any], require_zero_readbacks: bool) -> None:
    if report.get("schema") != 1:
        raise ValueError(f"Unsupported benchmark schema: {report.get('schema')!r}")
    arms = report.get("arms")
    if not isinstance(arms, list) or not arms:
        raise ValueError("Benchmark report contains no arms")

    required_dist_keys = ("samples", "median_ms", "p95_ms", "mean_ms", "max_ms")
    for arm in arms:
        arm_id = arm.get("arm_id", "<unnamed>")
        if int(arm.get("accepted_advancing_samples", 0)) <= 0:
            raise ValueError(f"Arm {arm_id} recorded 0 accepted advancing samples")
        if not arm.get("observation_boundary"):
            raise ValueError(f"Arm {arm_id} missing observation_boundary")
        if not arm.get("scope_limitations"):
            raise ValueError(f"Arm {arm_id} missing scope_limitations")

        for metric_name in ("time_to_pacer_ms", "pacer_wait_ms", "swap_buffers_ms"):
            dist = arm.get(metric_name)
            if metric_name == "swap_buffers_ms" and dist is None:
                continue
            if not isinstance(dist, dict):
                raise ValueError(f"Arm {arm_id} missing {metric_name}")
            for key in required_dist_keys:
                if key not in dist:
                    raise ValueError(f"Arm {arm_id} {metric_name} missing {key}")
            if int(dist["samples"]) != int(arm["accepted_advancing_samples"]):
                raise ValueError(
                    f"Arm {arm_id} {metric_name}.samples != accepted_advancing_samples"
                )

        subsystems = arm.get("subsystems_ms", {})
        for sub in ("simulation", "prepare", "render", "present_gpu", "other_work"):
            if sub not in subsystems:
                raise ValueError(f"Arm {arm_id} missing subsystems_ms.{sub}")

        counters = arm.get("counters", {})
        if require_zero_readbacks and int(counters.get("total_rgba_readbacks", -1)) != 0:
            raise ValueError(
                f"Arm {arm_id} reported non-zero rgba_readbacks: "
                f"{counters.get('total_rgba_readbacks')}"
            )


def render_markdown(report: dict[str, Any]) -> str:
    has_visible = any(arm.get("visible_window") for arm in report["arms"])
    swap_hdr = " Swap p50 / p95 (ms) |" if has_visible else ""
    swap_sep = " ---: |" if has_visible else ""
    lines = [
        "# Pure-Native Engine-Loop Time-to-Pacer Benchmark",
        "",
        f"| Arm | Workload | n | Time-to-Pacer p50 / p95 (ms) | Pacer Wait p50 / p95 (ms) |{swap_hdr} Sim p50 (ms) | Prep p50 (ms) | Render p50 / p95 (ms) | GPU Present p50 (ms) | Draws/f | Readbacks |",
        f"| --- | --- | ---: | ---: | ---: |{swap_sep} ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for arm in report["arms"]:
        ttp = arm["time_to_pacer_ms"]
        pw = arm["pacer_wait_ms"]
        sw = arm.get("swap_buffers_ms")
        sub = arm["subsystems_ms"]
        cnt = arm["counters"]
        swap_col = (
            f" {sw['median_ms']:.2f} / {sw['p95_ms']:.2f} |"
            if has_visible and isinstance(sw, dict)
            else (" n/a |" if has_visible else "")
        )
        lines.append(
            f"| `{arm['arm_id']}` | `{arm['workload_id']}` | {arm['accepted_advancing_samples']} "
            f"| {ttp['median_ms']:.2f} / {ttp['p95_ms']:.2f} "
            f"| {pw['median_ms']:.2f} / {pw['p95_ms']:.2f} |"
            f"{swap_col}"
            f" {sub['simulation']['median_ms']:.2f} "
            f"| {sub['prepare']['median_ms']:.2f} "
            f"| {sub['render']['median_ms']:.2f} / {sub['render']['p95_ms']:.2f} "
            f"| {sub['present_gpu']['median_ms']:.2f} "
            f"| {cnt['mean_draw_calls']:.1f} "
            f"| {cnt['total_rgba_readbacks']} |"
        )

    comparisons = report.get("comparisons", [])
    if comparisons:
        lines += [
            "",
            "## Matched-Workload Arm Comparisons",
            "",
            "| Candidate vs Baseline | Workload | Delta Time-to-Pacer p50 / p95 (ms) | Delta Render p50 / p95 (ms) | Delta Prep p50 (ms) | Delta Sim p50 (ms) | Delta Draw Calls |",
            "| --- | --- | ---: | ---: | ---: | ---: | ---: |",
        ]
        for cmp in comparisons:
            lines.append(
                f"| `{cmp['candidate_arm_id']}` vs `{cmp['baseline_arm_id']}` | `{cmp['workload_id']}` "
                f"| {cmp['time_to_pacer_median_delta_ms']:+.2f} / {cmp['time_to_pacer_p95_delta_ms']:+.2f} "
                f"| {cmp['render_median_delta_ms']:+.2f} / {cmp['render_p95_delta_ms']:+.2f} "
                f"| {cmp['prepare_median_delta_ms']:+.2f} "
                f"| {cmp['simulation_median_delta_ms']:+.2f} "
                f"| {cmp['draw_calls_delta']:+d} |"
            )

    first_arm = report["arms"][0]
    drv = first_arm.get("driver", {})
    lines += [
        "",
        f"**Driver:** {drv.get('vendor', '')} / {drv.get('renderer', '')} / {drv.get('version', '')}",
        f"**Observation boundary:** `{first_arm['observation_boundary']}`",
        "",
        "**Scope limitations:**",
    ]
    for note in first_arm.get("scope_limitations", []):
        lines.append(f"- {note}")
    lines.append("")
    return "\n".join(lines)


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--binary",
        type=Path,
        default=repo_root / "working/build/scene-session/native-engine-loop-benchmark",
        help="Path to native-engine-loop-benchmark executable",
    )
    parser.add_argument(
        "--install-root",
        type=Path,
        default=repo_root / "working/game-nocd",
        help="Path to installed Magic & Mayhem game directory",
    )
    parser.add_argument("--ticks", type=int, default=36, help="Measured ticks per arm")
    parser.add_argument("--warmup", type=int, default=4, help="Warmup ticks per arm")
    parser.add_argument("--pace-hz", type=float, default=0.0, help="Target pacer frequency (0=uncapped)")
    parser.add_argument("--sim-hz", type=float, default=0.0, help="Decoupled fixed simulation Hz (0=coupled 1:1)")
    parser.add_argument("--render-hz", type=float, default=0.0, help="Decoupled render cadence Hz when --sim-hz > 0")
    parser.add_argument(
        "--visible-window",
        action="store_true",
        help="Blit to a visible QWindow swapchain and measure QOpenGLContext::swapBuffers() separately",
    )
    parser.add_argument(
        "--swap-interval",
        type=int,
        default=1,
        help="Swap interval for --visible-window (0=immediate, 1=VSync; default: 1)",
    )
    parser.add_argument("--arm", type=str, default="", help="Optional single arm_id filter")
    parser.add_argument("--json-out", type=Path, default=None, help="Optional JSON report output path")
    parser.add_argument("--markdown-out", type=Path, default=None, help="Optional Markdown summary path")
    parser.add_argument(
        "--use-current-display",
        action="store_true",
        help="Run against current DISPLAY instead of isolated xvfb-run",
    )
    parser.add_argument(
        "--hardware-gl",
        action="store_true",
        help="Do not force LIBGL_ALWAYS_SOFTWARE=1",
    )
    parser.add_argument(
        "--xvfb-display",
        type=int,
        default=0,
        help="Display number passed to xvfb-run -n when isolated (0 = auto via -a)",
    )
    parser.add_argument(
        "--allow-readbacks",
        action="store_true",
        help="Do not fail validation when rgba_readbacks > 0",
    )
    args = parser.parse_args()

    if not args.binary.is_file():
        raise SystemExit(f"Benchmark binary not found: {args.binary}")
    if not args.install_root.is_dir():
        raise SystemExit(f"Install root not found: {args.install_root}")

    tmp_dir = Path(tempfile.mkdtemp(prefix="mnm-engine-bench-"))
    try:
        json_tmp = tmp_dir / "report.json"
        cmd = [
            str(args.binary),
            str(args.install_root),
            "--ticks",
            str(args.ticks),
            "--warmup",
            str(args.warmup),
            "--pace-hz",
            str(args.pace_hz),
            "--json",
            str(json_tmp),
        ]
        if args.sim_hz > 0.0:
            cmd += ["--sim-hz", str(args.sim_hz)]
        if args.render_hz > 0.0:
            cmd += ["--render-hz", str(args.render_hz)]
        if args.visible_window:
            cmd += ["--visible-window", "--swap-interval", str(args.swap_interval)]
        if args.arm:
            cmd += ["--arm", args.arm]
        if args.allow_readbacks:
            cmd.append("--allow-readbacks")

        env = os.environ.copy()
        if not args.use_current_display:
            portal_dir = tmp_dir / "xdg-desktop-portal"
            portal_dir.mkdir(parents=True, exist_ok=True)
            (portal_dir / "portals.conf").write_text(
                "[preferred]\ndefault=none\n", encoding="utf-8"
            )
            for key in (
                "DISPLAY",
                "WAYLAND_DISPLAY",
                "XAUTHORITY",
                "DBUS_SESSION_BUS_ADDRESS",
                "SESSION_MANAGER",
            ):
                env.pop(key, None)
            env["XDG_RUNTIME_DIR"] = str(tmp_dir)
            env["XDG_CONFIG_HOME"] = str(tmp_dir)
            env["QT_QPA_PLATFORM"] = "xcb"
            env["QT_XCB_GL_INTEGRATION"] = "xcb_glx"
            if not args.hardware_gl:
                env["LIBGL_ALWAYS_SOFTWARE"] = "1"
            xvfb = shutil.which("xvfb-run")
            if not xvfb:
                raise SystemExit("xvfb-run not found; pass --use-current-display if running in X11")
            xvfb_args = ["-n", str(args.xvfb_display)] if args.xvfb_display > 0 else ["-a"]
            cmd = [
                xvfb,
                *xvfb_args,
                "-s",
                "-screen 0 1280x960x24 -nolisten tcp",
            ] + cmd

        proc = subprocess.run(cmd, env=env, text=True, capture_output=True, check=False)
        if proc.returncode != 0:
            sys.stderr.write(proc.stdout)
            sys.stderr.write(proc.stderr)
            return proc.returncode

        report = json.loads(json_tmp.read_text(encoding="utf-8"))
        validate_report(report, require_zero_readbacks=not args.allow_readbacks)
        markdown = render_markdown(report)

        if args.json_out is not None:
            args.json_out.parent.mkdir(parents=True, exist_ok=True)
            args.json_out.write_text(
                json.dumps(report, indent=2) + "\n", encoding="utf-8"
            )
        if args.markdown_out is not None:
            args.markdown_out.parent.mkdir(parents=True, exist_ok=True)
            args.markdown_out.write_text(markdown, encoding="utf-8")

        sys.stdout.write(markdown)
        return 0
    finally:
        shutil.rmtree(tmp_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
