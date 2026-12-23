#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch 6 <100 B Multiplayer Lockstep, NetClient Opcodes 0x1a/0x1b & AI Cast-or-MP Dispatcher helpers (9 functions, 339 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Sequence

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)

NET_PACKET_HEADER_BYTES = 0x0C       # 12 B: flags(+0x00), opcode(+0x04), length(+0x08)
NET_PACKET_SESSION_SETUP_LEN = 0x10  # 16 B: opcode 0x00 + 4 B frame/ack dword
NET_PACKET_PAUSE_LEN = 0x0C          # 12 B: opcode 0x1a (26) header-only
NET_PACKET_RESUME_LEN = 0x0C         # 12 B: opcode 0x1b (27) header-only
PACKED_CAST_PAYLOAD_OFFSET = 0x0C    # +0x0c..+0x20 inclusive
PACKED_CAST_PAYLOAD_BYTES = 21       # 0x15 B (1 + 6*2 + 1 + 1 + 1 pad + 4 + 1)
PACKED_CAST_TOTAL_LEN = 0x21         # 33 B: 0x0c header + 21 B payload

# Full-body .text byte anchors for all 9 Batch 6 functions (339 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    # Group A: AI cast-or-MP-enqueue dispatcher + cast-packet packer (2 functions, 159 B)
    (
        "cast_dispatch_or_mp_enqueue_0x0057c6e0",
        0x0057C6E0,
        "a10c1f6e0083ec2483f8017e35518d4c2404c744240400000000c744240804000000c744240c21000000e89178fbff8d442400b998286a0050e8b2b4fbff83c424c3e8e9efffff83c424c3",
    ),
    (
        "packed_cast_cmd_pack_0x00533fa0",
        0x00533FA0,
        "8b4424048a1088510c668b50046689510d668b50086689510f668b500c66895111668b501066895113668b501466895115668b5018668951178a501c8851198a502088511a8b502889511c8a402c884120c20400",
    ),
    # Group B: NetClient opcodes 0x1a/0x1b, packet header ctors & lockstep counters/flags (7 functions, 180 B)
    (
        "world_request_lockstep_pause_0x0046ee20",
        0x0046EE20,
        "83ec0c8b4424108d4c240051b998286a00a33c9e5d00c744240400000000c74424081a000000c744240c0c000000e87d8d0c0083c40cc20400",
    ),
    (
        "world_request_lockstep_resume_0x0046ee60",
        0x0046EE60,
        "83ec0c8d442400b998286a0050c744240400000000c74424081b000000c744240c0c000000e8468d0c0083c40cc3",
    ),
    (
        "world_arm_host_timer_flag_1031c_0x00472960",
        0x00472960,
        "c6811c03010001c3",
    ),
    (
        "net_header_init_resume_0x1b_void_0x00473850",
        0x00473850,
        "c70100000000c741041b000000c741080c000000c3",
    ),
    (
        "net_header_ctor_resume_0x1b_0x00473870",
        0x00473870,
        "8bc1c70000000000c740041b000000c740080c000000c3",
    ),
    (
        "net_header_init_session_setup_0x00_0x005396d0",
        0x005396D0,
        "c70100000000c7410400000000c7410810000000c3",
    ),
    (
        "net_lobby_dec_pending_sync_1c_0x0053a160",
        0x0053A160,
        "ff491cc3",
    ),
]


def _pe_sections(data: bytes) -> list[tuple[str, int, int, int, int]]:
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt = struct.unpack_from("<H", data, pe + 20)[0]
    imgbase = struct.unpack_from("<I", data, pe + 24 + 28)[0]
    secs = []
    for i in range(nsec):
        off = pe + 24 + opt + i * 40
        name = data[off : off + 8].rstrip(b"\x00").decode("ascii", errors="replace")
        vsz, rva, rsz, raw = struct.unpack_from("<IIII", data, off + 8)
        secs.append((name, imgbase + rva, vsz, raw, rsz))
    return secs


def _va_to_raw(secs: list[tuple[str, int, int, int, int]], va: int) -> int:
    for _, vstart, vsz, raw, rsz in secs:
        if vstart <= va < vstart + max(vsz, rsz):
            return raw + (va - vstart)
    raise ValueError(f"VA 0x{va:08x} outside PE sections")


def make_net_header(opcode: int, length: int, flags: int = 0) -> bytes:
    """Encode exact 12-byte (0x0c) PE32 NetClient packet header."""
    return struct.pack("<III", flags & 0xFFFFFFFF, opcode & 0xFFFFFFFF, length & 0xFFFFFFFF)


def make_session_setup_header_0x00() -> bytes:
    """Exact 0x005396d0: {flags=0, opcode=0x00, length=0x10}."""
    return make_net_header(0x00, NET_PACKET_SESSION_SETUP_LEN)


def make_pause_header_0x1a() -> bytes:
    """Exact 0x0046ee20: {flags=0, opcode=0x1a, length=0x0c}."""
    return make_net_header(0x1A, NET_PACKET_PAUSE_LEN)


def make_resume_header_0x1b() -> bytes:
    """Exact 0x0046ee60 / 0x00473850 / 0x00473870: {flags=0, opcode=0x1b, length=0x0c}."""
    return make_net_header(0x1B, NET_PACKET_RESUME_LEN)


def pack_cast_command_payload(desc_words: Sequence[int], buf: bytearray) -> None:
    """Exact 0x00533fa0: pack 12-dword CastDescriptor into +0x0c..+0x20 (21 B payload; +0x1b untouched; word 9 unread)."""
    if len(desc_words) != 12:
        raise ValueError("CastDescriptor must have 12 uint32 words")
    if len(buf) < PACKED_CAST_TOTAL_LEN:
        raise ValueError("PackedCastCommand buffer must be at least 33 (0x21) bytes")
    buf[0x0C] = desc_words[0] & 0xFF
    struct.pack_into("<H", buf, 0x0D, desc_words[1] & 0xFFFF)
    struct.pack_into("<H", buf, 0x0F, desc_words[2] & 0xFFFF)
    struct.pack_into("<H", buf, 0x11, desc_words[3] & 0xFFFF)
    struct.pack_into("<H", buf, 0x13, desc_words[4] & 0xFFFF)
    struct.pack_into("<H", buf, 0x15, desc_words[5] & 0xFFFF)
    struct.pack_into("<H", buf, 0x17, desc_words[6] & 0xFFFF)
    buf[0x19] = desc_words[7] & 0xFF
    buf[0x1A] = desc_words[8] & 0xFF
    # buf[0x1B] intentionally untouched padding byte.
    struct.pack_into("<I", buf, 0x1C, desc_words[10] & 0xFFFFFFFF)
    buf[0x20] = desc_words[11] & 0xFF


def unpack_cast_command_payload(buf: bytes | bytearray, out_words: list[int]) -> None:
    """Exact 0x00534000 inverse: unpack +0x0c..+0x20 into 12-dword CastDescriptor preserving out_words[9]."""
    if len(out_words) != 12:
        raise ValueError("CastDescriptor must have 12 uint32 words")
    if len(buf) < PACKED_CAST_TOTAL_LEN:
        raise ValueError("PackedCastCommand buffer must be at least 33 (0x21) bytes")
    out_words[0] = buf[0x0C]
    out_words[1] = struct.unpack_from("<H", buf, 0x0D)[0]
    out_words[2] = struct.unpack_from("<H", buf, 0x0F)[0]
    out_words[3] = struct.unpack_from("<H", buf, 0x11)[0]
    out_words[4] = struct.unpack_from("<H", buf, 0x13)[0]
    out_words[5] = struct.unpack_from("<H", buf, 0x15)[0]
    out_words[6] = struct.unpack_from("<H", buf, 0x17)[0]
    out_words[7] = 0xFFFFFFFF if buf[0x19] == 0xFF else buf[0x19]
    out_words[8] = 0xFFFFFFFF if buf[0x1A] == 0xFF else buf[0x1A]
    # out_words[9] intentionally untouched.
    out_words[10] = struct.unpack_from("<I", buf, 0x1C)[0]
    out_words[11] = buf[0x20]


def build_packed_cast_command(desc_words: Sequence[int]) -> bytes:
    """Exact 0x0057c6e0 + 0x00533fa0: 12 B header {0, 0x04, 0x21} + 21 B packed payload."""
    buf = bytearray(PACKED_CAST_TOTAL_LEN)
    buf[0:12] = make_net_header(0x04, PACKED_CAST_TOTAL_LEN)
    pack_cast_command_payload(desc_words, buf)
    return bytes(buf)


def should_enqueue_multiplayer_cast(human_player_count: int) -> bool:
    """Exact 0x0057c6e8..0x0057c6eb signed `cmp eax, 1; jle`: enqueue iff > 1."""
    return human_player_count > 1


@dataclass
class LockstepControlModel:
    pause_show_dialog_flag: int = 0       # ds:0x5d9e3c
    host_timer_armed: bool = False        # byte [world+0x1031c]
    pending_lobby_wizard_sync: int = 0    # dword [0x006903b8+0x1c]

    def request_pause(self, show_dialog_flag: int) -> bytes:
        """Exact 0x0046ee20: store show_dialog_flag to ds:0x5d9e3c and enqueue opcode 0x1a len 0x0c."""
        self.pause_show_dialog_flag = show_dialog_flag
        return make_pause_header_0x1a()

    def request_resume(self) -> bytes:
        """Exact 0x0046ee60: enqueue opcode 0x1b len 0x0c."""
        return make_resume_header_0x1b()

    def arm_host_timer(self) -> None:
        """Exact 0x00472960: set byte [world+0x1031c] = 1."""
        self.host_timer_armed = True

    def decrement_pending_lobby_sync(self) -> int:
        """Exact 0x0053a160: dec dword [0x006903b8+0x1c]."""
        self.pending_lobby_wizard_sync -= 1
        return self.pending_lobby_wizard_sync


def verify_binary(media_dir: Path) -> dict[str, Any]:
    exe_path = media_dir / "Chaos.exe"
    data = exe_path.read_bytes()
    sha = hashlib.sha256(data).hexdigest()
    secs = _pe_sections(data)

    anchors: dict[str, dict[str, Any]] = {}
    all_ok = True
    total_bytes = 0
    for name, va, expected_hex in ANCHOR_SPECS:
        raw = _va_to_raw(secs, va)
        expected = bytes.fromhex(expected_hex)
        actual = data[raw : raw + len(expected)]
        ok = actual == expected
        all_ok = all_ok and ok
        total_bytes += len(expected)
        anchors[name] = {"va": f"0x{va:08x}", "size": len(expected), "ok": ok}

    return {
        "ok": (sha == EXPECTED_CHAOS_EXE_SHA256) and all_ok,
        "chaos_exe_sha256": sha,
        "sha256_match": sha == EXPECTED_CHAOS_EXE_SHA256,
        "verified_function_count": len(ANCHOR_SPECS),
        "verified_byte_count": total_bytes,
        "packed_cast_payload_offset": PACKED_CAST_PAYLOAD_OFFSET,
        "packed_cast_payload_bytes": PACKED_CAST_PAYLOAD_BYTES,
        "packed_cast_total_len": PACKED_CAST_TOTAL_LEN,
        "header_lengths": {
            "0x00": NET_PACKET_SESSION_SETUP_LEN,
            "0x04": PACKED_CAST_TOTAL_LEN,
            "0x1a": NET_PACKET_PAUSE_LEN,
            "0x1b": NET_PACKET_RESUME_LEN,
        },
        "anchors": anchors,
    }


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--media", type=Path, default=Path("working/game-nocd"))
    parser.add_argument("--strict", action="store_true")
    args = parser.parse_args(argv)
    report = verify_binary(args.media)
    print(json.dumps(report, indent=2, sort_keys=True))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
