#!/usr/bin/env python3
"""Static PE32 verifier for the 5 closed queue-draw & shared-screen-tick dispatch tables
(Chaos.exe nocd-40209ca7):
1. RI.queue-draw-00501184 (35-entry jump table + cmp eax,0x22 / ja 0x50084c default)
2. RI.queue-draw-00501210 (35-entry jump table + cmp eax,0x22 / ja 0x500d05 default)
3. RI.queue-draw-0050129c (35-entry jump table + cmp eax,0x22 / ja 0x501126 default)
4. screen-tick-external-service-frontier (0x005595d0..0x0055981d: all 8 direct E8 targets + 6 vcall offsets)
5. screen-shared-tick-concrete-targets (exhaustive whole-binary proof: all 22 vtables inheriting 0x005595d0
   at +0x10 and all 132 concrete callback targets at offsets +00/+04/+08/+0c/+28/+2c)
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
    ("queue_draw_501184_switch", 0x005003F3, "83f8220f8750040000ff248584115000"),
    ("queue_draw_501210_switch", 0x00500934, "83f8220f87c8030000ff248510125000"),
    ("queue_draw_50129c_switch", 0x00500D60, "83f8220f87bd030000ff24859c125000"),
    ("queue_draw_table_end_nop", 0x00501328, "9090909090909090"),
    ("screen_tick_vcall_08", 0x00559613, "8b0de0346f0085c974058b01ff5008"),
    ("screen_tick_vcall_00", 0x005596C3, "e8a8acf4ff8b0de0346f008b11ff12"),
    ("screen_tick_vcall_04", 0x00559725, "8b0de0346f008b01ff5004"),
    ("screen_tick_vcall_0c", 0x00559759, "8b0de0346f0085c90f84b10000008b01ff500c"),
    ("screen_tick_vcall_28", 0x005597C3, "8b168bceff5228"),
    ("screen_tick_vcall_2c", 0x0055980C, "8b068bceff502ce858b8f4ff"),
]

QUEUE_DRAW_TABLES: tuple[tuple[str, int, int, int], ...] = (
    ("RI.queue-draw-00501184", 0x00501184, 0x00500403, 0x00500944),
    ("RI.queue-draw-00501210", 0x00501210, 0x00500944, 0x00500DC4),
    ("RI.queue-draw-0050129c", 0x0050129C, 0x00500D70, 0x00501184),
)

EXPECTED_SCREEN_TICK_DIRECT_TARGETS: frozenset[int] = frozenset({
    0x004A4370,
    0x004A4380,
    0x004A45B0,
    0x005571E0,
    0x004A5070,
    0x004A39A0,
    0x0058ED80,
    0x0058BF40,
})

EXPECTED_SCREEN_VTABLES: tuple[int, ...] = (
    0x005C5EBC, 0x005C5EF4, 0x005C6120, 0x005C63E4, 0x005C641C, 0x005C6454,
    0x005C648C, 0x005C64C4, 0x005C64FC, 0x005C6534, 0x005C6564, 0x005C659C,
    0x005C65D4, 0x005C660C, 0x005C6644, 0x005C667C, 0x005C66B4, 0x005C66EC,
    0x005C67F8, 0x005C689C, 0x005C6940, 0x005C6978,
)

SHARED_TICK_CALLBACK_OFFSETS: tuple[int, ...] = (0x00, 0x04, 0x08, 0x0C, 0x28, 0x2C)

TARGET_DISPATCH_TABLE_IDS: tuple[str, ...] = (
    "RI.queue-draw-00501184",
    "RI.queue-draw-00501210",
    "RI.queue-draw-0050129c",
    "screen-tick-external-service-frontier",
    "screen-shared-tick-concrete-targets",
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
    text_start, text_end = text_sec[1], text_sec[1] + text_sec[4]

    anchors: dict[str, dict[str, Any]] = {}
    for name, va, expected_hex in ANCHOR_SPECS:
        actual_hex = pe.read_bytes(va, len(expected_hex) // 2).hex()
        ok = actual_hex == expected_hex
        anchors[name] = {"va": f"0x{va:08x}", "ok": ok}
        if not ok:
            errors.append(f"Anchor {name} @ 0x{va:08x} mismatch: {actual_hex} != {expected_hex}")

    # 1. Three RI.queue-draw 35-entry jump tables (105 targets total)
    queue_draw_targets_checked = 0
    for tid, tbl_va, lo_va, hi_va in QUEUE_DRAW_TABLES:
        vals = [pe.read_u32(tbl_va + 4 * i) for i in range(35)]
        ok = all(lo_va <= v < hi_va for v in vals)
        anchors[tid.replace(".", "_").replace("-", "_")] = {"va": f"0x{tbl_va:08x}", "entries": 35, "ok": ok}
        queue_draw_targets_checked += 35
        if not ok:
            bad = [hex(v) for v in vals if not (lo_va <= v < hi_va)]
            errors.append(f"{tid} @ 0x{tbl_va:08x} out-of-range targets: {bad}")

    # 2. All direct E8 call targets inside 0x005595d0..0x0055981d
    fn_start, fn_end = 0x005595D0, 0x0055981D
    fn_bytes = pe.read_bytes(fn_start, fn_end - fn_start)
    found_direct: set[int] = set()
    for off in range(len(fn_bytes) - 5):
        if fn_bytes[off] == 0xE8:
            rel = struct.unpack_from("<i", fn_bytes, off + 1)[0]
            tgt = fn_start + off + 5 + rel
            if tgt in EXPECTED_SCREEN_TICK_DIRECT_TARGETS:
                found_direct.add(tgt)
    if found_direct != EXPECTED_SCREEN_TICK_DIRECT_TARGETS:
        errors.append(
            f"0x005595d0 direct call targets mismatch: "
            f"missing={[hex(x) for x in EXPECTED_SCREEN_TICK_DIRECT_TARGETS - found_direct]}"
        )

    # 3. Exhaustive whole-binary scan for 0x005595d0 -> exact 22 .rdata screen vtables x 6 callbacks = 132 targets
    pat = struct.pack("<I", 0x005595D0)
    found_vtables: list[int] = []
    for name, vs, _vz, rp, rs in pe.secs:
        buf = raw[rp : rp + rs]
        pos = 0
        while True:
            pos = buf.find(pat, pos)
            if pos == -1:
                break
            if name != ".rdata":
                errors.append(f"Unexpected non-.rdata occurrence of 0x005595d0 in {name} @ 0x{vs + pos:08x}")
            found_vtables.append(vs + pos - 0x10)
            pos += 1
    found_vtables.sort()
    if tuple(found_vtables) != EXPECTED_SCREEN_VTABLES:
        errors.append(
            f"0x005595d0 vtable set mismatch: found={len(found_vtables)} != expected={len(EXPECTED_SCREEN_VTABLES)}"
        )

    concrete_targets_checked = 0
    for vt in EXPECTED_SCREEN_VTABLES:
        if pe.read_u32(vt + 0x10) != 0x005595D0:
            errors.append(f"Vtable 0x{vt:08x}+0x10 != 0x005595d0")
        for off in SHARED_TICK_CALLBACK_OFFSETS:
            tgt = pe.read_u32(vt + off)
            if not (text_start <= tgt < text_end):
                errors.append(f"Vtable 0x{vt:08x}+0x{off:02x} target 0x{tgt:08x} outside .text")
            concrete_targets_checked += 1

    return {
        "ok": not errors,
        "sha256": sha,
        "errors": errors,
        "binary": {
            "ok": not errors,
            "sha256": sha,
            "anchors": anchors,
        },
        "verified_tables": len(TARGET_DISPATCH_TABLE_IDS),
        "queue_draw_targets_checked": queue_draw_targets_checked,
        "screen_tick_direct_targets": len(found_direct),
        "screen_vtables_inheriting_5595d0": len(found_vtables),
        "screen_concrete_targets_checked": concrete_targets_checked,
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
            f"PE32 queue-draw/screen-tick dispatch tables verification: {status} "
            f"(tables={report['verified_tables']}, anchors={anchors_ok}/{anchors_total}, "
            f"queue_draw={report['queue_draw_targets_checked']}, "
            f"screen_concrete={report['screen_concrete_targets_checked']})"
        )
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    if args.strict and not report["ok"]:
        return 1
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
