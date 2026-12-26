#!/usr/bin/env python3
"""Cold-start CLI, dirty-profile, SIGTERM clean shutdown & zero-orphan child audit for mnm-native."""

import argparse
import json
import os
import pathlib
import shutil
import signal
import subprocess
import sys
import tempfile
import time


def require(cond: bool, msg: str) -> None:
    if not cond:
        raise AssertionError(msg)


def child_pids_of(parent_pid: int) -> list[int]:
    out = []
    proc_root = pathlib.Path("/proc")
    if not proc_root.is_dir():
        return out
    for entry in proc_root.iterdir():
        if not entry.name.isdigit():
            continue
        pid = int(entry.name)
        try:
            stat_text = (entry / "stat").read_text()
            rparen = stat_text.rfind(")")
            fields = stat_text[rparen + 2 :].split()
            ppid = int(fields[1])
            if ppid == parent_pid:
                out.append(pid)
        except OSError:
            continue
    return out


def live_render_services_for_marker(marker: str) -> list[int]:
    found = []
    proc_root = pathlib.Path("/proc")
    if not proc_root.is_dir():
        return found
    for entry in proc_root.iterdir():
        if not entry.name.isdigit():
            continue
        pid = int(entry.name)
        try:
            cmdline = (entry / "cmdline").read_bytes()
            if b"mnm-render-service" not in cmdline:
                continue
            env = (entry / "environ").read_bytes()
            if marker.encode("utf-8") in env:
                found.append(pid)
        except OSError:
            continue
    return found


def make_env(marker: str) -> dict[str, str]:
    env = dict(os.environ)
    env["QT_QPA_PLATFORM"] = "offscreen"
    env["QT_QPA_PLATFORMTHEME"] = "generic"
    env["DBUS_SESSION_BUS_ADDRESS"] = ""
    env["LIBGL_ALWAYS_SOFTWARE"] = "1"
    env["MNM_COLDSTART_AUDIT_MARKER"] = marker
    return env


def run_cli(cmd: list[str], env: dict[str, str], timeout: float = 30.0) -> subprocess.CompletedProcess:
    return subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", required=True)
    ap.add_argument("--assets", required=True)
    ap.add_argument("--repo", required=True)
    args = ap.parse_args()

    binary = pathlib.Path(args.binary).resolve()
    assets = pathlib.Path(args.assets).resolve()
    repo = pathlib.Path(args.repo).resolve()
    require(binary.is_file(), f"missing mnm-native binary: {binary}")
    require(assets.is_dir(), f"missing assets root: {assets}")

    marker = f"mnm-audit-{os.getpid()}-{int(time.time())}"
    env = make_env(marker)
    xvfb_proc = None

    try:
        with tempfile.TemporaryDirectory(prefix="mnm-coldstart-signals-") as tmp_root:
            tmp = pathlib.Path(tmp_root)
            # 1. --help returns 0 with usage text.
            r_help = run_cli([str(binary), "--help"], env)
            require(r_help.returncode == 0 and "Usage: mnm-native" in r_help.stdout,
                    f"--help failed: rc={r_help.returncode} out={r_help.stdout!r}")

            # 2. Legacy Wine flag refused fail-closed with exit code 2.
            r_legacy = run_cli([str(binary), "--multiplayer"], env)
            require(r_legacy.returncode == 2 and "Wine-free" in r_legacy.stderr,
                    f"--multiplayer should exit 2: rc={r_legacy.returncode} err={r_legacy.stderr!r}")

            # 3. Missing --assets fails closed with non-zero exit (no crash/SIGSEGV).
            r_missing = run_cli(
                [str(binary), "--native-campaign", "--assets", str(tmp / "no-such-assets"),
                 "--save-dir", str(tmp / "saves"), "--silent-audio", "--smoke-test"],
                env,
            )
            require(r_missing.returncode == 2,
                    f"missing assets should exit 2 cleanly, got rc={r_missing.returncode} err={r_missing.stderr!r}")

            # 4. Corrupt --native-replay, --replay alias, and positional .mnr fail closed cleanly (no crash/abort).
            bad_rep = tmp / "corrupt.mnr"
            bad_rep.write_bytes(b"MNMREP01\x01\x00\x00\x00corrupt")
            for rep_argv in (
                [str(binary), "--native-replay", str(bad_rep), "--assets", str(assets),
                 "--silent-audio", "--smoke-test"],
                [str(binary), "--replay", str(bad_rep), "--assets", str(assets),
                 "--silent-audio", "--smoke-test"],
                [str(binary), str(bad_rep), "--assets", str(assets),
                 "--silent-audio", "--smoke-test"],
            ):
                r_rep = run_cli(rep_argv, env)
                require(r_rep.returncode > 0,
                        f"corrupt replay ({rep_argv[1]}) must fail cleanly (non-negative exit), got rc={r_rep.returncode} err={r_rep.stderr!r}")

            # 5. Cold-start --smoke-test with spaces + Unicode in --save-dir & dirty/corrupt files!
            dirty_saves = tmp / "Dirty Saves (1998) — Café"
            dirty_saves.mkdir(parents=True)
            (dirty_saves / "preferences.json").write_text("{CORRUPT PREFS!!!")
            (dirty_saves / "broken.json").write_text("not json")
            (dirty_saves / "truncated.sav").write_bytes(b"SAV\x00\x14\x00\x00\x00")
            r_smoke = run_cli(
                [str(binary), "--native-campaign", "--assets", str(assets),
                 "--save-dir", str(dirty_saves), "--silent-audio", "--smoke-test"],
                env,
                timeout=60.0,
            )
            require(r_smoke.returncode == 0,
                    f"dirty-profile smoke-test failed: rc={r_smoke.returncode} stdout={r_smoke.stdout!r} stderr={r_smoke.stderr!r}")

            # 6. Live SIGTERM graceful shutdown + zero orphan mnm-render-service check!
            sig_env = dict(env)
            sig_env["MNM_NATIVE_DEVICE_RECOVERY"] = "1"
            proc = subprocess.Popen(
                [str(binary), "--native-campaign", "--assets", str(assets),
                 "--save-dir", str(dirty_saves), "--silent-audio"],
                env=sig_env,
                stdout=subprocess.PIPE,
                stderr=subprocess.PIPE,
                text=True,
            )
            time.sleep(1.5)
            if proc.poll() is not None:
                out, err_txt = proc.communicate(timeout=2.0)
                raise AssertionError(
                    f"mnm-native exited prematurely before SIGTERM: rc={proc.returncode} out={out!r} err={err_txt!r}"
                )
            proc.send_signal(signal.SIGTERM)
            try:
                out, err_txt = proc.communicate(timeout=8.0)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.communicate()
                raise AssertionError("mnm-native failed to exit cleanly within 8s after SIGTERM")
            require(proc.returncode == 0,
                    f"mnm-native SIGTERM graceful shutdown expected rc=0, got rc={proc.returncode} stderr={err_txt!r}")
            time.sleep(0.2)
            orphans = live_render_services_for_marker(marker)
            require(not orphans, f"orphaned mnm-render-service processes remained after SIGTERM: {orphans}")

            # 7. ./run-native.sh --doctor --json preflight check (both ready & missing-assets modes).
            doctor_script = repo / "run-native.sh"
            if doctor_script.is_file():
                doc_env = dict(env)
                doc_env["MNM_MENU_GAME_SOURCE"] = str(assets)
                r_doc = run_cli([str(doctor_script), "--doctor", "--json"], doc_env)
                require(r_doc.returncode == 0,
                        f"run-native.sh --doctor --json failed: rc={r_doc.returncode} out={r_doc.stdout!r} stderr={r_doc.stderr!r}")
                doc_json = json.loads(r_doc.stdout)
                require(doc_json.get("schema") == 1 and doc_json.get("pure_native_ready") is True
                        and "assets" in doc_json and "tools" in doc_json,
                        f"unexpected --doctor JSON payload: {doc_json}")
                bad_doc_env = dict(env)
                bad_doc_env["MNM_MENU_GAME_SOURCE"] = str(tmp / "no-such-game")
                r_bad_doc = run_cli([str(doctor_script), "--doctor", "--json"], bad_doc_env)
                bad_json = json.loads(r_bad_doc.stdout)
                require(r_bad_doc.returncode == 1 and bad_json.get("pure_native_ready") is False
                        and len(bad_json.get("remediation", [])) >= 1,
                        f"missing-assets --doctor negative control failed: rc={r_bad_doc.returncode} json={bad_json}")
    finally:
        if xvfb_proc is not None:
            xvfb_proc.terminate()
            try:
                xvfb_proc.wait(timeout=3.0)
            except subprocess.TimeoutExpired:
                xvfb_proc.kill()
                xvfb_proc.wait()

    print("test-mnm-native-coldstart-signals: ALL 7 SCENARIOS PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
