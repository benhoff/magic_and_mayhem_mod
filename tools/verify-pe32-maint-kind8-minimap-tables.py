#!/usr/bin/env python3
"""Static PE32 verifier for 21 closed dispatch tables (Chaos.exe nocd-40209ca7):
1. 3 AI.regional-maintenance-* category switches in 0x005416d0 (0x5421e4, 0x5421f8, 0x54220c)
   including cmp reg,4 / ja out-of-range guards and Slice 1C unreachable Cat 3 targets.
2. 16 kind8-vtable-* vtables in .rdata (0x005c73a8..0x005c7547): 11 strictly 6-slot,
   3 strictly 7-slot (5c7494, 5c74b0, 5c752c), and 2 strictly 8-slot (5c7450, 5c7470),
   verifying all 103 slot pointers and adjacent .rdata bounds.
3. 2 minimap dispatch tables: minimap-terrain-orientations (0x554810 fog + 0x554820 non-fog)
   and minimap-camera-outline-call-sites (0x555e08), including cmp eax,3 / ja out-of-range guards.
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
    ("maint_5416d0_cache_switch", 0x00541758, "83f90489060f87ad010000ff248de4215400"),
    ("maint_5416d0_allowance_switch", 0x005419B6, "83f804c785e56900007d0000000f87bd000000ff2485f8215400"),
    ("maint_5416d0_success_switch", 0x005420D6, "83f8048955300f87d2000000ff24850c225400"),
    ("minimap_terrain_fog_switch", 0x00553A90, "83f8030f875a0d0000ff248510485500"),
    ("minimap_terrain_nofog_switch", 0x00554240, "83f8030f87aa050000ff248520485500"),
    ("minimap_camera_outline_switch", 0x00555C42, "83f8037720ff2485085e5500"),
    ("kind8_slot6_setter_54ac90", 0x0054AC90, "8b4424048b5424088941248b44240c8951288b54241089412c8b4424148951308b542418894134895138c21800"),
    ("kind8_slot6_setter_54ac50", 0x0054AC50, "8b4424048b5424088941248b44240c8951288b54241089412c8b4424148951308b542418894134895138c21800"),
    ("kind8_slot7_getter_5472b0", 0x005472B0, "8b41448b8098070000c3"),
    ("kind8_slot7_getter_547370", 0x00547370, "8b41448b8010010000c3"),
    ("kind8_slot6_fwd_54ab40", 0x0054AB40, "8b44240c8b542408508b442408525083c11ce839cdffffc20c00"),
    ("kind8_rdata_float_boundary_5c7490", 0x005C7490, "0000f841"),
    ("kind8_rdata_end_boundary_5c7548", 0x005C7548, "ffffffffffffffff"),
]

EXPECTED_MAINT_TABLES: dict[str, tuple[int, list[int]]] = {
    "cache": (0x005421E4, [0x0054176A, 0x005417B5, 0x00541800, 0x0054184B, 0x005418B1]),
    "allowance": (0x005421F8, [0x005419D0, 0x005419FE, 0x00541A1B, 0x00541A36, 0x00541A53]),
    "success": (0x0054220C, [0x005420E9, 0x005420F6, 0x00542103, 0x00542110, 0x00542181]),
}

EXPECTED_MINIMAP_FOG_TARGETS = [0x00553AA0, 0x00553C72, 0x00553E75, 0x0055404F]
EXPECTED_MINIMAP_NOFOG_TARGETS = [0x00554250, 0x005543A7, 0x0055451D, 0x0055468E]
EXPECTED_MINIMAP_OUTLINE_TARGETS = [0x00555C4E, 0x00555C57, 0x00555C4E, 0x00555C60]

# Exact .rdata vtable slots for all 16 kind8-vtable-* tables (contiguous 0x5c73a8..0x5c7547 with float 31.0f at 0x5c7490).
EXPECTED_KIND8_VTABLES: dict[str, tuple[int, list[int]]] = {
    "kind8-vtable-5c73a8": (0x005C73A8, [0x0054AA10, 0x0054A9E0, 0x0054A9F0, 0x0059B823, 0x0059B823, 0x0054AA00]),
    "kind8-vtable-5c73c0": (0x005C73C0, [0x00545690, 0x0054A9E0, 0x0054A9F0, 0x0059B823, 0x005456C0, 0x0054AA00]),
    "kind8-vtable-5c73d8": (0x005C73D8, [0x005457B0, 0x0054A9E0, 0x0054A9F0, 0x0059B823, 0x0054AA30, 0x0054AA00]),
    "kind8-vtable-5c73f0": (0x005C73F0, [0x00545E60, 0x0054AA60, 0x0054AA70, 0x0054AAA0, 0x00546120, 0x0054AA80]),
    "kind8-vtable-5c7408": (0x005C7408, [0x00546270, 0x0054AA60, 0x0054AA70, 0x00546540, 0x00546350, 0x0054AA80]),
    "kind8-vtable-5c7420": (0x005C7420, [0x00546630, 0x0054AAC0, 0x0054AAD0, 0x0054AB00, 0x005468A0, 0x0054AAE0]),
    "kind8-vtable-5c7438": (0x005C7438, [0x00546CB0, 0x0054A9E0, 0x0054A9F0, 0x0054AC30, 0x00546CE0, 0x0054AA00]),
    "kind8-vtable-5c7450": (0x005C7450, [0x00547280, 0x0054A9E0, 0x0054A9F0, 0x0054AC40, 0x00547380, 0x0054AC80, 0x0054AC90, 0x005472B0]),
    "kind8-vtable-5c7470": (0x005C7470, [0x00547340, 0x0054A9E0, 0x0054A9F0, 0x0054AC40, 0x00547380, 0x0054AC80, 0x0054AC50, 0x00547370]),
    "kind8-vtable-5c7494": (0x005C7494, [0x00548600, 0x0054AB20, 0x0054AB30, 0x0054AB60, 0x0054AA30, 0x0054AA00, 0x0054AB40]),
    "kind8-vtable-5c74b0": (0x005C74B0, [0x005487F0, 0x0054AB20, 0x0054AB30, 0x0054AB60, 0x00548860, 0x00548840, 0x0054AB80]),
    "kind8-vtable-5c74cc": (0x005C74CC, [0x00548B90, 0x0054A9E0, 0x0054A9F0, 0x0054AC00, 0x00548BC0, 0x0054AC10]),
    "kind8-vtable-5c74e4": (0x005C74E4, [0x005491E0, 0x0054A9E0, 0x0054A9F0, 0x005492B0, 0x00549380, 0x0054ACC0]),
    "kind8-vtable-5c74fc": (0x005C74FC, [0x005499D0, 0x0054A9E0, 0x0054A9F0, 0x00549730, 0x00549820, 0x0054ACD0]),
    "kind8-vtable-5c7514": (0x005C7514, [0x00549AD0, 0x0054A9E0, 0x0054A9F0, 0x00549BA0, 0x00549C90, 0x0054ACE0]),
    "kind8-vtable-5c752c": (0x005C752C, [0x00549E30, 0x0054AD10, 0x0054AD20, 0x0054A4A0, 0x0054A140, 0x0054ACF0, 0x0054AB80]),
}

TARGET_DISPATCH_TABLE_IDS: tuple[str, ...] = (
    "AI.regional-maintenance-cache-categories",
    "AI.regional-maintenance-allowance-categories",
    "AI.regional-maintenance-success-categories",
    "minimap-terrain-orientations",
    "minimap-camera-outline-call-sites",
    *EXPECTED_KIND8_VTABLES.keys(),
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

    anchors: dict[str, dict[str, Any]] = {}
    for name, va, expected_hex in ANCHOR_SPECS:
        actual_hex = pe.read_bytes(va, len(expected_hex) // 2).hex()
        ok = actual_hex == expected_hex
        anchors[name] = {"va": f"0x{va:08x}", "ok": ok}
        if not ok:
            errors.append(f"Anchor {name} @ 0x{va:08x} mismatch: {actual_hex} != {expected_hex}")

    # 1. Three 0x005416d0 regional maintenance category jump tables
    for label, (tbl_va, expected) in EXPECTED_MAINT_TABLES.items():
        actual = [pe.read_u32(tbl_va + 4 * i) for i in range(5)]
        if actual != expected:
            errors.append(f"0x005416d0 {label} table @ 0x{tbl_va:08x} mismatch: {[hex(x) for x in actual]}")

    # 2. Minimap orientation & camera outline jump tables
    if [pe.read_u32(0x00554810 + 4 * i) for i in range(4)] != EXPECTED_MINIMAP_FOG_TARGETS:
        errors.append("minimap fog table 0x00554810 mismatch")
    if [pe.read_u32(0x00554820 + 4 * i) for i in range(4)] != EXPECTED_MINIMAP_NOFOG_TARGETS:
        errors.append("minimap non-fog table 0x00554820 mismatch")
    if [pe.read_u32(0x00555E08 + 4 * i) for i in range(4)] != EXPECTED_MINIMAP_OUTLINE_TARGETS:
        errors.append("minimap camera outline table 0x00555e08 mismatch")

    # 3. All 16 kind8-vtable-* vtables and contiguous .rdata bounds
    total_kind8_slots = 0
    for tid, (vt_va, expected_slots) in EXPECTED_KIND8_VTABLES.items():
        actual_slots = [pe.read_u32(vt_va + 4 * k) for k in range(len(expected_slots))]
        ok = actual_slots == expected_slots
        anchors[tid.replace("-", "_")] = {"va": f"0x{vt_va:08x}", "slots": len(expected_slots), "ok": ok}
        total_kind8_slots += len(expected_slots)
        if not ok:
            errors.append(
                f"{tid} @ 0x{vt_va:08x} mismatch: "
                f"{[hex(x) for x in actual_slots]} != {[hex(x) for x in expected_slots]}"
            )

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
        "kind8_vtables_verified": len(EXPECTED_KIND8_VTABLES),
        "kind8_total_slots": total_kind8_slots,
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
            f"PE32 maint/kind8/minimap dispatch tables verification: {status} "
            f"(tables={report['verified_tables']}, anchors={anchors_ok}/{anchors_total}, "
            f"kind8_slots={report['kind8_total_slots']})"
        )
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    if args.strict and not report["ok"]:
        return 1
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
