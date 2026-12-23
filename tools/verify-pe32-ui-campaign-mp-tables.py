#!/usr/bin/env python3
"""Static PE32 verifier for the 11 closed UI, campaign, preferences, MP, and screen dispatch tables
(Chaos.exe nocd-40209ca7):
1. campaign.gameplay-mini-callback (0x004b23f0, jump table 0x004b24dc[0..4] + >4 guard)
2. campaign.gameplay-mini-confirmation (0x004b24f0, Yes 0 vs nonzero No/Cancel)
3. campaign.quit-defeat-ok (0x004747a0, 21-byte argument-agnostic close callback)
4. campaign.preferences-buttons (0x004a9840, 0 OK / 1 Cancel / default no-op at 0x4a9af3)
5. multiplayer-join-form-actions (0x004af910, 0 OK / 1 Cancel / default no-op at 0x4af992)
6. multiplayer-create-form-actions (0x004b1840, 0 OK / 1 Cancel / default no-op at 0x4b1913)
7. multiplayer-session-actions (0x004b0a00, 0 Join / 1 Cancel / default no-op at 0x4b0a25)
8. preferences.vtable (0x005c648c, 12 slots +0..+44 bounded by 0x5c64bc)
9. minimal-screen-transition-vtable-5c6564 (0x005c6564, 12 slots +0..+44 bounded by 0x5c6594)
10. campaign.region-entry-prefix (0x005c667c, 12 slots +0..+44 bounded by 0x5c66ac)
11. campaign.realm-vtable-prefix (0x005c6a60, 7 slots +0..+24 bounded by 0x5c6a7c)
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
    ("gameplay_mini_callback_switch", 0x004B2412, "a11c99680085c08b442414740383c00283f804771dff2485dc244b00"),
    ("gameplay_mini_case0_load", 0x004B242E, "8b4604a348e56d00c74633e8e46d00c7464301000000"),
    ("gameplay_mini_case1_save", 0x004B2458, "c74633c8e76d00ebdc"),
    ("gameplay_mini_case2_prefs", 0x004B2461, "c7463348496a00ebd3"),
    ("gameplay_mini_confirm_branch", 0x004B2526, "8b44240885c00f858f000000"),
    ("campaign_quit_defeat_ok_body", 0x004747A0, "568bf1e8682d0e00c746430100000033c05ec20400"),
    ("campaign_prefs_buttons_switch", 0x004A9840, "8b4424045683e8008bf10f849a000000480f859c020000"),
    ("campaign_prefs_default_ret", 0x004A9AF3, "33c05ec20400"),
    ("mp_join_actions_switch", 0x004AF910, "8b442404555783e8008bf97416487572"),
    ("mp_join_default_ret", 0x004AF992, "5f33c05dc20400"),
    ("mp_create_actions_switch", 0x004B1840, "8b44240453555683e800578bd9741c480f85bd000000"),
    ("mp_create_default_ret", 0x004B1913, "5f5e5d33c05bc2040090"),
    ("mp_session_actions_body", 0x004B0A00, "8b4424045683e8008bf17415487516e8fc6a0a00c7463720006e0033c05ec20400c646640133c05ec20400"),
    ("prefs_slot8_4a8be0", 0x004A8BE0, "8b01ff6004909090"),
    ("prefs_slot12_4a8bd0", 0x004A8BD0, "8b410885c075058b"),
    ("screen_base_noop_4732d0", 0x004732D0, "c390909090"),
]

EXPECTED_GAMEPLAY_MINI_TARGETS = [
    0x004B242E,  # 0: Load Game (0x6de4e8)
    0x004B2458,  # 1: Save Game (0x6de7c8)
    0x004B2461,  # 2: Preferences (0x6a4948)
    0x004B246A,  # 3: Quit confirmation modal
    0x004B243D,  # 4: Cancel (close mini-menu)
]

EXPECTED_SCREEN_VTABLES: dict[str, tuple[int, list[int], int]] = {
    "preferences.vtable": (
        0x005C648C,
        [
            0x004A8AF0, 0x004A8B60, 0x004A8BE0, 0x004A8BD0,
            0x005595D0, 0x00559390, 0x004A9B00, 0x004A8BF0,
            0x004A8D00, 0x004A8E40, 0x004A9670, 0x00475C40,
        ],
        0x005C64BC,  # next vtable boundary (referenced by 0x4a8e8e)
    ),
    "minimal-screen-transition-vtable-5c6564": (
        0x005C6564,
        [
            0x004B9B90, 0x004B9BA0, 0x004B9BB0, 0x004B9BC0,
            0x005595D0, 0x00559390, 0x004732D0, 0x004B96C0,
            0x0059B823, 0x0059B823, 0x0059B823, 0x00475C40,
        ],
        0x005C6594,  # next vtable boundary (referenced by 0x4ac799)
    ),
    "campaign.region-entry-prefix": (
        0x005C667C,
        [
            0x004B2960, 0x004B2990, 0x004B29D0, 0x004B29B0,
            0x005595D0, 0x004B35C0, 0x004B38C0, 0x004B29E0,
            0x004B2AE0, 0x004B2C10, 0x004B3390, 0x004B3880,
        ],
        0x005C66AC,  # next vtable boundary (referenced by 0x4b2cff)
    ),
    "campaign.realm-vtable-prefix": (
        0x005C6A60,
        [
            0x00552210, 0x005522F0, 0x004C1370, 0x004C1380,
            0x005517A0, 0x00552310, 0x004732D0,
        ],
        0x005C6A7C,  # next vtable boundary (referenced by 0x4c15fc)
    ),
}

TARGET_DISPATCH_TABLE_IDS: tuple[str, ...] = (
    "campaign.gameplay-mini-callback",
    "campaign.gameplay-mini-confirmation",
    "campaign.quit-defeat-ok",
    "campaign.preferences-buttons",
    "multiplayer-join-form-actions",
    "multiplayer-create-form-actions",
    "multiplayer-session-actions",
    "preferences.vtable",
    "minimal-screen-transition-vtable-5c6564",
    "campaign.region-entry-prefix",
    "campaign.realm-vtable-prefix",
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
    text_bytes = raw[text_sec[3] : text_sec[3] + text_sec[4]]

    anchors: dict[str, dict[str, Any]] = {}
    for name, va, expected_hex in ANCHOR_SPECS:
        actual_hex = pe.read_bytes(va, len(expected_hex) // 2).hex()
        ok = actual_hex == expected_hex
        anchors[name] = {"va": f"0x{va:08x}", "ok": ok}
        if not ok:
            errors.append(f"Anchor {name} @ 0x{va:08x} mismatch: {actual_hex} != {expected_hex}")

    # Verify 0x004b24dc 5-entry jump table
    mini_targets = [pe.read_u32(0x004B24DC + 4 * i) for i in range(5)]
    if mini_targets != EXPECTED_GAMEPLAY_MINI_TARGETS:
        errors.append(f"0x004b24dc jump table mismatch: {[hex(x) for x in mini_targets]}")

    # Verify all 4 .rdata screen/menu vtables and their immediate next-vtable .text ref boundaries
    total_vtable_slots = 0
    for tid, (vt_va, expected_slots, next_boundary_va) in EXPECTED_SCREEN_VTABLES.items():
        actual_slots = [pe.read_u32(vt_va + 4 * k) for k in range(len(expected_slots))]
        boundary_referenced = struct.pack("<I", next_boundary_va) in text_bytes
        ok = (
            actual_slots == expected_slots
            and vt_va + 4 * len(expected_slots) == next_boundary_va
            and boundary_referenced
        )
        anchors[tid.replace(".", "_").replace("-", "_")] = {
            "va": f"0x{vt_va:08x}",
            "slots": len(expected_slots),
            "next_boundary": f"0x{next_boundary_va:08x}",
            "ok": ok,
        }
        total_vtable_slots += len(expected_slots)
        if not ok:
            errors.append(
                f"{tid} @ 0x{vt_va:08x} mismatch (boundary_ref={boundary_referenced}): "
                f"{[hex(x) for x in actual_slots]}"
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
        "screen_vtables_verified": len(EXPECTED_SCREEN_VTABLES),
        "screen_vtable_total_slots": total_vtable_slots,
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
            f"PE32 UI/campaign/MP dispatch tables verification: {status} "
            f"(tables={report['verified_tables']}, anchors={anchors_ok}/{anchors_total}, "
            f"vtable_slots={report['screen_vtable_total_slots']})"
        )
        for err in report["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)
    if args.strict and not report["ok"]:
        return 1
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
