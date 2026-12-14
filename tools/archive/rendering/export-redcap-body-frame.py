#!/usr/bin/env python3
"""Join one v2 actor observation to authoritative display pose and ownership."""
import argparse
import json
from pathlib import Path

from scene_actor_observation import LIMIT, decode, require


def integer(value, low, high):
    require(type(value) is int and low <= value <= high, "Body value out of bounds")
    return value


def signed(word):
    return word if word < 0x80000000 else word - 0x100000000


def source_id(value):
    require(type(value) is str and len(value) == 16
            and all(c in "0123456789abcdefABCDEF" for c in value)
            and int(value, 16), "Invalid body source identity")
    return int(value, 16)


def export_frame(observation, context):
    require(type(context) is dict and set(context) == {
        "session", "generation", "tick", "actors"
    }, "Body context header")
    nonce = source_id(context["session"])
    generation = source_id(context["generation"])
    tick = integer(context["tick"], 0, 0xffffffff)
    require(observation["complete"] and observation["version"] == 2
            and observation["nonce"] == nonce, "Body observation session/version")
    frames = [f for f in observation["frames"] if f["generation"] == generation]
    require(len(frames) == 1 and frames[0]["validity"] & 1,
            "Missing observed source generation or actor pool")
    frame = frames[0]
    require(frame["view"] == frame["raw_view"], "Actor body camera view mismatch")
    layout = observation["role_layout"]
    ani, bound, effective = (layout[k] for k in ("ani", "bounds", "indices"))
    actors = {a[0]: a for a in frame["actors"]}
    rows = context["actors"]
    require(type(rows) is list and len(rows) <= 256, "Body context row budget")
    result = []
    seen = set()
    for row in rows:
        require(type(row) is dict and set(row) == {"slot", "allocation", "fine"},
                "Body context row fields")
        slot = integer(row["slot"], 0, 255)
        a = actors.get(slot)
        require(slot not in seen and a and a[1] == 10 and a[13] == 1
                and a[12] & 1 and a[ani] == 0, "Missing ordinary Redcap body")
        index = a[ani + 1]
        require(a[effective] == (index if index <= a[bound] else 0),
                "Actor body effective SPR frame mismatch")
        seen.add(slot)
        allocation = integer(row["allocation"], 1, 0xffffffff)
        fine = row["fine"]
        require(type(fine) is list and len(fine) == 3, "Body fine pose")
        for coordinate in fine:
            integer(coordinate, -0x80000000, 0x7fffffff)
        result.append(dict(slot=slot, allocation=allocation, owner=signed(a[2]),
                           health=a[4], cell=[signed(v) for v in a[6:9]],
                           fine=fine, frame=a[effective],
                           offset=[signed(v) for v in a[ani + 2:ani + 4]]))
    return dict(version=1, session=f"{nonce:016x}", generation=f"{generation:016x}",
                view=frame["view"], tick=tick, actors=result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("observation", type=Path)
    parser.add_argument("context", type=Path)
    args = parser.parse_args()
    try:
        with args.context.open("rb") as file:
            context = file.read(64 * 1024 + 1)
        require(len(context) <= 64 * 1024, "Body context extent")
        with args.observation.open("rb") as file:
            observed = decode(file.read(LIMIT + 1))
        print(json.dumps(export_frame(observed, json.loads(context)),
                         separators=(",", ":")))
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
