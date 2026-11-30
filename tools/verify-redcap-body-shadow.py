#!/usr/bin/env python3
"""Compare original ordinary body submissions with host asset and pose resolution."""
import argparse
from collections import Counter
import itertools
import json
from pathlib import Path
import struct

BUILD = 0x40209CA7
WORD = 0xFFFFFFFF
FLYERS = (4, 6, 12, 15, 18)
FLIGHT_CAPTURE_FRAMES = 16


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


def records(path, magic, header, extent_at, limit, max_records=4):
    with path.open("rb") as file:
        ordinal = 0
        while prefix := file.read(header):
            require(len(prefix) == header and prefix[:8] == magic and ordinal < max_records,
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


def placement(row, view, dimensions, width=1, family=10, facing=0, flight=False, version=4):
    x, y, z, fx, fy, fz, rx, ry, ax, ay, layer = map(signed, row[2:13])
    require(0 <= x < dimensions[0] and 0 <= y < dimensions[1] and
            0 <= z < dimensions[2] and 0 <= layer < dimensions[2], "Redcap map coordinates")
    dx, dy = fx - x*32 + rx, fy - y*32 + ry
    if version >= 6 or (version == 5 and family in FLYERS):
        require(0 <= row[35] < 32 and (row[27]&65535) == ((fz-row[35]*16)&65535),
                "Body clip height differs")
    if flight:
        nx, ny, nz, clip_layer = map(signed, row[32:36])
        if version == 4:
            require(view == 0 and nz == z and abs(nx-x)<=1 and abs(ny-y)<=1 and
                    0 <= nx <= dimensions[0]-width and 0 <= ny <= dimensions[1]-width and
                    0 <= clip_layer < 32 and (row[27]&65535) == ((fz-clip_layer*16)&65535),
                    "Steady flight route or clipping differs")
        else:
            require(0 <= nx < dimensions[0] and 0 <= ny < dimensions[1] and
                    0 <= nz < dimensions[2], "Body route coordinates")
            nx, ny = (origin + min((target-origin, target-origin-size, target-origin+size), key=abs)
                      for origin, target, size in zip((x,y), (nx,ny), dimensions))
        z = max(z, nz)
        direction_x, direction_y = ((0,32),(-32,32),(-32,0),(-32,-32),
                                    (0,-32),(32,-32),(32,0),(32,32))[facing]
        dx += direction_x
        dy += direction_y
        x = (min if view in (1,2) else max)(x,nx)
        y = (min if view in (2,3) else max)(y,ny)
    px, py = relative_projection(dx, dy, view)
    depth_x, depth_y = x*32+16, y*32+16
    if width == 2 and (version >= 6 or (version == 5 and family in FLYERS)):
        require(row[40] < 4, "Unclassified wide body animation view")
        offset_x, offset_y = ((0,0),(32,-16),(0,-32),(-32,-16))[row[40]]
        px += offset_x
        py += offset_y
    if width == 2:
        if version < 6:
            require((view == 0 or (version == 5 and family in FLYERS)) and
                    row[2]+1 < dimensions[0] and row[3]+1 < dimensions[1],
                    "Wide body view or footprint extent")
        depth_x += 32 if view in (0,3) else 0
        depth_y += 32 if view in (0,1) else 0
        if family == 17:
            relative_facing = (facing - 2*view) % 8
            if relative_facing in (0, 6):
                offsets = ((30,0),(0,30),(-30,0),(30,0))
            elif relative_facing == 7:
                offsets = ((32,30),(-30,32),(-30,-32),(32,-30))
            else:
                offsets = ((0,0),)*4
            depth_x += offsets[view][0]
            depth_y += offsets[view][1]
    depth = (depth_x+depth_y, depth_y-depth_x, -depth_x-depth_y,
             depth_x-depth_y)[view if z*16 < 500 else 0]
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
    with shadow_path.open("rb") as stream:
        magic = stream.read(8)
    formats = {b"MNMRBS01": (1, 112), b"MNMOBS02": (2, 116), b"MNMOBS03": (3, 124),
               b"MNMOBS04": (4, 144), b"MNMOBS05": (5, 164), b"MNMOBS06": (6, 164)}
    require(magic in formats, "Unknown actor body sidecar")
    shadow_version, stride = formats[magic]
    max_records = FLIGHT_CAPTURE_FRAMES if shadow_version >= 5 else 4
    world_frames = records(world_path, b"MNMWT001", 176, 12, 10*1024*1024, max_records)
    shadow_frames = records(shadow_path, magic, 40, 8, 40+256*stride+8, max_records)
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
        equal_keys = native_rows = highlights = 0
        families, body_details, tied_families = {}, [], {}
        for row in struct.iter_unpack(f"<{stride//4}I", bodies):
            family = row[28] if shadow_version >= 2 else 10
            width, facing = row[29:31] if shadow_version >= 3 else (1, 0)
            flight = row[31] if shadow_version >= 4 else 0
            require(width in (1, 2) and facing < 8, "Invalid body footprint or facing")
            if shadow_version == 4:
                require((flight == 1 and family in (4,6,12,15,18)) or (flight == 0 and not any(row[32:36])),
                        "Invalid flight body metadata")
            if shadow_version == 5:
                require(flight in (0,1) and (flight or not any(row[32:35])) and
                        (family in FLYERS or not any(row[31:41])), "Invalid V5 flyer metadata")
            if shadow_version >= 6:
                require(flight in (0,1) and (flight or not any(row[32:35])) and
                        (family in FLYERS or not any(row[36:40])) and
                        (width == 2 or not row[40]) and (family != 13 or not (flight or view)),
                        "Invalid V6 body metadata")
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
            submitted_shade = row[23]
            if shadow_version >= 5 and draw[3] != submitted_shade:
                # The original World can update one picked row before sorting.
                # Its actor pick ordinal is separate from the terrain snapshot.
                # 0x4fd386 clamps shade +32 and 0x4fd3c0 may set palette two.
                require(not highlights, "More than one original body highlight")
                low = submitted_shade & 0xffff
                shade = low if low < 0x8000 else low-0x10000
                highlighted = min(127, max(-127, shade+32)) & 0xffff
                require(submitted_shade == low and draw[3] in (highlighted, highlighted | 0x20000),
                        "Unexpected picked-body shade or palette")
                draw = (*draw[:3], submitted_shade, *draw[4:])
                highlights += 1
            require(draw == row[20:26] and draw[4] == 0 and original[7] == row[27],
                    "Redcap draw lost its original queue row")
            require(placement(row, view, dims, width, family, facing, bool(flight), shadow_version) == draw[:3],
                    f"Host body pose or depth differs for family {family} at tick {tick}, view {view}, draw {index}")
            tied_families.setdefault(original[0], set()).add(family)
            body_details.append(dict(family=family, ordinal=index, frame=frame,
                                     cell=row[2:5], fine=row[5:8], route=row[26],
                                     row=(original[0], *original[2:])))
            if shadow_version >= 3:
                body_details[-1].update(width=width, facing=facing)
            if shadow_version == 4:
                body_details[-1].update(steady_flight=bool(flight), route_cell=row[32:35], clip_layer=row[35])
            if shadow_version >= 5:
                airborne, behavior, action, height_delta = map(signed, row[36:40])
                steady = (flight and airborne == 1 and behavior == action == 2 and
                          row[34] == row[4] and height_delta == 0)
                body_details[-1].update(steady_flight=bool(steady), route_motion=bool(flight),
                                        route_cell=row[32:35], clip_layer=row[35], airborne=airborne,
                                        behavior=behavior, action=action, height_delta=height_delta, art_view=row[40],
                                        submitted_shade_palette=submitted_shade)
            position = positions[index]
            equal_keys += ((position > 0 and after[position-1][0] == original[0]) or
                           (position+1 < count and after[position+1][0] == original[0]))
        summary = dict(world=ordinal, tick=tick, view=view, mixed_rows=count, bodies=body_count,
                       native_bodies=native_rows, equal_depth_bodies=equal_keys)
        if shadow_version >= 5:
            summary['highlighted_bodies'] = highlights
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



def compare_arms(original, auto):
    """Compare portable body rows for poses observed in both game runs."""
    require({world['view'] for world in original} == {world['view'] for world in auto},
            "Paired captures use different camera views")
    require(not any(world['native_bodies'] for world in original) and
            any(world['native_bodies'] for world in auto), "Incorrect original or Auto arm")

    def observations(worlds, native_only=False):
        return Counter(
            (world['view'], row['family'], row['width'], row['facing'], row['frame'],
             row['cell'], row['fine'], row.get('route_cell', ()), row['row'])
            for world in worlds for row in world['body_rows']
            if not native_only or row['route'])

    matches = Counter()
    for key, count in (observations(original) & observations(auto, native_only=True)).items():
        matches[key[1]] += count
    require(matches, "No exact portable body row matches")
    return dict(matches=sum(matches.values()), families=dict(sorted(matches.items())))

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("world", type=Path)
    parser.add_argument("shadow", type=Path)
    parser.add_argument("sprite", type=Path, nargs="?")
    parser.add_argument("--zombie-sprite", type=Path)
    parser.add_argument("--game", type=Path, help="Installed game root for all configured body sprites")
    parser.add_argument("--original", type=Path, nargs=2, metavar=("WORLD", "SHADOW"),
                        help="Also compare against a capture with original body appending")
    args = parser.parse_args()
    if args.game is None and args.sprite is None:
        parser.error("Provide --game or the legacy Redcap sprite path")
    if args.game is not None and (args.sprite is not None or args.zombie_sprite is not None):
        parser.error("--game supplies all sprites and takes no separate sprite paths")
    try:
        worlds = compare(args.world, args.shadow, args.sprite, args.zombie_sprite, game=args.game)
        result = dict(success=True, worlds=worlds)
        if args.original:
            original = compare(*args.original, args.sprite, args.zombie_sprite, game=args.game)
            result["original_comparison"] = compare_arms(original, worlds)
        print(json.dumps(result))
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
