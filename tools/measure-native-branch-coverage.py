#!/usr/bin/env python3
"""Measure LLVM source-based branch coverage on game/simulation/ and apps/native-encounter/.

Builds instrumented Clang (-O0 -g1 -fprofile-instr-generate -fcoverage-mapping) test
targets in an isolated temporary directory (with CCACHE_DISABLE=1 so the shared
workstation ccache is never polluted), runs the existing native test suites, merges
all .profraw profiles with llvm-profdata, summarizes branch coverage and 0-hit blind
spots with llvm-cov, and optionally runs a static side-by-side PE32 vs native CFG
guard count comparison against Chaos.exe via llvm-objdump.
"""

from __future__ import annotations

import argparse
import collections
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any

DEFENSIVE_GUARD_RE = re.compile(
    r"(!probeCell|mapWidthTiles\s*<=|mapHeightTiles\s*<=|mapDepthTiles\s*<=|mapDims\.[xyz]\s*<=|"
    r"==\s*nullptr|!=\s*nullptr|\brequire\s*\(|\bneed\s*\(|\bassert\s*\(|"
    r">=\s*[\w\.\->]+\.size\(\)|<\s*0\s*\|\||!isSubSolid|!hasClearShot)"
)

VA_ANNOTATION_RE = re.compile(r"0x00([45][0-9a-fA-F]{5})\b")
INST_RE = re.compile(r"^\s*([0-9a-f]+):\s+(?:[0-9a-f]{2}\s+)+\s*(\S+)(?:\s+(.*))?$")
HEX_TGT_RE = re.compile(r"0x([0-9a-f]+)")
JCC_OPS = frozenset(
    {
        "je", "jne", "jz", "jnz", "jg", "jge", "jl", "jle",
        "ja", "jae", "jb", "jbe", "js", "jns", "jp", "jnp",
        "jo", "jno", "jecxz", "jcxz",
    }
)

NATIVE_ENCOUNTER_TARGETS = [
    "native-encounter-test",
    "native-species-skirmish-test",
    "native-full-map-test",
    "native-realm-battle-test",
    "native-wizard-spellbook-test",
    "pure-native-spell-artifact-parity-test",
    "native-all-species-test",
    "native-campaign-mission-test",
    "native-region-stitch-test",
    "native-wizard-wzd-ai-test",
    "native-multi-wizard-test",
    "native-determinism-benchmark-test",
    "native-campaign-all-regions-endurance-test",
    "paired-encounter-helper-test",
    "native-regional-danger-test",
    "native-owner-knowledge-test",
    "native-owner-visibility-test",
    "native-owner-group-planner-test",
    "native-owner-replanning-test",
    "native-owner-task-inputs-test",
    "native-owner-planner-test",
    "native-owner-sources-test",
    "native-owner-source-decisions-test",
    "native-owner-skirmish-test",
    "native-wizard-encounter-test",
]


def default_main_root(repo_root: Path) -> Path:
    """Resolve the main repository checkout (works inside linked git worktrees)."""
    try:
        out = subprocess.check_output(
            ["git", "-C", str(repo_root), "worktree", "list", "--porcelain"],
            text=True,
            stderr=subprocess.DEVNULL,
        )
        for line in out.splitlines():
            if line.startswith("worktree "):
                return Path(line.split(" ", 1)[1].strip())
    except Exception:
        pass
    return repo_root


def collect_elf_binaries(dirs: list[Path]) -> list[Path]:
    bins: list[Path] = []
    for d in dirs:
        if not d.is_dir():
            continue
        for entry in sorted(d.iterdir()):
            if not entry.is_file() or not os.access(entry, os.X_OK):
                continue
            if entry.suffix in {".sh", ".py", ".cmake"}:
                continue
            with entry.open("rb") as fh:
                if fh.read(4) == b"\x7fELF":
                    bins.append(entry)
    return bins


def demangle_symbols(names: list[str]) -> dict[str, str]:
    if not names:
        return {}
    proc = subprocess.run(
        ["c++filt"],
        input="\n".join(names) + "\n",
        text=True,
        capture_output=True,
        check=True,
    )
    return dict(zip(names, proc.stdout.splitlines()))


def classify_missed_branches(
    export_doc: dict[str, Any], repo_root: Path, top_n: int = 15
) -> dict[str, Any]:
    """Summarize branch coverage, 0-hit functions, and non-defensive missed branches."""
    root_prefix = str(repo_root.resolve()) + os.sep
    data = export_doc["data"][0]

    raw_names: set[str] = set()
    func_spans: dict[str, list[tuple[int, int, str, int]]] = collections.defaultdict(list)
    for fn in data.get("functions", []):
        filenames = fn.get("filenames") or []
        regions = fn.get("regions") or []
        if not filenames or not regions:
            continue
        f0 = filenames[0]
        if not f0.startswith(root_prefix):
            continue
        rel = f0[len(root_prefix) :]
        ls = min(r[0] for r in regions)
        le = max(r[2] for r in regions)
        func_spans[rel].append((ls, le, fn["name"], int(fn.get("count", 0))))
        raw_names.add(fn["name"])

    dem = demangle_symbols(sorted(raw_names))

    totals = {
        "files": 0,
        "branch_arms_total": 0,
        "branch_arms_missed": 0,
        "missed_in_zero_fn": 0,
        "missed_defensive": 0,
        "missed_logic_both0": 0,
        "missed_logic_onesided": 0,
    }
    per_file: list[dict[str, Any]] = []
    zero_funcs: list[dict[str, Any]] = []
    hot_blindspots: list[dict[str, Any]] = []

    for fi in data.get("files", []):
        fname = fi["filename"]
        if not fname.startswith(root_prefix):
            continue
        rel = fname[len(root_prefix) :]
        totals["files"] += 1
        summary = fi.get("summary", {})
        bs = summary.get("branches", {})
        ls_sum = summary.get("lines", {})
        per_file.append(
            {
                "file": rel,
                "branches_total": int(bs.get("count", 0)),
                "branches_missed": int(bs.get("notcovered", 0)),
                "branch_percent": round(float(bs.get("percent", 0.0)), 2),
                "line_percent": round(float(ls_sum.get("percent", 0.0)), 2),
            }
        )
        if rel.endswith(".hpp"):
            continue

        src_lines = Path(fname).read_text(errors="replace").splitlines()
        spans = sorted(func_spans.get(rel, []))
        fn_buckets: dict[tuple[int, str], dict[str, Any]] = collections.defaultdict(
            lambda: {"exec": -1, "logic_missed": 0, "def_missed": 0, "total": 0, "samples": []}
        )
        for sls, _sle, rname, cnt in spans:
            short = dem.get(rname, rname).split("(")[0]
            fn_buckets[(sls, short)]["exec"] = cnt

        for b in fi.get("branches", []):
            ls, _cs, _le, _ce, tcnt, fcnt = b[0], b[1], b[2], b[3], int(b[4]), int(b[5])
            totals["branch_arms_total"] += 2
            best = None
            for sls, sle, rname, cnt in spans:
                if sls <= ls <= sle:
                    if best is None or (sle - sls) < (best[1] - best[0]):
                        best = (sls, sle, rname, cnt)
            if best:
                short = dem.get(best[2], best[2]).split("(")[0]
                key = (best[0], short)
                fn_exec = best[3]
            else:
                key = (0, "<file>")
                fn_exec = 1
            rec = fn_buckets[key]
            rec["total"] += 2

            missed = (1 if tcnt == 0 else 0) + (1 if fcnt == 0 else 0)
            if missed == 0:
                continue
            totals["branch_arms_missed"] += missed
            src = src_lines[ls - 1].strip() if 0 < ls <= len(src_lines) else ""
            if fn_exec == 0:
                totals["missed_in_zero_fn"] += missed
                rec["logic_missed"] += missed
            elif DEFENSIVE_GUARD_RE.search(src):
                totals["missed_defensive"] += missed
                rec["def_missed"] += missed
            else:
                rec["logic_missed"] += missed
                if missed == 2:
                    totals["missed_logic_both0"] += 2
                else:
                    totals["missed_logic_onesided"] += 1
                if len(rec["samples"]) < 5:
                    tag = "BOTH=0" if missed == 2 else (f"T=0/F={fcnt}" if tcnt == 0 else f"T={tcnt}/F=0")
                    rec["samples"].append({"line": ls, "tag": tag, "source": src[:120]})

        for (sls, short), rec in fn_buckets.items():
            if rec["exec"] == 0 and rec["total"] > 0:
                zero_funcs.append({"file": rel, "line": sls, "function": short, "arms": rec["total"]})
            elif rec["exec"] > 0 and rec["logic_missed"] >= 6:
                hot_blindspots.append(
                    {
                        "file": rel,
                        "line": sls,
                        "function": short,
                        "hits": rec["exec"],
                        "logic_missed": rec["logic_missed"],
                        "total_arms": rec["total"],
                        "samples": rec["samples"],
                    }
                )

    per_file.sort(key=lambda x: (-x["branches_missed"], x["branch_percent"]))
    zero_funcs.sort(key=lambda x: (-x["arms"], x["file"], x["line"]))
    hot_blindspots.sort(key=lambda x: (-x["logic_missed"], -x["total_arms"]))

    tot = totals["branch_arms_total"]
    cov = tot - totals["branch_arms_missed"]
    totals["branch_percent"] = round((100.0 * cov / tot) if tot else 100.0, 2)

    return {
        "totals": totals,
        "per_file": per_file,
        "zero_hit_functions": zero_funcs[:top_n],
        "hot_logic_blindspots": hot_blindspots[:top_n],
    }


def analyze_pe32_cfg_from_objdump_lines(va: int, lines: list[str], max_span: int = 0x1500) -> dict[str, Any] | None:
    """Reconstruct intra-procedural PE32 CFG conditional-jump count from llvm-objdump lines."""
    insns: list[tuple[int, str, str]] = []
    for line in lines:
        m = INST_RE.match(line)
        if m:
            insns.append((int(m.group(1), 16), m.group(2), (m.group(3) or "").strip()))
    if not insns:
        return None
    idx_by_addr = {a: i for i, (a, _, _) in enumerate(insns)}
    visited: set[int] = set()
    work = [va]
    jcc_addrs: set[int] = set()
    blocks: set[int] = {va}
    while work:
        cur = work.pop()
        if cur in visited or cur not in idx_by_addr:
            continue
        i = idx_by_addr[cur]
        while i < len(insns):
            a, op, args = insns[i]
            if a in visited:
                break
            visited.add(a)
            if op in ("retl", "ret", "int3"):
                break
            if op in ("jmp", "jmpl"):
                tm = HEX_TGT_RE.search(args)
                if tm:
                    t = int(tm.group(1), 16)
                    if va <= t < va + max_span and t in idx_by_addr:
                        blocks.add(t)
                        work.append(t)
                break
            if op in JCC_OPS:
                jcc_addrs.add(a)
                tm = HEX_TGT_RE.search(args)
                if tm:
                    t = int(tm.group(1), 16)
                    if va <= t < va + max_span and t in idx_by_addr:
                        blocks.add(t)
                        work.append(t)
                if i + 1 < len(insns):
                    blocks.add(insns[i + 1][0])
            i += 1
    return {
        "va": hex(va),
        "insns": len(visited),
        "jcc": len(jcc_addrs),
        "blocks": len(blocks),
    }


def compare_pe32_cfgs(export_doc: dict[str, Any], repo_root: Path, chaos_exe: Path) -> list[dict[str, Any]]:
    root_prefix = str(repo_root.resolve()) + os.sep
    data = export_doc["data"][0]
    branches_by_file = {
        fi["filename"][len(root_prefix) :]: fi.get("branches", [])
        for fi in data.get("files", [])
        if fi["filename"].startswith(root_prefix)
    }

    candidates: list[tuple[str, int, int, str, int]] = []
    raw_names: list[str] = []
    for fn in data.get("functions", []):
        filenames = fn.get("filenames") or []
        regions = fn.get("regions") or []
        if not filenames or not regions:
            continue
        f0 = filenames[0]
        if not (f0.startswith(root_prefix + "game/simulation/pe32_") and f0.endswith(".cpp")):
            continue
        ls = min(r[0] for r in regions)
        le = max(r[2] for r in regions)
        candidates.append((f0[len(root_prefix) :], ls, le, fn["name"], int(fn.get("count", 0))))
        raw_names.append(fn["name"])

    dem = demangle_symbols(raw_names)
    rows: list[dict[str, Any]] = []
    seen: set[tuple[str, int]] = set()
    for rel, ls, le, rname, hits in candidates:
        short = dem.get(rname, rname).split("(")[0]
        if "pe32" not in short.lower() or (rel, ls) in seen:
            continue
        seen.add((rel, ls))
        src_lines = (repo_root / rel).read_text(errors="replace").splitlines()
        hdr = "\n".join(src_lines[max(0, ls - 8) : min(len(src_lines), ls + 6)])
        vas = [int("0x00" + m, 16) for m in VA_ANNOTATION_RE.findall(hdr)]
        if not vas:
            continue
        va = vas[0]
        nat_conds = 0
        nat_missed = 0
        for b in branches_by_file.get(rel, []):
            if ls <= b[0] <= le:
                nat_conds += 1
                if b[4] == 0:
                    nat_missed += 1
                if b[5] == 0:
                    nat_missed += 1
        if nat_conds < 5:
            continue
        out = subprocess.run(
            [
                "llvm-objdump",
                "-d",
                f"--start-address={hex(va)}",
                f"--stop-address={hex(va + 0x1500)}",
                str(chaos_exe),
            ],
            capture_output=True,
            text=True,
            check=True,
        ).stdout.splitlines()
        cfg = analyze_pe32_cfg_from_objdump_lines(va, out)
        if not cfg or cfg["insns"] < 8:
            continue
        arms = nat_conds * 2
        rows.append(
            {
                "function": short.replace("mnm::game::", "").replace("simulation::", ""),
                "file": rel,
                "line": ls,
                "pe32_va": cfg["va"],
                "pe32_jcc": cfg["jcc"],
                "pe32_blocks": cfg["blocks"],
                "native_conds": nat_conds,
                "gap": cfg["jcc"] - nat_conds,
                "native_branch_percent": round(100.0 * (arms - nat_missed) / max(1, arms), 1),
                "hits": hits,
            }
        )
    rows.sort(key=lambda r: (-r["gap"], -r["pe32_jcc"]))
    return rows


def run_cmd(cmd: list[str], env: dict[str, str], check: bool = True) -> subprocess.CompletedProcess[str]:
    return subprocess.run(cmd, env=env, text=True, capture_output=False, check=check)


def configure_and_build(
    src: Path,
    bld: Path,
    extra_defs: list[str],
    targets: list[str] | None,
    jobs: int,
    env: dict[str, str],
) -> None:
    cfg_cmd = [
        "cmake",
        "-S", str(src),
        "-B", str(bld),
        "-G", "Ninja",
        "-DCMAKE_BUILD_TYPE=Debug",
        "-DCMAKE_C_COMPILER=/usr/bin/clang",
        "-DCMAKE_CXX_COMPILER=/usr/bin/clang++",
        "-DCMAKE_C_FLAGS=-O0 -g1 -fprofile-instr-generate -fcoverage-mapping",
        "-DCMAKE_CXX_FLAGS=-O0 -g1 -fprofile-instr-generate -fcoverage-mapping",
        "-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld -fprofile-instr-generate",
        "-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=lld -fprofile-instr-generate",
        *extra_defs,
    ]
    run_cmd(cfg_cmd, env=env)
    bld_cmd = ["cmake", "--build", str(bld), f"-j{jobs}"]
    if targets:
        bld_cmd += ["--target", *targets]
    run_cmd(bld_cmd, env=env)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Measure LLVM branch coverage over game/simulation/ and apps/native-encounter/."
    )
    parser.add_argument("--root", type=Path, default=Path(__file__).resolve().parent.parent,
                        help="Repository or worktree root to measure.")
    parser.add_argument("--install", type=Path, default=None,
                        help="Prepared game installation root (default: <main-repo>/working/game-clean).")
    parser.add_argument("--scope", choices=["all", "game", "native-encounter"], default="all",
                        help="Which suite(s) to build and measure.")
    parser.add_argument("--build-dir", type=Path, default=None,
                        help="Temporary build directory (default: /tmp/mnm-branch-cov-<pid>).")
    parser.add_argument("--keep-build", action="store_true",
                        help="Retain the temporary coverage build directory after reporting.")
    parser.add_argument("--jobs", type=int, default=8, help="Parallel build jobs.")
    parser.add_argument("--top-blindspots", type=int, default=15,
                        help="Number of top 0-hit functions and logic blind spots to display.")
    parser.add_argument("--compare-pe32", type=Path, nargs="?", const=Path("AUTO"), default=None,
                        help="Compare annotated game/simulation/pe32_*.cpp CFGs against Chaos.exe (NoCD).")
    parser.add_argument("--json-out", type=Path, default=None,
                        help="Optional path to write structured coverage summary JSON.")
    args = parser.parse_args(argv)

    repo_root = args.root.resolve()
    main_root = default_main_root(repo_root)
    install = args.install.resolve() if args.install else (main_root / "working" / "game-clean")
    owns_build_dir = args.build_dir is None
    build_dir = (
        args.build_dir.resolve()
        if args.build_dir
        else Path(tempfile.mkdtemp(prefix="mnm-branch-cov-", dir="/tmp"))
    )

    env = os.environ.copy()
    env["CCACHE_DISABLE"] = "1"
    prof_dir = build_dir / "profraw"
    prof_dir.mkdir(parents=True, exist_ok=True)
    elf_dirs: list[Path] = []
    test_failures: list[str] = []

    try:
        if args.scope in ("all", "game"):
            game_bld = build_dir / "game"
            configure_and_build(
                repo_root,
                game_bld,
                [
                    "-DMNM_BUILD_GAME=ON",
                    "-DMNM_BUILD_ASSETS=OFF",
                    "-DMNM_BUILD_AUDIO=OFF",
                    "-DMNM_BUILD_RENDERER=OFF",
                    "-DBUILD_TESTING=ON",
                ],
                targets=None,
                jobs=args.jobs,
                env=env,
            )
            elf_dirs.append(game_bld / "game")
            run_env = env.copy()
            run_env["LLVM_PROFILE_FILE"] = str(prof_dir / "game-%p-%m.profraw")
            res = subprocess.run(
                ["ctest", "--test-dir", str(game_bld), "--output-on-failure", "-j4"],
                env=run_env,
            )
            if res.returncode != 0:
                test_failures.append("game ctest")
            diff_bin = game_bld / "game" / "pe32-differential-native"
            if diff_bin.is_file():
                res = subprocess.run([str(diff_bin), str(build_dir / "pe32-diff.bin")], env=run_env)
                if res.returncode != 0:
                    test_failures.append("pe32-differential-native")

        if args.scope in ("all", "native-encounter"):
            if not install.is_dir():
                raise SystemExit(f"Prepared installation missing: {install}")
            ne_bld = build_dir / "native-encounter"
            configure_and_build(
                repo_root / "apps" / "native-encounter",
                ne_bld,
                [f"-DMNM_ENCOUNTER_INSTALL={install}", "-DBUILD_TESTING=ON"],
                targets=NATIVE_ENCOUNTER_TARGETS,
                jobs=args.jobs,
                env=env,
            )
            elf_dirs.append(ne_bld)
            run_env = env.copy()
            run_env["LLVM_PROFILE_FILE"] = str(prof_dir / "ne-%p-%m.profraw")
            res = subprocess.run(
                [
                    "ctest",
                    "--test-dir",
                    str(ne_bld),
                    "-R",
                    "^(native-installed-encounter|native-species-skirmish|native-full-map|"
                    "native-realm-battle|native-wizard-spellbook|pure-native-spell-artifact-parity|"
                    "native-all-species|native-campaign-mission|native-region-stitch|"
                    "native-wizard-wzd-ai|native-multi-wizard|native-determinism-benchmark|"
                    "native-campaign-all-regions-endurance)$",
                    "--output-on-failure",
                    "-j4",
                ],
                env=run_env,
            )
            if res.returncode != 0:
                test_failures.append("native-encounter ctest")

            extra_out = build_dir / "ne-out"
            extra_out.mkdir(exist_ok=True)
            extra_runs = [
                [str(ne_bld / "paired-encounter-helper-test"), str(install)],
                [str(ne_bld / "native-regional-danger-test"), str(install)],
                [str(ne_bld / "native-owner-knowledge-test"), str(install)],
                [str(ne_bld / "native-owner-visibility-test"), str(install)],
                [str(ne_bld / "native-owner-group-planner-test"), str(install)],
                [str(ne_bld / "native-owner-replanning-test"), str(install)],
                [str(ne_bld / "native-owner-task-inputs-test"), str(install)],
                [str(ne_bld / "native-owner-task-inputs-test"), str(install), "--scheduler"],
                [str(ne_bld / "native-owner-planner-test"), str(install), str(extra_out / "planner")],
                [str(ne_bld / "native-owner-sources-test"), str(install), str(extra_out / "sources")],
                [str(ne_bld / "native-owner-source-decisions-test"), str(install), str(extra_out / "decisions")],
                [str(ne_bld / "native-owner-skirmish-test"), str(install), str(extra_out / "skirmish")],
            ]
            for cmd in extra_runs:
                r = subprocess.run(cmd, env=run_env, stdout=subprocess.DEVNULL)
                if r.returncode != 0:
                    test_failures.append(Path(cmd[0]).name)

        profraws = [p for p in sorted(prof_dir.glob("*.profraw")) if p.stat().st_size > 0]
        if not profraws:
            raise SystemExit("No non-empty .profraw files collected.")
        prof_list = build_dir / "profraw.list"
        prof_list.write_text("\n".join(str(p) for p in profraws) + "\n")
        merged = build_dir / "merged.profdata"
        subprocess.run(
            ["llvm-profdata", "merge", "-sparse", "-f", str(prof_list), "-o", str(merged)],
            check=True,
        )

        bins = collect_elf_binaries(elf_dirs)
        if not bins:
            raise SystemExit("No ELF binaries found for llvm-cov.")
        obj_args = [str(bins[0])]
        for b in bins[1:]:
            obj_args += ["-object", str(b)]

        scopes: list[tuple[str, Path]] = []
        if args.scope in ("all", "game"):
            scopes.append(("game/simulation", repo_root / "game" / "simulation"))
        if args.scope in ("all", "native-encounter"):
            scopes.append(("apps/native-encounter", repo_root / "apps" / "native-encounter"))

        summary_out: dict[str, Any] = {
            "root": str(repo_root),
            "profraw_count": len(profraws),
            "elf_count": len(bins),
            "test_failures": test_failures,
            "scopes": {},
        }

        gs_export: dict[str, Any] | None = None
        for label, subdir in scopes:
            rep = subprocess.run(
                ["llvm-cov", "report", f"-instr-profile={merged}", "--show-branch-summary", *obj_args, str(subdir)],
                capture_output=True,
                text=True,
                check=True,
            )
            print(f"\n=== llvm-cov branch summary: {label} ===")
            print(rep.stdout)

            exp = subprocess.run(
                ["llvm-cov", "export", f"-instr-profile={merged}", "-format=text", *obj_args, str(subdir)],
                capture_output=True,
                text=True,
                check=True,
            )
            exp_doc = json.loads(exp.stdout)
            if label == "game/simulation":
                gs_export = exp_doc
            classified = classify_missed_branches(exp_doc, repo_root, top_n=args.top_blindspots)
            summary_out["scopes"][label] = classified
            t = classified["totals"]
            print(
                f"[{label}] .cpp branch arms: {t['branch_arms_total'] - t['branch_arms_missed']}/"
                f"{t['branch_arms_total']} ({t['branch_percent']:.2f}%) | "
                f"0-fn={t['missed_in_zero_fn']} def={t['missed_defensive']} "
                f"logic_both0={t['missed_logic_both0']} logic_1side={t['missed_logic_onesided']}"
            )

        if args.compare_pe32 is not None and gs_export is not None:
            chaos_exe = (
                main_root / "working" / "game-nocd" / "Chaos.exe"
                if str(args.compare_pe32) == "AUTO"
                else args.compare_pe32.resolve()
            )
            if chaos_exe.is_file():
                cfg_rows = compare_pe32_cfgs(gs_export, repo_root, chaos_exe)
                summary_out["pe32_cfg_comparison"] = cfg_rows
                print(f"\n=== PE32 ({chaos_exe.name}) vs Native CFG Gaps (top 15) ===")
                for r in cfg_rows[:15]:
                    print(
                        f"  {r['function']:<40} {r['pe32_va']} jcc={r['pe32_jcc']:3d} "
                        f"nat={r['native_conds']:3d} gap={r['gap']:+4d} cov={r['native_branch_percent']:5.1f}%"
                    )

        if args.json_out:
            args.json_out.parent.mkdir(parents=True, exist_ok=True)
            args.json_out.write_text(json.dumps(summary_out, indent=2) + "\n")
            print(f"\nWrote JSON summary: {args.json_out}")

        if test_failures:
            print(f"\nWARNING: Test failures recorded during coverage run: {', '.join(test_failures)}",
                  file=sys.stderr)
            return 1
        return 0
    finally:
        if owns_build_dir and not args.keep_build and build_dir.exists():
            shutil.rmtree(build_dir, ignore_errors=True)


if __name__ == "__main__":
    raise SystemExit(main())
