#!/usr/bin/env python3
"""Compare the original Greenhenge startup graph branch with native construction."""
import argparse
from collections import Counter
from configparser import ConfigParser
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
import json
from pathlib import Path
import struct
import subprocess
from tempfile import TemporaryDirectory

from campaign_kind5_trace import EDGE, EDGE_COUNT, NODE, decode, match, read_graph
from campaign_kind5_world import CELL, HEADER, SAMPLES, make_world, words
from coverage_evidence import read_bytes, write_report
from evidence_local import local_evidence

ROOT = Path(__file__).resolve().parents[1]
RECORDS = ROOT / 'research/runtime'
NO_CD = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
LEGACY_GRAPH = RECORDS / 'original-campaign-regus-world-20261211-graph.bin'
LEGACY_TRACE = RECORDS / 'native-campaign-regus-20261211-trace.bin'
LEGACY_TERRAIN = RECORDS / 'original-campaign-regus-world-20261211-terrain.bin'
SNAPSHOT = struct.Struct('<8s11Ii')
TERRAIN_FIELDS = struct.Struct('<iI')
SHAPES = struct.Struct('<3I')
WORD = struct.Struct('<I')
STRIDE = NODE.size + EDGE_COUNT * EDGE.size + WORD.size


def load_tool(name, file):
    spec = spec_from_file_location(name, ROOT / 'tools' / file)
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read_startup(data):
    at = 0
    snapshots = []
    for expected in range(3):
        if len(data) - at < SNAPSHOT.size:
            raise ValueError('Missing original startup snapshot')
        magic, phase, tick, x, y, z, boundary, enabled, first, capacity, active, definitions, adjustment = (
            SNAPSHOT.unpack_from(data, at))
        if (magic != b'MNMK5S01' or phase != expected or (x, y, z, boundary) != (80, 80, 23, 0)
                or enabled not in (0, 1) or first not in (0, 1)
                or not 0 < capacity <= 4096 or active > capacity or not 0 < definitions <= 4096):
            raise ValueError('Invalid Greenhenge startup header')
        cell_start = at + SNAPSHOT.size
        catalog_start = cell_start + x*y*z*CELL.size
        shapes_start = catalog_start + definitions*TERRAIN_FIELDS.size
        node_start = shapes_start + 28*SHAPES.size
        end = node_start + active*STRIDE
        if end > len(data):
            raise ValueError('Incomplete Greenhenge startup snapshot')
        nodes, parameters = [], []
        for offset in range(node_start, end, STRIDE):
            point = NODE.unpack_from(data, offset)
            if any(not 0 <= location < extent for location, extent in zip(point, (x,y,z))):
                raise ValueError('Original graph node outside the captured map')
            edges = []
            for i in range(EDGE_COUNT):
                edge = EDGE.unpack_from(data, offset+NODE.size+i*EDGE.size)
                if edge[0]:
                    if edge[0] < 0 or not 0 <= edge[1] < active:
                        raise ValueError('Original graph connection outside the active range')
                    edges.append(edge)
            nodes.append((point, edges))
            parameters.append(WORD.unpack_from(data, offset+STRIDE-WORD.size)[0])
        snapshots.append(dict(phase=phase, tick=tick, capacity=capacity, graph_enabled=bool(enabled),
                              first_active=bool(first), adjustment=adjustment,
                              cells=data[cell_start:catalog_start], nodes=nodes, parameters=parameters,
                              node_records_sha256=sha256(data[node_start:end]).hexdigest(),
                              catalog=list(TERRAIN_FIELDS.iter_unpack(data[catalog_start:shapes_start])),
                              shapes=list(SHAPES.iter_unpack(data[shapes_start:node_start]))))
        at = end
    if at != len(data):
        raise ValueError('Unexpected data after the first Regus planning snapshot')
    return snapshots


def configured_shapes(config):
    tool = load_tool('cfg_decoder', 'decode-cfg.py')
    _, body = tool.decode(config.read_bytes())
    text = body[body.index(b'[CREATURE_'):].decode('latin-1').strip('\x00')
    parsed = ConfigParser(allow_no_value=True, interpolation=None, inline_comment_prefixes=(';',))
    parsed.read_string(text)
    rows = [parsed[f'CREATURE_{i}'] for i in range(28)]
    # Same three fields and bounds as the native construction profile importer.
    return [(min(5, max(1, r.getint('TileHeight'))), min(2, max(1, r.getint('TileSizeXY'))),
             r.getint('SwimmingAbility')) for r in rows]


def install_catalog(ttd, count):
    if ttd[:4] != b'TTD\0' or len(ttd) < 16 + count*356:
        raise ValueError('Installed terrain catalog cannot supply the captured kinds')
    return [struct.unpack_from('<i', ttd, 16+i*356+0x94)+(ttd[16+i*356+0xb0],) for i in range(count)]


def graph_terrain(template, snap):
    # Keep the verified Regus query and serialized world layout from the
    # installation projection. Replace only the grid and validity records.
    lengths = list(struct.unpack_from('<7I', template, 64))
    if template[:8] != b'MNMWLD01' or len(template) != 92+sum(lengths) or lengths[2] != len(snap['cells']):
        raise ValueError('Invalid native lookup world template')
    grid_at = 92+lengths[0]+lengths[1]
    suffix_at = grid_at+lengths[2]+lengths[3]
    grid = bytearray()
    for cell in CELL.iter_unpack(snap['cells']):
        kind, opaque, occupant, aux, links, flags = cell
        if kind >= len(snap['catalog']):
            raise ValueError('Cell kind outside the captured startup catalog')
        if occupant != 0xffff and flags & 3:
            occupant = 0xffff
            flags &= ~3
        grid.extend(CELL.pack(kind, opaque, occupant, aux, links, flags))
    validity = bytearray(356*len(snap['catalog']))
    for i, (classification, flags) in enumerate(snap['catalog']):
        struct.pack_into('<i', validity, 356*i+0x94, classification)
        validity[356*i+0xb0] = flags
    lengths[3] = len(validity)
    return template[:64] + words(lengths) + template[92:grid_at] + grid + validity + template[suffix_at:]


def retain(report, name, data, inherited_path, inherited):
    if data == inherited:
        path = inherited_path
    else:
        path = report.with_name(report.stem + '-' + name + '.bin')
        write_report(ROOT, path, data)
    return dict(path=path.resolve().relative_to(ROOT).as_posix(), sha256=sha256(data).hexdigest(), bytes=len(data),
                byte_identical_to_retained=data == inherited)


def compare_snapshots(args, output, report):
    tool = load_tool('greenhenge_regional_graph', 'compare-greenhenge-regional-graph.py')
    with local_evidence(ROOT, verify_archives=False):
        data, planning, terrain, trace = map(read_bytes, (args.startup, args.planning, args.terrain, args.trace))
        old_graph, old_terrain, old_trace = map(read_bytes, (LEGACY_GRAPH, LEGACY_TERRAIN, LEGACY_TRACE))
    pre, post, plan = read_startup(data)
    graph = read_graph(planning)
    earlier = read_graph(old_graph)
    original_nodes = earlier['regions'].copy()
    while original_nodes and original_nodes[-1] == ((0, 0, 0), []):
        original_nodes.pop()
    _, candidate, installed, completed = match(decode(trace), 'Regus', 'CP1 Unicorn2')
    if (pre['tick'], post['tick'], plan['tick']) != (0, 0, candidate['tick']):
        raise ValueError('Original snapshots did not bracket startup and the first Regus plan')
    if (graph['count'] != plan['capacity'] or graph['regions'][:len(plan['nodes'])] != plan['nodes']
            or any(point != (0,0,0) or edges for point, edges in graph['regions'][len(plan['nodes']):])):
        raise ValueError('Startup observer and independent first-planning observer disagree')
    if any(s['adjustment'] != 0 for s in (pre, post, plan)):
        raise ValueError('Comparison requires zero connection budget adjustment')
    branch = 'skip' if not pre['graph_enabled'] else 'finalize' if pre['first_active'] else 'construct'
    config = args.original_root / 'working/game-nocd/CFG/Encrypted/creature.cfg'
    ttd = (args.original_root / 'working/game-nocd/Realms/Celtic/Plains/Terrain.ttd').read_bytes()
    executable = args.original_root / 'working/game-nocd/Chaos.exe'
    if sha256(executable.read_bytes()).hexdigest() != NO_CD:
        raise ValueError('The startup observation expects the pinned No-CD executable')
    shapes = configured_shapes(config)
    if any(s['shapes'] != shapes for s in (pre, post, plan)):
        raise ValueError('Installed creature profiles disagree with captured startup shapes')
    template, _ = make_world(terrain, ttd, installed, graph['movement'], lookup_terrain=True)
    native = {}
    for label, snap in [('before', pre), ('after', post), ('first_plan', plan)]:
        frozen = graph_terrain(template, snap)
        seed = output / (label + '.frozen')
        seed.write_bytes(frozen)
        result = subprocess.check_output([args.binary, seed, config, str(snap['capacity'])], text=True, timeout=90)
        nodes, route = tool.read_native(result)
        native[label] = dict(native_graph=tool.compare(snap['nodes'], nodes), route=route,
                             projected_terrain_sha256=sha256(frozen).hexdigest(),
                             catalog_matches_install=install_catalog(ttd, len(snap['catalog'])) == snap['catalog'])
    def capture(snap):
        return dict(tick=snap['tick'], capacity=snap['capacity'], nodes=len(snap['nodes']),
                    connections=sum(len(edges) for _, edges in snap['nodes']),
                    descending_x_steps=sum(a[0] > b[0] for (a,_), (b,_) in zip(snap['nodes'], snap['nodes'][1:])),
                    graph_enabled=snap['graph_enabled'], first_active=snap['first_active'], node_records_sha256=snap['node_records_sha256'])

    def transition(a, b):
        cells = Counter()
        for left,right in zip(CELL.iter_unpack(a['cells']), CELL.iter_unpack(b['cells']), strict=True):
            for name, before, after in zip(('kind','word02','occupant','word06','links','flags'), left,right):
                if before != after:
                    cells[name] += 1
            if left != right:
                cells['any'] += 1
        return dict(graph=tool.compare(a['nodes'], b['nodes']), exact_nodes_and_links=a['nodes'] == b['nodes'],
                    active_records_byte_identical=a['node_records_sha256'] == b['node_records_sha256'],
                    node_parameters_identical=a['parameters'] == b['parameters'], cell_changes=dict(cells),
                    same_catalog=a['catalog'] == b['catalog'], same_profiles=a['shapes'] == b['shapes'])

    path = [graph['start'], 89, graph['target']]
    if path != [62,89,115] or sum(e['cost'] for e in tool.edge_witness(plan['nodes'], path)) != candidate['path_cost']:
        raise ValueError('Original Regus route witness differs from the recorded command')
    sources = tuple(dict.fromkeys((*tool.SOURCES, 'tools/compare-greenhenge-startup.py',
                                    'tools/prepare-kind5-campaign-observer.py', 'tools/stage-kind5-greenhenge.py',
                                    'tools/decode-cfg.py', 'runtime/campaign-interaction/observe.c',
                                    'runtime/campaign-interaction/startup_graph.h', 'runtime/shadow/win32_min.h')))
    return dict(success=True, branch=branch, phase_before=capture(pre), phase_after=capture(post),
                phase_first_plan=capture(plan), from_before_to_after=transition(pre,post),
                from_after_to_first_plan=transition(post,plan), first_plan_to_legacy=tool.compare(original_nodes,plan['nodes']),
                original_route=dict(edges=tool.edge_witness(plan['nodes'], path), path=path,
                                    cost=candidate['path_cost'], install_tick=installed['tick'], arrival_tick=completed['tick']),
                native=native, installed_shapes_agree=True, original_game_executed=True,
                original_executable_sha256=NO_CD,
                rebuilt_binary_sha256=sha256(args.binary.read_bytes()).hexdigest(),
                sources={f:sha256((ROOT/f).read_bytes()).hexdigest() for f in sources},
                inputs=dict(startup=retain(report,'startup',data, args.startup,b''),
                            planning=retain(report,'planning',planning,LEGACY_GRAPH,old_graph),
                            installation=retain(report,'terrain',terrain,LEGACY_TERRAIN,old_terrain),
                            trace=retain(report,'trace',trace,LEGACY_TRACE,old_trace)))


def main():
    p = argparse.ArgumentParser(description=__doc__)
    for name in ('binary','original-root','startup','planning','terrain','trace','output','report'):
        p.add_argument('--'+name, required=True, type=lambda path: Path(path).resolve())
    args = p.parse_args()
    if not args.output.is_relative_to(ROOT / 'working'):
        p.error('Place temporary native outputs in the owned working directory')
    if not args.report.is_relative_to(RECORDS):
        p.error('Place the report in research/runtime for SQLite custody')
    args.output.mkdir(parents=True, exist_ok=True)
    verify = [args.original_root/'tools/original-manifest.sh','verify']
    report = dict(schema=1, success=False)
    try:
        subprocess.run(verify, cwd=args.original_root, check=True, timeout=60)
        with TemporaryDirectory(prefix='startup-rebuild-', dir=args.output) as scratch:
            report.update(compare_snapshots(args, Path(scratch), args.report))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            subprocess.run(verify, cwd=args.original_root, check=True, timeout=60)
            report['original_unchanged'] = True
        except subprocess.SubprocessError:
            report.update(success=False, original_unchanged=False)
            raise
        finally:
            print(write_report(ROOT,args.report,(json.dumps(report,indent=2)+'\n').encode()))


if __name__ == '__main__':
    main()
