#!/usr/bin/env python3
"""Compare V6 spell layers and keyed health-rail words with direct fixtures."""
from contextlib import ExitStack
from pathlib import Path
import mmap
import shutil
import struct
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from control_limit_launch import BITMAP, CHANNEL, WORKER, start_worker

META = 397916
SOURCE = META + 32 + 112
RECORD = 16 + 16384
REPLY = SOURCE + 3 * RECORD
PIXELS = REPLY + 4 + 128 * 128


def frame(atlas, index):
    _, version, count, palettes = struct.unpack_from("<4I", atlas, 4)
    assert version == 4 and index < count and palettes == 0
    start = 24 + 4 * count + struct.unpack_from("<I", atlas, 24 + 4 * index)[0]
    size, = struct.unpack_from("<I", atlas, start)
    blob = bytearray(atlas[start:start + size])
    struct.pack_into("<I", blob, 28, 0)
    return blob


def sprite_stores(encoded, anchor, clip):
    width, height, ox, oy = struct.unpack_from("<IIii", encoded, 4)
    left, top, right, bottom = clip
    result = {}
    rows = list(struct.iter_unpack("<2I", encoded[40:40+8*height]))
    for row, (delta, pixel) in enumerate(rows):
        y = anchor[1] - oy + row
        x = 0
        while x < width:
            x += encoded[delta]
            delta += 1
            if x == width:
                break
            run = encoded[delta]
            delta += 1
            for j in range(run):
                px = anchor[0] - ox + x + j
                if left <= px < right and top <= y < bottom:
                    result[(y-top)*(right-left)+px-left] = struct.unpack_from("<H", encoded, pixel+2*j)[0]
            pixel += 2 * run
            x += run
    return result


def exercise(wire, game):
    def request(command, success, pixels):
        struct.pack_into("<I", wire, 13344, command)
        struct.pack_into("<I", wire, 12, 2)
        deadline = time.monotonic() + 2
        while struct.unpack_from("<I", wire, 12)[0] != 3:
            if time.monotonic() >= deadline:
                raise RuntimeError("Combat HUD reply timed out")
            time.sleep(.001)
        assert struct.unpack_from("<I", wire, 20)[0] == success
        mask = wire[REPLY+4:REPLY+4+pixels]
        words = struct.iter_unpack("<H", wire[PIXELS:PIXELS+2*pixels])
        result = {i: value for i, (value,) in enumerate(words) if mask[i]}
        assert len(result) == struct.unpack_from("<I", wire, REPLY)[0]
        return result

    atlas = (game / "Sprites/SplIcons.spr").read_bytes()
    clip = (9, 11, 47, 55)
    extent = (clip[2]-clip[0]) * (clip[3]-clip[1])
    expected = {}
    struct.pack_into("<5I", wire, META, *clip, 3)
    for layer, (index, position) in enumerate(((1, (19, 24)), (2, (25, 20)), (222, (19, 23)))):
        pixels = frame(atlas, index)
        at = SOURCE + layer * RECORD
        struct.pack_into("<4I", wire, at, len(pixels), *position, 0)
        wire[at+16:at+16+len(pixels)] = pixels
        expected.update(sprite_stores(pixels, position, clip))
    assert expected and request(4, 1, extent) == expected
    struct.pack_into("<I", wire, SOURCE + 2 * RECORD, 16385)
    assert request(4, 0, extent) == expected
    print(f"Spell artwork and two overlays matched {len(expected)} independently decoded RGB565 pixels")

    encoded = frame(atlas, 1)
    width, height, ox, oy = struct.unpack_from("<IIii", encoded, 4)
    position = (10+ox, 11+oy)
    struct.pack_into("<4I", wire, SOURCE, len(encoded), *position, 1)
    wire[SOURCE+16:SOURCE+16+len(encoded)] = encoded
    for left, grayscale in ((9, True), (11, False)):
        clip = (left, 12, 11+width, 12+height)
        size = (clip[2]-clip[0]) * (clip[3]-clip[1])
        struct.pack_into("<5I", wire, META, *clip, 1)
        expected = sprite_stores(encoded, position, clip)
        if grayscale:
            for index, value in expected.items():
                gray = ((value >> 11) + ((value >> 6) & 31) + (value & 31)) // 3
                expected[index] = gray * 2113
        assert expected and request(4, 1, size) == expected
    print("Disabled spell tiles matched grayscale and horizontal-clip colour branches")

    artwork = [(i * 29) & 65535 for i in range(161 * 80)]
    struct.pack_into("<" + "H" * len(artwork), wire, SOURCE, *artwork)
    for split in (0, 1, 27, 79, 80):
        for mode, rows in enumerate((range(80), range(split, 80), range(0, split))):
            struct.pack_into("<8I", wire, META, 102, 30, 182, 110, split, mode, 200, 5300)
            expected = {}
            for row in rows:
                for x in range(80):
                    source_x = x + (81 if row < split else 0)
                    value = artwork[161 * row + source_x]
                    if value < 200 or value > 5300:
                        expected[row * 80 + x] = value
            assert request(5, 1, 6400) == expected
    struct.pack_into("<I", wire, META + 4 * 4, 81)
    assert request(5, 0, 6400) == expected
    print("15 health rail cases matched caps, gain, loss and inclusive color key")


if __name__ == "__main__":
    worker, game = map(Path, sys.argv[1:])
    with tempfile.TemporaryDirectory() as scratch, ExitStack() as stack:
        directory = Path(scratch)
        shutil.copyfile(game / "Bitmaps/Control Limit.bmp", directory / BITMAP)
        shutil.copy2(worker, directory / WORKER)
        start_worker(stack, directory)
        with (directory / CHANNEL).open("r+b") as stream, mmap.mmap(stream.fileno(), 0) as wire:
            exercise(wire, game)
