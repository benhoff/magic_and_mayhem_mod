#!/usr/bin/env python3
"""Compare a native Greenhenge graph build with the retained first-plan graph."""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from campaign_kind5_trace import decode, match, read_graph
from coverage_evidence import read_bytes, write_report
from evidence_local import local_evidence

ROOT = Path(__file__).resolve().parents[1]
RECORDS = ROOT / 'research/runtime'
CAPTURE = RECORDS / 'original-campaign-regus-world-20261211-graph.bin'
TRACE = RECORDS / 'native-campaign-regus-20261211-trace.bin'
TERRAIN = RECORDS / 'original-campaign-regus-world-20261211-terrain.bin'
SOURCES = (
    'tools/compare-greenhenge-regional-graph.py',
    'tools/greenhenge-regional-graph/CMakeLists.txt', 'tools/greenhenge-regional-graph/main.cpp',
    'tools/prepare-greenhenge-viewer.py', 'tools/campaign_kind5_world.py', 'tools/campaign_kind5_trace.py',
    'apps/command-session/CMakeLists.txt', 'apps/command-session/native_geometry.cpp',
    'apps/command-session/native_geometry.hpp', 'apps/command-session/native_state.hpp',
    'apps/command-session/native_regional_graph.cpp', 'apps/command-session/native_regional_graph.hpp',
    'assets/creature_movement.cpp', 'assets/config_loader.cpp', 'assets/packed_container.cpp',
    'reconstruction/motion/creature_profile.cpp', 'reconstruction/creature-ai/regional_graph.cpp',
    'reconstruction/creature-ai/regional_graph.hpp', 'reconstruction/creature-ai/regional_navigation.cpp',
    'reconstruction/creature-ai/regional_navigation.hpp', 'reconstruction/pathfinding/route_world.cpp',
    'reconstruction/pathfinding/route_line.cpp', 'reconstruction/pathfinding/route_neighbors.cpp',
    'reconstruction/pathfinding/route_search.cpp', 'reconstruction/pathfinding/route_movement.cpp',
    'reconstruction/pathfinding/route_cell_validity.cpp', 'reconstruction/pathfinding/route_cell_support.cpp',
    'reconstruction/pathfinding/route_record_query.cpp', 'reconstruction/pathfinding/route_clearance.cpp',
    'reconstruction/pathfinding/route_boundary.cpp', 'reconstruction/pathfinding/route_validity.cpp',
)


def read_native(output):
    header, *rows = output.splitlines()
    count, start, target, cost, *path = map(int, header.split())
    if len(rows) != count:
        raise ValueError('Native graph row count mismatch')
    nodes = []
    for row in rows:
        x, y, z, *edges = map(int, row.split())
        if len(edges) % 22:
            raise ValueError('Truncated native connection')
        links = [tuple(edges[i:i+22]) for i in range(0, len(edges), 22)]
        if any(cost <= 0 or not 0 <= dest < count for cost, dest, *_ in links):
            raise ValueError('Out-of-range native connection')
        nodes.append(((x, y, z), links))
    if cost >= 0 and (not path or path[0] != start or path[-1] != target or
                      any(not 0 <= region < count for region in path)):
        raise ValueError('Native regional path disagrees with its resolved endpoints')
    return nodes, dict(start=start, target=target, cost=cost, path=path,
                       centers=[nodes[i][0] for i in path])


def counts(nodes):
    counters = {key: Counter() for key in ('positions', 'links', 'costs', 'clearance', 'descriptors')}
    for point, edges in nodes:
        counters['positions'][point] += 1
        for cost, destination, *clearance in edges:
            key = point, nodes[destination][0]
            counters['links'][key] += 1
            counters['costs'][(*key, cost)] += 1
            counters['clearance'][(*key, tuple(clearance))] += 1
            counters['descriptors'][(*key, cost, tuple(clearance))] += 1
    return counters


def compare(original, native):
    before, after = counts(original), counts(native)
    summary = {}
    for key, a in before.items():
        b = after[key]
        summary[key] = dict(captured=a.total(), rebuilt=b.total(), matched=(a & b).total(),
                            captured_only=list((a-b).items())[:4], rebuilt_only=list((b-a).items())[:4])
    summary['ordered_positions_match'] = [p for p, _ in original] == [p for p, _ in native]
    summary['ordered_links_match'] = summary['ordered_positions_match'] and all(
        [edge[1] for edge in a] == [edge[1] for edge in b]
        for (_, a), (_, b) in zip(original, native, strict=True))
    return summary


def edge_witness(nodes, path):
    links = []
    for start, end in zip(path, path[1:]):
        edge = next((edge for edge in nodes[start][1] if edge[1] == end), None)
        if edge is None:
            raise ValueError('Regional path has no corresponding edge')
        links.append(dict(source=nodes[start][0], destination=nodes[end][0],
                          cost=edge[0], clearance=edge[2:]))
    return links


def check(binary, install, config, scratch):
    with local_evidence(ROOT, verify_archives=False):
        captured_bytes, trace, terrain_bytes = map(read_bytes, (CAPTURE, TRACE, TERRAIN))
    capture = read_graph(captured_bytes)
    original = capture['regions'].copy()
    while original and original[-1] == ((0, 0, 0), []):
        original.pop()
    _, candidate, install_row, completed = match(decode(trace), 'Regus', 'CP1 Unicorn2')
    path = [capture['start'], 89, capture['target']]
    if len(original) != 342 or path != [62, 89, 115]:
        raise ValueError('Unexpected Greenhenge graph or endpoints')
    captured_route = edge_witness(original, path)
    if sum(edge['cost'] for edge in captured_route) != candidate['path_cost']:
        raise ValueError('Captured path disagrees with the kind 5 route cost')

    terrain = scratch / 'terrain.frozen'
    subprocess.run([sys.executable, '-B', ROOT / 'tools/prepare-greenhenge-viewer.py',
                    '--original-root', install, terrain], check=True, timeout=60)
    terrain = terrain.with_suffix('.frozen.regional')
    positions = scratch / 'captured-centers.txt'
    positions.write_text(''.join(' '.join(map(str, point)) + '\n' for point, _ in original), encoding='ascii')

    def run(*args):
        cmd = [binary, terrain, config, str(capture['count']), *args]
        output = subprocess.check_output(cmd, timeout=90, text=True)
        nodes, route = read_native(output)
        return dict(comparison=compare(original, nodes), route=route,
                    route_edges=edge_witness(nodes, route['path']),
                    graph_output_sha256=sha256(output.encode()).hexdigest())

    full, edges = run(), run(positions)
    expected_centers = [original[i][0] for i in path]
    matches_graph = all(tally['captured'] == tally['matched'] == tally['rebuilt']
                        for tally in (full['comparison']['positions'], full['comparison']['descriptors']))
    parity = (matches_graph and full['route']['centers'] == expected_centers
              and full['route']['cost'] == candidate['path_cost'])
    return dict(success=True, parity=parity, original_game_executed=False, graph_capacity=capture['count'],
                dimensions=[80, 80, 23], installed_profiles=28,
                capture=dict(tick=install_row['tick'], arrival_tick=completed['tick'],
                             path=path, cost=candidate['path_cost'], centers=expected_centers,
                             route_edges=captured_route,
                             descending_x_steps=sum(a[0] > b[0] for (a, _), (b, _) in zip(original, original[1:]))),
                generated=full, captured_positions=edges,
                inputs={'graph': sha256(captured_bytes).hexdigest(), 'trace': sha256(trace).hexdigest(),
                        'captured_terrain': sha256(terrain_bytes).hexdigest(), 'projected_terrain': sha256(terrain.read_bytes()).hexdigest(),
                        'creature_cfg': sha256(config.read_bytes()).hexdigest(), 'binary': sha256(binary.read_bytes()).hexdigest()})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--original-root', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--report', required=True, type=Path)
    a = parser.parse_args()
    original, out = a.original_root.resolve(), a.output.resolve()
    if not out.is_relative_to(ROOT / 'working'):
        parser.error('Place temporary comparison inputs under this checkout’s working directory')
    out.mkdir(parents=True, exist_ok=True)
    verify = [original / 'tools/original-manifest.sh', 'verify']
    report = dict(schema=1, success=False,
                  sources={name: sha256((ROOT / name).read_bytes()).hexdigest() for name in SOURCES})
    try:
        subprocess.run(verify, cwd=original, check=True, timeout=60)
        config = original / 'working/game-nocd/CFG/Encrypted/creature.cfg'
        with TemporaryDirectory(prefix='regional-graph-', dir=out) as scratch:
            report.update(check(a.binary.resolve(), original, config, Path(scratch)))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            subprocess.run(verify, cwd=original, check=True, timeout=60)
            report['original_unchanged'] = True
        except subprocess.SubprocessError:
            report.update(success=False, original_unchanged=False)
            raise
        finally:
            print(write_report(ROOT, a.report, (json.dumps(report, indent=2) + '\n').encode()))


if __name__ == '__main__':
    main()
