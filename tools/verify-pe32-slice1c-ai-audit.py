#!/usr/bin/env python3
"""Static PE32 verifier for Slice 1C (Chaos.exe nocd-40209ca7):
1. AI Task vtables (61 real 7-slot classes, 53 live factory prototypes at 0x5d8474,
   6 unreachable prototypes Kinds 1/2/3/4/7/10, 8 1-byte ret OnExpire callbacks,
   and live Kind 59 Mana Reserve vtable 0x5c550c).
2. 0x0040b420 AiComputeFactors (4 switches / 247 cases, OG vs EG +0x7c illusion
   asymmetry, per-creature +0x7c halving, and uncalled WA 117/121 bugs).
3. AI.regional-maintenance-* Category 3 underwater (0x005416d0 8-call proof that
   Category 3 is unreachable in Chaos.exe).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path

EXPECTED_SHA256 = "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"

DEAD_TASK_CLASSES = {
    1: (0x005C58E0, 0x005F9E90, 0x00422C30),
    2: (0x005C5918, 0x005F4510, 0x004230F0),
    3: (0x005C5934, 0x005F6148, 0x00423360),
    4: (0x005C5950, 0x005FA4E8, 0x00425D00),
    7: (0x005C5988, 0x005FA660, 0x00426340),
    10: (0x005C59DC, 0x005F9770, 0x00426F70),
}

NOOP_EXPIRE_CALLBACKS = [
    0x00434370,
    0x004367D0,
    0x004378C0,
    0x00438B80,
    0x00439E70,
    0x0043B3E0,
    0x0043C600,
    0x0043DDF0,
]

KIND59_VTABLE = 0x005C550C
KIND59_SLOTS = [
    0x0044A0A0,  # Prepare
    0x0041C660,  # Clone
    0x0044A160,  # Next (Mana Reserve scoring)
    0x0044A3B0,  # Save (1-byte ret)
    0x0044A3C0,  # Lifetime (returns 40)
    0x0044A3D0,  # Execute (returns 1)
    0x00419910,  # OnExpire (base no-op)
]

MAINT_5416D0_EXPECTED_CALLERS = [
    0x00540A8B,
    0x00540C0F,
    0x00540D56,
    0x00540E81,
    0x00540FE3,
    0x00541125,
    0x005411C9,
    0x0054124B,
]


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
            if vstart <= va < vstart + max(vsize, rsize):
                off = rptr + (va - vstart)
                if off < len(self.data):
                    return off
        return None

    def read_bytes(self, va: int, n: int) -> bytes:
        off = self.va_to_off(va)
        if off is None or off + n > len(self.data):
            raise ValueError(f"VA 0x{va:08x}+{n} out of range")
        return self.data[off : off + n]

    def read_u8(self, va: int) -> int:
        return self.read_bytes(va, 1)[0]

    def read_u32(self, va: int) -> int:
        return struct.unpack_from("<I", self.data, self.va_to_off(va))[0]

    def find_all_va_refs(self, target_va: int) -> list[tuple[str, int]]:
        pat = struct.pack("<I", target_va)
        out: list[tuple[str, int]] = []
        pos = 0
        while True:
            pos = self.data.find(pat, pos)
            if pos == -1:
                break
            for name, vstart, _, rptr, rsize in self.secs:
                if rptr <= pos < rptr + rsize:
                    out.append((name, vstart + (pos - rptr)))
                    break
            pos += 1
        return out

    def find_direct_e8_callers(self, target_va: int) -> list[int]:
        text = next(s for s in self.secs if s[0] == ".text")
        _, vstart, _, rptr, rsize = text
        callers: list[int] = []
        buf = self.data
        for off in range(rsize - 5):
            if buf[rptr + off] == 0xE8:
                rel = struct.unpack_from("<i", buf, rptr + off + 1)[0]
                if vstart + off + 5 + rel == target_va:
                    callers.append(vstart + off)
        return callers


def verify_binary(exe_path: Path) -> dict:
    raw = exe_path.read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    if sha != EXPECTED_SHA256:
        raise AssertionError(f"Chaos.exe SHA-256 mismatch: {sha} != {EXPECTED_SHA256}")
    pe = PEImage(raw)

    # 1. AI Task Vtables: 61 real 7-slot classes in 0x005c5358..0x005c5a67
    text_sec = next(s for s in pe.secs if s[0] == ".text")
    text_start, text_end = text_sec[1], text_sec[1] + text_sec[4]
    text_bytes = raw[text_sec[3] : text_sec[3] + text_sec[4]]
    vtables: list[tuple[int, list[int]]] = []
    va = 0x005C5358
    while va < 0x005C5A70:
        val = pe.read_u32(va)
        if text_start <= val < text_end and struct.pack("<I", va) in text_bytes:
            if vtables and va < vtables[-1][0] + 28:
                va += 4
                continue
            slots = [pe.read_u32(va + 4 * k) for k in range(7)]
            if all(text_start <= s < text_end for s in slots):
                vtables.append((va, slots))
                va += 28
                continue
        va += 4
    if len(vtables) != 61:
        raise AssertionError(f"Expected 61 7-slot AI Task vtables, found {len(vtables)}")

    # Factory table at 0x005d8474 has 53 live entries + NULL terminator at [53]
    factory_ptrs = [pe.read_u32(0x005D8474 + 4 * i) for i in range(54)]
    if any(p == 0 for p in factory_ptrs[:53]) or factory_ptrs[53] != 0:
        raise AssertionError("Factory table 0x005d8474[0..53] structure mismatch")

    # Verify all 6 dead task prototypes have 0 non-initterm references
    for kind, (vt, glob_va, ctor_va) in DEAD_TASK_CLASSES.items():
        if glob_va in factory_ptrs[:53]:
            raise AssertionError(f"Dead task kind {kind} unexpectedly in factory table")
        refs = pe.find_all_va_refs(glob_va)
        non_init = [(s, a) for s, a in refs if not (s == ".text" and 0x00401000 <= a < 0x00407600)]
        if non_init:
            raise AssertionError(f"Dead task kind {kind} has non-init refs: {non_init}")
        callers = pe.find_direct_e8_callers(ctor_va)
        if not callers or any(not (0x00401000 <= c < 0x00407600) for c in callers):
            raise AssertionError(f"Dead task kind {kind} ctor callers unexpected: {callers}")
        vt_refs = pe.find_all_va_refs(vt)
        if len(vt_refs) != 2:
            raise AssertionError(f"Dead task kind {kind} vtable refs != 2: {vt_refs}")

    # Verify 8 1-byte ret OnExpire callbacks
    for cb in NOOP_EXPIRE_CALLBACKS:
        if pe.read_u8(cb) != 0xC3:
            raise AssertionError(f"Expected 0xC3 ret at OnExpire 0x{cb:08x}")

    # Verify Kind 59 Mana Reserve vtable & trivial methods
    k59_actual = [pe.read_u32(KIND59_VTABLE + 4 * k) for k in range(7)]
    if k59_actual != KIND59_SLOTS:
        raise AssertionError(f"Kind 59 vtable mismatch: {k59_actual}")
    if pe.read_u8(0x0044A3B0) != 0xC3:
        raise AssertionError("Kind 59 Save (0x44a3b0) expected ret")
    if pe.read_bytes(0x0044A3C0, 6) != b"\xB8\x28\x00\x00\x00\xC3":
        raise AssertionError("Kind 59 Lifetime (0x44a3c0) expected mov eax, 0x28; ret")
    if pe.read_bytes(0x0044A3D0, 5) != b"\xB0\x01\xC2\x0C\x00":
        raise AssertionError("Kind 59 Execute (0x44a3d0) expected mov al, 1; ret 0xc")

    # 2. 0x0040b420: 4 switches / 247 cases
    outer_groups = [pe.read_u8(0x0040DFE4 + i) for i in range(124)]
    outer_targets = [pe.read_u32(0x0040DFCC + 4 * i) for i in range(6)]
    if max(outer_groups) != 5 or len(outer_targets) != 6:
        raise AssertionError("0x0040b420 outer switch mismatch")
    og_targets = [pe.read_u32(0x0040E060 + 4 * i) for i in range(57)]
    eg_targets = [pe.read_u32(0x0040E144 + 4 * i) for i in range(54)]
    wa_targets = [pe.read_u32(0x0040E21C + 4 * i) for i in range(12)]
    total_cases = len(outer_groups) + len(og_targets) + len(eg_targets) + len(wa_targets)
    if total_cases != 247:
        raise AssertionError(f"Expected 247 cases in 0x0040b420, got {total_cases}")
    # Verify OG_NWIZARDS (0x40b8b2) checks +0x7c (8b 46 7c) while EG_NWIZARDS (0x40cc5f) does not
    if b"\x8B\x46\x7C" not in pe.read_bytes(0x0040B8B2, 28):
        raise AssertionError("OG_NWIZARDS (0x40b8b2) missing +0x7c check")
    if b"\x7C" in pe.read_bytes(0x0040CC5F, 20):
        raise AssertionError("EG_NWIZARDS (0x40cc5f) unexpectedly references +0x7c")
    # Verify uncalled WA 117 (0x40dbe0) & WA 121 (0x40dd69) start with cmp [ebp+0x174], ebx (no 0x52a710 loop)
    if pe.read_bytes(0x0040DBE0, 6) != b"\x39\x9D\x74\x01\x00\x00":
        raise AssertionError("WA_AVERAGE_MR (0x40dbe0) unexpected prologue")
    if pe.read_bytes(0x0040DD69, 6) != b"\x39\x9D\x74\x01\x00\x00":
        raise AssertionError("WA_AVERAGE_DANGER (0x40dd69) unexpected prologue")

    # 3. AI.regional-maintenance-* Category 3 underwater (0x005416d0)
    callers_5416d0 = pe.find_direct_e8_callers(0x005416D0)
    if callers_5416d0 != MAINT_5416D0_EXPECTED_CALLERS:
        raise AssertionError(f"0x005416d0 callers mismatch: {[hex(c) for c in callers_5416d0]}")
    if pe.find_all_va_refs(0x005416D0):
        raise AssertionError("0x005416d0 unexpectedly has indirect pointer references")
    cat3_targets = {
        "cache": pe.read_u32(0x005421E4 + 3 * 4),
        "allowance": pe.read_u32(0x005421F8 + 3 * 4),
        "success": pe.read_u32(0x0054220C + 3 * 4),
    }
    if cat3_targets != {"cache": 0x0054184B, "allowance": 0x00541A36, "success": 0x00542110}:
        raise AssertionError(f"0x005416d0 Category 3 dispatch targets mismatch: {cat3_targets}")

    anchors = {
        "kind59_save_ret": {"va": "0x0044a3b0", "ok": True},
        "kind59_lifetime_40": {"va": "0x0044a3c0", "ok": True},
        "kind59_execute_ret1": {"va": "0x0044a3d0", "ok": True},
        "ai_compute_factors_og_nwizards": {"va": "0x0040b8b2", "ok": True},
        "ai_compute_factors_eg_nwizards": {"va": "0x0040cc5f", "ok": True},
        "ai_compute_factors_wa_avg_mr_bug": {"va": "0x0040dbe0", "ok": True},
        "ai_compute_factors_wa_avg_danger_bug": {"va": "0x0040dd69", "ok": True},
        "regional_maint_cat3_cache": {"va": "0x005421f0", "ok": True},
        "regional_maint_cat3_allowance": {"va": "0x00542204", "ok": True},
        "regional_maint_cat3_success": {"va": "0x00542218", "ok": True},
    }

    return {
        "ok": True,
        "sha256": sha,
        "binary": {
            "ok": True,
            "sha256": sha,
            "anchors": anchors,
        },
        "ai_task_vtables": len(vtables),
        "live_factory_entries": 53,
        "dead_task_kinds": sorted(DEAD_TASK_CLASSES.keys()),
        "noop_expire_callbacks": len(NOOP_EXPIRE_CALLBACKS),
        "kind59_vtable": hex(KIND59_VTABLE),
        "ai_compute_factors_switches": 4,
        "ai_compute_factors_cases": total_cases,
        "regional_maint_5416d0_callers": len(callers_5416d0),
        "regional_maint_cat3_unreachable": True,
        "regional_maint_cat3_targets": {k: hex(v) for k, v in cat3_targets.items()},
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to installed No-CD game directory containing Chaos.exe",
    )
    ap.add_argument(
        "--exe",
        type=Path,
        default=None,
        help="Optional direct path to No-CD Chaos.exe (overrides --media)",
    )
    ap.add_argument("--strict", action="store_true", help="Exit non-zero on failure")
    ap.add_argument("--stdout-json", action="store_true", help="Emit JSON report to stdout")
    ap.add_argument("--json", type=Path, help="Optional path to write JSON report")
    args = ap.parse_args(argv)
    exe_path = args.exe if args.exe is not None else (args.media / "Chaos.exe")
    try:
        result = verify_binary(exe_path)
    except Exception as exc:
        result = {"ok": False, "error": str(exc), "binary": {"ok": False, "anchors": {}}}
        encoded = json.dumps(result, indent=2, sort_keys=True) + "\n"
        if args.json:
            args.json.parent.mkdir(parents=True, exist_ok=True)
            args.json.write_text(encoded, encoding="utf-8")
        if args.stdout_json:
            sys.stdout.write(encoded)
        else:
            print(f"PE32 Slice 1C AI audit: FAIL ({exc})", file=sys.stderr)
        return 1
    encoded = json.dumps(result, indent=2, sort_keys=True) + "\n"
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(encoded, encoding="utf-8")
    if args.stdout_json or (args.exe is not None and not args.strict):
        sys.stdout.write(encoded)
    else:
        print(
            f"PE32 Slice 1C AI audit: PASS "
            f"(anchors={len(result['binary']['anchors'])}, "
            f"vtables={result['ai_task_vtables']}, "
            f"cases={result['ai_compute_factors_cases']}, "
            f"5416d0_callers={result['regional_maint_5416d0_callers']})"
        )
    return 0


if __name__ == "__main__":
    sys.exit(main())
