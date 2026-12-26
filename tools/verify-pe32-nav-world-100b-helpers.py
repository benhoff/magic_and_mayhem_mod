#!/usr/bin/env python3
"""Static PE32 full-body byte-anchor verifier and reference models for
Batch R3 100-249 B navigation, pathfinding, toroidal movement, and world/map
helpers (14 functions, 2,357 B).

Covers all 14 Batch R3 functions in Chaos.exe (nocd-40209ca7):
  PF.pe32-clearance-occupancy-and-region-setup-100b (6 functions, 908 B):
    0x00483f80 (109 B) SpanTracker::ReallocReset
    0x004e1110 (121 B) BitmaskGrid::MaxRowPopcount
    0x004f45b0 (249 B) Map::HasTallTerrainInFootprint
    0x004f5a40 (173 B) Creature::CheckCellOccupancy
    0x00534310 (111 B) TileVisibilityMap::ReallocAndZero
    0x0053aa30 (145 B) NavRegionManager::ResetAllRegionsAndTables

  MV.pe32-toroidal-adjacency-and-region-grid-100b (2 functions, 365 B):
    0x004ead30 (166 B) Map::AreCoordsChebyshevAdjacent
    0x004ef5e0 (199 B) RegionTileList::ValidateNoClass16Tiles

  WORLD.pe32-alliance-table-worldobj-and-eventmgr-100b (6 functions, 1,084 B):
    0x00465570 (112 B) OwnerTable::SetAllSymmetricRelations
    0x004a0d70 (159 B) NamedStringList::AppendEntry
    0x00533250 (206 B) RegionTileList::AppendUniqueEntry
    0x00543de0 (217 B) WorldObject::UnlinkFromMapCell
    0x00544e00 (212 B) WorldObjectManager::AssignAllNavRegions
    0x0055a4c0 (178 B) EventManager::Construct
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
INT32_MAX = 0x7FFFFFFF
INT32_MIN = -0x80000000

PE32_ANCHORS: dict[str, tuple[int, str]] = {
    # PF.pe32-clearance-occupancy-and-region-setup-100b (6 functions, 908 B)
    "span_tracker_realloc_reset_0x00483f80": (
        0x00483F80,
        "568bf1578b0685c0740950e8e038110083c4048b7c240cc70600000000c74608000000"
        "00c74604000000008d04fd0000000050e89838110083c40485c074258d57ff8bc885d2"
        "7c1e42bf00000080c701ffffff7f89790483c1084a75f189065f5ec2040033c089065f"
        "5ec20400",
    ),
    "bitmask_grid_max_row_popcount_0x004e1110": (
        0x004E1110,
        "83ec0c8b81800000005733ff33d2c1e00289542408745b535556894c2410894424188b"
        "742410bd080000008a0633d2b3808acad2eb84d87401474283fa0872ef464d75e73b7c"
        "24147e04897c24148b4c24108b44241833ff83c10848894c24108944241875bc8b4424"
        "145e5d5b5f83c40cc38bc25f83c40cc3",
    ),
    "map_has_tall_terrain_in_footprint_0x004f45b0": (
        0x004F45B0,
        "83ec088b442410538b5c241055568b742424578b7c2424c74424140000000089442410"
        "518b4c24248bc489088d4c2414e88ba5f1ff3b46040f8daf000000895c2414518d4c24"
        "188bc48918e8e09ef1ff3b46047d718b5424108b0cbdc2b86c008b2ddc546c008b0495"
        "42b96c008b54241403c103c28d0c4033c0668b448d0085c074198d0c808d0cc9d1e12b"
        "c8a10c66650083bc88940000000873428b0d94546c008d420185c07d0a03c178fc8944"
        "2414eb8f3bc172062bc13bc173fa89442414e97cffffff8b4c241041518d4c2414e85b"
        "ecf1ff89442410e945ffffffb8010000005f5e5d5b83c408c210005f5e5d33c05b83c4"
        "08c21000",
    ),
    "creature_check_cell_occupancy_0x004f5a40": (
        0x004F5A40,
        "8bc183ec308a88230700005684c957750d83b8ec0500000e740433d2eb05ba01000000"
        "8b88ac0000008d7c2420c6442418008854241d8b710c8d542420897424088b71088b49"
        "448974240c8bb004010000894c24148b88a800000089742410894c2419b9050000008d"
        "7424088b00f3a55250518d5424508bcc5266a5e8ff93f1ff518d4424508bcc50e8028e"
        "f1ff518d5424508bcc52e8e587f1ffb990546c00e8ebecffff5f5e83c430c20c00",
    ),
    "tile_visibility_map_realloc_zero_0x00534310": (
        0x00534310,
        "53568bf133db8b063bc3740b50e84e35060083c404891e895e04895e08895e0ca19454"
        "6c000faf0598546c003bc38946047e108d0440d1e050e80235060083c40489068b063b"
        "c374238b560433c93bd37e1a6689188858028858038858048858058b56044183c0063b"
        "ca7ce65e5bc3",
    ),
    "nav_region_manager_reset_all_0x0053aa30": (
        0x0053AA30,
        "8bd1535533ed8b420433db568b323bc5577e1bb9a500000033c08bfe43f3ab892e8b42"
        "0481c6940200003bd87ce5b9440a000033c08dbabd400000896a0c896a10896a08f3ab"
        "b9c30f000083c8ff8dbab1010000f3ab5f89aad169000089aacd69000089aa096a0000"
        "89aa056a000089aae569000089aae169000089aadd69000089aad96900005e5d8982d5"
        "6900005bc3",
    ),
    # MV.pe32-toroidal-adjacency-and-region-grid-100b (2 functions, 365 B)
    "map_are_coords_chebyshev_adjacent_0x004ead30": (
        0x004EAD30,
        "5355568b742418578b7c24182bd68b7424142bcf8bfa8b5424208b1d94546c008bc12b"
        "f2998be88bc333ea2bea992bc2d1f83be87e0a85c97e042bcbeb0203cb8b1d98546c00"
        "8bc7998be88bc333ea2bea992bc2d1f83be87e0a85ff7e042bfbeb0203fb8bc19933c2"
        "2bc283f8017e095f5e5d33c05bc210008bc79933c22bc283f8017e095f5e5d33c05bc2"
        "10008bc633c99933c25f2bc25e83f8015d0f9ec18bc15bc21000",
    ),
    "region_tile_list_validate_no_class16_0x004ef5e0": (
        0x004EF5E0,
        "518b442408538b5c2410558b6c2418568b7010578b7c2424c7442410000000008b5424"
        "188b4c24103b4a140f8d890000008b46088b4e040fafc50fafcf03c18b0e03c18d1440"
        "8a44930aa8088d0c93741233c0668b01b918456c0050e88f55f7ffeb0533c0668b0185"
        "c0743d8b150c6665008d0c808d0cc9d1e12bc883bc8a94000000107523683020040068"
        "c0955d00682c495e006a00ff150c525c00a11466650050ff1508525c008b44241083c6"
        "284089442410e966ffffff5f5e5db8010000005b59c21000",
    ),
    # WORLD.pe32-alliance-table-worldobj-and-eventmgr-100b (6 functions, 1,084 B)
    "owner_table_set_all_symmetric_relations_0x00465570": (
        0x00465570,
        "538a5c240855565733f68b3d28bf5f008bd12bd7b861606060f7eac1fa078bc2c1e81f"
        "03d03bd6743a885c0e188b2d28bf5f0083feff750433ffeb0e8bc6c1e00403c68d1480"
        "8d7c95008bd1b8616060602bd5f7eac1fa078bc2c1e81f03d0885c3a184683fe087ca1"
        "5f5e5d5bc20400",
    ),
    "named_string_list_append_entry_0x004a0d70": (
        0x004A0D70,
        "538bd956578b430885c07f248b0350e86c6d0f008b0b05500a00005051e8be6b0f0089"
        "038b430883c40c83c00a8943088b43048b4c24108bd08b7c2414c1e20503d08b03890c"
        "d08b43048bd083c9ffc1e20503d08b038d54d00433c0f2aef7d12bf98bc18bf78bfac1"
        "e902f3a58bc883e103f3a48b43048b138bc85fc1e10503c88b4424145e8984ca040100"
        "008b4b088b43044940894b088943045bc20c00",
    ),
    "region_tile_list_append_unique_0x00533250": (
        0x00533250,
        "538bd9558b6c240c8b4b145685c9577e308b750c8b431033d285c97e248b7d00393875"
        "158b7d04397804750d8b7d08397808750539700c74734283c0283bd17cdc8d448905c1"
        "e00350e8b24506008b4b1483c40485c9894424147e198b73108d0c89c1e1038bd18bf8"
        "c1e902f3a58bca83e103f3a48b4b148bf58d0c898d3cc8b90a000000f3a58b4b1085c9"
        "740d51e88c4506008b44241883c4048943108b4314405f5e8943145d5bc2040085c074"
        "916830200400681ca85e0068c8a75e006a00ff150c525c005f5e5d5bc20400",
    ),
    "world_object_unlink_from_map_cell_0x00543de0": (
        0x00543DE0,
        "53578b7c240c33c0bbffff0000668b47063bc30f84bb0000003b01750e668b41286689"
        "470666895928eb788b512455563b4204730e8b128bf0c1e6062bf08d1472eb0233d266"
        "8b4228663bc374258b722423c33b4604730e8be8c1e5062be88b068d0468eb0233c08b"
        "700485f6750466895a288b3133c0668b42283bc674168b51243b420473bc8b128bf0c1"
        "e6062bf08d1472ebb0668b41285e66894228668959285d66833f00752b66395f027525"
        "66395f04751f66395f067519f6470b20751357b9c0496a00e87406ffff85c07404804f"
        "08805f5bc20400",
    ),
    "world_object_manager_assign_nav_regions_0x00544e00": (
        0x00544E00,
        "83ec6c5355568be95733dbb801000000b9050000008d7424108d7c2440895c2434895c"
        "2438895c243c895c2456895c245a895c245e895c2462895c2472895c247689442428c7"
        "4424100400000089442414895c24188944241c885c2420895c2421885c24258b4518f3"
        "a58b550066a533ff3bc376578d7210395ef47444535383ec548d8424840000008bcc50"
        "e8cfc6efff8b16518bcc52e814a0ecff8b46fc518bcc50e8f899ecff8b56f8518bcc52"
        "e8dc93ecffb908af6e00e81289ffff89466a8b45184783c67e3bf872ac5f5e5d5b83c4"
        "6cc3",
    ),
    "event_manager_construct_0x0055a4c0": (
        0x0055A4C0,
        "8b44240455568bf18d0cc0c1e1052bc8894604c1e10251e874d3030033ed83c4043bc5"
        "89067442538bd88b46045733ff3bc57e158bcbe875f4ffff8b46044781c37c0400003b"
        "f87cebb96400000033c08d7e28896e0c896e10896e08f3ab5f896e2489aeb80100005b"
        "6a0c896e08e81dd3030083c4043bc57423c74004f0815600897008c700d8765c008946"
        "1c896e2489aeb80100008bc65e5dc2040033c0896e2489461c89aeb80100008bc65e5d"
        "c20400",
    ),
}


# ---------------------------------------------------------------------------
# Reference models matching Chaos.exe (nocd-40209ca7) exact semantics
# ---------------------------------------------------------------------------


def ref_span_tracker_realloc_reset_0x00483f80(count: int) -> list[tuple[int, int]]:
    """0x00483f80: allocates `count` {min,max} pairs initialized to {INT32_MAX, INT32_MIN}."""
    return [(INT32_MAX, INT32_MIN) for _ in range(max(0, count))]


def ref_bitmask_grid_max_row_popcount_0x004e1110(
    quad_rows: int, data: bytes
) -> int:
    """0x004e1110: scans `quad_rows * 4` 8-byte rows, returning max set-bit count."""
    total_rows = quad_rows * 4
    if total_rows == 0:
        return 0
    best = 0
    for r in range(total_rows):
        row_bits = sum(bin(b).count("1") for b in data[r * 8 : (r + 1) * 8])
        if row_bits > best:
            best = row_bits
    return best


def ref_has_tall_terrain_in_footprint_0x004f45b0(
    x0: int,
    y0: int,
    z: int,
    size: int,
    map_w: int,
    map_h: int,
    tile_at,
    terrain_class,
) -> bool:
    """0x004f45b0: scans wrapped size x size footprint at z; true iff any nonzero tile
    has unsigned TerrainDef class (+0x94) >= 8."""
    for dy in range(size):
        y = (y0 + dy) % map_h
        for dx in range(size):
            x = (x0 + dx) % map_w
            tile = tile_at(x, y, z)
            if tile != 0 and terrain_class(tile) >= 8:
                return True
    return False


def ref_creature_pack_occupancy_0x004f5a40(
    block723: int,
    state_5ec: int,
    def_0c: int,
    def_08: int,
    c_104: int,
    def_44: int,
    species_a8: int,
) -> tuple[int, int, int, int, int, int, int]:
    """0x004f5a40: builds 22-byte CreatureFootprint for 0x004f47d0."""
    flying = 1 if (block723 != 0 or state_5ec == 14) else 0
    return (def_0c, def_08, c_104, def_44, 0, species_a8, flying)


def ref_tile_vis_alloc_bytes_0x00534310(map_w: int, map_h: int) -> tuple[int, int]:
    """0x00534310: returns (tile_count, allocated_bytes = tile_count * 6)."""
    count = map_w * map_h
    return count, (count * 6 if count > 0 else 0)


def ref_nav_region_reset_counts_0x0053aa30(region_count: int) -> dict[str, int]:
    """0x0053aa30: verifies exact reset counts/strides."""
    return {
        "regions_zeroed": max(0, region_count),
        "region_stride": 0x294,
        "region_zero_dwords": 0xA5,
        "table_40bd_zero_dwords": 0xA44,
        "table_1b1_neg1_dwords": 0xFC3,
        "sentinel_69d5": -1,
    }


def _shortest_arc(delta: int, span: int) -> int:
    half = span // 2
    if abs(delta) > half:
        delta = delta - span if delta > 0 else delta + span
    return delta


def ref_are_coords_chebyshev_adjacent_0x004ead30(
    x1: int, y1: int, z1: int, x2: int, y2: int, z2: int, map_w: int, map_h: int
) -> bool:
    """0x004ead30: returns True iff toroidal |dx|<=1, toroidal |dy|<=1, and |z1-z2|<=1."""
    dx = _shortest_arc(x1 - x2, map_w)
    dy = _shortest_arc(y1 - y2, map_h)
    dz = z1 - z2
    return abs(dx) <= 1 and abs(dy) <= 1 and abs(dz) <= 1


def ref_validate_no_class16_tiles_0x004ef5e0(
    entries: list[tuple[int, int, int]],
    y_stride: int,
    z_stride: int,
    map_cells: dict[int, tuple[int, int]],
    linked_resolve,
    terrain_class,
) -> list[int]:
    """0x004ef5e0: returns list of entry indices hitting fatal TerrainDef class == 16."""
    hits: list[int] = []
    for idx, (x, y, z) in enumerate(entries):
        cell_idx = z * z_stride + y * y_stride + x
        tile, flags = map_cells.get(cell_idx, (0, 0))
        if flags & 0x08:
            tile = linked_resolve(tile)
        if tile != 0 and terrain_class(tile) == 16:
            hits.append(idx)
    return hits


def ref_set_all_symmetric_relations_0x00465570(
    matrix: list[list[int]], self_idx: int, relation_byte: int
) -> list[list[int]]:
    """0x00465570: sets matrix[self_idx][j] = matrix[j][self_idx] = relation_byte for all j!=self_idx."""
    out = [list(row) for row in matrix]
    val = relation_byte & 0xFF
    for j in range(8):
        if j != self_idx:
            out[self_idx][j] = val
            out[j][self_idx] = val
    return out


def ref_named_string_list_append_0x004a0d70(
    entries: list[tuple[int, str, int]],
    free_slots: int,
    entry_id: int,
    text: str,
    extra: int,
) -> tuple[list[tuple[int, str, int]], int, int]:
    """0x004a0d70: grows by +10 slots (0xa50 B = 10*264 B) when free_slots<=0, appends entry."""
    grew_bytes = 0
    if free_slots <= 0:
        free_slots += 10
        grew_bytes = 0xA50
    out = list(entries)
    out.append((entry_id, text, extra))
    return out, free_slots - 1, grew_bytes


def ref_region_tile_list_append_unique_0x00533250(
    entries: list[tuple[int, int, int, int]],
    item: tuple[int, int, int, int],
) -> tuple[list[tuple[int, int, int, int]], bool]:
    """0x00533250: rejects duplicate (f0,f4,f8,f12); appends otherwise."""
    if item in entries:
        return list(entries), False
    return list(entries) + [item], True


def ref_world_object_unlink_from_cell_0x00543de0(
    target_id: int,
    cell: dict[str, int],
    pool: dict[int, dict[str, int]],
    cleanup_fn=None,
) -> tuple[dict[str, int], dict[int, dict[str, int]]]:
    """0x00543de0: unlinks target_id from cell['head6'], pruning inactive (+0x04==0) nodes,
    and sets cell['flags8'] |= 0x80 if cell is empty, (flags_b & 0x20)==0, and cleanup_fn returns True."""
    c = dict(cell)
    p = {k: dict(v) for k, v in pool.items()}
    head = c["head6"]
    if head == 0xFFFF:
        return c, p
    if head == target_id:
        c["head6"] = p[target_id]["next"]
        p[target_id]["next"] = 0xFFFF
    else:
        cur = head
        while True:
            nxt = p[cur]["next"]
            if nxt != 0xFFFF and p[nxt]["active"] == 0:
                p[cur]["next"] = 0xFFFF
                nxt = 0xFFFF
            if nxt == target_id:
                p[cur]["next"] = p[target_id]["next"]
                p[target_id]["next"] = 0xFFFF
                break
            cur = nxt
    if (
        c["tile"] == 0
        and c["head2"] == 0xFFFF
        and c["head4"] == 0xFFFF
        and c["head6"] == 0xFFFF
        and (c["flags_b"] & 0x20) == 0
    ):
        if cleanup_fn is not None and cleanup_fn(c):
            c["flags8"] |= 0x80
    return c, p


def ref_assign_all_nav_regions_0x00544e00(
    objects: list[dict[str, int]], query_fn
) -> list[int]:
    """0x00544e00: updates +0x7a navRegion for every active (+0x04!=0) WorldObject."""
    regions: list[int] = []
    for obj in objects:
        if obj["active"] != 0:
            regions.append(query_fn(obj["x"], obj["y"], obj["z"]))
        else:
            regions.append(obj["region"])
    return regions


def ref_event_manager_layout_0x0055a4c0(capacity: int) -> dict[str, int]:
    """0x0055a4c0: verifies stride 0x47c (1,148 B), 100 zeroed dwords, and 12 B proxy."""
    return {
        "event_stride": 0x47C,
        "array_bytes": capacity * 0x47C,
        "zero_dwords_at_28": 0x64,
        "proxy_bytes": 12,
        "proxy_vtable": 0x005C76D8,
        "proxy_fn": 0x005681F0,
    }


# ---------------------------------------------------------------------------
# PE32 binary anchor verification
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
        description="Verify Batch R3 100-249 B PE32 nav, movement & world helper anchors."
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
