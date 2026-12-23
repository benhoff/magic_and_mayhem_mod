#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch 1 <100 B AI helpers (35 functions, 1,246 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any, Callable, Sequence

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

CREATURE_POOL_STRIDE = 0xE4B
BRAIN_EVAL_SLOT_STRIDE = 29
OWNER_GROUP_CURSOR_SLOTS = 8

# Full-body byte anchors for all 35 Batch 1 AI <100 B helpers (1,246 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    # Group A: OwnerGroup iterators / predicates (6 functions, 452 B)
    (
        "owner_group_add_member_0x00407710",
        0x00407710,
        "568bf18b463585c075538b4424088b483985c975488b462d8d4e25538d54240c"
        "578b7e29526a0150e8032c020033c08d4e498a54064184d275118b56298b192b"
        "d7c1fa02c1e20203da89194083c10483f8087cde8b4424105f5b8970395ec204"
        "00",
    ),
    (
        "owner_group_count_members_0x004078f0",
        0x004078F0,
        "5356578bf133ffe8240000008bd88bce53e8ea00000085c0740d538bce47e8dd"
        "00000085c075f38bc75f5e5bc3",
    ),
    (
        "owner_group_next_visible_0x00407990",
        0x00407990,
        "568b742408578b54b1498b412d3bd074268b0283c20485c08954b14974298b50"
        "3585d2741e8b90890000008b3d4c855d003bd77d0eebcfc6440e41015f33c05e"
        "c2040085c07505c6440e41015f5ec20400",
    ),
    (
        "owner_group_has_any_at_threshold_0x00407bc0",
        0x00407BC0,
        "8b44240453558b2d4c855d0056578bf1a34c855d00e846fdffff8bf88bce57e8"
        "0cfeffff85c0578bce0f95c3e8fffdffff85c0740c578bcee8f3fdffff85c075"
        "f45f892d4c855d005e8ac35d5bc20400",
    ),
    (
        "owner_group_has_unflagged_7c_0x0040abd0",
        0x0040ABD0,
        "56578bf1e847cdffff8bf88bce57e80dceffff85c074138b487c5785c98bce74"
        "0ee8facdffff85c075ed5f32c05ec3e8eccdffff85c0740c578bcee8e0cdffff"
        "85c075f45fb0015ec3",
    ),
    (
        "owner_group_has_flagged_108_0x0040ac20",
        0x0040AC20,
        "56578bf1e8f7ccffff8bf88bce57e8bdcdffff85c074168b88080100005785c9"
        "8bce750ee8a7cdffff85c075ea5f32c05ec3e899cdffff85c0740c578bcee88d"
        "cdffff85c075f45fb0015ec3",
    ),
    # Group B: AI snapshot / eval / task-param ctors & resets (10 functions, 373 B)
    (
        "owner_group_ctor_0x00417300",
        0x00417300,
        "8a5424088bc18b4c2404890833c98850048a54240889480d8948118948158850"
        "2589482989482d89483189483589483989483d89480589481d8d5041b9010101"
        "01890a894a04c20800",
    ),
    (
        "owner_knowledge_entry_ctor_0x00418a10",
        0x00418A10,
        "6aff686bc75b0064a100000000506489250000000051568bf133c08974240489"
        "461c89462089462889462489462c89442410e8e96c17008b4c24088bc65e6489"
        "0d0000000083c410c3",
    ),
    (
        "owner_knowledge_slot_init_0x00418b20",
        0x00418B20,
        "8bc1c7402401000000c74028ffffffffc7402c00000000c3",
    ),
    (
        "owner_knowledge_stats6_zero_0x00418b40",
        0x00418B40,
        "8bc133c989481089480c8948088948048908894814c3",
    ),
    (
        "owner_knowledge_stats3_zero_0x00418d40",
        0x00418D40,
        "8bc133c98908894804894808c3",
    ),
    (
        "stand_search_state_init_0x0042ed30",
        0x0042ED30,
        "8bc133c9c7000500000089480c894810894814894818c3",
    ),
    (
        "observation_snapshot_header_zero_0x0042fce0",
        0x0042FCE0,
        "8bc133c9890889480489480c894808894810c3",
    ),
    (
        "route_request_header_init_0x0042fd00",
        0x0042FD00,
        "8bc133c989480c8948088948048908894814c7401805000000c3",
    ),
    (
        "regional_eval_state_init_0x00430d10",
        0x00430D10,
        "8bc133c9c700ffffff7f894804c740080500000089481489481889481c894820c3",
    ),
    (
        "ai_task_params_init_0x00461550",
        0x00461550,
        "8bd157b93f00000033c08bfaf3ab83c8ffc74230070000008942148942108942"
        "0c894208894204890289422489422089421c89421889422cc74228010000008b"
        "c25fc3",
    ),
    # Group C: Brain/creature/owner/army accessors, forwarder & CreaturePool AI iterators (19 functions, 421 B)
    ("creature_get_def_0c_0x00412ab0", 0x00412AB0, "8b81ac0000008b400cc3"),
    (
        "creature_get_regional_danger_0x00413310",
        0x00413310,
        "8b4424048b91740100003bc2740a8b84812b0e0000c20400e8d3b11000c20400",
    ),
    (
        "ai_task_spell_range_forward_0x004152d0",
        0x004152D0,
        "568bf1518b4e0c8bc45189088b56088bcc52e8b995ffff8b4604518bcc50e89d"
        "8fffffe8080000005ec21c00",
    ),
    ("creature_get_def_198_0x0044ccf0", 0x0044CCF0, "8b81ac0000008b8098010000c3"),
    ("creature_get_def_19c_0x0044cd00", 0x0044CD00, "8b81ac0000008b809c010000c3"),
    ("creature_get_owner_0x0044d110", 0x0044D110, "8b8174010000c3"),
    ("world_set_owner_credit_stat_0x004725a0", 0x004725A0, "8b5424048b442408898491f7020100c20800"),
    (
        "brain_eval_clear_slot_0x00477020",
        0x00477020,
        "8b44240403c88d14c5000000002bd0c644911000c20400",
    ),
    (
        "brain_eval_set_slot_pending_0x00477040",
        0x00477040,
        "8b44240403c88d14c5000000002bd08d4491108b4c2408c60002894819c20800",
    ),
    ("world_clock_get_0c_0x004a5860", 0x004A5860, "8b410cc3"),
    (
        "creature_clear_two_owner_groups_0x0051f5b0",
        0x0051F5B0,
        "56578db178060000bf020000008b0e85c97405e8c885eeff83c6044f75ef5f5ec3",
    ),
    ("creature_pool_reset_ai_iter_0x0052b190", 0x0052B190, "8b81940000008b008981a0000000c3"),
    (
        "creature_pool_next_ai_creature_0x0052b1a0",
        0x0052B1A0,
        "8b91940000008b81a00000003bc274348b40088b51043bc2731969c04b0e0000"
        "8b1103c28b91a00000008b128991a0000000c38b91a000000033c08b128991a0"
        "000000c333c0c3",
    ),
    (
        "creature_pool_has_active_0x0052b210",
        0x0052B210,
        "8b899400000033c039097405b801000000c3",
    ),
    (
        "army_get_visible_alliance_0x0052b880",
        0x0052B880,
        "8b4424048a54081884d2750533c0c2040033d28a5408208bc2c20400",
    ),
    ("army_stats_add_26_0x0053a230", 0x0053A230, "8b4424048b512603d0895126c20400"),
    ("army_stats_sub_26_0x0053a240", 0x0053A240, "8b4424048b51262bd0895126c20400"),
    ("army_stats_add_2a_0x0053a250", 0x0053A250, "8b4424048b512a03d089512ac20400"),
    ("army_stats_add_22_0x0053a260", 0x0053A260, "8b4424048b512203d0895122c20400"),
]


@dataclass
class OwnerGroupMember:
    member_id: int
    group: OwnerGroup | None = None
    filtered_35: int = 0
    visibility_89: int = 0
    flag_7c: int = 0
    flag_108: int = 0


@dataclass
class OwnerGroup:
    """Reference model for 0x00417300, 0x00407710, 0x004078f0, 0x00407990, 0x00407bc0, 0x0040abd0, 0x0040ac20."""

    owner: Any
    tag: int
    members: list[OwnerGroupMember | None] = field(default_factory=list)
    locked_35: int = 0
    cursor_free: list[bool] = field(default_factory=lambda: [True] * OWNER_GROUP_CURSOR_SLOTS)
    cursor_pos: list[int] = field(default_factory=lambda: [0] * OWNER_GROUP_CURSOR_SLOTS)

    def acquire_cursor(self) -> int:
        for i in range(OWNER_GROUP_CURSOR_SLOTS):
            if self.cursor_free[i]:
                self.cursor_free[i] = False
                self.cursor_pos[i] = 0
                return i
        raise RuntimeError("OwnerGroup cursor pool exhausted")

    def add_member(self, member: OwnerGroupMember) -> bool:
        """Exact 0x00407710 OwnerGroup::AddMember."""
        if self.locked_35 != 0 or member.group is not None:
            return False
        self.members.append(member)
        # In PE32, active cursors (cursor_free[i] == False) stay valid across vector reallocation.
        member.group = self
        return True

    def next_visible_member(self, handle: int, threshold: int) -> OwnerGroupMember | None:
        """Exact 0x00407990 OwnerGroup::NextVisibleMember(handle) with [0x005d854c] threshold."""
        while self.cursor_pos[handle] < len(self.members):
            entry = self.members[self.cursor_pos[handle]]
            self.cursor_pos[handle] += 1
            if entry is None:
                self.cursor_free[handle] = True
                return None
            if entry.filtered_35 == 0 or entry.visibility_89 >= threshold:
                return entry
        self.cursor_free[handle] = True
        return None

    def count_members(self, threshold: int = 0) -> int:
        """Exact 0x004078f0 OwnerGroup::CountMembers."""
        h = self.acquire_cursor()
        count = 0
        while self.next_visible_member(h, threshold) is not None:
            count += 1
        return count

    def has_any_at_threshold(self, threshold: int, global_threshold_box: list[int]) -> bool:
        """Exact 0x00407bc0: swaps [0x005d854c], tests first visible entry, drains cursor, restores."""
        saved = global_threshold_box[0]
        global_threshold_box[0] = threshold
        h = self.acquire_cursor()
        first = self.next_visible_member(h, global_threshold_box[0])
        found = first is not None
        if found:
            while self.next_visible_member(h, global_threshold_box[0]) is not None:
                pass
        global_threshold_box[0] = saved
        return found

    def has_unflagged_7c(self, threshold: int = 0) -> bool:
        """Exact 0x0040abd0: returns True iff any visible member has +0x7c == 0 (draining cursor)."""
        h = self.acquire_cursor()
        while True:
            entry = self.next_visible_member(h, threshold)
            if entry is None:
                return False
            if entry.flag_7c == 0:
                while self.next_visible_member(h, threshold) is not None:
                    pass
                return True

    def has_flagged_108(self, threshold: int = 0) -> bool:
        """Exact 0x0040ac20: returns True iff any visible member has +0x108 != 0 (draining cursor)."""
        h = self.acquire_cursor()
        while True:
            entry = self.next_visible_member(h, threshold)
            if entry is None:
                return False
            if entry.flag_108 != 0:
                while self.next_visible_member(h, threshold) is not None:
                    pass
                return True


def init_owner_group(owner: Any, tag: int) -> OwnerGroup:
    """Exact 0x00417300 OwnerGroup::OwnerGroup(owner, tag)."""
    return OwnerGroup(owner=owner, tag=tag & 0xFF)


def init_owner_knowledge_entry() -> dict[str, int]:
    """Exact 0x00418a10 zero-initialized fields (+0x1c..+0x2c) before 0x0058f730 subobject ctor."""
    return {f"0x{off:02x}": 0 for off in (0x1C, 0x20, 0x24, 0x28, 0x2C)}


def init_owner_knowledge_slot() -> dict[str, int]:
    """Exact 0x00418b20 defaults (+0x24=1, +0x28=-1, +0x2c=0)."""
    return {"0x24": 1, "0x28": -1, "0x2c": 0}


def init_zero_dwords(count: int) -> list[int]:
    """Exact 0x00418b40 (6 dwords), 0x00418d40 (3 dwords), 0x0042fce0 (5 dwords)."""
    return [0] * count


def init_stand_search_state() -> dict[str, int]:
    """Exact 0x0042ed30 defaults (+0x00=5, +0x0c..+0x18=0)."""
    return {"0x00": 5, "0x0c": 0, "0x10": 0, "0x14": 0, "0x18": 0}


def init_route_request_header() -> dict[str, int]:
    """Exact 0x0042fd00 defaults (+0x00..+0x0c=0, +0x14=0, +0x18=5)."""
    return {"0x00": 0, "0x04": 0, "0x08": 0, "0x0c": 0, "0x14": 0, "0x18": 5}


def init_regional_eval_state() -> dict[str, int]:
    """Exact 0x00430d10 defaults (+0x00=0x7fffffff, +0x04=0, +0x08=5, +0x14..+0x20=0)."""
    return {
        "0x00": 0x7FFFFFFF,
        "0x04": 0,
        "0x08": 5,
        "0x14": 0,
        "0x18": 0,
        "0x1c": 0,
        "0x20": 0,
    }


def init_ai_task_params() -> list[int]:
    """Exact 0x00461550: 0x3f dwords zero-filled, [0..9] & [11] = -1, [10] = 1, [12] = 7."""
    words = [0] * 0x3F
    for idx in (0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 11):
        words[idx] = -1
    words[10] = 1  # +0x28
    words[12] = 7  # +0x30
    return words


def creature_get_regional_danger_for_owner(
    creature_owner: int,
    query_owner: int,
    per_owner_danger: Sequence[int],
    self_danger_fn: Callable[[], int],
) -> int:
    """Exact 0x00413310: calls 0x0051e500 when query_owner == creature_owner, else [this + 4*owner + 0xe2b]."""
    if query_owner == creature_owner:
        return self_danger_fn()
    return per_owner_danger[query_owner]


def brain_eval_slot_offset(slot_index: int) -> int:
    """Exact 0x00477020 / 0x00477040 address formula: 0x10 + 29 * slot_index."""
    return 0x10 + BRAIN_EVAL_SLOT_STRIDE * slot_index


def brain_eval_clear_slot(buf: bytearray, slot_index: int) -> None:
    """Exact 0x00477020: sets byte [this + 0x10 + 29*idx] = 0."""
    buf[brain_eval_slot_offset(slot_index)] = 0


def brain_eval_set_slot_pending(buf: bytearray, slot_index: int, value: int) -> None:
    """Exact 0x00477040: sets byte [slot] = 2 and dword [slot + 0x19] = value."""
    off = brain_eval_slot_offset(slot_index)
    buf[off] = 2
    struct.pack_into("<i", buf, off + 0x19, value)


def creature_pool_iterate_ai(
    active_indices: Sequence[int],
    capacity: int,
) -> list[int | None]:
    """Exact 0x0052b190 / 0x0052b1a0 / 0x0052b210: yields byte offset idx*0xe4b or None when idx >= capacity."""
    out: list[int | None] = []
    for idx in active_indices:
        if 0 <= idx < capacity:
            out.append(idx * CREATURE_POOL_STRIDE)
        else:
            out.append(None)
    return out


def army_get_visible_alliance_flag(
    owner_idx: int,
    visible_flags_18: Sequence[int],
    alliance_flags_20: Sequence[int],
) -> int:
    """Exact 0x0052b880: returns 0 if visible[owner] == 0 else alliance[owner] & 0xff."""
    if (visible_flags_18[owner_idx] & 0xFF) == 0:
        return 0
    return alliance_flags_20[owner_idx] & 0xFF


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    errors: list[str] = []

    if sha256 != EXPECTED_CHAOS_EXE_SHA256:
        errors.append(
            f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
        )

    anchors: dict[str, dict[str, Any]] = {}
    total_bytes = 0
    for name, va, expected_hex in ANCHOR_SPECS:
        expected = bytes.fromhex(expected_hex)
        total_bytes += len(expected)
        raw_off = TEXT_RAW_START + (va - TEXT_VA_START)
        actual = data[raw_off : raw_off + len(expected)]
        ok = actual == expected
        anchors[name] = {"va": f"0x{va:08x}", "length": len(expected), "ok": ok}
        if not ok:
            errors.append(
                f"anchor {name} at 0x{va:08x} mismatch: got {actual.hex()}, expected {expected_hex}"
            )

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "total_anchor_bytes": total_bytes,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 full-body anchors for Batch 1 AI <100 B helpers (35 functions, 1,246 B)."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to prepared Magic & Mayhem media directory",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit non-zero if any binary anchor check fails",
    )
    args = parser.parse_args(argv)

    pe_report = verify_pe32_binary(args.media / "Chaos.exe")
    report = {"ok": pe_report["ok"], "pe32": pe_report}
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
