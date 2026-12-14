#!/usr/bin/env python3
"""Publish a retained Control Limit request into an authored native frame."""
import argparse
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import struct
import subprocess
import tempfile
from zipfile import ZipFile

from coverage_evidence import Reader, write_report
from drawing_copy_records import producer_records

ROOT = Path(__file__).resolve().parents[1]
LIVE = "research/runtime/native-ui-surface-live-quick-battle-20261129.json"
BUNDLE = "research/runtime/native-ui-surface-live-quick-battle-inputs-20261129.bin"
API = "research/runtime/drawing-api-expanded-quick-battle-20261011.json"


def digest(data):
    return sha256(data).hexdigest()


def checked(data, expected, label):
    if digest(data) != expected:
        raise ValueError(f"Retained {label} changed")
    return data


def verify_unlock(report):
    outcomes = [row for row in report["api"]["outcomes"] if row["site"] == 0x4DE79E]
    intervals = [row for row in report["api_resources"]["closed_or_unresolved_intervals"]
                 if row["end_site"] == 0x4DE79E]
    if (not report["success"] or not report["api"]["journal_integrity"]
            or len(outcomes) != 1 or outcomes[0]["eax"] != 0 or outcomes[0]["count"] != 1
            or len(intervals) != 1):
        raise ValueError("The retained Control Limit Unlock was not a unique success")
    lock = intervals[0]
    descriptor = lock["descriptor"]
    if (lock["state"] != "closed client interval" or lock["kind"] != "CPU"
            or lock["begin_call"] >= lock["end_call"] or lock["thread"] != lock["end_thread"]
            or descriptor[2:5] != [22, 48, 96] or not lock["pointer"]
            or descriptor[9] != lock["pointer"] or descriptor[21:25] != [16, 0xF800, 0x07E0, 31]):
        raise ValueError("Unexpected retained Control Limit CPU lease")
    return dict(hresult=0, width=48, height=22, pitch=96, lock_call=lock["begin_call"],
                unlock_call=lock["end_call"], source_generation=lock["generation"])


def test(compositor):
    with Reader(ROOT) as evidence:
        inputs = {path: evidence.read_bytes(ROOT / path) for path in (LIVE, BUNDLE, API)}
    observed = json.loads(inputs[LIVE])
    unlock_report = json.loads(inputs[API])
    if (not observed["success"] or observed["copy_route"] != "immediate_keyed"
            or unlock_report["api"]["original_sha256"] != observed["original_sha256"]):
        raise ValueError("The producer trace and Unlock trace must identify the pinned No-CD build")
    unlock = verify_unlock(unlock_report)
    with ZipFile(BytesIO(inputs[BUNDLE])) as bundle:
        raw = checked(bundle.read("capture/canvas-producers.bin"), observed["producer_sha256"], "producer stream")
        artwork = checked(bundle.read("Bitmaps/Control Limit.bmp"), observed["asset_sha256"], "bitmap")
        source = observed["source_checkpoint"]
        target = observed["destination_checkpoint"]
        tile = checked(bundle.read("capture/" + source["path"]), source["sha256"], "tile oracle")
        original = checked(bundle.read("capture/" + target["path"]), target["sha256"], "copy oracle")
    records = producer_records(raw)
    sequence = observed["copy_return"]["producer_return_sequence"]
    copy, data = records[sequence - 1]
    paint = [(fields, payload) for fields, payload in records[:sequence - 1]
             if fields[3] == source["canvas"] and fields[2] not in (3, 10)]
    if (data or [r[0][2] for r in paint] != [1, 5, 20, 8, 8, 8, 8]
            or copy[1:5] != (sequence, 6, target["canvas"], source["canvas"])
            or copy[10:15] != (0, 0, 48, 22, 31)):
        raise ValueError("The retained request does not describe the selected tile copy")
    width, height = copy[5:7]
    x, y = copy[8:10]
    if (width, height, x, y) != (800, 600, 714, 442) or len(original) != width * height * 2:
        raise ValueError("Unexpected live copy destination")

    request = bytearray(raw[:64])
    struct.pack_into("<I", request, 24, 1)
    destination = (0, 0, 1, copy[3], 0, width, height, *([0] * 17))
    for ordinal, (fields, payload) in enumerate([paint[0], (destination, b""), *paint[1:], (copy, b"")], 1):
        request.extend(struct.pack("<24I", len(payload) + 96, ordinal, *fields[2:]))
        request.extend(payload)

    background = bytearray(width * height * 2)
    for coordinate in range(width * height):
        struct.pack_into("<H", background, coordinate * 2, (coordinate * 31 + 12345) & 0xffff)
    expected = background.copy()
    copied = 0
    for row in range(22):
        for column in range(48):
            at = 2 * ((y + row) * width + x + column)
            word = struct.unpack_from("<H", tile, 2 * (row * 48 + column))[0]
            if word != 31:
                if struct.unpack_from("<H", original, at)[0] != word:
                    raise ValueError("The original tile and its destination oracle disagree")
                struct.pack_into("<H", expected, at, word)
                copied += 1

    with tempfile.TemporaryDirectory(prefix="ui-owned-destination-") as temporary:
        root = Path(temporary)
        (root / "assets" / "bitmaps").mkdir(parents=True)
        (root / "assets" / "bitmaps" / "Control Limit.bmp").write_bytes(artwork)
        (root / "request.bin").write_bytes(request)
        (root / "initial.565").write_bytes(background)
        subprocess.run([compositor.resolve(), root / "request.bin", root / "assets",
                        root / "output", "--onto", root / "initial.565",
                        str(copy[3]), str(width), str(height)], check=True)
        result = (root / "output" / "ui-output.565").read_bytes()
    if result != expected:
        raise ValueError("Native publication differs from the complete expected frame")
    return dict(schema=1, success=True, copied_words=copied, preserved_words=width * height - copied,
                request_sha256=digest(request), output_sha256=digest(result),
                compositor_sha256=digest(compositor.read_bytes()), unlock=unlock,
                unlock_and_copy_same_run=False, original_pixels_used_as_native_inputs=False,
                live_publication=False, inputs={name: digest(data) for name, data in inputs.items()})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("compositor", type=Path)
    parser.add_argument("--report", type=Path)
    args = parser.parse_args()
    result = test(args.compositor)
    if args.report:
        write_report(ROOT, args.report, (json.dumps(result, indent=2) + "\n").encode())
    print(json.dumps(result))


if __name__ == "__main__":
    main()
