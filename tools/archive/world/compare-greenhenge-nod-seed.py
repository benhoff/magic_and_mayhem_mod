#!/usr/bin/env python3
"""Compare a NOD seed assembled from installed sections with the original startup graph."""
import argparse
from hashlib import sha256
from importlib.util import module_from_spec, spec_from_file_location
import json
from pathlib import Path
import struct
import subprocess

from coverage_evidence import read_bytes, write_report
from evidence_local import local_evidence

ROOT = Path(__file__).resolve().parents[1]
STARTUP = ROOT / 'research/runtime/greenhenge-startup-observation-20261212-startup.bin'
STARTUP_SHA = '1ba43a8c03109a593e7ed895cbadc1efa5f011df4461b110bd113252f38a9351'
GAME_SHA = '40209ca76705b5db04ea1974543bdec1739c68acdebdbefe2537ed025b8b7168'
PLAINS = Path('Realms/Celtic/Plains')
# Section selection, load order and transformed origins for the captured launch.
PLACEMENTS = ((1, 0, 0, 3), (0, 0, 40, 3), (3, 40, 0, 0), (14, 40, 40, 0),
              (21, 40, 60, 1), (11, 60, 40, 0), (22, 60, 60, 1))
SOURCES = (
    'assets/CMakeLists.txt',
    'assets/asset_file.cpp',
    'assets/asset_file.hpp',
    'assets/map.cpp',
    'assets/map.hpp',
    'assets/nod.cpp',
    'assets/nod.hpp',
    'assets/packed_container.cpp',
    'assets/path_resolver.cpp',
    'assets/path_resolver.hpp',
    'assets/persistence.hpp',
    'assets/persistence_internal.hpp',
    'reconstruction/combat/ai.hpp',
    'reconstruction/combat/autonomy.hpp',
    'reconstruction/combat/control.hpp',
    'reconstruction/creature-ai/action_callbacks.hpp',
    'reconstruction/creature-ai/actor_route_request.hpp',
    'reconstruction/creature-ai/actor_routing.hpp',
    'reconstruction/creature-ai/death_behavior.hpp',
    'reconstruction/creature-ai/execution.hpp',
    'reconstruction/creature-ai/full_motion_action.hpp',
    'reconstruction/creature-ai/full_segment_setup.hpp',
    'reconstruction/creature-ai/maintenance.hpp',
    'reconstruction/creature-ai/movement_behavior.hpp',
    'reconstruction/creature-ai/regional_navigation.hpp',
    'reconstruction/creature-ai/regional_seed_graph.cpp',
    'reconstruction/creature-ai/regional_seed_graph.hpp',
    'reconstruction/creature-ai/segment_completion.hpp',
    'reconstruction/pathfinding/route_creature_acceptance.hpp',
    'reconstruction/pathfinding/route_neighbors.hpp',
    'reconstruction/pathfinding/route_request.hpp',
    'reconstruction/pathfinding/route_search.hpp',
    'tools/campaign_kind5_trace.py',
    'tools/campaign_kind5_world.py',
    'tools/compare-greenhenge-nod-seed.py',
    'tools/compare-greenhenge-startup.py',
    'tools/decode-cfg.py',
    'tools/greenhenge-nod-seed/CMakeLists.txt',
    'tools/greenhenge-nod-seed/main.cpp',
)


def load_tool(file):
    spec = spec_from_file_location(file, ROOT / 'tools' / file)
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def top_surface(grid, offset, width, height, layers):
    plane = width * height
    result = [(-1, 0)] * plane
    for z in range(layers):
        layer = offset + plane*z*12
        for i in range(plane):
            kind = struct.unpack_from('<H', grid, layer+i*12)[0]
            if kind:
                result[i] = (z, kind)
    return result


def rotated(x, y, w, h, rotation):
    return ((x, y), (h-1-y, x), (w-1-x, h-1-y), (y, w-1-x))[rotation]


def check(binary, game, startup):
    observation = load_tool('compare-greenhenge-startup.py')
    raw = read_bytes(startup, root=ROOT)
    if sha256(raw).hexdigest() != STARTUP_SHA:
        raise ValueError('Expected the paired Greenhenge startup observation for these placements')
    pre, _, _ = observation.read_startup(raw)
    if pre['tick'] != 0 or not pre['first_active'] or len(pre['nodes']) != 340:
        raise ValueError('Expected the populated seed before original startup finalization')
    offset = (observation.SNAPSHOT.size + len(pre['cells']) +
              len(pre['catalog'])*observation.TERRAIN_FIELDS.size + 28*observation.SHAPES.size)
    expected = raw[offset:offset+len(pre['nodes'])*observation.STRIDE]
    if sha256((game/'Chaos.exe').read_bytes()).hexdigest() != GAME_SHA:
        raise ValueError('Expected installed No-CD assets')
    codec = load_tool('decode-cfg.py')
    ttd = (game/PLAINS/'Terrain.ttd').read_bytes()
    world_top = top_surface(pre['cells'], 0, 80, 80, 23)
    coverage = set()
    args, sections = [], []
    next_index = 0
    for section, origin_x, origin_y, rotation in PLACEMENTS:
        nod_name = PLAINS/f'CPsec{section:02}.nod'
        map_name = nod_name.with_suffix('.map')
        nod = (game/nod_name).read_bytes()
        packed_map = (game/map_name).read_bytes()
        _, content = codec.decode(packed_map)
        version, width, height, layers, plane, cells = struct.unpack_from('<6I', content)
        if (version != 6 or not 0 < layers <= 23 or plane != width*height or cells != plane*layers
                or len(content) != 76+cells*12):
            raise ValueError(f'Invalid section terrain {map_name}')
        source_top = top_surface(content, 76, width, height, layers)
        matches = 0
        for i, (z, kind) in enumerate(source_top):
            x, y = rotated(i%width, i//width, width, height, rotation)
            x += origin_x
            y += origin_y
            if not 0 <= x < 80 or not 0 <= y < 80 or (x,y) in coverage:
                raise ValueError('Captured section footprints overlap or leave the world')
            coverage.add((x,y))
            if kind and rotation:
                kind = struct.unpack_from('<H', ttd, 16+356*kind+0x94-4*rotation)[0]
            matches += (z,kind) == world_top[y*80+x]
        count = struct.unpack_from('<I',nod,12)[0]
        sections.append(dict(nod=nod_name.as_posix(), map=map_name.as_posix(), origin=[origin_x,origin_y],
                             rotation=rotation, dimensions=[width,height,layers], index=next_index, nodes=count,
                             nod_sha256=sha256(nod).hexdigest(), map_sha256=sha256(packed_map).hexdigest(),
                             terrain_top_matches=matches, terrain_columns=plane))
        next_index += count
        args.extend([nod_name.as_posix(),str(origin_x),str(origin_y),str(rotation)])
    if len(coverage) != 80*80 or next_index != len(pre['nodes']):
        raise ValueError('Placed sections do not cover the recorded grid and active node count')
    cmd = [str(binary),str(game),'80','80','23']
    assembled = bytes.fromhex(subprocess.check_output([*cmd,str(pre['capacity']),*args],text=True,timeout=60))
    if assembled != expected:
        mismatch = next((i for i,(a,b) in enumerate(zip(assembled,expected)) if a != b), None)
        raise ValueError(f'Regional seed differs at byte {mismatch}; lengths {len(assembled)} and {len(expected)}')

    full = subprocess.run([*cmd,str(next_index),*args],capture_output=True,text=True,timeout=60)
    if full.returncode != 1 or 'one spare graph slot' not in full.stderr:
        raise ValueError('Importer accepted a section that filled the original graph capacity')
    section = sections[0]
    nod = (game/section['nod']).read_bytes()
    rotation_two = bytes.fromhex(subprocess.check_output(
        [*cmd,str(section['nodes']+1),section['nod'],'79','78','2'],text=True,timeout=60))
    positions = [struct.unpack_from('<3i',nod,16+i*494+8) for i in range(section['nodes'])]
    w,h,_ = section['dimensions']
    wanted = [((79+w-1-x)%80,(78+h-1-y)%80,z) for x,y,z in positions]
    output = [struct.unpack_from('<3i',rotation_two,i) for i in range(0,len(rotation_two),observation.STRIDE)]
    if output != wanted:
        raise ValueError('Half-turn and wrapped origins differ from the original formulas')

    return dict(success=True, original_game_executed=False, exact_active_record_bytes=True,
                allocated_regions=pre['capacity'], regions=next_index, complete_slots=next_index*18,
                directed_connections=sum(len(edges) for _,edges in pre['nodes']),
                emitted_bytes=len(assembled), active_records_sha256=sha256(assembled).hexdigest(),
                sections=sections, top_columns=sum(s['terrain_top_matches'] for s in sections),
                half_turn_wrapped_nodes=len(output), rejects_full_capacity=True,
                startup=dict(path=startup.relative_to(ROOT).as_posix(),sha256=STARTUP_SHA),
                terrain_catalog_sha256=sha256(ttd).hexdigest(), binary_sha256=sha256(binary.read_bytes()).hexdigest())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary', type=Path)
    parser.add_argument('--original-root', type=Path, required=True)
    parser.add_argument('--startup', type=Path, default=STARTUP)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    original = args.original_root.resolve()
    verify = [original/'tools/original-manifest.sh','verify']
    report = dict(schema=1,success=False,sources={f:sha256((ROOT/f).read_bytes()).hexdigest() for f in SOURCES})
    try:
        subprocess.run(verify,cwd=original,check=True,timeout=60)
        with local_evidence(ROOT,verify_archives=False):
            report.update(check(args.binary.resolve(),original/'working/game-nocd',args.startup.resolve()))
    except (OSError,ValueError,subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            subprocess.run(verify,cwd=original,check=True,timeout=60)
            report['original_unchanged'] = True
        except subprocess.SubprocessError:
            report.update(success=False,original_unchanged=False)
            raise
        finally:
            print(write_report(ROOT,args.report,(json.dumps(report,indent=2)+'\n').encode()))


if __name__ == '__main__':
    main()
