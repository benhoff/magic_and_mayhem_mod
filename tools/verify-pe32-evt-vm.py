#!/usr/bin/env python3
"""Verify static PE32 EVT / Script*.CFG VM parser, condition evaluator, and action dispatcher against Chaos.exe."""

from __future__ import annotations

import argparse
import hashlib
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

EVENT_STRUCT_STRIDE = 0x47C  # 1148 bytes
FLAG_ARRAY_SIZE = 60         # 0x3c boolean bytes at 0x006f3808
FLAG_ARRAY_VA = 0x006F3808
REGION_COMPLETE_ARRAY_VA = 0x006F3844  # FLAG_ARRAY_VA + 60

EVENT_TYPE_ENUM: dict[str, int] = {
    "NULL": 0,
    "COMMAND": 1,
    "DIALOGUE": 2,
    "DEPLOYMENT": 3,
    "PORTAL": 4,
    "TRAP": 5,
    "DIPLOMACY": 6,
    # 7 is an unassigned gap in parser, validator, and executor
    "EXPERIENCE": 8,
    "FLAG": 9,
}

DEPENDENT_CHAR_STATUS_ENUM: dict[str, int] = {
    "NULL": 0,
    "ALIVE_IN_BATTLE": 1,
    "DEAD_IN_BATTLE": 2,
    "ALIVE_IN_CAMPAIGN": 3,
    "EXITED_FROM_BATTLE": 4,
    "DEAD_IN_CAMPAIGN": 5,
    "DEPLOYED_IN_BATTLE": 6,
    "NOT_ALIVE_IN_BATTLE": 7,
}

DEPENDENT_ARTEFACT_STATUS_ENUM: dict[str, int] = {
    "NULL": 0,
    "EXISTS": 1,
    "POSSESSED": 2,
    "NOT": 3,
    "AT_LOCATION": 4,
    "USED": 5,
    "PICKED_UP": 6,
}

INTERFACE_COMMAND_ENUM: dict[str, int] = {
    "NULL": 0,
    "SPELL_SELECTED": 1,
    "SPELL_CAST": 2,
    "CREATURE_SELECTED": 3,
    "MOVEMENT_ORDER": 4,
    "FLYING_ORDER": 5,
    "ATTACK_ORDER": 6,
    "DRAG_SELECTION": 7,
    "ROOF_REMOVAL": 8,
    "MAP_ROTATED": 9,
}

# ExecuteEvent (0x00566d80) jump table at 0x00566e24 for EventType 0..9
EXECUTE_EVENT_TABLE_VA = 0x00566E24
EXPECTED_EXECUTE_EVENT_TARGETS: dict[int, int] = {
    0: 0x00566E1B,  # NULL -> CompleteEvent (0x564d60)
    1: 0x00566E21,  # COMMAND (handled before PrePause check at 0x566d8c -> 0x56b590)
    2: 0x00566DB4,  # DIALOGUE -> 0x566e60
    3: 0x00566DBD,  # DEPLOYMENT -> 0x5685a0
    4: 0x00566DC6,  # PORTAL -> 0x5695c0
    5: 0x00566DCF,  # TRAP -> 0x569c80
    6: 0x00566DDD,  # DIPLOMACY -> 0x56a8d0
    7: 0x00566E21,  # Unused gap -> return
    8: 0x00566DE6,  # EXPERIENCE -> 0x56b1e0
    9: 0x00566DEF,  # FLAG -> inline clear/set 0x6f3808[0..59] -> CompleteEvent
}

ANCHOR_SPECS: list[tuple[str, int, str]] = [
    (
        "evt_type_null_cmd_parse",
        0x0055AADD,
        "68ccce5e006870386f00e8d42f040083c40885c0740cc7470400000000e9cb04000068c4ce5e006870386f00e8b22f040083c40885c074138bcfc74704010000",
    ),
    (
        "evt_type_diplomacy_exp_flag",
        0x0055AE05,
        "6884ce5e006870386f00e8ac2c040083c40885c00f84ba0000008b54241083cdff33dbbf74c85f008bcd33c0c74204080000",
    ),
    (
        "evt_char_status_enum_parse",
        0x0055B8EE,
        "6814cd5e006870386f00e8c321040083c40885c0740fc787a800000002000000e9ab0000006800cd5e006870386f00e89e21040083c40885c0740fc787a80000",
    ),
    (
        "evt_artefact_status_enum_parse",
        0x0055BEB7,
        "68e8cb5e006870386f00e8fa1b040083c40885c0740b899f10010000e9ab00000068dccb5e006870386f00e8d91b040083c40885c0740fc78710010000020000",
    ),
    (
        "evt_iface_cmd_enum_parse",
        0x0055D0E9,
        "6838c95e006870386f00e8c809040083c40885c0740b899f7c020000e91a010000682cc95e006870386f00e8a709040083c40885c074",
    ),
    (
        "evt_complete_event_repeat_and_finish",
        0x00564D60,
        "8b44240453568b50185733ff3bd70f850e0100003978300f85050100008b500c83faff751e8b48148b501c8978088978248948108b48345f",
    ),
    (
        "evt_check_time_window",
        0x005654EB,
        "8b43388b0d30486c00565785c0896c241074083bc80f824e0b00008b433c85c074083bc80f873f0b0000",
    ),
    (
        "evt_check_complete_deps",
        0x00565515,
        "8b4b408d434085c9746dbe0100000033ff8bc8ba050000008b0185c07434483b45047d1885c07c148d1cc0c1e3052bd88b45008d04988b5c",
    ),
    (
        "evt_check_diff_flag_region_gates",
        0x00565603,
        "8b43708b0d2499680083f8ff74083bc80f8c3b0a00008b437483f8ff74083bc80f8f2b0a00008b437883f8ff740e8a8808386f0084c90f84150a00008b437c83",
    ),
    (
        "evt_check_char_status_switch",
        0x0056575B,
        "8b87a80000004883f8060f8789000000ff2485086d5600837d2401747c5f5e5d33c0",
    ),
    (
        "evt_check_artefact_status_switch",
        0x00565F3F,
        "8b853c0100004883f8050f87c7010000ff2485246d5600a148126b008bbd40010000",
    ),
    (
        "evt_check_iface_cmd_switch",
        0x00566928,
        "8b857c02000085c0745939442450740c5f5e5d33c05b83c42cc21c004883f8067741ff24853c6d56008b",
    ),
    (
        "evt_execute_event_dispatch",
        0x00566D80,
        "8b4424048b500483fa01750950e8fe470000c20800568b701085f65e740ac7400801000000c2080083fa097774ff2495246e5600",
    ),
    (
        "evt_execute_flag_clear_then_set",
        0x00566DEF,
        "8b90d002000085d27c0c83fa3c7d07c68208386f00008b90cc02000085d27c0c83fa3c7d07c68208386f000150e83fdfffffc208",
    ),
    (
        "evt_postload_init_5606f0",
        0x005606F0,
        "83ec308b018b51088944240833c0563bd057894c24248944241c894424188944",
    ),
    (
        "evt_changed_loc_cap100_560a38",
        0x00560A38,
        "e813dceaff8b4c242c8b542424894424208d749128837c2424647d2e",
    ),
    (
        "evt_keychar_alliance_lock_560d8b",
        0x00560D8B,
        "83c704b9803a640057e8675bf0ff85c074108b0d204564006a01518bc8e8a348f0ff",
    ),
    (
        "evt_script_ctrl_564a40",
        0x00564A40,
        "5153558b29568b7424145783feff0f84da0000003b355cef6d0073128bc68b15",
    ),
    (
        "evt_find_location_center_56ba90",
        0x0056BA90,
        "51538b1d56bb6c0055565733c033ff85db0f8e040100008b2d52bb6c00896c24",
    ),
    (
        "evt_find_location_center_z0_56bb9d",
        0x0056BB9D,
        "8b4c24248b45088901b8010000005f5e",
    ),
    (
        "evt_on_interface_command_56c060",
        0x0056C060,
        "5355568b5c2418578bf933d28b4f088b3785c90f8ef0000000833e00745c837e08017556837e040275508b8670040000",
    ),
    (
        "evt_on_interface_command_tbl_56c188",
        0x0056C188,
        "a7c05600a7c05600bac05600bac05600ebc05600cbc05600bac05600",
    ),
    (
        "evt_on_actor_death_56c290",
        0x0056C290,
        "81ec00010000538b9c24080100005533ed83bba80000001b751f558bcbe82e33fbff8bcbe877aaf9ff5db8010000005b",
    ),
    (
        "evt_on_actor_death_keychar_56c343",
        0x0056C343,
        "83f80275538b463c85c0744c66a174c85f00b93f000000668944241033c08d7c",
    ),
    (
        "evt_check_cornelius_exit_56c7a0",
        0x0056C7A0,
        "81ec0801000066a174c85f0053558bd9576689442414b93f00000033c08d7c24168b2bf3ab66ab8b4308ba0100000085",
    ),
    (
        "evt_check_cornelius_exit_defeat_56c91a",
        0x0056C91A,
        "8b4424105e85c075268d442414b967b96d0050c60527bc6d0001e8d781f0ff8b",
    ),
    (
        "evt_is_point_in_named_region_56b690",
        0x0056B690,
        "518b0d56bb6c00535533c033ed5685c9570f8ed30000008b3d52bb6c008b5c2420897c241085ed7c043be97c0233ff8b",
    ),
    (
        "evt_is_point_in_named_region_wrap_56b6f3",
        0x0056B6F3,
        "8b0f8b570c8b44241c3bcabe010000007f0c3bc17d0233f63bc27e0ceb083bc17d063bc27e0233f6",
    ),
    (
        "evt_army_has_spell_count_56bea0",
        0x0056BEA0,
        "8b44240c53555650b9803a640033dbe84caaefff8be885ed0f84c30000008b0d58ef6d00891d60ef6d00890d64ef6d00",
    ),
    (
        "evt_army_has_spell_count_slots_56bf19",
        0x0056BF19,
        "8b867801000085c0742a33ff578bcee863d8f9ff8b481485c974138b4c24148b103bd175098b442418433bd87d064783",
    ),
    (
        "evt_tutorial_restriction_gate_56c1b0",
        0x0056C1B0,
        "8b118b4908555633c033f685c90f8e9d000000833a007416837a08017510837a0402750a8baa7004000085ed75104681",
    ),
    (
        "evt_tutorial_restriction_tbl_56c268",
        0x0056C268,
        "0ec256000ec256002bc256002bc2560060c2560048c256002bc25600",
    ),
    (
        "evt_process_trigger_type10_568100",
        0x00568100,
        "5355568bf1578b462485c0747733ed8b46088b3e33db85c00f8ecb000000833f00742f6a006a0a578bcee851d0ffff85",
    ),
    (
        "evt_process_trigger_type10_exec_568184",
        0x00568184,
        "8b46088b3e33ed33db85c07e58833f0074286a006a0a578bcee8decfffff85c074186aff6aff6a006aff6a006a0a578b",
    ),
    (
        "map_remove_animated_tile_4f2eb0",
        0x004F2EB0,
        "56578bf98b87e80700008b303bf074508b4c240c394e08740b8b363bf075f55f5ec208008b4424106681610af7ff50e8",
    ),
    (
        "trap_call_remove_animated_tile_create_56a377",
        0x0056A377,
        "f6460a08740d6a0056b990546c00e8268bf8ff",
    ),
    (
        "trap_call_remove_animated_tile_destroy_56a534",
        0x0056A534,
        "f6460a08740d6a0056b990546c00e86989f8ff",
    ),
    # Slice 1B: 13 core EVT Script VM switch jump-table anchors
    (
        "evt_load_event_type_switch_55d458",
        0x0055D458,
        "8b47044883f8080f872e320000ff2485c8065600",
    ),
    (
        "evt_trap_target_creature_type_55fc73",
        0x0055FC73,
        "6800cb5e006870386f00e83ede030083c40885c0740cc7853003000006000000",
    ),
    (
        "evt_validate_event_type_switch_560f5d",
        0x00560F5D,
        "8b430483f809f3a40f87ee280000ff248574485600",
    ),
    (
        "evt_validate_cmd_dest_switch_5611b9",
        0x005611B9,
        "48be040000003bc60f876b020000ff24859c485600",
    ),
    (
        "evt_validate_trap_target_switch_5626bf",
        0x005626BF,
        "8b83300300004883f8060f8754030000ff2485b0485600",
    ),
    (
        "evt_dispatch_trigger_switch_564e90",
        0x00564E90,
        "518b4424085348555683f808578bf10f87a802000033c98a8868515600ff248d58515600",
    ),
    (
        "evt_check_trigger_precond_switch_5651a2",
        0x005651A2,
        "8b44241c4883f8090f8736010000ff2485b8545600",
    ),
    (
        "evt_check_speaker_status_switch_566c1c",
        0x00566C1C,
        "8b4c24408b810c0300004883f8060f87a5feffffff2485586d5600",
    ),
    (
        "evt_check_char_not_alive_bug_5657ea",
        0x005657EA,
        "837d24010f8560080000",
    ),
    (
        "evt_trap_target_switch_569cca",
        0x00569CCA,
        "8b8330030000895424144883f8060f8750010000ff248598a85600",
    ),
    (
        "evt_trap_creation_orient_switch_56a421",
        0x0056A421,
        "8b411083f8037731ff2485b4a85600",
    ),
]


def evt_time_window_allows(
    game_tick: int,
    time_elapsed: int = 0,
    time_limit: int = 0,
) -> bool:
    """Exact 0x005654eb..0x00565515 unsigned tick window check."""
    if time_elapsed != 0 and game_tick < time_elapsed:
        return False
    if time_limit != 0 and game_tick > time_limit:
        return False
    return True


def evt_dependency_group_allows(
    dep_event_states: list[int],
    *,
    require_completed: bool,
    require_all: bool,
) -> bool:
    """Exact 0x00565515..0x00565603 Complete/InComplete AND/OR evaluator (state==2 is COMPLETED)."""
    if not dep_event_states:
        return True
    matches = [(s == 2) if require_completed else (s != 2) for s in dep_event_states]
    return all(matches) if require_all else any(matches)


def evt_difficulty_flag_region_allows(
    difficulty: int,
    flags: list[int],
    completed_regions: list[int],
    *,
    min_difficulty: int = -1,
    max_difficulty: int = -1,
    flag_set: int = -1,
    flag_clear: int = -1,
    region_complete: int = -1,
    region_incomplete: int = -1,
) -> bool:
    """Exact 0x00565603..0x00565687 difficulty, flag, and cross-region completion gates."""
    if min_difficulty != -1 and difficulty < min_difficulty:
        return False
    if max_difficulty != -1 and difficulty > max_difficulty:
        return False
    if flag_set != -1 and not flags[flag_set]:
        return False
    if flag_clear != -1 and flags[flag_clear]:
        return False
    if region_complete != -1 and not completed_regions[region_complete]:
        return False
    if region_incomplete != -1 and completed_regions[region_incomplete]:
        return False
    return True


def evt_execute_flag_action(
    flags: list[int],
    *,
    clear_flag: int = -1,
    set_flag: int = -1,
) -> list[int]:
    """Exact 0x00566def..0x00566e1b FLAG action: ClearFlag first, then SetFlag, bounded to [0, 60)."""
    out = list(flags)
    if 0 <= clear_flag < min(FLAG_ARRAY_SIZE, len(out)):
        out[clear_flag] = 0
    if 0 <= set_flag < min(FLAG_ARRAY_SIZE, len(out)):
        out[set_flag] = 1
    return out


def evt_should_enter_pre_pause(event_type: int, pre_pause: int) -> bool:
    """Exact 0x00566d80..0x00566da5: COMMAND (1) bypasses PrePause; all others wait if pre_pause != 0."""
    if event_type == EVENT_TYPE_ENUM["COMMAND"]:
        return False
    return pre_pause != 0


def evt_complete_event_transition(
    remaining_actions: int,
    *,
    post_pause: int = 0,
    sound_delay: int = 0,
) -> tuple[int, int]:
    """Exact 0x00564d60..0x00564e89 CompleteEvent state/count transition -> (new_state, new_remaining)."""
    if post_pause != 0 or sound_delay != 0:
        return (1, remaining_actions)  # POST_PAUSE / SOUND_DELAY wait (0x00564e82: movl $1, 8(%eax))
    if remaining_actions == -1:
        return (0, -1)  # Infinite repeat: reset to IDLE/READY and reload timers
    if remaining_actions == 0:
        return (2, 0)  # COMPLETED
    next_remaining = remaining_actions - 1
    if next_remaining > 0:
        return (0, next_remaining)  # Reload timers and re-arm
    return (2, 0)  # COMPLETED


def evt_find_location_center(
    x0: int,
    y0: int,
    z0: int,
    x1: int,
    y1: int,
    z1: int,
    map_w: int = 0,
    map_h: int = 0,
) -> tuple[int, int, int]:
    """Exact 0x0056ba90..0x0056bbb0 ScriptManager::FindLocationCenter (toroidal XY + floor z0)."""
    del z1  # 0x0056bba1 always returns [ebp+0x8] = z0
    if x0 <= x1 or map_w <= 0:
        cx = int((x0 + x1) / 2)
    else:
        cx = int((x0 + x1 + map_w) / 2)
        while cx >= map_w:
            cx -= map_w
    if y0 <= y1 or map_h <= 0:
        cy = int((y0 + y1) / 2)
    else:
        cy = int((y0 + y1 + map_h) / 2)
        while cy >= map_h:
            cy -= map_h
    return (cx, cy, z0)


def evt_interface_command_arg_matches(
    cmd: int,
    *,
    expected_spell: int = -1,
    expected_creature: int = -1,
    arg1_spell: int = -1,
    arg2_creature: int = -1,
) -> bool:
    """Exact 0x0056c060 (0x0056c188) & 0x00566928 (0x00566d3c) per-command argument gate."""
    if cmd <= 0:
        return False
    if cmd in (1, 2):
        return expected_spell == -1 or arg1_spell == expected_spell
    if cmd in (3, 4, 6, 7):
        return expected_creature == -1 or arg2_creature == expected_creature
    if cmd in (5, 8, 9):
        return True
    return False


def evt_on_actor_death_outcome(
    species_id: int,
    current_status: int,
    *,
    key_character: bool,
) -> dict[str, Any]:
    """Exact 0x0056c290..0x0056c3a7 ScriptManager::OnActorDeath."""
    if species_id == 0x1B:
        return {
            "suppress_normal_death": True,
            "fire_death_events": False,
            "next_status": current_status,
            "trigger_mission_defeat": False,
        }
    if current_status == 4:
        return {
            "suppress_normal_death": True,
            "fire_death_events": True,
            "next_status": 4,
            "trigger_mission_defeat": False,
        }
    return {
        "suppress_normal_death": False,
        "fire_death_events": True,
        "next_status": 2,
        "trigger_mission_defeat": bool(key_character),
    }


def evt_is_cornelius_exit_gate(
    *,
    valid: bool,
    state: int,
    event_type: int,
    dependent_character: str,
    dependent_status: int,
    speaking_character: str,
    player_name: str = "Cornelius",
) -> bool:
    """Exact 0x0056c7a0..0x0056c884 ScriptManager::CheckCorneliusExit event filter."""
    return (
        valid
        and state == 0
        and event_type == EVENT_TYPE_ENUM["DIALOGUE"]
        and dependent_status == 4
        and dependent_character.strip().lower() == player_name.strip().lower()
        and speaking_character.strip().lower() == player_name.strip().lower()
    )


def evt_is_point_in_named_region(
    regions: list[tuple[str, tuple[int, int, int], tuple[int, int, int]]],
    region_name: str,
    point: tuple[int, int, int],
) -> bool:
    """Exact 0x0056b690..0x0056b781 EventManager::IsPointInNamedRegion."""
    px, py, pz = point
    for name, (x0, y0, z0), (x1, y1, z1) in regions:
        if name != region_name:
            continue
        in_x = (x0 <= px <= x1) if x0 <= x1 else (px >= x0 or px <= x1)
        in_y = (y0 <= py <= y1) if y0 <= y1 else (py >= y0 or py <= y1)
        in_z = z0 <= pz <= z1
        if in_x and in_y and in_z:
            return True
    return False


def evt_army_has_spell_count(
    creatures: list[dict[str, Any]],
    target_army_index: int,
    target_id: int,
    min_count: int,
) -> bool:
    """Exact 0x0056bea0..0x0056bf88 EventManager::ArmyHasSpellCount (42 slots, count > 0 && count >= min)."""
    if target_army_index < 0:
        return False
    count = 0
    for c in creatures:
        if not c.get("active") or c.get("health", 0) == 0:
            continue
        if c.get("army_index") != target_army_index or c.get("slot_count", 0) == 0:
            continue
        for slot in c.get("slots", [])[:42]:
            if slot[1] != 0 and slot[0] == target_id:
                count += 1
                if count >= min_count:
                    break
        if count != 0 and count >= min_count:
            break
    return count != 0 and count >= min_count


def evt_is_interface_command_restricted(
    events: list[dict[str, Any]],
    cmd: int,
    arg1_spell: int = -1,
    arg2_creature: int = -1,
) -> bool:
    """Exact 0x0056c1b0..0x0056c283 tutorial restriction gate (jump table 0x0056c268)."""
    gate = None
    for ev in events:
        if (
            ev.get("valid")
            and ev.get("state") == 1
            and ev.get("event_type") == EVENT_TYPE_ENUM["DIALOGUE"]
            and ev.get("tutorial_command", 0) != 0
        ):
            gate = ev
            break
    if gate is None:
        return False
    if gate["tutorial_command"] != cmd:
        return True
    if cmd in (1, 2):
        expected = gate.get("tutorial_spell", -1)
        return not (expected == -1 or arg1_spell == expected)
    if cmd in (3, 4, 6, 7):
        expected = gate.get("tutorial_selected", -1)
        return not (expected == -1 or arg2_creature == expected)
    return True


def evt_process_trigger_type10(
    skip_dialogue_chain: bool,
    events: list[dict[str, Any]],
) -> dict[str, Any]:
    """Exact 0x00568100..0x005681ef EventManager::ProcessTriggerType10."""
    if skip_dialogue_chain:
        skipped: list[int] = []
        steps = 0
        while steps < 256:
            matched = False
            restart = False
            for idx, ev in enumerate(events):
                if not (
                    ev.get("valid")
                    and ev.get("state") == 0
                    and ev.get("event_type") == EVENT_TYPE_ENUM["DIALOGUE"]
                ):
                    continue
                if not ev.get("conditions_satisfied") or ev.get("pre_pause", 0) != 0:
                    continue
                matched = True
                steps += 1
                new_state, new_rem = evt_complete_event_transition(
                    ev.get("remaining_actions", 1),
                    post_pause=ev.get("post_pause", 0),
                    sound_delay=ev.get("sound_delay", 0),
                )
                ev["state"] = new_state
                ev["remaining_actions"] = new_rem
                skipped.append(idx)
                restart = ev.get("post_pause", 0) == 0
                break
            if not matched or not restart:
                break
        return {"keep_open": False, "executed": None, "skipped": skipped}

    for idx, ev in enumerate(events):
        if not (
            ev.get("valid")
            and ev.get("state") == 0
            and ev.get("event_type") == EVENT_TYPE_ENUM["DIALOGUE"]
        ):
            continue
        if not ev.get("conditions_satisfied"):
            continue
        ev["state"] = 1
        return {
            "keep_open": ev.get("pre_pause", 0) == 0,
            "executed": idx,
            "skipped": [],
        }
    return {"keep_open": False, "executed": None, "skipped": []}


def map_remove_animated_tile(
    animated_cells: list[int],
    cell_index: int,
    cell_flags: int,
    cell_terrain_id: int,
    replacement_terrain_id: int = 0,
) -> tuple[bool, int, int, list[int]]:
    """Exact 0x004f2eb0..0x004f2f14 Map::RemoveAnimatedTile(cell, terrainId)."""
    out_list = list(animated_cells)
    if cell_index not in out_list:
        return (False, cell_flags, cell_terrain_id, out_list)
    out_list.remove(cell_index)
    return (True, cell_flags & 0xFFF7, replacement_terrain_id, out_list)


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

    tbl_off = TEXT_RAW_START + (EXECUTE_EVENT_TABLE_VA - TEXT_VA_START)
    exec_table: dict[int, str] = {}
    for slot, expected_va in EXPECTED_EXECUTE_EVENT_TARGETS.items():
        actual_va = struct.unpack_from("<I", data, tbl_off + slot * 4)[0]
        exec_table[slot] = f"0x{actual_va:08x}"
        if actual_va != expected_va:
            errors.append(
                f"ExecuteEvent jump table slot {slot}: got 0x{actual_va:08x}, expected 0x{expected_va:08x}"
            )

    return {
        "ok": not errors,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors,
        "anchor_verified_count": sum(1 for a in anchors.values() if a["ok"]),
        "anchor_expected_count": len(ANCHOR_SPECS),
        "execute_event_table": exec_table,
    }


def verify_installed_scripts(media_root: Path) -> dict[str, Any]:
    errors: list[str] = []
    realms_dir = media_root / "Realms"
    script_files = sorted(
        p for p in realms_dir.rglob("*") if p.is_file() and "script" in p.name.lower() and p.suffix.lower() == ".cfg"
    )
    if len(script_files) < 36:
        errors.append(f"Expected at least 36 campaign Script*.CFG files under {realms_dir}, found {len(script_files)}")

    event_type_counts: dict[str, int] = {}
    unknown_event_types: dict[str, int] = {}
    char_status_counts: dict[str, int] = {}
    artefact_status_counts: dict[str, int] = {}
    iface_cmd_counts: dict[str, int] = {}
    max_flag_seen = -1

    for path in script_files:
        for raw_line in path.read_text(encoding="latin1", errors="ignore").splitlines():
            line = raw_line.split(";", 1)[0].strip()
            if "=" not in line:
                continue
            key, val = [part.strip() for part in line.split("=", 1)]
            if key == "EventType":
                if val in EVENT_TYPE_ENUM:
                    event_type_counts[val] = event_type_counts.get(val, 0) + 1
                else:
                    unknown_event_types[val] = unknown_event_types.get(val, 0) + 1
            elif key == "DependentCharacterStatus":
                char_status_counts[val] = char_status_counts.get(val, 0) + 1
            elif key == "DependentArtefactStatus":
                artefact_status_counts[val] = artefact_status_counts.get(val, 0) + 1
            elif key == "InterfaceCommand":
                iface_cmd_counts[val] = iface_cmd_counts.get(val, 0) + 1
            elif key in ("SetFlag", "ClearFlag", "FlagSet", "FlagClear"):
                try:
                    idx = int(val)
                    if idx > max_flag_seen:
                        max_flag_seen = idx
                    if idx >= FLAG_ARRAY_SIZE:
                        errors.append(f"{path.name}: {key}={idx} exceeds PE32 60-slot flag table")
                except ValueError:
                    pass

    # Every one of the 9 PE32 EventTypes must appear in the installed campaign corpus
    missing_types = sorted(set(EVENT_TYPE_ENUM.keys()) - set(event_type_counts.keys()))
    if missing_types:
        errors.append(f"Expected all 9 PE32 EventTypes in installed scripts; missing {missing_types}")

    return {
        "ok": not errors,
        "errors": errors,
        "script_file_count": len(script_files),
        "event_type_counts": event_type_counts,
        "known_media_event_type_typos": unknown_event_types,
        "char_status_counts": char_status_counts,
        "artefact_status_counts": artefact_status_counts,
        "iface_cmd_counts": iface_cmd_counts,
        "max_flag_index_seen": max_flag_seen,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify static PE32 EVT / Script*.CFG VM against Chaos.exe and installed campaign scripts."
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
    script_report = verify_installed_scripts(args.media)
    report = {
        "ok": pe_report["ok"] and script_report["ok"],
        "pe32": pe_report,
        "scripts": script_report,
    }
    print(json.dumps(report, indent=2))
    if args.strict and not report["ok"]:
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
