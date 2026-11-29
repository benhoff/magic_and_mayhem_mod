#!/usr/bin/env python3
"""Compare one live Control Limit copy with the host compositor."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess
import tempfile

from coverage_evidence import write_report
from drawing_api_session import BUILD
from drawing_copy_order import decode as decode_copy_order
from drawing_copy_records import producer_records
from drawing_storage_transitions import bind_producer, decode as decode_storage


ROOT = Path(__file__).resolve().parents[1]
BITMAP = b"bitmaps\\Control Limit.bmp\0"
IMMEDIATE = 0x4DE8A4


def one(items, description):
    values = list(items)
    if len(values) != 1:
        raise ValueError(f"Expected one {description}, found {len(values)}")
    return values[0]


def read_checked(path, digest):
    data = path.read_bytes()
    if sha256(data).hexdigest() != digest:
        raise ValueError(f"Capture bytes changed for {path.name}")
    return data


def packet(header, paint, copy):
    output = [1, copy[3], 0, 48, 22]
    create = [0, 0, *output, *([0] * 17)]
    fill = create.copy()
    fill[2] = 5
    fill[12:15] = [48, 22, 0x1234]
    copy = list(copy)
    copy[5:10] = [48, 22, 48, 0, 0]
    operations = [paint[0], (create, b""), (fill, b""), *paint[1:], (copy, b"")]
    result = bytearray(header)
    struct.pack_into("<I", result, 24, 1)
    for ordinal, (fields, payload) in enumerate(operations, 1):
        result.extend(struct.pack("<24I", 96 + len(payload), ordinal, *fields[2:]))
        result.extend(payload)
    return result


def crop(data, fields):
    width, height, x, y = fields[5], fields[6], fields[8], fields[9]
    if len(data) != width * height * 2 or x + 48 > width or y + 22 > height:
        raise ValueError("Copy footprint falls outside its original destination")
    return b"".join(data[2 * (row * width + x):2 * (row * width + x + 48)]
                    for row in range(y, y + 22))


def validate(experiment, compositor, asset):
    captured = experiment / "capture"
    launch = json.loads((experiment / "report.json").read_bytes())
    producers = launch["canvas_producers"]
    if not (launch["success"] and launch["sources_stable"]
            and launch["original_manifest_verified_before_after"]
            and launch["source_executable_sha256"] == BUILD
            and not launch["live_replacement"] and not producers["failures"]):
        raise ValueError("Expected a closed original-active capture of the pinned build")
    raw = read_checked(captured / producers["path"], producers["sha256"])
    if raw[:8] != b"MNMPRO01":
        raise ValueError("Expected the bounded V1 producer trace")
    records = producer_records(raw)
    bitmap = one((r for r, data in records if r[2] == 20 and data == BITMAP), "Control Limit bitmap")
    source = bitmap[3]
    copy = one((r for r, _ in records if r[2] == 6 and r[4] == source), "Control Limit copy")
    if (copy[22] != IMMEDIATE or copy[10:15] != (0, 0, 48, 22, 31)
            or bitmap[22] != 0x4DE702):
        raise ValueError("Control Limit immediate copy shape or caller changed")
    paint = [(r, data) for r, data in records[:copy[1] - 1]
             if r[3] == source and r[2] not in (3, 10)]
    if [r[2] for r, _ in paint] != [1, 5, 20, 8, 8, 8, 8]:
        raise ValueError("Control Limit surface has a different writer history")

    order = decode_copy_order((captured / "copy-order-0000.bin").read_bytes())
    entry = one((e for e in order["entries"] if e["source"] == source), "copy entry")
    returned = one((e for e in order["returns"] if e["request"] == entry["request"]), "copy return")
    if (entry["tag"] != 8 or entry["caller_rva"] + 0x400000 != IMMEDIATE
            or entry["destination"] != copy[3] or entry["destination_position"] != list(copy[8:10])
            or entry["source_rectangle"] != list(copy[10:14]) or entry["raw_key"] != copy[14]
            or entry["producer_prefix"] != copy[1] - 1 or entry["active_requests"] != 1
            or returned["producer_return_sequence"] != copy[1]):
        raise ValueError("Copy entry and return do not bracket the selected producer record")
    storage = decode_storage((captured / "canvas-storage-transitions-0000.bin").read_bytes())
    bind_producer(storage, records)
    events = [e for e in storage["events"] if e["canvas"] == source]
    lock = one((e for e in events if e["tag"] == 2 and e["phase"] == 2), "source Lock return")
    if (not storage["closed"] or not lock["returned_address"] or lock["thread"] != entry["owner"]
            or lock["producer_prefix"] >= paint[-4][0][1]
            or any(lock["ordinal"] < e["ordinal"] and e["producer_prefix"] <= returned["producer_prefix"]
                   for e in events)):
        raise ValueError("Source wrapper generation changed before the copy returned")

    checkpoints = {c["sequence"]: c for c in producers["checkpoints"]}
    tile = checkpoints[entry["producer_prefix"]]
    destination = checkpoints[copy[1] + 1]
    if (tile["canvas"], tile["reason"], destination["canvas"], destination["reason"]) != (source, 1, copy[3], 5):
        raise ValueError("Missing copy source or destination checkpoint")
    tile_bytes = read_checked(captured / tile["path"], tile["sha256"])
    output_bytes = crop(read_checked(captured / destination["path"], destination["sha256"]), copy)
    key_words = sum(word == (copy[14],) for word in struct.iter_unpack("<H", tile_bytes))
    if key_words:
        raise ValueError("This destination comparison requires an entirely copied footprint")

    with tempfile.TemporaryDirectory(prefix="ui-live-") as temporary:
        root = Path(temporary)
        artwork = root / "assets" / "bitmaps"
        artwork.mkdir(parents=True)
        artwork_bytes = asset.read_bytes()
        (artwork / "Control Limit.bmp").write_bytes(artwork_bytes)
        request = packet(raw[:64], paint, copy)
        (root / "input.bin").write_bytes(request)
        subprocess.run([compositor.resolve(), root / "input.bin", root / "assets", root / "output"], check=True)
        if ((root / "output/ui-surface.565").read_bytes() != tile_bytes
                or (root / "output/ui-output.565").read_bytes() != output_bytes):
            raise ValueError("Native composition differs from the live copy checkpoints")

    return dict(
        schema=1, success=True, original_game_executed=True, original_sha256=BUILD,
        original_work_bypassed=False, original_pixels_used_as_native_inputs=False,
        original_manifest_verified_before_after=True, pixels_compared=len(tile_bytes) // 2,
        capture_sources=launch["sources"], producer_sha256=producers["sha256"],
        storage_sha256=storage["journal_sha256"], copy_order_sha256=order["journal_sha256"],
        asset_sha256=sha256(artwork_bytes).hexdigest(), packet_sha256=sha256(request).hexdigest(),
        compositor_sha256=sha256(compositor.read_bytes()).hexdigest(),
        source_checkpoint=tile, destination_checkpoint=destination,
        destination_crop_sha256=sha256(output_bytes).hexdigest(),
        source_generation=source, source_lock_epoch=lock["lock_return_epoch"],
        final_glyph_sequence=paint[-1][0][1], copy_entry=entry, copy_return=returned,
        transparent_source_pixels=key_words, copy_route="immediate_keyed",
        physical_ownership_proved=False, deferred_execution_observed=False,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("experiment", type=Path)
    parser.add_argument("compositor", type=Path)
    parser.add_argument("asset", type=Path)
    parser.add_argument("--report", required=True, type=Path)
    args = parser.parse_args()
    if args.report.exists():
        parser.error("Refusing to overwrite evidence")
    result = validate(args.experiment, args.compositor, args.asset)
    result["sources"] = {
        str(Path(__file__).resolve().relative_to(ROOT)): sha256(Path(__file__).read_bytes()).hexdigest()
    }
    write_report(ROOT, args.report, (json.dumps(result, indent=2) + "\n").encode())
    print(json.dumps({"copy_route": result["copy_route"], "pixels_compared": result["pixels_compared"]}))


if __name__ == "__main__":
    main()
