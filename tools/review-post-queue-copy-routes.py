#!/usr/bin/env python3
"""Resolve copied timing labels against the observed PE32 call targets."""
import argparse
from collections import Counter
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from coverage_evidence import Reader, write_report

ROOT = Path(__file__).resolve().parents[1]
PROFILE = "research/runtime/post-queue-profile-detail-20261127.json"
LIVE_INPUTS = "research/runtime/native-ui-surface-live-quick-battle-inputs-20261129.bin"
ROUTES = {
    0x58D5B0: "deferred_enqueue",
    0x58C140: "immediate_keyed",
    0x58BF40: "immediate_opaque",
}
WRAPPERS = ("463d70", "4d9770", "4de860")


def call_target(image, address, instruction):
    pe_offset = struct.unpack_from("<I", image, 60)[0]
    if image[pe_offset:pe_offset + 4] != b"PE\0\0":
        raise ValueError("Missing PE image signature")
    sections, optional_size = struct.unpack_from("<H12xH", image, pe_offset + 6)
    optional = pe_offset + 24
    image_base = struct.unpack_from("<I", image, optional + 28)[0]
    rva = address - image_base
    for at in range(optional + optional_size, optional + optional_size + sections * 40, 40):
        virtual, size, raw = struct.unpack_from("<III", image, at + 12)
        if virtual <= rva and rva + len(instruction) <= virtual + size:
            offset = raw + rva - virtual
            if len(instruction) != 5 or instruction[0] != 0xE8 or image[offset:offset + 5] != instruction:
                raise ValueError(f"Pinned call bytes differ at {address:#x}")
            return address + 5 + struct.unpack_from("<i", instruction, 1)[0]
    raise ValueError(f"Call site is outside the pinned image at {address:#x}")


def review():
    with Reader(ROOT) as evidence:
        profile_bytes = evidence.read_bytes(ROOT / PROFILE)
        profile = json.loads(profile_bytes)
        if not profile["success"] or not profile["original_game_executed"]:
            raise ValueError("The timing profile did not finish the original game observation")
        artifacts = {}
        for name in ("event-map", "post-queue-trace"):
            reference = profile["artifacts"][name]
            raw = evidence.read_bytes(ROOT / reference["record"])
            if len(raw) != reference["bytes"] or sha256(raw).hexdigest() != reference["sha256"]:
                raise ValueError(f"Timing input changed for {name}")
            artifacts[name] = raw
        bundle = evidence.read_bytes(ROOT / LIVE_INPUTS)
    with ZipFile(BytesIO(bundle)) as archive:
        image = archive.read("bin/Chaos.exe")
        manifest = json.loads(archive.read("manifest.json"))
    if manifest["source_sha256"] != profile["original_sha256"] or sha256(image).hexdigest() != manifest["staged_sha256"]:
        raise ValueError("Timing and independent live capture images disagree")

    sites = json.loads(artifacts["event-map"])["sites"]
    trace = artifacts["post-queue-trace"]
    magic, count, failed, dropped, _, _, _ = struct.unpack_from("<8s6I", trace)
    if magic != b"MMNPQT01" or failed or dropped or not 0 < count <= 32768 or len(trace) != 32 + count * 24:
        raise ValueError("Invalid timing trace envelope")
    marker_counts = Counter(row[1] for row in struct.iter_unpack("<IIQQ", trace[32:]))
    results = {}
    for wrapper in WRAPPERS:
        results[wrapper] = {}
        for label in ("register", "defer", "copy"):
            key = f"copy_{wrapper}_{label}"
            site = sites[key]
            address = int(site["site"], 16)
            target = call_target(image, address, bytes.fromhex(site["bytes"]))
            if target != int(site["target"], 16) or target not in ROUTES:
                raise ValueError(f"Unexpected call target at {address:#x}")
            result = results[wrapper]
            route = ROUTES[target]
            if route in result:
                raise ValueError(f"Duplicate route at {address:#x}")
            result[route] = dict(
                site=site["site"], target=site["target"], marker=site["id"], original_label=key,
                raw_markers=marker_counts[site["id"]], analyzed_calls=profile["timing"]["spans"][key]["calls"],
            )
    return dict(
        schema=1, success=True, original_game_reexecuted=False, original_sha256=profile["original_sha256"],
        sources={"tools/review-post-queue-copy-routes.py": sha256(Path(__file__).read_bytes()).hexdigest()},
        profile=dict(path=PROFILE, sha256=sha256(profile_bytes).hexdigest()),
        inputs={name: sha256(raw).hexdigest() for name, raw in artifacts.items()},
        pinned_image_sha256=sha256(image).hexdigest(), results=results,
        generic_drain_raw_markers=marker_counts[24],
        generic_drain_analyzed_calls=profile["timing"]["spans"]["deferred_copy_drain"]["calls"],
        deferred_tile_lifetime_proved=False,
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--report", required=True, type=Path)
    args = parser.parse_args()
    if args.report.exists():
        parser.error("Refusing to overwrite evidence")
    result = review()
    write_report(ROOT, args.report, (json.dumps(result, indent=2) + "\n").encode())
    print(json.dumps(result["results"]["4de860"]))


if __name__ == "__main__":
    main()
