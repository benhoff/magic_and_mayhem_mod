#!/usr/bin/env python3
"""Prepare an owned original-game fixture for the shipped Greenhenge command."""
import argparse
from hashlib import sha256
from pathlib import Path
import re
import struct

ROOT = Path(__file__).resolve().parents[1]
REALM = Path('Realms/Celtic')
PINNED = {
    'Celtic.cfg': 'da0b0d18f5ad349d67d298e18e0982b22286c1ff2311b058d274c8730a367a0e',
    'CelticScript1.CFG': '0d9a867d1067e468b56a0f011327a9e922ef89d2ff220ebc2368cf117f14302f',
    'CelticScript2.CFG': 'f4b73c9608e1ccd66cfc897e93ff981dd5e854e12228e1c886d32d2bb9e3998c',
    'Plains/CPsec01.mps': 'fea84ac9ad33eb713c12c74473994c2ba86b6c337ae77f7354700526c79d409b',
    'Plains/CPsec03.mps': '579aae95efebc133d6dd1e7e1941e79cee473b3f5b420464d79059db8ed25daf',
}
MPS_HEADER = struct.Struct('<4sIII')
PLACEMENT = struct.Struct('<10i')


def placement_records(raw):
    magic, size, version, count = MPS_HEADER.unpack_from(raw)
    if (magic, version, size, len(raw)) != (b'MPS\0', 1, 16 + 16*count, 16 + PLACEMENT.size*count):
        raise ValueError('Unsupported placement file')
    return list(PLACEMENT.iter_unpack(raw[MPS_HEADER.size:]))


def placements(rows):
    return (MPS_HEADER.pack(b'MPS\0', 16 + 16*len(rows), 1, len(rows)) +
            b''.join(PLACEMENT.pack(*row) for row in rows))


def fixture(data, nearby):
    cfg = data['Celtic.cfg']
    first = re.search(rb'(?m)^\[REGION1\][^\[]+(?=\[REGION2\])', cfg)
    second = re.search(rb'(?m)^\[REGION2\][^\[]+(?=\[REGION3\])', cfg)
    if not first or not second:
        raise ValueError('No unambiguous Celtic region sections')
    result = {'Celtic.cfg': cfg[:first.start()] + second[0].replace(b'[REGION2]', b'[REGION1]', 1) +
              cfg[first.end():], 'CelticScript1.CFG': data['CelticScript2.CFG']}
    if nearby:
        start = placement_records(data['Plains/CPsec03.mps'])
        trigger = placement_records(data['Plains/CPsec01.mps'])
        wizard = start.pop(0)
        if wizard != (13,20,3,1,0,100,0,0,0,0) or any(row[3] == 1 for row in (*start, *trigger)):
            raise ValueError('Unexpected original Cornelius placement')
        # Use the shipped CP1 Mana Sprite cell inside the stock trigger area.
        trigger.insert(0, (6,27,6,*wizard[3:]))
        result.update({'Plains/CPsec03.mps': placements(start), 'Plains/CPsec01.mps': placements(trigger)})
    return result


def stage(game, nearby):
    if not game.is_relative_to(ROOT/'working') or game.is_symlink():
        raise ValueError('Require an owned disposable game under working/')
    realm = game/REALM
    data = {}
    for name, expected in PINNED.items():
        path = realm/name
        if path != path.resolve() or not path.is_file():
            raise ValueError('Expected a regular staged file')
        data[name] = path.read_bytes()
        if sha256(data[name]).hexdigest() != expected:
            raise ValueError('Unexpected source ' + name)
    for name, body in fixture(data, nearby).items():
        path = realm/name
        temporary = path.with_name(path.name + '.regus-stage')
        with temporary.open('xb') as stream:
            stream.write(body)
        temporary.replace(path)
        print(f'{name} {sha256(body).hexdigest()}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('game', type=Path)
    parser.add_argument('--near-trigger', action='store_true',
                        help='Relocate only the player placement to the shipped CP1 Mana Sprite cell')
    args = parser.parse_args()
    stage(args.game.absolute(), args.near_trigger)
