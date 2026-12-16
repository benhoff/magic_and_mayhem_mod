#!/usr/bin/env python3
"""Verify static PE32 creature status-effect decay, DOTs, regen, and 16-state AI FSM against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
import importlib.util
import json
import struct
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

EXPECTED_CHAOS_EXE_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
TEXT_VA_START = 0x00401000
TEXT_RAW_START = 0x1000
TEXT_RAW_SIZE = 0x1C305E

# Static .data defaults in Chaos.exe
MANA_GEN_DELAY_VA = 0x005E1904
MANA_PER_PULSE_VA = 0x005E1908
EXPECTED_MANA_GEN_DELAY = 5
EXPECTED_MANA_PER_PULSE = 5

# 16-entry jump table in Creature::GetBehaviorHandler (0x0050a930)
FSM_JUMP_TABLE_VA = 0x0050A9E4
FSM_STATE_COUNT = 16
EXPECTED_FSM_JUMP_TARGETS: tuple[int, ...] = (
    0x0050A945,  # state 1  -> mov $0x0050acb0, eax
    0x0050A94F,  # state 2  -> mov $0x00510010, eax
    0x0050A959,  # state 3  -> mov $0x0050afa0, eax
    0x0050A963,  # state 4  -> mov $0x0050ccd0, eax
    0x0050A96D,  # state 5  -> mov $0x0050d580, eax
    0x0050A977,  # state 6  -> mov $0x0050d840, eax
    0x0050A98B,  # state 7  -> mov $0x0050d860, eax
    0x0050A981,  # state 8  -> mov $0x0050d850, eax
    0x0050A995,  # state 9  -> mov $0x0050d870, eax
    0x0050A99F,  # state 10 -> mov $0x0050d8f0, eax
    0x0050A9A9,  # state 11 -> mov $0x0051c510, eax
    0x0050A9DB,  # state 12 -> xor eax, eax (NULL)
    0x0050A9B3,  # state 13 -> mov $0x0051c230, eax
    0x0050A9BD,  # state 14 -> mov $0x00521750, eax
    0x0050A9C7,  # state 15 -> mov $0x00521770, eax
    0x0050A9D1,  # state 16 -> mov $0x00521780, eax
)
EXPECTED_FSM_HANDLERS: dict[int, int] = {
    1: 0x0050ACB0,
    2: 0x00510010,
    3: 0x0050AFA0,
    4: 0x0050CCD0,
    5: 0x0050D580,
    6: 0x0050D840,
    7: 0x0050D860,
    8: 0x0050D850,
    9: 0x0050D870,
    10: 0x0050D8F0,
    11: 0x0051C510,
    12: 0x00000000,
    13: 0x0051C230,
    14: 0x00521750,
    15: 0x00521770,
    16: 0x00521780,
}

# Static PE32 instruction-byte anchors across UpdateStatusAndTimers, TickDiseaseOrPoison,
# chaos.cfg delay loaders, CanFireRanged, GetBehaviorHandler, and SetBehaviorState.
BINARY_ANCHORS: tuple[tuple[str, int, str], ...] = (
    (
        "invis_warning_and_wraith_guard",
        0x00509EE5,
        "8b868c000000bb0100000083f81475208dbef30b00006a038bcfe89c3c04006a068bcfe8c33b0400ff8e",
    ),
    (
        "invis_wraith_skip_and_expire",
        0x00509F15,
        "3bc37e1483bea80000000d74094889868c000000eb1d3bc375196a068d8ef30b000089ae",
    ),
    (
        "iron_skin_clear_fx5",
        0x00509F48,
        "8b86900000003bc37e0948898690000000eb1b75196a058d8ef30b00",
    ),
    (
        "blood_lust_clear_fx6",
        0x00509F76,
        "8b86940000003bc37e0948898694000000eb1b75196a068d8ef30b00",
    ),
    (
        "pop_mana_pulse_reload",
        0x00509FA4,
        "39aefc0000000f842a010000a130486c008b8e000100003bc10f86170100008b0d04195e0003c8",
    ),
    (
        "pestilence_dispatch_sound_2c9",
        0x0050A0E1,
        "a130486c008b8e180100003bc1766239ae14010000745a8bce",
    ),
    (
        "pestilence_cure_hyperbolic_div",
        0x00507D22,
        "8b96ac000000a185c96b008b4a2c33d203c88d04808d0480c1e002f7f13bf87626",
    ),
    (
        "pestilence_damage_apply",
        0x00507D69,
        "399ef80000007519a1d6ca6b008b961c0100006a0153f7d852508bcee866f9ffff",
    ),
    (
        "pestilence_contagion_footprint",
        0x00507D8A,
        "8b8eac00000083790802750fc74424100c000000b8b04e5e00eb0dc7442410080000",
    ),
    (
        "pestilence_contagion_roll_self_species",
        0x00507E85,
        "8b96ac000000a185c96b008b4a1433d203c88d04808d0480c1e002f7f13bf87231",
    ),
    (
        "pestilence_next_tick_plus_50",
        0x00507EC0,
        "8b1530486c005f83c232899618010000",
    ),
    (
        "illusion_decay_minus5_and_warn30",
        0x0050A198,
        "8b86ff0c00003bc57e3383c0fb33d23bc50f9ec24a23c283f81e8986ff0c0000",
    ),
    (
        "onfire_burn_dot_stride_5c9",
        0x0050A21F,
        "8b86a80000008b8e4c07000053558d14c0518d0c908d0c898b94c82d656a008bcef7da52e8a8d4",
    ),
    (
        "earthbind_restore_flyer",
        0x0050A27F,
        "8b86100100003bc57432483bc589861001000075278b8eac00000039693c750983becd0700000375",
    ),
    (
        "haste_and_sloth_decay",
        0x0050A2BB,
        "8b86780700003bc57411483bc58986780700007506899e2e0900008b867c0700",
    ),
    (
        "fear_expire_global_scan",
        0x0050A2FD,
        "8b86800700003bc5744a4885c08986800700007538a180f16d008b1e8b3d58ef6d0033ed85c076",
    ),
    (
        "levitate_idle_hover_spell80",
        0x0050A351,
        "8b869807000085c074544885c089869807000075098bcee8036b0100eb408a862307000084c075",
    ),
    (
        "petrify_permanent_minus1",
        0x0050A43C,
        "8b86cd0800003bc57e22483bc58986cd08000075176a088d8ef30b0000e87236",
    ),
    (
        "lucifers_farewell_dot_spell79",
        0x0050A468,
        "8b1530486c008b86900700003bd00f86b100000039ae8c0700000f84a50000006a0155",
    ),
    (
        "ornithopter_fuel_burn_sound",
        0x0050A56F,
        "8b86cd07000083f8030f850202000039ae080100000f845f0100008d8ed5070000e82ba9",
    ),
    (
        "venom_pool_dot_poison_delay",
        0x0050A780,
        "8b86d50800003bc574498b1530486c008b8ed90800003bd17639486a018986d5080000",
    ),
    (
        "mr_stat84_regen_interval",
        0x0050A7D3,
        "8b8eac0000008b86840000003b4128732a8b1530486c008b8ee10800003bd1761a4089",
    ),
    (
        "chaos_cfg_poison_delay_clamp",
        0x004E7C14,
        "68c8345e0068b8345e00ffd585c0745d68882a6e00e876490b0083c40485c07e126888",
    ),
    (
        "chaos_cfg_mr_delay_clamp_default30",
        0x004E7C9F,
        "68b0345e0068a4345e00ffd585c0745d68882a6e00e8eb480b0083c40485c07e126888",
    ),
    (
        "can_fire_ranged_dragon_airborne",
        0x0050A8D0,
        "5183b9a800000012750a8b810801000085c075448b81ac0000005633d28b70343bd65e1b",
    ),
    (
        "fsm_get_handler_switch_16",
        0x0050A930,
        "8b4424044883f80f0f879d000000ff2485e4a950",
    ),
    (
        "fsm_set_state_dead_and_lock_guards",
        0x0050AA30,
        "53558b6c240c578bf933db399fe4000000751c83fd05750e39afec050000750f5f5d5bc2040083fd100f",
    ),
    (
        "fsm_set_state_pending_preserve_8_14",
        0x0050AACA,
        "83fd0889afec0500005e740b83fd0e7406899ff0050000558bcfe847feffff8bca8987f405000003cf89",
    ),
)

WRAITH_SPECIES_ID = 13
DRAGON_SPECIES_ID = 18
ORNITHOPTER_KIND = 3


# ---------------------------------------------------------------------------
# Pure-Python reference models of recovered Chaos.exe formulas
# ---------------------------------------------------------------------------

def clamp_poison_delay(raw_value: str | None) -> int:
    """Exact [POISON_POINTS] PoisonDelay loader at 0x004e7c00..0x004e7c8b."""
    if raw_value is None:
        return 5
    parsed = _parse_c_atoi(raw_value)
    if parsed <= 0:
        return 0
    if parsed >= 25:
        return 25
    return parsed


def clamp_mr_recovery_delay(raw_value: str | None) -> int:
    """Exact [MR_RECOVERY] MRDelay loader at 0x004e7c8b..0x004e7d16 (default 30, present clamp [0, 25])."""
    if raw_value is None:
        return 30
    parsed = _parse_c_atoi(raw_value)
    if parsed <= 0:
        return 0
    if parsed >= 25:
        return 25
    return parsed


def _parse_c_atoi(text: str) -> int:
    s = text.split(";", 1)[0].strip()
    if not s:
        return 0
    sign = 1
    idx = 0
    if s[0] in ("+", "-"):
        sign = -1 if s[0] == "-" else 1
        idx = 1
    digits = []
    while idx < len(s) and s[idx].isdigit():
        digits.append(s[idx])
        idx += 1
    if not digits:
        return 0
    return sign * int("".join(digits))


def step_invisibility(timer: int, species_id: int) -> tuple[int, list[str], bool]:
    """Exact +0x8c invisibility timer update at 0x00509ee5..0x00509f48."""
    events: list[str] = []
    dirty = False
    if timer == 20:
        events.extend(["remove_fx:3", "add_fx:6"])
        return timer - 1, events, dirty
    if timer > 1:
        if species_id != WRAITH_SPECIES_ID:
            return timer - 1, events, dirty
        return timer, events, dirty
    if timer == 1:
        events.append("remove_fx:6")
        dirty = True
        return 0, events, dirty
    return timer, events, dirty


def step_illusion_lifespan(lifespan: int, warned: bool) -> tuple[int, bool, bool, bool]:
    """Exact +0xcff illusion lifespan update at 0x0050a198..0x0050a21e.

    Returns (new_lifespan, new_warned, triggered_warning, dispelled).
    """
    if lifespan <= 0:
        return lifespan, warned, False, False
    nxt = max(0, lifespan - 5)
    triggered = False
    if nxt <= 30 and not warned:
        warned = True
        triggered = True
    dispelled = nxt == 0
    return nxt, warned, triggered, dispelled


def step_on_fire_dot(
    burn_ticks: int,
    sub_timer: int,
    heat_counter: int,
    species_burn_damage: int,
    spell58_data1: int = 10,
) -> tuple[int, int, int, int]:
    """Exact +0x744/+0x748/+0xddf burn DOT update at 0x0050a1d5..0x0050a27f.

    Returns (new_burn_ticks, new_sub_timer, new_heat_counter, damage_dealt).
    """
    if burn_ticks == 0:
        if heat_counter < 0:
            heat_counter += 1
        return 0, sub_timer, heat_counter, 0
    burn_ticks -= 1
    heat_counter -= 1
    if sub_timer != 0:
        return burn_ticks, sub_timer - 1, heat_counter, 0
    return burn_ticks, spell58_data1, heat_counter, species_burn_damage


def step_earthbind(
    earthbind_ticks: int,
    can_fly_species: bool,
    special_kind: int = 0,
) -> tuple[int, bool]:
    """Exact +0x110 earthbind update at 0x0050a27f..0x0050a2bb.

    Returns (new_ticks, flight_restored).
    """
    if earthbind_ticks == 0:
        return 0, False
    nxt = earthbind_ticks - 1
    restored = nxt == 0 and (can_fly_species or special_kind == ORNITHOPTER_KIND)
    return nxt, restored


def step_petrify(petrify_ticks: int) -> tuple[int, bool]:
    """Exact +0x8cd Gorgon Stare / Petrify timer at 0x0050a43c..0x0050a468.

    Returns (new_timer, became_permanent_stone).
    """
    if petrify_ticks <= 0:
        return petrify_ticks, False
    nxt = petrify_ticks - 1
    if nxt == 0:
        return -1, True
    return nxt, False


def step_pestilence_tick(
    alive: bool,
    immune_to_damage_flag: bool,
    spell65_strength: int,
    spell65_damage: int,
    self_immune_system: int,
    self_intelligence: int,
    cure_roll: int,
    neighbor_rolls: list[tuple[bool, int]],
    game_tick: int,
) -> dict[str, Any]:
    """Exact Creature::TickDiseaseOrPoison at 0x00507cd0..0x00507ee5."""
    cured = False
    damage = 0
    if alive:
        stay_chance = (spell65_strength * 100) // (spell65_strength + self_immune_system)
        if cure_roll > stay_chance:
            cured = True
        # PE32 quirk: damage still executes on the tick the creature cures!
        if not immune_to_damage_flag:
            damage = spell65_damage

    spread_chance = (spell65_strength * 100) // (spell65_strength + self_intelligence)
    infected_neighbors: list[int] = []
    for idx, (already_infected, roll) in enumerate(neighbor_rolls):
        if not already_infected and roll < spread_chance:
            infected_neighbors.append(idx)

    return {
        "cured": cured,
        "damage": damage,
        "spread_chance": spread_chance,
        "infected_neighbors": infected_neighbors,
        "next_tick": game_tick + 50,
    }


def step_venom_dot(
    poison_points: int,
    next_tick: int,
    game_tick: int,
    poison_delay: int,
) -> tuple[int, int, int]:
    """Exact +0x8d5/+0x8d9 venom pool DOT at 0x0050a780..0x0050a7d3.

    Returns (new_poison_points, new_next_tick, damage_dealt).
    """
    if poison_points == 0 or game_tick <= next_tick:
        return poison_points, next_tick, 0
    return poison_points - 1, game_tick + poison_delay, 1


def step_mr_recovery(
    current_mr: int,
    species_max_mr: int,
    next_tick: int,
    game_tick: int,
    mr_delay: int,
) -> tuple[int, int]:
    """Exact +0x84/+0x8e1 Magic Resist recovery at 0x0050a7d3..0x0050a80e."""
    if current_mr >= species_max_mr or game_tick <= next_tick:
        return current_mr, next_tick
    return current_mr + 1, game_tick + mr_delay


def can_fire_ranged(
    species_id: int,
    airborne: bool,
    species_fire_range: int,
    game_tick: int,
    next_ranged_tick: int,
    block_flag_164: bool,
    action_locked: bool,
) -> bool:
    """Exact Creature::CanFireRanged at 0x0050a8d0..0x0050a92b."""
    if species_id == DRAGON_SPECIES_ID and airborne:
        return False
    if species_fire_range <= 0:
        return False
    if game_tick < next_ranged_tick:
        return False
    if block_flag_164 or action_locked:
        return False
    return True


@dataclass
class BehaviorFSMState:
    alive: bool = True
    current_state: int = 1
    pending_state: int = 0
    action_locked: bool = False
    released_state2_effects: int = 0
    invoked_handlers: list[int] = field(default_factory=list)


def set_behavior_state(fsm: BehaviorFSMState, requested_state: int) -> bool:
    """Exact Creature::SetBehaviorState at 0x0050aa30..0x0050ab02.

    Returns True iff the state transition was executed immediately.
    """
    if not fsm.alive:
        if requested_state == 5:
            if fsm.current_state == 5:
                return False
        elif requested_state != 16:
            return False

    if fsm.action_locked:
        fsm.pending_state = requested_state
        return False

    if fsm.current_state == 2:
        fsm.released_state2_effects += 1

    fsm.current_state = requested_state
    if requested_state not in (8, 14):
        fsm.pending_state = 0

    handler = EXPECTED_FSM_HANDLERS.get(requested_state, 0)
    fsm.invoked_handlers.append(handler)
    return True


# ---------------------------------------------------------------------------
# PE32 binary & installed encrypted CFG verification
# ---------------------------------------------------------------------------

def _parse_pe_sections(data: bytes) -> list[tuple[str, int, int, int, int]]:
    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    image_base = struct.unpack_from("<I", data, pe_off + 24 + 28)[0]
    sec_off = pe_off + 24 + opt_size
    out: list[tuple[str, int, int, int, int]] = []
    for idx in range(num_sec):
        o = sec_off + idx * 40
        name = data[o : o + 8].rstrip(b"\0").decode("ascii", "replace")
        vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", data, o + 8)
        out.append((name, image_base + vaddr, vsize, raddr, rsize))
    return out


def _va_to_raw(sections: list[tuple[str, int, int, int, int]], va: int) -> int | None:
    for _, start, _, raddr, rsize in sections:
        if start <= va < start + rsize:
            return raddr + (va - start)
    return None


def _decode_fsm_handler_from_case(data: bytes, sections: list[tuple[str, int, int, int, int]], case_va: int) -> int | None:
    off = _va_to_raw(sections, case_va)
    if off is None or off + 5 > len(data):
        return None
    op = data[off]
    if op == 0xB8:  # mov imm32, eax
        return struct.unpack_from("<I", data, off + 1)[0]
    if op == 0x33 and data[off + 1] == 0xC0:  # xor eax, eax -> NULL
        return 0
    return None


def verify_pe32_binary(exe_path: Path) -> dict[str, Any]:
    errors: list[str] = []
    if not exe_path.is_file():
        return {
            "ok": False,
            "path": str(exe_path),
            "sha256": None,
            "anchors": {},
            "fsm_handlers": {},
            "data_defaults": {},
            "errors": [f"Chaos.exe not found: {exe_path}"],
        }

    data = exe_path.read_bytes()
    sha256 = hashlib.sha256(data).hexdigest()
    if sha256 != EXPECTED_CHAOS_EXE_SHA256:
        errors.append(
            f"Chaos.exe SHA-256 mismatch: got {sha256}, expected {EXPECTED_CHAOS_EXE_SHA256}"
        )

    sections = _parse_pe_sections(data)
    anchors: dict[str, dict[str, Any]] = {}
    for name, va, expected_hex in BINARY_ANCHORS:
        expected_bytes = bytes.fromhex(expected_hex)
        raw = _va_to_raw(sections, va)
        if raw is None or raw + len(expected_bytes) > len(data):
            anchors[name] = {"va": hex(va), "ok": False, "actual_hex": None}
            errors.append(f"Anchor {name} @ {hex(va)} out of range")
            continue
        actual = data[raw : raw + len(expected_bytes)]
        ok = actual == expected_bytes
        anchors[name] = {
            "va": hex(va),
            "ok": ok,
            "byte_len": len(expected_bytes),
        }
        if not ok:
            errors.append(
                f"Anchor {name} @ {hex(va)} mismatch: got {actual.hex()}, expected {expected_hex}"
            )

    # Verify all 16 jump-table targets and decoded behavior handlers
    jt_raw = _va_to_raw(sections, FSM_JUMP_TABLE_VA)
    fsm_handlers: dict[str, dict[str, Any]] = {}
    if jt_raw is None or jt_raw + FSM_STATE_COUNT * 4 > len(data):
        errors.append(f"FSM jump table @ {hex(FSM_JUMP_TABLE_VA)} out of range")
    else:
        for idx in range(FSM_STATE_COUNT):
            state_id = idx + 1
            case_va = struct.unpack_from("<I", data, jt_raw + idx * 4)[0]
            handler_va = _decode_fsm_handler_from_case(data, sections, case_va)
            exp_case = EXPECTED_FSM_JUMP_TARGETS[idx]
            exp_handler = EXPECTED_FSM_HANDLERS[state_id]
            ok = case_va == exp_case and handler_va == exp_handler
            fsm_handlers[str(state_id)] = {
                "case_va": hex(case_va),
                "handler_va": hex(handler_va) if handler_va is not None else None,
                "ok": ok,
            }
            if not ok:
                errors.append(
                    f"FSM state {state_id} mismatch: got (case={hex(case_va)}, "
                    f"handler={hex(handler_va) if handler_va is not None else None}), "
                    f"expected (case={hex(exp_case)}, handler={hex(exp_handler)})"
                )

    # Verify static .data PoP mana pulse defaults
    data_defaults: dict[str, Any] = {}
    for label, va, exp in (
        ("mana_gen_delay", MANA_GEN_DELAY_VA, EXPECTED_MANA_GEN_DELAY),
        ("mana_per_pulse", MANA_PER_PULSE_VA, EXPECTED_MANA_PER_PULSE),
    ):
        raw = _va_to_raw(sections, va)
        actual_val = struct.unpack_from("<I", data, raw)[0] if raw is not None else None
        ok = actual_val == exp
        data_defaults[label] = {"va": hex(va), "value": actual_val, "expected": exp, "ok": ok}
        if not ok:
            errors.append(f".data default {label} @ {hex(va)} mismatch: got {actual_val}, expected {exp}")

    return {
        "ok": not errors,
        "path": str(exe_path),
        "sha256": sha256,
        "anchors": anchors,
        "fsm_handlers": fsm_handlers,
        "data_defaults": data_defaults,
        "errors": errors,
    }


def _load_decode_cfg():
    decode_path = Path(__file__).resolve().parent / "decode-cfg.py"
    spec = importlib.util.spec_from_file_location("mnm_decode_cfg", decode_path)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def _parse_ini_sections(text: str) -> dict[str, dict[str, str]]:
    sections: dict[str, dict[str, str]] = {}
    current: str | None = None
    for raw_line in text.splitlines():
        line = raw_line.strip()
        if not line or line.startswith(";"):
            continue
        if line.startswith("[") and "]" in line:
            current = line[1 : line.index("]")].strip()
            sections.setdefault(current, {})
            continue
        if current is not None and "=" in line:
            key, val = line.split("=", 1)
            sections[current][key.strip()] = val.strip()
    return sections


def verify_installed_configs(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    dec = _load_decode_cfg()
    verified: dict[str, Any] = {}

    def load_cfg(rel: str) -> dict[str, dict[str, str]] | None:
        path = media_root / rel
        if not path.is_file():
            errors.append(f"Installed config missing: {path}")
            return None
        _, plain = dec.decode(path.read_bytes())
        return _parse_ini_sections(plain.decode("latin1"))

    chaos = load_cfg("CFG/Encrypted/chaos.cfg")
    spells = load_cfg("CFG/Encrypted/spells.cfg")
    creatures = load_cfg("CFG/Encrypted/creature.cfg")

    if chaos is not None:
        raw_poison = chaos.get("POISON_POINTS", {}).get("PoisonDelay")
        eff_poison = clamp_poison_delay(raw_poison)
        ok_poison = raw_poison == "4" and eff_poison == 4
        verified["chaos.POISON_POINTS.PoisonDelay"] = {
            "raw": raw_poison,
            "clamped": eff_poison,
            "ok": ok_poison,
        }
        if not ok_poison:
            errors.append(f"chaos.cfg PoisonDelay mismatch: raw={raw_poison!r}, clamped={eff_poison}")

        raw_mr = chaos.get("MR_RECOVERY", {}).get("MRDelay")
        eff_mr = clamp_mr_recovery_delay(raw_mr)
        ok_mr = raw_mr == "60;" and eff_mr == 25
        verified["chaos.MR_RECOVERY.MRDelay"] = {
            "raw": raw_mr,
            "clamped": eff_mr,
            "ok": ok_mr,
        }
        if not ok_mr:
            errors.append(f"chaos.cfg MRDelay mismatch: raw={raw_mr!r}, clamped={eff_mr} (expected raw='60;', clamped=25)")

    if spells is not None:
        spell_checks = [
            ("SPELL_58", "Data1", "10"),
            ("SPELL_65", "SpellStrength", "15"),
            ("SPELL_65", "Damage", "10"),
            ("SPELL_65", "SpellBoxSound", "713"),
            ("SPELL_79", "Duration", "1"),
            ("SPELL_80", "SpellStrength", "60"),
        ]
        for sec, key, exp in spell_checks:
            got = spells.get(sec, {}).get(key)
            ok = got == exp
            verified[f"spells.{sec}.{key}"] = {"value": got, "expected": exp, "ok": ok}
            if not ok:
                errors.append(f"spells.cfg {sec}.{key} mismatch: got {got!r}, expected {exp!r}")

    if creatures is not None:
        creature_checks = [
            ("CREATURE_0", "BurnDamage", "9"),
            ("CREATURE_0", "MagicResist", "50"),
            ("CREATURE_0", "ImmuneSystem", "2"),
            ("CREATURE_0", "Intelligence", "50"),
            ("CREATURE_13", "BurnDamage", "0"),
            ("CREATURE_13", "CanFly", "FALSE"),
            ("CREATURE_18", "TileSizeXY", "2"),
            ("CREATURE_18", "CanFly", "TRUE"),
            ("CREATURE_18", "FireRange", "8"),
            ("CREATURE_18", "BurnDamage", "13"),
        ]
        for sec, key, exp in creature_checks:
            got = creatures.get(sec, {}).get(key)
            ok = got == exp
            verified[f"creature.{sec}.{key}"] = {"value": got, "expected": exp, "ok": ok}
            if not ok:
                errors.append(f"creature.cfg {sec}.{key} mismatch: got {got!r}, expected {exp!r}")

    return {
        "ok": not errors,
        "errors": errors,
        "verified_fields": verified,
    }


def run_verification(media_root: Path) -> dict[str, Any]:
    binary = verify_pe32_binary(media_root / "Chaos.exe")
    configs = verify_installed_configs(media_root)
    return {
        "ok": binary["ok"] and configs["ok"],
        "media_root": str(media_root),
        "binary": binary,
        "configs": configs,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 creature status-effect decay, DOTs, regen, and 16-state AI FSM."
    )
    parser.add_argument(
        "--media",
        type=Path,
        default=Path("working/game-nocd"),
        help="Path to installed No-CD game directory (default: working/game-nocd)",
    )
    parser.add_argument("--strict", action="store_true", help="Exit non-zero on failure")
    parser.add_argument("--stdout-json", action="store_true", help="Emit JSON report to stdout")
    parser.add_argument("--json", type=Path, help="Optional path to write JSON report")
    args = parser.parse_args(argv)

    report = run_verification(args.media)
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
        fsm_ok = sum(1 for h in report["binary"]["fsm_handlers"].values() if h["ok"])
        cfg_ok = sum(1 for c in report["configs"]["verified_fields"].values() if c["ok"])
        cfg_total = len(report["configs"]["verified_fields"])
        print(
            f"PE32 creature status/DOT/FSM verification: {status} "
            f"(anchors {anchors_ok}/{anchors_total}, fsm_handlers {fsm_ok}/{FSM_STATE_COUNT}, "
            f"cfg_checks {cfg_ok}/{cfg_total})"
        )
        for err in report["binary"]["errors"] + report["configs"]["errors"]:
            print(f"  ERROR: {err}", file=sys.stderr)

    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
