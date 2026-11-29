#!/usr/bin/env python3
"""Exercise the sparse portrait reply with the installed marker atlas."""
from contextlib import ExitStack
from pathlib import Path
import mmap
import shutil
import struct
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
from control_limit_launch import BITMAP, CHANNEL, WORKER, start_worker

COMMAND, META, FRAMES, REPLY = 13344, 391096, 391160, 395320
RECORD = 1040
EXPECTED_CLIP = (84, 0, 200, 141)
ANCHORS = ((120, 40), (164, 40), (120, 98), (164, 98))


def frames_from_atlas(atlas):
    assert struct.unpack_from("<5I", atlas) == (0x00525053, 15832, 4, 38, 0)
    frames = []
    for entry in struct.unpack_from("<4I", atlas, 24):
        start = 24 + 38 * 4 + entry
        size, = struct.unpack_from("<I", atlas, start)
        frame = bytearray(atlas[start:start + size])
        struct.pack_into("<I", frame, 28, 0)
        frames.append(frame)
    return frames


def expected_stores(frames, anchors, clip):
    left, top, right, bottom = clip
    stores = {}
    for frame, (anchor_x, anchor_y) in zip(frames, anchors, strict=True):
        origin_x, origin_y = struct.unpack_from("<2I", frame, 12)
        rows = [struct.unpack_from("<2I", frame, 40 + 8 * y) for y in range(9)]
        delta_end = [delta for delta, _ in rows[1:]] + [rows[0][1]]
        for y, ((delta, pixel), end) in enumerate(zip(rows, delta_end, strict=True)):
            px, py = anchor_x - origin_x, anchor_y - origin_y + y
            spans = frame[delta:end]
            if len(spans) % 2:
                spans.append(0)
            for skip, count in struct.iter_unpack("BB", spans):
                px += skip
                for value, in struct.iter_unpack("<H", frame[pixel:pixel + 2 * count]):
                    if left <= px < right and top <= py < bottom:
                        stores[py * 65536 + px] = value
                    px += 1
                pixel += count * 2
    return sorted(stores.items())


def run(worker, game):
    frames = frames_from_atlas((game / "Sprites" / "markers.spr").read_bytes())
    with tempfile.TemporaryDirectory() as scratch, ExitStack() as stack:
        directory = Path(scratch)
        shutil.copyfile(game / "Bitmaps" / "Control Limit.bmp", directory / BITMAP)
        shutil.copy2(worker, directory / WORKER)
        start_worker(stack, directory)
        with (directory / CHANNEL).open("r+b") as stream, mmap.mmap(stream.fileno(), 0) as wire:
            def request(accepted):
                struct.pack_into("<I", wire, COMMAND, 3)
                struct.pack_into("<I", wire, 12, 2)
                deadline = time.monotonic() + 2
                while struct.unpack_from("<I", wire, 12)[0] != 3:
                    if time.monotonic() > deadline:
                        raise RuntimeError("Portrait worker reply exceeded its deadline")
                    time.sleep(.001)
                assert struct.unpack_from("<I", wire, 20)[0] == accepted
                count, = struct.unpack_from("<I", wire, REPLY)
                return list(struct.iter_unpack("<2I", wire[REPLY + 4:REPLY + 4 + count * 8]))

            overlap = ((120, 40), (128, 40), (120, 48), (128, 48))
            cases = ((EXPECTED_CLIP, ANCHORS, 180), ((123, 42, 158, 97), ANCHORS, 16),
                     (EXPECTED_CLIP, overlap, 72), ((0, 0, 1, 1), ANCHORS, 0))
            counts = []
            for clip, anchors, count in cases:
                struct.pack_into("<4I", wire, META, *clip)
                for i, (frame, (x, y)) in enumerate(zip(frames, anchors, strict=True)):
                    at = FRAMES + i * RECORD
                    struct.pack_into("<4I", wire, at, len(frame), x, y, 0)
                    wire[at + 16:at + 16 + len(frame)] = frame
                expected = expected_stores(frames, anchors, clip)
                assert len(expected) == count, len(expected)
                assert request(1) == expected
                counts.append(len(expected))

            # A refused request must leave the last reply unchanged.
            struct.pack_into("<4I", wire, META, *EXPECTED_CLIP)
            prior = request(1)
            for at, value in ((FRAMES, 1025), (FRAMES + 16 + 12, 1), (META + 8, 84)):
                old, = struct.unpack_from("<I", wire, at)
                struct.pack_into("<I", wire, at, value)
                assert request(0) == prior
                struct.pack_into("<I", wire, at, old)
    print(f"Portrait worker matched base, clipped, overlapping and empty draws {counts}, refused three invalid inputs")


if __name__ == "__main__":
    run(Path(sys.argv[1]), Path(sys.argv[2]))
