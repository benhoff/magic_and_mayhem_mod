#!/usr/bin/env python3
"""Source-bound synthetic recorder/UI checks; never a live-game performance proof."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys

from coverage_claims import behavior_contract, required_sources, scenario_contract
from coverage_evidence import write_report

ROOT = Path(__file__).resolve().parents[1]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, required=True)
    parser.add_argument('--report', required=True)
    args = parser.parse_args()
    build = args.build.resolve()
    register = json.loads((ROOT/'research/runtime/coverage/register.json').read_bytes())
    behavior = next(b for b in register['behaviors'] if b['id']=='HOST.performance-incidents')
    scenario = next(s for s in register['scenarios'] if s['id']=='HOST.performance-incidents.controls')
    sources = {p: hashlib.sha256((ROOT/p).read_bytes()).hexdigest() for p in sorted(required_sources(behavior))}
    report = dict(schema=1, success=False, original_game_executed=False, live_overhead_validated=False,
                  sources=sources, claims=[dict(behavior=behavior['id'], contract_sha256=behavior_contract(behavior, {}),
                                               scenarios={scenario['id']:scenario_contract(scenario)})], checks=[])
    output = ROOT/'working/tests/performance-incidents'
    output.mkdir(parents=True, exist_ok=True)
    try:
        commands = [
            ('build', ['cmake', '--build', str(build), '--target', 'mnm-qt-shell', 'performance-incidents-test', 'native-hitch-capture-test', 'native-render-worker-test', 'resident-source-admission-test', '--parallel', '3']),
            ('recorder-ui', [str(build/'performance-incidents-test'), str(output/'performance-ui.png')]),
            ('existing-hitch', [str(build/'native-hitch-capture-test')]),
            ('launcher', [sys.executable, '-B', str(ROOT/'tests/test-native-player-launcher.py')]),
            ('latency-analysis', [sys.executable, '-B', str(ROOT/'tests/test-native-frame-latency.py')]),
            ('existing-trace', [sys.executable, '-B', str(ROOT/'tests/test-native-frame-trace.py')]),
            ('renderer-worker', ['xvfb-run', '-a', str(build/'native-render-worker-test')]),
            ('world-attribution', ['xvfb-run', '-a', str(build/'resident-source-admission-test')]),
        ]
        environment = dict(os.environ, QT_QPA_PLATFORM='offscreen')
        for name, command in commands:
            selected = dict(environment)
            if name in ('renderer-worker', 'world-attribution'):
                selected.update(QT_QPA_PLATFORM='xcb', LIBGL_ALWAYS_SOFTWARE='1', MNM_NATIVE_FRAME_TRACE='1',
                                MNM_PERFORMANCE_RECORDING='1', MNM_PERFORMANCE_DATABASE=str(output/'worker-incidents.sqlite3'))
            result = subprocess.run(command, cwd=ROOT, env=selected, capture_output=True, text=True, timeout=600)
            report['checks'].append(dict(name=name, command=command, exit=result.returncode, stdout=result.stdout, stderr=result.stderr))
            if result.returncode:
                raise ValueError(name+' failed')
        report['binaries'] = {name: hashlib.sha256((build/name).read_bytes()).hexdigest()
                              for name in ('mnm-qt-shell','performance-incidents-test','native-hitch-capture-test','resident-source-admission-test')}
        report['screenshot_sha256'] = hashlib.sha256((output/'performance-ui.png').read_bytes()).hexdigest()
        report['success'] = True
    except Exception as error:
        report['error'] = repr(error)
    finally:
        report['sources_stable'] = all(hashlib.sha256((ROOT/p).read_bytes()).hexdigest()==h for p,h in sources.items())
        report['success'] &= report['sources_stable']
        write_report(ROOT, args.report, (json.dumps(report, indent=2)+'\n').encode())
    print(json.dumps(dict(success=report['success'], checks=len(report['checks']), report=args.report, error=report.get('error'))))
    return 0 if report['success'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
