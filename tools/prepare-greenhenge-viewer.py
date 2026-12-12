#!/usr/bin/env python3
"""Prepare the bounded Greenhenge viewer terrain from retained original evidence."""
import argparse
from hashlib import sha256
from pathlib import Path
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


def prepare(original_root, output):
    verify = [original_root / 'tools/original-manifest.sh', 'verify']
    subprocess.run(verify, cwd=original_root, check=True)
    try:
        with local_evidence(ROOT, verify_archives=False):
            trace, graph, terrain = (read_bytes(RECORDS / name) for name in CAPTURE)
        install = match(decode(trace), 'Regus', 'CP1 Unicorn2')[2]
        catalog = original_root / 'working/game-nocd/Realms/Celtic/Plains/Terrain.ttd'
        frozen, _ = make_world(terrain, catalog.read_bytes(), install, read_graph(graph)['movement'])
        if sha256(frozen).hexdigest() != FROZEN_SHA256:
            raise ValueError('Prepared terrain differs from the validated Greenhenge crop')
    finally:
        subprocess.run(verify, cwd=original_root, check=True)
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(frozen)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    parser.add_argument('--original-root', type=Path, default=ROOT)
    args = parser.parse_args()
    prepare(args.original_root.resolve(), args.output)


if __name__ == '__main__':
    main()
