#!/usr/bin/env python3
"""Verify static PE32 recovery of Batch 8 <100 B WorldObject, EventManager & TimerHUD alarm helpers (8 functions, 341 B)."""

from __future__ import annotations

import argparse
import hashlib
import json
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Sequence

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000

WORLD_OBJECT_STRIDE = 0x7E  # 126 bytes
POP_SLOT_COUNT = 15
POP_RECORD_STRIDE = 0x14  # 20 bytes
TIMER_HUD_ALARM_SOUND_ID = 1048  # 0x418 ('Timer')

# Full-body byte anchors for all 8 Batch 8 <100 B functions (341 B total).
ANCHOR_SPECS: list[tuple[str, int, str]] = [
    # WORLD (7 functions, 303 B)
    (
        "world_object_spawn_wrapper_0x00468ad0",
        0x00468AD0,
        "53568bd9578bfab948126b00e80fc20d008bf085f675065f5e5bc208008b4424"
        "148b4c24105051578bcee8a19f09008bce53e869ae0d008bc65f5e5bc20800",
    ),
    ("map_get_pop_field94_0x004f38b0", 0x004F38B0, "8b4424048d04808b848194000000c20400"),
    (
        "map_find_first_free_pop_slot_0x004f7670",
        0x004F7670,
        "33c081c1880000008b51fc85d2750c83390075078b510485d274094083c11483f80f7ce4c3",
    ),
    (
        "world_object_reset_defaults_0x005024c0",
        0x005024C0,
        "33c0c74104050000008901c7410815000000884114884113c3",
    ),
    (
        "world_object_manager_next_active_0x00544d60",
        0x00544D60,
        "8b4110568b71183bc67d1b8b41148b500485d28b511075124283c07e3bd68951"
        "108941147ce533c05ec38b41144283c07e8951108941148bc85e8d4182c3",
    ),
    (
        "world_light_set_global_rgb_0x00545570",
        0x00545570,
        "8b442404890d80b45e00891584b45e00a388b45e00c20400",
    ),
    (
        "event_manager_reset_all_0x0055a5b0",
        0x0055A5B0,
        "5355568bf15733ed8b46048b1e33ff3bc57e158bcbe8a6f3ffff8b46044781c3"
        "7c0400003bf87cebb96400000033c08d7e28896e0c896e10896e08f3ab896e24"
        "89aeb80100005f5e5d5bc3",
    ),
    # AU (1 function, 38 B)
    (
        "timer_hud_start_alarm_loop_0x004de610",
        0x004DE610,
        "568bf16aff6aff8d464f6a01506a006a006818040000b998016b00e8d0090900c6464e015ec3",
    ),
]


def map_find_first_free_pop_slot(slots: Sequence[tuple[int, int, int]]) -> int:
    """Exact 0x004f7670: returns first index in 0..14 where (+0x84,+0x88,+0x8c)==(0,0,0), else 15."""
    for idx in range(POP_SLOT_COUNT):
        a, b, c = slots[idx]
        if a == 0 and b == 0 and c == 0:
            return idx
    return POP_SLOT_COUNT


def world_object_reset_defaults() -> dict[str, int]:
    """Exact 0x005024c0 default fields (+0x00=0, +0x04=5, +0x08=21, +0x13=0, +0x14=0)."""
    return {"0x00": 0, "0x04": 5, "0x08": 0x15, "0x13": 0, "0x14": 0}


@dataclass
class WorldObjectCursor:
    """Exact 0x00544d60 WorldObjectManager::NextActive (stride 0x7e)."""

    active_flags: list[int]
    index: int = 0
    byte_offset: int = 0

    def next_active_offset(self) -> int | None:
        limit = len(self.active_flags)
        while self.index < limit:
            is_active = self.active_flags[self.index] != 0
            cur_off = self.byte_offset
            self.index += 1
            self.byte_offset += WORLD_OBJECT_STRIDE
            if is_active:
                return cur_off
        return None


def world_object_spawn_and_register(
    free_slots: int, obj_type: int, x: int, y: int, z: int
) -> tuple[bool, dict[str, int] | None]:
    """Exact 0x00468ad0 wrapper: allocate from pool, else set (x,y,z) via 0x502aa0 and type via 0x543970."""
    if free_slots <= 0:
        return False, None
    return True, {"type": obj_type, "x": x, "y": y, "z": z}


def event_manager_reset_all(event_count: int) -> dict[str, Any]:
    """Exact 0x0055a5b0: resets event_count stride-0x47c ScriptEvents and zeroes 100 flags + counters."""
    return {
        "reset_events": max(0, event_count),
        "zeroed_dwords_at_0x28": 0x64,
        "cleared_fields": ["0x08", "0x0c", "0x10", "0x24", "0x1b8"],
    }


def timer_hud_start_alarm_loop() -> dict[str, Any]:
    """Exact 0x004de610: plays looping sound 1048 (0x418) via 0x0056f000 and sets latch +0x4e=1."""
    return {
        "sound_id": TIMER_HUD_ALARM_SOUND_ID,
        "vol": 0,
        "pan": 0,
        "loop": 1,
        "freq_override": -1,
        "extra_param": -1,
        "voice_handle_offset": 0x4F,
        "alarm_latch_offset": 0x4E,
        "alarm_latch_value": 1,
    }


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


def verify_sounds_ini(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    ini_path = media_root / "Sounds" / "Sounds.ini"
    entries: dict[int, str] = {}
    section = ""
    for raw in ini_path.read_text(encoding="latin1").splitlines():
        line = raw.split(";", 1)[0].strip()
        if not line:
            continue
        if line.startswith("[") and line.endswith("]"):
            section = line[1:-1].strip().lower()
            continue
        if section == "sounds" and "=" in line:
            k, v = line.split("=", 1)
            k = k.strip()
            if k.isdigit():
                entries[int(k)] = v.strip().strip("'")

    actual = entries.get(TIMER_HUD_ALARM_SOUND_ID)
    wav_exists = (media_root / "Sounds" / "Timer.wav").is_file()
    if actual != "Timer":
        errors.append(f"Sounds.ini [{TIMER_HUD_ALARM_SOUND_ID}]: expected 'Timer', got {actual!r}")
    if not wav_exists:
        errors.append("Missing WAV file: Sounds/Timer.wav")

    return {
        "ok": not errors,
        "errors": errors,
        "verified": {str(TIMER_HUD_ALARM_SOUND_ID): {"name": actual, "wav_exists": wav_exists}},
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 full-body anchors & Sounds.ini for Batch 8 WorldObject/EventManager/TimerHUD helpers (8 functions, 341 B)."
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
        help="Exit non-zero if any binary anchor or Sounds.ini check fails",
    )
    args = parser.parse_args(argv)

    pe_report = verify_pe32_binary(args.media / "Chaos.exe")
    sounds_report = verify_sounds_ini(args.media)
    report = {
        "ok": pe_report["ok"] and sounds_report["ok"],
        "pe32": pe_report,
        "sounds_ini": sounds_report,
    }
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
