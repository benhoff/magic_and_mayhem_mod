#!/usr/bin/env python3
"""Compare original Redcap body submissions with host asset and pose resolution."""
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


def sprite_frames(path):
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
        result.append((size, checksum, (width, height, ox, oy)))
    return result


def placement(row, view, dimensions):
    x, y, z, fx, fy, fz, rx, ry, ax, ay, layer = map(signed, row[2:13])
    require(0 <= x < dimensions[0] and 0 <= y < dimensions[1] and
            0 <= z < dimensions[2] and 0 <= layer < dimensions[2], "Redcap map coordinates")
    dx, dy = fx - x*32 + rx, fy - y*32 + ry
    px, py = relative_projection(dx, dy, view)
    depth = ((x+y, y-x, -x-y, x-y)[view] * 32 + (32 if view == 0 else -32 if view == 2 else 0)
             if z*16 < 500 else (x+y)*32+32)
    key = depth + z*16*82//100 + signed(row[19])
    return (key & WORD, (ax+px+signed(row[15])) & WORD,
            (ay+layer*16-fz+py+signed(row[16])) & WORD)


def compare(world_path, shadow_path, sprite):
    art = sprite_frames(sprite)
    world_frames = records(world_path, b"MNMWT001", 176, 12, 10*1024*1024)
    shadow_frames = records(shadow_path, b"MNMRBS01", 40, 8, 40+256*112+8)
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
        require((version, build, source, st, sg, sv) == (1, BUILD, ordinal, tick, generation, view)
                and view < 4 and body_count <= 256 and len(bodies) == body_count*112,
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
        for row in struct.iter_unpack("<28I", bodies):
            index, slot = row[:2]
            require(last < index < count and slot < 256 and row[26] in (0, 1), "Invalid Redcap row")
            last = index
            native_rows += row[26]
            frame, bound = row[13:15]
            require(frame < len(art) and frame <= bound <= 8192 and art[frame][:2] == row[17:19],
                    "Live displayed Redcap frame differs from the installed resource")
            original = before[index]
            draw = (original[0], *original[2:7])
            require(draw == row[20:26] and draw[4] == 0 and original[7] == row[27],
                    "Redcap draw lost its original queue row")
            require(placement(row, view, dims) == draw[:3], "Host Redcap pose or depth differs")
            position = positions[index]
            equal_keys += ((position > 0 and after[position-1][0] == original[0]) or
                           (position+1 < count and after[position+1][0] == original[0]))
        result.append(dict(world=ordinal, tick=tick, view=view, mixed_rows=count, bodies=body_count,
                           native_bodies=native_rows, equal_depth_bodies=equal_keys))
    require(any(row["bodies"] for row in result), "No eligible Redcap body in the captured Worlds")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("world", type=Path)
    parser.add_argument("shadow", type=Path)
    parser.add_argument("sprite", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(dict(success=True, worlds=compare(args.world, args.shadow, args.sprite))))
    except (OSError, ValueError, struct.error) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
