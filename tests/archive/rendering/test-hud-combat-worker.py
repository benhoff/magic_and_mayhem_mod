#!/usr/bin/env python3
"""Exercise the HUD worker with independent expected pixel and span fixtures."""
from array import array
from contextlib import ExitStack
from pathlib import Path
import mmap
import shutil
import struct
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from control_limit_launch import BITMAP, CHANNEL, SIZE, WORKER, start_worker

META = 397916
SOURCE = META + 32 + 112
RECORD = 16 + 16384
REPLY = SOURCE + 3 * RECORD
PIXELS = REPLY + 4 + 128 * 128
EXTRA_RECORD = 16 + 1024
DISPLAY_WORDS = 800 * 600
DISPLAY_DATA = 786628 + 32
EXTRA = DISPLAY_DATA - 32 - 128 * EXTRA_RECORD
PALETTES = EXTRA - 3 * 512
EXTRA_COUNT = PALETTES - (4 + 16 + 56)
CARD_EDGE = DISPLAY_DATA + 2 * DISPLAY_WORDS
CARD_REPLY = 13344 + 32 + 2904
COPY_META = CARD_EDGE + 9 * 4 + 64 * (96 + 1024 + 272)
COPY_SOURCE = COPY_META + 24 + 8 * 6 * 10
COPY_RUNS = COPY_SOURCE + 2 * 600 * 192
PROGRESS_STATS = COPY_RUNS + 6 * 16384
FADE_LAYOUT = PROGRESS_STATS + 3 * 10 * 4


def frame(atlas, index, indexed=False):
    _, version, count, palettes = struct.unpack_from("<4I", atlas, 4)
    assert version == 4 and index < count and palettes == indexed
    table = 24 + 768 * palettes
    start = table + 4 * count + struct.unpack_from("<I", atlas, table + 4 * index)[0]
    size, = struct.unpack_from("<I", atlas, start)
    blob = bytearray(atlas[start:start + size])
    struct.pack_into("<I", blob, 28, 0)
    return blob


def sprite_stores(encoded, anchor, clip, palette=None):
    width, height, ox, oy = struct.unpack_from("<IIii", encoded, 4)
    left, top, right, bottom = clip
    result = {}
    step = 1 if palette else 2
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
                    value = palette[encoded[pixel+j]] if palette else struct.unpack_from("<H", encoded, pixel+2*j)[0]
                    result[(y-top)*(right-left)+px-left] = value
            pixel += step * run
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
        if not pixels:
            return {}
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
    markers = (game / "Sprites/markers.spr").read_bytes()

    def extra_frames(frames, clip, result):
        struct.pack_into("<I", wire, EXTRA_COUNT, len(frames))
        for index, (digit, position) in enumerate(frames):
            encoded = frame(markers, digit)
            at = EXTRA + index * EXTRA_RECORD
            struct.pack_into("<IiiI", wire, at, len(encoded), *position, 0)
            wire[at+16:at+16+len(encoded)] = encoded
            result.update(sprite_stores(encoded, position, clip))

    with_badge = expected.copy()
    extra_frames(((17, (34, 19)), (18, (39, 19))), clip, with_badge)
    assert with_badge != expected and request(4, 1, extent) == with_badge
    struct.pack_into("<I", wire, EXTRA_COUNT, 11)
    assert request(4, 0, extent) == with_badge
    struct.pack_into("<I", wire, EXTRA_COUNT, 0)
    assert request(4, 1, extent) == expected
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

    clip = (82, 10, 202, 138)
    extent = (clip[2]-clip[0]) * (clip[3]-clip[1])
    struct.pack_into("<5I", wire, META, *clip, 0)
    expected = {}
    sequence = [(16 + i % 10, (90 + i % 45, 30 + i % 4)) for i in range(128)]
    extra_frames(sequence, clip, expected)
    assert expected and request(7, 1, extent) == expected
    struct.pack_into("<I", wire, EXTRA_COUNT, 129)
    assert request(7, 0, extent) == expected
    struct.pack_into("<I", wire, EXTRA_COUNT, 128)
    struct.pack_into("<I", wire, EXTRA + 127 * EXTRA_RECORD + 12, 4)
    assert request(7, 0, extent) == expected
    print("Ordered badge and 128-fragment mana patches matched, with invalid tails refused atomically")

    expected = {}
    record = 0
    bands = zip(("manayellow", "manadullyellow", "manablack"), (range(12, 39), range(39, 82), range(82, 107)))
    for band, (name, indices) in enumerate(bands):
        atlas = (game / f"Sprites/{name}.spr").read_bytes()
        palette = [(i * 139 + band * 1597) & 65535 for i in range(256)]
        struct.pack_into("<256H", wire, PALETTES + band * 512, *palette)
        for index in indices:
            encoded = frame(atlas, index, indexed=True)
            at = EXTRA + record * EXTRA_RECORD
            struct.pack_into("<IiiI", wire, at, len(encoded), 82, 10, band + 1)
            wire[at+16:at+16+len(encoded)] = encoded
            expected.update(sprite_stores(encoded, (82, 10), clip, palette))
            record += 1
    struct.pack_into("<I", wire, EXTRA_COUNT, record)
    assert expected and request(7, 1, extent) == expected
    print(f"Three installed indexed mana bands matched {len(expected)} RGB565 pixels")


    pixels = array("H", ((i * 7919 + 0x471c) & 65535 for i in range(DISPLAY_WORDS)))
    assert sys.byteorder == "little"
    wire[DISPLAY_DATA:DISPLAY_DATA + 2 * DISPLAY_WORDS] = pixels.tobytes()
    struct.pack_into("<2I", wire, FADE_LAYOUT, DISPLAY_WORDS, 0)
    prior = wire[DISPLAY_DATA-32:DISPLAY_DATA]
    for _ in range(6):
        pixels = array("H", ((word >> 1) & 0x7bef for word in pixels))
        request(8, 1, extent)
        assert wire[DISPLAY_DATA:DISPLAY_DATA + 2 * DISPLAY_WORDS] == pixels.tobytes()
        assert wire[DISPLAY_DATA-32:DISPLAY_DATA] == prior
    print("Six full display fades matched over 2,880,000 RGB565 words")
    for width, height, stride, rgb555 in ((640, 480, 644, 1), (797, 36, 801, 0)):
        word_count = (width & ~1) * height
        span = array("H", ((i * 9973 + 0xac70) & 65535 for i in range(stride * height)))
        wire[DISPLAY_DATA:DISPLAY_DATA + 2 * len(span)] = span.tobytes()
        struct.pack_into("<2I", wire, FADE_LAYOUT, word_count, rgb555)
        request(8, 1, extent)
        mask = 0x7def if rgb555 else 0x7bef
        for index in range(0, word_count, 2):
            pair = span[index] | (span[index+1] << 16)
            expected_pair = (pair >> 1) & (mask | (mask << 16))
            span[index] = expected_pair & 65535
            span[index+1] = expected_pair >> 16
        assert wire[DISPLAY_DATA:DISPLAY_DATA + 2 * len(span)] == span.tobytes()
    for words, rgb555 in ((0, 0), (3, 0), (DISPLAY_WORDS+2, 0), (DISPLAY_WORDS, 2)):
        struct.pack_into("<2I", wire, FADE_LAYOUT, words, rgb555)
        request(8, 0, extent)
    print("Padded RGB555 and odd-width RGB565 fades matched, with four invalid layouts refused")

    struct.pack_into("<3I", wire, CARD_EDGE, 1, 57, 0)
    request(6, 1, 0)
    fill = 0x5ac0
    washed = ((fill >> 1) & 0x7bef) | 0x8410
    expected = array("H", (washed if 78 <= x < 80 and 48 <= y < 72 else fill
                           for y in range(100) for x in range(400)))
    assert wire[CARD_REPLY:CARD_REPLY + 2 * len(expected)] == expected.tobytes()
    struct.pack_into("<3I", wire, CARD_EDGE, 1, 378, 0)
    request(6, 0, 0)
    assert wire[CARD_REPLY:CARD_REPLY + 2 * len(expected)] == expected.tobytes()
    print("Alternate Chat Console fill and advanced cursor matched all 40,000 RGB565 words")

    def copy_request(width, height, keyed, low, high, source, success=1):
        struct.pack_into("<5I", wire, COPY_META, width, height, keyed, low, high)
        wire[COPY_SOURCE:COPY_SOURCE + 2 * len(source)] = array("H", source).tobytes()
        request(9, success, 0)
        if success:
            count, = struct.unpack_from("<I", wire, COPY_META + 20)
            return list(struct.iter_unpack("<3H", wire[COPY_RUNS:COPY_RUNS + 6 * count]))

    values = [0, 1, 3, 5, 2, 7, 9, 3, 2, 1, 9, 0, 5, 0, 5]
    assert copy_request(5, 3, 1, 1, 3, values) == [
        (0, 0, 1), (0, 3, 1), (1, 0, 2), (2, 0, 5)
    ]
    assert copy_request(5, 3, 0, 0, 0, values) == [(row, 0, 5) for row in range(3)]
    assert copy_request(5, 3, 1, 0, 65535, values) == []
    copy_request(601, 1, 0, 0, 0, [], 0)
    copy_request(5, 3, 1, 8, 2, values, 0)
    copy_request(600, 192, 1, 0, 0, [0, 1] * (300 * 192), 0)
    assert FADE_LAYOUT + 8 == SIZE
    print("Keyed spans, opaque rows, transparent rectangles and invalid HUD copy inputs matched")


if __name__ == "__main__":
    worker, game = map(Path, sys.argv[1:])
    with tempfile.TemporaryDirectory() as scratch, ExitStack() as stack:
        directory = Path(scratch)
        shutil.copyfile(game / "Bitmaps/Control Limit.bmp", directory / BITMAP)
        shutil.copy2(worker, directory / WORKER)
        start_worker(stack, directory)
        with (directory / CHANNEL).open("r+b") as stream, mmap.mmap(stream.fileno(), 0) as wire:
            exercise(wire, game)
