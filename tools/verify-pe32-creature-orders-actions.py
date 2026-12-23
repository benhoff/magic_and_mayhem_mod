#!/usr/bin/env python3
"""Static PE32 verifier for Creature Orders, Action Switches & Autonomous Substates (Chaos.exe nocd-40209ca7):
1. 0x0050db60 Creature::SetAction (25-case jump table 0x0050e36c, cases 1..25 + default)
2. 0x0050e7a0 Creature::TickMeleeAction (19-case event==4 species sound switch 0x0050eb24/0x0050eb40)
3. 0x0050f090 Creature::TickIdleAction (19-case event==3 action cue switch 0x0050f32c/0x0050f344 + event==6 sound 0x203)
4. 0x005170e0 Creature::TickAlternateMeleeAction (19-case event==4 species sound switch 0x00517428/0x00517440)
5. 0x0051c510 Creature::TickAutonomousSubstate (9-case jump table 0x0051c5d4, creature-autonomous-substates)
6. 0x00520b30 Creature::DispatchAIOrder (orders 2/3/4 branch chain, guards, dedup, MP opcode 7)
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
    ("set_action_50db60_entry_guard", 0x0050DB60, "55568bf133ed39ae18060000740b837c240c020f85ed070000"),
    ("set_action_50db60_switch_bounds", 0x0050DBCB, "4883f8180f8777070000ff24856ce35000"),
    ("set_action_50db60_tail_callback", 0x0050E34C, "8b5424148bce52e8f8f6ffff8986000600005f8996040600005b5e5dc2"),
    ("melee_tick_50e7a0_event4_switch", 0x0050E933, "8b86a800000083c0fd83f8120f87d801000033c98a8840eb5000ff248d24eb5000"),
    ("idle_tick_50f090_event3_switch", 0x0050F26C, "8b86fc0500004883f8120f87a900000033c98a8844f35000ff248d2cf35000"),
    ("idle_tick_50f090_event6_sound", 0x0050F300, "83ff0675208b46108b4e0c8b560833ff5757575051526803020000"),
    ("alt_melee_tick_5170e0_event4_switch", 0x00517263, "8b86a800000083c0fd83f8120f87ab01000033c98a8840745100ff248d28745100"),
    ("autonomous_substate_51c510_switch", 0x0051C510, "568bf18b86840600004883f8080f87af000000ff2485d4c55100"),
    ("autonomous_substate_51c510_case7_inline", 0x0051C560, "8b46088b8ec30b00003bc175238b4e0c8b86c70b00003bc875168b56108b86cb0b00003bd075098bcee8a2e5feff5ec3"),
    ("dispatch_ai_order_520b30_branch_chain", 0x00520B30, "8b44240483ec1483e802535556578bd90f84e000000048743b480f850a010000"),
    ("dispatch_ai_order_520b30_order3_guards", 0x00520B84, "8b6c24388b85e400000085c00f84c400000083bbf0050000080f84b7000000"),
    ("dispatch_ai_order_520b30_order3_mp_opcode7", 0x00520BCD, "833d0c1f6e00017e3e8a138a45008d4c2410c74424100000000051b998286a00c744241807000000c744241c0e0000008854242088442421e8c66f0100"),
]

EXPECTED_SET_ACTION_TARGETS: list[int] = [
    0x0050DBDC,  # 1: idle
    0x0050DCD1,  # 2: motion
    0x0050DE44,  # 3: corpse
    0x0050E34C,  # 4: default no-op
    0x0050E34C,  # 5: default no-op
    0x0050DF62,  # 6: interaction gesture
    0x0050E34C,  # 7: default no-op
    0x0050DD28,  # 8: alternate ranged
    0x0050DD28,  # 9: primary ranged
    0x0050DDA7,  # 10: primary melee
    0x0050E34C,  # 11: default no-op
    0x0050E34C,  # 12: default no-op
    0x0050DE71,  # 13: object action
    0x0050DEE8,  # 14: stun / hit-react
    0x0050DFD9,  # 15: ready / cooldown
    0x0050E053,  # 16: idle variant 0x108
    0x0050E0CD,  # 17: idle variant 0x100
    0x0050E147,  # 18: interaction hit (attackAnimation nullptr)
    0x0050E1A7,  # 19: remove/death cue 0xe8
    0x0050E222,  # 20: alternate melee
    0x0050E2BF,  # 21: finishing flight 0x38 + repairOverlay
    0x0050E2E9,  # 22: looping 0xe8
    0x0050E319,  # 23: ascending flight 0x120 + repairOverlay
    0x0050E30E,  # 24: descending flight (0x510480 || 0x120) + repairOverlay
    0x0050E330,  # 25: idle variant 0x100 + repairOverlay
]

EXPECTED_MELEE_EVENT4_TARGETS: list[int] = [
    0x0050E954,  # slot 0: species 3 -> sound 0x1a3
    0x0050E9E5,  # slot 1: species 5 -> sound 0x117
    0x0050EA0A,  # slot 2: species 8 -> sound 0x01
    0x0050E979,  # slot 3: species 14 -> sound 0x7d
    0x0050E9C0,  # slot 4: species 19 -> sound 0xfc
    0x0050E99B,  # slot 5: species 21 -> sound 0xc6
    0x0050EB1D,  # slot 6: no-op
]
EXPECTED_MELEE_EVENT4_XLAT: list[int] = [
    0, 6, 1, 6, 6, 2, 6, 6, 6, 6, 6, 3, 6, 6, 6, 6, 4, 6, 5,
]

EXPECTED_IDLE_EVENT3_TARGETS: list[int] = [
    0x0050F28B,  # slot 0: action 1 -> 0x5705e0
    0x0050F29D,  # slot 1: action 6 -> 0x570a90
    0x0050F2AC,  # slot 2: action 16 -> sound 0x36
    0x0050F2CD,  # slot 3: action 17 -> sound 0xc0
    0x0050F2F1,  # slot 4: action 19 -> 0x570bd0
    0x0050F325,  # slot 5: no-op
]
EXPECTED_IDLE_EVENT3_XLAT: list[int] = [
    0, 5, 5, 5, 5, 1, 5, 5, 5, 5, 5, 5, 5, 5, 5, 2, 3, 5, 4,
]

EXPECTED_ALT_MELEE_EVENT4_TARGETS: list[int] = [
    0x00517284,  # slot 0: species 3 -> sound 0x1a3
    0x00517315,  # slot 1: species 5 -> sound 0x117
    0x005172A9,  # slot 2: species 14 -> sound 0x7d
    0x005172F0,  # slot 3: species 19 -> sound 0xfc
    0x005172CB,  # slot 4: species 21 -> sound 0xc6
    0x00517420,  # slot 5: no-op (omits species 8)
]
EXPECTED_ALT_MELEE_EVENT4_XLAT: list[int] = [
    0, 5, 1, 5, 5, 5, 5, 5, 5, 5, 5, 2, 5, 5, 5, 5, 3, 5, 4,
]

EXPECTED_AUTONOMOUS_SUBSTATE_TARGETS: list[int] = [
    0x0051C52A,  # 1 -> 0x51c600
    0x0051C533,  # 2 -> 0x51c800
    0x0051C53C,  # 3 -> 0x51ccc0
    0x0051C545,  # 4 -> 0x51ce50
    0x0051C54E,  # 5 -> 0x51cf90
    0x0051C557,  # 6 -> 0x51d200
    0x0051C560,  # 7 -> inline return-home
    0x0051C5C2,  # 8 -> 0x51def0
    0x0051C5CB,  # 9 -> 0x51dfc0
]

TARGET_DISPATCH_TABLE_IDS: tuple[str, ...] = (
    "creature-autonomous-substates",
    "AI.creature-set-action-switch",
    "AI.creature-melee-event4-sound",
    "AI.creature-idle-event3-cue",
    "AI.creature-alt-melee-event4-sound",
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

    checks = [
        ("set_action_0x50e36c", [pe.read_u32(0x0050E36C + 4 * i) for i in range(25)], EXPECTED_SET_ACTION_TARGETS),
        ("melee_event4_0x50eb24", [pe.read_u32(0x0050EB24 + 4 * i) for i in range(7)], EXPECTED_MELEE_EVENT4_TARGETS),
        ("melee_event4_0x50eb40", [pe.read_u8(0x0050EB40 + i) for i in range(19)], EXPECTED_MELEE_EVENT4_XLAT),
        ("idle_event3_0x50f32c", [pe.read_u32(0x0050F32C + 4 * i) for i in range(6)], EXPECTED_IDLE_EVENT3_TARGETS),
        ("idle_event3_0x50f344", [pe.read_u8(0x0050F344 + i) for i in range(19)], EXPECTED_IDLE_EVENT3_XLAT),
        ("alt_melee_event4_0x517428", [pe.read_u32(0x00517428 + 4 * i) for i in range(6)], EXPECTED_ALT_MELEE_EVENT4_TARGETS),
        ("alt_melee_event4_0x517440", [pe.read_u8(0x00517440 + i) for i in range(19)], EXPECTED_ALT_MELEE_EVENT4_XLAT),
        ("autonomous_substates_0x51c5d4", [pe.read_u32(0x0051C5D4 + 4 * i) for i in range(9)], EXPECTED_AUTONOMOUS_SUBSTATE_TARGETS),
    ]
    for label, actual, expected in checks:
        if actual != expected:
            errors.append(f"Table {label} mismatch: {actual} != {expected}")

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
        "verified_switch_arms": (
            len(EXPECTED_SET_ACTION_TARGETS)
            + len(EXPECTED_MELEE_EVENT4_XLAT)
            + len(EXPECTED_IDLE_EVENT3_XLAT)
            + len(EXPECTED_ALT_MELEE_EVENT4_XLAT)
            + len(EXPECTED_AUTONOMOUS_SUBSTATE_TARGETS)
        ),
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
            f"PE32 creature orders/actions verification: {status} "
            f"(tables={report['verified_tables']}, switch_arms={report['verified_switch_arms']}, "
            f"anchors={anchors_ok}/{anchors_total})"
        )
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    if args.strict and not report["ok"]:
        return 1
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
