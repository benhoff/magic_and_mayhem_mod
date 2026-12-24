#!/usr/bin/env python3
"""Reusable Paired Original-x86 (Chaos.exe 40209ca7) vs. Pure-Native ARM64 C++
Differential Equivalence Harness & SQLite Evidence Recorder.

Scope boundary (per AGENTS.md and research/runtime/pe32-parity-matrix.md):
  - Proves headless paired binary-vs-native formula equivalence by executing
    unmodified Chaos.exe (40209ca7) x86 code under muvm/FEXInterpreter and
    compiled pure-native ARM64 C++ game/ + audio/ libraries on the exact same
    deterministic 162-vector test suite (tests/pe32_differential_vectors.h).
  - Does NOT establish live Wine/Win32 gameplay observation (live_equivalence)
    or live_replacement; those remain separate unpromoted milestones.
"""

from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
from typing import Any

ROOT = Path(__file__).resolve().parents[1]
TOOLS_DIR = Path(__file__).resolve().parent
if str(TOOLS_DIR) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIR))

EXPECTED_CHAOS_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)

PE32_DIFF_MAGIC = 0x50454431
PE32_DIFF_VERSION = 1

SUITE_SPECS: list[tuple[str, int, str, list[str], dict[str, Any]]] = [
    (
        "progression_level",
        16,
        "<2i",
        ["new_count", "new_level"],
        {
            "subsystem": "progression",
            "pe32_addresses": ["0x00593A90"],
            "native_symbols": ["pe32WizardLevelForRegions"],
            "float_fields": [],
        },
    ),
    (
        "progression_upgrade",
        18,
        "<2i",
        ["price_current", "price_next"],
        {
            "subsystem": "progression",
            "pe32_addresses": ["0x004B5D10"],
            "native_symbols": ["pe32CharacterUpgradePrice"],
            "float_fields": [],
        },
    ),
    (
        "mana_add",
        16,
        "<1I",
        ["final_mana_fp8"],
        {
            "subsystem": "mana",
            "pe32_addresses": ["0x00507F00"],
            "native_symbols": ["pe32AddManaFp8"],
            "float_fields": [],
        },
    ),
    (
        "spell_resist",
        24,
        "<3I",
        ["landed", "prng_consumed", "prng_word"],
        {
            "subsystem": "spell_resist",
            "pe32_addresses": ["0x0048EC30", "0x0054E170", "0x0054E200"],
            "native_symbols": ["pe32CheckSpellResist", "pe32_diff_r250_seed", "pe32_diff_r250_next"],
            "float_fields": [],
        },
    ),
    (
        "evt_complete",
        12,
        "<2iI",
        ["next_state", "next_remaining", "reloaded_timers"],
        {
            "subsystem": "evt_vm",
            "pe32_addresses": ["0x00564D60"],
            "native_symbols": ["pe32EvtCompleteEventTransition"],
            "float_fields": [],
        },
    ),
    (
        "evt_conditions",
        20,
        "<1I",
        ["allowed"],
        {
            "subsystem": "evt_vm",
            "pe32_addresses": ["0x005654E0"],
            "native_symbols": [
                "pe32EvtTimeWindowAllows",
                "pe32EvtDependencyGroupAllows",
                "pe32EvtDifficultyAllows",
                "pe32EvtFlagGatesAllow",
            ],
            "float_fields": [],
        },
    ),
    (
        "audio_3d",
        24,
        "<2i",
        ["volume_mb", "pan_mb"],
        {
            "subsystem": "audio_3d",
            "pe32_addresses": ["0x005715B0"],
            "native_symbols": [
                "pe32DistanceVolumeMb",
                "pe32ApplyFowMufflingMb",
                "pe32IsometricScreenDx",
                "pe32StereoPanMb",
            ],
            "float_fields": [],
        },
    ),
    (
        "ai_combine",
        18,
        "<2f",
        ["total_weight", "accumulator"],
        {
            "subsystem": "ai_utility",
            "pe32_addresses": ["0x0040EA00"],
            "native_symbols": ["pe32AiCombineFactor"],
            "float_fields": ["total_weight", "accumulator"],
        },
    ),
    (
        "ai_personality",
        14,
        "<1f",
        ["biased_score"],
        {
            "subsystem": "ai_utility",
            "pe32_addresses": ["0x0040EDB0"],
            "native_symbols": ["pe32AiApplyPersonalityBias"],
            "float_fields": ["biased_score"],
        },
    ),
]

SHIM_DESCRIPTIONS: dict[int, dict[str, str]] = {
    1 << 0: {
        "name": "heap_new_delete",
        "addresses": "0x00597850, 0x00597870",
        "purpose": "4 MiB freestanding bump heap for CRT operator new/delete",
    },
    1 << 1: {
        "name": "audio_camera_screen_to_tile",
        "addresses": "0x004F7D00",
        "purpose": "Returns deterministic test listener map tile without DirectDraw viewport",
    },
    1 << 2: {
        "name": "ai_owner_to_wizard_lookup",
        "addresses": "0x00466870",
        "purpose": "Returns deterministic test wizard personality struct buffer",
    },
}

TOTAL_VECTORS = sum(spec[1] for spec in SUITE_SPECS)


def expected_report_bytes() -> int:
    total = struct.calcsize("<5I")
    for _, count, fmt, _, _ in SUITE_SPECS:
        total += count * struct.calcsize(fmt)
    return total


def decode_shims(shim_mask: int) -> list[dict[str, str]]:
    out = []
    for bit, info in SHIM_DESCRIPTIONS.items():
        if shim_mask & bit:
            out.append(dict(info))
    return out


def parse_report(data: bytes) -> dict[str, Any]:
    exp_size = expected_report_bytes()
    if len(data) != exp_size:
        raise ValueError(
            f"Unexpected Pe32DiffReport byte size: got {len(data)}, expected {exp_size}"
        )
    magic, version, is_orig, shim_mask, total_vectors = struct.unpack_from("<5I", data, 0)
    if magic != PE32_DIFF_MAGIC:
        raise ValueError(f"Bad Pe32DiffReport magic: {magic:#x} (expected {PE32_DIFF_MAGIC:#x})")
    if version != PE32_DIFF_VERSION:
        raise ValueError(f"Unsupported Pe32DiffReport version: {version}")
    if total_vectors != TOTAL_VECTORS:
        raise ValueError(
            f"Vector count mismatch in report header: {total_vectors} != {TOTAL_VECTORS}"
        )

    offset = struct.calcsize("<5I")
    suites: dict[str, list[dict[str, Any]]] = {}
    for name, count, fmt, fields, _ in SUITE_SPECS:
        rec_size = struct.calcsize(fmt)
        rows: list[dict[str, Any]] = []
        for _ in range(count):
            vals = struct.unpack_from(fmt, data, offset)
            offset += rec_size
            rows.append(dict(zip(fields, vals)))
        suites[name] = rows

    return {
        "magic": magic,
        "version": version,
        "is_original_pe32": bool(is_orig),
        "shim_mask": shim_mask,
        "shims": decode_shims(shim_mask),
        "total_vectors": total_vectors,
        "suites": suites,
    }


def compare_reports(
    orig: dict[str, Any],
    native: dict[str, Any],
    float_tol: float = 1e-5,
) -> dict[str, Any]:
    suite_results: dict[str, Any] = {}
    total_vectors = 0
    total_passed = 0
    total_mismatches = 0
    first_global_mismatch: dict[str, Any] | None = None

    for name, count, _, fields, meta in SUITE_SPECS:
        orig_rows = orig["suites"][name]
        nat_rows = native["suites"][name]
        float_fields = set(meta["float_fields"])
        mismatches = 0
        max_abs_diff = 0.0
        first_mismatch: dict[str, Any] | None = None

        for idx in range(count):
            o_row = orig_rows[idx]
            n_row = nat_rows[idx]
            row_ok = True
            bad_field = None
            bad_diff = 0.0
            for f in fields:
                ov = o_row[f]
                nv = n_row[f]
                if f in float_fields:
                    if not (math.isfinite(ov) and math.isfinite(nv)):
                        row_ok = False
                        bad_field = f
                        bad_diff = float("inf")
                        break
                    diff = abs(float(ov) - float(nv))
                    if diff > max_abs_diff:
                        max_abs_diff = diff
                    if diff > float_tol:
                        row_ok = False
                        bad_field = f
                        bad_diff = diff
                        break
                else:
                    if ov != nv:
                        row_ok = False
                        bad_field = f
                        bad_diff = abs(int(ov) - int(nv))
                        break
            if not row_ok:
                mismatches += 1
                if first_mismatch is None:
                    first_mismatch = {
                        "suite": name,
                        "vector_index": idx,
                        "field": bad_field,
                        "original": o_row,
                        "native": n_row,
                        "abs_diff": bad_diff,
                    }
                    if first_global_mismatch is None:
                        first_global_mismatch = first_mismatch

        passed = count - mismatches
        total_vectors += count
        total_passed += passed
        total_mismatches += mismatches

        suite_results[name] = {
            "subsystem": meta["subsystem"],
            "pe32_addresses": meta["pe32_addresses"],
            "native_symbols": meta["native_symbols"],
            "total": count,
            "passed": passed,
            "mismatches": mismatches,
            "comparison_mode": "float_abs_tol" if float_fields else "exact_int",
            "float_tol": float_tol if float_fields else 0.0,
            "max_abs_diff": max_abs_diff,
            "first_mismatch": first_mismatch,
        }

    return {
        "total_vectors": total_vectors,
        "total_passed": total_passed,
        "total_mismatches": total_mismatches,
        "all_passed": total_mismatches == 0,
        "float_tol": float_tol,
        "first_mismatch": first_global_mismatch,
        "suites": suite_results,
    }


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def find_chaos_exe(root: Path) -> Path:
    bases = [root]
    if len(root.parents) >= 3:
        bases.append(root.parents[2])
    for base in bases:
        for rel in ("working/game-nocd/Chaos.exe", "original/Arcane_Nocd/Chaos.exe"):
            cand = base / rel
            if cand.is_file():
                return cand.resolve()
    raise FileNotFoundError(
        "Chaos.exe not found under working/game-nocd/ or original/Arcane_Nocd/"
    )


def build_probe(root: Path, out_dir: Path) -> Path:
    probe_src = root / "tests" / "pe32-differential-probe.c"
    if not probe_src.is_file():
        raise FileNotFoundError(f"Probe source missing: {probe_src}")
    binary = out_dir / "pe32-differential-probe"
    subprocess.run(
        [
            "clang",
            "--target=i386-linux-gnu",
            "-std=c11",
            "-O2",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-function",
            "-mno-sse",
            "-mno-mmx",
            "-ffreestanding",
            "-fno-builtin",
            "-fno-stack-protector",
            "-fno-pie",
            "-nostdlib",
            "-static",
            "-fuse-ld=lld",
            "-Wl,-e,_start,--image-base=0x10000000",
            str(probe_src),
            "-o",
            str(binary),
        ],
        check=True,
    )
    return binary


def run_original_probe(
    probe_bin: Path,
    chaos_exe: Path,
    out_bin: Path,
    use_muvm: bool = True,
) -> None:
    cmd = (
        ["muvm", "--", "FEXInterpreter", str(probe_bin), str(chaos_exe), str(out_bin)]
        if use_muvm
        else ["FEXInterpreter", str(probe_bin), str(chaos_exe), str(out_bin)]
    )
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=60)
    if res.returncode != 0 or not out_bin.is_file():
        raise RuntimeError(
            f"Original Chaos.exe probe failed (rc={res.returncode}): "
            f"stdout={res.stdout!r} stderr={res.stderr!r}"
        )


def run_native_runner(
    native_bin: Path,
    out_bin: Path,
    inject_fault: bool = False,
) -> None:
    cmd = [str(native_bin), str(out_bin)]
    if inject_fault:
        cmd.append("--inject-fault")
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=30)
    if res.returncode != 0 or not out_bin.is_file():
        raise RuntimeError(
            f"Native ARM64 differential runner failed (rc={res.returncode}): "
            f"stdout={res.stdout!r} stderr={res.stderr!r}"
        )


def format_text_summary(payload: dict[str, Any]) -> str:
    cmp = payload["comparison"]
    lines = [
        f"PE32 Paired Differential Equivalence: "
        f"{cmp['total_passed']}/{cmp['total_vectors']} passed "
        f"(mismatches={cmp['total_mismatches']}, float_tol={cmp['float_tol']})",
        f"  Claim scope: {payload['claim_scope']} "
        f"(excludes_live_wine_gameplay={payload['excludes_live_wine_gameplay']})",
    ]
    if payload.get("chaos_exe_sha256"):
        lines.append(f"  Chaos.exe SHA-256: {payload['chaos_exe_sha256']}")
    for name, info in cmp["suites"].items():
        extra = (
            f" max_abs_diff={info['max_abs_diff']:.2e}"
            if info["comparison_mode"] == "float_abs_tol"
            else " exact"
        )
        addrs = ",".join(info["pe32_addresses"])
        lines.append(
            f"  [{ 'PASS' if info['mismatches'] == 0 else 'FAIL' }] "
            f"{name:20s} {info['passed']:2d}/{info['total']:2d} "
            f"({addrs}){extra}"
        )
    if payload.get("negative_control") is not None:
        nc = payload["negative_control"]
        lines.append(
            f"  [ {'PASS' if nc['detected_divergence'] else 'FAIL'} ] "
            f"negative_control     detected={nc['detected_divergence']} "
            f"first_mismatch={nc.get('first_mismatch_suite')}[{nc.get('first_mismatch_index')}]"
        )
    if cmp["first_mismatch"] is not None:
        lines.append(f"  FIRST MISMATCH: {json.dumps(cmp['first_mismatch'])}")
    return "\n".join(lines)


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--chaos-exe", type=Path, default=None)
    parser.add_argument("--native-bin", type=Path, default=None)
    parser.add_argument("--orig-report", type=Path, default=None)
    parser.add_argument("--native-report", type=Path, default=None)
    parser.add_argument("--no-muvm", action="store_true")
    parser.add_argument("--float-tol", type=float, default=1e-5)
    parser.add_argument("--negative-control", action="store_true")
    parser.add_argument("--write-evidence", type=Path, default=None)
    parser.add_argument("--json", action="store_true")
    parser.add_argument("--strict", action="store_true")
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    root = args.root.resolve()
    chaos_sha: str | None = None
    execution_mode = "pre_captured_reports"

    tmp_dir: Path | None = None
    try:
        if args.orig_report is not None and args.native_report is not None:
            orig_bytes = args.orig_report.read_bytes()
            nat_bytes = args.native_report.read_bytes()
            if args.chaos_exe is not None and args.chaos_exe.is_file():
                chaos_sha = sha256_file(args.chaos_exe)
        else:
            execution_mode = "live_muvm_fex_vs_arm64" if not args.no_muvm else "live_fex_vs_arm64"
            chaos_exe = (
                args.chaos_exe.resolve() if args.chaos_exe is not None else find_chaos_exe(root)
            )
            chaos_sha = sha256_file(chaos_exe)
            if chaos_sha != EXPECTED_CHAOS_SHA256:
                raise RuntimeError(
                    f"Unexpected Chaos.exe SHA-256: {chaos_sha} != {EXPECTED_CHAOS_SHA256}"
                )
            native_bin = (
                args.native_bin.resolve()
                if args.native_bin is not None
                else (root / "working/build/game/pe32-differential-native").resolve()
            )
            if not native_bin.is_file():
                raise FileNotFoundError(f"Native differential runner not built: {native_bin}")

            tmp_parent = root / "working/tests/pe32-differential"
            tmp_parent.mkdir(parents=True, exist_ok=True)
            tmp_dir = Path(tempfile.mkdtemp(prefix="run-", dir=tmp_parent))

            probe_bin = build_probe(root, tmp_dir)
            orig_path = tmp_dir / "orig.bin"
            nat_path = tmp_dir / "native.bin"
            run_original_probe(probe_bin, chaos_exe, orig_path, use_muvm=not args.no_muvm)
            run_native_runner(native_bin, nat_path, inject_fault=False)
            orig_bytes = orig_path.read_bytes()
            nat_bytes = nat_path.read_bytes()

        orig_parsed = parse_report(orig_bytes)
        nat_parsed = parse_report(nat_bytes)
        if not orig_parsed["is_original_pe32"]:
            raise ValueError("orig report does not have is_original_pe32=1")
        if nat_parsed["is_original_pe32"]:
            raise ValueError("native report unexpectedly has is_original_pe32=1")

        comparison = compare_reports(orig_parsed, nat_parsed, float_tol=args.float_tol)

        neg_ctrl: dict[str, Any] | None = None
        if args.negative_control:
            if args.native_bin is None and tmp_dir is None:
                raise RuntimeError("--negative-control requires --native-bin or live execution")
            nb = (
                args.native_bin.resolve()
                if args.native_bin is not None
                else (root / "working/build/game/pe32-differential-native").resolve()
            )
            if tmp_dir is None:
                tmp_parent = root / "working/tests/pe32-differential"
                tmp_parent.mkdir(parents=True, exist_ok=True)
                tmp_dir = Path(tempfile.mkdtemp(prefix="neg-", dir=tmp_parent))
            fault_path = tmp_dir / "native-fault.bin"
            run_native_runner(nb, fault_path, inject_fault=True)
            fault_parsed = parse_report(fault_path.read_bytes())
            fault_cmp = compare_reports(orig_parsed, fault_parsed, float_tol=args.float_tol)
            fm = fault_cmp["first_mismatch"]
            neg_ctrl = {
                "detected_divergence": not fault_cmp["all_passed"],
                "mismatches": fault_cmp["total_mismatches"],
                "first_mismatch_suite": fm["suite"] if fm else None,
                "first_mismatch_index": fm["vector_index"] if fm else None,
                "first_mismatch_field": fm["field"] if fm else None,
            }

        overall_ok = comparison["all_passed"] and (
            neg_ctrl is None or neg_ctrl["detected_divergence"]
        )

        payload: dict[str, Any] = {
            "schema_version": 1,
            "report_kind": "pe32_paired_differential_equivalence",
            "generated_utc": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "claim_scope": "headless_paired_binary_vs_native_formula_equivalence",
            "excludes_live_wine_gameplay": True,
            "execution_mode": execution_mode,
            "chaos_exe_sha256": chaos_sha,
            "probe_shims": orig_parsed["shims"],
            "orig_report_sha256": hashlib.sha256(orig_bytes).hexdigest(),
            "native_report_sha256": hashlib.sha256(nat_bytes).hexdigest(),
            "comparison": comparison,
            "negative_control": neg_ctrl,
            "overall_passed": overall_ok,
        }

        if args.write_evidence is not None:
            out_path = args.write_evidence
            if not out_path.is_absolute():
                out_path = root / out_path
            encoded = (json.dumps(payload, indent=2, sort_keys=True) + "\n").encode("utf-8")
            out_path.parent.mkdir(parents=True, exist_ok=True)
            out_path.write_bytes(encoded)
            sha = hashlib.sha256(encoded).hexdigest()
            payload["evidence_written"] = {
                "path": str(args.write_evidence),
                "sha256": sha,
                "bytes": len(encoded),
            }

        if args.json:
            sys.stdout.write(json.dumps(payload, indent=2) + "\n")
        else:
            sys.stdout.write(format_text_summary(payload) + "\n")

        if args.strict and not overall_ok:
            return 1
        return 0
    finally:
        if tmp_dir is not None:
            shutil.rmtree(tmp_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
