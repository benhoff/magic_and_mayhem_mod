#!/usr/bin/env python3
"""Prepare the installed Greenhenge planner input or the older captured fixture."""
import argparse
import configparser
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import struct
import subprocess

from campaign_kind5_trace import decode, match, read_graph
from campaign_kind5_world import CELL, HEADER, SAMPLES, make_world
from coverage_evidence import read_bytes
from evidence_local import local_evidence

ROOT = Path(__file__).resolve().parents[1]
RECORDS = ROOT / 'research/runtime'
CAPTURE = (
    'native-campaign-regus-20261211-trace.bin',
    'original-campaign-regus-world-20261211-graph.bin',
    'original-campaign-regus-world-20261211-terrain.bin',
)
FROZEN_SHA256 = 'd31a2ea3ca2c22c3456823740e3db23266d2279faeba8a04f4fe63dcf1beadfa'
STARTUP_CAPACITY = 1345


def trigger_markers(realm, name):
    raw = (realm / 'Plains/CPsec01.evt').read_bytes()
    magic, _, version, count = struct.unpack_from('<4sIII', raw)
    record = struct.Struct('<6i48s')
    if (magic, version, len(raw)) != (b'EVT\0', 1, 16 + record.size * count):
        raise ValueError('Invalid Greenhenge EVT')

    def resolve(label):
        hits = [points for *points, key in record.iter_unpack(raw[16:])
                if key.split(b'\0', 1)[0] == label.encode('ascii')]
        if len(hits) != 1:
            raise ValueError('Missing or ambiguous Greenhenge EVT name ' + label)
        return hits[0]

    # The retained assembly rotates this 40x40 section by a quarter turn.
    # Both independent Regus markers and Cornelius's footprint bind the placement.
    def world(point):
        x, y, z = point
        return y, 39 - x, z

    regus = world(resolve('CP1 Unicorn Start')[:3])
    marker = world(resolve('CP1 Unicorn2')[:3])
    mana = world(resolve('CP1 Mana Sprite')[:3])
    ends = resolve(name)
    a, b = world(ends[:3]), world(ends[3:])
    lo, hi = tuple(map(min, a, b)), tuple(map(max, a, b))
    if (regus, marker, mana, lo, hi) != (
            (13, 29, 7), (23, 29, 6), (27, 33, 6), (26, 28, 5), (31, 35, 7)):
        raise ValueError('Unexpected Greenhenge event markers or trigger area')
    return regus, marker, mana, lo, hi


def verify_captured_trigger(markers, goal, terrain):
    regus, marker, mana, _, _ = markers
    if (regus != tuple(goal['actor_' + c] for c in 'xyz')
            or marker != tuple(goal[c] for c in 'xyz')):
        raise ValueError('Greenhenge EVT placement differs from both captured Regus markers')
    base = HEADER.size + SAMPLES.size
    def cell(x, y, z):
        return CELL.unpack_from(terrain, base + ((z * 80 + y) * 80 + x) * CELL.size)
    if mana != (27, 33, 6) or any(cell(27, 33, z)[2] != 0 or not cell(27, 33, z)[5] & 3
                                  for z in range(6, 10)):
        raise ValueError('Captured Cornelius footprint does not bind the trigger section')
    # Bounded native West/East steps stay on the same captured standing
    # surface and clear vertical lane as the known inside placement.
    support = cell(27, 33, 6)[0]
    for x in range(24, 27):
        if not cell(x, 33, 6)[0] or any(cell(x, 33, z)[0] for z in range(7, 10)):
            raise ValueError('Cornelius lane has no clear standing column')
    if cell(26, 33, 6)[0] != support:
        raise ValueError('Cornelius lane does not reach the captured surface')


def installed_event(realm):
    script = configparser.ConfigParser(interpolation=None)
    script.read_string((realm / 'CelticScript2.CFG').read_text(encoding='latin-1'))
    event = script['EVENT_8']
    if ((event.getboolean('valid'), event['eventtype'], event['commandcharacter'],
         event['destinationtype'], event['destinationlocation'], event['dependentcharacter'],
         event['dependentlocation']) !=
            (True, 'COMMAND', 'Regus', 'LOCATION', 'CP1 Unicorn2', 'Cornelius', 'CP1 Unicorn Trigger')
            or event.getint('numberofactions', fallback=0)):
        raise ValueError('Installed Greenhenge event differs from the captured LOCATION binding')
    score = event.getint('rating') / 100
    if score != 1:
        raise ValueError('Unexpected installed Greenhenge event score')
    return score, trigger_markers(realm, event['dependentlocation'])


def planner_event(realm, goal, terrain, movement):
    score, markers = installed_event(realm)
    _, marker, _, lo, hi = markers
    recorded_score = struct.unpack('<f', struct.pack('<I', goal['score']))[0]
    if score != recorded_score or (goal['event'], goal['actor']) != (7, 1):
        raise ValueError('Installed Greenhenge event differs from the captured candidate input')
    verify_captured_trigger(markers, goal, terrain)
    return (*marker, goal['speed'], score, *movement, *lo, *hi)


def planner_input(realm, goal, graph, terrain):
    if (graph['event'], graph['actor']) != (goal['event'], goal['actor']):
        raise ValueError('Captured graph does not match the Greenhenge event')
    event = planner_event(realm, goal, terrain, graph['movement'])
    # This capture exported the original allocation count, not its active
    # search range. Preserve the live node indices and connection order.
    regions = graph['regions'].copy()
    while regions and regions[-1] == ((0, 0, 0), []):
        regions.pop()
    if len(regions) != 342 or any(edge[1] >= len(regions) for _, edges in regions for edge in edges):
        raise ValueError('Unexpected populated prefix of the captured regional graph')
    header = ('MNMREGUS3', len(regions), *event)
    rows = [' '.join(map(str, header))]
    for center, edges in regions:
        rows.append(' '.join(map(str, (*center, len(edges), *(value for edge in edges for value in edge)))))
    return '\n'.join(rows) + '\n'


def startup_input(original_root):
    spec = spec_from_file_location('startup_layout', ROOT/'tools/compare-greenhenge-startup.py')
    layout = module_from_spec(spec)
    spec.loader.exec_module(layout)
    seed = layout.load_tool('startup_seed', 'compare-greenhenge-nod-seed.py')
    config = original_root/'working/game-nocd/CFG/Encrypted/creature.cfg'
    height, width, kind = layout.configured_shapes(config)[7]
    # The original bound Regus actor has no free-movement flag.
    return (height, width, 0, kind), seed.PLACEMENTS


def prepare(original_root, output, native_startup=False):
    planner = output.with_name(output.name + '.planner')
    lookup = output.with_name(output.name + '.regional')
    if any(path.resolve().is_relative_to((original_root / 'original').resolve())
           for path in (output, planner, lookup)):
        raise ValueError('Greenhenge preparation outputs must be outside the original installation media')
    verify = [original_root / 'tools/original-manifest.sh', 'verify']
    subprocess.run(verify, cwd=original_root, check=True)
    try:
        realm = original_root / 'working/game-nocd/Realms/Celtic'
        planner.parent.mkdir(parents=True, exist_ok=True)
        if native_startup:
            movement, placements = startup_input(original_root)
            score, (regus, goal, cornelius, lo, hi) = installed_event(realm)
            header = ('MNMREGUS7', STARTUP_CAPACITY, *goal, 742, score, *movement, *lo, *hi,
                      *regus, *cornelius)
            planner_text = '\n'.join(' '.join(map(str, row)) for row in (header, *placements)) + '\n'
        else:
            with local_evidence(ROOT, verify_archives=False):
                trace, captured_graph, terrain = (read_bytes(RECORDS / name) for name in CAPTURE)
            goal, _, install, _ = match(decode(trace), 'Regus', 'CP1 Unicorn2')
            graph = read_graph(captured_graph)
            movement = graph['movement']
            planner_text = planner_input(realm, goal, graph, terrain)
            ttd = (realm / 'Plains/Terrain.ttd').read_bytes()
            frozen, _ = make_world(terrain, ttd, install, movement)
            regional, _ = make_world(terrain, ttd, install, movement, lookup_terrain=True)
            if sha256(frozen).hexdigest() != FROZEN_SHA256:
                raise ValueError('Prepared terrain differs from the validated Greenhenge crop')
            output.write_bytes(frozen)
            lookup.write_bytes(regional)
        planner.write_text(planner_text, encoding="ascii")
    finally:
        subprocess.run(verify, cwd=original_root, check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--original-root', type=Path, default=ROOT)
    parser.add_argument('--native-startup', action='store_true', help='Build startup terrain and the graph from installed sections when the viewer opens')
    args = parser.parse_args()
    prepare(args.original_root.resolve(), args.output, args.native_startup)


if __name__ == '__main__':
    main()
