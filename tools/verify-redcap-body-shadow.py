#!/usr/bin/env python3
"""Compare original ordinary body submissions with host asset and pose resolution."""
import argparse
import itertools
import json
from pathlib import Path
import struct

BUILD = 0x40209CA7
WORD = 0xFFFFFFFF


def require(ok, message):
    if not ok:
        raise ValueError(message)


def signed(word):
    return word if word < 0x80000000 else word - 0x100000000


def half_toward_zero(value):
    return value // 2 if value >= 0 else -((-value) // 2)


def relative_projection(x, y, view):
    return ((x-y, half_toward_zero(x+y)), (x+y, half_toward_zero(y-x)),
            (y-x, -half_toward_zero(x+y)), (-x-y, half_toward_zero(x-y)))[view]


def queue_order(rows):
    order = list(range(len(rows)))
    keys = [signed(row[0]) for row in rows]
    pending = [(0, len(rows)-1)]
    while pending:
        lo, hi = pending.pop()
        if lo >= hi:
            continue
        mid = (lo + hi) // 2
        order[lo], order[mid] = order[mid], order[lo]
        pivot = keys[order[lo]]
        left, right = lo + 1, hi
        while True:
            while left <= hi and keys[order[left]] <= pivot:
                left += 1
            while right > lo and keys[order[right]] >= pivot:
                right -= 1
            if right < left:
                break
            order[left], order[right] = order[right], order[left]
            left += 1
            right -= 1
        order[lo], order[right] = order[right], order[lo]
        pending.extend(((lo, right-1), (left, hi)))
    return order


def records(path, magic, header, extent_at, limit):
    with path.open("rb") as file:
        ordinal = 0
        while prefix := file.read(header):
            require(len(prefix) == header and prefix[:8] == magic and ordinal < 4,
                    "Invalid diagnostic record header")
            extent, = struct.unpack_from("<I", prefix, extent_at)
            require(header + 8 <= extent <= limit, "Diagnostic record extent")
            body = file.read(extent - header)
            ordinal += 1
            require(len(body) == extent - header and
                    struct.unpack_from("<2I", body, len(body)-8) == (ordinal, extent),
                    "Incomplete diagnostic record")
            yield ordinal, prefix, body[:-8]


def sprite_frames(path, *, encoded_frames=False):
    with path.open("rb") as file:
        raw = file.read(8*1024*1024 + 1)
    require(24 <= len(raw) <= 8*1024*1024 and raw[:4] == b"SPR\x00",
            "Unexpected installed Redcap sprite")
    length, version, count, palettes = struct.unpack_from("<4I", raw, 4)
    require(length == len(raw) and version == 4 and 0 < count <= 8192 and palettes <= 4,
            "Unsupported installed Redcap SPR header")
    table = 24 + palettes*768
    base = table + count*4
    require(base <= len(raw), "Incomplete Redcap frame table")
    result = []
    for (offset,) in struct.iter_unpack("<I", raw[table:base]):
        start = base + offset
        require(start + 40 <= len(raw), "Redcap frame header extent")
        size, width, height, ox, oy = struct.unpack_from("<3I2i", raw, start)
        require(40 <= size <= len(raw)-start, "Redcap frame extent")
        checksum = 2166136261
        for value in raw[start:start+28] + b"\0"*4 + raw[start+32:start+size]:
            checksum = ((checksum ^ value) * 16777619) & WORD
        frame = (size, checksum, (width, height, ox, oy))
        result.append((*frame, raw[start:start+size]) if encoded_frames else frame)
    return result


def placement(row, view, dimensions, width=1, family=10, facing=0, flight=False):
    x, y, z, fx, fy, fz, rx, ry, ax, ay, layer = map(signed, row[2:13])
    require(0 <= x < dimensions[0] and 0 <= y < dimensions[1] and
            0 <= z < dimensions[2] and 0 <= layer < dimensions[2], "Redcap map coordinates")
    dx, dy = fx - x*32 + rx, fy - y*32 + ry
    if flight:
        nx, ny, nz, clip_layer = map(signed, row[32:36])
        require(view == 0 and nz == z and abs(nx-x)<=1 and abs(ny-y)<=1 and
                0 <= nx <= dimensions[0]-width and 0 <= ny <= dimensions[1]-width and
                0 <= clip_layer < 32 and (row[27]&65535) == ((fz-clip_layer*16)&65535),
                "Steady flight route or clipping differs")
        direction_x, direction_y = ((0,32),(-32,32),(-32,0),(-32,-32),
                                    (0,-32),(32,-32),(32,0),(32,32))[facing]
        dx += direction_x
        dy += direction_y
        x, y = max(x,nx), max(y,ny)
    px, py = relative_projection(dx, dy, view)
    depth = ((x+y, y-x, -x-y, x-y)[view] * 32 + (32 if view == 0 else -32 if view == 2 else 0)
             if z*16 < 500 else (x+y)*32+32)
    if width == 2:
        require(view == 0 and x+1 < dimensions[0] and y+1 < dimensions[1],
                "Wide body view or footprint extent")
        depth += 64
        if family == 17:
            depth += {0: 30, 6: 30, 7: 62}.get(facing, 0)
    key = depth + z*16*82//100 + signed(row[19])
    return (key & WORD, (ax+px+signed(row[15])) & WORD,
            (ay+layer*16-fz+py+signed(row[16])) & WORD)


def opaque_spans(frame, x, y):
    _, _, (width, height, origin_x, origin_y), data = frame
    require(width <= 1024 and height <= 1024 and 40+height*8 <= len(data),
            "Unsupported body mask extent")
    if not width or not height:
        return {}
    first_pixel, = struct.unpack_from("<I", data, 44)
    require(40+height*8 <= first_pixel <= len(data), "Invalid body run boundary")
    left, top = x-origin_x, y-origin_y
    ends = [delta for delta, _ in struct.iter_unpack("<2I", data[40:40+height*8])]
    spans = {}
    for line, (begin, end) in enumerate(zip(ends, ends[1:]+[first_pixel])):
        require(40+height*8 <= begin <= end <= first_pixel, "Invalid body run extent")
        cursor = left
        row = []
        for i, width_in_run in enumerate(data[begin:end]):
            if i%2 and width_in_run:
                row.append((cursor, cursor+width_in_run))
            cursor += width_in_run
        require(cursor == left+width, "Body runs do not cover the frame")
        spans[top+line] = row
    return spans


def overlap_pixels(first, second):
    return sum(max(0, min(right, other_right)-max(left, other_left))
               for y in first.keys() & second.keys()
               for left, right in first[y]
               for other_left, other_right in second[y])


def compare(world_path, shadow_path, sprite=None, zombie_sprite=None, *, game=None):
    if game is not None:
        from live_terrain_handoff import BODY_SPRITES
        paths = {family: game/name for family, name in BODY_SPRITES.items()}
    else:
        paths = {10: sprite}
        if zombie_sprite is not None:
            paths[14] = zombie_sprite
    art = {}
    inspect_overlap = len(paths) > 1
    world_frames = records(world_path, b"MNMWT001", 176, 12, 10*1024*1024)
    with shadow_path.open("rb") as stream:
        magic = stream.read(8)
    formats = {b"MNMRBS01": (1, 112), b"MNMOBS02": (2, 116), b"MNMOBS03": (3, 124),
               b"MNMOBS04": (4, 144)}
    require(magic in formats, "Unknown actor body sidecar")
    shadow_version, stride = formats[magic]
    shadow_frames = records(shadow_path, magic, 40, 8, 40+256*stride+8)
    result = []
    for world, shadow in itertools.zip_longest(world_frames, shadow_frames):
        require(world is not None and shadow is not None, "Unpaired World and Redcap records")
        ordinal, header, data = world
        seen_world, prefix, bodies = shadow
        require(ordinal == seen_world, "Redcap World order")
        version, _, sequence, build, map_bytes, light, cells, count, tags = struct.unpack_from("<9I", header, 8)
        require((version, sequence, build) == (1, ordinal, BUILD) and
                64 <= map_bytes <= len(data) and 0 <= tags <= count <= 12000 and
                data[:8] == b"MNMTH001", "Invalid paired World input")
        dims = struct.unpack_from("<3I", data, 28)
        view, = struct.unpack_from("<I", header, 48)
        generation, = struct.unpack_from("<I", data, 20)
        tick, = struct.unpack_from("<I", data, 48)
        size, version, build, source, st, sg, sv, body_count = struct.unpack_from("<8I", prefix, 8)
        require((version, build, source, st, sg, sv) == (shadow_version, BUILD, ordinal, tick, generation, view)
                and view < 4 and body_count <= 256 and len(bodies) == body_count*stride,
                "Redcap source generation or body count")
        start = map_bytes + light + cells*2
        require(cells == dims[0]*dims[1]*dims[2] and start + count*72 + tags*12 == len(data),
                "World queue extent")
        before = list(struct.iter_unpack("<9I", data[start:start+count*36]))
        after = list(struct.iter_unpack("<9I", data[start+count*36:start+count*72]))
        order = queue_order(before)
        require([before[i] for i in order] == after, "Original mixed queue differs from recovered sort")
        positions = {n: i for i, n in enumerate(order)}
        last = -1
        equal_keys = native_rows = 0
        families, body_details, tied_families = {}, [], {}
        for row in struct.iter_unpack(f"<{stride//4}I", bodies):
            family = row[28] if shadow_version >= 2 else 10
            width, facing = row[29:31] if shadow_version >= 3 else (1, 0)
            flight = row[31] if shadow_version == 4 else 0
            require(width in (1, 2) and facing < 8, "Invalid body footprint or facing")
            if shadow_version == 4:
                require((flight == 1 and family in (4,6,12,15,18)) or (flight == 0 and not any(row[32:36])),
                        "Invalid flight body metadata")
            require(family in paths, f"No sprite for captured body family {family}")
            if family not in art:
                art[family] = sprite_frames(paths[family], encoded_frames=inspect_overlap)
            family_art = art[family]
            tally = families.setdefault(family, dict(bodies=0, native=0))
            index, slot = row[:2]
            require(last < index < count and slot < 256 and row[26] in (0, 1), "Invalid Redcap row")
            last = index
            native_rows += row[26]
            tally["bodies"] += 1
            tally["native"] += row[26]
            frame, bound = row[13:15]
            require(frame < len(family_art) and frame <= bound <= 8192 and family_art[frame][:2] == row[17:19],
                    "Live displayed frame differs from the installed resource")
            original = before[index]
            draw = (original[0], *original[2:7])
            require(draw == row[20:26] and draw[4] == 0 and original[7] == row[27],
                    "Redcap draw lost its original queue row")
            require(placement(row, view, dims, width, family, facing, bool(flight)) == draw[:3],
                    f"Host body pose or depth differs for family {family}")
            tied_families.setdefault(original[0], set()).add(family)
            body_details.append(dict(family=family, ordinal=index, frame=frame,
                                     cell=row[2:5], fine=row[5:8], route=row[26],
                                     row=(original[0], *original[2:])))
            if shadow_version >= 3:
                body_details[-1].update(width=width, facing=facing)
            if shadow_version == 4:
                body_details[-1].update(steady_flight=bool(flight), route_cell=row[32:35], clip_layer=row[35])
            position = positions[index]
            equal_keys += ((position > 0 and after[position-1][0] == original[0]) or
                           (position+1 < count and after[position+1][0] == original[0]))
        summary = dict(world=ordinal, tick=tick, view=view, mixed_rows=count, bodies=body_count,
                       native_bodies=native_rows, equal_depth_bodies=equal_keys)
        if shadow_version >= 2:
            summary.update(families=families, body_rows=body_details,
                           mixed_family_depths=sum(len(types) > 1 for types in tied_families.values()))
            if inspect_overlap:
                masks = [(body, opaque_spans(art[body["family"]][body["frame"]],
                                             *map(signed, body["row"][1:3])))
                         for body in body_details]
                overlaps = []
                for (body, mask), (other, other_mask) in itertools.combinations(masks, 2):
                    if body["family"] == other["family"]:
                        continue
                    pixels = overlap_pixels(mask, other_mask)
                    if pixels:
                        front = max((body, other), key=lambda b: positions[b["ordinal"]])
                        overlaps.append(dict(pixels=pixels, front_family=front["family"],
                                             equal_depth=body["row"][0] == other["row"][0]))
                        if shadow_version >= 3:
                            overlaps[-1]['families'] = [body['family'], other['family']]
                summary["mixed_family_overlaps"] = overlaps
        result.append(summary)
    require(any(row["bodies"] for row in result), "No eligible Redcap body in the captured Worlds")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("world", type=Path)
    parser.add_argument("shadow", type=Path)
    parser.add_argument("sprite", type=Path, nargs="?")
    parser.add_argument("--zombie-sprite", type=Path)
    parser.add_argument("--game", type=Path, help="Installed game root for all configured body sprites")
    args = parser.parse_args()
    if args.game is None and args.sprite is None:
        parser.error("Provide --game or the legacy Redcap sprite path")
    if args.game is not None and (args.sprite is not None or args.zombie_sprite is not None):
        parser.error("--game supplies all sprites and takes no separate sprite paths")
    try:
        worlds = compare(args.world, args.shadow, args.sprite, args.zombie_sprite, game=args.game)
        print(json.dumps(dict(success=True, worlds=worlds)))
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
