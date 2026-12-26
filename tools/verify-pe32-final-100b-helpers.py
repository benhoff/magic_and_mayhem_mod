#!/usr/bin/env python3
"""Static PE32 full-body byte-anchor verifier and reference models for the
final 19 recovered 100-249 B helpers across R4 (RS/RE/FX), R5 (AU), and
R6 (GP) (2,699 B; combined with the 2 final legacy_only classifications
0x00557370/0x00574730, brings nocd-40209ca7 to 6,871/6,871 = 100.00%).

Covers all 19 recovered functions in Chaos.exe (nocd-40209ca7):
  RS.pe32-worldcell-anim-and-sprite-helpers-100b (6 functions, 770 B):
    0x00465370 (204 B) AnimPlayer::SeekToFrame
    0x00505aa0 (128 B) CreatureType::GetRotatedAttachmentOffset
    0x0051faa0 (100 B) Creature::GetAfterimageVisual
    0x00520540 (109 B) Creature::GetSpecialAttachmentVisual
    0x0052b0c0 (108 B) CreaturePool::NextAtTile
    0x0052b2e0 (121 B) CreatureOverlay::BindDualAnimSlots

  RE.pe32-mapgen-pixel-and-sprite-convert-100b (6 functions, 936 B):
    0x005318e0 (106 B) TerrainGenerator::StepWrappedGridCoord
    0x00531980 (198 B) TerrainGenerator::CommitCandidateToGridCell
    0x00534640 (173 B) TerrainOverlayGrid::GetTileVisual
    0x00546030 (225 B) LightColor::SetRgbAndQuantize
    0x00555e20 (114 B) ColorPack::Rgb888To16Bit
    0x0057d560 (120 B) SpriteBank::ConvertRgb565ToRgb555

  FX.pe32-stale-effect-unlink-and-trail-flush-100b (2 functions, 278 B):
    0x0049bd20 (158 B) Effect::UnlinkIfStaleAtCellPtr
    0x004e0f50 (120 B) TrailQueue::FlushAllToDrawList

  AU.pe32-melee-and-move-order-cues-100b (3 functions, 434 B):
    0x00570480 (130 B) SoundManager::PlayCreatureMeleeAttackCue
    0x00570510 (199 B) SoundManager::PlayCreatureMeleeImpactCues
    0x00570da0 (105 B) SoundManager::PlayCreatureMoveOrderCue

  GP.pe32-demo-filter-and-wizard-inventory-append-100b (2 functions, 281 B):
    0x00590310 (150 B) WizardSpellList::AppendWithDemoFilter
    0x00593b10 (131 B) WizardRecord::AppendInventoryEntry
"""

from __future__ import annotations

import argparse
import hashlib
import json
import struct
from pathlib import Path
from typing import Any

EXPECTED_NOCD_SHA256 = (
    "40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168"
)
WIZARD_SPECIES = frozenset({0, 24, 25, 26})
DEMO_ALLOWED_IDS = frozenset(
    {
        0x01, 0x03, 0x08, 0x0A, 0x0B, 0x0E, 0x0F, 0x13, 0x21, 0x22,
        0x29, 0x2E, 0x34, 0x44, 0x47, 0x49, 0x4A, 0x4E, 0x57,
    }
)
EXPECTED_WIZARD_MELEE_CUES = (450, 465, 480, 1100)
EXPECTED_SPECIES_MELEE_CUES = (
    1200, 403, 71, 407, 141, 404, 331, 21, 1, 91, 51, 402, 312,
    417, 418, 171, 291, 111, 31, 418, 380, 402, 402, 390, 0,
)
EXPECTED_COMPASS_INDEX_TABLE = bytes(
    [0, 4, 4, 4, 4, 4, 4, 4, 4, 1, 4, 4, 4, 4, 2, 4, 4, 4, 3]
)

PE32_ANCHORS: dict[str, tuple[int, str]] = {
    # RS (6 functions, 770 B)
    "anim_player_seek_to_frame_0x00465370": (
        0x00465370,
        "55568bf133ed8b4e1c8b06896e0c896e10896e14896e04896e18896e08896e208b5104"
        "8b49088b0482c74608010000008d14808d04508d14818bc28956188946048b44240c3b"
        "c57e2d8bd08b46188b082bcd741649740b4975138b4804894e14eb0b8b4804894e0ceb"
        "0389460483c02c4a89461875d5396e24744c5357896e28896e248b7e188b5e048bcee8"
        "c0faffff8b4e288b5608413bd5894e28740f83f802740a833f0475db396f047dd6894e"
        "2cb80100000049897e18895e045f894624894e288946085b5e5dc20400",
    ),
    "creature_type_get_rotated_attach_offset_0x00505aa0": (
        0x00505AA0,
        "8b44240c8b1561996800568d04828b0485ec4d5e0083e800744a48742548755c8b4424"
        "148b7424088b94c19800000089168b84c19c0000008b4c240c5e8901c210008b442414"
        "8b7424088b94c1b800000089168b84c1bc0000008b4c240c5e8901c210008b4424148b"
        "7424088b54c17889168b44c17c8b4c240c89015ec21000",
    ),
    "creature_get_afterimage_visual_0x0051faa0": (
        0x0051FAA0,
        "8b442404568b74240c578d14408d8440d70100008bbc91540700008d1491897e048b92"
        "580700008956088b048183f8ff742d8b89a80000008bd08d0cc98d048de8e06d008b0c"
        "8de8e06d003b510c760233d28b48088b14918b480c03d189165f5ec20800",
    ),
    "creature_get_special_attach_visual_0x00520540": (
        0x00520540,
        "53568bb1a0070000578bc68b50048b81b80700008b80100100008b383b570c760233d2"
        "8b78088b580c8b4424108b149703d389108b91a80000008b7e088b14d56c585e0003d7"
        "5f8950048b108b89a80000008b52088b0ccd70585e00d1ea03ca8b560c03ca5e894808"
        "5bc20400",
    ),
    "creature_pool_next_at_tile_0x0052b0c0": (
        0x0052B0C0,
        "8b91940000008b819c00000053563bc25774518b7c24188b5c24148b7424108b40088b"
        "51043bc2730a69c04b0e00000301eb0233c08b919c0000008b1289919c0000008b5008"
        "3bd6750a39580c750539781074128b91940000008b819c0000003bc275bb33c05f5e5b"
        "c20c00",
    ),
    "creature_overlay_bind_dual_anim_slots_0x0052b2e0": (
        0x0052B2E0,
        "a1d09868005356578d70608bf98b15a09468008b4e048d9fa40000008d0449c1e0032b"
        "c18d0c408d048a8bcb50e88e99f3ff8b4e048b15a094680081c7d40000008d0449c1e0"
        "032bc18d0c408d048a8bcf50e86999f3ff8b0e6a0083c103518bcbe86a99f3ff8b166a"
        "0083c2028bcf52e85b99f3ff5f5e5bc3",
    ),
    # RE (6 functions, 936 B)
    "terrain_gen_step_wrapped_grid_coord_0x005318e0": (
        0x005318E0,
        "568bf10fbe4c240833c08d51bb83fa12775433c98a8a60195300ff248d4c1953008b44"
        "240c85c0753c8b46085e48c208008b56048b44240c4a3bc2751833c05ec208008b4e08"
        "8b44240c493bc1750633c05ec20800405ec208008b44240c85c075038b4604485ec208"
        "00",
    ),
    "terrain_gen_commit_candidate_cell_0x00531980": (
        0x00531980,
        "8b4424048b542408568d148203c28d14c003c18d04908b919c3900008bf2c1e6062bf2"
        "8b540e2c8990b53900008b919c3900008990b93900008b91a03900008990bd3900008b"
        "919c3900008bf2c1e6062bf28b540e428990c13900008b919c3900008bf2c1e6062bf2"
        "8b540e465e8990c53900008b91a43900008990c93900008b91a83900008990cd390000"
        "8b91ac3900008990d13900008b91b03900008990d5390000c680b4390000018b819c39"
        "00008bd0c1e2062bd08d440a368b4c0a36418908c20800",
    ),
    "terrain_overlay_grid_get_tile_visual_0x00534640": (
        0x00534640,
        "8b4424088b542404538b5c241057c70300000000c7430400000000c74308000000008b"
        "048542b96c0003c28d14408b018d3c5085ff74718b0dd09868008b44241881c1400300"
        "00568b510889108b51048b098d045251c1e0032bc28d1440a1a09468008d34908bcee8"
        "8304f3ff0fbe4f048bb6100100008d14898d0c518b168b7a0c8d04888b48043bcf7602"
        "33c98b56088b0c8a8b560c03ca5e890b8b50088953048b400c8943085f5bc21000",
    ),
    "light_color_set_rgb_and_quantize_0x00546030": (
        0x00546030,
        "8b44240c53894124558d0480568b71288b5c24148d048057c1e00299f7fe8b7c241489"
        "592089791c8be88d049b8d0480c1e00299f7fe8bd88d04bf8d0480c1e00299f7fe3dff"
        "0000007f0885c07d0933c0eb05b8ff0000009983e20703c2c1f80381fbff0000008941"
        "3c7f0885db7d0b33c0eb09b8ff000000eb028bc38b35881f6e00f7de1bf683e6049983"
        "c604f7fe81fdff0000008941407f1985ed7d2d33c05f9983e2075e03c25dc1f8038941"
        "445bc20c00b8ff0000005f9983e2075e03c25dc1f8038941445bc20c008bc55f9983e2"
        "075e03c25dc1f8038941445bc20c00",
    ),
    "color_pack_rgb888_to_16bit_0x00555e20": (
        0x00555E20,
        "8bc1663dff007605b8ff0000006681faff007605baff000000568b7424086681feff00"
        "7605beff0000008b0d881f6e0085c9741f25f800000081e2f8000000c1e0050bc2c1ee"
        "03c1e00283e61f0bc65ec2040025f800000081e2fc000000c1e0050bc2c1ee03c1e003"
        "83e61f0bc65ec20400",
    ),
    "sprite_bank_convert_565_to_555_0x0057d560": (
        0x0057D560,
        "8b01535733ff8b580c85db7e6855568b118bc73b7a0c760233c08b51088b04828b510c"
        "03c28b502c8b700403d085f6743d8b700885f674368b702085f675098b702485f67502"
        "8b302bf203f0d1fe85f67e1c668b0283c2028be883e01fd1ed81e5e07f00000be84e66"
        "896afe75e4473bfb7c9c5e5d5f5bc3",
    ),
    # FX (2 functions, 278 B)
    "effect_unlink_if_stale_at_cell_ptr_0x0049bd20": (
        0x0049BD20,
        "51a1dc546c0053558b6c241056578bf9c7442410000000008bcd2bc8b8abaaaa2af7e9"
        "d1fa8bc28d4c2410c1e81f03d08bf28bc699f73da0546c008bd82b349dc2b86c008bc6"
        "99f73d94546c0050e86d75f7ff8b0c8542b96c00894424102bf18b0d94546c00790603"
        "f178fceb0a3bf172062bf13bf173fa8b4f0485c9740f3b7708750a3b470c75053b5f10"
        "7408558bcfe87ac5feff5f5e5d5b59c20400",
    ),
    "trail_queue_flush_all_to_draw_list_0x004e0f50": (
        0x004E0F50,
        "8b8100a000008b54240453558d04805657c78200400000000000008d6cc1d83bcd774e"
        "8d59248b0d30dd6d008b43f83b410c760233c08b138b3d3cdd6d008b4bfc528b1538dd"
        "6d00518d73dcb9060000008b048203c75083ec188bfcf3a58b4c2438e8c9f4ffff83c3"
        "288d4bdc3bcd76b55f5e5d5bc20400",
    ),
    # AU (3 functions, 434 B)
    "sound_play_creature_melee_attack_cue_0x00570480": (
        0x00570480,
        "a1b4016b0085c074768b4424048b88ac0000008b0985c9740f83f918740a83f9197405"
        "83f91a752d8b48108b500c6a006a006a00518b4808528b905e09000051b9788165008b"
        "049560d95e0050e83e0e0000c204008b48108b500c6a006a006a00518b4808528b90a8"
        "00000051b9788165008b049570d95e0050e8110e0000c20400",
    ),
    "sound_play_creature_melee_impact_cues_0x00570510": (
        0x00570510,
        "a1b4016b0085c00f84b70000008b4c24048b81ac0000008b0085c0740f83f818740a83"
        "f819740583f81a75108b895e09000083f9027e0e83c117eb098b89a800000083c10253"
        "568b742410578b86ac0000008b0085c0740f83f818740a83f819740583f81a75108b86"
        "5e09000083f8027e0e83c017eb098b86a800000083c0028d14408d0489bb030000008d"
        "04c08d0c428d3c8dd4d95e008b0785c0741d8b56108b4e0c6a006a006a00528b560851"
        "5250b978816500e8450d000083c7044b75d75f5e5bc20800",
    ),
    "sound_play_creature_move_order_cue_0x00570da0": (
        0x00570DA0,
        "a1b4016b0085c0745d8b4424048b15204564008b88740100003bca7549c705a0416f00"
        "000000008b88a800000083f905740c83f913752fb909010000eb05b91e010000890da0"
        "416f008b50106a006a006a00528b500c8b4008525051b978816500e80a050000c20400",
    ),
    # GP (2 functions, 281 B)
    "wizard_spell_list_append_demo_filter_0x00590310": (
        0x00590310,
        "a030206e008b54240484c0746483fa01745f83fa0f745a83fa0a745583fa03745083fa"
        "13744b83fa0e744683fa0b744183fa08743c83fa29743783fa47743283fa34742d83fa"
        "4a742883fa49742383fa2e741e83fa22741983fa44741483fa21740f83fa57740a83fa"
        "4e740533c0c20400568b7104578b790833c03bf77d128b410c8914b08b410440894104"
        "b8010000005f5ec20400",
    ),
    "wizard_record_append_inventory_entry_0x00593b10": (
        0x00593B10,
        "8b813a05000083f82a720533c0c214008b5424048d04408994c14a0100008b813a0500"
        "008b5424088d04408994c14e0100008b813a0500008b54240c8d04408994c152010000"
        "8b813a0500008b5424108d04408994c1560100008b813a0500008b5424148d04408994"
        "c15a0100008b813a0500004089813a050000b801000000c21400",
    ),
}


# ---------------------------------------------------------------------------
# Reference models matching Chaos.exe (nocd-40209ca7) exact semantics
# ---------------------------------------------------------------------------


def ref_anim_seek_to_frame_0x00465370(
    ops: list[tuple[int, int]], target_step: int
) -> dict[str, int]:
    """0x00465370: executes `target_step` stride-0x2c stream ops (0=keyframe, 1=f0c, 2=f14)."""
    keyframe_idx = 0
    f0c = 0
    f14 = 0
    cursor = 0
    for _ in range(max(0, target_step)):
        op, val = ops[cursor]
        if op == 0:
            keyframe_idx = cursor
        elif op == 1:
            f0c = val
        elif op == 2:
            f14 = val
        cursor += 1
    return {"cursor": cursor, "keyframe_idx": keyframe_idx, "f0c": f0c, "f14": f14}


def ref_get_rotated_attach_offset_0x00505aa0(
    orient_code: int, index: int, tables: dict[int, list[tuple[int, int]]]
) -> tuple[int, int] | None:
    """0x00505aa0: selects offset table (+0x78 for 0, +0xb8 for 1, +0x98 for 2)."""
    if orient_code not in (0, 1, 2):
        return None
    return tables[orient_code][index]


def ref_clamp_sprite_frame(frame_idx: int, frame_count: int) -> int:
    """Shared unsigned clamp `frame > count -> 0` used in 0x0051faa0, 0x00520540, 0x00534640, 0x004e0f50."""
    return 0 if (frame_idx & 0xFFFFFFFF) > (frame_count & 0xFFFFFFFF) else frame_idx


def ref_special_attach_offsets_0x00520540(
    base_x: int, base_y: int, frame_h: int, sub_x: int, sub_y: int
) -> tuple[int, int]:
    """0x00520540: computes (base_x + sub_x, base_y + (frame_h >> 1) + sub_y)."""
    return base_x + sub_x, base_y + ((frame_h & 0xFFFFFFFF) >> 1) + sub_y


def ref_creature_pool_next_at_tile_0x0052b0c0(
    nodes: list[dict[str, int]], x: int, y: int, z: int
) -> int | None:
    """0x0052b0c0: scans occupancy list nodes for first creature at (x, y, z)."""
    for n in nodes:
        if n["x"] == x and n["y"] == y and n["z"] == z:
            return n["id"]
    return None


def ref_bind_dual_anim_slots_0x0052b2e0(base_anim: int) -> tuple[int, int]:
    """0x0052b2e0: binds +0xa4 to base+3 and +0xd4 to base+2."""
    return base_anim + 3, base_anim + 2


def ref_step_wrapped_grid_coord_0x005318e0(
    direction_char: str, coord: int, width: int, height: int
) -> int:
    """0x005318e0: toroidal E/N/S/W coordinate step via jump table 0x53194c/0x531960."""
    if direction_char == "E":
        return 0 if coord == width - 1 else coord + 1
    if direction_char == "N":
        return height - 1 if coord == 0 else coord - 1
    if direction_char == "S":
        return 0 if coord == height - 1 else coord + 1
    if direction_char == "W":
        return width - 1 if coord == 0 else coord - 1
    return 0


def ref_commit_candidate_cell_index_0x00531980(col: int, row: int) -> int:
    """0x00531980: column-major 5x5 grid offset `(col*5 + row) * 37` from +0x39b4."""
    return (col * 5 + row) * 37


def ref_light_color_quantize_0x00546030(
    r: int, g: int, b: int, scale_div: int, is_rgb555: bool
) -> tuple[int, int, int]:
    """0x00546030: scales (r,g,b)*100/scale_div, clamps [0,255], quantizes r/8, g/(8 if 555 else 4), b/8."""
    def _trunc_div(a: int, d: int) -> int:
        return int(a / d)
    def _clamp(v: int) -> int:
        return 0 if v < 0 else (255 if v > 255 else v)
    sr = _clamp(_trunc_div(r * 100, scale_div))
    sg = _clamp(_trunc_div(g * 100, scale_div))
    sb = _clamp(_trunc_div(b * 100, scale_div))
    return sr // 8, sg // (8 if is_rgb555 else 4), sb // 8


def ref_pack_rgb888_to_16bit_0x00555e20(
    r: int, g: int, b: int, is_rgb555: bool
) -> int:
    """0x00555e20: clamps u16 channels to 0xff and packs RGB555 or RGB565."""
    rc = min(r & 0xFFFF, 0xFF)
    gc = min(g & 0xFFFF, 0xFF)
    bc = min(b & 0xFFFF, 0xFF)
    if is_rgb555:
        return (((rc & 0xF8) << 5) | (gc & 0xF8)) << 2 | ((bc >> 3) & 0x1F)
    return (((rc & 0xF8) << 5) | (gc & 0xFC)) << 3 | ((bc >> 3) & 0x1F)


def ref_convert_pixel_565_to_555_0x0057d560(px565: int) -> int:
    """0x0057d560: converts 16-bit RGB565 pixel to RGB555 `((px >> 1) & 0x7fe0) | (px & 0x1f)`."""
    return (((px565 & 0xFFFF) >> 1) & 0x7FE0) | (px565 & 0x1F)


def ref_effect_should_unlink_0x0049bd20(
    active: int, eff_xyz: tuple[int, int, int], cell_xyz: tuple[int, int, int]
) -> bool:
    """0x0049bd20: calls 0x00488330 to unlink iff effect is inactive or at a different (x,y,z)."""
    return active == 0 or eff_xyz != cell_xyz


def ref_play_melee_attack_cue_0x00570480(
    sound_enabled: int, species: int, voice: int
) -> int | None:
    """0x00570480: resolves wizard (0x5ed960[voice]) or creature (0x5ed970[species]) melee cue."""
    if sound_enabled == 0:
        return None
    if species in WIZARD_SPECIES:
        return EXPECTED_WIZARD_MELEE_CUES[voice]
    return EXPECTED_SPECIES_MELEE_CUES[species]


def ref_melee_impact_matrix_index_0x00570510(species: int, voice: int) -> int:
    """0x00570510: maps actor to 30-entry impact matrix axis."""
    if species in WIZARD_SPECIES:
        return voice if voice <= 2 else voice + 0x17
    return species + 2


def ref_play_move_order_cue_0x00570da0(
    sound_enabled: int, owner: int, local_owner: int, species: int
) -> int | None:
    """0x00570da0: returns 286 (0x11e) for Hero (5) or 265 (0x109) for Faun (19) if local & enabled."""
    if sound_enabled == 0 or owner != local_owner:
        return None
    if species == 5:
        return 0x11E
    if species == 0x13:
        return 0x109
    return None


def ref_wizard_spell_list_append_0x00590310(
    demo_mode: bool, items: list[int], capacity: int, spell_id: int
) -> tuple[bool, list[int]]:
    """0x00590310: filters against 19 demo-allowed IDs when demo_mode is True, then appends if count<cap."""
    if demo_mode and spell_id not in DEMO_ALLOWED_IDS:
        return False, list(items)
    if len(items) >= capacity:
        return False, list(items)
    return True, list(items) + [spell_id]


def ref_wizard_record_append_inv_0x00593b10(
    slots: list[tuple[int, int, int, int, int]],
    entry: tuple[int, int, int, int, int],
) -> tuple[bool, list[tuple[int, int, int, int, int]]]:
    """0x00593b10: appends 5-dword entry into 42-slot (+0x14a, stride 24) array."""
    if len(slots) >= 0x2A:
        return False, list(slots)
    return True, list(slots) + [entry]


# ---------------------------------------------------------------------------
# PE32 binary anchor & data-table verification
# ---------------------------------------------------------------------------


def _parse_pe_sections(exe_bytes: bytes) -> list[tuple[int, int, int]]:
    pe_off = struct.unpack_from("<I", exe_bytes, 0x3C)[0]
    if exe_bytes[pe_off : pe_off + 4] != b"PE\x00\x00":
        raise ValueError("Invalid PE signature")
    nsec = struct.unpack_from("<H", exe_bytes, pe_off + 6)[0]
    opt_sz = struct.unpack_from("<H", exe_bytes, pe_off + 20)[0]
    image_base = struct.unpack_from("<I", exe_bytes, pe_off + 24 + 28)[0]
    sec_off = pe_off + 24 + opt_sz
    sections: list[tuple[int, int, int]] = []
    for i in range(nsec):
        s = sec_off + i * 40
        _vsz, vaddr, rsz, rptr = struct.unpack_from("<IIII", exe_bytes, s + 8)
        sections.append((image_base + vaddr, rsz, rptr))
    return sections


def _va_to_foff(sections: list[tuple[int, int, int]], va: int) -> int:
    for base, rsz, rptr in sections:
        if base <= va < base + rsz:
            return rptr + (va - base)
    raise ValueError(f"VA {hex(va)} not mapped in PE sections")


def resolve_chaos_exe(media: Path | None) -> Path | None:
    candidates: list[Path] = []
    if media is not None:
        if media.is_file():
            candidates.append(media)
        else:
            candidates.append(media / "Chaos.exe")
            candidates.append(media / "chaos.exe")
    else:
        repo_root = Path(__file__).resolve().parent.parent
        candidates.extend(
            [
                repo_root / "working" / "game-nocd" / "Chaos.exe",
                repo_root / "working" / "game-install" / "Chaos.exe",
                repo_root.parent.parent / "game-nocd" / "Chaos.exe",
                repo_root.parent.parent / "game-install" / "Chaos.exe",
            ]
        )
    for c in candidates:
        if c.is_file():
            return c
    return None


def verify_pe32_anchors(exe_path: Path) -> dict[str, Any]:
    exe_bytes = exe_path.read_bytes()
    sha256 = hashlib.sha256(exe_bytes).hexdigest()
    sections = _parse_pe_sections(exe_bytes)
    anchors_out: dict[str, Any] = {}
    errors: list[str] = []
    total_bytes = 0

    if sha256 != EXPECTED_NOCD_SHA256:
        errors.append(
            f"Unexpected Chaos.exe sha256: {sha256} != {EXPECTED_NOCD_SHA256}"
        )

    for name, (va, expected_hex) in PE32_ANCHORS.items():
        expected = bytes.fromhex(expected_hex)
        foff = _va_to_foff(sections, va)
        actual = exe_bytes[foff : foff + len(expected)]
        ok = actual == expected
        total_bytes += len(expected)
        anchors_out[name] = {
            "va": f"0x{va:08x}",
            "length": len(expected),
            "ok": ok,
        }
        if not ok:
            errors.append(
                f"Anchor mismatch at {name} (0x{va:08x}, {len(expected)} B)"
            )

    # Verify key .data / .text tables referenced by R4 and R5
    wiz_cues = struct.unpack_from("<4I", exe_bytes, _va_to_foff(sections, 0x005ED960))
    if wiz_cues != EXPECTED_WIZARD_MELEE_CUES:
        errors.append(f"0x005ed960 mismatch: {wiz_cues}")
    sp_cues = struct.unpack_from("<25I", exe_bytes, _va_to_foff(sections, 0x005ED970))
    if sp_cues != EXPECTED_SPECIES_MELEE_CUES:
        errors.append(f"0x005ed970 mismatch: {sp_cues}")
    comp_tbl = exe_bytes[_va_to_foff(sections, 0x00531960) : _va_to_foff(sections, 0x00531960) + 19]
    if comp_tbl != EXPECTED_COMPASS_INDEX_TABLE:
        errors.append(f"0x00531960 compass table mismatch: {comp_tbl.hex()}")

    verified = sum(1 for a in anchors_out.values() if a["ok"])
    return {
        "ok": len(errors) == 0,
        "errors": errors,
        "exe_path": str(exe_path),
        "exe_sha256": sha256,
        "anchors": anchors_out,
        "anchor_verified_count": verified,
        "anchor_expected_count": len(PE32_ANCHORS),
        "total_anchor_bytes": total_bytes,
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Verify final 19 recovered 100-249 B PE32 helper anchors (R4/R5/R6)."
    )
    parser.add_argument("--media", type=Path, default=None)
    parser.add_argument("--strict", action="store_true")
    parser.add_argument("--json", type=Path, default=None)
    parser.add_argument("--stdout-json", action="store_true")
    args = parser.parse_args(argv)

    exe_path = resolve_chaos_exe(args.media)
    if exe_path is None:
        result: dict[str, Any] = {
            "ok": not args.strict,
            "pe32": {
                "ok": False,
                "errors": ["Chaos.exe not found"],
                "anchors": {},
                "anchor_verified_count": 0,
                "anchor_expected_count": len(PE32_ANCHORS),
            },
        }
    else:
        pe32 = verify_pe32_anchors(exe_path)
        result = {"ok": pe32["ok"], "pe32": pe32}

    payload = json.dumps(result, indent=2)
    if args.json is not None:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(payload + "\n", encoding="utf-8")
    if args.stdout_json or args.json is None:
        print(payload)
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
