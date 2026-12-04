#!/usr/bin/env python3
"""Stage the guarded Forest roster in a private installed game."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import runpy
import tempfile

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = Path('Realms/Celtic/CelticScript1.CFG')
EVENTS = Path('Realms/Celtic/Forest/CFsec50.evt')
EXPECTED_GUARDED = {
    SCRIPT: '73a963310ca808e0b1295adbcc2a9a48504dbee63ea24a58c8ae2f021e10da78',
    EVENTS: '59f0ab34c53b4c1456c079f1c4bbf94550fbe58622c5b74fb505f397e5f11999',
}


def stage(game):
    files = (SCRIPT, EVENTS)
    before = {path: (game/path).read_bytes() for path in files}
    fixture = runpy.run_path(str(ROOT/'tests/test-live-terrain-session.py'))
    with tempfile.TemporaryDirectory(dir=game.parent) as directory:
        scratch = Path(directory)
        for path in files:
            (scratch/path).parent.mkdir(parents=True, exist_ok=True)
            (scratch/path).write_bytes(before[path])
        fixture['stage_body_fixture'](scratch)
        output = {path: (scratch/path).read_bytes() for path in files}
    size = len(before[SCRIPT])
    if output[SCRIPT][:size] != before[SCRIPT]:
        raise ValueError('Body roster changed the existing campaign script')
    roster = output[SCRIPT][size:]
    deployment = rb'(?m)^CreatureType = (' + b'|'.join(str(n).encode() for n in fixture['FLYERS']) + rb')\r$'
    roster, flyers = re.subn(deployment, b'CreatureType = 1\r', roster)
    temporary = b'Temporary = True\r\n'
    if flyers != 5 or roster.count(temporary) != 22:
        raise ValueError('Unexpected body roster layout')
    output[SCRIPT] = before[SCRIPT] + roster.replace(temporary, temporary+b'Guard = True\r\n')
    digest = {path: hashlib.sha256(output[path]).hexdigest() for path in files}
    if digest != EXPECTED_GUARDED:
        raise ValueError('Guarded fixture differs from the measured inputs')
    for path in files:
        (game/path).write_bytes(output[path])
    return {path.as_posix(): dict(before=hashlib.sha256(before[path]).hexdigest(), after=digest[path])
            for path in files}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('private_game', type=Path)
    args = parser.parse_args()
    game = args.private_game.resolve(strict=True)
    working = ROOT/'working'
    files = [game/path for path in (SCRIPT, EVENTS)]
    if (not game.is_relative_to(working) or game in (working, working/'game-nocd')
            or any(path.resolve(strict=True) != path or path.stat().st_nlink != 1 for path in files)):
        parser.error('Use a disposable private game under working/')
    print(json.dumps(stage(game), indent=2))


if __name__ == '__main__':
    main()
