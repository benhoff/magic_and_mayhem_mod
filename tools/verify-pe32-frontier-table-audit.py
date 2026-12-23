#!/usr/bin/env python3
"""Static PE32 verifier for the 16 open-frontier dispatch table audit (Chaos.exe nocd-40209ca7):
1. Closes owner-fallback-owned-lifecycle-domain (0x005c53c0, exact 7-slot vtable + 0x4181c0 1-byte ret Save
   + 0x49742400 float boundary at +28).
2. Closes owner-task6-owned-source-domain (0x005c596c, exact 7-slot Kind 6 vtable + 0x005c5988 next vtable
   boundary at +28).
3. Verifies exact whole-binary static writer census for [0x006c4e3c] (required-indexed-primary-callers-20261110):
   67 total .text refs = 59 ff15 calls + 6 immediate writes ({0x59521a, 0x5947b2, 0x57de00}) + 2 refs in
   swap helper 0x581700 (supplying 0x581730), while retaining complete=false for the 14 synthetic frontier records.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_SHA256 = "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    ("owner_fallback_save_noop_4181c0", 0x004181C0, "c3909090"),
    ("owner_fallback_rdata_end_5c53dc", 0x005C53DC, "00247449"),
    ("owner_task6_rdata_next_5c5988", 0x005C5988, "c02f4300"),
    (
        "indexed_primary_swap_581700",
        0x00581700,
        "8b0dc4606f0085c97505b930175800a13c4e6c00890d3c4e6c00a3c8606f00a3c4606f00c3",
    ),
]

EXPECTED_FALLBACK_VTABLE_VA = 0x005C53C0
EXPECTED_FALLBACK_SLOTS = [
    0x00415640,  # Prepare
    0x00419E40,  # Clone
    0x00415670,  # Next
    0x004181C0,  # Save (1-byte ret)
    0x004156A0,  # Lifetime
    0x00419900,  # Execute
    0x00419910,  # OnExpire
]

EXPECTED_TASK6_VTABLE_VA = 0x005C596C
EXPECTED_TASK6_SLOTS = [
    0x00431BE0,  # Prepare
    0x00426070,  # Clone
    0x00431CE0,  # Next
    0x004261B0,  # Save
    0x004328D0,  # Lifetime
    0x00432900,  # Execute
    0x00432FB0,  # OnExpire
]

EXPECTED_6C4E3C_IMM_WRITES: dict[int, int] = {
    0x00484519: 0x0059521A,
    0x00484545: 0x005947B2,
    0x0048457C: 0x0057DE00,
    0x0048486E: 0x0059521A,
    0x0048489A: 0x005947B2,
    0x004848CB: 0x0057DE00,
}

EXPECTED_6C4E3C_SWAP_REFS: tuple[int, ...] = (0x00581710, 0x00581716)
EXPECTED_6C4E3C_TOTAL_TEXT_REFS = 67
EXPECTED_6C4E3C_POSSIBLE_TARGETS: frozenset[int] = frozenset({
    0x0059521A,
    0x005947B2,
    0x0057DE00,
    0x00581730,
})

CLOSED_FRONTIER_TABLES: tuple[str, ...] = (
    "owner-fallback-owned-lifecycle-domain",
    "owner-task6-owned-source-domain",
)

RETAINED_OPEN_FRONTIER_TABLES: tuple[str, ...] = (
    "world-complete-raster-admission-20261008",
    "native-other-pixel-producer-routes-20261014",
    "actor-downstream-direct-services",
    "actor-service-concrete-routing",
    "actor-session-source-routing",
    "actor-concrete-provider-frontier-routing",
    "actor-profile-palette-provider-routing",
    "actor-font-provider-routing",
    "actor-support-provider-routing",
    "actor-particle-provider-routing",
    "actor-emission-provider-routing",
    "actor-emitter-family-routing",
    "cursor-hotspot-rejected-raster-20261108",
    "required-indexed-primary-callers-20261110",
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

    def read_u32(self, va: int) -> int:
        return struct.unpack_from("<I", self.data, self.va_to_off(va))[0]


def verify_binary(exe_path: Path) -> dict[str, Any]:
    raw = exe_path.read_bytes()
    sha = hashlib.sha256(raw).hexdigest()
    errors: list[str] = []
    if sha != EXPECTED_SHA256:
        errors.append(f"Chaos.exe SHA-256 mismatch: {sha} != {EXPECTED_SHA256}")
    pe = PEImage(raw)
    text_sec = next(s for s in pe.secs if s[0] == ".text")
    text_va = text_sec[1]
    text_bytes = raw[text_sec[3] : text_sec[3] + text_sec[4]]

    anchors: dict[str, dict[str, Any]] = {}
    for name, va, expected_hex in ANCHOR_SPECS:
        actual_hex = pe.read_bytes(va, len(expected_hex) // 2).hex()
        ok = actual_hex == expected_hex
        anchors[name] = {"va": f"0x{va:08x}", "ok": ok}
        if not ok:
            errors.append(f"Anchor {name} @ 0x{va:08x} mismatch: {actual_hex} != {expected_hex}")

    # 1. Verify exact 7-slot Fallback (0x5c53c0) and Kind 6 (0x5c596c) vtables
    fb_slots = [pe.read_u32(EXPECTED_FALLBACK_VTABLE_VA + 4 * i) for i in range(7)]
    fb_ok = fb_slots == EXPECTED_FALLBACK_SLOTS
    anchors["owner_fallback_vtable_5c53c0"] = {"va": f"0x{EXPECTED_FALLBACK_VTABLE_VA:08x}", "slots": 7, "ok": fb_ok}
    if not fb_ok:
        errors.append(f"Fallback vtable 0x5c53c0 mismatch: {[hex(x) for x in fb_slots]}")

    t6_slots = [pe.read_u32(EXPECTED_TASK6_VTABLE_VA + 4 * i) for i in range(7)]
    t6_ok = t6_slots == EXPECTED_TASK6_SLOTS
    anchors["owner_task6_vtable_5c596c"] = {"va": f"0x{EXPECTED_TASK6_VTABLE_VA:08x}", "slots": 7, "ok": t6_ok}
    if not t6_ok:
        errors.append(f"Task 6 vtable 0x5c596c mismatch: {[hex(x) for x in t6_slots]}")

    # 2. Verify exhaustive whole-.text reference census for [0x006c4e3c]
    pat = struct.pack("<I", 0x006C4E3C)
    total_refs = 0
    call_refs = 0
    imm_writes: dict[int, int] = {}
    swap_refs: list[int] = []
    pos = 0
    while True:
        pos = text_bytes.find(pat, pos)
        if pos == -1:
            break
        total_refs += 1
        ref_va = text_va + pos
        prev2 = text_bytes[max(0, pos - 2) : pos]
        if prev2 == b"\xff\x15":
            call_refs += 1
        elif prev2 == b"\xc7\x05":
            imm_writes[ref_va] = struct.unpack_from("<I", text_bytes, pos + 4)[0]
        elif ref_va in EXPECTED_6C4E3C_SWAP_REFS:
            swap_refs.append(ref_va)
        else:
            errors.append(f"Unexpected non-call reference to 0x006c4e3c @ 0x{ref_va:08x}")
        pos += 1

    if total_refs != EXPECTED_6C4E3C_TOTAL_TEXT_REFS:
        errors.append(f"0x006c4e3c .text ref count mismatch: {total_refs} != {EXPECTED_6C4E3C_TOTAL_TEXT_REFS}")
    if imm_writes != EXPECTED_6C4E3C_IMM_WRITES:
        errors.append(f"0x006c4e3c immediate writes mismatch: {imm_writes}")
    if tuple(swap_refs) != EXPECTED_6C4E3C_SWAP_REFS:
        errors.append(f"0x006c4e3c swap refs mismatch: {[hex(x) for x in swap_refs]}")

    return {
        "ok": not errors,
        "sha256": sha,
        "errors": errors,
        "binary": {
            "ok": not errors,
            "sha256": sha,
            "anchors": anchors,
        },
        "closed_frontier_tables": len(CLOSED_FRONTIER_TABLES),
        "retained_open_frontier_tables": len(RETAINED_OPEN_FRONTIER_TABLES),
        "indexed_primary_6c4e3c_total_refs": total_refs,
        "indexed_primary_6c4e3c_call_refs": call_refs,
        "indexed_primary_6c4e3c_targets": sorted(hex(x) for x in EXPECTED_6C4E3C_POSSIBLE_TARGETS),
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
    report = verify_binary(exe_path)
    encoded = json.dumps(report, indent=2, sort_keys=True) + "\n"
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(encoded, encoding="utf-8")
    if args.stdout_json:
        sys.stdout.write(encoded)
    else:
        status = "PASS" if report["ok"] else "FAIL"
        anchors_ok = sum(1 for a in report["binary"]["anchors"].values() if a["ok"])
        anchors_total = len(report["binary"]["anchors"])
        print(
            f"PE32 frontier-table audit verification: {status} "
            f"(anchors={anchors_ok}/{anchors_total}, "
            f"closed={report['closed_frontier_tables']}, "
            f"retained_open={report['retained_open_frontier_tables']}, "
            f"6c4e3c_targets={len(report['indexed_primary_6c4e3c_targets'])})"
        )
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    if args.strict and not report["ok"]:
        return 1
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
