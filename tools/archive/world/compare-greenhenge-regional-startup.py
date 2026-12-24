#!/usr/bin/env python3
"""Reproduce the observed Greenhenge regional startup graph in native code."""
import argparse
from importlib.util import module_from_spec, spec_from_file_location
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory

from coverage_evidence import read_bytes, write_report
from evidence_local import local_evidence

ROOT = Path(__file__).resolve().parents[1]
INPUTS = {
    'greenhenge-startup-observation-20261212-startup.bin':
        '1ba43a8c03109a593e7ed895cbadc1efa5f011df4461b110bd113252f38a9351',
    'greenhenge-startup-observation-20261212-planning.bin':
        '0545adb23d1dcb71da60fe4505f93a8c3856228cc9c5f82156ba69161a16f816',
    'greenhenge-startup-observation-20261212-terrain.bin':
        '195dbf6e77beac8bc63d99086bb35590e4254f8c6e480ebe75858e18e23f82be',
    'native-campaign-regus-20261211-trace.bin':
        '423b63099044537d15587be1a2b6f9b799c90fe3dc12f9f7c9afbfa4522b4793',
}
SOURCES = {
    'tools/compare-greenhenge-regional-startup.py',
    'tools/greenhenge-regional-startup/CMakeLists.txt', 'tools/greenhenge-regional-startup/main.cpp',
    'reconstruction/creature-ai/regional_startup_graph.cpp',
    'reconstruction/creature-ai/regional_startup_graph.hpp',
    'reconstruction/creature-ai/regional_maintenance.cpp',
    'reconstruction/creature-ai/regional_maintenance.hpp',
    'reconstruction/motion/creature_profile.hpp',
    'assets/creature_movement.hpp', 'assets/mps.cpp', 'assets/mps.hpp',
    'tools/original-manifest.sh',
}


def active_records(data, layout, snapshot, phase_at):
    start = (phase_at + layout.SNAPSHOT.size + len(snapshot['cells'])
             + len(snapshot['catalog'])*layout.TERRAIN_FIELDS.size + 28*layout.SHAPES.size)
    end = start + len(snapshot['nodes'])*layout.STRIDE
    return data[start:end], end


def check(args, installed, layout, seed):
    payloads = []
    for name, identity in INPUTS.items():
        data = read_bytes('research/runtime/' + name, root=ROOT)
        if sha256(data).hexdigest() != identity:
            raise ValueError(f'Unexpected retained input {name}')
        payloads.append(data)
    startup, planning, terrain, trace = payloads
    pre, post, first = layout.read_startup(startup)
    movement = layout.read_graph(planning)['movement']
    if (pre['tick'], post['tick'], first['tick']) != (0, 0, 2) or not pre['graph_enabled'] or not pre['first_active']:
        raise ValueError('Expected the original populated Greenhenge startup branch')
    if sha256((installed/'Chaos.exe').read_bytes()).hexdigest() != layout.NO_CD:
        raise ValueError('Expected the pinned No-CD installation')
    config = installed/'CFG/Encrypted/creature.cfg'
    shapes = layout.configured_shapes(config)
    if any(s['shapes'] != shapes or s['adjustment'] for s in (pre, post, first)):
        raise ValueError('Expected the installed shapes and zero startup connection adjustment')
    cells = list(layout.CELL.iter_unpack(pre['cells']))
    if any(occupant != 0xffff and flags & 3 for _, _, occupant, _, _, flags in cells):
        raise ValueError('Expected no actor reservations in startup geometry')
    ttd = (installed/seed.PLAINS/'Terrain.ttd').read_bytes()
    if layout.install_catalog(ttd, len(pre['catalog'])) != pre['catalog']:
        raise ValueError('Expected the installed startup validity catalog')

    initial, at = active_records(startup, layout, pre, 0)
    expected, at = active_records(startup, layout, post, at)
    planned, _ = active_records(startup, layout, first, at)
    if expected != planned:
        raise ValueError('Expected a stable finalized graph at the first plan')
    _, _, install, _ = layout.match(layout.decode(trace), 'Regus', 'CP1 Unicorn2')
    template, _ = layout.make_world(terrain, ttd, install, movement, lookup_terrain=True)
    geometry = layout.graph_terrain(template, pre)
    seed_args, startup_args, assets, points = [], [], {}, []
    for number, x, y, rotation in seed.PLACEMENTS:
        stem = (seed.PLAINS/f'CPsec{number:02}').as_posix()
        placement = [str(x), str(y), str(rotation)]
        startup_args.extend([stem, *placement])
        seed_args.extend([stem + '.nod', *placement])
        for suffix in ('.nod', '.map', '.mps'):
            path = stem + suffix
            assets[path] = sha256((installed/path).read_bytes()).hexdigest()
        _, decoded_map = seed.load_tool('decode-cfg.py').decode((installed/(stem+'.map')).read_bytes())
        width, height = struct.unpack_from('<2I', decoded_map, 4)
        mps = (installed/(stem+'.mps')).read_bytes()
        for u, v, z, kind, item, chance, *_ in struct.iter_unpack('<10i', mps[16:]):
            if (kind, item, chance) == (5, 61, 100):
                rx, ry = seed.rotated(u, v, width, height, rotation)
                points.append((x+rx, y+ry, z+1))
    capacity = str(pre['capacity'])
    seed_cmd = [str(args.seed), str(installed), '80', '80', '23', capacity, *seed_args]
    imported = bytes.fromhex(subprocess.check_output(seed_cmd, text=True, timeout=60))
    if imported != initial:
        raise ValueError('Installed NOD sections no longer reproduce the captured seed')

    with TemporaryDirectory(prefix='greenhenge-finalize-', dir=ROOT/'working') as scratch:
        output = Path(scratch)
        grid, original_seed, final = [output/name for name in ('grid.bin', 'seed.bin', 'final.bin')]
        grid.write_bytes(geometry)
        original_seed.write_bytes(imported)
        cmd = [str(args.binary), str(installed), str(grid), str(config)]
        tail = [str(original_seed), str(final), *startup_args]
        route = list(map(int, subprocess.check_output([*cmd, capacity, *tail], text=True, timeout=60).split()))
        result = final.read_bytes()
        if result != expected:
            mismatch = next((i for i, (a, b) in enumerate(zip(result, expected)) if a != b), None)
            raise ValueError(f'Finalized bytes differ at {mismatch}; lengths {len(result)} and {len(expected)}')
        if route != [62, 115, 172, 62, 89, 115]:
            raise ValueError(f'Unexpected native Regus route {route}')
        limited = output/'refused.bin'
        rejected = subprocess.run([*cmd, str(len(post['nodes']) - 1), str(original_seed), str(limited), *startup_args],
                                  capture_output=True, text=True, timeout=60)
        if rejected.returncode != 1 or limited.exists() or 'capacity' not in rejected.stderr:
            raise ValueError('An append that exceeded the available region slots was accepted')

    before_points = {p for p, _ in pre['nodes']}
    after_points = {p for p, _ in post['nodes']}
    if points != [(18, 16, 10), (20, 59, 3)] or not set(points) <= (after_points-before_points):
        raise ValueError('Expected the two authored power points in the finalized graph')
    edges = {e[1]: e[0] for e in post['nodes'][62][1]}
    return dict(success=True, original_game_executed=False, seed_matches=True,
                exact_finalized_bytes=True, finalized_equals_first_plan=True, active_bytes=len(result),
                regions=len(post['nodes']), connections=sum(len(e) for _, e in post['nodes']),
                seed_regions=len(pre['nodes']), seed_connections=sum(len(e) for _, e in pre['nodes']),
                relocated_seed_positions=len(before_points-after_points), power_points=points, refuses_insufficient_capacity=True,
                finalized_sha256=sha256(result).hexdigest(), seed_sha256=sha256(imported).hexdigest(),
                route=dict(start=route[0], target=route[1], cost=route[2], path=route[3:],
                           first_edge=edges[89], second_edge=next(e[0] for e in post['nodes'][89][1] if e[1]==115)),
                original_build_sha256=layout.NO_CD, inputs=INPUTS, assets=assets,
                native_terrain_sha256=sha256(geometry).hexdigest(),
                creature_cfg_sha256=sha256(config.read_bytes()).hexdigest(),
                ttd_sha256=sha256(ttd).hexdigest(), binary_sha256=sha256(args.binary.read_bytes()).hexdigest(),
                seed_binary_sha256=sha256(args.seed.read_bytes()).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument('--seed', type=lambda p: Path(p).resolve(), required=True)
    parser.add_argument('--original-root', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    spec = spec_from_file_location('startup_layout', ROOT/'tools/compare-greenhenge-startup.py')
    layout = module_from_spec(spec)
    spec.loader.exec_module(layout)
    seed = layout.load_tool('startup_seed', 'compare-greenhenge-nod-seed.py')
    graph = layout.load_tool('static_graph', 'compare-greenhenge-regional-graph.py')
    sources = SOURCES | set(seed.SOURCES) | set(graph.SOURCES)
    record = dict(schema=1, success=False, sources={n: sha256((ROOT/n).read_bytes()).hexdigest()
                                                   for n in sorted(sources)})
    original = args.original_root.resolve()
    verify = [original/'tools/original-manifest.sh', 'verify']
    try:
        subprocess.run(verify, cwd=original, check=True, timeout=60)
        with local_evidence(ROOT, verify_archives=False):
            record.update(check(args, original/'working/game-nocd', layout, seed))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        record['error'] = str(error)
        raise
    finally:
        try:
            subprocess.run(verify, cwd=original, check=True, timeout=60)
            record['original_unchanged'] = True
        except subprocess.SubprocessError:
            record.update(success=False, original_unchanged=False)
            raise
        finally:
            print(write_report(ROOT, args.report, (json.dumps(record, indent=2)+'\n').encode()))


if __name__ == '__main__':
    main()
