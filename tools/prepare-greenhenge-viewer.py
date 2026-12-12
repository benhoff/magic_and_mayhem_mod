#!/usr/bin/env python3
"""Prepare the bounded Greenhenge viewer terrain and planner input from retained original evidence."""
import argparse
import configparser
from hashlib import sha256
from pathlib import Path
import struct
import subprocess

from campaign_kind5_trace import decode, match, read_graph
from campaign_kind5_world import make_world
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


def planner_input(realm, goal, graph):
    script = configparser.ConfigParser(interpolation=None)
    script.read_string((realm / 'CelticScript2.CFG').read_text(encoding='latin-1'))
    event = script['EVENT_8']
    if ((event.getboolean('valid'), event['eventtype'], event['commandcharacter'],
         event['destinationtype'], event['destinationlocation']) !=
            (True, 'COMMAND', 'Regus', 'LOCATION', 'CP1 Unicorn2')
            or event.getint('numberofactions', fallback=0)
            or (goal['event'], goal['actor']) != (7, 1)
            or (graph['event'], graph['actor']) != (goal['event'], goal['actor'])):
        raise ValueError('Installed Greenhenge event differs from the captured LOCATION binding')
    score = event.getint('rating') / 100
    recorded_score = struct.unpack('<f', struct.pack('<I', goal['score']))[0]
    if score != recorded_score:
        raise ValueError('Greenhenge event score differs from the captured candidate input')
    header = ('MNMREGUS1', graph['count'], graph['start'], graph['target'],
              goal['x'], goal['y'], goal['z'], goal['speed'], score, *graph['movement'])
    rows = [' '.join(map(str, header))]
    for center, edges in graph['regions']:
        rows.append(' '.join(map(str, (*center, len(edges), *(value for edge in edges for value in edge)))))
    return '\n'.join(rows) + '\n'


def prepare(original_root, output):
    planner = output.with_name(output.name + '.planner')
    if any(path.resolve().is_relative_to((original_root / 'original').resolve()) for path in (output, planner)):
        raise ValueError('Greenhenge preparation outputs must be outside the original installation media')
    verify = [original_root / 'tools/original-manifest.sh', 'verify']
    subprocess.run(verify, cwd=original_root, check=True)
    try:
        with local_evidence(ROOT, verify_archives=False):
            trace, graph, terrain = (read_bytes(RECORDS / name) for name in CAPTURE)
        goal, _, install, _ = match(decode(trace), 'Regus', 'CP1 Unicorn2')
        graph = read_graph(graph)
        realm = original_root / 'working/game-nocd/Realms/Celtic'
        planner_text = planner_input(realm, goal, graph)
        catalog = realm / 'Plains/Terrain.ttd'
        frozen, _ = make_world(terrain, catalog.read_bytes(), install, graph['movement'])
        if sha256(frozen).hexdigest() != FROZEN_SHA256:
            raise ValueError('Prepared terrain differs from the validated Greenhenge crop')
    finally:
        subprocess.run(verify, cwd=original_root, check=True)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(frozen)
    planner.write_text(planner_text, encoding="ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--original-root', type=Path, default=ROOT)
    args = parser.parse_args()
    prepare(args.original_root.resolve(), args.output)


if __name__ == '__main__':
    main()
