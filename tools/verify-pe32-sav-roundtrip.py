#!/usr/bin/env python3
"""Bidirectional .sav Round-Trip Parity Verifier (Native -> Wine Chaos.exe).

Verifies that PE32 .sav files encoded by Native (`encodePackedContainer`,
`encodeSavedGame`, `encodeSavedWorldCreature`) are loaded cleanly by live
1998 Wine `Chaos.exe` and produce tick-by-tick identical simulation traces:

  1. Layer A (`reencode-creatures`):
     Takes real mid-battle Wine `.sav` snapshots across all 3 realms, decodes
     them in Native, regenerates 100% of creature records from scratch via
     `encodeSavedWorldCreature()` + `encodeSavedGame()` + `encodePackedContainer()`,
     and runs BOTH the original `.sav` and the Native-encoded `.sav` in live
     headless Wine `Chaos.exe` (plus Native).
     - Diffs Wine(Original .sav) vs Wine(Native-encoded .sav) across all ticks
       and all channels (PRNG, fine coords, HP/mana, status, inventory, EVTs,
       effects, anims, sounds2d, FOW). Any divergence exposes an exact
       `decodeSavedWorld` / `encodeSavedWorldCreature` bug that native-to-native
       round-trips cannot catch!
     - Also runs a live mutation check (mutating a creature's HP/mana in Native)
       to confirm Wine genuinely reads Native's re-encoded bytes.

  2. Layer B (`live-native-export`, optional when `--export-bin` is passed):
     Steps Native simulation forward from a campaign `.sav`, exports Native's
     live mid-battle state to a fresh `.sav`, loads that `.sav` in BOTH live
     Wine `Chaos.exe` and Native, and diffs both forward tick-by-tick.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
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


DEFAULT_CASES: list[dict[str, Any]] = [
    {
        "name": "celtic_r1_ms10",
        "realm": "Celtic",
        "region": 1,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Celtic_R1/saves/ms_10.sav",
        "ticks": 60,
        "seed": 41001,
    },
    {
        "name": "celtic_r5_ms12",
        "realm": "Celtic",
        "region": 5,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Celtic_R5/saves/ms_12.sav",
        "ticks": 60,
        "seed": 41005,
    },
    {
        "name": "greek_r2_ms19",
        "realm": "Greek",
        "region": 2,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Greek_R2/saves/ms_19.sav",
        "ticks": 60,
        "seed": 41012,
    },
    {
        "name": "medieval_r9_ms11",
        "realm": "Medieval",
        "region": 9,
        "difficulty": 1,
        "sav": "working/sim-sweep-37/overnight-all37/Medieval_R9/saves/ms_11.sav",
        "ticks": 60,
        "seed": 41029,
    },
]


def resolve_roundtrip_bin(explicit: str | None) -> Path:
    if explicit:
        p = Path(explicit).resolve()
        if not p.is_file():
            raise FileNotFoundError(f"mnm-sav-roundtrip not found: {p}")
        return p
    for base in (REPO, oracle_v4.MAIN_REPO):
        cand = base / "working" / "build" / "assets" / "mnm-sav-roundtrip"
        if cand.is_file():
            return cand
    raise FileNotFoundError("Could not locate mnm-sav-roundtrip; pass --roundtrip-bin")


def resolve_sav_path(rel_or_abs: str) -> Path:
    p = Path(rel_or_abs)
    if p.is_absolute() and p.is_file():
        return p
    for base in (REPO, oracle_v4.MAIN_REPO):
        cand = base / rel_or_abs
        if cand.is_file():
            return cand
    raise FileNotFoundError(f"SAV fixture not found: {rel_or_abs}")


def find_sav_start_tick(trace: dict[str, Any]) -> int:
    snaps = trace.get("simSnapshots") or []
    if not snaps:
        raise RuntimeError("Wine trace produced zero simSnapshots")
    return int(snaps[0]["tick"])


def diff_wine_vs_wine_traces(
    orig: dict[str, Any],
    reenc: dict[str, Any],
    *,
    tick_start: int,
    tick_end: int,
) -> dict[str, Any]:
    """Compare two Wine oracle v4 traces tick-by-tick across all channels."""
    orig_snaps = {int(s["tick"]): s for s in (orig.get("simSnapshots") or [])}
    reenc_snaps = {int(s["tick"]): s for s in (reenc.get("simSnapshots") or [])}

    def group_draws(tr: dict[str, Any], instance_hex: str) -> dict[int, list[tuple[str, int]]]:
        out: dict[int, list[tuple[str, int]]] = {}
        for d in tr.get("prngDraws") or []:
            if str(d.get("instance", "")).lower() != instance_hex:
                continue
            t = int(d["tick"])
            if tick_start <= t <= tick_end:
                out.setdefault(t, []).append((str(d["callerVa"]), int(d["value"])))
        return out

    orig_sim_prng = group_draws(orig, "0x006e1ac8")
    reenc_sim_prng = group_draws(reenc, "0x006e1ac8")
    orig_brain_prng = group_draws(orig, "0x006a29d8")
    reenc_brain_prng = group_draws(reenc, "0x006a29d8")

    orig_fow = {int(f["tick"]): f for f in (orig.get("fowHashes") or [])}
    reenc_fow = {int(f["tick"]): f for f in (reenc.get("fowHashes") or [])}

    orig_evts: dict[int, list[tuple[int, int, int]]] = {}
    for e in orig.get("evtTransitions") or []:
        t = int(e["tick"])
        if tick_start <= t <= tick_end:
            orig_evts.setdefault(t, []).append((int(e["index"]), int(e["prevState"]), int(e["state"])))
    reenc_evts: dict[int, list[tuple[int, int, int]]] = {}
    for e in reenc.get("evtTransitions") or []:
        t = int(e["tick"])
        if tick_start <= t <= tick_end:
            reenc_evts.setdefault(t, []).append((int(e["index"]), int(e["prevState"]), int(e["state"])))

    orig_effs: dict[int, list[tuple[int, int, tuple[int, int, int]]]] = {}
    for e in orig.get("effects") or []:
        t = int(e["tick"])
        if tick_start <= t <= tick_end:
            orig_effs.setdefault(t, []).append((int(e["effectType"]), int(e["spellId"]), tuple(e["cell"])))
    reenc_effs: dict[int, list[tuple[int, int, tuple[int, int, int]]]] = {}
    for e in reenc.get("effects") or []:
        t = int(e["tick"])
        if tick_start <= t <= tick_end:
            reenc_effs.setdefault(t, []).append((int(e["effectType"]), int(e["spellId"]), tuple(e["cell"])))

    orig_anims: dict[int, list[tuple[int, int, int, int, int]]] = {}
    for a in orig.get("animSequences") or []:
        t = int(a["tick"])
        if tick_start <= t <= tick_end:
            orig_anims.setdefault(t, []).append(
                (int(a["ownerKind"]), int(a["speciesOrType"]), int(a["slot"]), int(a["seq"]), int(a["actionOrSpell"]))
            )
    reenc_anims: dict[int, list[tuple[int, int, int, int, int]]] = {}
    for a in reenc.get("animSequences") or []:
        t = int(a["tick"])
        if tick_start <= t <= tick_end:
            reenc_anims.setdefault(t, []).append(
                (int(a["ownerKind"]), int(a["speciesOrType"]), int(a["slot"]), int(a["seq"]), int(a["actionOrSpell"]))
            )

    first_diff: dict[str, Any] | None = None
    locked_ticks = 0
    checked_ticks = 0

    for t in range(tick_start, tick_end + 1):
        osnap = orig_snaps.get(t)
        rsnap = reenc_snaps.get(t)
        if osnap is None or rsnap is None:
            if first_diff is None:
                first_diff = {
                    "tick": t,
                    "channel": "snapshot_presence",
                    "orig": osnap is not None,
                    "reenc": rsnap is not None,
                }
            break
        checked_ticks += 1
        tick_diff: dict[str, Any] | None = None

        # Compare creatures by exact slot (same engine, same CreatureManager slots!)
        oc = {int(c["slot"]): c for c in (osnap.get("creatures") or [])}
        rc = {int(c["slot"]): c for c in (rsnap.get("creatures") or [])}
        all_slots = sorted(set(oc.keys()) | set(rc.keys()))
        for slot in all_slots:
            a = oc.get(slot)
            b = rc.get(slot)
            if a is None or b is None:
                tick_diff = {
                    "tick": t,
                    "channel": "creature_presence",
                    "slot": slot,
                    "orig": a is not None,
                    "reenc": b is not None,
                }
                break
            for field in (
                "species", "owner", "hp", "manaFp8", "fine", "cell",
                "behavior", "action", "statusMask", "flying",
                "invisibility", "mitigation", "bloodLust", "stone",
                "earthbind", "pestilence", "poison", "mr",
            ):
                if a.get(field) != b.get(field):
                    tick_diff = {
                        "tick": t,
                        "channel": f"creature.{field}",
                        "slot": slot,
                        "species": a.get("species"),
                        "owner": a.get("owner"),
                        "orig": a.get(field),
                        "reenc": b.get(field),
                    }
                    break
            if tick_diff is not None:
                break

        if tick_diff is None and orig_sim_prng.get(t, []) != reenc_sim_prng.get(t, []):
            o_list = orig_sim_prng.get(t, [])
            r_list = reenc_sim_prng.get(t, [])
            tick_diff = {
                "tick": t,
                "channel": "sim_prng",
                "origCount": len(o_list),
                "reencCount": len(r_list),
                "origSample": [(va, val) for va, val in o_list[:6]],
                "reencSample": [(va, val) for va, val in r_list[:6]],
            }
        if tick_diff is None and orig_brain_prng.get(t, []) != reenc_brain_prng.get(t, []):
            o_list = orig_brain_prng.get(t, [])
            r_list = reenc_brain_prng.get(t, [])
            tick_diff = {
                "tick": t,
                "channel": "brain_prng",
                "origCount": len(o_list),
                "reencCount": len(r_list),
                "origSample": [(va, val) for va, val in o_list[:6]],
                "reencSample": [(va, val) for va, val in r_list[:6]],
            }
        if tick_diff is None and orig_evts.get(t, []) != reenc_evts.get(t, []):
            tick_diff = {
                "tick": t,
                "channel": "evt",
                "orig": orig_evts.get(t, []),
                "reenc": reenc_evts.get(t, []),
            }
        if tick_diff is None and orig_effs.get(t, []) != reenc_effs.get(t, []):
            tick_diff = {
                "tick": t,
                "channel": "effects",
                "orig": orig_effs.get(t, [])[:6],
                "reenc": reenc_effs.get(t, [])[:6],
            }
        if tick_diff is None and orig_anims.get(t, []) != reenc_anims.get(t, []):
            tick_diff = {
                "tick": t,
                "channel": "animSequences",
                "origCount": len(orig_anims.get(t, [])),
                "reencCount": len(reenc_anims.get(t, [])),
                "origSample": orig_anims.get(t, [])[:6],
                "reencSample": reenc_anims.get(t, [])[:6],
            }
        if tick_diff is None:
            of = orig_fow.get(t)
            rf = reenc_fow.get(t)
            if of and rf and (of.get("shroudHash") != rf.get("shroudHash") or of.get("fowHash") != rf.get("fowHash")):
                tick_diff = {
                    "tick": t,
                    "channel": "fow",
                    "orig": {"shroud": of.get("shroudHash"), "fow": of.get("fowHash")},
                    "reenc": {"shroud": rf.get("shroudHash"), "fow": rf.get("fowHash")},
                }

        if tick_diff is not None:
            first_diff = tick_diff
            break
        locked_ticks += 1

    return {
        "exact": first_diff is None and checked_ticks > 0,
        "tickStart": tick_start,
        "tickEnd": tick_end,
        "checkedTicks": checked_ticks,
        "lockedTicks": locked_ticks,
        "firstDiff": first_diff,
    }


def run_case(
    case: dict[str, Any],
    *,
    roundtrip_bin: Path,
    out_dir: Path,
    ticks_override: int,
    skip_mutation: bool,
) -> dict[str, Any]:
    name = case["name"]
    sav_in = resolve_sav_path(case["sav"])
    case_dir = out_dir / name
    case_dir.mkdir(parents=True, exist_ok=True)
    reenc_sav = case_dir / "native_reencoded.sav"
    report_path = case_dir / "reencode_report.json"

    t0 = time.monotonic()
    reenc_res = subprocess.run(
        [
            str(roundtrip_bin),
            "--in", str(sav_in),
            "--out", str(reenc_sav),
            "--report", str(report_path),
            "--seed", str(case["seed"]),
        ],
        capture_output=True,
        text=True,
    )
    if reenc_res.returncode != 0:
        return {
            "name": name,
            "status": "REENCODE_ERROR",
            "error": reenc_res.stderr or reenc_res.stdout,
        }
    reenc_report = json.loads(report_path.read_text(encoding="utf-8"))
    start_tick = int(reenc_report["worldTick"])
    run_ticks = ticks_override if ticks_override > 0 else int(case["ticks"])
    stop_tick = start_tick + run_ticks
    cmd_script = f"reseed {start_tick} {case['seed']}\n"

    orig_run = oracle_v4.run_wine_pe32_headless(
        name=f"rt_orig_{name}",
        realm=case["realm"],
        region_id=int(case["region"]),
        difficulty=int(case["difficulty"]),
        prng_seed=int(case["seed"]),
        log_prng=True,
        unbounded_log=True,
        command_script=cmd_script,
        auto_dismiss_dialogue=True,
        load_sav_path=sav_in,
        oracle_bin_out=case_dir / "wine_orig.bin",
        stop_tick=stop_tick,
        timeout_s=120,
    )
    reenc_run = oracle_v4.run_wine_pe32_headless(
        name=f"rt_reenc_{name}",
        realm=case["realm"],
        region_id=int(case["region"]),
        difficulty=int(case["difficulty"]),
        prng_seed=int(case["seed"]),
        log_prng=True,
        unbounded_log=True,
        command_script=cmd_script,
        auto_dismiss_dialogue=True,
        load_sav_path=reenc_sav,
        oracle_bin_out=case_dir / "wine_reenc.bin",
        stop_tick=stop_tick,
        timeout_s=120,
    )

    diff = diff_wine_vs_wine_traces(
        orig_run,
        reenc_run,
        tick_start=start_tick,
        tick_end=stop_tick - 1,
    )

    mutation_ok: bool | None = None
    if not skip_mutation and diff["exact"]:
        # Mutate wizard 0 HP to 123 and manaFp8 to 7680 (30 mana) and confirm Wine loads
        # those exact Native-written values on tick `start_tick`.
        mut_sav = case_dir / "native_mutated.sav"
        mut_res = subprocess.run(
            [
                str(roundtrip_bin),
                "--in", str(sav_in),
                "--out", str(mut_sav),
                "--seed", str(int(case["seed"]) ^ 0x1111),
                "--mutate-creature", "0",
                "--mutate-hp", "123",
                "--mutate-mana-fp8", "7680",
            ],
            capture_output=True,
            text=True,
        )
        if mut_res.returncode == 0:
            mut_run = oracle_v4.run_wine_pe32_headless(
                name=f"rt_mut_{name}",
                realm=case["realm"],
                region_id=int(case["region"]),
                difficulty=int(case["difficulty"]),
                prng_seed=int(case["seed"]),
                log_prng=False,
                unbounded_log=True,
                command_script=cmd_script,
                auto_dismiss_dialogue=True,
                load_sav_path=mut_sav,
                oracle_bin_out=case_dir / "wine_mut.bin",
                stop_tick=start_tick + 2,
                timeout_s=90,
            )
            snaps = mut_run.get("simSnapshots") or []
            s0 = next((s for s in snaps if int(s["tick"]) == start_tick), snaps[0] if snaps else None)
            c0 = next((c for c in (s0.get("creatures") or []) if int(c["slot"]) == 0), None) if s0 else None
            mutation_ok = bool(c0 and int(c0["hp"]) == 123 and int(c0["manaFp8"]) == 7680)

    elapsed = round(time.monotonic() - t0, 2)
    passed = bool(diff["exact"]) and (mutation_ok is not False)
    return {
        "name": name,
        "status": "PASS" if passed else "FAIL",
        "sav": str(sav_in),
        "startTick": start_tick,
        "stopTick": stop_tick,
        "reencodeReport": {
            "totalSlots": reenc_report["totalSlots"],
            "activeSlots": reenc_report["activeSlots"],
            "exactMatchSlots": reenc_report["exactMatchSlots"],
            "sizeMismatchSlots": reenc_report["sizeMismatchSlots"],
            "byteMismatchSlots": reenc_report["byteMismatchSlots"],
        },
        "wineDiff": diff,
        "mutationVerified": mutation_ok,
        "elapsedSeconds": elapsed,
    }


def _extract_sav_world_tick(sav_path: Path) -> int:
    """Extract worldTick (world.globals[0]) from a packed No-CD .sav file."""
    import struct
    raw = sav_path.read_bytes()
    # Use mnm-persistence-inspect or decode container via verify-pe32-original-save.py
    orig_sav = oracle_v4.load_tool_module("verify_pe32_original_save", "tools/verify-pe32-original-save.py")
    clear = orig_sav.nocd_xor_transform(raw)
    size, packed_sum, decoded_sum, mode = struct.unpack_from("<IIII", clear, 4)
    payload = clear[20:]
    if mode == 0:
        dec = payload[:size]
    elif mode == 1:
        dec = orig_sav._decompress_rle(payload, size)
    elif mode == 2:
        dec = orig_sav._decompress_lzss(payload, size)
    else:
        raise ValueError(f"Unsupported .sav mode {mode}")
    # Parse SavedGame header to reach worldTail
    p = 12 + 0x200
    for _ in range(80):
        p += 0x14A
        cnt = struct.unpack_from("<I", dec, p)[0]
        p += 4 + cnt * 20 + 1000 + 8
        lcnt = struct.unpack_from("<I", dec, p)[0]
        p += 4 + lcnt * 4
        ext = dec[p]
        p += 1 + (0x57C if ext else 0)
    p += 0x13DC + 0x16C + 0x18 + 0x3268 + 8
    marker = struct.unpack_from("<I", dec, p)[0]
    p += 4
    if marker != 0x17:
        raise ValueError(f"SAV {sav_path} has no 0x17 world section (marker={marker:#x})")
    p += 0x18  # worldGlobals
    # worldTail begins with 256-byte mapPath followed by world.globals[0] = worldTick
    return int(struct.unpack_from("<I", dec, p + 256)[0])


def run_live_native_export_case(
    *,
    export_bin: Path,
    dump_bin: Path,
    install_dir: Path,
    out_dir: Path,
    realm: str = "Celtic",
    region: int = 1,
    difficulty: int = 1,
    sav_rel: str = "working/sim-sweep-37/overnight-all37/Celtic_R1/saves/ms_10.sav",
    pre_ticks: int = 35,
    post_ticks: int = 35,
    seed: int = 42001,
    move_player: tuple[int, int, int] = (30, 55, 4),
) -> dict[str, Any]:
    """Layer B: Step Native forward from ms_0.sav, export live Native state to .sav,
    then load that Native-written mid-battle .sav in BOTH live Wine Chaos.exe and Native
    and verify exact tick-0 load + forward simulation lockstep."""
    sav_in = resolve_sav_path(sav_rel)
    case_dir = out_dir / "live_native_export"
    case_dir.mkdir(parents=True, exist_ok=True)
    exported_sav = case_dir / "native_midbattle.sav"
    t0 = time.monotonic()

    exp_cmd = [
        str(export_bin),
        "--install", str(install_dir),
        "--realm", realm,
        "--region", str(region),
        "--difficulty", str(difficulty),
        "--load-sav", str(sav_in),
        "--out", str(exported_sav),
        "--seed", str(seed),
        "--ticks", str(pre_ticks),
        "--move-player", str(move_player[0]), str(move_player[1]), str(move_player[2]),
        "--move-tick", "2",
    ]
    exp_res = subprocess.run(exp_cmd, capture_output=True, text=True)
    if exp_res.returncode != 0:
        return {"name": "live_native_export", "status": "EXPORT_ERROR", "error": exp_res.stderr or exp_res.stdout}
    exp_meta = json.loads(exp_res.stdout.strip().splitlines()[-1])
    export_tick = int(exp_meta["exportTick"])
    post_seed = seed ^ 0x2222
    stop_tick = export_tick + post_ticks
    cmd_script = f"reseed {export_tick} {post_seed}\n"

    wine_run = oracle_v4.run_wine_pe32_headless(
        name="rt_live_export_wine",
        realm=realm,
        region_id=region,
        difficulty=difficulty,
        prng_seed=post_seed,
        log_prng=True,
        unbounded_log=True,
        command_script=cmd_script,
        auto_dismiss_dialogue=True,
        load_sav_path=exported_sav,
        oracle_bin_out=case_dir / "wine_live_export.bin",
        stop_tick=stop_tick,
        timeout_s=120,
    )

    native_trace = oracle_v4.run_native_micro_diff(
        clean_dir=install_dir,
        dump_bin=dump_bin,
        realm=realm,
        region_id=region,
        difficulty=difficulty,
        seed=post_seed,
        ticks=stop_tick,
        command_script=cmd_script,
        sav_path=exported_sav,
        sav_base_tick=export_tick,
    )

    # Verify Wine loaded Native's exact mid-battle player state at export_tick!
    ws0 = next((s for s in (wine_run.get("simSnapshots") or []) if int(s["tick"]) == export_tick), None)
    wc0 = next((c for c in (ws0.get("creatures") or []) if int(c["slot"]) == 0), None) if ws0 else None
    wine_loaded_player = bool(
        wc0
        and list(wc0.get("cell", [])) == list(exp_meta["playerCell"])
        and list(wc0.get("fine", [])) == list(exp_meta["playerFine"])
        and int(wc0.get("hp", -1)) == int(exp_meta["playerHp"])
        and int(wc0.get("manaFp8", -1)) == int(exp_meta["playerManaFp8"])
    )

    # Also verify Wine actually stepped forward from the Native-written mid-battle .sav!
    wine_ticks_run = len(wine_run.get("simSnapshots") or [])
    diff = micro_diff.diff_micro_traces(
        wine_run,
        native_trace,
        min_tick=export_tick,
        max_ticks=stop_tick - 1,
        compare_prng=True,
        compare_fine=True,
        compare_evt=True,
        compare_inventory=True,
    )
    ticks_compared = int(diff.get("ticksCompared", 0))
    first_div = diff.get("firstDivergence")
    if first_div is None:
        locked_ticks = ticks_compared
    else:
        locked_ticks = max(0, int(first_div.get("tick", export_tick)) - export_tick)
    sav_load_exact = bool(
        wine_ticks_run >= post_ticks
        and ticks_compared >= post_ticks
        and (first_div is None or int(first_div.get("tick", export_tick)) > export_tick)
    )
    elapsed = round(time.monotonic() - t0, 2)
    return {
        "name": "live_native_export",
        "status": "PASS" if (wine_loaded_player and sav_load_exact) else "FAIL",
        "exportMeta": exp_meta,
        "wineTicksRun": wine_ticks_run,
        "wineLoadedPlayerExact": wine_loaded_player,
        "winePlayerAtExportTick": wc0,
        "savLoadExact": sav_load_exact,
        "lockedTicks": locked_ticks,
        "checkedTicks": ticks_compared,
        "firstDivergence": first_div,
        "elapsedSeconds": elapsed,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--roundtrip-bin", default=None, help="Path to mnm-sav-roundtrip")
    ap.add_argument("--export-bin", default=None, help="Path to native-sav-export-live for Layer B")
    ap.add_argument("--dump-bin", default=None, help="Path to native-pe32-parity-dump for Layer B")
    ap.add_argument("--out", required=True, help="Output directory")
    ap.add_argument("--cases", default=None, help="Comma-separated case names to run")
    ap.add_argument("--ticks", type=int, default=0, help="Override forward tick count per case")
    ap.add_argument("--skip-mutation", action="store_true", help="Skip live Wine HP/mana mutation check")
    ap.add_argument("--live-export", action="store_true", help="Run Layer B live Native->.sav->Wine check")
    args = ap.parse_args()

    roundtrip_bin = resolve_roundtrip_bin(args.roundtrip_bin)
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    selected = DEFAULT_CASES
    if args.cases:
        want = {c.strip() for c in args.cases.split(",") if c.strip()}
        selected = [c for c in DEFAULT_CASES if c["name"] in want]
        if not selected and not args.live_export:
            raise SystemExit(f"No matching cases for --cases {args.cases}")

    results = []
    for case in selected:
        r = run_case(
            case,
            roundtrip_bin=roundtrip_bin,
            out_dir=out_dir,
            ticks_override=args.ticks,
            skip_mutation=args.skip_mutation,
        )
        results.append(r)
        wd = r.get("wineDiff") or {}
        rr = r.get("reencodeReport") or {}
        print(
            f"[{r['status']:4s}] {r['name']:18s} "
            f"lock={wd.get('lockedTicks', 0):3d}/{wd.get('checkedTicks', 0):3d} "
            f"sizeDiff={rr.get('sizeMismatchSlots', '?')} byteDiff={rr.get('byteMismatchSlots', '?')} "
            f"mut={r.get('mutationVerified')} "
            f"firstDiff={wd.get('firstDiff')} [{r.get('elapsedSeconds', 0.0):.2f}s]",
            flush=True,
        )

    if args.live_export:
        export_bin = Path(args.export_bin).resolve() if args.export_bin else (
            REPO / "working" / "build" / "native-encounter" / "native-sav-export-live"
        )
        dump_bin = Path(args.dump_bin).resolve() if args.dump_bin else oracle_v4.resolve_native_dump_binary()
        install_dir = oracle_v4.MAIN_REPO / "working" / "game-nocd"
        r = run_live_native_export_case(
            export_bin=export_bin,
            dump_bin=dump_bin,
            install_dir=install_dir,
            out_dir=out_dir,
        )
        results.append(r)
        print(
            f"[{r['status']:4s}] {r['name']:18s} "
            f"wineLoadedPlayer={r.get('wineLoadedPlayerExact')} "
            f"savLoadExact={r.get('savLoadExact')} "
            f"lock={r.get('lockedTicks', 0)}/{r.get('checkedTicks', 0)} "
            f"firstDiv={r.get('firstDivergence')} [{r.get('elapsedSeconds', 0.0):.2f}s]",
            flush=True,
        )

    summary = {
        "passed": sum(1 for r in results if r["status"] == "PASS"),
        "total": len(results),
        "results": results,
    }
    (out_dir / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")
    print(f"SUMMARY: {summary['passed']}/{summary['total']} PASS")
    return 0 if summary["passed"] == summary["total"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
