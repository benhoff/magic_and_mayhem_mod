#!/usr/bin/env python3
"""Replay one original Forest of Pain LOCATION command through the portable queue."""
import argparse
import configparser
from hashlib import sha256
import json
from pathlib import Path
import struct
import subprocess

from campaign_kind5_trace import decode, match
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]
ACTOR = 'Camulos'
LOCATION = 'CF54 PoP'
SCRIPT = 'Realms/Celtic/CelticScript1.CFG'
SECTOR = 'Realms/Celtic/Forest/CFsec54.evt'
REPLAY = 'tests/owner-campaign-interaction-replay.cpp'
MODULE = 'reconstruction/creature-ai/'
PATHFINDING = 'reconstruction/pathfinding/'
IMPLEMENTATION = (
    MODULE+'owner_campaign_interaction.cpp', MODULE+'owner_campaign_general_queue.cpp',
    MODULE+'regional_navigation.cpp', PATHFINDING+'route_neighbors.cpp', PATHFINDING+'route_search.cpp',
)
SOURCES = (
    REPLAY, 'tools/test-kind5-campaign-replay.py', 'tools/campaign_kind5_trace.py',
    'tools/prepare-kind5-campaign-observer.py', 'tools/prepare-shadow-experiment.py',
    'runtime/campaign-interaction/observe.c', 'runtime/shadow/win32_min.h',
    *IMPLEMENTATION, PATHFINDING+'route_neighbors.hpp', PATHFINDING+'route_search.hpp',
    *(MODULE + name for name in (
        'owner_campaign_general_queue.hpp',
        'owner_campaign_interaction.hpp',
        'owner_campaign_numeric.hpp', 'owner_campaign_candidates.hpp',
        'owner_campaign_tasks.hpp', 'regional_navigation.hpp')),
)


def signed(value):
    return struct.unpack('<i', struct.pack('<I', value))[0]


def position(row, prefix=''):
    return [signed(row[prefix+axis]) for axis in ('x', 'y', 'z')]


def make_case(journey, event):
    goal, candidate, install, completion = journey
    for key in ('enabled', 'trigger', 'width', 'height'):
        if not goal[key] or any(row[key] != goal[key] for row in journey):
            raise ValueError('Inconsistent observed ' + key)
    if (position(goal, 'actor_') != position(goal) or position(goal) != position(candidate) or position(candidate) != position(install)
            or signed(goal['repeats']) != int(event['numberofactions'])
            or goal['start_delay'] or goal['deferred']
            or not candidate['speed'] or install['state'] != 1
            or completion['state'] not in (0, 2)):
        raise ValueError('Trace is outside the resolved LOCATION arrival replay scope')
    values = [
        'KIND5CASE1', goal['event'], ACTOR, goal['actor'], goal['owner'], goal['species'], goal['width'], goal['height'],
        *position(goal), *position(goal, 'actor_'), candidate['speed'],
        *(goal[key] for key in ('enabled', 'trigger', 'state')),
        *(signed(goal[key]) for key in ('repeats', 'start_delay', 'post_delay', 'secondary_delay',
                                       'remaining_start', 'remaining_post', 'remaining_secondary', 'counter')),
        goal['score'], *(int(bool(goal[key])) for key in ('requires_idle', 'mark_actor', 'deferred', 'notify')),
        *position(candidate), signed(candidate['path_cost']), signed(candidate['duration']),
        install['tick'], install['state'], completion['tick'], completion['state'],
        signed(completion['repeats']), signed(completion['remaining_post']),
    ]
    return ' '.join(map(str, values)) + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--original-root', type=Path, required=True)
    parser.add_argument('--trace', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--report', type=Path, required=True)
    args = parser.parse_args()
    out = args.output.resolve()
    report_path = args.report.resolve()
    if out.exists() or not out.is_relative_to(ROOT/'working') or report_path.exists():
        parser.error('Require fresh owned working output and a fresh report')
    out.mkdir(parents=True)
    trace = args.trace.read_bytes()
    original_root = args.original_root.resolve()
    verify = [original_root/'tools/original-manifest.sh', 'verify']
    script = original_root/'working/game-nocd'/SCRIPT
    sector = original_root/'original/MagicMayhem_CD'/SECTOR
    report = dict(schema=1, success=False, sources={
        name: sha256((ROOT/name).read_bytes()).hexdigest() for name in SOURCES
    }, trace_rows=0, scope='One observed original LOCATION command through the portable general queue. '
                         'The replay supplies the observed position and resolved goal in a one-region navigation graph. '
                         'It exercises a test-only pending search checkpoint.')
    try:
        subprocess.run(verify, check=True)
        rows = decode(trace)
        report['trace_rows'] = len(rows)
        journey = match(rows, ACTOR, LOCATION)
        config = configparser.ConfigParser(interpolation=None)
        script_bytes = script.read_bytes()
        config.read_string(script_bytes.decode('latin-1'))
        event = config['EVENT_15']
        if ((event['commandcharacter'], event['destinationlocation'], event['destinationtype'], event['eventtype'])
                != (ACTOR, LOCATION, 'LOCATION', 'COMMAND')):
            raise ValueError('Shipped command changed')
        case = out/'input.txt'
        case.write_text(make_case(journey, event), encoding='ascii')
        report.update(original=dict(script=SCRIPT, event=15, script_sha256=sha256(script_bytes).hexdigest(),
                                    marker=LOCATION, sector=SECTOR, sector_sha256=sha256(sector.read_bytes()).hexdigest()),
                      goal=journey[0], candidate=journey[1], installation=journey[2], completion=journey[3])
        binary = out/'kind5-replay'
        subprocess.run(['clang++', '-std=c++17', '-O2', '-Wall', '-Wextra', '-Werror', ROOT/REPLAY,
                        *(ROOT/name for name in IMPLEMENTATION), '-o', binary], check=True)
        checkpoint = out/'pending.txt'

        def run(mode):
            return subprocess.check_output([binary, case, mode, checkpoint], text=True)

        uninterrupted = run('full')
        run('save')
        resumed = run('resume')
        report.update(original_unchanged=True, uninterrupted=uninterrupted.rstrip(), resumed=resumed.rstrip(),
                      pending=checkpoint.read_text(), resume_matches=uninterrupted == resumed)
        if uninterrupted != resumed:
            raise ValueError('Portable cold resume differs')
        report['success'] = True
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        report['error'] = str(error)
        raise
    finally:
        try:
            subprocess.run(verify, check=True)
        except subprocess.SubprocessError:
            report['original_unchanged'] = report['success'] = False
            raise
        finally:
            trace_ref = report_path.with_name(report_path.stem + '-trace.bin')
            report['trace'] = dict(path=trace_ref.relative_to(ROOT).as_posix(),
                                   sha256=write_report(ROOT, trace_ref, trace))
            print(write_report(ROOT, report_path, (json.dumps(report, indent=2)+'\n').encode()))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
