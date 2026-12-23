#!/usr/bin/env python3
"""Static PE32 verifier for research/runtime/pe32-cfg-guard-clause-checklist-1k-2k.md.

Verifies against Chaos.exe (nocd-40209ca7), the sharded behavior register, and
the pinned binary inventory that:
1. All 1,024 B..2,047 B (1 KiB..2 KiB) behavior-mapped functions in
   {SP, CB, AI, PF, GP, CAST} (72 functions on master) are present in the
   checklist with matching byte sizes.
2. Every guard-clause row cites a unique JCC VA inside its function's binary
   ranges, with valid [x]/[~]/[ ] True/False arm checkboxes.
3. Every cited JCC VA decodes directly from Chaos.exe .text bytes as a real x86
   conditional jump (0x70..0x7f, 0x0f 0x80..0x8f, or 0xe3) whose decoded
   mnemonic and branch target VA match the checklist row.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_SHA256 = "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
TARGET_SUBSYSTEMS = frozenset({"SP", "CB", "AI", "PF", "GP", "CAST"})
MIN_FUNCTION_BYTES = 1024
MAX_FUNCTION_BYTES = 2048  # exclusive
VALID_CHECKBOXES = frozenset({"[x]", "[~]", "[ ]"})
# Straight-line branchless functions (0 JCC instructions in Chaos.exe) anchored by full-body SHA-256.
BRANCHLESS_ZERO_JCC_FUNCTIONS: dict[int, tuple[int, str]] = {
    0x00559970: (1039, "66c4632f1b43789c0578491dcc4d7d791dc12d1d5c5c2fb6d7be4a763ef7667d"),
}

CC_ALIASES: dict[int, frozenset[str]] = {
    0x0: frozenset({"jo"}),
    0x1: frozenset({"jno"}),
    0x2: frozenset({"jb", "jc", "jnae"}),
    0x3: frozenset({"jae", "jnb", "jnc"}),
    0x4: frozenset({"je", "jz"}),
    0x5: frozenset({"jne", "jnz"}),
    0x6: frozenset({"jbe", "jna"}),
    0x7: frozenset({"ja", "jnbe"}),
    0x8: frozenset({"js"}),
    0x9: frozenset({"jns"}),
    0xA: frozenset({"jp", "jpe"}),
    0xB: frozenset({"jnp", "jpo"}),
    0xC: frozenset({"jl", "jnge"}),
    0xD: frozenset({"jge", "jnl"}),
    0xE: frozenset({"jle", "jng"}),
    0xF: frozenset({"jg", "jnle"}),
}

CANONICAL_CC: dict[int, str] = {
    0x0: "jo", 0x1: "jno", 0x2: "jb", 0x3: "jae",
    0x4: "je", 0x5: "jne", 0x6: "jbe", 0x7: "ja",
    0x8: "js", 0x9: "jns", 0xA: "jp", 0xB: "jnp",
    0xC: "jl", 0xD: "jge", 0xE: "jle", 0xF: "jg",
}

ALL_JCC_MNEMONICS: frozenset[str] = frozenset().union(*CC_ALIASES.values(), {"jecxz", "jcxz"})

SECTION_HDR_RE = re.compile(
    r"^###\s+#(\d+)\s+—\s+`(0x[0-9a-fA-F]+)`\s+—\s+`([^`]+)`\s+\(([0-9,]+)\s+B"
)
JCC_BRANCH_RE = re.compile(
    r"\b(" + "|".join(sorted(ALL_JCC_MNEMONICS, key=len, reverse=True)) + r")\s+0x([0-9a-fA-F]+)\b",
    re.IGNORECASE,
)


class PEImage:
    def __init__(self, data: bytes) -> None:
        self.data = data
        pe_off = struct.unpack_from("<I", data, 0x3C)[0]
        num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
        opt_sz = struct.unpack_from("<H", data, pe_off + 20)[0]
        img_base = struct.unpack_from("<I", data, pe_off + 24 + 28)[0]
        sec_off = pe_off + 24 + opt_sz
        self.secs: list[tuple[str, int, int, int, int]] = []
        for i in range(num_sec):
            o = sec_off + i * 40
            name = data[o : o + 8].rstrip(b"\0").decode("ascii", "replace")
            vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, o + 8)
            self.secs.append((name, img_base + vaddr, vsize, rptr, rsize))

    def va_to_off(self, va: int) -> int | None:
        for _, vstart, vsize, rptr, rsize in self.secs:
            if vstart <= va < vstart + rsize:
                off = rptr + (va - vstart)
                if off < len(self.data):
                    return off
        return None

    def read_bytes(self, va: int, n: int) -> bytes:
        off = self.va_to_off(va)
        if off is None or off + n > len(self.data):
            raise ValueError(f"VA 0x{va:08x}+{n} out of range")
        return self.data[off : off + n]


def decode_jcc(pe: PEImage, va: int) -> dict[str, Any] | None:
    """Decode an x86-32 conditional jump at va directly from Chaos.exe bytes."""
    raw = pe.read_bytes(va, 6)
    b0 = raw[0]
    if 0x70 <= b0 <= 0x7F:
        cc = b0 & 0xF
        rel = struct.unpack_from("<b", raw, 1)[0]
        return {
            "va": va,
            "size": 2,
            "bytes_hex": raw[:2].hex(),
            "mnemonic": CANONICAL_CC[cc],
            "aliases": CC_ALIASES[cc],
            "target": (va + 2 + rel) & 0xFFFFFFFF,
            "fallthrough": (va + 2) & 0xFFFFFFFF,
        }
    if b0 == 0x0F and 0x80 <= raw[1] <= 0x8F:
        cc = raw[1] & 0xF
        rel = struct.unpack_from("<i", raw, 2)[0]
        return {
            "va": va,
            "size": 6,
            "bytes_hex": raw[:6].hex(),
            "mnemonic": CANONICAL_CC[cc],
            "aliases": CC_ALIASES[cc],
            "target": (va + 6 + rel) & 0xFFFFFFFF,
            "fallthrough": (va + 6) & 0xFFFFFFFF,
        }
    if b0 == 0xE3:
        rel = struct.unpack_from("<b", raw, 1)[0]
        return {
            "va": va,
            "size": 2,
            "bytes_hex": raw[:2].hex(),
            "mnemonic": "jecxz",
            "aliases": frozenset({"jecxz", "jcxz"}),
            "target": (va + 2 + rel) & 0xFFFFFFFF,
            "fallthrough": (va + 2) & 0xFFFFFFFF,
        }
    return None


def parse_checklist_markdown(path: Path) -> list[dict[str, Any]]:
    """Parse Section 3 per-function headings and guard-clause tables."""
    lines = path.read_text(encoding="utf-8").splitlines()
    functions: list[dict[str, Any]] = []
    cur: dict[str, Any] | None = None

    for line_no, line in enumerate(lines, 1):
        m = SECTION_HDR_RE.match(line)
        if m:
            cur = {
                "rank": int(m.group(1)),
                "entry": int(m.group(2), 16),
                "role": m.group(3),
                "size_bytes": int(m.group(4).replace(",", "")),
                "line": line_no,
                "guards": [],
            }
            functions.append(cur)
            continue
        if cur is None or not line.startswith("|"):
            continue
        cells = [
            c.replace(r"\|", "|").strip()
            for c in re.split(r"(?<!\\)\|", line.strip().strip("|"))
        ]
        if len(cells) != 9:
            continue
        if not cells[0].startswith("`G"):
            continue
        va_cell = cells[1].strip("`")
        if not re.fullmatch(r"0x[0-9a-fA-F]{6,8}", va_cell):
            cur["guards"].append({
                "line": line_no,
                "guard": cells[0],
                "va_raw": va_cell,
                "va": None,
                "predicate": cells[2].strip("`"),
                "t_box": cells[6].strip("`"),
                "f_box": cells[7].strip("`"),
            })
            continue
        cur["guards"].append({
            "line": line_no,
            "guard": cells[0],
            "va_raw": va_cell,
            "va": int(va_cell, 16),
            "predicate": cells[2].strip("`"),
            "t_box": cells[6].strip("`"),
            "f_box": cells[7].strip("`"),
        })
    return functions


def load_expected_register_functions(repo_root: Path) -> dict[int, dict[str, Any]]:
    """Load the authoritative set of 1,024..2,047 B behavior-mapped gameplay functions."""
    tools_dir = str(repo_root / "tools")
    if tools_dir not in sys.path:
        sys.path.insert(0, tools_dir)
    import coverage_evidence
    import coverage_register

    reg = coverage_register.load_register(repo_root)
    inv_path = reg["builds"][0]["inventory"]
    reader = coverage_evidence.Reader(repo_root)
    try:
        inv = json.loads(reader.read_bytes(inv_path))
    finally:
        reader.close()
    funcs = inv["functions"]
    func_by_entry = {
        f["entry"]: (f, sum(r[1] - r[0] for r in f["ranges"]))
        for f in funcs
    }
    ranges_idx = [(r[0], r[1], f["entry"]) for f in funcs for r in f["ranges"]]

    def find_func(addr: int | None) -> int | None:
        if addr is None:
            return None
        if addr in func_by_entry:
            return addr
        for lo, hi, entry in ranges_idx:
            if lo <= addr < hi:
                return entry
        return None

    mapped: dict[int, dict[str, Any]] = {}
    for b in reg["behaviors"]:
        prefix = b["id"].split(".")[0]
        if prefix not in TARGET_SUBSYSTEMS:
            continue
        for o in b.get("original", []):
            if o.get("relation", "code") == "data":
                continue
            fe = find_func(o.get("address"))
            if fe is None:
                continue
            f, sz = func_by_entry[fe]
            if MIN_FUNCTION_BYTES <= sz < MAX_FUNCTION_BYTES:
                entry = mapped.setdefault(
                    fe,
                    {
                        "entry": fe,
                        "size_bytes": sz,
                        "ranges": f["ranges"],
                        "behaviors": set(),
                    },
                )
                entry["behaviors"].add(b["id"])
    return mapped


def verify_checklist(repo_root: Path, exe_path: Path, checklist_path: Path) -> dict[str, Any]:
    errors: list[str] = []
    if not exe_path.is_file():
        return {
            "ok": False,
            "errors": [f"Chaos.exe not found at {exe_path}"],
            "binary": {"path": str(exe_path), "anchors": []},
        }

    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    if sha256 != EXPECTED_SHA256:
        errors.append(f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_SHA256}")

    pe = PEImage(data)
    parsed_funcs = parse_checklist_markdown(checklist_path)
    expected_funcs = load_expected_register_functions(repo_root)

    parsed_by_entry: dict[int, dict[str, Any]] = {}
    for pf in parsed_funcs:
        if pf["entry"] in parsed_by_entry:
            errors.append(f"Duplicate function section 0x{pf['entry']:08x} at line {pf['line']}")
        parsed_by_entry[pf["entry"]] = pf

    missing_entries = sorted(set(expected_funcs.keys()) - set(parsed_by_entry.keys()))
    extra_entries = sorted(set(parsed_by_entry.keys()) - set(expected_funcs.keys()))
    if missing_entries:
        errors.append(
            "Missing 1-2KB gameplay functions from checklist: "
            + ", ".join(f"0x{e:08x}" for e in missing_entries)
        )
    if extra_entries:
        errors.append(
            "Unexpected functions in checklist not in 1-2KB gameplay scope: "
            + ", ".join(f"0x{e:08x}" for e in extra_entries)
        )

    anchors: list[dict[str, Any]] = []
    arm_totals = {"[x]": 0, "[~]": 0, "[ ]": 0}
    total_guards = 0

    for pf in parsed_funcs:
        fe = pf["entry"]
        exp = expected_funcs.get(fe)
        ranges = exp["ranges"] if exp else []
        if exp and pf["size_bytes"] != exp["size_bytes"]:
            errors.append(
                f"0x{fe:08x} size mismatch: checklist={pf['size_bytes']} B, inventory={exp['size_bytes']} B"
            )
        if fe in BRANCHLESS_ZERO_JCC_FUNCTIONS:
            exp_len, exp_body_sha = BRANCHLESS_ZERO_JCC_FUNCTIONS[fe]
            body = pe.read_bytes(fe, exp_len)
            got_body_sha = hashlib.sha256(body).hexdigest()
            if got_body_sha != exp_body_sha:
                errors.append(
                    f"0x{fe:08x} branchless body SHA-256 mismatch: got {got_body_sha}, expected {exp_body_sha}"
                )
            if len(pf["guards"]) != 0:
                errors.append(
                    f"0x{fe:08x} is a branchless 0-JCC function but has {len(pf['guards'])} guards"
                )
        elif len(pf["guards"]) < 6:
            errors.append(f"0x{fe:08x} has only {len(pf['guards'])} guards (minimum 6 required)")

        seen_vas: set[int] = set()
        for g in pf["guards"]:
            total_guards += 1
            va = g["va"]
            if va is None:
                errors.append(f"0x{fe:08x} line {g['line']}: invalid JCC VA '{g['va_raw']}'")
                continue
            if va in seen_vas:
                errors.append(f"0x{fe:08x} line {g['line']}: duplicate JCC VA 0x{va:08x}")
            seen_vas.add(va)

            if ranges and not any(lo <= va < hi for lo, hi in ranges):
                errors.append(
                    f"0x{fe:08x} line {g['line']}: JCC VA 0x{va:08x} outside function ranges"
                )

            for side, box in (("T", g["t_box"]), ("F", g["f_box"])):
                if box not in VALID_CHECKBOXES:
                    errors.append(
                        f"0x{fe:08x} line {g['line']}: invalid {side} checkbox '{box}'"
                    )
                else:
                    arm_totals[box] += 1

            dec = decode_jcc(pe, va)
            if dec is None:
                errors.append(
                    f"0x{fe:08x} line {g['line']}: VA 0x{va:08x} does not decode as x86 JCC in Chaos.exe"
                )
                continue

            bm = JCC_BRANCH_RE.search(g["predicate"])
            if bm is None:
                errors.append(
                    f"0x{fe:08x} line {g['line']}: predicate '{g['predicate']}' missing explicit '<jcc> 0x<target>'"
                )
            else:
                cited_op = bm.group(1).lower()
                cited_tgt = int(bm.group(2), 16)
                if cited_op not in dec["aliases"]:
                    errors.append(
                        f"0x{fe:08x} line {g['line']}: JCC 0x{va:08x} mnemonic mismatch: "
                        f"checklist='{cited_op}', Chaos.exe='{dec['mnemonic']}'"
                    )
                if cited_tgt != dec["target"]:
                    errors.append(
                        f"0x{fe:08x} line {g['line']}: JCC 0x{va:08x} target mismatch: "
                        f"checklist=0x{cited_tgt:08x}, Chaos.exe=0x{dec['target']:08x}"
                    )

            anchors.append({
                "function": f"0x{fe:08x}",
                "role": pf["role"],
                "guard": g["guard"],
                "va": f"0x{va:08x}",
                "mnemonic": dec["mnemonic"],
                "target": f"0x{dec['target']:08x}",
                "bytes": dec["bytes_hex"],
                "t": g["t_box"],
                "f": g["f_box"],
            })

    try:
        rel_checklist = str(checklist_path.relative_to(repo_root))
    except ValueError:
        rel_checklist = str(checklist_path)

    return {
        "ok": len(errors) == 0,
        "errors": errors,
        "function_count": len(parsed_funcs),
        "expected_function_count": len(expected_funcs),
        "guard_count": total_guards,
        "arm_totals": arm_totals,
        "checklist_path": rel_checklist,
        "binary": {
            "path": str(exe_path),
            "sha256": sha256,
            "anchors": anchors,
        },
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify 1-2 KB PE32 CFG & True/False Guard-Clause Checklist against Chaos.exe."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=None,
        help="Directory containing unmodified No-CD Chaos.exe (default: working/game-nocd)",
    )
    parser.add_argument(
        "--exe",
        type=Path,
        default=None,
        help="Explicit path to Chaos.exe (overrides --media)",
    )
    parser.add_argument(
        "--checklist",
        type=Path,
        default=None,
        help="Path to checklist markdown (default: research/runtime/pe32-cfg-guard-clause-checklist-1k-2k.md)",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero on any mismatch or missing binary.",
    )
    parser.add_argument(
        "--stdout-json",
        action="store_true",
        help="Print structured JSON result to stdout.",
    )
    parser.add_argument(
        "--json",
        action="store_true",
        help="Alias for --stdout-json.",
    )
    args = parser.parse_args(argv)

    repo_root = Path(__file__).resolve().parents[1]
    if args.exe is not None:
        exe_path = args.exe
    elif args.media is not None:
        exe_path = args.media / "Chaos.exe"
    else:
        exe_path = repo_root / "working" / "game-nocd" / "Chaos.exe"
        if not exe_path.is_file():
            alt = repo_root.parents[2] / "working" / "game-nocd" / "Chaos.exe"
            if alt.is_file():
                exe_path = alt

    checklist_path = (
        args.checklist.resolve()
        if args.checklist is not None
        else (repo_root / "research" / "runtime" / "pe32-cfg-guard-clause-checklist-1k-2k.md")
    )

    result = verify_checklist(repo_root, exe_path, checklist_path)
    if args.stdout_json or args.json:
        print(json.dumps(result, indent=2))
    else:
        status = "PASS" if result["ok"] else "FAIL"
        print(
            f"[{status}] PE32 1-2KB CFG guard checklist: "
            f"{result.get('function_count', 0)}/{result.get('expected_function_count', 0)} functions, "
            f"{result.get('guard_count', 0)} JCC anchors verified, "
            f"arms={result.get('arm_totals', {})}"
        )
        for err in result["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if not result["ok"] and args.strict:
        return 1
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
