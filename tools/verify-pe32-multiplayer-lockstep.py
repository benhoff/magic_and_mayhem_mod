#!/usr/bin/env python3
"""Verify static PE32 DirectPlay multiplayer lobby and 20 Hz lockstep protocol against Chaos.exe and chaos.cfg."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import struct
import sys
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

TRANSPORT_SP_TABLE_VA = 0x00535CA0
HOST_RECV_INDEX_VA = 0x005376C8
HOST_RECV_TABLE_VA = 0x005376AC
CLIENT_RECV_INDEX_VA = 0x00538FB4
CLIENT_RECV_TABLE_VA = 0x00538F8C
BATTLE_EVENT_INDEX_VA = 0x0053962C
BATTLE_EVENT_TABLE_VA = 0x005395EC

MAX_MESSAGE_DELAY_FRAMES = 10
DEFAULT_LAN_DELAY_FRAMES = 3
DEFAULT_NET_DELAY_FRAMES = 6
DEFAULT_SERIAL_DELAY_FRAMES = 6
DEFAULT_RESEND_DELAY_MS = 500
FRAME_BUFFER_BYTES = 0x400  # 1024 bytes

EXPECTED_TRANSPORT_SP_TARGETS: list[int] = [
    0x00535A62,  # 1: TCP/IP
    0x00535AC4,  # 2: IPX
    0x00535B6A,  # 3: Serial
    0x00535AC4,  # 4: Modem
]

EXPECTED_HOST_RECV_BY_HANDLER: dict[int, list[int]] = {
    0x005371F9: [1],
    0x00537509: [0],
    0x0053751D: [19],
    0x00537542: [20],
    0x00537568: [22],
    0x00537595: [21],
    0x00537662: list(range(2, 19)),
}

EXPECTED_CLIENT_RECV_BY_HANDLER: dict[int, list[int]] = {
    0x00538865: [2],
    0x00538884: [1],
    0x00538AD4: [0],
    0x00538B77: [16],
    0x00538B9A: [17],
    0x00538BC4: [18],
    0x00538C0D: [23],
    0x00538C32: [24],
    0x00538F41: [3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 19, 20, 21, 22],
}

EXPECTED_BATTLE_EVENT_BY_HANDLER: dict[int, list[int]] = {
    0x00539103: [3],
    0x0053919A: [4],
    0x005391C8: [5],
    0x00539231: [6],
    0x0053927F: [7],
    0x005392F3: list(range(15, 25)),
    0x00539315: [8],
    0x0053934D: [9],
    0x00539389: [10],
    0x005393DA: [11],
    0x00539463: [12],
    0x005394B2: [14],
    0x0053953A: [13],
    0x005395B8: [25],
    0x005395CB: [26],
    0x005395DA: [27],
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "dplay_transport_sp_switch",
        0x00535A4F,
        "8b86300100004883f80377e9ff2485a05c53008b1550895c00a1",
    ),
    (
        "host_recv_opcode_switch",
        0x005371E0,
        "0083f8160f877804000033d28a90c8765300ff2495ac7653008b",
    ),
    (
        "client_lockstep_process_frame",
        0x005383C0,
        "8b44240481ec1c0100005355568bf133ed578946388b0d1c9968003bcd0f85c500000039463c0f8f9f000000",
    ),
    (
        "client_playback_desync_check",
        0x00538434,
        "8b4c24248b8424300100003bc87d17b99caf5e00e83362f6ff8b151466650052ff1508525c00",
    ),
    (
        "client_recv_opcode_switch",
        0x00538848,
        "a17c9d6e0083f8180f87eb06000033c98a88b48f5300ff248d8c8f530039",
    ),
    (
        "battle_event_exec_switch",
        0x005390E8,
        "83c0fd83f8180f87ff01000033c98a882c965300ff248dec955300e8",
    ),
    (
        "prng_validation_desync_abort",
        0x00539140,
        "83c00485c00f84a80100008b560c8b480c3bd10f849a010000b998946800e84d50f6ff683cb05e00b958ef6d00e84e37ffff68302004006874ab5e00680cb05e006a00ff150c525c00a11466650050ff1508525c00e9",
    ),
    (
        "battle_event_opcodes_25_27",
        0x005395B8,
        "8b460cb978bb6c0050e8fa90f3ffe928fdffffb978bb6c00e8bb58f3ffe919fdffffb978bb6c00e8dc58f3ffe90a",
    ),
]


def clamp_message_delay_frames(raw_frames: int) -> int:
    """Exact 0x004e7220..0x004e7354 clamp of messageDelayFrames_* to [0, 10]."""
    if raw_frames <= 0:
        return 0
    return MAX_MESSAGE_DELAY_FRAMES if raw_frames >= MAX_MESSAGE_DELAY_FRAMES else raw_frames


def lockstep_delay_ms(delay_frames: int, tick_hz: int = 20) -> int:
    """Convert clamped lockstep frame delay into milliseconds at 20 Hz."""
    return (clamp_message_delay_frames(delay_frames) * 1000) // tick_hz


def prng_validation_matches(local_prng_word: int, remote_prng_word: int) -> bool:
    """Exact 0x0053914b..0x00539153 opcode-3 PRNG sync validation check."""
    return (local_prng_word & 0xFFFFFFFF) == (remote_prng_word & 0xFFFFFFFF)


def playback_frame_state(recorded_frame: int, current_frame: int) -> str:
    """Exact 0x00538434..0x00538469 battle-log playback frame sync state."""
    if recorded_frame < current_frame:
        return "out_of_synch"
    if recorded_frame == current_frame:
        return "execute_now"
    return "wait_future"


def classify_wire_opcode(opcode: int) -> str:
    """Classify unified 0..27 multiplayer wire opcode by receiving layer."""
    if opcode == 0:
        return "session_setup"
    if opcode == 1:
        return "lockstep_frame_bundle"
    if opcode == 2:
        return "session_start_client"
    if opcode == 3:
        return "battle_event_prng_validation"
    if 4 <= opcode <= 14:
        return "battle_event_order"
    if 16 <= opcode <= 18:
        return "client_lobby_chat_resend"
    if 19 <= opcode <= 22:
        return "host_resend_lobby_control"
    if 23 <= opcode <= 24:
        return "client_session_control"
    if 25 <= opcode <= 27:
        return "battle_event_world_control"
    return "unused_or_reserved"


def _load_decode_cfg():
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg", decode_path)
    if spec is None or spec.loader is None:
        raise RuntimeError(f"Unable to load {decode_path}")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def _decode_byte_switch(data: bytes, idx_va: int, count: int, base_op: int, tbl_va: int) -> dict[int, list[int]]:
    by_va: dict[int, list[int]] = {}
    idx_off = TEXT_RAW_START + (idx_va - TEXT_VA_START)
    tbl_off = TEXT_RAW_START + (tbl_va - TEXT_VA_START)
    for i in range(count):
        slot = data[idx_off + i]
        hva = struct.unpack_from("<I", data, tbl_off + slot * 4)[0]
        by_va.setdefault(hva, []).append(base_op + i)
    return by_va


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    errors: list[str] = []

    if sha256 != EXPECTED_CHAOS_EXE_SHA256:
        errors.append(
            f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
        )

    anchors: dict[str, dict[str, Any]] = {}
    for name, va, expected_hex in ANCHOR_SPECS:
        expected = bytes.fromhex(expected_hex)
        raw_off = TEXT_RAW_START + (va - TEXT_VA_START)
        actual = data[raw_off : raw_off + len(expected)]
        ok = actual == expected
        anchors[name] = {"va": f"0x{va:08x}", "length": len(expected), "ok": ok}
        if not ok:
            errors.append(
                f"anchor {name} at 0x{va:08x} mismatch: got {actual.hex()}, expected {expected_hex}"
            )

    sp_off = TEXT_RAW_START + (TRANSPORT_SP_TABLE_VA - TEXT_VA_START)
    sp_targets = list(struct.unpack_from("<4I", data, sp_off))
    if sp_targets != EXPECTED_TRANSPORT_SP_TARGETS:
        errors.append(
            f"Transport SP table mismatch: got {[hex(x) for x in sp_targets]}, expected {[hex(x) for x in EXPECTED_TRANSPORT_SP_TARGETS]}"
        )

    host_map = _decode_byte_switch(data, HOST_RECV_INDEX_VA, 23, 0, HOST_RECV_TABLE_VA)
    if host_map != EXPECTED_HOST_RECV_BY_HANDLER:
        errors.append("Host receive opcode switch table mismatch")

    client_map = _decode_byte_switch(data, CLIENT_RECV_INDEX_VA, 25, 0, CLIENT_RECV_TABLE_VA)
    if client_map != EXPECTED_CLIENT_RECV_BY_HANDLER:
        errors.append("Client receive opcode switch table mismatch")

    battle_map = _decode_byte_switch(data, BATTLE_EVENT_INDEX_VA, 25, 3, BATTLE_EVENT_TABLE_VA)
    if battle_map != EXPECTED_BATTLE_EVENT_BY_HANDLER:
        errors.append("Battle event lockstep opcode switch table mismatch")

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "transport_sp_count": len(sp_targets),
        "host_recv_handlers": len(host_map),
        "client_recv_handlers": len(client_map),
        "battle_event_handlers": len(battle_map),
    }


def verify_network_config(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    dec = _load_decode_cfg()
    _, plain = dec.decode((media_root / "CFG/Encrypted/chaos.cfg").read_bytes())
    sec = ""
    net_cfg: dict[str, str] = {}
    log_cfg: dict[str, str] = {}
    for raw_line in plain.decode("latin1").splitlines():
        line = raw_line.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            sec = line[1:-1].strip()
            continue
        if "=" in line:
            k, v = [p.strip() for p in line.split("=", 1)]
            if sec == "NETWORK":
                net_cfg[k] = v
            elif sec == "BATTLE_LOG":
                log_cfg[k] = v

    expected_net = {
        "NetRandomLog": "FALSE",
        "NetEffectsLog": "FALSE",
        "NetworkLogging": "FALSE",
        "messageDelayFrames_LAN": "3",
        "messageDelayFrames_NET": "6",
        "messageDelayFrames_SERIAL": "6",
        "messageResendDelay": "500",
        "validationMessages": "TRUE",
        "NumRandomSpells": "10",
    }
    for k, exp in expected_net.items():
        if net_cfg.get(k) != exp:
            errors.append(f"[NETWORK] {k}: got {net_cfg.get(k)!r}, expected {exp!r}")

    expected_log = {
        "logBufferSize": "0",
        "logFileName": '"save/event.log"',
    }
    for k, exp in expected_log.items():
        if log_cfg.get(k) != exp:
            errors.append(f"[BATTLE_LOG] {k}: got {log_cfg.get(k)!r}, expected {exp!r}")

    return {
        "ok": not errors,
        "errors": errors,
        "network": net_cfg,
        "battle_log": log_cfg,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 DirectPlay multiplayer and lockstep protocol against Chaos.exe."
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
        help="Exit non-zero if any check fails",
    )
    args = parser.parse_args(argv)

    pe_report = verify_pe32_binary(args.media / "Chaos.exe")
    cfg_report = verify_network_config(args.media)
    report = {
        "ok": pe_report["ok"] and cfg_report["ok"],
        "pe32": pe_report,
        "configs": cfg_report,
    }
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
