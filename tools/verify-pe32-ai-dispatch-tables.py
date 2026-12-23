#!/usr/bin/env python3
"""Static PE32 verifier for the 14 completed AI and movement dispatch tables (Chaos.exe nocd-40209ca7):
1. AI.regional-startup-boundary-adjustment (0x00540130 inside 0x0053fbc0)
2. AI.regional-danger-effect-kinds (0x0041f948) and AI.regional-danger-effect-translation (0x0041f95c)
3. movement-animation-events (0x00510e5c inside 0x005104b0)
4. AI.owner-task-factories (0x005d8474, 53 live factories + NULL terminator)
5. 9 AI.wizard-kind*-vtable 7-slot vtables (kinds 21, 38, 39, 43, 44, 47, 48, 51, 52)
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
    ("regional_startup_boundary_switch", 0x0053FD47, "83f8030f87bc000000ff248530015400"),
    ("regional_danger_effect_switch", 0x0041F775, "8d46bf83f81b0f87a401000033c98a885cf94100ff248d48f94100"),
    ("movement_anim_event_switch", 0x005107B5, "3bc30f84360100004883f8050f87e4000000ff24855c0e5100"),
    ("movement_anim_event_1_branch", 0x005107CE, "83bde0000000070f86e70000008bcee88e45f5ffe9c4000000"),
    ("movement_anim_event_6_branch", 0x00510862, "8b85a800000083f804742083f80c740583f80f7534"),
    ("movement_anim_event_2_reset", 0x005108C2, "8bcee8a744f5ff8b8d830b0000898d7b0b00008b95870b0000"),
    ("owner_task_factory_table_head", 0x005D8474, "30675f0038865f00c8705f00407f5f00"),
    ("owner_task_factory_table_tail", 0x005D853C, "487a5f00184a5f00686f5f0000000000"),
]

EXPECTED_BOUNDARY_TARGETS = [0x0053FD57, 0x0053FD7A, 0x0053FD9B, 0x0053FDCB]
EXPECTED_DANGER_TARGETS = [0x0041F790, 0x0041F7D2, 0x0041F847, 0x0041F8B9, 0x0041F925]
EXPECTED_DANGER_XLAT = [
    0, 4, 4, 4, 4, 1, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 2, 3,
]
EXPECTED_MOVEMENT_EVENT_TARGETS = [
    0x005107CE,  # raw event 1
    0x005108C2,  # raw event 2
    0x005108AB,  # raw event 3 (no-op)
    0x005108AB,  # raw event 4 (no-op)
    0x005107E7,  # raw event 5 (footstep sound)
    0x00510862,  # raw event 6 (species 4/12/15 sound)
]

# All 53 live factory table slots at 0x005d8474[0..52] as (slot_index, task_kind, global_va), plus [53] == 0.
EXPECTED_OWNER_TASK_FACTORIES: list[tuple[int, int, int]] = [
    (0, 5, 0x005F6730),
    (1, 6, 0x005F8638),
    (2, 8, 0x005F70C8),
    (3, 9, 0x005F7F40),
    (4, 11, 0x005F6BD8),
    (5, 12, 0x005F9930),
    (6, 13, 0x005F5CD8),
    (7, 14, 0x005F4860),
    (8, 15, 0x005F5620),
    (9, 16, 0x005F9B10),
    (10, 17, 0x005F5E80),
    (11, 18, 0x005F7DB0),
    (12, 19, 0x005FA818),
    (13, 20, 0x005F8D70),
    (14, 21, 0x005FA380),
    (15, 52, 0x005F4C10),
    (16, 22, 0x005F8BA8),
    (17, 23, 0x005F78A0),
    (18, 24, 0x005F7C10),
    (19, 25, 0x005F8A08),
    (20, 26, 0x005F92A0),
    (21, 27, 0x005F6580),
    (22, 28, 0x005F9D28),
    (23, 29, 0x005F4EE0),
    (24, 30, 0x005F80E8),
    (25, 31, 0x005FA1A8),
    (26, 32, 0x005F5290),
    (27, 33, 0x005F5458),
    (28, 34, 0x005F6DA8),
    (29, 35, 0x005FA9D8),
    (30, 36, 0x005FA000),
    (31, 37, 0x005F4380),
    (32, 38, 0x005F90F8),
    (33, 39, 0x005F62B0),
    (34, 40, 0x005F8470),
    (35, 41, 0x005F50D0),
    (36, 42, 0x005F8F38),
    (37, 43, 0x005F4D78),
    (38, 44, 0x005F6418),
    (39, 45, 0x005F7700),
    (40, 46, 0x005FAD50),
    (41, 53, 0x005F9478),
    (42, 54, 0x005F6A38),
    (43, 47, 0x005F58A0),
    (44, 48, 0x005F72D8),
    (45, 51, 0x005F68D0),
    (46, 57, 0x005F7548),
    (47, 49, 0x005FABA8),
    (48, 50, 0x005F95E0),
    (49, 55, 0x005F5A08),
    (50, 56, 0x005F7A48),
    (51, 58, 0x005F4A18),
    (52, 59, 0x005F6F68),
]

EXPECTED_WIZARD_VTABLES: dict[int, tuple[int, list[int]]] = {
    21: (0x005C5480, [0x00446150, 0x0041BBF0, 0x00446210, 0x004465F0, 0x00446600, 0x004466F0, 0x00419910]),
    38: (0x005C5528, [0x0044A3E0, 0x0041C880, 0x0044A500, 0x0044ACA0, 0x0044ACC0, 0x0044AE70, 0x00419910]),
    39: (0x005C55EC, [0x0044F3A0, 0x0041E050, 0x0044F460, 0x0044F8D0, 0x0044F8E0, 0x0044F9D0, 0x00419910]),
    43: (0x005C5624, [0x004501F0, 0x0041E530, 0x004502B0, 0x00450720, 0x00450730, 0x00450780, 0x00419910]),
    44: (0x005C5560, [0x0044BCA0, 0x0041CC70, 0x0044BD40, 0x0044C460, 0x0044C470, 0x0044C560, 0x00419910]),
    47: (0x005C5608, [0x0044FAF0, 0x0041E2C0, 0x0044FBB0, 0x00450040, 0x00450050, 0x004500C0, 0x00419910]),
    48: (0x005C5640, [0x004508B0, 0x0041E7A0, 0x00450970, 0x00450E80, 0x00450E90, 0x00450EE0, 0x00419910]),
    51: (0x005C57C8, [0x0045B5D0, 0x00420AC0, 0x0045B690, 0x0045BB00, 0x0045BB10, 0x0045BB60, 0x00419910]),
    52: (0x005C5800, [0x0045CA80, 0x00421230, 0x0045CB40, 0x0045D1B0, 0x0045D1C0, 0x0045D2B0, 0x00419910]),
}

TARGET_DISPATCH_TABLE_IDS: tuple[str, ...] = (
    "AI.regional-startup-boundary-adjustment",
    "AI.regional-danger-effect-kinds",
    "AI.regional-danger-effect-translation",
    "movement-animation-events",
    "AI.owner-task-factories",
    "AI.wizard-kind21-vtable",
    "AI.wizard-kind38-vtable",
    "AI.wizard-kind39-vtable",
    "AI.wizard-kind43-vtable",
    "AI.wizard-kind44-vtable",
    "AI.wizard-kind47-vtable",
    "AI.wizard-kind48-vtable",
    "AI.wizard-kind51-vtable",
    "AI.wizard-kind52-vtable",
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

    def read_u8(self, va: int) -> int:
        return self.read_bytes(va, 1)[0]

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

    # 1. AI.regional-startup-boundary-adjustment (0x00540130[0..3])
    boundary_targets = [pe.read_u32(0x00540130 + 4 * i) for i in range(4)]
    if boundary_targets != EXPECTED_BOUNDARY_TARGETS:
        errors.append(f"0x00540130 targets mismatch: {[hex(x) for x in boundary_targets]}")

    # 2. AI.regional-danger-effect-kinds (0x0041f948) & translation (0x0041f95c)
    danger_targets = [pe.read_u32(0x0041F948 + 4 * i) for i in range(5)]
    if danger_targets != EXPECTED_DANGER_TARGETS:
        errors.append(f"0x0041f948 targets mismatch: {[hex(x) for x in danger_targets]}")
    danger_xlat = [pe.read_u8(0x0041F95C + i) for i in range(28)]
    if danger_xlat != EXPECTED_DANGER_XLAT:
        errors.append(f"0x0041f95c translation mismatch: {danger_xlat}")

    # 3. movement-animation-events (0x00510e5c[0..5])
    mv_targets = [pe.read_u32(0x00510E5C + 4 * i) for i in range(6)]
    if mv_targets != EXPECTED_MOVEMENT_EVENT_TARGETS:
        errors.append(f"0x00510e5c targets mismatch: {[hex(x) for x in mv_targets]}")

    # 4. AI.owner-task-factories (0x005d8474[0..53])
    for idx, _kind, expected_gva in EXPECTED_OWNER_TASK_FACTORIES:
        actual_gva = pe.read_u32(0x005D8474 + 4 * idx)
        if actual_gva != expected_gva:
            errors.append(f"0x005d8474[{idx}] mismatch: 0x{actual_gva:08x} != 0x{expected_gva:08x}")
    if pe.read_u32(0x005D8474 + 4 * 53) != 0:
        errors.append("0x005d8474[53] NULL terminator mismatch")

    # 5. 9 AI.wizard-kind*-vtable 7-slot tables
    for kind, (vt_va, expected_slots) in EXPECTED_WIZARD_VTABLES.items():
        actual_slots = [pe.read_u32(vt_va + 4 * k) for k in range(7)]
        ok = actual_slots == expected_slots
        anchors[f"wizard_kind{kind}_vtable"] = {"va": f"0x{vt_va:08x}", "ok": ok}
        if not ok:
            errors.append(
                f"Kind {kind} vtable @ 0x{vt_va:08x} mismatch: "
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
        "owner_task_factory_live_count": len(EXPECTED_OWNER_TASK_FACTORIES),
        "wizard_vtables_verified": len(EXPECTED_WIZARD_VTABLES),
        "wizard_vtable_slots_verified": len(EXPECTED_WIZARD_VTABLES) * 7,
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
            f"PE32 AI/movement dispatch tables verification: {status} "
            f"(tables={report['verified_tables']}, anchors={anchors_ok}/{anchors_total}, "
            f"factories={report['owner_task_factory_live_count']}+NULL, "
            f"wizard_vtable_slots={report['wizard_vtable_slots_verified']})"
        )
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    if args.strict and not report["ok"]:
        return 1
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
