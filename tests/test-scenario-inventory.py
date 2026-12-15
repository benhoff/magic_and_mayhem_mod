#!/usr/bin/env python3
"""Independent verification of mnm-scenario-inspect against synthetic and installed assets."""

from __future__ import annotations

import argparse
import collections
import glob
import json
import os
import struct
import subprocess
import sys
import tempfile


def run_inspect(binary: str, *args: str) -> tuple[int, str, str]:
    proc = subprocess.run([binary, *args], capture_output=True, text=True, check=False)
    return proc.returncode, proc.stdout, proc.stderr


def test_synthetic(binary: str) -> None:
    with tempfile.TemporaryDirectory(prefix="mnm-scenario-test-") as tmp:
        realms = os.path.join(tmp, "Realms", "Celtic")
        forest = os.path.join(realms, "Forest")
        os.makedirs(forest, exist_ok=True)

        script_text = (
            "[EVENT_1]\n"
            "COMMENT = Spawn redcap\n"
            "Valid = True\n"
            "EventType = DEPLOYMENT\n"
            "DeployedCharacter = Redcap1\n"
            "DeploymentLocation = Area One\n"
            "CreatureType = 10\n"
            "Temporay = True\n"
            "\n"
            "[EVENT_2]\n"
            "Valid = True\n"
            "EventType = DIALOGUE\n"
            "Complete1 = 1\n"
            "SpeechLocation = Missing Area\n"
            "Speech = Line one\n"
            "Line two\n"
        )
        with open(os.path.join(realms, "CelticScript1.CFG"), "wb") as fh:
            fh.write(script_text.encode("latin-1"))

        realm_text = (
            "[REGION1]\n"
            "Name = Synthetic Forest\n"
            "Path = Realms\\Celtic\\Forest\n"
            "SectionPreFix = CFsec\n"
            "MapSize = (2,2)\n"
            "WaterLevel = 1\n"
            "Army_0 = Cornelius,0,X,E\n"
            "Army_1 = Wandering,3,E,X\n"
        )
        with open(os.path.join(realms, "Celtic.cfg"), "wb") as fh:
            fh.write(realm_text.encode("latin-1"))

        # Write 1 MPS with 2 records (kind 4 creature + kind 6 Place of Power)
        mps_bytes = bytearray(struct.pack("<4I", 0x0053504D, 16 + 2 * 16, 1, 2))
        mps_bytes += struct.pack("<10i", 3, 4, 2, 4, 10, 50, 0, 15, 0, 0)
        mps_bytes += struct.pack("<10i", 8, 9, 2, 6, 0, 100, 0, 0, 0, 0)
        with open(os.path.join(forest, "CFsec01.mps"), "wb") as fh:
            fh.write(mps_bytes)

        # Write 1 EVT with "Area One"
        evt_bytes = bytearray(struct.pack("<4I", 0x00545645, 16 + 16, 1, 1))
        evt_bytes += struct.pack("<6i", 1, 2, 0, 5, 6, 2)
        name = b"Area One" + b"\x00" * (48 - len(b"Area One"))
        evt_bytes += name
        with open(os.path.join(forest, "CFsec01.evt"), "wb") as fh:
            fh.write(evt_bytes)

        rc, out, err = run_inspect(binary, "script", tmp, "Realms/Celtic/CelticScript1.CFG")
        assert rc == 0, f"script inspect failed: {err}"
        js = json.loads(out)
        assert js["event_count"] == 2
        assert js["event_types"] == {"DEPLOYMENT": 1, "DIALOGUE": 1}
        assert js["events"][1]["speech"] == "Line one\nLine two"
        assert len(js["diagnostics"]) == 1 and js["diagnostics"][0]["code"] == "typo_key_alias"

        rc, out, err = run_inspect(binary, "realm", tmp, "Realms/Celtic/Celtic.cfg")
        assert rc == 0, f"realm inspect failed: {err}"
        jr = json.loads(out)
        assert jr["region_count"] == 1
        assert len(jr["regions"][0]["armies"]) == 2
        assert jr["regions"][0]["armies"][0]["relations"] == "XE"

        rc, out, err = run_inspect(binary, "inventory", tmp)
        assert rc == 0, f"inventory inspect failed: {err}"
        ji = json.loads(out)
        assert ji["mps"]["file_count"] == 1
        assert ji["mps"]["record_count"] == 2
        assert ji["mps"]["creatures"] == 1
        assert ji["mps"]["places_of_power"] == 1
        assert ji["evt"]["file_count"] == 1
        assert ji["evt"]["area_count"] == 1
        assert ji["scripts"]["location_ref_count"] == 2
        assert ji["scripts"]["resolved_location_ref_count"] == 1
        assert len(ji["scripts"]["unresolved_locations"]) == 1
        assert ji["scripts"]["unresolved_locations"][0]["location"] == "Missing Area"

        # Invalid/missing file must fail cleanly with status 2.
        rc, _, _ = run_inspect(binary, "script", tmp, "Realms/Celtic/DoesNotExist.CFG")
        assert rc == 2, f"expected exit 2 for missing script, got {rc}"


def independent_installed_inventory(install_root: str) -> dict:
    realms_root = os.path.join(install_root, "Realms")
    mps_files = sorted(glob.glob(os.path.join(realms_root, "**", "*.mps"), recursive=True))
    evt_files = sorted(glob.glob(os.path.join(realms_root, "**", "*.evt"), recursive=True))
    script_files = sorted(glob.glob(os.path.join(realms_root, "*", "*Script*.[Cc][Ff][Gg]")))

    mps_kinds = collections.Counter()
    creature_ids = set()
    artifact_ids = set()
    for p in mps_files:
        data = open(p, "rb").read()
        cnt = struct.unpack_from("<I", data, 12)[0]
        for i in range(cnt):
            vals = struct.unpack_from("<10i", data, 16 + i * 40)
            mps_kinds[vals[3]] += 1
            if vals[3] == 4:
                creature_ids.add(vals[4])
            elif vals[3] == 5:
                artifact_ids.add(vals[4])

    evt_areas = 0
    evt_names_ci = set()
    evt_names_exact = set()
    for p in evt_files:
        data = open(p, "rb").read()
        cnt = struct.unpack_from("<I", data, 12)[0]
        evt_areas += cnt
        for i in range(cnt):
            raw = data[16 + i * 72 + 24 : 16 + i * 72 + 72]
            name = raw.split(b"\x00", 1)[0].decode("latin-1")
            evt_names_exact.add(name)
            evt_names_ci.add(name.strip().lower())

    loc_keys = {
        "deploymentlocation",
        "triggerlocation",
        "traptargetlocation",
        "sourcelocation",
        "speechlocation",
        "destinationlocation",
        "dependentlocation",
        "portallocation",
        "artefactlocation",
        "changedlocation",
    }
    total_events = 0
    total_loc_refs = 0
    resolved_loc_refs = 0
    for p in script_files:
        text = open(p, "rb").read().decode("latin-1")
        for line in text.splitlines():
            s = line.strip()
            if not s or s.startswith(";"):
                continue
            if s.startswith("[") and s.endswith("]"):
                total_events += 1
            elif "=" in s:
                k, v = s.split("=", 1)
                kl = k.strip().lower()
                vs = v.strip()
                if kl in loc_keys and vs:
                    total_loc_refs += 1
                    if vs.lower() in evt_names_ci:
                        resolved_loc_refs += 1

    return {
        "mps_files": len(mps_files),
        "mps_records": sum(mps_kinds.values()),
        "mps_pop": mps_kinds[6],
        "creature_ids": sorted(creature_ids),
        "artifact_count": len(artifact_ids),
        "evt_files": len(evt_files),
        "evt_areas": evt_areas,
        "evt_unique_names": len(evt_names_exact),
        "script_files": len(script_files),
        "total_events": total_events,
        "total_loc_refs": total_loc_refs,
        "resolved_loc_refs": resolved_loc_refs,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("inspector", help="Path to mnm-scenario-inspect binary")
    parser.add_argument("--installation", help="Optional installed game root to audit")
    args = parser.parse_args()

    test_synthetic(args.inspector)
    if args.installation:
        rc, out, err = run_inspect(args.inspector, "inventory", args.installation)
        assert rc == 0, f"installed inventory failed: {err}"
        native = json.loads(out)
        ref = independent_installed_inventory(args.installation)
        assert native["mps"]["file_count"] == ref["mps_files"]
        assert native["mps"]["record_count"] == ref["mps_records"]
        assert native["mps"]["places_of_power"] == ref["mps_pop"]
        assert native["mps"]["distinct_creature_ids"] == ref["creature_ids"]
        assert native["mps"]["distinct_artifact_count"] == ref["artifact_count"]
        assert native["evt"]["file_count"] == ref["evt_files"]
        assert native["evt"]["area_count"] == ref["evt_areas"]
        assert native["evt"]["unique_name_count"] == ref["evt_unique_names"]
        assert native["scripts"]["file_count"] == ref["script_files"]
        assert native["scripts"]["event_count"] == ref["total_events"]
        assert native["scripts"]["location_ref_count"] == ref["total_loc_refs"]
        assert native["scripts"]["resolved_location_ref_count"] == ref["resolved_loc_refs"]
        assert native["scripts"]["diagnostics_by_code"].get("unrecognized_key", 0) == 0
    print("test-scenario-inventory: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
