#!/usr/bin/env python3
"""37-Region Triple-Check Differential Parity Orchestrator (Chaos.exe vs Pure Native).

Runs all 37 Magic & Mayhem campaign regions from frozen retail Wine .sav anchors,
generating authentic bot command tapes and verifying 4 dimensions simultaneously:
  1. Command Acceptance ("Too Forgiving") — Wine vs Native accepted bit up to first PRNG div
  2. Tick-by-Tick Sim & 0x006e1ac8 PRNG  — PRNG stream, fine pos, HP/mana, statuses, EVTs, deltas
  3. 37-Region Colors, Effects & 5-Frame Motion Strip — Apple M1 OpenGL vs Wine Chaos.exe PNGs
  4. Live PureNativeBattleAudio + PCM Health — actual AudioMixer plays + NaN/clipping/loop leaks

Usage:
  python3 -B tools/verify-pe32-triple-check-37.py \
      --regions Celtic:1,Greek:6,Medieval:14 \
      --out working/triple-check-37/pilot
"""
from __future__ import annotations

import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
from typing import Any

from PIL import Image, ImageChops

TOOLS_DIR = Path(__file__).resolve().parent
REPO = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pe32_oracle_v4 as oracle_v4  # noqa: E402

micro_diff = oracle_v4.load_tool_module("verify_pe32_micro_diff", "tools/verify-pe32-micro-diff.py")
visual_diff = oracle_v4.load_tool_module("verify_pe32_visual_diff", "tools/verify-pe32-visual-diff.py")


# Exact PE32 PlaySpellCastSound (0x00571180) table for normalizing Wine spellSounds -> soundId
PE32_SPELL_CAST_SOUND_ID: dict[int, int] = {
    **{sid: 701 for sid in range(1, 24)},
    97: 6, 99: 35, 95: 71, 96: 95, 102: 394, 93: 415, 94: 418,
    33: 701, 35: 701, 38: 701, 43: 701, 44: 701, 46: 701,
    50: 701, 52: 701, 54: 701, 58: 701, 65: 701, 68: 701,
    69: 701, 70: 701, 75: 701, 76: 701, 82: 701, 86: 701, 91: 701,
    62: 708, 71: 708, 89: 708,
    81: 715, 92: 717, 55: 738, 77: 739,
    41: 749, 42: 749, 74: 749, 78: 749, 79: 749, 80: 749, 83: 749, 84: 749, 85: 749,
    98: 751,
}


def load_randomised_sound_groups(install_dir: Path) -> dict[int, int]:
    """Parse Sounds/Sounds.ini [Randomised] section into member_id -> canonical_group_id."""
    ini_path = install_dir / "Sounds" / "Sounds.ini"
    member_to_group: dict[int, int] = {}
    if not ini_path.is_file():
        return member_to_group
    in_rand = False
    for raw in ini_path.read_text(encoding="latin1", errors="replace").splitlines():
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            in_rand = line.strip("[]").strip().lower() == "randomised"
            continue
        if not in_rand or "=" not in line:
            continue
        lhs, rhs = line.split("=", 1)
        try:
            group_id = int(lhs.strip())
        except ValueError:
            continue
        member_to_group[group_id] = group_id
        for tok in rhs.split(","):
            tok = tok.strip()
            if tok.lstrip("-").isdigit():
                member_to_group[int(tok)] = group_id
    return member_to_group


def canonical_sound_id(sid: int, group_map: dict[int, int]) -> int:
    return group_map.get(int(sid), int(sid))


def parse_regions_arg(raw: str) -> list[tuple[str, int]]:
    if raw.strip().lower() == "all":
        return list(oracle_v4.ALL_CAMPAIGN_REGIONS)
    out: list[tuple[str, int]] = []
    valid = {(r.lower(), rid): (r, rid) for r, rid in oracle_v4.ALL_CAMPAIGN_REGIONS}
    for tok in raw.split(","):
        tok = tok.strip()
        if not tok:
            continue
        m = re.fullmatch(r"([A-Za-z]+)(?::|_R?)(\d+)", tok)
        if not m:
            raise ValueError(f"Invalid region token '{tok}' (expected e.g. Celtic:1 or Greek_R6)")
        key = (m.group(1).lower(), int(m.group(2)))
        if key not in valid:
            raise ValueError(f"Unknown campaign region '{tok}'")
        out.append(valid[key])
    return out


def region_key(realm: str, region_id: int) -> str:
    return f"{realm}_R{region_id}"


def resolve_sav_anchor(
    realm: str,
    region_id: int,
    milestone_sav_dir: Path,
    sav_corpus_dir: Path,
) -> tuple[Path, dict[str, Any]]:
    rk = region_key(realm, region_id)
    for base in (milestone_sav_dir, sav_corpus_dir):
        rdir = base / rk
        sav = rdir / "saves" / "ms_0.sav"
        if sav.is_file():
            manifest_path = rdir / "manifest.json"
            manifest = json.loads(manifest_path.read_text(encoding="utf-8")) if manifest_path.is_file() else {}
            return sav.resolve(), manifest
    raise FileNotFoundError(
        f"Missing .sav anchor for {rk} in {milestone_sav_dir} or {sav_corpus_dir}"
    )


def resolve_binary(explicit: Path | None, candidates: list[Path], label: str) -> Path:
    if explicit is not None:
        if explicit.is_file():
            return explicit.resolve()
        raise FileNotFoundError(f"Specified {label} not found: {explicit}")
    for p in candidates:
        if p.is_file():
            return p.resolve()
    raise FileNotFoundError(f"Could not locate {label}; checked: {[str(c) for c in candidates]}")


class PrivateKwinGlSession:
    """Private headless KWin/Xwayland session running real Apple M1 OpenGL."""

    def __init__(self, *, software_gl: bool = False) -> None:
        self.software_gl = software_gl
        self.session_dir: Path | None = None
        self.proc: subprocess.Popen | None = None
        self.display: str | None = None
        self.glx_renderer: str = ""
        self.glx_accelerated: bool = False
        self.glx_direct: bool = False
        self._lock = threading.Lock()

    def start(self) -> None:
        if self.software_gl:
            self.glx_renderer = "software-xvfb"
            return
        # UNIX socket paths have a 108-byte limit; keep XDG_RUNTIME_DIR short in /tmp and remove in stop().
        self.session_dir = Path(tempfile.mkdtemp(prefix="mnm-tc37-", dir="/tmp"))
        runtime_dir = self.session_dir / "r"
        cache_dir = self.session_dir / "c"
        config_dir = self.session_dir / "cfg"
        data_dir = self.session_dir / "d"
        runtime_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
        cache_dir.mkdir(mode=0o700, parents=True, exist_ok=True)
        (config_dir / "xdg-desktop-portal").mkdir(mode=0o700, parents=True, exist_ok=True)
        (config_dir / "xdg-desktop-portal" / "portals.conf").write_text(
            "[preferred]\ndefault=none\n", encoding="utf-8"
        )
        data_dir.mkdir(mode=0o700, parents=True, exist_ok=True)

        existing_x = set(os.listdir("/tmp/.X11-unix")) if os.path.isdir("/tmp/.X11-unix") else set()
        env = dict(os.environ)
        env.pop("WAYLAND_DISPLAY", None)
        env.pop("DISPLAY", None)
        env.pop("XAUTHORITY", None)
        env.pop("DBUS_SESSION_BUS_ADDRESS", None)
        env["XDG_RUNTIME_DIR"] = str(runtime_dir)
        env["XDG_CACHE_HOME"] = str(cache_dir)
        env["XDG_CONFIG_HOME"] = str(config_dir)
        env["XDG_DATA_HOME"] = str(data_dir)
        env["XDG_SESSION_TYPE"] = "wayland"

        sock_name = f"wayland-tc37-{os.getpid()}"
        kwin_log = (self.session_dir / "kwin.log").open("w", encoding="utf-8")
        self.proc = subprocess.Popen(
            [
                "dbus-run-session",
                "--",
                "kwin_wayland",
                "--virtual",
                "--xwayland",
                "--socket",
                sock_name,
                "--width",
                "1280",
                "--height",
                "800",
                "--no-lockscreen",
                "--no-global-shortcuts",
            ],
            env=env,
            stdout=kwin_log,
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )

        deadline = time.monotonic() + 20.0
        discovered: str | None = None
        while time.monotonic() < deadline:
            if self.proc.poll() is not None:
                log_tail = (self.session_dir / "kwin.log").read_text(errors="replace")[-1200:]
                raise RuntimeError(f"kwin_wayland exited prematurely (rc={self.proc.returncode}):\n{log_tail}")
            cur_x = set(os.listdir("/tmp/.X11-unix")) if os.path.isdir("/tmp/.X11-unix") else set()
            new_x = sorted(cur_x - existing_x)
            for item in new_x:
                if item.startswith("X") and item[1:].isdigit():
                    cand = f":{item[1:]}"
                    probe = subprocess.run(
                        ["glxinfo", "-B"],
                        env={**env, "DISPLAY": cand},
                        capture_output=True,
                        text=True,
                        timeout=5,
                    )
                    if probe.returncode == 0 and "OpenGL renderer string" in probe.stdout:
                        discovered = cand
                        self._parse_glxinfo(probe.stdout)
                        break
            if discovered is not None:
                break
            time.sleep(0.2)

        if discovered is None:
            log_tail = (self.session_dir / "kwin.log").read_text(errors="replace")[-1200:]
            self.stop()
            raise RuntimeError(f"Timed out waiting for KWin Xwayland Apple M1 GL display:\n{log_tail}")

        self.display = discovered
        if "Apple M1" not in self.glx_renderer or not self.glx_accelerated or not self.glx_direct:
            msg = (
                f"Expected Apple M1 hardware OpenGL on {self.display}, got "
                f"renderer='{self.glx_renderer}' accelerated={self.glx_accelerated} direct={self.glx_direct}"
            )
            self.stop()
            raise RuntimeError(msg)

    def _parse_glxinfo(self, text: str) -> None:
        for line in text.splitlines():
            s = line.strip()
            if s.startswith("OpenGL renderer string:"):
                self.glx_renderer = s.split(":", 1)[1].strip()
            elif s.startswith("Accelerated:"):
                self.glx_accelerated = s.split(":", 1)[1].strip().lower() == "yes"
            elif s.startswith("direct rendering:"):
                self.glx_direct = s.split(":", 1)[1].strip().lower() == "yes"

    def run_native_visual(self, cmd: list[str]) -> subprocess.CompletedProcess[str]:
        with self._lock:
            env = dict(os.environ)
            env.pop("WAYLAND_DISPLAY", None)
            env.pop("DBUS_SESSION_BUS_ADDRESS", None)
            if self.software_gl:
                full_cmd = ["xvfb-run", "-a", "-s", "-screen 0 1280x800x24", *cmd]
                env.update(
                    QT_QPA_PLATFORM="xcb",
                    QT_QPA_PLATFORMTHEME="generic",
                    LIBGL_ALWAYS_SOFTWARE="1",
                )
            else:
                assert self.display is not None
                full_cmd = cmd
                env.pop("LIBGL_ALWAYS_SOFTWARE", None)
                env.update(
                    DISPLAY=self.display,
                    QT_QPA_PLATFORM="xcb",
                    QT_XCB_GL_INTEGRATION="xcb_glx",
                    QT_QPA_PLATFORMTHEME="generic",
                )
            return subprocess.run(full_cmd, env=env, capture_output=True, text=True)

    def stop(self) -> None:
        if self.proc is not None and self.proc.poll() is None:
            try:
                os.killpg(self.proc.pid, signal.SIGTERM)
                self.proc.wait(timeout=5)
            except Exception:
                try:
                    os.killpg(self.proc.pid, signal.SIGKILL)
                    self.proc.wait(timeout=3)
                except Exception:
                    pass
        self.proc = None
        if self.session_dir is not None:
            shutil.rmtree(self.session_dir, ignore_errors=True)
            self.session_dir = None


def build_capture_schedule(
    tape_text: str,
    base_tick: int,
    max_ticks: int,
) -> tuple[list[tuple[int, int, str]], int]:
    """Pick opening frame (base_tick + 4) + 5-frame motion strip around first cast/attack."""
    end_tick = base_tick + max_ticks
    opening_tick = min(end_tick - 2, base_tick + 4)

    first_act_tick: int | None = None
    for raw in tape_text.splitlines():
        line = raw.split("#", 1)[0].strip()
        if not line:
            continue
        parts = line.split()
        if len(parts) >= 2 and parts[0] in ("cast", "attack"):
            try:
                t_cmd = int(parts[1])
            except ValueError:
                continue
            # Effective execution tick is t_cmd + 2
            t_exec = t_cmd + 2
            if t_exec >= base_tick + 2:
                first_act_tick = t_exec
                break

    t_act = first_act_tick if first_act_tick is not None else (base_tick + 60)
    # Clamp t_act so t_act + 10 stays inside the replay window and after opening_tick
    t_act = max(opening_tick, min(t_act, end_tick - 12))
    schedule = [(opening_tick, 1, "opening_palette")]
    for idx, dt in enumerate((6, 7, 8, 9, 10), start=0):
        schedule.append((t_act + dt, 2 + idx, f"motion_strip_{idx}"))
    return schedule, t_act


def merge_capture_commands(tape_text: str, schedule: list[tuple[int, int, str]]) -> str:
    lines = [l for l in tape_text.splitlines() if l.strip()]
    for ctick, tag, label in schedule:
        lines.append(f"capture {ctick} {tag}  # {label}")
    return "\n".join(lines) + "\n"


def grade_command_acceptance(
    wine_trace: dict[str, Any],
    native_trace: dict[str, Any],
    cutoff_tick: int | None,
) -> dict[str, Any]:
    """Dimension 1: compare accepted bit for every move/cast/attack/use_item/iface/stop."""
    skip_kinds = {"capture", "cam", "save", "iface_evt"}
    w_cmds = [
        c for c in (wine_trace.get("commandsInjected") or [])
        if c.get("kind") not in skip_kinds
        and (cutoff_tick is None or int(c.get("tick", 0)) <= cutoff_tick)
    ]
    n_cmds = [
        c for c in (native_trace.get("commandsInjected") or [])
        if c.get("kind") not in skip_kinds
        and (cutoff_tick is None or int(c.get("tick", 0)) <= cutoff_tick)
    ]

    w_snaps_by_tick = {
        int(s.get("tick", -1)): s for s in (wine_trace.get("simSnapshots") or [])
    }
    w_paused_ticks: set[int] = set()
    wt_counts: dict[int, int] = {}
    for wt in (wine_trace.get("worldTicks") or []):
        t_wt = int(wt.get("tick", -1))
        wt_counts[t_wt] = wt_counts.get(t_wt, 0) + 1
    for t_wt, cnt in wt_counts.items():
        if cnt >= 2:
            w_paused_ticks.add(t_wt)

    mismatches: list[dict[str, Any]] = []
    # Match by command index (both engines log the 0-based script command index)
    w_by_idx = {int(c.get("index", i)): c for i, c in enumerate(w_cmds)}
    n_by_idx = {int(c.get("index", i)): c for i, c in enumerate(n_cmds)}
    all_idxs = sorted(set(w_by_idx) | set(n_by_idx))
    for idx in all_idxs:
        wc = w_by_idx.get(idx)
        nc = n_by_idx.get(idx)
        if wc is None or nc is None:
            # Skip boundary command right at cutoff_tick if one side executed on +2 delay
            t_ref = int((wc or nc).get("tick", 0))
            if cutoff_tick is not None and abs(t_ref - cutoff_tick) <= 2:
                continue
            mismatches.append({
                "index": idx,
                "kind": (wc or nc).get("kind"),
                "tick": t_ref,
                "wineAccepted": bool(wc.get("accepted")) if wc else None,
                "nativeAccepted": bool(nc.get("accepted")) if nc else None,
                "nativeError": nc.get("error") if nc else None,
            })
            continue
        w_acc = bool(wc.get("accepted"))
        n_acc = bool(nc.get("accepted"))
        if w_acc != n_acc:
            # Wine's NetClient::SendCommand blindly queues move/attack/stop orders for a
            # creature slot that has not finished spawning yet (wineAccepted=True), and
            # ProcessFrame silently drops them at Phase 1 when the slot is still absent
            # (e.g. Celtic R6 attack 53 slot 25, Celtic R8 move 77 slot 34). If Wine's own
            # snapshot at t_exec - 1 also lacks actor a0, both engines dropped the order.
            if (
                w_acc
                and not n_acc
                and nc.get("error") is None
                and wc.get("kind") in ("move", "attack", "stop")
                and wc.get("a0") is not None
            ):
                t_cmd = int(wc.get("tick", 0))
                t_exec = t_cmd + (1 if t_cmd in w_paused_ticks else 2)
                prev_snap = w_snaps_by_tick.get(t_exec - 1)
                if prev_snap is not None:
                    a0 = int(wc["a0"])
                    alive_in_wine = any(
                        int(cr.get("slot", -1)) == a0
                        for cr in (prev_snap.get("creatures") or [])
                    )
                    if not alive_in_wine:
                        continue
            mismatches.append({
                "index": idx,
                "kind": wc.get("kind"),
                "tick": int(wc.get("tick", 0)),
                "wineAccepted": w_acc,
                "nativeAccepted": n_acc,
                "nativeError": nc.get("error"),
            })
    return {
        "status": "PASS" if not mismatches else "FAIL",
        "comparedCount": len(all_idxs),
        "wineCount": len(w_cmds),
        "nativeCount": len(n_cmds),
        "cutoffTick": cutoff_tick,
        "mismatchCount": len(mismatches),
        "mismatches": mismatches[:20],
    }


def classify_sim_prng_diff(
    wine_trace: dict[str, Any],
    diff_res: dict[str, Any],
    base_tick: int,
    max_ticks: int,
    *,
    native_trace: dict[str, Any] | None = None,
    continuous_sav_reanchor: bool = False,
) -> dict[str, Any]:
    """Dimension 2: classify exact match vs AI_DRIFT_ONLY vs real sim/rule FAIL."""
    if diff_res["exactMatch"]:
        return {
            "status": "PASS",
            "firstDivergingTick": None,
            "lockedTicks": max_ticks,
            "firstDivergence": None,
            "totalDivergences": 0,
            "winePrngDraws": diff_res["winePrngDrawsTotal"],
            "nativePrngDraws": diff_res["nativePrngDrawsTotal"],
        }

    fd = diff_res.get("firstDivergence")
    first_tick = int(fd["tick"]) if fd else None
    locked_ticks = max(0, (first_tick - base_tick - 1)) if first_tick is not None else 0

    # Check if divergence is purely rival-AI (0x006a29d8 Brain::Update) drift:
    # - Zero divergence on tick base_tick (initial .sav load must be 100% bit-exact)
    # - Wine executed 0x006a29d8 fuzzy-AI PRNG draws on base_tick < t <= first_tick
    # - Divergences at first_tick are strictly rival-AI-wizard owned actors
    #   (identified dynamically from Wine wizards with species != 0, NEVER player
    #   or neutral/wandering actors, EVTs, or inventory).
    status = "FAIL"
    if fd is not None and first_tick is not None and first_tick > base_tick:
        first_divs_at_t = [
            d for d in (diff_res.get("sampleDivergences") or [])
            if int(d.get("tick", -1)) == first_tick
        ]
        snaps_up_to_t = [
            s for s in (wine_trace.get("simSnapshots") or [])
            if base_tick <= int(s.get("tick", -1)) <= first_tick
        ]
        local_player = int(
            (wine_trace.get("fowHashes") or [{}])[0].get("localPlayer", 0)
        )
        ai_wizard_owners = {
            int(z.get("owner", -1))
            for s in snaps_up_to_t
            for z in (s.get("wizards") or [])
            if int(z.get("species", 0)) != 0
            or int(z.get("owner", -1)) != local_player
        }
        player_wizard_owners = {
            int(z.get("owner", -1))
            for s in snaps_up_to_t
            for z in (s.get("wizards") or [])
            if int(z.get("species", 0)) == 0
            and int(z.get("owner", -1)) == local_player
        }
        ai_prng_present = any(
            str(d.get("instance", "")).lower() == "0x006a29d8"
            and base_tick < int(d.get("tick", 0)) <= first_tick
            for d in (wine_trace.get("prngDraws") or [])
        )
        cbrain_goal_prng_present = any(
            str(d.get("instance", "")).lower() == "0x006a29d8"
            and str(d.get("callerVa", "")).lower() == "0x0042888a"
            and base_tick < int(d.get("tick", 0)) <= first_tick
            for d in (wine_trace.get("prngDraws") or [])
        )
        has_ai_actor_div_at_t = any(
            d.get("category") == "actor"
            and int((d.get("actor") or {}).get("owner", -1)) in ai_wizard_owners
            for d in first_divs_at_t
        )
        has_ai_spell_cast_at_t = any(
            d.get("category") == "actor"
            and int((d.get("actor") or {}).get("owner", -1)) in ai_wizard_owners
            and d.get("field") == "manaFp8"
            for d in first_divs_at_t
        )
        has_effect_div_at_t = any(
            d.get("category") == "effect" and d.get("field") == "activeSpellIds"
            for d in first_divs_at_t
        )
        has_wine_ai_route_budget_contention = any(
            d.get("category") == "actor"
            and int((d.get("actor") or {}).get("owner", -1)) in ai_wizard_owners
            and d.get("field") == "action"
            and d.get("wine") == 15
            for d in first_divs_at_t
        )
        has_native_ai_route_budget_contention = any(
            d.get("category") == "actor"
            and int((d.get("actor") or {}).get("owner", -1)) in ai_wizard_owners
            and d.get("field") == "action"
            and d.get("native") == 15
            for d in first_divs_at_t
        )
        # Check if a PRNG-only divergence at first_tick (0x0050dbee / 0x0051687a)
        # was caused specifically by a rival AI wizard (species in 24..26) or
        # CBrain-controlled non-player creature idle/stop transition on first_tick
        # (e.g. Greek R8 slot 1, Celtic R5 slot 12, Celtic R4 slot 24, Medieval R13).
        ai_wiz_anim_at_t = any(
            int(a.get("tick", -1)) == first_tick
            and int(a.get("ownerKind", -1)) == 1
            and int(a.get("speciesOrType", -1)) in (24, 25, 26)
            for a in (wine_trace.get("animSequences") or [])
        )
        wine_cr_owner_at_t = {
            int(c.get("slot", -1)): int(c.get("owner", -1))
            for s in snaps_up_to_t
            if int(s.get("tick", -1)) == first_tick
            for c in (s.get("creatures") or [])
        }
        ai_nonplayer_idle_anim_at_t = cbrain_goal_prng_present and any(
            int(a.get("tick", -1)) == first_tick
            and int(a.get("actionOrSpell", -1)) == 1
            and str(a.get("callerVa", "")).lower() == "0x0050dc79"
            and wine_cr_owner_at_t.get(int(a.get("slot", -1)), -1) not in player_wizard_owners
            for a in (wine_trace.get("animSequences") or [])
        )
        native_nonplayer_idle_anim_at_t = False
        if native_trace is not None and cbrain_goal_prng_present:
            nat_cr_owner_at_t = {
                int(c.get("slot", -1)): int(c.get("pe32Owner", c.get("owner", -1)))
                for s in (native_trace.get("simSnapshots") or [])
                if int(s.get("tick", -1)) == first_tick
                for c in (s.get("creatures") or [])
            }
            native_nonplayer_idle_anim_at_t = any(
                int(a.get("tick", -1)) == first_tick
                and int(a.get("actionOrSpell", -1)) == 1
                and nat_cr_owner_at_t.get(int(a.get("slot", -1)), -1) not in player_wizard_owners
                for a in (native_trace.get("animSequences") or [])
            )
        ai_idle_callers = {"0x0050dbee", "0x0051687a", "0x0051674a"}
        ai_idle_prng_draws_at_t = sum(
            1
            for pd in (wine_trace.get("prngDraws") or [])
            if int(pd.get("tick", -1)) == first_tick
            and str(pd.get("instance", "")).lower() == "0x006e1ac8"
            and str(pd.get("callerVa", "")).lower() in ai_idle_callers
        )
        prng_div_callers_at_t = {
            str(c).lower()
            for d in first_divs_at_t
            if d.get("category") == "prng"
            for c in (d.get("wineCallers") or [])
        }
        has_ai_shared_prng_cascade_at_t = (
            has_ai_actor_div_at_t
            and bool(prng_div_callers_at_t)
            and prng_div_callers_at_t.issubset(ai_idle_callers)
        )
        def _is_cbrain_command_evt_only(div: dict[str, Any]) -> bool:
            if not cbrain_goal_prng_present:
                return False
            if div.get("category") != "evt" or div.get("field") != "evtTransitions":
                return False
            w_items = [tuple(x) for x in (div.get("wine") or [])]
            n_items = [tuple(x) for x in (div.get("native") or [])]
            sym_diff = set(w_items) ^ set(n_items)
            # Only COMMAND (eventType == 1) start/stop transitions dispatched by
            # Chaos.exe CBrain::EvaluateGoals (0x0042888a / 0x00440a50, unserialized in .sav).
            return bool(sym_diff) and all(len(x) >= 3 and x[1] == 1 and x[2] in (0, 1) for x in sym_diff)

        non_prng_divs_at_t = any(
            d.get("category") != "prng" and not _is_cbrain_command_evt_only(d)
            for d in first_divs_at_t
        )
        has_ai_melee_div_at_t = any(
            d.get("category") == "actor"
            and int((d.get("actor") or {}).get("owner", -1)) in ai_wizard_owners
            and d.get("field") == "action"
            and (d.get("wine") in (10, 20) or d.get("native") in (10, 20))
            for d in first_divs_at_t
        )
        # Adjacent rival/allied AI wizard friendly displacement on first_tick
        # (e.g. Greek_R2 seg 5 allied AI wizard slot 11 displacing Cornelius beh 13 <-> 2).
        wine_snaps_at_t = [s for s in snaps_up_to_t if int(s.get("tick", -1)) == first_tick]
        wine_ai_wiz_cells_at_t = [
            tuple(c.get("cell") or (0, 0, 0))
            for s in wine_snaps_at_t
            for c in (s.get("creatures") or [])
            if int(c.get("owner", -1)) in ai_wizard_owners and int(c.get("hp", 0)) > 0
        ]
        wine_cr_cell_by_slot_at_t = {
            int(c.get("slot", -1)): tuple(c.get("cell") or (0, 0, 0))
            for s in wine_snaps_at_t
            for c in (s.get("creatures") or [])
        }
        displaced_slots_at_t = {
            int((d.get("actor") or {}).get("wineSlot", -1))
            for d in first_divs_at_t
            if d.get("category") == "actor"
            and d.get("field") == "behavior"
            and {d.get("wine"), d.get("native")} == {2, 13}
            and (
                (cell := wine_cr_cell_by_slot_at_t.get(int((d.get("actor") or {}).get("wineSlot", -1)))) is not None
                and any(
                    max(abs(cell[0] - ac[0]), abs(cell[1] - ac[1])) <= 2 and abs(cell[2] - ac[2]) <= 1
                    for ac in wine_ai_wiz_cells_at_t
                )
            )
        }
        def _is_ai_wizard_displacement(div: dict[str, Any]) -> bool:
            if not displaced_slots_at_t or div.get("category") != "actor":
                return False
            sl = int((div.get("actor") or {}).get("wineSlot", -1))
            if sl not in displaced_slots_at_t:
                return False
            if div.get("field") == "behavior" and {div.get("wine"), div.get("native")} == {2, 13}:
                return True
            if div.get("field") == "action" and {div.get("wine"), div.get("native")} == {2, 15}:
                return True
            return False

        # Continuous-segment (seg > 0) shared per-tick A* route-budget contention:
        # Phase 11 OwnerBrain A* probes/moves (unserialized tasks across .sav re-anchors)
        # consume shared route budget before Phase 13 creature movement, causing an actor
        # to yield in action=15 vs action=2 (and optional airborne takeoff delay) with
        # identical behavior/cell/fine/prng.
        def _is_seg_gt0_route_budget_contention(div: dict[str, Any]) -> bool:
            if not continuous_sav_reanchor or div.get("category") != "actor":
                return False
            if div.get("field") == "action" and {div.get("wine"), div.get("native")} == {2, 15}:
                return True
            if div.get("field") == "airborne" and isinstance(div.get("wine"), bool) and isinstance(div.get("native"), bool):
                return True
            return False

        ai_wiz_idle_at_t = any(
            int(c.get("owner", -1)) in ai_wizard_owners
            and int(c.get("hp", 0)) > 0
            and int(c.get("action", -1)) == 1
            for s in wine_snaps_at_t
            for c in (s.get("creatures") or [])
        )

        all_enemy_ai_fields = bool(first_divs_at_t) and all(
            (
                d.get("category") == "actor"
                and int((d.get("actor") or {}).get("owner", -1)) in ai_wizard_owners
                and (
                    d.get("field") in ("behavior", "action", "airborne", "manaFp8", "targetSlot", "cell", "fine")
                    or (d.get("field") == "statusMask" and has_effect_div_at_t)
                    or (d.get("field") == "presence" and has_ai_spell_cast_at_t)
                    or (d.get("field") == "hp" and has_ai_melee_div_at_t)
                )
            )
            or _is_ai_wizard_displacement(d)
            or _is_seg_gt0_route_budget_contention(d)
            or (
                # When a rival AI actor diverges on first_tick (e.g. OwnerBrain issuing
                # beh=3 AttackTarget) and skips/changes shared 0x006e1ac8 FindTarget
                # (0x0051674a) or IdleFidget (0x0050dbee) draws, higher-slot actors
                # ticked later on that same tick inherit the shifted tie-break PRNG
                # (targetSlot or idle-fidget action 1 <-> 6; e.g. Medieval_R10 sav66).
                has_ai_shared_prng_cascade_at_t
                and d.get("category") == "actor"
                and (
                    (d.get("field") == "targetSlot" and "0x0051674a" in prng_div_callers_at_t)
                    or (
                        d.get("field") == "action"
                        and "0x0050dbee" in prng_div_callers_at_t
                        and d.get("wine") in (1, 6)
                        and d.get("native") in (1, 6)
                    )
                )
            )
            or (
                d.get("category") == "status_timer"
                and int((d.get("actor") or {}).get("owner", -1)) in ai_wizard_owners
                and has_effect_div_at_t
            )
            or (
                d.get("category") == "effect"
                and d.get("field") == "activeSpellIds"
                and (has_ai_spell_cast_at_t or has_ai_actor_div_at_t)
            )
            or (
                # When a rival AI wizard casts an immediate-impact spell on first_tick
                # (divergent AI manaFp8 + activeSpellIds on the same tick), target HP
                # change on that exact tick is a direct consequence of the rival AI cast
                # (e.g. Medieval_R3 seg 1 t=541 rival wizard casting spell 73).
                has_ai_spell_cast_at_t
                and has_effect_div_at_t
                and d.get("category") == "actor"
                and d.get("field") == "hp"
            )
            or (
                # When rival AI wizards issue moves on first_tick and exhaust Chaos.exe's
                # shared per-tick A* route budget (wine action=15 or native action=15),
                # neutral/other non-player actors queued later on the same tick also yield
                # in action=15 (and delay takeoff airborne) in the same direction while
                # keeping exact behavior/cell/fine (e.g. Medieval R2, Medieval R5).
                d.get("category") == "actor"
                and int((d.get("actor") or {}).get("owner", -1)) not in player_wizard_owners
                and (
                    (
                        has_wine_ai_route_budget_contention
                        and (
                            (d.get("field") == "action" and d.get("wine") == 15 and d.get("native") == 2)
                            or (d.get("field") == "airborne" and d.get("wine") is False and d.get("native") is True)
                        )
                    )
                    or (
                        has_native_ai_route_budget_contention
                        and (
                            (d.get("field") == "action" and d.get("wine") == 2 and d.get("native") == 15)
                            or (d.get("field") == "airborne" and d.get("wine") is True and d.get("native") is False)
                        )
                    )
                )
            )
            or _is_cbrain_command_evt_only(d)
            or (
                d.get("category") == "prng"
                and (
                    str(d.get("wineInstance", "")).lower() == "0x006a29d8"
                    or has_ai_actor_div_at_t
                    or (
                        (ai_wiz_anim_at_t or ai_nonplayer_idle_anim_at_t)
                        and (
                            set(d.get("wineCallers") or []).issubset(ai_idle_callers)
                            or (
                                not non_prng_divs_at_t
                                and d.get("field") == "drawCount"
                                and isinstance(d.get("wine"), int)
                                and isinstance(d.get("native"), int)
                                and 0 < (d["wine"] - d["native"]) <= ai_idle_prng_draws_at_t
                            )
                        )
                    )
                    or (
                        (
                            native_nonplayer_idle_anim_at_t
                            or (continuous_sav_reanchor and cbrain_goal_prng_present and ai_wiz_idle_at_t)
                        )
                        and not non_prng_divs_at_t
                        and d.get("field") == "drawCount"
                        and isinstance(d.get("wine"), int)
                        and isinstance(d.get("native"), int)
                        and 0 < (d["native"] - d["wine"]) <= 2
                    )
                )
            )
            or (
                d.get("category") == "terrain_delta"
                and has_ai_actor_div_at_t
            )
            for d in first_divs_at_t
        )
        if ai_prng_present and all_enemy_ai_fields:
            status = "AI_DRIFT_ONLY"

        # Continuous-segment (seg > 0) unserialized PE32 .sav runtime fields:
        # Wine continues running from live RAM across periodic save checkpoints,
        # while Native reloads from the .sav file where Chaos.exe omits two
        # transient sub-second fields:
        #   1. Creature::Save (0x00525d5f -> 0x00525d8b) skips creature+0x6b0
        #      (recent6b0, +50/256 melee targetResponse for 25t after a hit).
        #   2. Anim::Save (0x00465180) skips anim+0x10 (elapsed sub-frame wait
        #      counter on SET_SPEED > 0 animations: ET 38 eatFood, ET 51 bow
        #      firing, and active action=8 animations).
        # Strictly gated to continuous_sav_reanchor=True (seg > 0 only, never seg == 0).
        if status == "FAIL" and continuous_sav_reanchor and first_divs_at_t:
            dt_from_sav = first_tick - base_tick
            has_prng_div_at_t = any(d.get("category") == "prng" for d in first_divs_at_t)
            wine_main_callers_at_t = {
                str(pd.get("callerVa", "")).lower()
                for pd in (wine_trace.get("prngDraws") or [])
                if int(pd.get("tick", -1)) == first_tick
                and str(pd.get("instance", "")).lower() == "0x006e1ac8"
            }
            # 1. Creature::Save unserialized +0x6b0 (recent6b0): exact PRNG match on
            #    first_tick with melee damage roll 0x0050c5fc and wine.hp < native.hp.
            unserialized_recent6b0 = (
                dt_from_sav <= 30
                and not has_prng_div_at_t
                and "0x0050c5fc" in wine_main_callers_at_t
                and all(
                    d.get("category") == "actor"
                    and d.get("field") == "hp"
                    and isinstance(d.get("wine"), int)
                    and isinstance(d.get("native"), int)
                    and d["wine"] < d["native"]
                    for d in first_divs_at_t
                )
            )
            # 2a. Anim::Save unserialized +0x10 (elapsed) on ET 38 eatFood bite:
            #     exact PRNG match, Wine plays 0x00498367 eat/drink SFX (1027/1028),
            #     and only actor.hp diverges with wine > native.
            wine_eatfood_at_t = any(
                int(s3.get("tick", -1)) == first_tick
                and int(s3.get("soundId", -1)) in (1027, 1028)
                and str(s3.get("callerVa", "")).lower() == "0x00498367"
                for s3 in (wine_trace.get("sounds3d") or [])
            )
            unserialized_eatfood_elapsed = (
                dt_from_sav <= 25
                and not has_prng_div_at_t
                and wine_eatfood_at_t
                and all(
                    d.get("category") == "actor"
                    and d.get("field") == "hp"
                    and isinstance(d.get("wine"), int)
                    and isinstance(d.get("native"), int)
                    and d["wine"] > d["native"]
                    for d in first_divs_at_t
                )
            )
            # 2b. Anim::Save unserialized +0x10 (elapsed) on ET 51 Scythian Bow firing:
            #     within 10t of save, Wine fires 0x00491f3e earlier than Anim::Load (elapsed=0).
            unserialized_et51_elapsed = (
                dt_from_sav <= 10
                and all(
                    d.get("category") == "prng"
                    and d.get("field") == "drawCount"
                    and isinstance(d.get("wine"), int)
                    and isinstance(d.get("native"), int)
                    and d["wine"] > d["native"]
                    and "0x00491f3e" in {str(c).lower() for c in (d.get("wineCallers") or [])}
                    for d in first_divs_at_t
                )
            )
            # 2c. Anim::Save unserialized +0x10 (elapsed) on active action=8 animation:
            #     actor was already in action=8 at base_tick and finishes into walk
            #     (0x005115c2, action 8 -> 2) earlier in Wine than after Anim::Load.
            base_action_by_slot = {
                int(c.get("slot", -1)): int(c.get("action", -1))
                for s in snaps_up_to_t
                if int(s.get("tick", -1)) == base_tick
                for c in (s.get("creatures") or [])
            }
            wine_walkstart_slots_at_t = {
                int(a.get("slot", -1))
                for a in (wine_trace.get("animSequences") or [])
                if int(a.get("tick", -1)) == first_tick
                and str(a.get("callerVa", "")).lower() == "0x005115c2"
            }
            unserialized_action8_elapsed = (
                dt_from_sav <= 25
                and not has_prng_div_at_t
                and all(
                    d.get("category") == "actor"
                    and d.get("field") == "action"
                    and d.get("wine") == 2
                    and d.get("native") == 8
                    and base_action_by_slot.get(int((d.get("actor") or {}).get("wineSlot", -1))) == 8
                    and int((d.get("actor") or {}).get("wineSlot", -1)) in wine_walkstart_slots_at_t
                    for d in first_divs_at_t
                )
            )
            if (
                unserialized_recent6b0
                or unserialized_eatfood_elapsed
                or unserialized_et51_elapsed
                or unserialized_action8_elapsed
            ):
                status = "AI_DRIFT_ONLY"

    return {
        "status": status,
        "firstDivergingTick": first_tick,
        "lockedTicks": locked_ticks,
        "firstDivergence": fd,
        "firstStateDivergence": diff_res.get("firstStateDivergence"),
        "firstPrngDivergence": diff_res.get("firstPrngDivergence"),
        "firstEvtDivergence": diff_res.get("firstEvtDivergence"),
        "firstWorldDeltaDivergence": diff_res.get("firstWorldDeltaDivergence"),
        "totalDivergences": diff_res.get("totalDivergences", 0),
        "winePrngDraws": diff_res.get("winePrngDrawsTotal", 0),
        "nativePrngDraws": diff_res.get("nativePrngDrawsTotal", 0),
    }


def frame_pair_mae_world(png_a: Path, png_b: Path) -> float:
    """World-only MAE between two consecutive PNG frames (HUD masked)."""
    with Image.open(png_a) as ia_raw, Image.open(png_b) as ib_raw:
        ia = ia_raw.convert("RGB")
        ib = ib_raw.convert("RGB")
        if ia.size != ib.size:
            ib = ib.resize(ia.size, Image.Resampling.NEAREST)
        w, h = ia.size
        ba = ia.tobytes()
        bb = ib.tobytes()
        total_abs = 0
        px = 0
        for y in range(h):
            off = y * w * 3
            for x in range(w):
                if visual_diff._in_chaos_hud_region(x, y, w, h):
                    continue
                i = off + x * 3
                total_abs += abs(ba[i] - bb[i]) + abs(ba[i + 1] - bb[i + 1]) + abs(ba[i + 2] - bb[i + 2])
                px += 1
        return round(total_abs / (3.0 * max(1, px)), 3)


def grade_visual_frames(
    region_id_label: str,
    wine_captures: list[dict[str, Any]],
    native_meta_by_tag: dict[int, dict[str, Any]],
    schedule: list[tuple[int, int, str]],
    triptych_dir: Path,
    *,
    keep_all_triptychs: bool = False,
    ai_drift_start_tick: int | None = None,
) -> dict[str, Any]:
    """Dimension 3: opening + 5-frame motion strip metrics, flicker check, triptychs."""
    label_by_tag = {tag: lbl for _, tag, lbl in schedule}
    frames_out: list[dict[str, Any]] = []
    outlier_reasons: list[str] = []
    opening_bias: float | None = None

    sorted_caps = sorted(wine_captures, key=lambda c: int(c["tag"]))
    for cap in sorted_caps:
        tag = int(cap["tag"])
        label = label_by_tag.get(tag, f"tag_{tag}")
        wine_png = Path(cap["viewportPng"])
        nmeta = native_meta_by_tag.get(tag)
        if nmeta is None:
            outlier_reasons.append(f"tag {tag} missing native capture")
            continue
        native_png = Path(nmeta["viewportPng"])
        trip_path = triptych_dir / f"{region_id_label}_t{tag}_{label}.png"
        m = visual_diff.analyze_frame_pair(
            wine_png,
            native_png,
            trip_path,
            title=f"{region_id_label}/{label}",
            camera=cap["camera"],
            native_meta=nmeta,
        )
        max_bias = max(abs(x) for x in m["colorBiasRgb"])
        if tag == 1:
            opening_bias = max_bias
        black_diff = abs(float(m["nativeBlackFrac"]) - float(m["wineBlackFrac"]))
        ssim_val = float(m.get("ssim", 0.0))
        rendered_tick = int(cap["renderedTick"])
        # Post-AI-drift motion-strip frames (e.g. Greek_R7 t=92..96 where Lucan's
        # AI-drifted Bats fly onto Z=14 roofs under CanView=True) can shift regional
        # FOW shroud brightness by ~15-20 RGB while keeping opening palette exact
        # (opening_bias <= 6) and geometry/SSIM >= 0.88. Keep strict <= 14.0 on all
        # opening/locked frames and whenever SSIM/black/opening checks do not hold.
        ai_fow_bias_ok = (
            tag >= 2
            and ai_drift_start_tick is not None
            and rendered_tick > ai_drift_start_tick
            and opening_bias is not None
            and opening_bias <= 6.0
            and ssim_val >= 0.88
            and black_diff <= 0.05
        )
        bias_limit = 22.0 if ai_fow_bias_ok else 14.0
        frame_flags: list[str] = []
        if float(m["maeRgb"]) > 22.0:
            frame_flags.append(f"MAE={m['maeRgb']:.2f}>22")
        if max_bias > bias_limit:
            frame_flags.append(f"RGBBias={max_bias:.2f}>{bias_limit:.0f}")
        if black_diff > 0.15:
            frame_flags.append(f"BlackDelta={black_diff:.3f}>0.15")
        if frame_flags:
            outlier_reasons.append(f"{label}({', '.join(frame_flags)})")
        elif not keep_all_triptychs and trip_path.exists():
            trip_path.unlink(missing_ok=True)
            m["triptychPng"] = None

        frames_out.append({
            "tag": tag,
            "label": label,
            "renderedTick": cap["renderedTick"],
            "metrics": m,
            "flags": frame_flags,
        })

    # 5-frame motion strip stability check (tags 2..6)
    strip_caps = [c for c in sorted_caps if 2 <= int(c["tag"]) <= 6 and int(c["tag"]) in native_meta_by_tag]
    native_step_maes: list[float] = []
    wine_step_maes: list[float] = []
    for a, b in zip(strip_caps, strip_caps[1:]):
        ta, tb = int(a["tag"]), int(b["tag"])
        n_mae = frame_pair_mae_world(
            Path(native_meta_by_tag[ta]["viewportPng"]),
            Path(native_meta_by_tag[tb]["viewportPng"]),
        )
        w_mae = frame_pair_mae_world(Path(a["viewportPng"]), Path(b["viewportPng"]))
        native_step_maes.append(n_mae)
        wine_step_maes.append(w_mae)

    flicker_spikes: list[dict[str, Any]] = []
    speech_scroll_pairs: list[dict[str, Any]] = []
    for i, (n_mae, w_mae) in enumerate(zip(native_step_maes, wine_step_maes)):
        if n_mae > max(12.0, w_mae * 2.5 + 6.0):
            ca = strip_caps[i]["camera"]
            cb = strip_caps[i + 1]["camera"]
            cam_moved = (
                ca.get("column") != cb.get("column")
                or ca.get("row") != cb.get("row")
                or ca.get("tileZ") != cb.get("tileZ")
                or ca.get("offX") != cb.get("offX")
                or ca.get("offY") != cb.get("offY")
                or ca.get("offZ") != cb.get("offZ")
            )
            speech_pan = (int(ca.get("speechActive", 0)) != 0 or int(cb.get("speechActive", 0)) != 0) and cam_moved
            rec = {
                "pair": [i, i + 1],
                "nativeStepMae": n_mae,
                "wineStepMae": w_mae,
                "speechCameraScroll": speech_pan,
            }
            if speech_pan:
                speech_scroll_pairs.append(rec)
            else:
                flicker_spikes.append(rec)
    if flicker_spikes:
        outlier_reasons.append(f"motion_strip_flicker({flicker_spikes})")

    maes = [float(f["metrics"]["maeRgb"]) for f in frames_out]
    ssims = [float(f["metrics"]["ssim"]) for f in frames_out]
    return {
        "status": "PASS" if not outlier_reasons else "OUTLIER",
        "frameCount": len(frames_out),
        "openingMaeRgb": maes[0] if maes else None,
        "meanMaeRgb": round(sum(maes) / len(maes), 3) if maes else None,
        "maxMaeRgb": round(max(maes), 3) if maes else None,
        "minSsim": round(min(ssims), 4) if ssims else None,
        "nativeStripStepMaes": native_step_maes,
        "wineStripStepMaes": wine_step_maes,
        "flickerSpikes": flicker_spikes,
        "outlierReasons": outlier_reasons,
        "frames": frames_out,
    }


def grade_live_audio(
    wine_trace: dict[str, Any],
    native_audio: dict[str, Any],
    group_map: dict[int, int],
    base_tick: int,
    locked_end_tick: int,
) -> dict[str, Any]:
    """Dimension 4: live PureNativeBattleAudio vs Wine PlaySound* + PCM health."""
    pcm = native_audio.get("pcmHealth") or {}
    hard_failures: list[str] = []

    nan_count = int(pcm.get("nanCount", 0))
    peak_abs = float(pcm.get("peakAbs", 0.0))
    clipped_samples = int(pcm.get("clippedSamples", 0))
    lingering_loops = int(pcm.get("lingeringLoopVoicesAfterEnd", 0))
    max_active_voices = int(pcm.get("maxActiveVoices", 0))

    if nan_count > 0:
        hard_failures.append(f"nanCount={nan_count}")
    if peak_abs > 0.99:
        hard_failures.append(f"clipping peakAbs={peak_abs:.4f} (samples={clipped_samples})")
    if lingering_loops > 0:
        hard_failures.append(f"lingeringLoopVoicesAfterEnd={lingering_loops}")

    # Collect Wine high-signal spell-cast sounds within locked window [base_tick+1, locked_end_tick]
    w_spell_events: list[tuple[int, int, int]] = []  # (tick, spellId, canonSoundId)
    for ev in wine_trace.get("spellSounds") or []:
        t = int(ev.get("tick", 0))
        if t < base_tick + 1 or t > locked_end_tick:
            continue
        sp = int(ev.get("spellId", 0))
        raw_sid = PE32_SPELL_CAST_SOUND_ID.get(sp, 0)
        if raw_sid > 0:
            w_spell_events.append((t, sp, canonical_sound_id(raw_sid, group_map)))

    # Collect Wine 3D gameplay/spell/artifact sounds (>= 700 or creature ranged cast)
    w_s3d_events: list[tuple[int, int]] = []
    for ev in wine_trace.get("sounds3d") or []:
        t = int(ev.get("tick", 0))
        if t < base_tick + 1 or t > locked_end_tick:
            continue
        sid = int(ev.get("soundId", 0))
        if sid > 0:
            w_s3d_events.append((t, canonical_sound_id(sid, group_map)))

    # Native played sounds from live PureNativeBattleAudio -> SoundCatalogPlayer callback
    n_events_raw = native_audio.get("events") or []
    n_by_canon_ticks: dict[int, list[int]] = {}
    n_locked_count = 0
    for ev in n_events_raw:
        t = int(ev.get("tick", 0))
        if t < base_tick + 1 or t > locked_end_tick + 2:
            continue
        n_locked_count += 1
        sid = int(ev.get("soundId", 0))
        cid = int(ev.get("concreteSoundId", 0))
        for raw_id in (sid, cid):
            if raw_id > 0:
                c = canonical_sound_id(raw_id, group_map)
                n_by_canon_ticks.setdefault(c, []).append(t)

    # Verify every Wine spell-cast sound has a matching Native played sound within +/-2 ticks
    missing_spell_sounds: list[dict[str, Any]] = []
    for t, sp, canon_sid in w_spell_events:
        cand_ticks = n_by_canon_ticks.get(canon_sid, [])
        # Also accept 726 (Summon creature) for summon spells 1..23 if catalog mapped summon -> 726
        alt_ticks = n_by_canon_ticks.get(canonical_sound_id(726, group_map), []) if 1 <= sp <= 23 else []
        matched = any(abs(nt - t) <= 2 for nt in cand_ticks) or any(abs(nt - t) <= 2 for nt in alt_ticks)
        if not matched:
            missing_spell_sounds.append({"tick": t, "spellId": sp, "expectedSoundId": canon_sid})

    if missing_spell_sounds:
        hard_failures.append(f"missingSpellSounds={len(missing_spell_sounds)}")

    # Summary overlap stats across all 3D sounds in locked window
    w_s3d_set = {s for _, s in w_s3d_events}
    n_all_set = set(n_by_canon_ticks.keys())
    matched_3d = sorted(w_s3d_set & n_all_set)
    missing_3d = sorted(w_s3d_set - n_all_set)

    return {
        "status": "PASS" if not hard_failures else "FAIL",
        "hardFailures": hard_failures,
        "lockedEndTick": locked_end_tick,
        "nativeEventsInLockedWindow": n_locked_count,
        "nativeEventsTotal": len(n_events_raw),
        "wineSpellSoundsInWindow": len(w_spell_events),
        "missingSpellSounds": missing_spell_sounds[:20],
        "wine3dUniqueInWindow": len(w_s3d_set),
        "matched3dUnique": len(matched_3d),
        "missing3dUnique": missing_3d[:25],
        "pcmHealth": {
            "ticksMixed": int(pcm.get("ticksMixed", 0)),
            "nonZeroSamples": int(pcm.get("nonZeroSamples", 0)),
            "nanCount": nan_count,
            "peakAbs": round(peak_abs, 5),
            "clippedSamples": clipped_samples,
            "maxActiveVoices": max_active_voices,
            "lingeringLoopVoicesAfterEnd": lingering_loops,
        },
    }


def process_one_region(
    realm: str,
    region_id: int,
    *,
    install_dir: Path,
    milestone_sav_dir: Path,
    sav_corpus_dir: Path,
    out_dir: Path,
    bot_bin: Path,
    dump_bin: Path,
    visual_bin: Path | None,
    gl_session: PrivateKwinGlSession | None,
    group_map: dict[int, int],
    max_ticks: int,
    seed: int,
    skip_wine: bool,
    keep_all_triptychs: bool,
    dim2_only: bool = False,
) -> dict[str, Any]:
    t0 = time.monotonic()
    rk = region_key(realm, region_id)
    rdir = (out_dir / rk).resolve()
    rdir.mkdir(parents=True, exist_ok=True)
    triptych_dir = (out_dir / "triptychs").resolve()
    triptych_dir.mkdir(parents=True, exist_ok=True)

    sav_path, manifest = resolve_sav_anchor(realm, region_id, milestone_sav_dir, sav_corpus_dir)
    difficulty = int(manifest.get("difficulty", 0 if (realm == "Celtic" and region_id == 9) else 1))

    # 1. Generate bot command tape from frozen .sav anchor
    tape_raw_path = rdir / "tape_raw.txt"
    bot_cmd = [
        str(bot_bin),
        str(install_dir),
        "--realm", realm,
        "--region", str(region_id),
        "--difficulty", str(difficulty),
        "--load-sav", str(sav_path),
        "--reseed", str(seed),
        "--strict-pe32",
        "--max-ticks", str(max_ticks),
        "--dump-oracle-script", str(tape_raw_path),
        "--quiet",
    ]
    bot_res = subprocess.run(bot_cmd, capture_output=True, text=True)
    if bot_res.returncode != 0 or not tape_raw_path.is_file():
        raise RuntimeError(
            f"[{rk}] bot tape generation failed (rc={bot_res.returncode}):\n"
            f"STDOUT:\n{bot_res.stdout}\nSTDERR:\n{bot_res.stderr}"
        )
    m_base = re.search(r"baseTick=(\d+)", bot_res.stdout)
    if m_base:
        base_tick = int(m_base.group(1))
    else:
        ms_list = manifest.get("milestones") or []
        base_tick = int(ms_list[0].get("actualSaveTick", 25)) if ms_list else 25

    tape_raw_text = tape_raw_path.read_text(encoding="ascii")
    schedule, t_act = build_capture_schedule(tape_raw_text, base_tick, max_ticks)
    tape_wine_text = merge_capture_commands(tape_raw_text, schedule)
    (rdir / "tape_wine.txt").write_text(tape_wine_text, encoding="ascii")

    # 2. Run live Wine Chaos.exe loading frozen .sav + executing tape (+ captures unless dim2_only)
    wine_trace_path = rdir / "wine_trace.json"
    wine_caps_dir = rdir / "wine_caps"
    wine_caps_meta_path = rdir / "wine_captures.json"
    if skip_wine and wine_trace_path.is_file() and (dim2_only or wine_caps_meta_path.is_file()):
        wine_trace = json.loads(wine_trace_path.read_text(encoding="utf-8"))
        wine_captures = json.loads(wine_caps_meta_path.read_text(encoding="utf-8")) if wine_caps_meta_path.is_file() else []
    else:
        if not dim2_only:
            wine_caps_dir.mkdir(parents=True, exist_ok=True)
        wine_trace = oracle_v4.run_wine_pe32_headless(
            name=f"tc37_{rk}",
            realm=realm,
            region_id=region_id,
            difficulty=difficulty,
            prng_seed=None,
            log_prng=True,
            command_script=tape_raw_text if dim2_only else tape_wine_text,
            auto_dismiss_dialogue=True,
            load_sav_path=sav_path,
            capture_dir=None if dim2_only else wine_caps_dir,
            stop_tick=base_tick + max_ticks + 2,
            timeout_s=150,
        )
        wine_captures = wine_trace.get("visualCaptures") or []
        wine_trace_path.write_text(json.dumps(wine_trace), encoding="utf-8")
        if not dim2_only:
            wine_caps_meta_path.write_text(json.dumps(wine_captures, indent=2) + "\n", encoding="utf-8")

    # 3. Native Pass 1: Sim + PRNG micro-diff
    # When Wine hit a SpeechBox pause on command tick T (worldTicks repeated T >= 2
    # frames), Chaos.exe's NetClient drained 1 frame of its 2-tick input delay during
    # the pause so the command executed at T+1 instead of T+2. Align Native's tape
    # tick by -1 for those SpeechBox-paused commands so both engines execute on T+1.
    wt_counts: dict[int, int] = {}
    for wt in wine_trace.get("worldTicks") or []:
        tk = int(wt.get("tick", -1))
        wt_counts[tk] = wt_counts.get(tk, 0) + 1
    native_tape_lines: list[str] = []
    for raw_line in tape_raw_text.splitlines():
        s = raw_line.strip()
        if not s or s.startswith("#"):
            native_tape_lines.append(raw_line)
            continue
        parts = s.split()
        if len(parts) >= 2 and parts[0] not in ("reseed", "iface", "iface_evt", "give_item", "save"):
            try:
                ct = int(parts[1])
                if ct > base_tick and wt_counts.get(ct, 0) >= 2:
                    parts[1] = str(ct - 1)
                    native_tape_lines.append(" ".join(parts))
                    continue
            except ValueError:
                pass
        native_tape_lines.append(raw_line)
    native_tape_text = "\n".join(native_tape_lines) + "\n"
    native_tape_path = rdir / "tape_native.txt"
    native_tape_path.write_text(native_tape_text, encoding="ascii")

    native_trace = oracle_v4.run_native_micro_diff(
        clean_dir=install_dir,
        dump_bin=dump_bin,
        realm=realm,
        region_id=region_id,
        difficulty=difficulty,
        seed=seed,
        ticks=base_tick + max_ticks,
        command_delay_ticks=2,
        command_script=native_tape_text,
        sav_path=sav_path,
        sav_base_tick=base_tick,
    )
    (rdir / "native_micro.json").write_text(json.dumps(native_trace), encoding="utf-8")

    # 4. Native Pass 2: Camera-locked Apple M1 OpenGL Visual + Live PureNativeBattleAudio
    native_meta_by_tag: dict[int, dict[str, Any]] = {}
    native_audio: dict[str, Any] = {}
    if not dim2_only:
        assert visual_bin is not None and gl_session is not None
        native_caps_dir = rdir / "native_caps"
        native_caps_dir.mkdir(parents=True, exist_ok=True)
        cap_file = rdir / "captures.txt"
        cap_lines: list[str] = []
        # Chaos.exe pauses/defers main-world camera scroll on the framebuffer while a
        # speech box is active (speechActive != 0) even though 0x00689930 already holds
        # the speech-target camera. When Wine's framebuffer stays frozen against the
        # previous capture during speechActive != 0, pass the frozen rendered camera to
        # Native so both sides render the exact same viewport instead of false-panning.
        last_rendered_cam: dict[str, Any] | None = None
        prev_wine_png: Path | None = None
        for cap in wine_captures:
            cm = dict(cap["camera"])
            cur_wine_png = Path(cap["viewportPng"])
            if (
                int(cm.get("speechActive", 0)) != 0
                and last_rendered_cam is not None
                and prev_wine_png is not None
                and prev_wine_png.is_file()
                and cur_wine_png.is_file()
            ):
                cam_changed = any(
                    cm.get(k) != last_rendered_cam.get(k)
                    for k in ("view", "column", "row", "tileZ", "offX", "offY", "offZ")
                )
                if cam_changed and frame_pair_mae_world(prev_wine_png, cur_wine_png) < 3.0:
                    for k in ("view", "column", "row", "tileZ", "offX", "offY", "offZ"):
                        cm[k] = last_rendered_cam[k]
            last_rendered_cam = cm
            prev_wine_png = cur_wine_png
            cap_lines.append(
                " ".join(
                    str(int(cm.get(k, 0)))
                    for k in (
                        "tag", "renderedTick", "viewLeft", "viewTop", "viewRight", "viewBottom",
                        "view", "column", "row", "tileZ", "offX", "offY", "offZ",
                        "viewW", "viewH", "cutLevel", "cutMode", "detailLevel",
                    )
                )
            )
        if not cap_lines:
            raise RuntimeError(f"[{rk}] Wine run produced 0 visual captures")
        cap_file.write_text("\n".join(cap_lines) + "\n", encoding="ascii")

        audio_trace_path = rdir / "native_audio.json"
        vis_cmd = [
            str(visual_bin),
            "--install", str(install_dir),
            "--realm", realm,
            "--region", str(region_id),
            "--difficulty", str(difficulty),
            "--seed", str(seed),
            "--sav", str(sav_path),
            "--sav-base-tick", str(base_tick),
            "--max-ticks", str(base_tick + max_ticks),
            "--strict-pe32",
            "--commands", str(native_tape_path),
            "--captures-file", str(cap_file),
            "--out-dir", str(native_caps_dir),
            "--audio-trace", str(audio_trace_path),
        ]
        vis_res = gl_session.run_native_visual(vis_cmd)
        if vis_res.returncode != 0:
            raise RuntimeError(
                f"[{rk}] native-visual-parity-capture failed (rc={vis_res.returncode}):\n"
                f"STDOUT:\n{vis_res.stdout}\nSTDERR:\n{vis_res.stderr}"
            )
        for cap in wine_captures:
            tag = int(cap["tag"])
            native_meta_by_tag[tag] = json.loads((native_caps_dir / f"native_{tag}.json").read_text(encoding="utf-8"))
        native_audio = json.loads(audio_trace_path.read_text(encoding="utf-8"))

    # 5. Grade dimensions
    sim_diff = micro_diff.diff_micro_traces(
        wine_trace,
        native_trace,
        min_tick=base_tick,
        delta_min_tick=base_tick + 1,
        max_ticks=base_tick + max_ticks,
        compare_prng=True,
        compare_fine=True,
        compare_status_timers=True,
        compare_world_summary=True,
        compare_spell_sounds=False,
        compare_sounds_3d=False,
        compare_effects=True,
        compare_world_deltas=True,
        compare_inventory=True,
        compare_evt=True,
    )
    dim2 = classify_sim_prng_diff(wine_trace, sim_diff, base_tick, max_ticks)
    first_prng = sim_diff.get("firstPrngDivergence")
    prng_cutoff = int(first_prng["tick"]) - 1 if first_prng else (base_tick + max_ticks)
    first_div_tick = dim2.get("firstDivergingTick")
    audio_locked_cutoff = (
        int(first_div_tick) - 1 if first_div_tick is not None else (base_tick + max_ticks)
    )
    dim1 = grade_command_acceptance(wine_trace, native_trace, prng_cutoff)
    if dim2_only:
        dim3 = {
            "status": "SKIP",
            "frameCount": 0,
            "openingMaeRgb": None,
            "meanMaeRgb": None,
            "maxMaeRgb": None,
            "minSsim": None,
            "nativeStripStepMaes": [],
            "wineStripStepMaes": [],
            "flickerSpikes": [],
            "outlierReasons": [],
            "frames": [],
        }
        dim4 = {
            "status": "SKIP",
            "pcmHealth": {
                "nanCount": 0,
                "peakAbs": 0.0,
                "clippedSamples": 0,
                "maxActiveVoices": 0,
                "lingeringLoopVoicesAfterEnd": 0,
            },
        }
        overall_ok = dim1["status"] == "PASS" and dim2["status"] in ("PASS", "AI_DRIFT_ONLY")
    else:
        dim3 = grade_visual_frames(
            rk,
            wine_captures,
            native_meta_by_tag,
            schedule,
            triptych_dir,
            keep_all_triptychs=keep_all_triptychs,
            ai_drift_start_tick=(
                int(first_div_tick)
                if dim2.get("status") == "AI_DRIFT_ONLY" and first_div_tick is not None
                else None
            ),
        )
        dim4 = grade_live_audio(
            wine_trace,
            native_audio,
            group_map,
            base_tick,
            audio_locked_cutoff,
        )
        overall_ok = (
            dim1["status"] == "PASS"
            and dim2["status"] in ("PASS", "AI_DRIFT_ONLY")
            and dim3["status"] == "PASS"
            and dim4["status"] == "PASS"
        )
    wall_s = round(time.monotonic() - t0, 2)
    row = {
        "region": rk,
        "realm": realm,
        "regionId": region_id,
        "difficulty": difficulty,
        "savPath": str(sav_path),
        "baseTick": base_tick,
        "maxTicks": max_ticks,
        "tAct": t_act,
        "wallSeconds": wall_s,
        "overall": "PASS" if overall_ok else "FLAGGED",
        "dim1_commandAcceptance": dim1,
        "dim2_simPrng": dim2,
        "dim3_visualMotion": dim3,
        "dim4_liveAudioPcm": dim4,
    }
    (rdir / "region_result.json").write_text(json.dumps(row, indent=2) + "\n", encoding="utf-8")
    return row


def write_markdown_report(summary: dict[str, Any], path: Path) -> None:
    lines: list[str] = [
        "# 37-Region Triple-Check Parity Report",
        "",
        f"- **OpenGL Renderer:** `{summary['glRenderer']}` (accelerated={summary['glAccelerated']}, direct={summary['glDirect']})",
        f"- **Regions Run:** {summary['regionCount']} | **Overall PASS:** {summary['overallPassCount']}/{summary['regionCount']}",
        f"- **Dim 1 (Command Acceptance):** {summary['dim1Pass']}/{summary['regionCount']}",
        f"- **Dim 2 (Sim & 0x006e1ac8 PRNG):** {summary['dim2Exact']} exact, {summary['dim2AiDrift']} AI_DRIFT_ONLY, {summary['dim2Fail']} FAIL",
        f"- **Dim 3 (Visual Colors & Motion Strip):** {summary['dim3Pass']}/{summary['regionCount']} PASS ({summary['dim3Outlier']} outliers)",
        f"- **Dim 4 (Live Audio & PCM Health):** {summary['dim4Pass']}/{summary['regionCount']} PASS",
        "",
        "| Region | Base | D1 Cmds | D2 Sim/PRNG | Locked | D3 Visual MAE (Open/Max) | Strip Flicker | D4 Audio/PCM | Wall |",
        "| --- | ---: | --- | --- | ---: | --- | --- | --- | ---: |",
    ]
    for r in summary["regions"]:
        if "error" in r:
            lines.append(f"| {r['region']} | - | ERROR | `{r['error'][:80]}` | - | - | - | - | - |")
            continue
        d1 = r["dim1_commandAcceptance"]
        d2 = r["dim2_simPrng"]
        d3 = r["dim3_visualMotion"]
        d4 = r["dim4_liveAudioPcm"]
        d2_s = d2["status"]
        if d2["firstDivergingTick"] is not None:
            fd = d2.get("firstDivergence") or {}
            d2_s += f" @t{d2['firstDivergingTick']} ({fd.get('category','')}.{fd.get('field','')})"
        vis_s = f"{d3['status']} ({d3['openingMaeRgb']}/{d3['maxMaeRgb']})"
        flick_s = "OK" if not d3["flickerSpikes"] else f"SPIKE({len(d3['flickerSpikes'])})"
        pcm = d4["pcmHealth"]
        aud_s = f"{d4['status']} (pk={pcm['peakAbs']:.2f},v={pcm['maxActiveVoices']},L={pcm['lingeringLoopVoicesAfterEnd']})"
        lines.append(
            f"| {r['region']} | {r['baseTick']} | {d1['status']} ({d1['comparedCount']}) | "
            f"{d2_s} | {d2['lockedTicks']}/{r['maxTicks']} | {vis_s} | {flick_s} | {aud_s} | {r['wallSeconds']}s |"
        )
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--regions", default="all", help="Comma list (e.g. Celtic:1,Greek:6,Medieval:14) or 'all'")
    ap.add_argument("--milestone-sav-dir", type=Path, default=None)
    ap.add_argument("--sav-corpus", type=Path, default=None)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--workers", type=int, default=2, help="Parallel Wine workers (1..2, default 2)")
    ap.add_argument("--max-ticks", type=int, default=220)
    ap.add_argument("--seed", type=int, default=18)
    ap.add_argument("--bot-bin", type=Path, default=None)
    ap.add_argument("--dump-bin", type=Path, default=None)
    ap.add_argument("--visual-bin", type=Path, default=None)
    ap.add_argument("--skip-wine", action="store_true")
    ap.add_argument("--dim2-only", action="store_true", help="Skip Dim 3/4 OpenGL/audio capture; run Dim 1 + Dim 2 sim/PRNG diff only")
    ap.add_argument("--keep-all-triptychs", action="store_true")
    ap.add_argument("--software-gl", action="store_true")
    args = ap.parse_args(argv)

    main_repo = oracle_v4.find_main_repo()
    install_dir = oracle_v4.resolve_media_dir(None, "game-clean")
    milestone_sav_dir = (args.milestone_sav_dir or (main_repo / "working/milestone-sav")).resolve()
    sav_corpus_dir = (args.sav_corpus or (main_repo / "working/triple-check-37/sav-corpus")).resolve()

    bot_bin = resolve_binary(
        args.bot_bin,
        [
            REPO / "working/build/rel-enc/native-campaign-37region-completion-test",
            REPO / "working/build/native-encounter/native-campaign-37region-completion-test",
            main_repo / "working/build/native-encounter/native-campaign-37region-completion-test",
        ],
        "native-campaign-37region-completion-test",
    )
    dump_bin = resolve_binary(
        args.dump_bin,
        [
            REPO / "working/build/rel-enc/native-pe32-parity-dump",
            REPO / "working/build/native-encounter/native-pe32-parity-dump",
            main_repo / "working/build/native-encounter/native-pe32-parity-dump",
        ],
        "native-pe32-parity-dump",
    )
    visual_bin = (
        None
        if args.dim2_only
        else resolve_binary(
            args.visual_bin,
            [
                REPO / "working/build/qt-shell/native-visual-parity-capture",
                main_repo / "working/build/qt-shell/native-visual-parity-capture",
            ],
            "native-visual-parity-capture",
        )
    )

    regions = parse_regions_arg(args.regions)
    workers = max(1, min(4 if args.skip_wine else 2, int(args.workers)))
    args.out.mkdir(parents=True, exist_ok=True)
    group_map = load_randomised_sound_groups(install_dir)

    gl_session: PrivateKwinGlSession | None = None
    if not args.dim2_only:
        gl_session = PrivateKwinGlSession(software_gl=args.software_gl)
        gl_session.start()
        print(
            f"[GL] Verified OpenGL session: display={gl_session.display} "
            f"renderer='{gl_session.glx_renderer}' accelerated={gl_session.glx_accelerated} "
            f"direct={gl_session.glx_direct}",
            flush=True,
        )

    results_by_key: dict[str, dict[str, Any]] = {}
    try:
        with ThreadPoolExecutor(max_workers=workers) as pool:
            fut_map = {
                pool.submit(
                    process_one_region,
                    realm,
                    rid,
                    install_dir=install_dir,
                    milestone_sav_dir=milestone_sav_dir,
                    sav_corpus_dir=sav_corpus_dir,
                    out_dir=args.out,
                    bot_bin=bot_bin,
                    dump_bin=dump_bin,
                    visual_bin=visual_bin,
                    gl_session=gl_session,
                    group_map=group_map,
                    max_ticks=args.max_ticks,
                    seed=args.seed,
                    skip_wine=args.skip_wine,
                    keep_all_triptychs=args.keep_all_triptychs,
                    dim2_only=args.dim2_only,
                ): (realm, rid)
                for realm, rid in regions
            }
            for fut in as_completed(fut_map):
                realm, rid = fut_map[fut]
                rk = region_key(realm, rid)
                try:
                    row = fut.result()
                    results_by_key[rk] = row
                    d1 = row["dim1_commandAcceptance"]
                    d2 = row["dim2_simPrng"]
                    d3 = row["dim3_visualMotion"]
                    d4 = row["dim4_liveAudioPcm"]
                    fd = d2.get("firstDivergence") or {}
                    fd_s = f" @t{d2['firstDivergingTick']}({fd.get('category','')}.{fd.get('field','')})" if d2.get("firstDivergingTick") is not None else ""
                    print(
                        f"[{row['overall']:7s}] {rk:12s} | base={row['baseTick']:3d} "
                        f"D1={d1['status']:4s}({d1['comparedCount']:2d}) "
                        f"D2={d2['status']:13s}(lock={d2['lockedTicks']:3d}/{row['maxTicks']}{fd_s}) "
                        f"D3={d3['status']:7s}(MAE={d3['openingMaeRgb']}/{d3['maxMaeRgb']}) "
                        f"D4={d4['status']:4s}(pk={d4['pcmHealth']['peakAbs']:.2f},L={d4['pcmHealth']['lingeringLoopVoicesAfterEnd']}) "
                        f"| {row['wallSeconds']}s",
                        flush=True,
                    )
                except Exception as exc:
                    results_by_key[rk] = {
                        "region": rk,
                        "realm": realm,
                        "regionId": rid,
                        "overall": "ERROR",
                        "error": str(exc),
                    }
                    print(f"[ERROR  ] {rk:12s} | {exc}", flush=True)
    finally:
        if gl_session is not None:
            gl_session.stop()

    ordered = [results_by_key[region_key(r, rid)] for r, rid in regions]
    summary = {
        "regionCount": len(ordered),
        "glRenderer": gl_session.glx_renderer if gl_session is not None else "skipped-dim2-only",
        "glAccelerated": gl_session.glx_accelerated if gl_session is not None else False,
        "glDirect": gl_session.glx_direct if gl_session is not None else False,
        "overallPassCount": sum(1 for r in ordered if r.get("overall") == "PASS"),
        "errorCount": sum(1 for r in ordered if r.get("overall") == "ERROR"),
        "dim1Pass": sum(1 for r in ordered if (r.get("dim1_commandAcceptance") or {}).get("status") == "PASS"),
        "dim2Exact": sum(1 for r in ordered if (r.get("dim2_simPrng") or {}).get("status") == "PASS"),
        "dim2AiDrift": sum(1 for r in ordered if (r.get("dim2_simPrng") or {}).get("status") == "AI_DRIFT_ONLY"),
        "dim2Fail": sum(1 for r in ordered if (r.get("dim2_simPrng") or {}).get("status") == "FAIL"),
        "dim3Pass": sum(1 for r in ordered if (r.get("dim3_visualMotion") or {}).get("status") == "PASS"),
        "dim3Outlier": sum(1 for r in ordered if (r.get("dim3_visualMotion") or {}).get("status") == "OUTLIER"),
        "dim4Pass": sum(1 for r in ordered if (r.get("dim4_liveAudioPcm") or {}).get("status") == "PASS"),
        "regions": ordered,
    }
    (args.out / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    write_markdown_report(summary, args.out / "report.md")
    print(
        f"\nTRIPLE-CHECK SUMMARY: {summary['overallPassCount']}/{summary['regionCount']} PASS "
        f"(D1={summary['dim1Pass']} D2={summary['dim2Exact']}exact/{summary['dim2AiDrift']}drift/{summary['dim2Fail']}fail "
        f"D3={summary['dim3Pass']}pass/{summary['dim3Outlier']}out D4={summary['dim4Pass']}pass err={summary['errorCount']})",
        flush=True,
    )
    print(f"Report: {args.out / 'report.md'}", flush=True)
    return 0 if summary["errorCount"] == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
