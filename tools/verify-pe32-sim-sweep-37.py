#!/usr/bin/env python3
"""Full 37-Region End-to-End Segmented Tick-by-Tick Simulation Parity Sweep.

Runs full campaign missions in headless Wine Chaos.exe (no OpenGL/KWin/Xvfb
frame capture overhead) with MnmOracle.dll v4 unbounded logging + periodic
`save <t> <slot> 10 1 <reseed>` re-anchor checkpoints (default every 500 ticks),
then diffs every segment `[actualSaveTick, nextSaveTick]` tick-by-tick against
Pure Native (`native-pe32-parity-dump --micro-diff`) across all simulation
channels (PRNG 0x006e1ac8, fine coords, HP/mana, status masks/timers, EVTs,
active effects, terrain/world-object deltas, inventory, and command acceptance).

Disk-optimized by design:
  - Keeps only compressed binary `oracle.bin.zst` (or `.gz`) + periodic `.sav`
    checkpoints (~250 MB across all 37 regions) for fast offline `--skip-wine`
    re-verification; never persists multi-GB JSON traces.
  - Supports `--prune-passing` (< 50 MB total) and enforces a free-disk safety
    floor before launching each region.

Usage:
  # Run a single long mission (e.g. Celtic_R8 or Greek_R9):
  python3 -B tools/verify-pe32-sim-sweep-37.py \
      --regions Celtic:8 --out working/sim-sweep-37/pilot

  # Offline re-check of all segments after a C++ fix (zero Wine):
  python3 -B tools/verify-pe32-sim-sweep-37.py \
      --regions Celtic:8 --out working/sim-sweep-37/pilot --skip-wine

  # Full 37-region sweep with resume:
  python3 -B tools/verify-pe32-sim-sweep-37.py \
      --out working/sim-sweep-37/full-37 --resume
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
from datetime import datetime
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time
from typing import Any

TOOLS_DIR = Path(__file__).resolve().parent
REPO = TOOLS_DIR.parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

import pe32_oracle_v4 as oracle_v4  # noqa: E402

micro_diff = oracle_v4.load_tool_module("verify_pe32_micro_diff", "tools/verify-pe32-micro-diff.py")
triple_check = oracle_v4.load_tool_module("verify_pe32_triple_check_37", "tools/verify-pe32-triple-check-37.py")

ALL_37_REGIONS: tuple[tuple[str, int], ...] = oracle_v4.ALL_CAMPAIGN_REGIONS


def free_disk_gib(path: Path) -> float:
    path.mkdir(parents=True, exist_ok=True)
    return shutil.disk_usage(path).free / (1024.0 ** 3)


def dir_size_mb(path: Path) -> float:
    total = 0
    if not path.exists():
        return 0.0
    for root, _, files in os.walk(path):
        for fn in files:
            try:
                total += (Path(root) / fn).stat().st_size
            except OSError:
                pass
    return round(total / (1024.0 * 1024.0), 2)


def region_key(realm: str, region_id: int) -> str:
    return f"{realm}_R{region_id}"


def parse_regions(regions_arg: str | None, realms_arg: list[str] | None) -> list[tuple[str, int]]:
    if regions_arg is not None and regions_arg.strip().lower() != "all":
        selected = triple_check.parse_regions_arg(regions_arg)
    else:
        selected = list(ALL_37_REGIONS)
    if realms_arg:
        realm_set = {r.lower() for r in realms_arg}
        selected = [(r, rid) for r, rid in selected if r.lower() in realm_set]
    return selected


def resolve_sav_anchor(realm: str, region_id: int) -> tuple[Path, dict[str, Any]]:
    main_repo = oracle_v4.find_main_repo()
    rk = region_key(realm, region_id)
    for base in (main_repo / "working/milestone-sav", main_repo / "working/triple-check-37/sav-corpus"):
        rdir = base / rk
        sav = rdir / "saves" / "ms_0.sav"
        if sav.is_file():
            mpath = rdir / "manifest.json"
            manifest = json.loads(mpath.read_text(encoding="utf-8")) if mpath.is_file() else {}
            return sav.resolve(), manifest
    raise FileNotFoundError(f"Missing ms_0.sav anchor for {rk}")


def resolve_binary(explicit: Path | None, candidates: list[Path], label: str) -> Path:
    if explicit is not None:
        if explicit.is_file():
            return explicit.resolve()
        raise FileNotFoundError(f"Specified {label} not found: {explicit}")
    for p in candidates:
        if p.is_file():
            return p.resolve()
    raise FileNotFoundError(f"Could not locate {label}; checked: {[str(c) for c in candidates]}")


def inject_periodic_saves_with_reseed(
    tape_raw: str,
    base_tick: int,
    total_ticks: int,
    reanchor_every: int,
    base_seed: int,
    quiet_wait: int = 10,
    max_cmds: int = 32000,
) -> tuple[str, list[dict[str, int]]]:
    """Preserve bot commands at indices 0..M-1 and append `save <t> <slot> <wait> 1 <reseed>`."""
    save_specs: list[dict[str, int]] = []
    if reanchor_every > 0:
        slot = 10
        t = base_tick + reanchor_every
        end_t = base_tick + total_ticks - 20
        while t <= end_t:
            reseed_val = ((10000 + slot * 97 + base_seed * 13) % 30000) + 1
            save_specs.append({
                "scheduledTick": t,
                "slot": slot,
                "quietWait": max(0, quiet_wait),
                "reseedVal": reseed_val,
            })
            slot += 1
            t += reanchor_every

    cmd_budget = max(0, max_cmds - len(save_specs))
    kept: list[str] = []
    cmd_count = 0
    for raw in tape_raw.splitlines():
        line = raw.strip()
        if not line:
            continue
        if line.startswith("#"):
            kept.append(line)
            continue
        if cmd_count < cmd_budget:
            kept.append(line)
            cmd_count += 1

    for sp in save_specs:
        kept.append(
            f"save {sp['scheduledTick']} {sp['slot']} {sp['quietWait']} 1 {sp['reseedVal']}"
        )
    return "\n".join(kept) + "\n", save_specs


def build_segment_native_tape(
    tape_raw_text: str,
    world_tick_counts: dict[int, int],
    seg_start: int,
    reseed_val: int | None,
    extra_reseeds: list[tuple[int, int]] | None = None,
    anim_norm_ticks: list[int] | None = None,
) -> str:
    """Keep exact 0-based bot command indices, apply SpeechBox -1 alignment, and append reseeds/anim_norm."""
    out_lines: list[str] = []
    for raw_line in tape_raw_text.splitlines():
        s = raw_line.strip()
        if not s or s.startswith("#"):
            out_lines.append(raw_line)
            continue
        parts = s.split()
        if len(parts) >= 2 and parts[0] not in ("reseed", "anim_norm", "iface", "iface_evt", "give_item", "save"):
            try:
                ct = int(parts[1])
                if ct > seg_start and world_tick_counts.get(ct, 0) >= 2:
                    parts[1] = str(ct - 1)
                    out_lines.append(" ".join(parts))
                    continue
            except ValueError:
                pass
        out_lines.append(raw_line)

    if reseed_val is not None and reseed_val > 0:
        out_lines.append(f"reseed {seg_start} {reseed_val}")
    if anim_norm_ticks:
        for at in anim_norm_ticks:
            if int(at) > seg_start:
                out_lines.append(f"anim_norm {int(at)}")
    if extra_reseeds:
        for rt, rv in extra_reseeds:
            if int(rt) > seg_start and int(rv) > 0:
                out_lines.append(f"reseed {int(rt)} {int(rv)}")
    return "\n".join(out_lines) + "\n"


def build_segment_defs(
    sav0_path: Path,
    saves_dir: Path,
    base_tick: int,
    cap_end_tick: int,
    save_events: list[dict[str, Any]],
    *,
    continuous: bool = False,
) -> list[dict[str, Any]]:
    """Build ordered segment definitions from initial anchor + accepted periodic saves.

    In continuous mode, Native runs in a single unbroken segment from `ms_0.sav`
    (`base_tick`) through `cap_end_tick` without reloading intermediate `.sav`
    files (preserving in-memory OwnerBrain state, matching Wine's continuous run).
    When replaying against a cached Wine trace that had periodic saves
    (`save <t> <slot> <wait> <norm> <reseed>`), each accepted save at tick `st`
    applied `Anim::Load seek` (if `normAnim != 0`) and PRNG reseed (if `reseedVal > 0`)
    right before tick `st + 1` simulated, so both are mirrored at `st + 1`.
    """
    if continuous:
        extra_by_tick: dict[int, int] = {}
        anim_norm_set: set[int] = set()
        for ev in sorted(save_events, key=lambda e: int(e["tick"])):
            if not ev.get("accepted"):
                continue
            st = int(ev["tick"])
            if not (base_tick < st < cap_end_tick):
                continue
            rv = int(ev.get("reseedVal", 0))
            if rv > 0:
                extra_by_tick[st + 1] = rv
            if int(ev.get("normAnim", 0)) != 0:
                anim_norm_set.add(st + 1)
        return [{
            "segment": 0,
            "slot": 0,
            "savPath": sav0_path,
            "tickStart": base_tick,
            "tickEnd": cap_end_tick,
            "reseedVal": None,
            "extraReseeds": sorted(extra_by_tick.items()),
            "animNormTicks": sorted(anim_norm_set),
            "inflight": 0,
            "continuous": True,
        }]

    seg_defs: list[dict[str, Any]] = [{
        "segment": 0,
        "slot": 0,
        "savPath": sav0_path,
        "tickStart": base_tick,
        "reseedVal": None,
        "extraReseeds": [],
        "animNormTicks": [],
        "inflight": 0,
        "continuous": False,
    }]
    for ev in sorted(save_events, key=lambda e: int(e["tick"])):
        if not ev.get("accepted"):
            continue
        st = int(ev["tick"])
        slot = int(ev["slot"])
        sav_file = saves_dir / f"ms_{slot}.sav"
        if not sav_file.is_file():
            continue
        if st <= seg_defs[-1]["tickStart"] or st >= cap_end_tick:
            continue
        seg_defs.append({
            "segment": len(seg_defs),
            "slot": slot,
            "savPath": sav_file,
            "tickStart": st,
            "reseedVal": int(ev["reseedVal"]) if int(ev.get("reseedVal", 0)) > 0 else None,
            "extraReseeds": [],
            "animNormTicks": [],
            "inflight": int(ev.get("inflight", 0)),
            "continuous": False,
        })

    for i, sd in enumerate(seg_defs):
        next_start = seg_defs[i + 1]["tickStart"] if (i + 1) < len(seg_defs) else cap_end_tick
        sd["tickEnd"] = min(cap_end_tick, next_start)
    return seg_defs


def grade_segment_command_acceptance(
    wine_trace: dict[str, Any],
    native_trace: dict[str, Any],
    seg_start: int,
    cutoff_tick: int,
    world_tick_counts: dict[int, int],
) -> dict[str, Any]:
    """Compare D1 command accepted bit for all script commands issued in [seg_start, cutoff_tick]."""
    skip_kinds = {"reseed", "anim_norm", "save", "capture", "cam", "iface_evt"}
    w_cmds = [
        c for c in (wine_trace.get("commandsInjected") or [])
        if c.get("kind") not in skip_kinds
        and seg_start <= int(c.get("tick", 0)) <= cutoff_tick
    ]
    n_cmds = [
        c for c in (native_trace.get("commandsInjected") or [])
        if c.get("kind") not in skip_kinds
        and seg_start <= int(c.get("tick", 0)) <= cutoff_tick
    ]
    w_snaps_by_tick = {
        int(s.get("tick", -1)): s for s in (wine_trace.get("simSnapshots") or [])
    }

    w_by_idx = {int(c.get("index", i)): c for i, c in enumerate(w_cmds)}
    n_by_idx = {int(c.get("index", i)): c for i, c in enumerate(n_cmds)}
    all_idxs = sorted(set(w_by_idx) | set(n_by_idx))
    mismatches: list[dict[str, Any]] = []
    for idx in all_idxs:
        wc = w_by_idx.get(idx)
        nc = n_by_idx.get(idx)
        if wc is None or nc is None:
            t_ref = int((wc or nc).get("tick", 0))
            if abs(t_ref - cutoff_tick) <= 2 or abs(t_ref - seg_start) <= 1:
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
            if (
                w_acc
                and not n_acc
                and wc.get("kind") in ("move", "attack", "stop")
                and wc.get("a0") is not None
            ):
                t_cmd = int(wc.get("tick", 0))
                t_exec = t_cmd + (1 if world_tick_counts.get(t_cmd, 0) >= 2 else 2)
                prev_snap = w_snaps_by_tick.get(t_exec - 1) or w_snaps_by_tick.get(t_cmd)
                if prev_snap is not None:
                    creatures = prev_snap.get("creatures") or []
                    by_slot = {int(cr.get("slot", -1)): cr for cr in creatures}
                    a0 = int(wc["a0"])
                    cr0 = by_slot.get(a0)
                    alive_a0 = cr0 is not None and int(cr0.get("hp", 0)) > 0
                    if nc.get("error") in (None, "native command refers to a dormant summon slot"):
                        if not alive_a0:
                            continue
                        if wc.get("kind") == "attack" and wc.get("a1") is not None:
                            a1 = int(wc["a1"])
                            cr1 = by_slot.get(a1)
                            alive_a1 = cr1 is not None and int(cr1.get("hp", 0)) > 0
                            if not alive_a1:
                                continue
                    elif nc.get("error") == "battle actor is not under player control":
                        wiz0 = by_slot.get(0)
                        local_owner = int(wiz0.get("owner", 0)) if wiz0 is not None else 0
                        if not alive_a0 or int(cr0.get("owner", -1)) != local_owner:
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
        "cutoffTick": cutoff_tick,
        "mismatchCount": len(mismatches),
        "mismatches": mismatches[:10],
    }


def find_cached_oracle_bin(reg_dir: Path) -> Path | None:
    for name in ("oracle.bin.zst", "oracle.bin.gz", "oracle.bin"):
        p = reg_dir / name
        if p.is_file():
            return p
    return None


def summarize_div(div: dict[str, Any] | None) -> str:
    if not div:
        return "-"
    cat = div.get("category", "")
    fld = div.get("field", "")
    actor = div.get("actor") or {}
    slot_key = "wineSlot" if "wineSlot" in actor else ("slot" if "slot" in actor else None)
    slot_s = (
        f" slot={actor[slot_key]}(sp={actor.get('species')},own={actor.get('owner')})"
        if slot_key is not None
        else ""
    )
    w_val = div.get("wine")
    n_val = div.get("native")
    w_str = str(w_val)[:36]
    n_str = str(n_val)[:36]
    va_s = ""
    if div.get("wineCallerVa"):
        va_s = f" @{div['wineCallerVa']}"
    elif div.get("wineCallers"):
        va_s = f" @{','.join(div['wineCallers'][:2])}"
    return f"{cat}.{fld}{slot_s}{va_s} W={w_str} N={n_str}"


def evaluate_brain_prng(
    wine_seg: dict[str, Any],
    native_seg: dict[str, Any],
    *,
    micro_diff,
    t_start: int,
    t_end: int,
) -> dict[str, Any]:
    """Compare OwnerBrain fuzzy-AI R250 PRNG (0x006a29d8 <-> native stream='brain') on [t_start+1..t_end]."""
    if t_end < (t_start + 1):
        return {
            "passed": True,
            "wineBrainPrngDraws": 0,
            "nativeBrainPrngDraws": 0,
            "firstBrainPrngDivergence": None,
        }
    br_diff = micro_diff.diff_micro_traces(
        wine_seg,
        native_seg,
        min_tick=t_start,
        delta_min_tick=t_start + 1,
        max_ticks=t_end,
        compare_prng=False,
        compare_brain_prng=True,
        compare_fine=False,
        compare_status_timers=False,
        compare_world_summary=False,
        compare_spell_sounds=False,
        compare_sounds_3d=False,
        compare_sounds_2d=False,
        compare_effects=False,
        compare_effect_positions=False,
        compare_anim_sequences=False,
        compare_world_deltas=False,
        compare_inventory=False,
        compare_evt=False,
    )
    first_br = br_diff.get("firstBrainPrngDivergence")
    return {
        "passed": first_br is None,
        "wineBrainPrngDraws": int(br_diff.get("wineBrainPrngDrawsTotal", 0)),
        "nativeBrainPrngDraws": int(br_diff.get("nativeBrainPrngDrawsTotal", 0)),
        "firstBrainPrngDivergence": first_br,
    }


def evaluate_locked_extra_channels(
    wine_seg: dict[str, Any],
    native_seg: dict[str, Any],
    *,
    micro_diff,
    t_start: int,
    t_end: int,
    first_div_t: int | None,
    d2: dict[str, Any] | None = None,
    compare_effect_positions: bool = True,
    compare_anim_sequences: bool = True,
    compare_sounds_2d: bool = True,
    compare_fow: bool = True,
    require_fow_subtick_sync: bool = False,
    compare_terrain_hash: bool = False,
    compare_wizard_state: bool = False,
    compare_diplomacy_danger: bool = False,
    compare_magic_mist: bool = False,
    compare_pop_timers: bool = False,
    compare_effect_pool: bool = False,
    compare_door_trap_portal: bool = False,
    compare_order_route: bool = False,
    compare_owner_brain: bool = False,
    require_oracle_records: bool = False,
) -> dict[str, Any]:
    """Compare locked-prefix extra channels on [t_start+1..locked_end].

    Covers effectPositions, animSequences, sounds2d, FOW hashes, and optional
    MnmOracle.dll v4 channels (terrainHash, wizardState/campaignState,
    diplomacy, danger, magicMist, popTimers, effectPool, doorTrapPortal,
    orderRoute, ownerBrain). Bounding to locked_end = (first_div_t - 1) avoids
    false positives from rival-AI drift at or after first_div_t while catching
    any parity bug occurring while the core simulation is bit-locked.
    """
    any_enabled = (
        compare_effect_positions
        or compare_anim_sequences
        or compare_sounds_2d
        or compare_fow
        or compare_terrain_hash
        or compare_wizard_state
        or compare_diplomacy_danger
        or compare_magic_mist
        or compare_pop_timers
        or compare_effect_pool
        or compare_door_trap_portal
        or compare_order_route
        or compare_owner_brain
    )
    locked_end = (first_div_t - 1) if first_div_t is not None else t_end
    if not any_enabled or locked_end < (t_start + 1):
        return {
            "checkedTicks": 0,
            "passed": True,
            "firstDivergence": None,
            "firstEffectPosDivergence": None,
            "firstAnimDivergence": None,
            "firstSound2dDivergence": None,
            "firstFowDivergence": None,
            "firstTerrainHashDivergence": None,
            "terrainHashTicksCompared": 0,
            "firstWizardStateDivergence": None,
            "wizardStateTicksCompared": 0,
            "firstDiplomacyDivergence": None,
            "diplomacyTicksCompared": 0,
            "firstDangerDivergence": None,
            "dangerTicksCompared": 0,
            "firstMagicMistDivergence": None,
            "magicMistTicksCompared": 0,
            "firstPopTimersDivergence": None,
            "popTimersTicksCompared": 0,
            "firstEffectPoolDivergence": None,
            "effectPoolTicksCompared": 0,
            "firstDoorTrapPortalDivergence": None,
            "doorTrapPortalTicksCompared": 0,
            "firstOrderRouteDivergence": None,
            "orderRouteTicksCompared": 0,
            "firstOwnerBrainDivergence": None,
            "ownerBrainTicksCompared": 0,
        }
    ex_diff = micro_diff.diff_micro_traces(
        wine_seg,
        native_seg,
        min_tick=t_start,
        delta_min_tick=t_start + 1,
        max_ticks=locked_end,
        compare_prng=False,
        compare_fine=True,
        compare_status_timers=False,
        compare_world_summary=False,
        compare_spell_sounds=False,
        compare_sounds_3d=False,
        compare_sounds_2d=compare_sounds_2d,
        compare_effects=False,
        compare_effect_positions=compare_effect_positions,
        compare_anim_sequences=compare_anim_sequences,
        compare_world_deltas=False,
        compare_inventory=False,
        compare_evt=False,
        compare_fow=compare_fow,
        require_fow_subtick_sync=require_fow_subtick_sync,
        compare_terrain_hash=compare_terrain_hash,
        compare_wizard_state=compare_wizard_state,
        compare_diplomacy_danger=compare_diplomacy_danger,
        compare_magic_mist=compare_magic_mist,
        compare_pop_timers=compare_pop_timers,
        compare_effect_pool=compare_effect_pool,
        compare_door_trap_portal=compare_door_trap_portal,
        compare_order_route=compare_order_route,
        compare_owner_brain=compare_owner_brain,
    )
    first_ep = ex_diff.get("firstEffectPosDivergence")
    first_an = ex_diff.get("firstAnimDivergence")
    first_s2 = ex_diff.get("firstSound2dDivergence")
    first_fw = ex_diff.get("firstFowDivergence")
    first_th = ex_diff.get("firstTerrainHashDivergence")
    th_ticks = int(ex_diff.get("terrainHashTicksCompared", 0))
    first_ws = ex_diff.get("firstWizardStateDivergence")
    ws_ticks = int(ex_diff.get("wizardStateTicksCompared", 0))
    first_dp = ex_diff.get("firstDiplomacyDivergence")
    dp_ticks = int(ex_diff.get("diplomacyTicksCompared", 0))
    first_dg = ex_diff.get("firstDangerDivergence")
    dg_ticks = int(ex_diff.get("dangerTicksCompared", 0))
    first_mm = ex_diff.get("firstMagicMistDivergence")
    mm_ticks = int(ex_diff.get("magicMistTicksCompared", 0))
    first_pt = ex_diff.get("firstPopTimersDivergence")
    pt_ticks = int(ex_diff.get("popTimersTicksCompared", 0))
    first_epool = ex_diff.get("firstEffectPoolDivergence")
    epool_ticks = int(ex_diff.get("effectPoolTicksCompared", 0))
    first_dtp = ex_diff.get("firstDoorTrapPortalDivergence")
    dtp_ticks = int(ex_diff.get("doorTrapPortalTicksCompared", 0))
    first_or = ex_diff.get("firstOrderRouteDivergence")
    or_ticks = int(ex_diff.get("orderRouteTicksCompared", 0))
    first_ob = ex_diff.get("firstOwnerBrainDivergence")
    ob_ticks = int(ex_diff.get("ownerBrainTicksCompared", 0))
    if require_oracle_records:
        if compare_terrain_hash and first_th is None and th_ticks == 0:
            first_th = {
                "tick": t_start + 1,
                "category": "terrain_hash",
                "field": "missingRecords",
                "wine": len(wine_seg.get("terrainHashes") or []),
                "native": len(native_seg.get("terrainHashes") or []),
            }
        if compare_wizard_state and first_ws is None:
            if ws_ticks == 0:
                first_ws = {
                    "tick": t_start + 1,
                    "category": "wizard_state",
                    "field": "missingRecords",
                    "wine": len(wine_seg.get("wizardStates") or []),
                    "native": len(native_seg.get("wizardStates") or []),
                }
            elif not (wine_seg.get("campaignStates") and native_seg.get("campaignStates")):
                first_ws = {
                    "tick": t_start + 1,
                    "category": "campaign_state",
                    "field": "missingRecords",
                    "wine": len(wine_seg.get("campaignStates") or []),
                    "native": len(native_seg.get("campaignStates") or []),
                }
        if compare_diplomacy_danger:
            if first_dp is None and dp_ticks == 0:
                first_dp = {
                    "tick": t_start + 1,
                    "category": "diplomacy",
                    "field": "missingRecords",
                    "wine": len(wine_seg.get("diplomacyStates") or []),
                    "native": len(native_seg.get("diplomacyStates") or []),
                }
            if first_dg is None and dg_ticks == 0:
                first_dg = {
                    "tick": t_start + 1,
                    "category": "danger",
                    "field": "missingRecords",
                    "wine": len(wine_seg.get("dangerHashes") or []),
                    "native": len(native_seg.get("dangerHashes") or []),
                }
        if compare_magic_mist and first_mm is None and mm_ticks == 0:
            first_mm = {
                "tick": t_start + 1,
                "category": "magic_mist",
                "field": "missingRecords",
                "wine": len(wine_seg.get("magicMistHashes") or []),
                "native": len(native_seg.get("magicMistHashes") or []),
            }
        if compare_pop_timers and first_pt is None and pt_ticks == 0:
            first_pt = {
                "tick": t_start + 1,
                "category": "pop_timers",
                "field": "missingRecords",
                "wine": len(wine_seg.get("popTimersHashes") or []),
                "native": len(native_seg.get("popTimersHashes") or []),
            }
        if compare_effect_pool and first_epool is None and epool_ticks == 0:
            first_epool = {
                "tick": t_start + 1,
                "category": "effect_pool",
                "field": "missingRecords",
                "wine": len(wine_seg.get("effectPoolHashes") or []),
                "native": len(native_seg.get("effectPoolHashes") or []),
            }
        if compare_door_trap_portal and first_dtp is None and dtp_ticks == 0:
            first_dtp = {
                "tick": t_start + 1,
                "category": "door_trap_portal",
                "field": "missingRecords",
                "wine": len(wine_seg.get("doorTrapPortalStates") or []),
                "native": len(native_seg.get("doorTrapPortalStates") or []),
            }
        if compare_order_route and first_or is None and or_ticks == 0:
            first_or = {
                "tick": t_start + 1,
                "category": "order_route",
                "field": "missingRecords",
                "wine": len(wine_seg.get("orderRouteHashes") or []),
                "native": len(native_seg.get("orderRouteHashes") or []),
            }
        if compare_owner_brain and first_ob is None and ob_ticks == 0:
            first_ob = {
                "tick": t_start + 1,
                "category": "owner_brain",
                "field": "missingRecords",
                "wine": len(wine_seg.get("ownerBrainHashes") or []),
                "native": len(native_seg.get("ownerBrainHashes") or []),
            }
    # When d2 already classified first_div_t as rival-AI-wizard AI_DRIFT_ONLY,
    # Chaos.exe can emit a 1-tick-earlier anim on tick (first_div_t - 1) for a
    # rival-AI-wizard creature right before its behavior/position diverges at
    # first_div_t:
    #   - Creature::SetActionAnim(15) (seq=288, callerVa=0x0050dffc) 1 tick
    #     before behavior transitions 1 -> 3 at first_div_t.
    #   - InitializeMotionSegment walk-start (0 <= seq <= 7, callerVa=0x005115c2)
    #     1 tick before fine position diverges at first_div_t.
    # Do not false-fail on those exact confirmed rival-AI anticipation anims
    # when all other locked anims match.
    if (
        first_an is not None
        and d2 is not None
        and d2.get("status") == "AI_DRIFT_ONLY"
        and first_div_t is not None
        and int(first_an.get("tick", -1)) in (first_div_t - 1, first_div_t - 2)
    ):
        ai_wiz_owners = {
            int(z.get("owner", -1))
            for s in (wine_seg.get("simSnapshots") or [])
            if t_start <= int(s.get("tick", -1)) <= first_div_t
            for z in (s.get("wizards") or [])
            if int(z.get("species", 0)) != 0
        }
        an_divs = [
            d for d in (ex_diff.get("sampleDivergences") or [])
            if d.get("category") == "anim"
        ]
        if an_divs and all(
            int(d.get("tick", -1)) in (first_div_t - 1, first_div_t - 2)
            and d.get("field") == "bodyAnimSeq"
            and int((d.get("actor") or {}).get("owner", -1)) in ai_wiz_owners
            and (
                (int(d.get("tick", -1)) == (first_div_t - 1) and isinstance(d.get("wine"), int) and 288 <= d.get("wine") <= 295)
                or (isinstance(d.get("wine"), int) and 0 <= d.get("wine") <= 7)
                or (isinstance(d.get("native"), int) and (0 <= d.get("native") <= 7 or (int(d.get("tick", -1)) == (first_div_t - 1) and 288 <= d.get("native") <= 295)))
            )
            for d in an_divs
        ):
            # Confirm every diverging rival-AI-wizard slot actually emitted the
            # matching anticipation anim (0x0050dffc/0x00511924 seq in 288..295
            # at t-1, OR 0x005115c2 walk-start seq in 0..7 at t-1..t-2) in Wine
            # or symmetrically in Native.
            confirmed_wine_slot_seqs = {
                (int(ae.get("tick", -1)), int(ae.get("slot", -1)), int(ae.get("seq", -1)))
                for ae in (wine_seg.get("animSequences") or [])
                if int(ae.get("tick", -1)) in (first_div_t - 1, first_div_t - 2)
                and (
                    (
                        int(ae.get("tick", -1)) == (first_div_t - 1)
                        and 288 <= int(ae.get("seq", -1)) <= 295
                        and str(ae.get("callerVa", "")).lower() in ("0x0050dffc", "0x00511924")
                    )
                    or (
                        0 <= int(ae.get("seq", -1)) <= 7
                        and str(ae.get("callerVa", "")).lower() == "0x005115c2"
                    )
                )
            }
            confirmed_native_slot_seqs = {
                (int(ae.get("tick", -1)), int(ae.get("slot", -1)), int(ae.get("seq", -1)))
                for ae in (native_seg.get("animSequences") or [])
                if int(ae.get("tick", -1)) in (first_div_t - 1, first_div_t - 2)
                and (
                    0 <= int(ae.get("seq", -1)) <= 7
                    or (int(ae.get("tick", -1)) == (first_div_t - 1) and 288 <= int(ae.get("seq", -1)) <= 295)
                )
            }
            if all(
                (
                    int(d.get("tick", -1)),
                    int((d.get("actor") or {}).get("wineSlot", (d.get("actor") or {}).get("slot", -1))),
                    int(d.get("wine", -1)) if isinstance(d.get("wine"), int) else -1,
                ) in confirmed_wine_slot_seqs
                or (
                    int(d.get("tick", -1)),
                    int((d.get("actor") or {}).get("nativeSlot", (d.get("actor") or {}).get("slot", -1))),
                    int(d.get("native", -1)) if isinstance(d.get("native"), int) else -1,
                ) in confirmed_native_slot_seqs
                for d in an_divs
            ):
                first_an = None
    first_ex = None
    for cand in (
        first_ep, first_an, first_s2, first_fw, first_th, first_ws, first_dp, first_dg,
        first_mm, first_pt, first_epool, first_dtp, first_or, first_ob,
    ):
        if cand is not None and (first_ex is None or int(cand["tick"]) < int(first_ex["tick"])):
            first_ex = cand
    return {
        "checkedTicks": max(0, locked_end - t_start),
        "passed": first_ex is None,
        "firstDivergence": first_ex,
        "firstEffectPosDivergence": first_ep,
        "firstAnimDivergence": first_an,
        "firstSound2dDivergence": first_s2,
        "firstFowDivergence": first_fw,
        "firstTerrainHashDivergence": first_th,
        "terrainHashTicksCompared": th_ticks,
        "firstWizardStateDivergence": first_ws,
        "wizardStateTicksCompared": ws_ticks,
        "firstDiplomacyDivergence": first_dp,
        "diplomacyTicksCompared": dp_ticks,
        "firstDangerDivergence": first_dg,
        "dangerTicksCompared": dg_ticks,
        "firstMagicMistDivergence": first_mm,
        "magicMistTicksCompared": mm_ticks,
        "firstPopTimersDivergence": first_pt,
        "popTimersTicksCompared": pt_ticks,
        "firstEffectPoolDivergence": first_epool,
        "effectPoolTicksCompared": epool_ticks,
        "firstDoorTrapPortalDivergence": first_dtp,
        "doorTrapPortalTicksCompared": dtp_ticks,
        "firstOrderRouteDivergence": first_or,
        "orderRouteTicksCompared": or_ticks,
        "firstOwnerBrainDivergence": first_ob,
        "ownerBrainTicksCompared": ob_ticks,
    }


def process_one_region(
    realm: str,
    region_id: int,
    *,
    install_dir: Path,
    out_dir: Path,
    bot_bin: Path,
    dump_bin: Path,
    reanchor_every: int,
    max_ticks_opt: int,
    seed: int,
    quiet_wait: int,
    timeout_per_region: int,
    skip_wine: bool,
    prune_passing: bool,
    segment_filter: set[int] | None,
    seg_workers: int = 4,
    compare_effect_positions: bool = True,
    compare_anim_sequences: bool = True,
    compare_sounds_2d: bool = True,
    compare_fow: bool = True,
    compare_terrain_hash: bool = False,
    compare_wizard_state: bool = False,
    compare_diplomacy_danger: bool = False,
    compare_magic_mist: bool = False,
    compare_pop_timers: bool = False,
    compare_effect_pool: bool = False,
    compare_door_trap_portal: bool = False,
    compare_order_route: bool = False,
    compare_owner_brain: bool = False,
    require_oracle_records: bool = False,
    fail_on_extra_channels: bool = True,
    compare_brain_prng: bool = True,
    fail_on_brain_prng: bool = False,
    pe32_ownerbrain_lockstep: bool = False,
    continuous: bool = False,
) -> dict[str, Any]:
    t0 = time.monotonic()
    rk = region_key(realm, region_id)
    reg_dir = (out_dir / rk).resolve()
    reg_dir.mkdir(parents=True, exist_ok=True)
    saves_dir = reg_dir / "saves"
    saves_dir.mkdir(parents=True, exist_ok=True)

    sav0_path, manifest = resolve_sav_anchor(realm, region_id)
    difficulty = int(manifest.get("difficulty", 0 if (realm == "Celtic" and region_id == 9) else 1))
    eff_reanchor_every = 0 if continuous else reanchor_every

    tape_raw_path = reg_dir / "tape_raw.txt"
    meta_path = reg_dir / "wine_run_meta.json"

    if skip_wine and tape_raw_path.is_file() and meta_path.is_file():
        meta = json.loads(meta_path.read_text(encoding="utf-8"))
        base_tick = int(meta["baseTick"])
        bot_victory = bool(meta["botVictory"])
        bot_ticks = int(meta["botTicks"])
        run_ticks = int(meta["runTicks"])
        if max_ticks_opt > 0:
            run_ticks = min(run_ticks, max_ticks_opt)
        tape_raw_text = tape_raw_path.read_text(encoding="ascii")
        wine_wall_s = float(meta.get("wineWallSeconds", 0.0))
        wine_exit_reason = str(meta.get("wineExitReason", "cached"))
        wine_outcome = bool(meta.get("wineOutcome", False))
    else:
        to_victory = max_ticks_opt <= 0
        bot_cmd = [
            str(bot_bin),
            str(install_dir),
            "--realm", realm,
            "--region", str(region_id),
            "--difficulty", str(difficulty),
            "--load-sav", str(sav0_path),
            "--reseed", str(seed),
            "--strict-pe32",
        ]
        if not to_victory:
            bot_cmd.extend(["--max-ticks", str(max_ticks_opt)])
        bot_cmd.extend(["--dump-oracle-script", str(tape_raw_path), "--quiet"])
        bot_res = subprocess.run(bot_cmd, capture_output=True, text=True)
        if bot_res.returncode != 0 or not tape_raw_path.is_file():
            raise RuntimeError(
                f"[{rk}] bot tape failed (rc={bot_res.returncode}):\n"
                f"STDOUT:\n{bot_res.stdout}\nSTDERR:\n{bot_res.stderr}"
            )
        m_base = re.search(r"baseTick=(\d+)", bot_res.stdout)
        base_tick = int(m_base.group(1)) if m_base else 25
        bot_victory = "[VICTORY]" in bot_res.stdout
        m_bticks = re.search(r"ticks=\s*(\d+)", bot_res.stdout)
        bot_ticks = int(m_bticks.group(1)) if m_bticks else (max_ticks_opt if max_ticks_opt > 0 else 18000)
        run_ticks = (bot_ticks + 60) if to_victory else max_ticks_opt
        tape_raw_text = tape_raw_path.read_text(encoding="ascii")

        tape_wine_text, save_specs = inject_periodic_saves_with_reseed(
            tape_raw_text, base_tick, run_ticks, eff_reanchor_every, seed, quiet_wait=quiet_wait
        )
        (reg_dir / "tape_wine.txt").write_text(tape_wine_text, encoding="ascii")

        cached_oracle = find_cached_oracle_bin(reg_dir)
        if skip_wine and cached_oracle is not None:
            wine_wall_s = 0.0
            wine_exit_reason = "cached"
            wine_outcome = False
        else:
            # Clean any stale oracle.bin.* or ms_*.sav before fresh Wine capture
            for old in reg_dir.glob("oracle.bin*"):
                old.unlink(missing_ok=True)
            for old in saves_dir.glob("ms_*.sav"):
                old.unlink(missing_ok=True)

            eff_timeout = (
                timeout_per_region
                if timeout_per_region > 0
                else max(600, min(7200, int(run_ticks / 4.0) + 420))
            )
            print(
                f"[{rk}] Running headless Wine: baseTick={base_tick} runTicks={run_ticks} "
                f"(botVictory={bot_victory}, scheduledSaves={len(save_specs)}, timeout={eff_timeout}s)...",
                flush=True,
            )
            t_w0 = time.monotonic()
            raw_oracle_out = reg_dir / "oracle.bin"
            wine_res = oracle_v4.run_wine_pe32_headless(
                name=f"sim37_{rk}",
                realm=realm,
                region_id=region_id,
                difficulty=difficulty,
                prng_seed=None,
                log_prng=True,
                unbounded_log=True,
                command_script=tape_wine_text,
                auto_dismiss_dialogue=True,
                load_sav_path=sav0_path,
                save_out_dir=saves_dir,
                oracle_bin_out=raw_oracle_out,
                decode_trace=False,
                stop_on_outcome=False,
                stop_tick=base_tick + run_ticks + 2,
                stall_timeout_s=60.0,
                timeout_s=eff_timeout,
            )
            wine_wall_s = round(time.monotonic() - t_w0, 2)
            wine_exit_reason = str(wine_res.get("exitReason") or "")
            wine_outcome = bool(wine_res.get("outcomeReached"))
            if not raw_oracle_out.is_file():
                raise RuntimeError(f"[{rk}] Wine run did not produce oracle.bin")
            raw_mb = round(raw_oracle_out.stat().st_size / (1024.0 * 1024.0), 2)
            comp_path = oracle_v4.compress_oracle_bin(raw_oracle_out, reg_dir, "oracle.bin")
            comp_mb = round(comp_path.stat().st_size / (1024.0 * 1024.0), 2)
            print(
                f"[{rk}] Wine done in {wine_wall_s}s: maxTick={wine_res.get('maxTick')} "
                f"reason={wine_exit_reason} outcome={wine_outcome} "
                f"oracle={raw_mb}MB->{comp_mb}MB ({comp_path.name}) "
                f"savs={len(list(saves_dir.glob('ms_*.sav')))}",
                flush=True,
            )
            meta_path.write_text(
                json.dumps({
                    "region": rk,
                    "realm": realm,
                    "regionId": region_id,
                    "difficulty": difficulty,
                    "seed": seed,
                    "baseTick": base_tick,
                    "botVictory": bot_victory,
                    "botTicks": bot_ticks,
                    "runTicks": run_ticks,
                    "reanchorEvery": eff_reanchor_every,
                    "wineWallSeconds": wine_wall_s,
                    "wineExitReason": wine_exit_reason,
                    "wineOutcome": wine_outcome,
                    "wineMaxTick": int(wine_res.get("maxTick") or 0),
                }, indent=2) + "\n",
                encoding="utf-8",
            )

    oracle_path = find_cached_oracle_bin(reg_dir)
    if oracle_path is None:
        raise FileNotFoundError(f"[{rk}] Missing cached oracle.bin(.zst/.gz) in {reg_dir}")

    # Stream-scan & diff every segment against Native
    t_n0 = time.monotonic()
    segments_out: list[dict[str, Any]] = []
    with oracle_v4.open_oracle_bin_uncompressed(oracle_path) as raw_oracle_path:
        scan = oracle_v4.scan_oracle_v4_file(raw_oracle_path)
        wt_counts: dict[int, int] = scan["worldTickCounts"]
        tick_index: list[tuple[int, int]] = scan["tickIndex"]
        player_item_history: list[dict[str, Any]] = scan["playerItemHistory"]
        mission_milestone_history: list[dict[str, Any]] = scan.get("missionMilestoneHistory") or []
        wine_max_tick = int(scan["maxTick"])
        cap_end_tick = min(wine_max_tick, base_tick + run_ticks)

        seg_defs = build_segment_defs(
            sav0_path,
            saves_dir,
            base_tick,
            cap_end_tick,
            scan["saveEvents"],
            continuous=continuous,
        )

        active_segs = [
            sd for sd in seg_defs
            if (segment_filter is None or int(sd["segment"]) in segment_filter)
            and (int(sd["tickEnd"]) - int(sd["tickStart"])) > 0
        ]

        def eval_one_segment(sd: dict[str, Any]) -> dict[str, Any]:
            seg_idx = int(sd["segment"])
            t_start = int(sd["tickStart"])
            t_end = int(sd["tickEnd"])
            seg_len = t_end - t_start

            ts0 = time.monotonic()
            wine_seg = oracle_v4.decode_oracle_v4_window(
                raw_oracle_path,
                min_tick=t_start,
                max_tick=t_end,
                tick_index=tick_index,
                player_item_history=player_item_history,
                mission_milestone_history=mission_milestone_history,
            )
            seg_native_tape = build_segment_native_tape(
                tape_raw_text,
                wt_counts,
                t_start,
                sd["reseedVal"],
                extra_reseeds=sd.get("extraReseeds"),
                anim_norm_ticks=sd.get("animNormTicks"),
            )
            wine_fow_at_start = (
                next(
                    (
                        int(fh["fowSubTick"])
                        for fh in (wine_seg.get("fowHashes") or [])
                        if int(fh.get("tick", -1)) == t_start
                    ),
                    None,
                )
                if seg_idx > 0
                else None
            )
            native_seg = oracle_v4.run_native_micro_diff(
                clean_dir=install_dir,
                dump_bin=dump_bin,
                realm=realm,
                region_id=region_id,
                difficulty=difficulty,
                seed=seed,
                ticks=t_end,
                command_delay_ticks=2,
                command_script=seg_native_tape,
                sav_path=sd["savPath"],
                sav_base_tick=t_start,
                fow_subtick=wine_fow_at_start,
                sav_continuous_commands=(seg_idx > 0),
                pe32_ownerbrain_lockstep=pe32_ownerbrain_lockstep,
            )
            sim_diff = micro_diff.diff_micro_traces(
                wine_seg,
                native_seg,
                min_tick=t_start,
                delta_min_tick=t_start + 1,
                max_ticks=t_end,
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
            d2 = triple_check.classify_sim_prng_diff(
                wine_seg,
                sim_diff,
                t_start,
                seg_len,
                native_trace=native_seg,
                continuous_sav_reanchor=(seg_idx > 0),
            )
            first_prng = sim_diff.get("firstPrngDivergence")
            prng_cutoff = (int(first_prng["tick"]) - 1) if first_prng else t_end
            d1 = grade_segment_command_acceptance(
                wine_seg, native_seg, t_start, prng_cutoff, wt_counts
            )

            first_div_t = d2.get("firstDivergingTick")
            sav_load_exact = (first_div_t != t_start)
            extra_res = evaluate_locked_extra_channels(
                wine_seg,
                native_seg,
                micro_diff=micro_diff,
                t_start=t_start,
                t_end=t_end,
                first_div_t=first_div_t,
                d2=d2,
                compare_effect_positions=compare_effect_positions,
                compare_anim_sequences=compare_anim_sequences,
                compare_sounds_2d=compare_sounds_2d,
                compare_fow=compare_fow,
                require_fow_subtick_sync=(wine_fow_at_start is not None),
                compare_terrain_hash=compare_terrain_hash,
                compare_wizard_state=compare_wizard_state,
                compare_diplomacy_danger=compare_diplomacy_danger,
                compare_magic_mist=compare_magic_mist,
                compare_pop_timers=compare_pop_timers,
                compare_effect_pool=compare_effect_pool,
                compare_door_trap_portal=compare_door_trap_portal,
                compare_order_route=compare_order_route,
                compare_owner_brain=compare_owner_brain,
                require_oracle_records=require_oracle_records,
            )
            brain_res = (
                evaluate_brain_prng(
                    wine_seg,
                    native_seg,
                    micro_diff=micro_diff,
                    t_start=t_start,
                    t_end=t_end,
                )
                if compare_brain_prng
                else {
                    "passed": True,
                    "wineBrainPrngDraws": 0,
                    "nativeBrainPrngDraws": 0,
                    "firstBrainPrngDivergence": None,
                }
            )
            eff_first_div = d2.get("firstDivergence")
            eff_locked_ticks = int(d2.get("lockedTicks", 0))
            if d2["status"] == "PASS" and d1["status"] == "PASS":
                seg_class = "EXACT"
            elif d2["status"] == "AI_DRIFT_ONLY" and d1["status"] == "PASS":
                seg_class = "AI_DRIFT_ONLY"
            elif not sav_load_exact:
                seg_class = "SAV_LOAD_FAIL"
            elif d2["status"] == "FAIL":
                seg_class = "SIM_FAIL"
            else:
                seg_class = "CMD_FAIL"

            if not extra_res["passed"] and fail_on_extra_channels and seg_class in ("EXACT", "AI_DRIFT_ONLY"):
                seg_class = "SIM_FAIL"
                eff_first_div = extra_res["firstDivergence"]
                first_div_t = int(eff_first_div["tick"])
                eff_locked_ticks = max(0, first_div_t - t_start - 1)
            if not brain_res["passed"] and fail_on_brain_prng and seg_class in ("EXACT", "AI_DRIFT_ONLY"):
                seg_class = "SIM_FAIL"
                eff_first_div = brain_res["firstBrainPrngDivergence"]
                first_div_t = int(eff_first_div["tick"])
                eff_locked_ticks = max(0, first_div_t - t_start - 1)

            seg_wall = round(time.monotonic() - ts0, 2)
            seg_row = {
                "segment": seg_idx,
                "slot": sd["slot"],
                "savFile": sd["savPath"].name,
                "tickStart": t_start,
                "tickEnd": t_end,
                "ticks": seg_len,
                "inflightAtSave": sd["inflight"],
                "reseedVal": sd["reseedVal"],
                "status": seg_class,
                "savLoadExact": sav_load_exact,
                "lockedTicks": eff_locked_ticks,
                "firstDivergingTick": first_div_t,
                "firstDivergence": eff_first_div,
                "firstStateDivergence": d2.get("firstStateDivergence"),
                "firstPrngDivergence": d2.get("firstPrngDivergence"),
                "firstEvtDivergence": d2.get("firstEvtDivergence"),
                "firstWorldDeltaDivergence": d2.get("firstWorldDeltaDivergence"),
                "extraChannelsPassed": extra_res["passed"],
                "extraChannelsCheckedTicks": extra_res["checkedTicks"],
                "firstEffectPosDivergence": extra_res["firstEffectPosDivergence"],
                "firstAnimDivergence": extra_res["firstAnimDivergence"],
                "firstSound2dDivergence": extra_res["firstSound2dDivergence"],
                "firstFowDivergence": extra_res["firstFowDivergence"],
                "firstTerrainHashDivergence": extra_res["firstTerrainHashDivergence"],
                "terrainHashTicksCompared": extra_res["terrainHashTicksCompared"],
                "firstWizardStateDivergence": extra_res["firstWizardStateDivergence"],
                "wizardStateTicksCompared": extra_res["wizardStateTicksCompared"],
                "firstDiplomacyDivergence": extra_res["firstDiplomacyDivergence"],
                "diplomacyTicksCompared": extra_res["diplomacyTicksCompared"],
                "firstDangerDivergence": extra_res["firstDangerDivergence"],
                "dangerTicksCompared": extra_res["dangerTicksCompared"],
                "firstMagicMistDivergence": extra_res["firstMagicMistDivergence"],
                "magicMistTicksCompared": extra_res["magicMistTicksCompared"],
                "firstPopTimersDivergence": extra_res["firstPopTimersDivergence"],
                "popTimersTicksCompared": extra_res["popTimersTicksCompared"],
                "firstEffectPoolDivergence": extra_res["firstEffectPoolDivergence"],
                "effectPoolTicksCompared": extra_res["effectPoolTicksCompared"],
                "firstDoorTrapPortalDivergence": extra_res["firstDoorTrapPortalDivergence"],
                "doorTrapPortalTicksCompared": extra_res["doorTrapPortalTicksCompared"],
                "firstOrderRouteDivergence": extra_res["firstOrderRouteDivergence"],
                "orderRouteTicksCompared": extra_res["orderRouteTicksCompared"],
                "firstOwnerBrainDivergence": extra_res["firstOwnerBrainDivergence"],
                "ownerBrainTicksCompared": extra_res["ownerBrainTicksCompared"],
                "wineBrainPrngDraws": brain_res["wineBrainPrngDraws"],
                "nativeBrainPrngDraws": brain_res["nativeBrainPrngDraws"],
                "firstBrainPrngDivergence": brain_res["firstBrainPrngDivergence"],
                "totalDivergences": int(d2.get("totalDivergences", 0)),
                "winePrngDraws": int(d2.get("winePrngDraws", 0)),
                "nativePrngDraws": int(d2.get("nativePrngDraws", 0)),
                "d1Status": d1["status"],
                "d1Compared": d1["comparedCount"],
                "d1Mismatches": d1["mismatches"],
                "wallSeconds": seg_wall,
            }
            div_desc = (
                f" @t{first_div_t} ({summarize_div(eff_first_div)})"
                if first_div_t is not None
                else ""
            )
            ex_desc = ""
            if not extra_res["passed"] and not fail_on_extra_channels:
                ex_fd = extra_res["firstDivergence"]
                ex_desc = f" [extra@t{ex_fd['tick']}:{summarize_div(ex_fd)}]"
            br_desc = ""
            if not brain_res["passed"] and not fail_on_brain_prng:
                br_fd = brain_res["firstBrainPrngDivergence"]
                br_desc = f" [brain@t{br_fd['tick']}:{summarize_div(br_fd)}]"
            print(
                f"  [{rk} seg {seg_idx:2d}] {t_start:5d}..{t_end:5d} ({sd['savPath'].name:10s}) -> "
                f"{seg_class:13s} lock={seg_row['lockedTicks']:3d}/{seg_len:3d} "
                f"D1={d1['status']}({d1['comparedCount']}){div_desc}{ex_desc}{br_desc} [{seg_wall:.2f}s]",
                flush=True,
            )
            return seg_row

        eff_seg_workers = max(1, min(int(seg_workers), len(active_segs) or 1))
        if eff_seg_workers == 1:
            segments_out = [eval_one_segment(sd) for sd in active_segs]
        else:
            with ThreadPoolExecutor(max_workers=eff_seg_workers) as seg_pool:
                futs = [seg_pool.submit(eval_one_segment, sd) for sd in active_segs]
                segments_out = sorted((f.result() for f in futs), key=lambda r: int(r["segment"]))

    native_wall_s = round(time.monotonic() - t_n0, 2)
    n_exact = sum(1 for s in segments_out if s["status"] == "EXACT")
    n_ai_drift = sum(1 for s in segments_out if s["status"] == "AI_DRIFT_ONLY")
    n_sav_fail = sum(1 for s in segments_out if s["status"] == "SAV_LOAD_FAIL")
    n_sim_fail = sum(1 for s in segments_out if s["status"] == "SIM_FAIL")
    n_cmd_fail = sum(1 for s in segments_out if s["status"] == "CMD_FAIL")
    n_extra_fail = sum(1 for s in segments_out if not s.get("extraChannelsPassed", True))
    n_th_fail = sum(1 for s in segments_out if s.get("firstTerrainHashDivergence") is not None)
    n_ws_fail = sum(1 for s in segments_out if s.get("firstWizardStateDivergence") is not None)
    n_dp_fail = sum(1 for s in segments_out if s.get("firstDiplomacyDivergence") is not None)
    n_dg_fail = sum(1 for s in segments_out if s.get("firstDangerDivergence") is not None)
    n_mm_fail = sum(1 for s in segments_out if s.get("firstMagicMistDivergence") is not None)
    n_pt_fail = sum(1 for s in segments_out if s.get("firstPopTimersDivergence") is not None)
    n_epool_fail = sum(1 for s in segments_out if s.get("firstEffectPoolDivergence") is not None)
    n_dtp_fail = sum(1 for s in segments_out if s.get("firstDoorTrapPortalDivergence") is not None)
    n_or_fail = sum(1 for s in segments_out if s.get("firstOrderRouteDivergence") is not None)
    n_ob_fail = sum(1 for s in segments_out if s.get("firstOwnerBrainDivergence") is not None)
    n_brain_div = sum(1 for s in segments_out if s.get("firstBrainPrngDivergence") is not None)
    fail_segs = n_sav_fail + n_sim_fail + n_cmd_fail
    total_seg_ticks = sum(int(s["ticks"]) for s in segments_out)
    total_locked_ticks = sum(int(s["lockedTicks"]) for s in segments_out)

    if prune_passing and fail_segs == 0:
        for old in reg_dir.glob("oracle.bin*"):
            old.unlink(missing_ok=True)
        shutil.rmtree(saves_dir, ignore_errors=True)

    result = {
        "region": rk,
        "realm": realm,
        "regionId": region_id,
        "difficulty": difficulty,
        "baseTick": base_tick,
        "continuous": continuous,
        "botVictory": bot_victory,
        "botTicks": bot_ticks,
        "runTicks": run_ticks,
        "wineMaxTick": wine_max_tick,
        "wineExitReason": wine_exit_reason,
        "wineOutcome": scan["outcome"],
        "wineVictory": scan["victory"],
        "wineDefeat": scan["defeat"],
        "wineExperience": scan["totalExperience"],
        "oracleRecordCount": scan["recordCount"],
        "status": "PASS" if (segments_out and fail_segs == 0) else "FAIL",
        "segmentCount": len(segments_out),
        "exactSegments": n_exact,
        "aiDriftSegments": n_ai_drift,
        "savLoadFailSegments": n_sav_fail,
        "simFailSegments": n_sim_fail,
        "cmdFailSegments": n_cmd_fail,
        "extraChannelFailSegments": n_extra_fail,
        "terrainHashFailSegments": n_th_fail,
        "wizardStateFailSegments": n_ws_fail,
        "diplomacyFailSegments": n_dp_fail,
        "dangerFailSegments": n_dg_fail,
        "magicMistFailSegments": n_mm_fail,
        "popTimersFailSegments": n_pt_fail,
        "effectPoolFailSegments": n_epool_fail,
        "doorTrapPortalFailSegments": n_dtp_fail,
        "orderRouteFailSegments": n_or_fail,
        "ownerBrainFailSegments": n_ob_fail,
        "brainPrngDivergentSegments": n_brain_div,
        "failSegments": fail_segs,
        "totalSegmentTicks": total_seg_ticks,
        "totalLockedTicks": total_locked_ticks,
        "wineWallSeconds": wine_wall_s,
        "nativeWallSeconds": native_wall_s,
        "totalWallSeconds": round(time.monotonic() - t0, 2),
        "outputDiskMb": dir_size_mb(reg_dir),
        "segments": segments_out,
    }
    (reg_dir / "region_result.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    return result


def write_leaderboard(
    out_root: Path,
    results: dict[str, dict[str, Any]],
    started_wall: float,
    *,
    continuous: bool | None = None,
) -> None:
    ordered: list[dict[str, Any]] = []
    for realm, rid in ALL_37_REGIONS:
        rk = region_key(realm, rid)
        if rk in results:
            ordered.append(results[rk])

    ok_regions = [r for r in ordered if r.get("status") == "PASS"]
    fail_regions = [r for r in ordered if r.get("status") != "PASS"]
    total_segs = sum(int(r.get("segmentCount", 0)) for r in ordered if "segmentCount" in r)
    exact_segs = sum(int(r.get("exactSegments", 0)) for r in ordered)
    ai_segs = sum(int(r.get("aiDriftSegments", 0)) for r in ordered)
    sav_fail_segs = sum(int(r.get("savLoadFailSegments", 0)) for r in ordered)
    sim_fail_segs = sum(int(r.get("simFailSegments", 0)) for r in ordered)
    cmd_fail_segs = sum(int(r.get("cmdFailSegments", 0)) for r in ordered)
    extra_fail_segs = sum(int(r.get("extraChannelFailSegments", 0)) for r in ordered)
    th_fail_segs = sum(int(r.get("terrainHashFailSegments", 0)) for r in ordered)
    ws_fail_segs = sum(int(r.get("wizardStateFailSegments", 0)) for r in ordered)
    dp_fail_segs = sum(int(r.get("diplomacyFailSegments", 0)) for r in ordered)
    dg_fail_segs = sum(int(r.get("dangerFailSegments", 0)) for r in ordered)
    mm_fail_segs = sum(int(r.get("magicMistFailSegments", 0)) for r in ordered)
    pt_fail_segs = sum(int(r.get("popTimersFailSegments", 0)) for r in ordered)
    epool_fail_segs = sum(int(r.get("effectPoolFailSegments", 0)) for r in ordered)
    dtp_fail_segs = sum(int(r.get("doorTrapPortalFailSegments", 0)) for r in ordered)
    or_fail_segs = sum(int(r.get("orderRouteFailSegments", 0)) for r in ordered)
    ob_fail_segs = sum(int(r.get("ownerBrainFailSegments", 0)) for r in ordered)
    brain_div_segs = sum(int(r.get("brainPrngDivergentSegments", 0)) for r in ordered)
    brain_caller_counts: dict[str, int] = {}
    for r in ordered:
        for seg in r.get("segments") or []:
            bfd = seg.get("firstBrainPrngDivergence")
            if not isinstance(bfd, dict):
                continue
            callers = []
            if bfd.get("wineCallerVa"):
                callers.append(str(bfd["wineCallerVa"]))
            elif bfd.get("wineCallers"):
                callers.extend(str(c) for c in bfd["wineCallers"] if c)
            for cva in callers or ["(native-only)"]:
                brain_caller_counts[cva] = brain_caller_counts.get(cva, 0) + 1
    top_brain_callers = sorted(brain_caller_counts.items(), key=lambda kv: (-kv[1], kv[0]))[:10]
    total_ticks = sum(int(r.get("totalSegmentTicks", 0)) for r in ordered)
    locked_ticks = sum(int(r.get("totalLockedTicks", 0)) for r in ordered)
    total_disk_mb = round(sum(float(r.get("outputDiskMb", 0.0)) for r in ordered), 2)
    elapsed_s = round(time.monotonic() - started_wall, 1)

    is_continuous = (
        bool(continuous)
        if continuous is not None
        else (
            bool(ordered)
            and all(bool(r.get("continuous", False)) for r in ordered if "error" not in r)
        )
    )
    agg = {
        "updatedAt": datetime.now().isoformat(timespec="seconds"),
        "continuous": is_continuous,
        "completedRegions": len(ordered),
        "passRegions": len(ok_regions),
        "failRegions": len(fail_regions),
        "totalSegments": total_segs,
        "exactSegments": exact_segs,
        "aiDriftSegments": ai_segs,
        "savLoadFailSegments": sav_fail_segs,
        "simFailSegments": sim_fail_segs,
        "cmdFailSegments": cmd_fail_segs,
        "extraChannelFailSegments": extra_fail_segs,
        "terrainHashFailSegments": th_fail_segs,
        "wizardStateFailSegments": ws_fail_segs,
        "diplomacyFailSegments": dp_fail_segs,
        "dangerFailSegments": dg_fail_segs,
        "magicMistFailSegments": mm_fail_segs,
        "popTimersFailSegments": pt_fail_segs,
        "effectPoolFailSegments": epool_fail_segs,
        "doorTrapPortalFailSegments": dtp_fail_segs,
        "orderRouteFailSegments": or_fail_segs,
        "ownerBrainFailSegments": ob_fail_segs,
        "brainPrngDivergentSegments": brain_div_segs,
        "topBrainPrngCallers": [{"callerVa": cva, "segments": cnt} for cva, cnt in top_brain_callers],
        "totalSegmentTicks": total_ticks,
        "totalLockedTicks": locked_ticks,
        "totalDiskMb": total_disk_mb,
        "freeDiskGib": round(free_disk_gib(out_root), 2),
        "elapsedWallSeconds": elapsed_s,
        "regions": ordered,
    }
    (out_root / "summary.json").write_text(json.dumps(agg, indent=2) + "\n", encoding="utf-8")

    oracle_fail_note = ""
    if th_fail_segs or ws_fail_segs or dp_fail_segs or dg_fail_segs:
        oracle_fail_note = (
            f", oracle-5ch fails: th={th_fail_segs}/ws={ws_fail_segs}/dip={dp_fail_segs}/dng={dg_fail_segs}"
        )
    if mm_fail_segs or pt_fail_segs or epool_fail_segs or dtp_fail_segs or or_fail_segs or ob_fail_segs:
        oracle_fail_note += (
            f", sim-6ch fails: mm={mm_fail_segs}/pop={pt_fail_segs}/ep={epool_fail_segs}"
            f"/dtp={dtp_fail_segs}/ord={or_fail_segs}/ob={ob_fail_segs}"
        )
    mode_title = "Continuous" if is_continuous else "Segmented"
    md = [
        f"# 37-Region End-to-End {mode_title} Tick-by-Tick Simulation Parity Leaderboard",
        "",
        f"- **Updated:** {agg['updatedAt']} (elapsed {elapsed_s}s / {elapsed_s/3600.0:.2f}h)",
        f"- **Regions:** {agg['passRegions']} PASS, {agg['failRegions']} FAIL ({agg['completedRegions']} finished)",
        f"- **Segments:** {total_segs} total — **{exact_segs} EXACT**, {ai_segs} AI_DRIFT_ONLY, **{sav_fail_segs} SAV_LOAD_FAIL**, **{sim_fail_segs} SIM_FAIL**, **{cmd_fail_segs} CMD_FAIL** (extra-channel fails: {extra_fail_segs}{oracle_fail_note}, brain-PRNG divs: {brain_div_segs})",
        f"- **Ticks:** {locked_ticks:,} locked / {total_ticks:,} segment ticks",
        f"- **Storage:** {total_disk_mb} MB used, {agg['freeDiskGib']} GiB free",
        "",
        "| Region | Status | Wine MaxT | Outcome | Segs | EXACT | AI_DRIFT | SAV_FAIL | SIM_FAIL | CMD_FAIL | Locked / Ticks | Wine (s) | Native (s) | Disk (MB) |",
        "| --- | --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |",
    ]
    for r in ordered:
        if "error" in r:
            err = str(r["error"]).replace("\n", " ")[:100]
            md.append(f"| {r['region']} | ERROR | - | `{err}` | - | - | - | - | - | - | - | - | - | - |")
            continue
        md.append(
            f"| {r['region']} | {r['status']} | {r['wineMaxTick']} | {r['wineOutcome']} | "
            f"{r['segmentCount']} | {r['exactSegments']} | {r['aiDriftSegments']} | "
            f"{r['savLoadFailSegments']} | {r['simFailSegments']} | {r['cmdFailSegments']} | "
            f"{r['totalLockedTicks']}/{r['totalSegmentTicks']} | "
            f"{r['wineWallSeconds']} | {r['nativeWallSeconds']} | {r['outputDiskMb']} |"
        )

    failing_rows: list[tuple[str, dict[str, Any]]] = []
    for r in ordered:
        for seg in r.get("segments") or []:
            if seg.get("status") in ("SAV_LOAD_FAIL", "SIM_FAIL", "CMD_FAIL"):
                failing_rows.append((r["region"], seg))

    if failing_rows:
        md.extend([
            "",
            "## Failing Segments Breakdown",
            "",
            "| Region | Seg | .sav | Window | Status | Lock | First Div Tick | First Divergence |",
            "| --- | ---: | --- | --- | --- | ---: | ---: | --- |",
        ])
        for rk, seg in failing_rows[:120]:
            fdt = seg.get("firstDivergingTick")
            div_s = (
                summarize_div(seg.get("firstDivergence"))
                if seg["status"] != "CMD_FAIL"
                else str(seg.get("d1Mismatches", [])[:1])[:100]
            )
            md.append(
                f"| {rk} | {seg['segment']} | `{seg['savFile']}` | "
                f"{seg['tickStart']}..{seg['tickEnd']} | **{seg['status']}** | "
                f"{seg['lockedTicks']}/{seg['ticks']} | {fdt if fdt is not None else '-'} | `{div_s}` |"
            )

    (out_root / "leaderboard.md").write_text("\n".join(md) + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", type=Path, required=True)
    ap.add_argument("--regions", default="all", help="Comma list (e.g. Celtic:8,Greek:9) or 'all'")
    ap.add_argument("--realms", nargs="*", default=None, help="Filter realms (e.g. Celtic Greek Medieval)")
    ap.add_argument("--reanchor-every", type=int, default=500, help="Periodic Wine .sav re-anchor cadence (0 = un-reanchored)")
    ap.add_argument("--max-ticks", type=int, default=0, help="Cap ticks per region (0 = run bot to victory)")
    ap.add_argument("--seed", type=int, default=18)
    ap.add_argument("--quiet-wait", type=int, default=10, help="Max ticks to defer periodic save for in-flight projectiles")
    ap.add_argument("--workers", type=int, default=2, help="Parallel region workers (1..2 with Wine, up to 4 with --skip-wine)")
    ap.add_argument("--seg-workers", type=int, default=4, help="Parallel Native segment diff workers per region")
    ap.add_argument("--timeout-per-region", type=int, default=0, help="Per-region Wine timeout in seconds (0 = auto)")
    ap.add_argument("--min-free-gb", type=float, default=11.0, help="Abort cleanly if free disk space falls below this GiB floor")
    ap.add_argument("--skip-wine", action="store_true", help="Offline re-check using cached oracle.bin.zst + saves/ms_*.sav")
    ap.add_argument("--resume", action="store_true", help="Skip regions that already have a completed region_result.json")
    ap.add_argument("--prune-passing", action="store_true", help="Delete cached oracle.bin.* and .sav files for 0-FAIL regions")
    ap.add_argument("--segments", default="", help="Optional comma list of segment indices to check (e.g. 0,4,10)")
    ap.add_argument("--no-compare-effect-positions", dest="compare_effect_positions", action="store_false", default=True, help="Disable locked-prefix trajectory effectPositions checks")
    ap.add_argument("--no-compare-anim-sequences", dest="compare_anim_sequences", action="store_false", default=True, help="Disable locked-prefix creature body animSequences checks")
    ap.add_argument("--no-compare-sounds-2d", dest="compare_sounds_2d", action="store_false", default=True, help="Disable locked-prefix direct gameplay sounds2d checks")
    ap.add_argument("--no-compare-fow", dest="compare_fow", action="store_false", default=True, help="Disable locked-prefix FOW shroud/live grid hash & per-owner visibility checks")
    ap.add_argument("--compare-terrain-hash", action="store_true", default=False, help="Enable locked-prefix 3D terrain grid hash checks (REC_TERRAIN_HASH)")
    ap.add_argument("--compare-wizard-state", action="store_true", default=False, help="Enable locked-prefix wizard spellbook/cooldown/talisman & campaign carry-over checks (REC_WIZARD_STATE, REC_CAMPAIGN_STATE)")
    ap.add_argument("--compare-diplomacy-danger", action="store_true", default=False, help="Enable locked-prefix 8x8 diplomacy matrix & regional danger hash checks (REC_DIPLOMACY, REC_DANGER_HASH)")
    ap.add_argument("--compare-oracle-channels", action="store_true", default=False, help="Enable all 3 core MnmOracle.dll channel groups (terrainHash + wizardState + diplomacyDanger)")
    ap.add_argument("--compare-magic-mist", action="store_true", default=False, help="Enable locked-prefix Magic Mist column hash checks (REC_MAGIC_MIST_HASH)")
    ap.add_argument("--compare-pop-timers", action="store_true", default=False, help="Enable locked-prefix PoP 15x8 intel & Mana Sprite spawner checks (REC_POP_TIMERS_HASH)")
    ap.add_argument("--compare-effect-pool", action="store_true", default=False, help="Enable locked-prefix effect pool multiset hash checks (REC_EFFECT_POOL_HASH)")
    ap.add_argument("--compare-door-trap-portal", action="store_true", default=False, help="Enable locked-prefix door/trap/portal state checks (REC_DOOR_TRAP_PORTAL)")
    ap.add_argument("--compare-order-route", action="store_true", default=False, help="Enable locked-prefix creature facing/route/order-queue hash checks (REC_ORDER_ROUTE_HASH)")
    ap.add_argument("--compare-owner-brain", action="store_true", default=False, help="Enable locked-prefix Brain 0/1 OwnerBrain summary hash checks (REC_OWNER_BRAIN_HASH)")
    ap.add_argument("--compare-sim-channels", action="store_true", default=False, help="Enable all 6 new simulation channels (magicMist + popTimers + effectPool + doorTrapPortal + orderRoute + ownerBrain)")
    ap.add_argument("--require-oracle-records", action="store_true", default=False, help="Fail closed with missingRecords if an enabled oracle channel has 0 compared ticks on a non-empty locked prefix")
    ap.add_argument("--no-fail-on-extra-channels", dest="fail_on_extra_channels", action="store_false", default=True, help="Report locked-prefix extra-channel divergences without failing segments")
    ap.add_argument("--no-compare-brain-prng", dest="compare_brain_prng", action="store_false", default=True, help="Disable OwnerBrain AI PRNG (0x006a29d8) diagnostic diffing")
    ap.add_argument("--fail-on-brain-prng", action="store_true", default=False, help="Treat OwnerBrain AI PRNG (0x006a29d8) divergences as SIM_FAIL")
    ap.add_argument("--pe32-ownerbrain-lockstep", action="store_true", default=False, help="Enable exact PE32 dual-OwnerBrain tick-for-tick lockstep mode")
    ap.add_argument(
        "--continuous",
        action="store_true",
        default=False,
        help="Run Native continuously from ms_0.sav to end of mission without periodic .sav reloads (mirrors cached Wine reseeds under --skip-wine; sets reanchorEvery=0 for live Wine)",
    )
    ap.add_argument("--bot-bin", type=Path, default=None)
    ap.add_argument("--dump-bin", type=Path, default=None)
    args = ap.parse_args(argv)

    main_repo = oracle_v4.find_main_repo()
    install_dir = oracle_v4.resolve_media_dir(None, "game-clean")
    bot_bin = resolve_binary(
        args.bot_bin,
        [
            REPO / "working/build/sim-sweep-37/native-campaign-37region-completion-test",
            REPO / "working/build/native-encounter/native-campaign-37region-completion-test",
            main_repo / "working/build/native-encounter/native-campaign-37region-completion-test",
        ],
        "native-campaign-37region-completion-test",
    )
    dump_bin = resolve_binary(
        args.dump_bin,
        [
            REPO / "working/build/sim-sweep-37/native-pe32-parity-dump",
            REPO / "working/build/native-encounter/native-pe32-parity-dump",
            main_repo / "working/build/native-encounter/native-pe32-parity-dump",
        ],
        "native-pe32-parity-dump",
    )

    out_root = args.out.resolve()
    out_root.mkdir(parents=True, exist_ok=True)
    started_wall = time.monotonic()

    selected = parse_regions(args.regions, args.realms)
    segment_filter: set[int] | None = None
    if args.segments.strip():
        segment_filter = {int(tok.strip()) for tok in args.segments.split(",") if tok.strip()}

    results: dict[str, dict[str, Any]] = {}
    for realm, rid in ALL_37_REGIONS:
        rk = region_key(realm, rid)
        rp = out_root / rk / "region_result.json"
        if rp.is_file():
            try:
                data = json.loads(rp.read_text(encoding="utf-8"))
                if data.get("status") in ("PASS", "FAIL"):
                    results[rk] = data
            except Exception:
                pass

    todo: list[tuple[str, int]] = []
    for realm, rid in selected:
        rk = region_key(realm, rid)
        if args.resume and rk in results:
            r = results[rk]
            print(
                f"[RESUME-SKIP] {rk}: status={r['status']} segs={r['segmentCount']} "
                f"(exact={r['exactSegments']}, drift={r['aiDriftSegments']}, fail={r['failSegments']})",
                flush=True,
            )
            continue
        todo.append((realm, rid))

    max_workers = (8 if args.continuous else 4) if args.skip_wine else 2
    workers = max(1, min(max_workers, int(args.workers)))
    eff_reanchor_banner = 0 if args.continuous else args.reanchor_every
    mode_banner = "Continuous" if args.continuous else "Segmented"
    print(
        f"=== 37-Region {mode_banner} Tick-by-Tick Simulation Parity Sweep ===\n"
        f"Selected: {len(selected)} ({len(todo)} to run), continuous={args.continuous}, "
        f"reanchorEvery={eff_reanchor_banner}, "
        f"skipWine={args.skip_wine}, prunePassing={args.prune_passing}, workers={workers}, "
        f"freeDisk={free_disk_gib(out_root):.2f} GiB (floor={args.min_free_gb:.1f} GiB)\n"
        f"Bot: {bot_bin}\nDump: {dump_bin}\nOutput: {out_root}",
        flush=True,
    )

    if todo:
        avail_gb = free_disk_gib(out_root)
        if avail_gb < args.min_free_gb:
            print(
                f"[ABORT] Free disk {avail_gb:.2f} GiB < floor {args.min_free_gb:.1f} GiB",
                file=sys.stderr,
                flush=True,
            )
            write_leaderboard(out_root, results, started_wall, continuous=args.continuous)
            return 2

    # Run in batches of `workers` so we check free disk space cleanly between batches
    for b_idx in range(0, len(todo), workers):
        avail_gb = free_disk_gib(out_root)
        if avail_gb < args.min_free_gb:
            print(
                f"[ABORT] Free disk {avail_gb:.2f} GiB < floor {args.min_free_gb:.1f} GiB",
                file=sys.stderr,
                flush=True,
            )
            write_leaderboard(out_root, results, started_wall, continuous=args.continuous)
            return 2

        batch = todo[b_idx : b_idx + workers]
        with ThreadPoolExecutor(max_workers=len(batch)) as pool:
            fut_map = {
                pool.submit(
                    process_one_region,
                    realm,
                    rid,
                    install_dir=install_dir,
                    out_dir=out_root,
                    bot_bin=bot_bin,
                    dump_bin=dump_bin,
                    reanchor_every=args.reanchor_every,
                    max_ticks_opt=args.max_ticks,
                    seed=args.seed,
                    quiet_wait=args.quiet_wait,
                    timeout_per_region=args.timeout_per_region,
                    skip_wine=args.skip_wine,
                    prune_passing=args.prune_passing,
                    segment_filter=segment_filter,
                    seg_workers=args.seg_workers,
                    compare_effect_positions=args.compare_effect_positions,
                    compare_anim_sequences=args.compare_anim_sequences,
                    compare_sounds_2d=args.compare_sounds_2d,
                    compare_fow=args.compare_fow,
                    compare_terrain_hash=(args.compare_terrain_hash or args.compare_oracle_channels),
                    compare_wizard_state=(args.compare_wizard_state or args.compare_oracle_channels),
                    compare_diplomacy_danger=(args.compare_diplomacy_danger or args.compare_oracle_channels),
                    compare_magic_mist=(args.compare_magic_mist or args.compare_sim_channels),
                    compare_pop_timers=(args.compare_pop_timers or args.compare_sim_channels),
                    compare_effect_pool=(args.compare_effect_pool or args.compare_sim_channels),
                    compare_door_trap_portal=(args.compare_door_trap_portal or args.compare_sim_channels),
                    compare_order_route=(args.compare_order_route or args.compare_sim_channels),
                    compare_owner_brain=(args.compare_owner_brain or args.compare_sim_channels),
                    require_oracle_records=args.require_oracle_records,
                    fail_on_extra_channels=args.fail_on_extra_channels,
                    compare_brain_prng=args.compare_brain_prng,
                    fail_on_brain_prng=args.fail_on_brain_prng,
                    pe32_ownerbrain_lockstep=args.pe32_ownerbrain_lockstep,
                    continuous=args.continuous,
                ): (realm, rid)
                for realm, rid in batch
            }
            for fut in as_completed(fut_map):
                realm, rid = fut_map[fut]
                rk = region_key(realm, rid)
                try:
                    row = fut.result()
                    results[rk] = row
                    print(
                        f"[{row['status']:5s}] {rk:12s} | segs={row['segmentCount']:2d} "
                        f"(exact={row['exactSegments']}, drift={row['aiDriftSegments']}, "
                        f"savFail={row['savLoadFailSegments']}, simFail={row['simFailSegments']}, "
                        f"cmdFail={row['cmdFailSegments']}) "
                        f"lock={row['totalLockedTicks']}/{row['totalSegmentTicks']} "
                        f"wine={row['wineWallSeconds']}s native={row['nativeWallSeconds']}s "
                        f"disk={row['outputDiskMb']}MB",
                        flush=True,
                    )
                except Exception as exc:
                    results[rk] = {
                        "region": rk,
                        "realm": realm,
                        "regionId": rid,
                        "status": "ERROR",
                        "error": str(exc),
                    }
                    print(f"[ERROR] {rk:12s} | {exc}", file=sys.stderr, flush=True)
                write_leaderboard(out_root, results, started_wall, continuous=args.continuous)

    write_leaderboard(out_root, results, started_wall, continuous=args.continuous)
    print(f"\nLeaderboard: {out_root / 'leaderboard.md'}", flush=True)
    failed = sum(1 for r in results.values() if r.get("status") != "PASS")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
